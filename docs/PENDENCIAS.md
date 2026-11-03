# Pendências (o to-do do RODA)

Só o que **falta**. O que sai daqui vai para o [`HISTORICO.md`](HISTORICO.md) (regra no `CLAUDE.md`).
As fases são as do [`plan.md`](../plan.md). Marcadores: **[dono]** precisa do hardware ou de uma
decisão do dono; **[agente]** dá para fazer sem hardware.

## No PC do dono (o próximo passo de verdade)

Tudo abaixo já tem ferramenta pronta; falta rodar nas máquinas reais. Ordem sugerida:

1. **[dono]** `make inventory LABEL=desktop-rx5700` (e `notebook-rtx4050`); revisar e publicar
   em `docs/inventory/`. → [H-001](HISTORICO.md#h-001)
2. **[dono]** `make test` e `make selftest`; preencher a linha da placa em
   `docs/hardware-matrix.md`. → [H-001](HISTORICO.md#h-001)
3. **[dono]** `make vk-validate` (se puder instalar `vulkan-validationlayers`): é a conferência de
   sincronização num driver de verdade (RADV/NVIDIA), que o lavapipe não substitui.
4. **[dono]** `tools/mk bench --json > bench-<máquina>.json` e
   `tools/mk spread --gpu-only --repeat 5 --json > spread-<máquina>.json`; guardar em
   `docs/inventory/`. → [H-002](HISTORICO.md#h-002)
5. **[dono]** Dizer se `vulkaninfo`, `clinfo` e `vulkan-validationlayers` podem ser instalados
   (o inventário registra a falta deles; nada é instalado sozinho).

## Fase 1 — Provar computação na RX 5700

- **[agente]** Inferência com uma implementação que tenha backend Vulkan (ex.: llama.cpp com
  `GGML_VULKAN`): script que compila numa pasta própria, baixa um modelo pequeno e mede tokens/s,
  sem instalar nada no sistema. Verificar licença e versão antes. Só faz sentido medir no PC.
- **[agente]** Investigar OpenCL (rusticl/ROCm) e ROCm/HIP para a Navi 10 com a documentação da
  versão atual; registrar a conclusão em `docs/DECISOES.md` antes de qualquer instalação.
- **[agente]** Estabilidade: um modo "longo" do bench (minutos, com contagem de erros e
  temperatura/clock lidos do sysfs quando existirem).

## Fase 2 — Abstração de dispositivos

- **[agente]** Operações que faltam: redução (soma), GEMM pequeno; cada uma no teste de
  conformidade. `copy` e `fill` existem → [H-002](HISTORICO.md#h-002).
- **[agente]** Backends CUDA (driver API por `dlopen`, como D-003), HIP e OpenCL, com stub
  `not_built`. Só entram na matriz depois de testados no hardware.
- **[agente]** Backend Vulkan no Windows (`LoadLibrary("vulkan-1.dll")`) e no macOS (MoltenVK,
  `VK_KHR_portability_enumeration`). Hoje o arquivo dá `#error` fora do Linux.
- **[agente]** Mensagens de `Status` em inglês antes de a API ficar pública (D-004).
- **[agente]** Orçamento contar o tamanho real alocado pelo driver (alinhamento), não o pedido.

## Fase 3 — Runtime local

O runtime com tarefas independentes existe → [H-002](HISTORICO.md#h-002). Falta:

- **[agente]** Filas assíncronas e sobreposição de cópia e computação (D-006); medir com o
  `bench` se o ganho existe antes de complicar a API.
- **[agente]** Atenuar a cauda (o lento pega a última tarefa) só se o `spread` no PC mostrar que
  ela pesa (D-008): estimativa de custo por dispositivo ou duplicação da última tarefa.
- **[agente]** `spread` com trabalho de host fora da tarefa (conferência em lote no fim), para
  separar o ganho de GPU do ganho de paralelismo de host.
- **[agente]** Dividir **uma** tarefa entre dispositivos (ex.: saxpy pela metade em cada um) e
  medir contra a tarefa inteira no melhor, como o plano pede.

## Fase 4 em diante

- Transporte local (processo ↔ processo) e depois Ethernet, com autenticação e limites (seção 4
  do plano).
- **[agente]** Avaliar REA e Craft Anything (estado, licença, dependências, modo de execução) antes
  de usá-los (D-007).
- **[dono]** Decidir se o projeto ganha CI (GitHub Actions com lavapipe dá para rodar
  `make check` e `make vk-validate` sem GPU).
- **[dono]** Decidir a política de `CHANGELOG.md` (quando criar, primeira versão).
