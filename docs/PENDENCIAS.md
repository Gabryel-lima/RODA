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

## Depois da revisão de 2026-11-09 ([H-008](HISTORICO.md#h-008), [H-009](HISTORICO.md#h-009))

Os cinco itens da revisão saíram (D-018). O que eles deixaram:

- **[dono]** **Decidir o estado do CI e ligar o interruptor** ([D-028](DECISOES.md), [H-023](HISTORICO.md#h-023)): o CI já rodou (passou
  no PR #5 em ~13 min; em `main` uma execução falhou no passo ASan/UBSan em 2a90fa6 e a seguinte passou, causa **não investigada**).
  O interruptor novo vem **desligado por padrão**; só vale depois que a mudança chegar ao `main`. Para pausar de fato, rode
  `make ci ARGS=pause` (eu não consigo: o proxy desta sessão bloqueia a API de variáveis, HTTP 403) e use `make ci ARGS=run`
  quando quiser ver os testes. Conferir na página de uso do Actions que um job pulado **não** consome minutos (hipótese de D-028).
- **[dono]** `reduce_sum` e `gemm` nas GPUs reais: `make test` na RX 5700 (no notebook, a conformidade e o `make vk-validate`
  já passaram na RTX 4050, no Intel e no llvmpipe: [H-017](HISTORICO.md#h-017); na RX 5700 a conformidade passou sem as
  camadas de validação, que ainda não rodaram lá: `RODA_VK_LAYER_ROOT` aponta as extraídas).
- **[agente]** GEMM perto do limite de 2^30 multiplicações no Vulkan e `reduce_sum` acima de 128 MiB de verdade: não testados
  (demoram no lavapipe); medir numa GPU antes de mexer em `kGemmMacsPerSubmit`.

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
3. **[dono]** `make vk-validate` no **desktop** (RADV): no notebook já passou (NVIDIA, Intel, llvmpipe; [H-017](HISTORICO.md#h-017)),
   com as camadas extraídas sem instalar (`apt download vulkan-validationlayers` e `dpkg -x` em `.tools/root`). Falta levar o
   mesmo ao desktop ao vivo.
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
6. **[dono]** Fase 4, passo 4 (falhas reais): `make link ARGS=droptest` conduz o teste ([H-013](HISTORICO.md#h-013)): você
   só puxa e recoloca o cabo quando ele mandar; ele mede os dois lados e confere a sessão nova.
7. **[dono]** Wi-Fi (passo 5), só depois do Ethernet caracterizado.
8. **[dono]** Dizer se `vulkaninfo`, `clinfo` e `vulkan-validationlayers` podem ser instalados
   (o inventário registra a falta deles; nada é instalado sozinho).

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
  - **[dono]** **Rodar nas placas:** `make test` (o `conformance_vulkan` exercita o `dense`, inclusive o NaN atravessando a
    ReLU, que depende do driver) e `make vk-validate`, na RTX 4050 e na RX 5700; e `make modes` (com `REMOTE=`), porque os
    números do `mlp_chain` em `FERRAMENTAS.md` são da versão antiga, sem viés nem ReLU. Que o `dense` é mais rápido que
    `gemm` + viés e ReLU no host é **hipótese** até essa medição.
  - **[dono]** **Medir o modelo residente nas placas** (pela rede, sobretudo): no container o ganho só apareceu em loopback
    (~29% a menos que camada por camada com pesos residentes, H-031); na RX 5700 pelo cabo é hipótese. Um alvo de medição
    no `make` (por exemplo, uma seção no `ml-demo`) ainda não existe: o script de H-031 ficou fora do repositório.
  - **[agente]** (c) Adaptadores sobre o modelo: no PyTorch, reconhecer um `nn.Sequential` de `Linear`/`ReLU` e trocá-lo por
    um `Model` (com a mesma regra de versão dos pesos de D-033); no Keras, o mesmo para `Dense`. Pesos do PyTorch são
    `(saídas × entradas)`: o adaptador transpõe.
  - **[agente]** Um modelo maior que a memória de **uma** placa: dividir por camadas entre dispositivos (a ativação atravessa a
    rede uma vez por fronteira). Hoje cada dispositivo precisa caber o modelo todo (D-035).
  - **[agente]** `dense` em meia precisão (fp16, bf16) e outras ativações (sigmoide, GELU; softmax não é por elemento).
- **[agente]** Modo 3: medir o llama.cpp com outros modelos e divisões (`-ts`), e a RX 5700 sozinha com descarga parcial
  no desktop (o modelo de 9 GB não cabe no disco em RAM da sessão ao vivo; precisa de outro meio).
- **Pesos residentes:** feitos ([D-033](DECISOES.md), [H-028](HISTORICO.md#h-028)): `roda::ResidentMatrix`, `roda_tensor_*`,
  `Context.tensor` e o padrão do `roda.torch.Linear`. Falta:
  - **[dono]** **Medir nas placas**: `make ml-demo REMOTE=<IP>:7700` (seções `[2]` e `[4]`). No container o ganho só aparece
    onde os pesos atravessam a rede (1,2× a 1,9× em loopback); na RX 5700 pelo cabo é hipótese.
  - **[agente]** Keras (`roda.tf.Dense`) sem pesos residentes: o `Variable` não tem contador de versão, então a troca de pesos
    passaria calada; precisa de um desenho (por exemplo, `refresh()` explícito e opt-in). O TensorFlow não está instalado aqui.
  - **[agente]** Despejo quando a memória do dispositivo enche (hoje: `out_of_memory` e o bloco vai a outro), `batch_matmul`
    com B residente, e a matriz **emprestar** os bytes do chamador em vez de copiar (modelos de vários GB).
- **Pela rede, dividir o modelo, não cada operação:** a divisão por **lotes** inteiros saiu com o modelo residente (D-035):
  cada bloco de linhas atravessa todas as camadas numa máquina só. Falta a divisão por **camadas** (item do modo 2 acima).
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
- **[agente]** Política de fila para a cauda nesta carga: o bloco do dispositivo lento (o remoto) fecha a chamada; testar
  `SchedPolicy::cost_aware` e blocos de tamanho proporcional à velocidade.
- **[agente]** Reconexão e modo de espera no **Wi-Fi** (pedido do dono, D-022): hoje `device_lost` é definitivo. Pede um
  estado "suspenso" no runtime, tentativa de reconexão com recuo e política por conexão (cabo: cortar; Wi-Fi: esperar).
- **[agente]** Treino: os adaptadores são só de inferência (sem gradiente). Um `torch.autograd.Function` com o gradiente
  da multiplicação (duas multiplicações a mais) permitiria treinar; medir antes se compensa.
- **[agente]** Linha de base: llama.cpp com Vulkan e RPC nas mesmas duas máquinas (D-013, D-014), para comparar.
- **[dono]** Confirmar o nome do pacote `roda-gpu` (D-025) antes de publicar no PyPI. Feito o resto do empacotamento:
  [H-016](HISTORICO.md#h-016).
- **[agente]** Wheels para outras distribuições (`manylinux`, com `cibuildwheel` no CI): o `.whl` de hoje pede a glibc e a
  libstdc++ desta máquina (2.38+ / GCC 13+). Publicar no PyPI só depois disso e do nome confirmado.
- **[agente]** `make debug` (ASan) não roda os testes Python (o interpretador não carrega a biblioteca instrumentada sem
  `LD_PRELOAD`); o caminho de C++ é coberto por `capi`. O CI não instala PyTorch/TensorFlow: lá esses casos saem pulados.

## Achados de 2026-11-13 ([H-030](HISTORICO.md#h-030))

- **[agente]** Os `.spv.inc` vêm de versões diferentes do glslang (`gemm_half` da 16.2.0; os outros quatro da 15.1.0), e o teste
  `vulkan_spirv_current_<shader>` **pula** quando a versão instalada é outra. Resultado: em nenhuma máquina os cinco são
  conferidos de uma vez (no container o `gemm_half` pula; com o glslang 16.2.0 pulam os outros quatro). Saída possível: fixar um
  glslang em `.tools/` (D-023) e regerar todos com ele, ou comparar o SPIR-V sem depender do gerador.
- **[agente]** `VulkanDevice::do_gemm_dtype` confere `no_gemm_half_` depois de a base já ter recusado pela capacidade
  (`has_gemm_f16`/`has_gemm_bf16` saem do mesmo `RODA_VULKAN_NO_GEMM_HALF`): o ramo não é alcançável. Tirar, ou dizer que é
  defesa em dobro. No `dense` a variável só é lida no probe.

- **[agente]** Mensagens de `Status` montadas a partir de outro erro (`Status(s.code(), ...)`) escapavam do guarda
  `status_english`; ele foi ampliado e achou duas em português, e uma terceira ao lado ("escrita em") só apareceu lendo o
  código (H-031). Isso mostra o limite: o guarda é por lista de palavras, e uma mensagem em português sem acento e sem nenhuma
  palavra da lista passa. Conferência mais forte possível: exigir que todo texto de
  `Status` case com uma lista de palavras em inglês, ou extrair os textos e passá-los por um verificador de idioma.

## Rótulos de hardware nos logs (pedido do dono, 2026-11-13)

Feito ([H-018](HISTORICO.md#h-018); `selftest`, `serve` e `split` em [H-020](HISTORICO.md#h-020); sensores por PCI em [H-022](HISTORICO.md#h-022)). Falta:

- **[agente]** `stability`: duas placas do mesmo modelo continuam ambíguas (o filtro é pelo ID PCI; falta o endereço PCI na
  `DeviceInfo`), e o casamento não foi visto numa GPU real: conferir no `stability` da RX 5700 e da RTX 4050 ([H-022](HISTORICO.md#h-022)).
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
  - **[dono]** **Revisar o inglês** (ninguém além do agente leu as traduções) e dizer se a lista de "principais" está certa.
  - **[agente]** Traduzir e pôr na lista (`DOCS` em `tools/docs.sh`) os que ficaram só em português e que um leitor de fora
    alcança pelo README: `pendrive.md`, `hardware-matrix.md`, `testing.md`, `architecture.md`, `recovery.md`, `VIABILIDADE.md`.
  - **[dono]** Decidir o idioma da **saída dos scripts** de `tools/` e do `make help` (hoje português; D-004 só manda inglês no
    `roda`). As traduções colam a saída como ela é e explicam `OK`/`FALTA`/`AVISO`; quem não lê português usa o `link.sh` com
    a documentação ao lado. Mesma decisão que a dos logs (Fase 2, abaixo). Custo de mudar: ~40 casos de `tests/tools_test.sh`
    comparam trechos em português.
  - **[agente]** O `stamp` não confere conteúdo (limite de D-030): uma conferência mais forte (por exemplo, os blocos de comando
    iguais nos dois idiomas) pegaria tradução carimbada sem atualizar. Feita à mão desta vez (H-026), não é teste.
- **[agente]** **Ficha técnica de cada avaliação de hardware:** o `make report` já gera um arquivo por máquina e o
  `make experiment` um resumo; conferir se juntos dão uma ficha completa e legível por quem não conhece o projeto
  (hardware, driver, versões, medições com variação, o que passou e o que não foi testado). Se não, um formato único.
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
- **[agente]** ROCm/HIP e OpenCL para a Navi 10: a pesquisa documental está em [D-014](DECISOES.md); falta
  conferir a página oficial de compatibilidade e o rusticl na Navi 10, antes de qualquer instalação.
- **[dono]** `make stability SECONDS_RUN=600` em cada GPU ([D-016](DECISOES.md)): o modo longo existe e foi verificado só na
  CPU e com uma árvore de sysfs falsa; falta ver os sensores reais (o `hwmon` da GPU, o clock do `amdgpu`).

## Fase 2 — Abstração de dispositivos

- **[agente]** Backends CUDA (driver API por `dlopen`, como D-003), HIP e OpenCL, com stub
  `not_built`. Só entram na matriz depois de testados no hardware.
- **[agente]** Backend Vulkan no Windows (`LoadLibrary("vulkan-1.dll")`) e no macOS (MoltenVK,
  `VK_KHR_portability_enumeration`). Hoje o arquivo dá `#error` fora do Linux.
- **[agente]** Logs (`log(...)` em `src` e `backends`) ainda em português; as mensagens de `Status` já saíram em inglês ([H-024](HISTORICO.md#h-024)). Decidir se o log também vai para o inglês antes de abrir o repositório (o guarda `tools_status_english` não olha log).
- **[agente]** Orçamento: o tamanho real dos buffers já conta ([D-031](DECISOES.md), [H-027](HISTORICO.md#h-027)). Ficaram fora os
  intermediários de cópia e os temporários do gemm do Vulkan (vivem só durante a operação) e o lado cliente do dispositivo remoto
  (desconta o pedido; o servidor desconta o real). **[dono]** ver quanto o RADV e a NVIDIA arredondam: `roda --log debug selftest`
  mostra `buffer de N bytes (M alocados)`; no lavapipe M = N.

## Fase 3 — Runtime local

O runtime com tarefas independentes existe → [H-002](HISTORICO.md#h-002). Falta:

- **[agente]** Filas assíncronas e sobreposição de cópia e computação (D-006); medir com o
  `bench` se o ganho existe antes de complicar a API. Plano de medição: [D-011](DECISOES.md). O teto
  de sobreposição já sai no `bench` ([H-006](HISTORICO.md#h-006)); **só implementar se passar de 10%**
  numa GPU real (na CPU o número não diz nada).
- **Atenuar a cauda** (o lento pega a última tarefa, D-008). A2 (`--policy cost`, D-014) e A3 (`--policy hedge`: duplicar a última
  tarefa; D-029, D-032, [H-025](HISTORICO.md#h-025), [H-027](HISTORICO.md#h-027)) estão no `spread`, conferidas só com dispositivos falsos. Falta:
  - **[dono]** **Medir A2 e A3 no hardware**: `make spread POLICY=cost` e `POLICY=hedge`, com `REMOTE=` e `ARGS=--gpu-only`, contra
    `POLICY=pull` (critério de 10% de D-011). A cauda **já foi observada** com remotos por loopback (conjunto 0,70× do melhor sozinho; D-008).
  - **[agente]** `tools/experiment.sh --policy hedge` (hoje só `pull` e `cost`) e a duplicação no `matmul`, depois da medida.
  - **[agente]** Teste que caia se o caso conjunto do `spread` deixar de usar `submit_hedged` (a mutação passa hoje: H-027).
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
- **[dono]** Decidir a política de `CHANGELOG.md` (quando criar, primeira versão).
