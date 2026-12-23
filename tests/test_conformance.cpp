/**
 * @file test_conformance.cpp
 * @brief Teste de alto nível que roda em **todo** dispositivo que o registro abriu
 * (`cpu:0`, `vulkan:N`...), comparando com a referência calculada no host.
 * @details Uso: `test_conformance [backend]`. Com um backend ("vulkan"), só os
 * dispositivos dele entram, e o teste sai com ::RODA_TEST_SKIP (77) se não houver nenhum:
 * na máquina sem GPU nem driver por software, o CTest mostra "pulado", não "passou".
 * Um backend `unavailable` não falha o teste (a máquina pode não ter a API), mas o
 * motivo é impresso.
 */
#include "check.hpp"
#include "roda/dtype.hpp"
#include "roda/registry.hpp"
#include "roda/transfer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace {

/** @brief Tolerância relativa (0 a 1); a mesma justificativa do `kSelftestRelTol` da CLI. */
constexpr double kRelTol = 1e-6;

/**
 * @brief Compara com tolerância relativa.
 * @param got Valor do dispositivo. @param ref Valor de referência.
 * @return true se perto o bastante (NaN nunca é).
 */
bool close(float got, float ref) {
    const double err = std::fabs(static_cast<double>(got) - ref) / std::max(1.0, std::fabs(static_cast<double>(ref)));
    return err <= kRelTol;
}

/**
 * @brief SAXPY de n elementos num dispositivo, conferido elemento a elemento.
 * @param d O dispositivo. @param n Elementos (>0). @param a Escalar.
 */
void check_saxpy(roda::Device &d, std::size_t n, float a) {
    std::vector<float> x(n), y(n), out(n);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = static_cast<float>(i % 251) * 0.5f - 60.0f;
        y[i] = static_cast<float>((i * 13) % 509) * 0.25f;
    }
    auto bx = d.create_buffer(n * sizeof(float));
    auto by = d.create_buffer(n * sizeof(float));
    CHECK_OK(bx);
    CHECK_OK(by);
    if (!bx.is_ok() || !by.is_ok())
        return;
    CHECK_OK(d.write(*bx.value(), 0, std::as_bytes(std::span(x))));
    CHECK_OK(d.write(*by.value(), 0, std::as_bytes(std::span(y))));
    CHECK_OK(d.saxpy(a, *bx.value(), *by.value(), n));
    CHECK_OK(d.read(*by.value(), 0, std::as_writable_bytes(std::span(out))));
    std::size_t bad = 0;
    for (std::size_t i = 0; i < n; ++i)
        if (!close(out[i], a * x[i] + y[i]))
            ++bad;
    if (bad) {
        std::fprintf(stderr, "  %s: saxpy n=%zu: %zu elemento(s) errados\n", d.info().id.c_str(), n, bad);
        ++g_failures;
    }
}

/** @brief Cria um buffer de floats com os valores dados. @param d Dispositivo. @param v Valores. @return O buffer ou NULL (falha já registrada). */
std::unique_ptr<roda::Buffer> floats_buffer(roda::Device &d, const std::vector<float> &v) {
    auto b = d.create_buffer(std::max<std::size_t>(v.size(), 1) * sizeof(float));
    CHECK_OK(b);
    if (!b.is_ok())
        return nullptr;
    if (!v.empty())
        CHECK_OK(d.write(*b.value(), 0, std::as_bytes(std::span(v))));
    return std::move(b).value();
}

/** @brief Lê n floats de um buffer. @param d Dispositivo. @param b Buffer. @param n Quantos. @return Os valores. */
std::vector<float> read_floats(roda::Device &d, const roda::Buffer &b, std::size_t n) {
    std::vector<float> out(n);
    CHECK_OK(d.read(b, 0, std::as_writable_bytes(std::span(out))));
    return out;
}

/**
 * @brief Soma de n floats conferida contra a soma em double, com tolerância relativa a sum(|x|).
 * @param d Dispositivo. @param n Elementos. @param alias true grava a soma no próprio buffer de x.
 */
void check_reduce(roda::Device &d, std::size_t n, bool alias) {
    std::vector<float> x(n);
    double abs_sum = 0.0, ref = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = static_cast<float>(static_cast<int>(i % 201) - 100) * 0.125f + (i % 7 == 0 ? 0.001f : 0.0f);
        ref += x[i];
        abs_sum += std::fabs(static_cast<double>(x[i]));
    }
    auto bx = floats_buffer(d, x);
    auto bo = alias ? nullptr : floats_buffer(d, {123.0f});
    if (!bx || (!alias && !bo))
        return;
    roda::Buffer &out = alias ? *bx : *bo;
    CHECK_OK(d.reduce_sum(*bx, n, out));
    const float got = read_floats(d, out, 1)[0];
    // Erro permitido: arredondamentos de float acumulados, proporcionais à soma dos módulos (não ao resultado).
    if (!(std::fabs(static_cast<double>(got) - ref) <= 1e-5 * abs_sum + 1e-6)) {
        std::fprintf(stderr, "  %s: reduce_sum n=%zu: got %.9g esperado %.9g (sum|x|=%.6g)\n", d.info().id.c_str(), n,
                     static_cast<double>(got), ref, abs_sum);
        ++g_failures;
    }
}

/**
 * @brief GEMM m x n x k conferido contra a conta em double, elemento a elemento, com tolerância relativa a sum_k |a*b|.
 * @param d Dispositivo. @param m Linhas. @param n Colunas. @param k Dimensão interna (> 0).
 */
void check_gemm(roda::Device &d, std::size_t m, std::size_t n, std::size_t k) {
    std::vector<float> a(m * k), b(k * n);
    for (std::size_t i = 0; i < a.size(); ++i)
        a[i] = static_cast<float>(static_cast<int>((i * 7) % 23) - 11) * 0.25f;
    for (std::size_t i = 0; i < b.size(); ++i)
        b[i] = static_cast<float>(static_cast<int>((i * 5) % 19) - 9) * 0.125f;
    auto ba = floats_buffer(d, a), bb = floats_buffer(d, b), bc = floats_buffer(d, std::vector<float>(m * n, 99.0f));
    if (!ba || !bb || !bc)
        return;
    CHECK_OK(d.gemm(m, n, k, *ba, *bb, *bc));
    const auto c = read_floats(d, *bc, m * n);
    std::size_t bad = 0;
    for (std::size_t i = 0; i < m; ++i)
        for (std::size_t j = 0; j < n; ++j) {
            double ref = 0.0, mag = 0.0;
            for (std::size_t p = 0; p < k; ++p) {
                const double t = static_cast<double>(a[i * k + p]) * static_cast<double>(b[p * n + j]);
                ref += t;
                mag += std::fabs(t);
            }
            // Limite rigoroso de uma soma sequencial de k termos em float (k arredondamentos de 2^-24 cada, com folga de 2x).
            const double rel = std::max(1e-5, 2.0 * static_cast<double>(k) * 5.9604644775390625e-8);
            if (!(std::fabs(static_cast<double>(c[i * n + j]) - ref) <= rel * mag + 1e-6))
                ++bad;
        }
    if (bad) {
        std::fprintf(stderr, "  %s: gemm %zux%zux%zu: %zu elemento(s) errados\n", d.info().id.c_str(), m, n, k, bad);
        ++g_failures;
    }
}

/**
 * @brief Cria um buffer com elementos de 16 bits (fp16 ou bf16) e o preenche.
 * @param d Dispositivo. @param bits Os elementos, já em 16 bits.
 * @return O buffer, ou NULL (com a falha contada) se não deu.
 */
std::unique_ptr<roda::Buffer> half_buffer(roda::Device &d, const std::vector<uint16_t> &bits) {
    auto b = d.create_buffer(bits.size() * sizeof(uint16_t));
    CHECK_OK(b);
    if (!b.is_ok())
        return nullptr;
    CHECK_OK(d.write(*b.value(), 0, std::as_bytes(std::span(bits))));
    return std::move(b).value();
}

/**
 * @brief Lê n elementos de 16 bits de um buffer.
 * @param d Dispositivo. @param b Buffer. @param n Elementos.
 * @return Os bits.
 */
std::vector<uint16_t> read_half(roda::Device &d, const roda::Buffer &b, std::size_t n) {
    std::vector<uint16_t> out(n);
    CHECK_OK(d.read(b, 0, std::as_writable_bytes(std::span(out))));
    return out;
}

/**
 * @brief GEMM em meia precisão (D-026) m x n x k, conferido contra a conta exata em double.
 * @param d Dispositivo. @param t ::roda::DType::f16 ou ::roda::DType::bf16. @param m Linhas. @param n Colunas.
 * @param k Dimensão interna (> 0).
 * @details As entradas são múltiplos pequenos de potências de 2 (exatos nos dois tipos), então as somas em float32 também
 *          são exatas e o resultado esperado é só o arredondamento final de `ref`. O bf16 tem de bater **bit a bit** em
 *          todo dispositivo (o arredondamento é do RODA). O fp16 de uma GPU usa o `packHalf2x16` do driver, que pode
 *          arredondar para zero: aceita-se o vizinho de menor módulo; a CPU de referência tem de bater bit a bit.
 */
void check_gemm_half(roda::Device &d, roda::DType t, std::size_t m, std::size_t n, std::size_t k) {
    std::vector<float> a(m * k), b(k * n);
    std::vector<uint16_t> ab(m * k), bb(k * n);
    for (std::size_t i = 0; i < a.size(); ++i) {
        a[i] = static_cast<float>(static_cast<int>((i * 7) % 23) - 11) * 0.25f;
        ab[i] = roda::float_to_half_bits(t, a[i]);
    }
    for (std::size_t i = 0; i < b.size(); ++i) {
        b[i] = static_cast<float>(static_cast<int>((i * 5) % 19) - 9) * 0.125f;
        bb[i] = roda::float_to_half_bits(t, b[i]);
    }
    auto ba = half_buffer(d, ab), bbuf = half_buffer(d, bb), bc = half_buffer(d, std::vector<uint16_t>(m * n, 0x5555));
    if (!ba || !bbuf || !bc)
        return;
    CHECK_OK(d.gemm(t, m, n, k, *ba, *bbuf, *bc));
    const auto c = read_half(d, *bc, m * n);
    const bool exact = t == roda::DType::bf16 || d.info().backend == "cpu";
    std::size_t bad = 0;
    for (std::size_t i = 0; i < m; ++i)
        for (std::size_t j = 0; j < n; ++j) {
            double ref = 0.0;
            for (std::size_t p = 0; p < k; ++p)
                ref += static_cast<double>(a[i * k + p]) * static_cast<double>(b[p * n + j]);
            const uint16_t want = roda::float_to_half_bits(t, static_cast<float>(ref));
            const uint16_t got = c[i * n + j];
            const bool same_sign = (got & 0x8000u) == (want & 0x8000u) || ((got | want) & 0x7FFFu) == 0;
            const int diff = static_cast<int>(want & 0x7FFFu) - static_cast<int>(got & 0x7FFFu);
            // Sem a conta exata: bits diferentes, e (se não é exato) o vizinho de menor módulo ainda vale.
            const bool ok = got == want || (!exact && same_sign && (diff == 1 || diff == -1));
            if (!ok)
                ++bad;
        }
    if (bad) {
        std::fprintf(stderr, "  %s: gemm %s %zux%zux%zu: %zu elemento(s) errados\n", d.info().id.c_str(),
                     std::string(roda::dtype_name(t)).c_str(), m, n, k, bad);
        ++g_failures;
    }
}

/**
 * @brief NaN e infinito atravessam o gemm em meia precisão (D-026): NaN vira NaN, infinito vira infinito com o sinal, e
 * infinito vezes zero vira NaN, em toda linha e coluna afetadas e só nelas.
 * @param d Dispositivo. @param t ::roda::DType::f16 ou ::roda::DType::bf16.
 */
void check_gemm_half_special(roda::Device &d, roda::DType t) {
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    const std::vector<float> af = {1, 2, 3, 4, 1, nan, 3, 4, 1, inf, 3, 4}; // 3 x 4: a linha 1 tem NaN, a 2 tem +infinito
    const std::vector<float> bf = {1, 1, 1, 0, 1, 1, 1, 1};                  // 4 x 2: a coluna 1 tem zero onde o infinito cai
    std::vector<uint16_t> a, b;
    for (float v : af)
        a.push_back(roda::float_to_half_bits(t, v));
    for (float v : bf)
        b.push_back(roda::float_to_half_bits(t, v));
    auto ba = half_buffer(d, a), bb = half_buffer(d, b), bc = half_buffer(d, std::vector<uint16_t>(6, 0x5555));
    if (!ba || !bb || !bc)
        return;
    CHECK_OK(d.gemm(t, 3, 2, 4, *ba, *bb, *bc));
    const auto c = read_half(d, *bc, 6);
    const auto v = [&](std::size_t i) { return roda::half_bits_to_float(t, c[i]); };
    CHECK(v(0) == 10.0f && v(1) == 8.0f);                 // linha normal: 1+2+3+4 e 1*1+2*0+3*1+4*1
    CHECK(std::isnan(v(2)) && std::isnan(v(3)));          // NaN em A contamina a linha inteira (NaN * 0 também é NaN)
    CHECK(std::isinf(v(4)) && v(4) > 0.0f && std::isnan(v(5))); // +inf * 1 = +inf; +inf * 0 = NaN
}

/**
 * @brief GEMM em meia precisão: capacidade anunciada, valores, bordas, recusas.
 * @param d O dispositivo.
 * @details Como no float32: um dispositivo que não anuncia o tipo devolve `not_supported`, **dito em voz alta** e
 *          pulado; a capacidade anunciada tem de bater com o que a chamada faz.
 */
void check_gemm_dtype(roda::Device &d) {
    for (roda::DType t : {roda::DType::f16, roda::DType::bf16}) {
        const std::string name(roda::dtype_name(t));
        const bool announced = t == roda::DType::f16 ? d.info().has_gemm_f16 : d.info().has_gemm_bf16;
        auto ga = half_buffer(d, {roda::float_to_half_bits(t, 1.0f)});
        auto gb = half_buffer(d, {roda::float_to_half_bits(t, 1.0f)});
        auto gc = half_buffer(d, {0});
        if (!ga || !gb || !gc)
            continue;
        const roda::Status gs = d.gemm(t, 1, 1, 1, *ga, *gb, *gc);
        CHECK(announced == (gs.code() != roda::Errc::not_supported));
        if (gs.code() == roda::Errc::not_supported) {
            std::printf("  %s: gemm %s NÃO IMPLEMENTADO (%s): pulado, não testado aqui\n", d.info().id.c_str(), name.c_str(),
                        gs.message().c_str());
            continue;
        }
        CHECK_OK(gs);
        CHECK(roda::half_bits_to_float(t, read_half(d, *gc, 1)[0]) == 1.0f);
        // Contagens ímpares de elementos (1x1, 3x3, 5x7, 17x33) são as que dividem uma palavra de 32 bits no meio (no Vulkan);
        // 2100x2100x1 passa do que um despacho cobre; 520^3 passa de 2^27 multiplicações (mais de uma submissão), mas
        // na CPU de referência (lenta, em double) só uma versão menor.
        std::vector<std::array<std::size_t, 3>> dims = {{1, 1, 1},    {3, 3, 3},      {3, 4, 5},    {5, 7, 1},   {16, 16, 16},
                                                         {17, 33, 9}, {64, 64, 64},   {1, 100, 1},  {100, 1, 100}, {1, 1, 2049},
                                                         {2100, 2100, 1}};
        dims.push_back(d.info().backend == "cpu" ? std::array<std::size_t, 3>{200, 200, 200}
                                                 : std::array<std::size_t, 3>{520, 520, 520});
        for (const auto &x : dims)
            check_gemm_half(d, t, x[0], x[1], x[2]);
        check_gemm_half_special(d, t);
        // k = 0 zera C (bits zero valem 0,0 nos dois tipos); m = 0 não mexe em C.
        auto z = half_buffer(d, std::vector<uint16_t>(6, 0x5555));
        if (z) {
            CHECK_OK(d.gemm(t, 2, 3, 0, *ga, *gb, *z));
            for (uint16_t v : read_half(d, *z, 6))
                CHECK(v == 0);
        }
        auto keep = half_buffer(d, std::vector<uint16_t>(6, 0x5555));
        auto b12 = half_buffer(d, std::vector<uint16_t>(12, 0x3C00));
        if (keep && b12) {
            CHECK_OK(d.gemm(t, 0, 3, 4, *ga, *b12, *keep));
            for (uint16_t v : read_half(d, *keep, 6))
                CHECK(v == 0x5555);
        }
        // Recusas: o tamanho vale em bytes do TIPO. Um buffer de 2 elementos serve a 1x1x2 mas não a 1x1x3.
        auto two = half_buffer(d, {0, 0}), out1 = half_buffer(d, {0});
        if (two && out1) {
            CHECK_OK(d.gemm(t, 1, 1, 2, *two, *two, *out1));
            CHECK_ERRC(d.gemm(t, 1, 1, 3, *two, *two, *out1), roda::Errc::invalid_argument);
            CHECK_ERRC(d.gemm(t, 1, 1, 2, *two, *two, *two), roda::Errc::invalid_argument); // c igual a a e b
            // O mesmo buffer de 4 bytes: serve a 1x1x2 em meia precisão e **não** em float32 de 2 elementos (8 bytes).
            CHECK_ERRC(d.gemm(roda::DType::f32, 1, 1, 2, *two, *two, *out1), roda::Errc::invalid_argument);
        }
        CHECK_ERRC(d.gemm(static_cast<roda::DType>(7), 1, 1, 1, *ga, *gb, *gc), roda::Errc::invalid_argument);
        CHECK_ERRC(d.gemm(t, SIZE_MAX / 2, 4, 4, *ga, *gb, *gc), roda::Errc::invalid_argument);
        // Limite de segurança: 1100^3 passa de 2^30 e é recusado antes da conta.
        auto la = half_buffer(d, std::vector<uint16_t>(1100 * 1100, 0x3C00)), lc = half_buffer(d, std::vector<uint16_t>(1100 * 1100, 0));
        if (la && lc)
            CHECK_ERRC(d.gemm(t, 1100, 1100, 1100, *la, *la, *lc), roda::Errc::not_supported);
    }
}

/**
 * @brief reduce_sum e gemm: valores, bordas (n=0, k=0, m=0), recusas e limite.
 * @param d O dispositivo.
 * @details Um backend que ainda não implementa a operação devolve ::roda::Errc::not_supported: isso é
 *          **registrado em voz alta** e pulado, nunca tratado como sucesso silencioso. Qualquer outro erro falha.
 */
void check_reduce_gemm(roda::Device &d) {
    auto probe_x = floats_buffer(d, {1.0f, 2.0f});
    auto probe_o = floats_buffer(d, {0.0f});
    if (!probe_x || !probe_o)
        return;
    const roda::Status rs = d.reduce_sum(*probe_x, 2, *probe_o);
    // A capacidade anunciada em DeviceInfo tem de bater com o que a chamada faz (o runtime filtra por ela).
    CHECK(d.info().has_reduce_sum == (rs.code() != roda::Errc::not_supported));
    if (rs.code() == roda::Errc::not_supported) {
        std::printf("  %s: reduce_sum NÃO IMPLEMENTADO (%s): pulado, não testado aqui\n", d.info().id.c_str(),
                    rs.message().c_str());
    } else {
        CHECK_OK(rs);
        for (std::size_t n : {std::size_t{1}, std::size_t{63}, std::size_t{64}, std::size_t{1000}, std::size_t{4097},
                              std::size_t{1} << 20}) {
            check_reduce(d, n, false);
            check_reduce(d, n, true);
        }
        // Soma vazia grava zero.
        auto zero_o = floats_buffer(d, {123.0f});
        if (zero_o) {
            CHECK_OK(d.reduce_sum(*probe_x, 0, *zero_o));
            CHECK(read_floats(d, *zero_o, 1)[0] == 0.0f);
        }
        // Recusas: buffer pequeno e tamanho que estoura.
        CHECK_ERRC(d.reduce_sum(*probe_x, 3, *probe_o), roda::Errc::invalid_argument);
        CHECK_ERRC(d.reduce_sum(*probe_x, SIZE_MAX / 2, *probe_o), roda::Errc::invalid_argument);
    }

    auto ga = floats_buffer(d, {1.0f}), gb = floats_buffer(d, {1.0f}), gc = floats_buffer(d, {0.0f});
    if (!ga || !gb || !gc)
        return;
    const roda::Status gs = d.gemm(1, 1, 1, *ga, *gb, *gc);
    CHECK(d.info().has_gemm == (gs.code() != roda::Errc::not_supported));
    if (gs.code() == roda::Errc::not_supported) {
        std::printf("  %s: gemm NÃO IMPLEMENTADO (%s): pulado, não testado aqui\n", d.info().id.c_str(),
                    gs.message().c_str());
    } else {
        CHECK_OK(gs);
        // Os dois últimos forçam as fatias do backend Vulkan: 2100 x 2100 x 1 tem mais elementos de C que um despacho
        // cobre com o mínimo garantido de grupos (65535 x 64), e 520^3 passa de 2^27 multiplicações (duas submissões).
        const std::size_t dims[][3] = {{1, 1, 1},   {3, 4, 5},   {16, 16, 16},   {17, 33, 9},      {64, 64, 64},
                                       {1, 100, 1}, {100, 1, 100}, {2100, 2100, 1}, {520, 520, 520}};
        for (const auto &t : dims)
            check_gemm(d, t[0], t[1], t[2]);
        // k = 0 zera C; m = 0 não mexe em C.
        auto z = floats_buffer(d, std::vector<float>(6, 7.0f));
        if (z) {
            CHECK_OK(d.gemm(2, 3, 0, *ga, *gb, *z));
            for (float v : read_floats(d, *z, 6))
                CHECK(v == 0.0f);
        }
        auto keep = floats_buffer(d, std::vector<float>(6, 7.0f));
        auto b12 = floats_buffer(d, std::vector<float>(12, 1.0f)); // B é k x n = 4 x 3
        if (keep && b12) {
            CHECK_OK(d.gemm(0, 3, 4, *ga, *b12, *keep));
            for (float v : read_floats(d, *keep, 6))
                CHECK(v == 7.0f);
        }
        // Limite de segurança: 1100^3 multiplicações passam de 2^30 e são recusadas **antes** da conta.
        auto la = floats_buffer(d, std::vector<float>(1100 * 1100, 1.0f));
        auto lb = floats_buffer(d, std::vector<float>(1100 * 1100, 1.0f));
        auto lc = floats_buffer(d, std::vector<float>(1100 * 1100, 0.0f));
        if (la && lb && lc) {
            const roda::Status big = d.gemm(1100, 1100, 1100, *la, *lb, *lc);
            CHECK_ERRC(big, roda::Errc::not_supported);
            CHECK(big.message().find("above the limit") != std::string::npos);
        }
    }
    // Recusas que valem em todo backend, implementado ou não: buffer pequeno e c igual a a ou b.
    CHECK_ERRC(d.gemm(2, 2, 2, *ga, *gb, *gc), roda::Errc::invalid_argument);          // buffers de 1 float
    CHECK_ERRC(d.gemm(1, 1, 1, *ga, *gb, *ga), roda::Errc::invalid_argument);          // c == a
    CHECK_ERRC(d.gemm(1, 1, 1, *ga, *gb, *gb), roda::Errc::invalid_argument);          // c == b
    CHECK_ERRC(d.gemm(SIZE_MAX / 2, 4, 1, *ga, *gb, *gc), roda::Errc::invalid_argument); // dimensões que estouram
}

/**
 * @brief Camada densa m x n x k (D-034) conferida contra a conta em double feita aqui, elemento a elemento.
 * @details O oráculo é independente do código testado: produto e soma em double, viés em double, corte por último.
 *          A tolerância é a do gemm, relativa a `sum_k |a*b| + |bias|`; como a ReLU não aumenta distâncias, ela vale
 *          depois do corte também. Com ReLU, nenhum elemento pode sair negativo.
 * @param d Dispositivo. @param m Linhas. @param n Colunas. @param k Dimensão interna (> 0).
 * @param with_bias true soma um viés de n elementos. @param act Ativação.
 */
void check_dense(roda::Device &d, std::size_t m, std::size_t n, std::size_t k, bool with_bias, roda::Activation act) {
    std::vector<float> a(m * k), b(k * n), bias(n);
    for (std::size_t i = 0; i < a.size(); ++i)
        a[i] = static_cast<float>(static_cast<int>((i * 7) % 23) - 11) * 0.25f;
    for (std::size_t i = 0; i < b.size(); ++i)
        b[i] = static_cast<float>(static_cast<int>((i * 5) % 19) - 9) * 0.125f;
    for (std::size_t j = 0; j < n; ++j)
        bias[j] = static_cast<float>(static_cast<int>((j * 3) % 17) - 8) * 0.375f;
    auto ba = floats_buffer(d, a), bb = floats_buffer(d, b), bv = floats_buffer(d, bias),
         bc = floats_buffer(d, std::vector<float>(m * n, 99.0f));
    if (!ba || !bb || !bv || !bc)
        return;
    CHECK_OK(d.dense(m, n, k, *ba, *bb, with_bias ? bv.get() : nullptr, act, *bc));
    const auto c = read_floats(d, *bc, m * n);
    std::size_t bad = 0, negative_out = 0, cut = 0, kept = 0;
    for (std::size_t i = 0; i < m; ++i)
        for (std::size_t j = 0; j < n; ++j) {
            double ref = 0.0, mag = 0.0;
            for (std::size_t p = 0; p < k; ++p) {
                const double t = static_cast<double>(a[i * k + p]) * static_cast<double>(b[p * n + j]);
                ref += t;
                mag += std::fabs(t);
            }
            if (with_bias) {
                ref += static_cast<double>(bias[j]);
                mag += std::fabs(static_cast<double>(bias[j]));
            }
            if (act == roda::Activation::relu) {
                (ref < 0.0 ? cut : kept) += 1;
                if (ref < 0.0)
                    ref = 0.0;
                negative_out += c[i * n + j] < 0.0f;
            }
            const double rel = std::max(1e-5, 2.0 * static_cast<double>(k + 1) * 5.9604644775390625e-8);
            if (!(std::fabs(static_cast<double>(c[i * n + j]) - ref) <= rel * mag + 1e-6))
                ++bad;
        }
    if (bad || negative_out) {
        std::fprintf(stderr, "  %s: dense %zux%zux%zu bias=%d act=%s: %zu elemento(s) errados, %zu negativo(s) depois da ReLU\n",
                     d.info().id.c_str(), m, n, k, with_bias ? 1 : 0, std::string(roda::activation_name(act)).c_str(), bad,
                     negative_out);
        ++g_failures;
    }
    // O caso só prova a ReLU se ela cortou alguns elementos e deixou outros: sem isso, "tudo zero" passaria.
    if (act == roda::Activation::relu && m * n >= 12)
        CHECK(cut > 0 && kept > 0);
}

/**
 * @brief NaN e infinito atravessam a camada densa (D-034): a ReLU não engole NaN, corta -inf e deixa +inf.
 * @param d Dispositivo que anuncia a operação.
 */
void check_dense_special(roda::Device &d) {
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    // A é 4 x 4: linha normal, linha com NaN, linha com +inf, linha com -inf. B é 4 x 2; o viés é {-20, 1}.
    auto ba = floats_buffer(d, {1, 2, 3, 4, nan, 0, 0, 0, inf, 0, 0, 0, -inf, 0, 0, 0});
    auto bb = floats_buffer(d, {1, 1, 1, 0, 1, 1, 1, 1});
    auto bv = floats_buffer(d, {-20.0f, 1.0f});
    auto bc = floats_buffer(d, std::vector<float>(8, 99.0f));
    if (!ba || !bb || !bv || !bc)
        return;
    CHECK_OK(d.dense(4, 2, 4, *ba, *bb, bv.get(), roda::Activation::none, *bc));
    auto c = read_floats(d, *bc, 8);
    CHECK(c[0] == -10.0f && c[1] == 9.0f);                       // 1+2+3+4-20 e 1+3+4+1
    CHECK(std::isnan(c[2]) && std::isnan(c[3]));                 // NaN contamina a linha (NaN * 0 também é NaN)
    CHECK(std::isinf(c[4]) && c[4] > 0.0f && std::isinf(c[5]) && c[5] > 0.0f);
    CHECK(std::isinf(c[6]) && c[6] < 0.0f && std::isinf(c[7]) && c[7] < 0.0f);
    CHECK_OK(d.dense(4, 2, 4, *ba, *bb, bv.get(), roda::Activation::relu, *bc));
    c = read_floats(d, *bc, 8);
    CHECK(c[0] == 0.0f && c[1] == 9.0f);                         // o negativo é cortado, o positivo fica
    CHECK(std::isnan(c[2]) && std::isnan(c[3]));                 // a ReLU NÃO transforma NaN em zero
    CHECK(std::isinf(c[4]) && c[4] > 0.0f && std::isinf(c[5]) && c[5] > 0.0f);
    CHECK(c[6] == 0.0f && c[7] == 0.0f);                         // -inf é negativo: cortado
}

/**
 * @brief A camada densa (D-034): capacidade anunciada, valores, bordas, valores especiais, recusas e limite.
 * @param d O dispositivo.
 * @details Dispositivo que não anuncia a operação: registrado em voz alta e pulado; as recusas de argumento valem
 *          mesmo assim (a validação é da classe base e vem antes da capacidade).
 */
void check_dense_op(roda::Device &d) {
    using roda::Activation;
    auto ga = floats_buffer(d, {2.0f}), gb = floats_buffer(d, {3.0f}), gv = floats_buffer(d, {-10.0f}), gc = floats_buffer(d, {0.0f});
    if (!ga || !gb || !gv || !gc)
        return;
    const roda::Status ds = d.dense(1, 1, 1, *ga, *gb, gv.get(), Activation::none, *gc);
    // A capacidade anunciada tem de bater com o que a chamada faz (o chamador filtra por ela).
    CHECK(d.info().has_dense == (ds.code() != roda::Errc::not_supported));
    if (ds.code() == roda::Errc::not_supported) {
        std::printf("  %s: dense NÃO IMPLEMENTADO (%s): pulado, não testado aqui\n", d.info().id.c_str(), ds.message().c_str());
    } else {
        CHECK_OK(ds);
        CHECK(read_floats(d, *gc, 1)[0] == -4.0f);                              // 2*3 - 10
        CHECK_OK(d.dense(1, 1, 1, *ga, *gb, gv.get(), Activation::relu, *gc));
        CHECK(read_floats(d, *gc, 1)[0] == 0.0f);                               // cortado
        CHECK_OK(d.dense(1, 1, 1, *ga, *gb, nullptr, Activation::relu, *gc));
        CHECK(read_floats(d, *gc, 1)[0] == 6.0f);                               // sem viés: 2*3
        CHECK_OK(d.dense(1, 1, 1, *ga, *gb, ga.get(), Activation::none, *gc)); // o viés pode ser o buffer de A
        CHECK(read_floats(d, *gc, 1)[0] == 8.0f);                               // 2*3 + 2
        // As quatro combinações em tamanhos pequenos (inclusive em volta do grupo de 64 invocações).
        const std::size_t dims[][3] = {{1, 1, 1}, {3, 4, 5}, {16, 16, 16}, {17, 33, 9}, {64, 64, 64}, {1, 100, 1}, {100, 1, 100}};
        for (const auto &t : dims)
            for (const bool with_bias : {false, true})
                for (const Activation act : {Activation::none, Activation::relu})
                    check_dense(d, t[0], t[1], t[2], with_bias, act);
        // As fatias do backend Vulkan, como no gemm: mais elementos de C que um despacho cobre, e mais de 2^27
        // multiplicações (duas submissões). O viés e o corte têm de valer em todas as fatias.
        check_dense(d, 2100, 2100, 1, true, Activation::relu);
        check_dense(d, 520, 520, 520, true, Activation::relu);
        check_dense_special(d);
        // m = 0 não mexe em C.
        auto keep = floats_buffer(d, std::vector<float>(6, 7.0f));
        auto b12 = floats_buffer(d, std::vector<float>(12, 1.0f)); // B é k x n = 4 x 3
        auto v3 = floats_buffer(d, std::vector<float>(3, 1.0f));
        if (keep && b12 && v3) {
            CHECK_OK(d.dense(0, 3, 4, *ga, *b12, v3.get(), Activation::relu, *keep));
            for (float v : read_floats(d, *keep, 6))
                CHECK(v == 7.0f);
        }
    }
    // Recusas que valem em todo backend, anuncie ele a operação ou não.
    auto two = floats_buffer(d, {1.0f, 1.0f}), out2 = floats_buffer(d, {0.0f, 0.0f});
    if (!two || !out2)
        return;
    CHECK_ERRC(d.dense(1, 1, 0, *ga, *gb, gv.get(), Activation::none, *gc), roda::Errc::invalid_argument);   // k = 0
    CHECK_ERRC(d.dense(2, 2, 2, *ga, *gb, nullptr, Activation::none, *gc), roda::Errc::invalid_argument);     // buffers de 1 float
    CHECK_ERRC(d.dense(1, 2, 1, *ga, *two, gv.get(), Activation::none, *out2), roda::Errc::invalid_argument); // viés de 1 float para n = 2
    CHECK_ERRC(d.dense(1, 1, 1, *ga, *gb, gv.get(), Activation::none, *ga), roda::Errc::invalid_argument);    // c == a
    CHECK_ERRC(d.dense(1, 1, 1, *ga, *gb, gv.get(), Activation::none, *gb), roda::Errc::invalid_argument);    // c == b
    CHECK_ERRC(d.dense(1, 1, 1, *ga, *gb, gc.get(), Activation::none, *gc), roda::Errc::invalid_argument);    // c == bias
    CHECK_ERRC(d.dense(1, 1, 1, *ga, *gb, gv.get(), static_cast<Activation>(4), *gc), roda::Errc::invalid_argument);
    CHECK_ERRC(d.dense(1, 1, 1, *ga, *gb, gv.get(), static_cast<Activation>(255), *gc), roda::Errc::invalid_argument);
    CHECK_ERRC(d.dense(SIZE_MAX / 2, 4, 1, *ga, *gb, nullptr, Activation::none, *gc), roda::Errc::invalid_argument);
    // Limite de segurança: 1100^3 multiplicações passam de 2^30 e são recusadas **antes** da conta.
    auto la = floats_buffer(d, std::vector<float>(1100 * 1100, 1.0f));
    auto lb = floats_buffer(d, std::vector<float>(1100 * 1100, 1.0f));
    auto lc = floats_buffer(d, std::vector<float>(1100 * 1100, 0.0f));
    if (la && lb && lc) {
        const roda::Status big = d.dense(1100, 1100, 1100, *la, *lb, nullptr, Activation::relu, *lc);
        CHECK_ERRC(big, roda::Errc::not_supported);
        CHECK(big.message().find("above the limit") != std::string::npos);
    }
}

/**
 * @brief Camada densa em meia precisão (D-066) m x n x k contra a conta em double feita aqui, elemento a elemento.
 * @details Como no `check_gemm_half`: as entradas são múltiplos pequenos de potências de 2 (exatos nos dois tipos), então produtos, soma e viés em float32 também
 *          são exatos e o esperado é só o arredondamento final de `ref + bias`, **um só**, seguido da ReLU. O bf16 e a CPU de referência têm de bater **bit a bit**;
 *          o fp16 de uma GPU usa o `packHalf2x16` do driver, que pode arredondar para zero: aceita-se o vizinho de menor módulo. Com ReLU nenhum resultado pode sair
 *          negativo, e o caso só prova a ReLU se ela cortou alguns elementos e deixou outros.
 * @param d Dispositivo. @param t f16 ou bf16. @param m Linhas. @param n Colunas. @param k Dimensão interna (> 0). @param with_bias true soma um viés de n elementos do tipo. @param act Ativação.
 */
void check_dense_half(roda::Device &d, roda::DType t, std::size_t m, std::size_t n, std::size_t k, bool with_bias, roda::Activation act) {
    std::vector<float> a(m * k), b(k * n), bias(n);
    std::vector<uint16_t> ab(m * k), bb(k * n), vb(n);
    for (std::size_t i = 0; i < a.size(); ++i) {
        a[i] = static_cast<float>(static_cast<int>((i * 7) % 23) - 11) * 0.25f;
        ab[i] = roda::float_to_half_bits(t, a[i]);
    }
    for (std::size_t i = 0; i < b.size(); ++i) {
        b[i] = static_cast<float>(static_cast<int>((i * 5) % 19) - 9) * 0.125f;
        bb[i] = roda::float_to_half_bits(t, b[i]);
    }
    for (std::size_t j = 0; j < n; ++j) {
        bias[j] = static_cast<float>(static_cast<int>((j * 3) % 17) - 8) * 0.375f;
        vb[j] = roda::float_to_half_bits(t, bias[j]);
    }
    auto ba = half_buffer(d, ab), bbuf = half_buffer(d, bb), bv = half_buffer(d, vb), bc = half_buffer(d, std::vector<uint16_t>(m * n, 0x5555));
    if (!ba || !bbuf || !bv || !bc)
        return;
    CHECK_OK(d.dense(t, m, n, k, *ba, *bbuf, with_bias ? bv.get() : nullptr, act, *bc));
    const auto c = read_half(d, *bc, m * n);
    const bool exact = t == roda::DType::bf16 || d.info().backend == "cpu";
    std::size_t bad = 0, negative_out = 0, cut = 0, kept = 0;
    for (std::size_t i = 0; i < m; ++i)
        for (std::size_t j = 0; j < n; ++j) {
            double ref = 0.0;
            for (std::size_t p = 0; p < k; ++p)
                ref += static_cast<double>(a[i * k + p]) * static_cast<double>(b[p * n + j]);
            if (with_bias)
                ref += static_cast<double>(bias[j]);
            uint16_t want = roda::float_to_half_bits(t, static_cast<float>(ref));
            if (act == roda::Activation::relu) {
                if (roda::half_bits_to_float(t, want) < 0.0f) {
                    want = 0;
                    ++cut;
                } else {
                    ++kept;
                }
            }
            const uint16_t got = c[i * n + j];
            if (act == roda::Activation::relu && roda::half_bits_to_float(t, got) < 0.0f)
                ++negative_out;
            const bool same_sign = (got & 0x8000u) == (want & 0x8000u) || ((got | want) & 0x7FFFu) == 0;
            const int diff = static_cast<int>(want & 0x7FFFu) - static_cast<int>(got & 0x7FFFu);
            const bool ok = got == want || (!exact && same_sign && (diff == 1 || diff == -1)) || (((got | want) & 0x7FFFu) == 0);
            if (!ok)
                ++bad;
        }
    if (bad || negative_out) {
        std::fprintf(stderr, "  %s: dense %s %zux%zux%zu bias=%d act=%s: %zu elemento(s) errados, %zu negativo(s) depois da ReLU\n", d.info().id.c_str(),
                     std::string(roda::dtype_name(t)).c_str(), m, n, k, with_bias ? 1 : 0, std::string(roda::activation_name(act)).c_str(), bad,
                     negative_out);
        ++g_failures;
    }
    if (act == roda::Activation::relu && m * n >= 12)
        CHECK(cut > 0 && kept > 0);
}

/**
 * @brief Oráculo independente das ativações suaves (D-076), na forma **clássica** (o código usa `v / (1 + exp(t))`): sigmoide `1 / (1 + e^-v)` e GELU `0,5 v (1 + tanh(sqrt(2/pi) (v + 0,044715 v^3)))`.
 * @param act Sigmoide ou GELU. @param v Entrada, em double. @return A ativação em double (os limites de ±inf saem de `tanh` e `exp`, sem cortes).
 */
double smooth_oracle(roda::Activation act, double v) {
    if (act == roda::Activation::sigmoid)
        return 1.0 / (1.0 + std::exp(-v));
    return std::isinf(v) ? (v > 0 ? v : 0.0) : 0.5 * v * (1.0 + std::tanh(0.7978845608028654 * (v + 0.044715 * v * v * v)));
}

/**
 * @brief Sigmoide e GELU no `dense` (D-076), em f32, f16 e bf16: valores de uma conta com viés contra o oráculo em double, e os casos especiais (NaN, +inf, -inf, extremos) com `k = 1`.
 * @details Tolerância: f32 `4e-6 * (1 + |esperado|)`; meia precisão `1,5 ulp relativo do tipo` (2^-10 no fp16, 2^-7 no bf16) mais `2e-4` absoluto. NaN tem de sair NaN; as saturações
 *          (sigmoide de -100 vale ~0, GELU de -100 vale 0) valem dentro da mesma tolerância. A conta tem de produzir valores dos dois lados da curva, para "tudo igual" não passar.
 * @param d Dispositivo com a camada densa em algum tipo.
 */
void check_dense_smooth(roda::Device &d) {
    using roda::Activation;
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    const std::vector<float> specials = {nan, inf, -inf, 100.0f, -100.0f, 0.0f, 1.0f, -1.0f};
    auto run = [&](roda::DType t) {
        const bool half = t != roda::DType::f32;
        const double rel = !half ? 4e-6 : (t == roda::DType::f16 ? 1.5 * 0.0009765625 : 1.5 * 0.0078125), floor = half ? 2e-4 : 4e-6;
        const std::size_t m = 5, n = 7, k = 6;
        std::vector<float> a(m * k), b(k * n), bias(n);
        for (std::size_t i = 0; i < a.size(); ++i)
            a[i] = static_cast<float>(static_cast<int>((i * 7) % 23) - 11) * 0.25f;
        for (std::size_t i = 0; i < b.size(); ++i)
            b[i] = static_cast<float>(static_cast<int>((i * 5) % 19) - 9) * 0.125f;
        for (std::size_t j = 0; j < n; ++j)
            bias[j] = static_cast<float>(static_cast<int>((j * 3) % 17) - 8) * 0.375f;
        // Para o oráculo ver as mesmas entradas que o dispositivo, arredonda-as ao tipo antes de tudo.
        const auto quant = [&](std::vector<float> &v) {
            if (half)
                for (float &x : v)
                    x = roda::half_bits_to_float(t, roda::float_to_half_bits(t, x));
        };
        quant(a);
        quant(b);
        quant(bias);
        const auto make = [&](const std::vector<float> &v) -> std::unique_ptr<roda::Buffer> {
            if (!half)
                return floats_buffer(d, v);
            std::vector<uint16_t> bits;
            for (float x : v)
                bits.push_back(roda::float_to_half_bits(t, x));
            return half_buffer(d, bits);
        };
        const auto load = [&](const roda::Buffer &buf, std::size_t count) {
            std::vector<double> out(count);
            if (!half) {
                const auto f = read_floats(d, buf, count);
                for (std::size_t i = 0; i < count; ++i)
                    out[i] = static_cast<double>(f[i]);
            } else {
                const auto h = read_half(d, buf, count);
                for (std::size_t i = 0; i < count; ++i)
                    out[i] = static_cast<double>(roda::half_bits_to_float(t, h[i]));
            }
            return out;
        };
        const auto zeros = [&](std::size_t count) { return half ? half_buffer(d, std::vector<uint16_t>(count, 0x5555)) : floats_buffer(d, std::vector<float>(count, 99.0f)); };
        for (const Activation act : {Activation::sigmoid, Activation::gelu}) {
            auto ba = make(a), bb = make(b), bv = make(bias), bc = zeros(m * n);
            if (!ba || !bb || !bv || !bc)
                return;
            CHECK_OK(d.dense(t, m, n, k, *ba, *bb, bv.get(), act, *bc));
            const auto c = load(*bc, m * n);
            std::size_t bad = 0, low = 0, high = 0;
            for (std::size_t i = 0; i < m; ++i)
                for (std::size_t j = 0; j < n; ++j) {
                    double ref = static_cast<double>(bias[j]);
                    for (std::size_t p = 0; p < k; ++p)
                        ref += static_cast<double>(a[i * k + p]) * static_cast<double>(b[p * n + j]);
                    const double want = smooth_oracle(act, ref);
                    (act == Activation::sigmoid ? (want < 0.25 ? low : high) : (ref < -0.5 ? low : high)) += 1;
                    if (!(std::fabs(c[i * n + j] - want) <= rel * std::fabs(want) + floor))
                        ++bad;
                }
            if (bad) {
                std::fprintf(stderr, "  %s: dense %s act=%s: %zu elemento(s) fora da tolerância\n", d.info().id.c_str(), std::string(roda::dtype_name(t)).c_str(),
                             std::string(roda::activation_name(act)).c_str(), bad);
                ++g_failures;
            }
            CHECK(low > 0 && high > 0); // a conta cobre os dois lados da curva
            // Casos especiais: A = valor (1x1), B = 1, sem viés.
            for (const float x : specials) {
                const float xq = half ? roda::half_bits_to_float(t, roda::float_to_half_bits(t, x)) : x;
                auto sa = make({xq}), sb = make({1.0f}), sc = zeros(1);
                if (!sa || !sb || !sc)
                    return;
                CHECK_OK(d.dense(t, 1, 1, 1, *sa, *sb, nullptr, act, *sc));
                const double got = load(*sc, 1)[0];
                const double want = std::isnan(xq) ? std::numeric_limits<double>::quiet_NaN() : smooth_oracle(act, static_cast<double>(xq));
                const bool ok = std::isnan(want) ? std::isnan(got) : (got == want || std::fabs(got - want) <= rel * std::fabs(want) + floor); // got == want cobre o infinito (inf - inf é NaN)
                if (!ok) {
                    std::fprintf(stderr, "  %s: dense %s act=%s x=%g: veio %g, esperado %g\n", d.info().id.c_str(), std::string(roda::dtype_name(t)).c_str(),
                                 std::string(roda::activation_name(act)).c_str(), static_cast<double>(xq), got, want);
                    ++g_failures;
                }
            }
        }
    };
    if (d.info().has_dense)
        run(roda::DType::f32);
    if (d.info().has_dense_f16)
        run(roda::DType::f16);
    if (d.info().has_dense_bf16)
        run(roda::DType::bf16);
}

/**
 * @brief Conta feita **à mão** (D-066), o ponto de apoio independente de qualquer código: A = [[1,2],[3,4]], B = [[1,0,2],[0,1,3]], viés {-2,-3,-10}. A*B =
 *        [[1,2,8],[3,4,18]]; com o viés [[-1,-1,-2],[1,1,8]]; com a ReLU [[0,0,0],[1,1,8]]. Tudo inteiro pequeno, exato em fp16 e bf16.
 * @param d Dispositivo que anuncia o tipo. @param t f16 ou bf16.
 */
void check_dense_half_by_hand(roda::Device &d, roda::DType t) {
    const auto bits = [t](std::initializer_list<float> v) {
        std::vector<uint16_t> out;
        for (float x : v)
            out.push_back(roda::float_to_half_bits(t, x));
        return out;
    };
    auto ba = half_buffer(d, bits({1, 2, 3, 4})), bb = half_buffer(d, bits({1, 0, 2, 0, 1, 3})), bv = half_buffer(d, bits({-2, -3, -10})),
         bc = half_buffer(d, std::vector<uint16_t>(6, 0x5555));
    if (!ba || !bb || !bv || !bc)
        return;
    const auto at = [&](std::size_t i) { return roda::half_bits_to_float(t, read_half(d, *bc, 6)[i]); };
    CHECK_OK(d.dense(t, 2, 3, 2, *ba, *bb, bv.get(), roda::Activation::none, *bc));
    const float want_none[6] = {-1, -1, -2, 1, 1, 8};
    for (std::size_t i = 0; i < 6; ++i)
        CHECK(at(i) == want_none[i]);
    CHECK_OK(d.dense(t, 2, 3, 2, *ba, *bb, bv.get(), roda::Activation::relu, *bc));
    const float want_relu[6] = {0, 0, 0, 1, 1, 8};
    for (std::size_t i = 0; i < 6; ++i)
        CHECK(at(i) == want_relu[i]);
    CHECK_OK(d.dense(t, 2, 3, 2, *ba, *bb, nullptr, roda::Activation::none, *bc));
    const float want_nobias[6] = {1, 2, 8, 3, 4, 18};
    for (std::size_t i = 0; i < 6; ++i)
        CHECK(at(i) == want_nobias[i]);
}

/**
 * @brief NaN e infinito atravessam a camada densa em meia precisão (D-066): a ReLU não engole NaN, corta -inf e deixa +inf.
 * @param d Dispositivo que anuncia o tipo. @param t f16 ou bf16.
 */
void check_dense_half_special(roda::Device &d, roda::DType t) {
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    const auto bits = [t](std::initializer_list<float> v) {
        std::vector<uint16_t> out;
        for (float x : v)
            out.push_back(roda::float_to_half_bits(t, x));
        return out;
    };
    // A é 4 x 4: linha normal, linha com NaN, linha com +inf, linha com -inf. B é 4 x 2; o viés é {-20, 1}.
    auto ba = half_buffer(d, bits({1, 2, 3, 4, nan, 0, 0, 0, inf, 0, 0, 0, -inf, 0, 0, 0}));
    auto bb = half_buffer(d, bits({1, 1, 1, 0, 1, 1, 1, 1}));
    auto bv = half_buffer(d, bits({-20, 1}));
    auto bc = half_buffer(d, std::vector<uint16_t>(8, 0x5555));
    if (!ba || !bb || !bv || !bc)
        return;
    const auto read = [&] {
        std::vector<float> out;
        for (uint16_t h : read_half(d, *bc, 8))
            out.push_back(roda::half_bits_to_float(t, h));
        return out;
    };
    CHECK_OK(d.dense(t, 4, 2, 4, *ba, *bb, bv.get(), roda::Activation::none, *bc));
    auto c = read();
    CHECK(c[0] == -10.0f && c[1] == 9.0f);                       // 1+2+3+4-20 e 1+3+4+1
    CHECK(std::isnan(c[2]) && std::isnan(c[3]));                 // NaN contamina a linha (NaN * 0 também é NaN)
    CHECK(std::isinf(c[4]) && c[4] > 0.0f && std::isinf(c[5]) && c[5] > 0.0f);
    CHECK(std::isinf(c[6]) && c[6] < 0.0f && std::isinf(c[7]) && c[7] < 0.0f);
    CHECK_OK(d.dense(t, 4, 2, 4, *ba, *bb, bv.get(), roda::Activation::relu, *bc));
    c = read();
    CHECK(c[0] == 0.0f && c[1] == 9.0f);                         // o negativo é cortado, o positivo fica
    CHECK(std::isnan(c[2]) && std::isnan(c[3]));                 // a ReLU NÃO transforma NaN em zero
    CHECK(std::isinf(c[4]) && c[4] > 0.0f && std::isinf(c[5]) && c[5] > 0.0f);
    CHECK(c[6] == 0.0f && c[7] == 0.0f);                         // -inf é negativo: cortado
}

/**
 * @brief Camada densa em meia precisão (D-066): capacidade anunciada, a conta à mão, valores, NaN e infinito, bordas e recusas.
 * @param d O dispositivo.
 * @details Dispositivo que não anuncia o tipo: registrado em voz alta e pulado; as recusas de argumento valem mesmo assim (a validação é da classe base e vem
 *          antes da capacidade); a capacidade anunciada tem de bater com o que a chamada faz.
 */
void check_dense_dtype(roda::Device &d) {
    using roda::Activation;
    for (roda::DType t : {roda::DType::f16, roda::DType::bf16}) {
        const std::string name(roda::dtype_name(t));
        const bool announced = t == roda::DType::f16 ? d.info().has_dense_f16 : d.info().has_dense_bf16;
        auto ga = half_buffer(d, {roda::float_to_half_bits(t, 2.0f)});
        auto gb = half_buffer(d, {roda::float_to_half_bits(t, 3.0f)});
        auto gv = half_buffer(d, {roda::float_to_half_bits(t, -10.0f)});
        auto gc = half_buffer(d, {0});
        if (!ga || !gb || !gv || !gc)
            continue;
        const roda::Status ds = d.dense(t, 1, 1, 1, *ga, *gb, gv.get(), Activation::none, *gc);
        CHECK(announced == (ds.code() != roda::Errc::not_supported));
        if (ds.code() == roda::Errc::not_supported) {
            std::printf("  %s: dense %s NÃO IMPLEMENTADO (%s): pulado, não testado aqui\n", d.info().id.c_str(), name.c_str(), ds.message().c_str());
        } else {
            CHECK_OK(ds);
            CHECK(roda::half_bits_to_float(t, read_half(d, *gc, 1)[0]) == -4.0f); // 2*3 - 10
            check_dense_half_by_hand(d, t);
            const std::size_t dims[][3] = {{1, 1, 1}, {3, 3, 3}, {3, 4, 5}, {5, 7, 1}, {16, 16, 16}, {17, 33, 9}, {64, 64, 64}, {1, 100, 1}, {100, 1, 100}, {1, 1, 2049}};
            for (const auto &x : dims)
                for (const bool with_bias : {false, true})
                    for (const Activation act : {Activation::none, Activation::relu})
                        check_dense_half(d, t, x[0], x[1], x[2], with_bias, act);
            // As fatias do backend Vulkan, como no gemm_half: mais elementos de C que um despacho cobre e mais de 2^27 multiplicações (mais de
            // uma submissão); o viés e o corte têm de valer em todas as fatias. A CPU de referência (em double) só faz uma versão menor.
            check_dense_half(d, t, 2100, 2100, 1, true, Activation::relu);
            if (d.info().backend == "cpu")
                check_dense_half(d, t, 200, 200, 200, true, Activation::relu);
            else
                check_dense_half(d, t, 520, 520, 520, true, Activation::relu);
            check_dense_half_special(d, t);
            // m = 0 não mexe em C.
            auto keep = half_buffer(d, std::vector<uint16_t>(6, 0x5555));
            auto b12 = half_buffer(d, std::vector<uint16_t>(12, 0x3C00));
            auto v3 = half_buffer(d, std::vector<uint16_t>(3, 0x3C00));
            if (keep && b12 && v3) {
                CHECK_OK(d.dense(t, 0, 3, 4, *ga, *b12, v3.get(), Activation::relu, *keep));
                for (uint16_t v : read_half(d, *keep, 6))
                    CHECK(v == 0x5555);
            }
        }
        // Recusas que valem em todo backend, anuncie ele a operação ou não. Os tamanhos valem em bytes do TIPO.
        auto two = half_buffer(d, {0x3C00, 0x3C00}), out2 = half_buffer(d, {0, 0});
        if (!two || !out2)
            continue;
        CHECK_ERRC(d.dense(t, 1, 1, 0, *ga, *gb, gv.get(), Activation::none, *gc), roda::Errc::invalid_argument);   // k = 0
        CHECK_ERRC(d.dense(t, 2, 2, 2, *ga, *gb, nullptr, Activation::none, *gc), roda::Errc::invalid_argument);     // buffers de 1 elemento
        CHECK_ERRC(d.dense(t, 1, 2, 1, *ga, *two, gv.get(), Activation::none, *out2), roda::Errc::invalid_argument); // viés de 1 elemento para n = 2
        CHECK_ERRC(d.dense(t, 1, 1, 1, *ga, *gb, gv.get(), Activation::none, *ga), roda::Errc::invalid_argument);    // c == a
        CHECK_ERRC(d.dense(t, 1, 1, 1, *ga, *gb, gv.get(), Activation::none, *gb), roda::Errc::invalid_argument);    // c == b
        CHECK_ERRC(d.dense(t, 1, 1, 1, *ga, *gb, gc.get(), Activation::none, *gc), roda::Errc::invalid_argument);    // c == bias
        CHECK_ERRC(d.dense(t, 1, 1, 1, *ga, *gb, gv.get(), static_cast<Activation>(4), *gc), roda::Errc::invalid_argument);
        CHECK_ERRC(d.dense(static_cast<roda::DType>(7), 1, 1, 1, *ga, *gb, gv.get(), Activation::none, *gc), roda::Errc::invalid_argument);
        CHECK_ERRC(d.dense(t, SIZE_MAX / 2, 4, 1, *ga, *gb, nullptr, Activation::none, *gc), roda::Errc::invalid_argument);
        // O mesmo buffer de 4 bytes serve a 1x1x2 em meia precisão e **não** em float32 (8 bytes para A).
        auto one = half_buffer(d, {0});
        if (one) {
            CHECK_ERRC(d.dense(roda::DType::f32, 1, 1, 2, *two, *two, nullptr, Activation::none, *one), roda::Errc::invalid_argument);
        }
        // Limite de segurança: 1100^3 multiplicações passam de 2^30 e são recusadas antes da conta.
        auto la = half_buffer(d, std::vector<uint16_t>(1100 * 1100, 0x3C00)), lc = half_buffer(d, std::vector<uint16_t>(1100 * 1100, 0));
        if (la && lc) {
            const roda::Status big = d.dense(t, 1100, 1100, 1100, *la, *la, nullptr, Activation::relu, *lc);
            CHECK_ERRC(big, roda::Errc::not_supported);
            CHECK(big.message().find("above the limit") != std::string::npos);
        }
    }
}

/** @brief Escrita e leitura com deslocamento não tocam o resto do buffer. @param d O dispositivo. */
void check_offsets(roda::Device &d) {
    auto b = d.create_buffer(64);
    CHECK_OK(b);
    if (!b.is_ok())
        return;
    std::vector<std::byte> zeros(64, std::byte{0}), mark(10, std::byte{0xAB}), out(64);
    CHECK_OK(d.write(*b.value(), 0, zeros));
    CHECK_OK(d.write(*b.value(), 7, mark));
    CHECK_OK(d.read(*b.value(), 0, out));
    for (std::size_t i = 0; i < 64; ++i)
        CHECK(out[i] == ((i >= 7 && i < 17) ? std::byte{0xAB} : std::byte{0}));
    std::vector<std::byte> part(5);
    CHECK_OK(d.read(*b.value(), 15, part));
    CHECK(part[0] == std::byte{0xAB} && part[1] == std::byte{0xAB} && part[2] == std::byte{0});
}

/** @brief x e y no mesmo buffer: y = (a + 1) * y. @param d O dispositivo. */
void check_alias(roda::Device &d) {
    std::vector<float> v = {1.0f, 2.0f, -4.0f, 8.0f, 0.25f};
    auto b = d.create_buffer(v.size() * sizeof(float));
    CHECK_OK(b);
    if (!b.is_ok())
        return;
    CHECK_OK(d.write(*b.value(), 0, std::as_bytes(std::span(v))));
    CHECK_OK(d.saxpy(3.0f, *b.value(), *b.value(), v.size()));
    std::vector<float> out(v.size());
    CHECK_OK(d.read(*b.value(), 0, std::as_writable_bytes(std::span(out))));
    for (std::size_t i = 0; i < v.size(); ++i)
        CHECK(close(out[i], 4.0f * v[i]));
}

/** @brief Cópia no dispositivo e preenchimento, com deslocamentos e recusas comuns. @param d O dispositivo. */
void check_copy_fill(roda::Device &d) {
    auto a = d.create_buffer(256);
    auto b = d.create_buffer(256);
    CHECK_OK(a);
    CHECK_OK(b);
    if (!a.is_ok() || !b.is_ok())
        return;
    CHECK_OK(d.fill(*a.value(), 0, 256, 0x11223344u));
    CHECK_OK(d.fill(*a.value(), 64, 32, 0xdeadbeefu));
    CHECK_OK(d.fill(*b.value(), 0, 256, 0));
    CHECK_OK(d.copy(*a.value(), 60, *b.value(), 100, 40)); // 4 bytes do padrão 1, 32 do 2, 4 do 1
    std::vector<uint32_t> out(64);
    CHECK_OK(d.read(*b.value(), 0, std::as_writable_bytes(std::span(out))));
    for (std::size_t w = 0; w < 64; ++w) {
        uint32_t want = 0;
        if (w == 25 || w == 34)
            want = 0x11223344u;
        else if (w >= 26 && w < 34)
            want = 0xdeadbeefu;
        CHECK(out[w] == want);
    }
    // Cópia dentro do mesmo buffer, sem sobreposição, e a recusa com sobreposição.
    CHECK_OK(d.copy(*a.value(), 64, *a.value(), 192, 32));
    CHECK_ERRC(d.copy(*a.value(), 0, *a.value(), 16, 32), roda::Errc::invalid_argument);
    CHECK_ERRC(d.fill(*a.value(), 2, 8, 0), roda::Errc::invalid_argument);
    CHECK_ERRC(d.fill(*a.value(), 0, 6, 0), roda::Errc::invalid_argument);
    CHECK_ERRC(d.copy(*a.value(), 250, *b.value(), 0, 8), roda::Errc::invalid_argument);
    std::vector<uint32_t> tail(8);
    CHECK_OK(d.read(*a.value(), 192, std::as_writable_bytes(std::span(tail))));
    for (uint32_t v : tail)
        CHECK(v == 0xdeadbeefu);
}

/** @brief Quem declara relógio próprio devolve um tempo depois de um kernel. @param d O dispositivo. */
void check_device_timer(roda::Device &d) {
    if (!d.info().has_device_timer)
        return;
    auto b = d.create_buffer(4096);
    CHECK_OK(b);
    if (!b.is_ok())
        return;
    CHECK_OK(d.fill(*b.value(), 0, 4096, 0));
    CHECK_OK(d.saxpy(1.0f, *b.value(), *b.value(), 1024));
    auto t = d.last_device_time_ms();
    CHECK(t.has_value() && *t >= 0.0 && *t < 10000.0);
}

/** @brief Orçamento reduzido recusa antes do driver e volta a aceitar ao liberar. @param d O dispositivo. */
void check_budget(roda::Device &d) {
    const uint64_t used = d.memory_in_use();
    // Quanto um buffer de 4096 bytes ocupa de verdade neste dispositivo (o driver pode arredondar; D-031).
    uint64_t taken = 0;
    {
        auto probe = d.create_buffer(4096);
        CHECK_OK(probe);
        if (!probe.is_ok())
            return;
        taken = probe.value()->allocated_bytes();
        CHECK(taken >= 4096);
        CHECK(d.memory_in_use() == used + taken); // o orçamento desconta o alocado, não o pedido
    }
    CHECK(d.memory_in_use() == used); // e devolve o mesmo valor
    {
        // Um pedido de tamanho que não é múltiplo de nada: o alocado nunca é menor que o pedido.
        auto odd = d.create_buffer(1);
        CHECK_OK(odd);
        if (odd.is_ok()) {
            CHECK(odd.value()->allocated_bytes() >= 1);
            CHECK(d.memory_in_use() == used + odd.value()->allocated_bytes());
            // O Vulkan arredonda todo buffer a múltiplo de 4 bytes (gemm de meia precisão): 1 byte nunca ocupa 1.
            if (d.info().backend == "vulkan")
                CHECK(odd.value()->allocated_bytes() >= 4);
        }
    }
    d.limit_memory_budget(used + taken);
    auto big = d.create_buffer(taken + 4096);
    CHECK_ERRC(big, roda::Errc::out_of_memory);
    auto ok = d.create_buffer(4096);
    CHECK_OK(ok);
    CHECK(d.memory_in_use() == used + taken);
    auto full = d.create_buffer(4096); // cheio: o segundo não cabe
    CHECK_ERRC(full, roda::Errc::out_of_memory);
    CHECK(d.memory_in_use() == used + taken);
}

/**
 * @brief Transferência entre dois dispositivos, nos dois sentidos, em pedaços menores que o total.
 * @param a Um dispositivo. @param b Outro (ou o mesmo).
 */
void check_transfer(roda::Device &a, roda::Device &b) {
    const std::size_t n = 10007; // primo: o último pedaço sai incompleto
    std::vector<uint8_t> data(n), out(n);
    for (std::size_t i = 0; i < n; ++i)
        data[i] = static_cast<uint8_t>((i * 31 + 7) & 0xff);
    auto ba = a.create_buffer(n + 16);
    auto bb = b.create_buffer(n + 32);
    CHECK_OK(ba);
    CHECK_OK(bb);
    if (!ba.is_ok() || !bb.is_ok())
        return;
    CHECK_OK(a.write(*ba.value(), 16, std::as_bytes(std::span(data))));
    auto r = roda::transfer(*ba.value(), 16, *bb.value(), 32, n, 1000);
    CHECK_OK(r);
    if (r.is_ok()) {
        CHECK(r.value().bytes == n);
        CHECK(r.value().via_host == (&a != &b));
        CHECK(r.value().chunks == (&a != &b ? 11u : 1u));
    }
    // De volta, para outro lugar da origem.
    auto back = a.create_buffer(n);
    CHECK_OK(back);
    if (!back.is_ok())
        return;
    CHECK_OK(roda::transfer(*bb.value(), 32, *back.value(), 0, n, 4096));
    CHECK_OK(a.read(*back.value(), 0, std::as_writable_bytes(std::span(out))));
    CHECK(out == data);
    CHECK_ERRC(roda::transfer(*ba.value(), 0, *bb.value(), 40, n, 1000), roda::Errc::invalid_argument);
    CHECK_ERRC(roda::transfer(*ba.value(), 0, *bb.value(), 0, 8, 0), roda::Errc::invalid_argument);
}

/** @brief Buffer de um dispositivo recusado por outro. @param a Um. @param b Outro. */
void check_foreign(roda::Device &a, roda::Device &b) {
    auto ba = a.create_buffer(16);
    auto bb = b.create_buffer(16);
    CHECK_OK(ba);
    CHECK_OK(bb);
    if (!ba.is_ok() || !bb.is_ok())
        return;
    CHECK_ERRC(b.saxpy(1.0f, *ba.value(), *bb.value(), 4), roda::Errc::invalid_argument);
    std::byte tmp[4]{};
    CHECK_ERRC(a.write(*bb.value(), 0, tmp), roda::Errc::invalid_argument);
    // O viés da camada densa também tem dono: o de outro dispositivo é recusado (D-034).
    auto b2 = b.create_buffer(16), b3 = b.create_buffer(16);
    CHECK_OK(b2);
    CHECK_OK(b3);
    if (b2.is_ok() && b3.is_ok())
        CHECK_ERRC(b.dense(1, 1, 1, *bb.value(), *b2.value(), ba.value().get(), roda::Activation::none, *b3.value()),
                   roda::Errc::invalid_argument);
}

} // namespace

int main(int argc, char **argv) {
    const std::string only = argc > 1 ? argv[1] : "";
    roda::Registry reg = roda::Registry::with_default_backends();
    reg.probe();
    for (const auto &r : reg.reports())
        if (r.state != roda::BackendState::available)
            std::printf("backend %s: %s (%s)\n", r.name.c_str(), std::string(roda::backend_state_name(r.state)).c_str(),
                        r.detail.c_str());

    std::vector<roda::Device *> devs;
    for (roda::Device *d : reg.devices())
        if (only.empty() || d->info().backend == only)
            devs.push_back(d);
    if (devs.empty()) {
        std::printf("conformance %s: nenhum dispositivo; pulado\n", only.c_str());
        return RODA_TEST_SKIP;
    }

    // Tamanhos: 1 elemento, em volta do grupo de 64, um médio e um que passa de
    // 64 * 65535 (o mínimo garantido de maxComputeWorkGroupCount[0]): num driver com esse
    // limite, o backend Vulkan tem de dividir o despacho em fatias.
    const std::size_t sizes[] = {1, 63, 64, 65, 1000, 4097, 1u << 20, 64u * 65535u + 129u};
    for (roda::Device *d : devs) {
        std::printf("dispositivo %s: %s (driver: %s)\n", d->info().id.c_str(), d->info().name.c_str(), d->info().driver.c_str());
        for (std::size_t n : sizes)
            check_saxpy(*d, n, 1.75f);
        check_saxpy(*d, 1000, 0.0f);
        check_offsets(*d);
        check_alias(*d);
        check_copy_fill(*d);
        check_reduce_gemm(*d);
        check_gemm_dtype(*d);
        check_dense_op(*d);
        check_dense_dtype(*d);
        check_dense_smooth(*d);
        check_device_timer(*d);
    }
    roda::Device *cpu = reg.find("cpu:0");
    for (roda::Device *d : devs) {
        check_transfer(*d, *d);
        check_transfer(*cpu, *d);
        check_transfer(*d, *cpu);
        if (d != cpu)
            check_foreign(*cpu, *d);
    }
    for (roda::Device *d : devs)
        check_budget(*d); // por último: reduz o orçamento de vez
    return roda_test::finish(only.empty() ? "conformance" : ("conformance " + only).c_str());
}
