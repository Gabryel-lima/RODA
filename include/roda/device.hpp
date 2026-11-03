/**
 * @file device.hpp
 * @brief Contrato comum de dispositivo e buffer: o que todo backend oferece.
 * @details Um ::roda::Device é um acelerador (ou a CPU de referência) já aberto por um
 * backend. Ele cria ::roda::Buffer, copia dados entre o host e o buffer e executa as
 * operações básicas (hoje só ::roda::Device::saxpy). Todas as operações são
 * **síncronas**: quando a função volta, o trabalho terminou ou falhou.
 *
 * **Memória:** cada dispositivo tem um orçamento (::roda::Device::memory_budget). A
 * classe base confere o orçamento antes de pedir memória ao backend, então pedir além
 * dele dá ::roda::Errc::out_of_memory sem chegar ao driver. 8 GB + 6 GB nunca viram um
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

#include "roda/status.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>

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
    std::string driver;                /**< Nome e versão do driver ("radv Mesa 24.0.9"); vazio = desconhecido. */
    std::string api_version;           /**< Versão da API exposta ("1.3.275"); vazio quando não se aplica. */
    uint64_t device_local_bytes = 0;   /**< Memória própria do dispositivo, em bytes (maior heap local); 0 = desconhecido. */
    bool is_software = false;          /**< true se a "GPU" é emulada na CPU (lavapipe, llvmpipe). */
    uint32_t max_workgroup_size = 0;   /**< Máximo de invocações por grupo de trabalho; 0 = não se aplica. */
};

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

    /** @brief Tamanho, em bytes. @return Sempre maior que zero. */
    std::size_t size() const noexcept { return size_; }

    /** @brief Dispositivo dono. @return Nunca NULL enquanto o buffer existe. */
    Device *owner() const noexcept { return owner_; }

protected:
    /**
     * @brief Registra o buffer no dispositivo dono.
     * @param owner O dispositivo que reservou o orçamento; não pode ser NULL.
     * @param size Tamanho em bytes, já descontado do orçamento.
     */
    Buffer(Device *owner, std::size_t size) : owner_(owner), size_(size) {}

private:
    Device *owner_;    /**< Quem criou; o orçamento dele é devolvido no destrutor. */
    std::size_t size_; /**< Tamanho em bytes, > 0. */
};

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

    /** @brief Bytes reservados pelos buffers vivos. @return De 0 ao orçamento. */
    uint64_t memory_in_use() const noexcept;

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

private:
    friend class Buffer;

    /** @brief Devolve bytes ao orçamento (chamado pelo destrutor de ::roda::Buffer). @param bytes Tamanho do buffer. */
    void release_budget(std::size_t bytes) noexcept;

    DeviceInfo info_;              /**< Preenchido na construção; não muda depois. */
    mutable std::mutex budget_mutex_; /**< Protege budget_ e in_use_. */
    uint64_t budget_ = 0;          /**< Limite, em bytes; só diminui. */
    uint64_t in_use_ = 0;          /**< Soma dos tamanhos dos buffers vivos, em bytes. */
};

} // namespace roda
