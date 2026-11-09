# Pendências (o to-do do RODA)

Só o que **falta**. O que sai daqui vai para o [`HISTORICO.md`](HISTORICO.md) (regra no `CLAUDE.md`).
As fases são as do [`plan.md`](../plan.md). Marcadores: **[dono]** precisa do hardware ou de uma
decisão do dono; **[agente]** dá para fazer sem hardware.

## Prioridade recomendada (D-013, proposta)

Ordem sugerida; os itens já existem abaixo, esta lista só diz o que vem primeiro.

1. **[dono]** Rodar o bloco "No PC do dono" (inventário, `report`, `vk-validate`, `spread` pela rede).
   Sem isso, nenhuma premissa sobre a RX 5700 e a RTX 4050 está provada.
2. **[dono]** `make experiment` (etapa 0 e cargas L1 a L4 de [D-011](DECISOES.md)), local e com
   `REMOTE=`: ferramenta pronta ([H-006](HISTORICO.md#h-006)); falta rodar nas máquinas e ler o
   `summary.md` com os critérios de D-011. **[agente]** depois: decidir B1 a B3 pelo teto medido e
   pegar GEMM/redução se a carga L4 precisar de cálculo de verdade.
3. **[dono]** Responder: qual é a carga-alvo real, e o projeto valeria se ninguém mais o usasse?
   Muda os itens 1 e 3 de [D-013](DECISOES.md).
4. **[agente]** Escalonamento (A1 a A3) e pipelining remoto (B4) nas cargas remotas; B1 a B3 só se o
   teto da etapa 0 passar de 10%.
5. ~~Verificar as fontes primárias do prior art~~ feito para llama.cpp (PR #5321, issue #16767, RPC), em [D-014](DECISOES.md);
   falta VKML e o estudo de Purdue.
6. **[agente]** Teste do desconhecido (critério 9 do plano): rodar `preflight` e `report` numa máquina
   limpa e ver se o resultado é um número ou um "não suportado" com motivo.

## Melhorias achadas na revisão de 2026-11-09 ([H-008](HISTORICO.md#h-008))

- **[agente]** `make vk-validate` com um `build/` configurado sem Vulkan sai "pulado" com código **0**: deveria sair com 77
  (regra "teste sem hardware nunca sai 0") ou reconfigurar; hoje é fácil ler "pulado" como "passou".
- **[agente]** Capacidades no contrato: hoje só se descobre que um dispositivo não tem `gemm` chamando-o (o `spread`
  sonda). Um campo em `DeviceInfo` (e na mensagem `devices` do protocolo, com nova versão) deixaria o runtime filtrar sozinho.
- **[agente]** Mensagens da CLI misturam idiomas dentro do mesmo comando ("wrong elements" no `spread`, "elementos
  errados" no `split`): escolher um (D-004 diz inglês para o texto do programa).
- **[dono]** CI (GitHub Actions com lavapipe): teria pego o defeito do GEMM antes do merge; a decisão já estava pendente.
- **[agente]** `README.md` não cita `split`, `stability`, `experiment` nem as decisões D-011 a D-017 na seção de uso.

## No PC do dono (o próximo passo de verdade)

Tudo abaixo já tem ferramenta pronta; falta rodar nas máquinas reais. O desktop só tem Windows:
usa-se **Ubuntu 24.04 ao vivo por pendrive** ([D-010](DECISOES.md), guia em
[`pendrive.md`](pendrive.md)). Ordem sugerida:

1. **[dono]** Notebook: `make bundle` e `make keygen`; copiar o pacote e a chave para o pendrive B.
   → [H-004](HISTORICO.md#h-004)
2. **[dono]** Desktop ao vivo: `make preflight`, instalar o que faltar, `make`,
   `make report LABEL=desktop-rx5700`, copiar o arquivo `inventory/*relatorio.md` para o pendrive B
   e trazê-lo; eu preencho a linha da placa em `docs/hardware-matrix.md`. Idem no notebook com
   `LABEL=notebook-rtx4050`. → [H-004](HISTORICO.md#h-004), [H-001](HISTORICO.md#h-001)
3. **[dono]** `make vk-validate` (se puder instalar `vulkan-validationlayers`): é a conferência de
   sincronização num driver de verdade (RADV/NVIDIA), que o lavapipe não substitui.
4. **[dono]** `tools/mk spread --gpu-only --repeat 5 --json > spread-<máquina>.json` (com as duas
   GPUs ao alcance, pela rede) e guardar em `docs/inventory/`; o `bench` já vem no relatório do
   passo 2. → [H-002](HISTORICO.md#h-002)
5. **[dono]** Fase 4, passo 3 (Ethernet): **siga [`rede.md`](rede.md)**. Resumo: `make keygen` numa máquina, copiar o `roda.key` para a
   outra, `make serve LISTEN=<IP da placa>:7700` no desktop e, no notebook,
   `make selftest REMOTE=<IP>:7700`, `make bench REMOTE=<IP>:7700 DEVICE=remote:N` (o N da placa no `make info REMOTE=<IP>:7700`) e
   `make spread REMOTE=<IP>:7700 ARGS=--gpu-only`. Guardar as saídas. A porta 7700 precisa estar
   liberada no firewall do desktop (mudança de sistema: o dono decide). → [H-002](HISTORICO.md#h-002)
5b. **[dono]** `make experiment LABEL=desktop-rx5700 ARGS=--gpu-only` em cada máquina e, com a rede
   montada, `make experiment LABEL=notebook REMOTE=<IP>:7700 ARGS=--gpu-only` (D-011; `summary.md`
   com teto, ruído e ganho por carga). Para Wi-Fi ruim, `REMOTE_TIMEOUT_MS=120000`.
6. **[dono]** Fase 4, passo 4 (falhas reais): tirar o cabo no meio de um `bench` remoto e conferir
   que ele termina com `device_lost`/`timeout` em até 30 s, sem travar.
7. **[dono]** Wi-Fi (passo 5), só depois do Ethernet caracterizado.
8. **[dono]** Dizer se `vulkaninfo`, `clinfo` e `vulkan-validationlayers` podem ser instalados
   (o inventário registra a falta deles; nada é instalado sozinho).

## Fase 1 — Provar computação na RX 5700

- **[agente]** Inferência com uma implementação que tenha backend Vulkan (ex.: llama.cpp com
  `GGML_VULKAN`): script que compila numa pasta própria, baixa um modelo pequeno e mede tokens/s,
  sem instalar nada no sistema. Verificar licença e versão antes. Só faz sentido medir no PC.
- **[agente]** ROCm/HIP e OpenCL para a Navi 10: a pesquisa documental está em [D-014](DECISOES.md); falta
  conferir a página oficial de compatibilidade e o rusticl na Navi 10, antes de qualquer instalação.
- **[dono]** `make stability SECONDS_RUN=600` em cada GPU ([D-016](DECISOES.md)): o modo longo existe e foi verificado só na
  CPU e com uma árvore de sysfs falsa; falta ver os sensores reais (o `hwmon` da GPU, o clock do `amdgpu`).

## Fase 2 — Abstração de dispositivos

- **[agente]** `reduce_sum` e `gemm` no backend **Vulkan** (shader GLSL + `make shaders` + conformidade + `make vk-validate`):
  **dá para fazer e testar no lavapipe** ([D-017](DECISOES.md)); é o próximo passo de código de maior valor, porque hoje o
  `spread --kernel gemm` pula toda GPU. Na CPU e pela rede já existem ([D-015](DECISOES.md)).
- **[agente]** Backends CUDA (driver API por `dlopen`, como D-003), HIP e OpenCL, com stub
  `not_built`. Só entram na matriz depois de testados no hardware.
- **[agente]** Backend Vulkan no Windows (`LoadLibrary("vulkan-1.dll")`) e no macOS (MoltenVK,
  `VK_KHR_portability_enumeration`). Hoje o arquivo dá `#error` fora do Linux.
- **[agente]** Mensagens de `Status` em inglês antes de a API ficar pública (D-004).
- **[agente]** Orçamento contar o tamanho real alocado pelo driver (alinhamento), não o pedido.

## Fase 3 — Runtime local

O runtime com tarefas independentes existe → [H-002](HISTORICO.md#h-002). Falta:

- **[agente]** Filas assíncronas e sobreposição de cópia e computação (D-006); medir com o
  `bench` se o ganho existe antes de complicar a API. Plano de medição: [D-011](DECISOES.md). O teto
  de sobreposição já sai no `bench` ([H-006](HISTORICO.md#h-006)); **só implementar se passar de 10%**
  numa GPU real (na CPU o número não diz nada).
- **[agente]** Atenuar a cauda (o lento pega a última tarefa, D-008). **A2 (`--policy cost`) feita** ([D-014](DECISOES.md), só com dispositivos falsos); falta a **duplicação da última tarefa (A3)** e medir A2 no hardware. **Já observada** com
  remotos por loopback (conjunto 0,70× do melhor sozinho; veja D-008). Opções: estimativa de
  custo por dispositivo (tempo médio das tarefas que ele já fez) para não dar trabalho a quem
  terminaria depois dos outros, ou duplicar a última tarefa. Confirmar no PC antes de escolher. Plano: [D-011](DECISOES.md).
- **[dono]** `make split` com 2 dispositivos de verdade, `WEIGHTS=equal` e `speed` ([D-016](DECISOES.md)): a divisão e os pesos foram
  testados como funções puras e na CPU (os pedaços no mesmo dispositivo mostram só efeito de cache); falta o segundo dispositivo.
- **[agente]** SHA-256 com SHA-NI (detecção pela CPUID) para o HMAC não limitar redes > 1 Gb/s;
  só com uma máquina que tenha a extensão para testar (o container não tem).
- **[dono]** Decidir se a rede precisa de sigilo (cifragem). Hoje não tem (D-009); a saída simples
  é túnel SSH/WireGuard, a outra é uma biblioteca (libsodium/Noise) como dependência.
- **[agente]** Rede e backend Vulkan no Windows (Winsock no lugar de `poll`/`accept4`/`pipe2`,
  `LoadLibrary` para o loader, `BCryptGenRandom`, `SetConsoleCtrlHandler`, ACL no lugar de `chmod 600`).
  **Adiado por D-010** (o desktop usa pendrive por enquanto); volta se o pendrive for impraticável
  ou se o critério 8 do plano (outros hardwares) pedir. Cobertura possível aqui: MinGW e Wine
  (compilação, rede e CPU); a GPU só no Windows real.

## Fase 5 em diante

- **[agente]** REA e Craft Anything: a avaliação e a integração opcional saíram
  ([H-005](HISTORICO.md#h-005), D-012). Falta rodar o REA de verdade (`make reverse install`, depois
  `rea setup` por conta do dono) e testá-lo nos binários **do próprio projeto**; Craft Anything só
  ganha versão fixada depois de testado (é alfa).
- **[dono]** Decidir se o projeto ganha CI (GitHub Actions com lavapipe dá para rodar
  `make check` e `make vk-validate` sem GPU).
- **[dono]** Decidir a política de `CHANGELOG.md` (quando criar, primeira versão).
