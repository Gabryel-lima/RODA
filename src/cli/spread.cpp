/**
 * @file spread.cpp
 * @brief `roda spread`: T tarefas independentes (alocar, enviar, saxpy, trazer, conferir) em cada
 * dispositivo sozinho e depois em todos juntos pela fila compartilhada do ::roda::Runtime.
 * @details Mede o critério 3 do plano ("distribuir tarefas independentes entre dispositivos
 * heterogêneos") e se isso compensa: tempo total de cada caso, tarefas por dispositivo no caso
 * conjunto e o ganho sobre o **melhor** dispositivo sozinho (não sobre o pior, que inflaria o número).
 * Cada caso roda `--repeat` vezes (runtime novo a cada vez); o relatório usa a mediana e mostra o
 * desvio. A ordem dos casos se alterna entre rodadas para não favorecer quem roda com a máquina fria.
 */
#include "cli.hpp"

#include "roda/runtime.hpp"
#include "roda/version.hpp"

#include <chrono>
#include <memory>
#include <cstdio>
#include <span>

namespace roda::cli {
namespace {

/** @brief Agora, em ms monotônicos. @return ms. */
double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** @brief Entradas comuns a todas as tarefas: preparadas uma vez, fora da medida. */
struct SpreadInputs {
    std::vector<float> x; /**< x do saxpy. */
    std::vector<float> y; /**< y antes do saxpy. */
};

/**
 * @brief Tarefa do spread: envia as entradas, roda o saxpy, traz e confere.
 * @param in Entradas compartilhadas (só leitura; vivem mais que as tarefas).
 * @return A função; resultado errado vira ::roda::Errc::internal.
 * @details A conferência é trabalho de host dentro da tarefa (O(n), como o download): no caso
 *          "all" ela corre em paralelo nas threads dos dispositivos. Por isso o ganho medido mistura
 *          paralelismo de GPU com paralelismo de host; ver docs/FERRAMENTAS.md.
 */
TaskFn spread_task(std::shared_ptr<const SpreadInputs> in) {
    return [in](Device &d) -> Status {
        const std::size_t n = in->x.size();
        std::vector<float> got(n);
        auto bx = d.create_buffer(n * sizeof(float));
        if (!bx.is_ok())
            return bx.status();
        auto by = d.create_buffer(n * sizeof(float));
        if (!by.is_ok())
            return by.status();
        if (Status s = d.write(*bx.value(), 0, std::as_bytes(std::span(in->x))); !s.is_ok())
            return s;
        if (Status s = d.write(*by.value(), 0, std::as_bytes(std::span(in->y))); !s.is_ok())
            return s;
        if (Status s = d.saxpy(kSaxpyA, *bx.value(), *by.value(), n); !s.is_ok())
            return s;
        if (Status s = d.read(*by.value(), 0, std::as_writable_bytes(std::span(got))); !s.is_ok())
            return s;
        double err = 0.0;
        if (std::size_t bad = saxpy_mismatches(in->x, in->y, got, kSaxpyA, err))
            return Status(Errc::internal, std::format("{} elementos errados", bad));
        return Status::ok();
    };
}

/** @brief Resultado de um caso (um dispositivo ou todos). */
struct CaseResult {
    std::string label;                    /**< "vulkan:0" ou "all". */
    double wall_ms = 0.0;                 /**< Da primeira submissão à última conclusão. */
    std::size_t failed = 0;               /**< Tarefas que falharam. */
    std::string first_error;              /**< Primeiro erro, para o relatório. */
    std::vector<DeviceMetrics> metrics;   /**< Contadores do runtime no fim do caso. */
};

/**
 * @brief Roda um caso num runtime novo (contadores zerados).
 * @param reg Registro. @param opt Opções. @param placement Dispositivo do caso; vazio = todos.
 * @param in Entradas compartilhadas.
 * @return O resultado.
 */
CaseResult run_case(const Registry &reg, const SpreadOptions &opt, const std::string &placement,
                    const std::shared_ptr<const SpreadInputs> &in) {
    CaseResult c;
    c.label = placement.empty() ? "all" : placement;
    Runtime rt(reg);
    TaskOptions to;
    to.placement = placement.empty() ? Placement::any() : Placement::on(placement);
    to.memory_bytes = 2 * opt.elements * sizeof(float);
    to.allow_software = !opt.gpu_only;
    std::vector<std::future<TaskResult>> futs;
    const double t0 = now_ms();
    for (unsigned i = 0; i < opt.tasks; ++i)
        futs.push_back(rt.submit(spread_task(in), to));
    for (auto &f : futs) {
        TaskResult r = f.get();
        if (!r.status.is_ok()) {
            if (c.failed++ == 0)
                c.first_error = r.status.to_string();
        }
    }
    c.wall_ms = now_ms() - t0;
    c.metrics = rt.metrics();
    return c;
}

} // namespace

int cmd_spread(const Registry &reg, const SpreadOptions &opt) {
    std::vector<Device *> devs;
    for (Device *d : reg.devices())
        if (!opt.gpu_only || !d->info().is_software)
            devs.push_back(d);
    if (devs.empty()) {
        std::fprintf(stderr, "roda: no device to use%s (see 'roda info')\n", opt.gpu_only ? " with --gpu-only" : "");
        return 1;
    }
    auto in = std::make_shared<SpreadInputs>();
    in->x.resize(opt.elements);
    in->y.resize(opt.elements);
    saxpy_inputs(in->x, in->y);
    // labels[k]: um caso por dispositivo e o conjunto ("" = todos), na ordem do relatório.
    std::vector<std::string> labels;
    for (Device *d : devs)
        labels.push_back(d->info().id);
    labels.push_back("");
    std::vector<std::vector<double>> wall(labels.size());
    std::vector<CaseResult> last(labels.size());
    for (unsigned r = 0; r < opt.repeat; ++r) {
        for (std::size_t k = 0; k < labels.size(); ++k) {
            const std::size_t idx = r % 2 ? labels.size() - 1 - k : k; // ordem alternada
            CaseResult c = run_case(reg, opt, labels[idx], in);
            if (c.failed == 0)
                wall[idx].push_back(c.wall_ms);
            if (c.failed || last[idx].failed == 0) // guarda a rodada mais recente, mas não esconde uma falha
                last[idx] = std::move(c);
        }
    }
    std::vector<Summary> sums;
    for (const auto &w : wall)
        sums.push_back(summarize(w));

    double best_ms = 0.0;
    std::string best;
    for (std::size_t i = 0; i + 1 < labels.size(); ++i)
        if (last[i].failed == 0 && sums[i].n && (best.empty() || sums[i].median < best_ms)) {
            best_ms = sums[i].median;
            best = labels[i];
        }
    const Summary &all_s = sums.back();
    const CaseResult &all = last.back();
    const double speedup = all.failed == 0 && all_s.median > 0.0 && !best.empty() ? best_ms / all_s.median : 0.0;
    std::size_t failed = 0;
    for (const auto &c : last)
        failed += c.failed;

    if (opt.json) {
        JsonWriter j;
        j.begin_object()
            .field("version", kVersion)
            .field("tasks", opt.tasks)
            .field("elements", opt.elements)
            .field("gpu_only", opt.gpu_only)
            .field("repeat", opt.repeat)
            .key("cases")
            .begin_array();
        for (std::size_t k = 0; k < labels.size(); ++k) {
            const CaseResult &c = last[k];
            j.begin_object().field("label", c.label).key("wall_ms");
            json_summary(j, sums[k]);
            j.field("failed", c.failed)
                .field("first_error", c.first_error)
                .key("per_device")
                .begin_array();
            for (const auto &m : c.metrics)
                j.begin_object()
                    .field("id", m.id)
                    .field("tasks_ok", m.tasks_ok)
                    .field("tasks_failed", m.tasks_failed)
                    .field("busy_ms", m.busy_ms)
                    .field("healthy", m.healthy)
                    .end_object();
            j.end_array().end_object();
        }
        j.end_array().field("best_single", best).field("speedup_vs_best_single", speedup).end_object();
        std::printf("%s\n", j.str().c_str());
        return failed ? 1 : 0;
    }

    std::printf("%s\n", version_line().c_str());
    std::printf("spread: %u independent tasks, each = alloc + upload + saxpy(n=%zu) + download + check\n", opt.tasks,
                opt.elements);
    std::printf("%u runs per case (median +- sd). The check runs on the host inside each task, so\n"
                "'all' also parallelizes host work across device threads.\n\n",
                opt.repeat);
    for (std::size_t k = 0; k < labels.size(); ++k) {
        const CaseResult &c = last[k];
        const Summary &w = sums[k];
        std::printf("  %-10s %10.1f +- %7.1f ms  %8.1f tasks/s", c.label.c_str(), w.median, w.stddev,
                    w.median > 0.0 ? 1000.0 * opt.tasks / w.median : 0.0);
        if (c.failed)
            std::printf("  FAILED %zu: %s", c.failed, c.first_error.c_str());
        std::printf("\n");
    }
    std::printf("\n  split of 'all' (last run):");
    for (const auto &m : all.metrics)
        if (m.tasks_ok || m.tasks_failed)
            std::printf("  %s=%llu (busy %.0f ms)", m.id.c_str(), static_cast<unsigned long long>(m.tasks_ok), m.busy_ms);
    std::printf("\n");
    if (speedup > 0.0)
        std::printf("  'all' vs best single (%s): %.2fx%s\n", best.c_str(), speedup,
                    speedup < 1.0 ? "  (slower: distributing did not pay off here)" : "");
    return failed ? 1 : 0;
}

} // namespace roda::cli
