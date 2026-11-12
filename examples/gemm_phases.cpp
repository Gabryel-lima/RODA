/**
 * @file gemm_phases.cpp
 * @brief Mede, em cada dispositivo, as três fases de UMA multiplicação de matrizes quadradas: enviar A e B,
 * calcular, trazer C. É a medição que diz se o tempo de uma operação vai na conta ou no transporte (H-013).
 * @details Confere o resultado de cada dispositivo contra o do primeiro: sai com 1 se algum difere.
 */
#include "common.hpp"

#include <cmath>
#include <memory>
#include <span>

namespace {

using namespace roda;
using namespace roda_examples;

/** @brief Texto do `--help`. */
constexpr const char *kUsage =
    "usage: gemm_phases [--dim N] [--repeat R] [--remote HOST:PORT]... [--key-file PATH] [--all-devices]\n"
    "  Times the three phases of ONE N x N x N float32 matrix product on every device: upload of A and B,\n"
    "  compute (host clock and device clock when there is one), download of C. Medians in ms.\n"
    "  --dim N            matrix side, 16 to 1024 (default 1024; N^3 must fit one gemm, 2^30)\n"
    "  --repeat R         timed runs after one warm-up, 1 to 100 (default 3)\n"
    "  --remote HOST:PORT also use the devices of a 'roda serve' (repeatable)\n"
    "  --key-file PATH    shared key for --remote (default roda.key)\n"
    "  --all-devices      include the CPU and software drivers (default: real GPUs only)\n"
    "Exit codes: 0 ok, 1 a device failed or disagreed with the first one, 2 bad usage.\n";

/** @brief Maior diferença absoluta aceita entre dispositivos, relativa ao maior valor do resultado. */
constexpr double kRelTolerance = 1e-4;

} // namespace

/** @brief Ponto de entrada. @param argc Contagem. @param argv Argumentos. @return 0, 1 ou 2 (veja o `--help`). */
int main(int argc, char **argv) {
    const Options opt = parse_options(argc, argv, kUsage, "--dim", 16, 1024);
    const std::size_t n = opt.size == 0 ? 1024 : static_cast<std::size_t>(opt.size);
    Registry reg;
    if (!open_registry(opt, reg))
        return 1;
    std::vector<float> a(n * n), b(n * n), c(n * n), ref;
    for (std::size_t i = 0; i < n * n; ++i) {
        a[i] = static_cast<float>(i % 7) * 0.25f - 0.5f;
        b[i] = static_cast<float>(i % 5) * 0.5f - 1.0f;
    }
    const std::size_t bytes = n * n * sizeof(float);
    std::printf("gemm %zux%zux%zu (%.1f MiB per matrix), %ld run(s) after 1 warm-up; medians in ms\n", n, n, n,
                static_cast<double>(bytes) / 1048576.0, opt.repeat);
    std::printf("%-10s %9s %9s %9s %9s %9s  %s\n", "device", "upload", "compute", "(device)", "download", "total", "name");
    int failures = 0, measured = 0;
    double ref_scale = 0.0;
    for (Device *d : reg.devices()) {
        if (!eligible(*d, opt.all_devices))
            continue;
        const std::string &id = d->info().id;
        auto ba = d->create_buffer(bytes), bb = d->create_buffer(bytes), bc = d->create_buffer(bytes);
        if (!ba.is_ok() || !bb.is_ok() || !bc.is_ok()) {
            std::printf("%-10s out of memory for three %zu-byte buffers\n", id.c_str(), bytes);
            ++failures;
            continue;
        }
        std::vector<double> up, comp, dev, down;
        Status s;
        for (long r = 0; r <= opt.repeat && s.is_ok(); ++r) {
            const double t0 = now_ms();
            s = d->write(*ba.value(), 0, std::as_bytes(std::span(a)));
            if (s.is_ok())
                s = d->write(*bb.value(), 0, std::as_bytes(std::span(b)));
            const double t1 = now_ms();
            if (s.is_ok())
                s = d->gemm(n, n, n, *ba.value(), *bb.value(), *bc.value());
            const double t2 = now_ms();
            const auto dev_ms = d->last_device_time_ms();
            if (s.is_ok())
                s = d->read(*bc.value(), 0, std::as_writable_bytes(std::span(c)));
            const double t3 = now_ms();
            if (r == 0)
                continue; // aquecimento: a primeira rodada paga a criação do pipeline
            up.push_back(t1 - t0);
            comp.push_back(t2 - t1);
            dev.push_back(dev_ms.value_or(-1.0));
            down.push_back(t3 - t2);
        }
        if (!s.is_ok()) {
            std::printf("%-10s failed: %s\n", id.c_str(), s.to_string().c_str());
            ++failures;
            continue;
        }
        ++measured;
        const char *verdict = "reference";
        if (ref.empty()) {
            ref = c;
            for (float v : ref)
                ref_scale = std::max(ref_scale, static_cast<double>(std::fabs(v)));
        } else {
            double worst = 0.0;
            for (std::size_t i = 0; i < c.size(); ++i)
                worst = std::max(worst, static_cast<double>(std::fabs(c[i] - ref[i])));
            const bool same = worst <= kRelTolerance * std::max(ref_scale, 1.0);
            verdict = same ? "matches" : "DIFFERS";
            failures += same ? 0 : 1;
        }
        std::printf("%-10s %9.1f %9.1f %9.1f %9.1f %9.1f  %s (%s)\n", id.c_str(), median(up), median(comp), median(dev),
                    median(down), median(up) + median(comp) + median(down), d->info().name.c_str(), verdict);
    }
    if (measured == 0) {
        std::fprintf(stderr, "no eligible device (try --all-devices)\n");
        return 1;
    }
    return failures == 0 ? 0 : 1;
}
