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
#include <thread>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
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
#if defined(_SC_PHYS_PAGES) && defined(_SC_PAGESIZE)
    long pages = sysconf(_SC_PHYS_PAGES);
    long page = sysconf(_SC_PAGESIZE);
    if (pages > 0 && page > 0)
        return static_cast<uint64_t>(pages) * static_cast<uint64_t>(page);
#endif
    return 0;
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
            return Status(Errc::out_of_memory, "RAM do host recusou " + std::to_string(bytes) + " bytes");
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
            return Status(Errc::out_of_memory, "RAM do host recusou a linha de acumulação do gemm");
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
            return Status(Errc::out_of_memory, "RAM do host recusou a linha de acumulação do gemm");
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
        info.name = "CPU reference (" + std::to_string(std::thread::hardware_concurrency()) + " threads)";
        info.type = DeviceType::cpu;
        info.driver = "roda reference";
        info.is_software = true;
        info.supports_fp64 = true;
        info.has_reduce_sum = true;
        info.has_gemm = true;
        info.has_gemm_f16 = true;  // D-026
        info.has_gemm_bf16 = true;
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
