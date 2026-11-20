/**
 * @file cli.hpp
 * @brief Peças comuns dos comandos do programa `roda` (um `.cpp` por comando).
 * @details Códigos de saída de todos os comandos: 0 sucesso; 1 algum dispositivo falhou ou o
 * dispositivo pedido não existe; 2 uso errado (tratado em `main.cpp`). Texto em inglês (D-004).
 */
#pragma once

#include "roda/layered.hpp"
#include "roda/matmul.hpp"
#include "roda/plan.hpp"
#include "roda/registry.hpp"
#include "roda/runtime.hpp"
#include "roda/stats.hpp"

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace roda::cli {

/**
 * @brief Entrega uma tarefa do `spread` ao runtime: **duplicável** (::roda::Runtime::submit_hedged) quando vai à fila
 * compartilhada, comum (::roda::Runtime::submit) quando tem dispositivo exigido.
 * @details É aqui que o caso conjunto passa a poder ganhar a cópia de `--policy hedge`; o teste `runtime` (hedge do spread) cai se
 * a escolha mudar. Com um dispositivo só não há para quem duplicar, e `submit_hedged` recusa colocação explícita.
 * @param rt Runtime. @param fn A tarefa; a tentativa 1 é a cópia. @param opt Opções (`placement` decide o caminho).
 * @return O futuro do resultado.
 */
inline std::future<TaskResult> submit_spread_task(Runtime &rt, HedgedTaskFn fn, const TaskOptions &opt) {
    if (opt.placement.device_id.empty())
        return rt.submit_hedged(std::move(fn), opt);
    return rt.submit([fn = std::move(fn)](Device &d) { return fn(d, 0); }, opt);
}

/** @brief Escalar `a` do saxpy do selftest e do bench. */
inline constexpr float kSaxpyA = 2.5f;

/**
 * @brief Tolerância relativa ao comparar com a referência (0 a 1).
 * @details A GPU pode fundir `a*x + y` num FMA (um arredondamento) e a referência faz dois; a
 * diferença é no máximo ~1 ulp do float (~1.2e-7 relativo). 1e-6 (~8 ulp) dá folga sem esconder
 * erro de verdade: um índice trocado ou um valor não escrito passa muito disso.
 */
inline constexpr double kRelTol = 1e-6;

/** @brief Maior número de aplicações seguidas do saxpy numa tarefa do spread (`--iters`), de 1 a este valor. */
inline constexpr unsigned kMaxSaxpyIters = 64;

/** @brief Escreve JSON em texto, sem dependências; a vírgula entre itens é automática. */
class JsonWriter {
public:
    /** @brief Abre `{`. @return *this. */
    JsonWriter &begin_object();
    /** @brief Fecha `}`. @return *this. */
    JsonWriter &end_object();
    /** @brief Abre `[`. @return *this. */
    JsonWriter &begin_array();
    /** @brief Fecha `]`. @return *this. */
    JsonWriter &end_array();
    /** @brief Nome do próximo campo de um objeto. @param k Nome. @return *this. */
    JsonWriter &key(std::string_view k);
    /** @brief Texto (escapado). @param v Texto em UTF-8. @return *this. */
    JsonWriter &value(std::string_view v);
    /** @brief Texto (escapado). @param v Texto em UTF-8; NULL vira `null`. @return *this. */
    JsonWriter &value(const char *v);
    /** @brief true/false. @param v Valor. @return *this. */
    JsonWriter &value(bool v);
    /** @brief Número; NaN e infinito viram `null` (JSON não os tem). @param v Valor. @return *this. */
    JsonWriter &value(double v);
    /** @brief Inteiro. @param v Valor. @return *this. */
    template <std::integral T>
        requires(!std::same_as<T, bool>)
    JsonWriter &value(T v) {
        return raw(std::to_string(v));
    }
    /** @brief `null`. @return *this. */
    JsonWriter &null();
    /** @brief Campo com valor: `key(k).value(v)`. @param k Nome. @param v Valor. @return *this. */
    template <class V>
    JsonWriter &field(std::string_view k, const V &v) {
        key(k);
        return value(v);
    }
    /** @brief O texto até aqui. @return JSON (completo se todo begin teve end). */
    const std::string &str() const noexcept { return out_; }

private:
    /** @brief Escreve um valor já formatado, com a vírgula se preciso. @param text O valor. @return *this. */
    JsonWriter &raw(std::string_view text);
    /** @brief Vírgula antes do item, se não é o primeiro do nível (e não vem logo depois de uma chave). */
    void comma();

    std::string out_;           /**< O texto. */
    std::vector<bool> first_;   /**< Por nível aberto: ainda não houve item. */
    bool after_key_ = false;    /**< O último escrito foi uma chave: o valor não leva vírgula. */
};

/** @brief MiB com uma casa ("8176.0 MiB"). @param bytes Bytes. @return Texto. */
std::string mib(uint64_t bytes);

/**
 * @brief Nome do fabricante pelo ID PCI.
 * @param vendor_id ID PCI (0x1002 AMD, 0x10DE NVIDIA, 0x8086 Intel); 0 = sem ID (a CPU).
 * @return "AMD", "NVIDIA", "Intel", "software (Mesa)" (0x10005) ou "unknown"; "n/a" para 0.
 */
std::string vendor_name(uint32_t vendor_id);

/**
 * @brief Uma linha que diz o que o dispositivo é e por onde ele é usado, para os cabeçalhos dos logs.
 * @details Exemplos: "discrete GPU, NVIDIA, used through Vulkan 1.4.329, GPU driver: NVIDIA 595.99.02";
 * "software GPU emulated on the CPU (Mesa llvmpipe: shares the cores of cpu:0), used through Vulkan 1.4.335";
 * "CPU, roda reference kernels (C++)".
 * @param i Informação do dispositivo. @return Texto sem quebra de linha.
 */
std::string device_detail(const DeviceInfo &i);

/** @brief Escreve o resumo como objeto JSON (n, mean, stddev, min, max, median, cv). @param j Destino. @param s Resumo. */
void json_summary(JsonWriter &j, const Summary &s);

/**
 * @brief Entradas determinísticas do saxpy: valores exatos em float, variados, sem gerador aleatório.
 * @param x Recebe x (tamanho define n). @param y Recebe y (mesmo tamanho de x).
 */
void saxpy_inputs(std::vector<float> &x, std::vector<float> &y);

/**
 * @brief Compara a saída do saxpy com a conta no host.
 * @param x Entrada. @param y0 y antes do saxpy. @param got y depois. @param a Escalar.
 * @param max_rel_error Recebe o maior erro relativo (NaN conta como erro).
 * @param iters Quantas vezes o saxpy foi aplicado em sequência sobre o mesmo y (1 a ::roda::cli::kMaxSaxpyIters;
 *        0 é tratado como 1). Com mais de uma, o valor esperado é y0 + iters*a*x e o limite de aceitação cresce
 *        com o erro de arredondamento que pode se acumular (veja ::roda::cli::kRelTol); com 1 vale só kRelTol.
 * @return Quantos elementos ficaram fora do limite. Se `got` ou `y0` não têm o tamanho de `x` (resultado ausente ou
 *         cortado), todos contam como errados: devolve o tamanho de `x` (no mínimo 1) e `max_rel_error` infinito.
 */
std::size_t saxpy_mismatches(const std::vector<float> &x, const std::vector<float> &y0, const std::vector<float> &got,
                             float a, double &max_rel_error, unsigned iters = 1);

/**
 * @brief Entradas determinísticas do GEMM quadrado (valores exatos em float, sem gerador aleatório).
 * @param dim Dimensão (>= 1). @param a Recebe A (dim x dim). @param b Recebe B (dim x dim).
 */
void gemm_inputs(std::size_t dim, std::vector<float> &a, std::vector<float> &b);

/**
 * @brief Referência do GEMM no host, em double, e o erro aceito em cada elemento.
 * @param dim Dimensão. @param a A (dim x dim). @param b B (dim x dim).
 * @param ref Recebe C (dim x dim). @param tol Recebe a tolerância de cada elemento: `1e-5 * sum_k |a*b| + 1e-6`
 *        (o arredondamento de float é proporcional à soma dos módulos, não ao resultado).
 */
void gemm_reference(std::size_t dim, const std::vector<float> &a, const std::vector<float> &b, std::vector<double> &ref,
                    std::vector<double> &tol);

/**
 * @brief Quantos elementos de `got` ficaram fora de `ref` por mais que `tol` (NaN conta como erro).
 * @param got Resultado do dispositivo. @param ref Referência. @param tol Tolerância por elemento (mesmo tamanho).
 * @return A contagem; se os tamanhos diferem, o tamanho de `ref` (tudo errado).
 */
std::size_t gemm_mismatches(const std::vector<float> &got, const std::vector<double> &ref, const std::vector<double> &tol);

/**
 * @brief Teto do ganho de sobrepor cópia e computação: `min(cópia, computação) / (cópia + computação)`.
 * @param transfer_ms Tempo de cópia (envio + retorno) de uma tarefa, em ms (>= 0).
 * @param compute_ms Tempo de computação de uma tarefa, em ms (>= 0).
 * @return Fração de 0 a 0,5 do tempo total que a sobreposição perfeita economizaria; 0 se um dos tempos
 *         não for positivo (sem medida, sem teto). É um **limite superior**, não uma medição: ignora
 *         disputa pelo mesmo barramento e custos fixos.
 */
double overlap_ceiling(double transfer_ms, double compute_ms);

/**
 * @brief Lista de dispositivos de um comando: um id, ou todos.
 * @param reg Registro já com probe. @param id Id pedido; vazio = todos.
 * @param out Recebe os dispositivos.
 * @return false (e mensagem no stderr) se o id não existe.
 */
bool select_devices(const Registry &reg, const std::string &id, std::vector<Device *> &out);

/** @brief "roda 0.1.0-dev (commit abc1234, GNU 13.3.0, Release)". @return Texto de uma linha. */
std::string version_line();

/** @brief `roda info`. @param reg Registro com probe. @param json Saída JSON. @return 0. */
int cmd_info(const Registry &reg, bool json);

/** @brief Uma placa lida no sysfs da DRM (Linux), para ::roda::cli::analyze_power. Campo vazio = não existe ou não foi lido. */
struct DrmPowerCard {
    std::string name;       /**< `card0`, `card1`... */
    std::string vendor;     /**< Conteúdo de `device/vendor` ("0x1002" AMD, "0x8086" Intel, "0x10de" NVIDIA). */
    std::string path;       /**< Pasta onde estão os arquivos de ajuste (para os comandos mostrados). */
    std::string amd_level;  /**< `power_dpm_force_performance_level` do amdgpu ("auto", "low", "high", "manual"...). */
    std::string i915_cur;   /**< `gt_cur_freq_mhz` do i915. */
    std::string i915_max;   /**< `gt_max_freq_mhz` do i915 (o teto de frequência em vigor). */
    std::string i915_rp0;   /**< `gt_RP0_freq_mhz` do i915 (a frequência máxima do hardware). */
};

/** @brief O que se leu do sistema sobre energia (texto cru), antes de qualquer interpretação. */
struct PowerInputs {
    std::vector<DrmPowerCard> cards;  /**< Placas da DRM (Linux). */
    std::string nvidia_csv;           /**< Saída de `nvidia-smi --query-gpu=index,name,pstate,clocks.sm,clocks.max.sm,power.limit,power.max_limit --format=csv,noheader,nounits`; vazia se o programa não existe. */
    std::string profile;              /**< Saída de `powerprofilesctl get` (Linux); vazia se não existe. */
    std::string windows_scheme;       /**< Saída de `powercfg /getactivescheme` (Windows); vazia fora do Windows. */
};

/** @brief Está no máximo? */
enum class AtMax {
    yes,      /**< Sim. */
    no,       /**< Não: há o que subir (ver `raise`). */
    unknown   /**< Não dá para dizer só com o que foi lido. */
};

/** @brief Uma conclusão sobre a energia de uma placa ou do sistema. */
struct PowerFinding {
    std::string device;   /**< O que é (placa, perfil do sistema, plano do Windows). */
    std::string state;    /**< O que foi lido, em inglês. */
    AtMax at_max = AtMax::unknown; /**< Está no máximo? */
    std::string raise;    /**< Comando que põe no máximo (**mostrado, nunca executado**); vazio se já está ou não se sabe. */
    std::string undo;     /**< Comando que desfaz; vazio se `raise` é vazio. */
    std::string basis;    /**< De onde vem a conclusão: fato lido/medido, inferência ou desconhecido, e o que NÃO foi conferido. */
};

/**
 * @brief Interpreta o que foi lido (D-040, D-050). Pura: não toca no sistema.
 * @details AMD: `high` é o máximo (medido, H-042). Intel: teto de frequência contra o máximo do hardware. NVIDIA: só afirma "não está no máximo" quando o limite de potência está abaixo do máximo da placa; um clock baixo com a placa parada é normal e vira "unknown".
 * Perfil do sistema: `performance` é o máximo. Windows: pelo GUID do plano (o nome muda com o idioma): Alto desempenho ou Desempenho máximo.
 * @param in O que foi lido. @return Uma conclusão por placa ou item; nada para o que não foi lido.
 */
std::vector<PowerFinding> analyze_power(const PowerInputs &in);

/** @brief Nome de ::roda::cli::AtMax: "yes", "no" ou "unknown". @param a O valor. @return O nome. */
std::string_view at_max_name(AtMax a) noexcept;

/** @brief Lê do sistema o que ::roda::cli::analyze_power precisa. Só leitura. Com `RODA_SYSFS_ROOT` lê só a árvore de arquivos dada e **não** roda programa nenhum (teste). @return O que se leu. */
PowerInputs read_power_inputs();

/** @brief `roda selftest`. @param reg Registro com probe. @param id Dispositivo ou vazio. @param n Elementos. @return 0 ou 1. */
int cmd_selftest(const Registry &reg, const std::string &id, std::size_t n);

/** @brief Maior `--dim` do `spread` e do `bench` com `--kernel gemm`: 1024 (1024^3 = 2^30 = ::roda::kMaxGemmMacs, o limite do dispositivo). */
inline constexpr std::size_t kMaxSpreadGemmDim = 1024;

/** @brief Qual operação o `spread` (em cada tarefa) e o `bench` executam. */
enum class SpreadKernel {
    saxpy, /**< alocar, enviar, saxpy `--iters` vezes, trazer (padrão; limitado por memória). */
    gemm,  /**< alocar, enviar, GEMM `--dim` x `--dim` x `--dim`, trazer (limitado por cálculo; dispositivo que não anuncia o gemm fica de fora, dito no relatório). */
};

/** @brief Opções do `roda bench`. */
struct BenchOptions {
    std::string device;          /**< Só este id; vazio = todos. */
    std::size_t elements = 0;    /**< Floats por buffer do SAXPY (> 0); sem efeito com `kernel == gemm`. */
    unsigned repeat = 0;         /**< Medidas guardadas por fase (> 0). */
    unsigned warmup = 0;         /**< Rodadas descartadas antes de medir. */
    bool json = false;           /**< Saída JSON. */
    SpreadKernel kernel = SpreadKernel::saxpy; /**< Operação medida (`--kernel`). */
    std::size_t dim = 0;         /**< Dimensão das matrizes quadradas do GEMM (1 a ::roda::cli::kMaxSpreadGemmDim); só vale com `kernel == gemm`. */
};

/** @brief `roda bench`. @param reg Registro com probe. @param opt Opções já validadas. @return 0 ou 1. */
int cmd_bench(const Registry &reg, const BenchOptions &opt);

/** @brief Memória do host que a conferência em lote do spread pode usar, em bytes (1 GiB): tarefas x elementos x 4 bytes. */
inline constexpr std::size_t kSpreadVerifyBudgetBytes = std::size_t{1} << 30;

/** @brief Opções do `roda spread`. */
struct SpreadOptions {
    unsigned tasks = 0;        /**< Tarefas por caso (> 0). */
    unsigned iters = 1;        /**< Aplicações seguidas do saxpy em cada tarefa (1 a ::roda::cli::kMaxSaxpyIters). */
    SchedPolicy policy = SchedPolicy::pull; /**< Política da fila compartilhada no caso conjunto (`--policy`). */
    bool hedge = false;        /**< `--policy hedge`: fila `pull` com a duplicação da última tarefa (A3, ::roda::RuntimeOptions::hedge) ligada no caso conjunto; false = nunca duplica (D-032). */
    SpreadKernel kernel = SpreadKernel::saxpy; /**< Operação de cada tarefa (`--kernel`). */
    std::size_t dim = 0;       /**< Dimensão das matrizes quadradas do GEMM (1 a ::roda::cli::kMaxSpreadGemmDim); só vale com `kernel == gemm`. */
    std::size_t elements = 0;  /**< Floats por buffer de cada tarefa (> 0). */
    unsigned repeat = 0;       /**< Rodadas de cada caso (> 0). */
    bool gpu_only = false;     /**< Exclui `cpu:0` e drivers por software. */
    bool json = false;         /**< Saída JSON. */
};

/** @brief `roda spread`. @param reg Registro com probe. @param opt Opções já validadas. @return 0 ou 1. */
int cmd_spread(const Registry &reg, const SpreadOptions &opt);

/** @brief Entradas comuns a todas as tarefas do `spread`: preparadas uma vez, fora da medida, e só lidas pelas tarefas. */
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
    long corrupt_task = -1; /**< Só para teste (`RODA_SPREAD_CORRUPT_TASK`): índice da tarefa cujo resultado é estragado (em qualquer tentativa); -1 = nenhuma. */
};

/** @brief Tentativas que uma tarefa do `spread` pode ter: a original (0) e uma duplicata (1), como em ::roda::HedgedTaskFn. */
inline constexpr std::size_t kSpreadAttempts = 2;

/**
 * @brief Saídas das tarefas de um caso do `spread`: `outs[i][t]` é o resultado da tentativa `t` da tarefa `i`.
 * @details Cada tentativa escreve só na posição dela (o contrato de ::roda::HedgedTaskFn: duas tentativas da mesma tarefa
 * podem rodar ao mesmo tempo). Vetor vazio = aquela tentativa não rodou ou ainda não terminou.
 */
using SpreadOutputs = std::vector<std::array<std::vector<float>, kSpreadAttempts>>;

/**
 * @brief Tarefa do `spread`: envia as entradas, roda o saxpy `iters` vezes (ou um GEMM) e traz o resultado.
 * @param in Entradas compartilhadas (só leitura).
 * @param outs Saídas do caso; a tentativa `t` guarda o resultado em `(*outs)[index][t]` (a posição `index` já deve existir).
 * @param index Posição desta tarefa em `outs` (0 a tarefas - 1).
 * @return A função, pronta para ::roda::Runtime::submit_hedged; segura `in` e `outs` até a última tentativa voltar. Só falha
 *         por erro do dispositivo ou tentativa >= ::roda::cli::kSpreadAttempts. **Não confere** o resultado: a conferência é
 *         do lote, depois da janela medida.
 */
HedgedTaskFn spread_task(std::shared_ptr<const SpreadInputs> in, std::shared_ptr<SpreadOutputs> outs, std::size_t index);

/**
 * @brief O resultado que vale de uma tarefa do `spread`: o da tentativa vencedora.
 * @param outs Saídas do caso. @param index Tarefa (0 a tarefas - 1).
 * @param winner_attempt ::roda::TaskResult::winner_attempt da tarefa.
 * @return O vetor da tentativa vencedora; vazio se `index` ou a tentativa estão fora da faixa (a conferência o acusa como erro).
 */
const std::vector<float> &spread_result(const SpreadOutputs &outs, std::size_t index, unsigned winner_attempt);

/**
 * @brief Opções do runtime de um caso do `spread`.
 * @param opt Opções do comando.
 * @return A política de `opt` e a duplicação ligada só com `--policy hedge` (::roda::cli::SpreadOptions::hedge).
 */
RuntimeOptions spread_runtime_options(const SpreadOptions &opt);

/** @brief Um pedaço contíguo [lo, hi) de uma tarefa dividida, entregue ao dispositivo `device` (índice em rodízio). */
struct SplitRange {
    std::size_t device = 0; /**< Índice do peso/dispositivo a que o pedaço pertence. */
    std::size_t lo = 0;     /**< Início, em elementos. */
    std::size_t hi = 0;     /**< Fim (exclusivo), em elementos; sempre > lo. */
};

/**
 * @brief Corta [0, n) em pedaços contíguos proporcionais a `weights`.
 * @param n Elementos a repartir. @param weights Um peso por pedaço; peso <= 0 (ou NaN) não recebe nada.
 * @return Os pedaços, em ordem, sem buracos nem sobreposição, somando exatamente `n` elementos; o último absorve o
 *         arredondamento. Pedaços que ficariam vazios somem. Vazio se `n` é 0 ou nenhum peso é positivo.
 */
std::vector<SplitRange> split_ranges(std::size_t n, const std::vector<double> &weights);

/**
 * @brief Quantas vezes mais lento que o mais rápido (na tarefa inteira, sozinho) um dispositivo pode ser e ainda receber pedaço
 * na divisão por velocidade. Faixa útil: 2 a 64; valor 8 (palpite calibrado nas medições de H-041).
 * @details Um dispositivo 8x mais lento receberia ~1/9 do trabalho e economizaria no máximo ~11%, mas paga o custo fixo inteiro (a rede,
 * por exemplo): nas medições, o remoto a 19x no `split` deu 0,38x e a Intel e a RX remota a 8,3x e 8,8x no matmul deram 0,39x, enquanto a
 * RX remota a 4,3x no MLP residente deu 1,19x.
 */
inline constexpr double kMaxShareSlowdown = 8.0;

/**
 * @brief Pesos de divisão proporcionais à velocidade: `1 / mediana` de cada dispositivo sozinho.
 * @param medians_ms Mediana do tempo de cada dispositivo sozinho, em ms. @param ok Se a medida de cada um é válida (rodou sem falha).
 * @return Um peso por dispositivo; 0 para quem falhou, tem mediana não positiva, ou é mais de ::roda::cli::kMaxShareSlowdown vezes
 *         mais lento que o mais rápido válido (não recebe pedaço: só atrasaria o conjunto).
 */
std::vector<double> speed_weights(const std::vector<double> &medians_ms, const std::vector<bool> &ok);

/**
 * @brief Pesos de cada pedaço quando há `parts` pedaços em rodízio entre os dispositivos (pedaço j vai ao dispositivo j % n).
 * @param device_weights Peso total de cada dispositivo. @param parts Quantidade de pedaços (>= 1).
 * @return Um peso por pedaço: o peso do dispositivo dividido pelos pedaços que ele recebe, para que o total dele seja o dado.
 */
std::vector<double> part_weights(const std::vector<double> &device_weights, std::size_t parts);

/** @brief Opções do `roda split`. */
struct SplitOptions {
    std::size_t elements = 0;  /**< Floats da tarefa única (> 0). */
    unsigned repeat = 0;       /**< Rodadas de cada caso (> 0). */
    std::size_t parts = 0;     /**< Pedaços; 0 = um por dispositivo. Mais que dispositivos vão em rodízio. */
    bool by_speed = false;     /**< true: pesos proporcionais à velocidade de cada dispositivo sozinho; false: iguais. */
    bool gpu_only = false;     /**< Exclui `cpu:0` e drivers por software. */
    bool json = false;         /**< Saída JSON. */
};

/** @brief `roda split`. @param reg Registro com probe. @param opt Opções já validadas. @return 0 ou 1. */
int cmd_split(const Registry &reg, const SplitOptions &opt);

/** @brief Maior `--link-mib-s` do `plan`, em MiB/s (1 000 000 = ~1 TiB/s: acima disso é erro de unidade). */
inline constexpr std::size_t kMaxPlanLinkMiBs = 1000000;

/** @brief Opções do `roda plan`. */
struct PlanOptions {
    std::vector<PlanStage> stages;  /**< Estágios na ordem do fluxo (1 a ::kMaxPlanStages). */
    std::size_t link_mib_s = 0;     /**< Largura de banda entre local e remoto, em MiB/s (1 a ::kMaxPlanLinkMiBs); 0 = não informada (com `measure`, vale a medida). */
    std::string remote_model;       /**< Nome de um arquivo já na pasta de modelos do servidor remoto (D-044): o servidor mede a leitura do disco **dele** (::roda::remote_disk_read) e o plano a usa para os dispositivos remotos; vazio = não mede. */
    std::string disk_path;          /**< Arquivo (o modelo) cuja leitura se mede (::roda::measure_disk_read); vazio = não mede. */
    std::size_t disk_mib_s = 0;     /**< Velocidade de leitura do disco dada à mão, em MiB/s (1 a ::kMaxPlanLinkMiBs); 0 = não dada (ganha de `disk_path`). */
    std::size_t local_mib = 0;      /**< Se > 0: limita a memória de cada dispositivo **local** a tantos MiB **só neste plano** (1 a 1073741824), para mostrar o que muda quando a máquina daqui tem pouca memória; 0 = a memória real. */
    bool measure = false;           /**< true: mede cada dispositivo (GFLOP/s de um GEMM e banda de escrita da RAM) e a banda do enlace pelo remoto, e usa no plano. */
    bool json = false;              /**< Saída JSON. */
};

/**
 * @brief Lê um `--stage NOME:PESOS_MIB:PICO_MIB:once|loop[:SAIDA_MIB]`.
 * @param spec O texto. @return O estágio, ou ::roda::Errc::invalid_argument com o formato esperado (inglês).
 */
Result<PlanStage> parse_stage_spec(std::string_view spec);

/** @brief Tudo o que o planejador reuniu e decidiu: o que `roda plan` imprime e `roda apply` usa. */
struct PlanRun {
    std::vector<PlanDevice> devs;        /**< Dispositivos considerados (um de CPU por lado). */
    std::vector<Device *> sources;       /**< O dispositivo de cada item de `devs`, na mesma ordem. */
    double link_bytes_per_s = 0;         /**< Banda do enlace local-remoto, em bytes/s; 0 = desconhecida. */
    double disk_bytes_per_s = 0;         /**< Leitura do disco local, em bytes/s; 0 = desconhecida. */
    std::string remote_disk_note;        /**< Linha(s) sobre a leitura do disco dos servidores; vazia se não mediu. */
    std::string disk_note;               /**< Como a leitura do disco local foi medida; vazia se dada à mão ou não medida. */
    Plan plan;                           /**< A colocação. */
};

/**
 * @brief Reúne os dispositivos, mede o que `opt` pede e calcula a colocação, sem imprimir o plano (as falhas imprimem a mensagem e a dica).
 * @param reg Registro com probe. @param opt Opções já validadas. @param[out] run Recebe o resultado.
 * @param prior Se não NULL, reaproveita os dispositivos e as medidas de uma passada anterior (sem medir de novo) e só refaz o disco e a colocação; NULL = tudo do zero.
 * @return 0, ou 1 se não deu.
 */
int compute_plan(const Registry &reg, const PlanOptions &opt, PlanRun &run, const PlanRun *prior = nullptr);

/** @brief Imprime um plano calculado (texto, ou JSON com `opt.json`). @param opt As opções do cálculo. @param run O resultado de ::roda::cli::compute_plan. @return 0. */
int print_plan(const PlanOptions &opt, const PlanRun &run);

/** @brief `roda plan`. @param reg Registro com probe. @param opt Opções já validadas. @return 0 ou 1. */
int cmd_plan(const Registry &reg, const PlanOptions &opt);

/** @brief Um modelo que um estágio precisa (`roda apply --model ESTÁGIO=ARQUIVO`). */
struct ApplyModel {
    std::string stage;   /**< Nome do estágio (um dos `--stage`). */
    std::string path;    /**< Arquivo local do modelo (comum e não vazio); no servidor ele recebe o nome do arquivo. */
};

/** @brief Opções de `roda apply`. */
struct ApplyOptions {
    PlanOptions plan;                 /**< O plano (estágios, enlace, disco local, `local_mib`); `measure` e `remote_model` são decididos pelo comando. */
    std::vector<ApplyModel> models;   /**< Modelos a levar às máquinas dos estágios (zero ou mais). */
    bool force = false;               /**< true: reenvia mesmo que o arquivo de mesmo tamanho já esteja lá, e não retoma. */
    bool dry_run = false;             /**< true: diz o que enviaria e não envia nada. */
};

/**
 * @brief `roda apply` (D-048): mede e planeja; leva a cada servidor escolhido o modelo do estágio dele (pula o que já está lá com o mesmo tamanho; retoma envios cortados); planeja de novo com o disco do servidor medido de lá.
 * @param reg Registro com probe. @param opt Opções já validadas. @return 0, ou 1 (arquivo local inválido, estágio desconhecido, servidor sem `--model-dir`, envio que falhou...).
 */
int cmd_apply(const Registry &reg, const ApplyOptions &opt);

/**
 * @brief `roda model-put`: envia um arquivo de modelo para a pasta de modelos de um servidor remoto, com a soma SHA-256 conferida lá (D-044).
 * @param reg Registro com probe (com `--remote`). @param file Arquivo local. @param name Nome no servidor; vazio = o nome do arquivo.
 * @return 0, ou 1 (sem servidor remoto, nome inválido, servidor sem `--model-dir`, soma errada...).
 */
int cmd_model_put(const Registry &reg, const std::string &file, const std::string &name, bool resume);

/** @brief Maior largura de camada aceita em `--widths` (1 Mi) e maior número de larguras (::roda::kMaxModelLayers + 1). */
inline constexpr std::size_t kMaxLayerWidth = std::size_t{1} << 20;

/** @brief Maior modelo que o `roda layers` gera no host, em bytes de pesos (2 GiB): acima disso o comando recusa em vez de esgotar a memória. */
inline constexpr uint64_t kMaxLayersHostBytes = 2ull << 30;

/** @brief Opções do `roda layers`. */
struct LayersOptions {
    std::vector<std::size_t> widths;        /**< Larguras `entrada,camada1,...,saída` (2 a ::roda::kMaxModelLayers + 1 valores): uma camada densa entre cada par. */
    std::size_t rows = 256;                 /**< Linhas do lote (1 a 1 000 000). */
    std::size_t micro_rows = kDefaultMicroRows; /**< Linhas de um micro-lote que o corte assume (1 a 16 777 216). */
    std::size_t micro_batches = 0;          /**< Micro-lotes pedidos (0 = automático; nunca menos que `ceil(rows / micro_rows)`). */
    std::size_t device_mib = 0;             /**< Se > 0, limita o orçamento de **cada** dispositivo a este tanto, em MiB, **só neste comando** (demonstra o corte numa máquina com memória de sobra). */
    bool measure = false;                   /**< Mede cada dispositivo (::roda::measure_device) e usa a velocidade para ordenar. */
    bool gpu_only = false;                  /**< Exclui `cpu:0` e drivers por software. */
    bool json = false;                      /**< Saída JSON. */
};

/**
 * @brief `roda layers`: gera um MLP aleatório, corta por camadas entre os dispositivos (::roda::LayeredModel), roda um lote e confere com uma referência no host.
 * @param reg Registro com probe. @param opt Opções já validadas.
 * @return 0; 1 se o modelo não cabe, um dispositivo falhou ou o resultado difere da referência.
 */
int cmd_layers(const Registry &reg, const LayersOptions &opt);

/** @brief Uma leitura de sensor do sysfs. */
struct SensorReading {
    std::string name;  /**< Identificação estável, ex.: "hwmon/amdgpu/temp1" ou "drm/card0/sclk". */
    double value = 0;  /**< Valor na unidade de `unit`. */
    std::string unit;  /**< "C" (graus Celsius) ou "MHz". */
};

/**
 * @brief Lê os sensores que o sysfs oferece: temperaturas de todo diretório de `class/hwmon` e o clock ativo do `amdgpu`.
 * @param root Raiz do sysfs (`/sys`; os testes apontam para uma árvore falsa).
 * @param vendor_id ID PCI do fabricante da GPU testada (::roda::DeviceInfo::vendor_id); 0 = sem filtro (lê tudo, como antes).
 * @param device_id ID PCI do modelo (::roda::DeviceInfo::device_id); só vale com `vendor_id != 0`.
 * @return As leituras, em ordem estável; vazio se não há nada (pasta ausente, arquivos não numéricos ignorados).
 * @details Temperaturas: `class/hwmon/hwmonN/temp1..8_input` em milésimos de grau, com o nome do arquivo `name`
 *          (ou `hwmonN` se faltar). Clock: a linha com `*` de `class/drm/cardN/device/pp_dpm_sclk` (só cartas
 *          sem `-` no nome). Nada é escrito.
 *          **Filtro PCI** (`vendor_id != 0`): só entram o `hwmon` e a carta `drm` cujo `device/vendor` e `device/device`
 *          (hexadecimal, `0x1002`) são iguais aos pedidos; diretório sem esses arquivos (CPU, ACPI) sai. Duas placas
 *          do mesmo modelo têm os mesmos IDs; para distingui-las, passe o `pci_address` (D-054).
 *          **Filtro por endereço** (`pci_address` não vazio): decide só ele; entram o `hwmon` e a carta cujo `device/uevent`
 *          tem `PCI_SLOT_NAME=<endereço>`; sem `uevent` ou com outro endereço, saem. Vazio = o filtro de IDs, como antes.
 */
std::vector<SensorReading> read_sensors(const std::string &root, uint32_t vendor_id = 0, uint32_t device_id = 0,
                                        const std::string &pci_address = {});

/** @brief Opções do `roda stability`. */
struct StabilityOptions {
    std::string device;          /**< Dispositivo; vazio = todos, um de cada vez. */
    std::size_t elements = 0;    /**< Floats por buffer (> 0). */
    unsigned seconds = 0;        /**< Duração por dispositivo, em segundos (1 a 86400). */
    bool json = false;           /**< Saída JSON. */
};

/** @brief `roda stability`. @param reg Registro com probe. @param opt Opções já validadas. @return 0, ou 1 se algum dispositivo errou ou não foi achado. */
int cmd_stability(const Registry &reg, const StabilityOptions &opt);

/** @brief Opções do `roda serve`. */
struct ServeOptions {
    std::string host = "127.0.0.1"; /**< Endereço de escuta (IP numérico). */
    uint16_t port = 7700;           /**< Porta; 0 = o sistema escolhe (impressa na saída). */
    std::string key_file;           /**< Arquivo da chave (obrigatório). */
    uint32_t max_payload = 0;       /**< Maior quadro, em bytes. */
    unsigned max_connections = 0;   /**< Conexões simultâneas. */
    unsigned idle_timeout_s = 600;  /**< Segundos sem pedido até fechar uma conexão (1 a 86400); 0 = nunca fecha por ociosidade. */
    std::string model_dir;          /**< Pasta onde aceita gravar arquivos de modelo enviados por clientes autenticados (D-044); vazio = não aceita. */
    unsigned max_model_gib = 64;    /**< Maior arquivo de modelo aceito, em GiB (1 a 1024). */
    unsigned model_quota_gib = 0;   /**< Cota da pasta de modelos, em GiB (1 a 16384); 0 = sem cota. */
};

/** @brief `roda serve`: bloqueia até SIGINT/SIGTERM. @param reg Registro com probe. @param opt Opções. @return 0, ou 1 se não deu para escutar. */
int cmd_serve(const Registry &reg, const ServeOptions &opt);

/** @brief `roda keygen`. @param out Arquivo novo. @return 0 ou 1. */
int cmd_keygen(const std::string &out);

/**
 * @brief Lê "host:porta" ou "[ipv6]:porta".
 * @param text Texto. @param host Recebe o host. @param port Recebe a porta (0 a 65535).
 * @return false se malformado (sem porta, porta não numérica ou > 65535, IPv6 sem colchetes).
 */
bool parse_host_port(std::string_view text, std::string &host, uint16_t &port);

/** @brief Maior `--dim` do `roda matmul` (4096: três matrizes de float somam 192 MiB; a conferência é por amostra, então não cresce com o cubo). */
inline constexpr std::size_t kMaxMatmulCmdDim = 4096;

/** @brief Quantas linhas de C o `roda matmul` confere contra o host em cada chamada (8, espalhadas da primeira à última). */
inline constexpr std::size_t kMatmulSampleRows = 8;

/** @brief Opções do `roda matmul`. */
struct MatmulCmdOptions {
    std::size_t dim = 0;       /**< Dimensão das matrizes quadradas (1 a ::roda::cli::kMaxMatmulCmdDim). */
    unsigned repeat = 0;       /**< Chamadas no mesmo runtime (> 0); a vazão medida numa alimenta a `skip_slow` da seguinte. */
    std::size_t parts = 0;     /**< Blocos de linhas (`--parts`); 0 = automático. */
    SchedPolicy policy = SchedPolicy::pull; /**< Política da fila (`--policy`). */
    bool skip_slow = false;    /**< `--skip-slow` (::roda::MatmulOptions::skip_slow). */
    bool decreasing = false;   /**< `--decreasing` (::roda::MatmulOptions::decreasing). */
    bool gpu_only = false;     /**< Exclui `cpu:0` e drivers por software. */
    std::string device;        /**< `--device`: só este dispositivo recebe blocos; vazio = todos os elegíveis. */
    bool json = false;         /**< Saída JSON. */
};

/** @brief As opções da biblioteca que o comando monta a partir das suas. @param o Opções do comando. @return Opções de ::roda::matmul (nada além do que `o` pede). */
MatmulOptions matmul_options_from(const MatmulCmdOptions &o);

/** @brief As linhas de C que o `roda matmul` confere. @param dim Linhas de C (>= 1). @return Até ::roda::cli::kMatmulSampleRows índices, crescentes e sem repetição, incluindo a primeira e a última linha. */
std::vector<std::size_t> matmul_sample_rows(std::size_t dim);

/**
 * @brief Confere as linhas amostradas de `C = A·B` (quadradas, `dim`) contra a referência em double.
 * @param dim Dimensão (>= 1). @param a A (dim x dim). @param b B (dim x dim). @param c C do dispositivo (dim x dim).
 * @param max_excess Recebe o maior erro absoluto visto nas linhas amostradas (infinito se houve NaN).
 * @return Quantos elementos amostrados ficaram fora de `1e-5 * soma |a*b| + 1e-6` (NaN conta como erro); se `c` não tem `dim*dim` elementos, todos os amostrados.
 */
std::size_t matmul_sample_mismatches(std::size_t dim, const std::vector<float> &a, const std::vector<float> &b,
                                     const std::vector<float> &c, double &max_excess);

/** @brief `roda matmul`. @param reg Registro com probe. @param opt Opções já validadas. @return 0, ou 1 se uma chamada falhou ou a conferência achou erro. */
int cmd_matmul(const Registry &reg, const MatmulCmdOptions &opt);

} // namespace roda::cli
