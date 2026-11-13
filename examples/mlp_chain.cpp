/**
 * @file mlp_chain.cpp
 * @brief Mede o "modo 2" de D-023: um MLP inteiro com os pesos residentes em cada dispositivo e as ativações sem
 * sair dele. Só a entrada sobe e só a saída desce. Roda cada dispositivo sozinho e depois pares, com o lote
 * dividido na proporção das velocidades medidas.
 * @details O modelo é um MLP de verdade: cada camada é ::roda::Device::dense (D-034), com viés em todas e ReLU nas
 * ocultas (a de saída não tem ativação). Só participa o dispositivo que anuncia a operação
 * (::roda::DeviceInfo::has_dense); os outros aparecem como "skipped", em voz alta. Camadas maiores que o limite de uma
 * operação (2^30 multiplicações) são cortadas em blocos de linhas dentro do próprio dispositivo, com cópias locais.
 * Confere cada resultado contra o do primeiro dispositivo: sai com 1 se algum difere, ou se a saída de referência
 * for toda zero (uma ReLU que matasse tudo faria qualquer dispositivo "concordar").
 */
#include "common.hpp"

#include <cmath>
#include <memory>
#include <span>
#include <thread>

namespace {

using namespace roda;
using namespace roda_examples;

/** @brief Texto do `--help`. */
constexpr const char *kUsage =
    "usage: mlp_chain [--batch N] [--repeat R] [--remote HOST:PORT]... [--key-file PATH] [--all-devices]\n"
    "  Mode 2 of D-023: a whole MLP (1024-2048-2048-512, dense layers with bias, ReLU on the hidden ones) with\n"
    "  the weights resident on each device and the activations kept there. Times every device alone, then the\n"
    "  fastest one paired with each other device, splitting the batch by the measured speeds. Medians in ms.\n"
    "  A device that does not advertise the dense operation ('roda info': dense=no) is listed as skipped.\n"
    "  --batch N          rows of the input batch, 2 to 65536 (default 8192)\n"
    "  --repeat R         timed runs after one warm-up, 1 to 100 (default 3)\n"
    "  --remote HOST:PORT also use the devices of a 'roda serve' (repeatable)\n"
    "  --key-file PATH    shared key for --remote (default roda.key)\n"
    "  --all-devices      include the CPU and software drivers (default: real GPUs only)\n"
    "Exit codes: 0 ok, 1 a device failed, disagreed with the first one or the model output is all zero, 2 bad usage.\n";

/** @brief Camadas do modelo (cada uma é uma ::roda::Device::dense). */
constexpr int kLayers = 3;
/** @brief Largura de cada ativação, da entrada à saída. */
constexpr std::size_t kDims[kLayers + 1] = {1024, 2048, 2048, 512};
/** @brief Passo dos vieses do modelo: ficam em múltiplos disto, de -3 a 5 passos (-0,03 a 0,05), da ordem das ativações. */
constexpr float kBiasStep = 0.01f;
/** @brief Maior diferença absoluta aceita entre dispositivos, relativa ao maior valor da saída. */
constexpr double kRelTolerance = 1e-4;

/** @brief Os pesos de um modelo num dispositivo (enviados uma vez, fora da medição). */
struct Model {
    Device *device = nullptr;           /**< Onde os pesos moram. */
    std::unique_ptr<Buffer> w[kLayers]; /**< Pesos da camada l: `kDims[l]` x `kDims[l+1]` floats. */
    std::unique_ptr<Buffer> b[kLayers]; /**< Viés da camada l: `kDims[l+1]` floats. */
};

/**
 * @brief Ativação da camada: ReLU nas ocultas, nenhuma na de saída.
 * @param l Índice da camada, de 0 a ::kLayers - 1.
 * @return A ativação.
 */
constexpr Activation layer_activation(int l) { return l + 1 < kLayers ? Activation::relu : Activation::none; }

/**
 * @brief Cria um buffer no dispositivo com os floats dados.
 * @param d Dispositivo. @param v Valores (não vazio). @param out Recebe o buffer.
 * @return ok, ou o erro (memória insuficiente, dispositivo perdido).
 */
Status upload(Device &d, const std::vector<float> &v, std::unique_ptr<Buffer> &out) {
    auto b = d.create_buffer(v.size() * sizeof(float));
    if (!b.is_ok())
        return b.status();
    if (Status s = d.write(*b.value(), 0, std::as_bytes(std::span(v))); !s.is_ok())
        return s;
    out = std::move(b.value());
    return Status::ok();
}

/**
 * @brief Envia os pesos e os vieses a um dispositivo.
 * @param d Dispositivo. @param weights Os pesos de cada camada, no host. @param biases Os vieses de cada camada.
 * @param out Recebe o modelo.
 * @return ok, ou o erro (memória insuficiente, dispositivo perdido).
 */
Status load_model(Device &d, const std::vector<float> weights[kLayers], const std::vector<float> biases[kLayers], Model &out) {
    out.device = &d;
    for (int l = 0; l < kLayers; ++l) {
        if (Status s = upload(d, weights[l], out.w[l]); !s.is_ok())
            return s;
        if (Status s = upload(d, biases[l], out.b[l]); !s.is_ok())
            return s;
    }
    return Status::ok();
}

/**
 * @brief Uma camada: `out = act(in · w + bias)`, com `rows` linhas, cortada em blocos se passar do limite de uma operação.
 * @param d Dispositivo. @param rows Linhas do lote. @param k Largura de entrada. @param n Largura de saída.
 * @param in Ativação de entrada (`rows*k` floats). @param w Pesos (`k*n`). @param bias Viés (`n` floats).
 * @param act Ativação. @param out Recebe `rows*n` floats.
 * @return ok ou o erro do dispositivo.
 */
Status layer(Device &d, std::size_t rows, std::size_t k, std::size_t n, const Buffer &in, const Buffer &w, const Buffer &bias,
             Activation act, Buffer &out) {
    const std::size_t max_rows = std::max<std::size_t>(1, kMaxGemmMacs / (n * k));
    if (rows <= max_rows)
        return d.dense(rows, n, k, in, w, &bias, act, out);
    for (std::size_t r = 0; r < rows; r += max_rows) { // blocos dentro do dispositivo: cópias locais, sem host
        const std::size_t br = std::min(max_rows, rows - r);
        auto a = d.create_buffer(br * k * sizeof(float));
        if (!a.is_ok())
            return a.status();
        auto c = d.create_buffer(br * n * sizeof(float));
        if (!c.is_ok())
            return c.status();
        if (Status s = d.copy(in, r * k * sizeof(float), *a.value(), 0, br * k * sizeof(float)); !s.is_ok())
            return s;
        if (Status s = d.dense(br, n, k, *a.value(), w, &bias, act, *c.value()); !s.is_ok())
            return s;
        if (Status s = d.copy(*c.value(), 0, out, r * n * sizeof(float), br * n * sizeof(float)); !s.is_ok())
            return s;
    }
    return Status::ok();
}

/** @brief Tempos de uma passada, em milissegundos. */
struct Timing {
    double upload = 0.0;   /**< Enviar a entrada. */
    double compute = 0.0;  /**< As camadas, dentro do dispositivo. */
    double download = 0.0; /**< Trazer a saída. */
};

/**
 * @brief Passa `rows` linhas pelo modelo de um dispositivo.
 * @param m Modelo já carregado. @param x Entrada no host (`rows*kDims[0]` floats).
 * @param rows Linhas. @param y Recebe `rows*kDims[kLayers]` floats. @param t Recebe os tempos (pode ser NULL).
 * @return ok ou o erro do dispositivo.
 */
Status forward(const Model &m, const float *x, std::size_t rows, float *y, Timing *t) {
    Device &d = *m.device;
    std::unique_ptr<Buffer> act[kLayers + 1];
    for (int l = 0; l <= kLayers; ++l) {
        auto b = d.create_buffer(rows * kDims[l] * sizeof(float));
        if (!b.is_ok())
            return b.status();
        act[l] = std::move(b.value());
    }
    const double t0 = now_ms();
    if (Status s = d.write(*act[0], 0, std::as_bytes(std::span(x, rows * kDims[0]))); !s.is_ok())
        return s;
    const double t1 = now_ms();
    for (int l = 0; l < kLayers; ++l)
        if (Status s = layer(d, rows, kDims[l], kDims[l + 1], *act[l], *m.w[l], *m.b[l], layer_activation(l), *act[l + 1]); !s.is_ok())
            return s;
    const double t2 = now_ms();
    if (Status s = d.read(*act[kLayers], 0, std::as_writable_bytes(std::span(y, rows * kDims[kLayers]))); !s.is_ok())
        return s;
    if (t != nullptr)
        *t = Timing{t1 - t0, t2 - t1, now_ms() - t2};
    return Status::ok();
}

/**
 * @brief Maior diferença absoluta entre dois vetores do mesmo tamanho.
 * @param a Primeiro. @param b Segundo.
 * @return A maior diferença.
 */
double max_diff(const std::vector<float> &a, const std::vector<float> &b) {
    double worst = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i)
        worst = std::max(worst, static_cast<double>(std::fabs(a[i] - b[i])));
    return worst;
}

} // namespace

/** @brief Ponto de entrada. @param argc Contagem. @param argv Argumentos. @return 0, 1 ou 2 (veja o `--help`). */
int main(int argc, char **argv) {
    const Options opt = parse_options(argc, argv, kUsage, "--batch", 2, 65536);
    const std::size_t batch = opt.size == 0 ? 8192 : static_cast<std::size_t>(opt.size);
    Registry reg;
    if (!open_registry(opt, reg))
        return 1;

    std::vector<float> weights[kLayers], biases[kLayers], x(batch * kDims[0]), y(batch * kDims[kLayers]), ref;
    for (int l = 0; l < kLayers; ++l) {
        weights[l].resize(kDims[l] * kDims[l + 1]);
        for (std::size_t i = 0; i < weights[l].size(); ++i) // pequenos, para a saída não estourar em 3 camadas
            weights[l][i] = static_cast<float>(static_cast<long>((i * 7 + static_cast<std::size_t>(l)) % 13) - 6) * 0.001f;
        biases[l].resize(kDims[l + 1]);
        for (std::size_t j = 0; j < biases[l].size(); ++j) // dos dois sinais: a ReLU corta parte e deixa parte
            biases[l][j] = static_cast<float>(static_cast<long>((j * 5 + static_cast<std::size_t>(l)) % 9) - 3) * kBiasStep;
    }
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] = static_cast<float>(static_cast<long>(i % 11) - 5) * 0.1f;

    std::printf("MLP %zu-%zu-%zu-%zu (dense: bias + ReLU), batch %zu, resident weights, %ld run(s) after 1 warm-up; medians in ms\n", kDims[0],
                kDims[1], kDims[2], kDims[3], batch, opt.repeat);
    std::printf("%-22s %9s %9s %9s %9s  %s\n", "device", "total", "upload", "compute", "download", "name");

    /** Um dispositivo medido sozinho. */
    struct Single {
        Device *device; /**< O dispositivo. */
        double ms;      /**< Mediana do lote inteiro nele. */
    };
    std::vector<Single> singles;
    int failures = 0;
    double scale = 1.0;
    for (Device *d : reg.devices()) {
        if (!eligible(*d, opt.all_devices))
            continue;
        const std::string &id = d->info().id;
        if (!d->info().has_dense) { // em voz alta: um dispositivo sem a operação não some da tabela nem conta como falha
            std::printf("%-22s skipped: no dense operation on this device (%s)\n", id.c_str(), d->info().name.c_str());
            continue;
        }
        Model m;
        Status s = load_model(*d, weights, biases, m);
        std::vector<double> total, up, comp, down;
        for (long r = 0; r <= opt.repeat && s.is_ok(); ++r) {
            Timing t;
            s = forward(m, x.data(), batch, y.data(), &t);
            if (r == 0)
                continue; // aquecimento
            total.push_back(t.upload + t.compute + t.download);
            up.push_back(t.upload);
            comp.push_back(t.compute);
            down.push_back(t.download);
        }
        if (!s.is_ok()) {
            std::printf("%-22s failed: %s\n", id.c_str(), s.to_string().c_str());
            ++failures;
            continue;
        }
        const char *verdict = "reference";
        if (ref.empty()) {
            ref = y;
            std::size_t nonzero = 0;
            for (float v : ref) {
                scale = std::max(scale, static_cast<double>(std::fabs(v)));
                nonzero += v != 0.0f;
            }
            if (nonzero == 0) { // a comparação entre dispositivos não provaria nada
                std::printf("%-22s failed: the model output is all zero\n", id.c_str());
                ++failures;
            }
        } else {
            const bool same = max_diff(y, ref) <= kRelTolerance * scale;
            verdict = same ? "matches" : "DIFFERS";
            failures += same ? 0 : 1;
        }
        std::printf("%-22s %9.1f %9.1f %9.1f %9.1f  %s (%s)\n", id.c_str(), median(total), median(up), median(comp),
                    median(down), d->info().name.c_str(), verdict);
        singles.push_back(Single{d, median(total)});
    }
    if (singles.empty()) {
        std::fprintf(stderr, "no eligible device with the dense operation (try --all-devices; see 'roda info')\n");
        return 1;
    }

    // Pares: o mais rápido com cada um dos outros; cada um com os pesos, o LOTE dividido pelas velocidades medidas.
    std::sort(singles.begin(), singles.end(), [](const Single &p, const Single &q) { return p.ms < q.ms; });
    for (std::size_t j = 1; j < singles.size(); ++j) {
        const Single &fast = singles[0], &slow = singles[j];
        const double share = (1.0 / fast.ms) / (1.0 / fast.ms + 1.0 / slow.ms);
        const std::size_t r1 = std::clamp<std::size_t>(static_cast<std::size_t>(static_cast<double>(batch) * share), 1, batch - 1);
        const std::size_t r2 = batch - r1;
        const std::string pair = fast.device->info().id + " + " + slow.device->info().id;
        Model m1, m2;
        Status s = load_model(*fast.device, weights, biases, m1);
        if (s.is_ok())
            s = load_model(*slow.device, weights, biases, m2);
        std::vector<double> total;
        for (long r = 0; r <= opt.repeat && s.is_ok(); ++r) {
            Status s1, s2;
            const double t0 = now_ms();
            std::thread a([&] { s1 = forward(m1, x.data(), r1, y.data(), nullptr); });
            std::thread b([&] { s2 = forward(m2, x.data() + r1 * kDims[0], r2, y.data() + r1 * kDims[kLayers], nullptr); });
            a.join();
            b.join();
            s = s1.is_ok() ? s2 : s1;
            if (r > 0)
                total.push_back(now_ms() - t0);
        }
        if (!s.is_ok()) {
            std::printf("%-22s failed: %s\n", pair.c_str(), s.to_string().c_str());
            ++failures;
            continue;
        }
        const bool same = max_diff(y, ref) <= kRelTolerance * scale;
        failures += same ? 0 : 1;
        std::printf("%-22s %9.1f  batch split %zu + %zu rows; %.2fx the fastest alone (%s)\n", pair.c_str(), median(total), r1,
                    r2, fast.ms / median(total), same ? "matches" : "DIFFERS");
    }
    return failures == 0 ? 0 : 1;
}
