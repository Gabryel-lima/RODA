# Histórico

O que saiu do [`PENDENCIAS.md`](PENDENCIAS.md) (ou foi feito fora dele), a entrada mais nova em
cima. A regra está no `CLAUDE.md`, em "To-do e histórico".

**Modelo de entrada:**

- Título: `## H-NNN — AAAA-MM-DD — <item>` (com a fase do plano).
- **Commit(s):** hash curto e título.
- **O que foi feito:** o mecanismo, não só o resultado; onde mora (arquivo, função, teste).
- **Como foi conferido:** o teste e que ele falha sem a mudança; medições.
- **O que não foi conferido:** e por quê.
- **O que ficou:** o que continua nas pendências.

Entradas antigas não se apagam; correção vai como nota datada dentro delas.

---

## H-001 — 2026-11-03 — Fundação: Fase 0, teste mínimo da Fase 1, parte da Fase 2

- **Commit(s):** `aef7702` (Fundação do RODA: Fase 0 (inventário), API comum e backends CPU e Vulkan).
- **Origem:** pedido do dono para implementar as etapas iniciais do `plan.md` (seções 5 e 10).
- **O que foi feito:**
  - **Fase 0** — `tools/inventory.sh`: cada comando do plano (e mais: `/dev/dri`, `/dev/kfd`,
    ICDs do Vulkan, `clinfo`, ROCm, `nvidia-smi`, `nvcc`, avisos de GPU do `journalctl -k`,
    pacotes de driver/runtime para rollback) roda com `timeout`, sem `sudo`; comando ausente vira
    "(não instalado)". A saída passa por `tools/sanitize.sh` (sed: host, usuário, `$HOME`, MAC,
    IPv4 com octeto ≤ 255, IPv6 com `::` ou 8 grupos, UUID, serial) e vai para `inventory/`, fora do git.
    Rollback por gerenciador em `docs/recovery.md`.
  - **Fase 2 (parte)** — `include/roda/`: `Status`/`Result` com `Errc` estável; `Device` com
    validação e orçamento na classe base (padrão "template method": `write` valida e chama
    `do_write`), de modo que todo backend recusa o mesmo erro com o mesmo código; `Registry` que
    relata `available`/`unavailable` (+motivo)/`not_built` e os dispositivos recusados.
  - **Backends** — `cpu:0` (referência óbvia, oráculo); `vulkan:N` com o loader aberto por
    `dlopen` (D-003), memória `DEVICE_LOCAL` mapeada quando é coerente e por staging quando não é,
    SAXPY num compute shader (SPIR-V embutido, fonte em `shaders/saxpy.comp`), despacho em fatias
    acima de `64 × maxComputeWorkGroupCount[0]`, barreiras globais na entrada e na saída de cada
    command buffer, fence com prazo de 10 s, e dispositivo marcado como quebrado depois de
    `device_lost`/`timeout`.
  - **Fase 1, passo 3** — `roda selftest`: SAXPY em cada dispositivo, comparado elemento a elemento
    com a conta no host (tolerância relativa 1e-6, por causa do FMA possível na GPU).
  - **Projeto** — CMake + Makefile com `make help` por seção, `tools/mk` (opções depois do alvo),
    `CLAUDE.md`, `README.md`, `CONTRIBUTING.md`, `SECURITY.md` e `docs/` (arquitetura, matriz de
    hardware, testes, recuperação, ferramentas, decisões D-001 a D-007, pendências).
    `plan.md` foi para a versão 1.2.
- **Como foi conferido** (container Ubuntu 24.04, sem GPU, Mesa 25.2.8 lavapipe):
  - `make check`: 14 testes no GCC Release e no Clang Debug, 11 na build sem Vulkan, todos com
    `-Werror`. `make debug` + CTest: ASan/UBSan sem erro. `make vk-validate`: validation layers
    da Khronos com validação de sincronização, com e sem staging, sem mensagens; conferido que a
    camada estava ativa com um erro proposital (`maxSets = 0` gera `VUID-VkDescriptorPoolCreateInfo-...`).
  - Mutações que derrubam os testes (listadas em `docs/testing.md`): arredondar o despacho para
    baixo, despachar só a primeira fatia (128 elementos errados em n = 4 194 369), tirar o
    `vkCmdCopyBuffer` do staging (só `conformance_vulkan_staging` cai). Dois defeitos do próprio
    trabalho foram pegos pelos testes e corrigidos: `--label --stdout` aceito como nome e o usuário
    repetido na mesma linha escapando do filtro.
- **O que não foi conferido:**
  - **Nenhuma GPU física.** RADV na RX 5700 e o driver NVIDIA na RTX 4050 não rodaram; o caminho
    de staging foi forçado no lavapipe, mas memória de VRAM de verdade, BAR de 256 MiB e prazos de
    um driver real não foram vistos.
  - O inventário só rodou no container: `lspci`, `lsmod`, `journalctl`, `nvidia-smi` e ROCm não
    existiam lá; as seções aparecem como "(não instalado)". O filtro foi testado com fixture, não
    com a saída real das máquinas do dono.
  - O tempo do selftest não é benchmark (sem aquecimento nem repetição).
  - O backend Vulkan não compila fora do Linux (`#error` explícito).
- **O que ficou:** rodar inventário, testes e selftest nas duas máquinas e preencher a matriz;
  inferência com backend Vulkan; investigação de OpenCL e ROCm/HIP; benchmark; mais operações e
  capacidades; outros backends (veja [`PENDENCIAS.md`](PENDENCIAS.md)).
