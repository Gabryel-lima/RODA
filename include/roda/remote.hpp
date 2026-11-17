/**
 * @file remote.hpp
 * @brief Rede (Fase 4, D-009): servidor que expõe os dispositivos de uma máquina e backend
 * `remote` que os usa de outra, como dispositivos comuns.
 * @details Uso típico: na máquina com a GPU, `roda keygen --out roda.key` e
 * `roda serve --listen 192.168.0.10:7700 --key-file roda.key`; na outra (com a mesma chave),
 * `roda --remote 192.168.0.10:7700 --key-file roda.key selftest`. Sem sigilo: só em rede
 * confiável ou dentro de um túnel (D-009).
 */
#pragma once

#include "roda/backend.hpp"
#include "roda/registry.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace roda {

/** @brief Porta padrão do `roda serve`. */
inline constexpr uint16_t kDefaultPort = 7700;

/** @brief Limite padrão de conteúdo de um quadro, em bytes (64 MiB); cópias maiores vão em pedaços. */
inline constexpr uint32_t kDefaultMaxPayload = 64u << 20;

/** @brief Maior limite de quadro aceito na configuração, em bytes (1 GiB). */
inline constexpr uint32_t kMaxMaxPayload = 1u << 30;

/** @brief Menor limite de quadro aceito, em bytes (64 KiB). */
inline constexpr uint32_t kMinMaxPayload = 64u << 10;

/** @brief Maior nome de arquivo de modelo, em bytes (letras, números, `.`, `_` e `-`; não começa com ponto). */
inline constexpr std::size_t kMaxModelNameBytes = 64;

/** @brief Maior valor aceito para ::roda::ServerOptions::max_model_bytes, em bytes (1 TiB). */
inline constexpr uint64_t kMaxModelBytesLimit = 1ull << 40;

/** @brief Maior valor aceito para ::roda::ServerOptions::max_model_total_bytes, em bytes (16 TiB). */
inline constexpr uint64_t kMaxModelTotalLimit = 1ull << 44;

/** @brief Quantas entradas da pasta de modelos o servidor lê para conferir a cota (4096); com mais que isso o envio é recusado (a pasta não é para guardar tantos arquivos). */
inline constexpr std::size_t kMaxModelDirEntries = 4096;

/** @brief Espaço livre que o servidor exige **além** do tamanho do arquivo de modelo antes de aceitar o envio, em bytes (256 MiB). */
inline constexpr uint64_t kModelFreeMarginBytes = 256ull << 20;

/** @brief Opções do servidor. */
struct ServerOptions {
    std::string bind = "127.0.0.1";          /**< Endereço de escuta; "0.0.0.0" ou o IP da placa de rede para aceitar de fora. */
    uint16_t port = kDefaultPort;            /**< Porta; 0 = o sistema escolhe (ver ::roda::Server::port). */
    std::vector<uint8_t> key;                /**< Chave compartilhada, 32 bytes. */
    uint32_t max_payload = kDefaultMaxPayload; /**< Maior conteúdo de quadro, em bytes (64 KiB a 1 GiB). */
    unsigned max_connections = 4;            /**< Conexões simultâneas (1 a 64); além disso, a conexão é fechada na hora. */
    unsigned max_buffers = 4096;             /**< Buffers vivos por conexão (1 a 1 000 000). */
    uint64_t max_bytes = 0;                  /**< Bytes em buffers por conexão; 0 = só o orçamento do dispositivo. */
    int handshake_timeout_ms = 5000;         /**< Prazo para o cliente provar a chave, em ms. */
    int io_timeout_ms = 30000;               /**< Prazo para um quadro, depois que começou a chegar ou para sair, em ms. */
    std::string model_dir;                   /**< Pasta onde o servidor **aceita gravar arquivos de modelo** enviados por um cliente autenticado (D-044); vazio = não aceita (as mensagens de modelo voltam not_supported). Tem de existir; o servidor só grava aqui, com nome validado. */
    uint64_t max_model_bytes = 64ull << 30; /**< Maior arquivo de modelo aceito, em bytes (1 a ::kMaxModelBytesLimit; padrão 64 GiB). O limite é conferido **antes** de abrir o arquivo. */
    uint64_t max_model_total_bytes = 0;      /**< Cota da pasta de modelos: soma dos arquivos comuns dela (publicados **e parciais**) mais o que o envio novo traz não pode passar disto, em bytes (0 = sem cota; senão 1 a ::kMaxModelTotalLimit). O arquivo de mesmo nome que o envio vai substituir não conta. Conferida **antes** de abrir qualquer arquivo (D-047). */
    int idle_timeout_ms = 600000;            /**< Conexão sem pedido por tanto tempo é fechada, em ms (padrão 10 min); negativo = nunca fecha por ociosidade (uma ponta morta ainda cai pelo keepalive do TCP, em ~25 s). */
};

/** @brief Contadores do servidor. */
struct ServerStats {
    uint64_t connections = 0;    /**< Conexões aceitas ao todo. */
    uint64_t auth_failures = 0;  /**< Apertos de mão recusados (chave errada, protocolo errado, prazo). */
    uint64_t rejected = 0;       /**< Conexões fechadas por excesso (max_connections). */
    uint64_t requests = 0;       /**< Pedidos atendidos (com sucesso ou erro). */
    unsigned active = 0;         /**< Conexões abertas agora. */
};

/**
 * @brief Servidor do RODA: uma thread aceita conexões; uma thread por conexão atende pedidos.
 * @details O registro tem de viver mais que o servidor. Buffers criados por um cliente são
 * liberados quando a conexão dele termina, por qualquer motivo.
 */
class Server {
public:
    /** @brief Prepara (não escuta ainda). @param reg Registro com probe. @param opt Opções. */
    Server(const Registry &reg, ServerOptions opt);
    Server(const Server &) = delete;
    Server &operator=(const Server &) = delete;
    /** @brief Para (como ::roda::Server::stop). */
    ~Server();

    /** @brief Valida as opções, escuta e começa a aceitar. @return ok, ou invalid_argument/unavailable. */
    Status start();

    /** @brief Porta em que escuta (útil com port = 0). @return Porta, ou 0 antes de start(). */
    uint16_t port() const noexcept { return port_; }

    /** @brief Para de aceitar, derruba as conexões abertas e espera as threads. Idempotente. */
    void stop();

    /** @brief Contadores. @return Cópia. */
    ServerStats stats() const;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_; /**< Estado (threads, sockets); escondido para não vazar POSIX no cabeçalho. */
    uint16_t port_ = 0;          /**< Porta depois de start(). */
};

/** @brief Como conectar a um servidor. */
struct RemoteConfig {
    std::string name = "remote";   /**< Nome do backend e prefixo dos ids ("remote" → "remote:0"); letras, números e '_'. */
    std::string host;              /**< Nome ou IP do servidor. */
    uint16_t port = kDefaultPort;  /**< Porta. */
    std::vector<uint8_t> key;      /**< Chave compartilhada, 32 bytes. */
    int timeout_ms = 30000;        /**< Prazo de cada pedido (conexão, envio e resposta), em ms; estourou = device_lost. */
    int reconnect_window_ms = 0;   /**< 0 = nunca reconecta (o cabo: a queda corta, D-022). Acima de 0 (até ::kMaxReconnectWindowMs): depois de uma queda, a próxima
                                        operação tenta reconectar, com recuo, por até tanto tempo desde a queda. A operação que viu a queda **falha** (não se sabe se o servidor a
                                        executou); os buffers de antes **morrem** (o servidor os solta ao cair): usá-los dá device_lost, nunca dado velho. */
};

/** @brief Maior `RemoteConfig::reconnect_window_ms`, em ms (1 hora). */
inline constexpr int kMaxReconnectWindowMs = 3600 * 1000;

/**
 * @brief Backend que usa os dispositivos de um servidor do RODA.
 * @param cfg Conexão.
 * @return O backend (a conexão só é feita no probe; falha lá = unavailable com o motivo).
 */
std::unique_ptr<Backend> make_remote_backend(RemoteConfig cfg);

/** @brief O que o **servidor** mediu de um dos dispositivos dele (D-044); 0 = não medido. */
struct RemoteMeasure {
    double gflops = 0;           /**< GFLOP/s de um GEMM float32 1024^3 medido lá. */
    double h2d_bytes_per_s = 0;  /**< Bytes por segundo de escrever da RAM **do servidor** no dispositivo dele (não é a rede). */
};

/**
 * @brief Pede ao servidor que meça o dispositivo remoto `d` (::roda::measure_device rodando lá).
 * @param d Dispositivo de um backend remoto (de outro tipo dá ::roda::Errc::not_supported).
 * @return As medidas, ou o erro (rede, servidor antigo: a versão do protocolo é conferida no aperto de mão).
 */
Result<RemoteMeasure> remote_measure_device(Device &d);

/**
 * @brief Pede ao servidor que meça a leitura do disco dele no arquivo `model_name` da pasta de modelos (D-044).
 * @param d Dispositivo de um backend remoto, só para achar o servidor.
 * @param model_name Nome de um arquivo já na pasta de modelos do servidor (::kMaxModelNameBytes, sem `/`).
 * @return Bytes por segundo, ou ::roda::Errc::not_supported (o servidor não tem `--model-dir`), ::roda::Errc::unavailable (o arquivo não existe) ou ::roda::Errc::invalid_argument (nome inválido, arquivo vazio).
 */
Result<double> remote_disk_read(Device &d, const std::string &model_name);

/**
 * @brief O nome vale como nome de arquivo de modelo no servidor (D-044)? 1 a ::kMaxModelNameBytes caracteres de `A-Z a-z 0-9 . _ -`, sem começar com ponto. A mesma regra que o servidor aplica.
 * @param name O nome. @return true se vale.
 */
bool is_valid_model_name(std::string_view name) noexcept;

/** @brief O que o servidor diz de um arquivo da pasta de modelos dele (::roda::remote_model_stat). */
struct RemoteModelStat {
    bool exists = false;   /**< Há um arquivo **comum** publicado com esse nome (link simbólico, diretório e parcial não contam). */
    uint64_t size = 0;     /**< Tamanho dele, em bytes; 0 se não existe. */
};

/**
 * @brief Pergunta ao servidor se um arquivo de modelo está na pasta dele e de que tamanho (D-048); só metadados, nada é lido nem gravado.
 * @param d Dispositivo de um backend remoto, só para achar o servidor. @param model_name Nome (a mesma regra de ::roda::remote_put_model).
 * @return A resposta, ou o erro (::roda::Errc::not_supported sem `--model-dir` ou para um dispositivo que não é remoto; invalid_argument nome inválido; de rede).
 */
Result<RemoteModelStat> remote_model_stat(Device &d, const std::string &model_name);

/** @brief Andamento de um envio: bytes enviados e total. Chamado depois de cada pedaço. */
using PutProgress = std::function<void(uint64_t sent, uint64_t total)>;

/**
 * @brief Envia um arquivo de modelo para a pasta de modelos do servidor, com a soma SHA-256 conferida lá (D-044) e **retomando** um envio interrompido (D-047).
 * @details Os pedaços vão em sequência e a soma do arquivo todo vai no fim; o servidor só **publica** o arquivo (troca atômica de nome) se o tamanho e a soma batem. Se a conexão cai no meio, o servidor **guarda o parcial** (`.part-<nome>` na pasta de modelos) e o
 * próximo envio do mesmo nome continua dele: o cliente pergunta quantos bytes o servidor tem, **confere que são os mesmos bytes do arquivo local** (compara a soma do começo) e só então manda o resto; se não batem (arquivo mudou, parcial adulterado), recomeça do zero e o parcial velho é substituído.
 * Um arquivo de mesmo nome já publicado é substituído. Erro do lado do cliente (o arquivo local mudou durante a leitura) cancela o parcial; erro de rede o mantém.
 * @param d Dispositivo de um backend remoto, só para achar o servidor.
 * @param local_path Arquivo local (comum, não vazio).
 * @param remote_name Nome na pasta de modelos do servidor (::kMaxModelNameBytes; letras, números, `.`, `_`, `-`; não começa com ponto).
 * @param progress Andamento; vazio = nenhum. Se retomou, a primeira chamada já traz os bytes aproveitados.
 * @param resume false: nunca retoma (apaga o parcial e recomeça do zero).
 * @param resumed_from Se não NULL, recebe os bytes aproveitados do parcial (0 = começou do zero).
 * @return ok, ou o erro do servidor (::roda::Errc::not_supported sem `--model-dir`; invalid_argument nome, tamanho acima do limite, soma errada; out_of_memory sem espaço livre ou acima da cota) ou da rede.
 */
Status remote_put_model(Device &d, const std::string &local_path, const std::string &remote_name, const PutProgress &progress = {}, bool resume = true,
                        uint64_t *resumed_from = nullptr);

/**
 * @brief Lê a chave compartilhada de um arquivo (64 dígitos hexadecimais).
 * @param path Caminho.
 * @return Os 32 bytes, ou o erro.
 */
Result<std::vector<uint8_t>> load_key(const std::string &path);

/**
 * @brief Cria um arquivo de chave nova (aleatória, 0600); não sobrescreve um que exista.
 * @param path Caminho.
 * @return ok ou o erro.
 */
Status create_key_file(const std::string &path);

} // namespace roda
