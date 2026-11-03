/**
 * @file main.cpp
 * @brief Programa `roda`: lê a linha de comando e chama o comando (um `.cpp` por comando).
 * @details Códigos de saída: 0 sucesso; 1 algum dispositivo falhou (ou o pedido não existe);
 * 2 uso errado (opção desconhecida, opção de outro comando, valor fora da faixa). Toda opção
 * lida aqui tem de aparecer no ::kUsage (o teste `cli_cases` confere).
 */
#include "cli.hpp"

#include "roda/log.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace {

/** @brief Elementos do selftest sem `--elements` (1 Mi floats = 4 MiB por buffer). */
constexpr std::size_t kSelftestElements = 1u << 20;

/** @brief Elementos do bench sem `--elements` (4 Mi floats = 16 MiB por buffer: o barramento domina o custo fixo). */
constexpr std::size_t kBenchElements = 1u << 22;

/** @brief Maior `--elements` (256 Mi floats = 1 GiB por buffer; os comandos usam dois). */
constexpr std::size_t kMaxElements = 1u << 28;

/** @brief Rodadas medidas do bench sem `--repeat`. */
constexpr unsigned kBenchRepeat = 20;

/** @brief Maior `--repeat`. */
constexpr unsigned kMaxRepeat = 10000;

/** @brief Rodadas descartadas do bench sem `--warmup`. */
constexpr unsigned kBenchWarmup = 3;

/** @brief Maior `--warmup`. */
constexpr unsigned kMaxWarmup = 1000;

/** @brief Tarefas do spread sem `--tasks`. */
constexpr unsigned kSpreadTasks = 32;

/** @brief Maior `--tasks`. */
constexpr unsigned kMaxTasks = 100000;

/** @brief Rodadas de cada caso do spread sem `--repeat`. */
constexpr unsigned kSpreadRepeat = 3;

/** @brief Elementos por tarefa do spread sem `--elements` (1 Mi floats = 4 MiB por buffer). */
constexpr std::size_t kSpreadElements = 1u << 20;

/** @brief Texto do `--help`. */
constexpr const char *kUsage =
    "Usage: roda [--log LEVEL] <command> [options]\n"
    "\n"
    "Commands:\n"
    "  info [--json]                  List backends and devices found on this machine.\n"
    "  selftest [--device ID] [--elements N]\n"
    "                                 Run saxpy (y = a*x + y) on each device (or only ID,\n"
    "                                 e.g. vulkan:0) and compare with the CPU reference.\n"
    "                                 N: 1 to 268435456 (default 1048576).\n"
    "  bench [--device ID] [--elements N] [--repeat R] [--warmup W] [--json]\n"
    "                                 Time upload, compute and download of saxpy separately,\n"
    "                                 on the host and (when available) on the device clock.\n"
    "                                 N: 1 to 268435456 (default 4194304); R: 1 to 10000\n"
    "                                 (default 20); W: 0 to 1000 (default 3).\n"
    "  spread [--tasks T] [--elements N] [--repeat R] [--gpu-only] [--json]\n"
    "                                 Run T independent saxpy tasks on each device alone, then\n"
    "                                 on all devices through the shared queue, and compare.\n"
    "                                 T: 1 to 100000 (default 32); N: as above (default\n"
    "                                 1048576); R: 1 to 10000 (default 3). --gpu-only skips\n"
    "                                 cpu:0 and software drivers.\n"
    "\n"
    "Options:\n"
    "  --log LEVEL                    error, warn (default), info or debug. Same as RODA_LOG.\n"
    "  --help                         Show this text.\n"
    "  --version                      Show the version, commit and compiler.\n"
    "\n"
    "Environment:\n"
    "  RODA_LOG                       Log level (see --log).\n"
    "  RODA_VULKAN_LIBRARY            Path of the Vulkan loader (default libvulkan.so.1).\n"
    "  RODA_VULKAN_FORCE_STAGING=1    Never map Vulkan buffers; always copy through staging.\n"
    "  RODA_VULKAN_WINDOW_BYTES=N     Smaller kernel window (tests the split of big buffers).\n"
    "\n"
    "Exit codes: 0 ok, 1 a device failed or was not found, 2 bad usage.\n";

/**
 * @brief Mostra o erro de uso e a ajuda no stderr.
 * @param msg O que estava errado.
 * @return 2.
 */
int usage_error(const std::string &msg) {
    std::fprintf(stderr, "roda: %s\n\n%s", msg.c_str(), kUsage);
    return 2;
}

/**
 * @brief Lê um inteiro sem sinal em [lo, hi].
 * @param text O texto; NULL dá vazio. @param lo Mínimo. @param hi Máximo.
 * @return O valor, ou vazio se não é número decimal ou está fora da faixa.
 */
std::optional<std::size_t> parse_size(const char *text, std::size_t lo, std::size_t hi) {
    if (!text || !*text || *text == '-' || *text == '+')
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
    std::optional<std::size_t> elements;
    std::optional<unsigned> repeat;
    unsigned warmup = kBenchWarmup;
    unsigned tasks = kSpreadTasks;
    bool gpu_only = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        auto need_value = [&]() -> const char * { return i + 1 < argc ? argv[++i] : nullptr; };
        const bool takes_device = command == "selftest" || command == "bench";
        if (a == "--help" || a == "-h") {
            std::fputs(kUsage, stdout);
            return 0;
        } else if (a == "--version") {
            std::printf("%s\n", roda::cli::version_line().c_str());
            return 0;
        } else if (a == "--log") {
            const char *v = need_value();
            roda::LogLevel level;
            if (!v || !roda::log_parse_level(v, level))
                return usage_error("--log needs error, warn, info or debug");
            roda::log_set_level(level);
        } else if (a == "--json" && (command == "info" || command == "bench" || command == "spread")) {
            json = true;
        } else if (a == "--device" && takes_device) {
            const char *v = need_value();
            if (!v || !*v)
                return usage_error("--device needs an id, e.g. vulkan:0");
            device_id = v;
        } else if (a == "--tasks" && command == "spread") {
            auto v = parse_size(need_value(), 1, kMaxTasks);
            if (!v)
                return usage_error(std::format("--tasks needs a number from 1 to {}", kMaxTasks));
            tasks = static_cast<unsigned>(*v);
        } else if (a == "--gpu-only" && command == "spread") {
            gpu_only = true;
        } else if (a == "--elements" && (takes_device || command == "spread")) {
            auto v = parse_size(need_value(), 1, kMaxElements);
            if (!v)
                return usage_error(std::format("--elements needs a number from 1 to {}", kMaxElements));
            elements = *v;
        } else if (a == "--repeat" && (command == "bench" || command == "spread")) {
            auto v = parse_size(need_value(), 1, kMaxRepeat);
            if (!v)
                return usage_error(std::format("--repeat needs a number from 1 to {}", kMaxRepeat));
            repeat = static_cast<unsigned>(*v);
        } else if (a == "--warmup" && command == "bench") {
            auto v = parse_size(need_value(), 0, kMaxWarmup);
            if (!v)
                return usage_error(std::format("--warmup needs a number from 0 to {}", kMaxWarmup));
            warmup = static_cast<unsigned>(*v);
        } else if (command.empty() && (a == "info" || a == "selftest" || a == "bench" || a == "spread")) {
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
        return roda::cli::cmd_info(reg, json);
    if (command == "selftest")
        return roda::cli::cmd_selftest(reg, device_id, elements.value_or(kSelftestElements));
    if (command == "spread") {
        roda::cli::SpreadOptions so;
        so.tasks = tasks;
        so.elements = elements.value_or(kSpreadElements);
        so.gpu_only = gpu_only;
        so.repeat = repeat.value_or(kSpreadRepeat);
        so.json = json;
        return roda::cli::cmd_spread(reg, so);
    }
    roda::cli::BenchOptions opt;
    opt.device = device_id;
    opt.elements = elements.value_or(kBenchElements);
    opt.repeat = repeat.value_or(kBenchRepeat);
    opt.warmup = warmup;
    opt.json = json;
    return roda::cli::cmd_bench(reg, opt);
}
