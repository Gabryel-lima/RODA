/**
 * @file capi.cpp
 * @brief Implementação da API em C (`roda_c.h`): embrulha ::roda::Registry, ::roda::Runtime e ::roda::matmul
 * sem deixar exceção nem tipo de C++ atravessar a fronteira (D-021).
 */
#include "roda/roda_c.h"

#include "roda/matmul.hpp"
#include "roda/registry.hpp"
#include "roda/remote.hpp"
#include "roda/runtime.hpp"
#include "roda/version.hpp"

#include <cstring>
#include <format>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <vector>

/** @brief O contexto por trás de ::roda_ctx. */
struct roda_ctx {
    std::mutex mutex;                         /**< Serializa as chamadas sobre o contexto. */
    roda::Registry registry = roda::Registry::with_default_backends(); /**< Backends e, depois de roda_start, os dispositivos. */
    std::optional<roda::Runtime> runtime;     /**< Vazio até roda_start; destruído antes do registro. */
    std::size_t remotes = 0;                  /**< Servidores acrescentados (dá o nome "remote", "remote1"...). */
    std::vector<roda::MatmulShare> shares;    /**< Relatório da última chamada bem-sucedida. */
    std::string error;                        /**< Explicação do último erro; vazia depois de um sucesso. */
};

namespace {

/** @brief Menor prazo aceito em ::roda_add_remote, em milissegundos (o mesmo do `--remote-timeout-ms` da CLI). */
constexpr int kMinTimeoutMs = 500;
/** @brief Maior prazo aceito em ::roda_add_remote, em milissegundos (10 minutos). */
constexpr int kMaxTimeoutMs = 600000;
/** @brief Tentativas por bloco quando ::roda_matmul_opts::max_attempts é 0. */
constexpr unsigned kDefaultAttempts = 2;

/**
 * @brief Guarda um erro no contexto e devolve o código.
 * @param ctx Contexto (já com o mutex tomado).
 * @param s O erro.
 * @return O código de `s` como inteiro da API em C.
 */
int fail(roda_ctx &ctx, const roda::Status &s) {
    ctx.error = s.message();
    return static_cast<int>(s.code());
}

/**
 * @brief Copia um texto para um campo de tamanho fixo, cortando se não couber e sempre terminando em zero.
 * @param dst Campo de ::RODA_TEXT_MAX bytes.
 * @param src Texto de origem.
 */
void copy_text(char (&dst)[RODA_TEXT_MAX], const std::string &src) {
    const std::size_t n = src.size() < RODA_TEXT_MAX - 1 ? src.size() : RODA_TEXT_MAX - 1;
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

/**
 * @brief Converte as opções da API em C para ::roda::MatmulOptions.
 * @param opts Opções do chamador; NULL = padrão.
 * @param out Recebe as opções convertidas.
 * @return ok, ou `invalid_argument` com `only` NULL e `only_count` > 0, um id NULL, ou tentativas fora de 0 a 16.
 */
roda::Status convert_opts(const roda_matmul_opts *opts, roda::MatmulOptions &out) {
    out = roda::MatmulOptions{};
    out.max_attempts = kDefaultAttempts;
    if (opts == nullptr)
        return roda::Status::ok();
    if (opts->max_attempts > roda::kMaxTaskAttempts)
        return roda::Status(roda::Errc::invalid_argument, std::format("max_attempts {} fora de 0 a {}", opts->max_attempts,
                                                                      roda::kMaxTaskAttempts));
    if (opts->max_attempts != 0)
        out.max_attempts = opts->max_attempts;
    out.parts = opts->parts;
    out.allow_software = opts->gpu_only == 0;
    if (opts->only_count != 0) {
        if (opts->only == nullptr)
            return roda::Status(roda::Errc::invalid_argument, "only é NULL com only_count > 0");
        for (uint32_t i = 0; i < opts->only_count; ++i) {
            if (opts->only[i] == nullptr)
                return roda::Status(roda::Errc::invalid_argument, std::format("only[{}] é NULL", i));
            out.only.emplace_back(opts->only[i]);
        }
    }
    return roda::Status::ok();
}

/**
 * @brief Roda o corpo de uma função da API com o mutex do contexto, convertendo exceções em códigos.
 * @param ctx Contexto (NULL devolve RODA_INVALID_ARGUMENT).
 * @param body Função que recebe o contexto travado e devolve o código.
 * @return O código de `body`, RODA_OUT_OF_MEMORY em `std::bad_alloc` ou RODA_INTERNAL em outra exceção.
 */
template <class F>
int guarded(roda_ctx *ctx, F &&body) noexcept {
    if (ctx == nullptr)
        return RODA_INVALID_ARGUMENT;
    try {
        std::lock_guard lock(ctx->mutex);
        return body(*ctx);
    } catch (const std::bad_alloc &) {
        return RODA_OUT_OF_MEMORY;
    } catch (...) {
        return RODA_INTERNAL;
    }
}

/**
 * @brief Parte comum de ::roda_matmul e ::roda_bmm: confere o contexto e os ponteiros e guarda o relatório.
 * @param ctx Contexto travado.
 * @param a Entrada A do chamador.
 * @param b Entrada B do chamador.
 * @param c Saída do chamador.
 * @param opts Opções da API em C.
 * @param call Função que recebe as opções convertidas e faz a chamada de C++.
 * @return O código da API em C.
 */
template <class F>
int run_matmul(roda_ctx &ctx, const void *a, const void *b, const void *c, const roda_matmul_opts *opts, F &&call) {
    ctx.shares.clear();
    if (!ctx.runtime)
        return fail(ctx, roda::Status(roda::Errc::unavailable, "contexto não iniciado: chame roda_start antes"));
    if (a == nullptr || b == nullptr || c == nullptr)
        return fail(ctx, roda::Status(roda::Errc::invalid_argument, "a, b e c não podem ser NULL"));
    roda::MatmulOptions mo;
    if (roda::Status s = convert_opts(opts, mo); !s.is_ok())
        return fail(ctx, s);
    auto r = call(mo);
    if (!r.is_ok())
        return fail(ctx, r.status());
    ctx.shares = std::move(r.value());
    ctx.error.clear();
    return RODA_OK;
}

} // namespace

extern "C" {

const char *roda_version(void) {
    return roda::kVersion.data(); // literal: termina em zero
}

const char *roda_status_name(int status) {
    if (status < 0 || status > RODA_INTERNAL)
        return "unknown";
    return roda::errc_name(static_cast<roda::Errc>(status)).data(); // literais
}

roda_ctx *roda_create(void) {
    try {
        return new roda_ctx();
    } catch (...) {
        return nullptr;
    }
}

int roda_add_remote(roda_ctx *ctx, const char *host, uint16_t port, const char *key_file, int timeout_ms) {
    return guarded(ctx, [&](roda_ctx &c) {
        if (c.runtime)
            return fail(c, roda::Status(roda::Errc::invalid_argument, "roda_add_remote só vale antes de roda_start"));
        if (host == nullptr || *host == '\0' || port == 0 || key_file == nullptr)
            return fail(c, roda::Status(roda::Errc::invalid_argument, "host, porta (1 a 65535) e arquivo da chave são obrigatórios"));
        if (timeout_ms != 0 && (timeout_ms < kMinTimeoutMs || timeout_ms > kMaxTimeoutMs))
            return fail(c, roda::Status(roda::Errc::invalid_argument,
                                        std::format("timeout_ms {} fora de {} a {} (0 = padrão)", timeout_ms, kMinTimeoutMs, kMaxTimeoutMs)));
        auto key = roda::load_key(key_file);
        if (!key.is_ok())
            return fail(c, key.status());
        roda::RemoteConfig rc;
        rc.name = c.remotes == 0 ? "remote" : std::format("remote{}", c.remotes);
        rc.host = host;
        rc.port = port;
        rc.key = std::move(key.value());
        if (timeout_ms != 0)
            rc.timeout_ms = timeout_ms;
        c.registry.add(roda::make_remote_backend(std::move(rc)));
        ++c.remotes;
        c.error.clear();
        return static_cast<int>(RODA_OK);
    });
}

int roda_start(roda_ctx *ctx) {
    return guarded(ctx, [](roda_ctx &c) {
        if (c.runtime)
            return fail(c, roda::Status(roda::Errc::invalid_argument, "roda_start já foi chamado neste contexto"));
        c.registry.probe();
        if (c.registry.devices().empty())
            return fail(c, roda::Status(roda::Errc::unavailable, "nenhum dispositivo foi aberto"));
        c.runtime.emplace(c.registry);
        c.error.clear();
        return static_cast<int>(RODA_OK);
    });
}

size_t roda_device_count(const roda_ctx *ctx) {
    if (ctx == nullptr || !ctx->runtime)
        return 0;
    return ctx->registry.devices().size();
}

int roda_device_get(const roda_ctx *ctx, size_t index, roda_device_desc *out) {
    if (ctx == nullptr || out == nullptr || !ctx->runtime)
        return RODA_INVALID_ARGUMENT;
    const std::vector<roda::Device *> devs = ctx->registry.devices();
    if (index >= devs.size())
        return RODA_INVALID_ARGUMENT;
    const roda::DeviceInfo &i = devs[index]->info();
    copy_text(out->id, i.id);
    copy_text(out->name, i.name);
    copy_text(out->backend, i.backend);
    copy_text(out->driver, i.driver);
    out->is_software = (i.is_software || i.type == roda::DeviceType::cpu) ? 1 : 0;
    out->has_gemm = i.has_gemm ? 1 : 0;
    out->has_gemm_f16 = i.has_gemm_f16 ? 1 : 0;
    out->has_gemm_bf16 = i.has_gemm_bf16 ? 1 : 0;
    out->memory_bytes = i.device_local_bytes;
    out->budget_bytes = devs[index]->memory_budget();
    return RODA_OK;
}

int roda_matmul(roda_ctx *ctx, size_t m, size_t n, size_t k, const float *a, const float *b, float *c,
                const roda_matmul_opts *opts) {
    return roda_matmul_t(ctx, RODA_F32, m, n, k, a, b, c, opts);
}

int roda_matmul_t(roda_ctx *ctx, roda_dtype dtype, size_t m, size_t n, size_t k, const void *a, const void *b, void *c,
                  const roda_matmul_opts *opts) {
    return guarded(ctx, [&](roda_ctx &x) {
        return run_matmul(x, a, b, c, opts, [&](const roda::MatmulOptions &mo) {
            if (static_cast<int>(dtype) < 0 || static_cast<int>(dtype) >= roda::kDTypeCount) // o inteiro inteiro: 256 não pode virar 0
                return roda::Result<std::vector<roda::MatmulShare>>(roda::Status(
                    roda::Errc::invalid_argument, std::format("matmul: tipo de dado {} desconhecido", static_cast<int>(dtype))));
            const roda::DType t = static_cast<roda::DType>(dtype);
            const uint64_t elem = roda::dtype_size(t);
            // Dimensão 0 ou produto que estoura: quem acusa é roda::matmul (os spans ficam vazios e o tamanho não bate).
            uint64_t an = 0, bn = 0, cn = 0;
            const bool fits = !__builtin_mul_overflow(uint64_t{m}, uint64_t{k}, &an) &&
                              !__builtin_mul_overflow(uint64_t{k}, uint64_t{n}, &bn) &&
                              !__builtin_mul_overflow(uint64_t{m}, uint64_t{n}, &cn) &&
                              !__builtin_mul_overflow(an, elem, &an) && !__builtin_mul_overflow(bn, elem, &bn) &&
                              !__builtin_mul_overflow(cn, elem, &cn);
            if (!fits)
                return roda::Result<std::vector<roda::MatmulShare>>(
                    roda::Status(roda::Errc::invalid_argument, "matmul: dimensões estouram 64 bits"));
            return roda::matmul(*x.runtime, x.registry, t, m, n, k,
                                std::span<const std::byte>(static_cast<const std::byte *>(a), an),
                                std::span<const std::byte>(static_cast<const std::byte *>(b), bn),
                                std::span<std::byte>(static_cast<std::byte *>(c), cn), mo);
        });
    });
}

int roda_bmm(roda_ctx *ctx, size_t count, size_t m, size_t n, size_t k, const float *a, const float *b, float *c,
             const roda_matmul_opts *opts) {
    return roda_bmm_t(ctx, RODA_F32, count, m, n, k, a, b, c, opts);
}

int roda_bmm_t(roda_ctx *ctx, roda_dtype dtype, size_t count, size_t m, size_t n, size_t k, const void *a, const void *b,
               void *c, const roda_matmul_opts *opts) {
    return guarded(ctx, [&](roda_ctx &x) {
        return run_matmul(x, a, b, c, opts, [&](const roda::MatmulOptions &mo) {
            if (static_cast<int>(dtype) < 0 || static_cast<int>(dtype) >= roda::kDTypeCount) // o inteiro inteiro: 256 não pode virar 0
                return roda::Result<std::vector<roda::MatmulShare>>(roda::Status(
                    roda::Errc::invalid_argument, std::format("bmm: tipo de dado {} desconhecido", static_cast<int>(dtype))));
            const roda::DType t = static_cast<roda::DType>(dtype);
            const uint64_t elem = roda::dtype_size(t);
            uint64_t an = 0, bn = 0, cn = 0;
            const bool fits = !__builtin_mul_overflow(uint64_t{m}, uint64_t{k}, &an) && !__builtin_mul_overflow(an, uint64_t{count}, &an) &&
                              !__builtin_mul_overflow(uint64_t{k}, uint64_t{n}, &bn) && !__builtin_mul_overflow(bn, uint64_t{count}, &bn) &&
                              !__builtin_mul_overflow(uint64_t{m}, uint64_t{n}, &cn) && !__builtin_mul_overflow(cn, uint64_t{count}, &cn) &&
                              !__builtin_mul_overflow(an, elem, &an) && !__builtin_mul_overflow(bn, elem, &bn) &&
                              !__builtin_mul_overflow(cn, elem, &cn);
            if (!fits)
                return roda::Result<std::vector<roda::MatmulShare>>(
                    roda::Status(roda::Errc::invalid_argument, "bmm: dimensões estouram 64 bits"));
            return roda::batch_matmul(*x.runtime, x.registry, t, count, m, n, k,
                                      std::span<const std::byte>(static_cast<const std::byte *>(a), an),
                                      std::span<const std::byte>(static_cast<const std::byte *>(b), bn),
                                      std::span<std::byte>(static_cast<std::byte *>(c), cn), mo);
        });
    });
}

size_t roda_last_share_count(const roda_ctx *ctx) {
    return ctx == nullptr ? 0 : ctx->shares.size();
}

int roda_last_share(const roda_ctx *ctx, size_t index, roda_share *out) {
    if (ctx == nullptr || out == nullptr || index >= ctx->shares.size())
        return RODA_INVALID_ARGUMENT;
    const roda::MatmulShare &s = ctx->shares[index];
    copy_text(out->id, s.device_id);
    out->tasks = s.tasks;
    out->rows = s.rows;
    out->busy_ms = s.busy_ms;
    return RODA_OK;
}

const char *roda_last_error(const roda_ctx *ctx) {
    return ctx == nullptr ? "contexto NULL" : ctx->error.c_str();
}

void roda_destroy(roda_ctx *ctx) {
    if (ctx == nullptr)
        return;
    ctx->runtime.reset(); // o runtime para antes de os dispositivos saírem
    delete ctx;
}

} // extern "C"
