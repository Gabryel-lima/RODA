/**
 * @file power_probe.cpp
 * @brief Leitura do estado de energia no sistema (D-050): sysfs da DRM, `nvidia-smi`, `powerprofilesctl` e `powercfg`. Só leitura: nada é gravado nem mudado. Camada de plataforma da CLI (`_WIN32` só aqui).
 */
#include "cli.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace roda::cli {
namespace {

/** @brief Tamanho máximo lido de um arquivo do sysfs ou da saída de um comando, em bytes (64 KiB). */
constexpr std::size_t kMaxReadBytes = std::size_t{64} << 10;

/** @brief Lê a primeira linha de um arquivo pequeno. @param p Caminho. @return A linha sem quebra, ou vazio se não abriu. */
std::string first_line(const std::filesystem::path &p) {
    std::ifstream in(p);
    std::string s;
    if (in)
        std::getline(in, s);
    return s.substr(0, 256);
}

/** @brief Roda um comando **fixo** (nunca montado a partir de entrada de fora) e devolve a saída padrão. @param cmd O comando. @return A saída (até ::kMaxReadBytes), ou vazio se não existe ou falhou. */
std::string run_fixed(const char *cmd) {
#if defined(_WIN32)
    FILE *p = ::_popen(cmd, "r");
#else
    FILE *p = ::popen(cmd, "r");
#endif
    if (p == nullptr)
        return {};
    std::string out;
    char buf[1024];
    while (out.size() < kMaxReadBytes && std::fgets(buf, sizeof buf, p) != nullptr)
        out += buf;
#if defined(_WIN32)
    const int rc = ::_pclose(p);
#else
    const int rc = ::pclose(p);
#endif
    return rc == 0 ? out : std::string();
}

} // namespace

PowerInputs read_power_inputs() {
    namespace fs = std::filesystem;
    PowerInputs in;
#if !defined(_WIN32)
    const char *root_env = std::getenv("RODA_SYSFS_ROOT");
    const fs::path drm = fs::path(root_env != nullptr && *root_env != '\0' ? root_env : "/sys") / "class" / "drm";
    std::error_code ec;
    std::vector<fs::path> cards;
    for (fs::directory_iterator it(drm, ec), end; !ec && it != end && cards.size() < 64; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        // só "cardN" (sem "-HDMI-A-1" etc.)
        if (name.rfind("card", 0) == 0 && name.find('-') == std::string::npos)
            cards.push_back(it->path());
    }
    std::sort(cards.begin(), cards.end());
    for (const fs::path &c : cards) {
        const fs::path dev = c / "device";
        DrmPowerCard card;
        card.name = c.filename().string();
        card.vendor = first_line(dev / "vendor");
        card.path = dev.string();
        card.amd_level = first_line(dev / "power_dpm_force_performance_level");
        // AMD: o arquivo do nível mora em device/. Intel (i915): os arquivos de frequência moram em card/ (alguns kernels os põem em device/): o `path` é onde foram achados, para o comando mostrado.
        for (const fs::path &where : {c, dev}) {
            const std::string max = first_line(where / "gt_max_freq_mhz");
            if (max.empty())
                continue;
            card.i915_max = max;
            card.i915_cur = first_line(where / "gt_cur_freq_mhz");
            card.i915_rp0 = first_line(where / "gt_RP0_freq_mhz");
            card.path = where.string();
            break;
        }
        in.cards.push_back(std::move(card));
    }
    // Só consulta os programas quando não se está lendo uma árvore de teste (RODA_SYSFS_ROOT): a saída real dependeria da máquina.
    if (root_env == nullptr || *root_env == '\0') {
        in.nvidia_csv = run_fixed("timeout 5 nvidia-smi --query-gpu=index,name,pstate,clocks.sm,clocks.max.sm,power.limit,power.max_limit --format=csv,noheader,nounits 2>/dev/null");
        in.profile = run_fixed("timeout 5 powerprofilesctl get 2>/dev/null");
    }
#else
    in.nvidia_csv = run_fixed("nvidia-smi --query-gpu=index,name,pstate,clocks.sm,clocks.max.sm,power.limit,power.max_limit --format=csv,noheader,nounits 2>nul");
    in.windows_scheme = run_fixed("powercfg /getactivescheme 2>nul");
#endif
    return in;
}

} // namespace roda::cli
