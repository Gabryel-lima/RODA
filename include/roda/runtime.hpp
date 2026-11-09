/**
 * @file runtime.hpp
 * @brief Runtime local (Fase 3): distribui tarefas independentes entre os dispositivos do registro.
 * @details Uma thread por dispositivo. Uma tarefa é uma função que recebe o dispositivo escolhido
 * e devolve um ::roda::Status; ela aloca, copia e calcula com a API de ::roda::Device.
 *
 * **Atribuição (D-008):**
 * - ::roda::Placement::on("vulkan:0"): só aquele dispositivo (fila dele).
 * - ::roda::Placement::any(): fila compartilhada; cada dispositivo livre puxa a próxima tarefa que
 *   cabe nele (memória declarada ≤ orçamento livre, filtros da tarefa). O mais rápido pega mais.
 *
 * **Falhas:** veja D-008 em `docs/DECISOES.md` (dispositivo perdido sai do runtime; nova tentativa
 * em outro dispositivo para tarefa "qualquer um"; tarefa impossível falha na hora).
 *
 * **Ciclo de vida:** o registro tem de viver mais que o runtime. Destruir o runtime espera as
 * tarefas na fila terminarem (use ::roda::Runtime::cancel_pending antes para cancelá-las).
 */
#pragma once

#include "roda/registry.hpp"
#include "roda/status.hpp"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace roda {

/** @brief Onde uma tarefa pode rodar. */
struct Placement {
    std::string device_id; /**< Dispositivo exigido; vazio = qualquer um (fila compartilhada). */

    /** @brief Só neste dispositivo. @param id Id ("vulkan:0"). @return A colocação. */
    static Placement on(std::string id) { return Placement{std::move(id)}; }
    /** @brief Qualquer dispositivo saudável que caiba. @return A colocação. */
    static Placement any() { return Placement{}; }
};

/** @brief Opções de uma tarefa. */
struct TaskOptions {
    Placement placement;          /**< Onde pode rodar. */
    uint64_t memory_bytes = 0;    /**< Memória que a tarefa vai alocar, em bytes (estimativa do chamador; 0 = desconhecida). Só entra num dispositivo cujo orçamento livre comporte isso. */
    unsigned max_attempts = 1;    /**< Tentativas ao todo (1 a 16) para tarefa "qualquer um" que falha com out_of_memory, device_lost ou timeout; cada nova tentativa exclui os dispositivos já tentados. Ignorado com dispositivo explícito. */
    bool allow_software = true;   /**< false exclui `cpu:0` e drivers por software (lavapipe) da fila compartilhada. */
    bool needs_reduce_sum = false; /**< true: só dispositivos com ::roda::DeviceInfo::has_reduce_sum recebem a tarefa. */
    bool needs_gemm = false;       /**< true: só dispositivos com ::roda::DeviceInfo::has_gemm recebem a tarefa. */
    std::vector<std::string> exclude; /**< Ids de dispositivos que nunca recebem esta tarefa da fila compartilhada (ex.: os que não implementam a operação); vazio = nenhum. Ignorado com dispositivo explícito. */
    std::string name;             /**< Nome para log e métricas; vazio = "task-<n>". */
};

/** @brief Resultado de uma tarefa. */
struct TaskResult {
    Status status;                   /**< Resultado da última tentativa, ou o motivo de não ter rodado. */
    std::string device_id;           /**< Onde rodou a última tentativa; vazio se nunca rodou. */
    std::vector<std::string> tried;  /**< Dispositivos tentados, em ordem. */
    double queue_ms = 0.0;           /**< Da submissão ao início da última tentativa, em milissegundos. */
    double run_ms = 0.0;             /**< Duração da última tentativa, em milissegundos. */
};

/** @brief Função de uma tarefa: recebe o dispositivo escolhido e devolve o resultado. */
using TaskFn = std::function<Status(Device &)>;

/** @brief Contadores de um dispositivo no runtime. */
struct DeviceMetrics {
    std::string id;                /**< Id do dispositivo. */
    bool healthy = true;           /**< false depois de device_lost/timeout. */
    std::string failure;           /**< O erro que o tirou do runtime; vazio se saudável. */
    uint64_t tasks_ok = 0;         /**< Tarefas que terminaram com sucesso aqui. */
    uint64_t tasks_failed = 0;     /**< Tentativas que falharam aqui (inclui as que foram tentadas de novo em outro). */
    uint64_t tasks_cancelled = 0;  /**< Tarefas da fila deste dispositivo canceladas. */
    double busy_ms = 0.0;          /**< Soma do tempo rodando tarefas, em milissegundos. */
    std::size_t queued = 0;        /**< Tarefas na fila própria agora. */
    uint64_t memory_peak = 0;      /**< Pico de memória do dispositivo (::roda::Device::memory_peak), em bytes. */
};

/** @brief Maior ::roda::TaskOptions::max_attempts aceito. */
inline constexpr unsigned kMaxTaskAttempts = 16;

/**
 * @brief Como os dispositivos escolhem a próxima tarefa da fila compartilhada (D-014).
 * @details Só vale para tarefas "qualquer um" (::roda::Placement::any); dispositivo explícito não muda.
 */
enum class SchedPolicy {
    pull,       /**< D-008: o dispositivo livre puxa a próxima que cabe. Padrão. O lento pode pegar a última tarefa e atrasar o fim (a cauda). */
    cost_aware, /**< Como `pull`, mas na cauda (poucas tarefas na fila) o dispositivo lento deixa a tarefa para um mais rápido que terminaria antes. Usa a média das tarefas que cada dispositivo já terminou; sem média, puxa. Assume tarefas de tamanho parecido. */
};

/** @brief Opções do runtime. */
struct RuntimeOptions {
    SchedPolicy policy = SchedPolicy::pull; /**< Política da fila compartilhada. */
};

/** @brief O runtime. Thread-safe: qualquer thread pode submeter. */
class Runtime {
public:
    /**
     * @brief Inicia uma thread por dispositivo do registro.
     * @param reg Registro já com probe; tem de viver mais que o runtime.
     * @param opt Opções; o padrão é a política `pull` de D-008.
     */
    explicit Runtime(const Registry &reg, RuntimeOptions opt = {});
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;
    /** @brief Espera a fila esvaziar e encerra as threads. */
    ~Runtime();

    /**
     * @brief Submete uma tarefa.
     * @param fn A tarefa; vazia dá ::roda::Errc::invalid_argument.
     * @param opt Opções; `max_attempts` fora de 1 a 16 dá invalid_argument.
     * @return Futuro do resultado. Já vem pronto (sem rodar) quando o dispositivo explícito não
     *         existe (invalid_argument) ou está fora do runtime (device_lost), ou quando nenhum
     *         dispositivo saudável comporta a tarefa (not_supported).
     */
    std::future<TaskResult> submit(TaskFn fn, TaskOptions opt = {});

    /** @brief Bloqueia até não haver tarefa na fila nem rodando. */
    void wait_idle();

    /** @brief Cancela tudo que ainda não começou (resultado ::roda::Errc::cancelled). @return Quantas foram canceladas. */
    std::size_t cancel_pending();

    /** @brief Contadores por dispositivo, na ordem do registro. @return Uma entrada por dispositivo. */
    std::vector<DeviceMetrics> metrics() const;

private:
    struct Task;
    struct Worker;

    /** @brief Laço da thread de um dispositivo. @param w O trabalhador. */
    void worker_loop(Worker &w);
    /** @brief A próxima tarefa que `w` pode rodar (fila própria primeiro); trava já tomada. @param w Trabalhador. @return A tarefa ou NULL. */
    std::unique_ptr<Task> take_locked(Worker &w);
    /** @brief Diz se `w` pode, em algum momento, rodar `t` (saudável, filtros, orçamento total). @param w Trabalhador. @param t Tarefa. @return true se pode. */
    bool could_run_locked(const Worker &w, const Task &t) const;
    /** @brief Termina a tarefa com o resultado e acorda quem espera. @param t Tarefa. @param r Resultado. */
    void finish(std::unique_ptr<Task> t, TaskResult r);
    /** @brief Política `cost_aware`: `w` deve deixar a tarefa `t` para outro? Trava tomada. @param w Trabalhador. @param t A tarefa que ele puxaria. @return true se deve adiar. */
    bool defer_locked(const Worker &w, const Task &t) const;
    /** @brief Falha as tarefas da fila compartilhada que nenhum dispositivo pode mais rodar; trava tomada. */
    void fail_impossible_locked(std::vector<std::pair<std::unique_ptr<Task>, TaskResult>> &out);

    RuntimeOptions opt_;                            /**< Opções fixadas na criação. */
    std::vector<std::unique_ptr<Worker>> workers_;  /**< Um por dispositivo, na ordem do registro. */
    std::deque<std::unique_ptr<Task>> shared_;      /**< Fila compartilhada (Placement::any). */
    mutable std::mutex mutex_;                      /**< Protege filas, contadores e saúde. */
    std::condition_variable work_cv_;               /**< Acorda trabalhadores: tarefa nova ou encerramento. */
    std::condition_variable idle_cv_;               /**< Acorda wait_idle. */
    std::size_t outstanding_ = 0;                   /**< Tarefas submetidas e ainda não terminadas. */
    uint64_t next_id_ = 0;                          /**< Contador para nomes "task-<n>". */
    bool stopping_ = false;                         /**< Encerramento pedido: trabalhadores saem quando as filas esvaziam. */
};

} // namespace roda
