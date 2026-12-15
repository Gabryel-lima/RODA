/**
 * @file layered.hpp
 * @brief Corte por camadas (modo 3 de D-023): um MLP que **não cabe num dispositivo** mora em vários, cada um com um trecho contíguo de camadas, e a ativação passa de um ao outro.
 * @details Diferença para ::roda::ResidentModel (modo 2): lá cada dispositivo guarda o modelo **inteiro** (por isso cada um precisa comportá-lo) e recebe uma fatia do lote; aqui cada dispositivo guarda **só o seu trecho**, então a soma das memórias é que
 * decide, e o lote inteiro atravessa os dispositivos em sequência. Para não deixar um dispositivo parado esperando o outro, o lote é cortado em **micro-lotes** que fluem em pipeline: enquanto o estágio 2 trabalha no micro-lote 1, o estágio 1 já faz o 2.
 *
 * **Regra de colocação (D-024, regra 4; função pura ::roda::plan_layer_split):** os dispositivos são ordenados do mais rápido ao mais lento (a velocidade que o chamador dá; sem ela, a ordem dada); o mais rápido recebe camadas, em ordem, até a memória dele acabar
 * (pesos, vieses e as ativações de um micro-lote); a camada seguinte vai ao próximo, e assim por diante. Se tudo cabe no primeiro, **só ele** é usado (dividir só atrasa). Os dispositivos pulados nunca são revisitados: a ordem das camadas é fixa.
 *
 * **Queda no meio (D-046):** se um estágio falha com ::roda::Errc::device_lost ou ::roda::Errc::timeout, o `forward` **refaz o corte** e tenta de novo, do começo do lote: um dispositivo que se declara
 * ::roda::Device::recoverable e volta (::roda::Device::try_recover) fica no corte e recebe os pesos de novo (os buffers de antes morreram); um que não volta é **excluído deste modelo** (não volta a ser usado, mesmo que reapareça; crie um modelo novo) e as camadas
 * vão aos que sobraram, pela mesma regra de colocação. Se o resto não comporta o modelo, o `forward` devolve `device_lost` com a causa e o corte antigo continua valendo. Outros erros (`out_of_memory`, erro do driver) **não** refazem o corte.
 *
 * **O que não faz:** não escolhe o tamanho do micro-lote pela rede nem mede a velocidade (o chamador dá); só float32 e camadas densas; cada dispositivo roda **uma** thread de estágio, e as chamadas de `forward` de um mesmo modelo são **serializadas** (uma de cada vez).
 * A cópia nos dispositivos não acompanha os arrays originais.
 *
 * **Posse:** como em ::roda::ResidentModel: as camadas são copiadas na criação; os buffers pertencem a dispositivos do registro, que tem de viver mais que o modelo (ou chame ::roda::LayeredModel::release antes).
 */
#pragma once

#include "roda/device.hpp"
#include "roda/model.hpp"
#include "roda/status.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace roda {

/** @brief Linhas de um micro-lote que a colocação assume por padrão (256): decide quanto de memória as ativações ocupam em cada estágio. */
inline constexpr std::size_t kDefaultMicroRows = 256;

/** @brief O que a colocação precisa saber de uma camada. */
struct LayerCost {
    uint64_t weight_bytes = 0;  /**< Pesos (`inputs*outputs*4`), em bytes. */
    uint64_t bias_bytes = 0;    /**< Viés (`outputs*4`), ou 0 sem viés. */
    std::size_t inputs = 0;     /**< Largura da entrada. */
    std::size_t outputs = 0;    /**< Largura da saída. */
};

/** @brief O que a colocação precisa saber de um dispositivo. */
struct SplitDevice {
    std::string id;                  /**< Id do dispositivo, para as mensagens. */
    uint64_t free_bytes = 0;         /**< Memória livre para o modelo, em bytes. */
    uint64_t max_buffer_bytes = 0;   /**< Maior buffer que o dispositivo aceita, em bytes; 0 = sem limite conhecido. */
    double speed = 0;                /**< Velocidade relativa (por exemplo GFLOP/s); 0 = desconhecida. Maior vai primeiro; os desconhecidos vão depois dos conhecidos, na ordem dada. */
};

/** @brief Um trecho contíguo de camadas num dispositivo. */
struct LayerRange {
    std::size_t device = 0;          /**< Índice do dispositivo na lista dada à colocação. */
    std::size_t first = 0;           /**< Primeira camada do trecho. */
    std::size_t count = 0;           /**< Quantas camadas (1 ou mais). */
    uint64_t resident_bytes = 0;     /**< Pesos e vieses do trecho, em bytes. */
    uint64_t working_bytes = 0;      /**< Ativações vivas ao mesmo tempo para um micro-lote, em bytes. */
};

/**
 * @brief Corta as camadas em trechos contíguos, um por dispositivo, enchendo o mais rápido primeiro. Função pura (sem dispositivo, sem relógio).
 * @param layers As camadas, na ordem (1 ou mais).
 * @param devices Os dispositivos candidatos (1 ou mais).
 * @param micro_rows Linhas de um micro-lote (1 ou mais): as ativações de um estágio são `micro_rows * (entrada + saída da camada mais larga do trecho) * 4` bytes.
 * @return Os trechos, em ordem de camada (cada dispositivo aparece no máximo uma vez); ::roda::Errc::invalid_argument para entrada vazia ou inválida;
 *         ::roda::Errc::out_of_memory se alguma camada não cabe em nenhum dispositivo que sobrou, com a camada, o que ela pede e o maior espaço livre.
 */
Result<std::vector<LayerRange>> plan_layer_split(std::span<const LayerCost> layers, std::span<const SplitDevice> devices, std::size_t micro_rows);

/** @brief Opções de ::roda::LayeredModel::create. */
struct LayeredOptions {
    std::vector<std::string> only;                     /**< Se não vazio, só estes ids de dispositivo participam; id desconhecido é erro. */
    bool allow_software = true;                        /**< false exclui `cpu:0` e drivers por software. */
    std::size_t micro_rows = kDefaultMicroRows;        /**< Linhas de um micro-lote que a colocação assume (1 ou mais). */
    std::vector<std::pair<std::string, double>> speed; /**< Velocidade relativa por id (por exemplo, a medida de ::roda::measure_device); ids ausentes = desconhecida. */
    uint64_t readmit_every = 0; /**< 0 = nunca (o padrão: só ::roda::LayeredModel::readmit, chamado pelo usuário). N > 0 = no começo de todo N-ésimo `forward` o modelo faz o que `readmit` faz; um erro do corte novo é ignorado (o corte antigo vale) e a chamada pode esperar a reconexão do excluído (D-069). Sem faixa: qualquer valor serve. */
    uint64_t readmit_interval_ms = 0; /**< 0 = nunca por tempo (o padrão). N > 0 = no começo de um `forward`, se passaram **N ms ou mais** desde a última tentativa de readmissão (ou desde a criação), o modelo faz o que `readmit` faz (D-074; unidade: milissegundos, sem faixa). Não há thread de fundo: um modelo parado não readmite. Soma-se a `readmit_every`; qualquer um dos dois dispara. */
    std::function<uint64_t()> clock_ms;  /**< Relógio monotônico em milissegundos que mede `readmit_interval_ms`. Vazio = `std::chrono::steady_clock`. Existe para o teste não depender de `sleep` (D-074); um relógio que anda para trás só reinicia a contagem. */
};

/** @brief Onde ficou um trecho do modelo. */
struct LayerPlacement {
    std::string device_id;       /**< Dispositivo. */
    std::size_t first = 0;       /**< Primeira camada. */
    std::size_t count = 0;       /**< Número de camadas. */
    uint64_t resident_bytes = 0; /**< Pesos e vieses do trecho, em bytes. */
    uint64_t working_bytes = 0;  /**< Ativações de um micro-lote, em bytes. */
};

/** @brief Um MLP cortado por camadas entre dispositivos (modo 3). */
class LayeredModel {
public:
    /**
     * @brief Confere as camadas, escolhe os dispositivos e decide o corte; nada sobe ainda.
     * @param layers De 1 a ::roda::kMaxModelLayers camadas densas (as mesmas regras de ::roda::ResidentModel::create).
     * @param devices Dispositivos candidatos (de um ou mais registros; têm de viver mais que o modelo). Os que não anunciam ::roda::DeviceInfo::has_dense, ou são excluídos pelas opções, ficam de fora.
     * @param opt Opções.
     * @return O modelo; `invalid_argument` (camadas inválidas, id desconhecido em `only`, `micro_rows` zero), `unavailable` (nenhum dispositivo elegível) ou `out_of_memory` (alguma camada não cabe).
     */
    static Result<LayeredModel> create(std::span<const DenseLayerSpec> layers, std::span<Device *const> devices, const LayeredOptions &opt = {});

    LayeredModel(LayeredModel &&) noexcept;
    LayeredModel &operator=(LayeredModel &&) noexcept;
    LayeredModel(const LayeredModel &) = delete;
    LayeredModel &operator=(const LayeredModel &) = delete;
    ~LayeredModel();

    /** @brief Onde ficou cada trecho agora, em ordem de camada. @return Um item por dispositivo usado; vazio num modelo de onde se moveu. Muda depois de uma queda. */
    std::vector<LayerPlacement> placement() const;
    /** @brief Largura da entrada. @return Maior que zero; 0 num modelo de onde se moveu. */
    std::size_t input_width() const noexcept;
    /** @brief Largura da saída. @return Maior que zero; 0 num modelo de onde se moveu. */
    std::size_t output_width() const noexcept;
    /** @brief Quantos trechos (dispositivos) o corte usa agora. @return 1 se o modelo coube num só; muda depois de uma queda. */
    std::size_t stage_count() const noexcept;
    /** @brief Envios completos de um trecho a um dispositivo desde a criação (um por trecho, mais um a cada reenvio depois de ::roda::LayeredModel::release). @return A contagem. */
    uint64_t uploads() const;
    /** @brief Quantas vezes o corte foi refeito (ou o dispositivo recuperado) depois de uma queda, desde a criação. @return A contagem; 0 num modelo de onde se moveu. */
    uint64_t replacements() const;
    /**
     * @brief Tenta trazer de volta os dispositivos que uma queda excluiu deste modelo (D-067).
     * @details Para cada candidato excluído que anuncia ::roda::Device::recoverable, chama ::roda::Device::try_recover (pode esperar a reconexão do dispositivo); os que
     * respondem ok voltam a valer e o corte é refeito com eles (os pesos sobem de novo no próximo `forward`; conta em ::roda::LayeredModel::replacements). Os que não voltam
     * seguem excluídos. Espera um `forward` em curso terminar. Nada é excluído por aqui.
     * @return Quantos dispositivos voltaram (0 = nada mudou: sem excluídos, ou nenhum voltou); `invalid_argument` num modelo de onde se moveu; ou o erro do corte novo
     *         (o corte antigo continua valendo e nenhum dispositivo é readmitido).
     */
    Result<std::size_t> readmit() const;
    /** @brief Muda a readmissão automática (D-073): como ::roda::LayeredOptions::readmit_every, vale a partir do próximo `forward`. Não espera nada (pode ser chamado durante um `forward`). @param every 0 = nunca; N = no começo de todo N-ésimo `forward`. Num modelo de onde se moveu não faz nada. */
    void set_readmit_every(uint64_t every) const noexcept;
    /** @brief O `readmit_every` de agora. @return 0 = nunca; 0 também num modelo de onde se moveu. */
    uint64_t readmit_every() const noexcept;
    /** @brief Muda a readmissão por tempo (D-074): como ::roda::LayeredOptions::readmit_interval_ms, vale a partir do próximo `forward`; a contagem do tempo **não** é reiniciada. Não espera nada. @param ms 0 = nunca por tempo; N = a cada N ms (no começo de um `forward`). */
    void set_readmit_interval_ms(uint64_t ms) const noexcept;
    /** @brief O `readmit_interval_ms` de agora. @return 0 = nunca por tempo; 0 também num modelo de onde se moveu. */
    uint64_t readmit_interval_ms() const noexcept;
    /** @brief Linhas que uma queda no meio de um `forward` **não** obrigou a refazer desde a criação (D-072): as que já tinham passado por todos os estágios ficam em `y` e só o resto roda no corte novo. @return A contagem; 0 num modelo de onde se moveu. */
    uint64_t resumed_rows() const;
    /** @brief Solta os pesos dos dispositivos (devolve a memória); a cópia no host fica e o próximo `forward` sobe de novo. */
    void release() noexcept;

    /**
     * @brief Passa `m` linhas pelo modelo: cada dispositivo calcula o seu trecho, em pipeline de micro-lotes.
     * @param m Linhas do lote (1 ou mais).
     * @param x Entrada: `m*input_width()` floats em ordem de linhas.
     * @param y Saída: `m*output_width()` floats; não pode sobrepor `x`. Em caso de erro o conteúdo é indefinido.
     * @param micro_batches Em quantos micro-lotes cortar o lote (0 = automático: 1 se há um estágio só, senão o dobro do número de estágios; no máximo `m`).
     *        **Nunca menos que `ceil(m / micro_rows)`** (o `micro_rows` da criação): a colocação reservou memória de ativação para esse tanto de linhas por estágio, e um micro-lote maior estouraria a memória que o corte garantiu.
     * @return ok; `invalid_argument` (tamanho errado, `m` zero, saída sobre a entrada, modelo de onde se moveu); `device_lost` se um dispositivo caiu e o que sobrou não comporta o modelo (ver acima);
     *         ou o erro do **primeiro** dispositivo que falhou, quando não é uma queda (os outros estágios param e a chamada volta sem travar).
     */
    Status forward(std::size_t m, std::span<const float> x, std::span<float> y, std::size_t micro_batches = 0) const;

    struct State; /**< Estado por trás do modelo (definido em `layered.cpp`). */

private:
    /** @brief Recebe o estado já montado. @param s O estado; não pode ser NULL. */
    explicit LayeredModel(std::unique_ptr<State> s) noexcept;

    std::unique_ptr<State> s_; /**< Estado; NULL só num modelo de onde se moveu. */
};

} // namespace roda
