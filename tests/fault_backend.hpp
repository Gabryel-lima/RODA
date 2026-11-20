/**
 * @file fault_backend.hpp
 * @brief Backend falso, só para testes: dispositivos na RAM com atraso e falhas programáveis.
 * @details Simula o que não dá para provocar numa GPU de verdade sob demanda: um dispositivo
 * lento, um que perde a placa (`device_lost`) depois de N operações, um com pouca memória. O
 * comportamento de cada dispositivo é dado por ::roda_test::FaultSpec na criação.
 */
#pragma once

#include "roda/backend.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <format>
#include <memory>
#include <thread>
#include <vector>

namespace roda_test {

/** @brief Como um dispositivo falso se comporta. */
struct FaultSpec {
    std::string name = "fake";                 /**< Nome; o id fica "fault:<índice>". */
    uint64_t budget = 1u << 20;                /**< Orçamento de memória, em bytes. */
    int delay_ms = 0;                          /**< Espera em cada saxpy, em ms (simula dispositivo lento). */
    int fail_after = -1;                       /**< Depois de tantas operações bem-sucedidas, passa a falhar; -1 = nunca. */
    roda::Errc fail_with = roda::Errc::device_lost; /**< O erro das falhas. */
    bool fail_forever = true;                  /**< true: toda operação depois do ponto falha; false: só uma. */
    bool is_software = false;                  /**< Se declara driver por software. */
    std::size_t alloc_granularity = 1;         /**< Cada buffer ocupa o pedido arredondado para cima a um múltiplo disto, em bytes (simula o alinhamento de um driver); 1 = exato; 0 não é válido. */
    std::shared_ptr<std::atomic<bool>> hold_saxpy; /**< Portão do saxpy: enquanto existir e valer true, todo saxpy deste dispositivo fica parado antes de calcular (o teste solta gravando false); NULL = nunca segura. */
    bool recoverable = false;                  /**< Se declara ::roda::Device::recoverable: uma queda o **suspende** no runtime em vez de o tirar de vez (D-022). */
    std::shared_ptr<std::atomic<int>> recover_gate; /**< O teste controla a recuperação: `try_recover` espera enquanto vale 0 (sem ordenar nada por tempo); 1 = volta (e as falhas programadas acabam); 2 = não volta (device_lost); 3 = diz que voltou, mas as falhas programadas continuam. */
    std::shared_ptr<std::atomic<int>> fail_once_at; /**< O teste escolhe **quando** falhar sem contar operações: a operação cujo número (o valor de `ops` antes dela) é igual a este valor falha **uma vez** (com `fail_with`) e as seguintes voltam a funcionar; o teste a arma gravando o `ops` atual do dispositivo (a próxima operação falha). Nulo, ou um valor que nunca se alcança (-1), = nunca. Independe de `fail_after`. */
    bool has_dense = false;                    /**< Se implementa a camada densa (laços ingênuos na RAM), para o corte por camadas (D-046): conta como uma operação. */
    bool has_gemm = false;                     /**< Se anuncia que implementa o gemm (a operação em si continua sem implementação: só a capacidade, para testar o filtro do runtime). */
    int gemm_delay_ms = 0;                     /**< Espera em cada gemm, em ms (simula dispositivo lento no matmul); só vale com `has_gemm`; 0 = sem espera. */
};

/** @brief Buffer na RAM. */
class FaultBuffer final : public roda::Buffer {
public:
    /** @brief Cria. @param d Dono. @param n Bytes. */
    FaultBuffer(roda::Device *d, std::size_t n) : roda::Buffer(d, n), data(n) {}
    /** @brief Diz ao orçamento quanto o "driver" alocou. @param bytes Tamanho real, em bytes. */
    void occupy(std::size_t bytes) noexcept { set_allocated_bytes(bytes); }
    std::vector<std::byte> data; /**< Conteúdo. */
};

/** @brief Dispositivo falso. */
class FaultDevice final : public roda::Device {
public:
    /** @brief Cria. @param info Descrição. @param spec Comportamento. */
    FaultDevice(roda::DeviceInfo info, FaultSpec spec) : Device(std::move(info), spec.budget), spec_(spec) {}

    std::atomic<int> ops{0}; /**< Operações tentadas até agora. */
    std::atomic<std::size_t> gemm_dim{0}; /**< O `m` do último gemm pedido (só quando anuncia `has_gemm`; o resultado não é calculado: o gemm só conta). */

    bool recoverable() const noexcept override { return spec_.recoverable; }

    /** @brief Espera o portão do teste (::roda_test::FaultSpec::recover_gate) e então volta (1) ou continua perdido (2). @return ok ou device_lost. */
    roda::Status try_recover() override {
        if (!spec_.recover_gate)
            return roda::Status(roda::Errc::not_supported, "no recover gate");
        while (spec_.recover_gate->load() == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (spec_.recover_gate->load() == 3) // diz que voltou, mas as falhas programadas continuam (para testar a segunda queda)
            return roda::Status::ok();
        if (spec_.recover_gate->load() == 1) {
            spec_.fail_after = -1; // voltou: as falhas programadas acabam
            return roda::Status::ok();
        }
        return roda::Status(roda::Errc::device_lost, std::format("{}: still gone", info().id));
    }

protected:
    /** @brief Decide se esta operação falha. @return ok ou o erro programado. */
    roda::Status tick() {
        const int n = ops.fetch_add(1);
        if (spec_.fail_after >= 0 && (spec_.fail_forever ? n >= spec_.fail_after : n == spec_.fail_after))
            return roda::Status(spec_.fail_with, std::format("{}: falha programada na operação {}", info().id, n));
        if (spec_.fail_once_at && n == spec_.fail_once_at->load())
            return roda::Status(spec_.fail_with, std::format("{}: falha armada pelo teste na operação {}", info().id, n));
        return roda::Status::ok();
    }
    roda::Result<std::unique_ptr<roda::Buffer>> do_create_buffer(std::size_t bytes) override {
        if (roda::Status s = tick(); !s.is_ok())
            return s;
        auto buf = std::make_unique<FaultBuffer>(this, bytes);
        buf->occupy((bytes + spec_.alloc_granularity - 1) / spec_.alloc_granularity * spec_.alloc_granularity);
        return std::unique_ptr<roda::Buffer>(std::move(buf));
    }
    roda::Status do_write(roda::Buffer &dst, std::size_t off, std::span<const std::byte> src) override {
        if (roda::Status s = tick(); !s.is_ok())
            return s;
        std::memcpy(static_cast<FaultBuffer &>(dst).data.data() + off, src.data(), src.size());
        return roda::Status::ok();
    }
    roda::Status do_read(const roda::Buffer &src, std::size_t off, std::span<std::byte> dst) override {
        if (roda::Status s = tick(); !s.is_ok())
            return s;
        std::memcpy(dst.data(), static_cast<const FaultBuffer &>(src).data.data() + off, dst.size());
        return roda::Status::ok();
    }
    roda::Status do_saxpy(float a, const roda::Buffer &x, roda::Buffer &y, std::size_t n) override {
        if (roda::Status s = tick(); !s.is_ok())
            return s;
        if (spec_.delay_ms > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(spec_.delay_ms));
        while (spec_.hold_saxpy && spec_.hold_saxpy->load()) // espera uma condição que o teste controla; não ordena nada por tempo
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const auto &xs = static_cast<const FaultBuffer &>(x).data;
        auto &ys = static_cast<FaultBuffer &>(y).data;
        for (std::size_t i = 0; i < n; ++i) {
            float xv, yv;
            std::memcpy(&xv, xs.data() + i * 4, 4);
            std::memcpy(&yv, ys.data() + i * 4, 4);
            yv = a * xv + yv;
            std::memcpy(ys.data() + i * 4, &yv, 4);
        }
        return roda::Status::ok();
    }
    roda::Status do_gemm(std::size_t m, std::size_t, std::size_t, const roda::Buffer &, const roda::Buffer &, roda::Buffer &) override {
        if (roda::Status s = tick(); !s.is_ok())
            return s;
        gemm_dim = m;
        if (spec_.gemm_delay_ms > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(spec_.gemm_delay_ms));
        return roda::Status::ok();
    }
    roda::Status do_dense(std::size_t m, std::size_t n, std::size_t k, const roda::Buffer &a, const roda::Buffer &b, const roda::Buffer *bias, roda::Activation act,
                          roda::Buffer &c) override {
        if (roda::Status s = tick(); !s.is_ok())
            return s;
        const auto &av = static_cast<const FaultBuffer &>(a).data, &bv = static_cast<const FaultBuffer &>(b).data;
        auto &cv = static_cast<FaultBuffer &>(c).data;
        auto at = [](const std::vector<std::byte> &v, std::size_t i) {
            float f;
            std::memcpy(&f, v.data() + i * 4, 4);
            return f;
        };
        for (std::size_t r = 0; r < m; ++r)
            for (std::size_t j = 0; j < n; ++j) {
                double acc = bias != nullptr ? at(static_cast<const FaultBuffer &>(*bias).data, j) : 0.0;
                for (std::size_t q = 0; q < k; ++q)
                    acc += static_cast<double>(at(av, r * k + q)) * static_cast<double>(at(bv, q * n + j));
                if (act == roda::Activation::relu && acc < 0.0)
                    acc = 0.0;
                const float out = static_cast<float>(acc);
                std::memcpy(cv.data() + (r * n + j) * 4, &out, 4);
            }
        return roda::Status::ok();
    }
    roda::Status do_copy(const roda::Buffer &src, std::size_t so, roda::Buffer &dst, std::size_t d_off,
                         std::size_t bytes) override {
        if (roda::Status s = tick(); !s.is_ok())
            return s;
        std::memcpy(static_cast<FaultBuffer &>(dst).data.data() + d_off,
                    static_cast<const FaultBuffer &>(src).data.data() + so, bytes);
        return roda::Status::ok();
    }
    roda::Status do_fill(roda::Buffer &dst, std::size_t off, std::size_t bytes, uint32_t pattern) override {
        if (roda::Status s = tick(); !s.is_ok())
            return s;
        for (std::size_t i = 0; i < bytes; i += 4)
            std::memcpy(static_cast<FaultBuffer &>(dst).data.data() + off + i, &pattern, 4);
        return roda::Status::ok();
    }

private:
    FaultSpec spec_; /**< Comportamento. */
};

/** @brief Backend com os dispositivos dados. */
class FaultBackend final : public roda::Backend {
public:
    /** @brief Cria. @param specs Um dispositivo por item. */
    explicit FaultBackend(std::vector<FaultSpec> specs) : specs_(std::move(specs)) {}
    std::string_view name() const noexcept override { return "fault"; }
    roda::Result<std::vector<std::unique_ptr<roda::Device>>> probe() override {
        std::vector<std::unique_ptr<roda::Device>> out;
        for (std::size_t i = 0; i < specs_.size(); ++i) {
            roda::DeviceInfo info;
            info.id = std::format("fault:{}", i);
            info.backend = "fault";
            info.name = specs_[i].name;
            info.type = roda::DeviceType::discrete_gpu;
            info.is_software = specs_[i].is_software;
            info.has_gemm = specs_[i].has_gemm;
            info.has_dense = specs_[i].has_dense;
            out.push_back(std::make_unique<FaultDevice>(std::move(info), specs_[i]));
        }
        return out;
    }

private:
    std::vector<FaultSpec> specs_; /**< Os dispositivos a criar. */
};

} // namespace roda_test
