/**
 * @file main.cpp
 * @brief Programa `roda`: `info` (o que existe nesta máquina) e `selftest` (prova de
 * computação em cada dispositivo, comparada com a referência da CPU).
 * @details Códigos de saída: 0 sucesso; 1 algum dispositivo falhou no selftest (ou o
 * dispositivo pedido não existe); 2 uso errado (opção desconhecida, valor fora da faixa).
 * O texto de saída é em inglês (decisão D-004 em `docs/DECISOES.md`).
 */
#include "roda/log.hpp"
#include "roda/registry.hpp"
#include "roda/version.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

/** @brief Elementos do selftest quando `--elements` não é dado (1 Mi floats = 4 MiB por buffer). */
constexpr std::size_t kDefaultElements = 1u << 20;

/** @brief Maior `--elements` aceito (256 Mi floats = 1 GiB por buffer; o selftest usa dois). */
constexpr std::size_t kMaxElements = 1u << 28;

/** @brief Escalar `a` do saxpy do selftest. */
constexpr float kSelftestA = 2.5f;

/**
 * @brief Tolerância relativa do selftest (0 a 1).
 * @details A GPU pode fundir `a*x + y` num FMA (um arredondamento) e a referência faz dois;
 * a diferença é no máximo ~1 ulp do float, ~1.2e-7 relativo. 1e-6 dá folga sem esconder
 * erro de verdade (um índice trocado ou um valor não escrito passa muito disso).
 */
constexpr double kSelftestRelTol = 1e-6;

/** @brief Texto do `--help`; toda opção lida em main() tem de aparecer aqui (teste `cli_help_lists_options`). */
constexpr const char *kUsage =
    "Usage: roda [--log LEVEL] <command> [options]\n"
    "\n"
    "Commands:\n"
    "  info [--json]                  List backends and devices found on this machine.\n"
    "  selftest [--device ID] [--elements N]\n"
    "                                 Run saxpy (y = a*x + y) on each device (or only ID,\n"
    "                                 e.g. vulkan:0) and compare with the CPU reference.\n"
    "                                 N: 1 to 268435456 (default 1048576).\n"
    "\n"
    "Options:\n"
    "  --log LEVEL                    error, warn (default), info or debug. Same as RODA_LOG.\n"
    "  --help                         Show this text.\n"
    "  --version                      Show the version.\n"
    "\n"
    "Environment:\n"
    "  RODA_LOG                       Log level (see --log).\n"
    "  RODA_VULKAN_LIBRARY            Path of the Vulkan loader (default libvulkan.so.1).\n"
    "  RODA_VULKAN_FORCE_STAGING=1    Never map Vulkan buffers; always copy through staging.\n"
    "  RODA_VULKAN_WINDOW_BYTES=N     Smaller kernel window (tests the split of big buffers).\n"
    "\n"
    "Exit codes: 0 ok, 1 a device failed or was not found, 2 bad usage.\n";

/**
 * @brief Mostra o erro de uso e o texto de ajuda no stderr.
 * @param msg O que estava errado.
 * @return 2, o código de saída de uso errado.
 */
int usage_error(const std::string &msg) {
    std::fprintf(stderr, "roda: %s\n\n%s", msg.c_str(), kUsage);
    return 2;
}

/**
 * @brief Escapa um texto para JSON (aspas, barra invertida e controles).
 * @param s Texto em UTF-8.
 * @return O texto entre aspas.
 */
std::string json_str(std::string_view s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            out += buf;
        } else {
            out += static_cast<char>(c);
        }
    }
    return out + "\"";
}

/** @brief MiB com uma casa, para leitura humana. @param bytes Bytes. @return Texto ("8176.0 MiB"). */
std::string mib(uint64_t bytes) { return std::format("{:.1f} MiB", static_cast<double>(bytes) / (1024.0 * 1024.0)); }

/**
 * @brief `roda info`.
 * @param reg Registro já com probe.
 * @param json true para JSON (uma linha por objeto não é garantido; use um parser).
 * @return 0.
 */
int cmd_info(const roda::Registry &reg, bool json) {
    if (json) {
        std::string out = std::format("{{\"version\":{},\"backends\":[", json_str(roda::kVersion));
        bool first = true;
        for (const auto &r : reg.reports()) {
            out += first ? "" : ",";
            first = false;
            out += std::format("{{\"name\":{},\"state\":{},\"detail\":{},\"devices\":{},\"skipped\":[", json_str(r.name),
                               json_str(roda::backend_state_name(r.state)), json_str(r.detail), r.device_count);
            for (std::size_t i = 0; i < r.skipped.size(); ++i)
                out += (i ? "," : "") + json_str(r.skipped[i]);
            out += "]}";
        }
        out += "],\"devices\":[";
        first = true;
        for (const roda::Device *d : reg.devices()) {
            const auto &i = d->info();
            out += first ? "" : ",";
            first = false;
            out += std::format("{{\"id\":{},\"backend\":{},\"name\":{},\"type\":{},\"vendor_id\":{},\"device_id\":{},"
                               "\"driver\":{},\"api_version\":{},\"device_local_bytes\":{},\"budget_bytes\":{},"
                               "\"is_software\":{},\"max_workgroup_size\":{},\"subgroup_size\":{},"
                               "\"max_allocation_bytes\":{},\"max_kernel_buffer_bytes\":{},\"free_bytes_at_probe\":{},"
                               "\"fp64\":{},\"fp16\":{},\"int8\":{},\"device_timer\":{}}}",
                               json_str(i.id), json_str(i.backend), json_str(i.name),
                               json_str(roda::device_type_name(i.type)), i.vendor_id, i.device_id, json_str(i.driver),
                               json_str(i.api_version), i.device_local_bytes, d->memory_budget(),
                               i.is_software ? "true" : "false", i.max_workgroup_size, i.subgroup_size,
                               i.max_allocation_bytes, i.max_kernel_buffer_bytes, i.free_bytes_at_probe,
                               i.supports_fp64, i.supports_fp16, i.supports_int8, i.has_device_timer);
        }
        out += "]}\n";
        std::fputs(out.c_str(), stdout);
        return 0;
    }
    std::printf("RODA %s\n\nBackends:\n", std::string(roda::kVersion).c_str());
    for (const auto &r : reg.reports()) {
        std::printf("  %-8s %-12s devices=%zu%s%s\n", r.name.c_str(),
                    std::string(roda::backend_state_name(r.state)).c_str(), r.device_count,
                    r.detail.empty() ? "" : "  ", r.detail.c_str());
        for (const auto &s : r.skipped)
            std::printf("           skipped: %s\n", s.c_str());
    }
    std::printf("\nDevices:\n");
    for (const roda::Device *d : reg.devices()) {
        const auto &i = d->info();
        std::printf("  %-10s %s\n", i.id.c_str(), i.name.c_str());
        std::printf("             type=%s%s vendor=0x%04x device=0x%04x\n",
                    std::string(roda::device_type_name(i.type)).c_str(), i.is_software ? " (software)" : "",
                    i.vendor_id, i.device_id);
        std::printf("             driver=%s%s%s\n", i.driver.c_str(), i.api_version.empty() ? "" : " api=",
                    i.api_version.c_str());
        std::printf("             memory=%s budget=%s free_at_probe=%s\n", mib(i.device_local_bytes).c_str(),
                    mib(d->memory_budget()).c_str(),
                    i.free_bytes_at_probe ? mib(i.free_bytes_at_probe).c_str() : "unknown");
        std::printf("             limits: max_alloc=%s max_kernel_buffer=%s workgroup=%u subgroup=%u\n",
                    i.max_allocation_bytes ? mib(i.max_allocation_bytes).c_str() : "unknown",
                    i.max_kernel_buffer_bytes ? mib(i.max_kernel_buffer_bytes).c_str() : "unknown",
                    i.max_workgroup_size, i.subgroup_size);
        std::printf("             features: fp64=%s fp16=%s int8=%s device_timer=%s\n", i.supports_fp64 ? "yes" : "no",
                    i.supports_fp16 ? "yes" : "no", i.supports_int8 ? "yes" : "no",
                    i.has_device_timer ? "yes" : "no");
    }
    return 0;
}

/** @brief Resultado do selftest de um dispositivo. */
struct SelftestResult {
    roda::Status status;     /**< Erro da API, ou ok. */
    std::size_t mismatches;  /**< Elementos fora da tolerância (0 = passou). */
    double max_rel_error;    /**< Maior erro relativo encontrado. */
    double ms;               /**< Tempo de escrita + saxpy + leitura, em milissegundos. */
};

/**
 * @brief Roda o saxpy em um dispositivo e compara com a conta feita aqui no host.
 * @param dev O dispositivo.
 * @param n Elementos.
 * @return O resultado; buffers liberados antes de voltar.
 */
SelftestResult run_selftest(roda::Device &dev, std::size_t n) {
    SelftestResult res{roda::Status::ok(), 0, 0.0, 0.0};
    std::vector<float> x(n), y(n), expected(n), got(n);
    for (std::size_t i = 0; i < n; ++i) {
        // Valores variados e exatos em float (sem depender de gerador aleatório).
        x[i] = static_cast<float>(static_cast<int>(i % 1000) - 500) * 0.125f;
        y[i] = static_cast<float>(static_cast<int>((i * 7) % 997)) * 0.0625f;
        expected[i] = kSelftestA * x[i] + y[i];
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto bx = dev.create_buffer(n * sizeof(float));
    auto by = dev.create_buffer(n * sizeof(float));
    if (!bx.is_ok()) {
        res.status = bx.status();
        return res;
    }
    if (!by.is_ok()) {
        res.status = by.status();
        return res;
    }
    res.status = dev.write(*bx.value(), 0, std::as_bytes(std::span(x)));
    if (res.status.is_ok())
        res.status = dev.write(*by.value(), 0, std::as_bytes(std::span(y)));
    if (res.status.is_ok())
        res.status = dev.saxpy(kSelftestA, *bx.value(), *by.value(), n);
    if (res.status.is_ok())
        res.status = dev.read(*by.value(), 0, std::as_writable_bytes(std::span(got)));
    res.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!res.status.is_ok())
        return res;
    for (std::size_t i = 0; i < n; ++i) {
        const double ref = expected[i];
        const double err = std::fabs(static_cast<double>(got[i]) - ref) / std::max(1.0, std::fabs(ref));
        if (!(err <= kSelftestRelTol)) // !(<=) também pega NaN
            ++res.mismatches;
        if (err > res.max_rel_error || std::isnan(err))
            res.max_rel_error = err;
    }
    return res;
}

/**
 * @brief `roda selftest`.
 * @param reg Registro já com probe.
 * @param device_id Só este dispositivo; vazio = todos.
 * @param n Elementos.
 * @return 0 se todos passaram, 1 se algum falhou ou o id não existe.
 */
int cmd_selftest(const roda::Registry &reg, const std::string &device_id, std::size_t n) {
    std::vector<roda::Device *> devs;
    if (!device_id.empty()) {
        roda::Device *d = reg.find(device_id);
        if (!d) {
            std::fprintf(stderr, "roda: device '%s' not found (see 'roda info')\n", device_id.c_str());
            return 1;
        }
        devs.push_back(d);
    } else {
        devs = reg.devices();
    }
    int failed = 0;
    std::printf("saxpy, n=%zu, a=%g, tolerance=%g (relative)\n", n, static_cast<double>(kSelftestA),
                kSelftestRelTol);
    for (roda::Device *d : devs) {
        SelftestResult r = run_selftest(*d, n);
        const bool ok = r.status.is_ok() && r.mismatches == 0;
        failed += ok ? 0 : 1;
        if (!r.status.is_ok())
            std::printf("  FAIL %-10s %s: %s\n", d->info().id.c_str(), d->info().name.c_str(),
                        r.status.to_string().c_str());
        else
            std::printf("  %s %-10s %s: %.3f ms, max_rel_error=%.3g, mismatches=%zu\n", ok ? "PASS" : "FAIL",
                        d->info().id.c_str(), d->info().name.c_str(), r.ms, r.max_rel_error, r.mismatches);
    }
    for (const auto &r : reg.reports())
        if (r.state != roda::BackendState::available)
            std::printf("  SKIP backend %s: %s\n", r.name.c_str(), r.detail.c_str());
    return failed ? 1 : 0;
}

/**
 * @brief Lê um inteiro sem sinal em [lo, hi].
 * @param text O texto. @param lo Mínimo. @param hi Máximo.
 * @return O valor, ou vazio se não é número ou está fora da faixa.
 */
std::optional<std::size_t> parse_size(const char *text, std::size_t lo, std::size_t hi) {
    if (!text || !*text || *text == '-')
        return std::nullopt;
    char *end = nullptr;
    errno = 0;
    unsigned long long v = std::strtoull(text, &end, 10);
    if (errno || *end || v < lo || v > hi)
        return std::nullopt;
    return static_cast<std::size_t>(v);
}

} // namespace

int main(int argc, char **argv) {
    std::string command;
    bool json = false;
    std::string device_id;
    std::size_t elements = kDefaultElements;

    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        auto need_value = [&]() -> const char * { return i + 1 < argc ? argv[++i] : nullptr; };
        if (a == "--help" || a == "-h") {
            std::fputs(kUsage, stdout);
            return 0;
        } else if (a == "--version") {
            std::printf("roda %s\n", std::string(roda::kVersion).c_str());
            return 0;
        } else if (a == "--log") {
            const char *v = need_value();
            roda::LogLevel level;
            if (!v || !roda::log_parse_level(v, level))
                return usage_error("--log needs error, warn, info or debug");
            roda::log_set_level(level);
        } else if (a == "--json" && command == "info") {
            json = true;
        } else if (a == "--device" && command == "selftest") {
            const char *v = need_value();
            if (!v || !*v)
                return usage_error("--device needs an id, e.g. vulkan:0");
            device_id = v;
        } else if (a == "--elements" && command == "selftest") {
            auto v = parse_size(need_value(), 1, kMaxElements);
            if (!v)
                return usage_error(std::format("--elements needs a number from 1 to {}", kMaxElements));
            elements = *v;
        } else if (command.empty() && (a == "info" || a == "selftest")) {
            command = std::string(a);
        } else {
            return usage_error(std::format("unknown argument '{}'", a));
        }
    }
    if (command.empty())
        return usage_error("missing command");

    roda::Registry reg = roda::Registry::with_default_backends();
    reg.probe();
    if (command == "info")
        return cmd_info(reg, json);
    return cmd_selftest(reg, device_id, elements);
}
