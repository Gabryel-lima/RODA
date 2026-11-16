/**
 * @file gui_model.hpp
 * @brief O que a interface gráfica (`roda-gui`, D-037, D-052) sabe e faz, sem desenhar nada: a lista de dispositivos, o formulário de conexão e o teste de computação.
 * @details Separado das telas (`gui_views.cpp`) para ser testado sem janela e sem ImGui: as telas só mostram este estado e chamam estas ações. As ações bloqueiam (conectar e testar levam alguns segundos): a interface é protótipo de uma thread só.
 */
#pragma once

#include "roda/registry.hpp"
#include "roda/remote.hpp"
#include "roda/status.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace roda::gui {

/** @brief Maior comprimento do texto do host e do caminho da chave no formulário, em bytes, contando o zero final (512). */
inline constexpr std::size_t kFormTextBytes = 512;

/** @brief Prazo de cada pedido ao servidor, em ms, no botão Connect (5 s). */
inline constexpr int kConnectTimeoutMs = 5000;

/** @brief Elementos do saxpy do teste de um dispositivo (4096 floats): rápido, e confere cada resultado contra o host. */
inline constexpr std::size_t kTestElements = 4096;

/** @brief Resultado do teste de um dispositivo. */
enum class TestState {
    not_run,  /**< Ainda não testado. */
    passed,   /**< O saxpy voltou igual ao do host. */
    failed    /**< Erro da API ou resultado diferente. */
};

/** @brief Uma linha da tabela de dispositivos. */
struct DeviceRow {
    std::string id;           /**< Id do dispositivo ("vulkan:0", "remote:1"). */
    std::string name;         /**< Nome que o driver dá. */
    std::string backend;      /**< Backend ("cpu", "vulkan", "remote"). */
    double memory_mib = 0;    /**< Orçamento de memória, em MiB. */
    bool software = false;    /**< Driver por software (a CPU, o lavapipe): não prova nada sobre uma GPU. */
    bool dense = false;       /**< Anuncia a camada densa. */
    TestState test = TestState::not_run; /**< Estado do teste. */
    std::string detail;       /**< Resultado do teste em texto curto (tempo e erro, ou a mensagem do erro); vazio antes de testar. */
};

/** @brief O formulário da tela de conexão (campos de tamanho fixo, que o ImGui edita no lugar). */
struct ConnectForm {
    char host[kFormTextBytes] = "127.0.0.1"; /**< Nome ou IP do servidor `roda serve`. */
    int port = 7700;                         /**< Porta (1 a 65535). */
    char key_path[kFormTextBytes] = "";      /**< Caminho do arquivo da chave compartilhada. */
};

/** @brief O estado da interface e as ações dela. */
class Model {
public:
    /** @brief Cria com os dispositivos desta máquina (backends padrão, já com probe). */
    Model();

    /** @brief Os dispositivos, na ordem do registro. @return A lista (muda depois de ::roda::gui::Model::refresh e ::roda::gui::Model::connect). */
    const std::vector<DeviceRow> &rows() const noexcept { return rows_; }

    /** @brief Refaz o probe de todos os backends e a lista (os resultados de teste somem). */
    void refresh();

    /**
     * @brief Acrescenta o servidor do formulário e refaz o probe.
     * @details Confere o formulário antes de abrir qualquer conexão (host não vazio e sem espaço, porta de 1 a 65535, chave legível de 64 dígitos hexadecimais). Um servidor fora do ar não é erro do formulário: o backend
     * aparece como indisponível e a mensagem diz que **nenhum dispositivo novo** apareceu.
     * @return ok, ou o erro do formulário (invalid_argument) ou da chave; a mensagem fica em ::roda::gui::Model::message.
     */
    Status connect();

    /** @brief Testa um dispositivo (saxpy de ::roda::gui::kTestElements floats, conferido no host). @param row Índice em ::roda::gui::Model::rows; fora da faixa não faz nada. */
    void run_test(std::size_t row);

    /** @brief Testa todos os dispositivos, um depois do outro. */
    void run_all_tests();

    ConnectForm form;                 /**< O formulário de conexão. */
    std::string message;              /**< A última mensagem para o usuário (vazia no começo). */
    bool message_is_error = false;    /**< `message` é um erro? */

private:
    Registry reg_;                    /**< Backends padrão e os servidores acrescentados. */
    std::size_t remotes_ = 0;         /**< Servidores acrescentados até agora (dá o nome "remote", "remote1"...). */
    std::vector<DeviceRow> rows_;     /**< A tabela. */
};

} // namespace roda::gui
