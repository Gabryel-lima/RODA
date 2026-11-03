/**
 * @file backend.hpp
 * @brief Contrato de backend: quem descobre e abre dispositivos de uma API (CPU, Vulkan...).
 * @details Um backend isola as dependências da API dele (loader do Vulkan, CUDA, ROCm):
 * nada fora de `backends/<nome>/` inclui cabeçalho dessas APIs. Se a API não existe na
 * máquina, ::roda::Backend::probe devolve ::roda::Errc::unavailable com o motivo, em vez
 * de fingir que não há dispositivos.
 */
#pragma once

#include "roda/device.hpp"
#include "roda/status.hpp"

#include <memory>
#include <string_view>
#include <vector>

namespace roda {

/** @brief Descobre e abre os dispositivos de uma API. */
class Backend {
public:
    virtual ~Backend() = default;

    /** @brief Nome curto e estável ("cpu", "vulkan"); é o prefixo do ::roda::DeviceInfo::id. @return Texto estático. */
    virtual std::string_view name() const noexcept = 0;

    /**
     * @brief Procura os dispositivos e abre cada um que puder ser usado.
     * @return Os dispositivos (lista vazia é válida: a API existe e não há aparelho
     *         compatível), ou ::roda::Errc::unavailable se a API não existe nesta máquina.
     * @details Um dispositivo que existe mas não pôde ser aberto não entra na lista; o
     *          motivo vai para o log (nível warn) e para ::roda::Backend::skipped.
     */
    virtual Result<std::vector<std::unique_ptr<Device>>> probe() = 0;

    /** @brief Dispositivos vistos e recusados no último probe, com o motivo. @return Um texto por dispositivo. */
    const std::vector<std::string> &skipped() const noexcept { return skipped_; }

protected:
    /** @brief Recusados no último probe ("nome: motivo"); a subclasse limpa e preenche. */
    std::vector<std::string> skipped_;
};

/** @brief Backend de referência na CPU: sempre disponível, serve de oráculo nos testes. @return Um backend novo. */
std::unique_ptr<Backend> make_cpu_backend();

/**
 * @brief Backend Vulkan (carrega o loader em tempo de execução).
 * @return Um backend novo, ou NULL se o RODA foi compilado sem os cabeçalhos do Vulkan
 *         (`RODA_WITH_VULKAN=OFF`).
 */
std::unique_ptr<Backend> make_vulkan_backend();

} // namespace roda
