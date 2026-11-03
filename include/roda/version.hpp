/**
 * @file version.hpp
 * @brief Versão do RODA (SemVer). Sobe junto com a entrada do CHANGELOG decidida pelo dono.
 */
#pragma once

#include <string_view>

namespace roda {

/** @brief Versão atual; `0.x` = API ainda instável. */
inline constexpr std::string_view kVersion = "0.1.0-dev";

} // namespace roda
