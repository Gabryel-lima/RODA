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
#include "roda/log.hpp"
#include "roda/registry.hpp"
#include "roda/transfer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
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
            CHECK(big.message().find("acima do limite") != std::string::npos);
        }
    }
    // Recusas que valem em todo backend, implementado ou não: buffer pequeno e c igual a a ou b.
    CHECK_ERRC(d.gemm(2, 2, 2, *ga, *gb, *gc), roda::Errc::invalid_argument);          // buffers de 1 float
    CHECK_ERRC(d.gemm(1, 1, 1, *ga, *gb, *ga), roda::Errc::invalid_argument);          // c == a
    CHECK_ERRC(d.gemm(1, 1, 1, *ga, *gb, *gb), roda::Errc::invalid_argument);          // c == b
    CHECK_ERRC(d.gemm(SIZE_MAX / 2, 4, 1, *ga, *gb, *gc), roda::Errc::invalid_argument); // dimensões que estouram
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
    d.limit_memory_budget(used + 4096);
    auto big = d.create_buffer(8192);
    CHECK_ERRC(big, roda::Errc::out_of_memory);
    auto ok = d.create_buffer(4096);
    CHECK_OK(ok);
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
        std::printf("dispositivo %s: %s [%s]\n", d->info().id.c_str(), d->info().name.c_str(), d->info().driver.c_str());
        for (std::size_t n : sizes)
            check_saxpy(*d, n, 1.75f);
        check_saxpy(*d, 1000, 0.0f);
        check_offsets(*d);
        check_alias(*d);
        check_copy_fill(*d);
        check_reduce_gemm(*d);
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
