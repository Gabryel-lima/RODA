/**
 * @file registry.hpp
 * @brief Registro de capacidades: junta os backends, descobre os dispositivos e diz o
 * estado de cada backend.
 * @details É a porta de entrada do RODA: `auto reg = roda::Registry::with_default_backends();
 * reg.probe();` e depois ::roda::Registry::devices ou ::roda::Registry::find("vulkan:0").
 * A seleção é sempre explícita: o registro não escolhe dispositivo sozinho.
 */
#pragma once

#include "roda/backend.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace roda {

/** @brief Estado de um backend depois do probe. */
enum class BackendState {
    not_probed,  /**< ::roda::Registry::probe ainda não rodou. */
    available,   /**< A API existe; `devices` pode ser 0 (nenhum aparelho compatível). */
    unavailable, /**< A API não existe ou falhou ao iniciar; `detail` diz por quê. */
    not_built,   /**< O RODA foi compilado sem este backend. */
};

/** @brief Nome estável do estado ("unavailable"). @param state O estado. @return Texto estático. */
std::string_view backend_state_name(BackendState state) noexcept;

/** @brief Resumo de um backend, para `roda info` e para o inventário. */
struct BackendReport {
    std::string name;                              /**< Nome do backend. */
    BackendState state = BackendState::not_probed; /**< Estado depois do probe. */
    std::string detail;                            /**< Motivo quando não está disponível; vazio quando está. */
    std::size_t device_count = 0;                  /**< Dispositivos abertos. */
    std::vector<std::string> skipped;              /**< Dispositivos vistos e recusados, com o motivo. */
};

/**
 * @brief Dono dos backends e dos dispositivos abertos.
 * @details Destruir o registro fecha os dispositivos: buffers criados neles têm de ser
 * destruídos antes. Não é thread-safe durante o probe; depois dele, os dispositivos são.
 */
class Registry {
public:
    Registry() = default;
    Registry(Registry &&) = default;
    Registry &operator=(Registry &&) = default;
    ~Registry();

    /** @brief Registro com o backend da CPU e, se compilado, o do Vulkan. @return Registro ainda sem probe. */
    static Registry with_default_backends();

    /**
     * @brief Acrescenta um backend.
     * @param backend O backend; NULL vira um relatório "not_built" com o nome dado.
     * @param name_if_null Nome usado no relatório quando `backend` é NULL.
     */
    void add(std::unique_ptr<Backend> backend, std::string_view name_if_null = "");

    /**
     * @brief Roda o probe de todos os backends (fecha o que estava aberto antes). É o caminho de **reconexão**:
     *        depois de um `device_lost` (cabo, servidor remoto reiniciado), chamar de novo reabre o que voltou.
     * @details **Posse:** fecha os dispositivos antigos, então todo ::roda::Buffer e todo ::roda::Runtime que os
     *          usam têm de ter sido destruídos antes, e qualquer `Device *` obtido antes fica inválido (procure
     *          de novo com ::roda::Registry::find). Um backend que não responde passa a `unavailable`, com o
     *          motivo em ::roda::BackendReport::detail, e seus dispositivos somem até um probe posterior achá-los.
     *          Não é thread-safe durante o probe.
     */
    void probe();

    /** @brief Dispositivos abertos, na ordem dos backends. @return Ponteiros válidos enquanto o registro existir. */
    std::vector<Device *> devices() const;

    /** @brief Procura por id ("vulkan:0"). @param id Id exato. @return O dispositivo ou NULL. */
    Device *find(std::string_view id) const;

    /** @brief Estado de cada backend. @return Um relatório por backend, na ordem de ::roda::Registry::add. */
    const std::vector<BackendReport> &reports() const noexcept { return reports_; }

private:
    std::vector<std::unique_ptr<Backend>> backends_; /**< Um por relatório; NULL para os "not_built". */
    std::vector<BackendReport> reports_;             /**< Mesmo índice de backends_. */
    std::vector<std::unique_ptr<Device>> devices_;   /**< Abertos pelo último probe. */
};

} // namespace roda
