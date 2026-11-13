/**
 * @file matmul.hpp
 * @brief Multiplicação de matrizes densa distribuída entre os dispositivos do runtime (D-021).
 * @details `C = A·B` em float32, matrizes em ordem de linhas (row-major). A multiplicação é cortada em
 * **blocos de linhas de A**; cada bloco vira uma tarefa da fila compartilhada do ::roda::Runtime, de modo que
 * o dispositivo mais rápido puxa mais blocos (D-008). `B` sobe uma vez por dispositivo por chamada. É a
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
#include <span>
#include <string>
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
