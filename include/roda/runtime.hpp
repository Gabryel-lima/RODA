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
 * **Dispositivo suspenso (D-022):** se o dispositivo é ::roda::Device::recoverable (um remoto com reconexão), uma queda não o tira de vez: ele fica
 * **suspenso** enquanto a própria thread dele chama ::roda::Device::try_recover (que pode esperar a janela de reconexão). A tarefa que viu a queda
 * **falha** como sempre (e pode ser refeita em outro); as outras esperam, não falham: as da fila dele e as da fila compartilhada que só ele
 * poderia rodar. Voltou: volta a receber tarefa, mas o que vivia só nele (buffers, pesos residentes) se perdeu. Não voltou: sai do runtime como em D-008.
 *
 * **Duplicação da última tarefa (A3, opt-in):** com ::roda::RuntimeOptions::hedge e uma tarefa submetida por
 * ::roda::Runtime::submit_hedged, um dispositivo ocioso (fila vazia) pode rodar uma **cópia** da tarefa que outro
 * dispositivo ainda executa, se pela média de cada um a cópia terminar antes (::roda::sched::should_hedge). Vale o
 * **primeiro sucesso**; o futuro fica pronto na hora e a tentativa perdedora termina depois, em segundo plano.
 * Isso só é seguro com o contrato de ::roda::HedgedTaskFn (cada tentativa escreve só em estado próprio).
 *
 * **Ciclo de vida:** o registro tem de viver mais que o runtime. Destruir o runtime espera as
 * tarefas na fila terminarem (use ::roda::Runtime::cancel_pending antes para cancelá-las).
 */
#pragma once

#include "roda/registry.hpp"
#include "roda/status.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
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
    unsigned winner_attempt = 0;     /**< Tarefa de ::roda::Runtime::submit_hedged: índice da tentativa cujo resultado vale (0 = original, 1 = duplicata). Sempre 0 nas demais. */
    bool hedged = false;             /**< true se uma duplicata chegou a ser iniciada para esta tarefa (ganhando ou perdendo). */
};

/** @brief Função de uma tarefa: recebe o dispositivo escolhido e devolve o resultado. */
using TaskFn = std::function<Status(Device &)>;

/**
 * @brief Função de uma tarefa duplicável (A3): recebe o dispositivo e o **índice da tentativa** (0 = original, 1 = duplicata).
 * @details **Contrato** (quem o quebra tem corrida de dados): (1) as duas tentativas podem rodar **ao mesmo tempo**, em
 * dispositivos diferentes, chamando o mesmo objeto de função: ele tem de ser seguro para isso; (2) cada tentativa escreve
 * **só** em estado próprio, indexado pelo índice (por exemplo `out[attempt]`), nunca no mesmo lugar; (3) o chamador lê o
 * resultado da tentativa ::roda::TaskResult::winner_attempt; (4) o estado fica vivo até a perdedora terminar, que pode ser
 * **depois** de o futuro ficar pronto: capture-o por `std::shared_ptr` dentro da função (o runtime mantém uma cópia da função
 * até a última tentativa voltar). Uma tentativa que não é a vencedora tem o resultado descartado, mesmo se também der certo.
 */
using HedgedTaskFn = std::function<Status(Device &, unsigned attempt)>;

/** @brief Contadores de um dispositivo no runtime. */
struct DeviceMetrics {
    std::string id;                /**< Id do dispositivo. */
    bool healthy = true;           /**< false depois de device_lost/timeout (e enquanto suspenso). */
    bool suspended = false;        /**< true enquanto um dispositivo recuperável (::roda::Device::recoverable) caído é esperado: não recebe tarefa, mas tarefas explícitas nele e da fila compartilhada que só ele poderia rodar **esperam** em vez de falhar (D-022). */
    uint64_t recoveries = 0;       /**< Quantas vezes voltou depois de suspenso. */
    std::string failure;           /**< O erro que o tirou do runtime (ou que o suspendeu); vazio se saudável. */
    uint64_t tasks_ok = 0;         /**< Tarefas que terminaram com sucesso aqui. */
    uint64_t tasks_failed = 0;     /**< Tentativas que falharam aqui (inclui as que foram tentadas de novo em outro). */
    uint64_t tasks_cancelled = 0;  /**< Tarefas da fila deste dispositivo canceladas. */
    uint64_t hedges_started = 0;   /**< Duplicatas (A3) iniciadas neste dispositivo. */
    uint64_t hedges_lost = 0;      /**< Tentativas deste dispositivo cujo resultado foi descartado porque a outra tentativa já tinha vencido (a duplicata ou a original). */
    double busy_ms = 0.0;          /**< Soma do tempo rodando tarefas, em milissegundos (inclui tentativas perdedoras). */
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

/** @brief Intervalo de reavaliação da duplicação (A3) enquanto há tarefa duplicável rodando, em milissegundos (faixa 1 a 1000): o tempo anda sem que ninguém acorde um dispositivo ocioso. */
inline constexpr unsigned kHedgePollMs = 2;

/** @brief Fração da medida nova na média móvel de ::roda::Runtime::note_throughput (faixa 0 a 1; valor 0,5: a medida nova e a história pesam igual). */
inline constexpr double kThroughputSmoothing = 0.5;

/** @brief Idade, em milissegundos, a partir da qual uma medida de vazão deixa de valer em ::roda::Runtime::ms_per_gmac (valor 300000 = 5 min): um dispositivo deixado de fora precisa poder voltar e ser medido de novo. */
inline constexpr std::chrono::milliseconds kThroughputMaxAge{300000};

/** @brief Opções do runtime. */
struct RuntimeOptions {
    SchedPolicy policy = SchedPolicy::pull; /**< Política da fila compartilhada. */
    bool hedge = false; /**< true: dispositivo ocioso pode duplicar uma tarefa de ::roda::Runtime::submit_hedged que outro ainda roda (A3). false (padrão): nunca duplica, e `submit_hedged` roda cada tarefa uma vez. */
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
    /** @brief Política da fila compartilhada com que este runtime foi criado (::roda::RuntimeOptions::policy). @return `pull` ou `cost_aware`; não muda depois da criação. */
    SchedPolicy policy() const noexcept { return opt_.policy; }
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

    /**
     * @brief Submete uma tarefa que pode ser **duplicada** em outro dispositivo (A3); veja o contrato em ::roda::HedgedTaskFn.
     * @param fn A tarefa; vazia dá ::roda::Errc::invalid_argument.
     * @param opt Opções. Só com ::roda::Placement::any (dispositivo explícito dá invalid_argument: não há outro para a cópia);
     *        `max_attempts` vale como em ::roda::Runtime::submit para as falhas.
     * @return Futuro do resultado; ::roda::TaskResult::winner_attempt diz de qual tentativa ler. Fica pronto no primeiro sucesso,
     *         ou quando a última tentativa falha (aí vale o erro dela).
     */
    std::future<TaskResult> submit_hedged(HedgedTaskFn fn, TaskOptions opt = {});

    /** @brief Bloqueia até não haver tarefa na fila nem rodando (inclui a tentativa perdedora de uma duplicação). */
    void wait_idle();

    /** @brief Cancela tudo que ainda não começou (resultado ::roda::Errc::cancelled). @return Quantas foram canceladas. */
    std::size_t cancel_pending();

    /** @brief Contadores por dispositivo, na ordem do registro. @return Uma entrada por dispositivo. */
    std::vector<DeviceMetrics> metrics() const;

    /**
     * @brief Registra quanto um dispositivo levou numa conta, para as chamadas seguintes saberem a velocidade dele (D-057).
     * @details Guarda uma média móvel (::roda::kThroughputSmoothing) de milissegundos por 10^9 multiplicações-somas, com o instante da medida. O tempo é o
     * da tarefa inteira (subir, calcular e baixar), então a rede e o custo fixo entram: é a velocidade que o chamador sente. Medida ruim (`macs` ou `ms`
     * não positivos, ou NaN) é ignorada. Thread-safe.
     * @param device_id Id do dispositivo ("vulkan:0", "remote:1"); vazio é ignorado. @param macs Multiplicações-somas feitas (> 0). @param ms Milissegundos que levou (> 0).
     */
    void note_throughput(const std::string &device_id, double macs, double ms);

    /**
     * @brief Velocidade conhecida de um dispositivo: milissegundos por 10^9 multiplicações-somas, menor é mais rápido.
     * @param device_id Id do dispositivo. @param max_age Medida mais velha que isto (>= `max_age`) não vale; 0 = nenhuma vale.
     * @return A média, ou vazio se nunca houve medida válida (ou ela venceu).
     */
    std::optional<double> ms_per_gmac(const std::string &device_id, std::chrono::milliseconds max_age = kThroughputMaxAge) const;

private:
    struct Task;
    struct Worker;
    /** @brief A tarefa escolhida e qual tentativa dela é. */
    struct Pick;

    /** @brief Corpo comum de `submit` e `submit_hedged`. @param fn A função. @param opt Opções. @param hedgeable true = ::roda::Runtime::submit_hedged. @return O futuro. */
    std::future<TaskResult> submit_impl(HedgedTaskFn fn, TaskOptions opt, bool hedgeable);

    /** @brief Laço da thread de um dispositivo. @param w O trabalhador. */
    void worker_loop(Worker &w);
    /** @brief A próxima tarefa que `w` pode rodar (fila própria, compartilhada e, por último, a duplicação); trava já tomada. @param w Trabalhador. @return A escolha; `task` NULL se nada. */
    Pick take_locked(Worker &w);
    /** @brief Com ::roda::RuntimeOptions::hedge: `w`, ocioso, escolhe uma tarefa duplicável que outro roda e que vale duplicar; trava tomada. @param w Trabalhador. @return A escolha (tentativa 1) ou `task` NULL. */
    Pick hedge_locked(Worker &w);
    /** @brief Diz se `w` pode, em algum momento, rodar `t` (saudável, filtros, orçamento total). @param w Trabalhador. @param t Tarefa. @return true se pode. */
    bool could_run_locked(const Worker &w, const Task &t) const;
    /** @brief Termina a tarefa com o resultado e acorda quem espera. @param t Tarefa. @param r Resultado (`tried` vazio = copiar o da tarefa). */
    void finish(std::shared_ptr<Task> t, TaskResult r);
    /** @brief Política `cost_aware`: `w` deve deixar a tarefa `t` para outro? Trava tomada. @param w Trabalhador. @param t A tarefa que ele puxaria. @return true se deve adiar. */
    bool defer_locked(const Worker &w, const Task &t) const;
    /** @brief Falha as tarefas da fila compartilhada que nenhum dispositivo pode mais rodar; trava tomada. */
    void fail_impossible_locked(std::vector<std::pair<std::shared_ptr<Task>, TaskResult>> &out);

    RuntimeOptions opt_;                            /**< Opções fixadas na criação. */
    std::vector<std::unique_ptr<Worker>> workers_;  /**< Um por dispositivo, na ordem do registro. */
    std::deque<std::shared_ptr<Task>> shared_;      /**< Fila compartilhada (Placement::any). */
    mutable std::mutex mutex_;                      /**< Protege filas, contadores e saúde. */
    std::condition_variable work_cv_;               /**< Acorda trabalhadores: tarefa nova ou encerramento. */
    std::condition_variable idle_cv_;               /**< Acorda wait_idle. */
    std::size_t outstanding_ = 0;                   /**< Tarefas submetidas e ainda não terminadas. */
    std::size_t running_attempts_ = 0;              /**< Tentativas rodando agora, contando as perdedoras de uma duplicação (wait_idle espera por elas). */
    std::size_t hedgeable_running_ = 0;             /**< Tarefas duplicáveis em tentativa original agora; > 0 liga o relógio de reavaliação dos ociosos. */
    uint64_t next_id_ = 0;                          /**< Contador para nomes "task-<n>". */
    /** @brief Média de ms por 10^9 multiplicações-somas de um dispositivo e quando foi medida. */
    struct Throughput {
        double ms_per_gmac = 0.0;                                  /**< Média móvel (> 0). */
        std::chrono::steady_clock::time_point at;                  /**< Instante da última medida. */
    };
    mutable std::mutex throughput_mutex_;                          /**< Protege `throughput_`. */
    std::map<std::string, Throughput> throughput_;                 /**< Vazão medida por id de dispositivo (D-057). */
    bool stopping_ = false;                         /**< Encerramento pedido: trabalhadores saem quando as filas esvaziam. */
};

} // namespace roda
