/**
 * @file device.cpp
 * @brief Validação comum e orçamento de memória de ::roda::Device.
 * @details A validação mora aqui, e não em cada backend, para que todos recusem o mesmo
 * erro do chamador com o mesmo ::roda::Errc. O backend só vê argumentos já conferidos.
 */
#include "roda/device.hpp"

#include <algorithm>
#include <format>

namespace roda {

std::string_view device_type_name(DeviceType type) noexcept {
    switch (type) {
    case DeviceType::cpu: return "cpu";
    case DeviceType::discrete_gpu: return "discrete_gpu";
    case DeviceType::integrated_gpu: return "integrated_gpu";
    case DeviceType::virtual_gpu: return "virtual_gpu";
    case DeviceType::other: return "other";
    }
    return "other";
}

Buffer::~Buffer() { owner_->release_budget(size_); }

Device::Device(DeviceInfo info, uint64_t budget_bytes) : info_(std::move(info)), budget_(budget_bytes) {}

uint64_t Device::memory_budget() const noexcept {
    std::lock_guard lock(budget_mutex_);
    return budget_;
}

uint64_t Device::memory_in_use() const noexcept {
    std::lock_guard lock(budget_mutex_);
    return in_use_;
}

uint64_t Device::memory_peak() const noexcept {
    std::lock_guard lock(budget_mutex_);
    return peak_;
}

void Device::limit_memory_budget(uint64_t bytes) noexcept {
    std::lock_guard lock(budget_mutex_);
    if (bytes < budget_)
        budget_ = bytes;
}

void Device::release_budget(std::size_t bytes) noexcept {
    std::lock_guard lock(budget_mutex_);
    in_use_ = bytes > in_use_ ? 0 : in_use_ - bytes;
}

Result<std::unique_ptr<Buffer>> Device::create_buffer(std::size_t bytes) {
    if (bytes == 0)
        return Status(Errc::invalid_argument, "buffer de 0 bytes");
    if (info_.max_allocation_bytes && bytes > info_.max_allocation_bytes)
        return Status(Errc::not_supported, std::format("{}: buffer de {} bytes passa do máximo do driver ({})", info_.id,
                                                       bytes, info_.max_allocation_bytes));
    {
        std::lock_guard lock(budget_mutex_);
        if (bytes > budget_ || in_use_ > budget_ - bytes)
            return Status(Errc::out_of_memory,
                          std::format("{}: pedido de {} bytes com {} de {} em uso", info_.id, bytes, in_use_, budget_));
        in_use_ += bytes; // reserva antes de ir ao driver; devolvida abaixo se ele falhar
        peak_ = std::max(peak_, in_use_);
    }
    auto r = do_create_buffer(bytes);
    if (!r.is_ok())
        release_budget(bytes);
    return r;
}

namespace {

/**
 * @brief Confere dono e intervalo de uma cópia.
 * @param self Dispositivo que recebeu a chamada.
 * @param buf Buffer da cópia.
 * @param offset Início, em bytes.
 * @param len Tamanho, em bytes.
 * @return ok, ou ::roda::Errc::invalid_argument.
 */
Status check_range(const Device *self, const Buffer &buf, std::size_t offset, std::size_t len) {
    if (buf.owner() != self)
        return Status(Errc::invalid_argument,
                      std::format("buffer de {} usado em {}", buf.owner()->info().id, self->info().id));
    if (offset > buf.size() || len > buf.size() - offset)
        return Status(Errc::invalid_argument,
                      std::format("intervalo [{}, {}+{}) fora do buffer de {} bytes", offset, offset, len, buf.size()));
    return Status::ok();
}

} // namespace

Status Device::write(Buffer &dst, std::size_t offset, std::span<const std::byte> src) {
    if (Status s = check_range(this, dst, offset, src.size()); !s.is_ok())
        return s;
    if (src.empty())
        return Status::ok();
    return do_write(dst, offset, src);
}

Status Device::read(const Buffer &src, std::size_t offset, std::span<std::byte> dst) {
    if (Status s = check_range(this, src, offset, dst.size()); !s.is_ok())
        return s;
    if (dst.empty())
        return Status::ok();
    return do_read(src, offset, dst);
}

Status Device::saxpy(float a, const Buffer &x, Buffer &y, std::size_t n) {
    if (n > SIZE_MAX / sizeof(float))
        return Status(Errc::invalid_argument, "n grande demais");
    const std::size_t bytes = n * sizeof(float);
    if (Status s = check_range(this, x, 0, bytes); !s.is_ok())
        return s;
    if (Status s = check_range(this, y, 0, bytes); !s.is_ok())
        return s;
    if (n == 0)
        return Status::ok();
    return do_saxpy(a, x, y, n);
}

Status Device::copy(const Buffer &src, std::size_t src_offset, Buffer &dst, std::size_t dst_offset,
                    std::size_t bytes) {
    if (Status s = check_range(this, src, src_offset, bytes); !s.is_ok())
        return s;
    if (Status s = check_range(this, dst, dst_offset, bytes); !s.is_ok())
        return s;
    if (bytes == 0)
        return Status::ok();
    if (&src == &dst && src_offset < dst_offset + bytes && dst_offset < src_offset + bytes)
        return Status(Errc::invalid_argument, "origem e destino se sobrepõem no mesmo buffer");
    return do_copy(src, src_offset, dst, dst_offset, bytes);
}

Status Device::fill(Buffer &dst, std::size_t offset, std::size_t bytes, uint32_t pattern) {
    if (Status s = check_range(this, dst, offset, bytes); !s.is_ok())
        return s;
    if (offset % sizeof(uint32_t) || bytes % sizeof(uint32_t))
        return Status(Errc::invalid_argument,
                      std::format("fill precisa de início e tamanho múltiplos de 4 (deu {} e {})", offset, bytes));
    if (bytes == 0)
        return Status::ok();
    return do_fill(dst, offset, bytes, pattern);
}

std::optional<double> Device::last_device_time_ms() const {
    std::lock_guard lock(budget_mutex_);
    return last_device_ms_;
}

void Device::set_last_device_time(std::optional<double> ms) noexcept {
    std::lock_guard lock(budget_mutex_);
    last_device_ms_ = ms;
}

} // namespace roda
