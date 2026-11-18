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
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <format>
#include <limits>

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

std::string vendor_name(uint32_t vendor_id) {
    switch (vendor_id) {
    case 0: return "n/a";
    case 0x1002: return "AMD";
    case 0x10DE: return "NVIDIA";
    case 0x8086: return "Intel";
    case 0x10005: return "software (Mesa)"; // VK_VENDOR_ID_MESA: llvmpipe/lavapipe
    default: return "unknown";
    }
}

std::string device_detail(const DeviceInfo &i) {
    std::string out;
    if (i.type == DeviceType::cpu && i.backend == "cpu") {
        out = "CPU, " + (i.driver.empty() ? std::string("roda reference kernels") : i.driver);
        return out;
    }
    if (i.is_software)
        out = "software GPU emulated on the CPU (shares the cores of cpu:0)";
    else
        out = std::string(device_type_name(i.type)) + ", " + vendor_name(i.vendor_id);
    if (i.backend == "vulkan")
        out += ", used through Vulkan" + (i.api_version.empty() ? std::string() : " " + i.api_version);
    else
        out += ", backend " + i.backend;
    out += ", " + std::string(i.is_software ? "driver" : "GPU driver") + ": " + (i.driver.empty() ? "unknown" : i.driver);
    return out;
}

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
    // Tamanho errado (resultado ausente ou cortado) é resultado errado, nunca leitura fora do vetor.
    if (got.size() != x.size() || y0.size() != x.size()) {
        max_rel_error = std::numeric_limits<double>::infinity();
        return std::max<std::size_t>(x.size(), 1);
    }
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

namespace {

/** @brief Lê a primeira linha de um arquivo de texto. @param p Caminho. @return A linha sem o fim de linha; vazia se não abriu. */
std::string first_line(const std::filesystem::path &p) {
    std::ifstream f(p);
    std::string line;
    if (f)
        std::getline(f, line);
    return line;
}

} // namespace

namespace {

/**
 * @brief Diz se o diretório de um dispositivo do sysfs é o do endereço PCI pedido (D-054).
 * @param dev Diretório (`.../hwmonN/device` ou `.../cardN/device`). @param pci_address Endereço `dddd:bb:ss.f`.
 * @return true se algum `PCI_SLOT_NAME=` do arquivo `uevent` é igual ao endereço; false se o arquivo falta ou o endereço difere.
 */
bool pci_slot_matches(const std::filesystem::path &dev, const std::string &pci_address) {
    std::ifstream f(dev / "uevent");
    std::string line;
    constexpr std::string_view kKey = "PCI_SLOT_NAME=";
    while (f && std::getline(f, line))
        if (line.rfind(kKey, 0) == 0)
            return line.compare(kKey.size(), std::string::npos, pci_address) == 0;
    return false;
}

/**
 * @brief Diz se o diretório de um dispositivo do sysfs tem o ID PCI pedido.
 * @param dev Diretório (`.../hwmonN/device` ou `.../cardN/device`). @param vendor_id Fabricante. @param device_id Modelo.
 * @param pci_address Endereço PCI; não vazio = decide só ele (distingue duas placas do mesmo modelo, D-054); vazio = decidem os IDs.
 * @return true se bate; false se faltam arquivos, são lixo ou diferem.
 */
bool pci_matches(const std::filesystem::path &dev, uint32_t vendor_id, uint32_t device_id, const std::string &pci_address) {
    if (!pci_address.empty())
        return pci_slot_matches(dev, pci_address);
    auto id_of = [&](const char *file, uint32_t &out) {
        const std::string line = first_line(dev / file);
        if (line.empty())
            return false;
        char *end = nullptr;
        const unsigned long v = std::strtoul(line.c_str(), &end, 16); // aceita o prefixo "0x"
        if (end == line.c_str() || *end != '\0')
            return false;
        out = static_cast<uint32_t>(v);
        return true;
    };
    uint32_t v = 0, d = 0;
    return id_of("vendor", v) && id_of("device", d) && v == vendor_id && d == device_id;
}

} // namespace

std::vector<SensorReading> read_sensors(const std::string &root, uint32_t vendor_id, uint32_t device_id,
                                        const std::string &pci_address) {
    namespace fs = std::filesystem;
    const bool filter = vendor_id != 0 || !pci_address.empty();
    std::vector<SensorReading> out;
    std::error_code ec;
    const fs::path hw = fs::path(root) / "class" / "hwmon";
    if (fs::is_directory(hw, ec)) {
        std::vector<fs::path> dirs;
        for (const auto &e : fs::directory_iterator(hw, ec))
            dirs.push_back(e.path());
        std::sort(dirs.begin(), dirs.end());
        for (const fs::path &d : dirs) {
            if (filter && !pci_matches(d / "device", vendor_id, device_id, pci_address))
                continue;
            std::string name = first_line(d / "name");
            if (name.empty())
                name = d.filename().string();
            for (int i = 1; i <= 8; ++i) {
                const std::string line = first_line(d / std::format("temp{}_input", i));
                if (line.empty())
                    continue;
                char *end = nullptr;
                const double milli = std::strtod(line.c_str(), &end);
                if (end == line.c_str() || *end != '\0')
                    continue; // não numérico: ignora
                out.push_back({std::format("hwmon/{}/temp{}", name, i), milli / 1000.0, "C"});
            }
        }
    }
    const fs::path drm = fs::path(root) / "class" / "drm";
    if (fs::is_directory(drm, ec)) {
        std::vector<fs::path> cards;
        for (const auto &e : fs::directory_iterator(drm, ec)) {
            const std::string n = e.path().filename().string();
            if (n.rfind("card", 0) == 0 && n.find('-') == std::string::npos)
                cards.push_back(e.path());
        }
        std::sort(cards.begin(), cards.end());
        for (const fs::path &c : cards) {
            if (filter && !pci_matches(c / "device", vendor_id, device_id, pci_address))
                continue;
            std::ifstream f(c / "device" / "pp_dpm_sclk");
            std::string line;
            while (f && std::getline(f, line)) {
                if (line.find('*') == std::string::npos)
                    continue; // a linha ativa tem "*": "1: 1200Mhz *"
                const auto colon = line.find(':');
                if (colon == std::string::npos)
                    continue;
                char *end = nullptr;
                const double mhz = std::strtod(line.c_str() + colon + 1, &end);
                if (end != line.c_str() + colon + 1)
                    out.push_back({std::format("drm/{}/sclk", c.filename().string()), mhz, "MHz"});
            }
        }
    }
    return out;
}

std::vector<SplitRange> split_ranges(std::size_t n, const std::vector<double> &weights) {
    std::vector<SplitRange> out;
    double total = 0.0;
    for (double w : weights)
        if (w > 0.0)
            total += w;
    if (n == 0 || weights.empty() || !(total > 0.0))
        return out;
    std::size_t lo = 0;
    double acc = 0.0;
    std::size_t last_positive = 0;
    for (std::size_t i = 0; i < weights.size(); ++i)
        if (weights[i] > 0.0)
            last_positive = i;
    for (std::size_t i = 0; i < weights.size(); ++i) {
        if (!(weights[i] > 0.0))
            continue;
        acc += weights[i];
        // O fim de cada pedaço é o arredondamento da fração acumulada: os pedaços ficam contíguos e somam n.
        std::size_t hi = i == last_positive ? n : static_cast<std::size_t>(static_cast<double>(n) * (acc / total) + 0.5);
        hi = std::min(std::max(hi, lo), n);
        if (hi > lo)
            out.push_back({i, lo, hi});
        lo = hi;
    }
    return out;
}

std::vector<double> speed_weights(const std::vector<double> &medians_ms, const std::vector<bool> &ok) {
    std::vector<double> w(medians_ms.size(), 0.0);
    double best = 0.0; // a menor mediana válida
    for (std::size_t i = 0; i < medians_ms.size(); ++i)
        if (i < ok.size() && ok[i] && medians_ms[i] > 0.0 && (best == 0.0 || medians_ms[i] < best))
            best = medians_ms[i];
    for (std::size_t i = 0; i < medians_ms.size(); ++i)
        if (i < ok.size() && ok[i] && medians_ms[i] > 0.0 && medians_ms[i] <= kMaxShareSlowdown * best)
            w[i] = 1.0 / medians_ms[i];
    return w;
}

std::vector<double> part_weights(const std::vector<double> &device_weights, std::size_t parts) {
    std::vector<double> out;
    const std::size_t nd = device_weights.size();
    if (nd == 0)
        return out;
    for (std::size_t j = 0; j < parts; ++j) {
        const std::size_t d = j % nd;
        const std::size_t count = (parts - d + nd - 1) / nd; // pedaços com índice ≡ d (mod nd)
        out.push_back(device_weights[d] / static_cast<double>(count));
    }
    return out;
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

HedgedTaskFn spread_task(std::shared_ptr<const SpreadInputs> in, std::shared_ptr<SpreadOutputs> outs, std::size_t index) {
    if (in->kernel == SpreadKernel::gemm)
        return [in, outs, index](Device &d, unsigned attempt) -> Status {
            if (attempt >= kSpreadAttempts)
                return Status(Errc::internal, std::format("spread task {}: attempt {} has no output slot", index, attempt));
            const std::size_t dim = in->dim;
            const std::size_t bytes = dim * dim * sizeof(float);
            std::vector<float> got(dim * dim);
            auto ba = d.create_buffer(bytes);
            if (!ba.is_ok())
                return ba.status();
            auto bb = d.create_buffer(bytes);
            if (!bb.is_ok())
                return bb.status();
            auto bc = d.create_buffer(bytes);
            if (!bc.is_ok())
                return bc.status();
            if (Status s = d.write(*ba.value(), 0, std::as_bytes(std::span(in->ga))); !s.is_ok())
                return s;
            if (Status s = d.write(*bb.value(), 0, std::as_bytes(std::span(in->gb))); !s.is_ok())
                return s;
            if (Status s = d.gemm(dim, dim, dim, *ba.value(), *bb.value(), *bc.value()); !s.is_ok())
                return s;
            if (Status s = d.read(*bc.value(), 0, std::as_writable_bytes(std::span(got))); !s.is_ok())
                return s;
            if (in->corrupt_task >= 0 && static_cast<std::size_t>(in->corrupt_task) == index && !got.empty())
                got[0] += 1.0f; // gancho de teste
            (*outs)[index][attempt] = std::move(got); // só a posição desta tentativa: a outra pode estar rodando agora
            return Status::ok();
        };
    return [in, outs, index](Device &d, unsigned attempt) -> Status {
        if (attempt >= kSpreadAttempts)
            return Status(Errc::internal, std::format("spread task {}: attempt {} has no output slot", index, attempt));
        const std::size_t n = in->x.size();
        std::vector<float> got(n);
        auto bx = d.create_buffer(n * sizeof(float));
        if (!bx.is_ok())
            return bx.status();
        auto by = d.create_buffer(n * sizeof(float));
        if (!by.is_ok())
            return by.status();
        if (Status s = d.write(*bx.value(), 0, std::as_bytes(std::span(in->x))); !s.is_ok())
            return s;
        if (Status s = d.write(*by.value(), 0, std::as_bytes(std::span(in->y))); !s.is_ok())
            return s;
        for (unsigned k = 0; k < in->iters; ++k)
            if (Status s = d.saxpy(kSaxpyA, *bx.value(), *by.value(), n); !s.is_ok())
                return s;
        if (Status s = d.read(*by.value(), 0, std::as_writable_bytes(std::span(got))); !s.is_ok())
            return s;
        if (in->corrupt_task >= 0 && static_cast<std::size_t>(in->corrupt_task) == index && !got.empty())
            got[0] += 1.0f; // gancho de teste: a conferência em lote tem de pegar isto
        (*outs)[index][attempt] = std::move(got); // só a posição desta tentativa: a outra pode estar rodando agora
        return Status::ok();
    };
}

const std::vector<float> &spread_result(const SpreadOutputs &outs, std::size_t index, unsigned winner_attempt) {
    static const std::vector<float> kNone; // fora da faixa: vazio, que a conferência conta como resultado errado
    if (index >= outs.size() || winner_attempt >= kSpreadAttempts)
        return kNone;
    return outs[index][winner_attempt];
}

RuntimeOptions spread_runtime_options(const SpreadOptions &opt) {
    RuntimeOptions ro;
    ro.policy = opt.policy;
    ro.hedge = opt.hedge;
    return ro;
}

} // namespace roda::cli
