/**
 * @file wire.hpp
 * @brief Formato das mensagens do RODA na rede (D-009): quadro, serialização e conexão TCP com
 * prazo, autenticação mútua e HMAC por quadro. Uso interno (servidor e backend `remote`).
 * @details **Quadro** (inteiros little-endian):
 * ```
 * 0  4  magia "RODA"
 * 4  1  versão do protocolo (::roda::transport::kProtocolVersion)
 * 5  1  tipo (::roda::transport::MsgType)
 * 6  2  reservado, 0
 * 8  4  id da requisição (a resposta repete o da pergunta)
 * 12 4  tamanho do conteúdo, em bytes (≤ limite combinado)
 * 16 n  conteúdo
 * .. 32 HMAC-SHA256(chave da direção, seq_u64 || cabeçalho || conteúdo)  — só depois do aperto de mão
 * ```
 * **Aperto de mão** (sem HMAC de quadro; cada lado prova que tem a chave):
 * 1. cliente → `hello`: versão u32, nonce_c[32]
 * 2. servidor → `challenge`: nonce_s[32], limite de conteúdo u32, prova_s = HMAC(K, "roda-server" || nonce_c || nonce_s)
 * 3. cliente confere prova_s → `auth`: prova_c = HMAC(K, "roda-client" || nonce_s || nonce_c)
 * 4. servidor confere → `auth_ok` (já com HMAC). Chaves de sessão por direção:
 *    HMAC(K, "roda-c2s" || nonce_c || nonce_s) e HMAC(K, "roda-s2c" || nonce_c || nonce_s).
 * Nonces novos dos dois lados impedem repetir uma sessão gravada; a sequência por direção impede
 * repetir, reordenar ou refletir quadros dentro da sessão.
 */
#pragma once

#include "crypto.hpp"
#include "sock.hpp"
#include "roda/device.hpp"
#include "roda/status.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace roda::transport {

/**
 * @brief Versão do protocolo; quadro de outra versão fecha a conexão. 4: a lista de dispositivos ganhou as capacidades de
 * gemm em fp16 e bf16 (D-026) e entrou a operação ::roda::transport::MsgType::gemm_dtype. 5: a lista ganhou a capacidade
 * da camada densa (D-034) e entrou a operação ::roda::transport::MsgType::dense. 6: entraram as medidas e os arquivos de modelo (D-044):
 * ::roda::transport::MsgType::measure_device, `model_put_begin`, `model_put_chunk`, `model_put_end` e `model_disk_read`. 9: a lista de dispositivos ganhou o endereço PCI (D-054), com limite de ::roda::kPciAddressMaxBytes.
 * 10: a lista ganhou as capacidades da camada densa em fp16 e bf16 (D-066) e entrou a operação ::roda::transport::MsgType::dense_dtype.
 * 11: a camada densa (`dense` e `dense_dtype`) passou a aceitar as ativações sigmoide (2) e GELU (3) (D-076); o formato é o mesmo, mas um servidor de versão 10 as recusa.
 */
inline constexpr uint8_t kProtocolVersion = 11;

/**
 * @brief Handle que nunca nomeia um buffer: o servidor numera os buffers de uma conexão a partir de 1. Em
 * ::roda::transport::MsgType::dense, é o valor do campo do viés que diz "sem viés" (D-034).
 */
inline constexpr uint64_t kNoBufferHandle = 0;

/** @brief Bytes do cabeçalho do quadro. */
inline constexpr std::size_t kHeaderBytes = 16;

/** @brief Bytes da etiqueta HMAC no fim do quadro (depois do aperto de mão). */
inline constexpr std::size_t kMacBytes = 32;

/** @brief Bytes de cada nonce do aperto de mão. */
inline constexpr std::size_t kNonceBytes = 32;

/** @brief Tamanho da chave compartilhada, em bytes (256 bits). */
inline constexpr std::size_t kKeyBytes = 32;

/** @brief Limite de conteúdo de um quadro no aperto de mão, em bytes (os quadros dele são pequenos). */
inline constexpr uint32_t kHandshakeMaxPayload = 256;

/**
 * @brief Segundos de silêncio numa conexão antes de o TCP começar a sondar a outra ponta (keepalive); valor 10.
 * @details Com ::roda::transport::kKeepIntervalS e ::roda::transport::kKeepCount, uma ponta que sumiu (queda de
 * energia, cabo fora) é declarada morta em 10 + 5*3 = 25 s, **dos dois lados**, mesmo sem pedido em andamento. Sem
 * isso, uma conexão parada só cairia no próximo envio ou no prazo de ociosidade do servidor.
 */
inline constexpr int kKeepIdleS = 10;

/** @brief Segundos entre as sondas do keepalive depois da primeira sem resposta; valor 5. */
inline constexpr int kKeepIntervalS = 5;

/** @brief Sondas sem resposta até o TCP declarar a conexão morta (1 a 127); valor 3. */
inline constexpr int kKeepCount = 3;

/**
 * @brief Milissegundos que dados enviados podem ficar sem confirmação antes de a conexão ser declarada morta
 * (TCP_USER_TIMEOUT); valor 25000, o mesmo total do keepalive. Não limita o tempo de uma conta: enquanto o servidor
 * calcula não há dado sem confirmação.
 */
inline constexpr unsigned kUserTimeoutMs = 25000;

/** @brief Tipos de mensagem. Valores estáveis: fazem parte do protocolo. */
enum class MsgType : uint8_t {
    hello = 1,          /**< Cliente abre o aperto de mão. */
    challenge = 2,      /**< Servidor responde com nonce, limite e prova. */
    auth = 3,           /**< Cliente prova que tem a chave. */
    auth_ok = 4,        /**< Servidor aceita; daqui em diante todo quadro tem HMAC. */
    error = 5,          /**< Resposta de erro: errc u32 + mensagem. */
    ok = 6,             /**< Resposta de sucesso: tempo do dispositivo (u8 tem + f64 ms) [+ dados]. */
    list_devices = 10,  /**< Pede a lista de dispositivos do servidor. */
    devices = 11,       /**< Resposta: a lista. */
    create_buffer = 12, /**< dev u32, bytes u64 → ok + handle u64. */
    free_buffer = 14,   /**< handle u64 → ok. */
    write = 16,         /**< handle u64, offset u64, dados → ok. */
    read = 18,          /**< handle u64, offset u64, len u64 → ok + dados. */
    copy = 20,          /**< src u64, src_off u64, dst u64, dst_off u64, bytes u64 → ok. */
    fill = 22,          /**< handle u64, offset u64, bytes u64, padrão u32 → ok. */
    saxpy = 24,         /**< a f32, x u64, y u64, n u64 → ok. */
    ping = 26,          /**< → ok (mede a ida e volta). */
    reduce_sum = 28,    /**< x u64, out u64, n u64 → ok (soma de n floats em out[0]). */
    gemm = 30,          /**< a u64, b u64, c u64, m u64, n u64, k u64 → ok (C = A*B, float, linhas). */
    gemm_dtype = 32,    /**< dtype u8 (::roda::DType, f16 ou bf16), depois os campos de `gemm` → ok (C = A*B em meia precisão; D-026). */
    dense = 34,         /**< act u8 (::roda::Activation), a u64, b u64, bias u64 (0 = sem viés), c u64, m u64, n u64, k u64 → ok (C = act(A*B + bias), float, linhas; D-034). */
    measure_device = 36, /**< dev u32 → ok + gflops f64 + h2d f64 (o servidor mede o dispositivo dele: D-044). */
    model_put_begin = 38, /**< nome (u32 + até 64 bytes), tamanho u64 → ok. Abre o envio de um arquivo de modelo para a pasta de modelos do servidor (D-044); um por conexão. */
    model_put_chunk = 40, /**< offset u64, dados → ok. Só em sequência: o offset tem de ser os bytes já recebidos. */
    model_put_end = 42,   /**< sha256 (32 bytes) → ok + tamanho u64. Confere tamanho e soma e só então publica o arquivo. */
    model_put_abort = 46, /**< → ok. Cancela o envio aberto e apaga o parcial (o único jeito, junto com um `model_put_begin` novo do mesmo nome, de o parcial sumir sem publicar) (ok também se não havia envio): o cliente usa quando falha do lado dele, porque a sessão é compartilhada e continua aberta. */
    model_put_resume = 48, /**< nome (u32 + até 64 bytes), tamanho u64 → ok + bytes já guardados u64 + sha256 desses bytes (32 bytes). Como `model_put_begin`, mas **continua** o envio interrompido do mesmo nome: se a pasta tem o parcial dele (`.part-<nome>`, de uma conexão que caiu), o servidor o relê, devolve quantos bytes tem e a soma deles, e o próximo `model_put_chunk` começa nesse offset; sem parcial devolve 0 e a soma de nada (D-047). A soma final de `model_put_end` cobre o arquivo **todo**, então um parcial adulterado nunca é publicado. */
    dense_dtype = 52,   /**< dtype u8 (::roda::DType, f16 ou bf16), act u8 (::roda::Activation), a u64, b u64, bias u64 (0 = sem viés; o viés tem n elementos do tipo), c u64, m u64, n u64, k u64 → ok (C = act(A*B + bias) em meia precisão, linhas; D-066). */
    model_stat = 50,      /**< nome (u32 + até 64 bytes) → ok + existe u8 (0 ou 1) + tamanho u64 (0 se não existe): o servidor diz se há um arquivo **comum** publicado com esse nome na pasta de modelos e de que tamanho (links e parciais não contam). Só lê metadados; `roda apply` usa para não reenviar o que já está lá (D-048). */
    model_disk_read = 44, /**< nome (u32 + até 64 bytes) → ok + bytes por segundo f64: o servidor mede a leitura do disco dele nesse arquivo. */
};

/**
 * @brief Nome de arquivo de modelo aceito (D-044): 1 a ::roda::kMaxModelNameBytes caracteres de `A-Z a-z 0-9 . _ -`, sem começar com ponto (nada de `..`, de caminho nem de arquivo oculto).
 * @param name O nome. @return true se vale. Mora aqui para o cliente e o servidor usarem **a mesma** regra.
 */
bool valid_model_name(std::string_view name) noexcept;

/** @brief Diz se o tipo é conhecido. @param t Byte do quadro. @return true se é um ::roda::transport::MsgType. */
bool msg_type_known(uint8_t t) noexcept;

/** @brief Escreve valores little-endian num vetor de bytes. */
class ByteWriter {
public:
    /** @brief Inteiro de 8 bits. @param v Valor. @return *this. */
    ByteWriter &u8(uint8_t v);
    /** @brief Inteiro de 32 bits. @param v Valor. @return *this. */
    ByteWriter &u32(uint32_t v);
    /** @brief Inteiro de 64 bits. @param v Valor. @return *this. */
    ByteWriter &u64(uint64_t v);
    /** @brief float de 32 bits (os bits, IEEE 754). @param v Valor. @return *this. */
    ByteWriter &f32(float v);
    /** @brief double de 64 bits. @param v Valor. @return *this. */
    ByteWriter &f64(double v);
    /** @brief Texto: tamanho u32 + bytes. @param s Texto. @return *this. */
    ByteWriter &str(std::string_view s);
    /** @brief Bytes crus, sem tamanho. @param b Bytes. @return *this. */
    ByteWriter &bytes(std::span<const uint8_t> b);
    /** @brief O conteúdo. @return Referência ao vetor. */
    std::vector<uint8_t> &data() noexcept { return out_; }
    /** @brief O conteúdo, só leitura. @return Vista sobre os bytes escritos. */
    std::span<const uint8_t> data_view() const noexcept { return out_; }

private:
    std::vector<uint8_t> out_; /**< Bytes escritos. */
};

/**
 * @brief Lê valores little-endian com conferência de limite.
 * @details Leitura além do fim não lança: marca ::roda::transport::ByteReader::ok como false e
 * devolve 0. Quem lê confere `ok()` no fim e trata como mensagem malformada.
 */
class ByteReader {
public:
    /** @brief Sobre os bytes dados (não copia). @param data Bytes; têm de viver mais que o leitor. */
    explicit ByteReader(std::span<const uint8_t> data) : data_(data) {}
    /** @brief 8 bits. @return Valor ou 0. */
    uint8_t u8();
    /** @brief 32 bits. @return Valor ou 0. */
    uint32_t u32();
    /** @brief 64 bits. @return Valor ou 0. */
    uint64_t u64();
    /** @brief float. @return Valor ou 0. */
    float f32();
    /** @brief double. @return Valor ou 0. */
    double f64();
    /** @brief Texto com tamanho u32; mais que `max` bytes marca erro. @param max Limite. @return Texto ou vazio. */
    std::string str(std::size_t max = 4096);
    /** @brief n bytes crus. @param n Quantidade. @return Vista sobre os bytes (vazia em erro). */
    std::span<const uint8_t> bytes(std::size_t n);
    /** @brief O que sobrou. @return Vista sobre o resto. */
    std::span<const uint8_t> rest();
    /** @brief Nenhuma leitura passou do fim. @return true se tudo certo. */
    bool ok() const noexcept { return ok_; }
    /** @brief Leu tudo, sem sobra nem falta. @return true se `ok()` e sem bytes sobrando. */
    bool done() const noexcept { return ok_ && pos_ == data_.size(); }

private:
    /** @brief Reserva n bytes. @param n Quantidade. @return Ponteiro, ou NULL se passaria do fim. */
    const uint8_t *take(std::size_t n);

    std::span<const uint8_t> data_; /**< Os bytes. */
    std::size_t pos_ = 0;           /**< Próximo byte. */
    bool ok_ = true;                /**< Nenhuma leitura falhou. */
};

/** @brief Um quadro recebido. */
struct Frame {
    MsgType type = MsgType::error;  /**< Tipo. */
    uint32_t request_id = 0;        /**< Id da requisição. */
    std::vector<uint8_t> payload;   /**< Conteúdo. */
};

/**
 * @brief Conexão TCP do RODA: envia e recebe quadros com prazo e, depois do aperto de mão, com HMAC.
 * @details Não é thread-safe: quem usa de várias threads põe uma trava por fora. Qualquer erro de
 * rede, de prazo, de formato ou de HMAC **quebra** a conexão: o socket é desligado
 * (`shutdown`) e `is_open()` passa a false, mas o descritor só é liberado em `close()` ou no
 * destrutor. Assim outra thread pode chamar ::roda::transport::Connection::shutdown sem risco de
 * acertar um descritor já reaproveitado pelo sistema.
 */
class Connection {
public:
    Connection() = default;
    /** @brief Assume um socket já conectado. @param fd O socket (posse passa para cá). */
    explicit Connection(sock_t fd);
    Connection(Connection &&o) noexcept;
    Connection &operator=(Connection &&o) noexcept;
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;
    ~Connection();

    /**
     * @brief Conecta a host:porta.
     * @param host Nome ou IP. @param port Porta (1 a 65535). @param timeout_ms Prazo da conexão.
     * @return A conexão, ou ::roda::Errc::unavailable com o motivo.
     */
    static Result<Connection> connect_to(const std::string &host, uint16_t port, int timeout_ms);

    /** @brief Liga a integridade: a partir daqui todo quadro leva/confere HMAC. @param send_key Chave do que envio. @param recv_key Chave do que recebo. */
    void start_session(const Digest &send_key, const Digest &recv_key);

    /**
     * @brief Envia um quadro.
     * @param type Tipo. @param request_id Id. @param payload Conteúdo; acima de 4 GiB dá invalid_argument.
     * @param extra Conteúdo adicional colado ao fim do primeiro (evita copiar dados grandes).
     * @param timeout_ms Prazo para tudo sair.
     * @return ok, ou device_lost (rede caiu) / timeout.
     */
    Status send(MsgType type, uint32_t request_id, std::span<const uint8_t> payload,
                std::span<const uint8_t> extra, int timeout_ms);

    /**
     * @brief Recebe um quadro.
     * @param max_payload Maior conteúdo aceito, em bytes; acima disso fecha a conexão.
     * @param timeout_ms Prazo para o quadro inteiro chegar; -1 = sem prazo (servidor ocioso).
     * @return O quadro, ou o erro: device_lost (conexão fechada), timeout, invalid_argument
     *         (magia, versão, tipo ou HMAC errados).
     */
    Result<Frame> recv(uint32_t max_payload, int timeout_ms);

    /** @brief Diz se ainda pode ser usada. @return false depois de qualquer erro, de shutdown() ou de close(). */
    bool is_open() const noexcept { return fd_ != kBadSock && !broken_; }

    /** @brief Fecha (idempotente). */
    void close() noexcept;

    /** @brief Desliga leitura e escrita sem liberar o fd (acorda uma thread presa em recv). Seguro de outra thread enquanto o dono não chamou close(). */
    void shutdown() noexcept;

    /** @brief Descritor do socket, para ::roda::transport::Connection::shutdown vindo de fora. @return O socket, ou ::roda::transport::kBadSock. */
    sock_t fd() const noexcept { return fd_; }

    /** @brief Endereço do outro lado ("192.168.0.5:51234"). @return Texto, ou vazio. */
    std::string peer() const;

private:
    /** @brief Escreve tudo até o prazo. @param p Bytes. @param n Quantidade. @param deadline Prazo absoluto (ms monotônicos; <0 = sem). @return ok ou erro. */
    Status write_all(const uint8_t *p, std::size_t n, double deadline);
    /** @brief Lê exatamente n bytes até o prazo. @param p Destino. @param n Quantidade. @param deadline Prazo absoluto. @return ok ou erro. */
    Status read_all(uint8_t *p, std::size_t n, double deadline);
    /** @brief Quebra a conexão (shutdown + marca); o fd continua alocado até close(). @param s O erro. @return O mesmo erro. */
    Status fail(Status s) noexcept;

    sock_t fd_ = kBadSock;     /**< Socket; ::roda::transport::kBadSock = fechada. */
    bool broken_ = false;      /**< Quebrada por erro ou shutdown(); fd ainda alocado. */
    bool session_ = false;     /**< Integridade ligada. */
    Digest send_key_{};        /**< Chave do HMAC do que envio. */
    Digest recv_key_{};        /**< Chave do HMAC do que recebo. */
    uint64_t send_seq_ = 0;    /**< Próxima sequência a enviar. */
    uint64_t recv_seq_ = 0;    /**< Próxima sequência esperada. */
};

/**
 * @brief Lê a chave compartilhada de um arquivo (64 dígitos hexadecimais, espaços ignorados).
 * @param path Caminho.
 * @return Os 32 bytes, ou invalid_argument (formato) / unavailable (não abriu). Avisa no log se o
 *         arquivo é legível por outros usuários.
 */
Result<std::vector<uint8_t>> load_key_file(const std::string &path);

/**
 * @brief Cria um arquivo de chave nova, com permissão 0600; não sobrescreve.
 * @param path Caminho.
 * @return ok, ou o erro (já existe = invalid_argument).
 */
Status write_new_key_file(const std::string &path);

/** @brief Serializa um DeviceInfo e o orçamento. @param w Destino. @param i Descrição. @param budget Bytes. */
void put_device_info(ByteWriter &w, const DeviceInfo &i, uint64_t budget);

/** @brief Lê o que ::roda::transport::put_device_info escreveu. As cadeias passam por ::roda::transport::sanitize_remote_text (D-060): o servidor não é confiável. @param r Origem. @param i Destino. @param budget Destino. */
void get_device_info(ByteReader &r, DeviceInfo &i, uint64_t &budget);

/** @brief Maior mensagem de erro que viaja na rede, em bytes (1024; valor de 1 a 65535). O remetente corta nisso e o receptor recusa o que passar (limite conferido antes de alocar). */
inline constexpr std::size_t kErrorMessageMaxBytes = 1024;

/** @brief Maior cadeia de descrição de dispositivo (`id`, `name`, `driver`...) que o cliente aceita do servidor, em bytes (4096; é o limite de leitura de ::roda::transport::ByteReader::str, então o filtro não trunca mais do que a leitura já recusava). */
inline constexpr std::size_t kDeviceTextMaxBytes = 4096;

/**
 * @brief Filtra um texto que veio da rede antes de virar mensagem de ::roda::Status ou campo de ::roda::DeviceInfo (D-059, D-060).
 * @details O servidor é quem o receptor não confia: o texto vai para `stderr`, logs e tabelas, onde bytes de controle (a sequência de
 * escape de um terminal, por exemplo) seriam executados pelo terminal do usuário. Só passa ASCII imprimível (0x20 a 0x7E); cada
 * sequência de outros bytes (controle, ESC, DEL, NUL, UTF-8) vira um único `?`. **Não confere o idioma**: português sem acento passa.
 * @param text O texto cru, de qualquer tamanho; vazio dá vazio.
 * @param max_bytes O maior resultado, em bytes (1 a 65535); o excedente é cortado. Padrão: ::roda::transport::kErrorMessageMaxBytes. 0 dá texto vazio.
 * @return O texto filtrado, com no máximo `max_bytes` bytes.
 */
std::string sanitize_remote_text(std::string_view text, std::size_t max_bytes = kErrorMessageMaxBytes);

/** @brief Conteúdo de uma resposta de erro. @param s O erro. @return Bytes (a mensagem cortada em ::roda::transport::kErrorMessageMaxBytes). */
std::vector<uint8_t> error_payload(const Status &s);

/**
 * @brief Converte o conteúdo de uma resposta de erro em Status.
 * @param payload Conteúdo. @param where Prefixo da mensagem ("remote 192.168.0.5:7700").
 * @return O erro (código desconhecido vira backend_error; malformado vira invalid_argument). O texto do servidor passa por
 *         ::roda::transport::sanitize_remote_text (D-059).
 */
Status parse_error(std::span<const uint8_t> payload, std::string_view where);

} // namespace roda::transport
