/**
 * @file disk.hpp
 * @brief Medição da velocidade de leitura sequencial de um arquivo (D-042): o que limita trazer pesos de um modelo maior que a RAM.
 * @details Camada de plataforma (o que muda por sistema mora em `src/memory/disk.cpp`). Lê janelas de um arquivo com `pread` e mede bytes por segundo.
 * **O cache do sistema é o inimigo da medida:** a segunda leitura de um arquivo sai da RAM, e o número seria o da RAM, não o do disco. Por isso, antes de cada
 * janela, o arquivo é solto do cache com `posix_fadvise(POSIX_FADV_DONTNEED)` e as janelas ficam em regiões diferentes do arquivo. Isso é **melhor esforço**: não
 * garante (outro processo com o arquivo mapeado, ou um sistema de arquivos que ignora a dica, deixam a leitura vir do cache), e o número pode sair **otimista**.
 * Sem permissão especial; nada é escrito. No Windows lê **sem o cache do sistema** (`FILE_FLAG_NO_BUFFERING`, com buffer, deslocamento e tamanho alinhados a 4096 bytes), que é o equivalente do `posix_fadvise`; **compilado com MinGW, mas ainda não rodado no Windows** (D-049).
 */
#pragma once

#include "roda/status.hpp"

#include <cstdint>
#include <string>

namespace roda {

/** @brief Tamanho de cada janela lida, em bytes (128 MiB). */
inline constexpr uint64_t kDiskWindowBytes = 128ull << 20;

/** @brief Quantas janelas, no máximo, em regiões diferentes do arquivo (3); vale a mediana. */
inline constexpr unsigned kDiskMaxWindows = 3;

/** @brief Tamanho de cada leitura (`pread`), em bytes (4 MiB). */
inline constexpr uint64_t kDiskBlockBytes = 4ull << 20;

/** @brief Resultado de uma medição de leitura. */
struct DiskRead {
    double bytes_per_s = 0;     /**< Mediana da velocidade das janelas, em bytes por segundo. */
    uint64_t bytes_read = 0;    /**< Bytes lidos ao todo, em todas as janelas. */
    unsigned windows = 0;       /**< Janelas medidas (1 a ::kDiskMaxWindows). */
};

/**
 * @brief Mede a leitura sequencial de um arquivo comum.
 * @details Lê até ::kDiskMaxWindows janelas de até ::kDiskWindowBytes, cada uma no início de uma fatia diferente e **sem sobreposição** (nenhum byte é lido duas vezes); um arquivo de uma janela só
 * é lido inteiro. É só leitura.
 * @param path Caminho de um arquivo comum e não vazio (de preferência o próprio modelo, no disco onde ele mora); diretório ou arquivo vazio dá invalid_argument.
 * @param no_follow true: recusa um link simbólico no último componente do caminho (`O_NOFOLLOW`); o servidor usa isto, para um link plantado na pasta de modelos nunca levar a outro lugar. No Windows, abre o próprio link (`FILE_FLAG_OPEN_REPARSE_POINT`) e o recusa.
 * @return A medição, ou ::roda::Errc::invalid_argument (não é arquivo comum, vazio), ::roda::Errc::unavailable (não abriu ou não leu, ou é link com `no_follow`) ou ::roda::Errc::out_of_memory (sem memória para o buffer), com o motivo em inglês.
 */
Result<DiskRead> measure_disk_read(const std::string &path, bool no_follow = false);

} // namespace roda
