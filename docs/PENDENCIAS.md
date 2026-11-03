# Pendências (o to-do do RODA)

Só o que **falta**. O que sai daqui vai para o [`HISTORICO.md`](HISTORICO.md) (regra no `CLAUDE.md`).
As fases são as do [`plan.md`](../plan.md). Marcadores: **[dono]** precisa do hardware ou de uma
decisão do dono; **[agente]** dá para fazer sem hardware.

## Fase 0 — Inventário

- **[dono]** Rodar `make inventory LABEL=desktop-rx5700` no desktop e `LABEL=notebook-rtx4050` no
  notebook; revisar e publicar em `docs/inventory/`. O script existe → [H-001](HISTORICO.md#h-001).
- **[dono]** Dizer se `vulkaninfo`, `clinfo` e `vulkan-validationlayers` podem ser instalados
  (o inventário registra a falta deles; nada é instalado sozinho).

## Fase 1 — Provar computação na RX 5700

- **[dono]** `make test` e `make selftest` no desktop; preencher a linha da RX 5700 em
  `docs/hardware-matrix.md`. O teste mínimo de computação existe → [H-001](HISTORICO.md#h-001).
- **[dono]** Idem no notebook com a RTX 4050.
- **[agente]** Inferência com uma implementação que tenha backend Vulkan (ex.: llama.cpp com
  `GGML_VULKAN`): script que compila numa pasta própria, baixa um modelo pequeno e mede tokens/s,
  sem instalar nada no sistema. Verificar licença e versão antes.
- **[agente]** Investigar OpenCL (rusticl/ROCm) e ROCm/HIP para a Navi 10 com a documentação da
  versão atual; registrar a conclusão em `docs/DECISOES.md` antes de qualquer instalação.
- **[agente]** Registrar desempenho, VRAM e estabilidade: um `roda bench` com aquecimento,
  repetições e desvio padrão (hoje o selftest só dá um tempo de sanidade).

## Fase 2 — Abstração de dispositivos

- **[agente]** Mais operações básicas além do SAXPY (cópia entre buffers do mesmo dispositivo,
  preenchimento, redução, GEMM pequeno), cada uma no teste de conformidade.
- **[agente]** Capacidades no `DeviceInfo`: fp16, int8, subgroup size, `maxStorageBufferRange`,
  `maxMemoryAllocationSize`; orçamento pelo `VK_EXT_memory_budget` quando existir.
- **[agente]** Backends CUDA (driver API por `dlopen`, como D-003), HIP e OpenCL, com stub
  `not_built`. Só entram na matriz depois de testados no hardware.
- **[agente]** Backend Vulkan no Windows (`LoadLibrary("vulkan-1.dll")`) e no macOS (MoltenVK,
  `VK_KHR_portability_enumeration`). Hoje o arquivo dá `#error` fora do Linux.
- **[agente]** Mensagens de `Status` em inglês antes de a API ficar pública (D-004).
- **[agente]** Orçamento contar o tamanho real alocado pelo driver (alinhamento), não o pedido.

## Fase 3 em diante

- Runtime local com tarefas independentes, filas assíncronas e sobreposição de cópia e
  computação (D-006), com medição.
- Transporte local (processo ↔ processo) e depois Ethernet, com autenticação e limites (seção 4
  do plano).
- **[agente]** Avaliar REA e Craft Anything (estado, licença, dependências, modo de execução) antes
  de usá-los (D-007).
- **[dono]** Decidir se o projeto ganha CI (GitHub Actions com lavapipe dá para rodar
  `make check` e `make vk-validate` sem GPU).
- **[dono]** Decidir a política de `CHANGELOG.md` (quando criar, primeira versão).
