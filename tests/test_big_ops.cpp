/**
 * @file test_big_ops.cpp
 * @brief `gemm` exatamente no limite de ::roda::kMaxGemmMacs (2^30 multiplicações) e `reduce_sum` acima de 128 MiB, em **todo** dispositivo aberto (D-064).
 * @details Os outros testes cobrem a divisão do despacho com janelas **pequenas** (`RODA_VULKAN_WINDOW_BYTES`) e o gemm até 2100x2100x1: nada
 * chegava ao tamanho de verdade onde um kernel Vulkan precisa de mais de uma janela (128 MiB no lavapipe) nem ao limite de multiplicações.
 * As entradas são escolhidas para a soma ser **exata** em float32, então a comparação é bit a bit contra uma conta em double feita aqui (oráculo
 * independente do código testado). Cada operação imprime o tempo no relógio do host: numa GPU de verdade, é a medida que a pendência pedia
 * antes de mexer em `kGemmMacsPerSubmit`. Sai com ::RODA_TEST_SKIP (77) sem dispositivo; um dispositivo sem a operação, ou sem espaço para o
 * buffer, é registrado como pulado, nunca como sucesso silencioso.
 */
#include "check.hpp"
#include "roda/registry.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace {

/**
 * @brief Elementos do `reduce_sum` grande: 2^25 + 2^20 = 34 603 008 floats = 132 MiB, **acima** dos 128 MiB que um kernel enxerga no lavapipe
 * (`maxStorageBufferRange` mínimo da norma). Valor escolhido para a soma de uns ser exata em float32: todo bloco da árvore soma até 2^24 uns.
 */
constexpr std::size_t kBigReduceElems = (std::size_t{1} << 25) + (std::size_t{1} << 20);

/** @brief Valor do último elemento do `reduce_sum` grande (os outros valem 1): faz a soma ser `n + 4`, múltiplo de 4, exata em float32 acima de 2^25, e um pedaço final perdido muda o resultado. */
constexpr float kBigReduceLast = 5.0f;

/** @brief Formas `{m, n, k}` do `gemm` com **exatamente** m*n*k = 2^30 = ::roda::kMaxGemmMacs: uma quadrada e uma alta (m grande, k e n pequenos). */
constexpr std::array<std::array<std::size_t, 3>, 2> kLimitShapes = {{{1024, 1024, 1024}, {8192, 256, 512}}};

/** @brief Agora, em ms monotônicos. @return ms. */
double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** @brief Um buffer com `v` já escrito. @param d Dispositivo. @param v Valores. @return O buffer, ou NULL (e o erro já contado) se não coube. */
std::unique_ptr<roda::Buffer> floats_buffer(roda::Device &d, const std::vector<float> &v) {
    auto b = d.create_buffer(v.size() * sizeof(float));
    if (!b.is_ok())
        return nullptr;
    CHECK_OK(d.write(*b.value(), 0, std::as_bytes(std::span(v))));
    return std::move(b).value();
}

/** @brief A de uma forma `m x k`: múltiplos de 1/4 de -2,75 a 3 (exatos em float). @param m Linhas. @param k Colunas. @return A. */
std::vector<float> make_a(std::size_t m, std::size_t k) {
    std::vector<float> a(m * k);
    for (std::size_t i = 0; i < a.size(); ++i)
        a[i] = static_cast<float>(static_cast<int>((i * 7) % 23) - 11) * 0.25f;
    return a;
}

/** @brief B de uma forma `k x n`: múltiplos de 1/8 de -1,125 a 1,125 (exatos em float). @param k Linhas. @param n Colunas. @return B. */
std::vector<float> make_b(std::size_t k, std::size_t n) {
    std::vector<float> b(k * n);
    for (std::size_t i = 0; i < b.size(); ++i)
        b[i] = static_cast<float>(static_cast<int>((i * 5) % 19) - 9) * 0.125f;
    return b;
}

/**
 * @brief O oráculo: C = A·B em double, feito aqui. Cada produto é múltiplo de 1/32 e cada soma parcial fica abaixo de 2^24/32, então o float32
 *        do dispositivo tem de dar **exatamente** este valor, em qualquer ordem de soma.
 * @param m Linhas de A. @param n Colunas de B. @param k Dimensão interna. @param a A. @param b B. @return C (m x n).
 */
std::vector<float> reference(std::size_t m, std::size_t n, std::size_t k, const std::vector<float> &a, const std::vector<float> &b) {
    std::vector<float> c(m * n);
    std::vector<double> acc(n);
    for (std::size_t i = 0; i < m; ++i) {
        std::fill(acc.begin(), acc.end(), 0.0);
        for (std::size_t p = 0; p < k; ++p) {
            const double aip = a[i * k + p];
            for (std::size_t j = 0; j < n; ++j)
                acc[j] += aip * static_cast<double>(b[p * n + j]);
        }
        for (std::size_t j = 0; j < n; ++j)
            c[i * n + j] = static_cast<float>(acc[j]);
    }
    return c;
}

/**
 * @brief `gemm` m x n x k, com m*n*k = 2^30, contra o oráculo, bit a bit.
 * @param d Dispositivo com `has_gemm`. @param shape `{m, n, k}`. @param a A. @param b B. @param want C esperado.
 */
void check_limit_gemm(roda::Device &d, const std::array<std::size_t, 3> &shape, const std::vector<float> &a, const std::vector<float> &b,
                      const std::vector<float> &want) {
    const auto [m, n, k] = shape;
    auto ba = floats_buffer(d, a), bb = floats_buffer(d, b);
    auto bc = d.create_buffer(m * n * sizeof(float));
    if (!ba || !bb || !bc.is_ok()) {
        std::printf("  %s: gemm %zux%zux%zu: PULADO, sem espaço para os buffers\n", d.info().id.c_str(), m, n, k);
        return;
    }
    const double t0 = now_ms();
    const roda::Status st = d.gemm(m, n, k, *ba, *bb, *bc.value());
    const double ms = now_ms() - t0;
    CHECK_OK(st);
    if (!st.is_ok())
        return;
    std::vector<float> got(m * n);
    CHECK_OK(d.read(*bc.value(), 0, std::as_writable_bytes(std::span(got))));
    std::size_t bad = 0;
    for (std::size_t i = 0; i < got.size(); ++i)
        bad += got[i] != want[i];
    std::printf("  %s: gemm %zux%zux%zu (2^30 multiplicações): %.1f ms no relógio do host, %zu elemento(s) diferentes\n", d.info().id.c_str(), m, n,
                k, ms, bad);
    if (bad != 0) {
        std::fprintf(stderr, "  %s: gemm %zux%zux%zu no limite: %zu elemento(s) diferentes do oráculo\n", d.info().id.c_str(), m, n, k, bad);
        ++g_failures;
    }
}

/**
 * @brief `reduce_sum` de ::kBigReduceElems floats (acima de 128 MiB), contra a soma exata, bit a bit.
 * @param d Dispositivo com `has_reduce_sum`.
 */
void check_big_reduce(roda::Device &d) {
    std::vector<float> x(kBigReduceElems, 1.0f);
    x.back() = kBigReduceLast;
    auto bx = floats_buffer(d, x);
    auto bo = d.create_buffer(sizeof(float));
    if (!bx || !bo.is_ok()) {
        std::printf("  %s: reduce_sum n=%zu: PULADO, sem espaço para o buffer de %.0f MiB\n", d.info().id.c_str(), kBigReduceElems,
                    static_cast<double>(kBigReduceElems * sizeof(float)) / (1024.0 * 1024.0));
        return;
    }
    const double t0 = now_ms();
    const roda::Status st = d.reduce_sum(*bx, kBigReduceElems, *bo.value());
    const double ms = now_ms() - t0;
    CHECK_OK(st);
    if (!st.is_ok())
        return;
    float got = 0.0f;
    CHECK_OK(d.read(*bo.value(), 0, std::as_writable_bytes(std::span(&got, 1))));
    const float want = static_cast<float>(static_cast<double>(kBigReduceElems - 1) + static_cast<double>(kBigReduceLast));
    std::printf("  %s: reduce_sum n=%zu (%.0f MiB): %.1f ms no relógio do host, soma %.1f (esperada %.1f)\n", d.info().id.c_str(), kBigReduceElems,
                static_cast<double>(kBigReduceElems * sizeof(float)) / (1024.0 * 1024.0), ms, static_cast<double>(got), static_cast<double>(want));
    if (got != want) {
        std::fprintf(stderr, "  %s: reduce_sum acima de 128 MiB: soma %.1f, esperada %.1f\n", d.info().id.c_str(), static_cast<double>(got),
                     static_cast<double>(want));
        ++g_failures;
    }
}

} // namespace

int main() {
    roda::Registry reg = roda::Registry::with_default_backends();
    reg.probe();
    const std::vector<roda::Device *> devs = reg.devices();
    if (devs.empty()) {
        std::printf("conformance big: nenhum dispositivo; pulado\n");
        return RODA_TEST_SKIP;
    }
    // O oráculo de cada forma é feito uma vez (a conta em double de 2^30 multiplicações custa segundos) e serve a todo dispositivo.
    std::vector<std::vector<float>> as, bs, wants;
    for (const auto &s : kLimitShapes) {
        as.push_back(make_a(s[0], s[2]));
        bs.push_back(make_b(s[2], s[1]));
        wants.push_back(reference(s[0], s[1], s[2], as.back(), bs.back()));
    }
    for (roda::Device *d : devs) {
        std::printf("dispositivo %s: %s (driver: %s)\n", d->info().id.c_str(), d->info().name.c_str(), d->info().driver.c_str());
        if (d->info().has_gemm) {
            for (std::size_t i = 0; i < kLimitShapes.size(); ++i)
                check_limit_gemm(*d, kLimitShapes[i], as[i], bs[i], wants[i]);
        } else {
            std::printf("  %s: gemm NÃO IMPLEMENTADO: pulado, não testado aqui\n", d->info().id.c_str());
        }
        if (d->info().has_reduce_sum)
            check_big_reduce(*d);
        else
            std::printf("  %s: reduce_sum NÃO IMPLEMENTADO: pulado, não testado aqui\n", d->info().id.c_str());
    }
    return roda_test::finish("conformance big");
}
