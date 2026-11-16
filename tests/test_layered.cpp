/**
 * @file test_layered.cpp
 * @brief Testes do corte por camadas (::roda::plan_layer_split e ::roda::LayeredModel, modo 3 de D-023).
 * @details A colocação é testada **pura** (números, sem hardware). A execução usa **dois dispositivos de CPU de registros diferentes** com o orçamento de memória limitado
 * (`Device::limit_memory_budget`), de modo que o modelo **não cabe em nenhum dos dois sozinho** e o corte é obrigatório; o resultado é comparado com um **oráculo
 * independente** escrito aqui (laços ingênuos no host), não com o código testado.
 */
#include "check.hpp"
#include "roda/backend.hpp"
#include "roda/layered.hpp"
#include "roda/registry.hpp"

#include <cmath>
#include <cstdint>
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
    return roda_test::finish("layered");
}
