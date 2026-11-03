/**
 * @file stats.cpp
 * @brief Implementação de ::roda::summarize (média e desvio em duas passadas, para não perder precisão).
 */
#include "roda/stats.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace roda {

Summary summarize(std::span<const double> values) {
    std::vector<double> v;
    v.reserve(values.size());
    for (double x : values)
        if (!std::isnan(x))
            v.push_back(x);
    Summary s;
    s.n = v.size();
    if (v.empty())
        return s;
    std::sort(v.begin(), v.end());
    s.min = v.front();
    s.max = v.back();
    const std::size_t mid = v.size() / 2;
    s.median = v.size() % 2 ? v[mid] : (v[mid - 1] + v[mid]) / 2.0;
    double sum = 0.0;
    for (double x : v)
        sum += x;
    s.mean = sum / static_cast<double>(v.size());
    if (v.size() > 1) {
        double sq = 0.0;
        for (double x : v)
            sq += (x - s.mean) * (x - s.mean);
        s.stddev = std::sqrt(sq / static_cast<double>(v.size() - 1));
    }
    s.cv = s.mean != 0.0 ? s.stddev / std::fabs(s.mean) : 0.0;
    return s;
}

} // namespace roda
