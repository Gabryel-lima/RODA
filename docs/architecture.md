# Arquitetura

**English:** [`en/architecture.md`](en/architecture.md)

O desenho geral está na seção 4 do [`plan.md`](../plan.md). Este documento descreve **o que já
existe no código** e os contratos entre as partes. O que ainda não existe está marcado.

```text
roda (CLI)  ──►  Registry  ──►  Backend "cpu"     ──►  CpuDevice     ─┐
 info            (registro de    Backend "vulkan"  ──►  VulkanDevice  ─┼─► Buffer (memória de UM dispositivo)
 selftest         capacidades)   (stub "not_built" sem cabeçalhos)    ─┘
                     │
                     └── BackendReport: available / unavailable (+motivo) / not_built
```

```text
Runtime (Fase 3): uma thread por dispositivo
  submit(tarefa, Placement::on("vulkan:0"))  ──► fila própria do vulkan:0
  submit(tarefa, Placement::any())           ──► fila compartilhada ──► cada dispositivo livre puxa
                                                                         a próxima que cabe nele
```

```text
Rede (Fase 4, D-009)
  máquina A: roda serve ──► Server ──► dispositivos de A (cpu:0, vulkan:0...)
                              ▲ TCP: aperto de mão com chave + HMAC por quadro
  máquina B: Registry ── backend "remote" ──► remote:0, remote:1... (são Device como os outros)
```

Ainda não existem: recovery-manager além das regras do runtime, backends CUDA/HIP/OpenCL, filas
assíncronas, cifragem da rede (veja [`PENDENCIAS.md`](PENDENCIAS.md)).

## Mapa dos arquivos

| Arquivo | Papel |
|---|---|
| `include/roda/status.hpp`, `src/core/status.cpp` | `Errc` (categorias estáveis), `Status`, `Result<T>` |
| `include/roda/log.hpp`, `src/core/log.cpp` | log com nível (`RODA_LOG`) e destino trocável |
| `include/roda/device.hpp`, `src/core/device.cpp` | `DeviceInfo`, `Device`, `Buffer`; validação e orçamento comuns |
| `include/roda/backend.hpp` | contrato `Backend` e as fábricas `make_cpu_backend`, `make_vulkan_backend` |
| `include/roda/transfer.hpp`, `src/memory/transfer.cpp` | `transfer`: cópia entre buffers de dispositivos quaisquer (pelo host, em pedaços) |
| `include/roda/stats.hpp`, `src/core/stats.cpp` | `summarize`: n, média, desvio amostral, mínimo, máximo, mediana, CV |
| `src/cli/apply.cpp`, `src/cli/plan.cpp` (`compute_plan`/`print_plan`) | `roda apply` (D-048): mede e planeja, leva o modelo de cada estágio à máquina escolhida (`remote_put_model`, `remote_model_stat`) e planeja de novo com o disco do servidor medido de lá |
| `src/cli/power.cpp`, `src/cli/power_probe.cpp` | energia das placas no `roda info` (D-050): `analyze_power` (pura) interpreta o que `read_power_inputs` leu (sysfs da DRM, `nvidia-smi`, `powerprofilesctl`, `powercfg`); só leitura, os comandos são mostrados |
| `src/gui/` (`gui_model`, `gui_views`, `soft_render`, `main`), `tools/gui.sh` | `roda-gui` (D-052, opcional: `RODA_BUILD_GUI`): o estado e as ações **sem desenhar** (`gui_model`), as telas em Dear ImGui (`gui_views`), um rasterizador por software que dispensa janela e GPU (`soft_render`) e a CLI `--headless`; a janela de verdade ainda não existe |
| `tools/sd.sh` | `make sd` (D-051): clona o stable-diffusion.cpp no tag fixo (commit e o do `ggml` conferidos), configura com Vulkan e compila o `sd-cli` em `.tools/`; só compila, não roda modelo |
| `include/roda/layered.hpp`, `src/linalg/layered.cpp`, `src/cli/layers.cpp` | `plan_layer_split` (pura) e `LayeredModel`: o MLP cortado por **camadas** entre dispositivos, em pipeline de micro-lotes (modo 3, D-045); se um dispositivo cai no meio do `forward`, o corte é refeito com os que sobraram (ou o recuperável volta) e o lote recomeça (D-046); `LayeredModel::readmit` (por chamada, a cada N `forward` ou a cada N ms: D-069, D-075) traz de volta, por chamada explícita, o excluído que voltou (D-067; `roda_layered_readmit` na API em C e `readmit()` no Python, D-068); `roda layers`; `roda_layered_*` na API em C e `roda.LayeredModel` no Python |
| `include/roda/measure.hpp`, `src/core/measure.cpp` | `measure_device`: GEMM e escrita da RAM no dispositivo, usada pelo `roda plan` e pelo servidor (`measure_device` do protocolo; D-044) |
| `src/cli/model.cpp`, `remote_put_model` (`backends/remote/`) e os `model_*` do servidor (`src/transport/server.cpp`) | envio de arquivo de modelo com soma conferida e medidas feitas **no servidor** (D-044) |
| `include/roda/disk.hpp`, `src/memory/disk.cpp` | `measure_disk_read`: leitura sequencial de um arquivo, em janelas sem sobreposição e soltando o cache (camada de plataforma: POSIX com `posix_fadvise`; Windows sem buffer, `FILE_FLAG_NO_BUFFERING`, compilado com MinGW e **ainda não rodado**; D-042, D-049) |
| `include/roda/plan.hpp`, `src/scheduler/plan.cpp`, `src/cli/plan.cpp` | `plan_placement`: função pura que decide onde cada estágio de uma carga roda pela memória e conta os bytes que atravessam a rede (D-042); `roda plan` |
| `include/roda/runtime.hpp`, `src/scheduler/runtime.cpp` | `Runtime`: tarefas independentes, fila por dispositivo + compartilhada, falhas (D-008) |
| `include/roda/remote.hpp` | `Server`, `ServerOptions`, `RemoteConfig`, `make_remote_backend`, chave |
| `src/transport/crypto.{hpp,cpp}` | SHA-256, HMAC-SHA256, comparação em tempo constante, bytes aleatórios (interno) |
| `src/transport/wire.{hpp,cpp}` | quadro, `ByteWriter`/`ByteReader`, `Connection` (prazo, HMAC), arquivo de chave (interno) |
| `src/transport/server.cpp` | `Server`: aperto de mão, operações fechadas, limites |
| `backends/remote/remote_backend.cpp` | backend `remote`: cada dispositivo do servidor vira um `Device` |
| `include/roda/registry.hpp`, `src/core/registry.cpp` | `Registry`: junta backends, faz o probe, relata estado |
| `backends/cpu/cpu_backend.cpp` | `cpu:0`, referência óbvia (sem SIMD/threads) |
| `backends/vulkan/vulkan_backend.cpp` | `vulkan:N`: loader por `dlopen`, buffers, staging, SAXPY |
| `backends/vulkan/shaders/saxpy.comp` → `saxpy.spv.inc` | shader GLSL e o SPIR-V embutido (`make shaders`) |
| `backends/vulkan/vulkan_stub.cpp` | substituto quando compilado sem Vulkan |
| `src/cli/main.cpp` | programa `roda`: opções e despacho |
| `src/cli/{info,selftest,bench,spread,serve}.cpp`, `cli.hpp`, `util.cpp` | um arquivo por comando; `JsonWriter` e peças comuns |
| `include/roda/dtype.hpp` | `DType {f32, f16, bf16}` e as conversões de 16 bits (ao mais próximo, empate no par); valores fixos na API em C e no protocolo (D-026) |
| `include/roda/matmul.hpp`, `src/linalg/matmul.cpp` | `matmul`, `batch_matmul`, `plan_matmul_pieces`: multiplicação cortada em blocos de linhas na fila do runtime, em qualquer `DType` (D-021, D-026) |
| `include/roda/model.hpp`, `src/linalg/model.cpp` | `roda::ResidentModel`: o MLP inteiro em cada dispositivo; `forward` em blocos de linhas, cada um atravessando todas as camadas com `Device::dense` (D-035); `roda_model_*` na API em C, `roda.Model` no Python |
| `roda::ResidentMatrix` (em `matmul.hpp`) | a matriz de pesos que sobe a cada dispositivo uma vez e fica lá entre chamadas (D-033); `create_view` empresta os bytes do chamador em vez de copiar (D-071); depois de uma reconexão `Buffer::lost()` faz os pesos subirem de novo (D-074); `roda_tensor_*` na API em C, `roda.Tensor` no Python |
| `backends/vulkan/shaders/gemm_half.comp` → `gemm_half.spv.inc` | gemm de fp16 e bf16: `uint` com 2 elementos por palavra, uma invocação por par de elementos de C (D-026) |
| `backends/vulkan/shaders/dense_half.comp` → `dense_half.spv.inc` | camada densa em fp16 e bf16: o gemm_half com o viés da coluna (também em 16 bits) e a ReLU depois do arredondamento (D-066) |
| `backends/vulkan/shaders/dense.comp` → `dense.spv.inc` | camada densa: o laço do gemm, mais o viés da coluna e a ReLU (`s < 0 ? 0 : s`, para o NaN continuar NaN), ligados por bits nas push constants (D-034) |
| `include/roda/roda_c.h`, `src/capi/capi.cpp` | API em C (`libroda.so`): contexto, remotos, dispositivos, `roda_matmul`, `roda_bmm`; sem exceções na fronteira |
| `python/roda/__init__.py` | módulo Python (`ctypes` + NumPy): `Context`, `matmul`, `bmm`, `linear` |
| `python/roda/torch.py`, `python/roda/tf.py` | adaptadores: `Linear`/`offload_linears` (PyTorch), `Dense` (Keras); só inferência |
| `python/roda/config.py`, `python/roda/__main__.py` | configuração (argumento > `RODA_REMOTES`/`RODA_KEY_FILE`/`RODA_TIMEOUT_MS` > `~/.config/roda/config.toml` > padrão) e `python -m roda` (D-025) |
| `pyproject.toml` | pacote `roda-gpu`: `scikit-build-core` chama o CMake; com `SKBUILD`, a `libroda.so` vai para dentro do pacote |
| `python/roda/checkpoint.py` | `Checkpointer`: salvamento automático atômico com soma e limite de custo (D-022) |
| `examples/gemm_phases.cpp`, `examples/mlp_chain.cpp`, `examples/common.hpp` | medições dos modos 1 e 2 de D-023: fases de uma multiplicação; MLP (camadas `dense`: viés e ReLU) com pesos residentes e lote dividido |
| `tools/llm.sh` | modo 3 de D-023: baixa, compila e orquestra o llama.cpp (Vulkan + RPC) em `.tools/`; não é dependência do RODA |
| `python/examples/ml_demo.py` | experimento: NumPy, PyTorch e Keras dividindo multiplicações, com conferência |
| `tools/build_info.cmake` | gera `build_info.hpp` (commit, compilador) a cada build |
| `tests/fault_backend.hpp` | backend falso com atraso e falhas programadas (só testes) |
| `tools/inventory.sh`, `tools/sanitize.sh` | Fase 0: inventário e higienização |
| `tools/docs.sh`, `docs/en/` | versão em inglês dos documentos principais e a conferência de que ela não ficou para trás (D-030) |
| `src/cli/{split,stability,matmul_cmd}.cpp` | `roda split` (UMA tarefa de saxpy cortada em pedaços entre os dispositivos), `roda stability` (saxpy em laço por segundos, com os sensores do sysfs) e `roda matmul` (D-061: `C = A·B` em R chamadas no mesmo runtime, para medir `skip_slow`, `decreasing` e a política) |
| `include/roda/version.hpp` | a versão do RODA (SemVer); sobe junto com a entrada do `CHANGELOG` que o dono decide |
| `src/scheduler/policy.{hpp,cpp}` | decisões puras do escalonamento com custo: `sched::should_defer` (D-014: o dispositivo lento deixa a cauda para um mais rápido) e `sched::should_hedge` (D-029) |
| `src/transport/sock.hpp` | camada de plataforma da rede (D-036): socket POSIX ou Winsock, e o **único** lugar que traduz erro do sistema em texto em inglês (`system_error_text`, `resolver_error_text`; D-059) |
| `src/transport/server_unsupported.cpp` | `Server` onde o servidor ainda não foi portado (Windows): compila e responde `not_supported` com o motivo; o cliente remoto funciona |
| `backends/vulkan/vk_dynlib.hpp` | abre o loader do Vulkan na hora (`dlopen` no Linux, `LoadLibrary` no Windows); camada de plataforma do backend (D-036, D-043) |
| `tools/preflight.sh`, `tools/report.sh` | `preflight`: confere, só leitura, se a máquina compila e roda o RODA; `report`: um arquivo com tudo (pré-requisitos, inventário, testes, selftest, bench) e, no topo, a **ficha** com o que passou e o que não foi testado (D-062) |
| `tools/bundle.sh`, `tools/usb.sh`, `tools/usb/roda-auto.sh`, `tools/link.sh` | levar o RODA à outra máquina: o pacote do código (`bundle`), o kit do pendrive (`usb`, D-027) e o `roda-auto.sh` que roda **no alvo**, e o cabo direto até o `roda serve` (`link`, D-019) |
| `tools/experiment.sh`, `tools/resumo.sh` | o plano de experimento de D-011 numa chamada e o arquivo de leitura com a capacidade das máquinas conectadas |
| `tools/glslang.sh`, `tools/vk-validate.sh` | o glslang fixado em `.tools/` (D-058) e a conformidade Vulkan sob as validation layers |
| `tools/winpkg.sh`, `tools/ci.sh`, `tools/reverse.sh`, `tools/mk` | o pacote portátil do Windows (D-036), o interruptor do CI (D-028), o REA e o Craft Anything opcionais (D-012) e o `make` que aceita `--opção` depois do alvo |
| `tests/architecture_map_test.py` | confere que este mapa cita todo arquivo de código (D-063) |

## Contratos

**Dispositivo (`Device`).** Operações síncronas: quando a função volta, terminou ou falhou. As
funções públicas validam (tamanho 0, intervalo fora do buffer, buffer de outro dispositivo,
orçamento) e só então chamam `do_*` do backend; assim todo backend devolve o mesmo `Errc` para o
mesmo erro do chamador. Thread-safe (o backend Vulkan serializa com um mutex).

**Operações.** `write`, `read`, `copy` (no mesmo dispositivo, sem sobreposição), `fill`
(padrão de 32 bits, alinhado a 4), `saxpy`, `reduce_sum` e `gemm` (D-015). `reduce_sum` e `gemm` existem na CPU, no Vulkan e pela rede
(D-018); `DeviceInfo::has_reduce_sum`/`has_gemm` dizem quem implementa, e `TaskOptions::needs_*` faz o runtime filtrar.
`dense` (D-034) é a camada densa inteira, `C = act(A·B + bias)`, com viés opcional e ativação `none` ou `relu`; quem a tem
anuncia `DeviceInfo::has_dense`, e a base confere o anúncio antes do hook `do_dense`. Serve para a ativação de uma camada ficar
no dispositivo e alimentar a seguinte (o modo 2 de D-023).
No Vulkan: gemm e dense com uma invocação por elemento de C, fatiados em submissões de até 2^27 multiplicações; reduce_sum em
árvore de leque 64 com dois temporários fora do orçamento. `last_device_time_ms` devolve o tempo medido no
próprio dispositivo (timestamps no Vulkan), separado do tempo do host.

**Capacidades.** `DeviceInfo` traz, além do nome e da memória: subgrupo, maior alocação,
maior buffer visível a um kernel (`max_kernel_buffer_bytes`), memória livre no probe
(`VK_EXT_memory_budget`), fp64/fp16/int8 e se há relógio próprio. Campo desconhecido fica 0/false.
Pedir um buffer maior que `max_allocation_bytes` dá `not_supported` antes de ir ao driver.

**Entre dispositivos.** `transfer` usa `copy` no mesmo dispositivo e, entre dispositivos,
lê e escreve pelo host em pedaços (8 MiB por padrão). Não há P2P entre AMD e NVIDIA.

**Memória.** Cada `Buffer` vive inteiro num dispositivo. O orçamento (`memory_budget`) é
conferido **antes** de ir ao driver, para que faltar memória seja um `out_of_memory` previsível e
não um erro do driver no meio do trabalho. Orçamento padrão: 90% do maior heap `DEVICE_LOCAL` no
Vulkan (limitado pela memória livre no probe), 50% da RAM na CPU; `limit_memory_budget` só diminui.
O que se desconta é o que o driver alocou (`Buffer::allocated_bytes`, o pedido arredondado ao alinhamento dele), não o
pedido; `Buffer::size` continua sendo o limite das operações. Intermediários de cópia e temporários do gemm ficam fora (D-031).

**Posse.** `Buffer` é `unique_ptr` do chamador e tem de morrer antes do dispositivo; o
dispositivo é do `Registry`. Destruir um `VulkanDevice` com buffers vivos registra erro no log.

**Backend indisponível.** `Backend::probe` devolve `unavailable` com o motivo (loader ausente,
`vkCreateInstance` falhou). Um dispositivo visto mas não aberto (sem fila de computação, falha no
`vkCreateDevice`) vai para `BackendReport::skipped`, com o motivo.

## Backend Vulkan: decisões internas

- **Memória:** buffer em tipo `DEVICE_LOCAL`. Se esse tipo também é `HOST_VISIBLE|HOST_COHERENT`
  (lavapipe, GPU integrada, Resizable BAR), o buffer fica mapeado e as cópias são `memcpy`. Senão,
  cada cópia passa por um buffer de staging no host + `vkCmdCopyBuffer`. `RODA_VULKAN_FORCE_STAGING=1`
  força o staging para testá-lo onde o mapeamento existiria (teste `conformance_vulkan_staging`).
- **Sincronia:** um command buffer por operação, com barreira global de memória no começo e outra
  para host/cópia no fim; espera a fence com prazo de 10 s (`kFenceTimeoutNs`). Correto e simples,
  sem sobrepor cópia e computação (fica para a Fase 3, com medição).
- **Falhas:** `VK_ERROR_DEVICE_LOST` ou prazo estourado deixam o dispositivo "quebrado": toda
  operação seguinte devolve o mesmo erro, sem tocar no driver. Nada se reinicia sozinho.
- **Janelas:** um kernel só enxerga `maxStorageBufferRange` bytes de cada buffer (128 MiB no
  lavapipe, mínimo da norma). O SAXPY divide buffers maiores em janelas alinhadas a
  `minStorageBufferOffsetAlignment`, uma submissão por janela. `RODA_VULKAN_WINDOW_BYTES` reduz a
  janela para testar a divisão com buffers pequenos (teste `conformance_vulkan_window`).
- **Orçamento:** 90% do maior heap local, limitado pela memória livre informada pelo
  `VK_EXT_memory_budget` no probe (outro programa pode estar usando a VRAM).
- **SAXPY:** grupo de 64 invocações (abaixo do mínimo garantido de 128); se `n/64` passa de
  `maxComputeWorkGroupCount[0]`, o despacho é dividido em fatias (`base` nas push constants).
- **Resultados numéricos:** a GPU pode fundir `a*x + y` num FMA; a comparação usa tolerância
  relativa de 1e-6 (≈ 8 ulp de float), justificada em `kSelftestRelTol`.

**Leitura de buffers (H-013).** `do_read` só copia direto do mapeamento quando a memória tem cache de CPU
(`VulkanBuffer::host_cached`). A memória da placa mapeada no RADV é "write-combined": boa para escrever, ~0,15 GB/s para
ler. Fora disso, a leitura vai por `vkCmdCopyBuffer` para um intermediário pedido com `HOST_CACHED` (sem um tipo assim,
sem cache). Medido: 4 MiB em 27 → 6,7 ms na RX 5700 e 13,5 → 2,1 ms na RTX 4050.

## Runtime (Fase 3)

Decisão e regras de falha em [D-008](DECISOES.md). Resumo do contrato:

- **Tarefa** = `std::function<Status(Device&)>` + `TaskOptions` (colocação, memória estimada,
  tentativas, filtro de software). `submit` devolve um `std::future<TaskResult>` (status, onde
  rodou, dispositivos tentados, espera na fila, duração).
- **Escolha na fila compartilhada:** o dispositivo livre pega a primeira tarefa que cabe no
  orçamento **livre** dele agora e que ele ainda não tentou. Não há modelo de custo: o mais rápido
  simplesmente volta antes e pega mais.
- **Falha:** `device_lost`/`timeout` tiram o dispositivo do runtime e falham a fila própria dele;
  `out_of_memory`, `device_lost` e `timeout` devolvem a tarefa compartilhada à fila (até
  `max_attempts`, excluindo quem já tentou). Tarefa que nenhum dispositivo saudável comporta falha
  na hora, em vez de esperar para sempre.
- **Duplicação (A3, [D-029](DECISOES.md)), opt-in:** com `RuntimeOptions::hedge` e `submit_hedged(HedgedTaskFn, ...)`, um
  dispositivo ocioso pode rodar uma **cópia** da tarefa que outro ainda executa, se pelas médias a cópia terminar antes
  (`sched::should_hedge`). Vale o primeiro sucesso; o futuro fica pronto sem esperar a perdedora, que termina depois. A função
  recebe o **índice da tentativa** e cada tentativa escreve só em estado próprio (contrato em `runtime.hpp`).
- **Métricas:** por dispositivo, tarefas ok/falhas/canceladas, duplicatas iniciadas e perdidas, tempo ocupado, fila, pico de memória.
- **Sem preempção:** uma tarefa rodando não é interrompida; o prazo de cada operação de GPU
  (10 s no Vulkan) é o que evita travar para sempre.

## Rede (Fase 4)

Decisão, ameaças e custo em [D-009](DECISOES.md); o formato do quadro e do aperto de mão está no
topo de `src/transport/wire.hpp`. Resumo do contrato:

- **Servidor:** escuta em `127.0.0.1` por padrão; outro endereço só se dado. Uma thread por
  conexão, até `max_connections`; a seguinte é fechada na hora. Cada conexão tem a própria tabela
  de buffers (handle → `Buffer`), com limite de quantidade e de bytes; tudo é liberado quando a
  conexão termina, por qualquer motivo.
- **Entrada hostil:** tamanho conferido antes de alocar; `ByteReader` nunca passa do fim; pedido
  com bytes sobrando ou faltando é recusado; magia, versão, tipo ou HMAC errados fecham a conexão.
- **Cliente:** uma `Session` por servidor, compartilhada pelos dispositivos dele, um pedido por
  vez. Escrita e leitura maiores que o quadro vão em pedaços. Rede caída ou prazo estourado
  quebram a sessão (`device_lost`/`timeout`) e o runtime tira esses dispositivos (D-008); erro do
  dispositivo do outro lado chega com o código original.
- **Conexão quebrada não libera o descritor** até o dono fechá-la: assim o `stop()` do servidor
  pode derrubar conexões de outra thread sem acertar um descritor reaproveitado.

## Ponte de ML (D-021)

Três camadas, cada uma só conhece a de baixo: **C++** (`roda::matmul` sobre `Runtime`) → **C** (`roda_c.h`, a fronteira
estável para outras linguagens) → **Python** (`roda.Context` com NumPy) → **adaptadores** por framework.

- **Corte:** `C = A·B` vira blocos de linhas de A; cada bloco é uma tarefa `needs_gemm` da fila compartilhada, então o
  dispositivo mais rápido puxa mais (D-008). `plan_matmul_pieces` é função pura: 1 bloco abaixo de `kMinSplitMacs`
  (2^24), senão `kPiecesPerDevice` (4) por dispositivo elegível, nunca menos que o que `kMaxGemmMacs` (2^30) exige.
- **Posse:** as matrizes são do chamador e as tarefas leem e escrevem direto nelas (regiões disjuntas de C), por isso a
  função espera **todas** as tarefas antes de voltar, mesmo com erro. `B` fica num buffer por dispositivo durante a
  chamada (`Shared::b_cache`) e é solta antes do retorno, com o runtime sem tarefas dela.
- **Quem fica de fora:** sem `gemm`, software com `gpu_only`, fora de `only`, ou cujo limite de buffer não comporta um
  bloco. Sem ninguém: `unavailable`, antes de enfileirar.
- **Falha:** bloco que falha por memória, perda ou prazo é refeito em outro dispositivo (`max_attempts`); o primeiro
  erro definitivo é devolvido com o número do bloco.
- **Fronteira em C:** nenhuma exceção atravessa (`guarded`); erro = código de `roda_status` (os valores de `Errc`) mais
  `roda_last_error`. Um contexto serializa as chamadas com um mutex.
- **Python:** `ctypes` com `argtypes` declarados (sem isso ponteiros de 64 bits são truncados); a chamada solta o GIL.
  Os adaptadores convertem tensor → NumPy float32 no host → tensor; o resultado sai sem gradiente (só inferência).

## Meia precisão (D-026)

- **Onde o tipo vive:** o `Buffer` é bytes; o tipo é argumento da operação (`Device::gemm(DType, ...)`). A base valida tamanhos em
  bytes do tipo, o tipo conhecido e a capacidade (`has_gemm_f16`, `has_gemm_bf16`) antes do hook `do_gemm_dtype`.
- **Vulkan:** o shader lê e escreve `uint` (2 elementos de 16 bits por palavra). Uma palavra com dois escritores seria uma corrida:
  cada invocação calcula um **par** de elementos vizinhos de C e grava a palavra inteira. O `VkBuffer` tem o tamanho arredondado a
  múltiplo de 4 bytes (o do `Buffer` não muda) para o último par de uma matriz de contagem ímpar caber; sem isso a camada de
  validação acusa `VUID-VkDescriptorBufferInfo-range-00342`. fp16 usa `unpackHalf2x16`/`packHalf2x16` (o arredondamento da escrita
  é do driver); bf16 é feito à mão.
- **Rede:** protocolo 4 (capacidades na lista e `MsgType::gemm_dtype = 32`).
- **Fronteira em C e Python:** `roda_matmul_t` e `roda_bmm_t` recebem `void *` e `roda_dtype`; o Python trabalha com `uint16` (os
  bits) para a meia precisão e só usa `ml_dtypes` para entregar arrays `bfloat16` do NumPy.

## Camada densa (D-034)

- **Contrato:** `Device::dense(m, n, k, a, b, bias, act, c)`; `bias` NULL = sem viés; `Activation {none = 0, relu = 1}` com
  valores fixos (vão no protocolo). A base valida tamanhos, donos, `c` distinto das entradas, `k > 0`, a ativação conhecida,
  o limite `kMaxGemmMacs` e a capacidade `has_dense`, nessa ordem, antes do hook `do_dense`.
- **ReLU:** `v < 0 ? 0 : v` nos dois backends. A comparação é falsa para NaN, então o NaN atravessa a camada.
- **CPU:** produto, soma e viés em `double`; arredonda para float e só então corta.
- **Vulkan:** `dense.comp`, 4 storage buffers (A, B, viés, C) e 20 bytes de push constants (`m`, `n`, `k`, `base`, `flags`).
  Sem viés, o binding do viés recebe o buffer de A (todo binding precisa de um buffer válido) e o bit fica zero. As fatias
  são as do gemm. `RODA_VULKAN_NO_DENSE=1` tira o anúncio.
- **Rede:** protocolo 5 (`has_dense` na lista e `MsgType::dense = 34`); handle de viés 0 (`kNoBufferHandle`) = sem viés.
- **Fora da API em C e do Python** por enquanto: entram com a API de modelo residente (pendência da ponte de ML).
- **Sigmoide e GELU (D-076):** `Activation::sigmoid = 2` e `gelu = 3` (aproximação da tangente hiperbólica; `activation_apply` é o contrato), em f32, f16 e bf16; protocolo 11; Vulkan guarda o código da ativação nos bits 1 e 2 das push constants.
- **Meia precisão (D-066):** `Device::dense(DType, m, n, k, a, b, bias, act, c)` com `f16` ou `bf16`; a sobrecarga sem tipo é a `f32`.
  Capacidades `has_dense_f16` e `has_dense_bf16` (hook `do_dense_dtype`); viés com `n` elementos do tipo. CPU: produto, soma e viés
  em `double`, **um** arredondamento ao tipo, e a ReLU depois dele. Vulkan: `dense_half.comp` (uma invocação por par de elementos de C,
  24 bytes de push constants, sem extensão; `RODA_VULKAN_NO_DENSE_HALF=1` tira o anúncio; tolerância de 1 ulp no fp16, como no gemm).
  Rede: protocolo 10 (`MsgType::dense_dtype = 52`, as duas capacidades na lista de dispositivos).

## Modelo residente (D-035)

- **Contrato:** `ResidentModel::create(camadas)` confere e copia; `forward(rt, reg, m, x, y, opt)` corta o lote em blocos de
  linhas (o mesmo `plan_matmul_pieces`, com o custo por linha da camada mais larga) e os põe na fila do runtime.
- **Num bloco:** garante o modelo no dispositivo (sobe tudo ou nada, uma vez; o mapa por dispositivo é protegido por um mutex,
  como em D-033), sobe a entrada, chama `Device::dense` camada a camada com só duas ativações vivas de cada vez, e desce a
  saída. A reserva da tarefa conta só essas duas ativações.
- **Elegíveis:** `has_dense`, `only`, `allow_software` e os limites de buffer; os outros vão em `TaskOptions::exclude`.
- **Posse na API em C:** como os tensores: o contexto conhece os modelos vivos e `roda_destroy` os deixa órfãos.
- **Pesos `(entradas × saídas)`:** a B de `C = A·B`, como no `dense` e no `roda_tensor`.

