/**
 * @file plan.cpp
 * @brief `roda plan`: onde cada estágio de uma carga roda, pela memória dos dispositivos (D-042); a regra mora em ::roda::plan_placement.
 */
#include "cli.hpp"
#include "roda/disk.hpp"
#include "roda/version.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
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

/** @brief Bytes de cada escrita da medição de banda (64 MiB), limitados a 1/8 do orçamento do dispositivo. */
constexpr std::size_t kMeasureBytes = std::size_t{64} << 20;

/** @brief Menor buffer que ainda dá uma medição de banda com sentido (1 MiB); abaixo disso a banda fica "não medida". */
constexpr std::size_t kMeasureMinBytes = std::size_t{1} << 20;

/** @brief Execuções medidas de cada teste (3), depois de uma de aquecimento; vale a mediana. */
constexpr unsigned kMeasureRuns = 3;

/** @brief Dimensão do GEMM da medição de velocidade (1024: 1024^3 = ::roda::kMaxGemmMacs, o maior que o dispositivo aceita). */
constexpr std::size_t kMeasureGemmDim = 1024;

/** @brief Padrão de 32 bits do float 1.0f, para encher as matrizes sem NaN nem denormal. */
constexpr uint32_t kOnePattern = 0x3f800000u;

/** @brief O que se mediu de um dispositivo; 0 = não medido. */
struct Measured {
    double gflops = 0;           /**< GFLOP/s de um GEMM float32 1024^3 (mediana de ::kMeasureRuns). */
    double h2d_bytes_per_s = 0;  /**< Bytes por segundo de escrever da RAM no dispositivo (mediana de ::kMeasureRuns). */
};

/** @brief Mediana de poucos valores. @param v Valores (copiados; não vazio). @return A mediana. */
double median_of(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

/** @brief Relógio monotônico, em ms. @return Instante. */
double wall_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

/**
 * @brief Mede um dispositivo com uma escrita grande e um GEMM; o que falhar fica "não medido" (0), sem derrubar o plano.
 * @param d Dispositivo (com probe).
 * @return As medidas.
 */
Measured measure_device(Device &d) {
    Measured m;
    std::size_t bytes = std::min<std::size_t>(kMeasureBytes, static_cast<std::size_t>(d.memory_budget() / 8));
    if (d.info().max_allocation_bytes != 0)
        bytes = std::min<std::size_t>(bytes, static_cast<std::size_t>(d.info().max_allocation_bytes));
    if (bytes >= kMeasureMinBytes) {
        auto buf = d.create_buffer(bytes);
        if (buf.is_ok()) {
            const std::vector<std::byte> host(bytes, std::byte{1});
            std::vector<double> ms;
            bool ok = d.write(*buf.value(), 0, host).is_ok(); // aquecimento
            for (unsigned i = 0; ok && i < kMeasureRuns; ++i) {
                const double t0 = wall_ms();
                ok = d.write(*buf.value(), 0, host).is_ok();
                ms.push_back(wall_ms() - t0);
            }
            if (ok && median_of(ms) > 0.0)
                m.h2d_bytes_per_s = static_cast<double>(bytes) / (median_of(ms) / 1000.0);
        }
    }
    const std::size_t mat = kMeasureGemmDim * kMeasureGemmDim * sizeof(float);
    if (d.info().has_gemm && d.memory_budget() >= 4 * mat) {
        auto a = d.create_buffer(mat), b = d.create_buffer(mat), c = d.create_buffer(mat);
        if (a.is_ok() && b.is_ok() && c.is_ok() && d.fill(*a.value(), 0, mat, kOnePattern).is_ok() && d.fill(*b.value(), 0, mat, kOnePattern).is_ok() &&
            d.fill(*c.value(), 0, mat, 0).is_ok() && d.gemm(kMeasureGemmDim, kMeasureGemmDim, kMeasureGemmDim, *a.value(), *b.value(), *c.value()).is_ok()) {
            std::vector<double> ms;
            bool ok = true;
            for (unsigned i = 0; ok && i < kMeasureRuns; ++i) {
                const double t0 = wall_ms();
                ok = d.gemm(kMeasureGemmDim, kMeasureGemmDim, kMeasureGemmDim, *a.value(), *b.value(), *c.value()).is_ok();
                ms.push_back(wall_ms() - t0);
            }
            if (ok && median_of(ms) > 0.0)
                m.gflops = 2.0 * static_cast<double>(kMeasureGemmDim) * kMeasureGemmDim * kMeasureGemmDim / (median_of(ms) * 1e6);
        }
    }
    return m;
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
    std::vector<Device *> sources; // o dispositivo de cada PlanDevice, na mesma ordem (para medir)
    for (Device *d : reg.devices()) {
        PlanDevice p;
        p.id = d->info().id;
        p.remote = d->info().backend == "remote";
        p.is_cpu = d->info().is_software;
        p.memory_bytes = d->memory_budget();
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
    double link_bytes_per_s = static_cast<double>(opt.link_mib_s) * (1 << 20);
    double measured_link = 0;
    if (opt.measure) {
        for (std::size_t i = 0; i < devs.size(); ++i) {
            const Measured m = measure_device(*sources[i]);
            devs[i].gflops = m.gflops;
            devs[i].h2d_bytes_per_s = m.h2d_bytes_per_s;
            if (devs[i].remote)
                measured_link = std::max(measured_link, m.h2d_bytes_per_s);
        }
        if (link_bytes_per_s <= 0)
            link_bytes_per_s = measured_link;
    }
    // Disco (--disk-mib-s ganha de --disk-path): a leitura do modelo no disco onde ele mora, para os pesos que não cabem na RAM.
    double disk_bytes_per_s = static_cast<double>(opt.disk_mib_s) * (1 << 20);
    std::string disk_note;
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
    const Plan &p = plan.value();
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
            std::printf(", %s", d.h2d_bytes_per_s > 0 ? std::format("{:.0f} MiB/s {}", d.h2d_bytes_per_s / (1 << 20), d.remote ? "write over the network" : "host to device").c_str() : "write bandwidth not measured");
        }
        std::printf("\n");
    }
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

} // namespace roda::cli
