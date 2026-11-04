/**
 * @file cli.hpp
 * @brief Peças comuns dos comandos do programa `roda` (um `.cpp` por comando).
 * @details Códigos de saída de todos os comandos: 0 sucesso; 1 algum dispositivo falhou ou o
 * dispositivo pedido não existe; 2 uso errado (tratado em `main.cpp`). Texto em inglês (D-004).
 */
#pragma once

#include "roda/registry.hpp"
#include "roda/runtime.hpp"
#include "roda/stats.hpp"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace roda::cli {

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
 * @return Quantos elementos ficaram fora do limite.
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

/** @brief `roda selftest`. @param reg Registro com probe. @param id Dispositivo ou vazio. @param n Elementos. @return 0 ou 1. */
int cmd_selftest(const Registry &reg, const std::string &id, std::size_t n);

/** @brief Opções do `roda bench`. */
struct BenchOptions {
    std::string device;          /**< Só este id; vazio = todos. */
    std::size_t elements = 0;    /**< Floats por buffer (> 0). */
    unsigned repeat = 0;         /**< Medidas guardadas por fase (> 0). */
    unsigned warmup = 0;         /**< Rodadas descartadas antes de medir. */
    bool json = false;           /**< Saída JSON. */
};

/** @brief `roda bench`. @param reg Registro com probe. @param opt Opções já validadas. @return 0 ou 1. */
int cmd_bench(const Registry &reg, const BenchOptions &opt);

/** @brief Maior `--dim` do `spread --kernel gemm`: 1024 (1024^3 = 2^30 = ::roda::kMaxGemmMacs, o limite do dispositivo). */
inline constexpr std::size_t kMaxSpreadGemmDim = 1024;

/** @brief Qual operação cada tarefa do `spread` executa. */
enum class SpreadKernel {
    saxpy, /**< alocar, enviar, saxpy `--iters` vezes, trazer (padrão; limitado por memória). */
    gemm,  /**< alocar, enviar, GEMM `--dim` x `--dim` x `--dim`, trazer (limitado por cálculo; o Vulkan ainda não o implementa, D-015). */
};

/** @brief Memória do host que a conferência em lote do spread pode usar, em bytes (1 GiB): tarefas x elementos x 4 bytes. */
inline constexpr std::size_t kSpreadVerifyBudgetBytes = std::size_t{1} << 30;

/** @brief Opções do `roda spread`. */
struct SpreadOptions {
    unsigned tasks = 0;        /**< Tarefas por caso (> 0). */
    unsigned iters = 1;        /**< Aplicações seguidas do saxpy em cada tarefa (1 a ::roda::cli::kMaxSaxpyIters). */
    SchedPolicy policy = SchedPolicy::pull; /**< Política da fila compartilhada no caso conjunto (`--policy`). */
    SpreadKernel kernel = SpreadKernel::saxpy; /**< Operação de cada tarefa (`--kernel`). */
    std::size_t dim = 0;       /**< Dimensão das matrizes quadradas do GEMM (1 a ::roda::cli::kMaxSpreadGemmDim); só vale com `kernel == gemm`. */
    std::size_t elements = 0;  /**< Floats por buffer de cada tarefa (> 0). */
    unsigned repeat = 0;       /**< Rodadas de cada caso (> 0). */
    bool gpu_only = false;     /**< Exclui `cpu:0` e drivers por software. */
    bool json = false;         /**< Saída JSON. */
};

/** @brief `roda spread`. @param reg Registro com probe. @param opt Opções já validadas. @return 0 ou 1. */
int cmd_spread(const Registry &reg, const SpreadOptions &opt);

/** @brief Opções do `roda serve`. */
struct ServeOptions {
    std::string host = "127.0.0.1"; /**< Endereço de escuta (IP numérico). */
    uint16_t port = 7700;           /**< Porta; 0 = o sistema escolhe (impressa na saída). */
    std::string key_file;           /**< Arquivo da chave (obrigatório). */
    uint32_t max_payload = 0;       /**< Maior quadro, em bytes. */
    unsigned max_connections = 0;   /**< Conexões simultâneas. */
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

} // namespace roda::cli
