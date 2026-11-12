/**
 * @file test_capi.cpp
 * @brief Testes da multiplicação distribuída (::roda::plan_matmul_pieces, ::roda::matmul) e da API em C
 * (`roda_c.h`), contra uma referência em double calculada aqui.
 * @details Roda em qualquer máquina: usa os dispositivos que houver (a CPU de referência sempre existe).
 */
#include "check.hpp"

#include "roda/device.hpp"
#include "roda/matmul.hpp"
#include "roda/roda_c.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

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
    CHECK(std::strstr(roda_last_error(ctx), "elegível") != nullptr);

    CHECK(roda_bmm(ctx, 0, 2, 2, 2, a.data(), b.data(), c.data(), nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_bmm(ctx, 5000, 2, 2, 2, a.data(), b.data(), c.data(), nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_bmm(ctx, 1, 2048, 2048, 2048, a.data(), b.data(), c.data(), nullptr) == RODA_NOT_SUPPORTED);
    roda_destroy(ctx);
}

} // namespace

/** @brief Ponto de entrada: roda os grupos e devolve 1 se algum CHECK falhou. */
int main() {
    test_plan();
    test_results();
    test_errors();
    if (g_failures != 0) {
        std::fprintf(stderr, "capi: %d falha(s)\n", g_failures);
        return 1;
    }
    std::puts("capi: ok");
    return 0;
}
