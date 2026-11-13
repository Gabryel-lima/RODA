/**
 * @file policy.cpp
 * @brief Implementação de ::roda::sched::should_defer (D-014).
 */
#include "scheduler/policy.hpp"

#include <algorithm>

namespace roda::sched {
namespace {

/** @brief Instante em que um dispositivo fica livre para a tarefa da fila compartilhada. @param w Estado. @param now_ms Agora. @return ms. */
double free_at(const WorkerEstimate &w, double now_ms) {
    double t = now_ms;
    if (w.running) {
        const double elapsed = now_ms - w.running_since_ms;
        t = elapsed > kOverrunFactor * w.avg_ms ? now_ms + w.avg_ms : std::max(now_ms, w.running_since_ms + w.avg_ms);
    }
    return t + static_cast<double>(w.queued_own) * w.avg_ms;
}

/**
 * @brief Quando os dispositivos `others` terminam `tasks` tarefas, distribuídas a quem termina mais cedo.
 * @param others Dispositivos elegíveis e com média. @param tasks Quantas tarefas. @param now_ms Agora.
 * @return O instante do término da última (`now_ms` se não há tarefa).
 */
double makespan(const std::vector<WorkerEstimate> &others, std::size_t tasks, double now_ms) {
    std::vector<double> free;
    free.reserve(others.size());
    for (const auto &o : others)
        free.push_back(free_at(o, now_ms));
    double done = now_ms;
    for (std::size_t k = 0; k < tasks; ++k) {
        std::size_t best = 0;
        for (std::size_t i = 1; i < others.size(); ++i)
            if (free[i] + others[i].avg_ms < free[best] + others[best].avg_ms)
                best = i;
        free[best] += others[best].avg_ms;
        done = std::max(done, free[best]);
    }
    return done;
}

} // namespace

bool should_defer(std::size_t self, const std::vector<WorkerEstimate> &all, std::size_t pending, double now_ms) {
    if (self >= all.size() || !all[self].known || all[self].avg_ms <= 0.0 || pending == 0 || pending > kTailTasks)
        return false;
    std::vector<WorkerEstimate> others;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (i == self || !all[i].eligible)
            continue;
        if (!all[i].known || all[i].avg_ms <= 0.0)
            return false; // sem dado de um concorrente, não dá para afirmar que adiar compensa
        others.push_back(all[i]);
    }
    if (others.empty())
        return false;
    const double without_self = makespan(others, pending, now_ms);
    const double with_self = std::max(now_ms + all[self].avg_ms, makespan(others, pending - 1, now_ms));
    return with_self > without_self;
}

bool should_hedge(const WorkerEstimate &self, const WorkerEstimate &slow, double now_ms) {
    if (!slow.running || !self.known || !slow.known || self.avg_ms <= 0.0 || slow.avg_ms <= 0.0)
        return false;
    if (!(self.avg_ms < slow.avg_ms))
        return false; // só vale duplicar para quem é mais rápido
    const double slow_expected_end = slow.running_since_ms + slow.avg_ms;
    return now_ms >= slow_expected_end || now_ms + self.avg_ms < slow_expected_end;
}

} // namespace roda::sched
