/**
 * @file selftest.cpp
 * @brief `roda selftest`: SAXPY em cada dispositivo, conferido elemento a elemento com o host.
 * @details É a prova mínima de computação da Fase 1. O tempo impresso é de sanidade (uma
 * rodada, com alocação e cópias); para medir, use `roda bench`.
 */
#include "cli.hpp"

#include <chrono>
#include <cstdio>
#include <span>

namespace roda::cli {
namespace {

/** @brief Resultado do selftest de um dispositivo. */
struct SelftestResult {
    Status status;              /**< Erro da API, ou ok. */
    std::size_t mismatches = 0; /**< Elementos fora da tolerância (0 = passou). */
    double max_rel_error = 0.0; /**< Maior erro relativo encontrado. */
    double ms = 0.0;            /**< Tempo de alocação + escrita + saxpy + leitura, em milissegundos. */
};

/**
 * @brief Roda o saxpy em um dispositivo e compara com a conta no host.
 * @param dev O dispositivo. @param n Elementos.
 * @return O resultado; os buffers são liberados antes de voltar.
 */
SelftestResult run_one(Device &dev, std::size_t n) {
    SelftestResult res;
    std::vector<float> x(n), y(n), got(n);
    saxpy_inputs(x, y);
    const auto t0 = std::chrono::steady_clock::now();
    auto bx = dev.create_buffer(n * sizeof(float));
    if (!bx.is_ok()) {
        res.status = bx.status();
        return res;
    }
    auto by = dev.create_buffer(n * sizeof(float));
    if (!by.is_ok()) {
        res.status = by.status();
        return res;
    }
    res.status = dev.write(*bx.value(), 0, std::as_bytes(std::span(x)));
    if (res.status.is_ok())
        res.status = dev.write(*by.value(), 0, std::as_bytes(std::span(y)));
    if (res.status.is_ok())
        res.status = dev.saxpy(kSaxpyA, *bx.value(), *by.value(), n);
    if (res.status.is_ok())
        res.status = dev.read(*by.value(), 0, std::as_writable_bytes(std::span(got)));
    res.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (res.status.is_ok())
        res.mismatches = saxpy_mismatches(x, y, got, kSaxpyA, res.max_rel_error);
    return res;
}

} // namespace

int cmd_selftest(const Registry &reg, const std::string &id, std::size_t n) {
    std::vector<Device *> devs;
    if (!select_devices(reg, id, devs))
        return 1;
    int failed = 0;
    std::printf("saxpy, n=%zu, a=%g, tolerance=%g (relative)\n", n, static_cast<double>(kSaxpyA), kRelTol);
    for (Device *d : devs) {
        SelftestResult r = run_one(*d, n);
        const bool ok = r.status.is_ok() && r.mismatches == 0;
        failed += ok ? 0 : 1;
        if (!r.status.is_ok())
            std::printf("  FAIL %-10s %s: %s\n", d->info().id.c_str(), d->info().name.c_str(),
                        r.status.to_string().c_str());
        else
            std::printf("  %s %-10s %s: %.3f ms, max_rel_error=%.3g, mismatches=%zu\n", ok ? "PASS" : "FAIL",
                        d->info().id.c_str(), d->info().name.c_str(), r.ms, r.max_rel_error, r.mismatches);
        // Quem passou importa tanto quanto o resultado: llvmpipe, RADV e NVIDIA não provam a mesma coisa.
        std::printf("       (%s)\n", device_detail(d->info()).c_str());
    }
    for (const auto &r : reg.reports())
        if (r.state != BackendState::available)
            std::printf("  SKIP backend %s: %s\n", r.name.c_str(), r.detail.c_str());
    return failed ? 1 : 0;
}

} // namespace roda::cli
