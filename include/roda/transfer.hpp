/**
 * @file transfer.hpp
 * @brief Cópia entre buffers de dispositivos quaisquer (o `transfer-manager` do plano).
 * @details No mesmo dispositivo, vira ::roda::Device::copy (sem passar pelo host). Entre
 * dispositivos diferentes, passa por um buffer do host em pedaços de `chunk_bytes`: lê um
 * pedaço da origem e escreve no destino. Não há cópia direta GPU↔GPU (P2P) entre AMD e NVIDIA;
 * pelo host é o único caminho garantido e é o que se mede aqui.
 */
#pragma once

#include "roda/device.hpp"

#include <cstddef>
#include <cstdint>

namespace roda {

/** @brief Pedaço padrão da cópia pelo host, em bytes (8 MiB): grande o bastante para o barramento, pequeno para a RAM. */
inline constexpr std::size_t kDefaultTransferChunkBytes = 8u << 20;

/** @brief Medidas de uma transferência. */
struct TransferStats {
    uint64_t bytes = 0;      /**< Bytes copiados. */
    double ms = 0.0;         /**< Tempo total no host, em milissegundos. */
    bool via_host = false;   /**< true se passou pelo host (dispositivos diferentes). */
    uint32_t chunks = 0;     /**< Pedaços usados (1 no mesmo dispositivo). */
};

/**
 * @brief Copia `bytes` de `src` (a partir de `src_offset`) para `dst` (a partir de `dst_offset`).
 * @param src Origem, de qualquer dispositivo.
 * @param src_offset Início na origem, em bytes.
 * @param dst Destino, de qualquer dispositivo (pode ser o mesmo de `src`).
 * @param dst_offset Início no destino, em bytes.
 * @param bytes Quantidade; 0 é sucesso sem fazer nada.
 * @param chunk_bytes Pedaço da cópia pelo host, em bytes; 0 dá ::roda::Errc::invalid_argument.
 * @return As medidas, ou o erro do lado que falhou (a mensagem diz qual). Intervalos são
 *         conferidos **antes** de copiar qualquer byte: erro de intervalo não deixa cópia pela metade.
 *         Erro de dispositivo no meio deixa o destino parcialmente escrito.
 */
Result<TransferStats> transfer(const Buffer &src, std::size_t src_offset, Buffer &dst, std::size_t dst_offset,
                               std::size_t bytes, std::size_t chunk_bytes = kDefaultTransferChunkBytes);

} // namespace roda
