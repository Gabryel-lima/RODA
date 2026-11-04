/**
 * @file policy.hpp
 * @brief Decisão pura da política de escalonamento com custo (D-014): "este dispositivo deve deixar a
 * tarefa para outro?". Sem relógio, sem thread e sem mutex: recebe o estado e devolve sim ou não, para
 * poder ser testada exaustivamente (tests/test_policy.cpp).
 */
#pragma once

#include <cstddef>
#include <vector>

namespace roda::sched {

/** @brief Fator de "estourou": uma tarefa em curso há mais que isso vezes a média do dispositivo não conta com ele terminar logo. */
inline constexpr double kOverrunFactor = 3.0;

/** @brief Só se decide adiar com no máximo tantas tarefas na fila compartilhada (a cauda); acima disso o puxar normal basta e a conta fica barata. Faixa: 1 a 1024. */
inline constexpr std::size_t kTailTasks = 64;

/** @brief O que a política sabe de um dispositivo. */
struct WorkerEstimate {
    bool eligible = false;         /**< Saudável, pode rodar esta tarefa (filtros e orçamento) e tem como começá-la (cabe agora ou está ocupado). */
    bool known = false;            /**< Já terminou alguma tarefa (há média). */
    double avg_ms = 0.0;           /**< Duração média das tarefas que terminaram com sucesso, em ms (> 0 se `known`). */
    bool running = false;          /**< Está rodando uma tarefa agora. */
    double running_since_ms = 0.0; /**< Quando começou a tarefa atual, no mesmo relógio de `now_ms`. */
    std::size_t queued_own = 0;    /**< Tarefas na fila própria (com dispositivo explícito), na frente da compartilhada. */
};

/**
 * @brief Diz se `self` deve deixar a próxima tarefa compartilhada para os outros dispositivos.
 * @param self Índice, em `all`, do dispositivo que quer puxar.
 * @param all Estado de todos os dispositivos.
 * @param pending Tarefas na fila compartilhada agora, contando a que `self` puxaria (>= 1).
 * @param now_ms Agora, em ms (mesmo relógio de `running_since_ms`).
 * @return true se puxar atrasaria o fim do conjunto: o término estimado dos `pending` tarefas **com** `self`
 *         (ele leva uma e os outros dividem o resto) é maior que **sem** ele. false (puxar) quando `self` não
 *         tem média, quando há mais de ::roda::sched::kTailTasks pendentes, quando nenhum outro é elegível ou
 *         algum outro elegível não tem média: sem dado, vale o puxar de D-008.
 * @details Estimativa: cada outro dispositivo elegível fica livre quando termina a tarefa em curso (início +
 *          média, e se já passou de ::roda::sched::kOverrunFactor vezes a média, agora + média) mais a fila
 *          própria; as tarefas são distribuídas uma a uma a quem termina mais cedo. É uma heurística: assume
 *          tarefas de tamanho parecido.
 */
bool should_defer(std::size_t self, const std::vector<WorkerEstimate> &all, std::size_t pending, double now_ms);

} // namespace roda::sched
