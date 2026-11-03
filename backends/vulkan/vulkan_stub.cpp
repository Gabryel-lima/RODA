/**
 * @file vulkan_stub.cpp
 * @brief Substituto do backend Vulkan quando o RODA é compilado sem ele (`RODA_WITH_VULKAN=OFF`
 * ou sem os cabeçalhos do Vulkan). O registro mostra o backend como `not_built`.
 */
#include "roda/backend.hpp"

namespace roda {

std::unique_ptr<Backend> make_vulkan_backend() { return nullptr; }

} // namespace roda
