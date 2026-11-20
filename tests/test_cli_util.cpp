/**
 * @file test_cli_util.cpp
 * @brief Testes das contas puras da CLI (`src/cli/util.cpp`): a conferência do saxpy com várias aplicações
 * seguidas e o teto de sobreposição do `bench`. Sem GPU.
 */
#include "check.hpp"
#include "cli.hpp"
#include "fault_backend.hpp"

#include "roda/runtime.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <memory>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include <unistd.h>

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
    // Resultado ausente ou cortado é erro em todos os elementos, não leitura fora do vetor (já foi: segfault).
    std::vector<float> xs(8, 1.0f), ys(8, 2.0f), full(8, 4.5f);
    double e = 0.0;
    CHECK(roda::cli::saxpy_mismatches(xs, ys, full, roda::cli::kSaxpyA, e, 1) == 0);
    CHECK(roda::cli::saxpy_mismatches(xs, ys, {}, roda::cli::kSaxpyA, e, 1) == 8);
    CHECK(std::isinf(e));
    CHECK(roda::cli::saxpy_mismatches(xs, ys, std::vector<float>(7, 4.5f), roda::cli::kSaxpyA, e, 1) == 8);
    CHECK(roda::cli::saxpy_mismatches(xs, std::vector<float>(3, 2.0f), full, roda::cli::kSaxpyA, e, 1) == 8);
    CHECK(roda::cli::saxpy_mismatches({}, {}, std::vector<float>(1, 0.0f), roda::cli::kSaxpyA, e, 1) == 1);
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

/** @brief Referência do GEMM: valores conhecidos à mão, tolerância e contagem de erros (inclusive NaN e tamanho errado). */
void test_gemm_reference() {
    using roda::cli::gemm_inputs;
    using roda::cli::gemm_mismatches;
    using roda::cli::gemm_reference;
    // 2x2 à mão: A = [[1,2],[3,4]], B = [[5,6],[7,8]] -> C = [[19,22],[43,50]].
    const std::vector<float> a = {1, 2, 3, 4}, b = {5, 6, 7, 8};
    std::vector<double> ref, tol;
    gemm_reference(2, a, b, ref, tol);
    CHECK(ref.size() == 4 && ref[0] == 19.0 && ref[1] == 22.0 && ref[2] == 43.0 && ref[3] == 50.0);
    CHECK(tol.size() == 4 && tol[0] > 1e-6 && tol[0] < 1e-3); // proporcional à soma dos módulos (19 aqui)
    CHECK(gemm_mismatches({19, 22, 43, 50}, ref, tol) == 0);
    CHECK(gemm_mismatches({19, 22, 43, 51}, ref, tol) == 1);            // um elemento errado
    CHECK(gemm_mismatches({19, 22, 43, std::numeric_limits<float>::quiet_NaN()}, ref, tol) == 1); // NaN é erro
    CHECK(gemm_mismatches({19, 22, 43}, ref, tol) == ref.size());       // tamanho diferente: tudo errado
    // As entradas determinísticas: tamanho certo e não todas iguais (senão um erro de índice passaria batido).
    std::vector<float> ga, gb;
    gemm_inputs(8, ga, gb);
    CHECK(ga.size() == 64 && gb.size() == 64);
    CHECK(ga[0] != ga[1] && gb[0] != gb[1]);
    // A referência de entradas assimétricas distingue A*B de B*A (um índice trocado seria pego).
    std::vector<double> r_ab, t_ab, r_ba, t_ba;
    gemm_reference(8, ga, gb, r_ab, t_ab);
    gemm_reference(8, gb, ga, r_ba, t_ba);
    CHECK(r_ab != r_ba);
}

/** @brief Escreve um arquivo de texto, criando as pastas. @param p Caminho. @param text Conteúdo. */
void put(const std::filesystem::path &p, const std::string &text) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p) << text;
}

/** @brief A divisão em pedaços: contíguos, sem buracos, somam n, proporcionais, com pesos zero e sobras. */
void test_split_ranges() {
    using roda::cli::SplitRange;
    using roda::cli::split_ranges;
    // Confere que os pedaços cobrem [0, n) exatamente, em ordem.
    auto covers = [](const std::vector<SplitRange> &r, std::size_t n) {
        std::size_t at = 0;
        for (const auto &p : r) {
            if (p.lo != at || p.hi <= p.lo)
                return false;
            at = p.hi;
        }
        return at == n;
    };
    auto r = split_ranges(100, {1.0, 1.0});
    CHECK(r.size() == 2 && r[0].lo == 0 && r[0].hi == 50 && r[1].lo == 50 && r[1].hi == 100 && covers(r, 100));
    r = split_ranges(100, {1.0, 3.0}); // 1:3
    CHECK(r.size() == 2 && r[0].hi == 25 && covers(r, 100));
    r = split_ranges(10, {1.0, 1.0, 1.0}); // 10 não divide por 3: o último absorve a sobra
    CHECK(r.size() == 3 && covers(r, 10) && r[2].hi == 10);
    r = split_ranges(7, {0.0, 2.0, 0.0, 1.0}); // peso zero não recebe nada; o índice original é mantido
    CHECK(r.size() == 2 && r[0].device == 1 && r[1].device == 3 && covers(r, 7));
    r = split_ranges(1, {1.0, 1.0, 1.0}); // menos elementos que pedaços: pedaços vazios somem, a soma continua n
    CHECK(covers(r, 1) && !r.empty());
    CHECK(split_ranges(0, {1.0}).empty());                         // nada a repartir
    CHECK(split_ranges(10, {}).empty());                           // sem pesos
    CHECK(split_ranges(10, {0.0, -1.0}).empty());                  // nenhum peso positivo
    CHECK(split_ranges(10, {std::numeric_limits<double>::quiet_NaN(), 1.0}).size() == 1); // NaN não recebe
    // Muitos pedaços, tamanhos grandes: sempre cobre exatamente.
    std::vector<double> w;
    for (int i = 1; i <= 17; ++i)
        w.push_back(i);
    r = split_ranges(4194304, w);
    CHECK(covers(r, 4194304) && r.size() == 17);
}

/** @brief Pesos por velocidade e por pedaço: o que um teste com um dispositivo só não consegue distinguir. */
void test_split_weights() {
    using roda::cli::part_weights;
    using roda::cli::speed_weights;
    // Rápido (10 ms) e lento (40 ms): o rápido pesa 4 vezes mais.
    auto w = speed_weights({10.0, 40.0}, {true, true});
    CHECK(w.size() == 2 && std::fabs(w[0] / w[1] - 4.0) < 1e-9);
    // Quem falhou ou tem mediana não positiva não recebe nada.
    w = speed_weights({10.0, 40.0, 5.0, 0.0}, {true, false, true, true});
    CHECK(w[0] > 0.0 && w[1] == 0.0 && w[2] > 0.0 && w[3] == 0.0);
    // Lento demais (mais de kMaxShareSlowdown vezes o mais rápido válido) fica sem pedaço; no limite exato, ainda recebe. Os números são os
    // de H-041: RTX 24 ms, Intel 31,7 ms, RX 5700 pela rede 468 ms (19x).
    w = speed_weights({31.7, 24.4, 468.7}, {true, true, true});
    CHECK(w[0] > 0.0 && w[1] > 0.0 && w[2] == 0.0);
    w = speed_weights({10.0, 10.0 * roda::cli::kMaxShareSlowdown, 10.0 * roda::cli::kMaxShareSlowdown + 0.01}, {true, true, true});
    CHECK(w[0] > 0.0 && w[1] > 0.0 && w[2] == 0.0);
    // O mais rápido que falhou não conta como referência: o lento continua com o seu pedaço.
    w = speed_weights({1.0, 50.0, 60.0}, {false, true, true});
    CHECK(w[0] == 0.0 && w[1] > 0.0 && w[2] > 0.0);
    // Um pedaço por dispositivo: os pesos passam inalterados.
    auto p = part_weights({3.0, 1.0}, 2);
    CHECK(p.size() == 2 && p[0] == 3.0 && p[1] == 1.0);
    // 5 pedaços em 2 dispositivos: o 0 recebe os pedaços 0, 2, 4 (3), o 1 recebe 1 e 3 (2); o total de cada um se mantém.
    p = part_weights({6.0, 4.0}, 5);
    CHECK(p.size() == 5);
    CHECK(std::fabs(p[0] + p[2] + p[4] - 6.0) < 1e-9 && std::fabs(p[1] + p[3] - 4.0) < 1e-9);
    CHECK(std::fabs(p[0] - 2.0) < 1e-9 && std::fabs(p[1] - 2.0) < 1e-9);
    // Menos pedaços que dispositivos: só os primeiros recebem.
    p = part_weights({1.0, 1.0, 1.0}, 2);
    CHECK(p.size() == 2);
    CHECK(part_weights({}, 3).empty());
    // Fim a fim: dois dispositivos 4:1 por velocidade em 3 pedaços cobrem exatamente n, o rápido com o dobro de elementos.
    const auto r = roda::cli::split_ranges(1000, part_weights(speed_weights({10.0, 40.0}, {true, true}), 2));
    CHECK(r.size() == 2 && r[0].hi == 800 && r[1].hi == 1000);
}

/** @brief Sensores do sysfs lidos de uma árvore falsa: temperatura, nome, clock ativo e lixo ignorado. */
void test_read_sensors() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / ("roda-sensors-" + std::to_string(::getpid()));
    fs::remove_all(root);
    CHECK(roda::cli::read_sensors((root / "nao-existe").string()).empty()); // pasta ausente: vazio, sem erro
    put(root / "class/hwmon/hwmon0/name", "amdgpu\n");
    put(root / "class/hwmon/hwmon0/temp1_input", "65500\n");
    put(root / "class/hwmon/hwmon0/temp2_input", "lixo\n");      // não numérico: ignorado
    put(root / "class/hwmon/hwmon1/temp1_input", "40000\n");     // sem name: usa o nome da pasta
    put(root / "class/drm/card0/device/pp_dpm_sclk", "0: 300Mhz\n1: 1200Mhz *\n2: 1500Mhz\n");
    put(root / "class/drm/card0-DP-1/device/pp_dpm_sclk", "0: 999Mhz *\n"); // conector, não a carta: ignorado
    put(root / "class/drm/card1/device/pp_dpm_sclk", "0: 300Mhz\n1: 1200Mhz\n"); // sem "*": nenhuma ativa
    const auto r = roda::cli::read_sensors(root.string());
    auto find = [&](const std::string &name) -> const roda::cli::SensorReading * {
        for (const auto &x : r)
            if (x.name == name)
                return &x;
        return nullptr;
    };
    const auto *t0 = find("hwmon/amdgpu/temp1");
    CHECK(t0 && std::fabs(t0->value - 65.5) < 1e-9 && t0->unit == "C");
    CHECK(find("hwmon/amdgpu/temp2") == nullptr);
    const auto *t1 = find("hwmon/hwmon1/temp1");
    CHECK(t1 && std::fabs(t1->value - 40.0) < 1e-9);
    const auto *c0 = find("drm/card0/sclk");
    CHECK(c0 && std::fabs(c0->value - 1200.0) < 1e-9 && c0->unit == "MHz");
    CHECK(find("drm/card0-DP-1/sclk") == nullptr);
    CHECK(find("drm/card1/sclk") == nullptr);
    CHECK(r.size() == 3);
    fs::remove_all(root);
}

/** @brief Filtro PCI dos sensores (H-022): só o `hwmon` e a carta `drm` da GPU pedida; lixo e ausência de ID excluem. */
void test_read_sensors_pci_filter() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / ("roda-sensors-pci-" + std::to_string(::getpid()));
    fs::remove_all(root);
    put(root / "class/hwmon/hwmon0/name", "amdgpu\n");
    put(root / "class/hwmon/hwmon0/temp1_input", "65500\n");
    put(root / "class/hwmon/hwmon0/device/vendor", "0x1002\n");
    put(root / "class/hwmon/hwmon0/device/device", "0x731f\n");
    put(root / "class/hwmon/hwmon1/name", "nouveau\n");
    put(root / "class/hwmon/hwmon1/temp1_input", "50000\n");
    put(root / "class/hwmon/hwmon1/device/vendor", "0x10de\n");
    put(root / "class/hwmon/hwmon1/device/device", "0x28a1\n");
    put(root / "class/hwmon/hwmon2/name", "coretemp\n");           // CPU: sem device/vendor
    put(root / "class/hwmon/hwmon2/temp1_input", "70000\n");
    put(root / "class/hwmon/hwmon3/name", "lixo\n");              // vendor ilegível: não casa
    put(root / "class/hwmon/hwmon3/temp1_input", "30000\n");
    put(root / "class/hwmon/hwmon3/device/vendor", "banana\n");
    put(root / "class/hwmon/hwmon3/device/device", "0x731f\n");
    put(root / "class/drm/card0/device/pp_dpm_sclk", "0: 1200Mhz *\n");
    put(root / "class/drm/card0/device/vendor", "0x1002\n");
    put(root / "class/drm/card0/device/device", "0x731f\n");
    put(root / "class/drm/card1/device/pp_dpm_sclk", "0: 999Mhz *\n");
    put(root / "class/drm/card1/device/vendor", "0x10de\n");
    put(root / "class/drm/card1/device/device", "0x28a1\n");
    auto names = [](const std::vector<roda::cli::SensorReading> &v) {
        std::vector<std::string> n;
        for (const auto &x : v)
            n.push_back(x.name);
        return n;
    };
    const auto amd = names(roda::cli::read_sensors(root.string(), 0x1002, 0x731f));
    CHECK((amd == std::vector<std::string>{"hwmon/amdgpu/temp1", "drm/card0/sclk"}));
    const auto nv = names(roda::cli::read_sensors(root.string(), 0x10de, 0x28a1));
    CHECK((nv == std::vector<std::string>{"hwmon/nouveau/temp1", "drm/card1/sclk"}));
    CHECK(roda::cli::read_sensors(root.string(), 0x1002, 0x9999).empty()); // modelo que não existe: nada
    CHECK(roda::cli::read_sensors(root.string(), 0x8086, 0x1).empty());    // fabricante sem sensor: nada, sem erro
    CHECK(roda::cli::read_sensors(root.string()).size() == 6);             // sem filtro: 4 temperaturas e 2 clocks, como antes
    fs::remove_all(root);
}

/** @brief Filtro por endereço PCI (D-054): duas placas do MESMO modelo (mesmos IDs) saem separadas pelo `PCI_SLOT_NAME` do `uevent`. */
void test_read_sensors_pci_address() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / ("roda-sensors-addr-" + std::to_string(::getpid()));
    fs::remove_all(root);
    for (int i = 0; i < 2; ++i) { // duas RX 5700 iguais: 0x1002:0x731f, em 0000:03:00.0 e 0000:0b:00.0
        const std::string n = std::to_string(i), slot = i == 0 ? "0000:03:00.0" : "0000:0b:00.0";
        put(root / ("class/hwmon/hwmon" + n + "/name"), "amdgpu\n");
        put(root / ("class/hwmon/hwmon" + n + "/temp1_input"), i == 0 ? "60000\n" : "80000\n");
        put(root / ("class/hwmon/hwmon" + n + "/device/vendor"), "0x1002\n");
        put(root / ("class/hwmon/hwmon" + n + "/device/device"), "0x731f\n");
        put(root / ("class/hwmon/hwmon" + n + "/device/uevent"), "DRIVER=amdgpu\nPCI_SLOT_NAME=" + slot + "\n");
        put(root / ("class/drm/card" + n + "/device/pp_dpm_sclk"), i == 0 ? "0: 1000Mhz *\n" : "0: 1900Mhz *\n");
        put(root / ("class/drm/card" + n + "/device/vendor"), "0x1002\n");
        put(root / ("class/drm/card" + n + "/device/device"), "0x731f\n");
        put(root / ("class/drm/card" + n + "/device/uevent"), "PCI_SLOT_NAME=" + slot + "\n");
    }
    auto vals = [](const std::vector<roda::cli::SensorReading> &v) {
        std::vector<double> n;
        for (const auto &x : v)
            n.push_back(x.value);
        return n;
    };
    // só pelos IDs as duas placas se confundem (o comportamento de antes): 4 leituras
    CHECK(roda::cli::read_sensors(root.string(), 0x1002, 0x731f).size() == 4);
    // pelo endereço, cada uma vê só as suas
    CHECK((vals(roda::cli::read_sensors(root.string(), 0x1002, 0x731f, "0000:03:00.0")) == std::vector<double>{60.0, 1000.0}));
    CHECK((vals(roda::cli::read_sensors(root.string(), 0x1002, 0x731f, "0000:0b:00.0")) == std::vector<double>{80.0, 1900.0}));
    // o endereço decide sozinho (IDs de outro modelo não atrapalham) e prefixo não casa
    CHECK(roda::cli::read_sensors(root.string(), 0x10de, 0x1, "0000:0b:00.0").size() == 2);
    CHECK(roda::cli::read_sensors(root.string(), 0x1002, 0x731f, "0000:0b:00").empty());
    CHECK(roda::cli::read_sensors(root.string(), 0x1002, 0x731f, "0000:ff:00.0").empty()); // endereço que não existe: nada
    fs::remove(root / "class/hwmon/hwmon0/device/uevent");                                 // sem uevent: não casa, sem erro
    CHECK(roda::cli::read_sensors(root.string(), 0x1002, 0x731f, "0000:03:00.0").size() == 1); // só o clock da carta 0 sobra
    fs::remove_all(root);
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

/** @brief Fabricante pelo ID PCI e a linha "o que é" de cada tipo de dispositivo (cabeçalho dos logs). */
void test_device_labels() {
    using roda::DeviceInfo;
    using roda::DeviceType;
    CHECK(roda::cli::vendor_name(0x10DE) == "NVIDIA");
    CHECK(roda::cli::vendor_name(0x1002) == "AMD");
    CHECK(roda::cli::vendor_name(0x8086) == "Intel");
    CHECK(roda::cli::vendor_name(0) == "n/a");
    CHECK(roda::cli::vendor_name(0x1234) == "unknown");
    DeviceInfo nv;
    nv.backend = "vulkan";
    nv.type = DeviceType::discrete_gpu;
    nv.vendor_id = 0x10DE;
    nv.api_version = "1.4.329";
    nv.driver = "NVIDIA 595.99.02";
    const std::string d = roda::cli::device_detail(nv);
    // A NVIDIA diz o fabricante, que é usada pelo Vulkan e qual o driver da GPU: nada de "driver Vulkan" solto.
    CHECK(d.find("NVIDIA") != std::string::npos);
    CHECK(d.find("used through Vulkan 1.4.329") != std::string::npos);
    CHECK(d.find("GPU driver: NVIDIA 595.99.02") != std::string::npos);
    DeviceInfo sw = nv;
    sw.is_software = true;
    sw.vendor_id = 0x10005;
    sw.type = DeviceType::cpu;
    CHECK(roda::cli::device_detail(sw).find("emulated on the CPU") != std::string::npos);
    DeviceInfo cpu;
    cpu.backend = "cpu";
    cpu.type = DeviceType::cpu;
    cpu.driver = "roda reference kernels (C++)";
    CHECK(roda::cli::device_detail(cpu).rfind("CPU, ", 0) == 0);
}

/** @brief As opções do runtime de um caso do spread: a duplicação só liga com `--policy hedge`, e a política da fila passa adiante. */
void test_spread_runtime_options() {
    roda::cli::SpreadOptions plain;
    CHECK(!roda::cli::spread_runtime_options(plain).hedge);
    CHECK(roda::cli::spread_runtime_options(plain).policy == roda::SchedPolicy::pull);
    roda::cli::SpreadOptions cost;
    cost.policy = roda::SchedPolicy::cost_aware;
    CHECK(!roda::cli::spread_runtime_options(cost).hedge);
    CHECK(roda::cli::spread_runtime_options(cost).policy == roda::SchedPolicy::cost_aware);
    roda::cli::SpreadOptions hedge;
    hedge.hedge = true;
    CHECK(roda::cli::spread_runtime_options(hedge).hedge);
    CHECK(roda::cli::spread_runtime_options(hedge).policy == roda::SchedPolicy::pull);
}

/** @brief Quanto o teste da duplicação espera pelo resultado antes de declarar falha, em segundos (a duplicata leva milissegundos; folga para máquina carregada e sanitizadores). */
constexpr int kHedgeWaitSeconds = 20;

/** @brief Solta o que o teste segura ao sair do escopo: uma falha de CHECK não pode deixar o destrutor do runtime esperando. */
struct ReleaseOnExit {
    std::shared_ptr<std::atomic<bool>> hold; /**< Portão do saxpy do dispositivo lento. */
    std::shared_ptr<std::promise<void>> gate; /**< Portão da tarefa que segura o rápido. */
    bool gate_open = false;                   /**< true depois de aberto (um promise só aceita um valor). */
    /** @brief Abre o portão do rápido, uma vez. */
    void open_gate() {
        if (!gate_open) {
            gate->set_value();
            gate_open = true;
        }
    }
    ~ReleaseOnExit() {
        hold->store(false);
        open_gate();
    }
};

/**
 * @brief Tarefa do spread duplicada (D-032): a duplicata vence com a original ainda parada, cada tentativa escreve só na
 *        posição dela, e a conferência lê a da tentativa vencedora.
 * @details Dois dispositivos falsos, o 0 lento (20 ms por saxpy) e o 1 rápido. Nenhuma ordem depende de tempo: o rápido fica
 * preso numa tarefa explícita até o lento ter entrado no saxpy da tarefa do spread (contador `ops`), e o saxpy do lento fica
 * parado num portão até o teste soltar, depois de olhar as saídas.
 */
void test_spread_hedge_reads_winner() {
    auto hold = std::make_shared<std::atomic<bool>>(false);
    roda_test::FaultSpec slow;
    slow.name = "slow";
    slow.delay_ms = 20;
    slow.hold_saxpy = hold;
    roda_test::FaultSpec fast;
    fast.name = "fast";
    fast.delay_ms = 1;
    roda::Registry reg;
    reg.add(std::make_unique<roda_test::FaultBackend>(std::vector{slow, fast}));
    reg.probe();
    auto &slow_dev = static_cast<roda_test::FaultDevice &>(*reg.find("fault:0"));

    auto in = std::make_shared<roda::cli::SpreadInputs>();
    in->x.resize(64);
    in->y.resize(64);
    roda::cli::saxpy_inputs(in->x, in->y);
    auto outs = std::make_shared<roda::cli::SpreadOutputs>(3);

    roda::cli::SpreadOptions opt;
    opt.hedge = true;
    roda::Runtime rt(reg, roda::cli::spread_runtime_options(opt));
    // Declarado DEPOIS do runtime, para ser destruído antes dele: o destrutor do runtime espera as tarefas, e uma tarefa
    // presa num portão que só abriria depois travaria a saída (aconteceu: uma falha virava travamento).
    ReleaseOnExit release{hold, std::make_shared<std::promise<void>>()};

    // Uma tarefa explícita em cada dispositivo dá a média de que a duplicação precisa (sem média, não duplica).
    std::size_t warm = 1;
    for (const char *id : {"fault:0", "fault:1"}) {
        roda::TaskOptions o;
        o.placement = roda::Placement::on(id);
        roda::HedgedTaskFn fn = roda::cli::spread_task(in, outs, warm);
        auto r = rt.submit([fn](roda::Device &d) { return fn(d, 0); }, o).get();
        CHECK_OK(r.status);
        CHECK(!(*outs)[warm][0].empty() && (*outs)[warm][1].empty()); // tentativa 0 escreve na posição 0
        ++warm;
    }

    // Segura o rápido; a tarefa falha de propósito ao soltar, para não entrar na média dele.
    hold->store(true);
    auto started = std::make_shared<std::promise<void>>();
    std::shared_future<void> gate_f = release.gate->get_future().share();
    roda::TaskOptions on_fast;
    on_fast.placement = roda::Placement::on("fault:1");
    auto holding = rt.submit(
        [started, gate_f](roda::Device &) -> roda::Status {
            started->set_value();
            gate_f.wait();
            return roda::Status(roda::Errc::invalid_argument, "hold task");
        },
        on_fast);
    started->get_future().wait();

    // Só o lento está livre: ele pega a tarefa e para no saxpy (2 create + 2 write + 1 saxpy = 5 operações).
    const int ops_before = slow_dev.ops.load();
    auto fut = rt.submit_hedged(roda::cli::spread_task(in, outs, 0));
    while (slow_dev.ops.load() < ops_before + 5)
        std::this_thread::yield();
    release.open_gate(); // o rápido fica ocioso, com a fila vazia e média melhor: duplica

    // Pronto no primeiro sucesso, com a original ainda parada no portão. O prazo só limita a falha: sem a duplicata o
    // futuro nunca ficaria pronto (a original está presa) e o teste travaria em vez de cair.
    const bool duplicated_in_time = fut.wait_for(std::chrono::seconds(kHedgeWaitSeconds)) == std::future_status::ready;
    CHECK(duplicated_in_time);
    if (!duplicated_in_time)
        return; // o ReleaseOnExit solta a original e o runtime termina
    roda::TaskResult r = fut.get();
    CHECK_OK(r.status);
    CHECK(r.hedged);
    CHECK(r.winner_attempt == 1);
    CHECK(r.device_id == "fault:1");
    CHECK((*outs)[0][0].empty());  // a original não terminou: a posição dela segue vazia
    CHECK(!(*outs)[0][1].empty()); // a duplicata escreveu na dela
    double err = 0.0;
    const std::vector<float> &won = roda::cli::spread_result(*outs, 0, r.winner_attempt);
    CHECK(roda::cli::saxpy_mismatches(in->x, in->y, won, roda::cli::kSaxpyA, err, 1) == 0);
    // Ler a tentativa errada é ler um resultado que não existe: a conferência acusa.
    CHECK(roda::cli::saxpy_mismatches(in->x, in->y, roda::cli::spread_result(*outs, 0, 0), roda::cli::kSaxpyA, err, 1) != 0);
    CHECK(roda::cli::spread_result(*outs, 99, 0).empty());                         // tarefa fora da faixa
    CHECK(roda::cli::spread_result(*outs, 0, roda::cli::kSpreadAttempts).empty()); // tentativa fora da faixa

    hold->store(false); // a perdedora termina e escreve só na posição dela
    rt.wait_idle();
    CHECK(!(*outs)[0][0].empty());
    CHECK(roda::cli::saxpy_mismatches(in->x, in->y, roda::cli::spread_result(*outs, 0, 1), roda::cli::kSaxpyA, err, 1) == 0);
    CHECK(holding.get().status.code() == roda::Errc::invalid_argument);

    // Tentativa sem posição de saída é erro, não escrita fora do vetor.
    roda::HedgedTaskFn fn = roda::cli::spread_task(in, outs, 0);
    CHECK(fn(*reg.find("fault:1"), static_cast<unsigned>(roda::cli::kSpreadAttempts)).code() == roda::Errc::internal);
}

/**
 * @brief `roda matmul` (D-061): o mapeamento das opções do comando para as da biblioteca (campo a campo), as linhas amostradas e a conferência
 * contra um oráculo independente (o produto de 2x2 feito à mão e um produto em double escrito aqui, não o código testado).
 */
void test_matmul_cmd() {
    using namespace roda::cli;
    // Opções: cada campo do comando chega à biblioteca, e o que não foi pedido fica no padrão dela.
    {
        MatmulCmdOptions o;
        const roda::MatmulOptions m = matmul_options_from(o);
        CHECK(m.parts == 0 && m.allow_software && m.only.empty() && !m.skip_slow && !m.decreasing);
        CHECK(m.max_attempts == roda::MatmulOptions{}.max_attempts);
        o.parts = 7;
        o.gpu_only = true;
        o.device = "vulkan:1";
        o.skip_slow = true;
        o.decreasing = true;
        const roda::MatmulOptions n = matmul_options_from(o);
        CHECK(n.parts == 7 && !n.allow_software && n.only == std::vector<std::string>{"vulkan:1"} && n.skip_slow && n.decreasing);
        MatmulCmdOptions only_skip;
        only_skip.skip_slow = true;
        const roda::MatmulOptions s = matmul_options_from(only_skip);
        CHECK(s.skip_slow && !s.decreasing); // os dois não se confundem
        MatmulCmdOptions only_dec;
        only_dec.decreasing = true;
        const roda::MatmulOptions d = matmul_options_from(only_dec);
        CHECK(d.decreasing && !d.skip_slow);
    }
    // Linhas amostradas: crescentes, sem repetição, com a primeira e a última, no máximo kMatmulSampleRows.
    CHECK(matmul_sample_rows(0).empty());
    CHECK(matmul_sample_rows(1) == std::vector<std::size_t>{0});
    CHECK(matmul_sample_rows(2) == (std::vector<std::size_t>{0, 1}));
    CHECK(matmul_sample_rows(5) == (std::vector<std::size_t>{0, 1, 2, 3, 4}));
    CHECK(matmul_sample_rows(20) == (std::vector<std::size_t>{0, 2, 5, 8, 10, 13, 16, 19}));
    for (const std::size_t dim : {std::size_t{3}, std::size_t{8}, std::size_t{9}, std::size_t{1000}, std::size_t{4096}}) {
        const auto rows = matmul_sample_rows(dim);
        CHECK(!rows.empty() && rows.size() <= kMatmulSampleRows && rows.front() == 0 && rows.back() == dim - 1);
        for (std::size_t i = 1; i < rows.size(); ++i)
            CHECK(rows[i] > rows[i - 1]);
    }
    // Conferência: 2x2 feito à mão, [[1,2],[3,4]]·[[5,6],[7,8]] = [[19,22],[43,50]].
    {
        const std::vector<float> a{1, 2, 3, 4}, b{5, 6, 7, 8};
        double worst = -1;
        CHECK(matmul_sample_mismatches(2, a, b, {19, 22, 43, 50}, worst) == 0 && worst == 0.0);
        CHECK(matmul_sample_mismatches(2, a, b, {19, 22, 43, 51}, worst) == 1 && worst == 1.0);                 // um elemento errado
        CHECK(matmul_sample_mismatches(2, a, b, {19, 22, 43, std::numeric_limits<float>::quiet_NaN()}, worst) == 1 &&
              std::isinf(worst));                                                                              // NaN (bloco nunca escrito) é erro
        CHECK(matmul_sample_mismatches(2, a, b, {19, 22, 43}, worst) >= 1 && std::isinf(worst));               // tamanho errado
        CHECK(matmul_sample_mismatches(2, a, b, {19, 22, 43, 50 + 1e-9f}, worst) == 0);                         // dentro da tolerância
    }
    // Contra um produto em double escrito aqui: tudo certo passa; um erro numa linha amostrada cai; numa linha NÃO amostrada passa (o limite da amostra).
    {
        const std::size_t dim = 20;
        std::vector<float> a, b;
        gemm_inputs(dim, a, b);
        std::vector<float> c(dim * dim);
        for (std::size_t i = 0; i < dim; ++i)
            for (std::size_t j = 0; j < dim; ++j) {
                double s = 0.0;
                for (std::size_t k = 0; k < dim; ++k)
                    s += static_cast<double>(a[i * dim + k]) * b[k * dim + j];
                c[i * dim + j] = static_cast<float>(s);
            }
        double worst = 0.0;
        CHECK(matmul_sample_mismatches(dim, a, b, c, worst) == 0);
        std::vector<float> bad = c;
        bad[10 * dim + 3] += 1.0f; // a linha 10 é amostrada
        CHECK(matmul_sample_mismatches(dim, a, b, bad, worst) == 1);
        std::vector<float> unsampled = c;
        unsampled[1 * dim + 3] += 1.0f; // a linha 1 não é: o limite declarado em D-061
        CHECK(matmul_sample_mismatches(dim, a, b, unsampled, worst) == 0);
        std::vector<float> never_written = c;
        for (std::size_t j = 0; j < dim; ++j)
            never_written[13 * dim + j] = std::numeric_limits<float>::quiet_NaN(); // uma linha amostrada que nenhum bloco escreveu
        CHECK(matmul_sample_mismatches(dim, a, b, never_written, worst) == dim);
    }
}

} // namespace

int main() {
    test_device_labels();
    test_single_pass();
    test_many_passes();
    test_overlap_ceiling();
    test_gemm_reference();
    test_read_sensors();
    test_read_sensors_pci_filter();
    test_read_sensors_pci_address();
    test_split_ranges();
    test_split_weights();
    test_spread_runtime_options();
    test_spread_hedge_reads_winner();
    test_matmul_cmd();
    if (g_failures) {
        std::fprintf(stderr, "test_cli_util: %d falha(s)\n", g_failures);
        return 1;
    }
    std::printf("test_cli_util: ok\n");
    return 0;
}
