/**
 * @file dtype.hpp
 * @brief Tipos de dado dos buffers (float32, float16, bfloat16) e as conversões entre eles (D-026).
 * @details Os buffers do RODA são bytes; o tipo diz como a operação os lê. fp16 é o IEEE 754 binary16 (1 bit de sinal,
 * 5 de expoente, 10 de mantissa); bf16 é o bfloat16 (8 de expoente como o float32, 7 de mantissa). As conversões para
 * 16 bits arredondam ao mais próximo, com empate no par; NaN continua NaN (o bit "quieto" é ligado); o que passa do maior
 * valor vira infinito. São a referência da CPU de referência e dos testes; o shader do Vulkan faz o equivalente.
 */
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace roda {

/**
 * @brief Tipo de elemento de uma matriz. Os valores numéricos fazem parte da API em C (`roda_dtype`) e do protocolo de
 * rede: não mudam nem são reaproveitados.
 */
enum class DType : uint8_t {
    f32 = 0,  /**< float de 32 bits (IEEE 754 binary32). */
    f16 = 1,  /**< meia precisão IEEE 754 binary16. */
    bf16 = 2, /**< bfloat16: os 16 bits de cima de um float32, arredondados. */
};

/** @brief Quantos tipos existem (o maior valor de ::roda::DType mais um). */
inline constexpr uint8_t kDTypeCount = 3;

/**
 * @brief Diz se um byte é um ::roda::DType conhecido.
 * @param v Valor lido da rede ou da API em C.
 * @return true se é 0, 1 ou 2.
 */
inline constexpr bool dtype_known(uint8_t v) noexcept {
    return v < kDTypeCount;
}

/**
 * @brief Bytes de um elemento.
 * @param t O tipo.
 * @return 4 para f32; 2 para f16 e bf16.
 */
inline constexpr std::size_t dtype_size(DType t) noexcept {
    return t == DType::f32 ? 4 : 2;
}

/**
 * @brief Nome para mensagens e para o Python.
 * @param t O tipo.
 * @return "float32", "float16" ou "bfloat16".
 */
inline constexpr std::string_view dtype_name(DType t) noexcept {
    switch (t) {
    case DType::f32: return "float32";
    case DType::f16: return "float16";
    case DType::bf16: return "bfloat16";
    }
    return "unknown";
}

/**
 * @brief Converte binary16 em float32 (exato: todo fp16 cabe em float32).
 * @param h Os 16 bits.
 * @return O valor; subnormais são normalizados; infinito e NaN são preservados (a carga do NaN também).
 */
inline float half_to_float(uint16_t h) noexcept {
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    const uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t man = h & 0x3FFu;
    uint32_t bits;
    if (exp == 0x1Fu) {
        bits = sign | 0x7F800000u | (man << 13); // infinito ou NaN
    } else if (exp != 0) {
        bits = sign | ((exp + 112u) << 23) | (man << 13); // normal: reajusta o viés do expoente (15 -> 127)
    } else if (man == 0) {
        bits = sign; // zero com sinal
    } else {
        // Subnormal: valor = man * 2^-24. Com p a posição do bit mais alto de man (0 a 9), vira 1,xxx * 2^(p-24).
        const int p = 31 - std::countl_zero(man);
        bits = sign | (static_cast<uint32_t>(p + 103) << 23) | ((man << (23 - p)) & 0x7FFFFFu);
    }
    return std::bit_cast<float>(bits);
}

/**
 * @brief Converte float32 em binary16, arredondando ao mais próximo (empate no par).
 * @param f O valor.
 * @return Os 16 bits. Passa de 65504 (a partir de 65520, o ponto do empate) vira infinito; abaixo da metade do menor
 *         subnormal (2^-25) vira zero com o sinal; NaN vira NaN quieto.
 */
inline uint16_t float_to_half(float f) noexcept {
    const uint32_t x = std::bit_cast<uint32_t>(f);
    const uint32_t sign = (x >> 16) & 0x8000u;
    const uint32_t mag = x & 0x7FFFFFFFu;
    if (mag > 0x7F800000u)
        return static_cast<uint16_t>(sign | 0x7E00u | ((mag >> 13) & 0x3FFu)); // NaN: quieto, com o que der da carga
    if (mag >= 0x477FF000u)
        return static_cast<uint16_t>(sign | 0x7C00u); // infinito, ou finito que arredonda para infinito
    if (mag >= 0x38800000u) { // normal em fp16 (>= 2^-14)
        uint32_t h = (((mag >> 23) - 112u) << 10) | ((mag >> 13) & 0x3FFu);
        const uint32_t rest = mag & 0x1FFFu; // os 13 bits que saem
        if (rest > 0x1000u || (rest == 0x1000u && (h & 1u)))
            ++h; // o vai-um pode subir o expoente (e chegar ao infinito: certo)
        return static_cast<uint16_t>(sign | h);
    }
    if (mag <= 0x33000000u)
        return static_cast<uint16_t>(sign); // até 2^-25 (inclusive, o empate vai para o par: zero)
    // Subnormal: unidade 2^-24. O valor em unidades é man24 * 2^(e+1), com e o expoente sem viés; desloca r bits à direita.
    const uint32_t man24 = (mag & 0x7FFFFFu) | 0x800000u;
    const uint32_t r = 126u - (mag >> 23); // 14 a 24
    uint32_t h = man24 >> r;
    const uint32_t rest = man24 & ((1u << r) - 1u);
    const uint32_t half = 1u << (r - 1u);
    if (rest > half || (rest == half && (h & 1u)))
        ++h;
    return static_cast<uint16_t>(sign | h);
}

/**
 * @brief Converte bfloat16 em float32 (exato).
 * @param b Os 16 bits.
 * @return O float32 com esses bits em cima e zeros embaixo.
 */
inline float bf16_to_float(uint16_t b) noexcept {
    return std::bit_cast<float>(static_cast<uint32_t>(b) << 16);
}

/**
 * @brief Converte float32 em bfloat16, arredondando ao mais próximo (empate no par).
 * @param f O valor.
 * @return Os 16 bits. Passar do maior valor finito vira infinito; NaN vira NaN quieto (sem virar infinito).
 */
inline uint16_t float_to_bf16(float f) noexcept {
    const uint32_t x = std::bit_cast<uint32_t>(f);
    if ((x & 0x7FFFFFFFu) > 0x7F800000u)
        return static_cast<uint16_t>((x >> 16) | 0x0040u); // NaN: liga o bit quieto para a carga cortada não zerar
    return static_cast<uint16_t>((x + 0x7FFFu + ((x >> 16) & 1u)) >> 16);
}

/**
 * @brief Lê um elemento de 16 bits como float32.
 * @param t ::roda::DType::f16 ou ::roda::DType::bf16 (outro valor é tratado como bf16).
 * @param bits Os 16 bits.
 * @return O valor.
 */
inline float half_bits_to_float(DType t, uint16_t bits) noexcept {
    return t == DType::f16 ? half_to_float(bits) : bf16_to_float(bits);
}

/**
 * @brief Arredonda um float32 para 16 bits no tipo pedido.
 * @param t ::roda::DType::f16 ou ::roda::DType::bf16 (outro valor é tratado como bf16).
 * @param f O valor.
 * @return Os 16 bits.
 */
inline uint16_t float_to_half_bits(DType t, float f) noexcept {
    return t == DType::f16 ? float_to_half(f) : float_to_bf16(f);
}

} // namespace roda
