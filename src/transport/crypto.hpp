/**
 * @file crypto.hpp
 * @brief SHA-256 (FIPS 180-4), HMAC-SHA256 (RFC 2104), comparação em tempo constante e bytes
 * aleatórios do sistema. Uso interno do transporte (D-009).
 * @details Conferido com os vetores do NIST (SHA-256) e da RFC 4231 (HMAC) no teste `transport`.
 * Não é biblioteca de criptografia geral: só o que o aperto de mão e a integridade precisam.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace roda::transport {

/** @brief Resumo SHA-256 ou etiqueta HMAC-SHA256: 32 bytes. */
using Digest = std::array<uint8_t, 32>;

/** @brief SHA-256 incremental. Uso: update... e final (uma vez). */
class Sha256 {
public:
    Sha256();
    /** @brief Acrescenta bytes. @param data Os bytes (vazio é aceito). */
    void update(std::span<const uint8_t> data);
    /** @brief Termina e devolve o resumo; o objeto não deve ser usado depois. @return 32 bytes. */
    Digest final();

private:
    /**
     * @brief Processa blocos inteiros de 64 bytes, pelas instruções SHA-NI quando a CPU as tem e o teste não as desligou.
     * @param blocks Início dos blocos (nunca NULL). @param count Quantos blocos (1 ou mais).
     */
    void compress_blocks(const uint8_t *blocks, std::size_t count);

    uint32_t h_[8];          /**< Estado. */
    uint8_t buf_[64];        /**< Bloco parcial. */
    std::size_t buf_len_;    /**< Bytes em buf_ (0 a 63). */
    uint64_t total_;         /**< Bytes processados ao todo. */
};

/**
 * @brief Diz se este processador tem as instruções SHA (x86-64, CPUID folha 7, EBX bit 29) e a build as usa.
 * @return true se o SHA-256 pode usar SHA-NI; false em outras arquiteturas ou CPUs sem a extensão.
 */
bool sha_ni_supported() noexcept;

/**
 * @brief Liga ou desliga o uso de SHA-NI no processo todo (padrão: ligado onde há). Existe para o teste conferir os dois
 * caminhos com os mesmos vetores; o resultado é o mesmo nos dois.
 * @param enabled false força o caminho portátil; true volta ao automático (SHA-NI só se `sha_ni_supported()`).
 */
void set_sha_ni_enabled(bool enabled) noexcept;

/** @brief HMAC-SHA256 incremental com a chave dada na construção. */
class HmacSha256 {
public:
    /** @brief Prepara com a chave. @param key Qualquer tamanho (maior que 64 bytes é resumida antes). */
    explicit HmacSha256(std::span<const uint8_t> key);
    /** @brief Acrescenta bytes. @param data Os bytes. */
    void update(std::span<const uint8_t> data);
    /** @brief Termina. @return A etiqueta. */
    Digest final();

private:
    Sha256 inner_;            /**< Hash interno, já com a chave XOR ipad. */
    uint8_t okey_[64];        /**< Chave XOR opad, para o hash externo. */
};

/** @brief SHA-256 de uma vez. @param data Os bytes. @return O resumo. */
Digest sha256(std::span<const uint8_t> data);

/** @brief HMAC-SHA256 de uma vez. @param key Chave. @param data Mensagem. @return A etiqueta. */
Digest hmac_sha256(std::span<const uint8_t> key, std::span<const uint8_t> data);

/**
 * @brief Compara sem vazar pelo tempo onde está a primeira diferença.
 * @param a Um. @param b Outro.
 * @return true se iguais (tamanhos diferentes = false).
 */
bool equal_constant_time(std::span<const uint8_t> a, std::span<const uint8_t> b) noexcept;

/**
 * @brief Enche com bytes aleatórios do sistema (getrandom ou /dev/urandom; no Windows, BCryptGenRandom).
 * @param out Destino.
 * @return false se o sistema não forneceu (o chamador deve abortar a operação).
 */
bool random_bytes(std::span<uint8_t> out) noexcept;

} // namespace roda::transport
