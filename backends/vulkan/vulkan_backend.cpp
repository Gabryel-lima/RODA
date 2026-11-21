/**
 * @file vulkan_backend.cpp
 * @brief Backend Vulkan: descoberta, buffers e SAXPY por compute shader.
 * @details **Por que carregar o loader na hora (`dlopen` no Linux, `LoadLibrary` no Windows; ver vk_dynlib.hpp) em vez de ligar contra ele:** o
 * binário do RODA abre em qualquer máquina, com ou sem Vulkan; sem o loader, o backend
 * responde ::roda::Errc::unavailable com o motivo, em vez de o programa nem iniciar.
 * Na compilação só os cabeçalhos são necessários (`VK_NO_PROTOTYPES`).
 *
 * **Memória:** cada buffer fica num tipo de memória `DEVICE_LOCAL` (a VRAM numa placa
 * dedicada). Se esse tipo também é visível ao host e coerente (GPU integrada, driver por
 * software, Resizable BAR), o buffer fica mapeado e as cópias são `memcpy`; senão, cada
 * cópia passa por um buffer intermediário ("staging") no host e um `vkCmdCopyBuffer`.
 * `RODA_VULKAN_FORCE_STAGING=1` força o segundo caminho (para testá-lo num driver que
 * teria o primeiro).
 *
 * **Sincronia:** cada operação grava um command buffer, submete e espera a fence com
 * prazo (::roda::kFenceTimeoutNs). Todo command buffer começa com uma barreira global de
 * memória (o que a operação anterior escreveu fica visível) e termina com outra para o
 * host e para cópias. Simples e correto; não é o mais rápido (sem sobreposição de cópia
 * e computação), e isso fica para a Fase 3.
 *
 * **Falhas:** `VK_ERROR_DEVICE_LOST` ou prazo estourado marcam o dispositivo como
 * quebrado: daí em diante toda operação devolve o mesmo erro, sem tocar no driver.
 * Nada é reiniciado sozinho (regra de recuperação do plano: registrar e cancelar).
 *
 * Variáveis de ambiente: `RODA_VULKAN_LIBRARY` (caminho do loader; padrão
 * `libvulkan.so.1` no Linux, `vulkan-1.dll` em `System32` no Windows), `RODA_VULKAN_FORCE_STAGING`, `RODA_VULKAN_WINDOW_BYTES` (janela menor
 * do saxpy, para testar a divisão com buffers pequenos) e `RODA_VULKAN_ASSUME_WRITE_COMBINED` (trata o
 * mapeamento dos buffers como memória sem cache de CPU, para exercitar num driver qualquer o caminho de
 * leitura do RADV: escrita pelo mapeamento, leitura por intermediário com cache; D-031).
 */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "roda/backend.hpp"
#include "roda/log.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>
#include <functional>
#include <mutex>
#include <numeric>
#include <string>

#include "vk_dynlib.hpp"

#if !defined(VK_API_VERSION_1_2)
#error "Cabeçalhos do Vulkan 1.2 ou mais novos são necessários (VkPhysicalDeviceDriverProperties)"
#endif

namespace roda {
namespace {

/** @brief SPIR-V do `shaders/saxpy.comp`, gerado por `make shaders`. */
const uint32_t kSaxpySpirv[] = {
#include "saxpy.spv.inc"
};

/** @brief SPIR-V do `shaders/gemm.comp`, gerado por `make shaders`. */
const uint32_t kGemmSpirv[] = {
#include "gemm.spv.inc"
};

/** @brief SPIR-V do `shaders/gemm_half.comp` (fp16 e bf16, D-026), gerado por `make shaders`. */
const uint32_t kGemmHalfSpirv[] = {
#include "gemm_half.spv.inc"
};

/** @brief SPIR-V do `shaders/dense_half.comp` (camada densa em fp16 e bf16, D-066), gerado por `make shaders`. */
const uint32_t kDenseHalfSpirv[] = {
#include "dense_half.spv.inc"
};

/** @brief SPIR-V do `shaders/reduce.comp`, gerado por `make shaders`. */
const uint32_t kReduceSpirv[] = {
#include "reduce.spv.inc"
};

/** @brief SPIR-V do `shaders/dense.comp` (camada densa, D-034), gerado por `make shaders`. */
const uint32_t kDenseSpirv[] = {
#include "dense.spv.inc"
};

/** @brief Bit de `DenseParams::flags` que manda somar o viés; tem de bater com `FLAG_BIAS` do `dense.comp`. */
constexpr uint32_t kDenseFlagBias = 1u << 0;

/** @brief Posição (a partir do bit 1, dois bits: valores 0 a 3) do código da ativação em `flags`: o valor de ::roda::Activation, que é o que os shaders leem (D-076). A ReLU (1) continua no bit 1. */
constexpr uint32_t kDenseActShift = 1;

/** @brief Push constants da camada densa; mesma ordem e tamanho do bloco `Params` do `dense.comp` (20 bytes). */
struct DenseParams {
    uint32_t m;     /**< Linhas de A e C. */
    uint32_t n;     /**< Colunas de B e C. */
    uint32_t k;     /**< Dimensão interna. */
    uint32_t base;  /**< Primeiro elemento de C deste despacho. */
    uint32_t flags; /**< ::roda::kDenseFlagBias mais o código da ativação em ::roda::kDenseActShift (2 bits); os outros bits são zero. */
};

/** @brief Push constants do gemm de meia precisão; mesma ordem e tamanho do bloco `Params` do `gemm_half.comp` (20 bytes). */
struct GemmHalfParams {
    uint32_t m;     /**< Linhas de A e C. */
    uint32_t n;     /**< Colunas de B e C. */
    uint32_t k;     /**< Dimensão interna. */
    uint32_t base;  /**< Primeiro PAR de elementos de C (uma palavra de 32 bits) deste despacho. */
    uint32_t dtype; /**< 1 = fp16, 2 = bf16 (os valores de ::roda::DType). */
};

/** @brief Push constants da camada densa em meia precisão; mesma ordem e tamanho do bloco `Params` do `dense_half.comp` (24 bytes). Os bits de `flags` são os de ::roda::kDenseFlagBias e ::roda::kDenseActShift. */
struct DenseHalfParams {
    uint32_t m;     /**< Linhas de A e C. */
    uint32_t n;     /**< Colunas de B e C. */
    uint32_t k;     /**< Dimensão interna. */
    uint32_t base;  /**< Primeiro PAR de elementos de C (uma palavra de 32 bits) deste despacho. */
    uint32_t dtype; /**< 1 = fp16, 2 = bf16 (os valores de ::roda::DType). */
    uint32_t flags; /**< ::roda::kDenseFlagBias mais o código da ativação em ::roda::kDenseActShift (2 bits); os outros bits são zero. */
};

/** @brief Invocações por grupo do gemm, da camada densa e do reduce; tem de bater com `local_size_x` desses shaders. */
constexpr uint32_t kKernelLocalSize = 64;

/** @brief Elementos somados por invocação num passo do reduce; tem de bater com `CHUNK` do `reduce.comp`. */
constexpr uint64_t kReduceChunk = 64;

/** @brief Multiplicações-somas por submissão do gemm (2^27): fatia o trabalho para cada espera de fence ficar bem abaixo de ::roda::kFenceTimeoutNs mesmo num driver por software. Faixa útil: 2^20 a 2^30. */
constexpr uint64_t kGemmMacsPerSubmit = uint64_t{1} << 27;

/** @brief Invocações por grupo do saxpy; tem de bater com `local_size_x` do `saxpy.comp`. */
constexpr uint32_t kSaxpyLocalSize = 64;

/** @brief Prazo de cada operação na GPU, em nanossegundos (10 s); passou disso, ::roda::Errc::timeout. */
constexpr uint64_t kFenceTimeoutNs = 10ull * 1000 * 1000 * 1000;

/** @brief Fração do maior heap `DEVICE_LOCAL` usada como orçamento (0 a 1); o resto fica para o driver e a tela. */
constexpr double kVkBudgetFraction = 0.9;

/** @brief Push constants do saxpy; mesma ordem e tamanho do bloco `Params` do shader (12 bytes). */
struct SaxpyParams {
    float a;       /**< Escalar. */
    uint32_t n;    /**< Total de elementos. */
    uint32_t base; /**< Primeiro elemento deste despacho. */
};

/** @brief Push constants do gemm; mesma ordem e tamanho do bloco `Params` do `gemm.comp` (16 bytes). */
struct GemmParams {
    uint32_t m;    /**< Linhas de A e C. */
    uint32_t n;    /**< Colunas de B e C. */
    uint32_t k;    /**< Dimensão interna. */
    uint32_t base; /**< Primeiro elemento de C deste despacho. */
};

/** @brief Push constants do reduce; mesma ordem e tamanho do bloco `Params` do `reduce.comp` (12 bytes). */
struct ReduceParams {
    uint32_t n;       /**< Elementos visíveis na entrada desta janela. */
    uint32_t base;    /**< Primeiro pedaço deste despacho. */
    uint32_t out_off; /**< Posição, na saída, do pedaço 0 desta janela. */
};

/**
 * @brief Nome do VkResult para mensagens.
 * @param r O código.
 * @return Texto estático; código desconhecido vira "VkResult(<n>)" num buffer estático por thread.
 */
const char *vk_result_name(VkResult r) {
    switch (r) {
#define RODA_VK_CASE(x) \
    case x: return #x;
        RODA_VK_CASE(VK_SUCCESS)
        RODA_VK_CASE(VK_NOT_READY)
        RODA_VK_CASE(VK_TIMEOUT)
        RODA_VK_CASE(VK_INCOMPLETE)
        RODA_VK_CASE(VK_ERROR_OUT_OF_HOST_MEMORY)
        RODA_VK_CASE(VK_ERROR_OUT_OF_DEVICE_MEMORY)
        RODA_VK_CASE(VK_ERROR_INITIALIZATION_FAILED)
        RODA_VK_CASE(VK_ERROR_DEVICE_LOST)
        RODA_VK_CASE(VK_ERROR_MEMORY_MAP_FAILED)
        RODA_VK_CASE(VK_ERROR_LAYER_NOT_PRESENT)
        RODA_VK_CASE(VK_ERROR_EXTENSION_NOT_PRESENT)
        RODA_VK_CASE(VK_ERROR_FEATURE_NOT_PRESENT)
        RODA_VK_CASE(VK_ERROR_INCOMPATIBLE_DRIVER)
        RODA_VK_CASE(VK_ERROR_TOO_MANY_OBJECTS)
        RODA_VK_CASE(VK_ERROR_FORMAT_NOT_SUPPORTED)
        RODA_VK_CASE(VK_ERROR_FRAGMENTED_POOL)
        RODA_VK_CASE(VK_ERROR_OUT_OF_POOL_MEMORY)
#undef RODA_VK_CASE
    default: break;
    }
    thread_local char buf[32];
    std::snprintf(buf, sizeof buf, "VkResult(%d)", static_cast<int>(r));
    return buf;
}

/**
 * @brief Converte um VkResult de erro em ::roda::Status.
 * @param r O código devolvido.
 * @param what Qual chamada falhou ("vkAllocateMemory").
 * @return ok para VK_SUCCESS; senão o ::roda::Errc mais próximo, com o nome original na mensagem.
 */
Status vk_status(VkResult r, std::string_view what) {
    if (r == VK_SUCCESS)
        return Status::ok();
    Errc e = Errc::backend_error;
    switch (r) {
    case VK_ERROR_OUT_OF_HOST_MEMORY:
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: e = Errc::out_of_memory; break;
    case VK_ERROR_DEVICE_LOST: e = Errc::device_lost; break;
    case VK_TIMEOUT: e = Errc::timeout; break;
    case VK_ERROR_INITIALIZATION_FAILED:
    case VK_ERROR_INCOMPATIBLE_DRIVER: e = Errc::unavailable; break;
    case VK_ERROR_FEATURE_NOT_PRESENT:
    case VK_ERROR_EXTENSION_NOT_PRESENT: e = Errc::not_supported; break;
    default: break;
    }
    return Status(e, std::format("{}: {}", what, vk_result_name(r)));
}

/** @brief "1.3.275" a partir de uma versão empacotada do Vulkan. @param v Versão. @return Texto. */
std::string vk_version_string(uint32_t v) {
    return std::format("{}.{}.{}", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
}

/** @brief Diz se a variável de ambiente está ligada ("1", "true", "yes"). @param name Nome. @return true se ligada. */
bool env_flag(const char *name) {
    const char *v = std::getenv(name);
    return v && (std::strcmp(v, "1") == 0 || std::strcmp(v, "true") == 0 || std::strcmp(v, "yes") == 0);
}

/* ---- Tabelas de funções: X-macros com o nome de cada função carregada ---- */

/** @brief Funções de instância usadas pelo backend; as quatro últimas são opcionais (Vulkan 1.1+ ou extensão) e podem ficar NULL. */
#define RODA_VK_INSTANCE_FNS(X)                                                                                  \
    X(vkDestroyInstance)                                                                                         \
    X(vkEnumeratePhysicalDevices)                                                                                \
    X(vkGetPhysicalDeviceProperties)                                                                             \
    X(vkGetPhysicalDeviceProperties2)                                                                            \
    X(vkGetPhysicalDeviceMemoryProperties)                                                                       \
    X(vkGetPhysicalDeviceQueueFamilyProperties)                                                                  \
    X(vkCreateDevice)                                                                                            \
    X(vkGetDeviceProcAddr)                                                                                       \
    X(vkGetPhysicalDeviceFeatures)                                                                               \
    X(vkGetPhysicalDeviceFeatures2)                                                                              \
    X(vkGetPhysicalDeviceMemoryProperties2)                                                                      \
    X(vkEnumerateDeviceExtensionProperties)

/** @brief Funções de dispositivo usadas pelo backend. */
#define RODA_VK_DEVICE_FNS(X)                                                                                    \
    X(vkDestroyDevice)                                                                                           \
    X(vkDeviceWaitIdle)                                                                                          \
    X(vkGetDeviceQueue)                                                                                          \
    X(vkCreateBuffer)                                                                                            \
    X(vkDestroyBuffer)                                                                                           \
    X(vkGetBufferMemoryRequirements)                                                                             \
    X(vkAllocateMemory)                                                                                          \
    X(vkFreeMemory)                                                                                              \
    X(vkBindBufferMemory)                                                                                        \
    X(vkMapMemory)                                                                                               \
    X(vkUnmapMemory)                                                                                             \
    X(vkCreateShaderModule)                                                                                      \
    X(vkDestroyShaderModule)                                                                                     \
    X(vkCreateDescriptorSetLayout)                                                                               \
    X(vkDestroyDescriptorSetLayout)                                                                              \
    X(vkCreatePipelineLayout)                                                                                    \
    X(vkDestroyPipelineLayout)                                                                                   \
    X(vkCreateComputePipelines)                                                                                  \
    X(vkDestroyPipeline)                                                                                         \
    X(vkCreateDescriptorPool)                                                                                    \
    X(vkDestroyDescriptorPool)                                                                                   \
    X(vkResetDescriptorPool)                                                                                     \
    X(vkAllocateDescriptorSets)                                                                                  \
    X(vkUpdateDescriptorSets)                                                                                    \
    X(vkCreateCommandPool)                                                                                       \
    X(vkDestroyCommandPool)                                                                                      \
    X(vkAllocateCommandBuffers)                                                                                  \
    X(vkFreeCommandBuffers)                                                                                      \
    X(vkBeginCommandBuffer)                                                                                      \
    X(vkEndCommandBuffer)                                                                                        \
    X(vkCmdBindPipeline)                                                                                         \
    X(vkCmdBindDescriptorSets)                                                                                   \
    X(vkCmdPushConstants)                                                                                        \
    X(vkCmdDispatch)                                                                                             \
    X(vkCmdCopyBuffer)                                                                                           \
    X(vkCmdFillBuffer)                                                                                           \
    X(vkCreateQueryPool)                                                                                         \
    X(vkDestroyQueryPool)                                                                                        \
    X(vkCmdResetQueryPool)                                                                                       \
    X(vkCmdWriteTimestamp)                                                                                       \
    X(vkGetQueryPoolResults)                                                                                     \
    X(vkCmdPipelineBarrier)                                                                                      \
    X(vkQueueSubmit)                                                                                             \
    X(vkCreateFence)                                                                                             \
    X(vkDestroyFence)                                                                                            \
    X(vkResetFences)                                                                                             \
    X(vkWaitForFences)

/** @brief Ponteiros de instância carregados por vkGetInstanceProcAddr. */
struct InstanceFns {
#define RODA_VK_MEMBER(name) PFN_##name name = nullptr;
    RODA_VK_INSTANCE_FNS(RODA_VK_MEMBER)
};

/** @brief Ponteiros de dispositivo carregados por vkGetDeviceProcAddr. */
struct DeviceFns {
    RODA_VK_DEVICE_FNS(RODA_VK_MEMBER)
#undef RODA_VK_MEMBER
};

/**
 * @brief Loader aberto e a instância Vulkan; compartilhado por todos os dispositivos do backend.
 * @details Vive enquanto houver um dispositivo (shared_ptr): o último a sair destrói a
 * instância e fecha o loader, nessa ordem.
 */
struct VkContext {
    void *lib = nullptr;                               /**< Handle do loader (vk_dynlib::open); NULL depois de fechado. */
    PFN_vkGetInstanceProcAddr get_instance_proc = nullptr; /**< Ponto de entrada do loader. */
    VkInstance instance = VK_NULL_HANDLE;              /**< Instância criada no probe. */
    uint32_t instance_version = VK_API_VERSION_1_0;    /**< Versão pedida na criação. */
    InstanceFns fn;                                    /**< Funções da instância. */

    ~VkContext() {
        if (instance && fn.vkDestroyInstance)
            fn.vkDestroyInstance(instance, nullptr);
        vk_dynlib::close(lib);
    }
};

/**
 * @brief Abre o loader, cria a instância e carrega as funções.
 * @return O contexto, ou ::roda::Errc::unavailable com o motivo (loader ausente, sem driver...).
 */
Result<std::shared_ptr<VkContext>> create_context() {
    auto ctx = std::make_shared<VkContext>();
    const char *path = std::getenv("RODA_VULKAN_LIBRARY");
    std::string open_error;
    ctx->lib = vk_dynlib::open(path, open_error);
    if (!path || !*path)
        path = vk_dynlib::kDefaultLoader;
    if (!ctx->lib)
        return Status(Errc::unavailable, std::format("Vulkan loader did not open ({}): {}", path, open_error));
    ctx->get_instance_proc =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(vk_dynlib::symbol(ctx->lib, "vkGetInstanceProcAddr"));
    if (!ctx->get_instance_proc)
        return Status(Errc::unavailable, std::format("{} does not export vkGetInstanceProcAddr", path));

    // vkEnumerateInstanceVersion só existe a partir do loader 1.1; ausente = 1.0.
    auto enum_version = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
        ctx->get_instance_proc(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
    uint32_t loader_version = VK_API_VERSION_1_0;
    if (enum_version)
        enum_version(&loader_version);
    ctx->instance_version = loader_version >= VK_API_VERSION_1_2 ? VK_API_VERSION_1_2 : VK_API_VERSION_1_0;

    auto create_instance =
        reinterpret_cast<PFN_vkCreateInstance>(ctx->get_instance_proc(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!create_instance)
        return Status(Errc::unavailable, "loader without vkCreateInstance");

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "roda";
    app.pEngineName = "roda";
    app.apiVersion = ctx->instance_version;
    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &app;
    VkResult r = create_instance(&ci, nullptr, &ctx->instance);
    if (r != VK_SUCCESS) {
        ctx->instance = VK_NULL_HANDLE;
        Status s = vk_status(r, "vkCreateInstance");
        return Status(Errc::unavailable, s.message());
    }

#define RODA_VK_LOAD(name)                                                                                       \
    ctx->fn.name = reinterpret_cast<PFN_##name>(ctx->get_instance_proc(ctx->instance, #name));
    RODA_VK_INSTANCE_FNS(RODA_VK_LOAD)
#undef RODA_VK_LOAD
    if (!ctx->fn.vkDestroyInstance || !ctx->fn.vkEnumeratePhysicalDevices || !ctx->fn.vkGetPhysicalDeviceProperties ||
        !ctx->fn.vkGetPhysicalDeviceMemoryProperties || !ctx->fn.vkGetPhysicalDeviceQueueFamilyProperties ||
        !ctx->fn.vkCreateDevice || !ctx->fn.vkGetDeviceProcAddr)
        return Status(Errc::unavailable, "loader without a required instance function");
    return ctx;
}

class VulkanDevice;

/** @brief Buffer Vulkan: VkBuffer + VkDeviceMemory próprio (uma alocação por buffer). */
class VulkanBuffer final : public Buffer {
public:
    /** @brief Recebe os objetos já criados. @param dev Dono. @param bytes Tamanho pedido. */
    VulkanBuffer(VulkanDevice *dev, std::size_t bytes);
    ~VulkanBuffer() override;

    VkBuffer buffer = VK_NULL_HANDLE;       /**< O buffer. */
    VkDeviceMemory memory = VK_NULL_HANDLE; /**< A memória ligada a ele. */
    void *mapped = nullptr;                 /**< Mapeamento persistente, ou NULL quando a cópia passa por staging. */
    /** @brief Diz ao orçamento quanto o driver alocou; só em `do_create_buffer`. @param bytes `VkMemoryRequirements::size`, em bytes. */
    void occupy(std::size_t bytes) noexcept { set_allocated_bytes(bytes); }

    bool host_cached = false;               /**< A memória mapeada tem cache de CPU (HOST_CACHED): ler direto dela é rápido. false = memória "write-combined" (a VRAM mapeada do RADV), boa para escrever e lenta para ler. */

private:
    VulkanDevice *dev_; /**< Dono, para destruir com as funções dele. */
};

/** @brief Um VkPhysicalDevice aberto com uma fila de computação. */
class VulkanDevice final : public Device {
public:
    /**
     * @brief Guarda os objetos criados no probe.
     * @param info Descrição. @param budget Orçamento em bytes. @param ctx Instância.
     * @param dev Dispositivo lógico (posse passa a este objeto).
     * @param family Família da fila de computação. @param props Propriedades. @param mem Tipos de memória.
     * @param timestamp_bits Bits válidos do relógio da fila (0 = sem relógio).
     */
    VulkanDevice(DeviceInfo info, uint64_t budget, std::shared_ptr<VkContext> ctx, VkDevice dev, uint32_t family,
                 const VkPhysicalDeviceProperties &props, const VkPhysicalDeviceMemoryProperties &mem,
                 uint32_t timestamp_bits)
        : Device(std::move(info), budget), ctx_(std::move(ctx)), dev_(dev), family_(family), props_(props), mem_(mem),
          force_staging_(env_flag("RODA_VULKAN_FORCE_STAGING")), timestamp_bits_(timestamp_bits) {}

    ~VulkanDevice() override;

    /** @brief Carrega as funções do dispositivo e cria fila, pool e fence. @return ok ou o erro. */
    Status init();

    DeviceFns fn; /**< Funções do dispositivo (públicas para o VulkanBuffer). */
    VkDevice vk_device() const { return dev_; }

protected:
    Result<std::unique_ptr<Buffer>> do_create_buffer(std::size_t bytes) override;
    Status do_write(Buffer &dst, std::size_t offset, std::span<const std::byte> src) override;
    Status do_read(const Buffer &src, std::size_t offset, std::span<std::byte> dst) override;
    Status do_saxpy(float a, const Buffer &x, Buffer &y, std::size_t n) override;
    Status do_reduce_sum(const Buffer &x, std::size_t n, Buffer &out) override;
    Status do_gemm(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, Buffer &c) override;
    Status do_gemm_dtype(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b,
                         Buffer &c) override;
    Status do_dense(std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b, const Buffer *bias,
                    Activation act, Buffer &c) override;
    Status do_dense_dtype(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a, const Buffer &b,
                          const Buffer *bias, Activation act, Buffer &c) override;
    Status do_copy(const Buffer &src, std::size_t src_offset, Buffer &dst, std::size_t dst_offset,
                   std::size_t bytes) override;
    Status do_fill(Buffer &dst, std::size_t offset, std::size_t bytes, uint32_t pattern) override;

private:
    /** @brief Um kernel de computação: módulo, layouts, pipeline e um pool de um conjunto de descritores. */
    struct Kernel {
        VkShaderModule module = VK_NULL_HANDLE;      /**< Criado na primeira chamada da operação. */
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;  /**< `bindings` storage buffers. */
        VkPipelineLayout layout = VK_NULL_HANDLE;    /**< Layout com as push constants. */
        VkPipeline pipeline = VK_NULL_HANDLE;        /**< O pipeline de computação. */
        VkDescriptorPool pool = VK_NULL_HANDLE;      /**< Um conjunto, refeito a cada uso. */
        uint32_t bindings = 0;                       /**< Quantos storage buffers o shader usa (1 a 4). */
    };

    /**
     * @brief Cria o kernel na primeira vez; refaz do zero se a última tentativa falhou no meio.
     * @param kn O kernel. @param spirv SPIR-V. @param spirv_bytes Tamanho em bytes. @param bindings Storage buffers (1 a 4).
     * @param push_bytes Tamanho das push constants, em bytes. @param name Nome para o log.
     * @return ok ou o erro (nada fica pela metade).
     */
    Status ensure_kernel(Kernel &kn, const uint32_t *spirv, std::size_t spirv_bytes, uint32_t bindings,
                         uint32_t push_bytes, const char *name);

    /** @brief Destrói o que o kernel tem (cada handle pode ser nulo) e o zera. @param kn O kernel. */
    void destroy_kernel(Kernel &kn);

    /**
     * @brief Refaz o conjunto de descritores do kernel com os buffers dados.
     * @param kn O kernel (já criado). @param infos Um por binding, na ordem; `kn.bindings` entradas.
     * @param set Recebe o conjunto.
     * @return ok ou o erro.
     */
    Status bind_kernel(Kernel &kn, const VkDescriptorBufferInfo *infos, VkDescriptorSet &set);

    /**
     * @brief Um passo do reduce: soma pedaços de ::roda::kReduceChunk elementos de `in` para `out`.
     * @param in Buffer de entrada. @param in_offset Deslocamento em bytes (alinhado). @param count Elementos de entrada (> 0).
     * @param out Buffer de saída. @param out_off Posição (em elementos) do primeiro pedaço na saída.
     * @return ok ou o erro.
     */
    Status reduce_pass(VkBuffer in, VkDeviceSize in_offset, uint64_t count, VkBuffer out, uint64_t out_off);

    /**
     * @brief Escolhe o tipo de memória.
     * @param type_bits Tipos aceitos pelo recurso (VkMemoryRequirements::memoryTypeBits).
     * @param want Propriedades obrigatórias.
     * @return Índice do tipo, ou -1 se nenhum serve.
     */
    int find_memory_type(uint32_t type_bits, VkMemoryPropertyFlags want) const;

    /**
     * @brief Cria buffer e memória.
     * @param bytes Tamanho. @param usage Uso. @param want Propriedades exigidas da memória.
     * @param out_buf Recebe o buffer. @param out_mem Recebe a memória.
     * @param out_flags Recebe as propriedades do tipo escolhido.
     * @param out_allocated Recebe o tamanho que o driver alocou (`VkMemoryRequirements::size`, em bytes, >= `bytes`);
     *        NULL = quem chama não precisa (intermediários, que não entram no orçamento).
     * @return ok, ou o erro (objetos parciais já destruídos).
     */
    Status alloc_raw(VkDeviceSize bytes, VkBufferUsageFlags usage, VkMemoryPropertyFlags want, VkBuffer &out_buf,
                     VkDeviceMemory &out_mem, VkMemoryPropertyFlags &out_flags, VkDeviceSize *out_allocated = nullptr);

    /**
     * @brief Grava, submete e espera um command buffer de uso único.
     * @param record Grava os comandos entre as duas barreiras globais.
     * @return ok, ou o erro; device_lost/timeout deixam o dispositivo quebrado.
     */
    Status submit_and_wait(const std::function<void(VkCommandBuffer)> &record);

    /**
     * @brief Tamanho da janela do saxpy, em bytes: o que um kernel enxerga de cada buffer.
     * @return Múltiplo de 4 e de minStorageBufferOffsetAlignment, no máximo maxStorageBufferRange
     *         (ou `RODA_VULKAN_WINDOW_BYTES`, se menor).
     */
    uint64_t saxpy_window_bytes() const;

    /**
     * @brief Uma janela do saxpy: descritores em [first, first + count) e uma submissão.
     * @param a Escalar. @param x Entrada. @param y Entrada e saída.
     * @param first Primeiro elemento. @param count Elementos (> 0, cabem numa janela).
     * @return ok ou o erro.
     */
    Status saxpy_window(float a, const VulkanBuffer &x, VulkanBuffer &y, uint64_t first, uint64_t count);

    /** @brief Lê os dois timestamps da última submissão. @return Milissegundos, ou vazio sem relógio. */
    std::optional<double> read_device_time();

    /** @brief Cria, na primeira vez, o pipeline do saxpy; refaz do zero se a última tentativa falhou. @return ok ou o erro. */
    Status ensure_saxpy_pipeline();

    /** @brief Cria módulo, layouts, pipeline e pool, em ordem; para no primeiro erro. @return ok ou o erro. */
    Status create_saxpy_pipeline();

    /** @brief Destrói o pipeline do saxpy e o que ele usa (cada handle pode ser nulo). */
    void destroy_saxpy_pipeline();

    /** @brief Erro guardado quando o dispositivo quebrou. @return ok se ainda funciona. */
    Status check_alive() const { return broken_; }

    std::shared_ptr<VkContext> ctx_;            /**< Mantém instância e loader vivos. */
    VkDevice dev_;                              /**< Dispositivo lógico; destruído no destrutor. */
    uint32_t family_;                           /**< Família da fila de computação. */
    VkPhysicalDeviceProperties props_;          /**< Limites (maxStorageBufferRange, maxComputeWorkGroupCount). */
    VkPhysicalDeviceMemoryProperties mem_;      /**< Tipos e heaps de memória. */
    bool force_staging_;                        /**< `RODA_VULKAN_FORCE_STAGING`: nunca mapear buffers. */
    bool loaded_ = false;                       /**< Todas as funções de ::roda::DeviceFns carregadas. */
    uint32_t timestamp_bits_;                   /**< Bits válidos do relógio da fila; 0 = sem medição no dispositivo. */
    VkQueryPool query_pool_ = VK_NULL_HANDLE;   /**< Dois timestamps (início e fim) por submissão; NULL sem relógio. */
    std::mutex op_mutex_;                       /**< Uma operação por vez (fila, pool e fence são únicos). */
    Status broken_;                             /**< Erro que quebrou o dispositivo; ok enquanto funciona. */
    VkQueue queue_ = VK_NULL_HANDLE;            /**< A fila de computação. */
    VkCommandPool pool_ = VK_NULL_HANDLE;       /**< Pool dos command buffers de uso único. */
    VkFence fence_ = VK_NULL_HANDLE;            /**< Fence reaproveitada a cada submissão. */
    VkShaderModule saxpy_module_ = VK_NULL_HANDLE;    /**< Criado na primeira chamada do saxpy. */
    VkDescriptorSetLayout saxpy_dsl_ = VK_NULL_HANDLE; /**< Duas bindings de storage buffer. */
    VkPipelineLayout saxpy_layout_ = VK_NULL_HANDLE;   /**< Layout com as push constants. */
    VkPipeline saxpy_pipeline_ = VK_NULL_HANDLE;       /**< O pipeline de computação. */
    VkDescriptorPool desc_pool_ = VK_NULL_HANDLE;      /**< Um conjunto, refeito a cada saxpy. */
    Kernel gemm_;                                      /**< Kernel do gemm (3 buffers). */
    Kernel gemm_half_;                                 /**< Kernel do gemm em meia precisão (3 buffers). */
    Kernel dense_;                                     /**< Kernel da camada densa (4 buffers; D-034). */
    Kernel dense_half_;                                /**< Kernel da camada densa em meia precisão (4 buffers; D-066). */
    Kernel reduce_;                                    /**< Kernel do reduce (2 buffers). */
    bool assume_write_combined_ = env_flag("RODA_VULKAN_ASSUME_WRITE_COMBINED"); /**< `RODA_VULKAN_ASSUME_WRITE_COMBINED`: todo buffer mapeado conta como sem cache de CPU (`host_cached = false`), como a VRAM mapeada do RADV; só muda o caminho de leitura (D-031). */
    bool no_gemm_ = env_flag("RODA_VULKAN_NO_GEMM");   /**< `RODA_VULKAN_NO_GEMM`: o dispositivo recusa o gemm (teste do caminho "sem a operação" e saída de emergência para um driver com defeito). */
};

VulkanBuffer::VulkanBuffer(VulkanDevice *dev, std::size_t bytes) : Buffer(dev, bytes), dev_(dev) {}

VulkanBuffer::~VulkanBuffer() {
    VkDevice d = dev_->vk_device();
    if (mapped)
        dev_->fn.vkUnmapMemory(d, memory);
    if (buffer)
        dev_->fn.vkDestroyBuffer(d, buffer, nullptr);
    if (memory)
        dev_->fn.vkFreeMemory(d, memory, nullptr);
}

VulkanDevice::~VulkanDevice() {
    if (memory_in_use() != 0)
        log(LogLevel::error, "{} destruído com {} bytes em buffers vivos (defeito do chamador)", info().id,
            memory_in_use());
    if (!dev_)
        return;
    if (broken_.code() == Errc::timeout) {
        // Trabalho possivelmente ainda na fila: esperar poderia travar para sempre e destruir
        // seria indefinido. Vaza os objetos de propósito; o processo deve terminar.
        log(LogLevel::error, "{}: dispositivo travado; objetos Vulkan não liberados", info().id);
        return;
    }
    if (!loaded_) {
        if (auto destroy =
                reinterpret_cast<PFN_vkDestroyDevice>(ctx_->fn.vkGetDeviceProcAddr(dev_, "vkDestroyDevice")))
            destroy(dev_, nullptr);
        return;
    }
    fn.vkDeviceWaitIdle(dev_);
    destroy_saxpy_pipeline();
    destroy_kernel(gemm_);
    destroy_kernel(gemm_half_);
    destroy_kernel(dense_);
    destroy_kernel(dense_half_);
    destroy_kernel(reduce_);
    fn.vkDestroyQueryPool(dev_, query_pool_, nullptr);
    fn.vkDestroyFence(dev_, fence_, nullptr); // VK_NULL_HANDLE é aceito pela norma
    fn.vkDestroyCommandPool(dev_, pool_, nullptr);
    fn.vkDestroyDevice(dev_, nullptr);
}

void VulkanDevice::destroy_saxpy_pipeline() {
    fn.vkDestroyDescriptorPool(dev_, desc_pool_, nullptr);
    fn.vkDestroyPipeline(dev_, saxpy_pipeline_, nullptr);
    fn.vkDestroyPipelineLayout(dev_, saxpy_layout_, nullptr);
    fn.vkDestroyDescriptorSetLayout(dev_, saxpy_dsl_, nullptr);
    fn.vkDestroyShaderModule(dev_, saxpy_module_, nullptr);
    desc_pool_ = VK_NULL_HANDLE;
    saxpy_pipeline_ = VK_NULL_HANDLE;
    saxpy_layout_ = VK_NULL_HANDLE;
    saxpy_dsl_ = VK_NULL_HANDLE;
    saxpy_module_ = VK_NULL_HANDLE;
}

Status VulkanDevice::init() {
#define RODA_VK_LOAD(name)                                                                                       \
    fn.name = reinterpret_cast<PFN_##name>(ctx_->fn.vkGetDeviceProcAddr(dev_, #name));                          \
    if (!fn.name)                                                                                                \
        return Status(Errc::not_supported, "driver without " #name);
    RODA_VK_DEVICE_FNS(RODA_VK_LOAD)
#undef RODA_VK_LOAD
    loaded_ = true;
    fn.vkGetDeviceQueue(dev_, family_, 0, &queue_);

    VkCommandPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pci.queueFamilyIndex = family_;
    if (Status s = vk_status(fn.vkCreateCommandPool(dev_, &pci, nullptr, &pool_), "vkCreateCommandPool"); !s.is_ok())
        return s;
    VkFenceCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (Status s = vk_status(fn.vkCreateFence(dev_, &fci, nullptr, &fence_), "vkCreateFence"); !s.is_ok())
        return s;
    if (timestamp_bits_ && props_.limits.timestampPeriod > 0.0f) {
        VkQueryPoolCreateInfo qpi{};
        qpi.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        qpi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qpi.queryCount = 2;
        if (fn.vkCreateQueryPool(dev_, &qpi, nullptr, &query_pool_) != VK_SUCCESS) {
            query_pool_ = VK_NULL_HANDLE; // sem relógio: o resto funciona igual
            log(LogLevel::warn, "{}: sem query pool de timestamp; tempos só do host", info().id);
        }
    }
    return Status::ok();
}

int VulkanDevice::find_memory_type(uint32_t type_bits, VkMemoryPropertyFlags want) const {
    for (uint32_t i = 0; i < mem_.memoryTypeCount; ++i)
        if ((type_bits & (1u << i)) && (mem_.memoryTypes[i].propertyFlags & want) == want)
            return static_cast<int>(i);
    return -1;
}

Status VulkanDevice::alloc_raw(VkDeviceSize bytes, VkBufferUsageFlags usage, VkMemoryPropertyFlags want,
                               VkBuffer &out_buf, VkDeviceMemory &out_mem, VkMemoryPropertyFlags &out_flags,
                               VkDeviceSize *out_allocated) {
    out_buf = VK_NULL_HANDLE;
    out_mem = VK_NULL_HANDLE;
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = bytes;
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (Status s = vk_status(fn.vkCreateBuffer(dev_, &bci, nullptr, &out_buf), "vkCreateBuffer"); !s.is_ok())
        return s;
    VkMemoryRequirements req;
    fn.vkGetBufferMemoryRequirements(dev_, out_buf, &req);
    int type = find_memory_type(req.memoryTypeBits, want);
    if (type < 0) {
        fn.vkDestroyBuffer(dev_, out_buf, nullptr);
        out_buf = VK_NULL_HANDLE;
        return Status(Errc::not_supported, std::format("no memory type with the properties 0x{:x}", want));
    }
    out_flags = mem_.memoryTypes[type].propertyFlags;
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    if (out_allocated)
        *out_allocated = req.size;
    mai.memoryTypeIndex = static_cast<uint32_t>(type);
    Status s = vk_status(fn.vkAllocateMemory(dev_, &mai, nullptr, &out_mem), "vkAllocateMemory");
    if (s.is_ok())
        s = vk_status(fn.vkBindBufferMemory(dev_, out_buf, out_mem, 0), "vkBindBufferMemory");
    if (!s.is_ok()) {
        if (out_mem)
            fn.vkFreeMemory(dev_, out_mem, nullptr);
        fn.vkDestroyBuffer(dev_, out_buf, nullptr);
        out_buf = VK_NULL_HANDLE;
        out_mem = VK_NULL_HANDLE;
    }
    return s;
}

Result<std::unique_ptr<Buffer>> VulkanDevice::do_create_buffer(std::size_t bytes) {
    std::lock_guard lock(op_mutex_);
    if (Status s = check_alive(); !s.is_ok())
        return s;
    auto buf = std::make_unique<VulkanBuffer>(this, bytes);
    VkMemoryPropertyFlags flags = 0;
    const VkBufferUsageFlags usage =
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    // O VkBuffer tem o tamanho arredondado a múltiplo de 4 bytes (o do ::roda::Buffer não muda): o gemm de meia precisão lê
    // e escreve palavras de 32 bits, e uma matriz de contagem ímpar de elementos de 16 bits termina no meio de uma palavra.
    const VkDeviceSize vk_bytes = (static_cast<VkDeviceSize>(bytes) + 3u) & ~VkDeviceSize{3};
    VkDeviceSize allocated = vk_bytes;
    Status s = alloc_raw(vk_bytes, usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, buf->buffer, buf->memory, flags, &allocated);
    if (s.code() == Errc::not_supported) // sem DEVICE_LOCAL para este recurso: aceita qualquer tipo
        s = alloc_raw(vk_bytes, usage, 0, buf->buffer, buf->memory, flags, &allocated);
    if (!s.is_ok())
        return s;
    // O orçamento desconta o que o driver alocou (o pedido arredondado ao alinhamento dele), não o pedido (D-031).
    buf->occupy(static_cast<std::size_t>(allocated));
    const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!force_staging_ && (flags & host) == host) {
        s = vk_status(fn.vkMapMemory(dev_, buf->memory, 0, VK_WHOLE_SIZE, 0, &buf->mapped), "vkMapMemory");
        if (!s.is_ok())
            buf->mapped = nullptr; // segue pelo staging
    }
    buf->host_cached =
        buf->mapped != nullptr && (flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0 && !assume_write_combined_;
    log(LogLevel::debug, "{}: buffer de {} bytes ({} alocados), flags 0x{:x}, {}", info().id, bytes, allocated, flags,
        !buf->mapped ? "staging" : buf->host_cached ? "mapeado com cache" : "mapeado sem cache");
    return std::unique_ptr<Buffer>(std::move(buf));
}

Status VulkanDevice::submit_and_wait(const std::function<void(VkCommandBuffer)> &record) {
    VkCommandBufferAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool = pool_;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (Status s = vk_status(fn.vkAllocateCommandBuffers(dev_, &ai, &cb), "vkAllocateCommandBuffers"); !s.is_ok())
        return s;

    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    fn.vkBeginCommandBuffer(cb, &bi);

    // Barreira de entrada: o que a operação anterior escreveu fica visível a esta.
    VkMemoryBarrier in{};
    in.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    in.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    in.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    fn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &in, 0,
                            nullptr, 0, nullptr);
    if (query_pool_) {
        fn.vkCmdResetQueryPool(cb, query_pool_, 0, 2);
        fn.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, query_pool_, 0);
    }
    record(cb);
    if (query_pool_)
        fn.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, query_pool_, 1);
    // Barreira de saída: escritas da GPU visíveis ao host (buffers mapeados) e às cópias.
    VkMemoryBarrier out{};
    out.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    out.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    out.dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    fn.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                            VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &out, 0, nullptr, 0,
                            nullptr);
    Status s = vk_status(fn.vkEndCommandBuffer(cb), "vkEndCommandBuffer");
    if (s.is_ok())
        s = vk_status(fn.vkResetFences(dev_, 1, &fence_), "vkResetFences");
    if (s.is_ok()) {
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        s = vk_status(fn.vkQueueSubmit(queue_, 1, &si, fence_), "vkQueueSubmit");
        if (s.is_ok())
            s = vk_status(fn.vkWaitForFences(dev_, 1, &fence_, VK_TRUE, kFenceTimeoutNs), "vkWaitForFences");
    }
    if (s.code() == Errc::device_lost || s.code() == Errc::timeout) {
        // O command buffer pode estar pendente: não é seguro liberá-lo nem mandar mais trabalho.
        broken_ = Status(s.code(), std::format("{} broken: {}", info().id, s.message()));
        log(LogLevel::error, "{}", broken_.message());
        return broken_;
    }
    fn.vkFreeCommandBuffers(dev_, pool_, 1, &cb);
    set_last_device_time(s.is_ok() ? read_device_time() : std::nullopt);
    return s;
}

std::optional<double> VulkanDevice::read_device_time() {
    if (!query_pool_)
        return std::nullopt;
    uint64_t ts[2] = {0, 0};
    if (fn.vkGetQueryPoolResults(dev_, query_pool_, 0, 2, sizeof ts, ts, sizeof(uint64_t),
                                 VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) != VK_SUCCESS)
        return std::nullopt;
    const uint64_t mask = timestamp_bits_ >= 64 ? ~0ull : ((1ull << timestamp_bits_) - 1);
    const uint64_t ticks = (ts[1] - ts[0]) & mask;
    return static_cast<double>(ticks) * static_cast<double>(props_.limits.timestampPeriod) / 1e6;
}

Status VulkanDevice::do_write(Buffer &dst_base, std::size_t offset, std::span<const std::byte> src) {
    std::lock_guard lock(op_mutex_);
    if (Status s = check_alive(); !s.is_ok())
        return s;
    auto &dst = static_cast<VulkanBuffer &>(dst_base);
    if (dst.mapped) {
        std::memcpy(static_cast<std::byte *>(dst.mapped) + offset, src.data(), src.size());
        set_last_device_time(std::nullopt);
        return Status::ok();
    }
    VkBuffer stage;
    VkDeviceMemory stage_mem;
    VkMemoryPropertyFlags flags;
    Status s = alloc_raw(src.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, stage, stage_mem,
                         flags);
    if (!s.is_ok())
        return s;
    void *p = nullptr;
    s = vk_status(fn.vkMapMemory(dev_, stage_mem, 0, VK_WHOLE_SIZE, 0, &p), "vkMapMemory");
    if (s.is_ok()) {
        std::memcpy(p, src.data(), src.size());
        fn.vkUnmapMemory(dev_, stage_mem);
        s = submit_and_wait([&](VkCommandBuffer cb) {
            VkBufferCopy region{0, offset, src.size()};
            fn.vkCmdCopyBuffer(cb, stage, dst.buffer, 1, &region);
        });
    }
    if (s.code() != Errc::device_lost && s.code() != Errc::timeout) {
        fn.vkDestroyBuffer(dev_, stage, nullptr);
        fn.vkFreeMemory(dev_, stage_mem, nullptr);
    }
    return s;
}

Status VulkanDevice::do_read(const Buffer &src_base, std::size_t offset, std::span<std::byte> dst) {
    std::lock_guard lock(op_mutex_);
    if (Status s = check_alive(); !s.is_ok())
        return s;
    const auto &src = static_cast<const VulkanBuffer &>(src_base);
    // Ler direto do mapeamento só quando a memória tem cache de CPU. A VRAM mapeada (RADV) é "write-combined":
    // um memcpy de leitura nela rendeu 0,15 GB/s na RX 5700 (27 ms para 4 MiB, mais que o gemm de 15 ms; H-013).
    if (src.mapped && src.host_cached) {
        std::memcpy(dst.data(), static_cast<const std::byte *>(src.mapped) + offset, dst.size());
        set_last_device_time(std::nullopt);
        log(LogLevel::debug, "{}: leitura de {} bytes direto do mapeamento", info().id, dst.size());
        return Status::ok();
    }
    VkBuffer stage;
    VkDeviceMemory stage_mem;
    VkMemoryPropertyFlags flags;
    // O intermediário de leitura pede memória COM cache; sem um tipo assim, aceita a sem cache (o caminho antigo).
    const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    Status s = alloc_raw(dst.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT, host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, stage,
                         stage_mem, flags);
    if (s.code() == Errc::not_supported)
        s = alloc_raw(dst.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT, host, stage, stage_mem, flags);
    if (!s.is_ok())
        return s;
    log(LogLevel::debug, "{}: leitura de {} bytes por intermediário {} cache", info().id, dst.size(),
        (flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ? "com" : "sem");
    s = submit_and_wait([&](VkCommandBuffer cb) {
        VkBufferCopy region{offset, 0, dst.size()};
        fn.vkCmdCopyBuffer(cb, src.buffer, stage, 1, &region);
    });
    if (s.is_ok()) {
        void *p = nullptr;
        s = vk_status(fn.vkMapMemory(dev_, stage_mem, 0, VK_WHOLE_SIZE, 0, &p), "vkMapMemory");
        if (s.is_ok()) {
            std::memcpy(dst.data(), p, dst.size());
            fn.vkUnmapMemory(dev_, stage_mem);
        }
    }
    if (s.code() != Errc::device_lost && s.code() != Errc::timeout) {
        fn.vkDestroyBuffer(dev_, stage, nullptr);
        fn.vkFreeMemory(dev_, stage_mem, nullptr);
    }
    return s;
}

Status VulkanDevice::ensure_saxpy_pipeline() {
    if (saxpy_pipeline_ && desc_pool_)
        return Status::ok();
    destroy_saxpy_pipeline(); // restos de uma tentativa que falhou no meio
    Status s = create_saxpy_pipeline();
    if (!s.is_ok())
        destroy_saxpy_pipeline();
    else
        log(LogLevel::info, "{}: pipeline do saxpy criado", info().id);
    return s;
}

Status VulkanDevice::create_saxpy_pipeline() {
    VkShaderModuleCreateInfo smi{};
    smi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smi.codeSize = sizeof kSaxpySpirv;
    smi.pCode = kSaxpySpirv;
    if (Status s = vk_status(fn.vkCreateShaderModule(dev_, &smi, nullptr, &saxpy_module_), "vkCreateShaderModule");
        !s.is_ok())
        return s;

    VkDescriptorSetLayoutBinding bindings[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dli{};
    dli.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dli.bindingCount = 2;
    dli.pBindings = bindings;
    if (Status s = vk_status(fn.vkCreateDescriptorSetLayout(dev_, &dli, nullptr, &saxpy_dsl_),
                             "vkCreateDescriptorSetLayout");
        !s.is_ok())
        return s;

    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SaxpyParams)};
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &saxpy_dsl_;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pcr;
    if (Status s = vk_status(fn.vkCreatePipelineLayout(dev_, &pli, nullptr, &saxpy_layout_), "vkCreatePipelineLayout");
        !s.is_ok())
        return s;

    VkComputePipelineCreateInfo cpi{};
    cpi.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = saxpy_module_;
    cpi.stage.pName = "main";
    cpi.layout = saxpy_layout_;
    if (Status s = vk_status(fn.vkCreateComputePipelines(dev_, VK_NULL_HANDLE, 1, &cpi, nullptr, &saxpy_pipeline_),
                             "vkCreateComputePipelines");
        !s.is_ok()) {
        saxpy_pipeline_ = VK_NULL_HANDLE;
        return s;
    }
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
    VkDescriptorPoolCreateInfo dpi{};
    dpi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpi.maxSets = 1;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    return vk_status(fn.vkCreateDescriptorPool(dev_, &dpi, nullptr, &desc_pool_), "vkCreateDescriptorPool");
}

Status VulkanDevice::do_saxpy(float a, const Buffer &x_base, Buffer &y_base, std::size_t n) {
    std::lock_guard lock(op_mutex_);
    if (Status s = check_alive(); !s.is_ok())
        return s;
    const auto &x = static_cast<const VulkanBuffer &>(x_base);
    auto &y = static_cast<VulkanBuffer &>(y_base);
    if (Status s = ensure_saxpy_pipeline(); !s.is_ok())
        return s;

    // Janelas: o kernel só enxerga maxStorageBufferRange bytes de cada buffer (128 MiB no
    // mínimo da norma; é o valor do lavapipe). Cada janela é uma submissão com os descritores
    // deslocados; o início de cada uma respeita minStorageBufferOffsetAlignment.
    const uint64_t window = saxpy_window_bytes();
    const uint64_t window_elems = window / sizeof(float);
    double device_ms = 0.0;
    bool timed = true;
    for (uint64_t first = 0; first < n; first += window_elems) {
        const uint64_t count = std::min<uint64_t>(window_elems, n - first);
        if (Status s = saxpy_window(a, x, y, first, count); !s.is_ok())
            return s;
        const auto t = last_device_time_ms();
        timed = timed && t.has_value();
        device_ms += t.value_or(0.0);
    }
    set_last_device_time(timed ? std::optional<double>(device_ms) : std::nullopt);
    return Status::ok();
}

uint64_t VulkanDevice::saxpy_window_bytes() const {
    const uint64_t align = std::max<uint64_t>(props_.limits.minStorageBufferOffsetAlignment, sizeof(float));
    uint64_t limit = props_.limits.maxStorageBufferRange;
    // Também limitado para que o número de elementos caiba no uint32 das push constants.
    limit = std::min<uint64_t>(limit, static_cast<uint64_t>(UINT32_MAX) / sizeof(float) * sizeof(float));
    if (const char *env = std::getenv("RODA_VULKAN_WINDOW_BYTES")) {
        const unsigned long long v = std::strtoull(env, nullptr, 10);
        if (v > 0 && v < limit)
            limit = v; // só diminui: serve para testar várias janelas com buffers pequenos
    }
    const uint64_t w = limit / align * align;
    return std::max<uint64_t>(w, align) / sizeof(float) * sizeof(float);
}

Status VulkanDevice::saxpy_window(float a, const VulkanBuffer &x, VulkanBuffer &y, uint64_t first, uint64_t count) {
    fn.vkResetDescriptorPool(dev_, desc_pool_, 0);
    VkDescriptorSetAllocateInfo dai{};
    dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dai.descriptorPool = desc_pool_;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &saxpy_dsl_;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (Status s = vk_status(fn.vkAllocateDescriptorSets(dev_, &dai, &set), "vkAllocateDescriptorSets"); !s.is_ok())
        return s;
    const VkDeviceSize offset = first * sizeof(float);
    const VkDeviceSize range = count * sizeof(float);
    VkDescriptorBufferInfo infos[2] = {{x.buffer, offset, range}, {y.buffer, offset, range}};
    VkWriteDescriptorSet writes[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo = &infos[i];
    }
    fn.vkUpdateDescriptorSets(dev_, 2, writes, 0, nullptr);

    // Fatias: cada despacho cobre no máximo maxComputeWorkGroupCount[0] grupos.
    const uint64_t max_groups = props_.limits.maxComputeWorkGroupCount[0];
    const uint64_t per_dispatch = max_groups * kSaxpyLocalSize;
    return submit_and_wait([&](VkCommandBuffer cb) {
        fn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, saxpy_pipeline_);
        fn.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, saxpy_layout_, 0, 1, &set, 0, nullptr);
        for (uint64_t base = 0; base < count; base += per_dispatch) {
            const uint64_t chunk = std::min<uint64_t>(per_dispatch, count - base);
            SaxpyParams p{a, static_cast<uint32_t>(count), static_cast<uint32_t>(base)};
            fn.vkCmdPushConstants(cb, saxpy_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
            fn.vkCmdDispatch(cb, static_cast<uint32_t>((chunk + kSaxpyLocalSize - 1) / kSaxpyLocalSize), 1, 1);
        }
    });
}

void VulkanDevice::destroy_kernel(Kernel &kn) {
    fn.vkDestroyDescriptorPool(dev_, kn.pool, nullptr);
    fn.vkDestroyPipeline(dev_, kn.pipeline, nullptr);
    fn.vkDestroyPipelineLayout(dev_, kn.layout, nullptr);
    fn.vkDestroyDescriptorSetLayout(dev_, kn.dsl, nullptr);
    fn.vkDestroyShaderModule(dev_, kn.module, nullptr);
    kn = Kernel{};
}

Status VulkanDevice::ensure_kernel(Kernel &kn, const uint32_t *spirv, std::size_t spirv_bytes, uint32_t bindings,
                                   uint32_t push_bytes, const char *name) {
    if (kn.pipeline && kn.pool)
        return Status::ok();
    destroy_kernel(kn); // restos de uma tentativa que falhou no meio
    kn.bindings = bindings;
    auto create = [&]() -> Status {
        VkShaderModuleCreateInfo smi{};
        smi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smi.codeSize = spirv_bytes;
        smi.pCode = spirv;
        if (Status s = vk_status(fn.vkCreateShaderModule(dev_, &smi, nullptr, &kn.module), "vkCreateShaderModule");
            !s.is_ok())
            return s;
        VkDescriptorSetLayoutBinding b[4]{};
        for (uint32_t i = 0; i < bindings; ++i) {
            b[i].binding = i;
            b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            b[i].descriptorCount = 1;
            b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo dli{};
        dli.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dli.bindingCount = bindings;
        dli.pBindings = b;
        if (Status s = vk_status(fn.vkCreateDescriptorSetLayout(dev_, &dli, nullptr, &kn.dsl),
                                 "vkCreateDescriptorSetLayout");
            !s.is_ok())
            return s;
        VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, push_bytes};
        VkPipelineLayoutCreateInfo pli{};
        pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pli.setLayoutCount = 1;
        pli.pSetLayouts = &kn.dsl;
        pli.pushConstantRangeCount = 1;
        pli.pPushConstantRanges = &pcr;
        if (Status s = vk_status(fn.vkCreatePipelineLayout(dev_, &pli, nullptr, &kn.layout), "vkCreatePipelineLayout");
            !s.is_ok())
            return s;
        VkComputePipelineCreateInfo cpi{};
        cpi.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpi.stage.module = kn.module;
        cpi.stage.pName = "main";
        cpi.layout = kn.layout;
        if (Status s = vk_status(fn.vkCreateComputePipelines(dev_, VK_NULL_HANDLE, 1, &cpi, nullptr, &kn.pipeline),
                                 "vkCreateComputePipelines");
            !s.is_ok()) {
            kn.pipeline = VK_NULL_HANDLE;
            return s;
        }
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, bindings};
        VkDescriptorPoolCreateInfo dpi{};
        dpi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpi.maxSets = 1;
        dpi.poolSizeCount = 1;
        dpi.pPoolSizes = &ps;
        return vk_status(fn.vkCreateDescriptorPool(dev_, &dpi, nullptr, &kn.pool), "vkCreateDescriptorPool");
    };
    Status s = create();
    if (!s.is_ok())
        destroy_kernel(kn);
    else
        log(LogLevel::info, "{}: pipeline do {} criado", info().id, name);
    return s;
}

Status VulkanDevice::bind_kernel(Kernel &kn, const VkDescriptorBufferInfo *infos, VkDescriptorSet &set) {
    fn.vkResetDescriptorPool(dev_, kn.pool, 0);
    VkDescriptorSetAllocateInfo dai{};
    dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dai.descriptorPool = kn.pool;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &kn.dsl;
    set = VK_NULL_HANDLE;
    if (Status s = vk_status(fn.vkAllocateDescriptorSets(dev_, &dai, &set), "vkAllocateDescriptorSets"); !s.is_ok())
        return s;
    VkWriteDescriptorSet writes[4]{};
    for (uint32_t i = 0; i < kn.bindings; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo = &infos[i];
    }
    fn.vkUpdateDescriptorSets(dev_, kn.bindings, writes, 0, nullptr);
    return Status::ok();
}

Status VulkanDevice::do_gemm(std::size_t m, std::size_t n, std::size_t k, const Buffer &a_base, const Buffer &b_base,
                             Buffer &c_base) {
    std::lock_guard lock(op_mutex_);
    if (Status s = check_alive(); !s.is_ok())
        return s;
    if (no_gemm_)
        return Status(Errc::not_supported, std::format("{}: gemm disabled by RODA_VULKAN_NO_GEMM", info().id));
    // O shader enxerga cada matriz inteira num storage buffer e indexa com 32 bits: as três têm de caber em
    // maxStorageBufferRange e os índices em uint32. (m*n*k <= 2^30 já foi conferido; m*k ou k*n ainda podem ser grandes.)
    const uint64_t range = std::min<uint64_t>(props_.limits.maxStorageBufferRange, UINT32_MAX);
    const uint64_t a_bytes = static_cast<uint64_t>(m) * k * sizeof(float), b_bytes = static_cast<uint64_t>(k) * n * sizeof(float),
                   c_bytes = static_cast<uint64_t>(m) * n * sizeof(float);
    if (a_bytes > range || b_bytes > range || c_bytes > range)
        return Status(Errc::not_supported,
                      std::format("{}: gemm {}x{}x{} needs a matrix above what a kernel can see ({} bytes)",
                                  info().id, m, n, k, range));
    if (Status s = ensure_kernel(gemm_, kGemmSpirv, sizeof kGemmSpirv, 3, sizeof(GemmParams), "gemm"); !s.is_ok())
        return s;
    const auto &a = static_cast<const VulkanBuffer &>(a_base);
    const auto &b = static_cast<const VulkanBuffer &>(b_base);
    auto &c = static_cast<VulkanBuffer &>(c_base);
    const VkDescriptorBufferInfo infos[3] = {{a.buffer, 0, a_bytes}, {b.buffer, 0, b_bytes}, {c.buffer, 0, c_bytes}};
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (Status s = bind_kernel(gemm_, infos, set); !s.is_ok())
        return s;

    const uint64_t total = static_cast<uint64_t>(m) * n; // elementos de C
    // Elementos de C por submissão (cada um custa k multiplicações) e por despacho (limite de grupos).
    const uint64_t per_submit = std::max<uint64_t>(1, kGemmMacsPerSubmit / k);
    const uint64_t per_dispatch = static_cast<uint64_t>(props_.limits.maxComputeWorkGroupCount[0]) * kKernelLocalSize;
    double device_ms = 0.0;
    bool timed = true;
    for (uint64_t first = 0; first < total; first += per_submit) {
        const uint64_t end = std::min(total, first + per_submit);
        Status s = submit_and_wait([&](VkCommandBuffer cb) {
            fn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, gemm_.pipeline);
            fn.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, gemm_.layout, 0, 1, &set, 0, nullptr);
            for (uint64_t base = first; base < end; base += per_dispatch) {
                const uint64_t chunk = std::min(per_dispatch, end - base);
                // O shader só para em m*n: a última fatia de um despacho pode passar de `end` em até 63
                // elementos, que a submissão seguinte recalcula com o mesmo valor (inofensivo).
                GemmParams p{static_cast<uint32_t>(m), static_cast<uint32_t>(n), static_cast<uint32_t>(k),
                             static_cast<uint32_t>(base)};
                fn.vkCmdPushConstants(cb, gemm_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
                fn.vkCmdDispatch(cb, static_cast<uint32_t>((chunk + kKernelLocalSize - 1) / kKernelLocalSize), 1, 1);
            }
        });
        if (!s.is_ok())
            return s;
        const auto t = last_device_time_ms();
        timed = timed && t.has_value();
        device_ms += t.value_or(0.0);
    }
    set_last_device_time(timed ? std::optional<double>(device_ms) : std::nullopt);
    return Status::ok();
}

Status VulkanDevice::do_gemm_dtype(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a_base,
                                   const Buffer &b_base, Buffer &c_base) {
    std::lock_guard lock(op_mutex_);
    if (Status s = check_alive(); !s.is_ok())
        return s;
    // `RODA_VULKAN_NO_GEMM_HALF` não é lido aqui: ele zera `has_gemm_f16`/`has_gemm_bf16` no probe, e `Device::gemm` (base) recusa
    // antes de chegar neste método (teste `conformance_vulkan` e `cli_cases`).
    // Como em do_gemm: as três matrizes têm de caber no que um kernel enxerga. O tamanho visto pelo shader é o arredondado a
    // múltiplo de 4 bytes (é o tamanho do VkBuffer; veja do_create_buffer).
    const uint64_t range = std::min<uint64_t>(props_.limits.maxStorageBufferRange, UINT32_MAX);
    const auto padded = [](uint64_t elements) { return (elements * sizeof(uint16_t) + 3u) & ~uint64_t{3}; };
    const uint64_t a_bytes = padded(static_cast<uint64_t>(m) * k), b_bytes = padded(static_cast<uint64_t>(k) * n),
                   c_bytes = padded(static_cast<uint64_t>(m) * n);
    if (a_bytes > range || b_bytes > range || c_bytes > range)
        return Status(Errc::not_supported,
                      std::format("{}: gemm {} {}x{}x{} needs a matrix above what a kernel can see ({} bytes)",
                                  info().id, dtype_name(dtype), m, n, k, range));
    if (Status s = ensure_kernel(gemm_half_, kGemmHalfSpirv, sizeof kGemmHalfSpirv, 3, sizeof(GemmHalfParams), "gemm_half");
        !s.is_ok())
        return s;
    const auto &a = static_cast<const VulkanBuffer &>(a_base);
    const auto &b = static_cast<const VulkanBuffer &>(b_base);
    auto &c = static_cast<VulkanBuffer &>(c_base);
    const VkDescriptorBufferInfo infos[3] = {{a.buffer, 0, a_bytes}, {b.buffer, 0, b_bytes}, {c.buffer, 0, c_bytes}};
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (Status s = bind_kernel(gemm_half_, infos, set); !s.is_ok())
        return s;

    // A unidade de trabalho é o PAR de elementos de C (uma palavra): cada invocação calcula dois, cada um com k multiplicações.
    const uint64_t pairs = (static_cast<uint64_t>(m) * n + 1) / 2;
    const uint64_t per_submit = std::max<uint64_t>(1, kGemmMacsPerSubmit / (2 * static_cast<uint64_t>(k)));
    const uint64_t per_dispatch = static_cast<uint64_t>(props_.limits.maxComputeWorkGroupCount[0]) * kKernelLocalSize;
    const uint32_t dtype_code = static_cast<uint32_t>(dtype);
    double device_ms = 0.0;
    bool timed = true;
    for (uint64_t first = 0; first < pairs; first += per_submit) {
        const uint64_t end = std::min(pairs, first + per_submit);
        Status s = submit_and_wait([&](VkCommandBuffer cb) {
            fn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, gemm_half_.pipeline);
            fn.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, gemm_half_.layout, 0, 1, &set, 0, nullptr);
            for (uint64_t base = first; base < end; base += per_dispatch) {
                const uint64_t chunk = std::min(per_dispatch, end - base);
                // O shader só para em m*n; a última fatia de um despacho pode passar de `end` em até 63 pares, que a
                // submissão seguinte recalcula com o mesmo valor: cada palavra tem um escritor só, então é inofensivo.
                GemmHalfParams p{static_cast<uint32_t>(m), static_cast<uint32_t>(n), static_cast<uint32_t>(k),
                                 static_cast<uint32_t>(base), dtype_code};
                fn.vkCmdPushConstants(cb, gemm_half_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
                fn.vkCmdDispatch(cb, static_cast<uint32_t>((chunk + kKernelLocalSize - 1) / kKernelLocalSize), 1, 1);
            }
        });
        if (!s.is_ok())
            return s;
        const auto t = last_device_time_ms();
        timed = timed && t.has_value();
        device_ms += t.value_or(0.0);
    }
    set_last_device_time(timed ? std::optional<double>(device_ms) : std::nullopt);
    return Status::ok();
}

Status VulkanDevice::do_dense(std::size_t m, std::size_t n, std::size_t k, const Buffer &a_base, const Buffer &b_base,
                              const Buffer *bias_base, Activation act, Buffer &c_base) {
    std::lock_guard lock(op_mutex_);
    if (Status s = check_alive(); !s.is_ok())
        return s;
    // Como em do_gemm: o shader enxerga cada matriz inteira e indexa com 32 bits. O viés tem n floats e n <= m*n.
    const uint64_t range = std::min<uint64_t>(props_.limits.maxStorageBufferRange, UINT32_MAX);
    const uint64_t a_bytes = static_cast<uint64_t>(m) * k * sizeof(float), b_bytes = static_cast<uint64_t>(k) * n * sizeof(float),
                   c_bytes = static_cast<uint64_t>(m) * n * sizeof(float);
    if (a_bytes > range || b_bytes > range || c_bytes > range)
        return Status(Errc::not_supported,
                      std::format("{}: dense {}x{}x{} needs a matrix above what a kernel can see ({} bytes)",
                                  info().id, m, n, k, range));
    if (Status s = ensure_kernel(dense_, kDenseSpirv, sizeof kDenseSpirv, 4, sizeof(DenseParams), "dense"); !s.is_ok())
        return s;
    const auto &a = static_cast<const VulkanBuffer &>(a_base);
    const auto &b = static_cast<const VulkanBuffer &>(b_base);
    auto &c = static_cast<VulkanBuffer &>(c_base);
    // Todo binding precisa de um buffer válido: sem viés, vai o de A, que o shader não lê (o bit do viés fica zero).
    const VkDescriptorBufferInfo bias_info =
        bias_base != nullptr
            ? VkDescriptorBufferInfo{static_cast<const VulkanBuffer &>(*bias_base).buffer, 0, static_cast<uint64_t>(n) * sizeof(float)}
            : VkDescriptorBufferInfo{a.buffer, 0, a_bytes};
    const VkDescriptorBufferInfo infos[4] = {{a.buffer, 0, a_bytes}, {b.buffer, 0, b_bytes}, bias_info, {c.buffer, 0, c_bytes}};
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (Status s = bind_kernel(dense_, infos, set); !s.is_ok())
        return s;
    const uint32_t flags = (bias_base != nullptr ? kDenseFlagBias : 0u) | (static_cast<uint32_t>(act) << kDenseActShift);

    const uint64_t total = static_cast<uint64_t>(m) * n; // elementos de C
    // Elementos de C por submissão (cada um custa k multiplicações) e por despacho (limite de grupos), como no gemm.
    const uint64_t per_submit = std::max<uint64_t>(1, kGemmMacsPerSubmit / k);
    const uint64_t per_dispatch = static_cast<uint64_t>(props_.limits.maxComputeWorkGroupCount[0]) * kKernelLocalSize;
    double device_ms = 0.0;
    bool timed = true;
    for (uint64_t first = 0; first < total; first += per_submit) {
        const uint64_t end = std::min(total, first + per_submit);
        Status s = submit_and_wait([&](VkCommandBuffer cb) {
            fn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, dense_.pipeline);
            fn.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, dense_.layout, 0, 1, &set, 0, nullptr);
            for (uint64_t base = first; base < end; base += per_dispatch) {
                const uint64_t chunk = std::min(per_dispatch, end - base);
                // Como no gemm: a última fatia pode passar de `end` em até 63 elementos, que a submissão seguinte
                // recalcula com o mesmo valor (as entradas não mudam: c nunca é a, b nem o viés).
                DenseParams p{static_cast<uint32_t>(m), static_cast<uint32_t>(n), static_cast<uint32_t>(k),
                              static_cast<uint32_t>(base), flags};
                fn.vkCmdPushConstants(cb, dense_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
                fn.vkCmdDispatch(cb, static_cast<uint32_t>((chunk + kKernelLocalSize - 1) / kKernelLocalSize), 1, 1);
            }
        });
        if (!s.is_ok())
            return s;
        const auto t = last_device_time_ms();
        timed = timed && t.has_value();
        device_ms += t.value_or(0.0);
    }
    set_last_device_time(timed ? std::optional<double>(device_ms) : std::nullopt);
    return Status::ok();
}

Status VulkanDevice::do_dense_dtype(DType dtype, std::size_t m, std::size_t n, std::size_t k, const Buffer &a_base,
                                    const Buffer &b_base, const Buffer *bias_base, Activation act, Buffer &c_base) {
    std::lock_guard lock(op_mutex_);
    if (Status s = check_alive(); !s.is_ok())
        return s;
    // `RODA_VULKAN_NO_DENSE_HALF` não é lido aqui: ele zera `has_dense_f16`/`has_dense_bf16` no probe, e `Device::dense` (base) recusa
    // antes de chegar neste método. Como em do_gemm_dtype: as matrizes têm de caber no que um kernel enxerga, e o tamanho visto pelo
    // shader é o arredondado a múltiplo de 4 bytes (o tamanho do VkBuffer; veja do_create_buffer). O viés tem n elementos de 16 bits.
    const uint64_t range = std::min<uint64_t>(props_.limits.maxStorageBufferRange, UINT32_MAX);
    const auto padded = [](uint64_t elements) { return (elements * sizeof(uint16_t) + 3u) & ~uint64_t{3}; };
    const uint64_t a_bytes = padded(static_cast<uint64_t>(m) * k), b_bytes = padded(static_cast<uint64_t>(k) * n),
                   c_bytes = padded(static_cast<uint64_t>(m) * n), bias_bytes = padded(n);
    if (a_bytes > range || b_bytes > range || c_bytes > range)
        return Status(Errc::not_supported,
                      std::format("{}: dense {} {}x{}x{} needs a matrix above what a kernel can see ({} bytes)",
                                  info().id, dtype_name(dtype), m, n, k, range));
    if (Status s = ensure_kernel(dense_half_, kDenseHalfSpirv, sizeof kDenseHalfSpirv, 4, sizeof(DenseHalfParams), "dense_half");
        !s.is_ok())
        return s;
    const auto &a = static_cast<const VulkanBuffer &>(a_base);
    const auto &b = static_cast<const VulkanBuffer &>(b_base);
    auto &c = static_cast<VulkanBuffer &>(c_base);
    // Todo binding precisa de um buffer válido: sem viés, vai o de A, que o shader não lê (o bit do viés fica zero).
    const VkDescriptorBufferInfo bias_info = bias_base != nullptr
                                                 ? VkDescriptorBufferInfo{static_cast<const VulkanBuffer &>(*bias_base).buffer, 0, bias_bytes}
                                                 : VkDescriptorBufferInfo{a.buffer, 0, a_bytes};
    const VkDescriptorBufferInfo infos[4] = {{a.buffer, 0, a_bytes}, {b.buffer, 0, b_bytes}, bias_info, {c.buffer, 0, c_bytes}};
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (Status s = bind_kernel(dense_half_, infos, set); !s.is_ok())
        return s;
    const uint32_t flags = (bias_base != nullptr ? kDenseFlagBias : 0u) | (static_cast<uint32_t>(act) << kDenseActShift);

    // A unidade de trabalho é o PAR de elementos de C (uma palavra): cada invocação calcula dois, cada um com k multiplicações.
    const uint64_t pairs = (static_cast<uint64_t>(m) * n + 1) / 2;
    const uint64_t per_submit = std::max<uint64_t>(1, kGemmMacsPerSubmit / (2 * static_cast<uint64_t>(k)));
    const uint64_t per_dispatch = static_cast<uint64_t>(props_.limits.maxComputeWorkGroupCount[0]) * kKernelLocalSize;
    const uint32_t dtype_code = static_cast<uint32_t>(dtype);
    double device_ms = 0.0;
    bool timed = true;
    for (uint64_t first = 0; first < pairs; first += per_submit) {
        const uint64_t end = std::min(pairs, first + per_submit);
        Status s = submit_and_wait([&](VkCommandBuffer cb) {
            fn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, dense_half_.pipeline);
            fn.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, dense_half_.layout, 0, 1, &set, 0, nullptr);
            for (uint64_t base = first; base < end; base += per_dispatch) {
                const uint64_t chunk = std::min(per_dispatch, end - base);
                // Como no gemm_half: a última fatia pode passar de `end` em até 63 pares, que a submissão seguinte recalcula com o
                // mesmo valor (cada palavra tem um escritor só, e c nunca é a, b nem o viés), então é inofensivo.
                DenseHalfParams p{static_cast<uint32_t>(m), static_cast<uint32_t>(n), static_cast<uint32_t>(k),
                                  static_cast<uint32_t>(base), dtype_code, flags};
                fn.vkCmdPushConstants(cb, dense_half_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
                fn.vkCmdDispatch(cb, static_cast<uint32_t>((chunk + kKernelLocalSize - 1) / kKernelLocalSize), 1, 1);
            }
        });
        if (!s.is_ok())
            return s;
        const auto t = last_device_time_ms();
        timed = timed && t.has_value();
        device_ms += t.value_or(0.0);
    }
    set_last_device_time(timed ? std::optional<double>(device_ms) : std::nullopt);
    return Status::ok();
}

Status VulkanDevice::reduce_pass(VkBuffer in, VkDeviceSize in_offset, uint64_t count, VkBuffer out, uint64_t out_off) {
    const uint64_t groups = (count + kReduceChunk - 1) / kReduceChunk;
    const VkDescriptorBufferInfo infos[2] = {{in, in_offset, count * sizeof(float)},
                                             {out, 0, (out_off + groups) * sizeof(float)}};
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (Status s = bind_kernel(reduce_, infos, set); !s.is_ok())
        return s;
    const uint64_t per_dispatch = static_cast<uint64_t>(props_.limits.maxComputeWorkGroupCount[0]) * kKernelLocalSize;
    return submit_and_wait([&](VkCommandBuffer cb) {
        fn.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, reduce_.pipeline);
        fn.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, reduce_.layout, 0, 1, &set, 0, nullptr);
        for (uint64_t base = 0; base < groups; base += per_dispatch) {
            const uint64_t chunk = std::min(per_dispatch, groups - base);
            ReduceParams p{static_cast<uint32_t>(count), static_cast<uint32_t>(base), static_cast<uint32_t>(out_off)};
            fn.vkCmdPushConstants(cb, reduce_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
            fn.vkCmdDispatch(cb, static_cast<uint32_t>((chunk + kKernelLocalSize - 1) / kKernelLocalSize), 1, 1);
        }
    });
}

Status VulkanDevice::do_reduce_sum(const Buffer &x_base, std::size_t n, Buffer &out_base) {
    std::lock_guard lock(op_mutex_);
    if (Status s = check_alive(); !s.is_ok())
        return s;
    const auto &x = static_cast<const VulkanBuffer &>(x_base);
    auto &out = static_cast<VulkanBuffer &>(out_base);
    // Soma em árvore: x -> t0 (n/64 valores) -> t1 -> t0 -> ... até sobrar um, copiado para out[0] no fim
    // (x é lido inteiro antes de out ser escrito: os dois podem ser o mesmo buffer).
    const uint64_t n0 = (static_cast<uint64_t>(n) + kReduceChunk - 1) / kReduceChunk;
    const uint64_t n1 = (n0 + kReduceChunk - 1) / kReduceChunk;
    const uint64_t range = std::min<uint64_t>(props_.limits.maxStorageBufferRange, UINT32_MAX);
    if (n0 * sizeof(float) > range)
        return Status(Errc::not_supported, std::format("{}: reduce_sum of {} elements exceeds what a kernel can see", info().id, n));
    if (Status s = ensure_kernel(reduce_, kReduceSpirv, sizeof kReduceSpirv, 2, sizeof(ReduceParams), "reduce"); !s.is_ok())
        return s;

    VkBuffer t[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkDeviceMemory tm[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    const uint64_t tn[2] = {n0, n1};
    auto free_scratch = [&] {
        for (int i = 0; i < 2; ++i) {
            fn.vkDestroyBuffer(dev_, t[i], nullptr);
            fn.vkFreeMemory(dev_, tm[i], nullptr);
        }
    };
    const VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    for (int i = 0; i < 2; ++i) {
        VkMemoryPropertyFlags flags = 0;
        Status s = alloc_raw(tn[i] * sizeof(float), usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, t[i], tm[i], flags);
        if (s.code() == Errc::not_supported)
            s = alloc_raw(tn[i] * sizeof(float), usage, 0, t[i], tm[i], flags);
        if (!s.is_ok()) {
            free_scratch();
            return s;
        }
    }
    double device_ms = 0.0;
    bool timed = true;
    auto account = [&] {
        const auto ms = last_device_time_ms();
        timed = timed && ms.has_value();
        device_ms += ms.value_or(0.0);
    };
    // Primeiro passo: x em janelas (o kernel só enxerga maxStorageBufferRange bytes), cada uma múltipla de um pedaço.
    const uint64_t align = std::max<uint64_t>(props_.limits.minStorageBufferOffsetAlignment, sizeof(float));
    uint64_t window_elems = saxpy_window_bytes() / sizeof(float);
    const uint64_t step = std::lcm(kReduceChunk, align / sizeof(float) ? align / sizeof(float) : 1);
    window_elems = std::max<uint64_t>(window_elems / step * step, step);
    Status s = Status::ok();
    for (uint64_t first = 0; first < n && s.is_ok(); first += window_elems) {
        const uint64_t count = std::min<uint64_t>(window_elems, n - first);
        s = reduce_pass(x.buffer, first * sizeof(float), count, t[0], first / kReduceChunk);
        if (s.is_ok())
            account();
    }
    // Demais passos: alterna t0 e t1 (cada um cabe inteiro numa janela: n0 * 4 <= range).
    int cur = 0;
    uint64_t count = n0;
    while (s.is_ok() && count > 1) {
        s = reduce_pass(t[cur], 0, count, t[1 - cur], 0);
        if (s.is_ok())
            account();
        count = (count + kReduceChunk - 1) / kReduceChunk;
        cur = 1 - cur;
    }
    if (s.is_ok()) {
        s = submit_and_wait([&](VkCommandBuffer cb) {
            VkBufferCopy region{0, 0, sizeof(float)};
            fn.vkCmdCopyBuffer(cb, t[cur], out.buffer, 1, &region);
        });
        if (s.is_ok())
            account();
    }
    if (s.code() != Errc::device_lost && s.code() != Errc::timeout)
        free_scratch(); // dispositivo quebrado: o trabalho pode estar pendente, não é seguro liberar
    if (s.is_ok())
        set_last_device_time(timed ? std::optional<double>(device_ms) : std::nullopt);
    return s;
}

Status VulkanDevice::do_copy(const Buffer &src_base, std::size_t src_offset, Buffer &dst_base, std::size_t dst_offset,
                             std::size_t bytes) {
    std::lock_guard lock(op_mutex_);
    if (Status s = check_alive(); !s.is_ok())
        return s;
    const auto &src = static_cast<const VulkanBuffer &>(src_base);
    auto &dst = static_cast<VulkanBuffer &>(dst_base);
    return submit_and_wait([&](VkCommandBuffer cb) {
        VkBufferCopy region{src_offset, dst_offset, bytes};
        fn.vkCmdCopyBuffer(cb, src.buffer, dst.buffer, 1, &region);
    });
}

Status VulkanDevice::do_fill(Buffer &dst_base, std::size_t offset, std::size_t bytes, uint32_t pattern) {
    std::lock_guard lock(op_mutex_);
    if (Status s = check_alive(); !s.is_ok())
        return s;
    auto &dst = static_cast<VulkanBuffer &>(dst_base);
    return submit_and_wait(
        [&](VkCommandBuffer cb) { fn.vkCmdFillBuffer(cb, dst.buffer, offset, bytes, pattern); });
}

/**
 * @brief Tipo do RODA a partir do tipo do Vulkan.
 * @param t Tipo do Vulkan.
 * @return O equivalente; desconhecido vira ::roda::DeviceType::other.
 */
DeviceType map_type(VkPhysicalDeviceType t) {
    switch (t) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return DeviceType::discrete_gpu;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return DeviceType::integrated_gpu;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return DeviceType::virtual_gpu;
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return DeviceType::cpu;
    default: return DeviceType::other;
    }
}

/** @brief Descobre os VkPhysicalDevice e abre os que têm fila de computação. */
class VulkanBackend final : public Backend {
public:
    std::string_view name() const noexcept override { return "vulkan"; }

    Result<std::vector<std::unique_ptr<Device>>> probe() override {
        skipped_.clear();
        auto ctx_r = create_context();
        if (!ctx_r.is_ok())
            return ctx_r.status();
        std::shared_ptr<VkContext> ctx = std::move(ctx_r).value();

        uint32_t count = 0;
        if (Status s = vk_status(ctx->fn.vkEnumeratePhysicalDevices(ctx->instance, &count, nullptr),
                                 "vkEnumeratePhysicalDevices");
            !s.is_ok())
            return Status(Errc::unavailable, s.message());
        std::vector<VkPhysicalDevice> phys(count);
        if (count) {
            VkResult r = ctx->fn.vkEnumeratePhysicalDevices(ctx->instance, &count, phys.data());
            if (r != VK_SUCCESS && r != VK_INCOMPLETE)
                return Status(Errc::unavailable, vk_status(r, "vkEnumeratePhysicalDevices").message());
            phys.resize(count);
        }

        std::vector<std::unique_ptr<Device>> out;
        for (VkPhysicalDevice pd : phys) {
            auto dev = open_one(ctx, pd, static_cast<uint32_t>(out.size()));
            if (dev.is_ok())
                out.push_back(std::move(dev).value());
        }
        return out;
    }

private:
    /**
     * @brief Memória que este processo ainda pode usar num heap (VK_EXT_memory_budget).
     * @param ctx Instância. @param pd Aparelho. @param heap Índice do heap.
     * @return Bytes, ou 0 se o driver não tem a extensão ou a instância é 1.0.
     */
    static uint64_t heap_budget(const std::shared_ptr<VkContext> &ctx, VkPhysicalDevice pd, uint32_t heap) {
        if (!ctx->fn.vkEnumerateDeviceExtensionProperties || !ctx->fn.vkGetPhysicalDeviceMemoryProperties2 ||
            ctx->instance_version < VK_API_VERSION_1_1)
            return 0;
        uint32_t n = 0;
        ctx->fn.vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> exts(n);
        ctx->fn.vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, exts.data());
        const bool has = std::any_of(exts.begin(), exts.begin() + n, [](const VkExtensionProperties &e) {
            return std::strcmp(e.extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) == 0;
        });
        if (!has)
            return 0;
        VkPhysicalDeviceMemoryBudgetPropertiesEXT b{};
        b.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
        VkPhysicalDeviceMemoryProperties2 m2{};
        m2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
        m2.pNext = &b;
        ctx->fn.vkGetPhysicalDeviceMemoryProperties2(pd, &m2);
        const uint64_t used = b.heapUsage[heap];
        return b.heapBudget[heap] > used ? b.heapBudget[heap] - used : 0;
    }

    /**
     * @brief Endereço PCI do aparelho (VK_EXT_pci_bus_info), no formato `dddd:bb:ss.f` do `lspci` e do `PCI_SLOT_NAME` do kernel (D-054).
     * @param ctx Instância. @param pd Aparelho.
     * @return O endereço, ou vazio se a instância é 1.0, o driver não anuncia a extensão (lavapipe, CPU) ou as funções faltam.
     */
    static std::string pci_address_of(const std::shared_ptr<VkContext> &ctx, VkPhysicalDevice pd) {
        if (!ctx->fn.vkEnumerateDeviceExtensionProperties || !ctx->fn.vkGetPhysicalDeviceProperties2 ||
            ctx->instance_version < VK_API_VERSION_1_1)
            return {};
        uint32_t n = 0;
        ctx->fn.vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> exts(n);
        ctx->fn.vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, exts.data());
        const bool has = std::any_of(exts.begin(), exts.begin() + n, [](const VkExtensionProperties &e) {
            return std::strcmp(e.extensionName, VK_EXT_PCI_BUS_INFO_EXTENSION_NAME) == 0;
        });
        if (!has)
            return {};
        VkPhysicalDevicePCIBusInfoPropertiesEXT pci{};
        pci.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT;
        VkPhysicalDeviceProperties2 p2{};
        p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        p2.pNext = &pci;
        ctx->fn.vkGetPhysicalDeviceProperties2(pd, &p2);
        return std::format("{:04x}:{:02x}:{:02x}.{:x}", pci.pciDomain, pci.pciBus, pci.pciDevice, pci.pciFunction);
    }

    /**
     * @brief Abre um dispositivo físico.
     * @param ctx Instância. @param pd O aparelho. @param index Índice que ele terá no id.
     * @return O dispositivo; em erro, o motivo também vai para ::roda::Backend::skipped.
     */
    Result<std::unique_ptr<Device>> open_one(const std::shared_ptr<VkContext> &ctx, VkPhysicalDevice pd,
                                             uint32_t index) {
        VkPhysicalDeviceProperties props;
        ctx->fn.vkGetPhysicalDeviceProperties(pd, &props);
        DeviceInfo info;
        info.id = std::format("vulkan:{}", index);
        info.backend = "vulkan";
        info.name = props.deviceName;
        info.type = map_type(props.deviceType);
        info.vendor_id = props.vendorID;
        info.device_id = props.deviceID;
        info.pci_address = pci_address_of(ctx, pd);
        info.api_version = vk_version_string(props.apiVersion);
        info.is_software = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
        info.max_workgroup_size = props.limits.maxComputeWorkGroupInvocations;

        info.max_kernel_buffer_bytes = props.limits.maxStorageBufferRange;
        const bool v12 = ctx->instance_version >= VK_API_VERSION_1_2 && props.apiVersion >= VK_API_VERSION_1_2;
        if (v12 && ctx->fn.vkGetPhysicalDeviceProperties2) {
            VkPhysicalDeviceDriverProperties drv{};
            drv.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
            VkPhysicalDeviceSubgroupProperties sub{};
            sub.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
            sub.pNext = &drv;
            VkPhysicalDeviceMaintenance3Properties m3{};
            m3.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES;
            m3.pNext = &sub;
            VkPhysicalDeviceProperties2 p2{};
            p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            p2.pNext = &m3;
            ctx->fn.vkGetPhysicalDeviceProperties2(pd, &p2);
            info.driver = std::format("{} {}", drv.driverName, drv.driverInfo);
            info.subgroup_size = sub.subgroupSize;
            info.max_allocation_bytes = m3.maxMemoryAllocationSize;
        }
        if (info.driver.empty())
            info.driver = std::format("driverVersion 0x{:x}", props.driverVersion);
        if (ctx->fn.vkGetPhysicalDeviceFeatures) {
            VkPhysicalDeviceFeatures f{};
            ctx->fn.vkGetPhysicalDeviceFeatures(pd, &f);
            info.supports_fp64 = f.shaderFloat64 == VK_TRUE;
        }
        if (v12 && ctx->fn.vkGetPhysicalDeviceFeatures2) {
            VkPhysicalDeviceVulkan12Features f12{};
            f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
            VkPhysicalDeviceFeatures2 f2{};
            f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            f2.pNext = &f12;
            ctx->fn.vkGetPhysicalDeviceFeatures2(pd, &f2);
            info.supports_fp16 = f12.shaderFloat16 == VK_TRUE;
            info.supports_int8 = f12.shaderInt8 == VK_TRUE;
        }

        VkPhysicalDeviceMemoryProperties mem;
        ctx->fn.vkGetPhysicalDeviceMemoryProperties(pd, &mem);
        uint64_t local = 0, any = 0;
        uint32_t local_heap = UINT32_MAX;
        for (uint32_t i = 0; i < mem.memoryHeapCount; ++i) {
            any = std::max<uint64_t>(any, mem.memoryHeaps[i].size);
            if ((mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && mem.memoryHeaps[i].size > local) {
                local = mem.memoryHeaps[i].size;
                local_heap = i;
            }
        }
        info.device_local_bytes = local ? local : any;
        if (local_heap != UINT32_MAX)
            info.free_bytes_at_probe = heap_budget(ctx, pd, local_heap);

        auto skip = [&](Status s) -> Result<std::unique_ptr<Device>> {
            skipped_.push_back(std::format("{}: {}", info.name, s.to_string()));
            log(LogLevel::warn, "vulkan: {} ignorado: {}", info.name, s.to_string());
            return s;
        };

        uint32_t nfam = 0;
        ctx->fn.vkGetPhysicalDeviceQueueFamilyProperties(pd, &nfam, nullptr);
        std::vector<VkQueueFamilyProperties> fams(nfam);
        ctx->fn.vkGetPhysicalDeviceQueueFamilyProperties(pd, &nfam, fams.data());
        int family = -1;
        for (uint32_t i = 0; i < nfam; ++i) {
            if (fams[i].queueCount > 0 && (fams[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
                family = static_cast<int>(i);
                break;
            }
        }
        if (family < 0)
            return skip(Status(Errc::not_supported, "no compute queue"));

        const float prio = 1.0f;
        VkDeviceQueueCreateInfo qci{};
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = static_cast<uint32_t>(family);
        qci.queueCount = 1;
        qci.pQueuePriorities = &prio;
        VkDeviceCreateInfo dci{};
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        VkDevice vkdev = VK_NULL_HANDLE;
        if (Status s = vk_status(ctx->fn.vkCreateDevice(pd, &dci, nullptr, &vkdev), "vkCreateDevice"); !s.is_ok())
            return skip(s);

        uint64_t budget = static_cast<uint64_t>(static_cast<double>(info.device_local_bytes) * kVkBudgetFraction);
        if (info.free_bytes_at_probe)
            budget = std::min(budget, info.free_bytes_at_probe); // outro programa já usa parte da VRAM
        const uint32_t ts_bits = fams[static_cast<uint32_t>(family)].timestampValidBits;
        info.has_device_timer = ts_bits > 0 && props.limits.timestampPeriod > 0.0f;
        info.has_reduce_sum = true;
        info.has_gemm = !env_flag("RODA_VULKAN_NO_GEMM"); // mesma variável que o dispositivo lê em do_gemm
        info.has_gemm_f16 = info.has_gemm_bf16 = !env_flag("RODA_VULKAN_NO_GEMM_HALF"); // a base recusa o gemm de meia precisão por esta capacidade (D-026)
        info.has_dense = !env_flag("RODA_VULKAN_NO_DENSE"); // sem o anúncio, Device::dense recusa antes de chegar a do_dense (D-034)
        info.has_dense_f16 = info.has_dense_bf16 = !env_flag("RODA_VULKAN_NO_DENSE_HALF"); // a base recusa o dense de meia precisão por esta capacidade (D-066)
        auto dev = std::make_unique<VulkanDevice>(std::move(info), budget, ctx, vkdev, static_cast<uint32_t>(family),
                                                  props, mem, ts_bits);
        if (Status s = dev->init(); !s.is_ok()) {
            std::string name = dev->info().name;
            skipped_.push_back(std::format("{}: {}", name, s.to_string()));
            log(LogLevel::warn, "vulkan: {} ignorado: {}", name, s.to_string());
            return s;
        }
        return std::unique_ptr<Device>(std::move(dev));
    }
};

} // namespace

std::unique_ptr<Backend> make_vulkan_backend() { return std::make_unique<VulkanBackend>(); }

} // namespace roda
