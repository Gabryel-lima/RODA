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
    "usage: gemm_phases [--dim N] [--dtype T] [--repeat R] [--remote HOST:PORT]... [--key-file PATH] [--all-devices]\n"
    "  Times the three phases of ONE N x N x N float32 matrix product on every device: upload of A and B,\n"
    "  compute (host clock and device clock when there is one), download of C. Medians in ms.\n"
    "  --dim N            matrix side, 16 to 1024 (default 1024; N^3 must fit one gemm, 2^30)\n"
    "  --dtype T          element type: f32 (default), f16 or bf16 (D-026). Half precision sends half the bytes;\n"
    "                     only devices that announce the type take part\n"
    "  --repeat R         timed runs after one warm-up, 1 to 100 (default 3)\n"
    "  --remote HOST:PORT also use the devices of a 'roda serve' (repeatable)\n"
    "  --key-file PATH    shared key for --remote (default roda.key)\n"
    "  --all-devices      include the CPU and software drivers (default: real GPUs only)\n"
    "Exit codes: 0 ok, 1 a device failed or disagreed with the first one, 2 bad usage.\n";

/**
 * @brief Maior diferença absoluta aceita entre dispositivos, relativa ao maior valor do resultado: 1e-4 em float32 e, em meia
 * precisão, uns 4 ulps do tipo (fp16 tem 10 bits de mantissa, bf16 tem 7: o arredondamento do resultado difere por ulps).
 * @param t O tipo. @return A tolerância relativa.
 */
double rel_tolerance(roda::DType t) {
    return t == roda::DType::f32 ? 1e-4 : (t == roda::DType::f16 ? 4e-3 : 4e-2);
}

} // namespace

/** @brief Ponto de entrada. @param argc Contagem. @param argv Argumentos. @return 0, 1 ou 2 (veja o `--help`). */
int main(int argc, char **argv) {
    const Options opt = parse_options(argc, argv, kUsage, "--dim", 16, 1024, /*accepts_dtype=*/true);
    const std::size_t n = opt.size == 0 ? 1024 : static_cast<std::size_t>(opt.size);
    const roda::DType dtype = opt.dtype;
    const std::size_t elem = roda::dtype_size(dtype);
    Registry reg;
    if (!open_registry(opt, reg))
        return 1;
    // As matrizes no host, já nos bytes do tipo (os valores são múltiplos pequenos de potências de 2: exatos em todos).
    std::vector<std::byte> a(n * n * elem), b(n * n * elem), c(n * n * elem);
    std::vector<float> ref;
    const auto put = [&](std::vector<std::byte> &dst, std::size_t i, float v) {
        if (dtype == roda::DType::f32) {
            std::memcpy(dst.data() + i * 4, &v, 4);
        } else {
            const uint16_t bits = roda::float_to_half_bits(dtype, v);
            std::memcpy(dst.data() + i * 2, &bits, 2);
        }
    };
    const auto get = [&](const std::vector<std::byte> &src, std::size_t i) {
        if (dtype == roda::DType::f32) {
            float v;
            std::memcpy(&v, src.data() + i * 4, 4);
            return v;
        }
        uint16_t bits;
        std::memcpy(&bits, src.data() + i * 2, 2);
        return roda::half_bits_to_float(dtype, bits);
    };
    for (std::size_t i = 0; i < n * n; ++i) {
        put(a, i, static_cast<float>(i % 7) * 0.25f - 0.5f);
        put(b, i, static_cast<float>(i % 5) * 0.5f - 1.0f);
    }
    const std::size_t bytes = n * n * elem;
    std::printf("gemm %zux%zux%zu %s (%.1f MiB per matrix), %ld run(s) after 1 warm-up; medians in ms\n", n, n, n,
                std::string(roda::dtype_name(dtype)).c_str(), static_cast<double>(bytes) / 1048576.0, opt.repeat);
    std::printf("%-10s %9s %9s %9s %9s %9s  %s\n", "device", "upload", "compute", "(device)", "download", "total", "name");
    int failures = 0, measured = 0;
    double ref_scale = 0.0;
    for (Device *d : reg.devices()) {
        if (!eligible(*d, opt.all_devices, dtype))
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
            s = d->write(*ba.value(), 0, std::span<const std::byte>(a));
            if (s.is_ok())
                s = d->write(*bb.value(), 0, std::span<const std::byte>(b));
            const double t1 = now_ms();
            if (s.is_ok())
                s = d->gemm(dtype, n, n, n, *ba.value(), *bb.value(), *bc.value());
            const double t2 = now_ms();
            const auto dev_ms = d->last_device_time_ms();
            if (s.is_ok())
                s = d->read(*bc.value(), 0, std::span<std::byte>(c));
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
            ref.resize(n * n);
            for (std::size_t i = 0; i < n * n; ++i) {
                ref[i] = get(c, i);
                ref_scale = std::max(ref_scale, static_cast<double>(std::fabs(ref[i])));
            }
        } else {
            double worst = 0.0;
            for (std::size_t i = 0; i < n * n; ++i)
                worst = std::max(worst, static_cast<double>(std::fabs(get(c, i) - ref[i])));
            const bool same = worst <= rel_tolerance(dtype) * std::max(ref_scale, 1.0);
            verdict = same ? "matches" : "DIFFERS";
            failures += same ? 0 : 1;
        }
        std::printf("%-10s %9.1f %9.1f %9.1f %9.1f %9.1f  %s (%s)\n", id.c_str(), median(up), median(comp), median(dev),
                    median(down), median(up) + median(comp) + median(down), d->info().name.c_str(), verdict);
    }
    if (measured == 0) {
        std::fprintf(stderr, "no eligible device for %s (try --all-devices)\n", std::string(roda::dtype_name(dtype)).c_str());
        return 1;
    }
    return failures == 0 ? 0 : 1;
}
