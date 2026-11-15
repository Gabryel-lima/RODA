/**
 * @file split.cpp
 * @brief `roda split`: UMA tarefa de saxpy dividida em pedaços contíguos entre os dispositivos, comparada com a
 * tarefa inteira em cada dispositivo sozinho (A1 e A4 de D-011).
 * @details Diferente do `spread` (muitas tarefas independentes), aqui o trabalho de uma só tarefa é repartido:
 * cada pedaço é enviado, calculado e trazido pelo seu dispositivo, em paralelo, e o resultado é montado no host.
 * O tempo do caso dividido é da primeira submissão à última conclusão; a conferência do resultado inteiro roda
 * depois da janela medida. A divisão pode ser igual ou proporcional à velocidade medida de cada dispositivo sozinho.
 */
#include "cli.hpp"

#include "roda/runtime.hpp"
#include "roda/version.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <span>

namespace roda::cli {

namespace {

/** @brief Rodadas de aquecimento descartadas em cada caso (alocação e cache frios inflariam o primeiro caso). */
constexpr unsigned kWarmupRuns = 1;

/** @brief Agora, em ms monotônicos. @return ms. */
double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** @brief Entradas e saída compartilhadas; cada tarefa escreve só o seu intervalo de `got` (sem corrida). */
struct SplitData {
    std::vector<float> x;   /**< x do saxpy. */
    std::vector<float> y;   /**< y antes do saxpy. */
    std::vector<float> got; /**< Resultado montado. */
    long corrupt_piece = -1; /**< Só para teste (`RODA_SPLIT_CORRUPT_PIECE`): índice do pedaço cujo primeiro elemento é estragado; -1 = nenhum. */
};

/**
 * @brief Tarefa de um pedaço: envia x e y de [lo, hi), roda o saxpy e traz o resultado para `got[lo, hi)`.
 * @param d Dados compartilhados. @param lo Início. @param hi Fim (exclusivo). @param piece Índice do pedaço (só para o gancho de teste).
 * @return A função da tarefa.
 */
TaskFn chunk_task(std::shared_ptr<SplitData> d, std::size_t lo, std::size_t hi, long piece) {
    return [d, lo, hi, piece](Device &dev) -> Status {
        const std::size_t n = hi - lo;
        auto bx = dev.create_buffer(n * sizeof(float));
        if (!bx.is_ok())
            return bx.status();
        auto by = dev.create_buffer(n * sizeof(float));
        if (!by.is_ok())
            return by.status();
        if (Status s = dev.write(*bx.value(), 0, std::as_bytes(std::span(d->x).subspan(lo, n))); !s.is_ok())
            return s;
        if (Status s = dev.write(*by.value(), 0, std::as_bytes(std::span(d->y).subspan(lo, n))); !s.is_ok())
            return s;
        if (Status s = dev.saxpy(kSaxpyA, *bx.value(), *by.value(), n); !s.is_ok())
            return s;
        if (Status s = dev.read(*by.value(), 0, std::as_writable_bytes(std::span(d->got).subspan(lo, n))); !s.is_ok())
            return s;
        if (d->corrupt_piece >= 0 && d->corrupt_piece == piece)
            d->got[lo] += 1.0f; // gancho de teste: a conferência do resultado montado tem de pegar isto
        return Status::ok();
    };
}

/** @brief Resultado de um caso. */
struct SplitCase {
    std::string label;                 /**< "vulkan:0" ou "split". */
    std::vector<double> wall;          /**< Tempo de cada rodada, em ms (só as que deram certo). */
    std::size_t failed = 0;            /**< Rodadas que falharam (operação ou resultado errado). */
    std::string first_error;           /**< Primeiro erro. */
    std::vector<SplitRange> ranges;    /**< Pedaços do caso dividido (vazio nos casos sozinhos). */
};

/**
 * @brief Roda um caso `repeat` vezes: runtime novo a cada vez, pedaços submetidos, tempo medido e resultado conferido depois.
 * @param reg Registro. @param opt Opções. @param data Dados. @param ranges Pedaços (índice = dispositivo em `devs`, módulo).
 * @param devs Dispositivos. @param label Nome do caso.
 * @return O resultado do caso.
 */
SplitCase run_case(const Registry &reg, const SplitOptions &opt, const std::shared_ptr<SplitData> &data,
                   const std::vector<SplitRange> &ranges, const std::vector<Device *> &devs, const std::string &label) {
    SplitCase c;
    c.label = label;
    c.ranges = ranges;
    for (unsigned r = 0; r < opt.repeat + kWarmupRuns; ++r) {
        std::fill(data->got.begin(), data->got.end(), 0.0f);
        Runtime rt(reg);
        std::vector<std::future<TaskResult>> futs;
        TaskOptions to;
        to.allow_software = !opt.gpu_only;
        const double t0 = now_ms();
        long piece = 0;
        for (const SplitRange &rg : ranges) {
            to.placement = Placement::on(devs[rg.device % devs.size()]->info().id);
            to.memory_bytes = 2 * (rg.hi - rg.lo) * sizeof(float);
            futs.push_back(rt.submit(chunk_task(data, rg.lo, rg.hi, piece++), to));
        }
        Status first;
        for (auto &f : futs) {
            TaskResult tr = f.get();
            if (!tr.status.is_ok() && first.is_ok())
                first = tr.status;
        }
        const double wall = now_ms() - t0;
        if (first.is_ok()) {
            double err = 0.0;
            if (std::size_t bad = saxpy_mismatches(data->x, data->y, data->got, kSaxpyA, err))
                first = Status(Errc::internal, std::format("{} wrong elements after assembling the pieces", bad));
        }
        if (first.is_ok()) {
            if (r >= kWarmupRuns) // a rodada de aquecimento é conferida, mas não entra no tempo
                c.wall.push_back(wall);
        } else {
            ++c.failed;
            if (c.first_error.empty())
                c.first_error = first.to_string();
        }
    }
    return c;
}

} // namespace

int cmd_split(const Registry &reg, const SplitOptions &opt) {
    std::vector<Device *> devs;
    for (Device *d : reg.devices())
        if (!opt.gpu_only || !d->info().is_software)
            devs.push_back(d);
    if (devs.empty()) {
        std::fprintf(stderr, "roda: no device to use%s (see 'roda info')\n", opt.gpu_only ? " with --gpu-only" : "");
        return 1;
    }
    auto data = std::make_shared<SplitData>();
    data->x.resize(opt.elements);
    data->y.resize(opt.elements);
    data->got.resize(opt.elements);
    saxpy_inputs(data->x, data->y);
    if (const char *c = std::getenv("RODA_SPLIT_CORRUPT_PIECE"); c && *c)
        data->corrupt_piece = std::strtol(c, nullptr, 10);

    // Cada dispositivo sozinho: a tarefa inteira nele.
    std::vector<SplitCase> alone;
    for (std::size_t i = 0; i < devs.size(); ++i) {
        std::vector<SplitRange> whole = {{i, 0, opt.elements}};
        alone.push_back(run_case(reg, opt, data, whole, devs, devs[i]->info().id));
        alone.back().ranges.clear();
    }
    // Pesos do caso dividido: iguais, ou proporcionais à velocidade (1 / mediana) de cada um sozinho.
    std::vector<double> weights(devs.size(), 1.0);
    if (opt.by_speed) {
        std::vector<double> medians;
        std::vector<bool> ok;
        for (const auto &c : alone) {
            const Summary s = summarize(c.wall);
            medians.push_back(s.median);
            ok.push_back(c.failed == 0 && s.n > 0);
        }
        weights = speed_weights(medians, ok);
    }
    // Quem rodou bem sozinho mas ficou sem pedaço por ser lento demais (kMaxShareSlowdown): sai no relatório, para não sumir calado.
    std::vector<std::string> left_out;
    if (opt.by_speed)
        for (std::size_t i = 0; i < devs.size(); ++i)
            if (weights[i] == 0.0 && alone[i].failed == 0)
                left_out.push_back(devs[i]->info().id);
    // `parts` pedaços: o padrão é um por dispositivo; mais pedaços que dispositivos vão em rodízio.
    const std::size_t parts = opt.parts ? opt.parts : devs.size();
    const std::vector<double> pw = part_weights(weights, parts);
    const std::vector<SplitRange> ranges = split_ranges(opt.elements, pw);
    SplitCase split = run_case(reg, opt, data, ranges, devs, "split");

    std::vector<Summary> sums;
    for (const auto &c : alone)
        sums.push_back(summarize(c.wall));
    const Summary split_s = summarize(split.wall);
    double best_ms = 0.0;
    std::string best;
    for (std::size_t i = 0; i < alone.size(); ++i)
        if (alone[i].failed == 0 && sums[i].n && (best.empty() || sums[i].median < best_ms)) {
            best_ms = sums[i].median;
            best = alone[i].label;
        }
    const double speedup = split.failed == 0 && split_s.n && split_s.median > 0.0 && !best.empty() ? best_ms / split_s.median : 0.0;
    std::size_t failed = split.failed;
    for (const auto &c : alone)
        failed += c.failed;

    if (opt.json) {
        JsonWriter j;
        j.begin_object()
            .field("version", kVersion)
            .field("elements", opt.elements)
            .field("repeat", opt.repeat)
            .field("weights", opt.by_speed ? "speed" : "equal")
            .field("parts", parts)
            .key("alone")
            .begin_array();
        for (std::size_t i = 0; i < alone.size(); ++i) {
            j.begin_object().field("label", alone[i].label).key("wall_ms");
            json_summary(j, sums[i]);
            j.field("failed", alone[i].failed).field("first_error", alone[i].first_error).end_object();
        }
        j.end_array().key("split").begin_object().key("wall_ms");
        json_summary(j, split_s);
        j.field("failed", split.failed).field("first_error", split.first_error).key("ranges").begin_array();
        for (const auto &rg : split.ranges)
            j.begin_object().field("device", devs[rg.device % devs.size()]->info().id).field("lo", rg.lo).field("hi", rg.hi).end_object();
        j.end_array().end_object().key("left_out").begin_array();
        for (const auto &id : left_out)
            j.value(id);
        j.end_array().field("best_single", best).field("speedup_vs_best_single", speedup).end_object();
        std::printf("%s\n", j.str().c_str());
        return failed ? 1 : 0;
    }
    std::printf("%s\n", version_line().c_str());
    std::printf("split: ONE saxpy of n=%zu, whole on each device alone vs cut into %zu contiguous piece(s) (%s weights)\n",
                opt.elements, split.ranges.size(), opt.by_speed ? "speed" : "equal");
    std::printf("%u runs per case after %u discarded warm-up (median +- sd); the check runs after the timed window\n", opt.repeat, kWarmupRuns);
    for (const Device *d : devs)
        std::printf("  %-10s %s\n             (%s)\n", d->info().id.c_str(), d->info().name.c_str(), device_detail(d->info()).c_str());
    std::printf("\n");
    for (std::size_t i = 0; i < alone.size(); ++i) {
        std::printf("  %-10s %10.1f +- %7.1f ms", alone[i].label.c_str(), sums[i].median, sums[i].stddev);
        if (alone[i].failed)
            std::printf("  FAILED %zu: %s", alone[i].failed, alone[i].first_error.c_str());
        std::printf("\n");
    }
    std::printf("  %-10s %10.1f +- %7.1f ms", "split", split_s.median, split_s.stddev);
    if (split.failed)
        std::printf("  FAILED %zu: %s", split.failed, split.first_error.c_str());
    std::printf("\n\n  pieces:");
    for (const auto &rg : split.ranges)
        std::printf("  %s=[%zu,%zu)", devs[rg.device % devs.size()]->info().id.c_str(), rg.lo, rg.hi);
    std::printf("\n");
    if (!left_out.empty()) {
        std::printf("  left out (more than %.0fx slower than the fastest alone; a piece would only delay the rest):", kMaxShareSlowdown);
        for (const auto &id : left_out)
            std::printf(" %s", id.c_str());
        std::printf("\n");
    }
    if (speedup > 0.0)
        std::printf("  'split' vs best single (%s): %.2fx%s\n", best.c_str(), speedup,
                    speedup < 1.0 ? "  (slower: splitting did not pay off here)" : "");
    if (devs.size() < 2 && opt.parts == 0)
        std::printf("  note: one device only, so there is nothing to split across; use --parts to test the assembly\n");
    return failed ? 1 : 0;
}

} // namespace roda::cli
