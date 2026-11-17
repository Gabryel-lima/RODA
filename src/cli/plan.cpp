/**
 * @file plan.cpp
 * @brief `roda plan`: onde cada estágio de uma carga roda, pela memória dos dispositivos (D-042); a regra mora em ::roda::plan_placement.
 */
#include "cli.hpp"
#include "roda/disk.hpp"
#include "roda/measure.hpp"
#include "roda/remote.hpp"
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

int compute_plan(const Registry &reg, const PlanOptions &opt, PlanRun &run, const PlanRun *prior) {
    std::vector<PlanDevice> &devs = run.devs;
    std::vector<Device *> &sources = run.sources; // o dispositivo de cada PlanDevice, na mesma ordem (para medir)
    // Dispositivos candidatos. Os de software (a CPU de referência, lavapipe) são todos "RAM e CPU" da máquina deles: fica um só por lado, o de mais memória.
    double link_bytes_per_s = static_cast<double>(opt.link_mib_s) * (1 << 20);
    if (prior != nullptr) { // segunda passada do `apply`: os dispositivos e as medidas são os da primeira (medir de novo só custaria tempo)
        devs = prior->devs;
        sources = prior->sources;
        link_bytes_per_s = prior->link_bytes_per_s;
    } else {
        for (Device *d : reg.devices()) {
            PlanDevice p;
            p.id = d->info().id;
            p.remote = d->info().backend == "remote";
            p.is_cpu = d->info().is_software;
            p.memory_bytes = d->memory_budget();
            if (opt.local_mib > 0 && !p.remote) // só neste plano: mostra o que muda quando a máquina daqui tem pouca memória
                p.memory_bytes = std::min<uint64_t>(p.memory_bytes, static_cast<uint64_t>(opt.local_mib) << 20);
            if (p.is_cpu) {
                auto same = std::find_if(devs.begin(), devs.end(), [&](const PlanDevice &o) { return o.is_cpu && o.remote == p.remote; });
                if (same != devs.end()) {
                    if (p.memory_bytes > same->memory_bytes) {
                        *same = p;
                        sources[static_cast<std::size_t>(same - devs.begin())] = d;
                    }
                    continue;
                }
            }
            devs.push_back(p);
            sources.push_back(d);
        }
        if (devs.empty()) {
            std::fprintf(stderr, "roda: no device to plan on (see 'roda info')\n");
            return 1;
        }
        // Medição (--measure): velocidade e banda de cada dispositivo; a banda de escrita de um remoto é a do enlace, e vale como `link` se não foi dada.
        double measured_link = 0;
        if (opt.measure) {
            for (std::size_t i = 0; i < devs.size(); ++i) {
                const DeviceMeasure m = measure_device(*sources[i]);
                devs[i].gflops = m.gflops;
                devs[i].h2d_bytes_per_s = m.h2d_bytes_per_s;
                if (devs[i].remote) {
                    // Daqui, a escrita num remoto é a REDE (o enlace). A banda do dispositivo na máquina dele só o servidor sabe: pede (D-044); servidor antigo ou falha = não medida (0), nunca a da rede.
                    measured_link = std::max(measured_link, m.h2d_bytes_per_s);
                    auto rm = remote_measure_device(*sources[i]);
                    devs[i].h2d_bytes_per_s = rm.is_ok() ? rm.value().h2d_bytes_per_s : 0.0;
                    if (rm.is_ok())
                        devs[i].gflops = rm.value().gflops;
                }
            }
            if (link_bytes_per_s <= 0)
                link_bytes_per_s = measured_link;
        }
    }
    // Disco do servidor remoto (--remote-model): ele mede a leitura do disco DELE num arquivo da pasta de modelos; uma medida por servidor (prefixo do id), valendo para os dispositivos dele.
    std::string &remote_disk_note = run.remote_disk_note;
    if (!opt.remote_model.empty()) {
        std::vector<std::pair<std::string, double>> by_server;
        for (std::size_t i = 0; i < devs.size(); ++i) {
            if (!devs[i].remote)
                continue;
            const std::string server = devs[i].id.substr(0, devs[i].id.find(':'));
            auto it = std::find_if(by_server.begin(), by_server.end(), [&](const auto &e) { return e.first == server; });
            if (it == by_server.end()) {
                auto dr = remote_disk_read(*sources[i], opt.remote_model);
                if (!dr.is_ok()) {
                    std::fprintf(stderr, "roda: %s: %s\nroda: hint: put the file there first with 'roda model-put --file PATH --name %s' (the server needs --model-dir)\n", server.c_str(),
                                 dr.status().message().c_str(), opt.remote_model.c_str());
                    return 1;
                }
                by_server.emplace_back(server, dr.value());
                it = by_server.end() - 1;
                remote_disk_note += std::format("{}Remote disk read ({}): {:.0f} MiB/s on '{}'", remote_disk_note.empty() ? "" : "\n", server, dr.value() / (1 << 20), opt.remote_model);
            }
            devs[i].disk_bytes_per_s = it->second;
        }
        if (by_server.empty()) {
            std::fprintf(stderr, "roda: --remote-model needs a --remote server\n");
            return 1;
        }
    }
    // Disco (--disk-mib-s ganha de --disk-path): a leitura do modelo no disco onde ele mora, para os pesos que não cabem na RAM.
    double disk_bytes_per_s = static_cast<double>(opt.disk_mib_s) * (1 << 20);
    std::string &disk_note = run.disk_note;
    if (disk_bytes_per_s <= 0 && !opt.disk_path.empty()) {
        auto dr = measure_disk_read(opt.disk_path);
        if (!dr.is_ok()) {
            std::fprintf(stderr, "roda: %s\nroda: hint: give the speed yourself with --disk-mib-s N, or point --disk-path at an existing model file\n", dr.status().message().c_str());
            return 1;
        }
        disk_bytes_per_s = dr.value().bytes_per_s;
        disk_note = std::format("{} window(s), {} read; the system cache was dropped on a best-effort basis, so this may be optimistic", dr.value().windows, mib(dr.value().bytes_read));
    }
    auto plan = plan_placement(devs, opt.stages, link_bytes_per_s, disk_bytes_per_s);
    if (!plan.is_ok()) {
        std::fprintf(stderr, "roda: %s\n", plan.status().to_string().c_str());
        return 1;
    }
    run.plan = std::move(plan.value());
    run.link_bytes_per_s = link_bytes_per_s;
    run.disk_bytes_per_s = disk_bytes_per_s;
    return 0;
}

int print_plan(const PlanOptions &opt, const PlanRun &run) {
    const std::vector<PlanDevice> &devs = run.devs;
    const double link_bytes_per_s = run.link_bytes_per_s, disk_bytes_per_s = run.disk_bytes_per_s;
    const std::string &remote_disk_note = run.remote_disk_note, &disk_note = run.disk_note;
    const Plan &p = run.plan;
    if (opt.json) {
        JsonWriter j;
        j.begin_object().field("version", kVersion).key("devices").begin_array();
        for (const PlanDevice &d : devs)
            j.begin_object()
                .field("id", d.id)
                .field("remote", d.remote)
                .field("is_cpu", d.is_cpu)
                .field("memory_bytes", d.memory_bytes)
                .field("gflops", d.gflops)
                .field("h2d_bytes_per_s", d.h2d_bytes_per_s)
                .field("disk_bytes_per_s", d.disk_bytes_per_s)
                .end_object();
        j.end_array().field("link_bytes_per_s", link_bytes_per_s).field("disk_bytes_per_s", disk_bytes_per_s).key("stages").begin_array();
        for (std::size_t i = 0; i < p.placements.size(); ++i) {
            const StagePlacement &s = p.placements[i];
            j.begin_object()
                .field("stage", s.stage)
                .field("runs", opt.stages[i].runs == StageRuns::once ? "once" : "loop")
                .field("device", s.device_id)
                .field("fits", s.fits)
                .field("resident_bytes", s.resident_bytes)
                .field("streamed_bytes_per_run", s.streamed_bytes_per_run)
                .field("from_disk", s.from_disk)
                .field("streamed_seconds_per_run", s.streamed_seconds_per_run)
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
    for (const PlanDevice &d : devs) {
        std::printf("  %-12s %-6s %-4s %s", d.id.c_str(), d.remote ? "remote" : "local", d.is_cpu ? "cpu" : "gpu", mib(d.memory_bytes).c_str());
        if (opt.measure) {
            std::printf("  %s", d.gflops > 0 ? std::format("{:.1f} GFLOP/s", d.gflops).c_str() : "GFLOP/s not measured");
            std::printf(", %s", d.h2d_bytes_per_s > 0 ? std::format("{:.0f} MiB/s host to device{}", d.h2d_bytes_per_s / (1 << 20), d.remote ? " (measured on the server)" : "").c_str()
                                                       : d.remote ? "its host-to-device bandwidth could not be measured on the server" : "write bandwidth not measured");
        }
        std::printf("\n");
    }
    if (opt.measure && link_bytes_per_s > 0)
        std::printf("Network write to the remote device(s): %.0f MiB/s%s\n", link_bytes_per_s / (1 << 20), opt.link_mib_s > 0 ? " (given)" : "");
    if (!remote_disk_note.empty())
        std::printf("%s\n", remote_disk_note.c_str());
    if (disk_bytes_per_s > 0)
        std::printf("Disk read: %.0f MiB/s%s%s\n", disk_bytes_per_s / (1 << 20), disk_note.empty() ? " (given)" : " (", disk_note.empty() ? "" : (disk_note + ")").c_str());
    std::printf("Stages:\n");
    for (std::size_t i = 0; i < p.placements.size(); ++i) {
        const StagePlacement &s = p.placements[i];
        std::printf("  %-14s %-4s -> %-10s %s\n      %s\n", s.stage.c_str(), opt.stages[i].runs == StageRuns::once ? "once" : "loop", s.device_id.c_str(),
                    s.fits ? "fits" : "DOES NOT FIT", s.reason.c_str());
        if (!s.fits && s.streamed_seconds_per_run >= 0) {
            if (s.from_disk && disk_bytes_per_s > 0)
                std::printf("      moving those weights takes ~%.1f s per run: read from disk and written to the device (compute time not included)\n", s.streamed_seconds_per_run);
            else if (s.from_disk)
                std::printf("      at least ~%.1f s per run: these weights exceed this machine's RAM, so they come from disk, whose speed was not given (--disk-path FILE or --disk-mib-s N); compute time not included\n",
                            s.streamed_seconds_per_run);
            else
                std::printf("      moving those weights from RAM takes ~%.1f s per run at the measured bandwidth (compute time not included)\n", s.streamed_seconds_per_run);
        }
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

int cmd_plan(const Registry &reg, const PlanOptions &opt) {
    PlanRun run;
    if (const int rc = compute_plan(reg, opt, run); rc != 0)
        return rc;
    return print_plan(opt, run);
}

} // namespace roda::cli
