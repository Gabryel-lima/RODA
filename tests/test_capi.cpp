/**
 * @file test_capi.cpp
 * @brief Testes da multiplicação distribuída (::roda::plan_matmul_pieces, ::roda::matmul) e da API em C
 * (`roda_c.h`), contra uma referência em double calculada aqui.
 * @details Roda em qualquer máquina: usa os dispositivos que houver (a CPU de referência sempre existe).
 */
#include "check.hpp"
#include "fault_backend.hpp"

#include "roda/dtype.hpp"
#include "roda/matmul.hpp"
#include "roda/model.hpp"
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

/** @brief Política da fila (D-014): padrão `pull`; a escolha vale só antes do start, chega ao runtime e não muda o resultado da conta. */
void test_policy() {
    // Antes do start: padrão, faixa e valor lido de volta.
    CHECK(roda_policy_get(nullptr) == -1);
    CHECK(roda_set_policy(nullptr, RODA_POLICY_PULL) == RODA_INVALID_ARGUMENT);
    roda_ctx *ctx = roda_create();
    CHECK(ctx != nullptr);
    if (ctx == nullptr)
        return;
    CHECK(roda_policy_get(ctx) == RODA_POLICY_PULL);
    CHECK(roda_set_policy(ctx, -1) == RODA_INVALID_ARGUMENT);
    CHECK(roda_set_policy(ctx, 2) == RODA_INVALID_ARGUMENT);
    CHECK(std::strlen(roda_last_error(ctx)) != 0);
    CHECK(roda_policy_get(ctx) == RODA_POLICY_PULL); // o valor inválido não mudou nada
    CHECK(roda_set_policy(ctx, RODA_POLICY_COST_AWARE) == RODA_OK);
    CHECK(roda_policy_get(ctx) == RODA_POLICY_COST_AWARE);
    CHECK(roda_start(ctx) == RODA_OK);
    // Depois do start: o que o runtime usa de verdade (a escolha chegou até ele), e mudar é recusado.
    CHECK(roda_policy_get(ctx) == RODA_POLICY_COST_AWARE);
    CHECK(roda_set_policy(ctx, RODA_POLICY_PULL) == RODA_INVALID_ARGUMENT);
    CHECK(roda_policy_get(ctx) == RODA_POLICY_COST_AWARE);
    // A conta sai igual com a política nova.
    const std::size_t m = 23, n = 17, k = 19;
    std::vector<float> a(m * k), b(k * n), c(m * n, -7.0f);
    fill(a, 5);
    fill(b, 6);
    roda_matmul_opts opts{};
    opts.parts = 4;
    CHECK(roda_matmul(ctx, m, n, k, a.data(), b.data(), c.data(), &opts) == RODA_OK);
    CHECK(mismatches(m, n, k, a, b, c) == 0);
    roda_destroy(ctx);
    // Sem escolher: o runtime usa `pull`.
    roda_ctx *def = roda_create();
    CHECK(def != nullptr);
    if (def == nullptr)
        return;
    CHECK(roda_start(def) == RODA_OK);
    CHECK(roda_policy_get(def) == RODA_POLICY_PULL);
    roda_destroy(def);
}

/**
 * @brief O corte das linhas em blocos (`split_matmul_rows`), puro: iguais e decrescentes, soma exata, mínimo de 1, ordem, limite do gemm.
 */
void test_split_rows() {
    using roda::split_matmul_rows;
    using V = std::vector<std::size_t>;
    constexpr std::size_t kBig = SIZE_MAX;
    // Iguais: os primeiros `m % count` levam uma linha a mais.
    CHECK((split_matmul_rows(10, 4, false, kBig) == V{3, 3, 2, 2}));
    CHECK((split_matmul_rows(7, 7, false, kBig) == V(7, 1)));
    CHECK((split_matmul_rows(9, 1, false, kBig) == V{9}));
    // Entradas sem sentido: vazio, nunca uma soma errada.
    CHECK(split_matmul_rows(0, 3, false, kBig).empty());
    CHECK(split_matmul_rows(5, 0, true, kBig).empty());
    CHECK(split_matmul_rows(3, 5, true, kBig).empty());   // mais blocos que linhas
    CHECK(split_matmul_rows(5, 2, false, 0).empty());     // limite 0
    CHECK(split_matmul_rows(10, 2, true, 4).empty());     // nem o corte igual (5 por bloco) cabe em 4
    // Decrescentes: valores exatos (razão 4:1, pesos 16,13,10,7,4 para 5 blocos) e o caso de 2 blocos (pesos 4 e 1).
    CHECK((split_matmul_rows(100, 5, true, kBig) == V{32, 26, 20, 14, 8}));
    CHECK((split_matmul_rows(10, 2, true, kBig) == V{8, 2}));
    CHECK((split_matmul_rows(9, 1, true, kBig) == V{9}));
    CHECK((split_matmul_rows(6, 6, true, kBig) == V(6, 1))); // cada linha num bloco: nada a diminuir
    // Se o maior bloco decrescente passa do limite do gemm, volta ao corte igual.
    CHECK((split_matmul_rows(100, 5, true, 30) == V(5, 20)));
    CHECK((split_matmul_rows(100, 5, true, 32) == V{32, 26, 20, 14, 8})); // no limite exato, fica decrescente
    // Propriedades em toda combinação pequena: soma = m, cada bloco entre 1 e o limite, nunca cresce, e o decrescente nunca começa menor que o igual.
    for (std::size_t m = 1; m <= 150; ++m)
        for (std::size_t count = 1; count <= m && count <= 40; ++count)
            for (const bool dec : {false, true}) {
                const V v = split_matmul_rows(m, count, dec, kBig);
                CHECK(v.size() == count);
                std::size_t sum = 0;
                bool ordered = true, positive = true;
                for (std::size_t i = 0; i < v.size(); ++i) {
                    sum += v[i];
                    positive = positive && v[i] >= 1;
                    ordered = ordered && (i == 0 || v[i] <= v[i - 1]);
                }
                CHECK(sum == m && positive && ordered);
                if (dec)
                    CHECK(v.front() >= split_matmul_rows(m, count, false, kBig).front());
            }
}

/**
 * @brief Modelo (NÃO medição) da fila `pull`: o dispositivo que fica livre primeiro puxa o próximo bloco. Mostra, com números, que o corte
 *        decrescente **não** é ganho geral: ajuda numas combinações e piora noutras (o lento que puxa um bloco grande cedo manda no fim).
 * @details Velocidades em linhas por unidade de tempo; custo de um bloco = linhas / velocidade; empate vai ao menor índice. Os números são os da
 *          simulação registrada em H-084. Se alguém mudar o corte e este teste cair, os números de H-084 precisam ser refeitos.
 */
void test_split_model() {
    auto makespan = [](const std::vector<std::size_t> &sizes, const std::vector<double> &speed) {
        std::vector<double> free(speed.size(), 0.0);
        for (const std::size_t rows : sizes) {
            std::size_t d = 0;
            for (std::size_t i = 1; i < speed.size(); ++i)
                if (free[i] < free[d])
                    d = i;
            free[d] += static_cast<double>(rows) / speed[d];
        }
        return *std::max_element(free.begin(), free.end());
    };
    constexpr std::size_t kBig = SIZE_MAX;
    auto run = [&](std::size_t count, double slow_speed, bool dec) {
        return makespan(roda::split_matmul_rows(240, count, dec, kBig), {1.0, slow_speed});
    };
    // dispositivos iguais: o corte não importa
    CHECK(run(8, 1.0, false) == 120.0 && run(8, 1.0, true) == 120.0);
    // lento a 1/1,5 e 8 blocos: o decrescente encurta um pouco (150 -> 145,5)
    CHECK(run(8, 1.0 / 1.5, false) == 150.0);
    CHECK(run(8, 1.0 / 1.5, true) < 150.0);
    // lento a 1/10 e 8 blocos: o decrescente PIORA muito (300 -> 430): o lento puxou o segundo bloco, grande
    CHECK(run(8, 0.1, false) == 300.0);
    CHECK(run(8, 0.1, true) > 400.0);
    // lento a 1/10 e 16 blocos: aí ajuda (300 -> 230)
    CHECK(run(16, 0.1, false) == 300.0);
    CHECK(run(16, 0.1, true) < 235.0);
}

/** @brief `MatmulOptions::decreasing` com a CPU de verdade: o resultado é o mesmo, o relatório soma as linhas e os blocos contam. */
void test_decreasing_cpu() {
    roda::Registry reg = roda::Registry::with_default_backends();
    reg.probe();
    roda::Runtime rt(reg);
    const std::size_t m = 61, n = 13, k = 17;
    std::vector<float> a(m * k), b(k * n), c(m * n, -7.0f);
    fill(a, 11);
    fill(b, 12);
    for (const bool dec : {false, true}) {
        std::fill(c.begin(), c.end(), -7.0f);
        roda::MatmulOptions o;
        o.parts = 6;
        o.decreasing = dec;
        o.only = {"cpu:0"};
        auto r = roda::matmul(rt, reg, m, n, k, a, b, c, o);
        CHECK_OK(r.status());
        if (!r.is_ok())
            continue;
        CHECK(mismatches(m, n, k, a, b, c) == 0);
        uint64_t rows = 0, tasks = 0;
        for (const auto &s : r.value()) {
            rows += s.rows;
            tasks += s.tasks;
        }
        CHECK(rows == m && tasks == 6);
    }
    // A opção chega ao corte: com UM dispositivo falso (os blocos rodam em ordem de fila), o `m` do último gemm é o do último bloco.
    // `gemm_dim` guarda o `m` do último gemm pedido, então o último bloco decrescente é visivelmente menor que o igual.
    for (const bool dec : {false, true}) {
        roda::Registry fake;
        roda_test::FaultSpec spec;
        spec.has_gemm = true;
        spec.budget = 4u << 20;
        fake.add(std::make_unique<roda_test::FaultBackend>(std::vector<roda_test::FaultSpec>{spec}));
        fake.probe();
        roda::Runtime frt(fake);
        roda::MatmulOptions o;
        o.parts = 6;
        o.decreasing = dec;
        auto r = roda::matmul(frt, fake, m, n, k, a, b, c, o);
        CHECK_OK(r.status());
        const auto want = roda::split_matmul_rows(m, 6, dec, SIZE_MAX);
        auto *dev = static_cast<roda_test::FaultDevice *>(fake.devices()[0]);
        CHECK(dev->gemm_dim.load() == want.back());
    }
    CHECK(roda::split_matmul_rows(m, 6, true, SIZE_MAX).back() < roda::split_matmul_rows(m, 6, false, SIZE_MAX).back());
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
    // Janela de reconexão (D-022): faixa 0 a 3600, só antes do start.
    CHECK(roda_set_reconnect(nullptr, 5) == RODA_INVALID_ARGUMENT);
    CHECK(roda_set_reconnect(ctx, -1) == RODA_INVALID_ARGUMENT);
    CHECK(roda_set_reconnect(ctx, 3601) == RODA_INVALID_ARGUMENT);
    CHECK(roda_set_reconnect(ctx, 3600) == RODA_OK);
    CHECK(roda_set_reconnect(ctx, 0) == RODA_OK);

    CHECK(roda_start(ctx) == RODA_OK);
    CHECK(roda_start(ctx) == RODA_INVALID_ARGUMENT);
    CHECK(roda_add_remote(ctx, "127.0.0.1", 7700, "x.key", 0) == RODA_INVALID_ARGUMENT);
    CHECK(roda_set_reconnect(ctx, 5) == RODA_INVALID_ARGUMENT); // só antes do start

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

    // Tensor emprestado (D-071): sem cópia, então mudar os bytes ANTES do primeiro envio muda o tensor (uma cópia não mudaria).
    {
        std::vector<float> wb(k * n);
        fill(wb, 32);
        std::vector<float> w_want(m * n), w_got(m * n, -3.0f), w_copy_got(m * n, -3.0f);
        roda_tensor *view = roda_tensor_create_view(ctx, RODA_F32, k, n, wb.data());
        roda_tensor *copy = roda_tensor_create(ctx, RODA_F32, k, n, wb.data());
        CHECK(view != nullptr && copy != nullptr);
        for (float &v : wb)
            v += 1.0f; // depois de criar, antes de usar
        CHECK(roda_matmul(ctx, m, n, k, a.data(), wb.data(), w_want.data(), &o) == RODA_OK);
        if (view != nullptr && copy != nullptr) {
            CHECK(roda_matmul_resident(ctx, m, a.data(), view, w_got.data(), &o) == RODA_OK);
            CHECK(w_got == w_want);                                                      // o emprestado viu a mudança
            CHECK(roda_matmul_resident(ctx, m, a.data(), copy, w_copy_got.data(), &o) == RODA_OK);
            CHECK(w_copy_got != w_want);                                                  // a cópia não viu
            CHECK(roda_tensor_uploads(view) == 1);
        }
        roda_tensor_destroy(view);
        roda_tensor_destroy(copy);
        CHECK(roda_tensor_create_view(nullptr, RODA_F32, k, n, wb.data()) == nullptr);
        CHECK(roda_tensor_create_view(ctx, RODA_F32, k, n, nullptr) == nullptr);
        CHECK(std::strstr(roda_last_error(ctx), "NULL") != nullptr);
        CHECK(roda_tensor_create_view(ctx, RODA_F32, 0, n, wb.data()) == nullptr);
        for (int bad : {256, 3, -1})
            CHECK(roda_tensor_create_view(ctx, static_cast<roda_dtype>(bad), k, n, wb.data()) == nullptr);
        CHECK(roda_tensor_create_view(ctx, RODA_F32, SIZE_MAX, 3, wb.data()) == nullptr);
    }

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

/** @brief Uma camada de teste no host: pesos `(entradas × saídas)`, viés (vazio = sem) e ativação. */
struct TestLayer {
    std::size_t in = 0;                         /**< Entradas. */
    std::size_t out = 0;                        /**< Saídas. */
    std::vector<float> w;                       /**< `in*out` pesos. */
    std::vector<float> b;                       /**< `out` vieses, ou vazio. */
    roda::Activation act = roda::Activation::none; /**< Ativação. */
};

/**
 * @brief Monta um MLP de teste com pesos determinísticos.
 * @param widths Larguras, da entrada à saída (pelo menos 2). @param seed Semente.
 * @return Uma camada por par de larguras: viés em todas menos a segunda (exercita o "sem viés"), ReLU em todas menos a última.
 */
std::vector<TestLayer> make_layers(const std::vector<std::size_t> &widths, uint32_t seed) {
    std::vector<TestLayer> out;
    for (std::size_t l = 0; l + 1 < widths.size(); ++l) {
        TestLayer t;
        t.in = widths[l];
        t.out = widths[l + 1];
        t.w.resize(t.in * t.out);
        fill(t.w, seed + static_cast<uint32_t>(l) * 7);
        if (l != 1) {
            t.b.resize(t.out);
            fill(t.b, seed + 100 + static_cast<uint32_t>(l));
        }
        t.act = l + 2 < widths.size() ? roda::Activation::relu : roda::Activation::none;
        out.push_back(std::move(t));
    }
    return out;
}

/** @brief As especificações de ::roda::ResidentModel::create que apontam para as camadas de teste. @param ls Camadas. @return Uma por camada. */
std::vector<roda::DenseLayerSpec> specs_of(const std::vector<TestLayer> &ls) {
    std::vector<roda::DenseLayerSpec> out;
    for (const TestLayer &t : ls)
        out.push_back(roda::DenseLayerSpec{t.in, t.out, t.w, t.b, t.act});
    return out;
}

/**
 * @brief Oráculo independente: o MLP inteiro em double, no próprio teste (não chama nenhum código do RODA).
 * @param ls Camadas. @param m Linhas. @param x Entrada, `m*ls[0].in`.
 * @return A saída em double, `m*ls.back().out`.
 */
std::vector<double> mlp_oracle(const std::vector<TestLayer> &ls, std::size_t m, const std::vector<float> &x) {
    std::vector<double> cur(x.begin(), x.end());
    for (const TestLayer &t : ls) {
        std::vector<double> next(m * t.out, 0.0);
        for (std::size_t i = 0; i < m; ++i)
            for (std::size_t j = 0; j < t.out; ++j) {
                double v = t.b.empty() ? 0.0 : static_cast<double>(t.b[j]);
                for (std::size_t p = 0; p < t.in; ++p)
                    v += cur[i * t.in + p] * static_cast<double>(t.w[p * t.out + j]);
                next[i * t.out + j] = (t.act == roda::Activation::relu && v < 0.0) ? 0.0 : v;
            }
        cur = std::move(next);
    }
    return cur;
}

/**
 * @brief Conta os elementos que diferem do oráculo além de 1e-4 relativo ao maior valor da saída.
 * @param got Saída do RODA. @param ref Saída do oráculo.
 * @return Elementos errados (tamanhos diferentes contam todos).
 */
std::size_t model_mismatches(const std::vector<float> &got, const std::vector<double> &ref) {
    if (got.size() != ref.size())
        return ref.size() + 1;
    double scale = 1.0;
    for (double v : ref)
        scale = std::max(scale, std::fabs(v));
    std::size_t bad = 0;
    for (std::size_t i = 0; i < got.size(); ++i)
        bad += !(std::fabs(static_cast<double>(got[i]) - ref[i]) <= 1e-4 * scale);
    return bad;
}

/** @brief Modelo residente em C++ (D-035): resultado, subida única, orçamento, corte, elegíveis, recusas. */
void test_model_cpp() {
    const std::size_t m = 13;
    const auto layers = make_layers({6, 9, 7, 4}, 41);
    std::vector<float> x(m * 6), x2(m * 6), y(m * 4, -5.0f);
    fill(x, 42);
    fill(x2, 43);
    const auto ref = mlp_oracle(layers, m, x), ref2 = mlp_oracle(layers, m, x2);
    std::size_t positives = 0, cut = 0; // o caso só prova a ReLU se ela cortou na camada oculta: confere pelo oráculo
    {
        std::vector<double> h(m * 9, 0.0);
        for (std::size_t i = 0; i < m; ++i)
            for (std::size_t j = 0; j < 9; ++j) {
                double v = layers[0].b[j];
                for (std::size_t p = 0; p < 6; ++p)
                    v += static_cast<double>(x[i * 6 + p]) * layers[0].w[p * 9 + j];
                (v < 0.0 ? cut : positives) += 1;
            }
    }
    CHECK(cut > 0 && positives > 0);

    roda::Registry reg;
    reg.add(roda::make_cpu_backend());
    roda_test::FaultSpec no_dense; // dispositivo que não anuncia o dense: nunca pode receber um bloco
    no_dense.budget = 1u << 26;
    reg.add(std::make_unique<roda_test::FaultBackend>(std::vector<roda_test::FaultSpec>{no_dense}));
    reg.probe();
    roda::Device *cpu = reg.find("cpu:0");
    auto *fake = dynamic_cast<roda_test::FaultDevice *>(reg.find("fault:0"));
    CHECK(cpu != nullptr && fake != nullptr && cpu->info().has_dense && !fake->info().has_dense);
    if (cpu == nullptr || fake == nullptr)
        return;
    {
        roda::Runtime rt(reg);
        const uint64_t base = cpu->memory_in_use();
        auto made = roda::ResidentModel::create(specs_of(layers));
        CHECK_OK(made);
        if (!made.is_ok())
            return;
        roda::ResidentModel model = std::move(made.value());
        CHECK(model.layer_count() == 3 && model.input_width() == 6 && model.output_width() == 4);
        CHECK(model.device_bytes() == (6 * 9 + 9 + 9 * 7 + 7 * 4 + 4) * sizeof(float)); // a camada 1 não tem viés
        CHECK(model.uploads() == 0 && model.resident_on().empty() && cpu->memory_in_use() == base);

        auto r = model.forward(rt, reg, m, x, y);
        CHECK_OK(r);
        CHECK(model_mismatches(y, ref) == 0);
        CHECK(model.uploads() == 1 && model.resident_on() == std::vector<std::string>{"cpu:0"});
        CHECK(fake->ops.load() == 0); // o dispositivo sem dense não recebeu nada (nem buffer)
        CHECK(cpu->memory_in_use() == base + model.device_bytes()); // o modelo ficou; as ativações saíram
        if (r.is_ok())
            CHECK(r.value().size() == 1 && r.value()[0].device_id == "cpu:0" && r.value()[0].rows == m);

        // Outra entrada, vários blocos no mesmo dispositivo: o modelo não sobe de novo.
        roda::MatmulOptions five;
        five.parts = 5;
        auto r5 = model.forward(rt, reg, m, x2, y, five);
        CHECK_OK(r5);
        CHECK(model_mismatches(y, ref2) == 0);
        CHECK(model.uploads() == 1);
        if (r5.is_ok())
            CHECK(r5.value().size() == 1 && r5.value()[0].tasks == 5 && r5.value()[0].rows == m);

        // Só o dispositivo sem dense: nenhum elegível.
        roda::MatmulOptions only_fake;
        only_fake.only = {"fault:0"};
        CHECK_ERRC(model.forward(rt, reg, m, x, y, only_fake), roda::Errc::unavailable);
        roda::MatmulOptions unknown;
        unknown.only = {"nope:7"};
        CHECK_ERRC(model.forward(rt, reg, m, x, y, unknown), roda::Errc::invalid_argument);
        roda::MatmulOptions gpu_only;
        gpu_only.allow_software = false; // cpu:0 é software e o fault não tem dense
        CHECK_ERRC(model.forward(rt, reg, m, x, y, gpu_only), roda::Errc::unavailable);

        // Tamanhos e sobreposição.
        const auto empty = model.forward(rt, reg, 0, std::span<const float>(), std::span<float>());
        CHECK_ERRC(empty, roda::Errc::invalid_argument);
        CHECK(!empty.is_ok() && empty.status().message().find("at least one row") != std::string::npos); // o motivo, não o do corte
        CHECK_ERRC(model.forward(rt, reg, m, std::span(x).first(x.size() - 1), y), roda::Errc::invalid_argument);
        CHECK_ERRC(model.forward(rt, reg, m, x, std::span(y).first(y.size() - 1)), roda::Errc::invalid_argument);
        std::vector<float> shared(m * 6 + m * 4);
        CHECK_ERRC(model.forward(rt, reg, m, std::span(shared).first(m * 6), std::span(shared).subspan(m * 6 - 1, m * 4)),
                   roda::Errc::invalid_argument);

        // release solta o orçamento; o próximo forward sobe de novo.
        model.release();
        CHECK(cpu->memory_in_use() == base && model.resident_on().empty());
        CHECK_OK(model.forward(rt, reg, m, x, y));
        CHECK(model.uploads() == 2 && model_mismatches(y, ref) == 0);

        roda::ResidentModel moved = std::move(model);
        CHECK_ERRC(model.forward(rt, reg, m, x, y), roda::Errc::invalid_argument); // NOLINT: uso depois de mover é o caso
        CHECK(model.layer_count() == 0 && model.uploads() == 0);
        CHECK(moved.uploads() == 2);
    }

    // Todos os dispositivos da máquina (cpu e, se houver, Vulkan): um envio por dispositivo que trabalhou, e só.
    {
        roda::Registry all = roda::Registry::with_default_backends();
        all.probe();
        roda::Runtime rt(all);
        auto model = roda::ResidentModel::create(specs_of(layers));
        CHECK_OK(model);
        if (model.is_ok()) {
            std::vector<std::string> seen;
            roda::MatmulOptions each_row;
            each_row.parts = m;
            for (int round = 0; round < 3; ++round) {
                auto r = model.value().forward(rt, all, m, x, y, each_row);
                CHECK_OK(r);
                CHECK(model_mismatches(y, ref) == 0);
                if (r.is_ok())
                    for (const auto &sh : r.value())
                        if (std::find(seen.begin(), seen.end(), sh.device_id) == seen.end())
                            seen.push_back(sh.device_id);
            }
            CHECK(model.value().uploads() == seen.size());
        }
    }

    // Sem memória para o modelo: a subida é tudo-ou-nada e o que subiu é devolvido.
    {
        roda::Registry small;
        small.add(roda::make_cpu_backend());
        small.probe();
        roda::Device *c = small.find("cpu:0");
        roda::Runtime rt(small);
        auto model = roda::ResidentModel::create(specs_of(layers));
        CHECK_OK(model);
        if (c != nullptr && model.is_ok()) {
            const uint64_t base = c->memory_in_use();
            // Blocos de 1 linha (as ativações de um bloco ocupam 16 floats). Cabem a primeira camada (63 floats) e uma folga,
            // mas não a segunda: o modelo inteiro (158 floats) nunca sobe, e o que subiu tem de voltar.
            const uint64_t first_layer = (6 * 9 + 9) * sizeof(float);
            c->limit_memory_budget(base + first_layer + 16 * sizeof(float) + 8);
            CHECK(first_layer + 16 * sizeof(float) + 8 < model.value().device_bytes());
            roda::MatmulOptions rows1;
            rows1.parts = m;
            auto r = model.value().forward(rt, small, m, x, y, rows1);
            CHECK_ERRC(r, roda::Errc::out_of_memory);
            CHECK(model.value().uploads() == 0 && model.value().resident_on().empty());
            CHECK(c->memory_in_use() == base); // nada ficou para trás
        }
    }

    // Criação: cada recusa.
    using roda::DenseLayerSpec;
    using roda::Errc;
    const std::vector<float> w6x9(6 * 9, 0.5f), b9(9, 0.0f), b8(8, 0.0f), w9x4(9 * 4, 0.5f);
    auto create = [](std::vector<DenseLayerSpec> v) { return roda::ResidentModel::create(v); };
    CHECK_ERRC(create({}), Errc::invalid_argument);
    CHECK_ERRC(create({DenseLayerSpec{0, 9, {}, {}, roda::Activation::none}}), Errc::invalid_argument);
    CHECK_ERRC(create({DenseLayerSpec{6, 9, std::span(w6x9).first(53), {}, roda::Activation::none}}), Errc::invalid_argument);
    CHECK_ERRC(create({DenseLayerSpec{6, 9, w6x9, b8, roda::Activation::none}}), Errc::invalid_argument);
    CHECK_ERRC(create({DenseLayerSpec{6, 9, w6x9, b9, static_cast<roda::Activation>(2)}}), Errc::invalid_argument);
    CHECK_ERRC(create({DenseLayerSpec{6, 9, w6x9, b9, roda::Activation::relu}, DenseLayerSpec{8, 4, w9x4, {}, roda::Activation::none}}),
               Errc::invalid_argument); // 9 saídas não alimentam 8 entradas
    CHECK_ERRC(create({DenseLayerSpec{SIZE_MAX, 2, {}, {}, roda::Activation::none}}), Errc::invalid_argument);
    const auto row_too_big = create({DenseLayerSpec{std::size_t{1} << 16, std::size_t{1} << 15, {}, {}, roda::Activation::none}});
    CHECK_ERRC(row_too_big, Errc::not_supported); // uma linha de 2^31 multiplicações nunca caberia num bloco
    const std::vector<float> one(1, 1.0f);
    std::vector<DenseLayerSpec> deep(roda::kMaxModelLayers + 1, DenseLayerSpec{1, 1, one, {}, roda::Activation::none});
    CHECK_ERRC(roda::ResidentModel::create(deep), Errc::invalid_argument);
    deep.pop_back();
    CHECK_OK(roda::ResidentModel::create(deep)); // exatamente o máximo é aceito
}

/** @brief Modelo residente pela API em C (D-035): resultado, subida única, has_dense, recusas e as duas ordens de destruição. */
void test_model_c() {
    roda_ctx *ctx = open_ctx();
    if (ctx == nullptr)
        return;
    const std::size_t m = 11;
    const auto layers = make_layers({5, 8, 3}, 51);
    std::vector<roda_layer> cl;
    for (const TestLayer &t : layers)
        cl.push_back(roda_layer{t.in, t.out, t.w.data(), t.b.empty() ? nullptr : t.b.data(), static_cast<int32_t>(t.act)});
    std::vector<float> x(m * 5), y(m * 3, -7.0f);
    fill(x, 52);
    const auto ref = mlp_oracle(layers, m, x);
    const char *cpu_only[] = {"cpu:0"};
    roda_matmul_opts o{};
    o.only = cpu_only;
    o.only_count = 1;

    bool cpu_dense = false;
    for (std::size_t i = 0; i < roda_device_count(ctx); ++i) {
        roda_device_desc d{};
        CHECK(roda_device_get(ctx, i, &d) == RODA_OK);
        if (std::strcmp(d.id, "cpu:0") == 0)
            cpu_dense = d.has_dense == 1;
    }
    CHECK(cpu_dense);

    roda_model *model = roda_model_create(ctx, cl.data(), cl.size());
    CHECK(model != nullptr);
    if (model == nullptr) {
        roda_destroy(ctx);
        return;
    }
    CHECK(roda_model_uploads(model) == 0);
    for (int i = 0; i < 4; ++i)
        CHECK(roda_model_forward(ctx, model, m, x.data(), y.data(), &o) == RODA_OK);
    CHECK(model_mismatches(y, ref) == 0);
    CHECK(roda_model_uploads(model) == 1); // quatro contas, um envio
    roda_share sh{};
    CHECK(roda_last_share_count(ctx) == 1 && roda_last_share(ctx, 0, &sh) == RODA_OK && sh.rows == m);
    CHECK(roda_model_forward(ctx, model, m, x.data(), y.data(), nullptr) == RODA_OK); // padrão: todos os dispositivos
    CHECK(model_mismatches(y, ref) == 0);

    // Erros de forward.
    CHECK(roda_model_forward(ctx, nullptr, m, x.data(), y.data(), &o) == RODA_INVALID_ARGUMENT);
    CHECK(std::strstr(roda_last_error(ctx), "model, x and y") != nullptr);
    CHECK(roda_model_forward(ctx, model, m, nullptr, y.data(), &o) == RODA_INVALID_ARGUMENT);
    CHECK(roda_model_forward(ctx, model, m, x.data(), nullptr, &o) == RODA_INVALID_ARGUMENT);
    CHECK(roda_model_forward(ctx, model, 0, x.data(), y.data(), &o) == RODA_INVALID_ARGUMENT);
    CHECK(roda_model_forward(nullptr, model, m, x.data(), y.data(), &o) == RODA_INVALID_ARGUMENT);
    CHECK(roda_model_forward(ctx, model, SIZE_MAX, x.data(), y.data(), &o) == RODA_INVALID_ARGUMENT);
    CHECK(roda_last_share_count(ctx) == 0); // depois de um erro, nenhum relatório

    // Erros de criação: NULL + motivo.
    CHECK(roda_model_create(nullptr, cl.data(), cl.size()) == nullptr);
    CHECK(roda_model_create(ctx, nullptr, 2) == nullptr);
    CHECK(roda_model_create(ctx, cl.data(), 0) == nullptr);
    CHECK(roda_model_create(ctx, cl.data(), 257) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "layers") != nullptr);
    std::vector<roda_layer> bad = cl;
    bad[1].weights = nullptr;
    CHECK(roda_model_create(ctx, bad.data(), bad.size()) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "NULL") != nullptr);
    for (int32_t act : {2, 256, -1}) { // 256 não pode virar 0 (none)
        bad = cl;
        bad[0].activation = act;
        CHECK(roda_model_create(ctx, bad.data(), bad.size()) == nullptr);
        CHECK(std::strstr(roda_last_error(ctx), "unknown activation") != nullptr);
    }
    bad = cl;
    bad[1].inputs = 7; // a camada 0 dá 8 saídas
    std::vector<float> w7(7 * 3, 0.0f);
    bad[1].weights = w7.data();
    CHECK(roda_model_create(ctx, bad.data(), bad.size()) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "gives 8 outputs") != nullptr);
    bad = cl;
    bad[0].inputs = SIZE_MAX;
    CHECK(roda_model_create(ctx, bad.data(), bad.size()) == nullptr);
    CHECK(roda_model_uploads(nullptr) == 0);
    roda_model_destroy(nullptr);

    roda_ctx *other = open_ctx();
    if (other != nullptr) {
        CHECK(roda_model_forward(other, model, m, x.data(), y.data(), &o) == RODA_INVALID_ARGUMENT);
        CHECK(std::strstr(roda_last_error(other), "another context") != nullptr);
        // Modelo destruído antes do contexto, e contexto destruído antes do modelo: as duas ordens valem.
        Watchdog guard("destruction order (model/context)", kDestroyWatchdogSeconds);
        roda_model *first = roda_model_create(other, cl.data(), cl.size());
        roda_model *orphan = roda_model_create(other, cl.data(), cl.size());
        CHECK(first != nullptr && orphan != nullptr);
        CHECK(roda_model_forward(other, orphan, 1, x.data(), y.data(), &o) == RODA_OK);
        CHECK(roda_model_uploads(orphan) == 1);
        roda_model_destroy(first);
        roda_destroy(other);
        CHECK(roda_model_uploads(orphan) == 0); // órfão: sem modelo
        CHECK(roda_model_forward(ctx, orphan, 1, x.data(), y.data(), &o) == RODA_INVALID_ARGUMENT);
        roda_model_destroy(orphan);
    }
    roda_model_destroy(model);
    CHECK(roda_matmul(ctx, 1, 1, 1, x.data(), x.data(), y.data(), &o) == RODA_OK); // o contexto segue utilizável
    roda_destroy(ctx);
}

/** @brief Modelo cortado por camadas pela API em C (D-046): resultado contra o oráculo, trechos, envios, opções, recusas e as duas ordens de destruição. */
void test_layered_c() {
    roda_ctx *ctx = open_ctx();
    if (ctx == nullptr)
        return;
    const std::size_t m = 11;
    const auto layers = make_layers({5, 8, 3}, 61);
    std::vector<roda_layer> cl;
    for (const TestLayer &t : layers)
        cl.push_back(roda_layer{t.in, t.out, t.w.data(), t.b.empty() ? nullptr : t.b.data(), static_cast<int32_t>(t.act)});
    std::vector<float> x(m * 5), y(m * 3, -7.0f);
    fill(x, 62);
    const auto ref = mlp_oracle(layers, m, x);

    // Sem iniciar: NULL com o passo que falta.
    {
        roda_ctx *cold = roda_create();
        CHECK(cold != nullptr);
        if (cold != nullptr) {
            CHECK(roda_layered_create(cold, cl.data(), cl.size(), nullptr) == nullptr);
            CHECK(std::strstr(roda_last_error(cold), "roda_start") != nullptr);
            roda_destroy(cold);
        }
    }
    roda_layered *model = roda_layered_create(ctx, cl.data(), cl.size(), nullptr);
    CHECK(model != nullptr);
    if (model == nullptr) {
        roda_destroy(ctx);
        return;
    }
    const std::size_t stages = roda_layered_stage_count(model);
    CHECK(stages >= 1 && stages <= layers.size());
    std::size_t covered = 0;
    for (std::size_t i = 0; i < stages; ++i) { // os trechos cobrem as camadas, em ordem e sem buraco
        roda_layered_stage st{};
        CHECK(roda_layered_stage_info(model, i, &st) == RODA_OK);
        CHECK(st.device[0] != '\0' && st.first_layer == covered && st.layer_count >= 1 && st.resident_bytes > 0);
        covered += st.layer_count;
    }
    CHECK(covered == layers.size());
    CHECK(roda_layered_uploads(model) == 0 && roda_layered_replacements(model) == 0 && roda_layered_resumed_rows(model) == 0 && roda_layered_resumed_rows(nullptr) == 0);
    for (uint32_t mb : {0u, 1u, 3u, 1000u}) { // 1000 > m: no máximo m
        std::fill(y.begin(), y.end(), -7.0f);
        CHECK(roda_layered_forward(ctx, model, m, x.data(), y.data(), mb) == RODA_OK);
        CHECK(model_mismatches(y, ref) == 0);
    }
    CHECK(roda_layered_uploads(model) == stages); // um envio por trecho, reaproveitado nas outras três
    CHECK(roda_layered_replacements(model) == 0);

    // Opções: um dispositivo só, micro-lote pequeno, com medição; id desconhecido; faixas.
    const char *cpu_only[] = {"cpu:0"};
    roda_layered_opts o{};
    o.only = cpu_only;
    o.only_count = 1;
    o.micro_rows = 4;
    o.measure = 1;
    roda_layered *cpu_model = roda_layered_create(ctx, cl.data(), cl.size(), &o);
    CHECK(cpu_model != nullptr);
    if (cpu_model != nullptr) {
        roda_layered_stage st{};
        CHECK(roda_layered_stage_count(cpu_model) == 1 && roda_layered_stage_info(cpu_model, 0, &st) == RODA_OK && std::strcmp(st.device, "cpu:0") == 0);
        CHECK(roda_layered_forward(ctx, cpu_model, m, x.data(), y.data(), 0) == RODA_OK); // 11 linhas com micro_rows 4: pelo menos 3 micro-lotes
        CHECK(model_mismatches(y, ref) == 0);
        roda_layered_destroy(cpu_model);
    }
    // `only` escolhe de verdade (outro dispositivo que não o cpu:0, se houver) e `gpu_only` tira os de software.
    std::string other_dense;
    for (std::size_t i = 0; i < roda_device_count(ctx) && other_dense.empty(); ++i) {
        roda_device_desc d{};
        CHECK(roda_device_get(ctx, i, &d) == RODA_OK);
        if (d.has_dense == 1 && std::strcmp(d.id, "cpu:0") != 0)
            other_dense = d.id;
    }
    if (!other_dense.empty()) {
        const char *pick[] = {other_dense.c_str()};
        o = roda_layered_opts{};
        o.only = pick;
        o.only_count = 1;
        roda_layered *picked = roda_layered_create(ctx, cl.data(), cl.size(), &o);
        CHECK(picked != nullptr);
        if (picked != nullptr) {
            roda_layered_stage st{};
            CHECK(roda_layered_stage_count(picked) == 1 && roda_layered_stage_info(picked, 0, &st) == RODA_OK && other_dense == st.device);
            roda_layered_destroy(picked);
        }
    }
    o = roda_layered_opts{};
    o.gpu_only = 1;
    roda_layered *gpus = roda_layered_create(ctx, cl.data(), cl.size(), &o);
    if (gpus == nullptr) {
        CHECK(std::strstr(roda_last_error(ctx), "no device offers") != nullptr); // só há CPU e drivers por software
    } else {
        for (std::size_t s = 0; s < roda_layered_stage_count(gpus); ++s) {
            roda_layered_stage st{};
            CHECK(roda_layered_stage_info(gpus, s, &st) == RODA_OK);
            bool software = true;
            for (std::size_t i = 0; i < roda_device_count(ctx); ++i) {
                roda_device_desc d{};
                CHECK(roda_device_get(ctx, i, &d) == RODA_OK);
                if (std::strcmp(d.id, st.device) == 0)
                    software = d.is_software == 1;
            }
            CHECK(!software);
        }
        roda_layered_destroy(gpus);
    }
    // readmit_interval_ms (D-075): 0 de saída, o que se grava volta, argumentos ruins recusados.
    CHECK(roda_layered_readmit_interval_ms(model) == 0);
    CHECK(roda_layered_set_readmit_interval_ms(model, 250) == RODA_OK && roda_layered_readmit_interval_ms(model) == 250);
    CHECK(roda_layered_set_readmit_interval_ms(model, UINT64_MAX) == RODA_OK && roda_layered_readmit_interval_ms(model) == UINT64_MAX);
    CHECK(roda_layered_set_readmit_interval_ms(model, 0) == RODA_OK && roda_layered_readmit_interval_ms(model) == 0);
    CHECK(roda_layered_set_readmit_interval_ms(nullptr, 3) == RODA_INVALID_ARGUMENT && roda_layered_readmit_interval_ms(nullptr) == 0);
    // readmit_every (D-073): vale 0 de saída, o que se grava volta, e os argumentos ruins são recusados.
    CHECK(roda_layered_readmit_every(model) == 0);
    CHECK(roda_layered_set_readmit_every(model, 7) == RODA_OK && roda_layered_readmit_every(model) == 7);
    CHECK(roda_layered_set_readmit_every(model, UINT64_MAX) == RODA_OK && roda_layered_readmit_every(model) == UINT64_MAX);
    CHECK(roda_layered_set_readmit_every(model, 0) == RODA_OK && roda_layered_readmit_every(model) == 0);
    CHECK(roda_layered_set_readmit_every(nullptr, 3) == RODA_INVALID_ARGUMENT && roda_layered_readmit_every(nullptr) == 0);
    // readmit (D-067): sem dispositivo excluído devolve 0 sem mexer em nada; os argumentos ruins são recusados.
    {
        const std::size_t before_stages = roda_layered_stage_count(model);
        std::size_t back = 99;
        CHECK(roda_layered_readmit(ctx, model, &back) == RODA_OK && back == 0);
        CHECK(roda_layered_readmit(ctx, model, nullptr) == RODA_OK); // NULL em readmitted é aceito
        CHECK(roda_layered_stage_count(model) == before_stages && roda_layered_replacements(model) == 0);
        back = 99;
        CHECK(roda_layered_readmit(ctx, nullptr, &back) == RODA_INVALID_ARGUMENT && back == 99); // com erro não escreve
        CHECK(roda_layered_readmit(nullptr, model, &back) != RODA_OK);
        roda_ctx *other = roda_create();
        CHECK(other != nullptr);
        if (other != nullptr) {
            CHECK(roda_layered_readmit(other, model, &back) == RODA_INVALID_ARGUMENT); // modelo de outro contexto
            CHECK(std::strstr(roda_last_error(other), "another context") != nullptr);
            roda_destroy(other);
        }
    }
    const char *nope[] = {"nope:9"};
    o = roda_layered_opts{};
    o.only = nope;
    o.only_count = 1;
    CHECK(roda_layered_create(ctx, cl.data(), cl.size(), &o) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "does not exist") != nullptr);
    o.only = nullptr; // only_count > 0 sem lista
    CHECK(roda_layered_create(ctx, cl.data(), cl.size(), &o) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "only is NULL") != nullptr);
    const char *with_null[] = {"cpu:0", nullptr};
    o.only = with_null;
    o.only_count = 2;
    CHECK(roda_layered_create(ctx, cl.data(), cl.size(), &o) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "only[1] is NULL") != nullptr);
    o = roda_layered_opts{};
    o.micro_rows = (1u << 24) + 1;
    CHECK(roda_layered_create(ctx, cl.data(), cl.size(), &o) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "micro_rows") != nullptr);

    // Erros de criação das camadas (as mesmas regras de roda_model_create).
    CHECK(roda_layered_create(nullptr, cl.data(), cl.size(), nullptr) == nullptr);
    CHECK(roda_layered_create(ctx, nullptr, 2, nullptr) == nullptr);
    CHECK(roda_layered_create(ctx, cl.data(), 0, nullptr) == nullptr);
    CHECK(roda_layered_create(ctx, cl.data(), 257, nullptr) == nullptr);
    std::vector<roda_layer> bad = cl;
    bad[1].weights = nullptr;
    CHECK(roda_layered_create(ctx, bad.data(), bad.size(), nullptr) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "NULL") != nullptr);
    bad = cl;
    bad[0].activation = 256; // 256 não pode virar 0 (none)
    CHECK(roda_layered_create(ctx, bad.data(), bad.size(), nullptr) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "unknown activation") != nullptr);
    bad = cl;
    bad[1].inputs = 7;
    std::vector<float> w7(7 * 3, 0.0f);
    bad[1].weights = w7.data();
    CHECK(roda_layered_create(ctx, bad.data(), bad.size(), nullptr) == nullptr);
    CHECK(std::strstr(roda_last_error(ctx), "gives 8 outputs") != nullptr);

    // Erros de forward e de consulta.
    CHECK(roda_layered_forward(ctx, nullptr, m, x.data(), y.data(), 0) == RODA_INVALID_ARGUMENT);
    CHECK(std::strstr(roda_last_error(ctx), "model, x and y") != nullptr);
    CHECK(roda_layered_forward(ctx, model, m, nullptr, y.data(), 0) == RODA_INVALID_ARGUMENT);
    CHECK(roda_layered_forward(ctx, model, m, x.data(), nullptr, 0) == RODA_INVALID_ARGUMENT);
    CHECK(roda_layered_forward(ctx, model, 0, x.data(), y.data(), 0) == RODA_INVALID_ARGUMENT);
    CHECK(roda_layered_forward(nullptr, model, m, x.data(), y.data(), 0) == RODA_INVALID_ARGUMENT);
    CHECK(roda_layered_forward(ctx, model, SIZE_MAX, x.data(), y.data(), 0) == RODA_INVALID_ARGUMENT);
    CHECK(roda_layered_forward(ctx, model, m, x.data(), x.data(), 0) == RODA_INVALID_ARGUMENT); // y sobre x
    roda_layered_stage st{};
    CHECK(roda_layered_stage_info(model, stages, &st) == RODA_INVALID_ARGUMENT);
    CHECK(roda_layered_stage_info(model, 0, nullptr) == RODA_INVALID_ARGUMENT);
    CHECK(roda_layered_stage_info(nullptr, 0, &st) == RODA_INVALID_ARGUMENT);
    CHECK(roda_layered_stage_count(nullptr) == 0 && roda_layered_uploads(nullptr) == 0 && roda_layered_replacements(nullptr) == 0);
    roda_layered_destroy(nullptr);

    roda_ctx *other = open_ctx();
    if (other != nullptr) {
        CHECK(roda_layered_forward(other, model, m, x.data(), y.data(), 0) == RODA_INVALID_ARGUMENT);
        CHECK(std::strstr(roda_last_error(other), "another context") != nullptr);
        // Destruído antes do contexto, e contexto destruído antes do modelo: as duas ordens valem.
        Watchdog guard("destruction order (layered model/context)", kDestroyWatchdogSeconds);
        roda_layered *first = roda_layered_create(other, cl.data(), cl.size(), nullptr);
        roda_layered *orphan = roda_layered_create(other, cl.data(), cl.size(), nullptr);
        CHECK(first != nullptr && orphan != nullptr);
        CHECK(roda_layered_forward(other, orphan, 1, x.data(), y.data(), 0) == RODA_OK);
        CHECK(roda_layered_uploads(orphan) >= 1);
        roda_layered_destroy(first);
        roda_destroy(other);
        CHECK(roda_layered_uploads(orphan) == 0 && roda_layered_stage_count(orphan) == 0); // órfão: sem modelo
        CHECK(roda_layered_forward(ctx, orphan, 1, x.data(), y.data(), 0) == RODA_INVALID_ARGUMENT);
        roda_layered_destroy(orphan);
    }
    roda_layered_destroy(model);
    CHECK(roda_layered_forward(ctx, nullptr, 1, x.data(), y.data(), 0) == RODA_INVALID_ARGUMENT);
    roda_matmul_opts mo{};
    mo.only = cpu_only;
    mo.only_count = 1;
    CHECK(roda_matmul(ctx, 1, 1, 1, x.data(), x.data(), y.data(), &mo) == RODA_OK); // o contexto segue utilizável
    roda_destroy(ctx);
}

int main() {
    test_resident_cpp();
    test_model_cpp();
    test_model_c();
    test_layered_c();
    test_resident_c();
    test_plan();
    test_results();
    test_policy();
    test_split_rows();
    test_split_model();
    test_decreasing_cpu();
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
