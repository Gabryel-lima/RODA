/**
 * @file test_power.cpp
 * @brief Testes de ::roda::cli::analyze_power (D-040, D-050): a interpretação do que se leu sobre energia, sem tocar no sistema.
 * @details Entradas de texto montadas aqui; as saídas do `nvidia-smi`, do `powerprofilesctl` e do `powercfg` são **formatos supostos** (não colados de uma máquina real: não há GPU NVIDIA nem Windows neste ambiente).
 */
#include "check.hpp"
#include "cli.hpp"

#include <string>

namespace {

using namespace roda::cli;

/** @brief O achado de um dispositivo cujo nome contém `part`, ou NULL. @param v Achados. @param part Trecho do nome. @return Ponteiro para o achado. */
const PowerFinding *find(const std::vector<PowerFinding> &v, const std::string &part) {
    for (const PowerFinding &f : v)
        if (f.device.find(part) != std::string::npos)
            return &f;
    return nullptr;
}

/** @brief AMD: `high` é o máximo; qualquer outro nível não é, e o comando e o desfazer usam o nível lido e o caminho dado. */
void test_amd() {
    PowerInputs in;
    in.cards.push_back(DrmPowerCard{"card0", "0x1002", "/sys/class/drm/card0/device", "high", "", "", ""});
    in.cards.push_back(DrmPowerCard{"card1", "0x1002", "/sys/class/drm/card1/device", "auto", "", "", ""});
    in.cards.push_back(DrmPowerCard{"card2", "0x1002", "/x", "", "", "", ""}); // sem o arquivo (driver sem o ajuste): nada a dizer
    const auto out = analyze_power(in);
    CHECK(out.size() == 2);
    const PowerFinding *hi = find(out, "card0"), *lo = find(out, "card1");
    CHECK(hi != nullptr && lo != nullptr);
    if (!hi || !lo)
        return;
    CHECK(hi->at_max == AtMax::yes && hi->raise.empty() && hi->undo.empty());
    CHECK(lo->at_max == AtMax::no);
    CHECK(lo->raise == "echo high | sudo tee /sys/class/drm/card1/device/power_dpm_force_performance_level");
    CHECK(lo->undo == "echo auto | sudo tee /sys/class/drm/card1/device/power_dpm_force_performance_level");
    CHECK(lo->basis.rfind("fact", 0) == 0);
}

/** @brief Intel (i915): teto de frequência abaixo do máximo do hardware não é o máximo; igual é; texto que não é número vira "unknown" sem inventar comando. */
void test_intel() {
    PowerInputs in;
    in.cards.push_back(DrmPowerCard{"card0", "0x8086", "/sys/class/drm/card0", "", "300", "800", "1100"});
    in.cards.push_back(DrmPowerCard{"card1", "0x8086", "/sys/class/drm/card1", "", "1100", "1100", "1100"});
    in.cards.push_back(DrmPowerCard{"card2", "0x8086", "/sys/class/drm/card2", "", "", "abc", "1100"});
    const auto out = analyze_power(in);
    CHECK(out.size() == 3);
    const PowerFinding *capped = find(out, "card0"), *full = find(out, "card1"), *junk = find(out, "card2");
    CHECK(capped && full && junk);
    if (!capped || !full || !junk)
        return;
    CHECK(capped->at_max == AtMax::no && capped->raise == "echo 1100 | sudo tee /sys/class/drm/card0/gt_max_freq_mhz" && capped->undo == "echo 800 | sudo tee /sys/class/drm/card0/gt_max_freq_mhz");
    CHECK(full->at_max == AtMax::yes && full->raise.empty());
    CHECK(junk->at_max == AtMax::unknown && junk->raise.empty());
    CHECK(capped->basis.find("NOT checked") != std::string::npos); // diz em voz alta o que não foi conferido
}

/** @brief NVIDIA: clock baixo com a placa parada **não** é "fora do máximo" (unknown); só o limite de potência abaixo do máximo é; linhas estranhas e campos "[N/A]" não inventam nada. */
void test_nvidia() {
    PowerInputs idle;
    idle.nvidia_csv = "0, NVIDIA GeForce RTX 4050 Laptop GPU, P8, 210, 3105, 45.00, 45.00\n";
    auto out = analyze_power(idle);
    CHECK(out.size() == 1 && out[0].at_max == AtMax::unknown && out[0].raise.empty());
    CHECK(out[0].state == "pstate P8, SM clock 210 of 3105 MHz, power limit 45 of 45 W");
    PowerInputs capped;
    capped.nvidia_csv = "0, NVIDIA GeForce RTX 3060, P0, 1500, 2100, 100.00, 170.00\n";
    out = analyze_power(capped);
    CHECK(out.size() == 1 && out[0].at_max == AtMax::no);
    CHECK(out[0].raise == "sudo nvidia-smi -pl 170" && out[0].undo == "sudo nvidia-smi -pl 100");
    PowerInputs near_equal; // 0,3 W de diferença é arredondamento, não limite baixo
    near_equal.nvidia_csv = "0, X, P0, 1, 2, 44.70, 45.00\n";
    CHECK(analyze_power(near_equal)[0].at_max == AtMax::unknown);
    PowerInputs na; // campos "[N/A]" (laptop sem sensor de potência) e uma linha de erro: nada inventado
    na.nvidia_csv = "0, NVIDIA GeForce RTX 4050, P8, [N/A], [N/A], [N/A], [N/A]\nNVIDIA-SMI has failed because it couldn't communicate with the NVIDIA driver.\n";
    out = analyze_power(na);
    CHECK(out.size() == 1 && out[0].at_max == AtMax::unknown && out[0].state == "pstate P8");
    PowerInputs six; // seis campos (driver sem power.max_limit): a linha é ignorada, não lida além do fim
    six.nvidia_csv = "0, A, P0, 1, 2, 50\n";
    CHECK(analyze_power(six).empty());
    PowerInputs two;
    two.nvidia_csv = "0, A, P0, 1, 2, 50, 50\n1, B, P0, 1, 2, 50, 80\n";
    out = analyze_power(two);
    CHECK(out.size() == 2 && out[0].at_max == AtMax::unknown && out[1].at_max == AtMax::no);
}

/** @brief Perfil do sistema (Linux): só `performance` é o máximo; o desfazer devolve o perfil lido. */
void test_profile() {
    PowerInputs in;
    in.profile = "balanced\n";
    auto out = analyze_power(in);
    CHECK(out.size() == 1 && out[0].at_max == AtMax::no && out[0].raise == "powerprofilesctl set performance" && out[0].undo == "powerprofilesctl set balanced");
    in.profile = "Performance\n";
    out = analyze_power(in);
    CHECK(out.size() == 1 && out[0].at_max == AtMax::yes && out[0].raise.empty());
    in.profile = "  \n";
    CHECK(analyze_power(in).empty());
}

/** @brief Windows: decide pelo GUID (o nome do plano muda com o idioma); um texto sem GUID vira "unknown". */
void test_windows() {
    PowerInputs in;
    in.windows_scheme = "Power Scheme GUID: 381b4222-f694-41f0-9685-ff5bb260df2e  (Balanced)\n";
    auto out = analyze_power(in);
    CHECK(out.size() == 1 && out[0].at_max == AtMax::no);
    CHECK(out[0].raise == "powercfg /setactive 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c" && out[0].undo == "powercfg /setactive 381b4222-f694-41f0-9685-ff5bb260df2e");
    in.windows_scheme = "GUID do Esquema de Energia: 8C5E7FDA-E8BF-4A96-9A85-A6E23A8C635C  (Alto desempenho)\n"; // português e maiúsculas
    out = analyze_power(in);
    CHECK(out.size() == 1 && out[0].at_max == AtMax::yes && out[0].raise.empty());
    in.windows_scheme = "Power Scheme GUID: e9a42b02-d5df-448d-aa00-03f14749eb61  (Ultimate Performance)\n";
    CHECK(analyze_power(in)[0].at_max == AtMax::yes);
    in.windows_scheme = "alguma coisa sem guid 1234\n";
    out = analyze_power(in);
    CHECK(out.size() == 1 && out[0].at_max == AtMax::unknown && out[0].raise.empty());
    in.windows_scheme = "Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635 (curto)\n"; // GUID com um dígito a menos não vale
    CHECK(analyze_power(in)[0].at_max == AtMax::unknown);
}

/** @brief Vendor desconhecido e entrada vazia: nada a dizer. */
void test_nothing() {
    CHECK(analyze_power(PowerInputs{}).empty());
    PowerInputs in;
    in.cards.push_back(DrmPowerCard{"card0", "0x10de", "/x", "high", "", "", ""}); // NVIDIA no sysfs: o ajuste do amdgpu não vale para ela
    CHECK(analyze_power(in).empty());
    CHECK(at_max_name(AtMax::yes) == "yes" && at_max_name(AtMax::no) == "no" && at_max_name(AtMax::unknown) == "unknown");
}

} // namespace

int main() {
    test_amd();
    test_intel();
    test_nvidia();
    test_profile();
    test_windows();
    test_nothing();
    return roda_test::finish("power");
}
