/**
 * @file test_layered.cpp
 * @brief Testes do corte por camadas (::roda::plan_layer_split e ::roda::LayeredModel, modo 3 de D-023).
 * @details A colocação é testada **pura** (números, sem hardware). A execução usa **dois dispositivos de CPU de registros diferentes** com o orçamento de memória limitado
 * (`Device::limit_memory_budget`), de modo que o modelo **não cabe em nenhum dos dois sozinho** e o corte é obrigatório; o resultado é comparado com um **oráculo
 * independente** escrito aqui (laços ingênuos no host), não com o código testado.
 */
#include "check.hpp"
#include "fault_backend.hpp"
#include "roda/backend.hpp"
#include "roda/layered.hpp"
#include "roda/registry.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace roda;

/** @brief Camada para a colocação: pesos e viés em bytes e larguras. */
LayerCost cost(uint64_t weights, std::size_t in, std::size_t out, uint64_t bias = 0) { return LayerCost{weights, bias, in, out}; }

/** @brief Dispositivo para a colocação. */
SplitDevice dev(const char *id, uint64_t free_bytes, double speed = 0, uint64_t max_buffer = 0) { return SplitDevice{id, free_bytes, max_buffer, speed}; }

/** @brief Quatro camadas de 1000, 2000, 3000 e 1000 bytes de pesos, todas 10→10 (ativações: `rows*20*4` bytes). */
std::vector<LayerCost> four_layers() { return {cost(1000, 10, 10), cost(2000, 10, 10), cost(3000, 10, 10), cost(1000, 10, 10)}; }

/** @brief Tudo cabe no mais rápido: só ele é usado (dividir só atrasa). */
void test_plan_fits_in_one() {
    const auto layers = four_layers();
    const std::vector<SplitDevice> devs = {dev("slow", 100000, 5), dev("fast", 100000, 10)};
    auto r = plan_layer_split(layers, devs, 1);
    CHECK(r.is_ok());
    if (!r.is_ok())
        return;
    CHECK(r.value().size() == 1);
    CHECK(r.value()[0].device == 1 && r.value()[0].first == 0 && r.value()[0].count == 4); // o rápido (índice 1) fica com tudo
    CHECK(r.value()[0].resident_bytes == 7000);
    CHECK(r.value()[0].working_bytes == 80); // 1 linha * (10 + 10) * 4
}

/** @brief Não cabe num só: enche o mais rápido, depois o próximo, em ordem de camada. */
void test_plan_fills_fastest_first() {
    const auto layers = four_layers();
    // A: 3200 de memória, mais rápido. Camadas 0 e 1 (3000 + 80 de ativações) cabem; a 2 (+3000) não. B leva as camadas 2 e 3 (4000 + 80).
    const std::vector<SplitDevice> devs = {dev("B", 10000, 5), dev("A", 3200, 10)};
    auto r = plan_layer_split(layers, devs, 1);
    CHECK(r.is_ok());
    if (!r.is_ok())
        return;
    CHECK(r.value().size() == 2);
    CHECK(r.value()[0].device == 1 && r.value()[0].first == 0 && r.value()[0].count == 2); // A (índice 1) primeiro
    CHECK(r.value()[1].device == 0 && r.value()[1].first == 2 && r.value()[1].count == 2);
}

/** @brief Velocidade desconhecida vai depois dos conhecidos, na ordem dada. */
void test_plan_unknown_speed_last() {
    const auto layers = four_layers();
    const std::vector<SplitDevice> devs = {dev("unknown1", 3200), dev("known", 3200, 7), dev("unknown2", 100000)};
    auto r = plan_layer_split(layers, devs, 1);
    CHECK(r.is_ok());
    if (!r.is_ok())
        return;
    // O conhecido (3200) leva as camadas 0 e 1; o primeiro desconhecido (3200), só a 2 (3000 + 80; a 3 passaria); o último desconhecido, a 3.
    CHECK(r.value().size() == 3);
    CHECK(r.value()[0].device == 1);                          // o conhecido primeiro
    CHECK(r.value()[1].device == 0 && r.value()[1].count == 1); // depois os desconhecidos, na ordem dada
    CHECK(r.value()[2].device == 2 && r.value()[2].first == 3);
}

/** @brief A conta inclui as ativações de um micro-lote: o mesmo espaço serve com poucas linhas e não serve com muitas. */
void test_plan_counts_activations() {
    const auto layers = four_layers();
    const std::vector<SplitDevice> devs = {dev("only", 7100)}; // 7000 de pesos + 80 de ativações de 1 linha cabem
    CHECK(plan_layer_split(layers, devs, 1).is_ok());
    CHECK_ERRC(plan_layer_split(layers, devs, 1000), Errc::out_of_memory); // 1000 linhas pedem 80 000 bytes de ativações: não cabe em lugar nenhum
}

/** @brief O maior buffer do dispositivo vale: uma camada cujos pesos passam dele vai para outro. */
void test_plan_respects_max_buffer() {
    const auto layers = four_layers();
    const std::vector<SplitDevice> devs = {dev("A", 100000, 10, 1500), dev("B", 100000, 5)};
    auto r = plan_layer_split(layers, devs, 1);
    CHECK(r.is_ok());
    if (!r.is_ok())
        return;
    CHECK(r.value().size() == 2);
    CHECK(r.value()[0].device == 0 && r.value()[0].count == 1); // A só aceita a camada 0 (1000 <= 1500; a 1 tem 2000)
    CHECK(r.value()[1].device == 1 && r.value()[1].first == 1 && r.value()[1].count == 3);
}

/** @brief Um dispositivo que não comporta nem a primeira camada é pulado e nunca revisitado. */
void test_plan_skips_and_never_revisits() {
    const auto layers = four_layers();
    // A (rápido) leva as camadas 0 e 1. B (médio) é pequeno demais para a camada 2: é pulado. C leva o resto. B não pode ficar com a camada 3 depois.
    const std::vector<SplitDevice> devs = {dev("A", 3200, 10), dev("B", 1100, 7), dev("C", 100000, 3)};
    auto r = plan_layer_split(layers, devs, 1);
    CHECK(r.is_ok());
    if (!r.is_ok())
        return;
    CHECK(r.value().size() == 2);
    CHECK(r.value()[0].device == 0 && r.value()[0].count == 2);
    CHECK(r.value()[1].device == 2 && r.value()[1].first == 2 && r.value()[1].count == 2);
    // Pequeno demais para tudo: dispositivo sem espaço nenhum é pulado.
    const std::vector<SplitDevice> tiny = {dev("tiny", 500, 10), dev("ok", 100000, 1)};
    auto r2 = plan_layer_split(layers, tiny, 1);
    CHECK(r2.is_ok() && r2.value().size() == 1 && r2.value()[0].device == 1 && r2.value()[0].count == 4);
}

/** @brief Camada que não cabe em nenhum: out_of_memory dizendo qual camada e quanto falta. */
void test_plan_layer_too_big() {
    std::vector<LayerCost> layers = four_layers();
    layers[2] = cost(50000, 10, 10);
    const std::vector<SplitDevice> devs = {dev("A", 10000, 10), dev("B", 20000, 5)};
    auto r = plan_layer_split(layers, devs, 1);
    CHECK_ERRC(r, Errc::out_of_memory);
    CHECK(!r.is_ok() && r.status().message().find("layer 2") != std::string::npos);
    CHECK(!r.is_ok() && r.status().message().find("20000") != std::string::npos); // o maior espaço livre
}

/** @brief Entradas inválidas. */
void test_plan_invalid() {
    const auto layers = four_layers();
    const std::vector<SplitDevice> devs = {dev("A", 100000)};
    CHECK_ERRC(plan_layer_split({}, devs, 1), Errc::invalid_argument);
    CHECK_ERRC(plan_layer_split(layers, {}, 1), Errc::invalid_argument);
    CHECK_ERRC(plan_layer_split(layers, devs, 0), Errc::invalid_argument);
    CHECK_ERRC(plan_layer_split(layers, devs, (std::size_t{1} << 24) + 1), Errc::invalid_argument);
}

/** @brief Oráculo independente: `act(x·W + b)` camada a camada, em laços ingênuos no host (double). */
std::vector<float> oracle(const std::vector<DenseLayerSpec> &layers, std::size_t m, const std::vector<float> &x) {
    std::vector<float> cur = x;
    for (const DenseLayerSpec &l : layers) {
        std::vector<float> next(m * l.outputs);
        for (std::size_t r = 0; r < m; ++r)
            for (std::size_t j = 0; j < l.outputs; ++j) {
                double acc = l.bias.empty() ? 0.0 : static_cast<double>(l.bias[j]);
                for (std::size_t k = 0; k < l.inputs; ++k)
                    acc += static_cast<double>(cur[r * l.inputs + k]) * static_cast<double>(l.weights[k * l.outputs + j]);
                if (l.activation == Activation::relu && acc < 0.0)
                    acc = 0.0;
                next[r * l.outputs + j] = static_cast<float>(acc);
            }
        cur = std::move(next);
    }
    return cur;
}

/** @brief Valores determinísticos em [-1, 1). @param n Quantidade. @param seed Semente. @return Os valores. */
std::vector<float> values(std::size_t n, uint32_t seed) {
    std::vector<float> v(n);
    uint32_t s = seed;
    for (float &f : v) {
        s = s * 1664525u + 1013904223u;
        f = static_cast<float>(static_cast<int32_t>(s >> 8) - (1 << 23)) / static_cast<float>(1 << 23);
    }
    return v;
}

/** @brief O modelo do teste de execução: 32→64→64→32→8, ReLU nas três primeiras, viés nas camadas 0, 1 e 3. */
struct Net {
    std::vector<std::vector<float>> w, b; /**< Pesos e vieses (donos dos dados que os spans apontam). */
    std::vector<DenseLayerSpec> layers;   /**< As camadas. */
    /** @brief Monta o modelo. */
    Net() {
        const std::size_t widths[] = {32, 64, 64, 32, 8};
        for (std::size_t l = 0; l < 4; ++l) {
            w.push_back(values(widths[l] * widths[l + 1], 100 + static_cast<uint32_t>(l)));
            b.push_back(l == 2 ? std::vector<float>{} : values(widths[l + 1], 200 + static_cast<uint32_t>(l)));
        }
        for (std::size_t l = 0; l < 4; ++l)
            layers.push_back(DenseLayerSpec{widths[l], widths[l + 1], w[l], b[l], l < 3 ? Activation::relu : Activation::none});
    }
};

/** @brief Compara com o oráculo (tolerância relativa e absoluta pequena: float contra double). @param got Obtido. @param want Esperado. @return true se bate. */
bool close(const std::vector<float> &got, const std::vector<float> &want) {
    if (got.size() != want.size())
        return false;
    for (std::size_t i = 0; i < got.size(); ++i)
        if (std::fabs(got[i] - want[i]) > 1e-4f + 1e-4f * std::fabs(want[i]))
            return false;
    return true;
}

/** @brief Execução: o modelo não cabe em nenhum dos dois dispositivos, o corte é obrigatório e o resultado bate com o oráculo em vários tamanhos de micro-lote. */
void test_layered_forward() {
    Registry ra, rb;
    ra.add(make_cpu_backend());
    rb.add(make_cpu_backend());
    ra.probe();
    rb.probe();
    Device *a = ra.find("cpu:0"), *b = rb.find("cpu:0");
    CHECK(a != nullptr && b != nullptr);
    if (!a || !b)
        return;
    a->limit_memory_budget(30 * 1024); // 30 KiB: cabem as camadas 0 e 1 (25 KiB de pesos) e as ativações de 8 linhas
    b->limit_memory_budget(20 * 1024); // 20 KiB: cabem as camadas 2 e 3
    Net net;
    LayeredOptions opt;
    opt.micro_rows = 8;
    opt.speed = {{"cpu:0", 1.0}}; // o mesmo id nos dois: a ordem dada decide
    Device *devs[] = {a, b};
    // Nenhum dos dois cabe o modelo sozinho (35 KiB): com um só, o corte falha dizendo que falta memória.
    Device *only_a[] = {a};
    CHECK_ERRC(LayeredModel::create(net.layers, only_a, opt), Errc::out_of_memory);
    auto model = LayeredModel::create(net.layers, devs, opt);
    CHECK_OK(model);
    if (!model.is_ok())
        return;
    CHECK(model.value().stage_count() == 2);
    const auto pl = model.value().placement();
    CHECK(pl.size() == 2 && pl[0].first == 0 && pl[0].count == 2 && pl[1].first == 2 && pl[1].count == 2);
    CHECK(model.value().input_width() == 32 && model.value().output_width() == 8);
    CHECK(model.value().uploads() == 0); // nada sobe antes do primeiro forward

    for (std::size_t m : {std::size_t{1}, std::size_t{5}, std::size_t{37}}) {
        const std::vector<float> x = values(m * 32, 300 + static_cast<uint32_t>(m));
        const std::vector<float> want = oracle(net.layers, m, x);
        for (std::size_t mb : {std::size_t{0}, std::size_t{1}, std::size_t{3}, std::size_t{5}, std::size_t{1000}}) { // 1000 > m: no máximo m; 1 vira ceil(m/8): o micro-lote nunca passa de 8 linhas
            std::vector<float> y(m * 8, -99.0f);
            CHECK_OK(model.value().forward(m, x, y, mb));
            if (!close(y, want))
                std::fprintf(stderr, "  forward diferente do oráculo com m=%zu e micro_batches=%zu\n", m, mb);
            CHECK(close(y, want));
        }
    }
    CHECK(model.value().uploads() == 2); // um envio por trecho, reaproveitado nas chamadas seguintes
    CHECK(a->memory_in_use() > 0 && b->memory_in_use() > 0);
    CHECK(a->memory_in_use() < 30 * 1024 && b->memory_in_use() < 20 * 1024); // dentro do que foi limitado: cada um guarda só o seu trecho
    // release devolve a memória; o próximo forward sobe de novo.
    model.value().release();
    CHECK(a->memory_in_use() == 0 && b->memory_in_use() == 0);
    {
        const std::vector<float> x = values(4 * 32, 7);
        std::vector<float> y(4 * 8);
        CHECK_OK(model.value().forward(4, x, y));
        CHECK(close(y, oracle(net.layers, 4, x)));
        CHECK(model.value().uploads() == 4);
    }
    // Um dispositivo só, com memória de sobra: um estágio, mesmo resultado.
    Device *big[] = {a};
    a->limit_memory_budget(a->memory_budget()); // sem efeito (só se pode diminuir), explícito: o orçamento atual é 30 KiB
    Registry rc;
    rc.add(make_cpu_backend());
    rc.probe();
    Device *c = rc.find("cpu:0");
    big[0] = c;
    auto single = LayeredModel::create(net.layers, big, opt);
    CHECK_OK(single);
    if (single.is_ok()) {
        CHECK(single.value().stage_count() == 1);
        const std::vector<float> x = values(9 * 32, 11);
        std::vector<float> y(9 * 8);
        CHECK_OK(single.value().forward(9, x, y));
        CHECK(close(y, oracle(net.layers, 9, x)));
    }
}

/** @brief Argumentos inválidos de `forward` e modelo movido. */
void test_layered_forward_invalid() {
    Registry r;
    r.add(make_cpu_backend());
    r.probe();
    Device *d[] = {r.find("cpu:0")};
    Net net;
    auto model = LayeredModel::create(net.layers, d);
    CHECK_OK(model);
    if (!model.is_ok())
        return;
    std::vector<float> x(3 * 32), y(3 * 8);
    CHECK_ERRC(model.value().forward(0, x, y), Errc::invalid_argument);
    CHECK_ERRC(model.value().forward(3, std::span<const float>(x).first(10), y), Errc::invalid_argument);
    CHECK_ERRC(model.value().forward(3, x, std::span<float>(y).first(5)), Errc::invalid_argument);
    std::vector<float> both(3 * 32); // x e y no mesmo buffer: sobrepostos
    CHECK_ERRC(model.value().forward(3, both, std::span<float>(both).first(3 * 8)), Errc::invalid_argument);
    LayeredModel moved = std::move(model.value());
    CHECK_ERRC(model.value().forward(3, x, y), Errc::invalid_argument);
    CHECK(model.value().stage_count() == 0 && model.value().input_width() == 0);
    CHECK_OK(moved.forward(3, x, y));
    // Criação inválida.
    CHECK_ERRC(LayeredModel::create({}, d), Errc::invalid_argument);
    CHECK_ERRC(LayeredModel::create(net.layers, {}), Errc::unavailable);
    LayeredOptions bad;
    bad.only = {"nao-existe"};
    CHECK_ERRC(LayeredModel::create(net.layers, d, bad), Errc::invalid_argument);
    LayeredOptions zero;
    zero.micro_rows = 0;
    CHECK_ERRC(LayeredModel::create(net.layers, d, zero), Errc::invalid_argument);
}

/** @brief Um estágio que falha (sem memória para subir) faz o `forward` voltar com o erro dele, **sem travar** os outros estágios que esperam. */
void test_layered_failure_does_not_hang() {
    for (int victim = 0; victim < 2; ++victim) { // falha no primeiro estágio, e no segundo
        Registry ra, rb;
        ra.add(make_cpu_backend());
        rb.add(make_cpu_backend());
        ra.probe();
        rb.probe();
        Device *a = ra.find("cpu:0"), *b = rb.find("cpu:0");
        a->limit_memory_budget(30 * 1024);
        b->limit_memory_budget(20 * 1024);
        Net net;
        LayeredOptions opt;
        opt.micro_rows = 8;
        Device *devs[] = {a, b};
        auto model = LayeredModel::create(net.layers, devs, opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        (victim == 0 ? a : b)->limit_memory_budget(1); // depois da criação: o envio dos pesos falha com out_of_memory
        const std::vector<float> x = values(40 * 32, 5);
        std::vector<float> y(40 * 8);
        CHECK_ERRC(model.value().forward(40, x, y, 8), Errc::out_of_memory); // volta (um defeito de sincronia aqui trava o teste: o prazo do CTest o pega)
    }
}

/**
 * @brief Um estágio do MEIO falha **depois de milissegundos de trabalho**, quando o estágio seguinte já está esperando por ele há tempo: a falha tem de acordá-lo (senão o `forward` trava para sempre).
 * @details Três dispositivos: A leva a camada 0 (512x512), B as camadas 1 e 2 (512x512 e 512x1024) e C a camada 3 (1024x512). Com **um** micro-lote só (32 linhas = micro_rows), o estágio 0 entrega e termina, e depois disso só a falha do
 * estágio B pode acordar o C (com vários micro-lotes, as notificações normais do estágio 0 o acordariam por acaso e esconderiam o defeito). B falha ao alocar a saída da camada 2, **depois** de calcular a camada 1 (milissegundos), e para
 * isso o orçamento dele é cortado, depois de uma chamada que já subiu tudo, até o que cabe entrada + saída da camada 1 mas não a saída da camada 2 (128 KiB contra 64 + 128).
 */
void test_layered_failure_wakes_waiting_stages() {
    Registry ra, rb, rc;
    ra.add(make_cpu_backend());
    rb.add(make_cpu_backend());
    rc.add(make_cpu_backend());
    ra.probe();
    rb.probe();
    rc.probe();
    Device *devs[] = {ra.find("cpu:0"), rb.find("cpu:0"), rc.find("cpu:0")};
    devs[0]->limit_memory_budget(1300 * 1024); // 1,3 MiB: a camada 0 (1 MiB) e as ativações; a 1 não cabe junto
    devs[1]->limit_memory_budget(3400 * 1024); // 3,4 MiB: as camadas 1 e 2 (3 MiB) e as ativações; a 3 não cabe junto
    devs[2]->limit_memory_budget(2400 * 1024); // 2,4 MiB: a camada 3 (2 MiB) e as ativações
    const std::vector<float> w0 = values(512 * 512, 1), w1 = values(512 * 512, 2), w2 = values(512 * 1024, 3), w3 = values(1024 * 512, 4);
    const std::vector<DenseLayerSpec> layers = {{512, 512, w0, {}, Activation::relu}, {512, 512, w1, {}, Activation::relu}, {512, 1024, w2, {}, Activation::relu}, {1024, 512, w3, {}, Activation::none}};
    LayeredOptions opt;
    opt.micro_rows = 32;
    auto model = LayeredModel::create(layers, devs, opt);
    CHECK_OK(model);
    if (!model.is_ok() || model.value().stage_count() != 3) {
        CHECK(model.is_ok() && model.value().stage_count() == 3);
        return;
    }
    const std::vector<float> x = values(256 * 512, 9);
    std::vector<float> y(256 * 512);
    CHECK_OK(model.value().forward(256, x, y, 8)); // sobe os três trechos e funciona
    devs[1]->limit_memory_budget(devs[1]->memory_in_use() + 129 * 1024); // cabe entrada + saída da camada 1 (64 + 64 KiB), não a saída da camada 2 (128 KiB) com a da 1 ainda viva
    std::vector<float> y1(32 * 512);
    CHECK_ERRC(model.value().forward(32, std::span<const float>(x).first(32 * 512), y1, 1), Errc::out_of_memory); // micro_batches = 1: um micro-lote de 32 linhas // volta; sem acordar o estágio C, ficaria esperando para sempre
}

/** @brief Três dispositivos falsos com `dense`, cada um com 26500 bytes, em um registro; `fault:0` é o mais rápido, depois `fault:1` e `fault:2`. O modelo (`Net`, micro_rows 2) cabe em dois deles: `fault:0` leva as camadas 0 e 1 e `fault:1` as 2 e 3; `fault:2` fica de reserva. */
struct Fleet {
    Registry reg;                                   /**< Os dispositivos. */
    std::shared_ptr<std::atomic<int>> gate1 = std::make_shared<std::atomic<int>>(0); /**< Portão de recuperação do `fault:1`. */
    std::vector<Device *> devs;                     /**< `fault:0`, `fault:1`, `fault:2`. */
    LayeredOptions opt;                             /**< Opções: micro_rows 2 e as velocidades 3, 2, 1. */
    /** @brief Monta. @param fail1 Operação em que o `fault:1` passa a falhar (-1 = nunca). @param fail0 Idem para o `fault:0`. @param with Erro das falhas. @param recoverable O `fault:1` se declara recuperável. @param budget2 Orçamento do `fault:2`. */
    explicit Fleet(int fail1, int fail0 = -1, Errc with = Errc::device_lost, bool recoverable = false, uint64_t budget2 = 26500) {
        std::vector<roda_test::FaultSpec> specs(3);
        for (auto &s : specs) {
            s.budget = 26500;
            s.has_dense = true;
            s.fail_with = with;
        }
        specs[0].fail_after = fail0;
        specs[1].fail_after = fail1;
        specs[1].recoverable = recoverable;
        specs[1].recover_gate = gate1;
        specs[2].budget = budget2;
        reg.add(std::make_unique<roda_test::FaultBackend>(std::move(specs)));
        reg.probe();
        devs = {reg.find("fault:0"), reg.find("fault:1"), reg.find("fault:2")};
        opt.micro_rows = 2;
        opt.speed = {{"fault:0", 3.0}, {"fault:1", 2.0}, {"fault:2", 1.0}};
    }
    /** @brief Os ids do corte atual. @param m Modelo. @return Os ids dos dispositivos, em ordem de camada. */
    static std::vector<std::string> ids(const LayeredModel &m) {
        std::vector<std::string> out;
        for (const LayerPlacement &p : m.placement())
            out.push_back(p.device_id);
        return out;
    }
};

/** @brief `forward` do lote e conferência contra o oráculo. @param model Modelo. @param net Camadas. @param m Linhas. @return true se deu ok e bateu. */
bool forward_matches(const LayeredModel &model, const Net &net, std::size_t m) {
    const std::vector<float> x = values(m * 32, 900 + static_cast<uint32_t>(m));
    std::vector<float> y(m * 8, -99.0f);
    const Status st = model.forward(m, x, y, 4);
    if (!st.is_ok())
        std::fprintf(stderr, "  forward falhou: %s\n", st.message().c_str());
    return st.is_ok() && close(y, oracle(net.layers, m, x));
}

/** @brief A operação em que um dispositivo cai no meio do primeiro lote (depois de subir os pesos): o `forward` refaz o corte com os que sobraram e o resultado bate com o oráculo. */
void test_layered_replaces_after_loss() {
    for (int victim = 0; victim < 2; ++victim) { // o dispositivo do segundo trecho cai; e o do primeiro
        Fleet f(victim == 1 ? 12 : -1, victim == 0 ? 12 : -1);
        Net net;
        auto model = LayeredModel::create(net.layers, f.devs, f.opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:1"}));
        CHECK(model.value().replacements() == 0);
        CHECK(forward_matches(model.value(), net, 20)); // cai no meio do lote; o resultado sai certo
        CHECK(model.value().replacements() == 1);
        const auto ids = Fleet::ids(model.value());
        CHECK(ids == (victim == 1 ? std::vector<std::string>{"fault:0", "fault:2"} : std::vector<std::string>{"fault:1", "fault:2"}));
        CHECK(forward_matches(model.value(), net, 7)); // e continua funcionando no corte novo, sem refazer de novo
        CHECK(model.value().replacements() == 1);
        // a memória que o dispositivo perdido segurava foi devolvida
        CHECK(f.devs[victim == 1 ? 1 : 0]->memory_in_use() == 0);
    }
}

/** @brief `timeout` também é queda (o mesmo critério do runtime), mas `out_of_memory` **não** refaz o corte: o erro volta como está. */
void test_layered_replaces_only_on_loss_codes() {
    {
        Fleet f(12, -1, Errc::timeout);
        Net net;
        auto model = LayeredModel::create(net.layers, f.devs, f.opt);
        CHECK_OK(model);
        if (model.is_ok()) {
            CHECK(forward_matches(model.value(), net, 20));
            CHECK(model.value().replacements() == 1);
        }
    }
    for (Errc other : {Errc::out_of_memory, Errc::backend_error}) {
        Fleet f(12, -1, other);
        Net net;
        auto model = LayeredModel::create(net.layers, f.devs, f.opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        const std::vector<float> x = values(20 * 32, 5);
        std::vector<float> y(20 * 8);
        CHECK_ERRC(model.value().forward(20, x, y, 4), other);
        CHECK(model.value().replacements() == 0);
        CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:1"}));
    }
}

/** @brief Se o que sobrou não comporta o modelo, o `forward` devolve `device_lost` com a causa, o corte antigo continua valendo e **nada** fica excluído (um segundo `forward` tenta de novo e dá o mesmo erro, sem travar). */
void test_layered_loss_with_no_room_left() {
    Fleet f(12, -1, Errc::device_lost, false, 1000); // o reserva (`fault:2`) tem 1000 bytes: não comporta as camadas 2 e 3
    Net net;
    auto model = LayeredModel::create(net.layers, f.devs, f.opt);
    CHECK_OK(model);
    if (!model.is_ok())
        return;
    const std::vector<float> x = values(20 * 32, 5);
    std::vector<float> y(20 * 8);
    for (int round = 0; round < 2; ++round) {
        const Status st = model.value().forward(20, x, y, 4);
        CHECK(st.code() == Errc::device_lost);
        CHECK(st.message().find("fault:1 was lost") != std::string::npos);
        CHECK(st.message().find("cannot hold the model") != std::string::npos);
        CHECK(model.value().replacements() == 0);
        CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:1"}));
    }
}

/** @brief Um dispositivo recuperável que **volta** fica no corte e recebe os pesos de novo (os buffers de antes morreram); um que **não volta** é excluído; um que diz que voltou e **cai de novo no mesmo `forward`** é excluído na segunda queda (a segunda chance é uma por `forward`). */
void test_layered_recoverable_device() {
    Net net;
    {   // volta: o corte não muda, os pesos sobem de novo
        Fleet f(12, -1, Errc::device_lost, true);
        f.gate1->store(1);
        auto model = LayeredModel::create(net.layers, f.devs, f.opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        CHECK(forward_matches(model.value(), net, 20));
        CHECK(model.value().replacements() == 1);
        CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:1"}));
        CHECK(model.value().uploads() == 4); // dois trechos, e de novo os dois depois da queda
    }
    {   // não volta: excluído, o reserva assume
        Fleet f(12, -1, Errc::device_lost, true);
        f.gate1->store(2);
        auto model = LayeredModel::create(net.layers, f.devs, f.opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        CHECK(forward_matches(model.value(), net, 20));
        CHECK(model.value().replacements() == 1);
        CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:2"}));
    }
    {   // diz que voltou mas cai de novo: duas voltas (uma recuperação, uma exclusão)
        Fleet f(12, -1, Errc::device_lost, true);
        f.gate1->store(3);
        auto model = LayeredModel::create(net.layers, f.devs, f.opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        CHECK(forward_matches(model.value(), net, 20));
        CHECK(model.value().replacements() == 2);
        CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:2"}));
    }
}

/**
 * @brief Retomada (D-072): quando o **último** estágio cai no meio do lote, as linhas que ele já tinha terminado não são refeitas. O ponto da queda varia (op 8 a 79 do `fault:1`):
 * em todos o resultado bate com o oráculo, `resumed_rows` é múltiplo do micro-lote (2 linhas) e menor que o lote, e em algum ponto é maior que zero.
 */
void test_layered_resumes_the_batch() {
    Net net;
    std::size_t with_resume = 0;
    for (int at = 8; at < 80; ++at) {
        Fleet f(at); // o fault:1 (último estágio com 2 trechos) cai na operação `at` e não volta
        auto model = LayeredModel::create(net.layers, f.devs, f.opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        CHECK(forward_matches(model.value(), net, 20));
        const uint64_t resumed = model.value().resumed_rows();
        CHECK(resumed % 2 == 0 && resumed < 20);
        if (resumed > 0) {
            ++with_resume;
            CHECK(model.value().replacements() >= 1);
        }
        if (model.value().replacements() == 0)
            CHECK(resumed == 0);
    }
    CHECK(with_resume > 0); // sem a retomada isto seria sempre 0
    Fleet clean(-1);        // sem queda: nada retomado
    auto model = LayeredModel::create(net.layers, clean.devs, clean.opt);
    CHECK_OK(model);
    if (model.is_ok()) {
        CHECK(forward_matches(model.value(), net, 20));
        CHECK(model.value().resumed_rows() == 0);
    }
}

/** @brief `readmit_every` (D-069): o `forward` readmite sozinho no N-ésimo; com 0 (o padrão) o excluído que voltou continua fora. */
void test_layered_readmit_every() {
    Net net;
    for (const uint64_t every : {uint64_t{0}, uint64_t{2}}) {
        Fleet f(12, -1, Errc::device_lost, true);
        f.gate1->store(2); // o fault:1 cai e não volta: o reserva assume
        f.opt.readmit_every = every == 2 ? 0 : every; // com 2, o valor vem do setter (D-073)
        auto model = LayeredModel::create(net.layers, f.devs, f.opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        CHECK(model.value().readmit_every() == f.opt.readmit_every);
        if (every == 2) {
            model.value().set_readmit_every(2);
            CHECK(model.value().readmit_every() == 2);
        }
        CHECK(forward_matches(model.value(), net, 20)); // 1º forward: a queda acontece aqui
        CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:2"}));
        const uint64_t rep = model.value().replacements();
        f.gate1->store(1); // agora volta
        CHECK(forward_matches(model.value(), net, 20)); // 2º forward: com every == 2 ele readmite no começo
        if (every == 0) {
            CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:2"}));
            CHECK(model.value().replacements() == rep);
            CHECK(forward_matches(model.value(), net, 20));
            CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:2"}));
        } else {
            CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:1"}));
            CHECK(model.value().replacements() == rep + 1);
            CHECK(forward_matches(model.value(), net, 20)); // 3º: nada excluído, nada a fazer
            CHECK(model.value().replacements() == rep + 1);
        }
    }
}

/**
 * @brief `readmit_interval_ms` (D-075): com 1 ms o excluído que voltou reentra depois de alguns `forward` (sem `sleep`: cada `forward` é trabalho de verdade, e o laço tem teto);
 * com 0 (padrão) ou com 1 hora ele continua fora; o setter troca o valor e vale no próximo `forward`.
 */
void test_layered_readmit_interval() {
    Net net;
    const std::vector<std::string> out = {"fault:0", "fault:2"}, back = {"fault:0", "fault:1"};
    for (const uint64_t ms : {uint64_t{0}, uint64_t{3600000}, uint64_t{1}}) {
        Fleet f(12, -1, Errc::device_lost, true);
        f.gate1->store(2); // o fault:1 cai e não volta: o reserva assume
        f.opt.readmit_interval_ms = ms;
        auto model = LayeredModel::create(net.layers, f.devs, f.opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        CHECK(model.value().readmit_interval_ms() == ms);
        CHECK(forward_matches(model.value(), net, 20)); // a queda acontece aqui
        CHECK(Fleet::ids(model.value()) == out);
        f.gate1->store(1); // agora volta
        bool restored = false;
        for (int i = 0; i < (ms == 1 ? 2000 : 60) && !restored; ++i) {
            CHECK(forward_matches(model.value(), net, 20));
            restored = Fleet::ids(model.value()) == back;
        }
        CHECK(restored == (ms == 1));
        if (ms != 1)
            CHECK(Fleet::ids(model.value()) == out);
    }
    {   // pelo setter, depois da criação
        Fleet f(12, -1, Errc::device_lost, true);
        f.gate1->store(2);
        auto model = LayeredModel::create(net.layers, f.devs, f.opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        CHECK(forward_matches(model.value(), net, 20));
        f.gate1->store(1);
        model.value().set_readmit_interval_ms(1);
        CHECK(model.value().readmit_interval_ms() == 1);
        bool restored = false;
        for (int i = 0; i < 2000 && !restored; ++i) {
            CHECK(forward_matches(model.value(), net, 20));
            restored = Fleet::ids(model.value()) == back;
        }
        CHECK(restored);
    }
}

/** @brief O intervalo de `readmit_interval_ms` com relógio injetado (D-077), sem depender da velocidade da máquina: o limite exato, e toda tentativa (a que falha e a manual) reinicia a contagem. */
void test_layered_readmit_interval_clock() {
    constexpr int64_t kMs = 1000000; // nanossegundos em 1 ms
    const std::vector<std::string> out{"fault:0", "fault:2"}, back{"fault:0", "fault:1"};
    Net net;
    for (const bool manual : {false, true}) { // quem faz a tentativa que falha: o tempo ou o `readmit` do usuário
        Fleet f(12, -1, Errc::device_lost, true);
        f.gate1->store(2); // o fault:1 cai e não volta: o reserva assume
        auto now = std::make_shared<std::atomic<int64_t>>(5000 * kMs);
        f.opt.clock_ns = [now] { return now->load(); };
        f.opt.readmit_interval_ms = 1000;
        auto model = LayeredModel::create(net.layers, f.devs, f.opt);
        CHECK_OK(model);
        if (!model.is_ok())
            return;
        CHECK(forward_matches(model.value(), net, 20)); // a queda acontece aqui
        CHECK(Fleet::ids(model.value()) == out);
        const int64_t attempt = manual ? 5500 : 6000; // instante da tentativa que falha, em ms
        now->store(attempt * kMs);
        if (manual) {
            auto r = model.value().readmit();
            CHECK(r.is_ok() && r.value() == 0);
        } else {
            CHECK(forward_matches(model.value(), net, 20));
        }
        CHECK(Fleet::ids(model.value()) == out);
        f.gate1->store(1); // agora volta
        now->store((attempt + 1000) * kMs - 1); // falta 1 ns
        CHECK(forward_matches(model.value(), net, 20));
        CHECK(Fleet::ids(model.value()) == out);
        now->store((attempt + 1000) * kMs);
        CHECK(forward_matches(model.value(), net, 20));
        CHECK(Fleet::ids(model.value()) == back);
    }
}

/** @brief `readmit` em uma thread enquanto outra roda `forward` em laço: serializados pelo `forward_mutex`; todo `forward` bate com o oráculo e o corte final é o de antes da queda. */
void test_layered_readmit_concurrent() {
    Net net;
    Fleet f(12, -1, Errc::device_lost, true);
    f.gate1->store(2);
    auto model = LayeredModel::create(net.layers, f.devs, f.opt);
    CHECK_OK(model);
    if (!model.is_ok())
        return;
    CHECK(forward_matches(model.value(), net, 20)); // fault:1 excluído
    f.gate1->store(1);
    std::atomic<bool> stop{false};
    std::atomic<int> bad{0};
    std::thread caller([&] {
        for (int i = 0; i < 40 && !stop.load(); ++i)
            if (!forward_matches(model.value(), net, 20))
                ++bad;
        stop.store(true);
    });
    std::size_t total_back = 0;
    do { // `readmit` repetido: o primeiro que passa readmite o fault:1, os outros devolvem 0
        auto r = model.value().readmit();
        CHECK_OK(r);
        if (r.is_ok())
            total_back += r.value();
        std::this_thread::yield();
    } while (!stop.load());
    caller.join();
    CHECK(bad.load() == 0);
    CHECK(total_back == 1);
    CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:1"}));
}

/** @brief `readmit` (D-067): o dispositivo excluído que volta reentra no corte; o que não volta, e o modelo sem excluídos, ficam como estão (nenhuma contagem sobe). */
void test_layered_readmit() {
    Net net;
    Fleet f(12, -1, Errc::device_lost, true);
    f.gate1->store(2); // o fault:1 cai e não volta: o reserva (fault:2) assume
    auto model = LayeredModel::create(net.layers, f.devs, f.opt);
    CHECK_OK(model);
    if (!model.is_ok())
        return;
    // Sem ninguém excluído, nada a fazer: nem try_recover (o portão em 0 travaria o teste) nem contagem.
    {
        auto none = model.value().readmit();
        CHECK(none.is_ok() && none.value() == 0);
        CHECK(model.value().replacements() == 0);
    }
    CHECK(forward_matches(model.value(), net, 20));
    CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:2"}));
    const uint64_t rep = model.value().replacements();
    {   // continua perdido: nada muda
        auto r = model.value().readmit();
        CHECK(r.is_ok() && r.value() == 0);
        CHECK(model.value().replacements() == rep);
        CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:2"}));
    }
    f.gate1->store(1); // agora volta
    auto r = model.value().readmit();
    CHECK_OK(r);
    CHECK(r.is_ok() && r.value() == 1);
    CHECK(model.value().replacements() == rep + 1);
    CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:1"})); // volta pela velocidade, como na criação
    CHECK(forward_matches(model.value(), net, 20));
    {   // já não está excluído: um segundo readmit não faz nada
        auto again = model.value().readmit();
        CHECK(again.is_ok() && again.value() == 0);
        CHECK(model.value().replacements() == rep + 1);
    }
    LayeredModel moved = std::move(model.value());
    CHECK_ERRC(model.value().readmit(), Errc::invalid_argument);
}

/**
 * @brief A exclusão de um dispositivo só é gravada **quando o corte novo existe** (D-046, `replace_after_loss`): se o corte sem ele não cabe, o `forward` falha e nada
 * fica excluído; o dispositivo que só caiu **uma vez** continua valendo para o corte e para o resto da vida do modelo.
 * @details Três camadas 64→64 com viés (16640 bytes). D0 (17200 bytes, o mais rápido) leva uma; D1 (34000) leva duas; D2 (17200) é reserva. Sem D1, D0 e D2 só levam duas
 * das três camadas; sem D0, D1 e D2 levam as três. Rodada 1: D1 cai **uma vez** → o corte sem ele não cabe → erro e nada excluído. Rodada 2: D1 voltou a responder → o
 * mesmo corte funciona. Rodada 3: D0 cai uma vez → o corte com D1 e D2 cabe. **Se a rodada 1 tivesse gravado D1 como excluído mesmo sem corte novo**, a rodada 3 não teria
 * como cortar sem D0 e D1: é isso que este teste distingue (com a queda da rodada 1 permanente, ou o corte sempre refeito, as três rodadas não diferenciariam as duas
 * implementações). Os tempos das quedas vêm de `fail_once_at`, sem contar operações.
 */
void test_layered_exclusion_needs_a_new_cut() {
    const std::size_t w = 64;
    std::vector<std::vector<float>> ws, bs;
    std::vector<DenseLayerSpec> layers;
    for (uint32_t l = 0; l < 3; ++l) {
        ws.push_back(values(w * w, 60 + l));
        bs.push_back(values(w, 70 + l));
    }
    for (std::size_t l = 0; l < 3; ++l)
        layers.push_back(DenseLayerSpec{w, w, ws[l], bs[l], Activation::relu});
    auto arm0 = std::make_shared<std::atomic<int>>(-1), arm1 = std::make_shared<std::atomic<int>>(-1);
    std::vector<roda_test::FaultSpec> specs(3);
    for (auto &s : specs)
        s.has_dense = true;
    specs[0].budget = 17200;
    specs[0].fail_once_at = arm0;
    specs[1].budget = 34000;
    specs[1].fail_once_at = arm1;
    specs[2].budget = 17200;
    Registry reg;
    reg.add(std::make_unique<roda_test::FaultBackend>(std::move(specs)));
    reg.probe();
    std::vector<Device *> devs = {reg.find("fault:0"), reg.find("fault:1"), reg.find("fault:2")};
    auto *d0 = static_cast<roda_test::FaultDevice *>(devs[0]);
    auto *d1 = static_cast<roda_test::FaultDevice *>(devs[1]);
    LayeredOptions opt;
    opt.micro_rows = 1;
    opt.speed = {{"fault:0", 4.0}, {"fault:1", 3.0}, {"fault:2", 2.0}};
    auto model = LayeredModel::create(layers, devs, opt);
    CHECK_OK(model);
    if (!model.is_ok())
        return;
    CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:1"}));
    const std::vector<float> x = values(12 * w, 9);
    const std::vector<float> want = oracle(layers, 12, x);
    std::vector<float> y(12 * w);

    // Rodada 1: D1 cai uma vez; sem ele D0 e D2 levam duas camadas das três: erro, e o corte e as exclusões ficam como estavam.
    arm1->store(d1->ops.load());
    const Status lost = model.value().forward(12, x, y, 4);
    CHECK(lost.code() == Errc::device_lost);
    CHECK(lost.message().find("fault:1 was lost") != std::string::npos);
    CHECK(lost.message().find("cannot hold the model") != std::string::npos);
    CHECK(model.value().replacements() == 0);
    CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:1"}));

    // Rodada 2: D1 voltou a responder (a queda foi de uma operação só) e nada o excluiu: o mesmo corte funciona.
    CHECK_OK(model.value().forward(12, x, y, 4));
    CHECK(close(y, want));
    CHECK(model.value().replacements() == 0);
    CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:1"}));

    // Rodada 3: D0 cai uma vez; D1 e D2 levam as três camadas, **porque D1 não foi excluído na rodada 1**.
    arm0->store(d0->ops.load());
    std::fill(y.begin(), y.end(), -99.0f);
    CHECK_OK(model.value().forward(12, x, y, 4));
    CHECK(close(y, want));
    CHECK(model.value().replacements() == 1);
    CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:1", "fault:2"}));
    // E o corte novo segue funcionando.
    const std::vector<float> x2 = values(5 * w, 10);
    std::vector<float> y2(5 * w);
    CHECK_OK(model.value().forward(5, x2, y2, 2));
    CHECK(close(y2, oracle(layers, 5, x2)));
    CHECK(model.value().replacements() == 1);
}

/** @brief Depois da queda o corte pode usar **mais** dispositivos que antes (2 trechos viram 3): a lista de pesos residentes cresce junto. */
void test_layered_replaces_into_more_stages() {
    // Três camadas 64→64 com viés (16640 bytes cada). D (34000 bytes, o mais rápido) leva duas; A, B e C (17200 bytes) levam uma cada. Sem D, são três trechos.
    const std::size_t w = 64;
    std::vector<std::vector<float>> ws, bs;
    std::vector<DenseLayerSpec> layers;
    for (uint32_t l = 0; l < 3; ++l) {
        ws.push_back(values(w * w, 40 + l));
        bs.push_back(values(w, 50 + l));
    }
    for (std::size_t l = 0; l < 3; ++l)
        layers.push_back(DenseLayerSpec{w, w, ws[l], bs[l], Activation::relu});
    std::vector<roda_test::FaultSpec> specs(4);
    for (auto &s : specs) {
        s.budget = 17200;
        s.has_dense = true;
    }
    specs[0].budget = 34000;
    specs[0].fail_after = 12; // cai depois de subir os dois trechos, no meio do lote
    Registry reg;
    reg.add(std::make_unique<roda_test::FaultBackend>(std::move(specs)));
    reg.probe();
    std::vector<Device *> devs = {reg.find("fault:0"), reg.find("fault:1"), reg.find("fault:2"), reg.find("fault:3")};
    LayeredOptions opt;
    opt.micro_rows = 1;
    opt.speed = {{"fault:0", 4.0}, {"fault:1", 3.0}, {"fault:2", 2.0}, {"fault:3", 1.0}};
    auto model = LayeredModel::create(layers, devs, opt);
    CHECK_OK(model);
    if (!model.is_ok())
        return;
    CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:0", "fault:1"}));
    const std::vector<float> x = values(12 * w, 8);
    std::vector<float> y(12 * w);
    CHECK_OK(model.value().forward(12, x, y, 4));
    CHECK(close(y, oracle(layers, 12, x)));
    CHECK(Fleet::ids(model.value()) == (std::vector<std::string>{"fault:1", "fault:2", "fault:3"}));
    CHECK(model.value().stage_count() == 3 && model.value().replacements() == 1);
    CHECK(model.value().uploads() == 2 + 3);
}

} // namespace

int main() {
    test_plan_fits_in_one();
    test_plan_fills_fastest_first();
    test_plan_unknown_speed_last();
    test_plan_counts_activations();
    test_plan_respects_max_buffer();
    test_plan_skips_and_never_revisits();
    test_plan_layer_too_big();
    test_plan_invalid();
    test_layered_forward();
    test_layered_forward_invalid();
    test_layered_failure_does_not_hang();
    test_layered_failure_wakes_waiting_stages();
    test_layered_replaces_after_loss();
    test_layered_replaces_only_on_loss_codes();
    test_layered_loss_with_no_room_left();
    test_layered_recoverable_device();
    test_layered_resumes_the_batch();
    test_layered_readmit();
    test_layered_readmit_every();
    test_layered_readmit_interval();
    test_layered_readmit_interval_clock();
    test_layered_readmit_concurrent();
    test_layered_replaces_into_more_stages();
    test_layered_exclusion_needs_a_new_cut();
    return roda_test::finish("layered");
}
