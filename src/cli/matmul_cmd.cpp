/**
 * @file matmul_cmd.cpp
 * @brief `roda matmul`: `C = A·B` distribuído, repetido no mesmo runtime, para medir `skip_slow`, `decreasing` e a política (D-061).
 * @details É uma ferramenta de medida, não uma afirmação de ganho: mostra, por chamada, o tempo, o GFLOP/s e a divisão por
 * dispositivo, e no fim a vazão que o runtime aprendeu (a que `--skip-slow` consulta). As chamadas 2 a R são as que a `skip_slow`
 * pode ter mudado, porque a primeira de um runtime novo ainda não tem medida de ninguém. A conferência (8 linhas de C contra o host,
 * em double) roda fora da janela medida; `C` começa cheio de NaN para que uma linha que nenhum bloco escreveu seja pega.
 */
#include "cli.hpp"

#include "roda/stats.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace roda::cli {
namespace {

/** @brief Agora, em ms monotônicos. @return ms. */
double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** @brief Tolerância relativa à soma dos módulos, como em ::roda::cli::gemm_reference (o arredondamento de float é proporcional a ela). */
constexpr double kMatmulRelTol = 1e-5;
/** @brief Tolerância absoluta somada à relativa, como em ::roda::cli::gemm_reference. */
constexpr double kMatmulAbsTol = 1e-6;

/** @brief O que uma chamada deu. */
struct CallResult {
    double wall_ms = 0.0;                 /**< Da chamada a `matmul` até ela voltar (sem a conferência), em ms. */
    std::vector<MatmulShare> shares;      /**< O que cada dispositivo fez. */
    std::size_t mismatches = 0;           /**< Elementos amostrados fora da tolerância. */
    double max_error = 0.0;               /**< Maior erro absoluto nas linhas amostradas. */
    std::string error;                    /**< Vazio, ou a mensagem do erro de `matmul`. */
};

/** @brief Nome da política no relatório. @param p A política. @return "cost" ou "pull". */
const char *policy_label(SchedPolicy p) { return p == SchedPolicy::cost_aware ? "cost" : "pull"; }

/** @brief GFLOP/s de uma multiplicação quadrada. @param dim Dimensão. @param ms Tempo em ms (> 0). @return `2*dim^3 / ms`, em 10^9 operações por segundo; 0 se `ms` não é positivo. */
double gflops(std::size_t dim, double ms) {
    if (ms <= 0.0)
        return 0.0;
    const double d = static_cast<double>(dim);
    return 2.0 * d * d * d / (ms * 1e6);
}

} // namespace

MatmulOptions matmul_options_from(const MatmulCmdOptions &o) {
    MatmulOptions m;
    m.parts = o.parts;
    m.allow_software = !o.gpu_only;
    if (!o.device.empty())
        m.only.push_back(o.device);
    m.skip_slow = o.skip_slow;
    m.decreasing = o.decreasing;
    return m;
}

std::vector<std::size_t> matmul_sample_rows(std::size_t dim) {
    std::vector<std::size_t> rows;
    if (dim == 0)
        return rows;
    const std::size_t n = std::min(kMatmulSampleRows, dim);
    for (std::size_t i = 0; i < n; ++i)
        rows.push_back(n == 1 ? 0 : i * (dim - 1) / (n - 1));
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}

std::size_t matmul_sample_mismatches(std::size_t dim, const std::vector<float> &a, const std::vector<float> &b,
                                     const std::vector<float> &c, double &max_excess) {
    const std::vector<std::size_t> rows = matmul_sample_rows(dim);
    max_excess = 0.0;
    if (dim == 0 || a.size() != dim * dim || b.size() != dim * dim || c.size() != dim * dim) {
        max_excess = std::numeric_limits<double>::infinity();
        return std::max<std::size_t>(rows.size() * dim, 1);
    }
    std::size_t bad = 0;
    std::vector<double> acc(dim), mag(dim);
    for (const std::size_t i : rows) {
        std::fill(acc.begin(), acc.end(), 0.0);
        std::fill(mag.begin(), mag.end(), 0.0);
        for (std::size_t k = 0; k < dim; ++k) {
            const double aik = a[i * dim + k];
            for (std::size_t j = 0; j < dim; ++j) {
                const double p = aik * static_cast<double>(b[k * dim + j]);
                acc[j] += p;
                mag[j] += std::fabs(p);
            }
        }
        for (std::size_t j = 0; j < dim; ++j) {
            const double got = c[i * dim + j];
            const double err = std::fabs(got - acc[j]);
            if (!(err <= kMatmulRelTol * mag[j] + kMatmulAbsTol)) { // NaN cai aqui
                ++bad;
                max_excess = std::isnan(err) ? std::numeric_limits<double>::infinity() : std::max(max_excess, err);
            } else {
                max_excess = std::max(max_excess, err);
            }
        }
    }
    return bad;
}

int cmd_matmul(const Registry &reg, const MatmulCmdOptions &opt) {
    if (!opt.device.empty()) {
        std::vector<Device *> sel;
        if (!select_devices(reg, opt.device, sel))
            return 1;
    }
    std::vector<float> a, b;
    gemm_inputs(opt.dim, a, b);
    std::vector<float> c(opt.dim * opt.dim);
    RuntimeOptions ro;
    ro.policy = opt.policy;
    Runtime rt(reg, ro);
    const MatmulOptions mo = matmul_options_from(opt);
    const bool corrupt = [] { const char *e = std::getenv("RODA_MATMUL_CORRUPT_RESULT"); return e && *e && *e != '0'; }();

    std::vector<CallResult> calls;
    std::vector<double> walls;
    bool failed = false;
    for (unsigned r = 0; r < opt.repeat && !failed; ++r) {
        std::fill(c.begin(), c.end(), std::numeric_limits<float>::quiet_NaN());
        CallResult cr;
        const double t0 = now_ms();
        auto res = matmul(rt, reg, opt.dim, opt.dim, opt.dim, a, b, c, mo);
        cr.wall_ms = now_ms() - t0;
        if (!res.is_ok()) {
            cr.error = res.status().message();
            failed = true;
        } else {
            cr.shares = std::move(res.value());
            if (corrupt)
                c[0] += 1.0f; // só para provar que a conferência abaixo ainda roda
            cr.mismatches = matmul_sample_mismatches(opt.dim, a, b, c, cr.max_error);
            if (cr.mismatches != 0)
                failed = true;
            walls.push_back(cr.wall_ms);
        }
        calls.push_back(std::move(cr));
    }
    const Summary all = summarize(walls);
    Summary after_first;
    if (walls.size() > 1)
        after_first = summarize(std::span<const double>(walls).subspan(1));
    // O que o runtime aprendeu de cada dispositivo (a vazão que a skip_slow consulta).
    std::vector<std::pair<std::string, double>> learned;
    for (const Device *d : reg.devices())
        if (const auto v = rt.ms_per_gmac(d->info().id))
            learned.emplace_back(d->info().id, *v);

    if (opt.json) {
        JsonWriter j;
        j.begin_object()
            .field("dim", opt.dim)
            .field("repeat", opt.repeat)
            .field("parts", opt.parts)
            .field("policy", policy_label(opt.policy))
            .field("skip_slow", opt.skip_slow)
            .field("decreasing", opt.decreasing)
            .field("gpu_only", opt.gpu_only)
            .field("device", opt.device)
            .key("calls")
            .begin_array();
        for (const CallResult &cr : calls) {
            j.begin_object()
                .field("wall_ms", cr.wall_ms)
                .field("gflops", gflops(opt.dim, cr.wall_ms))
                .field("mismatches", cr.mismatches)
                .field("max_error", cr.max_error)
                .field("error", cr.error)
                .key("shares")
                .begin_array();
            for (const MatmulShare &s : cr.shares)
                j.begin_object().field("id", s.device_id).field("tasks", s.tasks).field("rows", s.rows).field("busy_ms", s.busy_ms).end_object();
            j.end_array().end_object();
        }
        j.end_array().key("wall_ms");
        json_summary(j, all);
        j.key("wall_ms_after_first");
        if (walls.size() > 1)
            json_summary(j, after_first);
        else
            j.null();
        j.key("learned_ms_per_gmac").begin_array();
        for (const auto &[id, v] : learned)
            j.begin_object().field("id", id).field("ms_per_gmac", v).end_object();
        j.end_array().field("failed", failed).end_object();
        std::printf("%s\n", j.str().c_str());
        return failed ? 1 : 0;
    }

    std::printf("%s\n", version_line().c_str());
    std::printf("matmul: C = A*B, %zux%zux%zu float32, %u call(s) on ONE runtime (what a call measures feeds the next one's --skip-slow)\n",
                opt.dim, opt.dim, opt.dim, opt.repeat);
    std::printf("options: policy=%s parts=%s skip_slow=%s decreasing=%s gpu_only=%s device=%s\n", policy_label(opt.policy),
                opt.parts == 0 ? "auto" : std::to_string(opt.parts).c_str(), opt.skip_slow ? "on" : "off", opt.decreasing ? "on" : "off",
                opt.gpu_only ? "on" : "off", opt.device.empty() ? "all" : opt.device.c_str());
    std::printf("The check (%zu rows of C against the host, in double) runs outside the timed window.\n\n", matmul_sample_rows(opt.dim).size());
    for (std::size_t i = 0; i < calls.size(); ++i) {
        const CallResult &cr = calls[i];
        if (!cr.error.empty()) {
            std::printf("  call %2zu: FAILED: %s\n", i + 1, cr.error.c_str());
            continue;
        }
        std::printf("  call %2zu: %9.1f ms  %8.2f GFLOP/s  ", i + 1, cr.wall_ms, gflops(opt.dim, cr.wall_ms));
        for (const MatmulShare &s : cr.shares)
            std::printf(" %s=%llu blocks/%llu rows/%.0f ms busy", s.device_id.c_str(), static_cast<unsigned long long>(s.tasks),
                        static_cast<unsigned long long>(s.rows), s.busy_ms);
        if (cr.mismatches != 0)
            std::printf("   CHECK FAILED: %zu sampled element(s) out of tolerance (max abs error %g)", cr.mismatches, cr.max_error);
        std::printf("\n");
    }
    if (!walls.empty()) {
        std::printf("\n  all calls:        median %.1f ms (sd %.1f, min %.1f, max %.1f)\n", all.median, all.stddev, all.min, all.max);
        if (walls.size() > 1)
            std::printf("  calls 2..%zu:      median %.1f ms (sd %.1f, min %.1f, max %.1f)  <- where --skip-slow can act\n", walls.size(),
                        after_first.median, after_first.stddev, after_first.min, after_first.max);
    }
    if (!learned.empty()) {
        std::printf("  learned speed (ms per 10^9 multiply-adds, lower = faster):");
        for (const auto &[id, v] : learned)
            std::printf("  %s=%.1f", id.c_str(), v);
        std::printf("\n");
    }
    for (const Device *d : reg.devices())
        if (d->info().is_software && d->info().backend != "cpu" && !opt.gpu_only)
            std::printf("  note: %s is the CPU emulating a GPU (%s); it competes with cpu:0 for the same cores\n", d->info().id.c_str(),
                        d->info().name.c_str());
    return failed ? 1 : 0;
}

} // namespace roda::cli
