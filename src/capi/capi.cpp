/**
 * @file capi.cpp
 * @brief Implementação da API em C (`roda_c.h`): embrulha ::roda::Registry, ::roda::Runtime e ::roda::matmul
 * sem deixar exceção nem tipo de C++ atravessar a fronteira (D-021).
 */
#include "roda/roda_c.h"

#include "roda/layered.hpp"
#include "roda/matmul.hpp"
#include "roda/measure.hpp"
#include "roda/model.hpp"
#include "roda/registry.hpp"
#include "roda/remote.hpp"
#include "roda/runtime.hpp"
#include "roda/version.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

/** @brief O contexto por trás de ::roda_ctx. */
struct roda_ctx {
    std::mutex mutex;                         /**< Serializa as chamadas sobre o contexto. */
    roda::Registry registry = roda::Registry::with_default_backends(); /**< Backends e, depois de roda_start, os dispositivos. */
    std::optional<roda::Runtime> runtime;     /**< Vazio até roda_start; destruído antes do registro. */
    std::size_t remotes = 0;                  /**< Servidores acrescentados (dá o nome "remote", "remote1"...). */
    int reconnect_s = 0;                      /**< Janela de reconexão dos servidores acrescentados depois de roda_set_reconnect, em segundos (0 = nunca). */
    roda::SchedPolicy policy = roda::SchedPolicy::pull; /**< Política da fila escolhida por roda_set_policy; vai ao runtime em roda_start. */
    std::vector<roda::MatmulShare> shares;    /**< Relatório da última chamada bem-sucedida. */
    std::string error;                        /**< Explicação do último erro; vazia depois de um sucesso. */
    std::unordered_set<roda_tensor *> tensors; /**< Tensores vivos deste contexto: roda_destroy tira os buffers deles antes de fechar os dispositivos. */
    std::unordered_set<roda_model *> models;   /**< Modelos vivos deste contexto (D-035), pelo mesmo motivo dos tensores. */
    std::unordered_set<roda_layered *> layereds; /**< Modelos cortados por camadas vivos (D-046), pelo mesmo motivo. */
};

/** @brief O que há por trás de ::roda_tensor. */
struct roda_tensor {
    roda_ctx *owner = nullptr;                 /**< Contexto que o criou; NULL depois que o contexto foi destruído (tensor órfão). */
    std::optional<roda::ResidentMatrix> matrix; /**< A matriz; vazia num tensor órfão. */
};

/** @brief O que há por trás de ::roda_model. */
struct roda_model {
    roda_ctx *owner = nullptr;                /**< Contexto que o criou; NULL depois que o contexto foi destruído (modelo órfão). */
    std::optional<roda::ResidentModel> model; /**< O modelo; vazio num modelo órfão. */
};

/** @brief O que há por trás de ::roda_layered. */
struct roda_layered {
    roda_ctx *owner = nullptr;                 /**< Contexto que o criou; NULL depois que o contexto foi destruído (órfão). */
    std::optional<roda::LayeredModel> model;   /**< O modelo; vazio num modelo órfão. */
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
 * @brief Confere e converte as camadas da API em C para ::roda::DenseLayerSpec (os spans apontam para os dados do chamador).
 * @param layers Camadas (NULL é erro). @param count De 1 a ::roda::kMaxModelLayers. @param[out] specs Recebe as camadas.
 * @return ok, ou `invalid_argument` com a camada e o motivo (as mensagens começam com "model:").
 */
roda::Status convert_layers(const roda_layer *layers, std::size_t count, std::vector<roda::DenseLayerSpec> &specs) {
    if (layers == nullptr)
        return roda::Status(roda::Errc::invalid_argument, "model: layers must not be NULL");
    if (count == 0 || count > roda::kMaxModelLayers)
        return roda::Status(roda::Errc::invalid_argument, std::format("model: {} layers, expected 1 to {}", count, roda::kMaxModelLayers));
    specs.assign(count, roda::DenseLayerSpec{});
    for (std::size_t l = 0; l < count; ++l) {
        const roda_layer &in = layers[l];
        if (in.weights == nullptr)
            return roda::Status(roda::Errc::invalid_argument, std::format("model: layer {} weights must not be NULL", l));
        // Fora de 0 a 255 nunca é uma ativação: confere antes de reduzir a um byte (256 não pode virar 0).
        if (in.activation < 0 || in.activation > UINT8_MAX || !roda::activation_known(static_cast<uint8_t>(in.activation)))
            return roda::Status(roda::Errc::invalid_argument, std::format("model: layer {} has unknown activation {}", l, in.activation));
        uint64_t wn = 0;
        if (__builtin_mul_overflow(uint64_t{in.inputs}, uint64_t{in.outputs}, &wn) || wn > SIZE_MAX / sizeof(float))
            return roda::Status(roda::Errc::invalid_argument, std::format("model: layer {} size overflows", l));
        specs[l].inputs = in.inputs;
        specs[l].outputs = in.outputs;
        specs[l].weights = std::span<const float>(in.weights, wn);
        if (in.bias != nullptr)
            specs[l].bias = std::span<const float>(in.bias, in.outputs);
        specs[l].activation = static_cast<roda::Activation>(in.activation);
    }
    return roda::Status::ok();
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
        return roda::Status(roda::Errc::invalid_argument, std::format("max_attempts {} outside 0 to {}", opts->max_attempts,
                                                                      roda::kMaxTaskAttempts));
    if (opts->max_attempts != 0)
        out.max_attempts = opts->max_attempts;
    out.parts = opts->parts;
    out.allow_software = opts->gpu_only == 0;
    if (opts->only_count != 0) {
        if (opts->only == nullptr)
            return roda::Status(roda::Errc::invalid_argument, "only is NULL with only_count > 0");
        for (uint32_t i = 0; i < opts->only_count; ++i) {
            if (opts->only[i] == nullptr)
                return roda::Status(roda::Errc::invalid_argument, std::format("only[{}] is NULL", i));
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
        return fail(ctx, roda::Status(roda::Errc::unavailable, "context not started: call roda_start first"));
    if (a == nullptr || b == nullptr || c == nullptr)
        return fail(ctx, roda::Status(roda::Errc::invalid_argument, "a, b and c must not be NULL"));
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
            return fail(c, roda::Status(roda::Errc::invalid_argument, "roda_add_remote is only valid before roda_start"));
        if (host == nullptr || *host == '\0' || port == 0 || key_file == nullptr)
            return fail(c, roda::Status(roda::Errc::invalid_argument, "host, port (1 to 65535) and key file are required"));
        if (timeout_ms != 0 && (timeout_ms < kMinTimeoutMs || timeout_ms > kMaxTimeoutMs))
            return fail(c, roda::Status(roda::Errc::invalid_argument,
                                        std::format("timeout_ms {} outside {} to {} (0 = default)", timeout_ms, kMinTimeoutMs, kMaxTimeoutMs)));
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
        rc.reconnect_window_ms = c.reconnect_s * 1000;
        c.registry.add(roda::make_remote_backend(std::move(rc)));
        ++c.remotes;
        c.error.clear();
        return static_cast<int>(RODA_OK);
    });
}

int roda_set_reconnect(roda_ctx *ctx, int seconds) {
    return guarded(ctx, [&](roda_ctx &c) {
        if (c.runtime)
            return fail(c, roda::Status(roda::Errc::invalid_argument, "roda_set_reconnect is only valid before roda_start"));
        if (seconds < 0 || seconds > roda::kMaxReconnectWindowMs / 1000)
            return fail(c, roda::Status(roda::Errc::invalid_argument,
                                        std::format("seconds {} outside 0 to {} (0 = never reconnect)", seconds, roda::kMaxReconnectWindowMs / 1000)));
        c.reconnect_s = seconds;
        c.error.clear();
        return static_cast<int>(RODA_OK);
    });
}

int roda_set_policy(roda_ctx *ctx, int policy) {
    return guarded(ctx, [&](roda_ctx &c) {
        if (c.runtime)
            return fail(c, roda::Status(roda::Errc::invalid_argument, "roda_set_policy is only valid before roda_start"));
        if (policy != RODA_POLICY_PULL && policy != RODA_POLICY_COST_AWARE)
            return fail(c, roda::Status(roda::Errc::invalid_argument, std::format("policy {} is not a roda_policy (0 = pull, 1 = cost_aware)", policy)));
        c.policy = policy == RODA_POLICY_COST_AWARE ? roda::SchedPolicy::cost_aware : roda::SchedPolicy::pull;
        c.error.clear();
        return static_cast<int>(RODA_OK);
    });
}

int roda_policy_get(const roda_ctx *ctx) {
    if (ctx == nullptr)
        return -1;
    const roda::SchedPolicy p = ctx->runtime ? ctx->runtime->policy() : ctx->policy;
    return p == roda::SchedPolicy::cost_aware ? RODA_POLICY_COST_AWARE : RODA_POLICY_PULL;
}

int roda_start(roda_ctx *ctx) {
    return guarded(ctx, [](roda_ctx &c) {
        if (c.runtime)
            return fail(c, roda::Status(roda::Errc::invalid_argument, "roda_start was already called on this context"));
        c.registry.probe();
        if (c.registry.devices().empty())
            return fail(c, roda::Status(roda::Errc::unavailable, "no device was opened"));
        roda::RuntimeOptions ro;
        ro.policy = c.policy;
        c.runtime.emplace(c.registry, ro);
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
    out->has_dense = i.has_dense ? 1 : 0;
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
                    roda::Errc::invalid_argument, std::format("matmul: unknown data type {}", static_cast<int>(dtype))));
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
                    roda::Status(roda::Errc::invalid_argument, "matmul: dimensions overflow 64 bits"));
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
                    roda::Errc::invalid_argument, std::format("bmm: unknown data type {}", static_cast<int>(dtype))));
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
                    roda::Status(roda::Errc::invalid_argument, "bmm: dimensions overflow 64 bits"));
            return roda::batch_matmul(*x.runtime, x.registry, t, count, m, n, k,
                                      std::span<const std::byte>(static_cast<const std::byte *>(a), an),
                                      std::span<const std::byte>(static_cast<const std::byte *>(b), bn),
                                      std::span<std::byte>(static_cast<std::byte *>(c), cn), mo);
        });
    });
}

namespace {

/**
 * @brief O miolo de ::roda_tensor_create e ::roda_tensor_create_view.
 * @param ctx Contexto. @param dtype Tipo. @param rows Linhas. @param cols Colunas. @param data Os dados. @param borrow true: o tensor empresta `data` em vez de copiar.
 * @return O tensor ou NULL com a explicação em `roda_last_error`.
 */
roda_tensor *make_tensor(roda_ctx *ctx, roda_dtype dtype, size_t rows, size_t cols, const void *data, bool borrow) {
    if (ctx == nullptr)
        return nullptr;
    roda_tensor *made = nullptr;
    const int rc = guarded(ctx, [&](roda_ctx &x) {
        if (data == nullptr)
            return fail(x, roda::Status(roda::Errc::invalid_argument, "tensor: data must not be NULL"));
        if (static_cast<int>(dtype) < 0 || static_cast<int>(dtype) >= roda::kDTypeCount) // o inteiro inteiro: 256 não pode virar 0
            return fail(x, roda::Status(roda::Errc::invalid_argument, std::format("tensor: unknown data type {}", static_cast<int>(dtype))));
        const roda::DType t = static_cast<roda::DType>(dtype);
        uint64_t bytes = 0;
        if (__builtin_mul_overflow(uint64_t{rows}, uint64_t{cols}, &bytes) ||
            __builtin_mul_overflow(bytes, uint64_t{roda::dtype_size(t)}, &bytes))
            return fail(x, roda::Status(roda::Errc::invalid_argument, "tensor: dimensions overflow 64 bits"));
        const std::span<const std::byte> view(static_cast<const std::byte *>(data), bytes);
        auto m = borrow ? roda::ResidentMatrix::create_view(t, rows, cols, view) : roda::ResidentMatrix::create(t, rows, cols, view);
        if (!m.is_ok())
            return fail(x, m.status());
        auto box = std::make_unique<roda_tensor>();
        box->owner = &x;
        box->matrix.emplace(std::move(m.value()));
        x.tensors.insert(box.get());
        made = box.release();
        x.error.clear();
        return static_cast<int>(RODA_OK);
    });
    if (rc == RODA_OUT_OF_MEMORY && made == nullptr) {
        try {
            std::lock_guard lock(ctx->mutex);
            ctx->error = "tensor: out of host memory";
        } catch (...) { // sem memória nem para a mensagem: o NULL já diz que falhou
        }
    }
    return made;
}

} // namespace

roda_tensor *roda_tensor_create(roda_ctx *ctx, roda_dtype dtype, size_t rows, size_t cols, const void *data) {
    return make_tensor(ctx, dtype, rows, cols, data, false);
}

roda_tensor *roda_tensor_create_view(roda_ctx *ctx, roda_dtype dtype, size_t rows, size_t cols, const void *data) {
    return make_tensor(ctx, dtype, rows, cols, data, true);
}

int roda_matmul_resident(roda_ctx *ctx, size_t m, const void *a, const roda_tensor *b, void *c, const roda_matmul_opts *opts) {
    return guarded(ctx, [&](roda_ctx &x) {
        return run_matmul(x, a, b, c, opts, [&](const roda::MatmulOptions &mo) {
            using R = roda::Result<std::vector<roda::MatmulShare>>;
            if (b->owner != &x || !b->matrix)
                return R(roda::Status(roda::Errc::invalid_argument,
                                      "matmul: the tensor belongs to another context, or its context was destroyed"));
            const roda::ResidentMatrix &rm = *b->matrix;
            const uint64_t elem = roda::dtype_size(rm.dtype());
            uint64_t an = 0, cn = 0;
            const bool fits = !__builtin_mul_overflow(uint64_t{m}, uint64_t{rm.rows()}, &an) &&
                              !__builtin_mul_overflow(uint64_t{m}, uint64_t{rm.cols()}, &cn) &&
                              !__builtin_mul_overflow(an, elem, &an) && !__builtin_mul_overflow(cn, elem, &cn);
            if (!fits)
                return R(roda::Status(roda::Errc::invalid_argument, "matmul: dimensions overflow 64 bits"));
            return roda::matmul(*x.runtime, x.registry, m, std::span<const std::byte>(static_cast<const std::byte *>(a), an), rm,
                                std::span<std::byte>(static_cast<std::byte *>(c), cn), mo);
        });
    });
}

uint64_t roda_tensor_uploads(const roda_tensor *t) {
    if (t == nullptr || !t->matrix)
        return 0;
    return t->matrix->uploads();
}

void roda_tensor_destroy(roda_tensor *t) {
    if (t == nullptr)
        return;
    if (t->owner != nullptr) {
        // Com a trava do contexto nenhuma conta está em curso: os buffers saem dos dispositivos com eles parados.
        std::lock_guard lock(t->owner->mutex);
        t->owner->tensors.erase(t);
        t->matrix.reset();
    }
    delete t;
}

roda_model *roda_model_create(roda_ctx *ctx, const roda_layer *layers, size_t count) {
    if (ctx == nullptr)
        return nullptr;
    roda_model *made = nullptr;
    const int rc = guarded(ctx, [&](roda_ctx &x) {
        std::vector<roda::DenseLayerSpec> specs;
        if (roda::Status cs = convert_layers(layers, count, specs); !cs.is_ok())
            return fail(x, cs);
        auto m = roda::ResidentModel::create(specs);
        if (!m.is_ok())
            return fail(x, m.status());
        auto box = std::make_unique<roda_model>();
        box->owner = &x;
        box->model.emplace(std::move(m.value()));
        x.models.insert(box.get());
        made = box.release();
        x.error.clear();
        return static_cast<int>(RODA_OK);
    });
    if (rc == RODA_OUT_OF_MEMORY && made == nullptr) {
        try {
            std::lock_guard lock(ctx->mutex);
            ctx->error = "model: out of host memory";
        } catch (...) { // sem memória nem para a mensagem: o NULL já diz que falhou
        }
    }
    return made;
}

int roda_model_forward(roda_ctx *ctx, const roda_model *model, size_t m, const float *x, float *y, const roda_matmul_opts *opts) {
    return guarded(ctx, [&](roda_ctx &c) {
        if (c.runtime && (model == nullptr || x == nullptr || y == nullptr)) { // a mensagem de run_matmul falaria em a, b e c
            c.shares.clear();
            return fail(c, roda::Status(roda::Errc::invalid_argument, "model: model, x and y must not be NULL"));
        }
        // `model` vai no lugar de "b"; os três já foram conferidos acima.
        return run_matmul(c, x, model, y, opts, [&](const roda::MatmulOptions &mo) {
            using R = roda::Result<std::vector<roda::MatmulShare>>;
            if (model->owner != &c || !model->model)
                return R(roda::Status(roda::Errc::invalid_argument,
                                      "model: the model belongs to another context, or its context was destroyed"));
            const roda::ResidentModel &rm = *model->model;
            uint64_t xn = 0, yn = 0;
            if (__builtin_mul_overflow(uint64_t{m}, uint64_t{rm.input_width()}, &xn) ||
                __builtin_mul_overflow(uint64_t{m}, uint64_t{rm.output_width()}, &yn) || xn > SIZE_MAX / sizeof(float) ||
                yn > SIZE_MAX / sizeof(float))
                return R(roda::Status(roda::Errc::invalid_argument, "model: batch size overflows"));
            return rm.forward(*c.runtime, c.registry, m, std::span<const float>(x, xn), std::span<float>(y, yn), mo);
        });
    });
}

uint64_t roda_model_uploads(const roda_model *model) {
    if (model == nullptr || !model->model)
        return 0;
    return model->model->uploads();
}

void roda_model_destroy(roda_model *model) {
    if (model == nullptr)
        return;
    if (model->owner != nullptr) {
        // Com a trava do contexto nenhuma conta está em curso: os buffers saem dos dispositivos com eles parados.
        std::lock_guard lock(model->owner->mutex);
        model->owner->models.erase(model);
        model->model.reset();
    }
    delete model;
}

roda_layered *roda_layered_create(roda_ctx *ctx, const roda_layer *layers, size_t count, const roda_layered_opts *opts) {
    if (ctx == nullptr)
        return nullptr;
    roda_layered *made = nullptr;
    const int rc = guarded(ctx, [&](roda_ctx &x) {
        if (!x.runtime)
            return fail(x, roda::Status(roda::Errc::unavailable, "context not started: call roda_start first"));
        std::vector<roda::DenseLayerSpec> specs;
        if (roda::Status cs = convert_layers(layers, count, specs); !cs.is_ok())
            return fail(x, cs);
        roda::LayeredOptions lo;
        bool measure = false;
        if (opts != nullptr) {
            if (opts->micro_rows != 0)
                lo.micro_rows = opts->micro_rows;
            lo.allow_software = opts->gpu_only == 0;
            measure = opts->measure != 0;
            if (opts->only_count != 0) {
                if (opts->only == nullptr)
                    return fail(x, roda::Status(roda::Errc::invalid_argument, "only is NULL with only_count > 0"));
                for (uint32_t i = 0; i < opts->only_count; ++i) {
                    if (opts->only[i] == nullptr)
                        return fail(x, roda::Status(roda::Errc::invalid_argument, std::format("only[{}] is NULL", i)));
                    lo.only.emplace_back(opts->only[i]);
                }
            }
        }
        const std::vector<roda::Device *> devs = x.registry.devices();
        if (measure)
            for (roda::Device *d : devs) {
                const roda::DeviceInfo &i = d->info();
                const bool wanted = lo.only.empty() || std::find(lo.only.begin(), lo.only.end(), i.id) != lo.only.end();
                if (i.has_dense && wanted && (lo.allow_software || !(i.is_software || i.type == roda::DeviceType::cpu)))
                    lo.speed.emplace_back(i.id, roda::measure_device(*d).gflops);
            }
        auto m = roda::LayeredModel::create(specs, devs, lo);
        if (!m.is_ok())
            return fail(x, m.status());
        auto box = std::make_unique<roda_layered>();
        box->owner = &x;
        box->model.emplace(std::move(m.value()));
        x.layereds.insert(box.get());
        made = box.release();
        x.error.clear();
        return static_cast<int>(RODA_OK);
    });
    if (rc == RODA_OUT_OF_MEMORY && made == nullptr) {
        try {
            std::lock_guard lock(ctx->mutex);
            ctx->error = "layered model: out of host memory";
        } catch (...) { // sem memória nem para a mensagem: o NULL já diz que falhou
        }
    }
    return made;
}

int roda_layered_forward(roda_ctx *ctx, const roda_layered *model, size_t m, const float *x, float *y, uint32_t micro_batches) {
    return guarded(ctx, [&](roda_ctx &c) {
        c.shares.clear();
        if (model == nullptr || x == nullptr || y == nullptr)
            return fail(c, roda::Status(roda::Errc::invalid_argument, "layered model: model, x and y must not be NULL"));
        if (model->owner != &c || !model->model)
            return fail(c, roda::Status(roda::Errc::invalid_argument, "layered model: the model belongs to another context, or its context was destroyed"));
        const roda::LayeredModel &lm = *model->model;
        uint64_t xn = 0, yn = 0;
        if (__builtin_mul_overflow(uint64_t{m}, uint64_t{lm.input_width()}, &xn) || __builtin_mul_overflow(uint64_t{m}, uint64_t{lm.output_width()}, &yn) ||
            xn > SIZE_MAX / sizeof(float) || yn > SIZE_MAX / sizeof(float))
            return fail(c, roda::Status(roda::Errc::invalid_argument, "layered model: batch size overflows"));
        const roda::Status st = lm.forward(m, std::span<const float>(x, xn), std::span<float>(y, yn), micro_batches);
        if (!st.is_ok())
            return fail(c, st);
        c.error.clear();
        return static_cast<int>(RODA_OK);
    });
}

size_t roda_layered_stage_count(const roda_layered *model) {
    if (model == nullptr || !model->model)
        return 0;
    return model->model->stage_count();
}

int roda_layered_stage_info(const roda_layered *model, size_t index, roda_layered_stage *out) {
    if (model == nullptr || out == nullptr || !model->model)
        return RODA_INVALID_ARGUMENT;
    try {
        const std::vector<roda::LayerPlacement> pl = model->model->placement();
        if (index >= pl.size())
            return RODA_INVALID_ARGUMENT;
        copy_text(out->device, pl[index].device_id);
        out->first_layer = pl[index].first;
        out->layer_count = pl[index].count;
        out->resident_bytes = pl[index].resident_bytes;
        out->working_bytes = pl[index].working_bytes;
        return RODA_OK;
    } catch (...) {
        return RODA_INTERNAL;
    }
}

uint64_t roda_layered_uploads(const roda_layered *model) {
    if (model == nullptr || !model->model)
        return 0;
    return model->model->uploads();
}

uint64_t roda_layered_replacements(const roda_layered *model) {
    if (model == nullptr || !model->model)
        return 0;
    return model->model->replacements();
}

int roda_layered_readmit(roda_ctx *ctx, const roda_layered *model, size_t *readmitted) {
    return guarded(ctx, [&](roda_ctx &c) {
        c.shares.clear();
        if (model == nullptr)
            return fail(c, roda::Status(roda::Errc::invalid_argument, "layered model: model must not be NULL"));
        if (model->owner != &c || !model->model)
            return fail(c, roda::Status(roda::Errc::invalid_argument, "layered model: the model belongs to another context, or its context was destroyed"));
        auto r = model->model->readmit();
        if (!r.is_ok())
            return fail(c, r.status());
        if (readmitted != nullptr)
            *readmitted = r.value();
        c.error.clear();
        return static_cast<int>(RODA_OK);
    });
}

uint64_t roda_layered_resumed_rows(const roda_layered *model) {
    if (model == nullptr || !model->model)
        return 0;
    return model->model->resumed_rows();
}

int roda_layered_set_readmit_every(const roda_layered *model, uint64_t every) {
    if (model == nullptr || !model->model)
        return RODA_INVALID_ARGUMENT;
    model->model->set_readmit_every(every);
    return RODA_OK;
}

int roda_layered_set_readmit_interval_ms(const roda_layered *model, uint64_t ms) {
    if (model == nullptr || !model->model)
        return RODA_INVALID_ARGUMENT;
    model->model->set_readmit_interval_ms(ms);
    return RODA_OK;
}

uint64_t roda_layered_readmit_interval_ms(const roda_layered *model) {
    if (model == nullptr || !model->model)
        return 0;
    return model->model->readmit_interval_ms();
}

uint64_t roda_layered_readmit_every(const roda_layered *model) {
    if (model == nullptr || !model->model)
        return 0;
    return model->model->readmit_every();
}

void roda_layered_destroy(roda_layered *model) {
    if (model == nullptr)
        return;
    if (model->owner != nullptr) {
        std::lock_guard lock(model->owner->mutex);
        model->owner->layereds.erase(model);
        model->model.reset();
    }
    delete model;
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
    return ctx == nullptr ? "NULL context" : ctx->error.c_str();
}

void roda_destroy(roda_ctx *ctx) {
    if (ctx == nullptr)
        return;
    ctx->runtime.reset(); // o runtime para antes de os dispositivos saírem
    // Os tensores vivos perdem os buffers agora, com os dispositivos ainda abertos, e ficam órfãos: o handle continua
    // válido para roda_tensor_destroy (o coletor do Python pode destruí-los depois do contexto).
    for (roda_tensor *t : ctx->tensors) {
        t->matrix.reset();
        t->owner = nullptr;
    }
    ctx->tensors.clear();
    for (roda_model *mdl : ctx->models) { // idem para os modelos (D-035)
        mdl->model.reset();
        mdl->owner = nullptr;
    }
    ctx->models.clear();
    for (roda_layered *lm : ctx->layereds) { // idem para os modelos cortados por camadas (D-046)
        lm->model.reset();
        lm->owner = nullptr;
    }
    ctx->layereds.clear();
    delete ctx;
}

} // extern "C"
