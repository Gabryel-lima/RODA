/**
 * @file test_cli_util.cpp
 * @brief Testes das contas puras da CLI (`src/cli/util.cpp`): a conferência do saxpy com várias aplicações
 * seguidas e o teto de sobreposição do `bench`. Sem GPU.
 */
#include "check.hpp"
#include "cli.hpp"

#include <cmath>
#include <limits>
#include <vector>

namespace {

using roda::cli::kMaxSaxpyIters;
using roda::cli::kSaxpyA;

/** @brief Elementos dos vetores de teste (1 a 2^20; um valor que cobre mais de um ciclo dos padrões de entrada). */
constexpr std::size_t kN = 5000;

/**
 * @brief Aplica o saxpy `iters` vezes em float, como o dispositivo faria (uma passada por vez, arredondando).
 * @param x Entrada. @param y0 y inicial. @param iters Passadas (>= 1). @param fused true usa fma (um arredondamento por passo).
 * @return O y final.
 */
std::vector<float> run_saxpy(const std::vector<float> &x, const std::vector<float> &y0, unsigned iters, bool fused) {
    std::vector<float> y = y0;
    for (unsigned k = 0; k < iters; ++k)
        for (std::size_t i = 0; i < x.size(); ++i)
            y[i] = fused ? std::fma(kSaxpyA, x[i], y[i]) : kSaxpyA * x[i] + y[i];
    return y;
}

/** @brief Uma passada exata passa, e um erro de verdade (resultado de a diferente) é pego. */
void test_single_pass() {
    std::vector<float> x(kN), y(kN);
    roda::cli::saxpy_inputs(x, y);
    double err = 0.0;
    CHECK(roda::cli::saxpy_mismatches(x, y, run_saxpy(x, y, 1, true), kSaxpyA, err) == 0);
    CHECK(roda::cli::saxpy_mismatches(x, y, run_saxpy(x, y, 1, false), kSaxpyA, err, 1) == 0);
    // iters = 0 é tratado como 1.
    CHECK(roda::cli::saxpy_mismatches(x, y, run_saxpy(x, y, 1, true), kSaxpyA, err, 0) == 0);
    // y sem o saxpy aplicado: tem de falhar (senão a conferência não confere nada).
    CHECK(roda::cli::saxpy_mismatches(x, y, y, kSaxpyA, err) > 0);
    // Um elemento estragado: exatamente um erro.
    auto bad = run_saxpy(x, y, 1, true);
    bad[17] += 1.0f;
    CHECK(roda::cli::saxpy_mismatches(x, y, bad, kSaxpyA, err) == 1);
    // NaN conta como erro.
    bad = run_saxpy(x, y, 1, true);
    bad[3] = std::numeric_limits<float>::quiet_NaN();
    CHECK(roda::cli::saxpy_mismatches(x, y, bad, kSaxpyA, err) >= 1);
}

/** @brief Várias passadas: o arredondamento acumulado (com ou sem fma) é aceito; erro de verdade não. */
void test_many_passes() {
    std::vector<float> x(kN), y(kN);
    roda::cli::saxpy_inputs(x, y);
    double err = 0.0;
    for (unsigned iters : {2u, 8u, kMaxSaxpyIters}) {
        CHECK(roda::cli::saxpy_mismatches(x, y, run_saxpy(x, y, iters, true), kSaxpyA, err, iters) == 0);
        CHECK(roda::cli::saxpy_mismatches(x, y, run_saxpy(x, y, iters, false), kSaxpyA, err, iters) == 0);
        // Resultado de menos uma passada: tem de ser recusado.
        CHECK(roda::cli::saxpy_mismatches(x, y, run_saxpy(x, y, iters - 1, true), kSaxpyA, err, iters) > 0);
        // Um elemento claramente errado continua sendo pego.
        auto bad = run_saxpy(x, y, iters, true);
        bad[100] += 1.0f;
        CHECK(roda::cli::saxpy_mismatches(x, y, bad, kSaxpyA, err, iters) >= 1);
    }
    // Cancelamento com arredondamento de verdade: y intermediário em ~48000 que termina perto de zero
    // (y0 = 64 * 2,5 * 300,1). O erro absoluto de cada passo (~3e-3) se acumula, e relativo ao valor final
    // (< 1) passaria de kRelTol: só o limite de acúmulo aceita. Sem ele, este caso falha.
    std::vector<float> xs(kN, -300.1f), ys(kN, 48016.0f);
    CHECK(roda::cli::saxpy_mismatches(xs, ys, run_saxpy(xs, ys, kMaxSaxpyIters, false), kSaxpyA, err, kMaxSaxpyIters) == 0);
    CHECK(roda::cli::saxpy_mismatches(xs, ys, run_saxpy(xs, ys, kMaxSaxpyIters, true), kSaxpyA, err, kMaxSaxpyIters) == 0);
    // Mesmo com a folga do acúmulo, um resultado errado por muito (uma passada a menos) é recusado.
    CHECK(roda::cli::saxpy_mismatches(xs, ys, run_saxpy(xs, ys, kMaxSaxpyIters - 1, false), kSaxpyA, err, kMaxSaxpyIters) > 0);
}

/** @brief O teto de sobreposição: fórmula, simetria, limites e entradas sem medida. */
void test_overlap_ceiling() {
    using roda::cli::overlap_ceiling;
    CHECK(std::fabs(overlap_ceiling(1.0, 1.0) - 0.5) < 1e-12);   // tempos iguais: o máximo, metade
    CHECK(std::fabs(overlap_ceiling(3.0, 1.0) - 0.25) < 1e-12);  // min/(soma) = 1/4
    CHECK(std::fabs(overlap_ceiling(1.0, 3.0) - 0.25) < 1e-12);  // simétrica
    CHECK(overlap_ceiling(1e9, 1e-9) < 1e-12);                   // um lado desprezível: teto quase zero
    CHECK(overlap_ceiling(0.0, 5.0) == 0.0);                     // sem medida, sem teto
    CHECK(overlap_ceiling(5.0, 0.0) == 0.0);
    CHECK(overlap_ceiling(-1.0, 5.0) == 0.0);
    CHECK(overlap_ceiling(std::numeric_limits<double>::quiet_NaN(), 5.0) == 0.0);
    CHECK(overlap_ceiling(5.0, std::numeric_limits<double>::quiet_NaN()) == 0.0);
}

} // namespace

int main() {
    test_single_pass();
    test_many_passes();
    test_overlap_ceiling();
    if (g_failures) {
        std::fprintf(stderr, "test_cli_util: %d falha(s)\n", g_failures);
        return 1;
    }
    std::printf("test_cli_util: ok\n");
    return 0;
}
