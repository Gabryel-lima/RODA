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
