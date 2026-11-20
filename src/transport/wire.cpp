/**
 * @file wire.cpp
 * @brief Implementação do quadro, da serialização e da conexão TCP (sockets não bloqueantes + poll; no Windows, Winsock pela
 * camada de sock.hpp, D-036).
 */
#include "wire.hpp"

#include "roda/remote.hpp"

#include "sock.hpp"
#include "roda/log.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <format>
#include <optional>
#include <sys/stat.h>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace roda::transport {
namespace {

/**
 * @brief Pedaço em que o HMAC é calculado intercalado com o envio/recebimento, em bytes (1 MiB).
 * @details Escrever um pedaço e calcular o HMAC dele enquanto o kernel o transmite esconde o custo
 * do SHA-256 (~230 MB/s por núcleo sem SHA-NI) atrás de uma rede mais lenta que isso (1 Gb/s =
 * ~117 MB/s). Pedaço pequeno demais gasta em chamadas ao sistema; grande demais não intercala.
 */
constexpr std::size_t kMacPieceBytes = 1u << 20;

/** @brief Magia do quadro. */
constexpr uint8_t kMagic[4] = {'R', 'O', 'D', 'A'};

/** @brief Agora, em ms monotônicos. @return ms. */
double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** @brief Prazo absoluto a partir de um relativo. @param timeout_ms Relativo; <0 = sem prazo. @return Absoluto ou -1. */
double deadline_from(int timeout_ms) { return timeout_ms < 0 ? -1.0 : now_ms() + timeout_ms; }

/**
 * @brief Espera o socket ficar pronto até o prazo.
 * @param fd Socket. @param want_write true espera poder escrever; false, poder ler. @param deadline Absoluto; <0 = sem prazo.
 * @return ok, timeout, ou device_lost (erro/fechado).
 */
Status wait_fd(sock_t fd, bool want_write, double deadline) {
    for (;;) {
        int ms = -1;
        if (deadline >= 0) {
            const double left = deadline - now_ms();
            if (left <= 0)
                return Status(Errc::timeout, "network deadline exceeded");
            ms = static_cast<int>(left) + 1;
        }
        const int r = sock_wait(fd, want_write, ms);
        if (r == -2)
            return Status(Errc::device_lost, "socket error");
        if (r > 0)
            return Status::ok(); // POLLHUP também: o read/send seguinte diz se ainda há dados
        if (r == 0)
            continue; // reconfere o prazo
        if (const int e = sock_last_error(); !sock_would_block(e))
            return Status(Errc::device_lost, std::format("poll: {}", sock_error_text(e)));
    }
}

/** @brief Escreve u32 LE. @param p Destino. @param v Valor. */
void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        p[i] = static_cast<uint8_t>(v >> (8 * i));
}

/** @brief Lê u32 LE. @param p Origem. @return Valor. */
uint32_t get32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

} // namespace

bool valid_model_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > kMaxModelNameBytes || name.front() == '.')
        return false;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok)
            return false;
    }
    return true;
}

bool msg_type_known(uint8_t t) noexcept {
    switch (static_cast<MsgType>(t)) {
    case MsgType::hello:
    case MsgType::challenge:
    case MsgType::auth:
    case MsgType::auth_ok:
    case MsgType::error:
    case MsgType::ok:
    case MsgType::list_devices:
    case MsgType::devices:
    case MsgType::create_buffer:
    case MsgType::free_buffer:
    case MsgType::write:
    case MsgType::read:
    case MsgType::copy:
    case MsgType::fill:
    case MsgType::saxpy:
    case MsgType::ping:
    case MsgType::reduce_sum:
    case MsgType::gemm:
    case MsgType::gemm_dtype:
    case MsgType::dense:
    case MsgType::dense_dtype:
    case MsgType::measure_device:
    case MsgType::model_put_begin:
    case MsgType::model_put_chunk:
    case MsgType::model_put_end:
    case MsgType::model_put_abort:
    case MsgType::model_put_resume:
    case MsgType::model_stat:
    case MsgType::model_disk_read: return true;
    }
    return false;
}

/* ---- ByteWriter / ByteReader ---- */

ByteWriter &ByteWriter::u8(uint8_t v) {
    out_.push_back(v);
    return *this;
}
ByteWriter &ByteWriter::u32(uint32_t v) {
    for (int i = 0; i < 4; ++i)
        out_.push_back(static_cast<uint8_t>(v >> (8 * i)));
    return *this;
}
ByteWriter &ByteWriter::u64(uint64_t v) {
    for (int i = 0; i < 8; ++i)
        out_.push_back(static_cast<uint8_t>(v >> (8 * i)));
    return *this;
}
ByteWriter &ByteWriter::f32(float v) {
    uint32_t b;
    std::memcpy(&b, &v, 4);
    return u32(b);
}
ByteWriter &ByteWriter::f64(double v) {
    uint64_t b;
    std::memcpy(&b, &v, 8);
    return u64(b);
}
ByteWriter &ByteWriter::str(std::string_view s) {
    u32(static_cast<uint32_t>(s.size()));
    out_.insert(out_.end(), s.begin(), s.end());
    return *this;
}
ByteWriter &ByteWriter::bytes(std::span<const uint8_t> b) {
    out_.insert(out_.end(), b.begin(), b.end());
    return *this;
}

const uint8_t *ByteReader::take(std::size_t n) {
    if (!ok_ || n > data_.size() - pos_) {
        ok_ = false;
        return nullptr;
    }
    const uint8_t *p = data_.data() + pos_;
    pos_ += n;
    return p;
}
uint8_t ByteReader::u8() {
    const uint8_t *p = take(1);
    return p ? *p : 0;
}
uint32_t ByteReader::u32() {
    const uint8_t *p = take(4);
    return p ? get32(p) : 0;
}
uint64_t ByteReader::u64() {
    const uint8_t *p = take(8);
    if (!p)
        return 0;
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i)
        v |= uint64_t(p[i]) << (8 * i);
    return v;
}
float ByteReader::f32() {
    const uint32_t b = u32();
    float v;
    std::memcpy(&v, &b, 4);
    return v;
}
double ByteReader::f64() {
    const uint64_t b = u64();
    double v;
    std::memcpy(&v, &b, 8);
    return v;
}
std::string ByteReader::str(std::size_t max) {
    const uint32_t n = u32();
    if (n > max) {
        ok_ = false;
        return {};
    }
    const uint8_t *p = take(n);
    return p ? std::string(reinterpret_cast<const char *>(p), n) : std::string();
}
std::span<const uint8_t> ByteReader::bytes(std::size_t n) {
    const uint8_t *p = take(n);
    return p ? std::span<const uint8_t>(p, n) : std::span<const uint8_t>();
}
std::span<const uint8_t> ByteReader::rest() {
    const std::size_t n = data_.size() - pos_;
    return bytes(n);
}

/* ---- Connection ---- */

Connection::Connection(sock_t fd) : fd_(fd) {
    sock_set_nonblocking(fd_);
    // O cast para const char* é o que o Winsock pede (no Linux, const void* aceita igual).
    const int one = 1;
    setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&one), sizeof one);
    // Queda de energia ou cabo fora não mandam nada: sem keepalive, a ponta que ficou esperaria para sempre.
    // Falha destas opções não é erro (um socket que não é TCP não as tem): a conexão só fica sem a detecção.
    setsockopt(fd_, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char *>(&one), sizeof one);
#if defined(TCP_KEEPIDLE) && defined(TCP_KEEPINTVL) && defined(TCP_KEEPCNT) // Windows 10 1709+ também tem os três
    setsockopt(fd_, IPPROTO_TCP, TCP_KEEPIDLE, reinterpret_cast<const char *>(&kKeepIdleS), sizeof kKeepIdleS);
    setsockopt(fd_, IPPROTO_TCP, TCP_KEEPINTVL, reinterpret_cast<const char *>(&kKeepIntervalS), sizeof kKeepIntervalS);
    setsockopt(fd_, IPPROTO_TCP, TCP_KEEPCNT, reinterpret_cast<const char *>(&kKeepCount), sizeof kKeepCount);
#endif
#if defined(TCP_USER_TIMEOUT) // só Linux: no Windows, dado sem confirmação cai pelo tempo de retransmissão do sistema
    setsockopt(fd_, IPPROTO_TCP, TCP_USER_TIMEOUT, reinterpret_cast<const char *>(&kUserTimeoutMs), sizeof kUserTimeoutMs);
#endif
}

Connection::Connection(Connection &&o) noexcept { *this = std::move(o); }

Connection &Connection::operator=(Connection &&o) noexcept {
    if (this != &o) {
        close();
        fd_ = o.fd_;
        broken_ = o.broken_;
        session_ = o.session_;
        send_key_ = o.send_key_;
        recv_key_ = o.recv_key_;
        send_seq_ = o.send_seq_;
        recv_seq_ = o.recv_seq_;
        o.fd_ = kBadSock;
    }
    return *this;
}

Connection::~Connection() { close(); }

void Connection::close() noexcept {
    if (fd_ != kBadSock) {
        sock_close(fd_);
        fd_ = kBadSock;
    }
}

void Connection::shutdown() noexcept {
    if (fd_ != kBadSock)
        sock_shutdown(fd_);
    broken_ = true;
}

Status Connection::fail(Status s) noexcept {
    shutdown();
    return s;
}

std::string Connection::peer() const {
    if (fd_ == kBadSock)
        return {};
    sockaddr_storage ss{};
    socklen_t len = sizeof ss;
    if (getpeername(fd_, reinterpret_cast<sockaddr *>(&ss), &len) != 0)
        return {};
    char host[NI_MAXHOST], serv[NI_MAXSERV];
    if (getnameinfo(reinterpret_cast<sockaddr *>(&ss), len, host, sizeof host, serv, sizeof serv,
                    NI_NUMERICHOST | NI_NUMERICSERV) != 0)
        return {};
    return std::format("{}:{}", host, serv);
}

Result<Connection> Connection::connect_to(const std::string &host, uint16_t port, int timeout_ms) {
    if (!sock_init())
        return Status(Errc::unavailable, std::format("{}:{}: the system network stack did not start (WSAStartup)", host, port));
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *res = nullptr;
    const std::string serv = std::to_string(port);
    if (int e = getaddrinfo(host.c_str(), serv.c_str(), &hints, &res); e != 0)
        return Status(Errc::unavailable, std::format("{}:{}: {}", host, port, resolver_error_text(e)));
    Status last(Errc::unavailable, std::format("{}:{}: no address", host, port));
    const double deadline = deadline_from(timeout_ms);
    for (addrinfo *ai = res; ai; ai = ai->ai_next) {
        const sock_t fd = sock_open(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd == kBadSock)
            continue;
        Connection c(fd); // não bloqueante a partir daqui
        if (::connect(fd, ai->ai_addr, static_cast<socklen_t>(ai->ai_addrlen)) != 0) {
            if (const int e = sock_last_error(); !sock_connect_pending(e)) {
                last = Status(Errc::unavailable, std::format("{}:{}: {}", host, port, sock_error_text(e)));
                continue;
            }
        }
        const Status waited = wait_fd(fd, true, deadline);
        // O erro real do connect() só aparece em SO_ERROR (recusada, rede inalcançável...).
        int err = 0;
        socklen_t len = sizeof err;
        getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&err), &len);
        if (waited.code() == Errc::timeout) {
            last = Status(Errc::timeout, std::format("{}:{}: no answer in {} ms (wrong IP, machine off, or a firewall dropping packets?)",
                                                     host, port, timeout_ms));
            continue;
        }
        if (err != 0) {
            last = Status(Errc::unavailable, std::format("{}:{}: {}{}", host, port, sock_error_text(err),
                                                         sock_refused(err) ? " (is 'roda serve' running on that port?)" : ""));
            continue;
        }
        if (!waited.is_ok()) {
            last = Status(Errc::unavailable, std::format("{}:{}: {}", host, port, waited.message()));
            continue;
        }
        freeaddrinfo(res);
        return c;
    }
    freeaddrinfo(res);
    return last;
}

void Connection::start_session(const Digest &send_key, const Digest &recv_key) {
    session_ = true;
    send_key_ = send_key;
    recv_key_ = recv_key;
    send_seq_ = 0;
    recv_seq_ = 0;
}

Status Connection::write_all(const uint8_t *p, std::size_t n, double deadline) {
    while (n > 0) {
        const long long w = sock_send(fd_, p, n);
        if (w > 0) {
            p += w;
            n -= static_cast<std::size_t>(w);
            continue;
        }
        const int e = sock_last_error();
        if (w < 0 && sock_would_block(e)) {
            if (Status s = wait_fd(fd_, true, deadline); !s.is_ok())
                return s;
            continue;
        }
        return Status(Errc::device_lost, std::format("send: {}", sock_error_text(e)));
    }
    return Status::ok();
}

Status Connection::read_all(uint8_t *p, std::size_t n, double deadline) {
    while (n > 0) {
        const long long r = sock_recv(fd_, p, n);
        if (r > 0) {
            p += r;
            n -= static_cast<std::size_t>(r);
            continue;
        }
        if (r == 0)
            return Status(Errc::device_lost, "connection closed by the peer");
        const int e = sock_last_error();
        if (sock_would_block(e)) {
            if (Status s = wait_fd(fd_, false, deadline); !s.is_ok())
                return s;
            continue;
        }
        return Status(Errc::device_lost, std::format("recv: {}", sock_error_text(e)));
    }
    return Status::ok();
}

Status Connection::send(MsgType type, uint32_t request_id, std::span<const uint8_t> payload,
                        std::span<const uint8_t> extra, int timeout_ms) {
    if (!is_open())
        return Status(Errc::device_lost, "connection closed");
    const uint64_t total = payload.size() + extra.size();
    if (total > UINT32_MAX)
        return Status(Errc::invalid_argument, "frame above 4 GiB");
    uint8_t h[kHeaderBytes];
    std::memcpy(h, kMagic, 4);
    h[4] = kProtocolVersion;
    h[5] = static_cast<uint8_t>(type);
    h[6] = h[7] = 0;
    put32(h + 8, request_id);
    put32(h + 12, static_cast<uint32_t>(total));
    const double deadline = deadline_from(timeout_ms);
    std::optional<HmacSha256> mac;
    if (session_) {
        mac.emplace(send_key_);
        uint8_t seq[8];
        for (int i = 0; i < 8; ++i)
            seq[i] = static_cast<uint8_t>(send_seq_ >> (8 * i));
        ++send_seq_;
        mac->update(seq);
        mac->update(h);
    }
    Status s = write_all(h, sizeof h, deadline);
    for (std::span<const uint8_t> part : {payload, extra}) {
        for (std::size_t off = 0; s.is_ok() && off < part.size(); off += kMacPieceBytes) {
            const auto piece = part.subspan(off, std::min(kMacPieceBytes, part.size() - off));
            s = write_all(piece.data(), piece.size(), deadline); // o kernel transmite...
            if (mac)
                mac->update(piece); // ...enquanto este pedaço é resumido
        }
    }
    if (s.is_ok() && mac) {
        const Digest tag = mac->final();
        s = write_all(tag.data(), tag.size(), deadline);
    }
    return s.is_ok() ? s : fail(s);
}

Result<Frame> Connection::recv(uint32_t max_payload, int timeout_ms) {
    if (!is_open())
        return Status(Errc::device_lost, "connection closed");
    const double deadline = deadline_from(timeout_ms);
    uint8_t h[kHeaderBytes];
    if (Status s = read_all(h, sizeof h, deadline); !s.is_ok())
        return fail(s);
    if (std::memcmp(h, kMagic, 4) != 0)
        return fail(Status(Errc::invalid_argument, "frame without the RODA magic"));
    if (h[4] != kProtocolVersion)
        return fail(Status(Errc::invalid_argument, std::format("protocol version {} (expected {})", h[4],
                                                               kProtocolVersion)));
    if (!msg_type_known(h[5]) || h[6] || h[7])
        return fail(Status(Errc::invalid_argument, std::format("unknown message type {}", h[5])));
    Frame f;
    f.type = static_cast<MsgType>(h[5]);
    f.request_id = get32(h + 8);
    const uint32_t len = get32(h + 12);
    if (len > max_payload)
        return fail(Status(Errc::invalid_argument, std::format("frame of {} bytes above the limit {}", len, max_payload)));
    std::optional<HmacSha256> hm;
    if (session_) {
        hm.emplace(recv_key_);
        uint8_t seq[8];
        for (int i = 0; i < 8; ++i)
            seq[i] = static_cast<uint8_t>(recv_seq_ >> (8 * i));
        ++recv_seq_;
        hm->update(seq);
        hm->update(h);
    }
    f.payload.resize(len);
    for (std::size_t off = 0; off < len; off += kMacPieceBytes) {
        const std::size_t n = std::min<std::size_t>(kMacPieceBytes, len - off);
        if (Status s = read_all(f.payload.data() + off, n, deadline); !s.is_ok())
            return fail(s);
        if (hm)
            hm->update(std::span<const uint8_t>(f.payload.data() + off, n)); // enquanto o resto chega
    }
    if (hm) {
        uint8_t mac[kMacBytes];
        if (Status s = read_all(mac, sizeof mac, deadline); !s.is_ok())
            return fail(s);
        const Digest want = hm->final();
        if (!equal_constant_time(mac, want))
            return fail(Status(Errc::invalid_argument, "frame HMAC does not match (altered, replayed or out of order)"));
    }
    return f;
}

/* ---- Chave ---- */

Result<std::vector<uint8_t>> load_key_file(const std::string &path) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f)
        return Status(Errc::unavailable, std::format("key file {}: {}", path, system_error_text(errno)));
#if !defined(_WIN32) // no Windows a proteção é por ACL; a pasta do usuário já é só dele por padrão (D-036)
    struct stat st{};
    if (fstat(fileno(f), &st) == 0 && (st.st_mode & 077))
        log(LogLevel::warn, "arquivo de chave {} pode ser lido por outros usuários (chmod 600)", path);
#endif
    std::string hex;
    char buf[256];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0 && hex.size() < 4096)
        for (std::size_t i = 0; i < n; ++i)
            if (!std::isspace(static_cast<unsigned char>(buf[i])))
                hex += buf[i];
    std::fclose(f);
    if (hex.size() != 2 * kKeyBytes)
        return Status(Errc::invalid_argument,
                      std::format("key file {}: expected {} hexadecimal digits, found {}", path,
                                  2 * kKeyBytes, hex.size()));
    std::vector<uint8_t> key(kKeyBytes);
    for (std::size_t i = 0; i < kKeyBytes; ++i) {
        unsigned v = 0;
        if (std::sscanf(hex.c_str() + 2 * i, "%2x", &v) != 1 || !std::isxdigit(static_cast<unsigned char>(hex[2 * i])) ||
            !std::isxdigit(static_cast<unsigned char>(hex[2 * i + 1])))
            return Status(Errc::invalid_argument, std::format("key file {}: non-hexadecimal character", path));
        key[i] = static_cast<uint8_t>(v);
    }
    return key;
}

Status write_new_key_file(const std::string &path) {
    uint8_t key[kKeyBytes];
    if (!random_bytes(key))
        return Status(Errc::unavailable, "no source of random bytes on the system");
#if defined(_WIN32)
    const int fd = ::_open(path.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
#endif
    if (fd < 0)
        return Status(errno == EEXIST ? Errc::invalid_argument : Errc::unavailable,
                      std::format("{}: {}", path, system_error_text(errno)));
    std::string hex;
    for (uint8_t b : key)
        hex += std::format("{:02x}", b);
    hex += '\n';
#if defined(_WIN32)
    const bool ok = ::_write(fd, hex.data(), static_cast<unsigned>(hex.size())) == static_cast<int>(hex.size());
    ::_close(fd);
#else
    const bool ok = ::write(fd, hex.data(), hex.size()) == static_cast<ssize_t>(hex.size());
    ::close(fd);
#endif
    return ok ? Status::ok() : Status(Errc::unavailable, std::format("{}: incomplete write", path));
}

/* ---- Conteúdos comuns ---- */

void put_device_info(ByteWriter &w, const DeviceInfo &i, uint64_t budget) {
    w.str(i.id).str(i.backend).str(i.name).u32(static_cast<uint32_t>(i.type)).u32(i.vendor_id).u32(i.device_id);
    w.str(i.pci_address);
    w.str(i.driver).str(i.api_version).u64(i.device_local_bytes).u8(i.is_software).u32(i.max_workgroup_size);
    w.u32(i.subgroup_size).u64(i.max_allocation_bytes).u64(i.max_kernel_buffer_bytes).u64(i.free_bytes_at_probe);
    w.u8(i.supports_fp64).u8(i.supports_fp16).u8(i.supports_int8).u8(i.has_device_timer);
    w.u8(i.has_reduce_sum).u8(i.has_gemm).u8(i.has_gemm_f16).u8(i.has_gemm_bf16).u8(i.has_dense).u8(i.has_dense_f16).u8(i.has_dense_bf16).u64(budget);
}

void get_device_info(ByteReader &r, DeviceInfo &i, uint64_t &budget) {
    i.id = sanitize_remote_text(r.str(), kDeviceTextMaxBytes);
    i.backend = sanitize_remote_text(r.str(), kDeviceTextMaxBytes);
    i.name = sanitize_remote_text(r.str(), kDeviceTextMaxBytes);
    const uint32_t t = r.u32();
    i.type = t <= static_cast<uint32_t>(DeviceType::other) ? static_cast<DeviceType>(t) : DeviceType::other;
    i.vendor_id = r.u32();
    i.device_id = r.u32();
    i.pci_address = sanitize_remote_text(r.str(kPciAddressMaxBytes), kPciAddressMaxBytes);
    i.driver = sanitize_remote_text(r.str(), kDeviceTextMaxBytes);
    i.api_version = sanitize_remote_text(r.str(), kDeviceTextMaxBytes);
    i.device_local_bytes = r.u64();
    i.is_software = r.u8() != 0;
    i.max_workgroup_size = r.u32();
    i.subgroup_size = r.u32();
    i.max_allocation_bytes = r.u64();
    i.max_kernel_buffer_bytes = r.u64();
    i.free_bytes_at_probe = r.u64();
    i.supports_fp64 = r.u8() != 0;
    i.supports_fp16 = r.u8() != 0;
    i.supports_int8 = r.u8() != 0;
    i.has_device_timer = r.u8() != 0;
    i.has_reduce_sum = r.u8() != 0;
    i.has_gemm = r.u8() != 0;
    i.has_gemm_f16 = r.u8() != 0;
    i.has_gemm_bf16 = r.u8() != 0;
    i.has_dense = r.u8() != 0;
    i.has_dense_f16 = r.u8() != 0;
    i.has_dense_bf16 = r.u8() != 0;
    budget = r.u64();
}

namespace {

/** @brief Primeiro byte imprimível que o texto da rede pode ter (espaço, 0x20). */
constexpr unsigned char kPrintableFirst = 0x20;
/** @brief Último byte imprimível que o texto da rede pode ter (`~`, 0x7E): 0x7F (DEL) e tudo de 0x80 em diante é trocado. */
constexpr unsigned char kPrintableLast = 0x7E;
/** @brief O que ocupa o lugar de uma sequência de bytes recusados. */
constexpr char kReplacement = '?';

} // namespace

std::string sanitize_remote_text(std::string_view text, std::size_t max_bytes) {
    std::string out;
    out.reserve(std::min(text.size(), max_bytes));
    bool in_refused_run = false;
    for (const char ch : text) {
        if (out.size() >= max_bytes)
            break;
        const auto b = static_cast<unsigned char>(ch);
        if (b >= kPrintableFirst && b <= kPrintableLast) {
            out.push_back(ch);
            in_refused_run = false;
        } else if (!in_refused_run) {
            out.push_back(kReplacement);
            in_refused_run = true;
        }
    }
    return out;
}

std::vector<uint8_t> error_payload(const Status &s) {
    ByteWriter w;
    w.u32(static_cast<uint32_t>(s.code())).str(s.message().substr(0, kErrorMessageMaxBytes));
    return std::move(w.data());
}

Status parse_error(std::span<const uint8_t> payload, std::string_view where) {
    ByteReader r(payload);
    const uint32_t code = r.u32();
    const std::string msg = r.str(kErrorMessageMaxBytes);
    if (!r.done())
        return Status(Errc::invalid_argument, std::format("{}: malformed error response", where));
    Errc e = Errc::backend_error;
    if (code > 0 && code <= static_cast<uint32_t>(Errc::internal))
        e = static_cast<Errc>(code);
    return Status(e, std::format("{}: {}", where, sanitize_remote_text(msg)));
}

} // namespace roda::transport
