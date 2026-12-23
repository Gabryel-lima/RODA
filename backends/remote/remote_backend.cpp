/**
 * @file remote_backend.cpp
 * @brief Backend `remote` (D-009): cada dispositivo de um servidor do RODA vira um ::roda::Device
 * local, e cada operação vira um pedido pela rede.
 * @details Uma conexão por backend, compartilhada pelos dispositivos dele e protegida por mutex
 * (um pedido por vez: o protocolo é pergunta e resposta). Cópias maiores que o limite de quadro do
 * servidor vão em pedaços. Rede caída ou prazo estourado **quebram a sessão**: todos os
 * dispositivos dela passam a devolver o mesmo erro, e o runtime os tira de circulação (D-008).
 * Erro do dispositivo do outro lado (out_of_memory, invalid_argument...) chega com o mesmo código.
 */
#include "roda/remote.hpp"

#include "roda/log.hpp"
#include "transport/wire.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <mutex>
#include <thread>
#include <vector>

namespace roda {

using transport::ByteReader;
using transport::ByteWriter;
using transport::Connection;
using transport::Frame;
using transport::MsgType;

namespace {

/** @brief Folga reservada em cada quadro de escrita/leitura para o cabeçalho do pedido, em bytes. */
constexpr std::size_t kChunkRoom = 64;

/** @brief Bytes de um texto. @param s Texto. @return Vista. */
std::span<const uint8_t> bytes_of(std::string_view s) {
    return {reinterpret_cast<const uint8_t *>(s.data()), s.size()};
}

/** @brief Concatena pedaços. @param parts Pedaços. @return Tudo junto. */
std::vector<uint8_t> concat(std::initializer_list<std::span<const uint8_t>> parts) {
    std::vector<uint8_t> out;
    for (auto p : parts)
        out.insert(out.end(), p.begin(), p.end());
    return out;
}

/** @brief Primeira espera entre tentativas de reconexão, em ms; dobra a cada falha até ::kReconnectBackoffMaxMs. */
constexpr int kReconnectBackoffInitialMs = 250;

/** @brief Maior espera entre tentativas de reconexão, em ms (4 s). */
constexpr int kReconnectBackoffMaxMs = 4000;

/** @brief Resposta de sucesso já separada. */
struct Reply {
    uint32_t generation = 0;         /**< Geração da sessão em que a resposta veio (sobe a cada reconexão). */
    std::optional<double> device_ms; /**< Tempo medido no dispositivo remoto. */
    std::vector<uint8_t> body;       /**< Resto do conteúdo (handle, dados, lista). */
};

/** @brief Conexão autenticada com um servidor. */
class Session {
public:
    /** @brief Guarda a configuração. @param cfg Configuração. */
    explicit Session(RemoteConfig cfg) : cfg_(std::move(cfg)), where_(std::format("{}:{}", cfg_.host, cfg_.port)) {}

    /** @brief Conecta e faz o aperto de mão. @return ok, ou unavailable/timeout com o motivo. */
    Status open();

    /**
     * @brief Um pedido e sua resposta.
     * @param type Tipo. @param head Conteúdo. @param extra Dados colados ao fim (escrita).
     * @param generations Geração de cada buffer que o pedido cita (vazio = nenhum); se alguma não é a atual (houve reconexão), o pedido nem sai: device_lost.
     * @param reconnect false = com a sessão quebrada, devolve o erro na hora, sem tentar reconectar (a liberação de buffer usa isto).
     * @return A resposta; erro remoto vem com o código dele; erro de rede quebra a sessão (e, com ::RemoteConfig::reconnect_window_ms, a próxima chamada reconecta).
     */
    Result<Reply> call(MsgType type, std::span<const uint8_t> head, std::span<const uint8_t> extra = {},
                       std::span<const uint32_t> generations = {}, bool reconnect = true);

    /** @brief Maior pedaço de dados por quadro, em bytes. @return Bytes. */
    std::size_t chunk() const noexcept { return max_payload_ > kChunkRoom ? max_payload_ - kChunkRoom : 1; }

    /** @brief Esta sessão reconecta depois de uma queda? @return true se ::RemoteConfig::reconnect_window_ms > 0. */
    bool reconnects() const noexcept { return cfg_.reconnect_window_ms > 0; }

    /** @brief Geração atual: começa em 1 e sobe a cada reconexão. @return A geração. */
    uint32_t generation() const noexcept { return generation_.load(); }

    /** @brief "host:porta". @return Texto. */
    const std::string &where() const noexcept { return where_; }

    /** @brief Configuração. @return Referência. */
    const RemoteConfig &cfg() const noexcept { return cfg_; }

private:
    RemoteConfig cfg_;          /**< Configuração. */
    std::string where_;         /**< "host:porta" para mensagens. */
    std::mutex m_;              /**< Um pedido por vez. */
    Connection conn_;           /**< A conexão. */
    uint32_t next_id_ = 1;      /**< Próximo id de pedido. */
    uint32_t max_payload_ = 0;  /**< Limite de quadro anunciado pelo servidor. */
    Status broken_;             /**< Erro que quebrou a sessão; ok enquanto funciona. */
    std::atomic<uint32_t> generation_{1}; /**< Geração da sessão (sobe a cada reconexão); os handles dos buffers só valem na geração em que nasceram. */
    std::chrono::steady_clock::time_point lost_at_{}; /**< Quando a sessão quebrou (dentro de m_). */
    bool window_over_ = false;  /**< A janela de reconexão desta queda acabou sem sucesso: não tenta mais (dentro de m_). */

    /**
     * @brief Tenta reconectar com recuo até o fim da janela contada da queda; sobe a geração se conseguir. Chamada com `m_` em mãos.
     * @return true se reconectou (a sessão voltou a funcionar); false se a janela acabou.
     */
    bool reopen_locked();
};

Status Session::open() {
    if (cfg_.key.size() != transport::kKeyBytes)
        return Status(Errc::invalid_argument, std::format("{}: key of {} bytes (expected 32)", where_, cfg_.key.size()));
    auto c = Connection::connect_to(cfg_.host, cfg_.port, cfg_.timeout_ms);
    if (!c.is_ok())
        return c.status();
    conn_ = std::move(c).value();
    const std::span<const uint8_t> key(cfg_.key);
    uint8_t nonce_c[transport::kNonceBytes];
    if (!transport::random_bytes(nonce_c))
        return Status(Errc::unavailable, "no source of random bytes");
    ByteWriter hello;
    hello.u32(transport::kProtocolVersion).bytes(nonce_c);
    if (Status s = conn_.send(MsgType::hello, 0, hello.data(), {}, cfg_.timeout_ms); !s.is_ok())
        return Status(Errc::unavailable, std::format("{}: {}", where_, s.message()));
    auto ch = conn_.recv(transport::kHandshakeMaxPayload, cfg_.timeout_ms);
    if (!ch.is_ok())
        return Status(ch.status().code() == Errc::timeout ? Errc::timeout : Errc::unavailable,
                      std::format("{}: handshake: {}", where_, ch.status().message()));
    if (ch.value().type == MsgType::error)
        return Status(Errc::unavailable, transport::parse_error(ch.value().payload, where_).message());
    if (ch.value().type != MsgType::challenge)
        return Status(Errc::unavailable, std::format("{}: handshake out of order", where_));
    ByteReader r(ch.value().payload);
    const auto nonce_s = r.bytes(transport::kNonceBytes);
    max_payload_ = r.u32();
    const auto proof_s = r.bytes(32);
    if (!r.done() || max_payload_ < kMinMaxPayload || max_payload_ > kMaxMaxPayload)
        return Status(Errc::unavailable, std::format("{}: malformed challenge", where_));
    const auto want = transport::hmac_sha256(key, concat({bytes_of("roda-server"), nonce_c, nonce_s}));
    if (!transport::equal_constant_time(proof_s, want))
        return Status(Errc::unavailable,
                      std::format("{}: the server did not prove it has the same key (different key or fake server)", where_));
    const auto proof_c = transport::hmac_sha256(key, concat({bytes_of("roda-client"), nonce_s, nonce_c}));
    if (Status s = conn_.send(MsgType::auth, 0, proof_c, {}, cfg_.timeout_ms); !s.is_ok())
        return Status(Errc::unavailable, std::format("{}: {}", where_, s.message()));
    const auto c2s = transport::hmac_sha256(key, concat({bytes_of("roda-c2s"), nonce_c, nonce_s}));
    const auto s2c = transport::hmac_sha256(key, concat({bytes_of("roda-s2c"), nonce_c, nonce_s}));
    // O servidor já liga a sessão antes do auth_ok; um "error" sem HMAC aqui seria rejeitado,
    // então a recusa de chave aparece como conexão fechada.
    conn_.start_session(c2s, s2c);
    auto ok = conn_.recv(transport::kHandshakeMaxPayload, cfg_.timeout_ms);
    if (!ok.is_ok() || ok.value().type != MsgType::auth_ok)
        return Status(Errc::unavailable, std::format("{}: authentication refused by the server (different key?)", where_));
    return Status::ok();
}

bool Session::reopen_locked() {
    if (window_over_)
        return false;
    const auto deadline = lost_at_ + std::chrono::milliseconds(cfg_.reconnect_window_ms);
    auto wait = std::chrono::milliseconds(kReconnectBackoffInitialMs);
    for (;;) {
        if (Status s = open(); s.is_ok()) {
            generation_.fetch_add(1);
            broken_ = Status::ok();
            next_id_ = 1;
            log(LogLevel::warn, "{}: reconnected (generation {}); buffers from before are gone", where_, generation_.load());
            return true;
        }
        if (std::chrono::steady_clock::now() + wait >= deadline) {
            window_over_ = true;
            log(LogLevel::error, "{}: could not reconnect within {} ms; the device stays lost", where_, cfg_.reconnect_window_ms);
            return false;
        }
        std::this_thread::sleep_for(wait);
        wait = std::min(wait * 2, std::chrono::milliseconds(kReconnectBackoffMaxMs));
    }
}

Result<Reply> Session::call(MsgType type, std::span<const uint8_t> head, std::span<const uint8_t> extra, std::span<const uint32_t> generations,
                            bool reconnect) {
    std::lock_guard lock(m_);
    if (!broken_.is_ok() && !(reconnect && cfg_.reconnect_window_ms > 0 && reopen_locked()))
        return broken_;
    for (uint32_t g : generations)
        if (g != generation_.load())
            return Status(Errc::device_lost, std::format("{}: the buffer was lost with the connection (it was created before a reconnect)", where_));
    const uint32_t id = next_id_++;
    auto lose = [&](const Status &s) -> Result<Reply> {
        broken_ = Status(s.code() == Errc::timeout ? Errc::timeout : Errc::device_lost,
                         std::format("{}: session lost: {}", where_, s.message()));
        lost_at_ = std::chrono::steady_clock::now();
        window_over_ = false;
        conn_.shutdown();
        log(LogLevel::error, "{}", broken_.message());
        return broken_;
    };
    if (Status s = conn_.send(type, id, head, extra, cfg_.timeout_ms); !s.is_ok())
        return lose(s);
    auto fr = conn_.recv(max_payload_ + static_cast<uint32_t>(kChunkRoom), cfg_.timeout_ms);
    if (!fr.is_ok())
        return lose(fr.status());
    Frame &f = fr.value();
    if (f.request_id != id)
        return lose(Status(Errc::invalid_argument, std::format("response {} for request {}", f.request_id, id)));
    if (f.type == MsgType::error)
        return transport::parse_error(f.payload, std::format("remote {}", where_));
    Reply rep;
    rep.generation = generation_.load();
    if (f.type == MsgType::devices) {
        rep.body = std::move(f.payload);
        return rep;
    }
    if (f.type != MsgType::ok || f.payload.size() < 9)
        return lose(Status(Errc::invalid_argument, "malformed response"));
    ByteReader r(f.payload);
    const bool has = r.u8() != 0;
    const double ms = r.f64();
    if (has)
        rep.device_ms = ms;
    auto rest = r.rest();
    rep.body.assign(rest.begin(), rest.end());
    return rep;
}

class RemoteDevice;

/** @brief Buffer do outro lado, identificado por um handle da conexão. */
class RemoteBuffer final : public Buffer {
public:
    /** @brief Cria. @param dev Dono. @param bytes Tamanho. @param h Handle no servidor. @param s Sessão. */
    RemoteBuffer(Device *dev, std::size_t bytes, uint64_t h, std::shared_ptr<Session> s, uint32_t gen)
        : Buffer(dev, bytes), handle(h), generation(gen), session_(std::move(s)) {}
    /** @brief Pede ao servidor para liberar; com a sessão perdida, o servidor já liberou ao cair. */
    ~RemoteBuffer() override {
        ByteWriter w;
        w.u64(handle);
        // Sem reconectar (um destrutor não espera a janela) e só na geração em que o buffer nasceu: depois de uma reconexão o servidor já o soltou.
        const uint32_t gens[] = {generation};
        (void)session_->call(MsgType::free_buffer, w.data(), {}, gens, false);
    }
    /** @brief O handle só vale na geração em que nasceu: uma reconexão o mata (D-074). @return true se a sessão já passou para outra geração. */
    bool lost() const noexcept override { return generation != session_->generation(); }
    uint64_t handle;     /**< Handle no servidor. */
    uint32_t generation; /**< Geração da sessão em que o handle nasceu; só vale nela. */

private:
    std::shared_ptr<Session> session_; /**< Sessão (mantida viva pelo buffer). */
};

/** @brief Um dispositivo do servidor. */
class RemoteDevice final : public Device {
public:
    /** @brief Cria. @param info Descrição local. @param budget Orçamento do servidor. @param s Sessão. @param idx Índice no servidor. */
    RemoteDevice(DeviceInfo info, uint64_t budget, std::shared_ptr<Session> s, uint32_t idx)
        : Device(std::move(info), budget), s_(std::move(s)), idx_(idx) {}

    /** @brief A sessão com o servidor. @return Referência (vive enquanto o dispositivo). */
    Session &session() const noexcept { return *s_; }
    /** @brief Índice deste dispositivo no servidor. @return O índice. */
    uint32_t index() const noexcept { return idx_; }

    bool recoverable() const noexcept override { return s_->reconnects(); }

    /** @brief Um `ping`: com a sessão quebrada, a chamada reconecta (com recuo, até o fim da janela); sem janela, devolve o erro da queda. */
    Status try_recover() override {
        auto r = s_->call(MsgType::ping, {});
        return r.is_ok() ? Status::ok() : r.status();
    }

protected:
    Result<std::unique_ptr<Buffer>> do_create_buffer(std::size_t bytes) override {
        ByteWriter w;
        w.u32(idx_).u64(bytes);
        auto r = s_->call(MsgType::create_buffer, w.data());
        if (!r.is_ok())
            return r.status();
        ByteReader br(r.value().body);
        const uint64_t h = br.u64();
        if (!br.done())
            return Status(Errc::backend_error, "malformed create_buffer response");
        return std::unique_ptr<Buffer>(new RemoteBuffer(this, bytes, h, s_, r.value().generation));
    }

    Status do_write(Buffer &dst, std::size_t offset, std::span<const std::byte> src) override {
        const uint64_t h = static_cast<RemoteBuffer &>(dst).handle;
        const uint32_t gens[] = {static_cast<RemoteBuffer &>(dst).generation};
        double ms = 0.0;
        bool timed = true;
        for (std::size_t done = 0; done < src.size();) {
            const std::size_t n = std::min(s_->chunk(), src.size() - done);
            ByteWriter w;
            w.u64(h).u64(offset + done);
            auto r = s_->call(MsgType::write, w.data(), std::span(reinterpret_cast<const uint8_t *>(src.data()) + done, n), gens);
            if (!r.is_ok())
                return r.status();
            timed = timed && r.value().device_ms;
            ms += r.value().device_ms.value_or(0.0);
            done += n;
        }
        set_last_device_time(timed ? std::optional<double>(ms) : std::nullopt);
        return Status::ok();
    }

    Status do_read(const Buffer &src, std::size_t offset, std::span<std::byte> dst) override {
        const uint64_t h = static_cast<const RemoteBuffer &>(src).handle;
        const uint32_t gens[] = {static_cast<const RemoteBuffer &>(src).generation};
        double ms = 0.0;
        bool timed = true;
        for (std::size_t done = 0; done < dst.size();) {
            const std::size_t n = std::min(s_->chunk(), dst.size() - done);
            ByteWriter w;
            w.u64(h).u64(offset + done).u64(n);
            auto r = s_->call(MsgType::read, w.data(), {}, gens);
            if (!r.is_ok())
                return r.status();
            if (r.value().body.size() != n)
                return Status(Errc::backend_error, "remote read with wrong size");
            std::memcpy(dst.data() + done, r.value().body.data(), n);
            timed = timed && r.value().device_ms;
            ms += r.value().device_ms.value_or(0.0);
            done += n;
        }
        set_last_device_time(timed ? std::optional<double>(ms) : std::nullopt);
        return Status::ok();
    }

    Status do_saxpy(float a, const Buffer &x, Buffer &y, std::size_t n) override {
        ByteWriter w;
        w.f32(a).u64(static_cast<const RemoteBuffer &>(x).handle).u64(static_cast<RemoteBuffer &>(y).handle).u64(n);
        return simple(MsgType::saxpy, w, {&x, &y});
    }

    Status do_reduce_sum(const Buffer &x, std::size_t n, Buffer &out) override {
        ByteWriter w;
        w.u64(static_cast<const RemoteBuffer &>(x).handle).u64(static_cast<RemoteBuffer &>(out).handle).u64(n);
        return simple(MsgType::reduce_sum, w, {&x, &out});
    }

    Status do_gemm(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, Buffer &c) override {
        ByteWriter w;
        w.u64(static_cast<const RemoteBuffer &>(a).handle).u64(static_cast<const RemoteBuffer &>(b).handle);
        w.u64(static_cast<RemoteBuffer &>(c).handle).u64(m).u64(n).u64(k);
        return simple(MsgType::gemm, w, {&a, &b, &c});
    }

    Status do_gemm_dtype(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b,
                         Buffer &c) override {
        ByteWriter w;
        w.u8(static_cast<uint8_t>(dtype));
        w.u64(static_cast<const RemoteBuffer &>(a).handle).u64(static_cast<const RemoteBuffer &>(b).handle);
        w.u64(static_cast<RemoteBuffer &>(c).handle).u64(m).u64(n).u64(k);
        return simple(MsgType::gemm_dtype, w, {&a, &b, &c});
    }

    Status do_dense(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, const Buffer *bias,
                    Activation act, Buffer &c) override {
        ByteWriter w;
        w.u8(static_cast<uint8_t>(act));
        w.u64(static_cast<const RemoteBuffer &>(a).handle).u64(static_cast<const RemoteBuffer &>(b).handle);
        w.u64(bias != nullptr ? static_cast<const RemoteBuffer &>(*bias).handle : transport::kNoBufferHandle);
        w.u64(static_cast<RemoteBuffer &>(c).handle).u64(m).u64(n).u64(k);
        return simple(MsgType::dense, w, {&a, &b, bias, &c});
    }

    Status do_dense_dtype(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, const Buffer *bias,
                          Activation act, Buffer &c) override {
        ByteWriter w;
        w.u8(static_cast<uint8_t>(dtype)).u8(static_cast<uint8_t>(act));
        w.u64(static_cast<const RemoteBuffer &>(a).handle).u64(static_cast<const RemoteBuffer &>(b).handle);
        w.u64(bias != nullptr ? static_cast<const RemoteBuffer &>(*bias).handle : transport::kNoBufferHandle);
        w.u64(static_cast<RemoteBuffer &>(c).handle).u64(m).u64(n).u64(k);
        return simple(MsgType::dense_dtype, w, {&a, &b, bias, &c});
    }

    Status do_copy(const Buffer &src, std::size_t so, Buffer &dst, std::size_t d_off, std::size_t bytes) override {
        ByteWriter w;
        w.u64(static_cast<const RemoteBuffer &>(src).handle).u64(so);
        w.u64(static_cast<RemoteBuffer &>(dst).handle).u64(d_off).u64(bytes);
        return simple(MsgType::copy, w, {&src, &dst});
    }

    Status do_fill(Buffer &dst, std::size_t offset, std::size_t bytes, uint32_t pattern) override {
        ByteWriter w;
        w.u64(static_cast<RemoteBuffer &>(dst).handle).u64(offset).u64(bytes).u32(pattern);
        return simple(MsgType::fill, w, {&dst}); 
    }

private:
    /** @brief Pedido sem dados de volta; guarda o tempo do dispositivo. @param t Tipo. @param w Conteúdo. @return Resultado. */
    Status simple(MsgType t, ByteWriter &w, std::initializer_list<const Buffer *> bufs) {
        std::vector<uint32_t> gens;
        for (const Buffer *b : bufs)
            if (b != nullptr)
                gens.push_back(static_cast<const RemoteBuffer *>(b)->generation);
        auto r = s_->call(t, w.data(), {}, gens);
        if (!r.is_ok())
            return r.status();
        set_last_device_time(r.value().device_ms);
        return Status::ok();
    }

    std::shared_ptr<Session> s_; /**< Sessão compartilhada com os outros dispositivos do servidor. */
    uint32_t idx_;               /**< Índice do dispositivo no servidor. */
};

/** @brief O backend: conecta no probe e lista os dispositivos do servidor. */
class RemoteBackend final : public Backend {
public:
    /** @brief Guarda a configuração. @param cfg Configuração. */
    explicit RemoteBackend(RemoteConfig cfg) : cfg_(std::move(cfg)) {}
    std::string_view name() const noexcept override { return cfg_.name; }

    Result<std::vector<std::unique_ptr<Device>>> probe() override {
        skipped_.clear();
        auto s = std::make_shared<Session>(cfg_);
        if (Status st = s->open(); !st.is_ok())
            return Status(Errc::unavailable, st.message());
        auto r = s->call(MsgType::list_devices, {});
        if (!r.is_ok())
            return Status(Errc::unavailable, r.status().message());
        ByteReader br(r.value().body);
        const uint32_t n = br.u32();
        std::vector<std::unique_ptr<Device>> out;
        for (uint32_t i = 0; i < n && br.ok(); ++i) {
            DeviceInfo info;
            uint64_t budget = 0;
            transport::get_device_info(br, info, budget);
            if (!br.ok())
                break;
            const std::string remote_id = info.id;
            info.id = std::format("{}:{}", cfg_.name, i);
            info.backend = cfg_.name;
            info.name = std::format("{}/{} {}", s->where(), remote_id, info.name);
            out.push_back(std::make_unique<RemoteDevice>(std::move(info), budget, s, i));
        }
        if (!br.done())
            return Status(Errc::unavailable, std::format("{}: malformed device list", s->where()));
        return out;
    }

private:
    RemoteConfig cfg_; /**< Configuração. */
};

} // namespace

std::unique_ptr<Backend> make_remote_backend(RemoteConfig cfg) { return std::make_unique<RemoteBackend>(std::move(cfg)); }

namespace {

/** @brief O dispositivo remoto por trás de um ::roda::Device, ou NULL. @param d Dispositivo. @return Ponteiro, ou NULL se não é de um backend remoto. */
RemoteDevice *as_remote(Device &d) { return dynamic_cast<RemoteDevice *>(&d); }

/** @brief Erro padrão de "não é remoto". @return O Status. */
Status not_remote() { return Status(Errc::not_supported, "this is not a remote device"); }

/** @brief Um número vindo do servidor serve? (finito e >= 0: um servidor com defeito ou hostil não põe NaN nem negativo no plano). @param v O número. @return true se serve. */
bool sane(double v) { return std::isfinite(v) && v >= 0.0; }

} // namespace

Result<RemoteMeasure> remote_measure_device(Device &d) {
    RemoteDevice *rd = as_remote(d);
    if (rd == nullptr)
        return not_remote();
    ByteWriter w;
    w.u32(rd->index());
    auto r = rd->session().call(MsgType::measure_device, w.data());
    if (!r.is_ok())
        return r.status();
    ByteReader br(r.value().body);
    RemoteMeasure m;
    m.gflops = br.f64();
    m.h2d_bytes_per_s = br.f64();
    if (!br.done() || !sane(m.gflops) || !sane(m.h2d_bytes_per_s))
        return Status(Errc::backend_error, "malformed measure_device response");
    return m;
}

Result<double> remote_disk_read(Device &d, const std::string &model_name) {
    RemoteDevice *rd = as_remote(d);
    if (rd == nullptr)
        return not_remote();
    if (!transport::valid_model_name(model_name))
        return Status(Errc::invalid_argument, "model name must be 1 to 64 characters of A-Z a-z 0-9 . _ - and not start with a dot");
    ByteWriter w;
    w.str(model_name);
    auto r = rd->session().call(MsgType::model_disk_read, w.data());
    if (!r.is_ok())
        return r.status();
    ByteReader br(r.value().body);
    const double v = br.f64();
    if (!br.done() || !sane(v))
        return Status(Errc::backend_error, "malformed model_disk_read response");
    return v;
}

bool is_valid_model_name(std::string_view name) noexcept { return transport::valid_model_name(name); }

Result<RemoteModelStat> remote_model_stat(Device &d, const std::string &model_name) {
    RemoteDevice *rd = as_remote(d);
    if (rd == nullptr)
        return not_remote();
    if (!transport::valid_model_name(model_name))
        return Status(Errc::invalid_argument, "model name must be 1 to 64 characters of A-Z a-z 0-9 . _ - and not start with a dot");
    ByteWriter w;
    w.str(model_name);
    auto r = rd->session().call(MsgType::model_stat, w.data());
    if (!r.is_ok())
        return r.status();
    ByteReader br(r.value().body);
    const uint8_t exists = br.u8();
    RemoteModelStat out;
    out.size = br.u64();
    if (!br.done() || exists > 1 || (exists == 0 && out.size != 0))
        return Status(Errc::backend_error, "malformed model_stat response");
    out.exists = exists == 1;
    return out;
}

Status remote_put_model(Device &d, const std::string &local_path, const std::string &remote_name, const PutProgress &progress, bool resume, uint64_t *resumed_from) {
    if (resumed_from != nullptr)
        *resumed_from = 0;
    RemoteDevice *rd = as_remote(d);
    if (rd == nullptr)
        return not_remote();
    if (!transport::valid_model_name(remote_name))
        return Status(Errc::invalid_argument, "model name must be 1 to 64 characters of A-Z a-z 0-9 . _ - and not start with a dot");
    std::error_code ec;
    if (!std::filesystem::is_regular_file(local_path, ec))
        return Status(Errc::invalid_argument, std::format("'{}' is not a regular file", local_path));
    const uint64_t size = std::filesystem::file_size(local_path, ec);
    if (ec || size == 0)
        return Status(Errc::invalid_argument, std::format("'{}' is empty or unreadable", local_path));
    std::ifstream in(local_path, std::ios::binary);
    if (!in)
        return Status(Errc::unavailable, std::format("cannot open '{}' for reading", local_path));
    Session &s = rd->session();
    transport::Sha256 hash;
    std::vector<char> block(s.chunk());
    uint64_t sent = 0;
    bool opened = false; // o servidor já tem um envio aberto nesta conexão (aberto pelo resume)
    // Retomada: o servidor diz quantos bytes tem e a soma deles; só vale se for o mesmo começo do arquivo local.
    if (resume) {
        ByteWriter ask;
        ask.str(remote_name).u64(size);
        auto r = s.call(MsgType::model_put_resume, ask.data());
        if (!r.is_ok())
            return r.status();
        ByteReader br(r.value().body);
        const uint64_t have = br.u64();
        const auto theirs = br.bytes(transport::Digest{}.size());
        if (!br.done() || have > size)
            return Status(Errc::backend_error, "malformed model_put_resume response");
        if (have > 0) {
            uint64_t read_n = 0; // o estado de `hash` segue para a soma final
            while (read_n < have) {
                const std::size_t want = static_cast<std::size_t>(std::min<uint64_t>(block.size(), have - read_n));
                in.read(block.data(), static_cast<std::streamsize>(want));
                if (static_cast<std::size_t>(in.gcount()) != want) {
                    (void)s.call(MsgType::model_put_abort, {});
                    return Status(Errc::unavailable, std::format("'{}' changed while it was being read", local_path));
                }
                hash.update(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(block.data()), want));
                read_n += want;
            }
            transport::Sha256 copy = hash;
            if (transport::equal_constant_time(copy.final(), theirs)) {
                opened = true;
                sent = have;
                if (resumed_from != nullptr)
                    *resumed_from = have;
                if (progress)
                    progress(sent, size);
            } else { // não é o mesmo arquivo: recomeça (o begin apaga o parcial)
                in.clear();
                in.seekg(0);
                hash = transport::Sha256();
                (void)s.call(MsgType::model_put_abort, {});
            }
        } else {
            opened = true; // sem parcial: o resume já abriu um envio novo, do zero
        }
    }
    if (!opened) {
        ByteWriter begin;
        begin.str(remote_name).u64(size);
        if (auto r = s.call(MsgType::model_put_begin, begin.data()); !r.is_ok())
            return r.status();
    }
    // Erro do lado do cliente cancela o parcial; erro de rede o mantém para a próxima retomada.
    auto cancel = [&](Status st) {
        (void)s.call(MsgType::model_put_abort, {});
        return st;
    };
    while (sent < size) {
        const std::size_t want = static_cast<std::size_t>(std::min<uint64_t>(block.size(), size - sent));
        in.read(block.data(), static_cast<std::streamsize>(want));
        if (static_cast<std::size_t>(in.gcount()) != want)
            return cancel(Status(Errc::unavailable, std::format("'{}' changed while it was being read", local_path)));
        const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t *>(block.data()), want);
        hash.update(bytes);
        ByteWriter head;
        head.u64(sent);
        if (auto r = s.call(MsgType::model_put_chunk, head.data(), bytes); !r.is_ok())
            return r.status();
        sent += want;
        if (progress)
            progress(sent, size);
    }
    ByteWriter end;
    const transport::Digest sum = hash.final();
    end.bytes(sum);
    auto r = s.call(MsgType::model_put_end, end.data());
    if (!r.is_ok())
        return r.status();
    ByteReader br(r.value().body);
    if (br.u64() != size || !br.done())
        return cancel(Status(Errc::backend_error, "malformed model_put_end response"));
    return Status::ok();
}

// A chave serve ao cliente e ao servidor; mora aqui porque o cliente existe em todo sistema (o servidor, só no Linux; D-036).
Result<std::vector<uint8_t>> load_key(const std::string &path) { return transport::load_key_file(path); }

Status create_key_file(const std::string &path) { return transport::write_new_key_file(path); }

} // namespace roda
