# Arquitetura

O desenho geral está na seção 4 do [`plan.md`](../plan.md). Este documento descreve **o que já
existe no código** e os contratos entre as partes. O que ainda não existe está marcado.

```text
roda (CLI)  ──►  Registry  ──►  Backend "cpu"     ──►  CpuDevice     ─┐
 info            (registro de    Backend "vulkan"  ──►  VulkanDevice  ─┼─► Buffer (memória de UM dispositivo)
 selftest         capacidades)   (stub "not_built" sem cabeçalhos)    ─┘
                     │
                     └── BackendReport: available / unavailable (+motivo) / not_built
```

Ainda não existem: scheduler, transfer-manager entre dispositivos, transporte de rede,
recovery-manager, backends CUDA/HIP/OpenCL (veja [`PENDENCIAS.md`](PENDENCIAS.md)).

## Mapa dos arquivos

| Arquivo | Papel |
|---|---|
| `include/roda/status.hpp`, `src/core/status.cpp` | `Errc` (categorias estáveis), `Status`, `Result<T>` |
| `include/roda/log.hpp`, `src/core/log.cpp` | log com nível (`RODA_LOG`) e destino trocável |
| `include/roda/device.hpp`, `src/core/device.cpp` | `DeviceInfo`, `Device`, `Buffer`; validação e orçamento comuns |
| `include/roda/backend.hpp` | contrato `Backend` e as fábricas `make_cpu_backend`, `make_vulkan_backend` |
| `include/roda/transfer.hpp`, `src/memory/transfer.cpp` | `transfer`: cópia entre buffers de dispositivos quaisquer (pelo host, em pedaços) |
| `include/roda/registry.hpp`, `src/core/registry.cpp` | `Registry`: junta backends, faz o probe, relata estado |
| `backends/cpu/cpu_backend.cpp` | `cpu:0`, referência óbvia (sem SIMD/threads) |
| `backends/vulkan/vulkan_backend.cpp` | `vulkan:N`: loader por `dlopen`, buffers, staging, SAXPY |
| `backends/vulkan/shaders/saxpy.comp` → `saxpy.spv.inc` | shader GLSL e o SPIR-V embutido (`make shaders`) |
| `backends/vulkan/vulkan_stub.cpp` | substituto quando compilado sem Vulkan |
| `src/cli/main.cpp` | programa `roda` |
| `tools/inventory.sh`, `tools/sanitize.sh` | Fase 0: inventário e higienização |

## Contratos

**Dispositivo (`Device`).** Operações síncronas: quando a função volta, terminou ou falhou. As
funções públicas validam (tamanho 0, intervalo fora do buffer, buffer de outro dispositivo,
orçamento) e só então chamam `do_*` do backend; assim todo backend devolve o mesmo `Errc` para o
mesmo erro do chamador. Thread-safe (o backend Vulkan serializa com um mutex).

**Operações.** `write`, `read`, `copy` (no mesmo dispositivo, sem sobreposição), `fill`
(padrão de 32 bits, alinhado a 4) e `saxpy`. `last_device_time_ms` devolve o tempo medido no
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
Vulkan (limitado pela memória livre no probe), 50% da RAM na CPU; `limit_memory_budget` só diminui. Limite conhecido: o orçamento conta o
tamanho pedido, não o arredondamento de alinhamento do driver.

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
