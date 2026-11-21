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
   limpa e ver se o resultado é um número ou um "não suportado" com motivo. **Primeira rodada feita neste container** ([H-116](HISTORICO.md#h-116): número, ou motivo, como o critério pede); **falta** uma máquina que o projeto nunca viu (**[dono]** ou outra pessoa).

## Depois da revisão de 2026-11-09 ([H-008](HISTORICO.md#h-008), [H-009](HISTORICO.md#h-009))

Os cinco itens da revisão saíram (D-018). O que eles deixaram:

- **CI: pausado por decisão do dono** (2026-11-14, [H-042](HISTORICO.md#h-042); `CI_ENABLED=false`): só roda quando o dono pedir (`make ci ARGS=run`).
  Histórico do item: **Decidir o estado do CI e ligar o interruptor** ([D-028](DECISOES.md), [H-023](HISTORICO.md#h-023)): o CI já rodou (passou
  no PR #5 em ~13 min; em `main` uma execução falhou no passo ASan/UBSan em 2a90fa6 e a seguinte passou, causa **não investigada**).
  O interruptor novo vem **desligado por padrão**; só vale depois que a mudança chegar ao `main`. Para pausar de fato, rode
  `make ci ARGS=pause` (eu não consigo: o proxy desta sessão bloqueia a API de variáveis, HTTP 403) e use `make ci ARGS=run`
  quando quiser ver os testes. Conferir na página de uso do Actions que um job pulado **não** consome minutos (hipótese de D-028).
- **[dono]** `reduce_sum` e `gemm` nas GPUs reais: feito na RX 5700 e na RTX 4050 (conformidade e `vk-validate`, [H-032](HISTORICO.md#h-032)).
  Falta só o `ctest` **inteiro** no desktop (hoje só alguns binários de teste foram lá).
- **[agente]** GEMM no limite de 2^30 multiplicações e `reduce_sum` acima de 128 MiB: **testados** na CPU e no lavapipe ([H-097](HISTORICO.md#h-097), D-064: `conformance_big`, 2,9 s, tudo exato,
  `vk-validate` ok). **Falta:** **[dono]** rodar `make test` (ou `build/tests/test_big_ops`) na RX 5700 e na RTX 4050 e ler os tempos impressos **antes** de mexer em `kGemmMacsPerSubmit`.

## No PC do dono (o próximo passo de verdade)

Tudo abaixo já tem ferramenta pronta; falta rodar nas máquinas reais. O desktop só tem Windows:
usa-se **Ubuntu 24.04 ao vivo por pendrive** ([D-010](DECISOES.md), guia em
[`pendrive.md`](pendrive.md)). Ordem sugerida:

1. **[dono]** Notebook: `make bundle` (o de 2026-11-04 está 5 commits atrás) e `make keygen` (já existe); copiar o pacote e a chave para o pendrive B.
   → [H-004](HISTORICO.md#h-004)
2. **[dono]** Desktop ao vivo: `make preflight`, instalar o que faltar, `make`,
   `make report LABEL=desktop-rx5700`, copiar o arquivo `inventory/*relatorio.md` para o pendrive B
   e trazê-lo; eu preencho a linha da placa em `docs/hardware-matrix.md`. Idem no notebook com
   `LABEL=notebook-rtx4050`. → [H-004](HISTORICO.md#h-004), [H-001](HISTORICO.md#h-001)
2b. **[dono]** O desktop está **sem internet**, e a sessão ao vivo precisa dela para o `make preflight` instalar compilador e
   cabeçalhos. Saídas: `tools/mk link --share-internet` no notebook (empresta a internet pelo cabo; mudança de sistema, você
   roda) ou levar o binário compilado no notebook: ele pede só GLIBC_2.38 e GLIBCXX_3.4.31 (`objdump -T`), que o
   Ubuntu 24.04 e o 26.04 têm (**inferência**; rodar lá confirma). → [H-010](HISTORICO.md#h-010)
3. ~~`make vk-validate` no desktop~~ feito em 2026-11-14 ([H-032](HISTORICO.md#h-032)).
4. **[dono]** `tools/mk spread --gpu-only --repeat 5 --json > spread-<máquina>.json` (com as duas
   GPUs ao alcance, pela rede) e guardar em `docs/inventory/`; o `bench` já vem no relatório do
   passo 2. → [H-002](HISTORICO.md#h-002)
5. **[dono]** Fase 4, passo 3 (Ethernet): **siga [`rede.md`](rede.md)**; `make link` faz o fluxo inteiro (`apply`, `offer`, `serve` no desktop; D-019)
   e diz o comando que falta ([H-010](HISTORICO.md#h-010)). Resumo: `make keygen` numa máquina, copiar o `roda.key` para a
   outra, `make serve LISTEN=<IP da placa>:7700` no desktop e, no notebook,
   `make selftest REMOTE=<IP>:7700`, `make bench REMOTE=<IP>:7700 DEVICE=remote:N` (o N da placa no `make info REMOTE=<IP>:7700`) e
   `make spread REMOTE=<IP>:7700 ARGS=--gpu-only`. Guardar as saídas. A porta 7700 precisa estar
   liberada no firewall do desktop (mudança de sistema: o dono decide). → [H-002](HISTORICO.md#h-002)
5b. **[dono]** `make experiment LABEL=desktop-rx5700 ARGS=--gpu-only` em cada máquina e, com a rede
   montada, `make experiment LABEL=notebook REMOTE=<IP>:7700 ARGS=--gpu-only` (D-011; `summary.md`
   com teto, ruído e ganho por carga). Para Wi-Fi ruim, `REMOTE_TIMEOUT_MS=120000`.
6. ~~`droptest` com o cabo~~ feito ([H-042](HISTORICO.md#h-042)): o serve soltou a conexão 26 s depois da queda e continuou no ar. Falta guardar o
   tempo do lado do cliente numa próxima vez (`make link ARGS=droptest 2>&1 | tee ...`).
7. **[dono]** Wi-Fi (passo 5), só depois do Ethernet caracterizado.
8. **[dono]** Dizer se `vulkaninfo`, `clinfo` e `vulkan-validationlayers` podem ser instalados
   (o inventário registra a falta deles; nada é instalado sozinho).

## Regra de precedência (D-041): o que ainda falta ([H-053](HISTORICO.md#h-053))

Feito em 2026-11-16: `preflight`, `report`, `inventory`, `bundle`, `usb` (lsblk e origem), `vk-validate`, `docs`, `ci`, `reverse` e o `roda-check.cmd` seguem a frase-padrão, com o caso
`tools_precedence` (mutação conferida em cada um). Já seguiam: `link`, `experiment`, `llm`, `winpkg`, `resumo` e a CLI (chave e servidor).
Feito em 2026-11-17 ([H-070](HISTORICO.md#h-070), [H-071](HISTORICO.md#h-071)): `usb prepare` com `roda-auto.sh`, `link.sh`, binário e chave ausentes, `vk-validate` sem as camadas, `tools/mk` sem `make` e os alvos do
Makefile sem `cmake`, `ctest`, `glslangValidator`, `python3`/`pip`, `g++`/`clang++` ou sem build, ganharam caso (mutação conferida). Fechado em 2026-11-18:

- **[agente]** Revisão de `tools/mk`, `sanitize.sh` e dos alvos do Makefile **feita e fechada**. Saíram: (a) `make tsan` sem libtsan ([H-074](HISTORICO.md#h-074)), (b) `make` com compilador sem `<format>` ([H-072](HISTORICO.md#h-072)),
  (c) `ml-demo` sem NumPy ([H-073](HISTORICO.md#h-073)) e o `sanitize.sh` sem redirecionar ([H-077](HISTORICO.md#h-077)).

## Rotina do desktop a cada boot (pedido do dono, 2026-11-14; feita em simulação em [H-054](HISTORICO.md#h-054))

Feito: a página [`rotina-desktop.md`](rotina-desktop.md) e `sh link.sh alvo` / `alvo desfazer` (IP fixo com gateway e DNS, energia AMD em `high`, depois o `serve`), conferidos
**só com simulação** (`tools_link_alvo`, nove mutações). Falta:

- **[dono]** Rodar `sh link.sh alvo` **no desktop ao vivo de verdade** (com o `roda` e o `roda.key` do kit ao lado) e dizer o que não bateu: se o NetworkManager do ao vivo aceita o `sudo nmcli`,
  se a RX 5700 vai a `high` (o arquivo no `card` certo), se o `selftest` passa e se o `desfazer` devolve a rede. Registrar em `hardware-matrix.md`.
- **[agente]** Energia na NVIDIA, Intel e Windows (tabela de D-040): o `roda info` já **lê e mostra** o estado e os comandos ([H-067](HISTORICO.md#h-067), D-050), **sem automatizar**. **Falta:** conferir nas fontes (a rede do ambiente não alcançou a documentação da NVIDIA nem da Microsoft), **medir** numa NVIDIA, numa Intel e no Windows, colar uma saída real de cada programa, o driver `xe`; só depois o `alvo` pode mexer além da AMD.
- **[dono]** **Decidir:** aplicar a D-039 (organização) antes de mover a página para `docs/guia/`?
- **[dono]** Com o **desktop desligado**, espetar o pendrive do Ubuntu no notebook e rodar `make usb` (só leitura): se ele tiver partição gravável, o
  kit pode ir nele; se não, fica o caminho acima. Nunca tirar o pendrive com a sessão ao vivo ligada (derruba o desktop).
- **Achado (fato, 2026-11-14):** a partição do Windows no NVMe do notebook é **BitLocker**: o Linux não grava nela. Arquivos para o Windows vão por
  pendrive (exFAT/FAT32) ou pela release do GitHub.

## Pares de sistemas: origem → alvo (pedido do dono, 2026-11-14; D-036)

**Origem** = a máquina de quem usa (roda o programa, o Python, a interface). **Alvo** = a máquina que empresta as placas (`roda serve`).
Estado de cada par, do mais pronto ao menos. "Ao vivo" = Linux de pendrive (D-010). Atualize esta tabela quando um par for testado.

| # | Origem → alvo | Estado | O que falta |
|---|---|---|---|
| 1 | **Linux instalado → Linux ao vivo (pendrive)** | **Testado** (H-010, H-032, H-041): notebook Ubuntu 26.04 → desktop Ubuntu 26.04 ao vivo, cabo direto, RX 5700 | **[dono]** `droptest` com o cabo (consertado em H-041); pendrive que sobe sozinho (seção abaixo) |
| 2 | Linux instalado → Linux instalado | **Não testado pela rede** (só loopback e container). Mesmo binário: deve funcionar (inferência) | **[dono]** rodar `make link`/`rede.md` entre dois Linux instalados; firewall do alvo (porta 7700) |
| 3 | Linux ao vivo → Linux ao vivo | Não testado | levar o binário compilado (pede GLIBC 2.38 e GLIBCXX 3.4.31, H-010) ou compilar na sessão; `link.sh` assume que a origem tem o projeto |
| 4 | **Windows → Linux ao vivo (pendrive)** | **Cliente pronto, conferido no Wine** ([H-043](HISTORICO.md#h-043)): `make win-package` gera o pacote portátil; `roda.exe` usa a RX 5700 do desktop | **[dono]** rodar no **Windows de verdade** (`roda-check.cmd`, trazer o relatório); desktop com IP fixo `192.168.50.1` (o notebook no Windows não entrega DHCP). **[dono]** rodar o `roda.exe` com Vulkan (a RTX 4050 local): compila, **não rodou** ([H-050](HISTORICO.md#h-050)). `winpkg.sh` já monta o pacote com Vulkan ([H-051](HISTORICO.md#h-051)). **[agente]** ACL da chave; `test_capi`/`test_transport` no Windows; `roda-gui` (D-037); job de CI Windows |
| 5 | Windows → Linux instalado | Não existe | o mesmo do 4 (o alvo é igual ao do 2) |
| 6 | Windows com WSL2 → Linux (qualquer) | Não testado | **[dono]** conferir se o binário de Linux roda no WSL2 como origem; a rede do WSL2 é NAT (o cabo direto é do Windows, não do WSL) — hipótese de que funciona como origem só para remotos, sem GPU local |
| 7 | Linux → Windows (alvo) | Não existe | **[agente]** servidor em Winsock (`accept`, `WSAPoll`, encerrar por `SetConsoleCtrlHandler`), Vulkan no Windows, regra de firewall (admin: mostrar o comando), a chave com ACL; depois do 4 |
| 8 | Linux → Windows com WSL2 (alvo) | Não testado | **[dono]** medir se a GPU aparece no WSL2 (hipótese: Mesa "dzn", Vulkan sobre Direct3D 12) antes de prometer; porta exposta do WSL2 (NAT) |
| 9 | Windows → Windows | Não existe | 4 + 7 |
| 10 | macOS → qualquer / qualquer → macOS | Não existe | Vulkan por MoltenVK (`VK_KHR_portability_enumeration`), `dlopen` existe; rede POSIX quase igual; sem máquina para testar (adiado) |

Para todos os pares: a rede **não tem sigilo** (D-009): só cabo direto ou rede de confiança; fora disso, túnel SSH/WireGuard.

## Interface gráfica e aplicações de IA (D-037, D-038; pedido do dono, 2026-11-14)

- **[agente]** **`roda-gui`** (D-037): **feito sem janela** ([H-068](HISTORICO.md#h-068), D-052): alvo `RODA_BUILD_GUI`, Dear ImGui do commit conferido em `.tools/imgui/`, telas de conexão, dispositivos com teste e cabo, rasterizador por software e captura em PPM, testes com cliques simulados. **Falta:**
  a **janela de verdade** (GLFW + OpenGL 3 no Linux, Win32 + Direct3D 11 no Windows: **[dono]** precisa de uma tela para eu poder conferir; ou o dono abre o `.exe`/binário e diz o que viu), as telas de teste de desempenho (`bench`) e de modelos (D-038), o `.exe` no Windows.
- **[agente]** **GGUF → servidor OpenAI dividido entre as placas** (D-038, caminho 1): `llama-server --rpc` orquestrado pelo RODA, com a divisão escolhida
  pela memória e velocidade medidas; GGUF de arquivo, do Hugging Face (soma conferida) ou da pasta do Ollama (conferir o formato antes).
- **[agente]** **Recomendação antes de baixar** (D-038, caminho 4): tabela de tamanho por modelo e quantização + inventário → "cabe em X; dividido roda a ~N tokens/s".
- **[agente]** Conferir nas fontes primárias, antes de prometer: Ollama com Vulkan e com divisão entre máquinas; o formato dos blobs do Ollama; quais apps do Pinokio
  aceitam um endpoint OpenAI. (O `stable-diffusion.cpp` com Vulkan e RPC foi lido em 2026-11-15: o que o doc diz e o que não diz está em [D-042](DECISOES.md); **compilado** em 2026-11-16 ([H-069](HISTORICO.md#h-069), D-051: `make sd`);
  falta **rodar um modelo**, numa GPU.)
- **[agente]** Imagem e vídeo: convolução no dispositivo (já pendente na ponte de ML) antes de qualquer promessa para ComfyUI/Forge.
- **[dono]** ComfyUI/LTX (D-042, proposta): medir em 0,4 e 0,9 MP o tempo, o pico alocado e reservado de VRAM, a RAM usada e o tamanho em disco de cada
  arquivo (difusão, codificador de texto, VAE); confirmar nome e versão do modelo e do codificador. **[agente]** depois: decidir entre separar por estágio,
  alternativas baratas ou o modo 3; só então pensar em convolução/atenção no RODA.
- **[dono]** D-042, A1 feito em parte ([H-049](HISTORICO.md#h-049)): tempos, arquivos e a configuração dos 5 s em 0,4 e 0,9 MP estão registrados. **Falta:** o pico de VRAM (alocada e
  reservada) e a RAM durante a execução; **repetir com a duração que dava OOM (30 s)** e, se der, em 10 s e 20 s para ver a curva; uma **segunda execução idêntica** (cache) para separar carga
  e codificação do resto; comparar a **qualidade** (mesma semente, mesma imagem) entre 0,4 e 0,9; e o A4 (codificador fora da placa, VAE em blocos).
- **[agente]** D-042, próximos passos depois das medições do dono: (a) **conferir nas páginas oficiais**, que esta sessão não conseguiu ler: o modelo LTX e o codificador de texto
  (nome, parâmetros, tamanhos de arquivo; `huggingface.co` e `docs.ltx.video` estavam bloqueados), a matriz oficial de GPUs do ROCm, o README do ComfyUI-MultiGPU; (b) compilar o
  `stable-diffusion.cpp` com Vulkan em `.tools/` (D-023: versão fixada e soma conferida) e rodar o LTX numa placa, medindo pico e tempo; (c) só depois o RPC em cabo direto
  (o servidor não autentica); (d) o planejador por papéis: **primeira fatia feita** ([H-055](HISTORICO.md#h-055); `roda plan`: memória e bytes movidos) e a decisão do dono sobre o limite do "autoconfigurar" para energia. **Velocidade (GEMM) e banda de escrita medidas já alimentam o plano** (`--measure`, [H-057](HISTORICO.md#h-057)). O **disco** também entra ([H-058](HISTORICO.md#h-058); `--disk-path`/`--disk-mib-s`). **"Aplicar" e a banda/disco do remoto vistos de lá estão feitos** ([H-061](HISTORICO.md#h-061), D-044: `roda model-put`, `--remote-model`, `measure_device` no protocolo). **Falta no planejador:** o disco no **Windows**: **escrito e compilado** ([H-066](HISTORICO.md#h-066), D-049), **falta rodar no Windows de verdade** (**[dono]**: `roda plan --disk-path ARQUIVO` e comparar com `--disk-mib-s`); **cota total** e **retomada** do envio: **feitas** ([H-064](HISTORICO.md#h-064), D-047; **falta** sigilo na rede, parciais velhos que expiram e a corrida entre duas conexões do mesmo nome); o comando que **executa o plano inteiro** saiu ([H-065](HISTORICO.md#h-065), D-048: `roda apply`; **ele não inicia ComfyUI nem llama.cpp**, termina com o modelo na máquina do estágio e o plano final; falta comparar o conteúdo e não só o tamanho, GPU remota de verdade e estágio com vários arquivos); testar **em rede de verdade** com arquivos de dezenas de GB; os testes de `statvfs` e do temporário (levar o estágio à máquina escolhida, com cópia do modelo e soma conferida) e o corte por camadas; **rodar `roda plan` nas máquinas do dono**.

## Ponte de ML (D-021, D-022): o que falta

Feito e medido nas duas máquinas → [H-012](HISTORICO.md#h-012). Funciona e confere; **ainda não é mais rápido** que a CPU
com BLAS. Em ordem do que mais deve render:

A ordem abaixo vem do parecer em [`VIABILIDADE.md`](VIABILIDADE.md) ([H-013](HISTORICO.md#h-013)): a medição por fase
mostrou que o tempo ia no transporte dos dados, não no kernel.

- **[dono]** Rodar `make link ARGS=droptest` (puxar e recolocar o cabo quando o script mandar).
- **Modo 2 na biblioteca** (D-023; o critério de parada passou, [H-014](HISTORICO.md#h-014)). As partes (a) e (b) saíram: a
  camada densa é operação do dispositivo (`Device::dense`; [D-034](DECISOES.md), [H-030](HISTORICO.md#h-030)) e o MLP inteiro
  mora no dispositivo (`roda::ResidentModel`, `roda_model_*`, `Context.model`; [D-035](DECISOES.md),
  [H-031](HISTORICO.md#h-031)). Falta:
  - **[dono]** Conformidade (`dense`, NaN pela ReLU), `vk-validate` e `make modes` rodaram nas duas placas ([H-032](HISTORICO.md#h-032)).
    Os números do `mlp_chain` em `FERRAMENTAS.md` já são da versão nova (H-040). Falta medir `dense` contra `gemm` + viés e
    ReLU no host: segue **hipótese**.
  - **[dono]** Modelo residente pela rede: o `modes` de H-032 mostra RTX + RX 5700 = 1,16× a RTX sozinha (lote 8192); falta medir contra
    camada por camada (H-031 deu ~29% em loopback). Um alvo de medição
    no `make` (por exemplo, uma seção no `ml-demo`) ainda não existe: o script de H-031 ficou fora do repositório.
  - **[agente]** (c) Adaptadores sobre o modelo: saíram o do PyTorch (`roda.torch.ResidentMLP`, [H-035](HISTORICO.md#h-035)) e o do Keras
    (`roda.tf.ResidentMLP`, com `refresh()` explícito, [H-037](HISTORICO.md#h-037)). Falta medi-los nas placas e pela rede.
  - **[agente]** Um modelo maior que a memória de **uma** placa: **feito** ([H-062](HISTORICO.md#h-062), D-045: `LayeredModel`, `plan_layer_split`, `roda layers`; [H-063](HISTORICO.md#h-063), D-046: API em C e Python, e o corte refeito quando um dispositivo cai).
    **Falta:** **medir em máquinas reais** se o pipeline ganha tempo e o que a ativação custa pela rede; provar a queda com **placa de verdade** e por Wi-Fi (só loopback e dispositivos falsos); (retomar o lote de onde parou **saiu** para a queda do último estágio: [H-109](HISTORICO.md#h-109), D-072, e `resumed_rows` em C/Python [H-111](HISTORICO.md#h-111); falta poupar o que já passou pelos estágios intermediários;)
    (voltar a usar um dispositivo excluído **saiu**: `LayeredModel::readmit`, [H-102](HISTORICO.md#h-102), D-067, e a API em C/Python, [H-103](HISTORICO.md#h-103), D-068; a readmissão automática a cada N `forward` ([H-105](HISTORICO.md#h-105), D-069) e o teste de `readmit` em thread paralela a `forward` ([H-106](HISTORICO.md#h-106)) **saíram**; `readmit_every` na API em C/Python **saiu** ([H-110](HISTORICO.md#h-110), D-073, sem mudar a struct); o disparo por tempo **saiu** ([H-114](HISTORICO.md#h-114), D-075, e a ponte, [H-115](HISTORICO.md#h-115));) a velocidade para a ordem do corte vir de uma medição guardada (hoje: `measure`, a cada criação). (O teste que distingue "a exclusão só é gravada com corte novo" **saiu**, com 3 dispositivos e não 4: [H-099](HISTORICO.md#h-099).)
  - **[agente]** `dense` em meia precisão: **feito no dispositivo** (CPU, Vulkan, rede; [H-101](HISTORICO.md#h-101), D-066). **Falta:** API em C e Python, `ResidentModel` em fp16/bf16, outras ativações (**sigmoide e GELU saíram**, [H-117](HISTORICO.md#h-117), D-076; faltam tanh/swish, o GELU exato e o mapeamento nos adaptadores; softmax não é por elemento) e medir em GPU real (o `packHalf2x16` de uma GPU pode arredondar diferente).
- **[agente]** Modo 3: medir o llama.cpp com outros modelos e divisões (`-ts`), e a RX 5700 sozinha com descarga parcial
  no desktop (o modelo de 9 GB não cabe no disco em RAM da sessão ao vivo; precisa de outro meio).
- **Pesos residentes:** feitos ([D-033](DECISOES.md), [H-028](HISTORICO.md#h-028)): `roda::ResidentMatrix`, `roda_tensor_*`,
  `Context.tensor` e o padrão do `roda.torch.Linear`. Falta:
  - Medido nas placas ([H-032](HISTORICO.md#h-032)): pesos residentes 1,33× (RTX), 1,12× (RX 5700 pelo cabo). O PyTorch na CPU ainda ganha.
  - **[agente]** Keras: o `roda.tf.Dense` isolado continua sem pesos residentes (a pilha inteira já tem, em `roda.tf.ResidentMLP`, com `refresh()`).
  - **[agente]** Despejo quando a memória do dispositivo enche (hoje: `out_of_memory` e o bloco vai a outro). (`batch_matmul` com B residente **saiu**: já é `matmul` sobre `count*m` linhas, [H-107](HISTORICO.md#h-107), D-070; a matriz **emprestar** os bytes do chamador **saiu**: [H-108](HISTORICO.md#h-108), D-071; falta medir o ganho com um modelo de vários GB.)
- **Pela rede, dividir o modelo, não cada operação:** a divisão por **lotes** inteiros saiu com o modelo residente (D-035):
  cada bloco de linhas atravessa todas as camadas numa máquina só. A divisão por **camadas** saiu ([H-062](HISTORICO.md#h-062), D-045).
- **[agente]** Kernel `gemm` do Vulkan mais rápido (hoje é o direto: uma invocação por elemento de C, laço de k): ~580
  GFLOP/s na RTX 4050, uma fração do que a placa alcança. Passa a ser o limite depois dos tensores residentes.
- **[dono]** Leitura do Vulkan (H-013): a **escolha de caminho** agora tem teste ([H-027](HISTORICO.md#h-027)); o **desempenho**
  continua conferido só pela medição de H-013. Ao rodar o `make test` na RX 5700, o `conformance_vulkan` de lá exercita o caminho de verdade.
- **[agente]** Meia precisão (D-026, [H-017](HISTORICO.md#h-017)): (a) o kernel `gemm_half` é ~30% mais lento que o de
  float32 na RTX 4050 (4,2 → 5,5 ms), por conversões e divisões a mais: tentar uma invocação por 2 colunas vizinhas da mesma linha
  (sem a divisão por par) e a leitura de duas palavras de uma vez; (b) o envio remoto caiu 42% e não 50%: achar o custo fixo por
  operação de rede (~41 ms para duas escritas; HMAC, TCP); (c) `mlp_chain`, `bench` e `spread` ainda são só float32; (d) fora de
  escopo até agora: acumulação em meia precisão, fp8 e produto de tipos misturados.
- **[agente]** Mais operações no dispositivo (softmax, convolução; viés e ReLU já existem em float32 dentro do `dense`, D-034, e
  faltam em meia precisão), para outros tipos de camada rodarem sem voltar ao host. Cada uma: kernel na CPU de referência, no
  Vulkan, conformidade e capacidade em `DeviceInfo`.
- **[agente]** **Deixar de fora o dispositivo que só atrasa:** feito no `split` ([H-042](HISTORICO.md#h-042): 0,38× → 1,04×, regra de 8×) e **no `matmul`, como opção** ([H-085](HISTORICO.md#h-085), D-057:
  `MatmulOptions::skip_slow`, vazão medida nas chamadas anteriores, mesma regra de 8×, desligada por padrão). **Falta:** (a) **[dono]** medir se evita o 0,39× do `matmul` com 3 GPUs, **agora com `make matmul ARGS=--skip-slow REMOTE=...`** ([H-090](HISTORICO.md#h-090), D-061; a vazão inclui subir B:
  pode excluir um remoto útil na primeira chamada); (b) se servir, expor na API em C e no Python e decidir o padrão; (c) o **modelo residente** (`model.cpp`, que corta por conta própria e não lê as opções do
  `matmul`); (d) o caminho de medida na linha de comando **saiu** (`roda matmul`, H-090); `hedge` segue fora (H-083).
- **RX 5700 em clock baixo: confirmado e contornável** ([H-042](HISTORICO.md#h-042)): no nível `high`, 374,7 GFLOP/s contra 146,5 no `auto`.
  Padrão decidido em **D-040**: energia sempre no máximo. **[agente]** O `roda info` (e o relatório do Windows) avisa quando uma placa **não** está no
  máximo e mostra o comando e o desfazer (AMD primeiro, pelo sysfs); o `link.sh alvo` põe `high` no desktop ao vivo (seção "Rotina do desktop").
  **[agente]** Conferir nas fontes e medir o caminho da NVIDIA, da Intel e do Windows (tabela de D-040) antes de automatizar (a leitura e o aviso saíram: [H-067](HISTORICO.md#h-067)). **A RTX 4050 do notebook
  oscila de 131 a 366 ms no mesmo gemm** ([H-045](HISTORICO.md#h-045)): medir com o perfil de energia em `performance` antes de concluir qualquer ganho.
- **[agente]** Política de fila para a cauda nesta carga: o bloco do dispositivo lento (o remoto) fecha a chamada. **Feito:** com `cost_aware` e média conhecida, o `matmul` manda a cauda ao rápido
  com dispositivos falsos ([H-081](HISTORICO.md#h-081)); a política é escolhida na API em C e no Python ([H-082](HISTORICO.md#h-082), D-055). **Falta:** (a) **[dono]** medir em GPU real se encurta o `matmul`
  (`Context(policy="cost_aware")`); (b) blocos de tamanho proporcional à velocidade: a versão **decrescente** saiu como opção experimental (`MatmulOptions::decreasing`, [H-084](HISTORICO.md#h-084), D-056) e o modelo mostra que **não é ganho geral**; falta **[dono]** medir em hardware real (se não ajudar, a opção sai) e o tamanho de fato proporcional à velocidade, que pede atribuir blocos a dispositivos (a fila `pull` não atribui); (c) `hedge` no `matmul` ([H-083](HISTORICO.md#h-083)): **não** é só expor uma opção na API (o `matmul` nunca submete tarefa duplicável, então a opção não faria nada); precisa de `submit_hedged` no `run_pieces` **e** de saída por tentativa, para a duplicata não escrever nas mesmas linhas de C que a original; só depois da medida.
- **[agente]** Reconexão no **Wi-Fi** (D-022): a sessão reconecta ([H-056](HISTORICO.md#h-056)) e o **runtime suspende e espera** o dispositivo ([H-060](HISTORICO.md#h-060)); C: `roda_set_reconnect`, Python: `Context(reconnect_s=N)`. **Falta:** o `matmul` e os
  adaptadores com uma queda no meio de uma conta longa (provar com o servidor caindo no meio; tensores e modelos residentes **se refazem sozinhos** na volta, [H-112](HISTORICO.md#h-112), D-074; os buffers soltos ainda se perdem); a CLI de longa duração (`spread`, `split`) com `--reconnect-s`; e **testar em Wi-Fi de verdade**.
- **[agente]** Treino: os adaptadores são só de inferência (sem gradiente). Um `torch.autograd.Function` com o gradiente
  da multiplicação (duas multiplicações a mais) permitiria treinar; medir antes se compensa.
- **[agente]** Linha de base: llama.cpp com Vulkan e RPC nas mesmas duas máquinas (D-013, D-014), para comparar.
- **[dono]** Confirmar o nome do pacote `roda-gpu` (D-025) antes de publicar no PyPI. Feito o resto do empacotamento:
  [H-016](HISTORICO.md#h-016).
- **[agente]** Wheels para outras distribuições (`manylinux`, com `cibuildwheel` no CI): o `.whl` de hoje pede a glibc e a
  libstdc++ desta máquina (2.38+ / GCC 13+). Publicar no PyPI só depois disso e do nome confirmado.
- **[agente]** `make debug` (ASan) agora roda os testes Python sem PyTorch/TensorFlow (`python_asan_*`, com `LD_PRELOAD`; H-040); os com PyTorch e
  TensorFlow seguem fora do ASan. O CI não instala PyTorch/TensorFlow: lá esses casos saem pulados.

## Achados de 2026-11-13 ([H-030](HISTORICO.md#h-030))

- **[agente]** Os cinco `.spv.inc` vêm do mesmo glslang (15.1.0, [H-075](HISTORICO.md#h-075)) e **o glslang fixado em `.tools/glslang/` já existe** (`make glslang`, [H-086](HISTORICO.md#h-086), D-058): com ele o
  teste de conteúdo (`vulkan_spirv_current_<shader>`) deixa de pular. **Falta:** **[dono]** rodar `make glslang ARGS=setup` e `make glslang ARGS=status` na sua máquina (Ubuntu 26.04) e ver os cinco
  `vulkan_spirv_current_*` passarem em vez de pular (**não conferido** fora deste container); rodar o `gemm_half` regerado numa GPU de verdade (`make vk-validate` e conformidade na RX 5700 e na RTX 4050);
  e, se o pool do `archive.ubuntu.com` remover a versão fixada (**hipótese**), trocar a fixação junto com `make shaders`. Fora de Linux amd64 com `dpkg` o script não serve (usa-se `GLSLANG=`).
- **[agente]** Mensagens de `Status`: o guarda lê **toda** construção, o texto do sistema passa por `system_error_text`/`resolver_error_text` e o texto de erro da rede é filtrado ([H-087](HISTORICO.md#h-087), D-059). **Falta:**
  (a) as cadeias do `DeviceInfo` que o servidor manda **já são filtradas** ([H-088](HISTORICO.md#h-088), D-060); uma operação nova do protocolo que leia cadeia tem de usar o filtro;
  (b) o **idioma** do texto da rede não é conferido em tempo de execução (só ASCII imprimível e tamanho); (c) `.what()` de exceção de tarefa do chamador (texto do chamador, permitido só em `runtime.cpp` e `layered.cpp`);
  (d) o ramo do Windows de `system_error_text`/`resolver_error_text` **não foi compilado** (compilar com `make win-package` onde houver MinGW); (e) `log(...)` segue em português (item da Fase 2).

## Rótulos de hardware nos logs (pedido do dono, 2026-11-13)

Feito ([H-018](HISTORICO.md#h-018); `selftest`, `serve` e `split` em [H-020](HISTORICO.md#h-020); sensores por PCI em [H-022](HISTORICO.md#h-022)). Falta:

- **[agente]** `stability`: o endereço PCI na `DeviceInfo` **saiu** ([H-076](HISTORICO.md#h-076), D-054): com endereço, o sensor casa pelo `PCI_SLOT_NAME` do `uevent` e duas placas iguais se separam (provado numa árvore falsa). **Falta:** ver o endereço de `VK_EXT_pci_bus_info` numa GPU de verdade (o lavapipe não o anuncia) e o casamento no `stability` da RX 5700 e da RTX 4050 ([H-022](HISTORICO.md#h-022)): **[dono]** `roda info` e `make stability` nas duas e colar a linha `pci address=`.
- **[agente]** O nome da CPU vem de `/proc/cpuinfo`: em macOS/Windows aparece "CPU (model unknown)". Só valerá quando houver port.

## Tornar público e usável por outras pessoas (adendos do dono, 2026-11-12)

- **[dono]** O repositório é privado e vai ficar público. Antes: revisar dados pessoais nos documentos (IPs são da rede
  direta, mas há nomes de máquina e caminhos em saídas coladas), `SECURITY.md`, política do `CHANGELOG.md` e o nome do
  pacote (D-025 propôs `roda-gpu`).
- **[dono, decidido em 2026-11-13]** A publicação no PyPI fica para o **fim do projeto**, quando tudo estiver conferido e bem
  documentado; até lá o nome `roda-gpu` não é reservado (risco aceito: alguém pode pegá-lo antes).
- **Documentação em português e em inglês:** feita para os documentos principais ([D-030](DECISOES.md),
  [H-026](HISTORICO.md#h-026)): `README`, `CONTRIBUTING`, `SECURITY`, `USO`, `CONECTAR`, `cabo-direto`, `rede` e `FERRAMENTAS` têm
  versão em `docs/en/`, e o teste `docs_english_current` falha se uma fica para trás. Falta:
  - **[dono]** **Revisar o inglês** (ninguém além do agente leu as traduções: são **14 documentos**; o último a entrar foi o `testing.md`, [H-095](HISTORICO.md#h-095)) e dizer se a lista de "principais" está certa.
  - **[dono]** Decidir o idioma da **saída dos scripts** de `tools/` e do `make help` (hoje português; D-004 só manda inglês no
    `roda`). As traduções colam a saída como ela é e explicam `OK`/`FALTA`/`AVISO`; quem não lê português usa o `link.sh` com
    a documentação ao lado. Mesma decisão que a dos logs (Fase 2, abaixo). Custo de mudar: ~40 casos de `tests/tools_test.sh`
    comparam trechos em português.
  - **[agente]** O `check` já compara os comandos dos blocos `sh` nos dois idiomas ([H-039](HISTORICO.md#h-039)); prosa e saída colada (`text`) seguem sem conferência.
- **[agente]** **Ficha técnica:** feita ([H-092](HISTORICO.md#h-092), D-062): o `make report` ganhou a ficha no topo. **Falta:** **[dono]** rodar `make report` numa máquina com GPU de verdade e ver se a ficha
  (e o parser dela, que lê o texto de `roda info`, `ctest` e `selftest`) sai certa lá; o `make experiment` segue com o resumo dele, sem uma lista de "não testado" própria.
- **[agente]** **A outra máquina em qualquer sistema.** Os caminhos e o que foi testado em cada um estão documentados para o
  usuário escolher ([`USO.md`](USO.md), seção 3; [H-026](HISTORICO.md#h-026)). Falta o trabalho em si: (a) rodar a rede entre
  **dois Linux instalados** (até hoje o servidor de verdade foi sempre o desktop ao vivo); (b) **WSL2 no Windows**: medir se a
  GPU aparece (hipótese: passa pelo driver do Windows e pelo Mesa "dzn") antes de prometer; (c) **Windows nativo** e macOS: o
  port de D-010 (Winsock, `LoadLibrary`, ACL), adiado.

## Pendrive que se configura sozinho (pedido do dono, 2026-11-12; parte feita em D-027, 2026-11-13)

Feito ([H-018](HISTORICO.md#h-018)): `make connect` (passo a passo), `make usb` (lista os pendrives seguros e grava o kit
**sem formatar**, só com a origem pronta) e `roda-auto.sh` (no alvo: uma linha, etapas que param na primeira falha, só escuta).
O que falta é a parte **sem digitar nada** no alvo e o teste no hardware:

- **[dono]** Rodar com um pendrive de verdade: `make connect` até `ORIGEM PRONTA`, `make usb`, `make usb ARGS='prepare --to <pasta>'`,
  e no desktop ao vivo `sh <pendrive>/roda-kit/roda-auto.sh`. Dizer o que não bateu (ponto de montagem, binário que não roda,
  tempo do IP). Depois, registrar em `hardware-matrix.md`.
- **[agente]** Pesquisar como o Ubuntu ao vivo roda algo no boot sem ninguém digitar. Tudo **hipótese** até ser testado:
  (a) partição de persistência (`writable`/`casper-rw`) com um serviço systemd ou um autostart da sessão; (b) semente do
  cloud-init NoCloud (partição `CIDATA`), mas é preciso conferir se a sessão ao vivo do *desktop* roda cloud-init;
  (c) ISO remasterizada, que é o mais pesado; (d) um `.desktop` na pasta do kit para abrir o terminal com duplo clique.
  Comparar o que sobrevive a um boot limpo e o que exige mexer no gravador.
- **[dono]** Decidir: o projeto pode **gravar o pendrive inteiro** (distro + kit) e, para isso, escrever em disco cru? Hoje
  não (nada privilegiado); um pendrive só de distro (ISO) não tem partição gravável, por isso o kit vai num segundo pendrive.
  Se sim: `usb.sh` ganharia um comando com confirmação pelo modelo e tamanho (nunca disco interno). E persistência (os
  arquivos ficam entre boots) ou só leitura? E o gatilho pode instalar pacote (`openssh-server`, o que estenderia D-020)?
- **[agente]** O gatilho de boot, quando existir, chama o `roda-auto.sh` (as etapas e o limite "só escuta" já estão lá) e abre o
  resultado num terminal sozinho, com o log no pendrive.
- **[agente]** Vários alvos: hoje um por vez, na faixa `192.168.50.x`. Um fluxo guiado para dois ou mais (faixa ou IP por alvo,
  `kit.env` por alvo, `REMOTE` com vários) não existe.
- **[agente]** Wi-Fi no `make connect`: hoje só impresso, como **não testado** (o caminho C do `CONECTAR.md`). Falta o teste real e a
  reconexão (item da ponte de ML).
- **Reserva:** o caminho manual testado fica em [`cabo-direto.md`](cabo-direto.md); se o pendrive automático falhar, é ele
  que vale. Ao mudar o fluxo do `link.sh`, atualize os dois e o [`CONECTAR.md`](CONECTAR.md).

## Fase 1 — Provar computação na RX 5700

- **[agente]** Inferência com uma implementação que tenha backend Vulkan (ex.: llama.cpp com
  `GGML_VULKAN`): script que compila numa pasta própria, baixa um modelo pequeno e mede tokens/s,
  sem instalar nada no sistema. Verificar licença e versão antes. Só faz sentido medir no PC.
- **[agente]** ROCm/HIP e OpenCL para a Navi 10: **ROCm conferido em fonte primária** ([H-098](HISTORICO.md#h-098), D-065): a versão oficial atual não lista a RDNA1, mas a lista do TheRock (branch de
  desenvolvimento) marca a `gfx1010` como pronta nos builds noturnos (hipótese até alguém rodar na placa). **Falta:** o **rusticl** (OpenCL do Mesa) na Navi 10 (as páginas do Mesa estão bloqueadas nesta rede);
  **[dono]** decidir se quer testar o caminho TheRock na RX 5700 (um build numa pasta do projeto, `hipinfo` ou equivalente) **antes** de qualquer backend HIP.
- `make stability SECONDS_RUN=600` em cada GPU: feito ([H-041](HISTORICO.md#h-041); 0 erros nas duas). Antes, 120 s ([H-032](HISTORICO.md#h-032); RX 5700 com sensores
  reais **rodando no desktop**: pelo `REMOTE` o sysfs lido é o do cliente). Falta o de 600 s e a RTX 4050 (driver NVIDIA sem sensor no sysfs).

## Fase 2 — Abstração de dispositivos

- **[agente]** Backends CUDA (driver API por `dlopen`, como D-003), HIP e OpenCL, com stub
  `not_built`. Só entram na matriz depois de testados no hardware.
- **[agente]** Backend Vulkan no macOS (MoltenVK, `VK_KHR_portability_enumeration`). No Windows saiu o `#error` e o loader é aberto de `System32`
  ([D-043](DECISOES.md), [H-050](HISTORICO.md#h-050)); falta rodar no Windows de verdade.
- **[agente]** Logs (`log(...)` em `src` e `backends`) ainda em português; as mensagens de `Status` já saíram em inglês ([H-024](HISTORICO.md#h-024)). Decidir se o log também vai para o inglês antes de abrir o repositório (o guarda `tools_status_english` não olha log).
- **[agente]** Orçamento: o tamanho real dos buffers já conta ([D-031](DECISOES.md), [H-027](HISTORICO.md#h-027)). Ficaram fora os
  intermediários de cópia e os temporários do gemm do Vulkan (vivem só durante a operação) e o lado cliente do dispositivo remoto
  (desconta o pedido; o servidor desconta o real). **[dono]** ver quanto o RADV e a NVIDIA arredondam: `roda --log debug selftest`
  mostra `buffer de N bytes (M alocados)`; no lavapipe M = N.

## Fase 3 — Runtime local

O runtime com tarefas independentes existe → [H-002](HISTORICO.md#h-002). Falta:

- **[agente]** **O teto passou de 10% no gemm** ([H-041](HISTORICO.md#h-041): RTX 4050 35,6%, RX 5700 local 38,7%; no saxpy segue < 1%): a
  sobreposição tem justificativa para cargas de gemm pelo critério de D-011. Item original:
- **[agente]** Filas assíncronas e sobreposição de cópia e computação (D-006); medir com o
  `bench` se o ganho existe antes de complicar a API. Plano de medição: [D-011](DECISOES.md). O teto
  de sobreposição já sai no `bench` ([H-006](HISTORICO.md#h-006)); **só implementar se passar de 10%**
  numa GPU real (na CPU o número não diz nada).
- **Atenuar a cauda** (o lento pega a última tarefa, D-008). A2 (`--policy cost`, D-014) e A3 (`--policy hedge`: duplicar a última
  tarefa; D-029, D-032, [H-025](HISTORICO.md#h-025), [H-027](HISTORICO.md#h-027)) estão no `spread`, conferidas só com dispositivos falsos. Falta:
  - A2 e A3: não compensam no saxpy ([H-041](HISTORICO.md#h-041)); no gemm ([H-042](HISTORICO.md#h-042)) o conjunto deu 1,8× a 2,0× com as três
    políticas, mas com desvio de ~25%: **inconclusivo**. Para decidir: mais rodadas (`--repeat 20`) com a máquina parada.
  - **[agente]** A duplicação no `matmul`, depois da medida. (`experiment.sh --policy hedge` saiu em 2026-11-14.)
- `make split` com dispositivos de verdade: feito ([H-032](HISTORICO.md#h-032); `speed` 1,03×, `equal` 0,19×).
- **Sigilo na rede: decidido "por enquanto, não"** (dono, 2026-11-14): o uso é por cabo Ethernet direto, local. **Observação para depois:** antes de
  usar fora do cabo (Wi-Fi, roteador, internet), voltar a este item. Texto original: Decidir se a rede precisa de sigilo (cifragem). Hoje não tem (D-009); a saída simples
  é túnel SSH/WireGuard, a outra é uma biblioteca (libsodium/Noise) como dependência.
- **[agente]** (Agora é o par 4 e o 7 da seção "Pares de sistemas", D-036.) Rede e backend Vulkan no Windows (Winsock e `LoadLibrary` já saíram, H-043 e H-050; faltam
  `SetConsoleCtrlHandler` e ACL no lugar de `chmod 600`).
  **Adiado por D-010** (o desktop usa pendrive por enquanto); volta se o pendrive for impraticável
  ou se o critério 8 do plano (outros hardwares) pedir. Cobertura possível aqui: MinGW e Wine
  (compilação, rede e CPU); a GPU só no Windows real.

## Fase 5 em diante

- **[agente]** REA e Craft Anything: a avaliação e a integração opcional saíram
  ([H-005](HISTORICO.md#h-005), D-012). Falta rodar o REA de verdade (`make reverse install`, depois
  `rea setup` por conta do dono) e testá-lo nos binários **do próprio projeto**; Craft Anything só
  ganha versão fixada depois de testado (é alfa).
- **[dono]** Decidir a política de `CHANGELOG.md` (quando criar, primeira versão).
