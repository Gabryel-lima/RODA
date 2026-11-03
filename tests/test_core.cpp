/**
 * @file test_core.cpp
 * @brief Testes do núcleo sem GPU: Status/Result, log, registro (com backends falsos) e a
 * validação comum de ::roda::Device, exercitada pelo `cpu:0`.
 */
#include "check.hpp"
#include "roda/log.hpp"
#include "roda/registry.hpp"
#include "roda/stats.hpp"

#include <cmath>
#include <limits>

#include <cstring>
#include <span>
#include <vector>

namespace {

/** @brief Backend falso que simula uma API ausente. */
class MissingBackend final : public roda::Backend {
public:
    std::string_view name() const noexcept override { return "missing"; }
    roda::Result<std::vector<std::unique_ptr<roda::Device>>> probe() override {
        skipped_ = {"Fake GPU: not_supported: sem fila"};
        return roda::Status(roda::Errc::unavailable, "loader ausente");
    }
};

/** @brief Status e Result: sucesso, erro e o caso proibido (Result com Status ok). */
void test_status() {
    roda::Status ok;
    CHECK(ok.is_ok());
    CHECK(ok.to_string() == "ok");
    roda::Status e(roda::Errc::out_of_memory, "sem VRAM");
    CHECK(!e.is_ok());
    CHECK(e.to_string() == "out_of_memory: sem VRAM");
    // Erro sem mensagem recebe o nome do código; "erro" com código ok é defeito e vira internal.
    CHECK(roda::Status(roda::Errc::timeout, "").message() == "timeout");
    CHECK(roda::Status(roda::Errc::ok, "x").code() == roda::Errc::internal);

    roda::Result<int> r = 7;
    CHECK(r.is_ok() && r.value() == 7);
    roda::Result<int> bad = roda::Status(roda::Errc::invalid_argument, "n<0");
    CHECK(!bad.is_ok());
    CHECK_ERRC(bad, roda::Errc::invalid_argument);
    roda::Result<int> weird = roda::Status::ok();
    CHECK_ERRC(weird, roda::Errc::internal);
    CHECK(roda::errc_name(roda::Errc::device_lost) == "device_lost");
}

/** @brief Nível filtra, o destino recebe a linha formatada, texto inválido não muda o nível. */
void test_log() {
    std::vector<std::string> lines;
    roda::log_set_sink([&](roda::LogLevel, std::string_view t) { lines.emplace_back(t); });
    roda::log_set_level(roda::LogLevel::warn);
    roda::log(roda::LogLevel::info, "não aparece {}", 1);
    roda::log(roda::LogLevel::warn, "aparece {}", 2);
    CHECK(lines.size() == 1 && lines[0] == "aparece 2");
    roda::LogLevel l = roda::LogLevel::error;
    CHECK(roda::log_parse_level("debug", l) && l == roda::LogLevel::debug);
    CHECK(!roda::log_parse_level("verbose", l) && l == roda::LogLevel::debug);
    roda::log_set_sink({});
}

/** @brief Backend ausente aparece como unavailable com o motivo; NULL vira not_built; a CPU sempre abre. */
void test_registry() {
    roda::Registry reg;
    reg.add(roda::make_cpu_backend());
    reg.add(std::make_unique<MissingBackend>());
    reg.add(nullptr, "cuda");
    roda::log_set_sink([](roda::LogLevel, std::string_view) {}); // o warn esperado não suja a saída
    reg.probe();
    roda::log_set_sink({});
    const auto &reps = reg.reports();
    CHECK(reps.size() == 3);
    CHECK(reps[0].state == roda::BackendState::available && reps[0].device_count == 1);
    CHECK(reps[1].state == roda::BackendState::unavailable);
    CHECK(reps[1].detail.find("loader ausente") != std::string::npos);
    CHECK(reps[1].skipped.size() == 1);
    CHECK(reps[2].name == "cuda" && reps[2].state == roda::BackendState::not_built);
    CHECK(reg.devices().size() == 1);
    CHECK(reg.find("cpu:0") != nullptr);
    CHECK(reg.find("vulkan:9") == nullptr);
}

/** @brief Validação comum: tamanhos, intervalos, dono do buffer e orçamento. */
void test_device_validation() {
    roda::Registry a, b;
    a.add(roda::make_cpu_backend());
    b.add(roda::make_cpu_backend());
    a.probe();
    b.probe();
    roda::Device &d = *a.find("cpu:0");
    roda::Device &other = *b.find("cpu:0");

    CHECK_ERRC(d.create_buffer(0), roda::Errc::invalid_argument);
    auto buf = d.create_buffer(16);
    CHECK_OK(buf);
    std::byte data[32]{};
    CHECK_ERRC(d.write(*buf.value(), 0, std::span(data, 17)), roda::Errc::invalid_argument);
    CHECK_ERRC(d.write(*buf.value(), 17, std::span(data, 0)), roda::Errc::invalid_argument);
    CHECK_OK(d.write(*buf.value(), 16, std::span(data, 0))); // vazio no fim é válido
    CHECK_ERRC(d.read(*buf.value(), 8, std::span(data, 9)), roda::Errc::invalid_argument);
    CHECK_ERRC(other.write(*buf.value(), 0, std::span(data, 4)), roda::Errc::invalid_argument);
    CHECK_ERRC(d.saxpy(1.0f, *buf.value(), *buf.value(), 5), roda::Errc::invalid_argument); // 5 floats > 16 bytes
    CHECK_OK(d.saxpy(1.0f, *buf.value(), *buf.value(), 0));

    // Orçamento: reserva, recusa sem ir ao "driver" e devolve ao destruir.
    d.limit_memory_budget(100);
    CHECK(d.memory_budget() == 100);
    d.limit_memory_budget(1000); // só diminui
    CHECK(d.memory_budget() == 100);
    CHECK(d.memory_in_use() == 16);
    auto big = d.create_buffer(85);
    CHECK_ERRC(big, roda::Errc::out_of_memory);
    CHECK(d.memory_in_use() == 16);
    auto fits = d.create_buffer(84);
    CHECK_OK(fits);
    CHECK(d.memory_in_use() == 100);
    fits = roda::Status(roda::Errc::internal, "liberado"); // destrói o buffer
    CHECK(d.memory_in_use() == 16);
}

/** @brief SAXPY da referência com valores conferidos à mão. */
void test_cpu_saxpy() {
    roda::Registry reg;
    reg.add(roda::make_cpu_backend());
    reg.probe();
    roda::Device &d = *reg.find("cpu:0");
    const float x[4] = {1.0f, -2.0f, 0.5f, 0.0f};
    const float y[4] = {10.0f, 10.0f, 10.0f, -3.0f};
    auto bx = d.create_buffer(sizeof x);
    auto by = d.create_buffer(sizeof y);
    CHECK_OK(d.write(*bx.value(), 0, std::as_bytes(std::span(x))));
    CHECK_OK(d.write(*by.value(), 0, std::as_bytes(std::span(y))));
    CHECK_OK(d.saxpy(2.0f, *bx.value(), *by.value(), 3)); // o 4º elemento não pode mudar
    float out[4];
    CHECK_OK(d.read(*by.value(), 0, std::as_writable_bytes(std::span(out))));
    CHECK(out[0] == 12.0f && out[1] == 6.0f && out[2] == 11.0f && out[3] == -3.0f);
}

/** @brief Resumo estatístico com valores conferidos à mão. */
void test_stats() {
    const double v[] = {4.0, 1.0, 3.0, 2.0};
    roda::Summary s = roda::summarize(v);
    CHECK(s.n == 4 && s.min == 1.0 && s.max == 4.0);
    CHECK(s.mean == 2.5 && s.median == 2.5);
    CHECK(std::fabs(s.stddev - std::sqrt(5.0 / 3.0)) < 1e-12); // amostral: soma dos quadrados 5, n - 1 = 3
    CHECK(std::fabs(s.cv - std::sqrt(5.0 / 3.0) / 2.5) < 1e-12);
    const double odd[] = {9.0, 1.0, 5.0};
    CHECK(roda::summarize(odd).median == 5.0);
    const double one[] = {7.0};
    CHECK(roda::summarize(one).stddev == 0.0);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double with_nan[] = {nan, 2.0, nan};
    roda::Summary sn = roda::summarize(with_nan);
    CHECK(sn.n == 1 && sn.mean == 2.0);
    CHECK(roda::summarize(std::span<const double>()).n == 0);
    const double only_nan[] = {nan};
    CHECK(roda::summarize(only_nan).n == 0);
}

} // namespace

int main() {
    test_stats();
    test_status();
    test_log();
    test_registry();
    test_device_validation();
    test_cpu_saxpy();
    return roda_test::finish("core");
}
