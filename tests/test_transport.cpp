/**
 * @file test_transport.cpp
 * @brief Testes da Fase 4 (D-009): SHA-256 e HMAC contra os vetores oficiais, leitor de bytes
 * contra entrada hostil, e servidor + backend `remote` de verdade em 127.0.0.1.
 * @details Casos de rede: operações conferidas contra a referência, transferência entre local e
 * remoto, runtime usando dispositivo remoto, chave errada, quadro adulterado, lixo no socket,
 * excesso de conexões, servidor que não responde (prazo) e servidor que cai no meio (device_lost
 * sem travar).
 */
#include "check.hpp"
#include "roda/layered.hpp"
#include "roda/log.hpp"
#include "roda/matmul.hpp"
#include "roda/model.hpp"
#include "roda/remote.hpp"
#include "roda/runtime.hpp"
#include "roda/transfer.hpp"
#include "transport/crypto.hpp"
#include "transport/wire.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <netinet/in.h>
#include <string>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

using namespace roda;
namespace tp = roda::transport;

namespace {

/** @brief Hexadecimal de um resumo. @param d Resumo. @return Texto. */
std::string hex(const tp::Digest &d) {
    std::string s;
    for (uint8_t b : d)
        s += std::format("{:02x}", b);
    return s;
}

/** @brief Bytes de um texto. @param s Texto. @return Vetor. */
std::vector<uint8_t> b(std::string_view s) { return {s.begin(), s.end()}; }

/** @brief Vetores do NIST (FIPS 180-4, exemplos) e o de um milhão de 'a'. */
void sha256_vectors() {
    CHECK(hex(tp::sha256(b(""))) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hex(tp::sha256(b("abc"))) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hex(tp::sha256(b("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"))) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    tp::Sha256 s;
    const std::vector<uint8_t> a(1000, 'a');
    for (int i = 0; i < 1000; ++i)
        s.update(a);
    CHECK(hex(s.final()) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    // Incremental em pedaços irregulares dá o mesmo que de uma vez.
    const auto all = b("The quick brown fox jumps over the lazy dog, repeatedly, to cross block boundaries 0123456789");
    tp::Sha256 inc;
    for (std::size_t i = 0; i < all.size(); i += 7)
        inc.update(std::span(all).subspan(i, std::min<std::size_t>(7, all.size() - i)));
    CHECK(inc.final() == tp::sha256(all));
}

/** @brief Vetores do NIST e entrada incremental, uma vez com SHA-NI (onde há) e outra no caminho portátil, mais a igualdade entre
 * os dois em tamanhos de 0 a 300 bytes e num bloco grande (borda de bloco, vários blocos de uma vez). */
void test_sha256() {
    std::printf("  sha256: SHA-NI %s nesta CPU\n", tp::sha_ni_supported() ? "disponível" : "ausente (só o caminho portátil)");
    sha256_vectors(); // automático: SHA-NI quando a CPU tem
    tp::set_sha_ni_enabled(false);
    sha256_vectors(); // portátil
    std::vector<uint8_t> data(4099);
    for (std::size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<uint8_t>(i * 131u + 7u);
    std::vector<tp::Digest> portable;
    for (std::size_t n = 0; n <= 300; ++n)
        portable.push_back(tp::sha256(std::span(data).first(n)));
    const tp::Digest big_portable = tp::sha256(data);
    tp::set_sha_ni_enabled(true);
    for (std::size_t n = 0; n <= 300; ++n)
        CHECK(tp::sha256(std::span(data).first(n)) == portable[n]);
    CHECK(tp::sha256(data) == big_portable);
}

/** @brief RFC 4231, casos 1, 2 e 6 (chave maior que o bloco). */
void test_hmac() {
    const std::vector<uint8_t> k1(20, 0x0b);
    CHECK(hex(tp::hmac_sha256(k1, b("Hi There"))) == "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    CHECK(hex(tp::hmac_sha256(b("Jefe"), b("what do ya want for nothing?"))) ==
          "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    const std::vector<uint8_t> k6(131, 0xaa);
    CHECK(hex(tp::hmac_sha256(k6, b("Test Using Larger Than Block-Size Key - Hash Key First"))) ==
          "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    CHECK(tp::equal_constant_time(b("abc"), b("abc")));
    CHECK(!tp::equal_constant_time(b("abc"), b("abd")));
    CHECK(!tp::equal_constant_time(b("abc"), b("ab")));
}

/** @brief O leitor nunca passa do fim e acusa sobra ou falta. */
void test_reader() {
    tp::ByteWriter w;
    w.u32(7).u64(1ull << 40).str("oi").f32(1.5f);
    tp::ByteReader r(w.data());
    CHECK(r.u32() == 7 && r.u64() == (1ull << 40) && r.str() == "oi" && r.f32() == 1.5f && r.done());
    tp::ByteReader short_r(std::span(w.data()).first(10));
    (void)short_r.u32();
    (void)short_r.u64();
    CHECK(!short_r.ok());
    // Texto que diz ter 4 GiB: recusado sem alocar.
    tp::ByteWriter liar;
    liar.u32(0xffffffffu);
    tp::ByteReader lr(liar.data());
    CHECK(lr.str().empty() && !lr.ok());
    tp::ByteReader extra(w.data());
    (void)extra.u32();
    CHECK(extra.ok() && !extra.done());
}

/** @brief Endereço PCI na lista de dispositivos (D-054): atravessa o fio; um endereço acima do limite é recusado sem alocar. */
void test_device_info_pci_address() {
    roda::DeviceInfo in;
    in.id = "vulkan:0";
    in.backend = "vulkan";
    in.name = "RX 5700";
    in.vendor_id = 0x1002;
    in.device_id = 0x731f;
    in.pci_address = "0000:03:00.0";
    tp::ByteWriter w;
    tp::put_device_info(w, in, 123);
    roda::DeviceInfo out;
    uint64_t budget = 0;
    tp::ByteReader r(w.data());
    tp::get_device_info(r, out, budget);
    CHECK(r.done() && out.pci_address == "0000:03:00.0" && out.name == "RX 5700" && out.device_id == 0x731f && budget == 123);
    // vazio (CPU, lavapipe) também atravessa
    in.pci_address.clear();
    tp::ByteWriter w2;
    tp::put_device_info(w2, in, 0);
    tp::ByteReader r2(w2.data());
    tp::get_device_info(r2, out, budget);
    CHECK(r2.done() && out.pci_address.empty());
    // hostil: servidor que manda um endereço de 100 bytes (acima de kPciAddressMaxBytes): a leitura falha e nada é guardado
    in.pci_address.assign(100, 'a');
    tp::ByteWriter w3;
    tp::put_device_info(w3, in, 0);
    roda::DeviceInfo hostile;
    tp::ByteReader r3(w3.data());
    tp::get_device_info(r3, hostile, budget);
    CHECK(!r3.ok() && hostile.pci_address.empty());
    // o limite é inclusivo: exatamente kPciAddressMaxBytes passa
    in.pci_address.assign(roda::kPciAddressMaxBytes, 'b');
    tp::ByteWriter w4;
    tp::put_device_info(w4, in, 0);
    tp::ByteReader r4(w4.data());
    tp::get_device_info(r4, out, budget);
    CHECK(r4.done() && out.pci_address.size() == roda::kPciAddressMaxBytes);
}

/**
 * @brief Cadeias do `DeviceInfo` que o servidor manda (D-060): bytes de controle, ESC, UTF-8 e NUL saem filtrados em cada um dos seis campos;
 * valores legítimos passam intactos; o limite de 4096 bytes continua inclusivo (4096 passam, 4097 são recusados).
 */
void test_device_info_text() {
    using namespace std::string_literals;
    roda::DeviceInfo in;
    in.id = "\x1b]0;x\x07v:0";
    in.backend = "vul\x1b";
    in.name = "RX \x1b[2J" "5700\x07";
    in.driver = "Mesa \xc3\xa7 24";
    in.api_version = "1.3\0.0"s;
    in.pci_address = "0000:03:\x1b.0";
    tp::ByteWriter w;
    tp::put_device_info(w, in, 0);
    roda::DeviceInfo out;
    uint64_t budget = 0;
    tp::ByteReader r(w.data());
    tp::get_device_info(r, out, budget);
    CHECK(r.done());
    CHECK(out.id == "?]0;x?v:0");
    CHECK(out.backend == "vul?");
    CHECK(out.name == "RX ?[2J5700?");
    CHECK(out.driver == "Mesa ? 24");
    CHECK(out.api_version == "1.3?.0");
    CHECK(out.pci_address == "0000:03:?.0");
    // Legítimo atravessa intacto.
    in = roda::DeviceInfo{};
    in.id = "vulkan:0";
    in.backend = "vulkan";
    in.name = "NVIDIA GeForce RTX 4050 Laptop GPU";
    in.driver = "Mesa 24.0.9-0ubuntu0.1 (LLVM 17.0.6)";
    in.api_version = "1.3.274";
    in.pci_address = "0000:03:00.0";
    tp::ByteWriter w2;
    tp::put_device_info(w2, in, 0);
    tp::ByteReader r2(w2.data());
    tp::get_device_info(r2, out, budget);
    CHECK(r2.done() && out.id == in.id && out.backend == in.backend && out.name == in.name && out.driver == in.driver &&
          out.api_version == in.api_version && out.pci_address == in.pci_address);
    // O limite de leitura não mudou: 4096 passam, 4097 são recusados.
    in.name.assign(tp::kDeviceTextMaxBytes, 'n');
    tp::ByteWriter w3;
    tp::put_device_info(w3, in, 0);
    tp::ByteReader r3(w3.data());
    tp::get_device_info(r3, out, budget);
    CHECK(r3.done() && out.name.size() == tp::kDeviceTextMaxBytes);
    in.name.assign(tp::kDeviceTextMaxBytes + 1, 'n');
    tp::ByteWriter w4;
    tp::put_device_info(w4, in, 0);
    tp::ByteReader r4(w4.data());
    tp::get_device_info(r4, out, budget);
    CHECK(!r4.ok());
    // O filtro com limite próprio: corta no máximo pedido; 0 dá vazio.
    CHECK(tp::sanitize_remote_text("abcdef", 3) == "abc");
    CHECK(tp::sanitize_remote_text("abcdef", 0).empty());
    CHECK(tp::sanitize_remote_text("a\x01\x01" "b", 2) == "a?");
}

/** @brief Chave fixa dos testes. @return 32 bytes. */
std::vector<uint8_t> test_key(uint8_t fill = 0x42) { return std::vector<uint8_t>(32, fill); }

/** @brief Registro do lado do servidor: CPU (+ Vulkan se houver). @return Com probe. */
Registry server_registry() {
    Registry reg = Registry::with_default_backends();
    reg.probe();
    return reg;
}

/** @brief Configuração de cliente para o servidor local. @param port Porta. @param key Chave. @return Config. */
RemoteConfig client_cfg(uint16_t port, std::vector<uint8_t> key, int timeout_ms = 5000) {
    RemoteConfig c;
    c.host = "127.0.0.1";
    c.port = port;
    c.key = std::move(key);
    c.timeout_ms = timeout_ms;
    return c;
}

/** @brief Opções de servidor de teste (porta escolhida pelo sistema, quadro pequeno para forçar pedaços). @return Opções. */
ServerOptions server_opt() {
    ServerOptions o;
    o.port = 0;
    o.key = test_key();
    o.max_payload = kMinMaxPayload; // 64 KiB: um buffer de 1 MiB vai em ~17 pedaços
    o.io_timeout_ms = 3000;
    return o;
}

/** @brief SAXPY remoto conferido; cópias acima do quadro (pedaços); transfer local↔remoto; erro remoto com código. */
void test_remote_ops() {
    Registry sreg = server_registry();
    Server srv(sreg, server_opt());
    CHECK_OK(srv.start());
    Registry creg;
    creg.add(make_cpu_backend());
    creg.add(make_remote_backend(client_cfg(srv.port(), test_key())));
    creg.probe();
    CHECK(creg.reports()[1].state == BackendState::available);
    CHECK(creg.reports()[1].device_count == sreg.devices().size());
    Device *rd = creg.find("remote:0");
    Device *cpu = creg.find("cpu:0");
    CHECK(rd && cpu);
    if (!rd || !cpu)
        return;
    CHECK(rd->info().name.find("127.0.0.1") != std::string::npos);
    CHECK(rd->info().has_gemm && rd->info().has_reduce_sum); // capacidades do cpu:0 do servidor chegam pela rede
    CHECK(rd->info().has_gemm_f16 && rd->info().has_gemm_bf16); // as de meia precisão também (protocolo 4, D-026)
    CHECK(rd->info().has_dense); // e a da camada densa (protocolo 5, D-034)

    const std::size_t n = (1u << 18) + 3; // 1 MiB + 12 bytes: vários pedaços, o último incompleto
    std::vector<float> x(n), y(n), out(n);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = static_cast<float>(i % 97);
        y[i] = 0.5f;
    }
    auto bx = rd->create_buffer(n * 4);
    auto by = rd->create_buffer(n * 4);
    CHECK_OK(bx);
    CHECK_OK(by);
    if (!bx.is_ok() || !by.is_ok())
        return;
    CHECK_OK(rd->write(*bx.value(), 0, std::as_bytes(std::span(x))));
    CHECK_OK(rd->write(*by.value(), 0, std::as_bytes(std::span(y))));
    CHECK_OK(rd->saxpy(3.0f, *bx.value(), *by.value(), n));
    CHECK_OK(rd->read(*by.value(), 0, std::as_writable_bytes(std::span(out))));
    std::size_t bad = 0;
    for (std::size_t i = 0; i < n; ++i)
        bad += out[i] != 3.0f * x[i] + 0.5f;
    CHECK(bad == 0);

    CHECK_OK(rd->fill(*by.value(), 0, 16, 0x01020304u));
    CHECK_OK(rd->copy(*by.value(), 0, *bx.value(), 4, 16));
    uint32_t w[6];
    CHECK_OK(rd->read(*bx.value(), 0, std::as_writable_bytes(std::span(w))));
    CHECK(w[1] == 0x01020304u && w[4] == 0x01020304u);

    // reduce_sum e gemm pela rede (D-014): mesmos resultados da CPU local, erro do outro lado com o código certo.
    {
        std::vector<float> rx(1000), expected_sum_in(1000);
        double ref = 0.0;
        for (std::size_t i = 0; i < rx.size(); ++i) {
            rx[i] = static_cast<float>(i % 13) - 6.0f;
            ref += rx[i];
        }
        auto rbx = rd->create_buffer(rx.size() * 4);
        auto rbo = rd->create_buffer(4);
        CHECK_OK(rbx);
        CHECK_OK(rbo);
        if (rbx.is_ok() && rbo.is_ok()) {
            CHECK_OK(rd->write(*rbx.value(), 0, std::as_bytes(std::span(rx))));
            CHECK_OK(rd->reduce_sum(*rbx.value(), rx.size(), *rbo.value()));
            float got = 0.0f;
            CHECK_OK(rd->read(*rbo.value(), 0, std::as_writable_bytes(std::span(&got, 1))));
            CHECK(std::fabs(static_cast<double>(got) - ref) < 1e-3);
            CHECK_ERRC(rd->reduce_sum(*rbx.value(), rx.size() + 1, *rbo.value()), Errc::invalid_argument);
        }
        const std::size_t M = 3, N = 4, K = 5;
        std::vector<float> ga(M * K), gb(K * N), gc(M * N, -1.0f);
        for (std::size_t i = 0; i < ga.size(); ++i)
            ga[i] = static_cast<float>(i) * 0.5f;
        for (std::size_t i = 0; i < gb.size(); ++i)
            gb[i] = static_cast<float>(i % 7) - 3.0f;
        auto ra = rd->create_buffer(ga.size() * 4), rb = rd->create_buffer(gb.size() * 4), rc = rd->create_buffer(gc.size() * 4);
        CHECK_OK(ra);
        CHECK_OK(rb);
        CHECK_OK(rc);
        if (ra.is_ok() && rb.is_ok() && rc.is_ok()) {
            CHECK_OK(rd->write(*ra.value(), 0, std::as_bytes(std::span(ga))));
            CHECK_OK(rd->write(*rb.value(), 0, std::as_bytes(std::span(gb))));
            CHECK_OK(rd->gemm(M, N, K, *ra.value(), *rb.value(), *rc.value()));
            CHECK_OK(rd->read(*rc.value(), 0, std::as_writable_bytes(std::span(gc))));
            std::size_t wrong = 0;
            for (std::size_t i = 0; i < M; ++i)
                for (std::size_t j = 0; j < N; ++j) {
                    double r = 0.0;
                    for (std::size_t p = 0; p < K; ++p)
                        r += static_cast<double>(ga[i * K + p]) * static_cast<double>(gb[p * N + j]);
                    wrong += std::fabs(static_cast<double>(gc[i * N + j]) - r) > 1e-4;
                }
            CHECK(wrong == 0);
            CHECK_ERRC(rd->gemm(M, N, K + 1, *ra.value(), *rb.value(), *rc.value()), Errc::invalid_argument);
        }
    }

    // Camada densa pela rede (D-034): o mesmo resultado da conta em double feita aqui, com e sem viés, com e sem ReLU.
    // O "sem viés" viaja como handle 0; se o servidor tratasse o 0 como handle comum, a chamada voltaria com erro.
    {
        const std::size_t M = 5, N = 4, K = 3;
        std::vector<float> da(M * K), db(K * N), dv(N), dc(M * N);
        for (std::size_t i = 0; i < da.size(); ++i)
            da[i] = static_cast<float>(static_cast<int>(i % 7) - 3) * 0.5f;
        for (std::size_t i = 0; i < db.size(); ++i)
            db[i] = static_cast<float>(static_cast<int>(i % 5) - 2);
        for (std::size_t j = 0; j < N; ++j)
            dv[j] = static_cast<float>(j) - 1.5f;
        auto ra = rd->create_buffer(da.size() * 4), rb = rd->create_buffer(db.size() * 4), rv = rd->create_buffer(dv.size() * 4),
             rc = rd->create_buffer(dc.size() * 4);
        CHECK_OK(ra);
        CHECK_OK(rb);
        CHECK_OK(rv);
        CHECK_OK(rc);
        if (ra.is_ok() && rb.is_ok() && rv.is_ok() && rc.is_ok()) {
            CHECK_OK(rd->write(*ra.value(), 0, std::as_bytes(std::span(da))));
            CHECK_OK(rd->write(*rb.value(), 0, std::as_bytes(std::span(db))));
            CHECK_OK(rd->write(*rv.value(), 0, std::as_bytes(std::span(dv))));
            for (const bool with_bias : {false, true})
                for (const Activation act : {Activation::none, Activation::relu}) {
                    CHECK_OK(rd->fill(*rc.value(), 0, dc.size() * 4, 0x42c60000u)); // 99.0f: resto de uma chamada não passa por resultado
                    CHECK_OK(rd->dense(M, N, K, *ra.value(), *rb.value(), with_bias ? rv.value().get() : nullptr, act, *rc.value()));
                    CHECK_OK(rd->read(*rc.value(), 0, std::as_writable_bytes(std::span(dc))));
                    std::size_t wrong = 0, cut = 0;
                    for (std::size_t i = 0; i < M; ++i)
                        for (std::size_t j = 0; j < N; ++j) {
                            double r = with_bias ? static_cast<double>(dv[j]) : 0.0;
                            for (std::size_t p = 0; p < K; ++p)
                                r += static_cast<double>(da[i * K + p]) * static_cast<double>(db[p * N + j]);
                            if (act == Activation::relu && r < 0.0) {
                                r = 0.0;
                                ++cut;
                            }
                            wrong += std::fabs(static_cast<double>(dc[i * N + j]) - r) > 1e-4;
                        }
                    CHECK(wrong == 0);
                    CHECK(act != Activation::relu || cut > 0); // o caso tem negativos para a ReLU cortar
                }
            // Erros do outro lado chegam com o código certo, e a validação local barra antes da rede.
            CHECK_ERRC(rd->dense(M, N, K + 1, *ra.value(), *rb.value(), nullptr, Activation::none, *rc.value()), Errc::invalid_argument);
            CHECK_ERRC(rd->dense(M, N, K, *ra.value(), *rb.value(), nullptr, static_cast<Activation>(9), *rc.value()), Errc::invalid_argument);
        }
    }

    // gemm em meia precisão pela rede (D-026): o mesmo resultado, bit a bit, da CPU local (as duas são a referência em double).
    for (DType t : {DType::f16, DType::bf16}) {
        const std::size_t M = 5, N = 7, K = 6; // M*N ímpar
        std::vector<uint16_t> ha(M * K), hb(K * N), want(M * N), got(M * N, 0x5555);
        for (std::size_t i = 0; i < ha.size(); ++i)
            ha[i] = float_to_half_bits(t, static_cast<float>(static_cast<int>(i % 9) - 4) * 0.25f);
        for (std::size_t i = 0; i < hb.size(); ++i)
            hb[i] = float_to_half_bits(t, static_cast<float>(static_cast<int>(i % 5) - 2) * 0.5f);
        auto lbuf = [&](Device &d, const std::vector<uint16_t> &v) {
            auto b = d.create_buffer(v.size() * 2);
            CHECK_OK(b);
            if (b.is_ok())
                CHECK_OK(d.write(*b.value(), 0, std::as_bytes(std::span(v))));
            return std::move(b).value();
        };
        auto la = lbuf(*cpu, ha), lb2 = lbuf(*cpu, hb), lc = lbuf(*cpu, got);
        auto qa = lbuf(*rd, ha), qb = lbuf(*rd, hb), qc = lbuf(*rd, got);
        if (la && lb2 && lc && qa && qb && qc) {
            CHECK_OK(cpu->gemm(t, M, N, K, *la, *lb2, *lc));
            CHECK_OK(cpu->read(*lc, 0, std::as_writable_bytes(std::span(want))));
            CHECK_OK(rd->gemm(t, M, N, K, *qa, *qb, *qc));
            CHECK_OK(rd->read(*qc, 0, std::as_writable_bytes(std::span(got))));
            CHECK(got == want);
            CHECK(want[0] != 0x5555); // a conta aconteceu
            CHECK_ERRC(rd->gemm(t, M, N, K + 1, *qa, *qb, *qc), Errc::invalid_argument); // buffer pequeno: conferido aqui
        }
    }

    // dense em meia precisão pela rede (D-066): o mesmo resultado, bit a bit, da CPU local, e perto da conta em double feita aqui.
    CHECK(rd->info().has_dense_f16 && rd->info().has_dense_bf16);
    for (DType t : {DType::f16, DType::bf16}) {
        const std::size_t M = 5, N = 7, K = 6; // M*N ímpar
        std::vector<uint16_t> ha(M * K), hb(K * N), hv(N), got(M * N, 0x5555), want(M * N);
        std::vector<double> fa(M * K), fb(K * N), fv(N);
        for (std::size_t i = 0; i < ha.size(); ++i) {
            fa[i] = static_cast<double>(static_cast<int>(i % 9) - 4) * 0.25;
            ha[i] = float_to_half_bits(t, static_cast<float>(fa[i]));
        }
        for (std::size_t i = 0; i < hb.size(); ++i) {
            fb[i] = static_cast<double>(static_cast<int>(i % 5) - 2) * 0.5;
            hb[i] = float_to_half_bits(t, static_cast<float>(fb[i]));
        }
        for (std::size_t j = 0; j < N; ++j) {
            fv[j] = (static_cast<double>(j) - 3.0) * 0.375;
            hv[j] = float_to_half_bits(t, static_cast<float>(fv[j]));
        }
        auto lbuf = [&](Device &d, const std::vector<uint16_t> &v) {
            auto b = d.create_buffer(v.size() * 2);
            CHECK_OK(b);
            if (b.is_ok())
                CHECK_OK(d.write(*b.value(), 0, std::as_bytes(std::span(v))));
            return std::move(b).value();
        };
        auto la = lbuf(*cpu, ha), lb2 = lbuf(*cpu, hb), lv = lbuf(*cpu, hv), lc = lbuf(*cpu, got);
        auto qa = lbuf(*rd, ha), qb = lbuf(*rd, hb), qv = lbuf(*rd, hv), qc = lbuf(*rd, got);
        if (la && lb2 && lv && lc && qa && qb && qv && qc)
            for (const bool with_bias : {false, true})
                for (const Activation act : {Activation::none, Activation::relu}) {
                    std::fill(got.begin(), got.end(), uint16_t{0x5555}); // resto que só some se a conta escrever
                    CHECK_OK(cpu->write(*lc, 0, std::as_bytes(std::span(got))));
                    CHECK_OK(rd->write(*qc, 0, std::as_bytes(std::span(got))));
                    CHECK_OK(cpu->dense(t, M, N, K, *la, *lb2, with_bias ? lv.get() : nullptr, act, *lc));
                    CHECK_OK(cpu->read(*lc, 0, std::as_writable_bytes(std::span(want))));
                    CHECK_OK(rd->dense(t, M, N, K, *qa, *qb, with_bias ? qv.get() : nullptr, act, *qc));
                    CHECK_OK(rd->read(*qc, 0, std::as_writable_bytes(std::span(got))));
                    CHECK(got == want);
                    std::size_t wrong = 0, cut = 0;
                    for (std::size_t i = 0; i < M; ++i)
                        for (std::size_t j = 0; j < N; ++j) {
                            double r = with_bias ? fv[j] : 0.0;
                            for (std::size_t q = 0; q < K; ++q)
                                r += fa[i * K + q] * fb[q * N + j];
                            if (act == Activation::relu && r < 0.0) {
                                r = 0.0;
                                ++cut;
                            }
                            const double g = static_cast<double>(half_bits_to_float(t, got[i * N + j]));
                            wrong += std::fabs(g - r) > 0.01 * std::fabs(r) + 1e-6;
                        }
                    CHECK(wrong == 0);
                    CHECK(act != Activation::relu || cut > 0);
                }
        if (qa && qb && qc) {
            CHECK_ERRC(rd->dense(t, M, N, K + 1, *qa, *qb, nullptr, Activation::none, *qc), Errc::invalid_argument);
            CHECK_ERRC(rd->dense(t, M, N, K, *qa, *qb, nullptr, static_cast<Activation>(9), *qc), Errc::invalid_argument);
        }
    }

    // Sigmoide e GELU pela rede (D-076): o mesmo resultado, bit a bit, da CPU local (as duas são a referência em double), em f32 e em f16.
    {
        const std::size_t M = 4, N = 5, K = 3;
        std::vector<float> fa(M * K), fb(K * N), fv(N), got(M * N), want(M * N);
        for (std::size_t i = 0; i < fa.size(); ++i)
            fa[i] = static_cast<float>(static_cast<int>(i % 9) - 4) * 0.5f;
        for (std::size_t i = 0; i < fb.size(); ++i)
            fb[i] = static_cast<float>(static_cast<int>(i % 7) - 3) * 0.5f;
        for (std::size_t j = 0; j < N; ++j)
            fv[j] = static_cast<float>(j) - 2.0f;
        const auto mk = [&](Device &dev, const std::vector<float> &v) {
            auto b = dev.create_buffer(v.size() * 4);
            CHECK_OK(b);
            if (b.is_ok())
                CHECK_OK(dev.write(*b.value(), 0, std::as_bytes(std::span(v))));
            return std::move(b).value();
        };
        auto la = mk(*cpu, fa), lb2 = mk(*cpu, fb), lv = mk(*cpu, fv), lc = mk(*cpu, got);
        auto qa = mk(*rd, fa), qb = mk(*rd, fb), qv = mk(*rd, fv), qc = mk(*rd, got);
        if (la && lb2 && lv && lc && qa && qb && qv && qc)
            for (const Activation act : {Activation::sigmoid, Activation::gelu}) {
                CHECK_OK(cpu->dense(M, N, K, *la, *lb2, lv.get(), act, *lc));
                CHECK_OK(cpu->read(*lc, 0, std::as_writable_bytes(std::span(want))));
                CHECK_OK(rd->dense(M, N, K, *qa, *qb, qv.get(), act, *qc));
                CHECK_OK(rd->read(*qc, 0, std::as_writable_bytes(std::span(got))));
                CHECK(got == want);
                // A conta não é a identidade nem a ReLU: o sigmoide fica entre 0 e 1, e o GELU vale perto de 0 nos negativos.
                bool in_unit = true;
                for (float val : want)
                    in_unit = in_unit && val >= 0.0f && (act != Activation::sigmoid || val <= 1.0f);
                CHECK(act != Activation::sigmoid || in_unit);
            }
        for (DType t : {DType::f16}) {
            std::vector<uint16_t> ha(M * K), hb(K * N), hv(N), hgot(M * N, 0x5555), hwant(M * N);
            for (std::size_t i = 0; i < ha.size(); ++i)
                ha[i] = float_to_half_bits(t, fa[i]);
            for (std::size_t i = 0; i < hb.size(); ++i)
                hb[i] = float_to_half_bits(t, fb[i]);
            for (std::size_t j = 0; j < N; ++j)
                hv[j] = float_to_half_bits(t, fv[j]);
            const auto mh = [&](Device &dev, const std::vector<uint16_t> &v) {
                auto b = dev.create_buffer(v.size() * 2);
                CHECK_OK(b);
                if (b.is_ok())
                    CHECK_OK(dev.write(*b.value(), 0, std::as_bytes(std::span(v))));
                return std::move(b).value();
            };
            auto xa = mh(*cpu, ha), xb = mh(*cpu, hb), xv = mh(*cpu, hv), xc = mh(*cpu, hgot);
            auto ya = mh(*rd, ha), yb = mh(*rd, hb), yv = mh(*rd, hv), yc = mh(*rd, hgot);
            if (xa && xb && xv && xc && ya && yb && yv && yc)
                for (const Activation act : {Activation::sigmoid, Activation::gelu}) {
                    CHECK_OK(cpu->dense(t, M, N, K, *xa, *xb, xv.get(), act, *xc));
                    CHECK_OK(cpu->read(*xc, 0, std::as_writable_bytes(std::span(hwant))));
                    CHECK_OK(rd->dense(t, M, N, K, *ya, *yb, yv.get(), act, *yc));
                    CHECK_OK(rd->read(*yc, 0, std::as_writable_bytes(std::span(hgot))));
                    CHECK(hgot == hwant);
                }
        }
    }

    // Erro do outro lado chega com o código certo e não derruba a sessão.
    CHECK_ERRC(rd->create_buffer(SIZE_MAX / 2), Errc::out_of_memory);
    CHECK_ERRC(rd->fill(*bx.value(), 2, 8, 0), Errc::invalid_argument); // conferido aqui, nem vai à rede
    CHECK_OK(rd->fill(*bx.value(), 0, 8, 0));

    // Local → remoto → local.
    auto lb = cpu->create_buffer(n * 4);
    auto back = cpu->create_buffer(n * 4);
    CHECK_OK(cpu->write(*lb.value(), 0, std::as_bytes(std::span(x))));
    CHECK_OK(transfer(*lb.value(), 0, *by.value(), 0, n * 4, 100000));
    CHECK_OK(transfer(*by.value(), 0, *back.value(), 0, n * 4));
    std::vector<float> round(n);
    CHECK_OK(cpu->read(*back.value(), 0, std::as_writable_bytes(std::span(round))));
    CHECK(round == x);

    // Buffers liberados no servidor quando o cliente os destrói.
    Device *sdev = sreg.find("cpu:0");
    const uint64_t before = sdev->memory_in_use();
    bx = Status(Errc::internal, "x");
    CHECK(sdev->memory_in_use() == before - n * 4);
    srv.stop();
}

/** @brief O runtime distribui entre local e remoto como se fossem iguais. */
void test_runtime_with_remote() {
    Registry sreg = server_registry();
    Server srv(sreg, server_opt());
    CHECK_OK(srv.start());
    Registry creg;
    creg.add(make_cpu_backend());
    creg.add(make_remote_backend(client_cfg(srv.port(), test_key())));
    creg.probe();
    Runtime rt(creg);
    std::vector<std::future<TaskResult>> futs;
    for (int i = 0; i < 16; ++i)
        futs.push_back(rt.submit([](Device &d) -> Status {
            auto bb = d.create_buffer(4096);
            if (!bb.is_ok())
                return bb.status();
            return d.fill(*bb.value(), 0, 4096, 7);
        }));
    int ok = 0;
    for (auto &f : futs)
        ok += f.get().status.is_ok();
    CHECK(ok == 16);
    srv.stop();
}

/** @brief Prazo máximo, em ms (1 a 60000), para o servidor de teste mudar de estado depois de o cliente agir; só limita a espera, o caso termina assim que o evento ocorre. */
constexpr int kServerEventDeadlineMs = 5000;

/**
 * @brief Espera, pelo evento e não por um tempo fixo, o servidor ficar com no máximo `n` conexões abertas.
 * @details As threads do servidor soltam a vaga de uma conexão fechada **depois** do cliente; sob CPU disputada isso demora, e uma conexão nova
 * além de `max_connections` é fechada na hora (achado de 2026-11-15: `test_hostile_frames`).
 * @param srv Servidor de teste.
 * @param n Número máximo de conexões abertas aceito (0 a 64).
 * @return true se chegou a `n` ou menos dentro de ::kServerEventDeadlineMs.
 */
bool wait_active_at_most(Server &srv, unsigned n) {
    for (int i = 0; i < kServerEventDeadlineMs / 10 && srv.stats().active > n; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return srv.stats().active <= n;
}

/**
 * @brief Espera, pelo evento, o servidor contar `n` recusas de autenticação.
 * @param srv Servidor de teste.
 * @param n Recusas esperadas (1 a 64).
 * @return true se o contador chegou a `n` dentro de ::kServerEventDeadlineMs.
 */
bool wait_auth_failures(Server &srv, uint64_t n) {
    for (int i = 0; i < kServerEventDeadlineMs / 10 && srv.stats().auth_failures < n; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return srv.stats().auth_failures >= n;
}

/** @brief Chave errada: o probe falha com unavailable e o servidor conta a recusa. */
void test_wrong_key() {
    Registry sreg = server_registry();
    Server srv(sreg, server_opt());
    CHECK_OK(srv.start());
    Registry creg;
    creg.add(make_remote_backend(client_cfg(srv.port(), test_key(0x43))));
    creg.probe();
    CHECK(creg.reports()[0].state == BackendState::unavailable);
    CHECK(creg.reports()[0].detail.find("key") != std::string::npos);
    CHECK(wait_auth_failures(srv, 1)); // a thread do servidor conta ao sair: espera o contador, não um tempo
    CHECK(srv.stats().auth_failures == 1);
    CHECK(creg.devices().empty());
    srv.stop();
}

/**
 * @brief Cliente cru: conecta, faz o aperto de mão com a chave certa e devolve a conexão.
 * @param port Porta. @param key Chave.
 * @return A conexão autenticada (fechada se falhou).
 */
tp::Connection raw_session(uint16_t port, const std::vector<uint8_t> &key) {
    auto c = tp::Connection::connect_to("127.0.0.1", port, 2000);
    if (!c.is_ok())
        return {};
    tp::Connection conn = std::move(c).value();
    uint8_t nc[32] = {1};
    tp::ByteWriter hello;
    hello.u32(tp::kProtocolVersion).bytes(nc);
    (void)conn.send(tp::MsgType::hello, 0, hello.data(), {}, 2000);
    auto ch = conn.recv(256, 2000);
    if (!ch.is_ok())
        return {};
    tp::ByteReader r(ch.value().payload);
    auto ns = r.bytes(32);
    std::vector<uint8_t> ns_v(ns.begin(), ns.end());
    auto cat = [](std::string_view tag, std::span<const uint8_t> a, std::span<const uint8_t> bb) {
        std::vector<uint8_t> v(tag.begin(), tag.end());
        v.insert(v.end(), a.begin(), a.end());
        v.insert(v.end(), bb.begin(), bb.end());
        return v;
    };
    (void)conn.send(tp::MsgType::auth, 0, tp::hmac_sha256(key, cat("roda-client", ns_v, nc)), {}, 2000);
    conn.start_session(tp::hmac_sha256(key, cat("roda-c2s", nc, ns_v)), tp::hmac_sha256(key, cat("roda-s2c", nc, ns_v)));
    auto ok = conn.recv(256, 2000);
    if (!ok.is_ok() || ok.value().type != tp::MsgType::auth_ok)
        return {};
    return conn;
}

/** @brief Quadro com HMAC errado, lixo no socket, tipo proibido e handle alheio: nada passa. */
void test_hostile_frames() {
    Registry sreg = server_registry();
    Server srv(sreg, server_opt());
    CHECK_OK(srv.start());

    // Sessão válida: ping responde.
    tp::Connection good = raw_session(srv.port(), test_key());
    CHECK(good.is_open());
    CHECK_OK(good.send(tp::MsgType::ping, 9, {}, {}, 2000));
    auto pong = good.recv(1024, 2000);
    CHECK(pong.is_ok() && pong.value().type == tp::MsgType::ok && pong.value().request_id == 9);

    // Handle que nunca foi criado: erro, sessão continua.
    tp::ByteWriter fr;
    fr.u64(12345);
    CHECK_OK(good.send(tp::MsgType::free_buffer, 10, fr.data(), {}, 2000));
    auto e = good.recv(1024, 2000);
    CHECK(e.is_ok() && e.value().type == tp::MsgType::error);
    // Pedido malformado (bytes a mais): erro, sessão continua.
    tp::ByteWriter junk;
    junk.u8(1);
    CHECK_OK(good.send(tp::MsgType::ping, 11, junk.data(), {}, 2000));
    auto e2 = good.recv(1024, 2000);
    CHECK(e2.is_ok() && e2.value().type == tp::MsgType::error);

    // HMAC errado: sessão com outra chave de envio. O servidor fecha; a resposta nunca vem.
    tp::Connection forged = raw_session(srv.port(), test_key());
    forged.start_session(tp::Digest{}, tp::Digest{});
    CHECK_OK(forged.send(tp::MsgType::ping, 1, {}, {}, 2000));
    auto none = forged.recv(1024, 2000);
    CHECK(!none.is_ok());

    // Quadro acima do limite do servidor (64 KiB + folga): fechado sem resposta, mesmo com HMAC certo.
    tp::Connection big = raw_session(srv.port(), test_key());
    CHECK(big.is_open());
    const std::vector<uint8_t> huge(200u << 10, 0);
    (void)big.send(tp::MsgType::ping, 2, huge, {}, 2000);
    auto refused = big.recv(1024, 2000);
    CHECK(!refused.is_ok());

    // Lixo antes do aperto de mão.
    {
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(srv.port());
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        CHECK(::connect(fd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
        const char trash[] = "GET / HTTP/1.1\r\n\r\n";
        CHECK(::send(fd, trash, sizeof trash, MSG_NOSIGNAL) > 0);
        char buf[16];
        CHECK(::recv(fd, buf, sizeof buf, 0) <= 0); // fechada sem resposta útil
        ::close(fd);
    }
    // Depois de tudo isso, a sessão boa ainda funciona e um cliente novo entra. As conexões hostis já foram fechadas pelo servidor, mas as threads
    // dele só soltam a vaga depois: com max_connections = 4, entrar antes disso seria recusado por excesso (e não por defeito do caminho testado).
    CHECK(wait_active_at_most(srv, 1)); // só a sessão boa continua aberta
    CHECK_OK(good.send(tp::MsgType::ping, 12, {}, {}, 2000));
    CHECK(good.recv(1024, 2000).is_ok());
    Registry creg;
    creg.add(make_remote_backend(client_cfg(srv.port(), test_key())));
    creg.probe();
    CHECK(creg.reports()[0].state == BackendState::available);
    srv.stop();
}

/**
 * @brief Cria um buffer pelo cliente cru.
 * @param c Conexão autenticada. @param id Id do pedido. @param dev Índice do dispositivo na lista do servidor. @param bytes Tamanho.
 * @return O handle (u64), ou 0 se o servidor recusou.
 */
uint64_t raw_create(tp::Connection &c, uint32_t id, uint32_t dev, uint64_t bytes) {
    tp::ByteWriter w;
    w.u32(dev).u64(bytes);
    if (!c.send(tp::MsgType::create_buffer, id, w.data(), {}, 2000).is_ok())
        return 0;
    auto r = c.recv(1024, 2000);
    if (!r.is_ok() || r.value().type != tp::MsgType::ok || r.value().payload.size() < 17)
        return 0;
    tp::ByteReader rd(r.value().payload);
    (void)rd.u8();
    (void)rd.f64();
    return rd.u64();
}

/**
 * @brief Casos hostis das operações novas (reduce_sum, gemm, gemm_dtype, dense, dense_dtype): cada defesa tem um caso que cai sem ela.
 * @details Defesas: bytes a mais ou faltando no pedido (`ByteReader::done`), handles inexistentes, dimensões que
 *          estouram, e o limite de multiplicações (sem ele, o servidor faria ~1,3 bilhão de contas antes de
 *          responder e o cliente estouraria o prazo). A sessão tem de continuar viva depois de cada recusa.
 */
void test_hostile_new_ops() {
    Registry sreg = server_registry();
    Server srv(sreg, server_opt());
    CHECK_OK(srv.start());
    tp::Connection c = raw_session(srv.port(), test_key());
    CHECK(c.is_open());
    uint32_t id = 100;
    auto expect_error = [&](tp::MsgType t, tp::ByteWriter &w, const char *what) {
        CHECK_OK(c.send(t, ++id, w.data(), {}, 2000));
        auto r = c.recv(1024, 3000);
        const bool ok = r.is_ok() && r.value().type == tp::MsgType::error && r.value().request_id == id;
        if (!ok)
            std::fprintf(stderr, "  caso hostil '%s': esperava erro com sessão viva\n", what);
        CHECK(ok);
        return ok;
    };
    const uint64_t a = raw_create(c, ++id, 0, 1100ull * 1100 * 4), b = raw_create(c, ++id, 0, 1100ull * 1100 * 4),
                   o = raw_create(c, ++id, 0, 1100ull * 1100 * 4);
    CHECK(a && b && o);
    if (!(a && b && o))
        return;

    tp::ByteWriter w;
    w.u64(999999).u64(999998).u64(999997).u64(1).u64(1).u64(1); // handles que nunca existiram
    expect_error(tp::MsgType::gemm, w, "gemm com handles inexistentes");
    tp::ByteWriter w2;
    w2.u64(999999).u64(o).u64(4);
    expect_error(tp::MsgType::reduce_sum, w2, "reduce_sum com handle inexistente");

    tp::ByteWriter extra; // bytes a mais no fim: pedido malformado
    extra.u64(a).u64(b).u64(o).u64(1).u64(1).u64(1).u8(0);
    expect_error(tp::MsgType::gemm, extra, "gemm com bytes a mais");
    tp::ByteWriter extra2;
    extra2.u64(a).u64(o).u64(4).u8(0);
    expect_error(tp::MsgType::reduce_sum, extra2, "reduce_sum com bytes a mais");
    tp::ByteWriter shortw; // faltando o k
    shortw.u64(a).u64(b).u64(o).u64(1).u64(1);
    expect_error(tp::MsgType::gemm, shortw, "gemm truncado");

    tp::ByteWriter huge; // m*n*k estoura 64 bits
    huge.u64(a).u64(b).u64(o).u64(1ull << 40).u64(1ull << 40).u64(1ull << 40);
    expect_error(tp::MsgType::gemm, huge, "gemm com dimensões que estouram");
    tp::ByteWriter huge_n; // n enorme em reduce_sum: tamanho em bytes estoura
    huge_n.u64(a).u64(o).u64(~0ull);
    expect_error(tp::MsgType::reduce_sum, huge_n, "reduce_sum com n que estoura");

    // Limite de multiplicações: buffers legítimos (1100x1100 floats), 1100^3 > 2^30. Tem de voltar erro
    // na hora; sem o limite, o servidor calcularia ~1,3 bilhão de MACs e o recv de 3 s estouraria.
    tp::ByteWriter limit;
    limit.u64(a).u64(b).u64(o).u64(1100).u64(1100).u64(1100);
    const auto t0 = std::chrono::steady_clock::now();
    expect_error(tp::MsgType::gemm, limit, "gemm acima do limite de multiplicações");
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(ms < 1500.0);

    // gemm_dtype (D-026): cada defesa tem um caso que cai sem ela. Os buffers acima são grandes de sobra para meia precisão.
    const uint8_t f16 = static_cast<uint8_t>(DType::f16), bf16 = static_cast<uint8_t>(DType::bf16);
    tp::ByteWriter gd0; // handles que nunca existiram
    gd0.u8(f16).u64(999999).u64(999998).u64(999997).u64(1).u64(1).u64(1);
    expect_error(tp::MsgType::gemm_dtype, gd0, "gemm_dtype com handles inexistentes");
    for (uint8_t bad : {uint8_t{0}, uint8_t{3}, uint8_t{255}}) { // f32 tem a operação própria; o resto não existe
        tp::ByteWriter w3;
        w3.u8(bad).u64(a).u64(b).u64(o).u64(1).u64(1).u64(1);
        expect_error(tp::MsgType::gemm_dtype, w3, "gemm_dtype com tipo de dado inválido");
    }
    tp::ByteWriter gd_extra; // bytes a mais no fim
    gd_extra.u8(f16).u64(a).u64(b).u64(o).u64(1).u64(1).u64(1).u8(0);
    expect_error(tp::MsgType::gemm_dtype, gd_extra, "gemm_dtype com bytes a mais");
    tp::ByteWriter gd_short; // sem o k
    gd_short.u8(f16).u64(a).u64(b).u64(o).u64(1).u64(1);
    expect_error(tp::MsgType::gemm_dtype, gd_short, "gemm_dtype truncado");
    tp::ByteWriter gd_empty; // nem o tipo
    expect_error(tp::MsgType::gemm_dtype, gd_empty, "gemm_dtype vazio");
    tp::ByteWriter gd_huge;
    gd_huge.u8(bf16).u64(a).u64(b).u64(o).u64(1ull << 40).u64(1ull << 40).u64(1ull << 40);
    expect_error(tp::MsgType::gemm_dtype, gd_huge, "gemm_dtype com dimensões que estouram");
    tp::ByteWriter gd_limit; // 1100^3 passa de 2^30: recusado antes da conta, e rápido
    gd_limit.u8(f16).u64(a).u64(b).u64(o).u64(1100).u64(1100).u64(1100);
    const auto t1 = std::chrono::steady_clock::now();
    expect_error(tp::MsgType::gemm_dtype, gd_limit, "gemm_dtype acima do limite de multiplicações");
    const double gd_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    CHECK(gd_ms < 1500.0);
    tp::ByteWriter gd_big; // pede mais elementos do que o buffer tem (em bytes de 2): conferido pela base com o tamanho do tipo
    gd_big.u8(f16).u64(a).u64(b).u64(o).u64(1100).u64(1100).u64(1101);
    expect_error(tp::MsgType::gemm_dtype, gd_big, "gemm_dtype maior que os buffers");

    // dense (D-034): cada defesa tem um caso que cai sem ela. Campos: act u8, a, b, bias (0 = sem viés), c, m, n, k.
    const uint8_t relu = static_cast<uint8_t>(Activation::relu);
    tp::ByteWriter dn0; // handles que nunca existiram
    dn0.u8(relu).u64(999999).u64(999998).u64(0).u64(999997).u64(1).u64(1).u64(1);
    expect_error(tp::MsgType::dense, dn0, "dense com handles inexistentes");
    tp::ByteWriter dn_bias; // só o viés inexistente: um handle diferente de 0 tem de existir
    dn_bias.u8(relu).u64(a).u64(b).u64(999996).u64(o).u64(1).u64(1).u64(1);
    expect_error(tp::MsgType::dense, dn_bias, "dense com viés inexistente");
    for (uint8_t bad : {uint8_t{4}, uint8_t{5}, uint8_t{255}}) { // só 0 a 3 (none, relu, sigmoid, gelu) existem
        tp::ByteWriter w3;
        w3.u8(bad).u64(a).u64(b).u64(0).u64(o).u64(1).u64(1).u64(1);
        expect_error(tp::MsgType::dense, w3, "dense com ativação inválida");
    }
    tp::ByteWriter dn_extra; // bytes a mais no fim
    dn_extra.u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1).u64(1).u64(1).u8(0);
    expect_error(tp::MsgType::dense, dn_extra, "dense com bytes a mais");
    tp::ByteWriter dn_short; // sem o k
    dn_short.u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1).u64(1);
    expect_error(tp::MsgType::dense, dn_short, "dense truncado");
    tp::ByteWriter dn_empty; // nem a ativação
    expect_error(tp::MsgType::dense, dn_empty, "dense vazio");
    tp::ByteWriter dn_huge; // m*n*k estoura 64 bits
    dn_huge.u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1ull << 40).u64(1ull << 40).u64(1ull << 40);
    expect_error(tp::MsgType::dense, dn_huge, "dense com dimensões que estouram");
    tp::ByteWriter dn_limit; // 1100^3 passa de 2^30: recusado antes da conta, e rápido
    dn_limit.u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1100).u64(1100).u64(1100);
    const auto t2 = std::chrono::steady_clock::now();
    expect_error(tp::MsgType::dense, dn_limit, "dense acima do limite de multiplicações");
    const double dn_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t2).count();
    CHECK(dn_ms < 1500.0);
    tp::ByteWriter dn_big; // A e B precisariam de 1100 x 1101 floats e têm 1100 x 1100
    dn_big.u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1100).u64(1100).u64(1101);
    expect_error(tp::MsgType::dense, dn_big, "dense maior que os buffers");
    tp::ByteWriter dn_k0; // k = 0: recusado (no gemm ele zeraria C)
    dn_k0.u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1).u64(1).u64(0);
    expect_error(tp::MsgType::dense, dn_k0, "dense com k zero");
    tp::ByteWriter dn_alias; // o viés é o próprio destino
    dn_alias.u8(relu).u64(a).u64(b).u64(o).u64(o).u64(1).u64(1).u64(1);
    expect_error(tp::MsgType::dense, dn_alias, "dense com o viés igual ao destino");
    // E o pedido legítimo, com handle de viés 0, é aceito na mesma sessão: as recusas acima não vêm de um servidor
    // que recusa tudo.
    tp::ByteWriter dn_ok;
    dn_ok.u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1).u64(1).u64(1);
    CHECK_OK(c.send(tp::MsgType::dense, ++id, dn_ok.data(), {}, 2000));
    auto dn_reply = c.recv(1024, 3000);
    CHECK(dn_reply.is_ok() && dn_reply.value().type == tp::MsgType::ok && dn_reply.value().request_id == id);

    // dense_dtype (D-066): campos dtype u8, act u8, a, b, bias (0 = sem viés), c, m, n, k.
    tp::ByteWriter dt0; // handles que nunca existiram
    dt0.u8(f16).u8(relu).u64(999999).u64(999998).u64(0).u64(999997).u64(1).u64(1).u64(1);
    expect_error(tp::MsgType::dense_dtype, dt0, "dense_dtype com handles inexistentes");
    tp::ByteWriter dt_bias; // só o viés inexistente
    dt_bias.u8(f16).u8(relu).u64(a).u64(b).u64(999996).u64(o).u64(1).u64(1).u64(1);
    expect_error(tp::MsgType::dense_dtype, dt_bias, "dense_dtype com viés inexistente");
    for (uint8_t bad : {uint8_t{0}, uint8_t{3}, uint8_t{255}}) { // f32 tem a operação própria; o resto não existe
        tp::ByteWriter w3;
        w3.u8(bad).u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1).u64(1).u64(1);
        expect_error(tp::MsgType::dense_dtype, w3, "dense_dtype com tipo de dado inválido");
    }
    for (uint8_t bad : {uint8_t{4}, uint8_t{5}, uint8_t{255}}) {
        tp::ByteWriter w3;
        w3.u8(f16).u8(bad).u64(a).u64(b).u64(0).u64(o).u64(1).u64(1).u64(1);
        expect_error(tp::MsgType::dense_dtype, w3, "dense_dtype com ativação inválida");
    }
    tp::ByteWriter dt_extra;
    dt_extra.u8(f16).u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1).u64(1).u64(1).u8(0);
    expect_error(tp::MsgType::dense_dtype, dt_extra, "dense_dtype com bytes a mais");
    tp::ByteWriter dt_short; // sem o k
    dt_short.u8(f16).u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1).u64(1);
    expect_error(tp::MsgType::dense_dtype, dt_short, "dense_dtype truncado");
    tp::ByteWriter dt_empty;
    expect_error(tp::MsgType::dense_dtype, dt_empty, "dense_dtype vazio");
    tp::ByteWriter dt_huge;
    dt_huge.u8(bf16).u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1ull << 40).u64(1ull << 40).u64(1ull << 40);
    expect_error(tp::MsgType::dense_dtype, dt_huge, "dense_dtype com dimensões que estouram");
    tp::ByteWriter dt_limit; // 1100^3 passa de 2^30: recusado antes da conta, e rápido
    dt_limit.u8(f16).u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1100).u64(1100).u64(1100);
    const auto t3 = std::chrono::steady_clock::now();
    expect_error(tp::MsgType::dense_dtype, dt_limit, "dense_dtype acima do limite de multiplicações");
    const double dt_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t3).count();
    CHECK(dt_ms < 1500.0);
    tp::ByteWriter dt_big; // pede mais elementos do que o buffer tem
    dt_big.u8(f16).u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1100).u64(1100).u64(1101);
    expect_error(tp::MsgType::dense_dtype, dt_big, "dense_dtype maior que os buffers");
    tp::ByteWriter dt_k0;
    dt_k0.u8(f16).u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1).u64(1).u64(0);
    expect_error(tp::MsgType::dense_dtype, dt_k0, "dense_dtype com k zero");
    tp::ByteWriter dt_alias; // o viés é o próprio destino
    dt_alias.u8(f16).u8(relu).u64(a).u64(b).u64(o).u64(o).u64(1).u64(1).u64(1);
    expect_error(tp::MsgType::dense_dtype, dt_alias, "dense_dtype com o viés igual ao destino");
    tp::ByteWriter dt_ok; // o pedido legítimo é aceito na mesma sessão
    dt_ok.u8(bf16).u8(relu).u64(a).u64(b).u64(0).u64(o).u64(1).u64(1).u64(1);
    CHECK_OK(c.send(tp::MsgType::dense_dtype, ++id, dt_ok.data(), {}, 2000));
    auto dt_reply = c.recv(1024, 3000);
    CHECK(dt_reply.is_ok() && dt_reply.value().type == tp::MsgType::ok && dt_reply.value().request_id == id);

    // Depois de tudo isso a sessão ainda responde.
    CHECK_OK(c.send(tp::MsgType::ping, ++id, {}, {}, 2000));
    auto pong = c.recv(1024, 2000);
    CHECK(pong.is_ok() && pong.value().type == tp::MsgType::ok);
    srv.stop();
}

/** @brief Cada lado confere a prova do outro: cliente sem a chave não entra; servidor sem a chave é recusado. */
void test_both_sides_verify() {
    Registry sreg = server_registry();
    Server srv(sreg, server_opt());
    CHECK_OK(srv.start());
    // Cliente cru que ignora a prova do servidor e manda uma prova feita com outra chave.
    tp::Connection intruder = raw_session(srv.port(), test_key(0x99));
    CHECK(!intruder.is_open());
    // O que prova que o **servidor** recusou (e não só o cliente que não conferiu a resposta):
    // a contagem de recusas dele. Espera a thread da conexão terminar.
    CHECK(wait_auth_failures(srv, 1));
    CHECK(srv.stats().auth_failures == 1);
    srv.stop();

    // Servidor falso: responde o desafio com prova inventada; o cliente tem de recusar.
    const int lfd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::bind(lfd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
    CHECK(::listen(lfd, 1) == 0);
    socklen_t len = sizeof a;
    getsockname(lfd, reinterpret_cast<sockaddr *>(&a), &len);
    bool got_auth = false;
    std::thread fake([&] {
        const int fd = ::accept(lfd, nullptr, nullptr);
        tp::Connection c(fd);
        if (!c.recv(256, 2000).is_ok())
            return;
        tp::ByteWriter w;
        const uint8_t ns[32] = {7};
        const uint8_t proof[32] = {0};
        w.bytes(ns).u32(kMinMaxPayload).bytes(proof);
        (void)c.send(tp::MsgType::challenge, 0, w.data(), {}, 2000);
        auto r = c.recv(256, 1000);
        got_auth = r.is_ok() && r.value().type == tp::MsgType::auth;
    });
    Registry creg;
    creg.add(make_remote_backend(client_cfg(ntohs(a.sin_port), test_key(), 1000)));
    creg.probe();
    fake.join();
    ::close(lfd);
    CHECK(creg.reports()[0].state == BackendState::unavailable);
    CHECK(creg.reports()[0].detail.find("fake server") != std::string::npos);
    CHECK(!got_auth); // nem chegou a mandar a própria prova
}

/** @brief Excesso de conexões: a de número max+1 é fechada na hora. */
void test_connection_limit() {
    Registry sreg = server_registry();
    ServerOptions o = server_opt();
    o.max_connections = 1;
    Server srv(sreg, o);
    CHECK_OK(srv.start());
    tp::Connection first = raw_session(srv.port(), test_key());
    CHECK(first.is_open());
    tp::Connection second = raw_session(srv.port(), test_key());
    CHECK(!second.is_open());
    CHECK(srv.stats().rejected == 1);
    srv.stop();
}

/** @brief Servidor que aceita e nunca responde: o probe desiste no prazo, sem travar. */
void test_silent_server_times_out() {
    const int lfd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::bind(lfd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
    CHECK(::listen(lfd, 1) == 0);
    socklen_t len = sizeof a;
    getsockname(lfd, reinterpret_cast<sockaddr *>(&a), &len);
    Registry creg;
    creg.add(make_remote_backend(client_cfg(ntohs(a.sin_port), test_key(), 300)));
    const auto t0 = std::chrono::steady_clock::now();
    creg.probe();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(creg.reports()[0].state == BackendState::unavailable);
    CHECK(ms < 3000.0);
    ::close(lfd);
}

/** @brief Porta sem ninguém escutando: o motivo diz "recusada" (o sintoma de servidor não iniciado ou de firewall com REJECT). */
void test_refused_message() {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::bind(fd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
    socklen_t len = sizeof a;
    getsockname(fd, reinterpret_cast<sockaddr *>(&a), &len);
    ::close(fd); // a porta acabou de ficar livre e sem ninguém escutando
    Registry creg;
    creg.add(make_remote_backend(client_cfg(ntohs(a.sin_port), test_key(), 2000)));
    creg.probe();
    CHECK(creg.reports()[0].state == BackendState::unavailable);
    CHECK(creg.reports()[0].detail.find("refused") != std::string::npos);
}

/** @brief Todo byte de `s` é ASCII imprimível (0x20 a 0x7E)? @param s Texto. @return true se sim (vazio também). */
bool all_printable(const std::string &s) {
    for (const char ch : s)
        if (static_cast<unsigned char>(ch) < 0x20 || static_cast<unsigned char>(ch) > 0x7E)
            return false;
    return true;
}

/**
 * @brief Texto de erro que vem da rede (D-059): o filtro puro (fronteiras de 0x20, 0x7E, 0x7F e 0x80, sequências, NUL, tamanho), o
 * `parse_error` (o limite de 1024 bytes continua e o texto sai filtrado) e um **servidor hostil de verdade** que responde ao
 * handshake com sequências de escape do terminal: o motivo que o cliente guarda não pode ter byte de controle.
 */
void test_remote_text() {
    using namespace std::string_literals;
    // Filtro puro: o que fica e o que sai, nas fronteiras.
    CHECK(tp::sanitize_remote_text("") == "");
    CHECK(tp::sanitize_remote_text("plain text 123 ~!") == "plain text 123 ~!");
    CHECK(tp::sanitize_remote_text(" ") == " ");              // 0x20 fica
    CHECK(tp::sanitize_remote_text("a~b") == "a~b");          // 0x7E fica
    CHECK(tp::sanitize_remote_text("a\x1f" "b") == "a?b");    // 0x1F sai
    CHECK(tp::sanitize_remote_text("a\x7f" "b") == "a?b");    // 0x7F (DEL) sai
    CHECK(tp::sanitize_remote_text("a\x80" "b") == "a?b");    // 0x80 sai
    CHECK(tp::sanitize_remote_text("a\n\tb") == "a?b");       // quebra de linha e tab: uma única troca
    CHECK(tp::sanitize_remote_text("a\xc3\xa7\xc3\xa3o") == "a?o");   // UTF-8 (ç, ã): cada sequência vira um só `?`
    CHECK(tp::sanitize_remote_text("a\0b"s) == "a?b");        // NUL no meio não corta o texto
    CHECK(tp::sanitize_remote_text("\x01\x02\x03") == "?");
    CHECK(tp::sanitize_remote_text("\x01\x02\x03x\x04") == "?x?");
    CHECK(tp::sanitize_remote_text("\x1b[31mred\x1b]0;title\x07") == "?[31mred?]0;title?");
    // Tamanho: no máximo o limite, qualquer que seja a entrada.
    CHECK(tp::sanitize_remote_text(std::string(5000, 'x')).size() == tp::kErrorMessageMaxBytes);
    CHECK(tp::sanitize_remote_text(std::string(tp::kErrorMessageMaxBytes, 'a') + "bbb") == std::string(tp::kErrorMessageMaxBytes, 'a'));
    CHECK(tp::sanitize_remote_text(std::string(5000, '\x01')) == "?");
    std::string alternating;
    for (int i = 0; i < 3000; ++i)
        alternating += (i % 2 == 0) ? 'a' : '\x01';
    const std::string alt_out = tp::sanitize_remote_text(alternating);
    CHECK(alt_out.size() == tp::kErrorMessageMaxBytes && all_printable(alt_out));

    // parse_error: o código e o prefixo ficam, o texto sai filtrado; 1024 bytes passam e 1025 são recusados.
    {
        tp::ByteWriter w;
        w.u32(static_cast<uint32_t>(Errc::internal)).str("bad \x1b[2J" "text\x07");
        const Status st = tp::parse_error(w.data_view(), "remote x");
        CHECK(st.code() == Errc::internal);
        CHECK(st.message() == "remote x: bad ?[2Jtext?");
    }
    {
        tp::ByteWriter w;
        w.u32(static_cast<uint32_t>(Errc::timeout)).str(std::string(tp::kErrorMessageMaxBytes, 'y'));
        const Status st = tp::parse_error(w.data_view(), "r");
        CHECK(st.code() == Errc::timeout);
        CHECK(st.message().size() == std::string("r: ").size() + tp::kErrorMessageMaxBytes);
    }
    {
        tp::ByteWriter w;
        w.u32(static_cast<uint32_t>(Errc::timeout)).str(std::string(tp::kErrorMessageMaxBytes + 1, 'y'));
        const Status st = tp::parse_error(w.data_view(), "r");
        CHECK(st.code() == Errc::invalid_argument);
        CHECK(st.message().find("malformed") != std::string::npos);
    }

    // Servidor hostil: aceita a conexão, lê o `hello` e responde com um erro cheio de bytes de controle.
    const int lfd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::bind(lfd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
    CHECK(::listen(lfd, 1) == 0);
    socklen_t len = sizeof a;
    getsockname(lfd, reinterpret_cast<sockaddr *>(&a), &len);
    const std::string hostile = "\x1b[2J\x1b]0;pwned\x07 a\xc3\xa7\xc3\xa3o"s + std::string("\0done", 5);
    std::thread srv([&] {
        const int fd = ::accept(lfd, nullptr, nullptr);
        if (fd < 0)
            return;
        tp::Connection c(fd);
        if (c.recv(tp::kHandshakeMaxPayload, 3000).is_ok()) {
            tp::ByteWriter w;
            w.u32(static_cast<uint32_t>(Errc::unavailable)).str(hostile);
            (void)c.send(tp::MsgType::error, 0, w.data_view(), {}, 2000);
        }
    });
    Registry creg;
    creg.add(make_remote_backend(client_cfg(ntohs(a.sin_port), test_key(), 3000)));
    creg.probe();
    srv.join();
    ::close(lfd);
    CHECK(creg.reports()[0].state == BackendState::unavailable);
    const std::string detail = creg.reports()[0].detail;
    CHECK(all_printable(detail));
    CHECK(detail.find("pwned") != std::string::npos); // a parte imprimível chega: o texto é filtrado, não descartado
    CHECK(detail.find('\x1b') == std::string::npos);
}

/** @brief Servidor cai no meio: a operação seguinte dá device_lost (rápido) e a sessão fica quebrada. */
void test_server_dies() {
    Registry sreg = server_registry();
    auto srv = std::make_unique<Server>(sreg, server_opt());
    CHECK_OK(srv->start());
    Registry creg;
    creg.add(make_remote_backend(client_cfg(srv->port(), test_key(), 2000)));
    creg.probe();
    Device *rd = creg.find("remote:0");
    CHECK(rd != nullptr);
    if (!rd)
        return;
    auto buf = rd->create_buffer(64);
    CHECK_OK(buf);
    srv->stop();
    const auto t0 = std::chrono::steady_clock::now();
    CHECK_ERRC(rd->fill(*buf.value(), 0, 64, 1), Errc::device_lost);
    CHECK_ERRC(rd->create_buffer(16), Errc::device_lost);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(ms < 2000.0);
}

/**
 * @brief Reconexão explícita: o caminho de recuperação documentado é chamar `probe()` de novo no registro.
 * @details Servidor cai (a operação dá device_lost); com ele ainda fora do ar o probe mostra `unavailable`
 *          com o motivo e remove o dispositivo; com ele de volta na mesma porta, o probe traz o dispositivo
 *          de volta e uma operação funciona. Sem recriar o registro nem o processo.
 */
void test_reconnect_by_reprobe() {
    Registry sreg = server_registry();
    auto srv = std::make_unique<Server>(sreg, server_opt());
    CHECK_OK(srv->start());
    const uint16_t port = srv->port();
    Registry creg;
    creg.add(make_remote_backend(client_cfg(port, test_key(), 2000)));
    creg.probe();
    Device *rd = creg.find("remote:0");
    CHECK(rd != nullptr);
    if (!rd)
        return;
    {
        auto buf = rd->create_buffer(64);
        CHECK_OK(buf);
        CHECK_OK(rd->fill(*buf.value(), 0, 64, 7));
        srv->stop();
        CHECK_ERRC(rd->fill(*buf.value(), 0, 64, 1), Errc::device_lost); // a sessão está quebrada
    } // o buffer morre antes do probe fechar o dispositivo (posse: buffer antes do dispositivo)
    srv.reset();

    creg.probe(); // servidor fora do ar: o backend aparece como indisponível, com o motivo
    CHECK(creg.find("remote:0") == nullptr);
    CHECK(creg.reports()[0].state == BackendState::unavailable);
    CHECK(creg.reports()[0].detail.find("refused") != std::string::npos);

    ServerOptions again = server_opt();
    again.port = port; // a mesma porta de antes
    Server srv2(sreg, again);
    CHECK_OK(srv2.start());
    creg.probe(); // servidor de volta: o dispositivo reaparece e funciona
    CHECK(creg.reports()[0].state == BackendState::available);
    Device *rd2 = creg.find("remote:0");
    CHECK(rd2 != nullptr);
    if (rd2) {
        auto buf = rd2->create_buffer(64);
        CHECK_OK(buf);
        CHECK_OK(rd2->fill(*buf.value(), 0, 64, 0x09090909u)); // padrão de 32 bits: todo byte vale 9
        std::vector<std::byte> back(64);
        CHECK_OK(rd2->read(*buf.value(), 0, back));
        CHECK(back[0] == std::byte{9} && back[63] == std::byte{9});
    }
}

/**
 * @brief Reconexão da sessão (D-022): com janela, a operação seguinte à queda reconecta e funciona; o buffer de antes morre (device_lost, nunca dado velho);
 * a operação que viu a queda falha; sem janela (o cabo) nada reconecta sozinho; janela vencida deixa o dispositivo perdido.
 * @details Sem `sleep` para ordenar: o servidor volta **antes** da operação seguinte, então a primeira tentativa de reconexão já acerta.
 */
void test_reconnect_window() {
    Registry sreg = server_registry();
    auto srv = std::make_unique<Server>(sreg, server_opt());
    CHECK_OK(srv->start());
    const uint16_t port = srv->port();
    RemoteConfig cfg = client_cfg(port, test_key(), 2000);
    cfg.reconnect_window_ms = 20000; // folga: o caso termina assim que a primeira tentativa acerta
    Registry creg;
    creg.add(make_remote_backend(cfg));
    creg.probe();
    Device *rd = creg.find("remote:0");
    CHECK(rd != nullptr);
    if (!rd)
        return;
    auto old_buf = rd->create_buffer(64);
    CHECK_OK(old_buf);
    CHECK_OK(rd->fill(*old_buf.value(), 0, 64, 0x07070707u));
    srv->stop();
    CHECK_ERRC(rd->fill(*old_buf.value(), 0, 64, 1), Errc::device_lost); // a operação que viu a queda falha
    srv.reset();
    ServerOptions again = server_opt();
    again.port = port; // o servidor volta na mesma porta, antes da próxima operação
    Server srv2(sreg, again);
    CHECK_OK(srv2.start());
    // A operação seguinte reconecta sozinha e funciona.
    auto fresh = rd->create_buffer(64);
    CHECK_OK(fresh);
    if (fresh.is_ok()) {
        CHECK_OK(rd->fill(*fresh.value(), 0, 64, 0x09090909u));
        std::vector<std::byte> back(64);
        CHECK_OK(rd->read(*fresh.value(), 0, back));
        CHECK(back[0] == std::byte{9} && back[63] == std::byte{9});
    }
    // O buffer de antes não existe mais no servidor: erro claro, e o servidor não vê pedido com handle velho.
    const uint64_t before = srv2.stats().requests;
    auto r = rd->fill(*old_buf.value(), 0, 64, 2);
    CHECK_ERRC(r, Errc::device_lost);
    CHECK(r.message().find("created before a reconnect") != std::string::npos);
    std::vector<std::byte> stale(64);
    CHECK_ERRC(rd->read(*old_buf.value(), 0, stale), Errc::device_lost);
    CHECK(srv2.stats().requests == before);
    CHECK(rd->recoverable()); // com janela, o runtime pode esperar este dispositivo (D-022)
    // Sem janela (o cabo, o padrão): a queda corta e nada reconecta sozinho, mesmo com o servidor de volta.
    {
        Registry cable;
        cable.add(make_remote_backend(client_cfg(srv2.port(), test_key(), 2000)));
        cable.probe();
        Device *cd = cable.find("remote:0");
        CHECK(cd != nullptr);
        if (cd) {
            CHECK(!cd->recoverable()); // o cabo: uma queda tira o dispositivo do runtime de vez
            srv2.stop();
            CHECK_ERRC(cd->create_buffer(16), Errc::device_lost);
            ServerOptions back_up = server_opt();
            back_up.port = srv2.port();
            Server srv3(sreg, back_up);
            CHECK_OK(srv3.start());
            CHECK_ERRC(cd->create_buffer(16), Errc::device_lost); // continua perdido: só um probe novo o traz de volta
        }
    }
}

/**
 * @brief Runtime + reconexão de verdade (D-022): o servidor cai, o dispositivo remoto fica **suspenso**, o servidor volta na mesma porta, o runtime o recupera e ele volta a trabalhar.
 * @details Sem `sleep` para ordenar: os estados do runtime são esperados por evento (com prazo só como limite).
 */
void test_runtime_suspends_and_recovers_remote() {
    Registry sreg = server_registry();
    auto srv = std::make_unique<Server>(sreg, server_opt());
    CHECK_OK(srv->start());
    const uint16_t port = srv->port();
    RemoteConfig cfg = client_cfg(port, test_key(), 2000);
    cfg.reconnect_window_ms = 30000; // folga: o caso termina assim que o servidor volta e a tentativa seguinte acerta
    Registry creg;
    creg.add(make_remote_backend(cfg));
    creg.probe();
    Runtime rt(creg);
    auto fill_task = [](Device &d) -> Status {
        auto b = d.create_buffer(64);
        if (!b.is_ok())
            return b.status();
        return d.fill(*b.value(), 0, 64, 0x05050505u);
    };
    auto state = [&] {
        for (const DeviceMetrics &m : rt.metrics())
            if (m.id == "remote:0")
                return m;
        return DeviceMetrics{};
    };
    TaskOptions on_remote;
    on_remote.placement = Placement::on("remote:0");
    CHECK_OK(rt.submit(fill_task, on_remote).get().status);
    srv->stop();
    srv.reset();
    CHECK_ERRC(rt.submit(fill_task, on_remote).get().status, Errc::device_lost); // a tarefa que viu a queda falha
    bool suspended = false;
    for (int i = 0; i < 10000 && !suspended; ++i) {
        suspended = state().suspended;
        if (!suspended)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(suspended);
    auto waiting = rt.submit(fill_task, on_remote); // chega com o servidor fora: espera, não falha
    CHECK(waiting.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout);
    ServerOptions again = server_opt();
    again.port = port;
    Server srv2(sreg, again);
    CHECK_OK(srv2.start());
    CHECK(waiting.wait_for(std::chrono::seconds(20)) == std::future_status::ready);
    CHECK_OK(waiting.get().status);
    const DeviceMetrics m = state();
    CHECK(m.healthy && !m.suspended && m.recoveries == 1);
}

/**
 * @brief Pesos residentes (matriz e modelo) sobre um remoto que reconecta (D-074): o servidor cai e volta, os buffers de antes morreram com a conexão, e a conta seguinte
 * **sobe os pesos de novo** em vez de falhar com `device_lost`.
 * @details Sem a conferência `Buffer::lost()` o buffer velho é reusado e o pedido nem sai (`device_lost`); aqui as duas contas voltam certas e `uploads()` sobe de 1 para 2.
 */
void test_resident_weights_survive_reconnect() {
    constexpr std::size_t kM = 4, kK = 5, kN = 3;
    std::vector<float> a(kM * kK), b(kK * kN), bias(kN);
    for (std::size_t i = 0; i < a.size(); ++i)
        a[i] = static_cast<float>(static_cast<int>(i * 3 % 7) - 3) / 4.0f;
    for (std::size_t i = 0; i < b.size(); ++i)
        b[i] = static_cast<float>(static_cast<int>(i * 5 % 9) - 4) / 8.0f;
    for (std::size_t j = 0; j < kN; ++j)
        bias[j] = static_cast<float>(j) - 1.0f;
    std::vector<float> want_mm(kM * kN), want_model(kM * kN);
    for (std::size_t i = 0; i < kM; ++i)
        for (std::size_t j = 0; j < kN; ++j) {
            double acc = 0;
            for (std::size_t q = 0; q < kK; ++q)
                acc += static_cast<double>(a[i * kK + q]) * b[q * kN + j];
            want_mm[i * kN + j] = static_cast<float>(acc);
            want_model[i * kN + j] = static_cast<float>(std::max(0.0, acc + bias[j]));
        }
    auto close_to = [](const std::vector<float> &got, const std::vector<float> &want) {
        for (std::size_t i = 0; i < want.size(); ++i)
            if (std::fabs(got[i] - want[i]) > 1e-4f)
                return false;
        return true;
    };
    Registry sreg = server_registry();
    auto srv = std::make_unique<Server>(sreg, server_opt());
    CHECK_OK(srv->start());
    const uint16_t port = srv->port();
    RemoteConfig cfg = client_cfg(port, test_key(), 2000);
    cfg.reconnect_window_ms = 30000; // folga: termina assim que a primeira tentativa depois da volta acerta
    Registry creg;
    creg.add(make_remote_backend(cfg));
    creg.probe();
    Runtime rt(creg);
    MatmulOptions opt;
    opt.only = {"remote:0"};
    auto rm = ResidentMatrix::create(DType::f32, kK, kN, std::as_bytes(std::span(b)));
    const std::vector<DenseLayerSpec> layers = {{kK, kN, b, bias, Activation::relu}};
    auto model = ResidentModel::create(layers);
    CHECK_OK(rm);
    CHECK_OK(model);
    if (!rm.is_ok() || !model.is_ok())
        return;
    std::vector<float> c(kM * kN, -9.0f), y(kM * kN, -9.0f);
    auto run = [&] {
        std::fill(c.begin(), c.end(), -9.0f);
        std::fill(y.begin(), y.end(), -9.0f);
        CHECK_OK(matmul(rt, creg, kM, std::as_bytes(std::span(a)), rm.value(), std::as_writable_bytes(std::span(c)), opt));
        CHECK_OK(model.value().forward(rt, creg, kM, a, y, opt));
        CHECK(close_to(c, want_mm));
        CHECK(close_to(y, want_model));
    };
    run();
    CHECK(rm.value().uploads() == 1 && model.value().uploads() == 1);
    run(); // sem queda: nada sobe de novo
    CHECK(rm.value().uploads() == 1 && model.value().uploads() == 1);
    srv->stop();
    srv.reset();
    ServerOptions again = server_opt();
    again.port = port;
    Server srv2(sreg, again);
    CHECK_OK(srv2.start());
    Device *rdev = creg.find("remote:0");
    CHECK(rdev != nullptr);
    if (rdev == nullptr)
        return;
    (void)rdev->try_recover();      // a primeira chamada depois da queda é a que a vê, e falha (a conta falharia no lugar dela)
    CHECK_OK(rdev->try_recover());  // este ping reconecta: geração nova, os buffers de antes morreram
    run();                          // os pesos de antes são reconhecidos como perdidos e sobem de novo
    CHECK(rm.value().uploads() == 2 && model.value().uploads() == 2);
    run();
    CHECK(rm.value().uploads() == 2 && model.value().uploads() == 2);
    rm.value().release(); // os buffers saem do dispositivo antes do registro e do runtime
    model.value().release();
}

/**
 * @brief Corte por camadas sobre um dispositivo **remoto de verdade** (D-046): o servidor cai no meio do uso.
 * @details Primeiro sem janela de reconexão: o `forward` vê `device_lost`, tira o remoto do corte e o modelo passa ao `cpu:0` local, com o resultado certo. Depois com janela e o servidor de volta na mesma porta:
 * os pesos de antes morreram com a conexão, o dispositivo responde ao `try_recover` e o corte **não muda** (os pesos sobem de novo no mesmo remoto).
 */
void test_layered_survives_remote_loss() {
    const std::vector<std::size_t> widths = {8, 6, 3};
    std::vector<float> w0(8 * 6), b0(6), w1(6 * 3);
    for (std::size_t i = 0; i < w0.size(); ++i)
        w0[i] = static_cast<float>(static_cast<int>(i * 7 % 13) - 6) / 8.0f;
    for (std::size_t i = 0; i < b0.size(); ++i)
        b0[i] = static_cast<float>(static_cast<int>(i) - 2) / 4.0f;
    for (std::size_t i = 0; i < w1.size(); ++i)
        w1[i] = static_cast<float>(static_cast<int>(i * 5 % 11) - 5) / 6.0f;
    const std::vector<DenseLayerSpec> layers = {{8, 6, w0, b0, Activation::relu}, {6, 3, w1, {}, Activation::none}};
    constexpr std::size_t kRows = 5;
    std::vector<float> x(kRows * 8);
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] = static_cast<float>(static_cast<int>(i * 3 % 17) - 8) / 5.0f;
    std::vector<float> want(kRows * 3); // oráculo independente: laços ingênuos em double
    for (std::size_t r = 0; r < kRows; ++r) {
        std::vector<double> h(6);
        for (std::size_t j = 0; j < 6; ++j) {
            double acc = b0[j];
            for (std::size_t k = 0; k < 8; ++k)
                acc += static_cast<double>(x[r * 8 + k]) * w0[k * 6 + j];
            h[j] = acc < 0 ? 0 : acc;
        }
        for (std::size_t j = 0; j < 3; ++j) {
            double acc = 0;
            for (std::size_t k = 0; k < 6; ++k)
                acc += h[k] * w1[k * 3 + j];
            want[r * 3 + j] = static_cast<float>(acc);
        }
    }
    auto matches = [&](const std::vector<float> &got) {
        for (std::size_t i = 0; i < got.size(); ++i)
            if (std::fabs(got[i] - want[i]) > 1e-4f + 1e-4f * std::fabs(want[i]))
                return false;
        return true;
    };
    for (const bool window : {false, true}) {
        Registry sreg = server_registry();
        auto srv = std::make_unique<Server>(sreg, server_opt());
        CHECK_OK(srv->start());
        const uint16_t port = srv->port();
        RemoteConfig cfg = client_cfg(port, test_key(), 2000);
        cfg.reconnect_window_ms = window ? 30000 : 0;
        Registry creg;
        creg.add(make_remote_backend(cfg));
        creg.add(make_cpu_backend());
        creg.probe();
        Device *rd = creg.find("remote:0"), *cpu = creg.find("cpu:0");
        CHECK(rd != nullptr && cpu != nullptr && rd->info().has_dense);
        if (!rd || !cpu || !rd->info().has_dense)
            return;
        LayeredOptions opt;
        opt.only = {"remote:0", "cpu:0"};
        opt.speed = {{"remote:0", 2.0}, {"cpu:0", 1.0}}; // o remoto vai primeiro: o modelo cabe nele inteiro
        Device *devs[] = {rd, cpu};
        auto model = LayeredModel::create(layers, devs, opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        std::vector<float> y(kRows * 3, -99.0f);
        CHECK(model.value().placement().size() == 1 && model.value().placement()[0].device_id == "remote:0");
        CHECK_OK(model.value().forward(kRows, x, y));
        CHECK(matches(y));
        srv->stop();
        srv.reset();
        std::unique_ptr<Server> back;
        if (window) { // o servidor volta na mesma porta antes do próximo forward
            ServerOptions again = server_opt();
            again.port = port;
            back = std::make_unique<Server>(sreg, again);
            CHECK_OK(back->start());
        }
        std::fill(y.begin(), y.end(), -99.0f);
        CHECK_OK(model.value().forward(kRows, x, y)); // os pesos do remoto morreram com a conexão
        CHECK(matches(y));
        CHECK(model.value().replacements() == 1);
        const auto pl = model.value().placement();
        CHECK(pl.size() == 1 && pl[0].device_id == (window ? "remote:0" : "cpu:0")); // sem janela: foi para o cpu:0 local; com janela: ficou no remoto, que voltou
    }
}

/** @brief Janela de reconexão vencida: o servidor não volta, a operação devolve device_lost e as seguintes falham na hora. */
void test_reconnect_window_expires() {
    Registry sreg = server_registry();
    auto srv = std::make_unique<Server>(sreg, server_opt());
    CHECK_OK(srv->start());
    RemoteConfig cfg = client_cfg(srv->port(), test_key(), 2000);
    constexpr int kWindowMs = 1000; // curta: o servidor não volta
    constexpr double kFastMs = 200.0; // "na hora": abaixo do primeiro recuo da reconexão (250 ms), muito acima do custo real (microssegundos)
    cfg.reconnect_window_ms = kWindowMs;
    Registry creg;
    creg.add(make_remote_backend(cfg));
    creg.probe();
    Device *rd = creg.find("remote:0");
    CHECK(rd != nullptr);
    if (!rd)
        return;
    auto doomed = rd->create_buffer(16);
    CHECK_OK(doomed);
    const uint16_t port = srv->port();
    srv->stop();
    srv.reset();
    CHECK_ERRC(rd->create_buffer(16), Errc::device_lost); // a que viu a queda
    // Liberar um buffer com a sessão quebrada e a janela aberta não espera nem tenta reconectar (um destrutor não segura a janela inteira).
    const auto td = std::chrono::steady_clock::now();
    doomed = Status(Errc::cancelled, "released");
    const double free_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - td).count();
    CHECK(free_ms < kFastMs); // sem a regra, a liberação esperaria ao menos o primeiro recuo (250 ms)
    CHECK_ERRC(rd->create_buffer(16), Errc::device_lost); // tenta pela janela inteira e desiste
    // Janela vencida: não tenta mais e falha na hora. Uma tentativa que ainda esperasse levaria a janela inteira (kWindowMs), então o limite é um pouco abaixo dela.
    const auto t0 = std::chrono::steady_clock::now();
    CHECK_ERRC(rd->create_buffer(16), Errc::device_lost);
    const double fast_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(fast_ms < 0.9 * kWindowMs);
    // Janela vencida é definitivo: mesmo com o servidor de volta, a sessão não tenta mais (só um probe novo traz o dispositivo).
    ServerOptions back = server_opt();
    back.port = port;
    Server again(sreg, back);
    CHECK_OK(again.start());
    CHECK_ERRC(rd->create_buffer(16), Errc::device_lost);
}

/** @brief Nomes dos arquivos de uma pasta, ordenados. @param dir Pasta. @return Os nomes. */
std::vector<std::string> list_dir(const std::filesystem::path &dir) {
    std::vector<std::string> out;
    for (const auto &e : std::filesystem::directory_iterator(dir))
        out.push_back(e.path().filename().string());
    std::sort(out.begin(), out.end());
    return out;
}

/** @brief Conteúdo de um arquivo. @param p Caminho. @return Os bytes. */
std::string slurp(const std::filesystem::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/** @brief Resultado cru de um pedido: erro (com o código) ou o corpo depois da cabeça de `ok`. */
struct RawReply {
    bool ok = false;               /**< Veio `ok`. */
    Errc code = Errc::ok;          /**< O código do erro, se veio `error`. */
    std::vector<uint8_t> body;     /**< O que vem depois da cabeça (u8 + f64) do `ok`. */
    bool alive = true;             /**< A sessão respondeu. */
};

/** @brief Manda um pedido cru e lê a resposta. @param c Sessão. @param id Id do pedido. @param t Tipo. @param payload Conteúdo. @param timeout_ms Prazo da resposta. @return O resultado. */
RawReply raw_call(tp::Connection &c, uint32_t id, tp::MsgType t, std::span<const uint8_t> payload, int timeout_ms = 3000) {
    RawReply out;
    if (!c.send(t, id, payload, {}, 2000).is_ok()) {
        out.alive = false;
        return out;
    }
    auto r = c.recv(1 << 20, timeout_ms);
    if (!r.is_ok() || r.value().request_id != id) {
        out.alive = false;
        return out;
    }
    if (r.value().type == tp::MsgType::error) {
        out.code = tp::parse_error(r.value().payload, "test").code();
    } else if (r.value().type == tp::MsgType::ok && r.value().payload.size() >= 9) {
        out.ok = true;
        out.body.assign(r.value().payload.begin() + 9, r.value().payload.end());
    }
    return out;
}

/**
 * @brief Envio de modelo (D-044), casos hostis e o caminho feliz: nome e tamanho validados **antes** de abrir arquivo, envio em sequência, soma conferida antes de publicar, temporário apagado
 * em toda falha e na queda da conexão, link simbólico recusado, sessão viva depois de cada erro.
 */
void test_model_upload() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "roda-test-models";
    fs::remove_all(dir);
    fs::create_directories(dir);
    Registry sreg = server_registry();
    ServerOptions so = server_opt();
    so.model_dir = dir.string();
    so.max_model_bytes = 8ull << 20; // 8 MiB
    Server srv(sreg, so);
    CHECK_OK(srv.start());
    tp::Connection c = raw_session(srv.port(), test_key());
    CHECK(c.is_open());
    uint32_t id = 1000;
    auto call = [&](tp::MsgType t, const tp::ByteWriter &w, int timeout_ms = 3000) { return raw_call(c, ++id, t, std::span<const uint8_t>(w.data_view()), timeout_ms); };
    auto begin = [&](const std::string &name, uint64_t size) { tp::ByteWriter w; w.str(name).u64(size); return call(tp::MsgType::model_put_begin, w); };
    auto chunk = [&](uint64_t off, const std::string &data) {
        tp::ByteWriter w;
        w.u64(off).bytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(data.data()), data.size()));
        return call(tp::MsgType::model_put_chunk, w);
    };
    auto end = [&](const tp::Digest &sum) { tp::ByteWriter w; w.bytes(sum); return call(tp::MsgType::model_put_end, w); };
    auto abort_up = [&] { return call(tp::MsgType::model_put_abort, tp::ByteWriter{}); };
    auto sha = [](const std::string &s) { return tp::sha256(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(s.data()), s.size())); };
    auto bad = [&](const RawReply &r, Errc want, const char *what) {
        const bool good = r.alive && !r.ok && r.code == want;
        if (!good)
            std::fprintf(stderr, "  caso hostil '%s': esperava erro %s com a sessão viva\n", what, std::string(errc_name(want)).c_str());
        CHECK(good);
    };

    // Nomes inválidos: nenhum arquivo é criado.
    for (const char *n : {"", "../x", "a/b", ".hidden", "..", "x y", "a\\b"})
        bad(begin(n, 100), Errc::invalid_argument, n);
    bad(begin(std::string("a\0b", 3), 100), Errc::invalid_argument, "nome com NUL");
    bad(begin(std::string(65, 'x'), 100), Errc::invalid_argument, "nome com 65 caracteres");
    // Tamanhos: zero, acima do limite do servidor e absurdo (nada é aberto nem alocado).
    bad(begin("m", 0), Errc::invalid_argument, "tamanho zero");
    bad(begin("m", (8ull << 20) + 1), Errc::invalid_argument, "acima do limite");
    bad(begin("m", 1ull << 62), Errc::invalid_argument, "tamanho absurdo");
    // Pedido malformado: sem o tamanho, e com bytes a mais.
    { tp::ByteWriter w; w.str("m"); bad(call(tp::MsgType::model_put_begin, w), Errc::invalid_argument, "begin sem o tamanho"); }
    { tp::ByteWriter w; w.str("m").u64(10).u8(0); bad(call(tp::MsgType::model_put_begin, w), Errc::invalid_argument, "begin com bytes a mais"); }
    CHECK(list_dir(dir).empty());
    // Sem envio aberto: pedaço e fim recusados; abort é inofensivo.
    bad(chunk(0, "abc"), Errc::invalid_argument, "pedaço sem begin");
    bad(end(sha("")), Errc::invalid_argument, "end sem begin");
    { auto r = abort_up(); CHECK(r.alive && r.ok); }
    // Um envio aberto: pedaço fora de ordem, repetido, além do tamanho e vazio são recusados; o 2º begin também.
    { auto r = begin("m1", 100); CHECK(r.alive && r.ok); }
    bad(begin("m2", 100), Errc::invalid_argument, "segundo begin com um aberto");
    bad(chunk(5, "xyz"), Errc::invalid_argument, "pedaço com buraco");
    { auto r = chunk(0, std::string(60, 'a')); CHECK(r.alive && r.ok); }
    bad(chunk(0, std::string(10, 'b')), Errc::invalid_argument, "pedaço repetido (volta atrás)");
    bad(chunk(60, std::string(41, 'c')), Errc::invalid_argument, "pedaço passa do tamanho prometido");
    bad(chunk(60, ""), Errc::invalid_argument, "pedaço vazio");
    // Fim antes do tamanho: recusado e o temporário some (o envio é cancelado).
    bad(end(sha(std::string(60, 'a'))), Errc::invalid_argument, "end com bytes faltando");
    CHECK(list_dir(dir).empty());
    // Soma errada: recusada, nada é publicado e o temporário some.
    { auto r = begin("m3", 100); CHECK(r.alive && r.ok); }
    { auto r = chunk(0, std::string(100, 'd')); CHECK(r.alive && r.ok); }
    bad(end(sha("outra coisa")), Errc::invalid_argument, "soma errada");
    CHECK(list_dir(dir).empty());
    // Abort no meio: apaga o temporário e o próximo envio funciona.
    { auto r = begin("m4", 100); CHECK(r.alive && r.ok); }
    { auto r = chunk(0, std::string(10, 'e')); CHECK(r.alive && r.ok); }
    { auto r = abort_up(); CHECK(r.alive && r.ok); }
    CHECK(list_dir(dir).empty());
    // Caminho feliz: três pedaços, soma certa, o arquivo aparece inteiro, só do dono (0600), sem temporário.
    std::string content;
    for (int i = 0; i < 3000; ++i)
        content.push_back(static_cast<char>((i * 31 + 7) & 0xFF));
    { auto r = begin("good.bin", content.size()); CHECK(r.alive && r.ok); }
    for (std::size_t off = 0; off < content.size(); off += 1000) {
        auto r = chunk(off, content.substr(off, 1000));
        CHECK(r.alive && r.ok);
    }
    auto fin = end(sha(content));
    CHECK(fin.alive && fin.ok && fin.body.size() == 8);
    CHECK(list_dir(dir) == std::vector<std::string>{"good.bin"});
    CHECK(slurp(dir / "good.bin") == content);
    CHECK((fs::status(dir / "good.bin").permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
    // Mesmo nome de novo substitui o arquivo.
    { auto r = begin("good.bin", 5); CHECK(r.alive && r.ok); }
    { auto r = chunk(0, "novo!"); CHECK(r.alive && r.ok); }
    { auto r = end(sha("novo!")); CHECK(r.alive && r.ok); }
    CHECK(slurp(dir / "good.bin") == "novo!");
    // Leitura do disco do servidor: arquivo bom, inexistente, nome inválido e link simbólico (recusado, não seguido).
    { tp::ByteWriter w; w.str("good.bin"); auto r = call(tp::MsgType::model_disk_read, w); CHECK(r.alive && r.ok && r.body.size() == 8); }
    { tp::ByteWriter w; w.str("nao-existe"); bad(call(tp::MsgType::model_disk_read, w), Errc::unavailable, "disk_read de arquivo inexistente"); }
    { tp::ByteWriter w; w.str("../good.bin"); bad(call(tp::MsgType::model_disk_read, w), Errc::invalid_argument, "disk_read com nome inválido"); }
    fs::create_symlink(dir / "good.bin", dir / "link.bin");
    { tp::ByteWriter w; w.str("link.bin"); bad(call(tp::MsgType::model_disk_read, w), Errc::unavailable, "disk_read de link simbólico"); }
    // model_stat (D-048): arquivo comum devolve existe+tamanho; inexistente, link simbólico, diretório e parcial não contam como existentes; nome inválido e malformados são recusados.
    auto stat_body = [](const RawReply &r, uint8_t &exists, uint64_t &size) {
        if (r.body.size() != 9)
            return false;
        tp::ByteReader br(std::span<const uint8_t>(r.body));
        exists = br.u8();
        size = br.u64();
        return br.done();
    };
    {
        uint8_t ex = 9;
        uint64_t sz = 99;
        { tp::ByteWriter w; w.str("good.bin"); auto r = call(tp::MsgType::model_stat, w); CHECK(r.alive && r.ok && stat_body(r, ex, sz) && ex == 1 && sz == 5); } // "novo!"
        { tp::ByteWriter w; w.str("nao-existe"); auto r = call(tp::MsgType::model_stat, w); CHECK(r.alive && r.ok && stat_body(r, ex, sz) && ex == 0 && sz == 0); }
        { tp::ByteWriter w; w.str("link.bin"); auto r = call(tp::MsgType::model_stat, w); CHECK(r.alive && r.ok && stat_body(r, ex, sz) && ex == 0 && sz == 0); } // link simbólico: não seguido
        fs::create_directory(dir / "subdir");
        { tp::ByteWriter w; w.str("subdir"); auto r = call(tp::MsgType::model_stat, w); CHECK(r.alive && r.ok && stat_body(r, ex, sz) && ex == 0); }
        fs::remove(dir / "subdir");
        { tp::ByteWriter w; w.str(".part-good.bin"); bad(call(tp::MsgType::model_stat, w), Errc::invalid_argument, "stat de um parcial (nome oculto)"); }
        { tp::ByteWriter w; w.str("../good.bin"); bad(call(tp::MsgType::model_stat, w), Errc::invalid_argument, "stat com nome inválido"); }
        { tp::ByteWriter w; bad(call(tp::MsgType::model_stat, w), Errc::invalid_argument, "stat sem nome"); }
        { tp::ByteWriter w; w.str("good.bin").u8(0); bad(call(tp::MsgType::model_stat, w), Errc::invalid_argument, "stat com bytes a mais"); }
    }
    fs::remove(dir / "link.bin");
    // measure_device: índice bom devolve dois números; índice fora e bytes a mais são recusados.
    { tp::ByteWriter w; w.u32(0); auto r = call(tp::MsgType::measure_device, w, 120000); CHECK(r.alive && r.ok && r.body.size() == 16); }
    { tp::ByteWriter w; w.u32(9999); bad(call(tp::MsgType::measure_device, w), Errc::invalid_argument, "measure_device com índice fora"); }
    { tp::ByteWriter w; w.u32(0).u8(1); bad(call(tp::MsgType::measure_device, w), Errc::invalid_argument, "measure_device com bytes a mais"); }
    // Queda da conexão no meio de um envio: o parcial FICA (`.part-<nome>`), para a retomada (D-047); só abort ou erro o apagam.
    {
        tp::Connection d = raw_session(srv.port(), test_key());
        CHECK(d.is_open());
        tp::ByteWriter w; w.str("cai.bin").u64(100);
        CHECK(raw_call(d, 1, tp::MsgType::model_put_begin, w.data_view()).ok);
        tp::ByteWriter ch; ch.u64(0).bytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>("pouco"), 5));
        CHECK(raw_call(d, 2, tp::MsgType::model_put_chunk, ch.data_view()).ok);
        CHECK(list_dir(dir).size() == 2); // good.bin e o parcial
    } // a conexão d fecha aqui
    {   // espera o EVENTO (o servidor soltar a conexão): um begin do mesmo nome numa conexão nova, com o parcial já sem dono, não pode dar "outro envio aberto"
        tp::Connection e = raw_session(srv.port(), test_key());
        CHECK(e.is_open());
        tp::ByteWriter w; w.str("cai.bin").u64(100);
        CHECK(raw_call(e, 1, tp::MsgType::model_put_resume, w.data_view()).ok);
        auto r = raw_call(e, 2, tp::MsgType::model_put_abort, tp::ByteWriter{}.data_view());
        CHECK(r.ok);
    }
    CHECK(list_dir(dir) == std::vector<std::string>{"good.bin"}); // o abort apagou o parcial
    fs::remove_all(dir);
}

/** @brief Retomada do envio (D-047), pelo protocolo cru: o parcial sobrevive à queda, volta com tamanho e soma, e todo parcial estranho (adulterado, maior, link) é recusado ou descartado; nunca publicado. */
void test_model_resume_server() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "roda-test-models-resume";
    fs::remove_all(dir);
    fs::create_directories(dir);
    Registry sreg = server_registry();
    ServerOptions so = server_opt();
    so.model_dir = dir.string();
    so.max_model_bytes = 8ull << 20;
    Server srv(sreg, so);
    CHECK_OK(srv.start());
    auto sha = [](const std::string &s) { return tp::sha256(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(s.data()), s.size())); };
    std::string content;
    for (int i = 0; i < 3000; ++i)
        content.push_back(static_cast<char>((i * 29 + 3) & 0xFF));
    // Um cliente cru por conexão (a conexão cai quando o objeto sai de escopo).
    struct Cli {
        tp::Connection c;
        uint32_t id = 5000;
        RawReply call(tp::MsgType t, const tp::ByteWriter &w) { return raw_call(c, ++id, t, std::span<const uint8_t>(w.data_view()), 3000); }
        RawReply resume(const std::string &name, uint64_t size) { tp::ByteWriter w; w.str(name).u64(size); return call(tp::MsgType::model_put_resume, w); }
        RawReply begin(const std::string &name, uint64_t size) { tp::ByteWriter w; w.str(name).u64(size); return call(tp::MsgType::model_put_begin, w); }
        RawReply chunk(uint64_t off, const std::string &data) {
            tp::ByteWriter w;
            w.u64(off).bytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(data.data()), data.size()));
            return call(tp::MsgType::model_put_chunk, w);
        }
        RawReply end(const tp::Digest &sum) { tp::ByteWriter w; w.bytes(sum); return call(tp::MsgType::model_put_end, w); }
    };
    auto connect = [&] { return Cli{raw_session(srv.port(), test_key())}; };
    auto bad = [&](const RawReply &r, Errc want, const char *what) {
        const bool good = r.alive && !r.ok && r.code == want;
        if (!good)
            std::fprintf(stderr, "  caso hostil '%s': esperava erro %s com a sessão viva\n", what, std::string(errc_name(want)).c_str());
        CHECK(good);
    };
    // O corpo da resposta de um resume: bytes que o parcial tem (u64) e a soma deles (32 bytes).
    auto parse = [](const RawReply &r, uint64_t &have, tp::Digest &sum) {
        if (r.body.size() != 8 + 32)
            return false;
        tp::ByteReader br(std::span<const uint8_t>(r.body));
        have = br.u64();
        const auto s = br.bytes(32);
        std::copy(s.begin(), s.end(), sum.begin());
        return br.done();
    };

    // Sem parcial: devolve 0 e a soma do vazio, e abre um envio novo (um segundo resume na mesma conexão é recusado).
    {
        Cli a = connect();
        auto r = a.resume("m.bin", content.size());
        uint64_t have = 99;
        tp::Digest sum{};
        CHECK(r.alive && r.ok && parse(r, have, sum) && have == 0 && sum == sha(""));
        bad(a.resume("m.bin", content.size()), Errc::invalid_argument, "segundo resume com um envio aberto");
        bad(a.begin("m.bin", content.size()), Errc::invalid_argument, "begin com um envio aberto");
        { auto c = a.chunk(0, content.substr(0, 1000)); CHECK(c.alive && c.ok); }
    } // cai com 1000 bytes: o parcial fica
    CHECK(list_dir(dir) == std::vector<std::string>{".part-m.bin"});
    CHECK(fs::file_size(dir / ".part-m.bin") == 1000);
    // Retoma: volta com 1000 e a soma deles; o resto vai do offset 1000; a soma final cobre tudo; o arquivo é publicado inteiro.
    {
        Cli a = connect();
        auto r = a.resume("m.bin", content.size());
        uint64_t have = 0;
        tp::Digest sum{};
        CHECK(r.alive && r.ok && parse(r, have, sum) && have == 1000 && sum == sha(content.substr(0, 1000)));
        bad(a.chunk(0, content.substr(0, 10)), Errc::invalid_argument, "pedaço no offset 0 depois de retomar em 1000");
        bad(a.chunk(500, content.substr(500, 10)), Errc::invalid_argument, "pedaço voltando atrás");
        { auto c = a.chunk(1000, content.substr(1000)); CHECK(c.alive && c.ok); }
        auto e = a.end(sha(content));
        CHECK(e.alive && e.ok);
    }
    CHECK(list_dir(dir) == std::vector<std::string>{"m.bin"});
    CHECK(slurp(dir / "m.bin") == content);
    // Parcial ADULTERADO: o servidor devolve a soma do que tem (que não bate com a do cliente), e se o cliente insistir a soma final recusa e o parcial some.
    {
        { std::ofstream o(dir / ".part-t.bin", std::ios::binary); o << content.substr(0, 700); }
        { std::fstream f(dir / ".part-t.bin", std::ios::in | std::ios::out | std::ios::binary); f.seekp(10); f.put('\x7f'); } // um byte trocado
        Cli a = connect();
        auto r = a.resume("t.bin", content.size());
        uint64_t have = 0;
        tp::Digest sum{};
        CHECK(r.alive && r.ok && parse(r, have, sum) && have == 700 && sum != sha(content.substr(0, 700))); // o cliente detecta pela soma
        { auto c = a.chunk(700, content.substr(700)); CHECK(c.alive && c.ok); }
        bad(a.end(sha(content)), Errc::invalid_argument, "soma final com parcial adulterado");
        CHECK(!fs::exists(dir / "t.bin") && !fs::exists(dir / ".part-t.bin")); // nada publicado, parcial apagado
    }
    // Parcial MAIOR que o tamanho prometido: descartado, recomeça do zero.
    {
        { std::ofstream o(dir / ".part-g.bin", std::ios::binary); o << content; } // 3000 bytes
        Cli a = connect();
        auto r = a.resume("g.bin", 1000);
        uint64_t have = 99;
        tp::Digest sum{};
        CHECK(r.alive && r.ok && parse(r, have, sum) && have == 0);
        CHECK(fs::file_size(dir / ".part-g.bin") == 0);
    }
    fs::remove(dir / ".part-g.bin");
    // Parcial que é LINK SIMBÓLICO: nunca seguido; o alvo fica intacto e o envio recomeça num arquivo novo.
    {
        { std::ofstream o(dir / "alvo.txt", std::ios::binary); o << "intacto"; }
        fs::create_symlink(dir / "alvo.txt", dir / ".part-l.bin");
        Cli a = connect();
        auto r = a.resume("l.bin", 100);
        uint64_t have = 99;
        tp::Digest sum{};
        CHECK(r.alive && r.ok && parse(r, have, sum) && have == 0);
        { auto c = a.chunk(0, std::string(100, 'x')); CHECK(c.alive && c.ok); }
        CHECK(slurp(dir / "alvo.txt") == "intacto");
        CHECK(!fs::is_symlink(dir / ".part-l.bin"));
    }
    fs::remove(dir / ".part-l.bin");
    fs::remove(dir / "alvo.txt");
    // Parcial com o tamanho exato: volta com tudo e só falta o `end`.
    {
        { std::ofstream o(dir / ".part-e.bin", std::ios::binary); o << content; }
        Cli a = connect();
        auto r = a.resume("e.bin", content.size());
        uint64_t have = 0;
        tp::Digest sum{};
        CHECK(r.alive && r.ok && parse(r, have, sum) && have == content.size() && sum == sha(content));
        auto e = a.end(sha(content));
        CHECK(e.alive && e.ok);
        CHECK(slurp(dir / "e.bin") == content);
    }
    // `begin` (do zero) apaga um parcial que exista.
    {
        { std::ofstream o(dir / ".part-b.bin", std::ios::binary); o << "velho e longo"; }
        Cli a = connect();
        { auto r = a.begin("b.bin", 10); CHECK(r.alive && r.ok && r.body.empty()); } // o begin não devolve nada (só o resume devolve tamanho e soma)
        CHECK(fs::file_size(dir / ".part-b.bin") == 0);
    }
    fs::remove(dir / ".part-b.bin");
    // Malformados: sem o tamanho, bytes a mais, nome inválido.
    {
        Cli a = connect();
        { tp::ByteWriter w; w.str("m"); bad(a.call(tp::MsgType::model_put_resume, w), Errc::invalid_argument, "resume sem o tamanho"); }
        { tp::ByteWriter w; w.str("m").u64(10).u8(0); bad(a.call(tp::MsgType::model_put_resume, w), Errc::invalid_argument, "resume com bytes a mais"); }
        bad(a.resume("../x", 10), Errc::invalid_argument, "resume com nome inválido");
        bad(a.resume(".oculto", 10), Errc::invalid_argument, "resume com nome oculto");
        bad(a.resume("m", 0), Errc::invalid_argument, "resume com tamanho zero");
        bad(a.resume("m", (8ull << 20) + 1), Errc::invalid_argument, "resume acima do limite");
    }
    fs::remove_all(dir);
}

/** @brief Cota total da pasta de modelos (D-047): conta os arquivos publicados e os parciais, não conta o arquivo que o envio substitui, e é conferida antes de abrir qualquer arquivo. */
void test_model_quota() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "roda-test-models-quota";
    fs::remove_all(dir);
    fs::create_directories(dir);
    Registry sreg = server_registry();
    ServerOptions so = server_opt();
    so.model_dir = dir.string();
    so.max_model_bytes = 8ull << 20;
    so.max_model_total_bytes = 10000;
    Server srv(sreg, so);
    CHECK_OK(srv.start());
    tp::Connection c = raw_session(srv.port(), test_key());
    CHECK(c.is_open());
    uint32_t id = 7000;
    auto call = [&](tp::MsgType t, const tp::ByteWriter &w) { return raw_call(c, ++id, t, std::span<const uint8_t>(w.data_view()), 3000); };
    auto begin = [&](const std::string &name, uint64_t size) { tp::ByteWriter w; w.str(name).u64(size); return call(tp::MsgType::model_put_begin, w); };
    auto resume = [&](const std::string &name, uint64_t size) { tp::ByteWriter w; w.str(name).u64(size); return call(tp::MsgType::model_put_resume, w); };
    auto abort_up = [&] { return call(tp::MsgType::model_put_abort, tp::ByteWriter{}); };
    auto refused = [&](const RawReply &r, const char *what) {
        const bool good = r.alive && !r.ok && r.code == Errc::out_of_memory;
        if (!good)
            std::fprintf(stderr, "  cota: '%s' devia dar out_of_memory com a sessão viva\n", what);
        CHECK(good);
    };
    auto put = [&](const char *name, std::size_t n) { std::ofstream(dir / name, std::ios::binary) << std::string(n, 'q'); };
    put("a.bin", 6000);
    // 6000 já usados: 5000 estoura (11000 > 10000), 4000 cabe (10000) e 4001 não.
    refused(begin("b.bin", 5000), "5000 com 6000 usados");
    refused(begin("b.bin", 4001), "4001 com 6000 usados (um byte acima)");
    CHECK(list_dir(dir) == std::vector<std::string>{"a.bin"}); // a recusa não criou nada
    { auto r = begin("b.bin", 4000); CHECK(r.alive && r.ok); } // exatamente na cota
    { auto r = abort_up(); CHECK(r.alive && r.ok); }
    // O arquivo de mesmo nome que o envio substitui NÃO conta: 9000 no lugar de a.bin (6000) cabe.
    { auto r = begin("a.bin", 9000); CHECK(r.alive && r.ok); }
    { auto r = abort_up(); CHECK(r.alive && r.ok); }
    refused(begin("a.bin", 10001), "substituir por mais que a cota inteira");
    // Parciais contam: um parcial de 3000 de outro nome + a.bin 6000 = 9000 usados, então 2000 não cabe.
    put(".part-p.bin", 3000);
    refused(begin("c.bin", 2000), "parcial de outro nome conta");
    { auto r = begin("c.bin", 1000); CHECK(r.alive && r.ok); }
    { auto r = abort_up(); CHECK(r.alive && r.ok); }
    // O parcial DO PRÓPRIO nome não conta contra si: retomar p.bin com 4000 (3000 do parcial + a.bin 6000 = o que conta é só a.bin 6000 + 4000 = 10000) cabe.
    { auto r = resume("p.bin", 4000); CHECK(r.alive && r.ok); }
    { auto r = abort_up(); CHECK(r.alive && r.ok); }
    refused(resume("p.bin", 4001), "retomar com um byte acima da cota");
    // Link simbólico e diretório não contam (não são seguidos).
    put("../roda-quota-fora.bin", 9000);
    fs::create_symlink(fs::temp_directory_path() / "roda-quota-fora.bin", dir / "link.bin");
    fs::create_directory(dir / "sub");
    { auto r = begin("d.bin", 1000); CHECK(r.alive && r.ok); } // 6000 + 3000 (parcial p) + 1000 = 10000
    { auto r = abort_up(); CHECK(r.alive && r.ok); }
    fs::remove(fs::temp_directory_path() / "roda-quota-fora.bin");
    fs::remove_all(dir);
    // Pasta com entradas demais: recusa (nada é lido além do teto).
    fs::create_directories(dir);
    for (std::size_t i = 0; i <= kMaxModelDirEntries; ++i)
        std::ofstream(dir / std::format("f{}", i));
    {
        tp::Connection c2 = raw_session(srv.port(), test_key());
        CHECK(c2.is_open());
        tp::ByteWriter w;
        w.str("x.bin").u64(10);
        refused(raw_call(c2, 1, tp::MsgType::model_put_begin, w.data_view()), "pasta com entradas demais");
    }
    fs::remove_all(dir);
    // Sem cota (0), o servidor aceita qualquer total (só o limite por arquivo vale); cota fora da faixa não sobe.
    ServerOptions huge = server_opt();
    huge.max_model_total_bytes = kMaxModelTotalLimit + 1;
    Server s2(sreg, huge);
    CHECK_ERRC(s2.start(), Errc::invalid_argument);
}

/** @brief O cliente (`remote_put_model`) retoma de verdade: aproveita o parcial que é o começo do arquivo, recomeça se o parcial é de outro arquivo, e `resume=false` nunca aproveita. */
void test_model_client_resume() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "roda-test-models-cresume";
    const fs::path src = fs::temp_directory_path() / "roda-test-models-cresume-src";
    fs::remove_all(dir);
    fs::remove_all(src);
    fs::create_directories(dir);
    fs::create_directories(src);
    Registry sreg = server_registry();
    ServerOptions so = server_opt();
    so.model_dir = dir.string();
    so.max_model_bytes = 4ull << 20;
    Server srv(sreg, so);
    CHECK_OK(srv.start());
    Registry creg;
    creg.add(make_remote_backend(client_cfg(srv.port(), test_key(), 120000)));
    creg.probe();
    Device *rd = creg.find("remote:0");
    CHECK(rd != nullptr);
    if (!rd)
        return;
    std::string content;
    for (int i = 0; i < (900 << 10); ++i)
        content.push_back(static_cast<char>((i * 71 + 5) & 0xFF));
    { std::ofstream(src / "m.bin", std::ios::binary) << content; }
    const std::string local = (src / "m.bin").string();
    auto leave_partial = [&](const std::string &bytes) { std::ofstream(dir / ".part-m.bin", std::ios::binary) << bytes; };
    // 1) Uma queda de verdade: o envio cru manda 10 pedaços de 32 KiB e a conexão cai; o cliente retoma dali.
    constexpr std::size_t kDropBytes = 10 * 32768;
    {
        tp::Connection d = raw_session(srv.port(), test_key());
        CHECK(d.is_open());
        tp::ByteWriter w;
        w.str("m.bin").u64(content.size());
        CHECK(raw_call(d, 1, tp::MsgType::model_put_begin, w.data_view()).ok);
        uint32_t rid = 2;
        for (std::size_t off = 0; off < kDropBytes; off += 32768) { // 10 pedaços inteiros
            tp::ByteWriter ch;
            ch.u64(off).bytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(content.data()) + off, 32768));
            CHECK(raw_call(d, rid++, tp::MsgType::model_put_chunk, ch.data_view()).ok);
        }
    }
    uint64_t resumed = 0, first_progress = 0;
    bool first = true;
    CHECK_OK(remote_put_model(*rd, local, "m.bin", [&](uint64_t sent, uint64_t) { if (first) { first_progress = sent; first = false; } }, true, &resumed));
    CHECK(resumed == kDropBytes && first_progress == resumed);
    CHECK(slurp(dir / "m.bin") == content && list_dir(dir) == std::vector<std::string>{"m.bin"});
    // 2) Parcial que NÃO é o começo do arquivo (mesmo tamanho de começo, bytes diferentes): o cliente percebe pela soma e recomeça; o resultado final é o certo.
    fs::remove(dir / "m.bin");
    { std::string other = content.substr(0, 200 << 10); other[1234] ^= 0x55; leave_partial(other); }
    resumed = 99;
    CHECK_OK(remote_put_model(*rd, local, "m.bin", {}, true, &resumed));
    CHECK(resumed == 0);
    CHECK(slurp(dir / "m.bin") == content && list_dir(dir) == std::vector<std::string>{"m.bin"});
    // 3) Parcial bom, mas `resume=false`: recomeça do zero.
    fs::remove(dir / "m.bin");
    leave_partial(content.substr(0, 100 << 10));
    resumed = 99;
    CHECK_OK(remote_put_model(*rd, local, "m.bin", {}, false, &resumed));
    CHECK(resumed == 0 && slurp(dir / "m.bin") == content);
    // 4) Parcial já do tamanho todo: só falta o fim.
    fs::remove(dir / "m.bin");
    leave_partial(content);
    resumed = 0;
    CHECK_OK(remote_put_model(*rd, local, "m.bin", {}, true, &resumed));
    CHECK(resumed == content.size() && slurp(dir / "m.bin") == content);
    // 5) Parcial MAIOR que o arquivo local (o arquivo encolheu): recomeça.
    fs::remove(dir / "m.bin");
    leave_partial(content + std::string(1000, 'z'));
    resumed = 99;
    CHECK_OK(remote_put_model(*rd, local, "m.bin", {}, true, &resumed));
    CHECK(resumed == 0 && slurp(dir / "m.bin") == content);
    // 6) Sem parcial nenhum: do zero, e a sessão segue útil.
    fs::remove(dir / "m.bin");
    resumed = 99;
    CHECK_OK(remote_put_model(*rd, local, "m.bin", {}, true, &resumed));
    CHECK(resumed == 0 && slurp(dir / "m.bin") == content);
    fs::remove_all(dir);
    fs::remove_all(src);
}

/** @brief Servidor sem `--model-dir`: as mensagens de modelo voltam not_supported e nada é criado. */
void test_model_upload_disabled() {
    Registry sreg = server_registry();
    Server srv(sreg, server_opt()); // sem model_dir
    CHECK_OK(srv.start());
    tp::Connection c = raw_session(srv.port(), test_key());
    CHECK(c.is_open());
    tp::ByteWriter b;
    b.str("m").u64(10);
    auto r = raw_call(c, 1, tp::MsgType::model_put_begin, b.data_view());
    CHECK(r.alive && !r.ok && r.code == Errc::not_supported);
    tp::ByteWriter d;
    d.str("m");
    auto r2 = raw_call(c, 2, tp::MsgType::model_disk_read, d.data_view());
    CHECK(r2.alive && !r2.ok && r2.code == Errc::not_supported);
    auto r3 = raw_call(c, 3, tp::MsgType::model_stat, d.data_view());
    CHECK(r3.alive && !r3.ok && r3.code == Errc::not_supported);
    // Opções inválidas do servidor: pasta que não existe e limite fora da faixa.
    ServerOptions bad_dir = server_opt();
    bad_dir.model_dir = "/nao/existe/modelos";
    Server s2(sreg, bad_dir);
    CHECK_ERRC(s2.start(), Errc::invalid_argument);
    ServerOptions bad_max = server_opt();
    bad_max.max_model_bytes = 0;
    Server s3(sreg, bad_max);
    CHECK_ERRC(s3.start(), Errc::invalid_argument);
}

/** @brief O cliente (`remote_put_model` & cia) de ponta a ponta: envia, confere o arquivo, mede lá; erros e a sessão continua útil depois. */
void test_model_client_api() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "roda-test-models-client";
    const fs::path src = fs::temp_directory_path() / "roda-test-models-client-src";
    fs::remove_all(dir);
    fs::remove_all(src);
    fs::create_directories(dir);
    fs::create_directories(src);
    Registry sreg = server_registry();
    ServerOptions so = server_opt();
    so.model_dir = dir.string();
    so.max_model_bytes = 2ull << 20; // 2 MiB
    Server srv(sreg, so);
    CHECK_OK(srv.start());
    Registry creg;
    creg.add(make_remote_backend(client_cfg(srv.port(), test_key(), 120000)));
    creg.probe();
    Device *rd = creg.find("remote:0");
    CHECK(rd != nullptr);
    if (!rd)
        return;
    std::string content;
    for (int i = 0; i < (1500 << 10); ++i) // 1,5 MiB: dezenas de pedaços com o quadro de 64 KiB do servidor de teste
        content.push_back(static_cast<char>((i * 131 + 17) & 0xFF));
    { std::ofstream(src / "m.bin", std::ios::binary) << content; }
    uint64_t last = 0;
    int calls = 0;
    bool monotonic = true;
    Status st = remote_put_model(*rd, (src / "m.bin").string(), "m.bin", [&](uint64_t sent, uint64_t total) {
        monotonic = monotonic && sent > last && sent <= total && total == content.size();
        last = sent;
        ++calls;
    });
    CHECK_OK(st);
    CHECK(monotonic && last == content.size() && calls > 5);
    CHECK(slurp(dir / "m.bin") == content);
    // O stat feito lá (D-048): o arquivo publicado existe com o tamanho certo; o que não existe diz que não; nome inválido é recusado antes de falar com o servidor.
    auto stat_ok = remote_model_stat(*rd, "m.bin");
    CHECK_OK(stat_ok);
    CHECK(stat_ok.is_ok() && stat_ok.value().exists && stat_ok.value().size == content.size());
    auto stat_no = remote_model_stat(*rd, "nao-existe.bin");
    CHECK_OK(stat_no);
    CHECK(stat_no.is_ok() && !stat_no.value().exists && stat_no.value().size == 0);
    CHECK_ERRC(remote_model_stat(*rd, "../m.bin"), Errc::invalid_argument);
    CHECK(is_valid_model_name("a.b_c-D9") && !is_valid_model_name("") && !is_valid_model_name(".x") && !is_valid_model_name("a/b") && !is_valid_model_name(std::string(65, 'x')) && is_valid_model_name(std::string(64, 'x')));
    // Medidas feitas lá.
    auto dr = remote_disk_read(*rd, "m.bin");
    CHECK_OK(dr);
    CHECK(dr.is_ok() && dr.value() > 0.0);
    auto ms = remote_measure_device(*rd);
    CHECK_OK(ms);
    CHECK(ms.is_ok() && ms.value().gflops >= 0.0 && ms.value().h2d_bytes_per_s >= 0.0);
    // Erros: nome inválido e arquivo vazio/inexistente (antes de falar com o servidor); acima do limite (recusado lá).
    CHECK_ERRC(remote_put_model(*rd, (src / "m.bin").string(), "../m"), Errc::invalid_argument);
    CHECK_ERRC(remote_put_model(*rd, (src / "nao-existe").string(), "x"), Errc::invalid_argument);
    { std::ofstream(src / "vazio", std::ios::binary); }
    CHECK_ERRC(remote_put_model(*rd, (src / "vazio").string(), "x"), Errc::invalid_argument);
    { std::ofstream o(src / "grande.bin", std::ios::binary); o << std::string(3u << 20, 'g'); } // 3 MiB > 2 MiB do servidor
    CHECK_ERRC(remote_put_model(*rd, (src / "grande.bin").string(), "grande.bin"), Errc::invalid_argument);
    CHECK(list_dir(dir) == std::vector<std::string>{"m.bin"}); // nada do envio recusado ficou
    // A sessão continua útil depois dos erros: um envio novo funciona.
    { std::ofstream(src / "p.bin", std::ios::binary) << "pequeno"; }
    CHECK_OK(remote_put_model(*rd, (src / "p.bin").string(), "p.bin"));
    CHECK(slurp(dir / "p.bin") == "pequeno");
    // Dispositivo que não é remoto: not_supported.
    Registry local = Registry::with_default_backends();
    local.probe();
    CHECK(!local.devices().empty());
    if (!local.devices().empty())
    {
        CHECK_ERRC(remote_disk_read(*local.devices().front(), "m.bin"), Errc::not_supported);
        CHECK_ERRC(remote_model_stat(*local.devices().front(), "m.bin"), Errc::not_supported);
    }
    fs::remove_all(dir);
    fs::remove_all(src);
}

/** @brief Opções inválidas do servidor são recusadas no start. */
/** @brief Toda conexão do RODA liga o keepalive: é o que derruba as duas pontas numa queda de energia ou de cabo. */
void test_keepalive_is_on() {
    Registry sreg = server_registry();
    Server srv(sreg, server_opt());
    CHECK_OK(srv.start());
    tp::Connection c = raw_session(srv.port(), test_key());
    CHECK(c.fd() >= 0);
    const auto opt = [&](int level, int name) {
        int v = -1;
        socklen_t len = sizeof v;
        CHECK(getsockopt(c.fd(), level, name, &v, &len) == 0);
        return v;
    };
    CHECK(opt(SOL_SOCKET, SO_KEEPALIVE) == 1);
    CHECK(opt(IPPROTO_TCP, TCP_KEEPIDLE) == tp::kKeepIdleS);
    CHECK(opt(IPPROTO_TCP, TCP_KEEPINTVL) == tp::kKeepIntervalS);
    CHECK(opt(IPPROTO_TCP, TCP_KEEPCNT) == tp::kKeepCount);
    CHECK(opt(IPPROTO_TCP, TCP_USER_TIMEOUT) == static_cast<int>(tp::kUserTimeoutMs));
}

/**
 * @brief Prazo de ociosidade: com prazo curto o servidor fecha a conexão parada; com prazo negativo (o
 * `--idle-timeout-s 0` da CLI) ela continua valendo depois de uma pausa maior que aquele prazo.
 */
void test_idle_timeout() {
    /** Prazo curto do primeiro caso, em ms. */
    constexpr int kShortIdleMs = 150;
    Registry sreg = server_registry();
    {
        ServerOptions o = server_opt();
        o.idle_timeout_ms = kShortIdleMs;
        Server srv(sreg, o);
        CHECK_OK(srv.start());
        Registry creg;
        creg.add(make_remote_backend(client_cfg(srv.port(), test_key(), 2000)));
        creg.probe();
        CHECK(!creg.devices().empty());
        // Espera o EVENTO (o servidor soltar a conexão), não um tempo fixo.
        for (int i = 0; i < 500 && srv.stats().active != 0; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(srv.stats().active == 0);
    }
    {
        ServerOptions o = server_opt();
        o.idle_timeout_ms = -1; // nunca fecha por ociosidade
        Server srv(sreg, o);
        CHECK_OK(srv.start());
        Registry creg;
        creg.add(make_remote_backend(client_cfg(srv.port(), test_key(), 2000)));
        creg.probe();
        CHECK(!creg.devices().empty());
        if (!creg.devices().empty()) {
            // Pausa bem maior que o prazo curto: se o "negativo" valesse como prazo zero ou curto, a conexão cairia.
            std::this_thread::sleep_for(std::chrono::milliseconds(4 * kShortIdleMs));
            CHECK(srv.stats().active >= 1);
            CHECK_OK(creg.devices().front()->create_buffer(64));
        }
    }
}

void test_server_options() {
    Registry sreg = server_registry();
    ServerOptions o = server_opt();
    o.key = test_key();
    o.key.pop_back();
    CHECK_ERRC(Server(sreg, o).start(), Errc::invalid_argument);
    o = server_opt();
    o.max_payload = 10;
    CHECK_ERRC(Server(sreg, o).start(), Errc::invalid_argument);
    o = server_opt();
    o.bind = "nao-e-ip";
    CHECK_ERRC(Server(sreg, o).start(), Errc::invalid_argument);
}

} // namespace

int main() {
    // Os testes só precisam de que a medição responda, não de um GFLOP/s de verdade: um GEMM pequeno acaba em milissegundos mesmo sob o TSan (D-053).
    setenv("RODA_MEASURE_GEMM_DIM", "64", 1);
    log_set_level(LogLevel::error);
    test_sha256();
    test_hmac();
    test_reader();
    test_device_info_pci_address();
    test_device_info_text();
    test_server_options();
    test_remote_ops();
    test_runtime_with_remote();
    test_wrong_key();
    test_both_sides_verify();
    test_hostile_frames();
    test_hostile_new_ops();
    test_connection_limit();
    test_refused_message();
    test_remote_text();
    test_silent_server_times_out();
    test_server_dies();
    test_reconnect_by_reprobe();
    test_reconnect_window();
    test_reconnect_window_expires();
    test_model_upload_disabled();
    test_model_upload();
    test_model_client_api();
    test_model_resume_server();
    test_model_quota();
    test_model_client_resume();
    test_runtime_suspends_and_recovers_remote();
    test_resident_weights_survive_reconnect();
    test_layered_survives_remote_loss();
    test_keepalive_is_on();
    test_idle_timeout();
    return roda_test::finish("transport");
}
