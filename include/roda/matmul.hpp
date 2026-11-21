/**
 * @file matmul.hpp
 * @brief Multiplicação de matrizes densa distribuída entre os dispositivos do runtime (D-021).
 * @details `C = A·B` em float32, matrizes em ordem de linhas (row-major). A multiplicação é cortada em
 * **blocos de linhas de A**; cada bloco vira uma tarefa da fila compartilhada do ::roda::Runtime, de modo que
 * o dispositivo mais rápido puxa mais blocos (D-008). `B` sobe uma vez por dispositivo por chamada; com uma
 * ::roda::ResidentMatrix, uma vez por dispositivo **e fica lá** entre chamadas (D-033). É a
 * primeira operação de ML do RODA e a base da API em C (`roda_c.h`) e do módulo Python.
 *
 * Posse de memória: o chamador é dono de `a`, `b` e `c`, que têm de continuar válidos até a função voltar.
 * As funções bloqueiam até todos os blocos terminarem. Não são reentrantes sobre o mesmo runtime com as
 * mesmas saídas; chamadas simultâneas com saídas diferentes são seguras (o runtime é que enfileira).
 */
#pragma once

#include "roda/dtype.hpp"
#include "roda/registry.hpp"
#include "roda/runtime.hpp"
#include "roda/status.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace roda {

/**
 * @brief Abaixo deste número de multiplicações-somas (m·n·k), a multiplicação não é cortada: vai inteira para um
 * dispositivo. Unidade: multiplicações; valor 2^24 (uma 256x256x256). O custo fixo por bloco (alocar, subir, baixar)
 * passa do ganho em matrizes pequenas.
 */
inline constexpr uint64_t kMinSplitMacs = uint64_t{1} << 24;

/**
 * @brief Blocos por dispositivo elegível no corte automático (1 a 64; valor 4). Mais de um bloco por dispositivo
 * deixa o mais rápido puxar mais trabalho; blocos demais multiplicam o custo fixo.
 */
inline constexpr unsigned kPiecesPerDevice = 4;

/** @brief Maior número de blocos de uma chamada (limita a fila e o relatório); valor 4096. */
inline constexpr std::size_t kMaxMatmulPieces = 4096;

/** @brief Opções de ::roda::matmul e ::roda::batch_matmul. */
struct MatmulOptions {
    std::size_t parts = 0;         /**< Blocos de linhas; 0 = automático (veja ::roda::plan_matmul_pieces). Ignorado em batch_matmul. */
    bool allow_software = true;    /**< false exclui `cpu:0` e drivers por software (lavapipe/llvmpipe). */
    std::vector<std::string> only; /**< Se não vazio, só estes ids de dispositivo recebem blocos; id desconhecido é erro. */
    unsigned max_attempts = 2;     /**< Tentativas por bloco (1 a ::roda::kMaxTaskAttempts) quando um dispositivo falha por memória, perda ou prazo; a nova tentativa vai para outro dispositivo. */
    bool skip_slow = false;        /**< true: deixa de fora o dispositivo que, pela vazão medida nas chamadas anteriores (::roda::Runtime::ms_per_gmac), é mais de ::roda::kSkipSlowRatio vezes mais lento que o mais rápido (D-057). Sem medida de ninguém, ou de um só, não exclui nada; dispositivo sem medida entra (é assim que ele passa a ter uma). false (padrão): todos os elegíveis entram. Ignorado em batch_matmul. */
    bool decreasing = false;       /**< true: blocos de tamanho decrescente (veja ::roda::split_matmul_rows): o último, que pode cair num dispositivo lento, é menor e a cauda encurta. false (padrão): blocos iguais. Não muda o resultado, só o corte; ignorado em batch_matmul. */
};

/** @brief O que um dispositivo fez numa chamada. */
struct MatmulShare {
    std::string device_id; /**< Id do dispositivo ("vulkan:1", "remote:1"). */
    uint64_t tasks = 0;    /**< Blocos (ou matrizes do lote) que terminaram nele. */
    uint64_t rows = 0;     /**< Linhas de C calculadas nele (soma dos blocos). */
    double busy_ms = 0.0;  /**< Tempo somado das tarefas nele, em milissegundos (inclui subir e baixar os dados). */
};

/**
 * @brief Decide em quantos blocos de linhas cortar `C = A·B`. Função pura (sem dispositivo nem relógio).
 * @param m Linhas de A e de C (> 0).
 * @param n Colunas de B e de C (> 0).
 * @param k Colunas de A e linhas de B (> 0).
 * @param parts Blocos pedidos; 0 = automático: 1 abaixo de ::roda::kMinSplitMacs, senão
 *        ::roda::kPiecesPerDevice por dispositivo elegível. O resultado nunca é menor que o mínimo que
 *        ::roda::kMaxGemmMacs exige, nem maior que `m` ou que ::roda::kMaxMatmulPieces.
 * @param eligible Dispositivos que podem receber blocos (0 é tratado como 1).
 * @return O número de blocos (1 a `m`); `invalid_argument` com dimensão 0 ou produto que estoura 64 bits;
 *         `not_supported` se uma única linha (n·k) já passa de ::roda::kMaxGemmMacs, ou se o mínimo de blocos
 *         passa de ::roda::kMaxMatmulPieces.
 */
Result<std::size_t> plan_matmul_pieces(std::size_t m, std::size_t n, std::size_t k, std::size_t parts,
                                       std::size_t eligible);

/** @brief Quantas vezes mais lento que o mais rápido um dispositivo pode ser e ainda receber blocos com ::roda::MatmulOptions::skip_slow. Faixa útil: 2 a 64; valor 8, o mesmo palpite do `roda split` (`kMaxShareSlowdown`), calibrado nas medições de H-041/H-042. */
inline constexpr double kSkipSlowRatio = 8.0;

/**
 * @brief Quais dispositivos ficam de fora por serem lentos demais. Função pura (sem dispositivo nem relógio).
 * @details Entre as velocidades válidas (finitas e positivas), exclui quem passa de `ratio` vezes a menor. Com menos de duas válidas não decide
 * nada: sem comparação não há "lento". O mais rápido nunca é excluído.
 * @param ms_per_gmac Pares (id, ms por 10^9 multiplicações-somas); menor é mais rápido. @param ratio Razão máxima (> 1; <= 1 não exclui ninguém).
 * @return Os ids a deixar de fora, na ordem dada.
 */
std::vector<std::string> slow_devices(const std::vector<std::pair<std::string, double>> &ms_per_gmac, double ratio);

/** @brief Quanto o primeiro bloco é maior que o último no corte decrescente (::roda::split_matmul_rows); valor 4 (a razão 4:1 da fila de blocos). */
inline constexpr unsigned kDecreasingRatio = 4;

/**
 * @brief Reparte `m` linhas em `count` blocos. Função pura (sem dispositivo nem relógio).
 * @details Iguais (`decreasing` false): os primeiros `m % count` blocos levam uma linha a mais. Decrescentes (true): tamanho linear do primeiro
 * ao último, na razão ::roda::kDecreasingRatio (4:1), arredondado de modo que a soma seja exatamente `m`, nenhum bloco tenha menos de 1 linha e a
 * sequência nunca cresça. Como a fila entrega os blocos na ordem, os grandes saem primeiro e o dispositivo lento que pegar o último pega pouco.
 * Se algum bloco decrescente passaria de `max_rows`, o corte volta a ser em blocos iguais (o limite de ::roda::kMaxGemmMacs vale mais).
 * @param m Linhas a repartir (> 0). @param count Blocos (1 a `m`). @param decreasing Corte decrescente. @param max_rows Máximo de linhas de um bloco (>= 1).
 * @return `count` tamanhos, cada um de 1 a `max_rows`, somando `m`; vazio se `m` ou `count` é 0, `count` passa de `m`, ou nem o corte igual cabe em `max_rows`.
 */
std::vector<std::size_t> split_matmul_rows(std::size_t m, std::size_t count, bool decreasing, std::size_t max_rows);

/**
 * @brief Calcula `C = A·B` distribuindo blocos de linhas entre os dispositivos do runtime.
 * @param rt Runtime que executa (criado sobre `reg`).
 * @param reg Registro dos dispositivos de `rt` (usado para decidir quem é elegível).
 * @param m Linhas de A e de C (> 0).
 * @param n Colunas de B e de C (> 0).
 * @param k Colunas de A e linhas de B (> 0).
 * @param a A, `m*k` floats em ordem de linhas.
 * @param b B, `k*n` floats em ordem de linhas.
 * @param c Saída C, `m*n` floats; não pode sobrepor `a` nem `b`. Em caso de erro, o conteúdo é indefinido.
 * @param opt Opções; o padrão usa todos os dispositivos com `gemm`.
 * @return O que cada dispositivo fez (só os que fizeram algo, na ordem do registro); `invalid_argument` com
 *         tamanho errado; `unavailable` se nenhum dispositivo é elegível; ou o erro do primeiro bloco que
 *         falhou em todas as tentativas.
 */
Result<std::vector<MatmulShare>> matmul(Runtime &rt, const Registry &reg, std::size_t m, std::size_t n, std::size_t k,
                                        std::span<const float> a, std::span<const float> b, std::span<float> c,
                                        const MatmulOptions &opt = {});

/**
 * @brief Como ::roda::matmul, em qualquer tipo de dado (D-026): A, B e C são **bytes** de elementos do mesmo tipo.
 * @param rt Runtime que executa. @param reg Registro dos dispositivos de `rt`.
 * @param dtype Tipo dos elementos de A, B e C (::roda::DType::f32, f16 ou bf16); outro valor é `invalid_argument`.
 * @param m Linhas de A e de C (> 0). @param n Colunas de B e de C (> 0). @param k Colunas de A e linhas de B (> 0).
 * @param a A: `m*k` elementos (`m*k*dtype_size(dtype)` bytes). @param b B: `k*n` elementos. @param c Saída C: `m*n`
 *        elementos; não pode sobrepor `a` nem `b`. O endereço dos três tem de servir ao tipo (alinhamento do tipo é
 *        responsabilidade de quem os criou; a função só os copia como bytes).
 * @param opt Opções; só participam os dispositivos que anunciam o tipo (::roda::DeviceInfo::has_gemm_f16 / `has_gemm_bf16`).
 * @return O que cada dispositivo fez; os erros de ::roda::matmul. `unavailable` se nenhum dispositivo anuncia o tipo.
 */
Result<std::vector<MatmulShare>> matmul(Runtime &rt, const Registry &reg, DType dtype, std::size_t m, std::size_t n,
                                        std::size_t k, std::span<const std::byte> a, std::span<const std::byte> b,
                                        std::span<std::byte> c, const MatmulOptions &opt = {});

/**
 * @brief Matriz que mora nos dispositivos entre chamadas (D-033): os pesos de uma camada, enviados uma vez.
 * @details Guarda uma **cópia** dos bytes no host e, por demanda, um buffer em cada dispositivo que já calculou um
 * bloco com ela. A primeira conta num dispositivo sobe os dados; as seguintes os reaproveitam. A cópia nos dispositivos
 * **não acompanha** o array original: pesos que mudam pedem uma matriz nova.
 *
 * **Posse:** os buffers pertencem a dispositivos do ::roda::Registry, então a matriz tem de ser destruída (ou
 * ::roda::ResidentMatrix::release) antes do registro, antes de um novo `probe()` e fora de uma chamada que a use.
 * **Threads:** pode ser usada por chamadas simultâneas de ::roda::matmul; `release` e a destruição, não.
 */
class ResidentMatrix {
public:
    /**
     * @brief Cria a matriz copiando os dados; nada sobe a nenhum dispositivo ainda.
     * @param dtype Tipo dos elementos (::roda::DType::f32, f16 ou bf16).
     * @param rows Linhas (> 0): o `k` de `C = A·B`.
     * @param cols Colunas (> 0): o `n` de `C = A·B`.
     * @param data `rows*cols` elementos em ordem de linhas (`rows*cols*dtype_size(dtype)` bytes); copiados.
     * @return A matriz; `invalid_argument` com tipo desconhecido, dimensão 0, tamanho que não bate ou que estoura 64 bits.
     */
    static Result<ResidentMatrix> create(DType dtype, std::size_t rows, std::size_t cols, std::span<const std::byte> data);

    /**
     * @brief Como ::roda::ResidentMatrix::create, mas **sem copiar**: a matriz empresta os bytes de `data` (D-071), para pesos de vários GB não ocuparem a memória duas vezes.
     * @details **Contrato do chamador:** `data` tem de continuar vivo, no mesmo lugar e **sem mudar** até a matriz ser destruída ou ter uma conta em curso terminar; alterar os bytes
     * antes do primeiro envio a um dispositivo muda a matriz, e alterá-los depois não muda a cópia que já está no dispositivo (como na `create`, só uma matriz nova vale). Os mesmos
     * argumentos e os mesmos erros de `create`.
     * @param dtype Tipo dos elementos. @param rows Linhas (> 0). @param cols Colunas (> 0). @param data `rows*cols*dtype_size(dtype)` bytes, emprestados; o endereço tem de servir ao tipo.
     * @return A matriz; `invalid_argument` como em `create`.
     */
    static Result<ResidentMatrix> create_view(DType dtype, std::size_t rows, std::size_t cols, std::span<const std::byte> data);

    ResidentMatrix(ResidentMatrix &&) noexcept;
    ResidentMatrix &operator=(ResidentMatrix &&) noexcept;
    ResidentMatrix(const ResidentMatrix &) = delete;
    ResidentMatrix &operator=(const ResidentMatrix &) = delete;
    ~ResidentMatrix();

    /** @brief Tipo dos elementos. @return O tipo dado na criação. */
    DType dtype() const noexcept;
    /** @brief Linhas (o `k` da multiplicação). @return Maior que zero. */
    std::size_t rows() const noexcept;
    /** @brief Colunas (o `n` da multiplicação). @return Maior que zero. */
    std::size_t cols() const noexcept;
    /** @brief Tamanho dos dados, em bytes. @return `rows*cols*dtype_size(dtype)`. */
    std::size_t size_bytes() const noexcept;

    /**
     * @brief Quantas vezes os dados foram enviados a um dispositivo desde a criação.
     * @return Todo envio feito, inclusive um que tenha sido redundante. No uso normal dá um por dispositivo que já a
     *         usou (e mais um a cada reenvio depois de ::roda::ResidentMatrix::release); não cresce quando uma conta
     *         reaproveita o que já está no dispositivo. É o que os testes conferem.
     */
    uint64_t uploads() const;

    /** @brief Em quais dispositivos a matriz está agora. @return Os ids, em ordem alfabética; vazio antes da primeira conta. */
    std::vector<std::string> resident_on() const;

    /**
     * @brief Solta as cópias nos dispositivos (devolve o orçamento deles); a cópia no host fica.
     * @details A próxima conta sobe os dados de novo. Chame antes de destruir o registro ou de um novo `probe()`.
     */
    void release() noexcept;

    struct State; /**< O estado por trás da matriz (definido em `matmul.cpp`). */

private:
    /** @brief A conta lê o estado (a cópia no host e os buffers por dispositivo). */
    friend Result<std::vector<MatmulShare>> matmul(Runtime &rt, const Registry &reg, std::size_t m, std::span<const std::byte> a,
                                                   const ResidentMatrix &b, std::span<std::byte> c, const MatmulOptions &opt);

    /** @brief Valida e monta a matriz de `create` (`copy` true) ou de `create_view` (false). */
    static Result<ResidentMatrix> make_matrix(DType dtype, std::size_t rows, std::size_t cols, std::span<const std::byte> data, bool copy);

    /** @brief Recebe o estado já montado. @param s O estado; não pode ser NULL. */
    explicit ResidentMatrix(std::unique_ptr<State> s) noexcept;

    std::unique_ptr<State> s_; /**< Estado; NULL só numa matriz de onde se moveu. */
};

/**
 * @brief Calcula `C = A·B` com B residente (D-033): B só sobe a um dispositivo na primeira vez que ele a usa.
 * @param rt Runtime que executa. @param reg Registro dos dispositivos de `rt`.
 * @param m Linhas de A e de C (> 0).
 * @param a A: `m*b.rows()` elementos do tipo de `b`, em bytes, em ordem de linhas.
 * @param b A matriz residente; dá o tipo, `k` (linhas) e `n` (colunas). Tem de viver até a função voltar.
 * @param c Saída C: `m*b.cols()` elementos; não pode sobrepor `a`. Em caso de erro, o conteúdo é indefinido.
 * @param opt Opções, como em ::roda::matmul.
 * @return O que cada dispositivo fez; os erros de ::roda::matmul, e `invalid_argument` com uma matriz de onde se moveu.
 *         Um dispositivo sem memória para B falha o bloco com `out_of_memory` e o bloco vai a outro (as tentativas de `opt`).
 */
Result<std::vector<MatmulShare>> matmul(Runtime &rt, const Registry &reg, std::size_t m, std::span<const std::byte> a,
                                        const ResidentMatrix &b, std::span<std::byte> c, const MatmulOptions &opt = {});

/**
 * @brief Como ::roda::batch_matmul, em qualquer tipo de dado (D-026), com A, B e C em bytes.
 * @param rt Runtime. @param reg Registro. @param dtype Tipo dos elementos. @param count Matrizes no lote (1 a
 *        ::roda::kMaxMatmulPieces). @param m Linhas. @param n Colunas. @param k Dimensão interna.
 * @param a `count*m*k` elementos. @param b `count*k*n` elementos. @param c `count*m*n` elementos.
 * @param opt Opções (`parts` é ignorado).
 * @return O que cada dispositivo fez; erros como em ::roda::batch_matmul e ::roda::matmul (tipo).
 */
Result<std::vector<MatmulShare>> batch_matmul(Runtime &rt, const Registry &reg, DType dtype, std::size_t count, std::size_t m,
                                              std::size_t n, std::size_t k, std::span<const std::byte> a,
                                              std::span<const std::byte> b, std::span<std::byte> c,
                                              const MatmulOptions &opt = {});

/**
 * @brief Calcula `count` multiplicações independentes `C[i] = A[i]·B[i]`, uma tarefa por matriz.
 * @param rt Runtime que executa.
 * @param reg Registro dos dispositivos de `rt`.
 * @param count Matrizes no lote (1 a ::roda::kMaxMatmulPieces).
 * @param m Linhas de cada A[i] e C[i] (> 0).
 * @param n Colunas de cada B[i] e C[i] (> 0).
 * @param k Colunas de cada A[i] e linhas de cada B[i] (> 0); `m*n*k` não pode passar de ::roda::kMaxGemmMacs.
 * @param a `count*m*k` floats: as A[i] em sequência.
 * @param b `count*k*n` floats: as B[i] em sequência.
 * @param c Saída, `count*m*n` floats: as C[i] em sequência.
 * @param opt Opções (`parts` é ignorado).
 * @return O que cada dispositivo fez; erros como em ::roda::matmul.
 */
Result<std::vector<MatmulShare>> batch_matmul(Runtime &rt, const Registry &reg, std::size_t count, std::size_t m,
                                              std::size_t n, std::size_t k, std::span<const float> a,
                                              std::span<const float> b, std::span<float> c,
                                              const MatmulOptions &opt = {});

} // namespace roda
