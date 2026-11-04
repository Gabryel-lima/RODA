/**
 * @file util.cpp
 * @brief Implementação das peças comuns da CLI (JSON, formatação, entradas do saxpy).
 */
#include "cli.hpp"

#include "roda/build_info.hpp"
#include "roda/version.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>

namespace roda::cli {

void JsonWriter::comma() {
    if (after_key_) {
        after_key_ = false;
        return;
    }
    if (!first_.empty()) {
        if (!first_.back())
            out_ += ',';
        first_.back() = false;
    }
}

JsonWriter &JsonWriter::raw(std::string_view text) {
    comma();
    out_ += text;
    return *this;
}

JsonWriter &JsonWriter::begin_object() {
    comma();
    out_ += '{';
    first_.push_back(true);
    return *this;
}

JsonWriter &JsonWriter::end_object() {
    out_ += '}';
    first_.pop_back();
    return *this;
}

JsonWriter &JsonWriter::begin_array() {
    comma();
    out_ += '[';
    first_.push_back(true);
    return *this;
}

JsonWriter &JsonWriter::end_array() {
    out_ += ']';
    first_.pop_back();
    return *this;
}

JsonWriter &JsonWriter::key(std::string_view k) {
    value(k);
    out_ += ':';
    after_key_ = true;
    return *this;
}

JsonWriter &JsonWriter::value(std::string_view v) {
    comma();
    out_ += '"';
    for (unsigned char c : v) {
        if (c == '"' || c == '\\') {
            out_ += '\\';
            out_ += static_cast<char>(c);
        } else if (c < 0x20) {
            out_ += std::format("\\u{:04x}", c);
        } else {
            out_ += static_cast<char>(c);
        }
    }
    out_ += '"';
    return *this;
}

JsonWriter &JsonWriter::value(const char *v) { return v ? value(std::string_view(v)) : null(); }

JsonWriter &JsonWriter::value(bool v) { return raw(v ? "true" : "false"); }

JsonWriter &JsonWriter::value(double v) { return std::isfinite(v) ? raw(std::format("{}", v)) : null(); }

JsonWriter &JsonWriter::null() { return raw("null"); }

std::string mib(uint64_t bytes) { return std::format("{:.1f} MiB", static_cast<double>(bytes) / (1024.0 * 1024.0)); }

void json_summary(JsonWriter &j, const Summary &s) {
    j.begin_object()
        .field("n", s.n)
        .field("mean", s.mean)
        .field("stddev", s.stddev)
        .field("min", s.min)
        .field("max", s.max)
        .field("median", s.median)
        .field("cv", s.cv)
        .end_object();
}

void saxpy_inputs(std::vector<float> &x, std::vector<float> &y) {
    for (std::size_t i = 0; i < x.size(); ++i) {
        x[i] = static_cast<float>(static_cast<int>(i % 1000) - 500) * 0.125f;
        y[i] = static_cast<float>(static_cast<int>((i * 7) % 997)) * 0.0625f;
    }
}

std::size_t saxpy_mismatches(const std::vector<float> &x, const std::vector<float> &y0, const std::vector<float> &got,
                             float a, double &max_rel_error, unsigned iters) {
    if (iters == 0)
        iters = 1;
    /// Erro relativo de um arredondamento em float (2^-23, de 0 a 1): o limite de cada passo é metade disso.
    constexpr double kFloatEps = 1.1920928955078125e-7;
    std::size_t bad = 0;
    max_rel_error = 0.0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double ax = static_cast<double>(a) * static_cast<double>(x[i]);
        const double ref = static_cast<double>(y0[i]) + static_cast<double>(iters) * ax;
        const double err = std::fabs(static_cast<double>(got[i]) - ref) / std::max(1.0, std::fabs(ref));
        // Com várias aplicações, cada uma arredonda o y intermediário, que pode ser bem maior que o final
        // (x e y de sinais opostos): o erro absoluto acumulado cabe em iters * eps * (|y0| + iters*|a x|).
        // Com uma só aplicação não há acúmulo e vale apenas kRelTol (comportamento de sempre).
        const double accum = iters > 1 ? iters * kFloatEps * (std::fabs(static_cast<double>(y0[i])) + iters * std::fabs(ax)) : 0.0;
        const double abs_err = std::fabs(static_cast<double>(got[i]) - ref);
        if (!(err <= kRelTol || abs_err <= accum)) // !(<=) também pega NaN
            ++bad;
        if (err > max_rel_error || std::isnan(err))
            max_rel_error = err;
    }
    return bad;
}

void gemm_inputs(std::size_t dim, std::vector<float> &a, std::vector<float> &b) {
    a.resize(dim * dim);
    b.resize(dim * dim);
    for (std::size_t i = 0; i < a.size(); ++i)
        a[i] = static_cast<float>(static_cast<int>((i * 7) % 23) - 11) * 0.25f;
    for (std::size_t i = 0; i < b.size(); ++i)
        b[i] = static_cast<float>(static_cast<int>((i * 5) % 19) - 9) * 0.125f;
}

void gemm_reference(std::size_t dim, const std::vector<float> &a, const std::vector<float> &b, std::vector<double> &ref,
                    std::vector<double> &tol) {
    ref.assign(dim * dim, 0.0);
    std::vector<double> mag(dim * dim, 0.0);
    for (std::size_t i = 0; i < dim; ++i)
        for (std::size_t p = 0; p < dim; ++p) {
            const double av = static_cast<double>(a[i * dim + p]);
            for (std::size_t j = 0; j < dim; ++j) {
                const double t = av * static_cast<double>(b[p * dim + j]);
                ref[i * dim + j] += t;
                mag[i * dim + j] += std::fabs(t);
            }
        }
    tol.resize(dim * dim);
    for (std::size_t i = 0; i < tol.size(); ++i)
        tol[i] = 1e-5 * mag[i] + 1e-6;
}

std::size_t gemm_mismatches(const std::vector<float> &got, const std::vector<double> &ref, const std::vector<double> &tol) {
    if (got.size() != ref.size() || tol.size() != ref.size())
        return ref.size();
    std::size_t bad = 0;
    for (std::size_t i = 0; i < got.size(); ++i)
        if (!(std::fabs(static_cast<double>(got[i]) - ref[i]) <= tol[i])) // !(<=) também pega NaN
            ++bad;
    return bad;
}

double overlap_ceiling(double transfer_ms, double compute_ms) {
    if (!(transfer_ms > 0.0) || !(compute_ms > 0.0)) // !(>) também pega NaN
        return 0.0;
    return std::min(transfer_ms, compute_ms) / (transfer_ms + compute_ms);
}

bool select_devices(const Registry &reg, const std::string &id, std::vector<Device *> &out) {
    out.clear();
    if (id.empty()) {
        out = reg.devices();
        return true;
    }
    if (Device *d = reg.find(id)) {
        out.push_back(d);
        return true;
    }
    std::fprintf(stderr, "roda: device '%s' not found (see 'roda info')\n", id.c_str());
    return false;
}

std::string version_line() {
    return std::format("roda {} (commit {}{}, {}, {})", kVersion, kGitCommit, kGitDirty ? "-dirty" : "", kCompiler,
                       kBuildType);
}

} // namespace roda::cli
