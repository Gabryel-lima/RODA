/**
 * @file cpu_backend.cpp
 * @brief Backend de referência na CPU (`cpu:0`).
 * @details Implementação direta, sem paralelismo nem SIMD explícito: o objetivo é ser
 * obviamente correta, porque é o oráculo com que os testes comparam os outros backends.
 * A memória é a RAM do host; o orçamento é uma fração da RAM física.
 */
#include "roda/backend.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/utsname.h>
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace roda {
namespace {

/** @brief Fração da RAM física usada como orçamento do `cpu:0` (0 a 1); deixa o resto ao sistema. */
constexpr double kCpuBudgetFraction = 0.5;

/** @brief Orçamento quando não dá para ler a RAM física, em bytes (1 GiB). */
constexpr uint64_t kCpuFallbackBudgetBytes = 1ull << 30;

/**
 * @brief RAM física do host.
 * @return Bytes, ou 0 se o sistema não informa.
 */
uint64_t physical_ram_bytes() {
#if defined(_WIN32)
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    if (GlobalMemoryStatusEx(&m))
        return static_cast<uint64_t>(m.ullTotalPhys);
#elif defined(_SC_PHYS_PAGES) && defined(_SC_PAGESIZE)
    long pages = sysconf(_SC_PHYS_PAGES);
    long page = sysconf(_SC_PAGESIZE);
    if (pages > 0 && page > 0)
        return static_cast<uint64_t>(pages) * static_cast<uint64_t>(page);
#endif
    return 0;
}

/** @brief Dados da CPU lidos do sistema; campo vazio ou 0 = o sistema não informou. */
struct CpuIdentity {
    std::string model;    /**< Nome comercial ("Intel(R) Core(TM) i7-13620H"), espaços repetidos colapsados. */
    std::string arch;     /**< Arquitetura do conjunto de instruções ("x86_64", "aarch64"). */
    unsigned cores = 0;   /**< Núcleos físicos (0 a 1024); 0 = desconhecido. */
    unsigned threads = 0; /**< Threads de hardware (0 a 4096); 0 = desconhecido. */
};

/** @brief Colapsa espaços repetidos e apara as pontas. @param in Texto. @return Texto limpo. */
std::string squeeze_spaces(const std::string &in) {
    std::string out;
    for (char c : in) {
        if (c == ' ' || c == '\t') {
            if (!out.empty() && out.back() != ' ')
                out += ' ';
        } else {
            out += c;
        }
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

#if defined(_WIN32)
/**
 * @brief Lê modelo, arquitetura e núcleos da CPU no Windows: o nome pelo registro (`ProcessorNameString` do processador 0), a
 * arquitetura por `GetNativeSystemInfo` e os núcleos físicos por `GetLogicalProcessorInformation` (D-036). Só leitura.
 * @param id Onde gravar (as threads já vêm preenchidas).
 */
void read_cpu_identity_windows(CpuIdentity &id) {
    char name[256] = {};
    DWORD size = sizeof name;
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString",
                     RRF_RT_REG_SZ, nullptr, name, &size) == ERROR_SUCCESS)
        id.model = squeeze_spaces(name);
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    switch (si.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64: id.arch = "x86_64"; break;
    case PROCESSOR_ARCHITECTURE_ARM64: id.arch = "aarch64"; break;
    case PROCESSOR_ARCHITECTURE_INTEL: id.arch = "x86"; break;
    default: break;
    }
    DWORD bytes = 0;
    GetLogicalProcessorInformation(nullptr, &bytes); // pergunta o tamanho
    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> info(bytes / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
    if (!info.empty() && GetLogicalProcessorInformation(info.data(), &bytes))
        for (const auto &e : info)
            if (e.Relationship == RelationProcessorCore)
                ++id.cores;
}
#endif

/**
 * @brief Lê modelo, arquitetura e núcleos da CPU (Linux: `/proc/cpuinfo` e `uname`; Windows: registro e API do sistema).
 * @details Só leitura. Em outro sistema, ou se o arquivo não abre, devolve só o que souber (as threads vêm de
 * `std::thread::hardware_concurrency`). Nunca inventa: campo desconhecido fica vazio ou 0.
 * @return A identidade.
 */
CpuIdentity read_cpu_identity() {
    CpuIdentity id;
    id.threads = std::thread::hardware_concurrency();
#if defined(_WIN32)
    read_cpu_identity_windows(id);
    return id;
#endif
#if defined(__unix__) || defined(__APPLE__)
    struct utsname u;
    if (uname(&u) == 0)
        id.arch = u.machine;
#endif
    std::ifstream f("/proc/cpuinfo");
    std::string line, physical;
    std::set<std::pair<std::string, std::string>> cores; // (physical id, core id)
    while (std::getline(f, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        const std::string key = squeeze_spaces(line.substr(0, colon));
        const std::string val = squeeze_spaces(line.substr(colon + 1));
        if (key == "model name" && id.model.empty())
            id.model = val;
        else if ((key == "Model" || key == "Hardware") && id.model.empty())
            id.model = val; // ARM: não há "model name"
        else if (key == "physical id")
            physical = val;
        else if (key == "core id")
            cores.emplace(physical, val);
    }
    id.cores = static_cast<unsigned>(cores.size());
    return id;
}

/** @brief Nome do `cpu:0` para o usuário: modelo, arquitetura, núcleos e threads. @param id A identidade. @return Texto. */
std::string cpu_display_name(const CpuIdentity &id) {
    std::string out = id.model.empty() ? "CPU (model unknown)" : id.model;
    out += " [";
    out += id.arch.empty() ? "arch unknown" : id.arch;
    if (id.cores != 0)
        out += ", " + std::to_string(id.cores) + " cores";
    out += ", " + std::to_string(id.threads) + " threads]";
    return out;
}

/** @brief Buffer na RAM do host. */
class CpuBuffer final : public Buffer {
public:
    /** @brief Aloca. @param owner Dispositivo. @param bytes Tamanho > 0. @param storage Memória já alocada (movida). */
    CpuBuffer(Device *owner, std::size_t bytes, std::vector<std::byte> storage)
        : Buffer(owner, bytes), data(std::move(storage)) {}

    std::vector<std::byte> data; /**< Conteúdo; `data.size() == size()`. */
};

/** @brief O dispositivo `cpu:0`. */
class CpuDevice final : public Device {
public:
    /** @brief Cria com o orçamento dado. @param info Descrição. @param budget Bytes. */
    CpuDevice(DeviceInfo info, uint64_t budget) : Device(std::move(info), budget) {}

protected:
    Result<std::unique_ptr<Buffer>> do_create_buffer(std::size_t bytes) override {
        std::vector<std::byte> storage;
        try {
            storage.resize(bytes);
        } catch (const std::bad_alloc &) {
            return Status(Errc::out_of_memory, "host RAM refused " + std::to_string(bytes) + " bytes");
        }
        return std::unique_ptr<Buffer>(new CpuBuffer(this, bytes, std::move(storage)));
    }

    Status do_write(Buffer &dst, std::size_t offset, std::span<const std::byte> src) override {
        std::memcpy(static_cast<CpuBuffer &>(dst).data.data() + offset, src.data(), src.size());
        return Status::ok();
    }

    Status do_read(const Buffer &src, std::size_t offset, std::span<std::byte> dst) override {
        std::memcpy(dst.data(), static_cast<const CpuBuffer &>(src).data.data() + offset, dst.size());
        return Status::ok();
    }

    Status do_saxpy(float a, const Buffer &x, Buffer &y, std::size_t n) override {
        // Lê por memcpy: os bytes do vector não têm garantia de alinhamento de float.
        const std::byte *xs = static_cast<const CpuBuffer &>(x).data.data();
        std::byte *ys = static_cast<CpuBuffer &>(y).data.data();
        for (std::size_t i = 0; i < n; ++i) {
            float xv, yv;
            std::memcpy(&xv, xs + i * sizeof(float), sizeof(float));
            std::memcpy(&yv, ys + i * sizeof(float), sizeof(float));
            yv = a * xv + yv;
            std::memcpy(ys + i * sizeof(float), &yv, sizeof(float));
        }
        return Status::ok();
    }

    Status do_reduce_sum(const Buffer &x, std::size_t n, Buffer &out) override {
        // Soma em double (menos erro que float) lendo por memcpy: sem garantia de alinhamento.
        const std::byte *xs = static_cast<const CpuBuffer &>(x).data.data();
        double acc = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            float v;
            std::memcpy(&v, xs + i * sizeof(float), sizeof(float));
            acc += static_cast<double>(v);
        }
        const float result = static_cast<float>(acc); // lido inteiro antes de gravar: out pode ser x
        std::memcpy(static_cast<CpuBuffer &>(out).data.data(), &result, sizeof result);
        return Status::ok();
    }

    Status do_gemm(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, Buffer &c) override {
        const std::byte *as = static_cast<const CpuBuffer &>(a).data.data();
        const std::byte *bs = static_cast<const CpuBuffer &>(b).data.data();
        std::byte *cs = static_cast<CpuBuffer &>(c).data.data();
        std::vector<double> row;
        try {
            row.resize(n);
        } catch (const std::bad_alloc &) {
            return Status(Errc::out_of_memory, "host RAM refused the gemm accumulation row");
        }
        for (std::size_t i = 0; i < m; ++i) { // ordem i-p-j: B é lida em linhas contíguas
            std::fill(row.begin(), row.end(), 0.0);
            for (std::size_t p = 0; p < k; ++p) {
                float av;
                std::memcpy(&av, as + (i * k + p) * sizeof(float), sizeof(float));
                const double ad = static_cast<double>(av);
                const std::byte *brow = bs + p * n * sizeof(float);
                for (std::size_t j = 0; j < n; ++j) {
                    float bv;
                    std::memcpy(&bv, brow + j * sizeof(float), sizeof(float));
                    row[j] += ad * static_cast<double>(bv);
                }
            }
            for (std::size_t j = 0; j < n; ++j) {
                const float out = static_cast<float>(row[j]);
                std::memcpy(cs + (i * n + j) * sizeof(float), &out, sizeof out);
            }
        }
        return Status::ok();
    }

    Status do_gemm_dtype(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b,
                         Buffer &c) override {
        const std::byte *as = static_cast<const CpuBuffer &>(a).data.data();
        const std::byte *bs = static_cast<const CpuBuffer &>(b).data.data();
        std::byte *cs = static_cast<CpuBuffer &>(c).data.data();
        std::vector<double> row;
        try {
            row.resize(n);
        } catch (const std::bad_alloc &) {
            return Status(Errc::out_of_memory, "host RAM refused the gemm accumulation row");
        }
        // Lê o elemento `idx` (de 16 bits) de uma matriz como float; o produto e a soma são em double (o oráculo).
        const auto load = [dtype](const std::byte *base, std::size_t idx) {
            uint16_t bits;
            std::memcpy(&bits, base + idx * sizeof(uint16_t), sizeof bits);
            return static_cast<double>(half_bits_to_float(dtype, bits));
        };
        for (std::size_t i = 0; i < m; ++i) {
            std::fill(row.begin(), row.end(), 0.0);
            for (std::size_t p = 0; p < k; ++p) {
                const double ad = load(as, i * k + p);
                for (std::size_t j = 0; j < n; ++j)
                    row[j] += ad * load(bs, p * n + j);
            }
            for (std::size_t j = 0; j < n; ++j) {
                // double -> float -> 16 bits: dois arredondamentos; o segundo é o do tipo, o primeiro só é visível em
                // empates raros, dentro da tolerância de 1 ulp que o contrato de Device::gemm(DType, ...) dá.
                const uint16_t out = float_to_half_bits(dtype, static_cast<float>(row[j]));
                std::memcpy(cs + (i * n + j) * sizeof(uint16_t), &out, sizeof out);
            }
        }
        return Status::ok();
    }

    Status do_dense_dtype(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, const Buffer *bias,
                          Activation act, Buffer &c) override {
        const std::byte *as = static_cast<const CpuBuffer &>(a).data.data();
        const std::byte *bs = static_cast<const CpuBuffer &>(b).data.data();
        const std::byte *vs = bias != nullptr ? static_cast<const CpuBuffer &>(*bias).data.data() : nullptr;
        std::byte *cs = static_cast<CpuBuffer &>(c).data.data();
        std::vector<double> row;
        try {
            row.resize(n);
        } catch (const std::bad_alloc &) {
            return Status(Errc::out_of_memory, "host RAM refused the dense accumulation row");
        }
        // Lê o elemento `idx` (de 16 bits) de uma matriz como double; o produto, a soma e o viés são em double (o oráculo, como no gemm).
        const auto load = [dtype](const std::byte *base, std::size_t idx) {
            uint16_t bits;
            std::memcpy(&bits, base + idx * sizeof(uint16_t), sizeof bits);
            return static_cast<double>(half_bits_to_float(dtype, bits));
        };
        for (std::size_t i = 0; i < m; ++i) {
            std::fill(row.begin(), row.end(), 0.0);
            for (std::size_t p = 0; p < k; ++p) {
                const double ad = load(as, i * k + p);
                for (std::size_t j = 0; j < n; ++j)
                    row[j] += ad * load(bs, p * n + j);
            }
            for (std::size_t j = 0; j < n; ++j) {
                const double v = row[j] + (vs != nullptr ? load(vs, j) : 0.0); // o viés entra antes do arredondamento
                // double -> float -> 16 bits: o segundo é o arredondamento do tipo (um só, depois do viés); o primeiro só aparece em
                // empates raros, dentro da tolerância de 1 ulp do contrato de Device::dense(DType, ...).
                // Sigmoide e GELU valem sobre a soma e levam um só arredondamento (D-076); a ReLU, mais abaixo, vem depois dele.
                uint16_t out = float_to_half_bits(dtype, static_cast<float>(act == Activation::sigmoid || act == Activation::gelu ? activation_apply(act, v) : v));
                // ReLU depois do arredondamento: a comparação é falsa para NaN, que por isso continua NaN (D-034, D-066).
                if (act == Activation::relu && half_bits_to_float(dtype, out) < 0.0f)
                    out = 0;
                std::memcpy(cs + (i * n + j) * sizeof(uint16_t), &out, sizeof out);
            }
        }
        return Status::ok();
    }

    Status do_dense(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, const Buffer *bias,
                    Activation act, Buffer &c) override {
        const std::byte *as = static_cast<const CpuBuffer &>(a).data.data();
        const std::byte *bs = static_cast<const CpuBuffer &>(b).data.data();
        const std::byte *vs = bias != nullptr ? static_cast<const CpuBuffer &>(*bias).data.data() : nullptr;
        std::byte *cs = static_cast<CpuBuffer &>(c).data.data();
        std::vector<double> row;
        try {
            row.resize(n);
        } catch (const std::bad_alloc &) {
            return Status(Errc::out_of_memory, "host RAM refused the dense accumulation row");
        }
        for (std::size_t i = 0; i < m; ++i) { // ordem i-p-j, como no gemm: B é lida em linhas contíguas
            std::fill(row.begin(), row.end(), 0.0);
            for (std::size_t p = 0; p < k; ++p) {
                float av;
                std::memcpy(&av, as + (i * k + p) * sizeof(float), sizeof(float));
                const double ad = static_cast<double>(av);
                const std::byte *brow = bs + p * n * sizeof(float);
                for (std::size_t j = 0; j < n; ++j) {
                    float bv;
                    std::memcpy(&bv, brow + j * sizeof(float), sizeof(float));
                    row[j] += ad * static_cast<double>(bv);
                }
            }
            for (std::size_t j = 0; j < n; ++j) {
                double v = row[j];
                if (vs != nullptr) { // o viés entra em double, antes do arredondamento para float
                    float bias_v;
                    std::memcpy(&bias_v, vs + j * sizeof(float), sizeof(float));
                    v += static_cast<double>(bias_v);
                }
                // Sigmoide e GELU valem sobre a soma em double, com um só arredondamento para float (D-076); a ReLU, mais abaixo, vem depois dele.
                float out = static_cast<float>(act == Activation::sigmoid || act == Activation::gelu ? activation_apply(act, v) : v);
                // ReLU depois do arredondamento: a comparação é falsa para NaN, que por isso continua NaN (D-034).
                if (act == Activation::relu && out < 0.0f)
                    out = 0.0f;
                std::memcpy(cs + (i * n + j) * sizeof(float), &out, sizeof out);
            }
        }
        return Status::ok();
    }

    Status do_copy(const Buffer &src, std::size_t src_offset, Buffer &dst, std::size_t dst_offset,
                   std::size_t bytes) override {
        std::memcpy(static_cast<CpuBuffer &>(dst).data.data() + dst_offset,
                    static_cast<const CpuBuffer &>(src).data.data() + src_offset, bytes);
        return Status::ok();
    }

    Status do_fill(Buffer &dst, std::size_t offset, std::size_t bytes, uint32_t pattern) override {
        std::byte *p = static_cast<CpuBuffer &>(dst).data.data() + offset;
        for (std::size_t i = 0; i < bytes; i += sizeof pattern)
            std::memcpy(p + i, &pattern, sizeof pattern);
        return Status::ok();
    }
};

/** @brief Backend com um único dispositivo, `cpu:0`. */
class CpuBackend final : public Backend {
public:
    std::string_view name() const noexcept override { return "cpu"; }

    Result<std::vector<std::unique_ptr<Device>>> probe() override {
        skipped_.clear();
        DeviceInfo info;
        info.id = "cpu:0";
        info.backend = "cpu";
        info.name = cpu_display_name(read_cpu_identity());
        info.type = DeviceType::cpu;
        info.driver = "roda reference kernels (C++)";
        info.is_software = true;
        info.supports_fp64 = true;
        info.has_reduce_sum = true;
        info.has_gemm = true;
        info.has_gemm_f16 = true;  // D-026
        info.has_gemm_bf16 = true;
        info.has_dense = true; // D-034
        info.has_dense_f16 = true;  // D-066
        info.has_dense_bf16 = true;
        info.supports_fp16 = false; // a referência só implementa float de 32 bits
        info.supports_int8 = true;
        const uint64_t ram = physical_ram_bytes();
        info.device_local_bytes = ram;
        const uint64_t budget = ram ? static_cast<uint64_t>(static_cast<double>(ram) * kCpuBudgetFraction)
                                    : kCpuFallbackBudgetBytes;
        std::vector<std::unique_ptr<Device>> out;
        out.push_back(std::make_unique<CpuDevice>(std::move(info), budget));
        return out;
    }
};

} // namespace

std::unique_ptr<Backend> make_cpu_backend() { return std::make_unique<CpuBackend>(); }

} // namespace roda
