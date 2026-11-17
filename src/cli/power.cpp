/**
 * @file power.cpp
 * @brief Análise do nível de energia das placas (D-040, D-050): AMD, Intel integrada e NVIDIA no Linux, e o plano de energia no Windows; a partir de textos já lidos, sem tocar no sistema.
 */
#include "cli.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <format>
#include <sstream>

namespace roda::cli {
namespace {

/** @brief Vendor PCI da AMD. */
constexpr std::string_view kAmdVendor = "0x1002";
/** @brief Vendor PCI da Intel. */
constexpr std::string_view kIntelVendor = "0x8086";
/** @brief GUID do plano "Alto desempenho" do Windows (o mesmo em todo idioma). */
constexpr std::string_view kWinHighPerformance = "8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c";
/** @brief GUID do plano "Desempenho máximo" (Ultimate Performance) do Windows. */
constexpr std::string_view kWinUltimate = "e9a42b02-d5df-448d-aa00-03f14749eb61";

/** @brief Tira espaços e quebras de linha das pontas. @param s Texto. @return O texto aparado. */
std::string trim(std::string s) {
    const auto not_space = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    return s;
}

/** @brief Minúsculas ASCII. @param s Texto. @return Cópia em minúsculas. */
std::string lower(std::string s) {
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/** @brief Lê um número inteiro de um texto aparado. @param s Texto. @param[out] v Recebe o valor. @return true se o texto inteiro é um inteiro >= 0. */
bool parse_uint(const std::string &s, unsigned long long &v) {
    const std::string t = trim(s);
    if (t.empty())
        return false;
    const auto [end, ec] = std::from_chars(t.data(), t.data() + t.size(), v);
    return ec == std::errc{} && end == t.data() + t.size();
}

/** @brief Lê um decimal ("45.00", "[N/A]" não vale). @param s Texto. @param[out] v Recebe o valor. @return true se o texto inteiro é um número finito >= 0. */
bool parse_double(const std::string &s, double &v) {
    const std::string t = trim(s);
    if (t.empty())
        return false;
    char *end = nullptr;
    v = std::strtod(t.c_str(), &end);
    return end == t.c_str() + t.size() && std::isfinite(v) && v >= 0;
}

/** @brief Divide uma linha CSV simples (sem aspas) em campos aparados. @param line A linha. @return Os campos. */
std::vector<std::string> split_csv(const std::string &line) {
    std::vector<std::string> out;
    std::string cur;
    std::istringstream in(line);
    while (std::getline(in, cur, ','))
        out.push_back(trim(cur));
    if (!line.empty() && line.back() == ',')
        out.emplace_back();
    return out;
}

} // namespace

std::vector<PowerFinding> analyze_power(const PowerInputs &in) {
    std::vector<PowerFinding> out;
    // AMD e Intel integrada, pelo sysfs da DRM.
    for (const DrmPowerCard &c : in.cards) {
        if (c.vendor == kAmdVendor && !c.amd_level.empty()) {
            PowerFinding f;
            f.device = std::format("{} (AMD, amdgpu)", c.name);
            f.state = std::format("power_dpm_force_performance_level = {}", c.amd_level);
            f.at_max = c.amd_level == "high" ? AtMax::yes : AtMax::no;
            f.basis = "fact: read from the sysfs; 'high' was measured to be 2.6x faster than 'auto' on an RX 5700 (H-042)";
            if (f.at_max == AtMax::no) {
                f.raise = std::format("echo high | sudo tee {}/power_dpm_force_performance_level", c.path);
                f.undo = std::format("echo {} | sudo tee {}/power_dpm_force_performance_level", c.amd_level, c.path);
            }
            out.push_back(std::move(f));
        } else if (c.vendor == kIntelVendor && !c.i915_max.empty() && !c.i915_rp0.empty()) {
            unsigned long long cap = 0, hw = 0, cur = 0;
            const bool known = parse_uint(c.i915_max, cap) && parse_uint(c.i915_rp0, hw);
            PowerFinding f;
            f.device = std::format("{} (Intel, i915)", c.name);
            if (!known) {
                f.state = "gt_max_freq_mhz / gt_RP0_freq_mhz could not be read as numbers";
                f.at_max = AtMax::unknown;
                f.basis = "unknown: unreadable sysfs values";
            } else {
                const bool have_cur = parse_uint(c.i915_cur, cur);
                f.state = std::format("frequency cap {} MHz, hardware maximum (RP0) {} MHz{}", cap, hw, have_cur ? std::format(", now {} MHz (idle clocks are low by design)", cur) : "");
                f.at_max = cap >= hw ? AtMax::yes : AtMax::no;
                f.basis = "inference: the i915 sysfs names (gt_max_freq_mhz, gt_RP0_freq_mhz) are from memory of the kernel documentation and were NOT checked against a source or measured here";
                if (f.at_max == AtMax::no) {
                    f.raise = std::format("echo {} | sudo tee {}/gt_max_freq_mhz", hw, c.path);
                    f.undo = std::format("echo {} | sudo tee {}/gt_max_freq_mhz", cap, c.path);
                }
            }
            out.push_back(std::move(f));
        }
    }
    // NVIDIA, pela saída de `nvidia-smi --query-gpu=index,name,pstate,clocks.sm,clocks.max.sm,power.limit,power.max_limit --format=csv,noheader,nounits`.
    std::istringstream smi(in.nvidia_csv);
    std::string line;
    while (std::getline(smi, line)) {
        const std::vector<std::string> f = split_csv(line);
        if (f.size() != 7)
            continue; // linha estranha (mensagem de erro, driver sem o campo): não inventa nada
        PowerFinding p;
        p.device = std::format("NVIDIA GPU {} ({})", f[0], f[1]);
        double limit = 0, max_limit = 0;
        unsigned long long sm = 0, sm_max = 0;
        const bool clocks = parse_uint(f[3], sm) && parse_uint(f[4], sm_max);
        const bool power = parse_double(f[5], limit) && parse_double(f[6], max_limit);
        p.state = std::format("pstate {}{}{}", f[2], clocks ? std::format(", SM clock {} of {} MHz", sm, sm_max) : "", power ? std::format(", power limit {:.0f} of {:.0f} W", limit, max_limit) : "");
        if (power && limit + 0.5 < max_limit) {
            p.at_max = AtMax::no;
            p.raise = std::format("sudo nvidia-smi -pl {:.0f}", max_limit);
            p.undo = std::format("sudo nvidia-smi -pl {:.0f}", limit);
            p.basis = "inference: the power limit is below the card's maximum; nvidia-smi option names are from memory and were NOT checked against NVIDIA's documentation (the site was unreachable here); never run on a GPU from this program";
        } else {
            // Um clock baixo com a placa parada é normal (P8): não diz nada sobre a carga. Só se afirma o que se leu.
            p.at_max = AtMax::unknown;
            p.basis = "unknown: an idle NVIDIA GPU runs low clocks by design, so one reading says nothing about the load; whether a clock lock (sudo nvidia-smi -lgc MAX,MAX; undo: sudo nvidia-smi -rgc) helps RODA was NOT measured";
        }
        out.push_back(std::move(p));
    }
    // Perfil de energia do sistema (Linux, power-profiles-daemon): vale para qualquer placa, e é o que o notebook costuma limitar.
    const std::string prof = lower(trim(in.profile));
    if (!prof.empty()) {
        PowerFinding p;
        p.device = "system power profile (Linux)";
        p.state = prof;
        p.at_max = prof == "performance" ? AtMax::yes : AtMax::no;
        p.basis = "inference: 'powerprofilesctl' names are from memory; whether this profile changes RODA's speed was NOT measured";
        if (p.at_max == AtMax::no) {
            p.raise = "powerprofilesctl set performance";
            p.undo = std::format("powerprofilesctl set {}", prof);
        }
        out.push_back(std::move(p));
    }
    // Plano de energia do Windows: o GUID vale em qualquer idioma (o nome do plano muda).
    if (!in.windows_scheme.empty()) {
        const std::string t = lower(in.windows_scheme);
        std::string guid;
        // Procura o primeiro token com cara de GUID (8-4-4-4-12).
        for (std::size_t i = 0; i + 36 <= t.size(); ++i) {
            const std::string cand = t.substr(i, 36);
            bool ok = true;
            for (std::size_t k = 0; k < 36 && ok; ++k) {
                const char ch = cand[k];
                ok = (k == 8 || k == 13 || k == 18 || k == 23) ? ch == '-' : std::isxdigit(static_cast<unsigned char>(ch)) != 0;
            }
            if (ok) {
                guid = cand;
                break;
            }
        }
        PowerFinding p;
        p.device = "Windows power scheme";
        if (guid.empty()) {
            p.state = "the active scheme could not be read from the powercfg output";
            p.at_max = AtMax::unknown;
            p.basis = "unknown: unexpected powercfg output";
        } else {
            p.state = std::format("active scheme {}", guid);
            p.at_max = (guid == kWinHighPerformance || guid == kWinUltimate) ? AtMax::yes : AtMax::no;
            p.basis = "inference: the scheme GUIDs and 'powercfg /setactive' are from memory (Microsoft's page was unreachable here) and were NOT run on Windows";
            if (p.at_max == AtMax::no) {
                p.raise = std::format("powercfg /setactive {}", kWinHighPerformance);
                p.undo = std::format("powercfg /setactive {}", guid);
            }
        }
        out.push_back(std::move(p));
    }
    return out;
}

std::string_view at_max_name(AtMax a) noexcept {
    switch (a) {
    case AtMax::yes: return "yes";
    case AtMax::no: return "no";
    case AtMax::unknown: break;
    }
    return "unknown";
}

} // namespace roda::cli
