/**
 * @file device.cpp
 * @brief Validação comum e orçamento de memória de ::roda::Device.
 * @details A validação mora aqui, e não em cada backend, para que todos recusem o mesmo
 * erro do chamador com o mesmo ::roda::Errc. O backend só vê argumentos já conferidos.
 */
#include "roda/device.hpp"

#include <algorithm>
#include <cmath>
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

std::string_view activation_name(Activation act) noexcept {
    switch (act) {
    case Activation::none: return "none";
    case Activation::relu: return "relu";
    case Activation::sigmoid: return "sigmoid";
    case Activation::gelu: return "gelu";
    }
    return "unknown";
}

namespace {

/** @brief Raiz de 2/pi, a constante da aproximação do GELU (D-076); sem unidade. */
constexpr double kGeluScale = 0.7978845608028654;
/** @brief Coeficiente do termo cúbico do GELU (D-076); sem unidade. */
constexpr double kGeluCubic = 0.044715;
/** @brief Acima deste expoente (em módulo) o `exp` satura: 88 cabe em float32 (`exp(88)` = 1,6e38), então os shaders usam o mesmo corte (D-076). */
constexpr double kActExpCut = 88.0;

} // namespace

double activation_apply(Activation act, double v) noexcept {
    switch (act) {
    case Activation::none: return v;
    case Activation::relu: return v < 0.0 ? 0.0 : v;
    case Activation::sigmoid: {
        const double t = -v;
        if (t > kActExpCut)
            return 0.0;
        if (t < -kActExpCut)
            return 1.0;
        return 1.0 / (1.0 + std::exp(t));
    }
    case Activation::gelu: {
        const double t = -2.0 * kGeluScale * (v + kGeluCubic * v * v * v);
        if (t > kActExpCut)
            return 0.0;
        if (t < -kActExpCut)
            return v;
        return v / (1.0 + std::exp(t));
    }
    }
    return v;
}

Buffer::~Buffer() { owner_->release_budget(allocated_); }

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
        return Status(Errc::invalid_argument, "0-byte buffer");
    if (info_.max_allocation_bytes && bytes > info_.max_allocation_bytes)
        return Status(Errc::not_supported, std::format("{}: {}-byte buffer exceeds the driver maximum ({})", info_.id,
                                                       bytes, info_.max_allocation_bytes));
    {
        std::lock_guard lock(budget_mutex_);
        if (bytes > budget_ || in_use_ > budget_ - bytes)
            return Status(Errc::out_of_memory,
                          std::format("{}: request of {} bytes with {} of {} in use", info_.id, bytes, in_use_, budget_));
        in_use_ += bytes; // reserva antes de ir ao driver; devolvida abaixo se ele falhar
    }
    auto r = do_create_buffer(bytes);
    if (!r.is_ok()) {
        release_budget(bytes);
        return r;
    }
    // O driver pode ter alocado mais que o pedido (alinhamento): a diferença também sai do orçamento (D-031).
    Buffer &buf = *r.value();
    const std::size_t extra = buf.allocated_ - bytes;
    std::unique_lock lock(budget_mutex_);
    if (extra > budget_ || in_use_ > budget_ - extra) {
        const Status refused(Errc::out_of_memory,
                             std::format("{}: request of {} bytes takes {} on the device, with {} of {} in use", info_.id,
                                         bytes, buf.allocated_, in_use_ - bytes, budget_));
        lock.unlock();
        buf.allocated_ = bytes; // só o pedido tinha sido reservado; o destrutor devolve isso
        return refused;         // destrói o buffer
    }
    in_use_ += extra;
    peak_ = std::max(peak_, in_use_); // o pico só conta buffer que existiu: uma tentativa recusada não o sobe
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
                      std::format("buffer of {} used on {}", buf.owner()->info().id, self->info().id));
    if (offset > buf.size() || len > buf.size() - offset)
        return Status(Errc::invalid_argument,
                      std::format("range [{}, {}+{}) outside the {}-byte buffer", offset, offset, len, buf.size()));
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
        return Status(Errc::invalid_argument, "n too large");
    const std::size_t bytes = n * sizeof(float);
    if (Status s = check_range(this, x, 0, bytes); !s.is_ok())
        return s;
    if (Status s = check_range(this, y, 0, bytes); !s.is_ok())
        return s;
    if (n == 0)
        return Status::ok();
    return do_saxpy(a, x, y, n);
}

namespace {

/**
 * @brief Produto de dois tamanhos sem estourar.
 * @param a Fator. @param b Fator. @param out Recebe a*b.
 * @return false se o produto não cabe em `std::size_t`.
 */
bool mul_fits(std::size_t a, std::size_t b, std::size_t &out) {
    return !__builtin_mul_overflow(a, b, &out);
}

} // namespace

Status Device::reduce_sum(const Buffer &x, std::size_t n, Buffer &out) {
    std::size_t bytes = 0;
    if (!mul_fits(n, sizeof(float), bytes))
        return Status(Errc::invalid_argument, "n too large");
    if (Status s = check_range(this, x, 0, bytes); !s.is_ok())
        return s;
    if (Status s = check_range(this, out, 0, sizeof(float)); !s.is_ok())
        return s;
    if (n == 0)
        return fill(out, 0, sizeof(float), 0); // soma vazia: 0.0f
    return do_reduce_sum(x, n, out);
}

Status Device::gemm(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, Buffer &c) {
    return gemm(DType::f32, m, n, k, a, b, c);
}

Status Device::gemm(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, Buffer &c) {
    if (!dtype_known(static_cast<uint8_t>(dtype)))
        return Status(Errc::invalid_argument, std::format("gemm: unknown data type {}", static_cast<unsigned>(dtype)));
    const std::size_t elem = dtype_size(dtype);
    std::size_t mk = 0, kn = 0, mn = 0, mkn = 0;
    if (!mul_fits(m, k, mk) || !mul_fits(k, n, kn) || !mul_fits(m, n, mn) || !mul_fits(mk, n, mkn))
        return Status(Errc::invalid_argument, "dimensions too large");
    std::size_t a_bytes = 0, b_bytes = 0, c_bytes = 0;
    if (!mul_fits(mk, elem, a_bytes) || !mul_fits(kn, elem, b_bytes) || !mul_fits(mn, elem, c_bytes))
        return Status(Errc::invalid_argument, "dimensions too large");
    if (Status s = check_range(this, a, 0, a_bytes); !s.is_ok())
        return s;
    if (Status s = check_range(this, b, 0, b_bytes); !s.is_ok())
        return s;
    if (Status s = check_range(this, c, 0, c_bytes); !s.is_ok())
        return s;
    if (&c == &a || &c == &b)
        return Status(Errc::invalid_argument, "gemm: c must not be the same buffer as a or b");
    if (m == 0 || n == 0)
        return Status::ok();
    if (k == 0)
        return fill(c, 0, c_bytes, 0); // soma vazia: C = 0
    if (static_cast<uint64_t>(mkn) > kMaxGemmMacs)
        return Status(Errc::not_supported, std::format("gemm {}x{}x{} has {} multiplications, above the limit {}", m, n, k,
                                                       mkn, kMaxGemmMacs));
    if (dtype == DType::f32)
        return do_gemm(m, n, k, a, b, c);
    // A capacidade é conferida aqui, uma vez, para todo backend (o remoto herda a do servidor pela lista de dispositivos).
    if (!(dtype == DType::f16 ? info_.has_gemm_f16 : info_.has_gemm_bf16))
        return Status(Errc::not_supported, std::format("{}: gemm in {} is not advertised by this device", info_.id,
                                                       dtype_name(dtype)));
    return do_gemm_dtype(dtype, m, n, k, a, b, c);
}

Status Device::dense(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, const Buffer *bias,
                     Activation act, Buffer &c) {
    return dense(DType::f32, m, n, k, a, b, bias, act, c);
}

Status Device::dense(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, const Buffer *bias,
                     Activation act, Buffer &c) {
    if (!dtype_known(static_cast<uint8_t>(dtype)))
        return Status(Errc::invalid_argument, std::format("dense: unknown data type {}", static_cast<unsigned>(dtype)));
    if (!activation_known(static_cast<uint8_t>(act)))
        return Status(Errc::invalid_argument, std::format("dense: unknown activation {}", static_cast<unsigned>(act)));
    const std::size_t elem = dtype_size(dtype);
    std::size_t mk = 0, kn = 0, mn = 0, mkn = 0;
    if (!mul_fits(m, k, mk) || !mul_fits(k, n, kn) || !mul_fits(m, n, mn) || !mul_fits(mk, n, mkn))
        return Status(Errc::invalid_argument, "dimensions too large");
    std::size_t a_bytes = 0, b_bytes = 0, c_bytes = 0, bias_bytes = 0;
    if (!mul_fits(mk, elem, a_bytes) || !mul_fits(kn, elem, b_bytes) || !mul_fits(mn, elem, c_bytes) ||
        !mul_fits(n, elem, bias_bytes))
        return Status(Errc::invalid_argument, "dimensions too large");
    if (Status s = check_range(this, a, 0, a_bytes); !s.is_ok())
        return s;
    if (Status s = check_range(this, b, 0, b_bytes); !s.is_ok())
        return s;
    if (bias != nullptr)
        if (Status s = check_range(this, *bias, 0, bias_bytes); !s.is_ok())
            return s;
    if (Status s = check_range(this, c, 0, c_bytes); !s.is_ok())
        return s;
    if (&c == &a || &c == &b || &c == bias)
        return Status(Errc::invalid_argument, "dense: c must not be the same buffer as a, b or bias");
    if (k == 0)
        return Status(Errc::invalid_argument, "dense: k must not be zero (a layer needs inputs)");
    if (m == 0 || n == 0)
        return Status::ok();
    if (static_cast<uint64_t>(mkn) > kMaxGemmMacs)
        return Status(Errc::not_supported, std::format("dense {}x{}x{} has {} multiplications, above the limit {}", m, n, k,
                                                       mkn, kMaxGemmMacs));
    // A capacidade é conferida aqui, uma vez, para todo backend (o remoto herda a do servidor pela lista de dispositivos).
    if (dtype == DType::f32) {
        if (!info_.has_dense)
            return Status(Errc::not_supported, std::format("{}: dense is not advertised by this device", info_.id));
        return do_dense(m, n, k, a, b, bias, act, c);
    }
    if (!(dtype == DType::f16 ? info_.has_dense_f16 : info_.has_dense_bf16))
        return Status(Errc::not_supported, std::format("{}: dense in {} is not advertised by this device", info_.id,
                                                       dtype_name(dtype)));
    return do_dense_dtype(dtype, m, n, k, a, b, bias, act, c);
}

Status Device::do_dense(std::size_t, std::size_t, std::size_t, const Buffer &, const Buffer &, const Buffer *, Activation,
                        Buffer &) {
    return Status(Errc::not_supported, std::format("{}: dense not implemented in this backend", info_.id));
}

Status Device::do_dense_dtype(DType dtype, std::size_t, std::size_t, std::size_t, const Buffer &, const Buffer &, const Buffer *,
                              Activation, Buffer &) {
    return Status(Errc::not_supported, std::format("{}: dense in {} not implemented in this backend", info_.id, dtype_name(dtype)));
}

Status Device::do_reduce_sum(const Buffer &, std::size_t, Buffer &) {
    return Status(Errc::not_supported, std::format("{}: reduce_sum not implemented in this backend", info_.id));
}

Status Device::do_gemm(std::size_t, std::size_t, std::size_t, const Buffer &, const Buffer &, Buffer &) {
    return Status(Errc::not_supported, std::format("{}: gemm not implemented in this backend", info_.id));
}

Status Device::do_gemm_dtype(DType dtype, std::size_t, std::size_t, std::size_t, const Buffer &, const Buffer &, Buffer &) {
    return Status(Errc::not_supported, std::format("{}: gemm in {} not implemented in this backend", info_.id, dtype_name(dtype)));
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
        return Status(Errc::invalid_argument, "source and destination overlap in the same buffer");
    return do_copy(src, src_offset, dst, dst_offset, bytes);
}

Status Device::fill(Buffer &dst, std::size_t offset, std::size_t bytes, uint32_t pattern) {
    if (Status s = check_range(this, dst, offset, bytes); !s.is_ok())
        return s;
    if (offset % sizeof(uint32_t) || bytes % sizeof(uint32_t))
        return Status(Errc::invalid_argument,
                      std::format("fill needs an offset and size that are multiples of 4 (got {} and {})", offset, bytes));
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
