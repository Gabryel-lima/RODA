/**
 * @file plan.hpp
 * @brief Planejador por papéis (D-024, D-042): decide em qual dispositivo cada estágio de uma carga roda, pela memória, e conta os bytes que se movem.
 * @details Função **pura** (sem hardware, sem rede, sem relógio): recebe números e devolve um plano com o motivo de cada escolha, então se testa sem
 * placa. O que ela **faz**: confere se os pesos e o pico de cada estágio cabem na memória de algum dispositivo; separa os estágios que rodam **uma vez**
 * (como um codificador de texto: carrega, roda, descarrega) dos que rodam **em laço** (como a difusão: os pesos ficam residentes enquanto os passos
 * rodam); e soma os bytes que atravessam a rede entre estágios. O que ela **não faz**: estimar o tempo de cálculo (isso pede os FLOPs do modelo, que o
 * RODA não conhece), dividir um estágio entre dispositivos (o corte por camadas, modo 3 de D-023, ainda não existe aqui) nem copiar modelos entre máquinas.
 * Quando um estágio não cabe em nenhum dispositivo, o plano **diz** quanto fica residente e quanto é transmitido a cada execução (o caso do ComfyUI com
 * "dynamic VRAM loading", H-049), em vez de fingir que coube.
 */
#pragma once

#include "roda/status.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace roda {

/** @brief Maior número de estágios de um plano (1 a este valor). */
inline constexpr unsigned kMaxPlanStages = 16;

/** @brief Maior tamanho aceito para pesos, pico e saída de um estágio, em bytes (1 TiB); acima disso é erro de unidade, não de modelo. */
inline constexpr uint64_t kMaxPlanBytes = 1ull << 40;

/** @brief Quantas vezes um estágio roda por geração. */
enum class StageRuns : uint8_t {
    once = 0, /**< Uma vez, antes dos outros (carrega, roda, descarrega): sua memória não disputa com os estágios em laço. */
    loop = 1, /**< Em laço (passos): os pesos ficam residentes e disputam a memória com os outros estágios em laço do mesmo dispositivo. */
};

/** @brief Um estágio da carga. */
struct PlanStage {
    std::string name;            /**< Nome curto e único dentro do plano ("text-encoder"). */
    uint64_t weights_bytes = 0;  /**< Pesos, em bytes (0 a ::kMaxPlanBytes). */
    uint64_t peak_bytes = 0;     /**< Pico de memória de trabalho (ativações) além dos pesos, em bytes (0 a ::kMaxPlanBytes). */
    StageRuns runs = StageRuns::loop; /**< Com que frequência roda. */
    uint64_t out_bytes = 0;      /**< Bytes que este estágio entrega ao seguinte (0 a ::kMaxPlanBytes); contam como rede se os dois ficam em lados diferentes. */
};

/** @brief Um dispositivo candidato. */
struct PlanDevice {
    std::string id;              /**< Identificador ("vulkan:0", "remote:1"); único. */
    bool remote = false;         /**< true se está noutra máquina (os bytes entre lados diferentes atravessam a rede). */
    bool is_cpu = false;         /**< true se é a RAM e a CPU (ou um driver por software): serve a estágios que não cabem em placa, mas é lento. */
    uint64_t memory_bytes = 0;   /**< Orçamento de memória, em bytes (::roda::Device::memory_budget). */
    double gflops = 0;           /**< Velocidade medida num GEMM float32, em GFLOP/s; 0 = não medida. Só desempata entre dispositivos que cabem (o mais rápido ganha). */
    double h2d_bytes_per_s = 0;  /**< Largura de banda de escrever da RAM **da máquina que tem o dispositivo** nele, em bytes por segundo (não inclui o disco); 0 = não medida. Num dispositivo remoto
                                      é a medida feita **lá** (::roda::remote_measure_device), nunca a da rede: a rede é o `link_bytes_per_s`. */
    double disk_bytes_per_s = 0; /**< Largura de banda de leitura do disco **da máquina que tem o dispositivo**, em bytes por segundo; 0 = usa o padrão do plano (a leitura local, em `plan_placement`) para um dispositivo local e "não medida" para um remoto. */
};

/** @brief Onde um estágio ficou e o que isso custa. */
struct StagePlacement {
    std::string stage;                    /**< Nome do estágio. */
    std::string device_id;                /**< Dispositivo escolhido. */
    bool fits = false;                    /**< true se pesos e pico cabem no dispositivo; false = parte dos pesos é transmitida a cada execução. */
    uint64_t resident_bytes = 0;          /**< Pesos que ficam no dispositivo, em bytes. */
    uint64_t streamed_bytes_per_run = 0;  /**< Pesos que precisam ser trazidos de novo a cada execução do estágio (a cada passo, se em laço), em bytes; 0 quando cabe. */
    bool from_disk = false;               /**< true se os pesos são maiores que a RAM da máquina do dispositivo (o orçamento do dispositivo de CPU dela, local ou remoto): vêm do **disco** dela, não da RAM. */
    double streamed_seconds_per_run = -1; /**< `streamed_bytes_per_run` / banda, em segundos; 0 quando nada é transmitido; negativo = desconhecido (banda não medida, ou dispositivo remoto sem a medida feita lá). A banda é a de escrita da RAM no dispositivo e, com `from_disk`, o **menor** entre ela e a do disco (se esta foi dada;
                                               senão o tempo é um **piso**: o disco limita mais). É o custo **só de mover pesos**, sem o cálculo. */
    std::string reason;                   /**< Por que este dispositivo, em inglês. */
};

/** @brief Bytes que atravessam a rede entre dois estágios consecutivos. */
struct StageTransfer {
    std::string from;      /**< Estágio que entrega. */
    std::string to;        /**< Estágio que recebe. */
    uint64_t bytes = 0;    /**< Bytes de ::PlanStage::out_bytes. */
    double seconds = -1;   /**< bytes / largura de banda, em segundos; negativo = largura de banda não informada. */
};

/** @brief O plano completo. */
struct Plan {
    std::vector<StagePlacement> placements; /**< Um por estágio, na ordem em que foram dados. */
    std::vector<StageTransfer> transfers;   /**< Só as passagens entre lados diferentes (local e remoto). */
    std::vector<std::string> warnings;      /**< O que o plano não garante, em inglês. */
};

/**
 * @brief Planeja onde cada estágio roda.
 * @details Regras (determinísticas; empates pela ordem dada): (1) estágios **em laço**, do maior peso ao menor, vão ao dispositivo onde pesos e pico cabem no que sobra
 * (os pesos de cada um ficam residentes e disputam a memória): placa antes de CPU, depois o local antes do remoto, depois o mais rápido medido (`gflops`, quando os dois têm), depois o de mais sobra. (2) Estágios **de uma vez**
 * são julgados cada um contra a memória inteira do dispositivo (rodam antes e descarregam), com a mesma preferência. (3) O que não cabe em nenhum vai a uma placa (a de maior sobra;
 * só uma CPU se não há placa) com `fits = false` e a conta do que é transmitido. (4) Tudo que cai num dispositivo remoto gera o aviso de que o arquivo do modelo precisa estar lá
 * (o RODA ainda não copia modelos).
 * @param devices Dispositivos candidatos (1 ou mais, ids únicos).
 * @param stages Estágios na ordem do fluxo (1 a ::kMaxPlanStages, nomes únicos, tamanhos até ::kMaxPlanBytes).
 * @param link_bytes_per_s Largura de banda entre local e remoto, em bytes por segundo; 0 = não informada (os tempos de rede ficam negativos).
 * @param disk_bytes_per_s Largura de banda de leitura do disco **desta** máquina, em bytes por segundo; 0 = não informada. Vale para os dispositivos locais que não trazem a sua (::PlanDevice::disk_bytes_per_s); o disco de um remoto vai no próprio dispositivo.
 * @return O plano, ou ::roda::Errc::invalid_argument com o motivo se uma entrada é inválida.
 */
Result<Plan> plan_placement(std::span<const PlanDevice> devices, std::span<const PlanStage> stages, double link_bytes_per_s, double disk_bytes_per_s = 0);

} // namespace roda
