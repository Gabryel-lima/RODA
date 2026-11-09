/**
 * @file spread.cpp
 * @brief `roda spread`: T tarefas independentes (alocar, enviar, saxpy, trazer, conferir) em cada
 * dispositivo sozinho e depois em todos juntos pela fila compartilhada do ::roda::Runtime.
 * @details Mede o critério 3 do plano ("distribuir tarefas independentes entre dispositivos
 * heterogêneos") e se isso compensa: tempo total de cada caso, tarefas por dispositivo no caso
 * conjunto e o ganho sobre o **melhor** dispositivo sozinho (não sobre o pior, que inflaria o número).
 * Cada caso roda `--repeat` vezes (runtime novo a cada vez); o relatório usa a mediana e mostra o
 * desvio. A ordem dos casos se alterna entre rodadas para não favorecer quem roda com a máquina fria.
 * A conferência dos resultados roda **depois** da janela medida (em lote, na thread chamadora), para que
 * o caso conjunto não ganhe paralelismo de host que o caso de um dispositivo só não tem (D-011, etapa 0);
 * o tempo dela sai à parte (`verify_ms`).
 */
#include "cli.hpp"

#include "roda/runtime.hpp"
#include "roda/version.hpp"

#include <chrono>
#include <cstdlib>
#include <memory>
#include <utility>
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
    unsigned iters = 1;   /**< Aplicações seguidas do saxpy em cada tarefa (1 a ::roda::cli::kMaxSaxpyIters). */
    SpreadKernel kernel = SpreadKernel::saxpy; /**< Operação de cada tarefa. */
    std::size_t dim = 0;                       /**< Dimensão do GEMM (só com `kernel == gemm`). */
    std::vector<float> ga;                     /**< A do GEMM (dim x dim). */
    std::vector<float> gb;                     /**< B do GEMM (dim x dim). */
    std::vector<double> gref;                  /**< C esperado, calculado uma vez no host (todas as tarefas usam as mesmas entradas). */
    std::vector<double> gtol;                  /**< Erro aceito por elemento de C. */
    long corrupt_task = -1; /**< Só para teste (`RODA_SPREAD_CORRUPT_TASK`): índice da tarefa cujo resultado é estragado; -1 = nenhuma. */
};

/** @brief Saídas das tarefas de um caso: a de índice i escreve só a posição i (sem corrida); vazia = não rodou. */
using SpreadOutputs = std::vector<std::vector<float>>;

/**
 * @brief Tarefa do spread: envia as entradas, roda o saxpy `iters` vezes e traz o resultado.
 * @param in Entradas compartilhadas (só leitura; vivem mais que as tarefas).
 * @param outs Saídas do caso; a tarefa guarda o resultado em `(*outs)[index]` (a posição já deve existir).
 * @param index Posição desta tarefa em `outs` (0 a tarefas - 1).
 * @return A função; só falha por erro do dispositivo. **Não confere** o resultado: a conferência é do
 *         lote, depois da janela medida (veja run_case).
 */
TaskFn spread_task(std::shared_ptr<const SpreadInputs> in, std::shared_ptr<SpreadOutputs> outs, std::size_t index) {
    if (in->kernel == SpreadKernel::gemm)
        return [in, outs, index](Device &d) -> Status {
            const std::size_t dim = in->dim;
            const std::size_t bytes = dim * dim * sizeof(float);
            std::vector<float> got(dim * dim);
            auto ba = d.create_buffer(bytes);
            if (!ba.is_ok())
                return ba.status();
            auto bb = d.create_buffer(bytes);
            if (!bb.is_ok())
                return bb.status();
            auto bc = d.create_buffer(bytes);
            if (!bc.is_ok())
                return bc.status();
            if (Status s = d.write(*ba.value(), 0, std::as_bytes(std::span(in->ga))); !s.is_ok())
                return s;
            if (Status s = d.write(*bb.value(), 0, std::as_bytes(std::span(in->gb))); !s.is_ok())
                return s;
            if (Status s = d.gemm(dim, dim, dim, *ba.value(), *bb.value(), *bc.value()); !s.is_ok())
                return s;
            if (Status s = d.read(*bc.value(), 0, std::as_writable_bytes(std::span(got))); !s.is_ok())
                return s;
            if (in->corrupt_task >= 0 && static_cast<std::size_t>(in->corrupt_task) == index && !got.empty())
                got[0] += 1.0f; // gancho de teste
            (*outs)[index] = std::move(got);
            return Status::ok();
        };
    return [in, outs, index](Device &d) -> Status {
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
        for (unsigned k = 0; k < in->iters; ++k)
            if (Status s = d.saxpy(kSaxpyA, *bx.value(), *by.value(), n); !s.is_ok())
                return s;
        if (Status s = d.read(*by.value(), 0, std::as_writable_bytes(std::span(got))); !s.is_ok())
            return s;
        if (in->corrupt_task >= 0 && static_cast<std::size_t>(in->corrupt_task) == index && !got.empty())
            got[0] += 1.0f; // gancho de teste: a conferência em lote tem de pegar isto
        (*outs)[index] = std::move(got);
        return Status::ok();
    };
}

/**
 * @brief Pergunta ao dispositivo se ele implementa o GEMM, com uma conta de 1x1x1.
 * @param d O dispositivo.
 * @return ok se implementa; ::roda::Errc::not_supported (com o motivo do backend) se não; outro erro se a sondagem falhou.
 */
Status probe_gemm(Device &d) {
    auto a = d.create_buffer(sizeof(float)), b = d.create_buffer(sizeof(float)), c = d.create_buffer(sizeof(float));
    if (!a.is_ok())
        return a.status();
    if (!b.is_ok())
        return b.status();
    if (!c.is_ok())
        return c.status();
    const float one = 1.0f;
    if (Status s = d.write(*a.value(), 0, std::as_bytes(std::span(&one, 1))); !s.is_ok())
        return s;
    if (Status s = d.write(*b.value(), 0, std::as_bytes(std::span(&one, 1))); !s.is_ok())
        return s;
    return d.gemm(1, 1, 1, *a.value(), *b.value(), *c.value());
}

/** @brief Resultado de um caso (um dispositivo ou todos). */
struct CaseResult {
    std::string label;                    /**< "vulkan:0" ou "all". */
    double wall_ms = 0.0;                 /**< Da primeira submissão à última conclusão (sem a conferência). */
    double verify_ms = 0.0;               /**< Conferência em lote dos resultados, depois da janela medida, em ms. */
    std::size_t failed = 0;               /**< Tarefas que falharam. */
    std::string first_error;              /**< Primeiro erro, para o relatório. */
    std::vector<DeviceMetrics> metrics;   /**< Contadores do runtime no fim do caso. */
};

/**
 * @brief Roda um caso num runtime novo (contadores zerados).
 * @param reg Registro. @param opt Opções. @param placement Dispositivo do caso; vazio = todos.
 * @param in Entradas compartilhadas. @param exclude Dispositivos fora do caso conjunto (não implementam a operação).
 * @return O resultado.
 */
CaseResult run_case(const Registry &reg, const SpreadOptions &opt, const std::string &placement,
                    const std::shared_ptr<const SpreadInputs> &in, const std::vector<std::string> &exclude) {
    CaseResult c;
    c.label = placement.empty() ? "all" : placement;
    RuntimeOptions ro;
    ro.policy = opt.policy;
    Runtime rt(reg, ro);
    TaskOptions to;
    to.placement = placement.empty() ? Placement::any() : Placement::on(placement);
    to.memory_bytes = (opt.kernel == SpreadKernel::gemm ? 3 * opt.dim * opt.dim : 2 * opt.elements) * sizeof(float);
    to.allow_software = !opt.gpu_only;
    to.exclude = exclude;
    auto outs = std::make_shared<SpreadOutputs>(opt.tasks);
    std::vector<std::future<TaskResult>> futs;
    const double t0 = now_ms();
    for (unsigned i = 0; i < opt.tasks; ++i)
        futs.push_back(rt.submit(spread_task(in, outs, i), to));
    std::vector<bool> ran(opt.tasks, false); // true = a tarefa terminou sem erro e deixou um resultado a conferir
    for (std::size_t i = 0; i < futs.size(); ++i) {
        TaskResult r = futs[i].get();
        if (r.status.is_ok()) {
            ran[i] = true;
        } else if (c.failed++ == 0) {
            c.first_error = r.status.to_string();
        }
    }
    c.wall_ms = now_ms() - t0;
    // Conferência em lote, fora da janela medida: erro de resultado conta como tarefa que falhou.
    const double t1 = now_ms();
    for (std::size_t i = 0; i < outs->size(); ++i) {
        if (!ran[i])
            continue;
        double err = 0.0;
        const std::size_t bad = in->kernel == SpreadKernel::gemm
                                    ? gemm_mismatches((*outs)[i], in->gref, in->gtol)
                                    : saxpy_mismatches(in->x, in->y, (*outs)[i], kSaxpyA, err, in->iters);
        if (bad) {
            if (c.failed++ == 0)
                c.first_error = Status(Errc::internal, std::format("task {}: {} wrong elements", i, bad)).to_string();
        }
        std::vector<float>().swap((*outs)[i]); // devolve a memória à medida que confere
    }
    c.verify_ms = now_ms() - t1;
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
    // Dispositivo que não implementa a operação fica de fora, dito em voz alta (pulado não é "passou" nem "falhou"):
    // sem isto, o caso conjunto perderia as tarefas que caíssem nele.
    std::vector<std::pair<std::string, std::string>> skipped; // id, motivo
    std::vector<std::string> exclude;
    if (opt.kernel == SpreadKernel::gemm) {
        std::vector<Device *> able;
        for (Device *d : devs) {
            const Status ps = probe_gemm(*d);
            if (ps.code() == Errc::not_supported) {
                skipped.emplace_back(d->info().id, ps.to_string());
                exclude.push_back(d->info().id);
            } else {
                able.push_back(d); // erro que não é not_supported aparece como falha do caso dele
            }
        }
        if (able.empty()) {
            std::fprintf(stderr, "roda: no device implements gemm:\n");
            for (const auto &[id, why] : skipped)
                std::fprintf(stderr, "  %s: %s\n", id.c_str(), why.c_str());
            return 1;
        }
        devs = able;
    }
    auto in = std::make_shared<SpreadInputs>();
    in->iters = opt.iters;
    in->kernel = opt.kernel;
    in->dim = opt.dim;
    if (const char *c = std::getenv("RODA_SPREAD_CORRUPT_TASK"); c && *c)
        in->corrupt_task = std::strtol(c, nullptr, 10);
    if (opt.kernel == SpreadKernel::gemm) {
        gemm_inputs(opt.dim, in->ga, in->gb);
        gemm_reference(opt.dim, in->ga, in->gb, in->gref, in->gtol); // uma vez: as entradas são iguais em toda tarefa
    } else {
        in->x.resize(opt.elements);
        in->y.resize(opt.elements);
        saxpy_inputs(in->x, in->y);
    }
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
            CaseResult c = run_case(reg, opt, labels[idx], in, exclude);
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
            .field("kernel", opt.kernel == SpreadKernel::gemm ? "gemm" : "saxpy")
            .field("elements", opt.elements)
            .field("dim", opt.dim)
            .field("iters", opt.iters)
            .field("policy", opt.policy == SchedPolicy::cost_aware ? "cost" : "pull")
            .field("gpu_only", opt.gpu_only)
            .field("repeat", opt.repeat)
            .key("cases")
            .begin_array();
        for (std::size_t k = 0; k < labels.size(); ++k) {
            const CaseResult &c = last[k];
            j.begin_object().field("label", c.label).key("wall_ms");
            json_summary(j, sums[k]);
            j.field("verify_ms", c.verify_ms)
                .field("failed", c.failed)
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
        j.end_array().key("skipped").begin_array();
        for (const auto &[id, why] : skipped)
            j.begin_object().field("id", id).field("reason", why).end_object();
        j.end_array().field("best_single", best).field("speedup_vs_best_single", speedup).end_object();
        std::printf("%s\n", j.str().c_str());
        return failed ? 1 : 0;
    }

    std::printf("%s\n", version_line().c_str());
    if (opt.kernel == SpreadKernel::gemm)
        std::printf("spread: %u independent tasks, each = alloc + upload + gemm %zux%zux%zu + download\n", opt.tasks,
                    opt.dim, opt.dim, opt.dim);
    else
        std::printf("spread: %u independent tasks, each = alloc + upload + saxpy x%u (n=%zu) + download\n", opt.tasks,
                    opt.iters, opt.elements);
    std::printf("queue policy of 'all': %s\n", opt.policy == SchedPolicy::cost_aware ? "cost (slow devices leave the tail to faster ones)" : "pull");
    std::printf("%u runs per case (median +- sd). The check runs in a batch after the timed window\n"
                "(verify_ms, last run), so it adds no host parallelism to any case.\n\n",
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
    for (const auto &[id, why] : skipped)
        std::printf("  %-10s SKIPPED, not run and not part of 'all': %s\n", id.c_str(), why.c_str());
    std::printf("\n  check outside the timing (last run, ms):");
    for (std::size_t k = 0; k < labels.size(); ++k)
        std::printf("  %s=%.1f", last[k].label.c_str(), last[k].verify_ms);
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
