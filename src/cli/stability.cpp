/**
 * @file stability.cpp
 * @brief `roda stability`: roda o saxpy em laço por alguns segundos ou minutos em cada dispositivo, conferindo
 * cada resultado, e conta erros, vazão ao longo do tempo e sensores do sysfs (temperatura e clock) quando existem.
 * @details Para a pendência "modo longo" (Fase 1): uma GPU que esquenta e reduz o clock mostra queda de vazão entre o
 * começo e o fim; uma que erra de vez em quando mostra contagem de erros. **Limites:** a leitura de sensores
 * lista o que o sysfs oferece (`hwmon` e o clock do `amdgpu`); numa GPU com ID PCI conhecido só ficam os sensores
 * do mesmo `vendor:device` (H-022), no CPU lista todos, sem saber qual é dele; NVIDIA no Linux costuma não expor temperatura no sysfs.
 * Verificado só na CPU e com uma árvore de sysfs falsa (tests/cli.cmake, tests/test_cli_util.cpp).
 */
#include "cli.hpp"

#include "roda/version.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <span>

namespace roda::cli {
namespace {

/** @brief Intervalo entre leituras de sensores, em ms (1 s). */
constexpr double kSensorIntervalMs = 1000.0;

/** @brief Faixas de tempo em que a duração é dividida para comparar a vazão do começo com a do fim (10 = decis). */
constexpr std::size_t kBuckets = 10;

/** @brief Agora, em ms monotônicos. @return ms. */
double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** @brief Estatística corrida de uma leitura de sensor. */
struct SensorStat {
    std::string unit;    /**< Unidade ("C" ou "MHz"). */
    double min = std::numeric_limits<double>::infinity();   /**< Menor valor visto. */
    double max = -std::numeric_limits<double>::infinity();  /**< Maior valor visto. */
    double sum = 0.0;    /**< Soma, para a média. */
    std::size_t n = 0;   /**< Quantas leituras. */
};

/** @brief Resultado de um dispositivo. */
struct StabilityResult {
    std::string id;                          /**< Id do dispositivo. */
    std::string name;                        /**< Nome do dispositivo. */
    std::string detail;                      /**< O que o dispositivo é e por onde é usado (device_detail). */
    bool pci_filtered = false;               /**< true = os sensores foram filtrados pelo ID PCI do dispositivo (só GPU com ID conhecido). */
    uint32_t vendor_id = 0;                  /**< ID PCI do fabricante usado no filtro (0 = sem filtro). */
    uint32_t device_id = 0;                  /**< ID PCI do modelo usado no filtro. */
    std::string pci_address;                 /**< Endereço PCI usado no filtro (D-054); vazio = o filtro é só pelos IDs. */
    double seconds = 0.0;                    /**< Duração efetiva, em s. */
    unsigned long long iterations = 0;       /**< Iterações completas (escrever, saxpy, ler, conferir). */
    unsigned long long errors = 0;           /**< Iterações com erro de operação ou resultado errado. */
    std::string first_error;                 /**< Primeiro erro, para o relatório. */
    bool stopped_early = false;              /**< true se o dispositivo se perdeu (device_lost/timeout) e o laço parou. */
    std::vector<unsigned long long> bucket;  /**< Iterações por décimo da duração. */
    std::map<std::string, SensorStat> sensors; /**< Estatística de cada sensor lido. */
};

/**
 * @brief Roda o laço de um dispositivo.
 * @param d O dispositivo. @param opt Opções. @param root Raiz do sysfs a ler. @param corrupt_iter Iteração a estragar (teste); -1 = nenhuma.
 * @return O resultado.
 */
StabilityResult run_device(Device &d, const StabilityOptions &opt, const std::string &root, long corrupt_iter) {
    StabilityResult r;
    r.id = d.info().id;
    r.name = d.info().name;
    r.detail = device_detail(d.info());
    r.vendor_id = d.info().vendor_id;
    r.device_id = d.info().device_id;
    r.pci_address = d.info().pci_address;
    r.pci_filtered = r.vendor_id != 0 || !r.pci_address.empty();
    r.bucket.assign(kBuckets, 0);
    std::vector<float> x(opt.elements), y(opt.elements), got(opt.elements);
    saxpy_inputs(x, y);
    const std::size_t bytes = opt.elements * sizeof(float);
    auto bx = d.create_buffer(bytes);
    auto by = d.create_buffer(bytes);
    if (!bx.is_ok() || !by.is_ok()) {
        ++r.errors;
        r.first_error = (bx.is_ok() ? by.status() : bx.status()).to_string();
        r.stopped_early = true;
        return r;
    }
    const double total_ms = opt.seconds * 1000.0;
    const double t0 = now_ms();
    double next_sample = t0;
    for (;;) {
        const double now = now_ms();
        const double elapsed = now - t0;
        if (elapsed >= total_ms)
            break;
        if (now >= next_sample) {
            for (const SensorReading &s : read_sensors(root, r.vendor_id, r.device_id, r.pci_address)) {
                SensorStat &st = r.sensors[s.name];
                st.unit = s.unit;
                st.min = std::min(st.min, s.value);
                st.max = std::max(st.max, s.value);
                st.sum += s.value;
                ++st.n;
            }
            next_sample = now + kSensorIntervalMs;
        }
        Status s = d.write(*bx.value(), 0, std::as_bytes(std::span(x)));
        if (s.is_ok())
            s = d.write(*by.value(), 0, std::as_bytes(std::span(y)));
        if (s.is_ok())
            s = d.saxpy(kSaxpyA, *bx.value(), *by.value(), opt.elements);
        if (s.is_ok())
            s = d.read(*by.value(), 0, std::as_writable_bytes(std::span(got)));
        if (s.is_ok() && corrupt_iter >= 0 && static_cast<unsigned long long>(corrupt_iter) == r.iterations && !got.empty())
            got[0] += 1.0f; // gancho de teste: a conferência tem de pegar isto
        if (s.is_ok()) {
            double err = 0.0;
            if (std::size_t bad = saxpy_mismatches(x, y, got, kSaxpyA, err))
                s = Status(Errc::internal, std::format("{} wrong elements", bad));
        }
        const std::size_t b = std::min<std::size_t>(kBuckets - 1, static_cast<std::size_t>(elapsed / total_ms * kBuckets));
        if (s.is_ok()) {
            ++r.bucket[b];
        } else {
            ++r.errors;
            if (r.first_error.empty())
                r.first_error = s.to_string();
            if (s.code() == Errc::device_lost || s.code() == Errc::timeout) {
                r.stopped_early = true; // o dispositivo saiu: insistir só repetiria o erro
                ++r.iterations;
                break;
            }
        }
        ++r.iterations;
    }
    r.seconds = (now_ms() - t0) / 1000.0;
    return r;
}

} // namespace

int cmd_stability(const Registry &reg, const StabilityOptions &opt) {
    std::vector<Device *> devs;
    if (!select_devices(reg, opt.device, devs))
        return 1;
    const char *root_env = std::getenv("RODA_SYSFS_ROOT");
    const std::string root = root_env && *root_env ? root_env : "/sys";
    long corrupt = -1;
    if (const char *c = std::getenv("RODA_STABILITY_CORRUPT_ITER"); c && *c)
        corrupt = std::strtol(c, nullptr, 10);

    std::vector<StabilityResult> results;
    for (Device *d : devs)
        results.push_back(run_device(*d, opt, root, corrupt));
    unsigned long long total_errors = 0;
    for (const auto &r : results)
        total_errors += r.errors;

    // Variação da vazão: primeiro décimo contra o último (só quando os dois têm iterações).
    auto change_pct = [](const StabilityResult &r) {
        const double first = static_cast<double>(r.bucket.front()), last = static_cast<double>(r.bucket.back());
        return first > 0.0 && last > 0.0 ? (last - first) / first * 100.0 : std::numeric_limits<double>::quiet_NaN();
    };

    if (opt.json) {
        JsonWriter j;
        j.begin_object()
            .field("version", kVersion)
            .field("seconds", opt.seconds)
            .field("elements", opt.elements)
            .key("devices")
            .begin_array();
        for (const auto &r : results) {
            j.begin_object()
                .field("id", r.id)
                .field("name", r.name)
                .field("seconds", r.seconds)
                .field("iterations", r.iterations)
                .field("errors", r.errors)
                .field("first_error", r.first_error)
                .field("stopped_early", r.stopped_early)
                .field("sensors_pci_filtered", r.pci_filtered)
                .field("sensors_pci_address", r.pci_address)
                .field("throughput_change_pct", change_pct(r))
                .key("iterations_per_tenth")
                .begin_array();
            for (auto v : r.bucket)
                j.value(v);
            j.end_array().key("sensors").begin_array();
            for (const auto &[name, st] : r.sensors)
                j.begin_object()
                    .field("name", name)
                    .field("unit", st.unit)
                    .field("min", st.min)
                    .field("max", st.max)
                    .field("mean", st.n ? st.sum / static_cast<double>(st.n) : 0.0)
                    .field("samples", st.n)
                    .end_object();
            j.end_array().end_object();
        }
        j.end_array().field("errors", total_errors).end_object();
        std::printf("%s\n", j.str().c_str());
        return total_errors ? 1 : 0;
    }

    std::printf("%s\n", version_line().c_str());
    std::printf("stability: saxpy n=%zu in a loop for %u s per device; every result is checked\n", opt.elements, opt.seconds);
    std::printf("sensors come from the sysfs (%s) when present; a GPU keeps only the ones whose PCI id (vendor:device) matches it,\n"
                "a device without a PCI id (the CPU) lists every sensor and the loop cannot tell which one is its own\n",
                root.c_str());
    for (const auto &r : results) {
        std::printf("\n%s  %s\n  (%s)\n", r.id.c_str(), r.name.c_str(), r.detail.c_str());
        std::printf("  iterations: %llu in %.1f s (%.1f/s), errors: %llu%s\n", r.iterations, r.seconds,
                    r.seconds > 0.0 ? static_cast<double>(r.iterations) / r.seconds : 0.0, r.errors,
                    r.stopped_early ? "  STOPPED EARLY (device lost or timeout)" : "");
        if (!r.first_error.empty())
            std::printf("  first error: %s\n", r.first_error.c_str());
        const double ch = change_pct(r);
        if (ch == ch)
            std::printf("  throughput, first tenth -> last tenth: %llu -> %llu iterations (%+.1f%%)\n", r.bucket.front(),
                        r.bucket.back(), ch);
        else
            std::printf("  throughput, first tenth -> last tenth: not enough iterations to compare\n");
        if (r.sensors.empty())
            std::printf("  sensors: none found%s\n",
                        r.pci_filtered
                            ? std::format(" for PCI {} {} (the driver may not expose any, e.g. NVIDIA's proprietary one)",
                                          r.pci_address.empty() ? "id" : "address",
                                          r.pci_address.empty() ? std::format("{:04x}:{:04x}", r.vendor_id, r.device_id) : r.pci_address).c_str()
                            : "");
        else if (!r.pci_address.empty())
            std::printf("  sensors matched by PCI address %s (tells apart two cards of the same model)\n", r.pci_address.c_str());
        else if (r.pci_filtered)
            std::printf("  sensors matched by PCI id %04x:%04x (two cards of the same model would look the same: no PCI address from the driver)\n",
                        r.vendor_id, r.device_id);
        for (const auto &[name, st] : r.sensors)
            std::printf("  %-28s min %.1f  mean %.1f  max %.1f %s (%zu samples)\n", name.c_str(), st.min,
                        st.n ? st.sum / static_cast<double>(st.n) : 0.0, st.max, st.unit.c_str(), st.n);
    }
    return total_errors ? 1 : 0;
}

} // namespace roda::cli
