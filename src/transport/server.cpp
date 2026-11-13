/**
 * @file server.cpp
 * @brief Servidor do RODA (D-009): aceita conexões, faz o aperto de mão e atende as operações
 * fechadas (listar, criar/liberar buffer, escrever, ler, copiar, preencher, saxpy, reduce_sum, gemm, dense, ping).
 * @details Toda entrada vinda da rede é tratada como hostil: tamanho conferido antes de alocar,
 * conteúdo lido com ::roda::transport::ByteReader (que nunca passa do fim) e exigido inteiro
 * (`done()`), handle conferido contra a tabela da própria conexão, limites de buffers e bytes.
 * Mensagem malformada responde erro; quadro malformado (magia, HMAC, tamanho) fecha a conexão.
 */
#include "roda/remote.hpp"

#include "roda/log.hpp"
#include "wire.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <list>
#include <map>
#include <mutex>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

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
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE | AI_NUMERICHOST;
    addrinfo *res = nullptr;
    const std::string serv = std::to_string(o.port);
    if (int e = getaddrinfo(o.bind.c_str(), serv.c_str(), &hints, &res); e != 0)
        return Status(Errc::invalid_argument, std::format("address {}: {} (use a numeric IP)", o.bind, gai_strerror(e)));
    const int fd = ::socket(res->ai_family, res->ai_socktype | SOCK_CLOEXEC, res->ai_protocol);
    const int one = 1;
    if (fd >= 0)
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (fd < 0 || ::bind(fd, res->ai_addr, res->ai_addrlen) != 0 || ::listen(fd, 16) != 0) {
        const std::string err = std::strerror(errno);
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
            log(LogLevel::error, "roda serve: poll: {}", std::strerror(errno));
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
        ~Done() {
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
    Done done{*this, slot, conn, buffers};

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

Result<std::vector<uint8_t>> load_key(const std::string &path) { return transport::load_key_file(path); }

Status create_key_file(const std::string &path) { return transport::write_new_key_file(path); }

} // namespace roda
