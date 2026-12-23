/**
 * @file device.hpp
 * @brief Contrato comum de dispositivo e buffer: o que todo backend oferece.
 * @details Um ::roda::Device é um acelerador (ou a CPU de referência) já aberto por um
 * backend. Ele cria ::roda::Buffer, copia dados entre o host e o buffer e executa as
 * operações básicas (::roda::Device::saxpy, ::roda::Device::reduce_sum, ::roda::Device::gemm, ::roda::Device::dense). Todas as operações são
 * **síncronas**: quando a função volta, o trabalho terminou ou falhou.
 *
 * **Memória:** cada dispositivo tem um orçamento (::roda::Device::memory_budget). A
 * classe base confere o orçamento antes de pedir memória ao backend, então pedir além
 * dele dá ::roda::Errc::out_of_memory sem chegar ao driver. O que se desconta é o que o
 * driver alocou (::roda::Buffer::allocated_bytes), que pode ser maior que o pedido por
 * causa do alinhamento (D-031). 8 GB + 6 GB nunca viram um
 * bloco de 14 GB: cada buffer vive inteiro em um dispositivo.
 *
 * **Posse e ciclo de vida:** o ::roda::Buffer pertence a quem o criou (`unique_ptr`) e
 * tem de ser destruído antes do dispositivo que o criou. Passar a um dispositivo um
 * buffer de outro dá ::roda::Errc::invalid_argument.
 *
 * **Threads:** um mesmo dispositivo pode ser usado por várias threads; os backends
 * serializam as operações internamente.
 */
#pragma once

#include "roda/dtype.hpp"
#include "roda/status.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace roda {

class Device;

/** @brief Tipo físico do dispositivo, como o backend o declara. */
enum class DeviceType {
    cpu,            /**< Processador do host (backend de referência, ou um driver por software). */
    discrete_gpu,   /**< Placa dedicada com memória própria (RX 5700, RTX 4050). */
    integrated_gpu, /**< GPU que divide a memória com a CPU. */
    virtual_gpu,    /**< GPU de máquina virtual. */
    other,          /**< O backend não soube dizer. */
};

/** @brief Nome estável do tipo ("discrete_gpu"). @param type O tipo. @return Texto estático. */
std::string_view device_type_name(DeviceType type) noexcept;

/** @brief Tamanho máximo, em bytes, de ::roda::DeviceInfo::pci_address (o maior endereço, `ffff:ff:1f.7`, tem 12); a rede recusa mais que isto (D-054). */
inline constexpr std::size_t kPciAddressMaxBytes = 32;

/**
 * @brief O que se sabe de um dispositivo, preenchido pelo backend na descoberta.
 * @details Campo que o backend não conhece fica com o valor indicado no próprio campo,
 * nunca com um chute.
 */
struct DeviceInfo {
    std::string id;                    /**< Identificador para seleção explícita: "<backend>:<índice>" ("vulkan:0"). */
    std::string backend;               /**< Nome do backend ("cpu", "vulkan"). */
    std::string name;                  /**< Nome dado pelo driver ("AMD Radeon RX 5700 (RADV NAVI10)"). */
    DeviceType type = DeviceType::other; /**< Tipo físico. */
    uint32_t vendor_id = 0;            /**< ID PCI do fabricante (0x1002 AMD, 0x10DE NVIDIA); 0 = desconhecido. */
    uint32_t device_id = 0;            /**< ID PCI do modelo; 0 = desconhecido. */
    std::string pci_address;           /**< Endereço PCI `dddd:bb:ss.f` ("0000:03:00.0"), até ::roda::kPciAddressMaxBytes bytes; vazio = desconhecido (D-054). */
    std::string driver;                /**< Nome e versão do driver ("radv Mesa 24.0.9"); vazio = desconhecido. */
    std::string api_version;           /**< Versão da API exposta ("1.3.275"); vazio quando não se aplica. */
    uint64_t device_local_bytes = 0;   /**< Memória própria do dispositivo, em bytes (maior heap local); 0 = desconhecido. */
    bool is_software = false;          /**< true se a "GPU" é emulada na CPU (lavapipe, llvmpipe). */
    uint32_t max_workgroup_size = 0;   /**< Máximo de invocações por grupo de trabalho; 0 = não se aplica. */
    uint32_t subgroup_size = 0;        /**< Invocações por subgrupo (wave/warp: 32 ou 64 nas GPUs); 0 = desconhecido. */
    uint64_t max_allocation_bytes = 0; /**< Maior buffer que o driver aceita alocar, em bytes; 0 = sem limite conhecido. */
    uint64_t max_kernel_buffer_bytes = 0; /**< Maior buffer que um kernel enxerga inteiro (maxStorageBufferRange), em bytes; 0 = sem limite. */
    uint64_t free_bytes_at_probe = 0;  /**< Memória livre para este processo no momento do probe, em bytes; 0 = o driver não informa. */
    bool supports_fp64 = false;        /**< Kernels podem usar double. */
    bool supports_fp16 = false;        /**< Kernels podem usar meia precisão (float16). */
    bool supports_int8 = false;        /**< Kernels podem usar inteiros de 8 bits. */
    bool has_device_timer = false;     /**< ::roda::Device::last_device_time_ms mede no próprio dispositivo. */
    bool has_reduce_sum = false;       /**< ::roda::Device::reduce_sum está implementado; false = a chamada devolve not_supported. */
    bool has_gemm = false;             /**< ::roda::Device::gemm está implementado; false = a chamada devolve not_supported. */
    bool has_gemm_f16 = false;         /**< ::roda::Device::gemm com ::roda::DType::f16 está implementado (D-026); false = devolve not_supported. */
    bool has_gemm_bf16 = false;        /**< ::roda::Device::gemm com ::roda::DType::bf16 está implementado (D-026); false = devolve not_supported. */
    bool has_dense = false;            /**< ::roda::Device::dense (camada densa, D-034) está implementado; false = devolve not_supported. */
    bool has_dense_f16 = false;        /**< ::roda::Device::dense com ::roda::DType::f16 está implementado (D-066); false = devolve not_supported. Independe de `has_dense` e de `has_gemm_f16`. */
    bool has_dense_bf16 = false;       /**< ::roda::Device::dense com ::roda::DType::bf16 está implementado (D-066); false = devolve not_supported. Independe de `has_dense` e de `has_gemm_bf16`. */
};

/**
 * @brief Função aplicada a cada elemento do resultado de ::roda::Device::dense (D-034).
 * @details Os valores são fixos: vão no protocolo de rede (`MsgType::dense`) e não se reaproveitam.
 */
enum class Activation : uint8_t {
    none = 0, /**< Nenhuma: o resultado é a multiplicação mais o viés. */
    relu = 1, /**< `v < 0 ? 0 : v`: negativo vira 0, NaN continua NaN, -0 pode sair como -0. */
    sigmoid = 2, /**< `1 / (1 + exp(-v))` (D-076): de 0 a 1; NaN continua NaN; +inf dá 1 e -inf dá 0. Em meia precisão vale sobre a soma em float32, com um só arredondamento. */
    gelu = 3,    /**< GELU pela aproximação da tangente hiperbólica (D-076): `0,5 * v * (1 + tanh(sqrt(2/pi) * (v + 0,044715 * v^3)))`; NaN continua NaN; +inf dá +inf e -inf dá 0. */
};

/** @brief Diz se o byte é um ::roda::Activation conhecido. @param v Valor vindo de fora (rede, API em C). @return true de 0 a 3 (none, relu, sigmoid, gelu). */
constexpr bool activation_known(uint8_t v) noexcept { return v <= static_cast<uint8_t>(Activation::gelu); }

/** @brief Nome estável da ativação ("none", "relu", "sigmoid", "gelu"). @param act A ativação. @return Texto estático; "unknown" para valor fora da lista. */
std::string_view activation_name(Activation act) noexcept;

/**
 * @brief A ativação do contrato, em double (D-076): o que a CPU de referência usa e o que os outros backends reproduzem com a tolerância declarada.
 * @details `sigmoid` e `gelu` usam o expoente `t` com corte em ±88 (`t > 88` vale 0, `t < -88` vale 1 no sigmoide e `v` no GELU), o que dá os limites certos para ±inf e evita
 * estouro do `exp` em float32 nos shaders; NaN atravessa (as comparações são falsas e `exp(NaN)` é NaN). `none` e `relu` também estão aqui, por completude.
 * @param act A ativação (valor fora da lista devolve `v`). @param v O valor antes da ativação.
 * @return O valor depois da ativação.
 */
double activation_apply(Activation act, double v) noexcept;

/**
 * @brief Memória alocada em um dispositivo, com tamanho fixo em bytes.
 * @details Criado só por ::roda::Device::create_buffer. O destrutor da subclasse libera
 * a memória no driver; o desta base devolve o tamanho ao orçamento do dispositivo.
 * O conteúdo inicial é indefinido.
 */
class Buffer {
public:
    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;
    virtual ~Buffer();

    /** @brief Tamanho pedido, em bytes: o limite de leitura, escrita e das operações. @return Sempre maior que zero. */
    std::size_t size() const noexcept { return size_; }

    /**
     * @brief Bytes que o buffer ocupa de verdade no dispositivo: o que o orçamento desconta (D-031).
     * @return Sempre maior ou igual a ::roda::Buffer::size; maior quando o driver arredonda a alocação ao alinhamento dele.
     */
    std::size_t allocated_bytes() const noexcept { return allocated_; }

    /** @brief Dispositivo dono. @return Nunca NULL enquanto o buffer existe. */
    Device *owner() const noexcept { return owner_; }

    /**
     * @brief Diz se o buffer deixou de existir no dispositivo (D-074): o dispositivo remoto reconectou e os handles da sessão anterior morreram.
     * @details Quem guarda buffers entre chamadas (::roda::ResidentMatrix, ::roda::ResidentModel) confere isto antes de usar e, se for true, solta o buffer e envia de novo.
     * Usá-lo mesmo assim dá `device_lost` (o pedido nem sai). Nunca muda de true para false.
     * @return true se o buffer não vale mais; o padrão é false (só o dispositivo remoto pode perder um buffer sem perder o processo).
     */
    virtual bool lost() const noexcept { return false; }

protected:
    /**
     * @brief Registra o buffer no dispositivo dono.
     * @param owner O dispositivo que reservou o orçamento; não pode ser NULL.
     * @param size Tamanho em bytes, já descontado do orçamento.
     */
    Buffer(Device *owner, std::size_t size) : owner_(owner), size_(size), allocated_(size) {}

    /**
     * @brief Informa quanto o driver alocou para este buffer; só vale dentro de `do_create_buffer` do backend.
     * @details ::roda::Device::create_buffer lê o valor na volta e desconta a diferença do orçamento. Chamar depois
     * disso desalinharia o orçamento.
     * @param bytes Tamanho real da alocação, em bytes; menor que ::roda::Buffer::size é ignorado (fica o pedido).
     */
    void set_allocated_bytes(std::size_t bytes) noexcept {
        if (bytes > size_)
            allocated_ = bytes;
    }

private:
    friend class Device;

    Device *owner_;         /**< Quem criou; o orçamento dele é devolvido no destrutor. */
    std::size_t size_;      /**< Tamanho pedido em bytes, > 0. */
    std::size_t allocated_; /**< Bytes descontados do orçamento, >= size_; o destrutor devolve este valor. */
};

/** @brief Maior m*n*k (multiplicações-somas) que ::roda::Device::gemm aceita: ~1 bilhão, da ordem de segundos na CPU de referência. É um limite de segurança (um servidor remoto executa a conta) e de escopo ("GEMM pequeno"). */
inline constexpr uint64_t kMaxGemmMacs = uint64_t{1} << 30;

/**
 * @brief Um dispositivo aberto. Subclasses: um por backend.
 * @details As funções públicas não virtuais validam os argumentos (tamanhos, limites,
 * dono do buffer, orçamento) e só então chamam a versão `do_*` do backend. Assim todo
 * backend erra do mesmo jeito para o mesmo erro do chamador.
 */
class Device {
public:
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;
    virtual ~Device() = default;

    /** @brief O que o backend descobriu. @return Referência estável enquanto o dispositivo existe. */
    const DeviceInfo &info() const noexcept { return info_; }

    /** @brief Orçamento de memória para buffers, em bytes. @return Limite atual. */
    uint64_t memory_budget() const noexcept;

    /** @brief Bytes reservados pelos buffers vivos: a soma de ::roda::Buffer::allocated_bytes. @return De 0 ao orçamento. */
    uint64_t memory_in_use() const noexcept;

    /** @brief Maior ::roda::Device::memory_in_use desde a criação, em bytes. @return Pico. */
    uint64_t memory_peak() const noexcept;

    /**
     * @brief Reduz o orçamento (para testes ou para deixar folga a outro programa).
     * @param bytes Novo limite; maior que o atual é ignorado (só se pode diminuir),
     *        menor que o já em uso é aceito e só barra alocações novas.
     */
    void limit_memory_budget(uint64_t bytes) noexcept;

    /**
     * @brief Cria um buffer.
     * @param bytes Tamanho em bytes; 0 dá ::roda::Errc::invalid_argument.
     * @return O buffer, ou ::roda::Errc::out_of_memory se passaria do orçamento ou o
     *         driver recusou.
     */
    Result<std::unique_ptr<Buffer>> create_buffer(std::size_t bytes);

    /**
     * @brief Copia do host para o buffer.
     * @param dst Buffer deste dispositivo.
     * @param offset Início no buffer, em bytes.
     * @param src Dados; vazio não faz nada e é sucesso.
     * @return ::roda::Errc::invalid_argument se o buffer é de outro dispositivo ou se
     *         `offset + src.size()` passa do tamanho.
     */
    Status write(Buffer &dst, std::size_t offset, std::span<const std::byte> src);

    /**
     * @brief Copia do buffer para o host.
     * @param src Buffer deste dispositivo.
     * @param offset Início no buffer, em bytes.
     * @param dst Destino; vazio não faz nada e é sucesso.
     * @return Os mesmos erros de ::roda::Device::write.
     */
    Status read(const Buffer &src, std::size_t offset, std::span<std::byte> dst);

    /**
     * @brief y[i] = a * x[i] + y[i] para i em [0, n), em float de 32 bits.
     * @param a Escalar.
     * @param x Buffer deste dispositivo com pelo menos n floats.
     * @param y Buffer deste dispositivo com pelo menos n floats; recebe o resultado.
     *        Pode ser o mesmo buffer de x.
     * @param n Quantidade de elementos; 0 não faz nada e é sucesso.
     * @return ::roda::Errc::invalid_argument para buffer pequeno ou de outro dispositivo.
     * @details O resultado pode diferir do de referência por arredondamento (a GPU pode
     *          fundir a multiplicação e a soma num FMA): compare com tolerância.
     */
    Status saxpy(float a, const Buffer &x, Buffer &y, std::size_t n);

    /**
     * @brief Soma n floats de `x` e grava o resultado como um float em `out[0]`.
     * @param x Buffer deste dispositivo com pelo menos n floats.
     * @param n Quantidade de elementos; 0 grava 0.0f (soma vazia).
     * @param out Buffer deste dispositivo com pelo menos 1 float; recebe a soma. Pode ser o mesmo buffer de `x`
     *        (a soma é lida inteira antes de gravar).
     * @return ::roda::Errc::invalid_argument para buffer pequeno ou de outro dispositivo;
     *         ::roda::Errc::not_supported se o backend ainda não implementa a operação (o motivo vem na mensagem).
     * @details A ordem de soma **não é especificada**: dispositivos diferentes arredondam diferente. Compare
     *          com tolerância relativa à soma dos módulos (`sum(|x|)`), não ao resultado: cancelamentos tornam
     *          o resultado pequeno e o erro absoluto não.
     */
    Status reduce_sum(const Buffer &x, std::size_t n, Buffer &out);

    /**
     * @brief Multiplicação de matrizes em float de 32 bits, linha por linha: C(m x n) = A(m x k) * B(k x n).
     * @param m Linhas de A e C. @param n Colunas de B e C. @param k Colunas de A e linhas de B.
     * @param a Buffer com pelo menos m*k floats. @param b Buffer com pelo menos k*n floats.
     * @param c Buffer com pelo menos m*n floats; é **sobrescrito** (não acumula). Não pode ser o mesmo buffer
     *        de `a` nem de `b`.
     * @return ::roda::Errc::invalid_argument para buffer pequeno, de outro dispositivo, igual a `a`/`b` ou
     *         produto de dimensões que estoura; ::roda::Errc::not_supported se m*n*k passa de
     *         ::roda::kMaxGemmMacs (a operação é para matrizes pequenas) ou se o backend ainda não a implementa.
     *         m ou n zero não faz nada; k zero zera C.
     * @details O resultado pode diferir do de referência por arredondamento (ordem de soma, FMA): compare
     *          com tolerância relativa a `sum_k |a_ik * b_kj|` de cada elemento.
     */
    Status gemm(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, Buffer &c);

    /**
     * @brief Multiplicação de matrizes em meia precisão (D-026): como ::roda::Device::gemm, com os elementos em 2 bytes.
     * @param dtype ::roda::DType::f32 (o mesmo que a sobrecarga sem tipo), ::roda::DType::f16 ou ::roda::DType::bf16.
     *        A, B e C têm este tipo. Valor fora da lista é ::roda::Errc::invalid_argument.
     * @param m Linhas de A e C. @param n Colunas de B e C. @param k Colunas de A e linhas de B.
     * @param a Buffer com pelo menos m*k elementos do tipo. @param b Buffer com pelo menos k*n. @param c Buffer com
     *        pelo menos m*n; é **sobrescrito**. Não pode ser o mesmo buffer de `a` nem de `b`.
     * @return Os erros de ::roda::Device::gemm (os tamanhos são em bytes do tipo), e ::roda::Errc::not_supported se o
     *         dispositivo não anuncia o tipo (::roda::DeviceInfo::has_gemm_f16 / `has_gemm_bf16`).
     * @details Cada produto e a soma são feitos em float32; só o resultado é arredondado ao tipo (ao mais próximo, empate
     *          no par). Compare com tolerância de 1 ulp do tipo mais a relativa a `sum_k |a_ik * b_kj|`: o arredondamento
     *          final de um driver pode ser para zero. m ou n zero não faz nada; k zero zera C.
     */
    Status gemm(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, Buffer &c);

    /**
     * @brief Camada densa em float de 32 bits (D-034): C(m x n) = act(A(m x k) * B(k x n) + bias), por linhas.
     * @details O viés tem n elementos e é somado a **cada linha** de C; a ativação é aplicada por último, elemento a
     *          elemento. Com `bias` NULL e ::roda::Activation::none o resultado é o de ::roda::Device::gemm. Serve para a
     *          ativação de uma camada ficar no dispositivo e alimentar a seguinte sem passar pelo host.
     *          **Sigmoide e GELU (D-076)** valem sobre a soma e seguem ::roda::activation_apply; `exp` e a divisão têm a precisão do driver, então compare com
     *          tolerância (`4e-6 * (1 + |esperado|)` em float32 foi a usada nos testes); a CPU de referência calcula em double.
     * @param m Linhas de A e C (o lote). @param n Colunas de B e C (a largura de saída). @param k Colunas de A e linhas de B
     *        (a largura de entrada); **0 é ::roda::Errc::invalid_argument** (no gemm ele zera C; uma camada sem entradas não tem uso).
     * @param a Buffer com pelo menos m*k floats (as ativações de entrada). @param b Buffer com pelo menos k*n floats (os pesos).
     * @param bias Buffer com pelo menos n floats, ou NULL para não somar viés. Pode ser o mesmo buffer de `a` ou de `b`.
     * @param act Ativação; valor fora de ::roda::Activation é ::roda::Errc::invalid_argument.
     * @param c Buffer com pelo menos m*n floats; é **sobrescrito**. Não pode ser o mesmo buffer de `a`, de `b` nem de `bias`.
     * @return ::roda::Errc::invalid_argument para buffer pequeno, de outro dispositivo, `c` igual a uma entrada, k zero,
     *         ativação desconhecida ou produto de dimensões que estoura; ::roda::Errc::not_supported se o dispositivo não
     *         anuncia a operação (::roda::DeviceInfo::has_dense) ou se m*n*k passa de ::roda::kMaxGemmMacs. m ou n zero não
     *         faz nada e é sucesso.
     * @details Arredondamento: como no gemm, compare com tolerância relativa a `sum_k |a_ik * b_kj| + |bias_j|`. Um valor
     *          cujo sinal depende do arredondamento pode sair 0 num dispositivo e um positivo minúsculo em outro; a
     *          diferença continua dentro da tolerância.
     */
    Status dense(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, const Buffer *bias,
                 Activation act, Buffer &c);

    /**
     * @brief Camada densa em qualquer tipo de dado (D-066): como ::roda::Device::dense, com A, B, **o viés** e C do mesmo tipo.
     * @param dtype ::roda::DType::f32 (o mesmo que a sobrecarga sem tipo), ::roda::DType::f16 ou ::roda::DType::bf16. Valor fora da lista é ::roda::Errc::invalid_argument.
     * @param m Linhas de A e C. @param n Colunas de B e C. @param k Colunas de A e linhas de B; **0 é ::roda::Errc::invalid_argument**.
     * @param a Buffer com pelo menos m*k elementos do tipo. @param b Buffer com pelo menos k*n. @param bias Buffer com pelo menos n elementos **do tipo**, ou NULL.
     * @param act Ativação. @param c Buffer com pelo menos m*n elementos; é **sobrescrito**; distinto de `a`, `b` e `bias`.
     * @return Os erros de ::roda::Device::dense (os tamanhos são em bytes do tipo) e ::roda::Errc::not_supported se o dispositivo não anuncia o tipo
     *         (::roda::DeviceInfo::has_dense_f16 / `has_dense_bf16`; o f32 usa `has_dense`).
     * @details Cada produto, a soma e o viés são feitos antes de **um único arredondamento ao tipo** (ao mais próximo, empate no par); a ReLU vem **depois** do
     *          arredondamento (`v < 0 ? 0 : v`: NaN continua NaN); sigmoide e GELU (D-076) valem sobre a soma, **antes** do arredondamento, que continua único. Compare com tolerância de 1 ulp do tipo mais a relativa a `sum_k |a_ik * b_kj| + |bias_j|`: o
     *          arredondamento final de um driver pode ser para zero. m ou n zero não faz nada e é sucesso.
     */
    Status dense(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, const Buffer *bias,
                 Activation act, Buffer &c);

    /**
     * @brief Copia bytes entre dois buffers **deste** dispositivo, sem passar pelo host.
     * @param src Origem. @param src_offset Início na origem, em bytes.
     * @param dst Destino. @param dst_offset Início no destino, em bytes.
     * @param bytes Quantidade; 0 não faz nada e é sucesso.
     * @return ::roda::Errc::invalid_argument se algum buffer é de outro dispositivo, se um
     *         intervalo passa do buffer ou se origem e destino se sobrepõem no mesmo buffer.
     *         Entre dispositivos, use ::roda::transfer (`roda/transfer.hpp`).
     */
    Status copy(const Buffer &src, std::size_t src_offset, Buffer &dst, std::size_t dst_offset, std::size_t bytes);

    /**
     * @brief Preenche um intervalo com um padrão de 32 bits repetido.
     * @param dst Buffer deste dispositivo.
     * @param offset Início, em bytes; múltiplo de 4.
     * @param bytes Tamanho, em bytes; múltiplo de 4; 0 não faz nada.
     * @param pattern Palavra repetida (0 zera; 0x3f800000 enche de 1.0f).
     * @return ::roda::Errc::invalid_argument para intervalo fora do buffer ou não alinhado a 4.
     */
    Status fill(Buffer &dst, std::size_t offset, std::size_t bytes, uint32_t pattern);

    /**
     * @brief Tempo da última operação (escrita, leitura, cópia, preenchimento ou kernel), medido
     *        no próprio dispositivo, em milissegundos.
     * @return O tempo, ou vazio se o dispositivo não tem relógio próprio
     *         (::roda::DeviceInfo::has_device_timer) ou se a última operação não passou por ele
     *         (cópia de buffer mapeado é `memcpy` no host).
     * @details Diferença para o tempo medido no host: o host soma a gravação, a submissão e a
     *          espera. Com várias threads no mesmo dispositivo, "a última" é a de qualquer uma.
     */
    std::optional<double> last_device_time_ms() const;

    /**
     * @brief Depois de um ::roda::Errc::device_lost ou timeout, vale esperar este dispositivo voltar em vez de o tirar de vez do runtime? (D-022)
     * @return true se ::roda::Device::try_recover pode trazê-lo de volta (a reconexão de um dispositivo remoto com janela, `RemoteConfig::reconnect_window_ms`); o padrão é false.
     */
    virtual bool recoverable() const noexcept { return false; }

    /**
     * @brief Tenta trazer o dispositivo de volta depois de uma queda; **pode bloquear** (a reconexão espera até o fim da janela).
     * @details Os buffers de antes **não valem** depois: o que vivia só no dispositivo (os pesos residentes) se perdeu, e usá-los dá ::roda::Errc::device_lost.
     * @return ok se voltou; o erro (a janela acabou) se não. O padrão devolve ::roda::Errc::not_supported.
     */
    virtual Status try_recover() { return Status(Errc::not_supported, "this device cannot recover"); }

protected:
    /**
     * @brief Guarda a descrição e o orçamento inicial.
     * @param info O que o backend descobriu.
     * @param budget_bytes Orçamento inicial, em bytes.
     */
    Device(DeviceInfo info, uint64_t budget_bytes);

    /** @brief Aloca no backend; tamanho já validado e já descontado do orçamento. @param bytes > 0. @return O buffer ou o erro do driver. */
    virtual Result<std::unique_ptr<Buffer>> do_create_buffer(std::size_t bytes) = 0;
    /** @brief Cópia host→buffer; argumentos já validados e `src` não vazio. @param dst Buffer. @param offset Bytes. @param src Dados. @return Erro do driver, se houver. */
    virtual Status do_write(Buffer &dst, std::size_t offset, std::span<const std::byte> src) = 0;
    /** @brief Cópia buffer→host; argumentos já validados e `dst` não vazio. @param src Buffer. @param offset Bytes. @param dst Destino. @return Erro do driver, se houver. */
    virtual Status do_read(const Buffer &src, std::size_t offset, std::span<std::byte> dst) = 0;
    /** @brief SAXPY; argumentos já validados e n > 0. @param a Escalar. @param x Entrada. @param y Entrada e saída. @param n Elementos. @return Erro do driver, se houver. */
    virtual Status do_saxpy(float a, const Buffer &x, Buffer &y, std::size_t n) = 0;
    /** @brief Soma; argumentos já validados e n > 0. O padrão devolve ::roda::Errc::not_supported (o backend não a implementa). @param x Entrada. @param n Elementos. @param out Recebe a soma em out[0]. @return Erro do driver, se houver. */
    virtual Status do_reduce_sum(const Buffer &x, std::size_t n, Buffer &out);
    /** @brief GEMM; argumentos já validados, m, n e k > 0, m*n*k <= ::roda::kMaxGemmMacs e c distinto de a e b. O padrão devolve ::roda::Errc::not_supported. @param m Linhas. @param n Colunas. @param k Dimensão interna. @param a A. @param b B. @param c Recebe C. @return Erro do driver, se houver. */
    virtual Status do_gemm(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, Buffer &c);
    /** @brief GEMM em meia precisão (D-026); argumentos já validados (tamanhos em bytes do tipo), `dtype` é f16 ou bf16 e o dispositivo anuncia o tipo, m, n e k > 0, m*n*k <= ::roda::kMaxGemmMacs, c distinto de a e b. O padrão devolve ::roda::Errc::not_supported. @param dtype f16 ou bf16. @param m Linhas. @param n Colunas. @param k Dimensão interna. @param a A. @param b B. @param c Recebe C. @return Erro do driver, se houver. */
    virtual Status do_gemm_dtype(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, Buffer &c);
    /** @brief Camada densa (D-034); argumentos já validados, o dispositivo anuncia ::roda::DeviceInfo::has_dense, m, n e k > 0, m*n*k <= ::roda::kMaxGemmMacs, `act` conhecida e c distinto de a, b e bias. O padrão devolve ::roda::Errc::not_supported. @param m Linhas. @param n Colunas. @param k Dimensão interna. @param a A. @param b B. @param bias n floats, ou NULL = sem viés. @param act Ativação. @param c Recebe C. @return Erro do driver, se houver. */
    virtual Status do_dense(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, const Buffer *bias,
                            Activation act, Buffer &c);
    /** @brief Camada densa em meia precisão (D-066); argumentos já validados (tamanhos em bytes do tipo), `dtype` é f16 ou bf16 e o dispositivo anuncia o tipo, m, n e k > 0, m*n*k <= ::roda::kMaxGemmMacs, `act` conhecida e c distinto de a, b e bias. O padrão devolve ::roda::Errc::not_supported. @param dtype f16 ou bf16. @param m Linhas. @param n Colunas. @param k Dimensão interna. @param a A. @param b B. @param bias Viés (n elementos do tipo) ou NULL. @param act Ativação. @param c Saída. @return Erro do driver, se houver. */
    virtual Status do_dense_dtype(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b,
                                  const Buffer *bias, Activation act, Buffer &c);
    /** @brief Cópia no dispositivo; argumentos já validados, bytes > 0, sem sobreposição. @param src Origem. @param src_offset Bytes. @param dst Destino. @param dst_offset Bytes. @param bytes Tamanho. @return Erro do driver, se houver. */
    virtual Status do_copy(const Buffer &src, std::size_t src_offset, Buffer &dst, std::size_t dst_offset,
                           std::size_t bytes) = 0;
    /** @brief Preenchimento; argumentos já validados e alinhados a 4, bytes > 0. @param dst Buffer. @param offset Bytes. @param bytes Tamanho. @param pattern Palavra. @return Erro do driver, se houver. */
    virtual Status do_fill(Buffer &dst, std::size_t offset, std::size_t bytes, uint32_t pattern) = 0;

    /**
     * @brief Registra o tempo medido no dispositivo pela operação que acabou (para o backend).
     * @param ms Milissegundos; vazio = a operação não foi medida.
     */
    void set_last_device_time(std::optional<double> ms) noexcept;

private:
    friend class Buffer;

    /** @brief Devolve bytes ao orçamento (chamado pelo destrutor de ::roda::Buffer). @param bytes O que o buffer tinha reservado (::roda::Buffer::allocated_bytes). */
    void release_budget(std::size_t bytes) noexcept;

    DeviceInfo info_;              /**< Preenchido na construção; não muda depois. */
    mutable std::mutex budget_mutex_; /**< Protege budget_ e in_use_. */
    uint64_t budget_ = 0;          /**< Limite, em bytes; só diminui. */
    uint64_t in_use_ = 0;          /**< Soma do que foi alocado para os buffers vivos (::roda::Buffer::allocated_bytes), em bytes. */
    uint64_t peak_ = 0;            /**< Maior in_use_ já visto, em bytes. */
    std::optional<double> last_device_ms_; /**< Escrito pelo backend ao fim de cada operação; protegido por budget_mutex_. */
};

} // namespace roda
