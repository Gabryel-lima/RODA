/**
 * @file status.cpp
 * @brief Implementação de ::roda::Status e dos nomes de ::roda::Errc.
 */
#include "roda/status.hpp"

namespace roda {

std::string_view errc_name(Errc code) noexcept {
    switch (code) {
    case Errc::ok: return "ok";
    case Errc::invalid_argument: return "invalid_argument";
    case Errc::unavailable: return "unavailable";
    case Errc::not_supported: return "not_supported";
    case Errc::out_of_memory: return "out_of_memory";
    case Errc::timeout: return "timeout";
    case Errc::device_lost: return "device_lost";
    case Errc::backend_error: return "backend_error";
    case Errc::cancelled: return "cancelled";
    case Errc::internal: return "internal";
    }
    return "unknown";
}

Status::Status(Errc code, std::string message) : code_(code), message_(std::move(message)) {
    if (code_ == Errc::ok) {
        code_ = Errc::internal;
        message_ = "error Status created with the ok code: " + message_;
    }
    if (message_.empty())
        message_ = std::string(errc_name(code_));
}

std::string Status::to_string() const {
    if (is_ok())
        return "ok";
    return std::string(errc_name(code_)) + ": " + message_;
}

} // namespace roda
