/**
 * @file server.cpp
 * @brief Servidor do RODA (D-009): aceita conexões, faz o aperto de mão e atende as operações
 * fechadas (listar, criar/liberar buffer, escrever, ler, copiar, preencher, saxpy, reduce_sum, gemm, dense, ping).
 * @details Toda entrada vinda da rede é tratada como hostil: tamanho conferido antes de alocar,
 * conteúdo lido com ::roda::transport::ByteReader (que nunca passa do fim) e exigido inteiro
 * (`done()`), handle conferido contra a tabela da própria conexão, limites de buffers e bytes.
 * Mensagem malformada responde erro; quadro malformado (magia, HMAC, tamanho) fecha a conexão.
 */
#include "roda/disk.hpp"
#include "roda/measure.hpp"
#include "roda/remote.hpp"

#include "roda/log.hpp"
#include "crypto.hpp"
#include "wire.hpp"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <list>
#include <map>
#include <mutex>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace roda {

using transport::ByteReader;
using transport::ByteWriter;
using transport::Connection;
using transport::Digest;
using transport::Frame;
using transport::MsgType;

namespace {

/** @brief Bytes de folga no limite de recebimento para o cabeçalho de cada pedido (handles, offsets). */
constexpr uint32_t kRequestHeaderRoom = 64;

/** @brief Um envio de modelo em andamento numa conexão (D-044). Some, com o arquivo temporário, se a conexão cai ou algo falha. */
struct Upload {
    int fd = -1;                    /**< Arquivo temporário aberto; -1 = nenhum envio aberto. */
    std::string tmp;                /**< Caminho do temporário (na própria pasta de modelos, com nome que não vale como modelo). */
    std::string final_path;         /**< Caminho final, depois da conferência. */
    uint64_t size = 0;              /**< Tamanho prometido no `model_put_begin`, em bytes. */
    uint64_t got = 0;               /**< Bytes já gravados. */
    transport::Sha256 hash;         /**< Soma dos bytes gravados até agora. */

    /** @brief Há um envio aberto? @return true se sim. */
    bool open() const noexcept { return fd >= 0; }
    /** @brief Solta o envio **sem apagar** o parcial: a conexão caiu e o cliente pode retomar (D-047). Idempotente. */
    void keep() noexcept {
        if (fd >= 0)
            ::close(fd);
        fd = -1;
        tmp.clear();
        got = 0;
        size = 0;
        hash = transport::Sha256();
    }
    /** @brief Cancela: fecha e apaga o parcial (idempotente). */
    void abort() noexcept {
        if (fd >= 0)
            ::close(fd);
        fd = -1;
        if (!tmp.empty())
            ::unlink(tmp.c_str());
        tmp.clear();
        got = 0;
        size = 0;
        hash = transport::Sha256();
    }
};

/** @brief Tamanho dos blocos com que o servidor relê um parcial para retomar, em bytes (4 MiB). */
constexpr std::size_t kResumeReadBytes = std::size_t{4} << 20;

/**
 * @brief Soma dos tamanhos dos arquivos comuns da pasta de modelos, menos os nomes dados (a cota; D-047).
 * @details Lê no máximo ::roda::kMaxModelDirEntries entradas; links simbólicos e diretórios não contam (não são seguidos).
 * @param dir A pasta. @param skip_a Nome que não conta (o parcial deste envio). @param skip_b Nome que não conta (o arquivo que o envio vai substituir).
 * @param[out] total Recebe a soma, em bytes.
 * @return ok, ou `out_of_memory` se a pasta tem entradas demais ou não pôde ser lida.
 */
Status model_dir_usage(const std::string &dir, const std::string &skip_a, const std::string &skip_b, uint64_t &total) {
    namespace fs = std::filesystem;
    total = 0;
    std::error_code ec;
    std::size_t seen = 0;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (++seen > kMaxModelDirEntries)
            return Status(Errc::out_of_memory, std::format("the model directory has more than {} entries", kMaxModelDirEntries));
        const std::string name = it->path().filename().string();
        if (name == skip_a || name == skip_b)
            continue;
        std::error_code e2;
        const fs::file_status fst = it->symlink_status(e2);
        if (e2 || !fs::is_regular_file(fst))
            continue;
        const uint64_t sz = it->file_size(e2);
        if (!e2)
            total += sz;
    }
    if (ec)
        return Status(Errc::unavailable, std::format("cannot read the model directory: {}", ec.message()));
    return Status::ok();
}

/**
 * @brief Abre (ou retoma) o envio de um modelo: confere tudo **antes** de criar ou abrir arquivo, e só então abre o parcial `.part-<nome>`.
 * @details Sem retomada, qualquer parcial do nome é apagado e o envio começa do zero. Com retomada, um parcial que é arquivo comum, do tamanho prometido ou menor, é relido (a soma dele volta ao cliente) e o envio continua no fim dele; maior que o prometido, ou link simbólico, é descartado.
 * A cota (::roda::ServerOptions::max_model_total_bytes) conta os outros arquivos da pasta mais o tamanho prometido; o espaço livre é conferido para o que **falta** gravar.
 * @param opt Opções do servidor. @param up O envio da conexão (não pode estar aberto). @param name Nome do modelo. @param size Tamanho prometido, em bytes. @param resume true para retomar.
 * @param[out] offset Recebe os bytes que o parcial já tem (0 sem retomada). @param[out] prefix Recebe a soma desses bytes.
 * @return ok, ou o erro (invalid_argument nome, tamanho, envio já aberto; out_of_memory cota ou espaço; not_supported sem pasta; unavailable erro de arquivo).
 */
Status open_upload(const ServerOptions &opt, Upload &up, const std::string &name, uint64_t size, bool resume, uint64_t &offset, transport::Digest &prefix) {
    namespace fs = std::filesystem;
    offset = 0;
    if (opt.model_dir.empty())
        return Status(Errc::not_supported, "this server was not started with --model-dir");
    if (!transport::valid_model_name(name))
        return Status(Errc::invalid_argument, "model name must be 1 to 64 characters of A-Z a-z 0-9 . _ - and not start with a dot");
    if (size == 0 || size > opt.max_model_bytes)
        return Status(Errc::invalid_argument, std::format("model size {} is 0 or above this server's limit of {} bytes", size, opt.max_model_bytes));
    if (up.open())
        return Status(Errc::invalid_argument, "an upload is already open on this connection");
    const std::string part_name = std::format(".part-{}", name);
    const std::string part = std::format("{}/{}", opt.model_dir, part_name);
    const std::string final_path = std::format("{}/{}", opt.model_dir, name);
    // O que o parcial já tem (só vale se for arquivo comum de tamanho até o prometido; o resto é descartado).
    uint64_t have = 0;
    struct stat pst{};
    const bool part_exists = ::lstat(part.c_str(), &pst) == 0;
    if (part_exists && resume && S_ISREG(pst.st_mode) && static_cast<uint64_t>(pst.st_size) <= size)
        have = static_cast<uint64_t>(pst.st_size);
    // Cota e espaço livre, antes de criar ou abrir qualquer coisa.
    if (opt.max_model_total_bytes != 0) {
        uint64_t used = 0;
        if (Status u = model_dir_usage(opt.model_dir, part_name, name, used); !u.is_ok())
            return u;
        if (used > opt.max_model_total_bytes || size > opt.max_model_total_bytes - used)
            return Status(Errc::out_of_memory, std::format("the model directory quota of {} bytes would be exceeded ({} bytes are already used by other files)", opt.max_model_total_bytes, used));
    }
    struct statvfs vfs{};
    if (::statvfs(opt.model_dir.c_str(), &vfs) != 0 || static_cast<uint64_t>(vfs.f_bavail) * static_cast<uint64_t>(vfs.f_frsize) < (size - have) + kModelFreeMarginBytes)
        return Status(Errc::out_of_memory, std::format("not enough free space in the model directory for {} bytes", size - have));
    if (have == 0) { // do zero: some o parcial velho (se houver) e cria um novo, só do dono
        if (part_exists && ::unlink(part.c_str()) != 0)
            return Status(Errc::unavailable, std::format("cannot remove the old partial file: {}", transport::system_error_text(errno)));
        up.fd = ::open(part.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (up.fd < 0)
            return Status(Errc::unavailable, std::format("cannot create the partial file: {}", transport::system_error_text(errno)));
        up.hash = transport::Sha256();
    } else { // retoma: relê o parcial (a soma dele volta ao cliente) e continua no fim
        up.fd = ::open(part.c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC);
        if (up.fd < 0)
            return Status(Errc::unavailable, std::format("cannot open the partial file: {}", transport::system_error_text(errno)));
        up.hash = transport::Sha256();
        std::vector<uint8_t> block(kResumeReadBytes);
        uint64_t read_total = 0;
        while (read_total < have) {
            const ssize_t n = ::pread(up.fd, block.data(), static_cast<std::size_t>(std::min<uint64_t>(block.size(), have - read_total)), static_cast<off_t>(read_total));
            if (n <= 0) {
                ::close(up.fd);
                up.fd = -1;
                return Status(Errc::unavailable, "cannot read the partial file");
            }
            up.hash.update(std::span<const uint8_t>(block.data(), static_cast<std::size_t>(n)));
            read_total += static_cast<uint64_t>(n);
        }
        if (::lseek(up.fd, static_cast<off_t>(have), SEEK_SET) < 0) {
            ::close(up.fd);
            up.fd = -1;
            return Status(Errc::unavailable, "cannot position in the partial file");
        }
        transport::Sha256 copy = up.hash;
        prefix = copy.final();
    }
    up.tmp = part;
    up.final_path = final_path;
    up.size = size;
    up.got = have;
    offset = have;
    if (have == 0) {
        transport::Sha256 empty;
        prefix = empty.final();
    }
    return Status::ok();
}

/** @brief Concatena pedaços de bytes. @param parts Pedaços. @return Tudo junto. */
std::vector<uint8_t> concat(std::initializer_list<std::span<const uint8_t>> parts) {
    std::vector<uint8_t> out;
    for (auto p : parts)
        out.insert(out.end(), p.begin(), p.end());
    return out;
}

/** @brief Bytes de um texto. @param s Texto. @return Vista. */
std::span<const uint8_t> bytes_of(std::string_view s) {
    return {reinterpret_cast<const uint8_t *>(s.data()), s.size()};
}

} // namespace

/** @brief Uma conexão viva e a thread que a atende. */
struct ConnSlot {
    std::thread thread;          /**< Atende a conexão. */
    std::mutex m;                /**< Protege `fd` e `closed` contra ::roda::Server::stop. */
    int fd = -1;                 /**< Socket (para shutdown vindo do stop). */
    bool closed = false;         /**< A thread já liberou o socket. */
    std::atomic<bool> done{false}; /**< A thread terminou (pode ser juntada). */
};

/** @brief Estado interno do servidor. */
struct Server::Impl {
    const Registry *reg = nullptr;       /**< Dispositivos servidos. */
    ServerOptions opt;                   /**< Opções validadas. */
    int listen_fd = -1;                  /**< Socket de escuta. */
    int wake[2] = {-1, -1};              /**< Pipe para acordar o accept no stop. */
    std::thread acceptor;                /**< Thread do accept. */
    mutable std::mutex m;                /**< Protege conns e stats. */
    std::list<std::unique_ptr<ConnSlot>> conns; /**< Conexões vivas ou terminadas e ainda não juntadas. */
    ServerStats stats;                   /**< Contadores. */
    std::atomic<bool> stopping{false};   /**< stop() chamado. */

    void accept_loop();
    void serve(ConnSlot &slot, Connection conn);
    bool handshake(Connection &c);
    void reap_locked();
};

Server::Server(const Registry &reg, ServerOptions opt) : impl_(std::make_unique<Impl>()) {
    impl_->reg = &reg;
    impl_->opt = std::move(opt);
}

Server::~Server() { stop(); }

Status Server::start() {
    Impl &s = *impl_;
    const ServerOptions &o = s.opt;
    if (o.key.size() != transport::kKeyBytes)
        return Status(Errc::invalid_argument, std::format("key of {} bytes (expected {})", o.key.size(), transport::kKeyBytes));
    if (o.max_payload < kMinMaxPayload || o.max_payload > kMaxMaxPayload)
        return Status(Errc::invalid_argument, "max_payload outside 64 KiB to 1 GiB");
    if (o.max_connections < 1 || o.max_connections > 64 || o.max_buffers < 1 || o.max_buffers > 1000000)
        return Status(Errc::invalid_argument, "max_connections (1 to 64) or max_buffers (1 to 1 000 000) out of range");
    if (o.max_model_bytes < 1 || o.max_model_bytes > kMaxModelBytesLimit)
        return Status(Errc::invalid_argument, std::format("max_model_bytes outside 1 to {}", kMaxModelBytesLimit));
    if (o.max_model_total_bytes > kMaxModelTotalLimit)
        return Status(Errc::invalid_argument, std::format("max_model_total_bytes above {} (0 = no quota)", kMaxModelTotalLimit));
    if (!o.model_dir.empty()) {
        struct stat st{};
        if (::stat(o.model_dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
            return Status(Errc::invalid_argument, std::format("model_dir '{}' is not an existing directory", o.model_dir));
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE | AI_NUMERICHOST;
    addrinfo *res = nullptr;
    const std::string serv = std::to_string(o.port);
    if (int e = getaddrinfo(o.bind.c_str(), serv.c_str(), &hints, &res); e != 0)
        return Status(Errc::invalid_argument, std::format("address {}: {} (use a numeric IP)", o.bind, transport::resolver_error_text(e)));
    const int fd = ::socket(res->ai_family, res->ai_socktype | SOCK_CLOEXEC, res->ai_protocol);
    const int one = 1;
    if (fd >= 0)
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (fd < 0 || ::bind(fd, res->ai_addr, res->ai_addrlen) != 0 || ::listen(fd, 16) != 0) {
        const std::string err = transport::system_error_text(errno);
        if (fd >= 0)
            ::close(fd);
        freeaddrinfo(res);
        return Status(Errc::unavailable, std::format("listen on {}:{}: {}", o.bind, o.port, err));
    }
    freeaddrinfo(res);
    sockaddr_storage ss{};
    socklen_t len = sizeof ss;
    getsockname(fd, reinterpret_cast<sockaddr *>(&ss), &len);
    char host[NI_MAXHOST], port[NI_MAXSERV];
    getnameinfo(reinterpret_cast<sockaddr *>(&ss), len, host, sizeof host, port, sizeof port,
                NI_NUMERICHOST | NI_NUMERICSERV);
    port_ = static_cast<uint16_t>(std::atoi(port));
    if (::pipe2(s.wake, O_CLOEXEC) != 0) {
        ::close(fd);
        return Status(Errc::unavailable, "pipe2 failed");
    }
    s.listen_fd = fd;
    s.acceptor = std::thread([&s] { s.accept_loop(); });
    log(LogLevel::info, "roda serve: escutando em {}:{}", host, port_);
    return Status::ok();
}

void Server::stop() {
    Impl &s = *impl_;
    if (s.stopping.exchange(true))
        return;
    if (s.wake[1] >= 0) {
        const char c = 'x';
        [[maybe_unused]] auto w = ::write(s.wake[1], &c, 1);
    }
    if (s.acceptor.joinable())
        s.acceptor.join();
    {
        std::lock_guard lock(s.m);
        for (auto &c : s.conns) {
            std::lock_guard cl(c->m);
            if (!c->closed && c->fd >= 0)
                ::shutdown(c->fd, SHUT_RDWR); // a thread da conexão acorda com erro e termina
        }
    }
    for (;;) { // junta sem segurar s.m (a thread da conexão toma s.m para contar)
        std::unique_ptr<ConnSlot> c;
        {
            std::lock_guard lock(s.m);
            if (s.conns.empty())
                break;
            c = std::move(s.conns.front());
            s.conns.pop_front();
        }
        if (c->thread.joinable())
            c->thread.join();
    }
    if (s.listen_fd >= 0)
        ::close(s.listen_fd);
    for (int &w : s.wake)
        if (w >= 0) {
            ::close(w);
            w = -1;
        }
    s.listen_fd = -1;
}

ServerStats Server::stats() const {
    std::lock_guard lock(impl_->m);
    return impl_->stats;
}

void Server::Impl::reap_locked() {
    for (auto it = conns.begin(); it != conns.end();) {
        if ((*it)->done.load()) {
            (*it)->thread.join();
            it = conns.erase(it);
        } else {
            ++it;
        }
    }
}

void Server::Impl::accept_loop() {
    while (!stopping.load()) {
        pollfd p[2] = {{listen_fd, POLLIN, 0}, {wake[0], POLLIN, 0}};
        if (::poll(p, 2, -1) < 0) {
            if (errno == EINTR)
                continue;
            log(LogLevel::error, "roda serve: poll: {}", transport::system_error_text(errno));
            return;
        }
        if (p[1].revents)
            return;
        if (!(p[0].revents & POLLIN))
            continue;
        const int fd = ::accept4(listen_fd, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0)
            continue;
        std::lock_guard lock(m);
        reap_locked();
        if (stats.active >= opt.max_connections) {
            ++stats.rejected;
            log(LogLevel::warn, "roda serve: conexão recusada (limite de {} simultâneas)", opt.max_connections);
            ::close(fd);
            continue;
        }
        ++stats.connections;
        ++stats.active;
        auto slot = std::make_unique<ConnSlot>();
        slot->fd = fd;
        ConnSlot *sp = slot.get();
        conns.push_back(std::move(slot));
        sp->thread = std::thread([this, sp, fd] { serve(*sp, Connection(fd)); });
    }
}

bool Server::Impl::handshake(Connection &c) {
    const std::span<const uint8_t> key(opt.key);
    auto hello = c.recv(transport::kHandshakeMaxPayload, opt.handshake_timeout_ms);
    if (!hello.is_ok() || hello.value().type != MsgType::hello)
        return false;
    ByteReader r(hello.value().payload);
    const uint32_t version = r.u32();
    const auto nonce_c = r.bytes(transport::kNonceBytes);
    if (!r.done() || version != transport::kProtocolVersion) {
        (void)c.send(MsgType::error, 0, transport::error_payload(Status(Errc::not_supported, "different protocol version")),
                     {}, opt.io_timeout_ms);
        return false;
    }
    uint8_t nonce_s[transport::kNonceBytes];
    if (!transport::random_bytes(nonce_s))
        return false;
    const auto proof_s = transport::hmac_sha256(key, concat({bytes_of("roda-server"), nonce_c, nonce_s}));
    ByteWriter w;
    w.bytes(nonce_s).u32(opt.max_payload).bytes(proof_s);
    if (!c.send(MsgType::challenge, 0, w.data(), {}, opt.io_timeout_ms).is_ok())
        return false;
    auto auth = c.recv(transport::kHandshakeMaxPayload, opt.handshake_timeout_ms);
    if (!auth.is_ok() || auth.value().type != MsgType::auth)
        return false;
    const auto want = transport::hmac_sha256(key, concat({bytes_of("roda-client"), nonce_s, nonce_c}));
    if (!transport::equal_constant_time(auth.value().payload, want)) {
        (void)c.send(MsgType::error, 0, transport::error_payload(Status(Errc::unavailable, "authentication refused")), {},
                     opt.io_timeout_ms);
        return false;
    }
    const Digest c2s = transport::hmac_sha256(key, concat({bytes_of("roda-c2s"), nonce_c, nonce_s}));
    const Digest s2c = transport::hmac_sha256(key, concat({bytes_of("roda-s2c"), nonce_c, nonce_s}));
    c.start_session(s2c, c2s);
    return c.send(MsgType::auth_ok, 0, {}, {}, opt.io_timeout_ms).is_ok();
}

void Server::Impl::serve(ConnSlot &slot, Connection conn) {
    const std::string who = conn.peer();
    struct Done { // ao sair, por qualquer caminho: libera os buffers, o socket e conta
        Server::Impl &s;
        ConnSlot &slot;
        Connection &conn;
        std::map<uint64_t, std::unique_ptr<Buffer>> &buffers;
        Upload &upload;
        ~Done() {
            upload.keep(); // um envio de modelo no meio vira parcial retomável (D-047); só `model_put_abort` ou um erro dele o apaga
            buffers.clear();
            {
                std::lock_guard cl(slot.m);
                conn.close();
                slot.closed = true;
            }
            {
                std::lock_guard lock(s.m);
                --s.stats.active;
            }
            slot.done = true;
        }
    };
    std::map<uint64_t, std::unique_ptr<Buffer>> buffers;
    Upload upload;
    Done done{*this, slot, conn, buffers, upload};

    if (!handshake(conn)) {
        std::lock_guard lock(m);
        ++stats.auth_failures;
        log(LogLevel::warn, "roda serve: aperto de mão recusado de {}", who);
        return;
    }
    log(LogLevel::info, "roda serve: {} autenticado", who);
    const std::vector<Device *> devs = reg->devices();
    uint64_t next_handle = transport::kNoBufferHandle + 1; // o 0 fica reservado: nunca é um buffer
    uint64_t bytes_used = 0;

    while (!stopping.load()) {
        auto fr = conn.recv(opt.max_payload + kRequestHeaderRoom, opt.idle_timeout_ms);
        if (!fr.is_ok()) {
            if (fr.status().code() != Errc::device_lost)
                log(LogLevel::warn, "roda serve: {} desconectado: {}", who, fr.status().to_string());
            return;
        }
        const Frame &f = fr.value();
        ByteReader r(f.payload);
        ByteWriter out;
        std::vector<uint8_t> data; // dados de leitura (vão como "extra", sem cópia a mais)
        Status st;
        Device *timed = nullptr;
        auto find_buf = [&](uint64_t h, Buffer *&b) -> Status {
            auto it = buffers.find(h);
            if (it == buffers.end())
                return Status(Errc::invalid_argument, std::format("handle {} does not exist on this connection", h));
            b = it->second.get();
            return Status::ok();
        };
        auto malformed = [&] { return Status(Errc::invalid_argument, "malformed request"); };

        switch (f.type) {
        case MsgType::ping:
            st = r.done() ? Status::ok() : malformed();
            break;
        case MsgType::list_devices: {
            if (!r.done()) {
                st = malformed();
                break;
            }
            out.u32(static_cast<uint32_t>(devs.size()));
            for (Device *d : devs)
                transport::put_device_info(out, d->info(), d->memory_budget());
            break;
        }
        case MsgType::create_buffer: {
            const uint32_t idx = r.u32();
            const uint64_t bytes = r.u64();
            if (!r.done()) {
                st = malformed();
            } else if (idx >= devs.size()) {
                st = Status(Errc::invalid_argument, std::format("device {} does not exist", idx));
            } else if (buffers.size() >= opt.max_buffers) {
                st = Status(Errc::out_of_memory, std::format("limit of {} buffers per connection", opt.max_buffers));
            } else if (opt.max_bytes && (bytes > opt.max_bytes || bytes_used > opt.max_bytes - bytes)) {
                st = Status(Errc::out_of_memory, std::format("limit of {} bytes per connection", opt.max_bytes));
            } else if (bytes > SIZE_MAX) {
                st = Status(Errc::invalid_argument, "size too large");
            } else {
                auto b = devs[idx]->create_buffer(static_cast<std::size_t>(bytes));
                st = b.status();
                if (st.is_ok()) {
                    const uint64_t h = next_handle++;
                    buffers[h] = std::move(b).value();
                    bytes_used += bytes;
                    out.u64(h);
                }
            }
            break;
        }
        case MsgType::free_buffer: {
            const uint64_t h = r.u64();
            Buffer *b = nullptr;
            st = r.done() ? find_buf(h, b) : malformed();
            if (st.is_ok()) {
                bytes_used -= b->size();
                buffers.erase(h);
            }
            break;
        }
        case MsgType::write: {
            const uint64_t h = r.u64();
            const uint64_t off = r.u64();
            const auto payload = r.rest();
            Buffer *b = nullptr;
            st = r.ok() ? find_buf(h, b) : malformed();
            if (st.is_ok()) {
                st = b->owner()->write(*b, static_cast<std::size_t>(off), std::as_bytes(payload));
                timed = b->owner();
            }
            break;
        }
        case MsgType::read: {
            const uint64_t h = r.u64();
            const uint64_t off = r.u64();
            const uint64_t len = r.u64();
            Buffer *b = nullptr;
            st = r.done() ? find_buf(h, b) : malformed();
            if (st.is_ok() && len > opt.max_payload - kRequestHeaderRoom)
                st = Status(Errc::invalid_argument, "read above the frame limit; ask in pieces");
            if (st.is_ok()) {
                data.resize(static_cast<std::size_t>(len));
                st = b->owner()->read(*b, static_cast<std::size_t>(off), std::as_writable_bytes(std::span(data)));
                timed = b->owner();
            }
            break;
        }
        case MsgType::copy: {
            const uint64_t hs = r.u64(), so = r.u64(), hd = r.u64(), dof = r.u64(), n = r.u64();
            Buffer *src = nullptr, *dst = nullptr;
            st = r.done() ? find_buf(hs, src) : malformed();
            if (st.is_ok())
                st = find_buf(hd, dst);
            if (st.is_ok()) {
                st = dst->owner()->copy(*src, static_cast<std::size_t>(so), *dst, static_cast<std::size_t>(dof),
                                        static_cast<std::size_t>(n));
                timed = dst->owner();
            }
            break;
        }
        case MsgType::fill: {
            const uint64_t h = r.u64(), off = r.u64(), n = r.u64();
            const uint32_t pattern = r.u32();
            Buffer *b = nullptr;
            st = r.done() ? find_buf(h, b) : malformed();
            if (st.is_ok()) {
                st = b->owner()->fill(*b, static_cast<std::size_t>(off), static_cast<std::size_t>(n), pattern);
                timed = b->owner();
            }
            break;
        }
        case MsgType::saxpy: {
            const float a = r.f32();
            const uint64_t hx = r.u64(), hy = r.u64(), n = r.u64();
            Buffer *x = nullptr, *y = nullptr;
            st = r.done() ? find_buf(hx, x) : malformed();
            if (st.is_ok())
                st = find_buf(hy, y);
            if (st.is_ok()) {
                st = y->owner()->saxpy(a, *x, *y, static_cast<std::size_t>(n));
                timed = y->owner();
            }
            break;
        }
        case MsgType::reduce_sum: {
            const uint64_t hx = r.u64(), ho = r.u64(), n = r.u64();
            Buffer *x = nullptr, *sum = nullptr;
            st = r.done() ? find_buf(hx, x) : malformed();
            if (st.is_ok())
                st = find_buf(ho, sum);
            if (st.is_ok()) {
                st = sum->owner()->reduce_sum(*x, static_cast<std::size_t>(n), *sum);
                timed = sum->owner();
            }
            break;
        }
        case MsgType::gemm: {
            const uint64_t ha = r.u64(), hb = r.u64(), hc = r.u64();
            const uint64_t rows = r.u64(), cols = r.u64(), inner = r.u64();
            Buffer *a = nullptr, *b = nullptr, *c = nullptr;
            st = r.done() ? find_buf(ha, a) : malformed();
            if (st.is_ok())
                st = find_buf(hb, b);
            if (st.is_ok())
                st = find_buf(hc, c);
            if (st.is_ok()) {
                // Dimensões e limites são conferidos na classe base (Device::gemm), antes de qualquer conta.
                st = c->owner()->gemm(static_cast<std::size_t>(rows), static_cast<std::size_t>(cols),
                                      static_cast<std::size_t>(inner), *a, *b, *c);
                timed = c->owner();
            }
            break;
        }
        case MsgType::gemm_dtype: {
            const uint8_t dt = r.u8();
            const uint64_t ha = r.u64(), hb = r.u64(), hc = r.u64();
            const uint64_t rows = r.u64(), cols = r.u64(), inner = r.u64();
            Buffer *a = nullptr, *b = nullptr, *c = nullptr;
            st = r.done() ? Status::ok() : malformed();
            // Só f16 e bf16: o f32 tem a operação própria (`gemm`), e um byte fora da lista é recusado antes de qualquer busca.
            if (st.is_ok() && !(dt == static_cast<uint8_t>(DType::f16) || dt == static_cast<uint8_t>(DType::bf16)))
                st = Status(Errc::invalid_argument, std::format("gemm_dtype: data type {} not accepted", dt));
            if (st.is_ok())
                st = find_buf(ha, a);
            if (st.is_ok())
                st = find_buf(hb, b);
            if (st.is_ok())
                st = find_buf(hc, c);
            if (st.is_ok()) {
                // Dimensões, limites e a capacidade do dispositivo são conferidos na classe base (Device::gemm).
                st = c->owner()->gemm(static_cast<DType>(dt), static_cast<std::size_t>(rows), static_cast<std::size_t>(cols),
                                      static_cast<std::size_t>(inner), *a, *b, *c);
                timed = c->owner();
            }
            break;
        }
        case MsgType::dense: {
            const uint8_t act = r.u8();
            const uint64_t ha = r.u64(), hb = r.u64(), hv = r.u64(), hc = r.u64();
            const uint64_t rows = r.u64(), cols = r.u64(), inner = r.u64();
            Buffer *a = nullptr, *b = nullptr, *bias = nullptr, *c = nullptr;
            st = r.done() ? Status::ok() : malformed();
            // Um byte de ativação fora da lista é recusado antes de qualquer busca de handle.
            if (st.is_ok() && !activation_known(act))
                st = Status(Errc::invalid_argument, std::format("dense: activation {} not accepted", act));
            if (st.is_ok())
                st = find_buf(ha, a);
            if (st.is_ok())
                st = find_buf(hb, b);
            if (st.is_ok() && hv != transport::kNoBufferHandle) // sem viés: o servidor nunca emite este handle
                st = find_buf(hv, bias);
            if (st.is_ok())
                st = find_buf(hc, c);
            if (st.is_ok()) {
                // Dimensões, limites e a capacidade do dispositivo são conferidos na classe base (Device::dense).
                st = c->owner()->dense(static_cast<std::size_t>(rows), static_cast<std::size_t>(cols),
                                       static_cast<std::size_t>(inner), *a, *b, bias, static_cast<Activation>(act), *c);
                timed = c->owner();
            }
            break;
        }
        case MsgType::dense_dtype: {
            const uint8_t dt = r.u8();
            const uint8_t act = r.u8();
            const uint64_t ha = r.u64(), hb = r.u64(), hv = r.u64(), hc = r.u64();
            const uint64_t rows = r.u64(), cols = r.u64(), inner = r.u64();
            Buffer *a = nullptr, *b = nullptr, *bias = nullptr, *c = nullptr;
            st = r.done() ? Status::ok() : malformed();
            // Só f16 e bf16 (o f32 tem a operação própria, `dense`); um byte de tipo ou de ativação fora da lista é recusado antes de qualquer busca.
            if (st.is_ok() && !(dt == static_cast<uint8_t>(DType::f16) || dt == static_cast<uint8_t>(DType::bf16)))
                st = Status(Errc::invalid_argument, std::format("dense_dtype: data type {} not accepted", dt));
            if (st.is_ok() && !activation_known(act))
                st = Status(Errc::invalid_argument, std::format("dense_dtype: activation {} not accepted", act));
            if (st.is_ok())
                st = find_buf(ha, a);
            if (st.is_ok())
                st = find_buf(hb, b);
            if (st.is_ok() && hv != transport::kNoBufferHandle) // sem viés: o servidor nunca emite este handle
                st = find_buf(hv, bias);
            if (st.is_ok())
                st = find_buf(hc, c);
            if (st.is_ok()) {
                // Dimensões, limites e a capacidade do dispositivo são conferidos na classe base (Device::dense).
                st = c->owner()->dense(static_cast<DType>(dt), static_cast<std::size_t>(rows), static_cast<std::size_t>(cols),
                                       static_cast<std::size_t>(inner), *a, *b, bias, static_cast<Activation>(act), *c);
                timed = c->owner();
            }
            break;
        }
        case MsgType::measure_device: {
            const uint32_t idx = r.u32();
            if (!r.done())
                st = malformed();
            else if (idx >= devs.size())
                st = Status(Errc::invalid_argument, std::format("device {} does not exist", idx));
            else {
                const DeviceMeasure meas = measure_device(*devs[idx]);
                out.f64(meas.gflops).f64(meas.h2d_bytes_per_s);
            }
            break;
        }
        case MsgType::model_put_begin:
        case MsgType::model_put_resume: {
            const std::string name = r.str(kMaxModelNameBytes); // um nome maior marca erro antes de qualquer alocação
            const uint64_t size = r.u64();
            if (!r.done())
                st = malformed();
            else {
                uint64_t offset = 0;
                transport::Digest prefix{};
                st = open_upload(opt, upload, name, size, f.type == MsgType::model_put_resume, offset, prefix);
                if (st.is_ok() && f.type == MsgType::model_put_resume)
                    out.u64(offset).bytes(prefix);
            }
            break;
        }
        case MsgType::model_put_chunk: {
            const uint64_t off = r.u64();
            const auto chunk = r.rest();
            if (!r.ok())
                st = malformed();
            else if (!upload.open())
                st = Status(Errc::invalid_argument, "no upload is open on this connection");
            else if (off != upload.got)
                st = Status(Errc::invalid_argument, std::format("chunk at offset {} but {} bytes were received (chunks must be sequential)", off, upload.got));
            else if (chunk.empty())
                st = Status(Errc::invalid_argument, "empty chunk");
            else if (chunk.size() > upload.size - upload.got)
                st = Status(Errc::invalid_argument, "chunk goes past the declared size");
            else {
                std::size_t done_n = 0;
                while (done_n < chunk.size()) {
                    const ssize_t n = ::write(upload.fd, chunk.data() + done_n, chunk.size() - done_n);
                    if (n <= 0) {
                        st = Status(Errc::unavailable, std::format("write failed: {}", transport::system_error_text(errno)));
                        upload.abort();
                        break;
                    }
                    done_n += static_cast<std::size_t>(n);
                }
                if (st.is_ok()) {
                    upload.hash.update(chunk);
                    upload.got += chunk.size();
                }
            }
            break;
        }
        case MsgType::model_put_end: {
            const auto want = r.bytes(32);
            if (!r.done())
                st = malformed();
            else if (!upload.open())
                st = Status(Errc::invalid_argument, "no upload is open on this connection");
            else if (upload.got != upload.size) {
                st = Status(Errc::invalid_argument, std::format("{} of {} bytes were received", upload.got, upload.size));
                upload.abort();
            } else if (const Digest sum = upload.hash.final(); !transport::equal_constant_time(sum, want)) {
                st = Status(Errc::invalid_argument, "the sha256 does not match what was received");
                upload.abort();
            } else if (::fsync(upload.fd) != 0 || ::close(upload.fd) != 0 || ::rename(upload.tmp.c_str(), upload.final_path.c_str()) != 0) {
                st = Status(Errc::unavailable, std::format("could not publish the file: {}", transport::system_error_text(errno)));
                upload.fd = -1; // já fechado (ou inutilizável): abort só apaga o temporário
                upload.abort();
            } else {
                out.u64(upload.size);
                upload.fd = -1;
                upload.tmp.clear(); // publicado: não há o que apagar
                upload.abort();
            }
            break;
        }
        case MsgType::model_put_abort:
            st = r.done() ? Status::ok() : malformed();
            if (st.is_ok())
                upload.abort(); // ok também sem envio aberto
            break;
        case MsgType::model_stat: {
            const std::string name = r.str(kMaxModelNameBytes);
            if (!r.done())
                st = malformed();
            else if (opt.model_dir.empty())
                st = Status(Errc::not_supported, "this server was not started with --model-dir");
            else if (!transport::valid_model_name(name))
                st = Status(Errc::invalid_argument, "model name must be 1 to 64 characters of A-Z a-z 0-9 . _ - and not start with a dot");
            else {
                struct stat fst{};
                // lstat: um link simbólico não é seguido nem conta.
                const bool regular = ::lstat(std::format("{}/{}", opt.model_dir, name).c_str(), &fst) == 0 && S_ISREG(fst.st_mode);
                out.u8(regular ? 1 : 0).u64(regular ? static_cast<uint64_t>(fst.st_size) : 0);
            }
            break;
        }
        case MsgType::model_disk_read: {
            const std::string name = r.str(kMaxModelNameBytes);
            if (!r.done())
                st = malformed();
            else if (opt.model_dir.empty())
                st = Status(Errc::not_supported, "this server was not started with --model-dir");
            else if (!transport::valid_model_name(name))
                st = Status(Errc::invalid_argument, "model name must be 1 to 64 characters of A-Z a-z 0-9 . _ - and not start with a dot");
            else if (auto dr = measure_disk_read(std::format("{}/{}", opt.model_dir, name), true); !dr.is_ok())
                st = dr.status();
            else
                out.f64(dr.value().bytes_per_s);
            break;
        }
        default:
            st = Status(Errc::not_supported, "operation not accepted after the handshake");
            break;
        }
        {
            std::lock_guard lock(m);
            ++stats.requests;
        }
        Status sent;
        if (!st.is_ok()) {
            sent = conn.send(MsgType::error, f.request_id, transport::error_payload(st), {}, opt.io_timeout_ms);
        } else if (f.type == MsgType::list_devices) {
            sent = conn.send(MsgType::devices, f.request_id, out.data(), {}, opt.io_timeout_ms);
        } else {
            ByteWriter head;
            const auto t = timed ? timed->last_device_time_ms() : std::nullopt;
            head.u8(t.has_value()).f64(t.value_or(0.0)).bytes(out.data());
            sent = conn.send(MsgType::ok, f.request_id, head.data(),
                             std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(data.data()), data.size()),
                             opt.io_timeout_ms);
        }
        if (!sent.is_ok())
            return;
    }
}

} // namespace roda
