/**
 * @file model.hpp
 * @brief Modelo residente (D-035): um MLP inteiro mora em cada dispositivo que o usa, e só a entrada e a saída viajam.
 * @details É o "modo 2" de D-023 como API. O modelo é uma sequência de camadas densas (::roda::Device::dense, D-034) em
 * float32. ::roda::ResidentModel::forward corta o lote em **blocos de linhas**; cada bloco é uma tarefa da fila do
 * ::roda::Runtime (o dispositivo mais rápido puxa mais, D-008), sobe só a sua parte da entrada, atravessa **todas** as
 * camadas sem sair do dispositivo e desce só a sua parte da saída. O modelo sobe a cada dispositivo uma vez, por inteiro, na
 * primeira tarefa que ele pega, e fica lá entre chamadas.
 *
 * **Posse:** os dados das camadas são copiados na criação (o chamador pode liberar os dele). Os buffers nos dispositivos
 * pertencem a dispositivos do ::roda::Registry: destrua o modelo (ou chame ::roda::ResidentModel::release) antes do
 * registro, antes de um novo `probe()` e fora de uma chamada que o use.
 * **Threads:** chamadas simultâneas de `forward` com saídas diferentes são seguras; `release`, a destruição e o
 * movimento, não.
 */
#pragma once

#include "roda/device.hpp"
#include "roda/matmul.hpp"
#include "roda/registry.hpp"
#include "roda/runtime.hpp"
#include "roda/status.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace roda {

/** @brief Maior número de camadas de um ::roda::ResidentModel (1 a 256); valor 256. Limita a memória e o laço por bloco. */
inline constexpr std::size_t kMaxModelLayers = 256;

/**
 * @brief Uma camada densa no host, para ::roda::ResidentModel::create: `saída = act(entrada · pesos + viés)`.
 * @details Os spans só precisam valer durante `create`, que copia os dados.
 */
struct DenseLayerSpec {
    std::size_t inputs = 0;              /**< Largura da entrada (> 0); a da camada anterior tem de ser esta. */
    std::size_t outputs = 0;             /**< Largura da saída (> 0). */
    std::span<const float> weights;      /**< `inputs*outputs` floats em ordem de linhas, **(entradas × saídas)**: a B de `C = A·B`. O PyTorch guarda o transposto. */
    std::span<const float> bias;         /**< `outputs` floats, ou vazio para não somar viés. */
    Activation activation = Activation::none; /**< Ativação aplicada depois do viés. */
};

/**
 * @brief Um MLP que mora nos dispositivos entre chamadas (D-035).
 * @details Guarda uma cópia das camadas no host e, por demanda, o modelo inteiro em cada dispositivo que já calculou um
 * bloco com ele. A cópia nos dispositivos **não acompanha** os arrays originais: pesos novos pedem um modelo novo.
 */
class ResidentModel {
public:
    /**
     * @brief Confere as camadas e as copia; nada sobe a nenhum dispositivo ainda.
     * @param layers De 1 a ::roda::kMaxModelLayers camadas, na ordem em que a entrada as atravessa.
     * @return O modelo; `invalid_argument` sem camadas, com camadas demais, largura 0, tamanho de pesos ou de viés que não
     *         bate, ativação desconhecida, saída de uma camada diferente da entrada da seguinte ou produto que estoura;
     *         `not_supported` se uma única linha de uma camada (`inputs*outputs`) já passa de ::roda::kMaxGemmMacs.
     */
    static Result<ResidentModel> create(std::span<const DenseLayerSpec> layers);

    ResidentModel(ResidentModel &&) noexcept;
    ResidentModel &operator=(ResidentModel &&) noexcept;
    ResidentModel(const ResidentModel &) = delete;
    ResidentModel &operator=(const ResidentModel &) = delete;
    ~ResidentModel();

    /** @brief Número de camadas. @return De 1 a ::roda::kMaxModelLayers; 0 num modelo de onde se moveu. */
    std::size_t layer_count() const noexcept;
    /** @brief Largura da entrada do modelo (a da primeira camada). @return Maior que zero; 0 num modelo de onde se moveu. */
    std::size_t input_width() const noexcept;
    /** @brief Largura da saída do modelo (a da última camada). @return Maior que zero; 0 num modelo de onde se moveu. */
    std::size_t output_width() const noexcept;
    /** @brief Bytes que o modelo ocupa em cada dispositivo (pesos e vieses). @return A soma; 0 num modelo de onde se moveu. */
    uint64_t device_bytes() const noexcept;

    /**
     * @brief Quantas vezes o modelo inteiro foi enviado a um dispositivo desde a criação.
     * @return Todo envio completo; no uso normal, um por dispositivo que já o usou (e mais um a cada reenvio depois de
     *         ::roda::ResidentModel::release). Não cresce quando um bloco reaproveita o que já está lá. 0 num modelo de onde se moveu.
     */
    uint64_t uploads() const;

    /** @brief Em quais dispositivos o modelo está agora. @return Os ids, em ordem alfabética; vazio antes do primeiro `forward`. */
    std::vector<std::string> resident_on() const;

    /**
     * @brief Solta o modelo dos dispositivos (devolve o orçamento deles); a cópia no host fica.
     * @details O próximo `forward` sobe os dados de novo. Chame antes de destruir o registro ou de um novo `probe()`.
     */
    void release() noexcept;

    /**
     * @brief Passa `m` linhas pelo modelo inteiro, dividindo o lote entre os dispositivos.
     * @param rt Runtime que executa (criado sobre `reg`).
     * @param reg Registro dos dispositivos de `rt` (decide quem é elegível).
     * @param m Linhas do lote (> 0).
     * @param x Entrada: `m*input_width()` floats em ordem de linhas.
     * @param y Saída: `m*output_width()` floats; não pode sobrepor `x`. Em caso de erro, o conteúdo é indefinido.
     * @param opt Opções, como em ::roda::matmul (`parts` = blocos de linhas; 0 = automático).
     * @return O que cada dispositivo fez (`rows` = linhas do lote; `tasks` = blocos); `invalid_argument` com tamanho errado,
     *         `m` zero, saída que sobrepõe a entrada, id desconhecido em `only` ou modelo de onde se moveu; `unavailable` se
     *         nenhum dispositivo anuncia ::roda::DeviceInfo::has_dense (ou as opções excluem todos); ou o erro do primeiro
     *         bloco que falhou em todas as tentativas. Um dispositivo sem memória para o modelo falha o bloco com
     *         `out_of_memory` e o bloco vai a outro.
     */
    Result<std::vector<MatmulShare>> forward(Runtime &rt, const Registry &reg, std::size_t m, std::span<const float> x,
                                             std::span<float> y, const MatmulOptions &opt = {}) const;

    struct State; /**< O estado por trás do modelo (definido em `model.cpp`). */

private:
    /** @brief Recebe o estado já montado. @param s O estado; não pode ser NULL. */
    explicit ResidentModel(std::unique_ptr<State> s) noexcept;

    std::unique_ptr<State> s_; /**< Estado; NULL só num modelo de onde se moveu. */
};

} // namespace roda
