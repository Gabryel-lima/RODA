/**
 * @file plan.cpp
 * @brief `roda plan`: onde cada estágio de uma carga roda, pela memória dos dispositivos (D-042); a regra mora em ::roda::plan_placement.
 */
#include "cli.hpp"
#include "roda/version.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <format>

namespace roda::cli {
namespace {

/** @brief Maior número de MiB de um campo do `--stage` (1 TiB em MiB). */
constexpr uint64_t kMaxStageMiB = kMaxPlanBytes >> 20;

/** @brief Maior tamanho de nome de estágio, em caracteres. */
constexpr std::size_t kMaxStageName = 32;

/**
 * @brief Lê um número de MiB de um campo do `--stage`.
 * @param text O campo. @param[out] bytes Recebe o valor em bytes.
 * @return true se é um inteiro de 0 a ::kMaxStageMiB.
 */
bool parse_mib(std::string_view text, uint64_t &bytes) {
    uint64_t v = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
    if (text.empty() || ec != std::errc{} || end != text.data() + text.size() || v > kMaxStageMiB)
        return false;
    bytes = v << 20;
    return true;
}

} // namespace

Result<PlanStage> parse_stage_spec(std::string_view spec) {
    std::vector<std::string_view> f;
    for (std::size_t pos = 0;;) {
        const std::size_t c = spec.find(':', pos);
        f.push_back(spec.substr(pos, c == std::string_view::npos ? c : c - pos));
        if (c == std::string_view::npos)
            break;
        pos = c + 1;
    }
    const char *fmt = "--stage wants NAME:WEIGHTS_MIB:PEAK_MIB:once|loop[:OUT_MIB]";
    if (f.size() < 4 || f.size() > 5)
        return Status(Errc::invalid_argument, std::format("{} (got '{}')", fmt, spec));
    PlanStage s;
    s.name = std::string(f[0]);
    if (s.name.empty() || s.name.size() > kMaxStageName || s.name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") != std::string::npos)
        return Status(Errc::invalid_argument, std::format("stage name must be 1 to {} characters of A-Z a-z 0-9 . _ - (got '{}')", kMaxStageName, f[0]));
    if (!parse_mib(f[1], s.weights_bytes) || !parse_mib(f[2], s.peak_bytes) || (f.size() == 5 && !parse_mib(f[4], s.out_bytes)))
        return Status(Errc::invalid_argument, std::format("sizes in --stage are whole MiB from 0 to {} (got '{}')", kMaxStageMiB, spec));
    if (f[3] == "once")
        s.runs = StageRuns::once;
    else if (f[3] == "loop")
        s.runs = StageRuns::loop;
    else
        return Status(Errc::invalid_argument, std::format("the fourth field of --stage is once or loop (got '{}')", f[3]));
    return s;
}

int cmd_plan(const Registry &reg, const PlanOptions &opt) {
    // Dispositivos candidatos. Os de software (a CPU de referência, lavapipe) são todos "RAM e CPU" da máquina deles: fica um só por lado, o de mais memória.
    std::vector<PlanDevice> devs;
    for (const Device *d : reg.devices()) {
        PlanDevice p;
        p.id = d->info().id;
        p.remote = d->info().backend == "remote";
        p.is_cpu = d->info().is_software;
        p.memory_bytes = d->memory_budget();
        if (p.is_cpu) {
            auto same = std::find_if(devs.begin(), devs.end(), [&](const PlanDevice &o) { return o.is_cpu && o.remote == p.remote; });
            if (same != devs.end()) {
                if (p.memory_bytes > same->memory_bytes)
                    *same = p;
                continue;
            }
        }
        devs.push_back(p);
    }
    if (devs.empty()) {
        std::fprintf(stderr, "roda: no device to plan on (see 'roda info')\n");
        return 1;
    }
    auto plan = plan_placement(devs, opt.stages, static_cast<double>(opt.link_mib_s) * (1 << 20));
    if (!plan.is_ok()) {
        std::fprintf(stderr, "roda: %s\n", plan.status().to_string().c_str());
        return 1;
    }
    const Plan &p = plan.value();
    if (opt.json) {
        JsonWriter j;
        j.begin_object().field("version", kVersion).key("devices").begin_array();
        for (const PlanDevice &d : devs)
            j.begin_object().field("id", d.id).field("remote", d.remote).field("is_cpu", d.is_cpu).field("memory_bytes", d.memory_bytes).end_object();
        j.end_array().key("stages").begin_array();
        for (std::size_t i = 0; i < p.placements.size(); ++i) {
            const StagePlacement &s = p.placements[i];
            j.begin_object()
                .field("stage", s.stage)
                .field("runs", opt.stages[i].runs == StageRuns::once ? "once" : "loop")
                .field("device", s.device_id)
                .field("fits", s.fits)
                .field("resident_bytes", s.resident_bytes)
                .field("streamed_bytes_per_run", s.streamed_bytes_per_run)
                .field("reason", s.reason)
                .end_object();
        }
        j.end_array().key("transfers").begin_array();
        for (const StageTransfer &t : p.transfers)
            j.begin_object().field("from", t.from).field("to", t.to).field("bytes", t.bytes).field("seconds", t.seconds).end_object();
        j.end_array().key("warnings").begin_array();
        for (const std::string &w : p.warnings)
            j.value(w);
        j.end_array().end_object();
        std::printf("%s\n", j.str().c_str());
        return 0;
    }
    std::printf("Plan: memory and bytes moved only (no compute-time estimate)\nDevices considered:\n");
    for (const PlanDevice &d : devs)
        std::printf("  %-12s %-6s %-4s %s\n", d.id.c_str(), d.remote ? "remote" : "local", d.is_cpu ? "cpu" : "gpu", mib(d.memory_bytes).c_str());
    std::printf("Stages:\n");
    for (std::size_t i = 0; i < p.placements.size(); ++i) {
        const StagePlacement &s = p.placements[i];
        std::printf("  %-14s %-4s -> %-10s %s\n      %s\n", s.stage.c_str(), opt.stages[i].runs == StageRuns::once ? "once" : "loop", s.device_id.c_str(),
                    s.fits ? "fits" : "DOES NOT FIT", s.reason.c_str());
    }
    for (const StageTransfer &t : p.transfers) {
        if (t.seconds >= 0)
            std::printf("Network: %s -> %s moves %s (%.2f s at the given bandwidth)\n", t.from.c_str(), t.to.c_str(), mib(t.bytes).c_str(), t.seconds);
        else
            std::printf("Network: %s -> %s moves %s (bandwidth not given)\n", t.from.c_str(), t.to.c_str(), mib(t.bytes).c_str());
    }
    for (const std::string &w : p.warnings)
        std::printf("Note: %s\n", w.c_str());
    return 0;
}

} // namespace roda::cli
