/**
 * @file measure.hpp
 * @brief Medição curta de um dispositivo (D-042): velocidade num GEMM e banda de escrita da RAM no dispositivo.
 * @details Usada pelo `roda plan --measure` (nesta máquina) e pelo servidor (`MsgType::measure_device`), para o plano enxergar a banda do dispositivo **na máquina que o tem**.
 * Faz alocações pequenas (até 64 MiB e três matrizes de 4 MiB) e as libera; o que falhar fica "não medido" (0), sem erro.
 */
#pragma once

#include "roda/device.hpp"

#include <cstddef>
#include <cstdint>

namespace roda {

/** @brief Bytes de cada escrita da medição de banda (64 MiB), limitados a 1/8 do orçamento do dispositivo. */
inline constexpr std::size_t kMeasureBytes = std::size_t{64} << 20;

/** @brief Menor buffer que ainda dá uma medição de banda com sentido (1 MiB); abaixo disso a banda fica "não medida". */
inline constexpr std::size_t kMeasureMinBytes = std::size_t{1} << 20;

/** @brief Execuções medidas de cada teste (3), depois de uma de aquecimento; vale a mediana. */
inline constexpr unsigned kMeasureRuns = 3;

/** @brief Dimensão do GEMM da medição de velocidade (1024: 1024^3 = ::roda::kMaxGemmMacs, o maior que o dispositivo aceita). */
inline constexpr std::size_t kMeasureGemmDim = 1024;

/** @brief Menor dimensão do GEMM da medição aceita por `RODA_MEASURE_GEMM_DIM` (16). */
inline constexpr std::size_t kMeasureMinGemmDim = 16;

/**
 * @brief A dimensão do GEMM que ::roda::measure_device usa: ::roda::kMeasureGemmDim, a menos que a variável de ambiente `RODA_MEASURE_GEMM_DIM` traga um inteiro de ::roda::kMeasureMinGemmDim a ::roda::kMeasureGemmDim.
 * @details **Só para testes:** com um GEMM pequeno a medição acaba em milissegundos mesmo sob ASan/TSan (sem otimização), mas o **GFLOP/s sai sem sentido** (a conta é curta demais, dominada pelo custo fixo). Um valor ruim (texto, zero, fora da faixa) é ignorado e vale o padrão.
 * @return A dimensão, de ::roda::kMeasureMinGemmDim a ::roda::kMeasureGemmDim.
 */
std::size_t measure_gemm_dim() noexcept;

/** @brief Padrão de 32 bits do float 1.0f, para encher as matrizes sem NaN nem denormal. */
inline constexpr uint32_t kOnePattern = 0x3f800000u;

/** @brief O que se mediu de um dispositivo; 0 = não medido. */
struct DeviceMeasure {
    double gflops = 0;           /**< GFLOP/s de um GEMM float32 1024^3 (mediana de ::kMeasureRuns). */
    double h2d_bytes_per_s = 0;  /**< Bytes por segundo de escrever da RAM no dispositivo (mediana de ::kMeasureRuns). */
};

/**
 * @brief Mede um dispositivo com uma escrita grande e um GEMM; o que falhar fica "não medido" (0), sem derrubar o chamador.
 * @param d Dispositivo (com probe).
 * @return As medidas.
 */
DeviceMeasure measure_device(Device &d);

} // namespace roda
