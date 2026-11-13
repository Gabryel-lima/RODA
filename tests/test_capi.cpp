/**
 * @file test_capi.cpp
 * @brief Testes da multiplicação distribuída (::roda::plan_matmul_pieces, ::roda::matmul) e da API em C
 * (`roda_c.h`), contra uma referência em double calculada aqui.
 * @details Roda em qualquer máquina: usa os dispositivos que houver (a CPU de referência sempre existe).
 */
#include "check.hpp"

#include "roda/dtype.hpp"
#include "roda/matmul.hpp"
#include "roda/registry.hpp"
#include "roda/runtime.hpp"
#include "roda/roda_c.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace {

/**
 * @brief Prazo do vigia da ordem de destruição, em segundos (faixa útil: 5 a 100; abaixo do `TIMEOUT 120` do CTest).
 * @details Uma destruição que trava deve acusar a causa, não esperar o CTest matar o processo em silêncio.
 */
constexpr int kDestroyWatchdogSeconds = 30;

/**
 * @brief Vigia que aborta o processo, com mensagem, se não for desarmado a tempo.
 * @details Cria uma thread que dorme até o prazo; o destrutor a desarma. Se o prazo vence, escreve em stderr
 * o que estava em curso e sai com 1 (um erro nunca vira sucesso).
 */
class Watchdog {
public:
    /**
     * @brief Arma o vigia.
     * @param what Texto do que está em curso (NULL não é aceito); sai na mensagem de falha.
     * @param seconds Prazo em segundos; 0 ou negativo vence na hora.
     */
    Watchdog(const char *what, int seconds) {
        thread_ = std::thread([this, what, seconds] {
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
            while (!done_.load()) {
                if (std::chrono::steady_clock::now() >= end) {
                    std::fprintf(stderr, "capi: travou em '%s' (mais de %d s): provável deadlock na destruição\n", what, seconds);
                    std::_Exit(1);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
    }
    /** @brief Desarma o vigia e espera a thread terminar. */
    ~Watchdog() {
        done_.store(true);
        thread_.join();
    }
    Watchdog(const Watchdog &) = delete;
    Watchdog &operator=(const Watchdog &) = delete;

private:
    std::atomic<bool> done_{false}; /**< Verdadeiro quando o trabalho vigiado terminou. */
    std::thread thread_;            /**< Thread que espera o prazo. */
};

/**
 * @brief Preenche um vetor com valores determinísticos em [-1, 1).
 * @param v Vetor a preencher.
 * @param seed Semente; sementes diferentes dão sequências diferentes.
 */
void fill(std::vector<float> &v, uint32_t seed) {
    uint32_t x = seed * 2654435761u + 12345u;
    for (float &f : v) {
        x = x * 1664525u + 1013904223u;
        f = static_cast<float>(static_cast<int32_t>(x >> 8) % 2000 - 1000) / 1000.0f;
    }
}

/**
 * @brief Conta os elementos de `got` que diferem de `a·b` além da tolerância de uma soma de k termos em float.
 * @param m Linhas de A.
 * @param n Colunas de B.
 * @param k Colunas de A.
 * @param a A, m*k.
 * @param b B, k*n.
 * @param got Resultado a conferir, m*n.
 * @return Quantos elementos estão errados.
 */
std::size_t mismatches(std::size_t m, std::size_t n, std::size_t k, const std::vector<float> &a,
                       const std::vector<float> &b, const std::vector<float> &got) {
    std::size_t bad = 0;
    for (std::size_t i = 0; i < m; ++i)
        for (std::size_t j = 0; j < n; ++j) {
            double sum = 0.0, mag = 0.0;
            for (std::size_t p = 0; p < k; ++p) {
                const double t = static_cast<double>(a[i * k + p]) * static_cast<double>(b[p * n + j]);
                sum += t;
                mag += std::fabs(t);
            }
            const double tol = std::fmax(1e-5, 2.0 * static_cast<double>(k) * 5.96e-8) * mag + 1e-30;
            if (!(std::fabs(static_cast<double>(got[i * n + j]) - sum) <= tol))
                ++bad;
        }
    return bad;
}

/** @brief A decisão dos blocos, como função pura. */
void test_plan() {
    using roda::plan_matmul_pieces;
    CHECK_ERRC(plan_matmul_pieces(0, 4, 4, 0, 1), roda::Errc::invalid_argument);
    CHECK_ERRC(plan_matmul_pieces(4, 0, 4, 0, 1), roda::Errc::invalid_argument);
    CHECK_ERRC(plan_matmul_pieces(SIZE_MAX, SIZE_MAX, 2, 0, 1), roda::Errc::invalid_argument);
    // Pequena: não corta, por mais dispositivos que haja.
    CHECK(plan_matmul_pieces(64, 64, 64, 0, 3).value() == 1);
    // Grande (512^3 = 2^27 >= 2^24): 4 blocos por dispositivo elegível; 0 elegíveis conta como 1.
    CHECK(plan_matmul_pieces(512, 512, 512, 0, 3).value() == 12);
    CHECK(plan_matmul_pieces(512, 512, 512, 0, 0).value() == 4);
    // Pedido explícito vale, limitado às linhas.
    CHECK(plan_matmul_pieces(512, 512, 512, 7, 3).value() == 7);
    CHECK(plan_matmul_pieces(5, 2048, 2048, 100, 3).value() == 5);
    // O limite de 2^30 por gemm força blocos mesmo com parts = 1: 4096 linhas de 1024x1024 = 2^32 -> 4 blocos.
    CHECK(plan_matmul_pieces(4096, 1024, 1024, 1, 1).value() == 4);
    CHECK(plan_matmul_pieces(4097, 1024, 1024, 1, 1).value() == 5);
    // Uma linha sozinha maior que um gemm: não há corte por linhas que resolva.
    CHECK_ERRC(plan_matmul_pieces(2, 65536, 32768, 0, 1), roda::Errc::not_supported);
}

/** @brief Abre um contexto da API em C já iniciado; falha do teste se não abrir. */
roda_ctx *open_ctx() {
    roda_ctx *ctx = roda_create();
    CHECK(ctx != nullptr);
    if (ctx != nullptr)
        CHECK(roda_start(ctx) == RODA_OK);
    return ctx;
}

/** @brief Soma as linhas e as tarefas do relatório da última chamada. */
void totals(const roda_ctx *ctx, uint64_t &rows, uint64_t &tasks) {
    rows = tasks = 0;
    for (std::size_t i = 0; i < roda_last_share_count(ctx); ++i) {
        roda_share s{};
        CHECK(roda_last_share(ctx, i, &s) == RODA_OK);
        rows += s.rows;
        tasks += s.tasks;
    }
}

/** @brief matmul e bmm certos, com corte, em todos os dispositivos e só na CPU. */
void test_results() {
    roda_ctx *ctx = open_ctx();
    if (ctx == nullptr)
        return;
    CHECK(roda_device_count(ctx) >= 1);
    bool has_cpu = false;
    for (std::size_t i = 0; i < roda_device_count(ctx); ++i) {
        roda_device_desc d{};
        CHECK(roda_device_get(ctx, i, &d) == RODA_OK);
        CHECK(d.id[0] != '\0');
        if (std::strcmp(d.id, "cpu:0") == 0) {
            has_cpu = true;
            CHECK(d.is_software == 1);
            CHECK(d.has_gemm == 1);
        }
    }
    CHECK(has_cpu);
    roda_device_desc none{};
    CHECK(roda_device_get(ctx, roda_device_count(ctx), &none) == RODA_INVALID_ARGUMENT);

    // Dimensões diferentes entre si e que não dividem pelo número de blocos: pega troca de m/n/k e erro de resto.
    const std::size_t m = 37, n = 29, k = 41;
    std::vector<float> a(m * k), b(k * n), c(m * n, -7.0f);
    fill(a, 1);
    fill(b, 2);

    roda_matmul_opts opts{};
    opts.parts = 5;
    CHECK(roda_matmul(ctx, m, n, k, a.data(), b.data(), c.data(), &opts) == RODA_OK);
    CHECK(mismatches(m, n, k, a, b, c) == 0);
    uint64_t rows = 0, tasks = 0;
    totals(ctx, rows, tasks);
    CHECK(rows == m);
    CHECK(tasks == 5);
    CHECK(std::strlen(roda_last_error(ctx)) == 0);

    // Padrão (NULL): pequena, um bloco só.
    std::fill(c.begin(), c.end(), -7.0f);
    CHECK(roda_matmul(ctx, m, n, k, a.data(), b.data(), c.data(), nullptr) == RODA_OK);
    CHECK(mismatches(m, n, k, a, b, c) == 0);
    totals(ctx, rows, tasks);
    CHECK(tasks == 1);

    // Só a CPU: o relatório tem de ter uma entrada, e ela é cpu:0.
    const char *only_cpu[] = {"cpu:0"};
    opts.parts = 3;
    opts.only = only_cpu;
    opts.only_count = 1;
    std::fill(c.begin(), c.end(), -7.0f);
    CHECK(roda_matmul(ctx, m, n, k, a.data(), b.data(), c.data(), &opts) == RODA_OK);
    CHECK(mismatches(m, n, k, a, b, c) == 0);
    CHECK(roda_last_share_count(ctx) == 1);
    roda_share s{};
    CHECK(roda_last_share(ctx, 0, &s) == RODA_OK);
    CHECK(std::strcmp(s.id, "cpu:0") == 0);
    CHECK(s.rows == m && s.tasks == 3);
    CHECK(roda_last_share(ctx, 1, &s) == RODA_INVALID_ARGUMENT);

    // Lote: 6 multiplicações independentes, cada uma com entradas próprias.
    const std::size_t count = 6, bm = 5, bn = 7, bk = 3;
    std::vector<float> ba(count * bm * bk), bb(count * bk * bn), bc(count * bm * bn, -7.0f);
    fill(ba, 3);
    fill(bb, 4);
    CHECK(roda_bmm(ctx, count, bm, bn, bk, ba.data(), bb.data(), bc.data(), nullptr) == RODA_OK);
    for (std::size_t i = 0; i < count; ++i) {
        const std::vector<float> ai(ba.begin() + i * bm * bk, ba.begin() + (i + 1) * bm * bk);
        const std::vector<float> bi(bb.begin() + i * bk * bn, bb.begin() + (i + 1) * bk * bn);
        const std::vector<float> ci(bc.begin() + i * bm * bn, bc.begin() + (i + 1) * bm * bn);
        CHECK(mismatches(bm, bn, bk, ai, bi, ci) == 0);
    }
    totals(ctx, rows, tasks);
    CHECK(tasks == count);
    CHECK(rows == count * bm);
    roda_destroy(ctx);
}

/** @brief Todo uso errado devolve o código certo, com mensagem, e não mexe na saída à toa. */
void test_errors() {
    CHECK(std::strcmp(roda_version(), "") != 0);
    CHECK(std::strcmp(roda_status_name(RODA_OK), "ok") == 0);
    CHECK(std::strcmp(roda_status_name(RODA_DEVICE_LOST), "device_lost") == 0);
    CHECK(std::strcmp(roda_status_name(99), "unknown") == 0);
    CHECK(std::strcmp(roda_status_name(-1), "unknown") == 0);

    std::vector<float> a(4, 1.0f), b(4, 1.0f), c(4, 0.0f);
    CHECK(roda_matmul(nullptr, 2, 2, 2, a.data(), b.data(), c.data(), nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_start(nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_device_count(nullptr) == 0);
    roda_destroy(nullptr);

    roda_ctx *ctx = roda_create();
    CHECK(ctx != nullptr);
    if (ctx == nullptr)
        return;
    // Antes do start: nada de dispositivos nem de contas.
    CHECK(roda_device_count(ctx) == 0);
    CHECK(roda_matmul(ctx, 2, 2, 2, a.data(), b.data(), c.data(), nullptr) == RODA_UNAVAILABLE);
    CHECK(std::strstr(roda_last_error(ctx), "roda_start") != nullptr); // o motivo é "não iniciado", não "sem dispositivo"
    // Remoto com argumentos ruins.
    CHECK(roda_add_remote(ctx, nullptr, 7700, "x.key", 0) == RODA_INVALID_ARGUMENT);
    CHECK(roda_add_remote(ctx, "127.0.0.1", 0, "x.key", 0) == RODA_INVALID_ARGUMENT);
    CHECK(roda_add_remote(ctx, "127.0.0.1", 7700, nullptr, 0) == RODA_INVALID_ARGUMENT);
    CHECK(roda_add_remote(ctx, "127.0.0.1", 7700, "x.key", 100) == RODA_INVALID_ARGUMENT);
    CHECK(roda_add_remote(ctx, "127.0.0.1", 7700, "/nao/existe/roda.key", 0) != RODA_OK);

    CHECK(roda_start(ctx) == RODA_OK);
    CHECK(roda_start(ctx) == RODA_INVALID_ARGUMENT);
    CHECK(roda_add_remote(ctx, "127.0.0.1", 7700, "x.key", 0) == RODA_INVALID_ARGUMENT);

    CHECK(roda_matmul(ctx, 2, 2, 2, nullptr, b.data(), c.data(), nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_matmul(ctx, 2, 2, 2, a.data(), b.data(), nullptr, nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_matmul(ctx, 0, 2, 2, a.data(), b.data(), c.data(), nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_matmul(ctx, 2, 2, 0, a.data(), b.data(), c.data(), nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_matmul(ctx, SIZE_MAX, SIZE_MAX, 2, a.data(), b.data(), c.data(), nullptr) == RODA_INVALID_ARGUMENT);
    // Saída em cima da entrada.
    CHECK(roda_matmul(ctx, 2, 2, 2, a.data(), b.data(), a.data(), nullptr) == RODA_INVALID_ARGUMENT);
    // Uma linha maior que um gemm: recusado antes de tocar na memória (os ponteiros nem são lidos).
    CHECK(roda_matmul(ctx, 2, 65536, 32768, a.data(), b.data(), c.data(), nullptr) == RODA_NOT_SUPPORTED);
    CHECK(c[0] == 0.0f);

    roda_matmul_opts opts{};
    const char *ghost[] = {"vulkan:99"};
    opts.only = ghost;
    opts.only_count = 1;
    CHECK(roda_matmul(ctx, 2, 2, 2, a.data(), b.data(), c.data(), &opts) == RODA_INVALID_ARGUMENT);
    CHECK(std::strstr(roda_last_error(ctx), "vulkan:99") != nullptr);
    opts.only = nullptr;
    CHECK(roda_matmul(ctx, 2, 2, 2, a.data(), b.data(), c.data(), &opts) == RODA_INVALID_ARGUMENT);
    opts = roda_matmul_opts{};
    opts.max_attempts = 17;
    CHECK(roda_matmul(ctx, 2, 2, 2, a.data(), b.data(), c.data(), &opts) == RODA_INVALID_ARGUMENT);
    // Depois de um erro o relatório fica vazio; depois de um sucesso, o erro some.
    CHECK(roda_last_share_count(ctx) == 0);
    CHECK(roda_matmul(ctx, 2, 2, 2, a.data(), b.data(), c.data(), nullptr) == RODA_OK);
    CHECK(c[0] == 2.0f && c[3] == 2.0f);
    CHECK(std::strlen(roda_last_error(ctx)) == 0);
    // Um erro depois de um sucesso apaga o relatório: quem lê não pode tomar o da chamada anterior pelo desta.
    CHECK(roda_last_share_count(ctx) >= 1);
    CHECK(roda_matmul(ctx, 0, 2, 2, a.data(), b.data(), c.data(), nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_last_share_count(ctx) == 0);
    // gpu_only e "só a CPU" juntos não deixam ninguém: erro claro, não uma tarefa impossível na fila.
    opts = roda_matmul_opts{};
    const char *cpu_only[] = {"cpu:0"};
    opts.gpu_only = 1;
    opts.only = cpu_only;
    opts.only_count = 1;
    CHECK(roda_matmul(ctx, 2, 2, 2, a.data(), b.data(), c.data(), &opts) == RODA_UNAVAILABLE);
    CHECK(std::strstr(roda_last_error(ctx), "eligible") != nullptr);

    CHECK(roda_bmm(ctx, 0, 2, 2, 2, a.data(), b.data(), c.data(), nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_bmm(ctx, 5000, 2, 2, 2, a.data(), b.data(), c.data(), nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_bmm(ctx, 1, 2048, 2048, 2048, a.data(), b.data(), c.data(), nullptr) == RODA_NOT_SUPPORTED);
    roda_destroy(ctx);
}

/**
 * @brief Entradas exatas em fp16 e bf16 (múltiplos pequenos de potências de 2) e o resultado esperado em bits.
 * @param t Tipo. @param m Linhas. @param n Colunas. @param k Dimensão interna.
 * @param a Recebe A em bits. @param b Recebe B em bits. @param want Recebe o esperado (arredondamento do produto exato).
 */
void half_case(roda::DType t, std::size_t m, std::size_t n, std::size_t k, std::vector<uint16_t> &a, std::vector<uint16_t> &b,
               std::vector<uint16_t> &want) {
    std::vector<float> af(m * k), bf(k * n);
    a.resize(m * k);
    b.resize(k * n);
    want.resize(m * n);
    for (std::size_t i = 0; i < af.size(); ++i) {
        af[i] = static_cast<float>(static_cast<int>((i * 7) % 23) - 11) * 0.25f;
        a[i] = roda::float_to_half_bits(t, af[i]);
    }
    for (std::size_t i = 0; i < bf.size(); ++i) {
        bf[i] = static_cast<float>(static_cast<int>((i * 5) % 19) - 9) * 0.125f;
        b[i] = roda::float_to_half_bits(t, bf[i]);
    }
    for (std::size_t i = 0; i < m; ++i)
        for (std::size_t j = 0; j < n; ++j) {
            double ref = 0.0;
            for (std::size_t p = 0; p < k; ++p)
                ref += static_cast<double>(af[i * k + p]) * static_cast<double>(bf[p * n + j]);
            want[i * n + j] = roda::float_to_half_bits(t, static_cast<float>(ref));
        }
}

/**
 * @brief Quantos elementos de `got` diferem de `want`; `slack` = 1 aceita o vizinho de menor módulo (o fp16 de uma GPU
 * pode arredondar para zero).
 * @param got Obtido, em bits. @param want Esperado, em bits. @param slack 0 (exato) ou 1.
 * @return A contagem de diferenças além do aceito.
 */
std::size_t half_mismatches(const std::vector<uint16_t> &got, const std::vector<uint16_t> &want, int slack) {
    std::size_t bad = 0;
    for (std::size_t i = 0; i < got.size(); ++i) {
        const int d = static_cast<int>(want[i] & 0x7FFFu) - static_cast<int>(got[i] & 0x7FFFu);
        const bool same_sign = ((got[i] ^ want[i]) & 0x8000u) == 0 || ((got[i] | want[i]) & 0x7FFFu) == 0;
        if (!(got[i] == want[i] || (slack > 0 && same_sign && (d == 1 || d == -1))))
            ++bad;
    }
    return bad;
}

/** @brief Fatia de `v` (elementos de 16 bits) da posição `from` com `count` elementos. */
std::vector<uint16_t> slice16(const std::vector<uint16_t> &v, std::size_t from, std::size_t count) {
    return std::vector<uint16_t>(v.begin() + static_cast<std::ptrdiff_t>(from), v.begin() + static_cast<std::ptrdiff_t>(from + count));
}

/**
 * @brief O C++ direto (`roda::matmul` com bytes): tamanhos em bytes do tipo, tipo desconhecido e saída sobre entrada.
 * @details Pela API em C estas recusas não aparecem (os tamanhos saem das dimensões); quem chama o C++ pode errá-los.
 */
void test_half_cpp_direct() {
    roda::Registry reg = roda::Registry::with_default_backends();
    reg.probe();
    roda::Runtime rt(reg);
    roda::MatmulOptions only_cpu;
    only_cpu.only = {"cpu:0"};
    const std::size_t m = 3, n = 4, k = 5;
    std::vector<std::byte> a(m * k * 2), b(k * n * 2), c(m * n * 2);
    using roda::DType;
    auto call = [&](DType t, std::span<const std::byte> sa, std::span<const std::byte> sb, std::span<std::byte> sc) {
        return roda::matmul(rt, reg, t, m, n, k, sa, sb, sc, only_cpu).status();
    };
    CHECK_OK(call(DType::f16, a, b, c));
    // Um byte a menos em qualquer matriz: recusado, antes de qualquer cópia.
    CHECK_ERRC(call(DType::f16, std::span(a).first(a.size() - 1), b, c), roda::Errc::invalid_argument);
    CHECK_ERRC(call(DType::f16, a, std::span(b).first(b.size() - 1), c), roda::Errc::invalid_argument);
    CHECK_ERRC(call(DType::f16, a, b, std::span(c).first(c.size() - 1)), roda::Errc::invalid_argument);
    // Bytes de float32 passados como meia precisão (o dobro do tamanho): também recusado.
    std::vector<std::byte> a32(m * k * 4), b32(k * n * 4), c32(m * n * 4);
    CHECK_ERRC(call(DType::bf16, a32, b32, c32), roda::Errc::invalid_argument);
    CHECK_OK(call(DType::f32, a32, b32, c32));
    // Tipo fora da lista, e saída sobre uma entrada.
    CHECK_ERRC(call(static_cast<DType>(7), a, b, c), roda::Errc::invalid_argument);
    CHECK_ERRC(call(DType::f16, a, b, std::span(a).first(m * n * 2)), roda::Errc::invalid_argument);
    // O lote: contagens em bytes do tipo.
    std::vector<std::byte> la(2 * 3 * 2), lb(2 * 2 * 2), lc(2 * 3 * 2); // 2 matrizes, m=1, n=3, k=2 em meia precisão (2 bytes)
    const auto bat = [&](DType t, std::span<const std::byte> sa, std::span<const std::byte> sb, std::span<std::byte> sc) {
        return roda::batch_matmul(rt, reg, t, 2, 1, 3, 2, sa, sb, sc, only_cpu).status();
    };
    la.resize(2 * 1 * 2 * 2);
    lb.resize(2 * 2 * 3 * 2);
    lc.resize(2 * 1 * 3 * 2);
    CHECK_OK(bat(DType::bf16, la, lb, lc));
    CHECK_ERRC(bat(DType::bf16, std::span(la).first(la.size() - 1), lb, lc), roda::Errc::invalid_argument);
    CHECK_ERRC(bat(static_cast<DType>(9), la, lb, lc), roda::Errc::invalid_argument);
}

/** @brief matmul e bmm em fp16 e bf16 pela API em C: valores, filtro de capacidade, tipos inválidos. */
void test_half() {
    // Sem o tipo nas GPUs: o filtro tem de deixar só a CPU (um bloco numa GPU que recusa o tipo falharia).
    CHECK(setenv("RODA_VULKAN_NO_GEMM_HALF", "1", 1) == 0);
    {
        roda_ctx *ctx = open_ctx();
        if (ctx != nullptr) {
            for (std::size_t i = 0; i < roda_device_count(ctx); ++i) {
                roda_device_desc d{};
                CHECK(roda_device_get(ctx, i, &d) == RODA_OK);
                if (std::strcmp(d.backend, "vulkan") == 0)
                    CHECK(d.has_gemm_f16 == 0 && d.has_gemm_bf16 == 0); // o env chegou ao anúncio
                if (std::strcmp(d.id, "cpu:0") == 0)
                    CHECK(d.has_gemm_f16 == 1 && d.has_gemm_bf16 == 1);
            }
            std::vector<uint16_t> a, b, want;
            half_case(roda::DType::f16, 9, 8, 7, a, b, want);
            std::vector<uint16_t> c(9 * 8, 0x5555);
            roda_matmul_opts opts{};
            opts.parts = 4;
            CHECK(roda_matmul_t(ctx, RODA_F16, 9, 8, 7, a.data(), b.data(), c.data(), &opts) == RODA_OK);
            CHECK(half_mismatches(c, want, 0) == 0);
            CHECK(roda_last_share_count(ctx) == 1);
            roda_share sh{};
            CHECK(roda_last_share(ctx, 0, &sh) == RODA_OK && std::strcmp(sh.id, "cpu:0") == 0 && sh.rows == 9 && sh.tasks == 4);
            // Só GPUs de verdade e nenhuma anuncia o tipo: não há quem receba, e o erro é claro (não uma tarefa na fila).
            opts.gpu_only = 1;
            CHECK(roda_matmul_t(ctx, RODA_F16, 9, 8, 7, a.data(), b.data(), c.data(), &opts) == RODA_UNAVAILABLE);
            CHECK(std::strstr(roda_last_error(ctx), "float16") != nullptr);
            roda_destroy(ctx);
        }
    }
    unsetenv("RODA_VULKAN_NO_GEMM_HALF");

    roda_ctx *ctx = open_ctx();
    if (ctx == nullptr)
        return;
    const char *only_cpu[] = {"cpu:0"};
    for (roda::DType t : {roda::DType::f16, roda::DType::bf16}) {
        const roda_dtype rt = t == roda::DType::f16 ? RODA_F16 : RODA_BF16;
        // Dimensões que não dividem pelo número de blocos, e m*n ímpar; todos os dispositivos, em blocos.
        const std::size_t m = 37, n = 29, k = 41;
        std::vector<uint16_t> a, b, want;
        half_case(t, m, n, k, a, b, want);
        std::vector<uint16_t> c(m * n, 0x5555);
        roda_matmul_opts opts{};
        opts.parts = 5;
        CHECK(roda_matmul_t(ctx, rt, m, n, k, a.data(), b.data(), c.data(), &opts) == RODA_OK);
        CHECK(half_mismatches(c, want, t == roda::DType::bf16 ? 0 : 1) == 0);
        uint64_t rows = 0, tasks = 0;
        totals(ctx, rows, tasks);
        CHECK(rows == m && tasks == 5);
        // Só a CPU de referência: bit a bit.
        opts.only = only_cpu;
        opts.only_count = 1;
        std::fill(c.begin(), c.end(), uint16_t{0x5555});
        CHECK(roda_matmul_t(ctx, rt, m, n, k, a.data(), b.data(), c.data(), &opts) == RODA_OK);
        CHECK(half_mismatches(c, want, 0) == 0);
        CHECK(roda_last_share_count(ctx) == 1);
        // O tipo f32 pela API tipada é o mesmo caminho da roda_matmul de floats.
        std::vector<float> fa(m * k), fb(k * n), fc(m * n, -1.0f), fd(m * n, -2.0f);
        fill(fa, 5);
        fill(fb, 6);
        opts = roda_matmul_opts{};
        opts.only = only_cpu;
        opts.only_count = 1;
        CHECK(roda_matmul_t(ctx, RODA_F32, m, n, k, fa.data(), fb.data(), fc.data(), &opts) == RODA_OK);
        CHECK(roda_matmul(ctx, m, n, k, fa.data(), fb.data(), fd.data(), &opts) == RODA_OK);
        CHECK(fc == fd);
        // Lote de 6 matrizes com entradas diferentes entre si (o deslocamento de cada uma importa), só na CPU.
        const std::size_t count = 6, bm = 5, bn = 7, bk = 3;
        std::vector<uint16_t> ba(count * bm * bk), bb(count * bk * bn), bc(count * bm * bn, 0x5555);
        for (std::size_t q = 0; q < count; ++q) {
            std::vector<uint16_t> qa, qb, qw;
            half_case(t, bm, bn, bk, qa, qb, qw);
            for (std::size_t i = 0; i < qa.size(); ++i)
                qa[i] = roda::float_to_half_bits(t, roda::half_bits_to_float(t, qa[i]) + static_cast<float>(q));
            std::copy(qa.begin(), qa.end(), ba.begin() + static_cast<std::ptrdiff_t>(q * bm * bk));
            std::copy(qb.begin(), qb.end(), bb.begin() + static_cast<std::ptrdiff_t>(q * bk * bn));
        }
        CHECK(roda_bmm_t(ctx, rt, count, bm, bn, bk, ba.data(), bb.data(), bc.data(), &opts) == RODA_OK);
        totals(ctx, rows, tasks);
        CHECK(tasks == count && rows == count * bm);
        for (std::size_t q = 0; q < count; ++q) { // esperado: o mesmo produto, matriz a matriz, fora do lote
            const auto qa = slice16(ba, q * bm * bk, bm * bk), qb = slice16(bb, q * bk * bn, bk * bn);
            std::vector<uint16_t> qc(bm * bn, 0x5555);
            CHECK(roda_matmul_t(ctx, rt, bm, bn, bk, qa.data(), qb.data(), qc.data(), &opts) == RODA_OK);
            CHECK(half_mismatches(slice16(bc, q * bm * bn, bm * bn), qc, 0) == 0);
        }
    }
    // Erros: tipo fora da lista (inclusive 256, que cortado em 8 bits viraria 0), ponteiros e tamanhos.
    std::vector<uint16_t> h(16, 0), hc(16, 0);
    for (int bad : {3, 4, 256, 257, -1, 1000}) {
        CHECK(roda_matmul_t(ctx, static_cast<roda_dtype>(bad), 2, 2, 2, h.data(), h.data(), hc.data(), nullptr) == RODA_INVALID_ARGUMENT);
        CHECK(std::strstr(roda_last_error(ctx), "unknown") != nullptr);
        CHECK(roda_bmm_t(ctx, static_cast<roda_dtype>(bad), 1, 2, 2, 2, h.data(), h.data(), hc.data(), nullptr) == RODA_INVALID_ARGUMENT);
        CHECK(std::strstr(roda_last_error(ctx), "unknown") != nullptr);
    }
    CHECK(roda_matmul_t(ctx, RODA_F16, 2, 2, 2, nullptr, h.data(), hc.data(), nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_matmul_t(ctx, RODA_BF16, 2, 2, 2, h.data(), h.data(), h.data(), nullptr) == RODA_INVALID_ARGUMENT); // c sobre a e b
    CHECK(roda_matmul_t(ctx, RODA_F16, 2, 65536, 32768, h.data(), h.data(), hc.data(), nullptr) == RODA_NOT_SUPPORTED);
    CHECK(roda_matmul_t(nullptr, RODA_F16, 2, 2, 2, h.data(), h.data(), hc.data(), nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_bmm_t(ctx, RODA_F16, 1, 2048, 2048, 2048, h.data(), h.data(), hc.data(), nullptr) == RODA_NOT_SUPPORTED);
    CHECK(roda_last_share_count(ctx) == 0);
    roda_destroy(ctx);
}

} // namespace

/** @brief Ponto de entrada: roda os grupos e devolve 1 se algum CHECK falhou. */
/** @brief Bytes de um vetor de floats, só leitura. @param v O vetor. @return Os bytes. */
std::span<const std::byte> bytes_of(const std::vector<float> &v) {
    return std::as_bytes(std::span(v));
}

/**
 * @brief Matriz residente pelo C++ (D-033): os dados sobem a cada dispositivo uma vez e ficam; o resultado é o mesmo de
 *        `roda::matmul`; a cópia no host não depende do array original; `release` e a destruição devolvem a memória.
 */
void test_resident_cpp() {
    roda::Registry reg = roda::Registry::with_default_backends();
    reg.probe();
    roda::Device *cpu = reg.find("cpu:0");
    CHECK(cpu != nullptr);
    if (cpu == nullptr)
        return;
    roda::MatmulOptions only_cpu;
    only_cpu.only = {"cpu:0"};
    const std::size_t m = 7, n = 4, k = 5;
    std::vector<float> a(m * k), a2(m * k), b(k * n), want(m * n), got(m * n, -3.0f);
    fill(a, 11);
    fill(a2, 12);
    fill(b, 13);
    const std::vector<float> b_original = b;
    {
        roda::Runtime rt(reg);
        const uint64_t base = cpu->memory_in_use();
        auto made = roda::ResidentMatrix::create(roda::DType::f32, k, n, bytes_of(b));
        CHECK_OK(made);
        if (!made.is_ok())
            return;
        roda::ResidentMatrix rm = std::move(made.value());
        CHECK(rm.rows() == k && rm.cols() == n && rm.dtype() == roda::DType::f32 && rm.size_bytes() == k * n * 4);
        CHECK(rm.uploads() == 0 && rm.resident_on().empty());
        CHECK(cpu->memory_in_use() == base); // criar não sobe nada

        // O chamador estraga o array dele: a matriz guarda a própria cópia.
        std::fill(b.begin(), b.end(), 99.0f);

        CHECK_OK(roda::matmul(rt, reg, m, n, k, a, b_original, want, only_cpu));
        CHECK(cpu->memory_in_use() == base); // a B de uma chamada comum sai no fim dela
        CHECK_OK(roda::matmul(rt, reg, m, bytes_of(a), rm, std::as_writable_bytes(std::span(got)), only_cpu));
        CHECK(got == want); // mesmo dispositivo, mesmo kernel, mesmos blocos: bit a bit
        CHECK(mismatches(m, n, k, a, b_original, got) == 0);
        CHECK(rm.uploads() == 1);
        CHECK(rm.resident_on() == std::vector<std::string>{"cpu:0"});
        CHECK(cpu->memory_in_use() == base + k * n * 4); // B ficou no dispositivo; A e C saíram

        // Outra A, vários blocos no mesmo dispositivo: B não sobe de novo.
        roda::MatmulOptions three = only_cpu;
        three.parts = 3;
        std::fill(got.begin(), got.end(), -3.0f);
        CHECK_OK(roda::matmul(rt, reg, m, bytes_of(a2), rm, std::as_writable_bytes(std::span(got)), three));
        CHECK(mismatches(m, n, k, a2, b_original, got) == 0);
        CHECK(rm.uploads() == 1);
        CHECK(cpu->memory_in_use() == base + k * n * 4);

        // Todos os dispositivos: um envio por dispositivo que a usou, e nenhum a mais na repetição.
        roda::MatmulOptions many;
        many.parts = m;
        for (int round = 0; round < 3; ++round) {
            std::fill(got.begin(), got.end(), -3.0f);
            CHECK_OK(roda::matmul(rt, reg, m, bytes_of(a), rm, std::as_writable_bytes(std::span(got)), many));
            CHECK(mismatches(m, n, k, a, b_original, got) == 0);
            CHECK(rm.uploads() == rm.resident_on().size());
            CHECK(rm.uploads() <= reg.devices().size());
        }

        // Tamanhos errados e saída sobre a entrada: recusados como na matmul comum, sem subir nada.
        const uint64_t before = rm.uploads();
        std::vector<std::byte> c_bytes(m * n * 4);
        CHECK_ERRC(roda::matmul(rt, reg, m, bytes_of(a).first(m * k * 4 - 1), rm, c_bytes, only_cpu), roda::Errc::invalid_argument);
        CHECK_ERRC(roda::matmul(rt, reg, m, bytes_of(a), rm, std::span(c_bytes).first(c_bytes.size() - 4), only_cpu), roda::Errc::invalid_argument);
        CHECK_ERRC(roda::matmul(rt, reg, 0, bytes_of(a), rm, c_bytes, only_cpu), roda::Errc::invalid_argument);
        std::vector<float> inout(m * k);
        CHECK_ERRC(roda::matmul(rt, reg, m, bytes_of(inout), rm, std::as_writable_bytes(std::span(inout)).first(m * n * 4), only_cpu),
                   roda::Errc::invalid_argument);
        CHECK(rm.uploads() == before);

        // release devolve a memória dos dispositivos; a próxima conta sobe de novo (a cópia no host ficou).
        rm.release();
        CHECK(rm.resident_on().empty());
        CHECK(cpu->memory_in_use() == base);
        std::fill(got.begin(), got.end(), -3.0f);
        CHECK_OK(roda::matmul(rt, reg, m, bytes_of(a), rm, std::as_writable_bytes(std::span(got)), only_cpu));
        CHECK(got == want);
        CHECK(rm.uploads() == before + 1);

        // Mover leva o estado; a de onde se moveu é recusada, não desreferenciada.
        roda::ResidentMatrix moved = std::move(rm);
        CHECK_ERRC(roda::matmul(rt, reg, m, bytes_of(a), rm, std::as_writable_bytes(std::span(got)), only_cpu), // NOLINT(bugprone-use-after-move): é o caso testado
                   roda::Errc::invalid_argument);
        CHECK(rm.uploads() == 0 && rm.rows() == 0 && rm.resident_on().empty()); // NOLINT(bugprone-use-after-move)
        rm.release();                                                            // NOLINT(bugprone-use-after-move): não faz nada, não quebra
        CHECK_OK(roda::matmul(rt, reg, m, bytes_of(a), moved, std::as_writable_bytes(std::span(got)), only_cpu));
        CHECK(cpu->memory_in_use() == base + k * n * 4);
    } // a matriz morre aqui, antes do registro
    CHECK(cpu->memory_in_use() == 0);

    // Meia precisão: o tipo vem da matriz, e o resultado é o da matmul do mesmo tipo.
    {
        roda::Runtime rt(reg);
        std::vector<uint16_t> ha(m * k, 0x3C00), hb(k * n, 0x4000), hwant(m * n), hgot(m * n); // 1.0 e 2.0 em fp16
        hb[3] = 0xC000;                                                                        // -2.0, para as colunas diferirem
        auto hm = roda::ResidentMatrix::create(roda::DType::f16, k, n, std::as_bytes(std::span(hb)));
        CHECK_OK(hm);
        if (hm.is_ok()) {
            CHECK_OK(roda::matmul(rt, reg, roda::DType::f16, m, n, k, std::as_bytes(std::span(ha)), std::as_bytes(std::span(hb)),
                                  std::as_writable_bytes(std::span(hwant)), only_cpu));
            CHECK_OK(roda::matmul(rt, reg, m, std::as_bytes(std::span(ha)), hm.value(), std::as_writable_bytes(std::span(hgot)), only_cpu));
            CHECK(hgot == hwant);
            CHECK(hgot[0] == 0x4900 && hgot[3] == 0x4600); // coluna 0: 5 x (1 x 2) = 10; coluna 3 tem um -2: 8 - 2 = 6
            // A de float32 (o dobro dos bytes) com uma B de fp16: recusado pelo tamanho.
            CHECK_ERRC(roda::matmul(rt, reg, m, bytes_of(a), hm.value(), std::as_writable_bytes(std::span(hgot)), only_cpu),
                       roda::Errc::invalid_argument);
        }
    }

    // Criação inválida.
    using roda::DType;
    CHECK_ERRC(roda::ResidentMatrix::create(static_cast<DType>(9), k, n, bytes_of(b)), roda::Errc::invalid_argument);
    CHECK_ERRC(roda::ResidentMatrix::create(DType::f32, 0, n, bytes_of(b)), roda::Errc::invalid_argument);
    CHECK_ERRC(roda::ResidentMatrix::create(DType::f32, k, 0, bytes_of(b)), roda::Errc::invalid_argument);
    CHECK_ERRC(roda::ResidentMatrix::create(DType::f32, k, n, bytes_of(b).first(k * n * 4 - 1)), roda::Errc::invalid_argument);
    CHECK_ERRC(roda::ResidentMatrix::create(DType::f16, k, n, bytes_of(b)), roda::Errc::invalid_argument); // bytes de f32 como f16
    CHECK_ERRC(roda::ResidentMatrix::create(DType::f32, SIZE_MAX, 8, bytes_of(b)), roda::Errc::invalid_argument);

    // B que não cabe no dispositivo: out_of_memory, nada residente e nada reservado. Por último: o orçamento só diminui.
    {
        roda::Runtime rt(reg);
        const std::size_t bk = 4, bn = 64; // A = 16 bytes, B = 1024, C = 256
        std::vector<float> small_a(bk), big_b(bk * bn), out(bn);
        fill(small_a, 21);
        fill(big_b, 22);
        auto big = roda::ResidentMatrix::create(DType::f32, bk, bn, bytes_of(big_b));
        CHECK_OK(big);
        cpu->limit_memory_budget(cpu->memory_in_use() + 16 + 256 + 512); // cabem A e C, não B
        if (big.is_ok()) {
            auto r = roda::matmul(rt, reg, 1, bytes_of(small_a), big.value(), std::as_writable_bytes(std::span(out)), only_cpu);
            CHECK_ERRC(r, roda::Errc::out_of_memory);
            CHECK(big.value().uploads() == 0 && big.value().resident_on().empty());
            CHECK(cpu->memory_in_use() == 0);
        }
    }
}

/** @brief Tensor residente pela API em C: resultado, contador de envios, tipos, donos, órfãos e erros. */
void test_resident_c() {
    roda_ctx *ctx = open_ctx();
    if (ctx == nullptr)
        return;
    const std::size_t m = 9, n = 6, k = 5;
    std::vector<float> a(m * k), b(k * n), want(m * n), got(m * n, -3.0f);
    fill(a, 31);
    fill(b, 32);
    const char *cpu_only[] = {"cpu:0"};
    roda_matmul_opts o{};
    o.only = cpu_only;
    o.only_count = 1;

    roda_tensor *t = roda_tensor_create(ctx, RODA_F32, k, n, b.data());
    CHECK(t != nullptr);
    CHECK(roda_tensor_uploads(t) == 0);
    CHECK(roda_matmul(ctx, m, n, k, a.data(), b.data(), want.data(), &o) == RODA_OK);
    std::fill(b.begin(), b.end(), 0.0f); // o tensor tem a cópia dele
    CHECK(roda_matmul_resident(ctx, m, a.data(), t, got.data(), &o) == RODA_OK);
    CHECK(got == want);
    CHECK(roda_tensor_uploads(t) == 1);
    CHECK(roda_last_share_count(ctx) == 1);
    roda_share sh{};
    CHECK(roda_last_share(ctx, 0, &sh) == RODA_OK && std::strcmp(sh.id, "cpu:0") == 0 && sh.rows == m);
    for (int i = 0; i < 4; ++i)
        CHECK(roda_matmul_resident(ctx, m, a.data(), t, got.data(), &o) == RODA_OK);
    CHECK(got == want);
    CHECK(roda_tensor_uploads(t) == 1); // cinco contas, um envio

    // Erros: ponteiros NULL, tensor de outro contexto, criação inválida (NULL + motivo em roda_last_error).
    CHECK(roda_matmul_resident(ctx, m, nullptr, t, got.data(), &o) == RODA_INVALID_ARGUMENT);
    CHECK(roda_matmul_resident(ctx, m, a.data(), nullptr, got.data(), &o) == RODA_INVALID_ARGUMENT);
    CHECK(roda_matmul_resident(ctx, m, a.data(), t, nullptr, &o) == RODA_INVALID_ARGUMENT);
    CHECK(roda_matmul_resident(nullptr, m, a.data(), t, got.data(), &o) == RODA_INVALID_ARGUMENT);
    CHECK(roda_matmul_resident(ctx, 0, a.data(), t, got.data(), &o) == RODA_INVALID_ARGUMENT);
    CHECK(roda_tensor_create(nullptr, RODA_F32, k, n, a.data()) == nullptr);
    CHECK(roda_tensor_create(ctx, RODA_F32, k, n, nullptr) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "NULL") != nullptr);
    CHECK(roda_tensor_create(ctx, RODA_F32, 0, n, a.data()) == nullptr);
    for (int bad : {256, 3, -1}) // o inteiro inteiro conta: 256 não pode virar 0 (float32)
        CHECK(roda_tensor_create(ctx, static_cast<roda_dtype>(bad), k, n, a.data()) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "unknown data type") != nullptr);
    CHECK(roda_tensor_create(ctx, RODA_F32, SIZE_MAX, 3, a.data()) == nullptr);
    CHECK(roda_tensor_uploads(nullptr) == 0);
    roda_tensor_destroy(nullptr);

    roda_ctx *other = open_ctx();
    if (other != nullptr) {
        CHECK(roda_matmul_resident(other, m, a.data(), t, got.data(), &o) == RODA_INVALID_ARGUMENT);
        CHECK(std::strstr(roda_last_error(other), "another context") != nullptr);
        // Tensor destruído antes do contexto, e contexto destruído antes do tensor: as duas ordens valem.
        Watchdog guard("destruction order (tensor/context)", kDestroyWatchdogSeconds);
        roda_tensor *first = roda_tensor_create(other, RODA_F32, k, n, a.data());
        roda_tensor *orphan = roda_tensor_create(other, RODA_F32, k, n, a.data());
        CHECK(first != nullptr && orphan != nullptr);
        CHECK(roda_matmul_resident(other, 1, a.data(), orphan, got.data(), &o) == RODA_OK);
        CHECK(roda_tensor_uploads(orphan) == 1);
        roda_tensor_destroy(first);
        roda_destroy(other);
        CHECK(roda_tensor_uploads(orphan) == 0); // órfão: sem matriz
        CHECK(roda_matmul_resident(ctx, 1, a.data(), orphan, got.data(), &o) == RODA_INVALID_ARGUMENT);
        roda_tensor_destroy(orphan);
    }

    // Meia precisão: o tipo é do tensor.
    std::vector<uint16_t> ha(2 * k, 0x3C00), hb(k * n, 0x4000), hc(2 * n, 0);
    roda_tensor *ht = roda_tensor_create(ctx, RODA_F16, k, n, hb.data());
    CHECK(ht != nullptr);
    CHECK(roda_matmul_resident(ctx, 2, ha.data(), ht, hc.data(), &o) == RODA_OK);
    for (uint16_t v : hc)
        CHECK(v == 0x4900); // 5 x (1.0 x 2.0) = 10.0 em fp16
    roda_tensor_destroy(ht);

    roda_tensor_destroy(t);
    CHECK(roda_matmul(ctx, m, n, k, a.data(), a.data(), got.data(), &o) == RODA_OK); // o contexto segue utilizável sem o tensor
    roda_destroy(ctx);
}

int main() {
    test_resident_cpp();
    test_resident_c();
    test_plan();
    test_results();
    test_errors();
    test_half();
    test_half_cpp_direct();
    if (g_failures != 0) {
        std::fprintf(stderr, "capi: %d falha(s)\n", g_failures);
        return 1;
    }
    std::puts("capi: ok");
    return 0;
}
