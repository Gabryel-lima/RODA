/**
 * @file roda_c.h
 * @brief API em C do RODA: o ponto de ligação para outras linguagens e para frameworks de ML (D-021).
 * @details Biblioteca `libroda.so`. Sem exceções e sem tipos de C++: toda função devolve um código
 * ::roda_status (0 = sucesso) e a explicação do último erro fica em ::roda_last_error.
 *
 * Ordem de uso: ::roda_create, zero ou mais ::roda_add_remote, ::roda_start, depois ::roda_matmul /
 * ::roda_bmm quantas vezes quiser, e ::roda_destroy.
 *
 * Posse de memória: o chamador é dono de todas as matrizes e estruturas que passa; a biblioteca só as usa
 * durante a chamada. O contexto é da biblioteca e só sai com ::roda_destroy.
 *
 * Threads: um contexto atende uma chamada de cada vez (as chamadas são serializadas por dentro); o
 * paralelismo entre dispositivos acontece dentro de cada chamada.
 *
 * Matrizes: ordem de linhas (row-major), como o padrão do NumPy e do PyTorch. ::roda_matmul e ::roda_bmm usam float de 32
 * bits; ::roda_matmul_t e ::roda_bmm_t aceitam também meia precisão (fp16 e bf16, D-026), com A, B e C no mesmo tipo.
 */
#ifndef RODA_C_H
#define RODA_C_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Marca os símbolos exportados pela biblioteca. */
#define RODA_API __attribute__((visibility("default")))

/** @brief Códigos de retorno; os valores são os de `roda::Errc` e não mudam entre versões. */
typedef enum roda_status {
    RODA_OK = 0,               /**< Sem erro. */
    RODA_INVALID_ARGUMENT = 1, /**< Argumento inválido (NULL, dimensão 0, tamanho errado, id desconhecido). */
    RODA_UNAVAILABLE = 2,      /**< Nenhum dispositivo serve, ou o contexto ainda não foi iniciado. */
    RODA_NOT_SUPPORTED = 3,    /**< A operação passa de um limite do RODA (ex.: uma linha maior que um gemm). */
    RODA_OUT_OF_MEMORY = 4,    /**< Passaria do orçamento de memória dos dispositivos. */
    RODA_TIMEOUT = 5,          /**< Um dispositivo não respondeu no prazo. */
    RODA_DEVICE_LOST = 6,      /**< Um dispositivo (ou a conexão com ele) caiu e não havia outro para tentar. */
    RODA_BACKEND_ERROR = 7,    /**< Erro do driver ou da API do dispositivo. */
    RODA_CANCELLED = 8,        /**< A tarefa foi cancelada (contexto sendo destruído). */
    RODA_INTERNAL = 9          /**< Defeito do próprio RODA. */
} roda_status;

/** @brief Tipo dos elementos de uma matriz; os valores são os de `roda::DType` e não mudam entre versões. */
typedef enum roda_dtype {
    RODA_F32 = 0,  /**< float de 32 bits (IEEE 754 binary32): 4 bytes por elemento. */
    RODA_F16 = 1,  /**< meia precisão IEEE 754 binary16: 2 bytes por elemento. */
    RODA_BF16 = 2  /**< bfloat16: 2 bytes por elemento. */
} roda_dtype;

/** @brief Política da fila compartilhada do runtime (D-014); os valores são os de `roda::SchedPolicy` e não mudam entre versões. */
typedef enum roda_policy {
    RODA_POLICY_PULL = 0,       /**< Padrão (D-008): o dispositivo livre puxa a próxima tarefa. O lento pode pegar a última e atrasar o fim (a cauda). */
    RODA_POLICY_COST_AWARE = 1  /**< Na cauda, o dispositivo lento deixa o bloco para um mais rápido que terminaria antes (usa a média das tarefas já feitas; sem média, puxa). */
} roda_policy;

/** @brief Contexto: registro de dispositivos mais o runtime. Opaco. */
typedef struct roda_ctx roda_ctx;

/** @brief Tamanho dos campos de texto de ::roda_device_desc, em bytes, com o zero final. */
#define RODA_TEXT_MAX 128

/** @brief Descrição de um dispositivo (cópia; não aponta para dentro do contexto). */
typedef struct roda_device_desc {
    char id[RODA_TEXT_MAX];      /**< Id para seleção: "vulkan:0", "remote:1". Texto terminado em zero, cortado se não couber. */
    char name[RODA_TEXT_MAX];    /**< Nome dado pelo driver ("AMD Radeon RX 5700 (RADV NAVI10)"). */
    char backend[RODA_TEXT_MAX]; /**< Backend: "cpu", "vulkan", "remote". */
    char driver[RODA_TEXT_MAX];  /**< Driver e versão; vazio = desconhecido. */
    int32_t is_software;         /**< 1 se o cálculo roda na CPU (cpu:0, llvmpipe); 0 se é uma GPU de verdade. */
    int32_t has_gemm;            /**< 1 se o dispositivo multiplica matrizes em float32 (pode receber blocos de ::roda_matmul). */
    int32_t has_gemm_f16;        /**< 1 se multiplica em fp16 (pode receber blocos de ::roda_matmul_t com ::RODA_F16). */
    int32_t has_gemm_bf16;       /**< 1 se multiplica em bf16 (idem com ::RODA_BF16). */
    uint64_t memory_bytes;       /**< Memória própria do dispositivo, em bytes; 0 = desconhecida. */
    uint64_t budget_bytes;       /**< Quanto o RODA se permite usar nele, em bytes. */
    int32_t has_dense;           /**< 1 se calcula a camada densa (pode receber blocos de ::roda_model_forward; D-034). No fim da estrutura para os campos antigos não mudarem de posição (D-035). */
} roda_device_desc;

/** @brief Opções de ::roda_matmul e ::roda_bmm. Zere a estrutura inteira para o padrão. */
typedef struct roda_matmul_opts {
    uint32_t parts;                  /**< Blocos de linhas em ::roda_matmul; 0 = automático. Ignorado em ::roda_bmm. */
    int32_t gpu_only;                /**< 1 exclui a CPU e os drivers por software; 0 usa tudo. */
    uint32_t max_attempts;           /**< Tentativas por bloco, 1 a 16; 0 = padrão (2). */
    uint32_t only_count;             /**< Quantos ids há em `only`; 0 = todos os dispositivos. */
    const char *const *only;         /**< Se `only_count` > 0, só estes ids recebem trabalho; NULL com `only_count` > 0 é erro. */
} roda_matmul_opts;

/** @brief O que um dispositivo fez na última chamada (veja ::roda_last_share). */
typedef struct roda_share {
    char id[RODA_TEXT_MAX]; /**< Id do dispositivo. */
    uint64_t tasks;         /**< Blocos (ou matrizes do lote) que terminaram nele. */
    uint64_t rows;          /**< Linhas do resultado calculadas nele. */
    double busy_ms;         /**< Tempo somado das tarefas nele, em milissegundos (com subir e baixar os dados). */
} roda_share;

/**
 * @brief Versão da biblioteca.
 * @return Texto estático como "0.1.0-dev"; nunca NULL.
 */
RODA_API const char *roda_version(void);

/**
 * @brief Nome de um código de retorno.
 * @param status Código (qualquer inteiro).
 * @return Texto estático ("ok", "invalid_argument", ...); "unknown" para um valor fora da lista. Nunca NULL.
 */
RODA_API const char *roda_status_name(int status);

/**
 * @brief Cria um contexto vazio com os backends locais (CPU e, se compilado, Vulkan). Nada é sondado ainda.
 * @return O contexto, ou NULL se faltou memória. Destrua com ::roda_destroy.
 */
RODA_API roda_ctx *roda_create(void);

/**
 * @brief Acrescenta um servidor `roda serve` cujos dispositivos entram como "remote:N" (o segundo servidor,
 * "remote1:N"). Só antes de ::roda_start.
 * @param ctx Contexto (NULL devolve RODA_INVALID_ARGUMENT).
 * @param host Nome ou IP do servidor (NULL ou vazio é erro).
 * @param port Porta, 1 a 65535 (0 é erro).
 * @param key_file Caminho da chave compartilhada (`roda keygen`); NULL ou ilegível é erro.
 * @param timeout_ms Prazo de cada pedido em milissegundos, 500 a 600000; 0 = padrão (30000).
 * @return RODA_OK ou o código do erro; a explicação fica em ::roda_last_error.
 */
RODA_API int roda_add_remote(roda_ctx *ctx, const char *host, uint16_t port, const char *key_file, int timeout_ms);

/**
 * @brief Define por quanto tempo os servidores acrescentados **depois** desta chamada tentam reconectar depois de uma queda (D-022). Só antes de ::roda_start.
 * @details 0 (o padrão) = nunca reconecta (o cabo: a queda corta). Acima de 0, um dispositivo remoto que cai fica **suspenso** no runtime enquanto a reconexão tenta (com recuo);
 * a operação que viu a queda falha, as outras esperam; voltando, o que vivia só no servidor (tensores e modelos residentes) **se perdeu** e usá-lo dá RODA_DEVICE_LOST.
 * @param ctx Contexto (NULL devolve RODA_INVALID_ARGUMENT).
 * @param seconds Janela, 0 a 3600.
 * @return RODA_OK ou o código do erro; a explicação fica em ::roda_last_error.
 */
RODA_API int roda_set_reconnect(roda_ctx *ctx, int seconds);

/**
 * @brief Escolhe a política da fila compartilhada (D-014). Só antes de ::roda_start; o padrão é ::RODA_POLICY_PULL.
 * @details Vale para os blocos de ::roda_matmul, ::roda_bmm e dos modelos: com ::RODA_POLICY_COST_AWARE o dispositivo lento deixa a cauda para um mais rápido
 * que terminaria antes. Não muda o resultado das contas, só quem calcula cada bloco. Se compensa depende das máquinas: meça com os seus dispositivos.
 * @param ctx Contexto (NULL devolve RODA_INVALID_ARGUMENT).
 * @param policy Um valor de ::roda_policy; outro valor é RODA_INVALID_ARGUMENT.
 * @return RODA_OK ou o código do erro; a explicação fica em ::roda_last_error.
 */
RODA_API int roda_set_policy(roda_ctx *ctx, int policy);

/**
 * @brief Política em uso: a do runtime depois de ::roda_start, a configurada antes dele.
 * @param ctx Contexto.
 * @return Um valor de ::roda_policy; -1 se `ctx` é NULL.
 */
RODA_API int roda_policy_get(const roda_ctx *ctx);

/**
 * @brief Sonda os dispositivos (locais e remotos) e liga o runtime. Chame uma vez.
 * @param ctx Contexto (NULL devolve RODA_INVALID_ARGUMENT).
 * @return RODA_OK; RODA_UNAVAILABLE se nenhum dispositivo foi aberto; RODA_INVALID_ARGUMENT se já foi iniciado.
 *         Um servidor remoto fora do ar não é erro aqui: ele só não contribui com dispositivos
 *         (veja ::roda_device_count).
 */
RODA_API int roda_start(roda_ctx *ctx);

/**
 * @brief Quantos dispositivos o contexto abriu.
 * @param ctx Contexto (NULL ou não iniciado devolve 0).
 * @return O número de dispositivos.
 */
RODA_API size_t roda_device_count(const roda_ctx *ctx);

/**
 * @brief Copia a descrição de um dispositivo.
 * @param ctx Contexto iniciado.
 * @param index Posição, de 0 a ::roda_device_count - 1.
 * @param out Recebe a descrição (NULL é erro).
 * @return RODA_OK, ou RODA_INVALID_ARGUMENT com índice fora da faixa.
 */
RODA_API int roda_device_get(const roda_ctx *ctx, size_t index, roda_device_desc *out);

/**
 * @brief Calcula `C = A·B` dividindo blocos de linhas entre os dispositivos. Bloqueia até terminar.
 * @param ctx Contexto iniciado.
 * @param m Linhas de A e de C (> 0).
 * @param n Colunas de B e de C (> 0).
 * @param k Colunas de A e linhas de B (> 0).
 * @param a A: `m*k` floats em ordem de linhas (NULL é erro).
 * @param b B: `k*n` floats em ordem de linhas (NULL é erro).
 * @param c Saída C: `m*n` floats; não pode sobrepor `a` nem `b`. Com erro, o conteúdo é indefinido.
 * @param opts Opções; NULL = padrão (todos os dispositivos, corte automático).
 * @return RODA_OK ou o código do erro; quem fez o quê fica em ::roda_last_share.
 */
RODA_API int roda_matmul(roda_ctx *ctx, size_t m, size_t n, size_t k, const float *a, const float *b, float *c,
                         const roda_matmul_opts *opts);

/**
 * @brief Como ::roda_matmul, em qualquer tipo de dado (D-026): A, B e C têm o mesmo tipo.
 * @param ctx Contexto iniciado.
 * @param dtype ::RODA_F32, ::RODA_F16 ou ::RODA_BF16; outro valor devolve RODA_INVALID_ARGUMENT.
 * @param m Linhas de A e de C (> 0). @param n Colunas de B e de C (> 0). @param k Colunas de A e linhas de B (> 0).
 * @param a A: `m*k` elementos do tipo (4 ou 2 bytes cada) em ordem de linhas (NULL é erro).
 * @param b B: `k*n` elementos (NULL é erro).
 * @param c Saída C: `m*n` elementos; não pode sobrepor `a` nem `b`. Com erro, o conteúdo é indefinido.
 * @param opts Opções; NULL = padrão. Só participam os dispositivos que anunciam o tipo
 *        (::roda_device_desc::has_gemm, `has_gemm_f16` ou `has_gemm_bf16`); sem nenhum, RODA_UNAVAILABLE.
 * @return RODA_OK ou o código do erro; quem fez o quê fica em ::roda_last_share.
 * @details Cada produto e a soma são em float32; só o resultado é arredondado ao tipo (ao mais próximo, empate no par).
 *          Os elementos de 16 bits são passados como `uint16_t` (os bits do tipo): a API não depende de um tipo de C
 *          para fp16 ou bf16.
 */
RODA_API int roda_matmul_t(roda_ctx *ctx, roda_dtype dtype, size_t m, size_t n, size_t k, const void *a, const void *b,
                           void *c, const roda_matmul_opts *opts);

/**
 * @brief Calcula `count` multiplicações independentes `C[i] = A[i]·B[i]`, uma tarefa por matriz.
 * @param ctx Contexto iniciado.
 * @param count Matrizes no lote, 1 a 4096.
 * @param m Linhas de cada A[i] e C[i] (> 0).
 * @param n Colunas de cada B[i] e C[i] (> 0).
 * @param k Colunas de cada A[i] e linhas de cada B[i] (> 0); `m*n*k` até 2^30.
 * @param a `count*m*k` floats: as A[i] em sequência (NULL é erro).
 * @param b `count*k*n` floats: as B[i] em sequência (NULL é erro).
 * @param c Saída: `count*m*n` floats, as C[i] em sequência.
 * @param opts Opções; NULL = padrão. `parts` é ignorado.
 * @return RODA_OK ou o código do erro; quem fez o quê fica em ::roda_last_share.
 */
RODA_API int roda_bmm(roda_ctx *ctx, size_t count, size_t m, size_t n, size_t k, const float *a, const float *b,
                      float *c, const roda_matmul_opts *opts);

/**
 * @brief Como ::roda_bmm, em qualquer tipo de dado (D-026).
 * @param ctx Contexto iniciado. @param dtype ::RODA_F32, ::RODA_F16 ou ::RODA_BF16.
 * @param count Matrizes no lote, 1 a 4096. @param m Linhas. @param n Colunas. @param k Dimensão interna; `m*n*k` até 2^30.
 * @param a `count*m*k` elementos (NULL é erro). @param b `count*k*n` elementos (NULL é erro).
 * @param c Saída: `count*m*n` elementos. @param opts Opções; NULL = padrão. `parts` é ignorado.
 * @return RODA_OK ou o código do erro; quem fez o quê fica em ::roda_last_share.
 */
RODA_API int roda_bmm_t(roda_ctx *ctx, roda_dtype dtype, size_t count, size_t m, size_t n, size_t k, const void *a,
                        const void *b, void *c, const roda_matmul_opts *opts);

/**
 * @brief Matriz residente (D-033): os pesos de uma camada, enviados a cada dispositivo uma vez e guardados lá.
 * @details Tipo opaco. Pertence ao contexto que a criou e só serve a ele. Destrua com ::roda_tensor_destroy; se o
 * contexto for destruído antes, o tensor fica órfão (não calcula mais nada) e ainda tem de ser destruído.
 */
typedef struct roda_tensor roda_tensor;

/**
 * @brief Cria uma matriz residente copiando os dados. Nada sobe a nenhum dispositivo ainda: cada um a recebe na
 * primeira vez que calcula um bloco com ela (::roda_matmul_resident) e a guarda até ::roda_tensor_destroy.
 * @param ctx Contexto (NULL devolve NULL). Não precisa estar iniciado.
 * @param dtype ::RODA_F32, ::RODA_F16 ou ::RODA_BF16.
 * @param rows Linhas (> 0): o `k` de `C = A·B`.
 * @param cols Colunas (> 0): o `n` de `C = A·B`.
 * @param data `rows*cols` elementos do tipo, em ordem de linhas (NULL é erro). São **copiados**: o chamador pode
 *        liberá-los depois, e alterá-los não muda o tensor (pesos novos pedem um tensor novo).
 * @return O tensor, ou NULL com erro (tipo desconhecido, dimensão 0, tamanho que estoura, falta de memória); a
 *         explicação fica em ::roda_last_error.
 */
RODA_API roda_tensor *roda_tensor_create(roda_ctx *ctx, roda_dtype dtype, size_t rows, size_t cols, const void *data);

/**
 * @brief Como ::roda_tensor_create, mas **sem copiar** `data` (D-071): para pesos de vários GB não ocuparem a memória duas vezes.
 * @details O tensor empresta os bytes. Eles têm de continuar vivos, no mesmo lugar e **sem mudar** até ::roda_tensor_destroy (ou até o contexto ser destruído e o tensor
 * órfão destruído); alterá-los antes do primeiro envio a um dispositivo muda o tensor, e depois disso não muda a cópia que já está no dispositivo.
 * @param ctx Contexto iniciado. @param dtype Tipo. @param rows Linhas (> 0). @param cols Colunas (> 0). @param data `rows*cols` elementos (NULL é erro), emprestados.
 * @return O tensor, ou NULL com erro (como em ::roda_tensor_create); a explicação fica em ::roda_last_error.
 */
RODA_API roda_tensor *roda_tensor_create_view(roda_ctx *ctx, roda_dtype dtype, size_t rows, size_t cols, const void *data);

/**
 * @brief Calcula `C = A·B` com B residente: B só é enviada a um dispositivo na primeira vez que ele a usa.
 * @param ctx Contexto iniciado, o mesmo que criou `b`.
 * @param m Linhas de A e de C (> 0).
 * @param a A: `m*k` elementos do tipo de `b` (`k` = linhas de `b`), em ordem de linhas (NULL é erro).
 * @param b O tensor (NULL, de outro contexto ou órfão devolve RODA_INVALID_ARGUMENT).
 * @param c Saída C: `m*n` elementos (`n` = colunas de `b`); não pode sobrepor `a`. Com erro, o conteúdo é indefinido.
 * @param opts Opções; NULL = padrão. Só participam os dispositivos que anunciam o tipo de `b`.
 * @return RODA_OK ou o código do erro; quem fez o quê fica em ::roda_last_share. Um dispositivo sem memória para B
 *         não derruba a conta: o bloco vai a outro; se nenhum a comporta, RODA_OUT_OF_MEMORY.
 */
RODA_API int roda_matmul_resident(roda_ctx *ctx, size_t m, const void *a, const roda_tensor *b, void *c,
                                  const roda_matmul_opts *opts);

/**
 * @brief Quantas vezes os dados do tensor foram enviados a um dispositivo desde a criação.
 * @param t Tensor (NULL ou órfão devolve 0).
 * @return Um por dispositivo que já o usou. Não cresce quando uma conta reaproveita o que já está no dispositivo.
 */
RODA_API uint64_t roda_tensor_uploads(const roda_tensor *t);

/**
 * @brief Solta o tensor nos dispositivos (devolve a memória deles) e libera a cópia no host.
 * @param t Tensor; NULL não faz nada. Não chame durante uma conta que o use, nem ao mesmo tempo que ::roda_destroy do
 *        contexto dele em outra thread.
 */
RODA_API void roda_tensor_destroy(roda_tensor *t);

/** @brief Ativação de uma camada de ::roda_model_create; os valores são os de `roda::Activation` e não mudam entre versões. */
typedef enum roda_activation {
    RODA_ACT_NONE = 0, /**< Nenhuma: a saída é a multiplicação mais o viés. */
    RODA_ACT_RELU = 1, /**< `v < 0 ? 0 : v`: negativo vira 0; NaN continua NaN. */
    RODA_ACT_SIGMOID = 2, /**< `1 / (1 + exp(-v))` (D-076): de 0 a 1; NaN continua NaN. */
    RODA_ACT_GELU = 3  /**< GELU pela aproximação da tangente hiperbólica (D-076): `0,5 v (1 + tanh(sqrt(2/pi) (v + 0,044715 v^3)))`; NaN continua NaN. */
} roda_activation;

/** @brief Uma camada densa para ::roda_model_create: `saída = act(entrada · pesos + viés)`, em float32. */
typedef struct roda_layer {
    size_t inputs;        /**< Largura da entrada (> 0); tem de ser a saída da camada anterior. */
    size_t outputs;       /**< Largura da saída (> 0). */
    const float *weights; /**< `inputs*outputs` floats em ordem de linhas, **(entradas × saídas)** (o transposto do `weight` do PyTorch). NULL é erro. Copiados. */
    const float *bias;    /**< `outputs` floats, ou NULL para não somar viés. Copiados. */
    int32_t activation;   /**< Um ::roda_activation; outro valor é erro. */
} roda_layer;

/**
 * @brief Modelo residente (D-035): um MLP que sobe inteiro a cada dispositivo uma vez e fica lá; só a entrada e a saída
 * viajam a cada chamada.
 * @details Tipo opaco. Pertence ao contexto que o criou e só serve a ele. Destrua com ::roda_model_destroy; se o contexto for
 * destruído antes, o modelo fica órfão (não calcula mais nada) e ainda tem de ser destruído.
 */
typedef struct roda_model roda_model;

/**
 * @brief Cria um modelo copiando as camadas. Nada sobe a nenhum dispositivo ainda: cada um o recebe, inteiro, na primeira vez
 * que calcula um bloco com ele (::roda_model_forward) e o guarda até ::roda_model_destroy.
 * @param ctx Contexto (NULL devolve NULL). Não precisa estar iniciado.
 * @param layers `count` camadas, na ordem em que a entrada as atravessa (NULL é erro).
 * @param count De 1 a 256 camadas.
 * @return O modelo, ou NULL com erro (camadas que não encaixam, largura 0, ponteiro NULL, ativação desconhecida, tamanho que
 *         estoura, linha de uma camada acima de 2^30 multiplicações, falta de memória); a explicação fica em ::roda_last_error.
 */
RODA_API roda_model *roda_model_create(roda_ctx *ctx, const roda_layer *layers, size_t count);

/**
 * @brief Passa `m` linhas pelo modelo inteiro, dividindo o lote em blocos de linhas entre os dispositivos que anunciam a
 * camada densa (::roda_device_desc::has_dense). Bloqueia até terminar.
 * @param ctx Contexto iniciado, o mesmo que criou `model`.
 * @param model O modelo (NULL, de outro contexto ou órfão devolve RODA_INVALID_ARGUMENT).
 * @param m Linhas do lote (> 0).
 * @param x Entrada: `m*entradas` floats (as da primeira camada), em ordem de linhas (NULL é erro).
 * @param y Saída: `m*saídas` floats (as da última camada); não pode sobrepor `x`. Com erro, o conteúdo é indefinido.
 * @param opts Opções; NULL = padrão. `parts` = blocos de linhas (0 = automático).
 * @return RODA_OK ou o código do erro; quem fez o quê fica em ::roda_last_share (`rows` = linhas do lote). Sem dispositivo
 *         que anuncie a camada densa, RODA_UNAVAILABLE. Um dispositivo sem memória para o modelo não derruba a conta: o
 *         bloco vai a outro; se nenhum o comporta, RODA_OUT_OF_MEMORY.
 */
RODA_API int roda_model_forward(roda_ctx *ctx, const roda_model *model, size_t m, const float *x, float *y,
                                const roda_matmul_opts *opts);

/**
 * @brief Quantas vezes o modelo inteiro foi enviado a um dispositivo desde a criação.
 * @param model Modelo (NULL ou órfão devolve 0).
 * @return Um por dispositivo que já o usou. Não cresce quando um bloco reaproveita o que já está no dispositivo.
 */
RODA_API uint64_t roda_model_uploads(const roda_model *model);

/**
 * @brief Solta o modelo dos dispositivos (devolve a memória deles) e libera a cópia no host.
 * @param model Modelo; NULL não faz nada. Não chame durante uma conta que o use, nem ao mesmo tempo que ::roda_destroy do
 *        contexto dele em outra thread.
 */
RODA_API void roda_model_destroy(roda_model *model);

/**
 * @brief Modelo cortado por camadas (D-045, D-046): um MLP que **não cabe num dispositivo** mora em vários, cada um com um trecho contíguo de camadas, e o lote atravessa todos em pipeline de micro-lotes.
 * @details Diferença para ::roda_model (D-035): lá cada dispositivo guarda o modelo **inteiro** e recebe uma fatia do lote; aqui cada um guarda **só o seu trecho**, e é a **soma** das memórias que conta.
 * Tipo opaco, do contexto que o criou (mesmas regras de ::roda_model: depois de ::roda_destroy ele fica órfão e ainda tem de ser destruído com ::roda_layered_destroy).
 * Fala direto com os dispositivos, não com o runtime: não use ao mesmo tempo que uma conta do contexto em outra thread (as chamadas do contexto já são serializadas por ele).
 */
typedef struct roda_layered roda_layered;

/** @brief Opções de ::roda_layered_create; zero em tudo = padrão. */
typedef struct roda_layered_opts {
    uint32_t micro_rows;        /**< Linhas de um micro-lote para as quais o corte reserva memória (1 a 16777216); 0 = 256. */
    uint32_t gpu_only;          /**< Diferente de 0: exclui `cpu:0` e os drivers por software. */
    uint32_t measure;           /**< Diferente de 0: mede a velocidade de cada dispositivo candidato (um GEMM curto em cada) para pôr o mais rápido primeiro; 0 = a ordem em que ::roda_device_get os lista. */
    uint32_t only_count;        /**< Quantos ids há em `only` (0 = todos os dispositivos com a camada densa). */
    const char *const *only;    /**< Ids dos dispositivos que podem participar; NULL só com `only_count` 0. Id desconhecido é erro. */
} roda_layered_opts;

/** @brief Onde ficou um trecho do modelo cortado (::roda_layered_stage_info). */
typedef struct roda_layered_stage {
    char device[RODA_TEXT_MAX]; /**< Id do dispositivo. */
    size_t first_layer;         /**< Primeira camada do trecho. */
    size_t layer_count;         /**< Quantas camadas (1 ou mais). */
    uint64_t resident_bytes;    /**< Pesos e vieses do trecho, em bytes. */
    uint64_t working_bytes;     /**< Ativações de um micro-lote, em bytes. */
} roda_layered_stage;

/**
 * @brief Cria o modelo copiando as camadas e decide o corte; nada sobe a nenhum dispositivo ainda (cada trecho sobe no primeiro ::roda_layered_forward).
 * @param ctx Contexto **iniciado** (::roda_start); NULL devolve NULL.
 * @param layers `count` camadas, como em ::roda_model_create (NULL é erro). @param count De 1 a 256.
 * @param opts Opções; NULL = padrão.
 * @return O modelo, ou NULL com a explicação em ::roda_last_error: camadas inválidas (como em ::roda_model_create), contexto não iniciado, nenhum dispositivo com a camada densa, id desconhecido em `only`,
 *         `micro_rows` fora da faixa, ou nenhuma combinação de dispositivos comporta as camadas (diz qual camada e quanto falta).
 */
RODA_API roda_layered *roda_layered_create(roda_ctx *ctx, const roda_layer *layers, size_t count, const roda_layered_opts *opts);

/**
 * @brief Passa `m` linhas pelo modelo: cada dispositivo calcula o seu trecho, em pipeline. Bloqueia até terminar.
 * @details Se um dispositivo cai no meio (`device_lost`/`timeout`), o corte é **refeito** com os que sobraram e só o que ainda não saiu do último trecho recomeça (as linhas prontas ficam: ::roda_layered_resumed_rows, D-072; D-046): um dispositivo que se declara recuperável (::roda_set_reconnect) e volta fica, com os pesos enviados de novo; um que não volta é
 * excluído **deste modelo** até ::roda_layered_readmit (ou ::roda_layered_set_readmit_every). Se o que sobrou não comporta o modelo: RODA_DEVICE_LOST. Outros erros (memória, driver) voltam como estão.
 * @param ctx Contexto, o mesmo de `model`. @param model O modelo (NULL, de outro contexto ou órfão devolve RODA_INVALID_ARGUMENT).
 * @param m Linhas (> 0). @param x `m*entradas` floats (NULL é erro). @param y `m*saídas` floats; não pode sobrepor `x`; com erro o conteúdo é indefinido.
 * @param micro_batches Em quantos micro-lotes cortar o lote; 0 = automático. Nunca menos que `ceil(m / micro_rows)`.
 * @return RODA_OK ou o código do erro (a explicação fica em ::roda_last_error).
 */
RODA_API int roda_layered_forward(roda_ctx *ctx, const roda_layered *model, size_t m, const float *x, float *y, uint32_t micro_batches);

/** @brief Quantos trechos (dispositivos) o corte usa agora. @param model Modelo (NULL ou órfão devolve 0). @return 1 ou mais; muda depois de uma queda. */
RODA_API size_t roda_layered_stage_count(const roda_layered *model);

/**
 * @brief Onde ficou um trecho. @param model Modelo. @param index De 0 a ::roda_layered_stage_count menos 1, em ordem de camada. @param out Recebe o trecho (NULL é erro).
 * @return RODA_OK, ou RODA_INVALID_ARGUMENT (NULL, órfão, índice fora).
 */
RODA_API int roda_layered_stage_info(const roda_layered *model, size_t index, roda_layered_stage *out);

/** @brief Envios completos de um trecho a um dispositivo desde a criação. @param model Modelo (NULL ou órfão devolve 0). @return A contagem. */
RODA_API uint64_t roda_layered_uploads(const roda_layered *model);

/** @brief Quantas vezes o corte foi refeito (ou um dispositivo recuperado) depois de uma queda. @param model Modelo (NULL ou órfão devolve 0). @return A contagem. */
RODA_API uint64_t roda_layered_replacements(const roda_layered *model);

/**
 * @brief Tenta trazer de volta os dispositivos que uma queda excluiu deste modelo (D-067): chama a recuperação de cada excluído que a declara (::roda_set_reconnect) e,
 * se algum voltou, refaz o corte com ele (os pesos sobem no próximo ::roda_layered_forward; ::roda_layered_replacements sobe uma vez). Pode esperar a reconexão e espera um `forward` em curso.
 * @param ctx Contexto, o mesmo de `model`. @param model O modelo (NULL, de outro contexto ou órfão devolve RODA_INVALID_ARGUMENT).
 * @param readmitted Recebe quantos dispositivos voltaram (0 = nada mudou: sem excluídos ou nenhum respondeu); NULL é aceito e não recebe nada.
 * @return RODA_OK ou o código do erro do corte novo (o corte antigo vale; a explicação fica em ::roda_last_error). Com erro, `*readmitted` não é escrito.
 */
RODA_API int roda_layered_readmit(roda_ctx *ctx, const roda_layered *model, size_t *readmitted);

/** @brief Linhas que uma queda no meio de um ::roda_layered_forward não obrigou a refazer desde a criação (D-072): as já terminadas ficam e só o resto roda no corte novo. @param model Modelo (NULL ou órfão devolve 0). @return A contagem. */
RODA_API uint64_t roda_layered_resumed_rows(const roda_layered *model);

/**
 * @brief Liga ou desliga a readmissão automática (D-073): com `every` = N > 0, no começo de todo N-ésimo ::roda_layered_forward o modelo faz o que ::roda_layered_readmit faz
 * (um erro do corte novo é ignorado; pode esperar a reconexão do excluído). 0 = nunca (o padrão). Vale a partir do próximo `forward`; não espera nenhum `forward` em curso.
 * @param model O modelo (NULL ou órfão devolve RODA_INVALID_ARGUMENT). @param every 0 ou N.
 * @return RODA_OK ou RODA_INVALID_ARGUMENT.
 */
RODA_API int roda_layered_set_readmit_every(const roda_layered *model, uint64_t every);

/**
 * @brief Liga ou desliga a readmissão por tempo (D-075): com `ms` = N > 0, no começo de um ::roda_layered_forward, se já passaram ao menos N milissegundos desde a última tentativa
 * (ou desde a criação, ou desde esta chamada), o modelo faz o que ::roda_layered_readmit faz. 0 = nunca (o padrão). Vale a partir do próximo `forward`; não espera nenhum em curso.
 * @param model O modelo (NULL ou órfão devolve RODA_INVALID_ARGUMENT). @param ms 0 ou N.
 * @return RODA_OK ou RODA_INVALID_ARGUMENT.
 */
RODA_API int roda_layered_set_readmit_interval_ms(const roda_layered *model, uint64_t ms);

/** @brief O valor de ::roda_layered_set_readmit_interval_ms de agora. @param model Modelo (NULL ou órfão devolve 0). @return 0 = nunca. */
RODA_API uint64_t roda_layered_readmit_interval_ms(const roda_layered *model);

/** @brief O valor de ::roda_layered_set_readmit_every de agora. @param model Modelo (NULL ou órfão devolve 0). @return 0 = nunca. */
RODA_API uint64_t roda_layered_readmit_every(const roda_layered *model);

/** @brief Solta o modelo dos dispositivos e libera a cópia no host. @param model Modelo; NULL não faz nada. Mesmas regras de ::roda_model_destroy. */
RODA_API void roda_layered_destroy(roda_layered *model);

/**
 * @brief Quantos dispositivos trabalharam na última ::roda_matmul / ::roda_bmm / ::roda_model_forward bem-sucedida.
 * @param ctx Contexto (NULL devolve 0).
 * @return O número de entradas legíveis por ::roda_last_share; 0 depois de uma chamada com erro.
 */
RODA_API size_t roda_last_share_count(const roda_ctx *ctx);

/**
 * @brief Copia o que um dispositivo fez na última chamada bem-sucedida.
 * @param ctx Contexto.
 * @param index Posição, de 0 a ::roda_last_share_count - 1.
 * @param out Recebe a entrada (NULL é erro).
 * @return RODA_OK, ou RODA_INVALID_ARGUMENT com índice fora da faixa.
 */
RODA_API int roda_last_share(const roda_ctx *ctx, size_t index, roda_share *out);

/**
 * @brief Explicação do último erro deste contexto.
 * @param ctx Contexto (NULL devolve um texto fixo).
 * @return Texto terminado em zero, válido até a próxima chamada com este contexto; vazio se a última deu certo.
 */
RODA_API const char *roda_last_error(const roda_ctx *ctx);

/**
 * @brief Para o runtime, fecha os dispositivos e as conexões e libera o contexto.
 * @param ctx Contexto; NULL não faz nada. Os tensores (::roda_tensor) e os modelos (::roda_model) dele saem dos
 *        dispositivos e ficam órfãos: ainda têm de ser destruídos com ::roda_tensor_destroy / ::roda_model_destroy, antes ou
 *        depois.
 */
RODA_API void roda_destroy(roda_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* RODA_C_H */
