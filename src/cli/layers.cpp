/**
 * @file layers.cpp
 * @brief `roda layers`: corte por camadas (modo 3, D-023) com um MLP aleatório, conferido contra uma referência independente no host.
 */
#include "cli.hpp"
#include "roda/measure.hpp"
#include "roda/version.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>

namespace roda::cli {
namespace {

/** @brief Maior número de multiplicações por linha (somadas) para o comando também calcular a referência no host (4e8: ~1 s); acima disso só diz que não conferiu. */
constexpr double kMaxReferenceMacs = 4e8;

/** @brief Valores determinísticos em [-scale, scale). @param n Quantidade. @param seed Semente. @param scale Amplitude. @return Os valores. */
std::vector<float> make_values(std::size_t n, uint32_t seed, float scale) {
    std::vector<float> v(n);
    uint32_t s = seed;
    for (float &f : v) {
        s = s * 1664525u + 1013904223u;
        f = scale * static_cast<float>(static_cast<int32_t>(s >> 8) - (1 << 23)) / static_cast<float>(1 << 23);
    }
    return v;
}

/** @brief Referência no host (laços ingênuos, double): `act(x·W + b)` camada a camada. */
std::vector<float> reference(const std::vector<DenseLayerSpec> &layers, std::size_t m, const std::vector<float> &x) {
    std::vector<float> cur = x;
    for (const DenseLayerSpec &l : layers) {
        std::vector<float> next(m * l.outputs);
        for (std::size_t r = 0; r < m; ++r)
            for (std::size_t j = 0; j < l.outputs; ++j) {
                double acc = static_cast<double>(l.bias[j]);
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

} // namespace

int cmd_layers(const Registry &reg, const LayersOptions &opt) {
    // Tamanho do modelo no host, conferido antes de gerar qualquer coisa.
    uint64_t host_bytes = 0;
    double macs_per_row = 0;
    for (std::size_t l = 0; l + 1 < opt.widths.size(); ++l) {
        host_bytes += static_cast<uint64_t>(opt.widths[l]) * opt.widths[l + 1] * sizeof(float);
        macs_per_row += static_cast<double>(opt.widths[l]) * static_cast<double>(opt.widths[l + 1]);
    }
    if (host_bytes > kMaxLayersHostBytes) {
        std::fprintf(stderr, "roda: this model has %s of weights; 'roda layers' generates at most %s on the host\n", mib(host_bytes).c_str(), mib(kMaxLayersHostBytes).c_str());
        return 1;
    }
    std::vector<std::vector<float>> weights, biases;
    std::vector<DenseLayerSpec> layers;
    for (std::size_t l = 0; l + 1 < opt.widths.size(); ++l) {
        const std::size_t in = opt.widths[l], out = opt.widths[l + 1];
        weights.push_back(make_values(in * out, 1000 + static_cast<uint32_t>(l), 1.0f / std::sqrt(static_cast<float>(in))));
        biases.push_back(make_values(out, 2000 + static_cast<uint32_t>(l), 0.1f));
    }
    for (std::size_t l = 0; l + 1 < opt.widths.size(); ++l)
        layers.push_back(DenseLayerSpec{opt.widths[l], opt.widths[l + 1], weights[l], biases[l], l + 2 < opt.widths.size() ? Activation::relu : Activation::none});

    // Dispositivos: o limite de memória da demonstração vale para cada um, só neste processo.
    std::vector<Device *> devs;
    for (Device *d : reg.devices()) {
        if (opt.gpu_only && d->info().is_software)
            continue;
        if (opt.device_mib > 0)
            d->limit_memory_budget(static_cast<uint64_t>(opt.device_mib) << 20);
        devs.push_back(d);
    }
    LayeredOptions lo;
    lo.micro_rows = opt.micro_rows;
    if (opt.measure)
        for (Device *d : devs) {
            const DeviceMeasure m = measure_device(*d);
            if (m.gflops > 0)
                lo.speed.emplace_back(d->info().id, m.gflops);
        }
    auto model = LayeredModel::create(layers, devs, lo);
    if (!model.is_ok()) {
        std::fprintf(stderr, "roda: %s\n", model.status().message().c_str());
        if (model.status().code() == Errc::out_of_memory)
            std::fprintf(stderr, "roda: hint: add devices (--remote HOST:PORT), lower --micro-rows, or use a smaller model; the layers are cut across devices, so the sum of their free memory is what counts\n");
        return 1;
    }
    const std::vector<LayerPlacement> placement = model.value().placement();
    const std::size_t m = opt.rows;
    const std::vector<float> x = make_values(m * opt.widths.front(), 7, 1.0f);
    std::vector<float> y(m * opt.widths.back());
    const auto t0 = std::chrono::steady_clock::now();
    const Status st = model.value().forward(m, x, y, opt.micro_batches);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!st.is_ok()) {
        std::fprintf(stderr, "roda: %s\n", st.message().c_str());
        return 1;
    }
    // Só para teste: estraga a primeira saída, para a conferência abaixo provar que ainda roda (como nos outros comandos).
    if (const char *c = std::getenv("RODA_LAYERS_CORRUPT_RESULT"); c && *c == '1' && !y.empty())
        y[0] += 1.0f;
    // Conferência contra a referência no host (se não for cara demais).
    bool verified = false;
    double max_err = 0;
    if (macs_per_row * static_cast<double>(m) <= kMaxReferenceMacs) {
        const std::vector<float> want = reference(layers, m, x);
        for (std::size_t i = 0; i < y.size(); ++i)
            max_err = std::max(max_err, static_cast<double>(std::fabs(y[i] - want[i]) / (1e-3f + std::fabs(want[i]))));
        verified = true;
    }
    const bool ok = !verified || max_err <= 1e-3;
    if (opt.json) {
        JsonWriter j;
        j.begin_object().field("version", kVersion).field("rows", m).field("ms", ms).field("verified", verified).field("max_relative_error", max_err).key("stages").begin_array();
        for (const LayerPlacement &p : placement)
            j.begin_object().field("device", p.device_id).field("first_layer", p.first).field("layers", p.count).field("resident_bytes", p.resident_bytes).field("working_bytes", p.working_bytes).end_object();
        j.end_array().end_object();
        std::printf("%s\n", j.str().c_str());
        return ok ? 0 : 1;
    }
    std::printf("Layer split: %zu layer(s) of a %zu-wide MLP cut into %zu stage(s)%s\n", layers.size(), opt.widths.front(), placement.size(),
                placement.size() == 1 ? " (it fits on one device: dividing would only slow it down)" : "");
    for (const LayerPlacement &p : placement)
        std::printf("  %-10s layers %zu-%zu  weights %s  activations of %zu rows %s\n", p.device_id.c_str(), p.first, p.first + p.count - 1, mib(p.resident_bytes).c_str(), opt.micro_rows,
                    mib(p.working_bytes).c_str());
    const std::size_t at_least = (m + opt.micro_rows - 1) / opt.micro_rows;
    std::printf("forward of %zu rows: %.1f ms (micro-batches: %s; never fewer than %zu, so none has more than %zu rows)\n", m, ms,
                opt.micro_batches == 0 ? "automatic" : std::to_string(opt.micro_batches).c_str(), at_least, opt.micro_rows);
    if (verified)
        std::printf("checked against a host reference: max relative error %.2e%s\n", max_err, ok ? "" : "  <- TOO HIGH");
    else
        std::printf("not checked against the host reference (too many multiplications to compute it here)\n");
    return ok ? 0 : 1;
}

} // namespace roda::cli
