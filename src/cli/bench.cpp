/**
 * @file bench.cpp
 * @brief `roda bench`: mede o SAXPY separando envio, cálculo e retorno, com aquecimento e repetições.
 * @details Responde à pergunta "quanto do tempo é barramento e quanto é cálculo". Cada rodada:
 * **upload** (escreve x e y: 8 bytes por elemento), **compute** (saxpy: lê x e y e escreve y,
 * 12 bytes e 2 operações de ponto flutuante por elemento) e **download** (lê y: 4 bytes por
 * elemento). Cada fase guarda o tempo do host e, se o dispositivo tem relógio próprio, o tempo
 * medido nele: a diferença é o custo de gravar, submeter e esperar.
 *
 * Regras de medida (seção 6 do plano): as rodadas de aquecimento são descartadas (criação de
 * pipeline, primeira alocação, frequência da GPU subindo); toda fase sai com n, média, desvio,
 * mínimo, máximo, mediana e coeficiente de variação. As taxas usam a **mediana**. O resultado da
 * última rodada é conferido contra o host: número rápido e errado não é número.
 */
#include "cli.hpp"

#include "roda/build_info.hpp"
#include "roda/version.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <limits>
#include <optional>
#include <span>

namespace roda::cli {
namespace {

/** @brief Uma fase da rodada. */
enum class Phase {
    upload,   /**< Host → dispositivo (x e y). */
    compute,  /**< saxpy no dispositivo. */
    download, /**< Dispositivo → host (y). */
    count_,   /**< Quantidade de fases (não é fase). */
};

/** @brief Nome da fase na saída. */
constexpr const char *kPhaseName[] = {"upload", "compute", "download"};

/** @brief Bytes movidos por elemento em cada fase (upload: x e y; compute: lê x, y e escreve y; download: y). */
constexpr double kPhaseBytesPerElem[] = {8.0, 12.0, 4.0};

/** @brief Operações de ponto flutuante por elemento no compute (uma multiplicação e uma soma). */
constexpr double kFlopsPerElem = 2.0;

/** @brief Medidas de uma fase em todas as rodadas guardadas. */
struct PhaseSamples {
    std::vector<double> host_ms;   /**< Tempo no host, por rodada. */
    std::vector<double> device_ms; /**< Tempo no dispositivo, por rodada; NaN quando não medido. */
};

/** @brief Resultado de um dispositivo. */
struct DeviceBench {
    Status status;                                          /**< Erro que interrompeu, ou ok. */
    std::size_t mismatches = 0;                             /**< Erros na conferência da última rodada. */
    double max_rel_error = 0.0;                             /**< Maior erro relativo na conferência. */
    PhaseSamples phase[static_cast<int>(Phase::count_)];    /**< Medidas por fase. */
};

/** @brief Agora, em milissegundos de um relógio monotônico. @return ms. */
double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/**
 * @brief Soma tempos do dispositivo; vazio contamina (a fase toda vira "não medida").
 * @param acc Acumulado. @param t Tempo da operação.
 */
void add_device(std::optional<double> &acc, std::optional<double> t) {
    if (acc && t)
        *acc += *t;
    else
        acc.reset();
}

/**
 * @brief Roda o bench num dispositivo.
 * @param dev O dispositivo. @param opt Opções.
 * @return Medidas e conferência.
 */
DeviceBench run_one(Device &dev, const BenchOptions &opt) {
    DeviceBench res;
    const std::size_t n = opt.elements;
    std::vector<float> x(n), y(n), got(n);
    saxpy_inputs(x, y);
    auto bx = dev.create_buffer(n * sizeof(float));
    if (!bx.is_ok()) {
        res.status = bx.status();
        return res;
    }
    auto by = dev.create_buffer(n * sizeof(float));
    if (!by.is_ok()) {
        res.status = by.status();
        return res;
    }
    const unsigned total = opt.warmup + opt.repeat;
    for (unsigned it = 0; it < total; ++it) {
        const bool keep = it >= opt.warmup;
        double t[4];
        std::optional<double> dev_ms[3];

        t[0] = now_ms();
        Status s = dev.write(*bx.value(), 0, std::as_bytes(std::span(x)));
        dev_ms[0] = dev.last_device_time_ms();
        if (s.is_ok()) {
            s = dev.write(*by.value(), 0, std::as_bytes(std::span(y)));
            add_device(dev_ms[0], dev.last_device_time_ms());
        }
        t[1] = now_ms();
        if (s.is_ok()) {
            s = dev.saxpy(kSaxpyA, *bx.value(), *by.value(), n);
            dev_ms[1] = dev.last_device_time_ms();
        }
        t[2] = now_ms();
        if (s.is_ok()) {
            s = dev.read(*by.value(), 0, std::as_writable_bytes(std::span(got)));
            dev_ms[2] = dev.last_device_time_ms();
        }
        t[3] = now_ms();
        if (!s.is_ok()) {
            res.status = s;
            return res;
        }
        if (keep) {
            for (int p = 0; p < 3; ++p) {
                res.phase[p].host_ms.push_back(t[p + 1] - t[p]);
                res.phase[p].device_ms.push_back(dev_ms[p].value_or(std::numeric_limits<double>::quiet_NaN()));
            }
        }
    }
    res.mismatches = saxpy_mismatches(x, y, got, kSaxpyA, res.max_rel_error);
    return res;
}

/** @brief Data e hora UTC em ISO 8601. @return "2026-11-03T20:14:39Z". */
std::string utc_now() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    gmtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

/**
 * @brief Tempo usado para a taxa de uma fase.
 * @details Compute: mediana do dispositivo se toda rodada foi medida nele (tira o custo de
 * submeter e esperar), senão do host. Upload e download: **sempre** o host, de ponta a ponta;
 * no caminho de staging o relógio do dispositivo só vê a cópia dentro da GPU, sem o `memcpy`
 * até o buffer intermediário, e a taxa sairia inflada.
 * @param phase A fase. @param host Resumo do host. @param device Resumo do dispositivo.
 * @param repeat Rodadas. @param from_device Recebe true se veio do dispositivo.
 * @return Milissegundos.
 */
double rate_ms(Phase phase, const Summary &host, const Summary &device, unsigned repeat, bool &from_device) {
    from_device = phase == Phase::compute && device.n == repeat && device.median > 0.0;
    return from_device ? device.median : host.median;
}

} // namespace

int cmd_bench(const Registry &reg, const BenchOptions &opt) {
    std::vector<Device *> devs;
    if (!select_devices(reg, opt.device, devs))
        return 1;
    const std::string date = utc_now();
    const double mib_per_buffer = static_cast<double>(opt.elements) * sizeof(float) / (1024.0 * 1024.0);
    JsonWriter j;
    if (opt.json) {
        j.begin_object()
            .field("version", kVersion)
            .field("commit", kGitCommit)
            .field("dirty", kGitDirty)
            .field("build_type", kBuildType)
            .field("date_utc", date)
            .field("kernel", "saxpy")
            .field("elements", opt.elements)
            .field("warmup", opt.warmup)
            .field("repeat", opt.repeat)
            .key("devices")
            .begin_array();
    } else {
        std::printf("%s\n", version_line().c_str());
        std::printf("bench saxpy: n=%zu (%.1f MiB per buffer), warmup=%u, repeat=%u, %s\n", opt.elements,
                    mib_per_buffer, opt.warmup, opt.repeat, date.c_str());
        std::printf("times in ms; rates from the median: compute uses the device clock when there is one,\n"
                    "upload/download always use the host (end to end)\n");
    }
    int failed = 0;
    for (Device *d : devs) {
        DeviceBench b = run_one(*d, opt);
        const bool ok = b.status.is_ok() && b.mismatches == 0;
        failed += ok ? 0 : 1;
        if (opt.json) {
            j.begin_object()
                .field("id", d->info().id)
                .field("name", d->info().name)
                .field("driver", d->info().driver)
                .field("is_software", d->info().is_software)
                .field("ok", ok)
                .field("error", b.status.is_ok() ? std::string() : b.status.to_string())
                .field("mismatches", b.mismatches)
                .field("max_rel_error", b.max_rel_error)
                .key("phases")
                .begin_object();
        } else {
            std::printf("\n%s  %s\n  (%s)\n", d->info().id.c_str(), d->info().name.c_str(), device_detail(d->info()).c_str());
            if (!b.status.is_ok()) {
                std::printf("  FAIL %s\n", b.status.to_string().c_str());
            } else {
                std::printf("  %-9s %10s %22s %10s %10s %12s  %s\n", "phase", "host med", "host mean +- sd (cv)",
                            "host min", "host max", "device med", "rate");
            }
        }
        double phase_ms[3] = {0.0, 0.0, 0.0}; // ms usados nas taxas: base do teto de sobreposição
        if (b.status.is_ok()) {
            for (int p = 0; p < 3; ++p) {
                const Summary h = summarize(b.phase[p].host_ms);
                const Summary dv = summarize(b.phase[p].device_ms);
                bool from_dev = false;
                const double ms = rate_ms(static_cast<Phase>(p), h, dv, opt.repeat, from_dev);
                phase_ms[p] = ms;
                const double bytes = kPhaseBytesPerElem[p] * static_cast<double>(opt.elements);
                const double gbps = ms > 0.0 ? bytes / (ms * 1e6) : 0.0;
                const double gflops = ms > 0.0 ? kFlopsPerElem * static_cast<double>(opt.elements) / (ms * 1e6) : 0.0;
                if (opt.json) {
                    j.key(kPhaseName[p]).begin_object().field("bytes", bytes).key("host_ms");
                    json_summary(j, h);
                    j.key("device_ms");
                    if (dv.n)
                        json_summary(j, dv);
                    else
                        j.null();
                    j.field("rate_from", from_dev ? "device" : "host").field("gb_per_s", gbps);
                    if (p == static_cast<int>(Phase::compute))
                        j.field("gflop_per_s", gflops);
                    j.end_object();
                } else {
                    const std::string spread = std::format("{:.3f} +- {:.3f} ({:.0f}%)", h.mean, h.stddev, h.cv * 100.0);
                    const std::string dev_med = dv.n ? std::format("{:.3f}", dv.median) : std::string("-");
                    std::string rate = std::format("{:.2f} GB/s", gbps);
                    if (p == static_cast<int>(Phase::compute))
                        rate += std::format(", {:.2f} GFLOP/s", gflops);
                    rate += from_dev ? " (device)" : " (host)";
                    std::printf("  %-9s %10.3f %22s %10.3f %10.3f %12s  %s\n", kPhaseName[p], h.median, spread.c_str(),
                                h.min, h.max, dev_med.c_str(), rate.c_str());
                }
            }
        }
        // Teto de sobrepor cópia e computação (D-011, etapa 0.3): limite superior, não medição.
        const double ceiling = b.status.is_ok()
                                   ? overlap_ceiling(phase_ms[static_cast<int>(Phase::upload)] +
                                                         phase_ms[static_cast<int>(Phase::download)],
                                                     phase_ms[static_cast<int>(Phase::compute)])
                                   : 0.0;
        if (opt.json) {
            j.end_object().field("overlap_ceiling", ceiling).end_object();
        } else if (b.status.is_ok()) {
            std::printf("  check: %s (max_rel_error=%.3g, mismatches=%zu)\n", ok ? "PASS" : "FAIL", b.max_rel_error,
                        b.mismatches);
            std::printf("  overlap ceiling: %.1f%% = min(copy, compute) / (copy + compute), an upper bound on what\n"
                        "  overlapping copy and compute could save; not a measurement\n",
                        ceiling * 100.0);
        }
    }
    if (opt.json) {
        j.end_array().end_object();
        std::printf("%s\n", j.str().c_str());
    }
    return failed ? 1 : 0;
}

} // namespace roda::cli
