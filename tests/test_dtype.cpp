/**
 * @file test_dtype.cpp
 * @brief Conversões de meia precisão (::roda::half_to_float, ::roda::float_to_half, bf16) contra um oráculo independente.
 * @details O oráculo NÃO usa o código testado: monta a tabela dos valores representáveis (calculados com `ldexp` em double) e
 * acha o vizinho mais próximo por busca binária, com empate no par. Entradas: todos os 65536 padrões de bits (ida e volta),
 * todos os pontos médios entre valores vizinhos (onde mora o empate) mais e menos 1 ulp de float, valores especiais e
 * milhões de floats pseudo-aleatórios.
 */
#include "check.hpp"

#include "roda/dtype.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace {

using roda::DType;

/** @brief Floats pseudo-aleatórios testados por tipo (milhões; semente fixa, o teste é determinístico). */
constexpr uint32_t kRandomFloats = 2000000;

/** @brief Valor de um fp16 não negativo finito, calculado só com `ldexp` (independe de ::roda::half_to_float). */
double half_value(uint32_t bits) {
    const uint32_t exp = bits >> 10, man = bits & 0x3FFu;
    return exp == 0 ? std::ldexp(static_cast<double>(man), -24) : std::ldexp(1.0 + man / 1024.0, static_cast<int>(exp) - 15);
}

/** @brief Valor de um bf16 não negativo finito, calculado só com `ldexp`. */
double bf16_value(uint32_t bits) {
    const uint32_t exp = bits >> 7, man = bits & 0x7Fu;
    return exp == 0 ? std::ldexp(static_cast<double>(man), -133) : std::ldexp(1.0 + man / 128.0, static_cast<int>(exp) - 127);
}

/** @brief Tabela ascendente de valores representáveis; o último é o "próximo" depois do maior finito (o infinito). */
struct Table {
    std::vector<double> value; /**< Valor do padrão de bits de mesmo índice (índice = bits, sem o sinal). */
};

/** @brief Tabela do fp16: 0x0000 a 0x7BFF e, como proxy do infinito, 2^16 em 0x7C00. */
Table make_half_table() {
    Table t;
    for (uint32_t b = 0; b <= 0x7BFFu; ++b)
        t.value.push_back(half_value(b));
    t.value.push_back(65536.0); // 0x7C00: o ponto médio com 65504 é 65520, e o empate vai para o par (0x7C00)
    return t;
}

/** @brief Tabela do bf16: 0x0000 a 0x7F7F e 2^128 em 0x7F80. */
Table make_bf16_table() {
    Table t;
    for (uint32_t b = 0; b <= 0x7F7Fu; ++b)
        t.value.push_back(bf16_value(b));
    t.value.push_back(std::ldexp(1.0, 128));
    return t;
}

/**
 * @brief O padrão de 16 bits (sem o sinal) mais próximo de `d`, com empate no par.
 * @param t A tabela do tipo. @param d Valor não negativo e finito.
 * @return Os bits.
 */
uint32_t oracle_bits(const Table &t, double d) {
    if (d >= t.value.back())
        return static_cast<uint32_t>(t.value.size() - 1);
    const auto hi = std::upper_bound(t.value.begin(), t.value.end(), d);
    const uint32_t hi_i = static_cast<uint32_t>(hi - t.value.begin());
    const uint32_t lo_i = hi_i - 1;
    const double dl = d - t.value[lo_i], dh = t.value[hi_i] - d;
    if (dl < dh)
        return lo_i;
    if (dh < dl)
        return hi_i;
    return (lo_i & 1u) == 0 ? lo_i : hi_i;
}

/** @brief Confere uma conversão float -> 16 bits contra o oráculo, para `f` e `-f`. @return true se igual. */
template <class Conv>
bool check_one(const Table &t, Conv conv, uint16_t sign_bit, float f) {
    if (std::isnan(f) || std::isinf(f))
        return true; // tratados à parte
    const uint16_t want_pos = static_cast<uint16_t>(oracle_bits(t, std::fabs(static_cast<double>(f))));
    const uint16_t got = conv(f);
    const uint16_t want = std::signbit(f) ? static_cast<uint16_t>(want_pos | sign_bit) : want_pos;
    if (got != want) {
        std::fprintf(stderr, "  float %.9g (bits 0x%08x): obtido 0x%04x, esperado 0x%04x\n", static_cast<double>(f),
                     std::bit_cast<uint32_t>(f), got, want);
        return false;
    }
    return true;
}

/** @brief Pontos médios entre vizinhos, e 1 ulp de float para cada lado, mais os próprios valores. */
template <class Conv>
void check_ties(const Table &t, Conv conv, uint16_t sign_bit) {
    std::size_t bad = 0;
    for (std::size_t i = 0; i + 1 < t.value.size(); ++i) {
        const double mid = (t.value[i] + t.value[i + 1]) / 2.0;
        const float m = static_cast<float>(mid);
        CHECK(static_cast<double>(m) == mid); // o ponto médio cabe em float32, senão o teste não testaria o empate
        for (float f : {m, std::nextafterf(m, 0.0f), std::nextafterf(m, FLT_MAX), static_cast<float>(t.value[i])}) {
            bad += check_one(t, conv, sign_bit, f) ? 0 : 1;
            bad += check_one(t, conv, sign_bit, -f) ? 0 : 1;
        }
        if (bad > 10)
            break;
    }
    CHECK(bad == 0);
}

/** @brief Floats com padrões de bits pseudo-aleatórios (qualquer expoente: pega estouro, subnormal e zero). */
template <class Conv>
void check_random(const Table &t, Conv conv, uint16_t sign_bit) {
    uint32_t x = 0x9E3779B9u;
    std::size_t bad = 0;
    for (uint32_t i = 0; i < kRandomFloats && bad <= 10; ++i) {
        x = x * 1664525u + 1013904223u;
        // Mistura: metade dos casos cai perto do intervalo útil do tipo (expoentes pequenos), onde as decisões difíceis moram.
        const uint32_t y = (i & 1u) ? x : ((x & 0x807FFFFFu) | (((x >> 23) % 60u + 100u) << 23));
        bad += check_one(t, conv, sign_bit, std::bit_cast<float>(y)) ? 0 : 1;
    }
    CHECK(bad == 0);
}

/** @brief fp16: ida e volta de todos os 65536 padrões, conversão exata contra `ldexp`, e arredondamento contra o oráculo. */
void test_half() {
    for (uint32_t h = 0; h <= 0xFFFFu; ++h) {
        const float f = roda::half_to_float(static_cast<uint16_t>(h));
        const uint32_t exp = (h >> 10) & 0x1Fu, man = h & 0x3FFu;
        if (exp == 0x1Fu) {
            if (man == 0) {
                CHECK(std::isinf(f) && std::signbit(f) == ((h & 0x8000u) != 0));
                CHECK(roda::float_to_half(f) == h);
            } else {
                CHECK(std::isnan(f) && std::signbit(f) == ((h & 0x8000u) != 0));
                const uint16_t back = roda::float_to_half(f);
                CHECK((back & 0x7C00u) == 0x7C00u && (back & 0x3FFu) != 0 && (back & 0x8000u) == (h & 0x8000u));
            }
            continue;
        }
        const double want = (h & 0x8000u) ? -half_value(h & 0x7FFFu) : half_value(h & 0x7FFFu);
        CHECK(static_cast<double>(f) == want);
        if (static_cast<double>(f) != want)
            std::fprintf(stderr, "  half 0x%04x: obtido %.9g, esperado %.9g\n", h, static_cast<double>(f), want);
        CHECK(roda::float_to_half(f) == h); // ida e volta
    }
    CHECK(std::signbit(roda::half_to_float(0x8000u)) && roda::half_to_float(0x8000u) == 0.0f); // -0
    CHECK(roda::float_to_half(-0.0f) == 0x8000u);
    const Table t = make_half_table();
    const auto conv = [](float f) { return roda::float_to_half(f); };
    check_ties(t, conv, 0x8000u);
    check_random(t, conv, 0x8000u);
    // Especiais.
    CHECK(roda::float_to_half(std::numeric_limits<float>::infinity()) == 0x7C00u);
    CHECK(roda::float_to_half(-std::numeric_limits<float>::infinity()) == 0xFC00u);
    const uint16_t nan = roda::float_to_half(std::numeric_limits<float>::quiet_NaN());
    CHECK((nan & 0x7C00u) == 0x7C00u && (nan & 0x3FFu) != 0);
    // NaN com a carga só nos 13 bits que o fp16 corta: cortar viraria infinito. Tem de continuar NaN, com o sinal.
    for (uint32_t bits : {0x7F800001u, 0xFF800001u, 0x7F801FFFu}) {
        const uint16_t n = roda::float_to_half(std::bit_cast<float>(bits));
        CHECK((n & 0x7C00u) == 0x7C00u && (n & 0x3FFu) != 0 && (n & 0x8000u) == ((bits >> 16) & 0x8000u));
    }
    CHECK(roda::float_to_half(65504.0f) == 0x7BFFu && roda::float_to_half(65519.0f) == 0x7BFFu);
    CHECK(roda::float_to_half(65520.0f) == 0x7C00u); // o empate vai para o par: infinito
    CHECK(roda::float_to_half(FLT_MAX) == 0x7C00u);
}

/** @brief bf16: o mesmo para o bfloat16. */
void test_bf16() {
    for (uint32_t b = 0; b <= 0xFFFFu; ++b) {
        const float f = roda::bf16_to_float(static_cast<uint16_t>(b));
        const uint32_t exp = (b >> 7) & 0xFFu, man = b & 0x7Fu;
        if (exp == 0xFFu) {
            if (man == 0) {
                CHECK(std::isinf(f) && roda::float_to_bf16(f) == b);
            } else {
                CHECK(std::isnan(f));
                const uint16_t back = roda::float_to_bf16(f);
                CHECK((back & 0x7F80u) == 0x7F80u && (back & 0x7Fu) != 0 && (back & 0x8000u) == (b & 0x8000u));
            }
            continue;
        }
        const double want = (b & 0x8000u) ? -bf16_value(b & 0x7FFFu) : bf16_value(b & 0x7FFFu);
        CHECK(static_cast<double>(f) == want);
        CHECK(roda::float_to_bf16(f) == b);
    }
    const Table t = make_bf16_table();
    const auto conv = [](float f) { return roda::float_to_bf16(f); };
    check_ties(t, conv, 0x8000u);
    check_random(t, conv, 0x8000u);
    CHECK(roda::float_to_bf16(std::numeric_limits<float>::infinity()) == 0x7F80u);
    // NaN com carga só nos 16 bits baixos: cortar viraria infinito. Tem de continuar NaN.
    const uint16_t nan = roda::float_to_bf16(std::bit_cast<float>(0x7F800001u));
    CHECK((nan & 0x7F80u) == 0x7F80u && (nan & 0x7Fu) != 0);
    CHECK(roda::float_to_bf16(FLT_MAX) == 0x7F80u); // acima do ponto médio com o maior bf16: infinito
}

/** @brief Tamanhos, nomes e o que é um tipo conhecido. */
void test_names() {
    CHECK(roda::dtype_size(DType::f32) == 4 && roda::dtype_size(DType::f16) == 2 && roda::dtype_size(DType::bf16) == 2);
    CHECK(roda::dtype_name(DType::f16) == "float16" && roda::dtype_name(DType::bf16) == "bfloat16" &&
          roda::dtype_name(DType::f32) == "float32");
    CHECK(roda::dtype_known(0) && roda::dtype_known(1) && roda::dtype_known(2) && !roda::dtype_known(3) && !roda::dtype_known(255));
    CHECK(static_cast<int>(DType::f32) == 0 && static_cast<int>(DType::f16) == 1 && static_cast<int>(DType::bf16) == 2);
    CHECK(roda::half_bits_to_float(DType::f16, 0x3C00) == 1.0f && roda::half_bits_to_float(DType::bf16, 0x3F80) == 1.0f);
    CHECK(roda::float_to_half_bits(DType::f16, 1.0f) == 0x3C00 && roda::float_to_half_bits(DType::bf16, 1.0f) == 0x3F80);
}

} // namespace

/** @brief Ponto de entrada. @return 0 se tudo passou; 1 se algum CHECK falhou. */
int main() {
    test_names();
    test_half();
    test_bf16();
    return roda_test::finish("dtype");
}
