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
#include <memory>
#include <string>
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
