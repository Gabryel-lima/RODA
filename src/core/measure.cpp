/**
 * @file measure.cpp
 * @brief Medição curta de um dispositivo (D-042); contrato em roda/measure.hpp.
 */
#include "roda/measure.hpp"

#include <algorithm>
#include <chrono>
#include <vector>

namespace roda {
namespace {

/** @brief Mediana de poucos valores. @param v Valores (copiados; não vazio). @return A mediana. */
double median_of(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

/** @brief Relógio monotônico, em ms. @return Instante. */
double wall_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

} // namespace

DeviceMeasure measure_device(Device &d) {
    DeviceMeasure m;
    std::size_t bytes = std::min<std::size_t>(kMeasureBytes, static_cast<std::size_t>(d.memory_budget() / 8));
    if (d.info().max_allocation_bytes != 0)
        bytes = std::min<std::size_t>(bytes, static_cast<std::size_t>(d.info().max_allocation_bytes));
    if (bytes >= kMeasureMinBytes) {
        auto buf = d.create_buffer(bytes);
        if (buf.is_ok()) {
            const std::vector<std::byte> host(bytes, std::byte{1});
            std::vector<double> ms;
            bool ok = d.write(*buf.value(), 0, host).is_ok(); // aquecimento
            for (unsigned i = 0; ok && i < kMeasureRuns; ++i) {
                const double t0 = wall_ms();
                ok = d.write(*buf.value(), 0, host).is_ok();
                ms.push_back(wall_ms() - t0);
            }
            if (ok && median_of(ms) > 0.0)
                m.h2d_bytes_per_s = static_cast<double>(bytes) / (median_of(ms) / 1000.0);
        }
    }
    const std::size_t mat = kMeasureGemmDim * kMeasureGemmDim * sizeof(float);
    if (d.info().has_gemm && d.memory_budget() >= 4 * mat) {
        auto a = d.create_buffer(mat), b = d.create_buffer(mat), c = d.create_buffer(mat);
        if (a.is_ok() && b.is_ok() && c.is_ok() && d.fill(*a.value(), 0, mat, kOnePattern).is_ok() && d.fill(*b.value(), 0, mat, kOnePattern).is_ok() &&
            d.fill(*c.value(), 0, mat, 0).is_ok() && d.gemm(kMeasureGemmDim, kMeasureGemmDim, kMeasureGemmDim, *a.value(), *b.value(), *c.value()).is_ok()) {
            std::vector<double> ms;
            bool ok = true;
            for (unsigned i = 0; ok && i < kMeasureRuns; ++i) {
                const double t0 = wall_ms();
                ok = d.gemm(kMeasureGemmDim, kMeasureGemmDim, kMeasureGemmDim, *a.value(), *b.value(), *c.value()).is_ok();
                ms.push_back(wall_ms() - t0);
            }
            if (ok && median_of(ms) > 0.0)
                m.gflops = 2.0 * static_cast<double>(kMeasureGemmDim) * kMeasureGemmDim * kMeasureGemmDim / (median_of(ms) * 1e6);
        }
    }
    return m;
}

} // namespace roda
