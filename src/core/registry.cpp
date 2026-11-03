/**
 * @file registry.cpp
 * @brief Implementação do registro de capacidades.
 */
#include "roda/registry.hpp"

#include "roda/log.hpp"

namespace roda {

std::string_view backend_state_name(BackendState state) noexcept {
    switch (state) {
    case BackendState::not_probed: return "not_probed";
    case BackendState::available: return "available";
    case BackendState::unavailable: return "unavailable";
    case BackendState::not_built: return "not_built";
    }
    return "unknown";
}

Registry::~Registry() {
    devices_.clear(); // antes dos backends: o dispositivo pode usar estado do backend
}

Registry Registry::with_default_backends() {
    Registry reg;
    reg.add(make_cpu_backend());
    reg.add(make_vulkan_backend(), "vulkan");
    return reg;
}

void Registry::add(std::unique_ptr<Backend> backend, std::string_view name_if_null) {
    BackendReport rep;
    if (backend) {
        rep.name = std::string(backend->name());
    } else {
        rep.name = std::string(name_if_null);
        rep.state = BackendState::not_built;
        rep.detail = "compilado sem este backend";
    }
    backends_.push_back(std::move(backend));
    reports_.push_back(std::move(rep));
}

void Registry::probe() {
    devices_.clear();
    for (std::size_t i = 0; i < backends_.size(); ++i) {
        Backend *b = backends_[i].get();
        BackendReport &rep = reports_[i];
        if (!b)
            continue;
        auto r = b->probe();
        rep.skipped = b->skipped();
        if (!r.is_ok()) {
            rep.state = BackendState::unavailable;
            rep.detail = r.status().to_string();
            rep.device_count = 0;
            log(LogLevel::warn, "backend {} indisponível: {}", rep.name, rep.detail);
            continue;
        }
        rep.state = BackendState::available;
        rep.detail.clear();
        rep.device_count = r.value().size();
        for (auto &d : r.value()) {
            log(LogLevel::info, "dispositivo {}: {}", d->info().id, d->info().name);
            devices_.push_back(std::move(d));
        }
    }
}

std::vector<Device *> Registry::devices() const {
    std::vector<Device *> out;
    out.reserve(devices_.size());
    for (const auto &d : devices_)
        out.push_back(d.get());
    return out;
}

Device *Registry::find(std::string_view id) const {
    for (const auto &d : devices_)
        if (d->info().id == id)
            return d.get();
    return nullptr;
}

} // namespace roda
