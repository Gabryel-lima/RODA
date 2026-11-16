/**
 * @file gui_model.cpp
 * @brief Implementação do modelo da interface gráfica; contrato em gui_model.hpp.
 */
#include "gui_model.hpp"

#include "cli.hpp"

#include <chrono>
#include <format>
#include <span>

namespace roda::gui {
namespace {

/**
 * @brief Roda o saxpy num dispositivo e confere com o host (a mesma prova do `roda selftest`).
 * @param dev Dispositivo. @param row Linha a atualizar (estado e detalhe).
 */
void test_device(Device &dev, DeviceRow &row) {
    using namespace roda::cli;
    std::vector<float> x(kTestElements), y(kTestElements), got(kTestElements);
    saxpy_inputs(x, y);
    const auto t0 = std::chrono::steady_clock::now();
    auto bx = dev.create_buffer(kTestElements * sizeof(float));
    auto by = dev.create_buffer(kTestElements * sizeof(float));
    Status st = !bx.is_ok() ? bx.status() : by.status();
    if (st.is_ok())
        st = dev.write(*bx.value(), 0, std::as_bytes(std::span(x)));
    if (st.is_ok())
        st = dev.write(*by.value(), 0, std::as_bytes(std::span(y)));
    if (st.is_ok())
        st = dev.saxpy(kSaxpyA, *bx.value(), *by.value(), kTestElements);
    if (st.is_ok())
        st = dev.read(*by.value(), 0, std::as_writable_bytes(std::span(got)));
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!st.is_ok()) {
        row.test = TestState::failed;
        row.detail = st.message();
        return;
    }
    double max_rel = 0;
    const std::size_t bad = saxpy_mismatches(x, y, got, kSaxpyA, max_rel);
    row.test = bad == 0 ? TestState::passed : TestState::failed;
    row.detail = bad == 0 ? std::format("{:.2f} ms, max relative error {:.2g}", ms, max_rel) : std::format("{} wrong elements", bad);
}

} // namespace

Model::Model() : reg_(Registry::with_default_backends()) { refresh(); }

void Model::refresh() {
    reg_.probe();
    rows_.clear();
    for (const Device *d : reg_.devices()) {
        const DeviceInfo &i = d->info();
        DeviceRow r;
        r.id = i.id;
        r.name = i.name;
        r.backend = i.backend;
        r.memory_mib = static_cast<double>(d->memory_budget()) / (1 << 20);
        r.software = i.is_software || i.type == DeviceType::cpu;
        r.dense = i.has_dense;
        rows_.push_back(std::move(r));
    }
}

Status Model::connect() {
    auto fail = [&](Status s) {
        message = s.message();
        message_is_error = true;
        return s;
    };
    const std::string host = form.host;
    if (host.empty() || host.find_first_of(" \t\r\n") != std::string::npos)
        return fail(Status(Errc::invalid_argument, "the host is empty or has spaces"));
    if (form.port < 1 || form.port > 65535)
        return fail(Status(Errc::invalid_argument, "the port must be from 1 to 65535"));
    auto key = load_key(form.key_path);
    if (!key.is_ok())
        return fail(Status(Errc::invalid_argument, std::format("the key file: {}", key.status().message())));
    RemoteConfig cfg;
    cfg.name = remotes_ == 0 ? "remote" : std::format("remote{}", remotes_);
    cfg.host = host;
    cfg.port = static_cast<uint16_t>(form.port);
    cfg.key = std::move(key.value());
    cfg.timeout_ms = kConnectTimeoutMs;
    const std::size_t before = rows_.size();
    reg_.add(make_remote_backend(std::move(cfg)));
    ++remotes_;
    refresh();
    const std::size_t added = rows_.size() > before ? rows_.size() - before : 0;
    if (added == 0) {
        message = std::format("no new device from {}:{}: the server did not answer, or the key is wrong (see 'roda info' for the reason)", host, form.port);
        message_is_error = true;
    } else {
        message = std::format("connected to {}:{}: {} new device(s)", host, form.port, added);
        message_is_error = false;
    }
    return Status::ok();
}

void Model::run_test(std::size_t row) {
    if (row >= rows_.size())
        return;
    Device *dev = reg_.find(rows_[row].id);
    if (dev == nullptr) {
        rows_[row].test = TestState::failed;
        rows_[row].detail = "the device is no longer in the registry (connect again)";
        return;
    }
    test_device(*dev, rows_[row]);
}

void Model::run_all_tests() {
    for (std::size_t i = 0; i < rows_.size(); ++i)
        run_test(i);
    std::size_t passed = 0;
    for (const DeviceRow &r : rows_)
        passed += r.test == TestState::passed ? 1 : 0;
    message = std::format("{} of {} device(s) passed the test", passed, rows_.size());
    message_is_error = passed != rows_.size();
}

} // namespace roda::gui
