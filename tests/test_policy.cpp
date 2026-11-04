/**
 * @file test_policy.cpp
 * @brief Testes da decisão pura de ::roda::sched::should_defer (D-014): sem relógio e sem thread, só números.
 */
#include "check.hpp"
#include "scheduler/policy.hpp"

#include <vector>

namespace {

using roda::sched::WorkerEstimate;
using roda::sched::should_defer;

/** @brief Dispositivo elegível, com média e parado. @param avg Média em ms. @return O estado. */
WorkerEstimate idle(double avg) {
    WorkerEstimate w;
    w.eligible = true;
    w.known = true;
    w.avg_ms = avg;
    return w;
}

/** @brief Rápido (1 ms) e lento (50 ms), os dois parados, agora = 1000. Índice 0 = rápido, 1 = lento. */
const std::vector<WorkerEstimate> kFastSlow = {idle(1.0), idle(50.0)};
constexpr double kNow = 1000.0;

/** @brief O lento deixa a cauda para o rápido; o rápido nunca adia; com muita fila o lento ajuda. */
void test_tail() {
    // Uma tarefa: o rápido termina em 1 ms, o lento em 50: o lento adia.
    CHECK(should_defer(1, kFastSlow, 1, kNow));
    CHECK(!should_defer(0, kFastSlow, 1, kNow)); // o rápido nunca adia para o lento
    // 49 tarefas: sem o lento o rápido faz todas em 49 ms; com ele, a dele termina em 50: pior, adia.
    CHECK(should_defer(1, kFastSlow, 49, kNow));
    // 50 tarefas: sem o lento 50 ms; com ele max(50, 49) = 50: empata, e empate puxa (como D-008).
    CHECK(!should_defer(1, kFastSlow, 50, kNow));
    // 60 tarefas: o lento ajuda (59 < 60).
    CHECK(!should_defer(1, kFastSlow, 60, kNow));
}

/** @brief Sem dado, sem outro, sem elegível ou fila grande demais: puxar como sempre. */
void test_no_data() {
    auto unknown_self = kFastSlow;
    unknown_self[1].known = false;
    CHECK(!should_defer(1, unknown_self, 1, kNow)); // o lento não tem média
    auto unknown_other = kFastSlow;
    unknown_other[0].known = false;
    CHECK(!should_defer(1, unknown_other, 1, kNow)); // o rápido não tem média: não dá para afirmar
    auto not_eligible = kFastSlow;
    not_eligible[0].eligible = false;
    CHECK(!should_defer(1, not_eligible, 1, kNow)); // o rápido não pode rodar a tarefa
    CHECK(!should_defer(0, {idle(5.0)}, 1, kNow)); // sozinho
    CHECK(!should_defer(1, kFastSlow, roda::sched::kTailTasks + 1, kNow)); // fila grande: puxar
    // No limite da cauda ainda decide: lento de 100 ms, 64 tarefas, rápido de 1 ms (sem o lento 64; com ele 100).
    const std::vector<WorkerEstimate> very_slow = {idle(1.0), idle(100.0)};
    CHECK(should_defer(1, very_slow, roda::sched::kTailTasks, kNow));
    CHECK(!should_defer(1, very_slow, roda::sched::kTailTasks + 1, kNow));
    CHECK(!should_defer(1, kFastSlow, 0, kNow));   // sem tarefa pendente não há o que adiar
    CHECK(!should_defer(7, kFastSlow, 1, kNow));   // índice inválido
    // Elegível mas sem média (known=false, avg 0): nunca divide por zero nem adia.
    std::vector<WorkerEstimate> zero = {idle(0.0), idle(50.0)};
    zero[0].known = false;
    CHECK(!should_defer(1, zero, 1, kNow));
}

/** @brief O outro está ocupado, com fila própria ou estourou o tempo: a estimativa muda de acordo. */
void test_busy() {
    // O rápido está no meio de uma tarefa de 1 ms que começou há 0,5 ms: livre em 0,5 ms, termina em 1,5: o lento adia.
    auto busy = kFastSlow;
    busy[0].running = true;
    busy[0].running_since_ms = kNow - 0.5;
    CHECK(should_defer(1, busy, 1, kNow));
    // Estourou: roda há 10 ms (mais de 3x a média). Conta como "agora + média" (termina em 2 ms): ainda vale esperar.
    busy[0].running_since_ms = kNow - 10.0;
    CHECK(should_defer(1, busy, 1, kNow));
    // O rápido tem 60 tarefas na fila própria: não termina antes que o lento (60 + 1 > 50): o lento puxa.
    auto loaded = kFastSlow;
    loaded[0].queued_own = 60;
    CHECK(!should_defer(1, loaded, 1, kNow));
    // Com 10 na fila própria (10 + 1 = 11 < 50) o lento ainda adia.
    loaded[0].queued_own = 10;
    CHECK(should_defer(1, loaded, 1, kNow));
}

/** @brief Três dispositivos: adia só se algum dos outros dois, juntos, termina antes. */
void test_three() {
    const std::vector<WorkerEstimate> three = {idle(1.0), idle(1.0), idle(50.0)};
    CHECK(should_defer(2, three, 1, kNow));
    // 64 tarefas, dois rápidos: 32 cada = 32 ms; com o lento max(50, 63/2 -> 32) = 50 > 32: adia.
    CHECK(should_defer(2, three, 64, kNow));
}

} // namespace

int main() {
    test_tail();
    test_no_data();
    test_busy();
    test_three();
    return roda_test::finish("policy");
}
