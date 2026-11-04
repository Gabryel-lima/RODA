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
