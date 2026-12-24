# Decisões

Cada decisão: número, data, quem decidiu, o que, por quê, e o que a faria mudar. Decisão nova entra
aqui **antes** de ir para o código. "Proposta" = tomada pelo agente implementador dentro da
liberdade que o plano dá (seção "Documento vivo"); vale até o dono confirmar ou trocar.

## D-001 — C++20 e CMake; Makefile só como atalho (2026-11-03, proposta)

- **O quê:** núcleo e backends em C++20; build pelo CMake (≥ 3.20); o `Makefile` só guarda os
  comandos do dia a dia, como no CharyRick.
- **Por quê:** o plano sugere C++20 pelo ecossistema de baixo nível (Vulkan, CUDA, HIP têm API C/C++).
  `std::format`, `std::span` e `<variant>` evitam dependências externas. CMake acha cabeçalhos e
  compiladores em cada sistema; o Makefile dá o `make help` padrão dos projetos do dono.
- **Mudaria se:** um backend exigir outra linguagem no núcleo (improvável; backends são isolados).

## D-002 — Vulkan é o primeiro backend de GPU (2026-11-03, proposta)

- **O quê:** a primeira API de GPU é o Vulkan compute; HIP, OpenCL e CUDA vêm depois.
- **Por quê:** (fato) o plano manda não forçar ROCm na RX 5700 como primeiro passo e cita o
  Vulkan como caminho portátil. (Fato) uma API só cobre as duas placas: Mesa/RADV na AMD e o driver
  proprietário na NVIDIA expõem Vulkan. (Fato) dá para testar sem GPU com o lavapipe, o que permitiu
  escrever e conferir o backend neste ambiente. (Hipótese, a verificar) a RX 5700 funciona com o
  RADV da distribuição sem instalar nada.
- **Mudaria se:** o selftest falhar na RX 5700 por limitação do RADV, ou a Fase 5 mostrar que a
  inferência em Vulkan é muito mais lenta que em CUDA/HIP para o mesmo modelo.

## D-003 — Loader do Vulkan carregado em tempo de execução (2026-11-03, proposta)

- **O quê:** `dlopen("libvulkan.so.1")` + `vkGetInstanceProcAddr`; a build só precisa dos
  cabeçalhos (`VK_NO_PROTOTYPES`).
- **Por quê:** o mesmo binário abre em máquina sem Vulkan e relata `unavailable` com o motivo
  (regra "não mascarar"), em vez de nem iniciar por falta de biblioteca. Permite testar o caminho de
  "loader ausente" (`RODA_VULKAN_LIBRARY`). Vale para os próximos backends (CUDA driver API, HIP).
- **Custo:** cada função usada precisa entrar na tabela X-macro do backend.

## D-004 — Idiomas (2026-11-03, proposta)

- **O quê:** documentos, comentários e commits em português; saída da CLI e `--help` em inglês;
  mensagens internas de `Status` em português por enquanto.
- **Por quê:** segue o padrão dos outros projetos do dono (texto do programa em inglês para o
  público, documentação em português). Mensagens de `Status` devem ir para o inglês antes de a API
  ser pública; está nas pendências.

## D-005 — Erros sem exceção; teste sem hardware = pulado (2026-11-03, proposta)

- **O quê:** a API pública devolve `Status`/`Result<T>` com `Errc` estável. Teste de dispositivo
  sem hardware sai com 77 (pulado no CTest).
- **Por quê:** falha de GPU é evento esperado e recuperável (seção 7 do plano), não exceção; o
  código estável permite ao scheduler decidir (ex.: `out_of_memory` → outro dispositivo). "Pulado"
  impede que a ausência de hardware vire "passou" na matriz.

## D-006 — Operações síncronas e um command buffer por operação (2026-11-03, proposta)

- **O quê:** `write`, `read` e `saxpy` voltam só depois de terminar (fence com prazo de 10 s).
- **Por quê:** correto e fácil de auditar para provar a Fase 1; a assincronia (filas, sobreposição
  de cópia e computação) só entra na Fase 3, com medição que mostre o ganho.
- **Mudaria se:** a medição da Fase 3 mostrar que a espera domina o tempo.

## D-007 — Ferramentas de análise (REA, Craft Anything) ainda não avaliadas (2026-11-03)

- **O quê:** nada do fluxo depende delas por enquanto.
- **Por quê:** o plano pede verificar estado, licença e modo de execução antes de integrar; isso
  não foi feito nesta etapa (está nas pendências).
- **Atualização (2026-11-04):** avaliadas e integradas como **opcionais** em [D-012](#d-012--rea-e-craft-anything-opcionais-avaliação-e-integração-2026-11-04-proposta).

## D-008 — Runtime local: fila por dispositivo + fila compartilhada (2026-11-03, proposta)

- **O quê:** `roda::Runtime` tem uma thread por dispositivo. Tarefa com dispositivo explícito vai
  para a fila dele; tarefa "qualquer um" vai para uma fila compartilhada, de onde cada dispositivo
  puxa a próxima que cabe nele quando fica livre.
- **Por quê:** (fato) o plano manda começar por tarefas independentes e atribuição explícita.
  (Inferência) puxar da fila compartilhada equilibra dispositivos de velocidade diferente sem
  modelo de custo: o mais rápido volta antes e pega mais tarefas. Um escalonador com modelo de
  custo (estimar tempo por dispositivo) precisa de medições que ainda não existem.
- **Comportamento definido para falhas (exigência da Fase 3):**
  - `device_lost`/`timeout`: o dispositivo sai do runtime (não pega mais nada); tarefas na fila
    dele falham com `device_lost`; a tarefa que falhou volta para a fila compartilhada se era
    "qualquer um" e ainda tem tentativas (`max_attempts`), excluindo esse dispositivo.
  - `out_of_memory`: mesma regra de nova tentativa, sem tirar o dispositivo do runtime.
  - Tarefa que nenhum dispositivo saudável pode rodar (memória acima de todo orçamento, todos
    excluídos) falha na hora com `not_supported`/`unavailable`, em vez de esperar para sempre.
  - Exceção lançada pela tarefa vira `internal`; a thread continua.
- **Limite conhecido:** o dispositivo lento pode pegar a última tarefa e atrasar o fim (cauda).
  Medir com `roda spread` antes de inventar remédio. **Observado em 2026-11-03:** com dois
  dispositivos remotos por loopback, cada um pegou uma tarefa de ~240 ms enquanto os locais
  faziam as deles em ~125 ms; o conjunto saiu 0,70× do melhor sozinho.
- **Mudaria se:** as medições da Fase 3/5 mostrarem que a cauda domina; aí entra estimativa de
  custo ou duplicação da última tarefa.

## D-009 — Protocolo de rede: TCP, chave compartilhada, HMAC em toda mensagem (2026-11-03, proposta)

- **O quê:** `roda serve` expõe os dispositivos de uma máquina por TCP; do outro lado, o backend
  `remote` mostra cada um como `remote:N`, e o resto do RODA (selftest, bench, runtime) os usa
  como qualquer dispositivo.
- **Segurança (seção 4 do plano):**
  - **Autenticação mútua** por chave compartilhada de 256 bits (`roda keygen`, arquivo com
    permissão 0600): desafio e resposta com HMAC-SHA256 e nonces de 32 bytes dos dois lados. Quem
    não tem a chave não passa do primeiro quadro.
  - **Integridade:** depois do aperto de mão, todo quadro leva HMAC-SHA256 com uma chave de sessão
    (derivada da chave e dos dois nonces) e um número de sequência: quadro alterado, repetido ou
    fora de ordem fecha a conexão.
  - **Sem sigilo:** os dados não são cifrados. Use em rede confiável (cabo direto, LAN de casa) ou
    dentro de um túnel (SSH, WireGuard). Cifrar exigiria uma biblioteca de criptografia como
    dependência; fica para quando houver necessidade.
  - **Operações fechadas:** listar dispositivos, criar/liberar buffer, escrever, ler, copiar,
    preencher, saxpy, ping. Não existe operação que execute código enviado.
  - **Limites:** tamanho máximo de quadro (padrão 64 MiB), de buffers e de bytes por conexão,
    de conexões simultâneas; prazo em toda espera de rede. Mensagem malformada fecha a conexão.
  - **Escuta:** padrão `127.0.0.1`; escutar na rede exige dar o endereço explicitamente.
- **Criptografia própria (SHA-256 e HMAC):** implementadas em ~150 linhas segundo FIPS 180-4 e
  RFC 2104, conferidas com os vetores de teste do NIST e da RFC 4231. É código pequeno e
  verificável; mesmo assim é o tipo de coisa que se troca por uma biblioteca auditada
  (libsodium, OpenSSL) se o projeto for usado fora de casa.
- **Falhas:** prazo estourado ou conexão caída deixam o dispositivo remoto quebrado
  (`device_lost`), e o runtime o tira de circulação como faz com uma GPU local (D-008).
- **Custo medido (2026-11-03, container sem SHA-NI):** HMAC-SHA256 a ~231 MB/s por núcleo. O
  HMAC é calculado em pedaços de 1 MiB intercalados com o envio e a recepção, o que dobrou o upload
  em loopback (0,09 → 0,18 GB/s). Em 1 Gb/s (~117 MB/s) o custo deve ficar escondido atrás da
  transmissão (inferência, a medir no PC). CPUs com SHA-NI (Zen, Intel recentes) fariam vários
  GB/s, mas esse caminho não existe no código porque não daria para testá-lo aqui.
- **Mudaria se:** for preciso atravessar rede não confiável (aí entra TLS ou Noise com biblioteca),
  ou o custo do HMAC aparecer no `bench` por rede (aí se mede antes de mudar).

## D-010 — Desktop com Windows: Ubuntu ao vivo por pendrive; port para Windows adiado (2026-11-03, decidido com o dono)

- **O quê:** o desktop (RX 5700) só tem Windows. Para provar a placa e testar a rede, ele dá boot
  por um pendrive com Ubuntu 24.04 ao vivo (sessão descartável; o disco do Windows não é tocado).
  O port nativo do RODA para Windows e o uso por WSL2 ficam **adiados**, não descartados.
- **Por quê:** (fato) o código de rede e o backend Vulkan são POSIX (`poll`, `accept4`, `pipe2`,
  `dlopen`...); ~67 linhas em 8 arquivos. (Fato) o ambiente de desenvolvimento não tem Windows nem
  essa GPU: um port só poderia ser compilado e testado sem GPU aqui, e a primeira execução real
  seria do dono. (Fato) o plano previa o RADV (Mesa) para a RX 5700; o Ubuntu ao vivo usa
  exatamente ele. (Hipótese, não verificada) WSL2 expõe Vulkan por tradução para Direct3D 12
  (Dozen), o que testaria outra pilha e complicaria a rede (NAT).
- **Custos aceitos:** cada sessão ao vivo começa do zero (instalar pacotes, compilar); resultados
  só sobrevivem se copiados para fora; o desktop precisa reiniciar. Mitigação: `make bundle`
  (código num pendrive), `make preflight` (o que falta), `make report` (um arquivo com tudo).
- **Mudaria se:** a sessão ao vivo se mostrar impraticável (placa-mãe sem boot por USB, driver
  `amdgpu` que não carrega, necessidade de medir repetidamente), ou o objetivo passar a incluir
  usuários de Windows (critério 8 do plano). Aí o port entra, com Winsock, `LoadLibrary`,
  `BCryptGenRandom`, `SetConsoleCtrlHandler` e ACL no lugar do `chmod 600`.

## D-011 — Plano de experimento: síncrono × assíncrono e estratégias de escalonamento (2026-11-04, proposta)

Esta decisão fixa **como se mede** antes de qualquer código novo. Não escolhe vencedor: o vencedor
sai das medições. Resolve a condição "medir com o `bench` se o ganho existe antes de complicar a
API" de D-006 e a de "confirmar no PC antes de escolher" de D-008.

### Dois eixos, medidos separadamente

"Síncrono × assíncrono" e "como repartir o trabalho" são perguntas diferentes. Misturá-las numa
medição só impede saber qual mudança causou o ganho.

- **Eixo B, execução (por dispositivo):** a operação bloqueia (hoje, D-006) ou não.
- **Eixo A, escalonamento (entre dispositivos):** quem recebe qual tarefa e quando (hoje: puxar da
  fila compartilhada, D-008).
- **Regra:** em cada experimento muda **uma** variável de **um** eixo; o resto fica no estado atual.

### Estratégias candidatas

| Id | Eixo | Estratégia | Estado |
|---|---|---|---|
| B0 | B | Baseline: um command buffer e uma fence por operação | existe |
| B1 | B | Operação assíncrona (evento/`future` por operação), cópia da tarefa N+1 sobrepõe a computação da N | a fazer |
| B2 | B | Dois buffers por dispositivo, alternando cópia e computação | a fazer |
| B3 | B | Fila de transferência dedicada (`VK_QUEUE_TRANSFER`), se o driver expuser uma família própria | depende do driver |
| B4 | B | Vários pedidos em voo na `Session` remota (hoje: um por vez) | a fazer |
| A0 | A | Baseline: puxar da fila compartilhada | existe |
| A1 | A | Atribuição estática proporcional à vazão medida no `bench` | a fazer |
| A2 | A | Puxar com estimativa de custo (média das tarefas que o dispositivo já fez); não dar a última tarefa a quem terminaria depois dos outros | a fazer |
| A3 | A | Duplicar a última tarefa (hedging): vale o primeiro resultado | **no runtime** (D-029, só com dispositivos falsos); falta o `spread` e medir em GPU real |
| A4 | A | Dividir **uma** tarefa entre dispositivos (ex.: saxpy pela metade) | a fazer |

### Etapa 0, pré-requisitos (sem ela nenhum resultado vale)

1. **Tirar o trabalho de host da tarefa do `spread`** (pendência da Fase 3). Hoje a conferência
   roda dentro da tarefa; isso soma ganho de paralelismo de host ao ganho de GPU e contaminaria B e A.
2. **Ruído:** rodar B0/A0 com `--repeat 10` e registrar mediana e dispersão (min–máx). Esse valor é
   o piso: nenhuma diferença menor que ele conta como ganho.
3. **Teto teórico do eixo B, sem escrever código de assincronia.** Com o `bench`, medir por
   dispositivo o tempo de cópia (`write` + `read`) e de computação (`saxpy`, no relógio do
   dispositivo). Sobrepor perfeitamente economiza no máximo `min(cópia, computação)` do total
   `cópia + computação`. **Se o teto for < 10 %, B1–B3 não entram** (D-006 continua valendo).
   Hipótese (não medida): entre AMD e NVIDIA a cópia passa pelo host e domina o saxpy, o que faria o
   teto de B ser pequeno para saxpy puro.
4. **Cargas com razão cálculo/dado variável.** O saxpy faz uma passada por dado, então é sempre
   limitado por cópia. Para cobrir o caso limitado por cálculo é preciso um parâmetro novo
   (repetições do kernel por tarefa, ex.: `--iters`). Isso é opção nova do `roda`: segue as regras
   do `CLAUDE.md` (`main.cpp` com faixa, `kUsage`, caso em `tests/cli.cmake`, variável no Makefile,
   `docs/FERRAMENTAS.md`). Sem isso, a conclusão vale só para carga limitada por cópia.

### Matriz de cargas (as mesmas para todo experimento)

| Carga | `TASKS` | `ELEMENTS` | Razão cálculo/dado | Pergunta que responde |
|---|---|---|---|---|
| L1 muitas pequenas | 256 | 262144 | baixa | custo fixo por operação domina? |
| L2 média (padrão do `spread`) | 32 | 1048576 | baixa | caso de referência (já medido) |
| L3 poucas grandes | 4 | 16777216 | baixa | cauda e divisão de tarefa |
| L4 limitada por cálculo | 32 | 1048576 | alta (`--iters`, etapa 0.4) | assincronia ajuda quando a cópia não domina? |

Cada carga é rodada em: (i) cada GPU sozinha, (ii) as duas GPUs locais juntas (`--gpu-only`),
(iii) GPU local + remota por Ethernet (`REMOTE=`), depois Wi-Fi só se o Ethernet já estiver caracterizado.

### Ordem e protocolo

1. **Etapa 0** (acima).
2. **Eixo B isolado** (A0 fixo): B1, depois B2, depois B3 onde existir; num dispositivo só.
3. **Eixo A isolado** (B0 fixo): A1, A2, A3 nas cargas L1–L3, com ao menos dois dispositivos de
   velocidades diferentes. A4 só em L3.
4. **B4** (pipelining remoto) separado, porque o gargalo dele é a rede, não a GPU.
5. **Combinação** só de estratégias que ganharam sozinhas, e comparada com cada uma delas, não só
   com o baseline (pode haver interação que anule o ganho).

Para cada medição: comando exato, `--repeat >= 5` (10 na etapa 0), mediana e min–máx, ambiente
(driver e versão, kernel, CPU, estado do desktop), saída em `--json` guardada em `docs/inventory/`.
Um benchmark só não prova desempenho geral (regra do `CLAUDE.md`).

### Critérios de decisão (escolhidos antes de medir, para não ajustar o critério ao resultado)

- **Ganho aceito** se a mediana melhora **>= 10 %** sobre o baseline **e** o intervalo min–máx não
  se sobrepõe ao do baseline, em **pelo menos duas** cargas, sem piorar nenhuma outra em mais que o ruído da etapa 0.
- **Complexidade:** estratégia que muda a API pública (B1, B2, A4) precisa de ganho **>= 20 %** em
  alguma carga, porque o custo de contrato é maior. Os 10 % e 20 % são **proposta**, sem base
  empírica: o dono pode trocá-los antes da primeira medição, não depois.
- **Correção antes de velocidade:** toda estratégia nova passa em `make check`, `make debug` (ASan/UBSan) e,
  se mexer em thread, `make tsan`; mexeu no Vulkan, `make vk-validate` (com e sem staging), dizendo o driver. Cada
  mecânica ganha um teste que **falha sem ela**.
- **Falhas:** `device_lost`, `timeout` e `out_of_memory` mantêm o comportamento de D-008 com a
  estratégia nova (teste com `FaultDevice`, sem `sleep` para ordenar eventos).

### Limites do que esse plano pode concluir

- (Fato) O ambiente de desenvolvimento só tem lavapipe e CPU. Qualquer número daqui descreve o
  **lavapipe**, não a RX 5700 nem a RTX 4050. A decisão final depende das medições do dono (itens
  de `PENDENCIAS.md`, "No PC do dono").
- (Fato) O lavapipe roda na CPU, então "sobrepor cópia e computação" ali compete pelos mesmos
  núcleos. Ele serve para provar **correção** e a mecânica, não ganho de GPU.
- (Inferência) As cargas L1–L4 cobrem a forma do trabalho, não a carga real de uso: **a carga-alvo
  ainda não foi definida** (pergunta aberta ao dono). A recomendação final só vale para ela.
- Os limiares de 10 % e 20 % e os tamanhos das cargas são ponto de partida, não resultado.

### Efeito nos documentos

- `PENDENCIAS.md`: os itens "Filas assíncronas...", "Atenuar a cauda", "`spread` com trabalho de host"
  e "Dividir uma tarefa" passam a apontar para esta decisão.
- D-006 e D-008 **não mudam** até haver medição: continuam valendo.

- **Mudaria se:** o teto da etapa 0.3 for < 10 % (B sai do plano), a carga-alvo do dono for
  definida (as cargas se ajustam a ela), ou as medições no hardware real contradisserem as do lavapipe (vale o hardware real).

- **Estado da etapa 0 (2026-11-04):** 0.1 (conferência fora da janela), 0.2 e 0.3 (ruído e teto) têm
  ferramenta pronta e testada sem hardware (`make experiment`, H-006); 0.4 existe só como `--iters`
  (repetir o saxpy), sem GEMM/redução. Nenhuma medição foi feita em GPU: os critérios de decisão acima
  continuam sem dado.
- **Revisão (2026-11-04):** a ordem dos experimentos foi ajustada por [D-013](#d-013--objetivo-escopo-e-prioridade-recomendada-2026-11-04-proposta) (rede primeiro).

## D-012 — REA e Craft Anything: opcionais, avaliação e integração (2026-11-04, proposta)

Fecha a avaliação que D-007 e o plano (seção das ferramentas de análise) exigiam antes de integrar.
A estrutura de instalação e configuração vem do `reverse/` do repositório TurboTraffic-IV do dono
(versões fixadas num arquivo de configuração, `-Check` só leitura, instalação com plano e
confirmação, resultados fora do git), **adaptada às regras deste projeto** (abaixo).

### Avaliação (fatos lidos nos repositórios em 2026-11-04; nada foi executado)

| | REA (`morluto/rea`) | Craft Anything (`storytold/craft-anything`) |
|---|---|---|
| O que é | CLI e servidor MCP de engenharia reversa: binários nativos (com Hopper, Ghidra, IDA ou Kuna), .NET, JavaScript/Electron, sites | Motor em Rust que estuda um site/app/jogo, faz um agente de código construir uma versão nova e compara com o original |
| Licença | MIT | MIT OU Apache-2.0 |
| Versão | `rea-agents` 6.8.0 no npm (o mod do dono fixa 6.7.0) | 0.4.0, **alfa** (o próprio README diz) |
| Execução | Node.js `^22.23.4 \|\| ^24.22.1 \|\| >=26.12.1`; `npx`/`npm`; no Linux pede `ps` do procps | Rust >= 1.97 para compilar, ou instalador/AppImage/tarball das Releases; app gráfico, CLI e servidor MCP |
| Efeitos colaterais | `rea setup` escreve na configuração do agente (Claude Code etc.); mostra o plano e pede aprovação | Compilar/instalar dependências de um projeto roda código de terceiros; pede aprovação por tipo de comando |
| Limites declarados | análise local; `DISCLAIMER.md` não apoia burlar DRM/anti-cheat nem copiar código protegido | modo *Clean room* (não lê código do original) ou *Deep* (lê); exige agente de código logado para construir |

### O que isso significa para o RODA (inferência, não fato)

- **Nenhuma das duas é depurador de driver.** O REA lê binários estaticamente (e o README cita
  comportamento em tempo de execução, não verificado aqui); o Craft Anything recria software. Para
  o que o projeto quer provar, o instrumento principal continua sendo `make vk-validate`, o
  `selftest`/`bench` e as mensagens do driver.
- **RX 5700 (RDNA 1):** o RADV é código aberto (Mesa), então não há o que "reverter" nele; a falta
  de suporte oficial do ROCm à Navi 10 não se resolve lendo binário, e o caminho do projeto
  (Vulkan/RADV) não depende do ROCm. O ponto a verificar continua sendo a pendência "OpenCL/ROCm para
  a Navi 10": conferir na documentação da versão atual do ROCm, não aqui.
- **NVIDIA:** o driver é proprietário e a licença dele pode restringir engenharia reversa. Isso é
  decisão do dono, com a licença na mão; esta decisão **não** autoriza reverter o driver da NVIDIA.
  Para depurar a RTX 4050 use o que a NVIDIA oferece (mensagens do driver, validation layers).
- **Onde o REA pode ajudar de verdade:** entender o comportamento de uma aplicação-alvo da Fase 5
  (ex.: ler o que um programa pede ao Vulkan) e analisar os **próprios** binários do projeto.

### Decisão

- **O quê:** `tools/reverse.sh` (alvo `make reverse`) e `tools/reverse/reverse.conf`. Subcomandos:
  - `check` (padrão): só leitura. Diz se Node (faixas acima), REA, JDK >= 21 e Ghidra estão
    presentes e se o `craft-anything-cli` está no `PATH`; imprime o que instalar.
  - `install`: instala **só o REA**, numa pasta do projeto (`tools/reverse/.local/`, fora do git),
    na versão fixada em `reverse.conf`, com plano e confirmação (`--yes` para pular). Sem `sudo`,
    sem `npm --global`.
  - **Nunca** roda `rea setup` (ele edita a configuração do agente do dono): **imprime** o comando
    com `--dry-run` para o dono rodar e decidir.
  - **Nunca** instala Ghidra, JDK nem Craft Anything: imprime os comandos (e, para o Ghidra, o
    URL e o SHA-256 que o mod do dono já usa, **não conferidos aqui**). Craft Anything fica sem
    versão fixada até alguém testá-lo; é alfa.
- **Por quê:** o `CLAUDE.md` manda scripts que o dono roda sozinho serem sem `sudo` e imprimirem o
  comando de instalação. A estrutura do mod do dono instala Ghidra e JDK por `winget`/download; isso
  é aceitável lá (Windows do dono, uma máquina) e fora da regra aqui (Linux, sessão ao vivo,
  pendrive). O REA local por `--prefix` é a única instalação que não toca o sistema.
- **Opcional de verdade:** o build, o `make check` e a CLI `roda` não dependem de nada disso (D-003).
- **Não conferido:** a instalação real do REA, o `rea setup` e o Craft Anything **não foram
  executados**; os testes usam um `npm` falso. O que o REA faria com os binários do projeto está
  por testar.
- **Mudaria se:** o REA se mostrar útil no `roda` (aí ganha caso em `report`), o dono decidir sobre
  a licença da NVIDIA, ou o Craft Anything sair do alfa e for testado (aí ganha versão fixada).

## D-013 — Objetivo, escopo e prioridade recomendada (2026-11-04, proposta)

O dono pediu que o plano seguisse "o que o agente considera recomendável", depois de corrigir
premissas da conversa. Tudo abaixo é **proposta**: vale até o dono confirmar ou trocar. As escolhas
que dependem de uma resposta que o dono ainda não deu estão marcadas como provisórias.

### Premissas corrigidas (e o que as corrigiu)

| Premissa | Estado | Base |
|---|---|---|
| "Falta suporte oficial de driver para compartilhar dados entre NVIDIA e AMD, e engenharia reversa corrigiria" | **Não se sustenta como motivo central** | (fato) as GPUs ficam em máquinas diferentes (D-010), então o caminho é a rede, não o PCIe; (fato) não há P2P entre fabricantes; (inferência) reverter driver não cria capacidade que o hardware ou a política do driver não dão; o código do AMD (amdgpu, Mesa/RADV) é aberto |
| "A falta de ROCm na Navi 10 faz diferença" | **Só importa para um backend HIP** | (fato) o caminho do projeto é Vulkan; (hipótese, a provar na Fase 1) o RADV roda a RX 5700 |
| "Não existe solução para quem tem placas de fabricantes diferentes" | **Parcialmente falsa** | ver "Prior art" |
| "Quase suporte oficial" | **Meta reescrita** | suporte oficial é compromisso do fabricante; o que se entrega é uma matriz pública de testes (regra 7 do plano) |

### Prior art (lido em 2026-11-04; certeza **baixa a média**, fontes em boa parte de terceiros)

- **llama.cpp, backend Vulkan:** divide um modelo entre GPUs de fabricantes diferentes no mesmo
  processo (PR #5321, testado com NVIDIA e AMD); há relatos de desempenho pior que com uma GPU só e de
  bugs em versões recentes (issue #16767; outras citadas, não abertas).
- **llama.cpp RPC:** liga máquinas pela rede; o ganho descrito é juntar memória, não velocidade.
- **VKML** (pesquisa): divide um grafo entre fabricantes; AMD não confirmada. **Purdue:** ganho
  modesto (até 4% num caso) com GPU integrada mais dedicada.
- **Consequência:** nenhum documento do projeto pode afirmar "primeiro" ou "único". Verificar as
  fontes primárias antes de qualquer afirmação pública.

### Decisão (proposta)

1. **Objetivo principal: aprender com rigor** (dito pelo dono). O produto público é **bônus**, e não o
   critério de aceite do dia a dia. Se os dois divergirem, vale o aprendizado.
2. **Escopo:** orquestrar por **APIs públicas** (Vulkan primeiro), sem modificar driver, kernel ou
   firmware e sem privilégios. **Corrigir driver deixa de ser objetivo.** REA e Craft Anything seguem
   como auxiliares opcionais (D-012); o driver proprietário da NVIDIA não é alvo.
3. **Carga-alvo provisória: tarefas independentes e genéricas** (as cargas L1 a L3 de D-011).
   Provisória porque o dono ainda não respondeu qual é a carga real. Inferência de LLM e divisão de um
   modelo ficam **fora do caminho crítico**; se virarem a carga, a primeira comparação é com o
   llama.cpp (Vulkan e RPC) **no mesmo par de máquinas**, antes de mais código.
4. **O que o projeto tenta demonstrar:** (a) vazão em tarefas independentes entre fabricantes
   diferentes, sem tráfego entre as GPUs; (b) uma **matriz de compatibilidade honesta**, com "não
   suportado e o motivo" quando for o caso; (c) um caminho de contribuição: quem tem outras placas roda
   `make report` (já higienizado) e a linha da matriz cresce com dado real. Cada item é hipótese até
   haver medição.
5. **"Suportado" = linha na matriz com teste rodado naquele hardware.** Nada além disso é chamado de suporte.
6. **Ordem dos experimentos de D-011, revisada:** (fato) a topologia real é rede; (inferência, a
   medir) o custo do host e da rede domina. Depois da etapa 0, vêm **escalonamento (A1 a A3) e pipelining remoto
   (B4)** nas cargas remotas; **B1 a B3 só entram se o teto da etapa 0.3 passar de 10%**.
7. **Critério de sucesso do aprendizado:** cada decisão tem medição ou teste que falha sem ela, e
   cada afirmação sobre hardware aponta a linha da matriz. **Critério de sucesso para outras pessoas
   (hipótese a testar, o prazo é palpite):** alguém com outra combinação de placas, em até 15 minutos
   a partir de uma máquina limpa, obtém um resultado do `selftest`/`spread` **ou** um "não suportado"
   com o motivo. Hoje isso não foi testado por ninguém além do dono.

### O que continua em aberto (e o que fazer)

- **Demanda externa:** não há evidência de que outras pessoas queiram isto. Registrar como hipótese;
  não é pré-requisito do aprendizado, é pré-requisito de qualquer promessa pública.
- **Carga-alvo real e a pergunta "valeria se ninguém mais usasse?":** respostas do dono mudam os itens
  1 e 3.
- **Primeiro passo de código:** etapa 0.1 de D-011 (tirar o trabalho de host da tarefa do `spread`).

### Efeito nos documentos

- `plan.md` 1.6: seção 1 ganha "Escopo e público" e a seção 8 ganha o critério 9.
- `PENDENCIAS.md`: novo bloco "Prioridade recomendada" no topo; nenhum item foi apagado.

- **Mudaria se:** o dono definir outra carga-alvo (ex.: inferência), a Fase 1 mostrar que o RADV não roda
  a RX 5700 (aí o ROCm ou outro caminho volta à mesa), o teto da etapa 0.3 for baixo, ou aparecer
  evidência de demanda ou de solução já existente para tarefas independentes entre fabricantes.

## D-014 — Política `cost` da fila compartilhada e o que a pesquisa documental achou (2026-11-04, proposta)

### A política (código em `src/scheduler/policy.*` e `Runtime`)

- **O quê:** `RuntimeOptions::policy` com `pull` (padrão, D-008, nada muda) e `cost_aware` (`roda spread --policy cost`).
  Na cauda (no máximo 64 tarefas na fila), um dispositivo **deixa a tarefa** para outro quando o fim estimado do
  conjunto **com** ele é maior que **sem** ele. A estimativa usa a média das tarefas que cada dispositivo já
  terminou, o que ele ainda tem em curso e a fila própria; as tarefas são distribuídas a quem termina antes.
- **Por quê:** a cauda de D-008 (o lento pega a última tarefa e atrasa o fim) foi observada em loopback (0,70x). A
  política existe para ser **comparada** no hardware real (D-011, A2), não porque se saiba que ajuda.
- **Garantias de segurança da própria política:** sem média de algum dos envolvidos, puxa como sempre; só adia para
  quem consegue começar (cabe agora ou está ocupado), senão esperaria para sempre; uma tarefa que roda há mais de
  3x a média do dono não é contada como "termina logo".
- **Limites (fatos do teste):** a média assume tarefas de tamanho parecido: uma tarefa longa entre curtas
  contamina a média (o teste só passou depois de a tarefa de segurar passar a **falhar**, porque falha não entra na
  média). É uma heurística; sem relógio injetável, o teste de integração usa um portão e não `sleep` para
  ordenar eventos.
- **Verificado só com dispositivos falsos e a função pura** (`tests/test_policy.cpp`, `tests/test_runtime.cpp`):
  se ajuda numa GPU ou na rede **não foi medido**. A política só é adotada se `make experiment --policy cost`
  passar nos critérios de D-011 (10%) numa GPU real.

### Pesquisa documental (2026-11-04)

**ROCm e a RX 5700 (Navi 10, gfx1010), certeza média:** os resultados de busca indicam que o gfx1010 **nunca foi
oficialmente suportado** pelo ROCm (lista do Debian de 2021: rocBLAS e rocSOLVER passaram nos testes de unidade na
RX 5700 XT compilados para gfx1010 com o ROCm 4.2.0); um comentário numa issue do GitHub diz que o gfx1010 não serve
com ROCm >= 5.3, e que um patch do Tensile o faz compilar de novo (**caminho da comunidade, não oficial**). A
documentação oficial atual lista gfx1030 (RDNA2) e RDNA3 como suportados no Linux. **Não conferido:** a página
oficial de compatibilidade, as notas da versão mais recente do ROCm, e o estado do rusticl (OpenCL do Mesa) na Navi 10
(as buscas não o confirmaram). **Consequência:** a premissa "o ROCm não suporta a RX" é correta, mas o caminho do
projeto (Vulkan, RADV desde o Mesa 19.2) não depende dela; um backend HIP na RX 5700 seria trabalho de comunidade.
**Nota de 2026-11-20:** a página oficial e a lista do TheRock foram lidas: ver **D-065** (a versão oficial atual não lista a RDNA1; a branch de desenvolvimento marca a `gfx1010` como pronta nos builds noturnos; o rusticl segue sem conferência).

**llama.cpp, lido nas páginas (certeza alta para o que está entre aspas, média para o resumo):**
- PR #5321 ("Basic Vulkan Multi-GPU implementation", mesclado em 2024-02-07): testado com RTX 3090, Radeon Pro VII
  (RADV) e Arc A770, inclusive um modelo de 70B nas três; limitação dita no PR: "Right now it copies all data between them
  across RAM, which is not particularly fast". (Isso é o que o `transfer` do RODA também faz.)
- Issue #16767 ("Slowdown when using Vulkan Multi-GPU"): com 2 Radeon PRO W7900, "performance is significantly worse
  than split mode None (single GPU)"; mantenedor: "Split row isn't supported yet for vulkan. Split layer should work, but
  won't be faster unless the model doesn't fit in one GPU." Fechada por inatividade, sem correção registrada.
- RPC (README): "proof-of-concept development stage. As such, the functionality is fragile and insecure. Never run the
  RPC server on an open network or in a sensitive environment!"; o README **não diz** se misturar fabricantes é
  suportado. Dividem pesos e cache por memória disponível.
- **Inferências (não fatos):** (a) misturar fabricantes num processo existe e funciona por cópias via RAM; (b) dividir um
  modelo entre GPUs não acelera a menos que ele não caiba numa só; (c) o RODA se diferenciaria, se for o caso, em
  tarefas independentes, em protocolo autenticado (o RPC se declara inseguro; isso **não** audita a criptografia
  própria do RODA, que D-009 já marca como sem auditoria) e na matriz de testes. Nenhuma das três foi medida.
- **Ajuste a D-013:** o prior art deixa de ser só "certeza baixa a média"; estes três pontos foram lidos na fonte.

### Efeito nos documentos

`PENDENCIAS.md`: saem "Avaliar fontes primárias do prior art" e a pesquisa de ROCm/Navi 10; "Atenuar a cauda" fica só
com a duplicação da última tarefa (A3) e a medição real.

- **Mudaria se:** `make experiment --policy cost` não ganhar dos 10% de D-011 numa GPU real (a política sai ou fica só
  como opção), ou a página oficial do ROCm contradisser a pesquisa (o texto de ROCm acima é corrigido).

## D-015 — Operações `reduce_sum` e `gemm`; protocolo na versão 2; Vulkan fica `not_supported` (2026-11-04, proposta)

- **O quê:** `Device::reduce_sum(x, n, out)` (soma de n floats em `out[0]`) e `Device::gemm(m, n, k, a, b, c)`
  (`C = A*B`, float, linhas, `C` sobrescrito). Validação na classe base (todo backend erra igual): buffer pequeno
  ou de outro dispositivo, `c` igual a `a`/`b`, produto de dimensões que estoura (`invalid_argument`); `m*n*k`
  acima de `kMaxGemmMacs` (2^30) é `not_supported` com o motivo; `n = 0` grava 0, `k = 0` zera C, `m` ou `n` zero
  não faz nada. Implementadas no backend **CPU** (acumula em double) e no **protocolo**.
- **Por quê:** a carga L4 de D-011 ("limitada por cálculo") só é de verdade com cálculo por byte movido; repetir
  o saxpy (`--iters`) é um substituto fraco. O limite de multiplicações protege o servidor remoto: ele executa a conta
  de um par autenticado, e sem limite um pedido de 1100^3 MACs deixaria a conexão presa por segundos.
- **Vulkan: não implementado, de propósito.** O backend herda o padrão da classe base (`not_supported`, "não
  implementado neste backend"); a conformidade registra isso **em voz alta** e não o trata como sucesso. Motivo
  (fato): este ambiente não tem `vulkan/vulkan.h` nem `glslangValidator`, então não há como compilar nem testar
  um shader aqui, e escrevê-lo às cegas violaria a regra 7. Quem tem uma GPU e o glslang pode implementá-lo e então
  testá-lo (`conformance_vulkan`).
- **Protocolo:** tipos novos `reduce_sum = 28` e `gemm = 30` em `MsgType`; **`kProtocolVersion` sobe de 1 para 2**.
  O formato dos quadros não mudou, mas um servidor v1 fecharia a sessão ao receber um tipo desconhecido; com a
  versão nova o aperto de mão falha de cara e com mensagem clara. **Cliente e servidor precisam ser da mesma
  versão do RODA** (relevante para o desktop e o notebook).
- **Segurança (D-009):** pedido lido com `ByteReader` exigindo `done()`; handles conferidos; dimensões e limite
  conferidos **antes** de qualquer alocação ou conta (`Device::gemm`). Casos hostis em `tests/test_transport.cpp`
  (`test_hostile_new_ops`): handles inexistentes, bytes a mais, pedido truncado, dimensões que estouram, `n` que
  estoura e o limite; **mutações conferidas**: tirar o limite, tirar o `done()` (gemm e reduce_sum), tirar o teste
  de `c == a`, tirar a soma vazia, tirar a checagem de overflow, trocar índices na CPU e trocar n/k no cliente.
- **Limites:** `gemm` na CPU é uma conta ingênua de uma thread (serve de referência, não de benchmark); a conformidade
  usa dimensões até 100x100x100 e o caso do limite (1100^3), nada grande; o resultado difere da referência por
  arredondamento (tolerância relativa a `sum|a*b|`). Nada disto rodou numa GPU.
- **No `spread`:** `--kernel gemm --dim D` (D de 1 a 1024) usa a operação nova como carga limitada por cálculo (L5 de `make experiment`); a conferência é completa, contra uma referência em double calculada uma vez. Um dispositivo sem gemm é sondado antes, aparece como pulado (com o motivo) e fica fora do caso conjunto (correção de 2026-11-09, D-017).
- **Mudaria se:** alguém implementar e testar o Vulkan (a linha da matriz muda), ou o limite de 2^30 se mostrar
  curto/longo demais nas medições.

## D-016 — `roda stability` e `roda split` (2026-11-04, proposta)

- **`roda stability [--device ID] [--elements N] [--seconds S]`** (modo longo da Fase 1): saxpy em laço por S segundos
  (1 a 86400, padrão 60) em cada dispositivo, **conferindo cada resultado**; relata iterações, erros (operação ou
  resultado errado), se o dispositivo se perdeu (`device_lost`/`timeout` param o laço), a vazão do primeiro décimo
  contra o último da duração e os sensores do sysfs: temperatura de todo `class/hwmon` e o clock ativo do `amdgpu`.
  **Limites (fatos do código):** não sabe qual `hwmon` é a GPU testada (o nome, `amdgpu`, ajuda); o clock só existe
  para `amdgpu`; a NVIDIA no Linux costuma não expor temperatura no sysfs. **Verificado só** na CPU, com uma árvore de
  sysfs falsa (`RODA_SYSFS_ROOT`) e um gancho que estraga uma iteração (`RODA_STABILITY_CORRUPT_ITER`): nenhuma GPU.
  O primeiro décimo inclui o aquecimento do próprio programa; a "queda de vazão" só é evidência de térmica se se
  repetir e acompanhar o clock.
- **`roda split [--elements N] [--parts P] [--weights equal|speed]`** (A1 e A4 de D-011): UMA tarefa de saxpy cortada
  em pedaços contíguos (um por dispositivo, ou P em rodízio), executados em paralelo e remontados no host, contra a
  tarefa inteira em cada dispositivo sozinho; resultado inteiro conferido **depois** da janela medida. `speed` dá a
  cada dispositivo peso `1 / mediana` do que ele fez sozinho. Uma rodada de aquecimento por caso é descartada.
- **Achado do próprio teste (inferência, não medida com contadores):** na CPU, cortar uma tarefa pequena em 3 pedaços
  **no mesmo dispositivo** (que os roda em sequência) parecia 3,06x mais rápido com 100 mil floats, 1,74x com 1 milhão e
  1,07x com 4 milhões. O padrão de "o ganho some quando o tamanho cresce" é o de um efeito de cache (pedaços menores
  cabem na cache), **não** de paralelismo. Consequência: o `split` só vale como comparação entre **dispositivos
  diferentes** e com tamanhos maiores que as caches; por isso o padrão é 4 Mi floats (16 MiB por buffer).
- **Não verificado:** o `split` com 2 ou mais dispositivos de verdade (aqui só há `cpu:0`; a divisão e os pesos são
  testados como funções puras, `tests/test_cli_util.cpp`); desempenho em GPU; o efeito da rede.
- **Mudaria se:** as medições em GPU mostrarem que a divisão nunca compensa pela rede (o `split` vira só ferramenta de
  diagnóstico), ou os sensores reais mostrarem outro layout de sysfs que o `read_sensors` não cobre.

## D-017 — Correções depois de testar com o Vulkan; `TaskOptions::exclude` (2026-11-09, proposta)

- **Erro de processo, meu:** D-015, H-006 e H-007 dizem que este ambiente "não tem como" compilar nem testar o
  Vulkan. O fato era só "os pacotes não estão instalados"; "não dá para instalar" era **hipótese não testada**
  (faltava um `apt-get update`). Em 2026-11-09 instalei `libvulkan-dev`, `mesa-vulkan-drivers`, `glslang-tools` e
  `vulkan-validationlayers` no container e rodei a suíte com o lavapipe. As entradas antigas ficam como estão
  (regra do histórico); a correção é esta.
- **Defeitos que isso revelou (já estavam na `main`):**
  1. `cli_cases` falhava em **qualquer máquina com Vulkan** (inclusive as do dono): os casos de `spread --kernel gemm`
     esperavam sucesso, e o `vulkan:0` responde `not_supported`.
  2. No caso conjunto do GEMM, as tarefas que caíam no Vulkan **se perdiam** (62 de 1000 numa execução):
     `not_supported` não é erro de nova tentativa, e a fila não sabia quem implementa o quê.
  3. Um caso do `split` conferia limites de pedaços que só valem com um dispositivo.
- **Decisão:** `TaskOptions::exclude` (ids que nunca recebem a tarefa compartilhada). O `spread --kernel gemm` sonda
  cada dispositivo com um GEMM de 1x1x1; quem responde `not_supported` aparece como `SKIPPED` com o motivo (campo
  `skipped` no JSON), não roda e é excluído do caso conjunto. Nenhum dispositivo com gemm: sai com 1. Pulado não é
  "passou" nem "falhou".
- **Por que não "tentar em outro dispositivo":** tornaria `not_supported` um erro de nova tentativa, mas cada tarefa
  ainda bateria primeiro no dispositivo errado e isso entraria no tempo medido.
- **Consequência para o plano:** `reduce_sum` e `gemm` no Vulkan **deixam de depender do hardware do dono**: dá para
  escrever o shader e testá-lo no lavapipe (com `make vk-validate`). Passa a ser item `[agente]`.
- **Ambiente:** o ambiente de nuvem "Code" ganhou um script de preparação que instala esses pacotes em sessões novas
  (não comprovado até uma sessão nova começar nele).
- **Verificação:** ver H-008.
- **Mudaria se:** o Vulkan ganhar o gemm (a sondagem passa a não pular ninguém e o teste condicional some). **Aconteceu no mesmo dia:** D-018 implementou o gemm no Vulkan e trocou a sondagem por capacidades em `DeviceInfo`.

## D-018 — `reduce_sum` e `gemm` no Vulkan; capacidades em `DeviceInfo`; protocolo 3; CI (2026-11-09, pedido do dono: "corrija tudo")

- **Vulkan (`backends/vulkan/`):** dois shaders novos e um kernel genérico (`Kernel`, `ensure_kernel`, `bind_kernel`).
  - **`gemm`** (`shaders/gemm.comp`): uma invocação por elemento de C, laço de k multiplicações-somas. As três matrizes
    têm de caber em `maxStorageBufferRange` (senão `not_supported` com o motivo). O trabalho é fatiado em despachos (limite de
    grupos) e em **submissões de no máximo 2^27 multiplicações**, para cada espera de fence ficar longe do prazo de 10 s.
  - **`reduce_sum`** (`shaders/reduce.comp`): soma em árvore de leque 64 (n → n/64 → ... → 1) com dois buffers
    temporários **fora do orçamento** (n/64 floats, ~1,6% da entrada); a entrada grande é vista em janelas; o resultado é
    copiado para `out[0]` no fim, então `out` pode ser `x`.
  - **Por que árvore:** limita o erro a ~63 arredondamentos por nível, em vez de n numa soma sequencial.
- **Capacidades:** `DeviceInfo::has_reduce_sum` e `has_gemm` (CPU e Vulkan: sim; dispositivo remoto: o que o servidor
  anuncia). `TaskOptions::needs_reduce_sum`/`needs_gemm` fazem o runtime entregar a tarefa só a quem anuncia. O `spread
  --kernel gemm` usa isso no lugar da sondagem de D-017 (pulado = capacidade ausente). `roda info` mostra a linha
  `operations:`. A conformidade exige que a capacidade anunciada bata com o que a chamada faz.
- **Protocolo: `kProtocolVersion` 3.** O formato da lista de dispositivos mudou (dois bytes de capacidade). Cliente e
  servidor de versões diferentes falham no aperto de mão, com mensagem clara.
- **`RODA_VULKAN_NO_GEMM=1`:** o Vulkan recusa o gemm e anuncia `gemm=no`. Serve para testar o caminho "dispositivo sem a
  operação" (que deixou de existir naturalmente) e como saída de emergência se um driver calcular errado.
- **`make vk-validate` pulado sai com 77**, não 0 (regra "sem hardware nunca sai 0"); a mensagem diz que nada foi validado.
- **Idioma:** as mensagens criadas pela CLI ficam em inglês (D-004): `split` e `stability` diziam "elementos errados".
- **CI** (`.github/workflows/ci.yml`): `make preflight`, `make check`, `make vk-validate`, ASan/UBSan e TSan em Ubuntu 24.04
  com lavapipe, em todo push na `main` e em todo PR. Era decisão do dono; "corrija tudo" a tomou. **Não comprovado**: o
  workflow só roda no GitHub; daqui só conferi os mesmos comandos à mão.
- **Tolerâncias:** GEMM conferido com `max(1e-5, 2*k*2^-24) * sum|a*b|`: limite rigoroso de uma soma sequencial de k
  termos em float (o antigo 1e-5 fixo podia acusar erro falso com k grande).
- **Verificado só no lavapipe** (llvmpipe, Mesa 25.2.8, LLVM 20.1.2), com e sem staging e sob as validation layers.
  **Nada em GPU real:** RADV e NVIDIA podem diferir (FMA, limites, tempo por submissão). Os números de desempenho do
  lavapipe não dizem nada sobre uma GPU.
- **Não conferido:** matrizes perto do limite de 2^30 multiplicações no Vulkan (o maior caso testado é 520^3 = 1,4e8);
  `reduce_sum` com entrada acima de `maxStorageBufferRange` de verdade (128 MiB; a janela é testada reduzida a 4096 bytes).
- **Mudaria se:** uma GPU real estourar o prazo por submissão (diminui-se `kGemmMacsPerSubmit`), ou os temporários do
  `reduce_sum` precisarem entrar no orçamento.


## D-019 — Scripts que aplicam a rede do cabo direto, só com pedido explícito (2026-11-12, pedido do dono)

- **Contexto:** com o desktop ao vivo ligado por cabo ao notebook, o dono pediu um script que "verifique e aplique as
  alterações necessárias dos dois lados". A regra do `CLAUDE.md` era: script não muda o sistema, só imprime o comando.
- **Um script só:** tudo mora em `tools/link.sh` (alvo `make link`), com subcomandos que dividem as mesmas funções
  (achar a porta, o IP, o NetworkManager, validar opções): `check` (padrão, só leitura), `apply`, `undo`, `offer` e
  `serve`. Pedido do dono: "tudo no mesmo fluxo, para facilitar a manutenção".
- **Decisão (exceção estreita, autorizada pelo dono):** `tools/link.sh apply` pode criar e ativar **uma** conexão do
  NetworkManager, chamada `roda-direto`, com `autoconnect no` (não volta sozinha depois de reiniciar), em modo `manual`
  (IP fixo na faixa do cabo) ou `shared` (`--share-internet`: DHCP e NAT do próprio NetworkManager, só enquanto ativa).
  `undo` a apaga e devolve a porta à conexão de antes. Também corrige a permissão da chave para 600 (arquivo do projeto).
- **Limites que continuam valendo:** nenhum script chama `sudo`. O `nmcli` roda como o usuário, autorizado pelo polkit do
  NetworkManager para quem está na sessão; se ele recusar, o script imprime o comando com `sudo` e para. Sem
  NetworkManager, nada é aplicado (só o comando do `ip` é impresso). Firewall, rotas, serviços e pacotes **não** são tocados.
  Sem `--yes`, o script pergunta no terminal; sem terminal e sem `--yes`, recusa.
- **Levar o RODA ao outro lado:** `link.sh offer` serve o binário, a chave e o próprio `link.sh` por HTTP **só no IP do
  cabo** e por tempo limitado (10 min por padrão). `link.sh serve --fetch URL`, no desktop, baixa, confere as somas
  (integridade contra corrupção, não autenticidade: a origem é a mesma), roda `info` e `selftest` e só então o `roda serve`.
- **Riscos:** a chave viaja sem cifragem pelo cabo; num cabo direto só as duas máquinas o enxergam. Em rede compartilhada
  (roteador), use pendrive. O `offer` só serve num IP da faixa do cabo.
- **Mudaria se:** o projeto passar a ter um modo de pareamento próprio (troca de chave autenticada) ou o dono pedir
  para voltar à regra só-imprime.

## D-020 — O notebook comanda o desktop ao vivo por SSH (2026-11-12, autorizado pelo dono)

- **Contexto:** o dono quer comandar tudo do notebook, sem digitar no desktop ("se necessariamente aplicar comando lá").
  Respondeu "Sim, com SSH" à pergunta que descrevia os limites abaixo.
- **Decisão (segunda exceção à regra sem `sudo`):** `link.sh accept`, rodado **uma vez por boot no desktop ao vivo**,
  instala o `openssh-server` com `sudo` (a sessão ao vivo não pede senha; a internet vem do shared de D-019), autoriza
  **só** a chave própria do RODA (`roda-ssh.key.pub`, com a opção `restrict`: sem túnel, sem agente, sem X11), desliga
  senha e escuta **só no IP do cabo** (`/etc/ssh/sshd_config.d/roda-link.conf`). Fora de uma sessão ao vivo (`boot=casper`),
  recusa sem `--yes`. Ao desligar o pendrive, tudo some.
- **No notebook:** `link.sh remote` cria `roda-ssh.key` na pasta do projeto se faltar (ignorada pelo git: `*.key`;
  o `~/.ssh` do dono não é tocado), envia `roda`, `roda.key` e `link.sh` para `~/roda` do desktop, para um `serve` antigo,
  inicia `link.sh serve` lá em segundo plano e espera a porta abrir. `link.sh halt` para o `serve` remoto.
- **Riscos:** a chave do host do desktop **não é conferida** (`StrictHostKeyChecking=no`, sem `known_hosts`): a sessão
  ao vivo gera chave nova a cada boot, e num cabo direto só as duas máquinas se enxergam. Em rede compartilhada, não use.
  Quem tiver `roda-ssh.key` entra como o usuário do desktop ao vivo (que tem `sudo` sem senha): trate como `roda.key`.
- **Mudaria se:** o desktop passar a ter Linux instalado (aí o SSH vira configuração do dono, não do script).

## D-021 — Ponte de ML: API em C, módulo Python e adaptadores PyTorch/TensorFlow (2026-11-12, escolha do dono)

- **Contexto:** o dono quer que frameworks de ML (PyTorch, TensorFlow/Keras) usem as duas placas juntas. Escolheu "ponte
  Python/PyTorch no RODA" entre as opções (a outra era orquestrar o llama.cpp com Vulkan e RPC, que fica nas pendências como
  linha de base de comparação, D-013). Isto responde em parte a pergunta da carga-alvo: **multiplicação de matrizes densa**
  é a primeira operação de ML; é a Fase 5 ("divisão por tensores/operações") e o começo da Fase 6 (aplicação-alvo: PyTorch).
- **Fato de hardware que fixa o desenho:** a RX 5700 (Navi 10) não tem backend no PyTorch nem no TensorFlow (o ROCm não a
  lista como suportada, D-014). Ela entra em ML **só por Vulkan**, que é o backend do RODA. A ponte, portanto, leva as
  operações do framework para os kernels do RODA; não tenta fazer o framework enxergar a placa.
- **Recusado: desempacotar ou alterar o driver da RX 5700** (o dono sugeriu usar as ferramentas de engenharia reversa de
  D-012 para "reajustar" o driver ao ROCm). Motivos: o plano proíbe modificar driver, kernel e firmware (seção 7, D-013);
  driver alterado pode travar a máquina ou corromper dados; e a falta de suporte no ROCm não é um bloqueio dentro do driver
  que se destrave por fora. O Vulkan já expõe a placa inteira por API pública.
- **Camadas (cada uma só conhece a de baixo):**
  1. **API em C** (`include/roda/roda_c.h`, `src/capi/`, biblioteca `libroda.so`): contexto (registro + runtime), remotos,
     lista de dispositivos, `roda_matmul` e `roda_bmm`. É o ponto de ligação para qualquer linguagem; sem exceções, erros
     por código e `roda_last_error`.
  2. **Módulo Python** (`python/roda/`): `ctypes` sobre a API em C, entradas e saídas em **NumPy** (float32). Sem
     dependência de framework.
  3. **Adaptadores** finos: `roda.torch` (tensores, `Linear`, `offload_linears` para trocar as camadas `nn.Linear` de um
     modelo pronto) e `roda.tf` (tensores, `Dense`). Framework novo = adaptador novo.
- **Como uma multiplicação usa as duas placas:** `C = A·B` é cortada em **blocos de linhas de A**; cada bloco é uma tarefa
  da fila compartilhada do runtime (`needs_gemm`), então a placa mais rápida puxa mais blocos (D-008). `B` sobe **uma vez
  por dispositivo** por chamada. Cada bloco respeita `kMaxGemmMacs` (2^30). Abaixo de 2^24 multiplicações não corta
  (o custo fixo não compensa). Quem não comporta os buffers fica de fora.
- **Limites honestos:** só **inferência** (sem autograd: o resultado sai destacado do grafo); só float32; só `matmul`
  (convolução, atenção e o resto continuam no framework, na CPU ou na GPU local dele); cada chamada copia os dados para
  o host e de volta; pela rede, o transporte pode custar mais que a conta (medido em H-010: 99,6% do tempo num saxpy).
  A memória das placas **não** vira um bloco só: cada bloco tem de caber na placa que o pega.
- **Suporte declarado só com teste:** NumPy e PyTorch têm teste; o adaptador do TensorFlow só conta como testado se o
  teste `python_tf` rodar (sem TensorFlow instalado ele sai com 77, pulado).
- **Mudaria se:** a medição mostrar que cortar por linhas não compensa nem com matrizes grandes (aí o caminho é manter os
  tensores no dispositivo entre operações, o que pede uma API de tensores remotos), ou se o dono escolher o llama.cpp.

## D-022 — Conexão sem prazo, queda detectada dos dois lados e salvamento automático (2026-11-12, pedido do dono)

- **Contexto:** o dono pediu (a) poder deixar a conexão por tempo indeterminado; (b) numa queda de energia ou de cabo, a
  conexão ser cortada **dos dois lados**, sem reconectar (no cabo); no Wi-Fi, tentar reconectar e ficar em espera; (c) o
  progresso de um trabalho longo (treino) não se perder, com salvamento automático que não sobrecarregue a máquina.
  **Ordem honesta:** esta entrada foi escrita depois do código das três primeiras partes abaixo, no mesmo trabalho.
- **Keepalive do TCP em toda conexão** (`wire.cpp`, `kKeepIdleS`=10, `kKeepIntervalS`=5, `kKeepCount`=3,
  `kUserTimeoutMs`=25000): a ponta que sumiu é declarada morta em ~25 s por quem ficou, cliente ou servidor, mesmo sem
  pedido em andamento. Sem isso, com prazo indeterminado, o servidor ficaria com a conexão de um cliente sem luz para
  sempre. Não muda o protocolo (são opções do socket): `kProtocolVersion` continua 3.
- **`roda serve --idle-timeout-s S`** (0 a 86400; padrão 600; **0 = nunca fecha por ociosidade**). `ServerOptions::
  idle_timeout_ms` negativo = sem prazo. O `link.sh serve`/`remote` passa 0 por padrão (o fluxo do cabo é uma sessão de
  trabalho longa) e aceita `--idle-timeout-s`. Risco: um cliente travado mas vivo segura uma das `max_connections`.
- **Cabo: cortar e não reconectar** já era o comportamento: dispositivo perdido sai do runtime (D-008) e só volta com um
  contexto novo. Uma operação em curso **não se perde**: o bloco do dispositivo que caiu é refeito em outro
  (`MatmulOptions::max_attempts`, D-021).
- **Salvamento automático:** `roda.checkpoint.Checkpointer` (Python): gravação atômica (temporário + `fsync` + troca de
  nome + `fsync` da pasta), SHA-256 no fim do arquivo, reserva de `keep` arquivos, `maybe_save` com intervalo mínimo que
  cresce para o custo ficar em até 5% do tempo, e `watching()` que salva ao sair por erro, Ctrl+C ou SIGTERM. Contra queda
  de energia o que vale é o salvamento **periódico**: não há como salvar "na hora" da queda.
- **Não feito (pendência):** reconexão automática e modo de espera no Wi-Fi. Pede um estado novo no runtime
  ("suspenso", que volta) e uma política por conexão; hoje `device_lost` é definitivo.
- **Mudaria se:** o keepalive derrubar conexões boas num Wi-Fi ruim (aumentam-se os três valores, ou viram opção).

## D-023 — Três modos de dividir um modelo; critério de parada atendido; llama.cpp com Vulkan e RPC acoplado (2026-11-12, pedido do dono)

- **Contexto:** depois do parecer de viabilidade (H-013), o dono pediu: aplicar o critério de parada, acoplar o llama.cpp
  com RPC, avaliar os outros cenários e garantir que nada dependa do hardware dele.
- **Os três modos** (a nomenclatura passa a ser esta; são as linhas da Fase 5 do plano):
  1. **Por operação:** cada multiplicação do framework é cortada entre as placas (`roda::matmul`, D-021). Dados sobem e
     descem a cada chamada.
  2. **Por lote, com pesos residentes:** cada placa guarda o modelo inteiro e recebe uma fatia do lote; só a entrada sobe e
     só a saída desce. Usa a soma da **velocidade** das placas; cada uma precisa comportar o modelo.
  3. **Por camadas:** cada máquina guarda uma parte das camadas e as ativações passam de uma para a outra. Usa a soma da
     **memória**: é o único modo que roda um modelo que não cabe em nenhuma placa sozinha. É o que o llama.cpp faz com RPC.
- **Critério de parada (proposto em H-013): atendido.** Medição com protótipo fora do projeto (MLP 1024-2048-2048-512,
  lote 8192, pesos residentes, ativações no dispositivo): RTX 4050 sozinha 268 ms contra 333 a 382 ms do PyTorch na CPU do
  notebook; RTX 4050 + RX 5700 pela rede, no modo 2, 225 ms (1,19x a RTX sozinha). RX 5700 sozinha: 464 ms sem rede, 955 ms
  pela rede. **Decisão: o modo 2 entra na biblioteca** (tensores residentes); a margem é modesta e depende do kernel.
- **llama.cpp acoplado como ferramenta, não como dependência** (`tools/llm.sh`, alvo `make llm`): versão fixada (tag
  `b12321`, commit `09338b85e8b230742fa56f93a1d9f0bf006ca2d3`, licença MIT), compilada com Vulkan e RPC numa pasta do
  projeto (`.tools/`, fora do git). O RODA não liga nem inclui código dele: orquestra (envia o servidor RPC ao desktop pelo
  SSH de D-020, roda o `llama-bench` e guarda os números). Serve de modo 3 e de linha de base (D-013).
- **Ferramentas de compilação sem instalar no sistema:** o llama.cpp precisa do `glslc` e dos cabeçalhos SPIR-V. Quando
  faltam, `llm.sh setup` baixa os pacotes da distribuição com `apt download` (não pede `sudo`) e os extrai com `dpkg -x` em
  `.tools/root/`. Nada é instalado: fica dentro da regra do `CLAUDE.md`. Só vale em distribuições com `apt`; nas outras, o
  script diz o que instalar.
- **Modelos:** baixados para `.tools/models/` com a soma SHA-256 conferida. Padrão pequeno: Qwen2.5-1.5B-Instruct Q4_K_M
  (Apache 2.0). Para o modo 3 de verdade: Qwen2.5-14B-Instruct Q4_K_M (~9 GB, Apache 2.0), que passa dos 6 e dos 8 GB.
- **Independência de hardware (auditoria):** nenhuma decisão do código usa fabricante, modelo ou endereço; dispositivos
  são escolhidos por capacidade (`has_gemm`, `is_software`). Dependências reais: Linux (o loader do Vulkan é aberto por
  `dlopen`; outros sistemas dão `#error`), um driver Vulkan 1.2 com computação, x86-64 testado (ARM não testado), e `apt`
  só em `link.sh accept` e `llm.sh setup`.
- **Riscos:** o servidor RPC do llama.cpp **não autentica nem cifra** (a documentação dele avisa): só em cabo direto,
  escutando no IP do cabo. Versão fixada envelhece; trocar a tag é uma decisão registrada.
- **Mudaria se:** o modo 2 na biblioteca não reproduzir o ganho do protótipo, ou o modo 3 pelo llama.cpp cobrir sozinho a
  carga que o dono quer (aí a ponte própria vira estudo, não produto).

## D-024 — Usar tudo junto (GPUs, RAM e CPUs de todas as máquinas) com um planejador automático (2026-11-12, pedido do dono, proposta)

- **Pedido:** dividir o trabalho pela capacidade de cada placa (a de mais memória fica com o que pesa, a mais rápida com o
  que precisa de velocidade); usar também a RAM e as CPUs das máquinas; e que a escolha da estratégia seja **automática**,
  a partir do que for detectado, para qualquer número de máquinas e qualquer hardware.
- **O que "unificar a RAM" pode e não pode ser:** não existe um espaço de memória único entre máquinas a velocidade útil (a
  rede de 1 Gb/s é ~100x mais lenta que a RAM). O que existe, e é o que se faz, é **colocar cada parte onde ela cabe e roda
  mais rápido**: camadas de um modelo distribuídas por GPUs, e o que não couber em GPU nenhuma vai para a RAM e a CPU de
  alguma máquina. O llama.cpp faz isso por camadas, inclusive na CPU de uma máquina remota (`ggml-rpc-server -d CPU`).
- **Regra do planejador (proposta, a medir):**
  1. Coletar, por dispositivo: memória livre, velocidade medida (uma multiplicação curta, como o `gemm_phases`) e se é
     local ou remoto (a rede pesa no modo 1 e no 2, pouco no 3 durante a geração).
  2. O modelo cabe na placa mais rápida → **ela sozinha** (dividir só atrasa: medido em H-014).
  3. Cabe em cada uma de várias placas, e o trabalho é um lote grande → **modo 2**, lote dividido pelas velocidades.
  4. Não cabe em nenhuma → **modo 3**: camadas na ordem das velocidades, enchendo a mais rápida até o limite de memória
     dela, depois a próxima, e por último RAM e CPU; a proporção sai disso, não da memória livre (que é o padrão do llama.cpp
     e põe mais camadas na placa lenta).
- **Medida que motivou a regra 4** (H-015): na divisão do modelo de 9 GB, o padrão do llama.cpp (proporcional à memória livre)
  e as proporções manuais ficam registrados lá; a decisão de "encher a mais rápida primeiro" só vale se a medida mostrar ganho.
- **Onde mora:** a regra é uma função pura no núcleo (testável sem hardware), usada pelo `roda` (um comando `plan`) e pelo
  `llm.sh` (para calcular `-ts` sozinho). Detalhes no desenho quando for implementado.
- **Riscos:** a velocidade de uma placa muda com o tamanho e o tipo do trabalho; o planejador decide com uma amostra curta.
  Mais máquinas = mais saltos de rede por token no modo 3.

## D-025 — A biblioteca instalável: pacote Python `roda-gpu`, instalação em C e configuração padrão (2026-11-12, pedido do dono)

- **Contexto:** o dono quer usar o RODA nos repositórios dele e em qualquer projeto de ML, e tornar o repositório público
  depois. Até aqui só se usava de dentro da pasta do projeto (`PYTHONPATH=python`, `RODA_LIB`, IPs e chave à mão).
- **Pacote Python:** distribuição **`roda-gpu`** (o nome `roda` já existe no PyPI), módulo importado como **`roda`**.
  `pip install .` (ou de um repositório git) compila o núcleo e a `libroda.so` com CMake (por `scikit-build-core`) e põe a
  biblioteca **dentro** do pacote; o módulo a acha ao lado de si. Linux x86-64 por ora (é o que há para testar).
  Dependência obrigatória: NumPy. Opcionais (`extras`): `torch`, `tensorflow`.
- **Instalação em C:** `cmake --install` põe `libroda.so`, `include/roda/roda_c.h` e um `rodaConfig.cmake`
  (`find_package(roda)` → alvo `roda::roda`). A API em C é a fronteira estável instalada (D-021); a API em C++ continua
  para quem compila junto (`add_subdirectory`), porque depende de tipos internos que não são estáveis.
- **Configuração (do mais forte ao mais fraco):** argumento explícito em `roda.Context(...)` → variáveis de ambiente
  (`RODA_REMOTES`, `RODA_KEY_FILE`, `RODA_TIMEOUT_MS`) → arquivo `$XDG_CONFIG_HOME/roda/config.toml` (padrão
  `~/.config/roda/config.toml`) → padrão (sem remotos). Caminho relativo da chave no arquivo é relativo ao arquivo.
  `python -m roda` mostra a configuração em uso e os dispositivos (diagnóstico).
- **Versão:** a mesma de `roda::kVersion` (hoje `0.1.0-dev`); `0.x` = API instável.
- **Licença:** MIT (arquivo `LICENSE`), compatível com distribuir a biblioteca compilada.
- **Mudaria se:** o dono escolher outro nome; ou aparecer a necessidade de pacotes binários prontos (wheels por
  plataforma, `cibuildwheel`), que dependem do CI.

## D-026 — Meia precisão (fp16 e bf16) na multiplicação de matrizes, do dispositivo ao Python (2026-11-12, pedido do dono)

- **Contexto:** a maioria dos modelos usa fp16 ou bf16, e o RODA só calculava em float32. O motivo para fazê-lo no
  dispositivo e no protocolo, e não só converter no Python, é que em todas as medições (H-013, H-014) o tempo foi
  transporte de dados: matrizes em 2 bytes por elemento mandam **metade dos bytes** pela rede e pelo barramento.
- **Tipo de dado:** `roda::DType { f32 = 0, f16 = 1, bf16 = 2 }` em `include/roda/dtype.hpp`, com as conversões (arredondamento
  ao mais próximo, empate no par; NaN continua NaN; estouro vira infinito). Os valores numéricos fazem parte da API em C e
  do protocolo e não mudam.
- **Semântica:** A, B e C têm **o mesmo tipo** (misturar é erro); cada produto e a soma são feitos em **float32** e só o
  resultado é arredondado para o tipo. Não há acumulação em meia precisão (perderia a precisão que os frameworks mantêm).
  O resultado de fp16 e bf16 é, portanto, o do float32 arredondado, dentro de 1 ulp do tipo (a tolerância dos testes).
- **Dispositivo:** `Device::gemm(DType, ...)`; o `gemm` de float32 continua e delega. Hook virtual novo `do_gemm_dtype`
  (padrão: `not_supported`); a classe base confere a capacidade antes de chamá-lo: `DeviceInfo::has_gemm_f16` e
  `has_gemm_bf16`. Validação de tamanho em bytes do tipo, na base, para todo backend errar igual.
- **CPU de referência:** acumula em double (é o oráculo) e arredonda ao tipo.
- **Vulkan:** shader novo `gemm_half.comp`, **sem extensão nem recurso opcional** (Vulkan 1.0): as matrizes são lidas e
  escritas como `uint` com dois elementos de 16 bits por palavra. Cada invocação calcula **dois elementos vizinhos** de C (o
  par que ocupa uma palavra), então nenhuma palavra tem dois escritores. fp16 usa `unpackHalf2x16`/`packHalf2x16` (o
  arredondamento de `packHalf2x16` é do driver: ao mais próximo ou para zero, por isso a tolerância de 1 ulp); bf16 é feito
  à mão (arredondamento ao mais próximo, NaN preservado). O buffer do Vulkan passa a ter o tamanho **arredondado para
  múltiplo de 4 bytes** (o tamanho visível do `Buffer` não muda), para o último par de uma matriz de contagem ímpar caber
  na palavra. `RODA_VULKAN_NO_GEMM_HALF=1` desliga as duas capacidades (teste do caminho "dispositivo sem a operação").
- **Protocolo: versão 4.** A lista de dispositivos ganha dois bytes (as duas capacidades) e entra a operação nova
  `MsgType::gemm_dtype = 32` (dtype u8 + os mesmos campos do `gemm`). O `gemm` de float32 não muda. Leitura com
  `ByteReader::done()`, dtype desconhecido recusado, casos hostis em `test_transport.cpp`.
- **Biblioteca:** `roda::matmul`/`batch_matmul` ganham o tipo (sobrecarga em bytes; a de floats delega); API em C:
  `roda_dtype`, `roda_matmul_t`, `roda_bmm_t`, e `roda_device_desc` com os dois campos novos. Dispositivos sem o tipo ficam
  de fora pelo mesmo mecanismo do gemm (lista `exclude`); sem nenhum elegível, `unavailable`.
- **Python:** `Context.matmul`/`bmm` aceitam arrays `float16` e `bfloat16` (este precisa do pacote `ml_dtypes`, que o
  TensorFlow já traz) e devolvem o mesmo tipo; `dtype=` explícito com os bits em `uint16` serve a quem não o tem. Adaptador do
  PyTorch (`torch.float16`, `torch.bfloat16`) e do TensorFlow (`tf.float16`, `tf.bfloat16`).
- **Fora do escopo (pendências):** operações de elemento (viés, ativação) em meia precisão no dispositivo; acumulação em
  meia precisão; fp8; produto com tipos misturados; `bench`/`spread` da CLI com tipo (hoje só o `gemm_phases` de `examples/`).
- **Riscos:** o resultado de bf16 tem só 8 bits de mantissa: erro relativo de ~0,4% por elemento, esperado e igual ao de
  qualquer biblioteca em bf16; quem precisa de mais usa float32. `packHalf2x16` pode diferir 1 ulp entre drivers.
- **Mudaria se:** a medição mostrar que o transporte em 2 bytes não reduz o tempo (aí o ganho seria só de memória), ou se
  um driver recusar o shader (o recurso é do Vulkan 1.0; improvável).

- **Resultado (2026-11-13, H-017):** implementado como decidido. Medido: o transporte pela rede caiu 38% (envio −42%, retorno
  −47%; não chegou a −50% por um custo fixo por operação) e o gemm fp16/bf16 foi **mais rápido** que o float32 na RX 5700
  (−15% no cálculo), **igual** no Intel e **~30% mais lento** na RTX 4050 (4,2 → 5,5 ms numa 1024³): nessa placa o ganho vem só
  do transporte. A conferência sob as validation layers mostrou que o arredondamento do `VkBuffer` a múltiplo de 4 é
  necessário: sem ele, 20 erros `VUID-VkDescriptorBufferInfo-range-00342`; com ele, zero.

## D-027 — Ligar máquinas com um passo a passo e preparar o pendrive do alvo sem formatar nada (2026-11-13, pedido do dono)

- **Pedido:** os comandos de ligação estavam confusos (`link`, `offer`, `serve`, `accept`, `remote`...). O dono quer (1) um
  passo a passo que diga qual comando vem agora e, se um falhar por falta de outro, a sequência certa; (2) que o projeto
  prepare o pendrive do alvo com os arquivos da biblioteca e a ligação; (3) garantia de que a **origem** é configurada
  **antes**, para o alvo não ligar enviando ou escutando sem a origem pronta; (4) cabo de rede ou Wi-Fi; (5) o que ficar
  complexo vai para decisões e pendências.
- **Decidido (feito e testado):**
  - **`make connect`** (`link.sh guide`): só leitura; seis passos, o primeiro que falta vira `AGORA (passo N): <comando>`;
    sai 0 só com a origem pronta (binário, chave, cabo com sinal, IP na faixa). Em sessão ao vivo mostra o lado do alvo.
    Guia escrito: `docs/CONECTAR.md`.
  - **`make usb`** (`tools/usb.sh`): `list` (só leitura) e `prepare --to PASTA`. **Não formata, não cria partição, não escreve
    no disco cru, não usa sudo**: só copia arquivos para uma partição **já montada e gravável** de um disco USB **removível**.
    Recusa o disco com RM=0 (SSD externo), o que não é USB e qualquer um com partição ou volume do sistema montado, seguindo a
    cadeia de pais (LVM fica dois níveis abaixo). Motivo concreto: **neste notebook o SSD do sistema é USB** (`sda`, `TRAN=usb`,
    `HOTPLUG=1`, montado em `/`); "é USB" não basta, por isso exige `RM=1` e olha os descendentes.
  - **Origem primeiro, de duas formas:** o `prepare` roda o mesmo teste do `make connect` e recusa se a origem não está pronta;
    e o `roda-auto.sh` do alvo **só escuta**: confere sessão ao vivo, somas, IP do cabo e que a origem responde ao ping (o IP
    dela vem do `kit.env`) **antes** de `roda info`, `selftest` e `roda serve`, e para na primeira falha sem enviar nada.
  - **Rótulos de hardware nos logs:** o `cpu:0` agora mostra modelo, arquitetura, núcleos e threads (de `/proc/cpuinfo` e
    `uname`); cada dispositivo ganha uma linha "o que é" (fabricante pelo ID PCI, "usado pelo Vulkan 1.4.x", "driver da GPU: ...");
    `llvmpipe` é dito "GPU por software, emulada na CPU" (e o `spread` avisa que no `all` ela disputa os núcleos com o `cpu:0`);
    `max_alloc` irreal (16 EiB da NVIDIA) vira "no limit reported by the driver". Sem mudar o protocolo: o nome já viaja como texto.
- **Fato × hipótese:** testado só com `lsblk`, `ip`, `ping` e `nmcli` falsos (testes `tools_link_guide`, `tools_link_usb_*`, com
  mutação das três defesas) e rodando `make connect`/`make usb` neste notebook. **Não testado:** um pendrive de verdade, um boot
  ao vivo, o `roda-auto.sh` no desktop. O binário copiado para o alvo pede GLIBC 2.38 (inferência em H-010).
- **Fica como pesquisa (hipóteses, em `PENDENCIAS.md`):** rodar o `roda-auto.sh` **sozinho** no boot do ao vivo (partição de
  persistência, semente do cloud-init, ISO remasterizada) e abrir o terminal sozinho; um pendrive só de distro (ISO) não tem
  partição gravável, então hoje o kit vai num **segundo pendrive**; configurar vários alvos em sequência; Wi-Fi (reconexão).
- **Por que não mais agora:** remasterizar a ISO ou mexer em partição exige escrever em disco cru, o que o projeto proíbe sem
  o dono decidir (regra "nada privilegiado") e que não dá para testar sem o hardware. Prefiro uma linha digitada e segura a uma
  automação que ninguém conferiu.
- **Mudaria se:** o dono aceitar que o projeto grave em disco cru (aí um `usb.sh format` com confirmação pelo modelo e tamanho),
  ou se o teste de boot mostrar que o cloud-init/persistência funciona no ao vivo.

## D-028 — CI do GitHub pausável por código: só roda quando o dono liga ou manda rodar (2026-11-13, pedido do dono)

- **Pedido:** o dono quer usar o workflow só em momento necessário (ver os testes, corrigir, lançar uma versão), para não gastar a
  cota mensal de minutos, e poder dizer "pode usar agora" sem abrir o repositório no navegador.
- **Decidido:**
  - **Interruptor = variável do repositório `CI_ENABLED`.** O job `check` tem `if: github.event_name == 'workflow_dispatch' ||
    vars.CI_ENABLED == 'true'`. **Sem a variável, ou com qualquer valor que não seja `true`, o CI está pausado** (padrão seguro
    para a cota). Push e pull request com o interruptor desligado fazem o job ser **pulado** (aparece "skipped" no PR).
  - **Rodar uma vez sem ligar o interruptor:** o workflow ganhou `workflow_dispatch`; ele ignora o interruptor. É o caminho do
    dia a dia ("quero ver os testes agora"): `make ci ARGS=run`.
  - **`tools/ci.sh` / `make ci`:** `status` (estado e últimas execuções), `pause`, `resume`, `run [--ref BRANCH]`. Usa só o `gh`
    (já autenticado pelo dono); sem `gh` ou sem login, para com o motivo e o passo manual (Configurações > Segurança > Variáveis).
    Não usa `sudo`, não escreve nada fora da variável do repositório e não dispara nada em `status`.
- **Fato × hipótese:**
  - **Fato (documentação do GitHub, não medido aqui):** `vars` existe no `if` de job; um job pulado por `if` não ganha runner;
    `workflow_dispatch` só aparece/roda por API se o arquivo estiver no branch padrão; `[skip ci]` na mensagem do commit também
    pula push e pull request.
  - **Hipótese a conferir:** que um job pulado por `if` **não consome minutos** (esta é a premissa de toda a economia). Conferir
    na página de uso do Actions depois da primeira execução pulada. O workflow **já rodou** (fato, `gh run list`: ~12 a 13 min por
    execução; passou no PR #5; em `main`, uma falha no ASan/UBSan em 2a90fa6 e depois passou). A mudança do interruptor só se
    confere no GitHub: aqui se testa o script (com um `gh` falso) e a presença do `if` no YAML, não o efeito nos minutos.
  - O `pull_request` usa o workflow **do próprio PR**: um PR aberto antes desta mudança só passa a respeitar o interruptor depois
    de receber o commit dela.
- **Por que não `gh workflow disable`:** também funciona (e vale como plano B: `gh workflow disable ci.yml`), mas desliga por
  completo, inclusive o `run` pelo `workflow_dispatch`, e o GitHub o reativa sozinho em alguns casos; o interruptor por variável
  deixa o "rodar uma vez" funcionando e o estado fica legível (`make ci`).
- **Quem liga:** o dono (ou eu, se o dono mandar: o `run` posso disparar pela ferramenta do GitHub; **mudar a variável não**, esta
  sessão não tem essa permissão; o dono roda `make ci ARGS=resume`).
- **Mudaria se:** a cota deixar de ser problema (ligar sempre), ou o repositório ficar público (minutos de repositório público
  são gratuitos nos runners padrão do GitHub: **inferência a confirmar**; o pedido do dono de tornar o repositório público
  muda esta conta).

## D-029 — Duplicação da última tarefa (A3) é opt-in, com contrato, e só duplica pela estimativa (2026-11-13, pedido do dono: "faz as duas etapas")

- **Contexto:** a pendência dizia "duplicar a última tarefa: vale o primeiro resultado" (D-011, A3). Escrita assim ela esconde um
  problema: uma `TaskFn` escreve em memória do chamador, então duas execuções simultâneas **escrevem no mesmo lugar** (corrida de
  dados) e, se o chamador sai do escopo ao primeiro resultado, a perdedora escreve em memória morta. Duplicar tarefa arbitrária não é seguro.
  *(Esta decisão foi escrita junto do código, não antes como o CLAUDE.md pede; o desenho veio da leitura de `runtime.cpp`.)*
- **Decidido:**
  - **Opt-in por tarefa:** `Runtime::submit_hedged(HedgedTaskFn, opt)`; a função recebe o **índice da tentativa** (0 original, 1
    duplicata) e cada tentativa escreve só em estado próprio (`out[attempt]`); `TaskResult::winner_attempt` diz de qual ler. O estado
    tem de ser dono-compartilhado (`shared_ptr` capturado): o runtime guarda a função até a última tentativa voltar. `submit` comum
    nunca duplica. Colocação explícita é erro (`invalid_argument`): não há outro dispositivo para a cópia.
  - **Opt-in no runtime:** `RuntimeOptions::hedge` (padrão `false`). Desligado, `submit_hedged` roda cada tarefa uma vez.
  - **Quando:** só um dispositivo **ocioso**, com a fila compartilhada **vazia**, nunca no lugar de trabalho novo; no máximo uma
    duplicata por rodada de tentativas; e só se `sched::should_hedge` (função pura, testada sem thread) disser que pela média de cada
    um a cópia termina antes da original, ou que a original já estourou a média e a cópia é mais rápida. **Sem média dos dois: não
    duplica** (a duplicata gasta um dispositivo inteiro). Empate de médias: não duplica.
  - **Resultado:** vale o primeiro **sucesso**; o futuro fica pronto na hora. Se uma tentativa falha com a outra em curso, a falha
    não encerra a tarefa; se a última falha, vale o erro dela. A perdedora termina em segundo plano, **conta em `busy_ms` e
    `hedges_lost`** e **não** conta em `tasks_ok`; um `device_lost` dela ainda tira o dispositivo do runtime.
  - **`wait_idle` e o destrutor esperam as perdedoras** (`running_attempts_`), senão o registro poderia morrer com uma tentativa rodando.
  - **Relógio:** enquanto há tarefa duplicável rodando e `hedge` ligado, os ociosos reavaliam a cada `kHedgePollMs` (2 ms), porque o tempo
    muda a decisão sem que ninguém os acorde. Sem isso o tempo parado não bastaria; o custo é um acordar a cada 2 ms por dispositivo ocioso, só nesse período.
- **Fato × hipótese:** o mecanismo está testado com **dispositivos falsos** (portões, sem `sleep` para ordenar), com 6 mutações que
  derrubam o teste, 30 execuções seguidas sem falha, `make tsan` e ASan limpos. **Não medido:** que isso encurta a cauda numa GPU
  real (a duplicata ocupa um dispositivo e pode atrasar o trabalho que viria depois; o ganho é a hipótese de D-011) e que o
  `kHedgePollMs` é um bom valor fora do teste.
- **Fora de escopo agora:** usar no `spread`/`matmul` (as tarefas de hoje escrevem em buffers compartilhados do chamador; cada uma
  precisaria de estado por tentativa) e a política `--policy hedge` na CLI. Ficam em PENDENCIAS.
- **Mudaria se:** a medição em GPU real não mostrar ganho de cauda (A3 sai ou fica só como biblioteca), ou se a duplicata atrasar mais
  do que ajuda quando o conjunto é limitado por memória do host.

## D-030 — Documentos principais em português **e** em inglês, com a tradução amarrada à fonte por soma (2026-11-13, pedido do dono)

- **Contexto:** o dono pediu que a documentação principal tenha **sempre** uma correspondente em inglês (os dois idiomas dele; plano
  2.3). D-004 deixava os documentos só em português. O problema de toda tradução é ficar para trás calada: o original muda e ninguém percebe.
- **Decidido:**
  - **A fonte é o português.** A versão em inglês de `X.md` (da raiz ou de `docs/`) mora em `docs/en/X.md`, com o mesmo nome de
    arquivo (uma regra só, fácil de conferir). Cada lado tem um link para o outro no topo.
  - **Quais são "principais":** os que alguém de fora lê para decidir usar, instalar, ligar as máquinas, contribuir e relatar
    falha: `README.md`, `CONTRIBUTING.md`, `SECURITY.md`, `docs/USO.md`, `docs/CONECTAR.md`, `docs/cabo-direto.md`,
    `docs/rede.md`, `docs/FERRAMENTAS.md`. A lista mora num lugar só (`tools/docs.sh`, variável `DOCS`).
  - **Ficam só em português** (registro interno): `plan.md`, `DECISOES.md`, `HISTORICO.md`, `PENDENCIAS.md`, `CLAUDE.md`,
    `VIABILIDADE.md`; e, por enquanto, `architecture.md`, `hardware-matrix.md`, `testing.md`, `recovery.md` e `pendrive.md`
    (entram na lista quando forem traduzidos; em PENDENCIAS).
  - **Amarra:** a primeira linha de cada tradução é `<!-- roda-doc: source=<fonte> sha256=<soma da fonte> -->`.
    `tools/docs.sh check` (teste `docs_english_current`, dentro do `make check`) falha se a tradução não existe, se a soma não bate
    com a fonte de hoje, se falta o link de um lado para o outro ou se há arquivo órfão em `docs/en/`. Depois de atualizar a
    tradução, `tools/docs.sh stamp` regrava a soma. Mudou um documento da lista: a tradução e a soma vão **no mesmo commit**.
  - **Saídas coladas** (blocos de código) ficam como o programa imprimiu: o `roda` fala inglês; os scripts de `tools/` ainda
    falam português, e a tradução diz isso em vez de inventar uma saída.
- **Alternativas descartadas:** um arquivo bilíngue (dobra o tamanho e ninguém lê); tradução automática na hora (não é
  conferível e erra termo técnico); `README.en.md` ao lado de cada fonte (duas regras de nome, raiz e `docs/`); conferir a
  tradução por data do git (um `touch` passa; e o pacote do `make bundle` não tem git).
- **Fato × limite:** a soma prova que **alguém olhou a tradução depois da última mudança da fonte** (ou que rodou o `stamp` sem
  olhar: o teste não distingue). Não prova que o inglês diz o mesmo que o português. É um lembrete que não dá para ignorar sem
  querer, não uma verificação de conteúdo. A qualidade do inglês pede revisão humana.
- **Custo aceito:** toda mudança em `FERRAMENTAS.md` (que muda a cada comando novo) passa a exigir a mesma mudança em inglês.
- **Emenda a D-004:** documentos principais em português e inglês; comentários, commits, decisões, histórico e pendências
  seguem em português.
- **Mudaria se:** o custo de manter as duas versões travar o trabalho (aí a lista encolhe para `README` e `USO`), ou se o
  projeto ganhar colaboradores que não leem português (aí o inglês vira a fonte).

## D-031 — O orçamento conta o que o driver alocou, não o que foi pedido; e a leitura "write-combined" ganha um caminho de teste (2026-11-13, pendências da Fase 2 e da ponte de ML)

- **Contexto:** o orçamento de um dispositivo descontava o tamanho **pedido** de cada buffer. O Vulkan aloca
  `VkMemoryRequirements::size`, que é o pedido arredondado ao alinhamento do driver (e o RODA já arredonda a 4 bytes para o
  gemm de meia precisão). Com muitos buffers pequenos, a soma real passa do orçamento sem o RODA perceber.
- **Decidido (orçamento):**
  - `Buffer::allocated_bytes()` (novo, público) diz quanto o buffer ocupa de verdade no dispositivo; é sempre ≥ `size()`.
    O backend o informa dentro de `do_create_buffer` com `Buffer::set_allocated_bytes` (protegido); quem não informa fica com
    `size()` (CPU de referência: a alocação é exata).
  - A classe base reserva o pedido **antes** de ir ao driver (como antes: pedir além do orçamento não chega ao driver) e,
    na volta, reserva a **diferença**. Se a diferença não cabe, o buffer é destruído e a chamada dá `out_of_memory` com os dois
    números. O destrutor devolve `allocated_bytes()`.
  - `memory_in_use()` e `memory_peak()` passam a ser a soma do que foi alocado. `size()` não muda: os limites de leitura,
    escrita e das operações continuam sendo o tamanho pedido.
- **O que fica de fora, e por quê:**
  - **Intermediários de cópia (staging) e os temporários do gemm** do Vulkan não entram no orçamento (nunca entraram): vivem
    só durante a operação. É uma folga que o `kVkBudgetFraction` (0,9) cobre por hipótese, não por medida.
  - **Dispositivo remoto:** o cliente desconta o tamanho pedido; o servidor desconta o real no dispositivo dele e recusa com
    `out_of_memory`, que chega ao cliente. O protocolo **não muda** (não vale um `kProtocolVersion` novo para carregar um número
    que só melhoraria a mensagem de erro).
  - **Janela de excesso:** entre o `vkAllocateMemory` e a conferência da diferença, o dispositivo pode estar acima do orçamento
    por menos de um alinhamento. Conferir antes exigiria criar o `VkBuffer` fora de `do_create_buffer`.
- **Decidido (leitura):** `RODA_VULKAN_ASSUME_WRITE_COMBINED=1` faz o backend tratar a memória mapeada dos buffers como se não
  tivesse cache de CPU (como a VRAM mapeada do RADV). Serve para exercitar no lavapipe o caminho que só a RX 5700 usa: escrita
  pelo mapeamento e leitura por um intermediário com cache (H-013). Mesmo padrão de `RODA_VULKAN_FORCE_STAGING`.
- **Fato × hipótese:** conferido com um dispositivo falso que arredonda (núcleo) e no lavapipe (conformidade). **Não medido:**
  quanto o RADV e a NVIDIA arredondam (o alinhamento é do driver), nem que a variável reproduz o **desempenho** do RADV: ela
  reproduz a **escolha de caminho**, que é o que um teste consegue ver.
- **Mudaria se:** um driver devolver tamanhos muito maiores que o pedido (aí o orçamento passa a recusar cedo e convém uma
  sub-alocação), ou se os intermediários passarem a ser grandes e duradouros (aí entram no orçamento).

## D-032 — `roda spread --policy hedge`: a duplicação da última tarefa (A3) ligada no caso conjunto (2026-11-13, pendência da Fase 3)

- **Contexto:** D-029 deixou a duplicação pronta no runtime e fora do `spread`, porque a tarefa do `spread` escrevia num destino
  só. Sem ligá-la, o dono não tem como medir A3 no hardware (`make experiment`, critério de 10% de D-011).
- **Decidido:**
  - **Estado por tentativa:** a saída de cada tarefa do `spread` vira um par de vetores, um por tentativa (`SpreadOutputs`);
    a tarefa (`spread_task`, agora uma `HedgedTaskFn` em `src/cli/util.cpp`) escreve só na posição da tentativa que ela é, e a
    conferência em lote lê a de `TaskResult::winner_attempt` (`spread_result`). É o contrato de `runtime.hpp`.
  - **`--policy hedge`** = fila `pull` com `RuntimeOptions::hedge` ligado, só no caso conjunto ("all"). Os casos de um
    dispositivo só não têm para quem duplicar e rodam como antes. `pull` e `cost` não mudam.
  - **Janela medida:** termina no primeiro resultado de cada tarefa (é o ganho que A3 promete). O caso **espera as perdedoras**
    (`wait_idle`) antes de devolver as métricas e antes do próximo caso, fora da janela, para uma não vazar tempo na outra.
  - **Relatório:** `hedges_started` e `hedges_lost` por dispositivo no JSON, e uma linha no texto quando houve duplicata.
  - **Memória:** a perdedora guarda o resultado dela até o caso acabar; o limite de 1 GiB da conferência conta uma saída por
    tarefa. No máximo uma duplicata por tarefa, e só quando há dispositivo ocioso com a fila vazia (a cauda): folga não medida.
- **Fora de escopo:** `matmul` (a divisão em blocos tem a própria fila) e `tools/experiment.sh --policy hedge` entram quando
  houver medida que justifique; por ora, `make spread POLICY=hedge` e `ARGS` no experimento.
- **Fato × hipótese:** conferido com dispositivos falsos e um portão (a duplicata vence com a original ainda presa, e a
  conferência lê a tentativa certa). **Não medido:** que encurta a cauda em GPU real, nem com que frequência duplica; no
  container (CPU + lavapipe, a mesma CPU) o número não diz nada.
- **Mudaria se:** a medição no hardware não mostrar ganho (a opção sai da CLI e fica só na biblioteca, como D-029 já prevê).

## D-033 — Tensores residentes: a matriz de pesos sobe uma vez por dispositivo e fica lá (2026-11-13, pendência da ponte de ML, pedido do dono)

- **Contexto:** em `roda::matmul`, B (os pesos de uma camada) sobe a cada chamada para cada dispositivo que recebe um bloco. A
  medição por fase (H-013) mostrou que o transporte é a maior parte do tempo, e pela rede ele custa várias vezes o cálculo. Numa
  camada densa, B é sempre a mesma entre chamadas; só A (as ativações) muda.
- **Decidido:**
  - **`roda::ResidentMatrix`** (em `matmul.hpp`): uma matriz `linhas x colunas` de um tipo (`DType`), criada a partir dos bytes
    do chamador, que são **copiados** para dentro dela. Ela sobe **por demanda**: na primeira vez que um dispositivo recebe um
    bloco que a usa, e fica nele até a matriz ser destruída ou `release()`. Quem decide qual dispositivo trabalha continua sendo
    a fila (D-008); por isso não se sobe para todos de antemão (um dispositivo lento ou excluído nunca a receberia à toa).
  - **Por que copiar no host:** um dispositivo que entra depois (ou que assume o bloco de outro que caiu) precisa dos bytes, e
    o chamador pode ter liberado os dele. Custo aceito: os pesos ficam duas vezes na RAM (a do chamador e a cópia), mais uma
    vez em cada dispositivo que os usou.
  - **`matmul(rt, reg, m, a, B_residente, c, opt)`**: o mesmo corte em blocos e a mesma fila; o tipo, `k` e `n` vêm da matriz.
    A memória pedida por bloco conta só A e C: se B ainda não está no dispositivo e não cabe, a tarefa falha com
    `out_of_memory` e o bloco vai para outro (as tentativas de sempre).
  - **Posse:** os buffers da matriz pertencem a dispositivos do registro, então ela tem de ser destruída (ou `release()`) antes
    do registro e de um novo `probe()`, como qualquer `Buffer`. Na API em C o contexto conhece os tensores vivos: `roda_destroy`
    solta os buffers deles e os deixa órfãos (o handle continua válido só para `roda_tensor_destroy`), para a ordem de
    destruição do Python não virar uso depois de liberado.
  - **API em C:** `roda_tensor_create`, `roda_matmul_resident`, `roda_tensor_uploads`, `roda_tensor_destroy`. **Python:**
    `Context.tensor(array)` devolve um `Tensor`, aceito como `b` em `Context.matmul`.
  - **Pesos que mudam (o risco deste desenho):** a cópia residente não acompanha o array original. No PyTorch a camada
    `roda.torch.Linear` guarda o tensor residente junto do contador de versão do peso (`weight._version`, que sobe em toda
    alteração no lugar, inclusive `load_state_dict`) e o recria quando muda. Fora disso (NumPy, C) quem altera os pesos cria
    outro tensor: está dito no contrato.
  - **Protocolo: não muda.** O servidor já guarda buffers por conexão; o tensor residente é um buffer que o cliente não libera.
- **Fora de escopo:** o **resultado** ficar no dispositivo para a camada seguinte (o "modo 2" de D-023, que pede viés e ativação
  no dispositivo); despejo automático quando a memória enche (hoje é `out_of_memory` e o bloco vai a outro dispositivo);
  `batch_matmul` com B residente; o Keras (sem contador de versão no `Variable`, a troca de pesos passaria calada).
- **Fato × hipótese:** que B deixa de subir é conferível por contador (`uploads`) e está nos testes. **Quanto tempo isso poupa**
  depende do dispositivo e da rede: medido aqui só em CPU, lavapipe e loopback (números em H-028); na RX 5700 pelo cabo é
  hipótese, apoiada na medição por fase de H-013.
- **Mudaria se:** a cópia no host pesar (modelos de vários GB: aí a matriz passa a poder **emprestar** os bytes do chamador,
  com o contrato de mantê-los vivos), ou se a medição no hardware mostrar que A e C dominam e B era o de menos.

## D-034 — A camada densa como operação do dispositivo: `Device::dense` (multiplicação + viés + ReLU) (2026-11-13, pendência da ponte de ML, parte (a) do modo 2)

- **Contexto:** o modo 2 de D-023 (o modelo inteiro com os pesos e as ativações no dispositivo) passou no critério de parada
  (H-014), mas só existia em `examples/mlp_chain`, como cadeia de `gemm`: **sem viés nem ativação**. Um MLP de verdade tem os
  dois, e sem eles no dispositivo a ativação desce ao host depois de cada camada para somar o viés e aplicar a ReLU, e sobe de
  novo: exatamente o transporte que H-013 mediu como a maior parte do tempo. D-033 deixou isso fora de escopo.
- **Decidido:**
  - **`Device::dense(m, n, k, a, b, bias, act, c)`**: `C(m x n) = act(A(m x k) · B(k x n) + bias(n))`, em float de 32 bits, por
    linhas, com o viés somado a **cada linha** de C. É uma operação só, e não três (`gemm`, `add_bias`, `relu`), por dois
    motivos: (1) pela rede, cada operação é uma ida e volta de ~ms com HMAC, e a camada é a unidade que o chamador pede;
    (2) no Vulkan, três kernels seriam três passadas de leitura e escrita sobre C, e a soma do viés e o corte custam uma soma e
    uma comparação por elemento dentro do laço que já existe.
  - **`bias` é opcional** (`NULL` = sem viés) e **`act` é um ::roda::Activation** com valores fixos (`none` = 0, `relu` = 1):
    os valores vão no protocolo, não se reaproveitam. Sem viés e sem ativação, `dense` calcula o mesmo que `gemm`.
  - **ReLU definida como `v < 0 ? 0 : v`**, e não `max(v, 0)`: com essa forma o **NaN continua NaN** (a comparação é falsa),
    e o `max` do GLSL é indefinido para NaN. Uma camada que engolisse NaN esconderia um peso estragado (regra "não mascare
    falhas"). `-0` pode sair como `-0`.
  - **`k = 0` é `invalid_argument`** (no `gemm` ele zera C). Uma camada sem entradas não tem uso, e aceitá-la obrigaria o
    Vulkan a ter um caminho só para ela (descritor de tamanho zero é inválido). `m` ou `n` zero continua não fazendo nada.
  - **Capacidade `DeviceInfo::has_dense`**, anunciada pelo backend e conferida **na base** antes do hook `do_dense` (como as
    de meia precisão, D-026): quem não anuncia devolve `not_supported` igual em todo backend.
  - **Limite:** o mesmo `kMaxGemmMacs` do `gemm` (`m*n*k <= 2^30`), conferido antes da conta: um servidor remoto executa a
    operação.
  - **CPU (referência):** acumula em `double`, soma o viés em `double`, arredonda para float e só então corta.
  - **Vulkan:** shader novo `dense.comp` (4 buffers; uma invocação por elemento de C, como o `gemm.comp`), com o viés e a
    ativação ligados por bits nas push constants. Sem viés, o binding dele recebe o buffer de A, que o shader não lê.
    `RODA_VULKAN_NO_DENSE=1` tira o anúncio, e sem ele a base recusa a operação (mesmo uso de `RODA_VULKAN_NO_GEMM`).
  - **Protocolo 5:** a lista de dispositivos ganha `has_dense` e entra `MsgType::dense = 34` (ativação `u8`, handles de A, B,
    viés e C, dimensões). Handle de viés **0 = sem viés** (o servidor nunca emite o handle 0). Ativação desconhecida é
    recusada antes de qualquer busca de handle.
  - **`examples/mlp_chain` passa a ser um MLP de verdade** (viés em toda camada, ReLU nas ocultas), usando `dense`.
- **Fora de escopo (continua nas pendências):** a **API de modelo residente** em C++ e em C (carregar os pesos uma vez e um
  `forward` com o lote dividido pelas velocidades) e os adaptadores do PyTorch e do Keras sobre ela; `dense` em meia precisão;
  outras ativações (sigmoide, GELU, softmax, que não é por elemento); `has_dense` na API em C (não há função em C que a use
  ainda; entra junto com a API de modelo).
- **Fato × hipótese:** que a operação calcula o certo é conferido contra um oráculo independente em `double` na CPU de
  referência, no lavapipe e pela rede em loopback. **Que ela é mais rápida** que `gemm` + viés e ReLU no host é hipótese
  aqui: num container sem GPU o transporte é `memcpy`. O ganho esperado vem de H-013 (transporte domina) e só aparece numa
  placa de verdade, sobretudo pela rede. O NaN atravessar a ReLU depende de o driver respeitar a comparação ordenada do
  SPIR-V: conferido só no lavapipe.
- **Mudaria se:** a medição na RX 5700 e na RTX 4050 mostrar que o ganho sobre `gemm` + host é menor que o ruído (aí a
  operação fica só como base da API de modelo, sem promessa de desempenho), ou se um driver real não propagar o NaN (aí o
  contrato passa a dizer "indefinido para NaN" naquele backend, com a linha na matriz de hardware).

## D-035 — Modelo residente: o MLP inteiro mora no dispositivo e só a entrada e a saída viajam (2026-11-13, pendência da ponte de ML, parte (b) do modo 2)

- **Contexto:** D-034 pôs a camada densa no dispositivo, mas só quem programa contra `Device` a alcança. `roda::matmul`, a API em
  C, o Python e o `roda.torch.Linear` continuam calculando **uma camada por chamada**: a ativação desce ao host e sobe de novo
  entre camadas. O modo 2 de D-023 (o modelo inteiro no dispositivo) passou no critério de parada (H-014), mas só existia como
  programa de medição (`examples/mlp_chain`).
- **Decidido:**
  - **`roda::ResidentModel`** (em `model.hpp`): uma sequência de camadas densas (`DenseLayerSpec`: largura de entrada e de
    saída, pesos, viés opcional, ativação), em float32. `create` confere tudo e **copia** os dados para o host, como a
    `ResidentMatrix` de D-033, e pelo mesmo motivo: um dispositivo que entra depois, ou que assume o bloco de outro, precisa
    dos bytes.
  - **`forward(rt, reg, m, x, y, opt)`** corta o lote em blocos de linhas, que são tarefas da fila compartilhada (D-008). Cada
    bloco sobe **só a entrada**, passa por todas as camadas com `Device::dense` dentro do dispositivo e desce **só a saída**.
    O modelo sobe a um dispositivo **por inteiro e uma vez**, na primeira tarefa que ele pega, e fica lá até `release()` ou a
    destruição. Por isso se dividem **linhas do lote** e não camadas: cada dispositivo tem o modelo todo, e um bloco nunca
    atravessa a rede no meio do modelo (a pendência "pela rede, dividir o modelo, não cada operação").
  - **Pesos em `(entradas × saídas)`**, a B de `C = A·B`, como em `roda_tensor` (D-033) e no `Device::dense`. O PyTorch guarda
    `(saídas × entradas)`; quem converte é o adaptador, não a biblioteca.
  - **Subida tudo-ou-nada:** os buffers de um dispositivo só entram no mapa depois de todas as camadas subirem; uma falha no
    meio solta o que subiu, e a tarefa vai a outro dispositivo pelas tentativas de sempre.
  - **Elegíveis:** só dispositivos que anunciam `has_dense` (D-034), mais `only`/`allow_software` e os limites de buffer. A
    reserva de memória por bloco conta **só as ativações** (a maior entrada mais a maior saída de uma camada, que é o que fica
    vivo de cada vez); os pesos, como em D-033, podem já estar lá, e se não estão e não cabem a tarefa falha com
    `out_of_memory` e o bloco vai a outro.
  - **Corte:** o bloco obedece ao limite de uma operação (`linhas × entradas × saídas ≤ kMaxGemmMacs` na camada mais larga).
    A decisão automática de cortar ou não usa o custo do modelo inteiro (`m × Σ entradas × saídas`) contra `kMinSplitMacs`.
  - **Limites de entrada:** de 1 a `kMaxModelLayers` (256) camadas; a saída de uma camada tem de ser a entrada da seguinte; uma
    camada cuja linha única passa de `kMaxGemmMacs` é recusada em `create` (nunca caberia num bloco).
  - **API em C:** `roda_layer`, `roda_activation`, `roda_model_create`, `roda_model_forward`, `roda_model_uploads`,
    `roda_model_destroy`; os modelos são órfãos depois de `roda_destroy`, como os tensores. `roda_device_desc` ganha
    `has_dense` **no fim** (os campos antigos não mudam de posição; o tamanho muda, e a biblioteca ainda não promete ABI
    estável: está em 0.1.0-dev). **Python:** `Context.model(camadas)` devolve um `Model` com `forward`/`__call__`, `uploads` e
    `close`; `Device.has_dense`.
  - **Protocolo: não muda** (o `dense` remoto já existe desde o protocolo 5).
- **Fora de escopo (continua nas pendências):** os adaptadores do PyTorch e do Keras sobre o modelo (parte (c)); meia
  precisão; despejo quando a memória enche; dividir um modelo **maior** que a memória de um dispositivo entre vários
  (camadas por máquina): aqui cada dispositivo precisa caber o modelo todo.
- **Fato × hipótese:** que o modelo sobe uma vez por dispositivo e que só a entrada e a saída viajam é conferível por contador
  (`uploads`) e pelo orçamento do dispositivo, e está nos testes. **Quanto tempo isso poupa** é hipótese até medir nas placas;
  a base é H-013 (o transporte domina) e o `mlp_chain` (H-014), que já media o mesmo caminho à mão.
- **Mudaria se:** um modelo real não couber num dispositivo (aí entra a divisão por camadas entre dispositivos, com a ativação
  atravessando a rede uma vez por fronteira), ou se a medição mostrar que o custo fixo por bloco (subir e descer) domina em
  lotes pequenos (aí o corte automático passa a considerar o tamanho do lote, não só as multiplicações).

## D-036 — Próxima etapa: porte para Windows, começando pela **origem**, com uma interface gráfica (2026-11-14, proposta, pedido do dono)

- **O quê (pedido do dono):** depois de fechar o que falta no Linux, portar o RODA para Windows. A **primeira** combinação é
  **Windows na origem** (o notebook com Windows, quem usa as placas) **→ Linux ao vivo no pendrive no alvo** (o desktop, quem empresta,
  como hoje). Junto, um **executável com interface amigável** que faça o que hoje é `make link-*` + `make info/selftest`: achar o
  cabo, pôr IP, conferir a outra ponta, conectar com a chave, listar os dispositivos e rodar o teste. Windows como **alvo** fica
  para depois. Cada par de sistemas (origem → alvo) fica anotado em `PENDENCIAS.md`, seção "Pares de sistemas".
- **Revê D-010:** o porte deixa de ser adiado; continua valendo que o desktop usa o pendrive enquanto o Windows não é alvo.
- **O que a origem Windows precisa (fato: levantado no código em 2026-11-14):**
  1. **Cliente de rede** (`src/transport/wire.cpp`, `backends/remote/`): Winsock (`WSAStartup`, `closesocket`, `WSAPoll` no lugar de
     `poll`), sem `pipe2`/`accept4` no lado cliente; `random_bytes` por `BCryptGenRandom`; a chave com ACL só do usuário no lugar de `chmod 600`.
  2. **Backend Vulkan** (`backends/vulkan/vulkan_backend.cpp`, hoje `#error` fora do Linux): `LoadLibraryW(L"vulkan-1.dll")` +
     `GetProcAddress` no lugar de `dlopen`; o resto é Vulkan puro. Dá a RTX 4050 local no Windows.
  3. **Rede do cabo** (o que o `tools/link.sh` faz com NetworkManager): no Windows, IP fixo por `netsh` ou "Compartilhamento de
     Conexão" (ICS) — **exige administrador**: pela regra do plano, o programa **mostra** o comando e o desfazer, e pede confirmação;
     nunca muda sozinho (como D-019). SSH ao alvo: o cliente OpenSSH que vem no Windows 10/11 (hipótese a conferir na máquina).
  4. **Build:** MSVC ou MinGW-w64 (o código usa `<format>`: MSVC 19.29+ / GCC 13+); CMake já é o sistema. O CI ganharia um job `windows-latest`.
- **Interface (decisão aberta, do dono):** recomendação: **Dear ImGui** (MIT, pequeno, compila junto, Win32 + Direct3D 11 no Windows e
  GLFW no Linux) chamando a biblioteca `roda` por dentro, sem processo à parte. Alternativas: Qt (LGPL, pesado, bonito), página web servida
  pelo próprio `roda` (sem dependência nova, mas abre navegador e é uma porta HTTP a mais para proteger). O texto da interface é em inglês (D-004).
- **Ordem proposta:** (1) compilar o núcleo, a CPU de referência e o cliente remoto no Windows (MinGW ou MSVC) e rodar `roda info --remote` contra o
  desktop ao vivo; (2) backend Vulkan no Windows; (3) a interface sobre o que já funciona; (4) Windows como alvo (`roda serve`, firewall).
- **Riscos:** o ambiente do agente não tem Windows: compilar dá para conferir com MinGW + Wine (rede e CPU), mas GPU, rede física, ICS e
  firewall só no Windows do dono; a primeira execução real é dele. "Compila com MinGW" ≠ "funciona no Windows".
- **Mudaria se:** o WSL2 expuser a GPU por Vulkan de forma útil (aí a origem Windows poderia rodar o binário de Linux), ou o dono preferir alvo antes de origem.

## D-037 — Interface gráfica: Dear ImGui, validado nas duas pontas (2026-11-14, decidido com o dono: "valide um toolkit")

- **Escolha:** **Dear ImGui 1.91.9** (MIT; tarball do GitHub com sha256 `3872a5f90df78fced023c1945f4466b654fd74573370b77b17742149763a7a7c`, em
  `.tools/imgui/`, D-023). Compila junto com o projeto (sem DLL nem instalador), chama a biblioteca `roda` por dentro e tem backends para
  **GLFW + OpenGL 3** (Linux) e **Win32 + Direct3D 11** (Windows) que não pedem nada além do sistema.
- **Validação (fato, 2026-11-14, protótipos em `.tools/gui-spike/`, fora do git):**
  - **Linux:** janela com host:porta, arquivo da chave, "Connect", tabela de dispositivos e "selftest" por linha, ligada à `libroda_core`:
    abriu na tela do notebook, conectou ao desktop e o selftest passou nos 7 dispositivos (4 locais e 3 remotos), pela interface.
    1,4 MB; compila em ~8 s.
  - **Windows:** o mesmo esqueleto em Win32 + Direct3D 11, gerado no notebook com **MinGW-w64 (GCC 13.2, `-static`)**: um `.exe` de 3,3 MB
    que rodou no **Wine 10** (Direct3D nível 11_0, 30 quadros) e cujo teste de **Winsock** conectou ao `roda serve` do desktop. Também prova
    que o `std::format` compila no alvo Windows com esse compilador.
- **Limites da validação:** Wine ≠ Windows (o primeiro teste real é na máquina do dono); o `.exe` ainda não usa a biblioteca do RODA (ela não
  compila no Windows: é o par 4 de D-036); a interface é protótipo, não produto (sem Doxygen, sem teste).
- **Alternativas pesadas e por que não agora:** Qt 6 (LGPL, bonito, mas uma dependência grande para levar ao Windows e licença a cuidar);
  página web servida pelo `roda` (sem toolkit, mas é uma porta HTTP a mais para proteger e abre navegador); wxWidgets/FLTK (nativos, mas
  menos práticos para tabelas e gráficos ao vivo). **Mudaria se** a interface precisar de acessibilidade/leitores de tela ou de aparência
  nativa do sistema (pontos fracos do ImGui): aí Qt.
- **Próximo passo:** um alvo `roda-gui` no CMake (opcional, `RODA_BUILD_GUI`), com os módulos do projeto (Doxygen, `Status`), o mesmo fluxo do
  `make link-*` (conferir cabo, conectar, listar, testar) e um caso de teste que roda a interface sem janela (o modo de N quadros do protótipo).

## D-038 — Aplicações-alvo: modelos de linguagem e multimodais (Ollama, GGUF do Hugging Face, Pinokio), além das bibliotecas de ML (2026-11-14, proposta, pedido do dono)

- **Objetivo do dono:** usar as placas juntas (fabricantes diferentes) em aplicações com **LLM**, **multimodais** e **geração de imagem e vídeo**,
  de modo prático: o sistema mede, **recomenda** como dividir e faz funcionar. Exemplos citados: Ollama, um GGUF do Hugging Face, Pinokio.
- **O que já existe (fato):** o modo 3 (D-023): llama.cpp com Vulkan e RPC dividindo um GGUF por camadas entre as máquinas (`make llm`):
  Qwen2.5-14B (9 GB) a 21,0 tokens/s entre a RTX 4050 e a RX 5700, que não carregava em nenhuma sozinha (H-014).
- **Caminho proposto, do mais pronto ao menos:**
  1. **GGUF de qualquer origem → servidor compatível com a API da OpenAI.** O `llama-server` do llama.cpp tem a API `/v1/chat/completions` e
     aceita `--rpc` (fato: são opções do llama.cpp). O RODA sobe o servidor com as placas das duas máquinas, escolhe a divisão (`-ts`) pela
     **memória e velocidade medidas** e entrega um endereço `http://127.0.0.1:PORTA/v1` que qualquer aplicação usa (Open WebUI, apps do
     Pinokio que aceitam endpoint OpenAI, scripts). O GGUF vem de um arquivo, de um repositório do Hugging Face (download com soma
     conferida) ou **do Ollama**: os modelos do Ollama ficam como arquivos GGUF na pasta `blobs` dele (inferência: conferir o formato
     por versão antes de prometer).
  2. **O próprio Ollama:** hoje não divide um modelo entre máquinas (inferência, a conferir na versão atual); o suporte a Vulkan dele é
     recente (hipótese). Integração possível: usar o Ollama como **catálogo/baixador** e o caminho 1 para rodar.
  3. **Imagem e vídeo:** as aplicações comuns (ComfyUI, Forge, as do Pinokio) usam PyTorch com CUDA/ROCm, e convolução é a maior parte do
     custo: o adaptador do RODA só troca camadas `Linear` (falta convolução, pendência da ponte de ML). Alternativa a avaliar: o
     `stable-diffusion.cpp` (ggml, com Vulkan; hipótese: divisão entre máquinas não suportada). **Nada disto foi medido.**
  4. **Recomendação automática:** com o inventário (memória, velocidade do gemm, rede) o RODA diz "este modelo cabe em X; dividido entre X e Y
     roda a ~N tokens/s" antes de baixar. Precisa de uma tabela de tamanho por modelo/quantização e das medições do `bench`.
- **Riscos:** cada aplicação externa muda rápido (versões fixadas e conferidas, D-023); licenças dos modelos são de cada modelo; a RX 5700 só
  rende com o nível de energia `high` (H-042).

## D-039 — Organização do projeto e regras de trabalho para não se perder (2026-11-14, **proposta**, pedido do dono; nada foi movido ainda)

- **Problema (fato, medido em 2026-11-14):** 46 alvos no Makefile, 14 scripts em `tools/`, ~6 000 linhas de documento (HISTORICO 1 382,
  DECISOES 1 150, FERRAMENTAS 933, PENDENCIAS 298); o projeto passou de "runtime de GPU" para runtime + rede + ponte de ML + Windows + interface
  + aplicações de IA. O dono pediu uma estrutura e regras fixas, para os dois seguirem o mesmo ritmo, e cuidado com abstração demais.
- **Paradigma:** biblioteca em camadas, *local-first*: **núcleo** (C++, sem API de GPU nem de sistema) → **plataforma** (o que muda por
  sistema: socket, carregar biblioteca, aleatório, sinais) → **backends** (cpu, vulkan, remote) → **pontes** (C, Python) → **aplicações**
  (CLI, interface) → **ferramentas** (scripts do desenvolvedor) e **empacotamento**. Cada camada só conhece as de baixo.

### 1. Estrutura de pastas (proposta; mover em **um** commit por linha, com `make check` entre eles)

| Hoje | Proposta | Por quê |
|---|---|---|
| `src/cli/` | `apps/cli/` | aplicação, não núcleo |
| (protótipo em `.tools/gui-spike/`) | `apps/gui/` | a interface (D-037) mora ao lado da CLI |
| `src/capi/`, `python/` | `bindings/c/`, `bindings/python/` | as pontes juntas (D-021) |
| `src/transport/sock.hpp` + pedaços `#ifdef` | `src/platform/` (`socket`, `dynlib`, `random`, `signals`) | todo `#ifdef _WIN32` num lugar só |
| `packaging/windows/` | `packaging/{windows,python}/` | tudo que vira entrega |
| `docs/*.md` (18 arquivos soltos) | `docs/guia/` (quem usa: USO, CONECTAR, rede, cabo-direto, pendrive), `docs/dev/` (architecture, testing, FERRAMENTAS, hardware-matrix), `docs/projeto/` (PENDENCIAS, HISTORICO, DECISOES, VIABILIDADE), `docs/en/` | o leitor acha pelo papel dele |

### 2. Regras do Makefile (o "não esconder abstração com abstração")

1. **Um alvo = um comando**, com o nome `domínio-ação` (`link-up`, `win-package`, `gui-run`). A lógica mora no script ou no CMake; a receita
   do alvo tem **uma linha** (exceção: `check`, que encadeia as builds).
2. **Domínios fixos** e só eles: `build`, `test`, `check`, `run` (info, selftest, bench, spread, split, stability, modes), `link`, `win`, `gui`,
   `ml`, `llm`, `docs`, `ci`, `pkg`. Alvo novo fora deles pede uma decisão.
3. **Script só se tiver lógica de verdade** (mais de ~10 linhas ou ramificação). Comando simples fica como **uma linha no Makefile**; nada de
   script que só chama outro script.
4. **Teto:** se um domínio passar de 8 alvos, ele vira **um** alvo com subcomando (`make link ARGS=...` já é assim) antes de crescer mais.
5. O `make help` continua sendo a fonte de verdade (teste `make_help_lists_targets`).

### 3. Documentos

- `PENDENCIAS.md` ganha no topo **"Agora"** (no máximo 7 itens, a etapa atual) e **"Próximas etapas"** (uma linha cada); o resto vira
  **"Fila"** por área. Item feito sai na hora (regra que já existe).
- `DECISOES.md` e `HISTORICO.md` ganham um **índice** no topo (uma linha por entrada); o texto não muda. Ao passar de ~2 000 linhas, o mais antigo
  vai para um arquivo por ano (`HISTORICO-2026.md`).
- Um **`ROADMAP.md`** curto (uma tela): as etapas (Linux ✅ → Windows cliente → interface → aplicações de IA → Windows servidor → WSL/macOS), o estado
  de cada uma e o critério de pronto. É o mapa para o dono e para o agente não se perderem.

### 4. Regras de trabalho do agente (vão para o `CLAUDE.md`)

- **Começo de sessão:** ler o "Agora" de `PENDENCIAS.md` e o `ROADMAP.md`; dizer em uma linha qual item vai fazer.
- **Ciclo de uma etapa** (sempre o mesmo): decisão (se for nova) → código → teste que falha sem a mudança (mutação conferida) → `make check` →
  documento (`HISTORICO`, `PENDENCIAS`, `FERRAMENTAS` pt+en se mudou comando) → **commit de um assunto só**. Pedido de "N etapas" = N ciclos completos,
  não N começos.
- **Fim de cada resposta longa:** o que foi feito (com commit), o que **não** foi conferido, e o próximo passo; os comandos para o dono vêm prontos para
  o shell dele (zsh), cada um gravando em `experiments/<rodada>/` para o agente ler depois.
- **Hardware:** o que exige o dono (sudo, cabo, Windows) é escrito como comando + desfazer; o agente nunca dá por testado o que rodou só no Wine ou no
  lavapipe.

- **Custo:** mover pastas quebra links dos documentos e caminhos do CMake e dos testes; feito em commits pequenos com `make check` e `make docs`
  entre eles, cerca de meio dia de trabalho do agente. **Mudaria se** o dono preferir só as regras (2, 3 e 4) sem mover pastas.

## D-040 — Padrão das máquinas que emprestam placas: IP fixo e energia no desempenho máximo (2026-11-14, **decidido pelo dono**)

- **Decisão do dono:** "manter o padrão do IP fixo e do `high`, para garantir que a energia fique sempre no desempenho máximo, nos dois
  dispositivos e nos que entrarem no futuro".
- **Rede (padrão):** faixa `192.168.50.0/24` no cabo direto, **endereços fixos**: `.1` = a máquina que empresta (hoje o desktop), `.2` = a origem
  (o notebook, em Linux ou Windows), `.3` em diante = as próximas, na ordem em que entrarem (anotar em `hardware-matrix.md`). No alvo, gateway e DNS
  apontam para `.2`, para que a internet emprestada pelo notebook-Linux (modo compartilhado, D-019) continue funcionando; com o notebook no Windows
  não há internet pelo cabo, e não precisa.
- **Energia (padrão):** toda placa usada pelo RODA roda no **perfil de desempenho máximo** enquanto o RODA a usa. Motivo (fato, H-042): a RX 5700 no
  `auto` rendeu 146 GFLOP/s e no `high` 375 (2,6×), porque a carga do RODA vem em rajadas curtas que o modo automático não acompanha.
- **Como, por fabricante e sistema (só a primeira linha é fato medido; as outras são o caminho a conferir antes de prometer):**

  | Placa / sistema | Como pôr no máximo | Desfazer | Estado |
  |---|---|---|---|
  | AMD (`amdgpu`), Linux | `echo high > /sys/class/drm/cardN/device/power_dpm_force_performance_level` (root) | `echo auto` no mesmo arquivo | **medido** (H-042) |
  | NVIDIA, Linux | modo de energia do driver (PowerMizer "Prefer Maximum Performance" / `nvidia-smi`); num notebook depende também do perfil do sistema (`powerprofilesctl set performance`) | o perfil anterior | a conferir |
  | Intel integrada, Linux | perfil do sistema (`powerprofilesctl set performance`); a GPU não tem ajuste próprio comum | `powerprofilesctl set balanced` | a conferir |
  | Qualquer placa, Windows | plano de energia "Alto desempenho" (`powercfg`) e, na NVIDIA, "Preferir desempenho máximo" no painel | o plano anterior | a conferir |

- **Regras de execução (como D-019/D-020):** o programa **pergunta antes**, **mostra o desfazer**, e o que exige root/administrador no notebook do
  dono é **mostrado**, nunca executado. **Exceção autorizada por esta decisão:** no desktop **ao vivo** (sessão descartável, some no boot), o
  `link.sh alvo` pode usar `sudo` para o IP fixo e para o `high`, perguntando antes. Isso estende D-020; não vale para máquina instalada.
- **O RODA confere e avisa:** `roda info` (e o relatório do Windows) passa a dizer quando uma placa **não** está no máximo e qual comando resolve.
- **Custo aceito:** mais consumo e calor enquanto o RODA roda (o `stability` de 600 s ficou em 48 a 60 °C na RX 5700 no `auto`; no `high`, medir).

## D-041 — Regra de precedência: todo comando diz qual passo anterior falta e por quê (2026-11-14, **decidido pelo dono**)

- **Regra do dono:** "todos os comandos de build, de desenvolvimento, qualquer script que automatiza um processo: se não funcionar, por erro
  ou por ordem de execução, tem de avisar e especificar qual antecessor rodar primeiro e por quê", para não gerar dúvida em quem compila nem
  no próprio dono.
- **Como (contrato):** scripts escrevem `FALTA <o quê>: antes, <comando> (<por quê>)` (na tela e, quando há arquivo de saída, nele) e seguem com o
  que não depende do passo que falta; a CLI escreve em inglês (`roda: before this, ...`, `roda: hint: ...`). A biblioteca só explica a causa
  (`Status`, em inglês): quem conhece o `make` é a CLI e os scripts. No Makefile, antecessor barato vira dependência (o `quiet-build` já faz
  isso para `info`, `test`, `vk-validate`, `modes` etc.: rodar sem compilar antes simplesmente compila).
- **Conferido em 2026-11-14 (fato):** sem build, `make test`/`vk-validate`/`modes` compilam sozinhos; `link.sh`, `experiment.sh`, `llm.sh`,
  `winpkg.sh` já diziam o passo anterior. **Lacunas fechadas agora:** a CLI, com chave ausente (dizia só "No such file") e com servidor fora do
  ar (dizia só "no answer"), passou a dizer o que rodar antes (`tests/cli.cmake`, mutação conferida); o `make resumo` nasceu com a regra.
- **Pendente:** revisar um por um os outros scripts (`report`, `inventory`, `bundle`, `usb`, `reverse`, `preflight`, `vk-validate`, `docs`, `ci`)
  contra a frase-padrão e pôr um caso de teste para cada pré-requisito.
  **Nota de 2026-11-17 (fato):** esses scripts saíram em [H-053](HISTORICO.md#h-053) e [H-070](HISTORICO.md#h-070); `tools/mk` e os alvos do Makefile que chamam
  programa direto, em [H-071](HISTORICO.md#h-071). No Makefile a conferência é a função `need` (não é alvo: a regra de "um comando, receita de uma linha" continua valendo).

## D-042 — Geração de vídeo no ComfyUI (LTX): somar VRAM aceitando tempo maior; antes de construir, medir o gargalo e comparar com alternativas baratas (2026-11-15, **proposta**, pedido do dono)

- **Objetivo do dono:** usar modelos do ComfyUI (LTX, Wan; `.safetensors` e GGUF) com as placas e as máquinas juntas. No caso dele, o ganho
  esperado é **somar a VRAM** (RTX 4050 de 6 GB + RX 5700 de 8 GB) para rodar com mais qualidade; **tempo igual ou um pouco maior é aceito**. Cada
  usuário tem outro hardware e outra ligação (NVLink, cabo, Wi-Fi): o modo certo depende do caso (D-024: o planejador mede e recomenda).
- **Relato do dono (fato dito por ele, não medido aqui):** usa LTX "2.5" (nome e versão a conferir), sobretudo imagem para vídeo, também texto para vídeo.
  No ComfyUI o padrão é **0,9 megapixel**; ele usa **0,3 a 0,4** porque em 0,9 o ComfyUI chega a ~8 GB reservados e a placa tem 6 GB. Em 0,4 ou menos
  fica em ~3 a 4 GB de VRAM. A qualidade em 0,4 lhe parece "muito inferior". O que ele viu de mais pesado: o **codificador de texto**, que ele crê ser um
  Gemma de ~22B (nome, versão e tamanho **a conferir** no arquivo).
- **Premissas a testar (nenhuma está provada):**
  1. "Reservado" (cache do PyTorch) **não** é "necessário": 8 GB reservados podem ser mais do que o pico real. Medir `torch.cuda.max_memory_allocated`.
  2. O codificador de texto roda **uma vez por prompt**, antes da difusão, e produz embeddings pequenos (megabytes). Se for ele o que pesa, **separar por
     estágio** (rodar em RAM/CPU ou na outra máquina e descarregar) custa quase nada de rede e **não precisa dividir o modelo de difusão**.
  3. Se o modelo de difusão tem mais pesos do que 3 a 4 GB, o ComfyUI já está **trocando blocos com a RAM**; então o gargalo de hoje é RAM e vai-e-volta, e
     o tempo base já inclui essa troca. Precisa do tamanho do arquivo e da RAM da máquina (o notebook tem 8 GB, ver `CLAUDE.md`).
  4. Que 0,4 MP é a causa da qualidade baixa e que 0,9 MP ajudaria "o contexto" é **hipótese**; testar com a mesma semente, imagem e prompt em 0,4 e 0,9.
- **Alternativas baratas a medir antes de escrever código do RODA (D-013 pede comparar):** quantização do modelo de difusão (fp8/GGUF), decodificação do
  VAE em blocos (tiled), descarregar o codificador de texto, ampliar depois (o ecossistema LTX tem ampliador; **conferir na fonte**), e as opções de
  pouca VRAM do próprio ComfyUI. O RODA só entra se nenhuma bastar.
- **O que o RODA teria de ter (fato do estado atual):** o modo 3 por camadas existe só para llama.cpp (D-023). Para o ComfyUI faltam: convolução (incluindo 3D,
  no VAE de vídeo), atenção e as demais operações do grafo; ou outro caminho (`stable-diffusion.cpp` com Vulkan; suporte a LTX/Wan e a RPC são **hipóteses**).
  Também **não está provado** que a RX 5700 participa do PyTorch/ROCm (RDNA1 sem suporte oficial, a conferir na versão atual).
- **Critério de parada (proposto):** vira estudo e não produto se (a) o pico real de memória por placa não couber na soma útil (descontar ativações, VAE e
  sistema), ou (b) a geração passar de um limite de tempo que o dono escolher, ou (c) uma alternativa barata já resolver.
- **Primeiro passo (sem código do RODA):** o dono mede, no ComfyUI, em 0,4 e em 0,9 MP: tempo, pico alocado e reservado de VRAM, RAM usada, e o tamanho em
  disco de cada arquivo (modelo de difusão, codificador de texto, VAE). Com isso decide-se o modo.
- **Mudaria se:** a medição mostrar que o pico real em 0,9 MP cabe com o codificador fora da placa (então nada a construir para o dono), ou que o gargalo é a RAM.

### D-042, atualização de 2026-11-15 — planejador por papéis (C1) e fontes primárias (C6)

**Dado novo do dono (fato dito por ele):** o desktop tem **16 GB de RAM** (o notebook, 8 GB). Lembrete: o desktop roda em sessão ao vivo (D-010); parte da RAM
pode servir de disco da sessão (**inferência**, conferir com `free -m` ao vivo).

**Planejador por papéis (proposta; estende D-024 e D-038, caminho 4).** A cada ligação, qualquer que seja o meio (cabo, Wi-Fi), em quatro passos:

1. **Medir:** RAM livre e CPU de cada máquina, memória e velocidade de cada placa (`bench`), e a rede **daquela** ligação (etapa 0 de D-011).
   Nada é presumido por fabricante ou modelo (auditoria de D-023).
2. **Planejar:** um papel por máquina (por exemplo, codificador de texto na máquina com RAM e CPU sobrando; difusão nas placas), com estimativa de
   memória por placa e de tempo. Se não couber, dizer **qual limite barrou** (`unavailable` com o motivo; nunca um erro vira sucesso no caminho).
3. **Mostrar e perguntar:** o plano, o raciocínio e os comandos de sistema que exigem você. **Máquina instalada: o comando é mostrado, não executado**
   (D-019, D-040). Só o desktop ao vivo pode executar com `sudo`, e perguntando.
4. **Aplicar e conferir:** executar só o autorizado e medir de novo; se o plano não valeu, voltar ao modo local e dizer.

- **A decisão não vale de uma ligação para a outra:** muda a rede, muda o plano.
- **Pendente de decisão do dono:** até onde vai o "autoconfigurar" para energia (o pedido foi deixar todas as máquinas em desempenho máximo; as regras atuais só
  permitem **mostrar** o comando em máquina instalada). Os ganhos medidos do `high` são só da RX 5700 (H-042); NVIDIA, Intel e Windows estão "a conferir".
- **Conta de tamanho do codificador (inferência aritmética, a conferir no arquivo):** 12 bilhões de parâmetros ≈ 12 GB em 8 bits e ≈ 7 GB em 4 bits.
  Em 8 bits mal cabe nos 16 GB do desktop ao vivo; em 4 bits cabe com folga. Como o codificador roda uma vez por prompt, a CPU lenta pode ser aceitável (**medir**).

**Fontes primárias lidas hoje (C6), o que é fato, inferência e o que não deu para ler:**

- **`stable-diffusion.cpp` (leejet), documentação do repositório (fato, lida em 2026-11-15):** lista Wan2.1/2.2 e **LTX-2.3/LTX-2.5** como suportados (entradas de
  2026/05/17 para LTX-2.3 e 2026/08/20 para LTX-2.5), com pesos em `.safetensors` e GGUF; Vulkan está entre os backends; o doc `guides/rpc.md` diz que o RPC
  "permite descarregar componentes do modelo" para um servidor remoto, que os **arquivos do modelo ficam no cliente**, que o servidor RPC **não tem autenticação nem
  criptografia** ("só em redes locais confiáveis") e recomenda **mais de 1 Gbps**. `guides/backend.md`: `--backend te=cpu,vae=vulkan0,diffusion=vulkan0`
  coloca cada módulo num dispositivo; `diffusion=cuda0&cuda1` com `--split-mode layer` divide por camadas (suportado para `diffusion` e `te`); `--offload-to-cpu`,
  `--params-backend` (inclusive `disk`), `--max-vram`, `--vae-tiling` e `--temporal-tiling` existem. A página do LTX-2 traz uma lista "Not implemented" que cita o
  **ampliador temporal de latentes** (então "gerar baixo e ampliar" não vale por esse caminho; a lista dos outros ampliadores não foi lida).
- **Inferências, **não** confirmadas pelo doc:** que o Vulkan funciona para LTX/Wan (os exemplos não citam backend); que o "main backend" do RPC é o módulo de difusão;
  que, com os arquivos no cliente, os **pesos viajam até o servidor a cada execução** (se for, é a transferência de GB que o planejador precisa contar).
- **Segurança:** o RPC do `stable-diffusion.cpp` não autentica, igual ao do llama.cpp (D-023). Só em cabo direto, escutando no IP do cabo; **contraria a regra de
  D-009** (autenticar pares) para qualquer rede além do cabo, então "por enquanto não" para Wi-Fi.
- **ComfyUI-MultiGPU (fonte secundária: páginas espelho, não o README oficial; a conferir):** nós que levam o CLIP/codificador de texto para a CPU ou outra placa **da mesma
  máquina**, e o "DisTorch" que divide camadas entre dispositivos. Nada indica divisão **entre computadores** (**inferência**: opera por dispositivo dentro de um processo).
- **LTX (fonte secundária, uma só; a conferir no arquivo):** um resultado diz que o LTX-2.5 usa um **Gemma 4 de 12B ajustado**, e não de 22B como você lembrou; outros dizem que o
  LTX-2 usa Gemma 3 12B, que sem quantizar pede ~24 a 27 GB. Existe um nó da Lightricks que codifica o texto por uma **API externa** (o seu prompt sairia da máquina: não usar sem o dono querer).
  **Não consegui ler a página oficial do modelo** (`huggingface.co` e `docs.ltx.video` fora do que a rede desta sessão permite), então nome, parâmetros e tamanhos de arquivo continuam não conferidos.
- **RX 5700 no PyTorch/ROCm (fonte secundária, a conferir):** as fontes dizem que o gfx1010 **não** é suportado oficialmente; há compilações da comunidade, um contorno
  (`HSA_OVERRIDE_GFX_VERSION=10.3.0`) que funcionou em versões antigas e não nas novas, e um comentário de que pacotes do Debian 13 e do Ubuntu 23.10 em diante o habilitam. A página oficial de
  compatibilidade da AMD **não foi lida**. Consequência provável (**hipótese**): no ComfyUI, só a RTX 4050 usa o PyTorch com CUDA, e a RX 5700 só entra por Vulkan.
- **Risco de Vulkan (fonte secundária):** um relato do LocalAI mostra falha de memória na decodificação do VAE ("Requested buffer size exceeds device buffer size limit").
  Mesma família do limite que o RODA já trata em `kGemmMacsPerSubmit`; vale conferir o limite de alocação da RX 5700 e da RTX 4050 antes de prometer 0,9 MP.
- **O que isto muda no caminho:** o `stable-diffusion.cpp` passa de "hipótese" a **candidato concreto** para o modo de soma de VRAM (módulos em placas e máquinas diferentes) sem eu escrever
  convolução e atenção no RODA. **Nada disto foi rodado**: falta construí-lo com Vulkan, rodar o LTX nele numa placa, medir pico e tempo, e só então tentar o RPC.

### D-042, atualização de 2026-11-15 (2) — medição A1 do dono (ComfyUI, Windows) e correções às premissas

**Fato (config da captura de tela e log colado pelo dono; 5 s, 24 fps, 9:16, `prompt_enhance` desligado, fluxo de dois estágios com ampliador espacial x2):**
modelo de difusão `ltx-2.5-22b-distilled-transformer-comfy-int8-convrot` (**22B é o modelo de difusão**), codificador de texto `gemma4-12b-with-proj-ltx-2.5-comfy-int8-convrot`
(**Gemma 4 de 12B**, como a fonte secundária dizia), VAE de vídeo e de áudio em bf16, `ltx-2.5-latent-spatial-upscaler-x2-bf16`, modelo do melhorador de prompt `gemma4_e2b_it_int8_convrot`.
O ComfyUI usa **"dynamic VRAM loading"**: pesos "em fila" (staged) e transmitidos, não residentes. Tamanhos pelo log: difusão 20 484 MB, codificador 14 612 MB, VAE de vídeo 1 404 MB,
ampliador 949 MB, VAE de áudio 347 MB (**o "convrot" do nome não sei o que é; a conferir**).

| | 0,4 MP | 0,9 MP | razão |
|---|---:|---:|---:|
| estágio 1 (8 passos) | 110 s (13,81 s/it) | 123 s (15,47 s/it) | 1,12 |
| estágio 2 (3 passos) | 68 s (22,69 s/it) | 130 s (43,52 s/it) | 1,92 |
| fora das amostragens (carga, codificação, ampliação, decodificação; por diferença) | ~135 s | ~168 s | 1,24 |
| total ("Prompt executed") | 312,94 s | 421,30 s | 1,35 |

Nenhum dos dois deu OOM. **Não há no log o pico de VRAM nem a RAM usada** (faltam).

**Correções às premissas de D-042 e das mensagens anteriores:**
- O 22B **não** é o codificador. Os pesos int8 somam **~35 GB** (20,5 + 14,6) para placas de 6 e 8 GB.
- **A soma de VRAM (6 + 8 = 14 GB) não comporta nem o modelo de difusão sozinho (20,5 GB).** Mesmo dividido entre as duas placas, falta ~6,5 GB, que continuaria sendo transmitido. A premissa
  "somar VRAM basta" **não se sustenta com este arquivo** (a menos de quantização mais forte, a testar).
- A conta de D-042 (1) para o codificador em 8 bits (~12 GB) estava abaixo do real: **14,6 GB**. No desktop ao vivo com 16 GB de RAM isso não cabe com folga; teria de ser 4 bits (a conferir).
- O estágio 1 quase não muda de tempo com o tamanho (1,12×), enquanto o estágio 2 sim (1,92×). **Hipótese:** no estágio 1 o tempo é dominado por mover pesos (disco/RAM para a placa), não pelo cálculo;
  no estágio 2 o cálculo passa a pesar. **Teste:** ver a utilização da GPU, a leitura de disco e a RAM durante os passos.
- Os 5 s do teste **não reproduzem o caso que dava OOM** (o dono gera 30 a 31 s, 6× mais quadros). Como o número de tokens cresce com os quadros, **não se pode extrapolar** daqui o pico de memória nem o tempo.
- Mais de 40% do tempo total (~135 s e ~168 s) está **fora** das amostragens. Uma segunda execução idêntica (modelos e prompt em cache) separaria carga e codificação do resto.
- Se o 0,9 MP custa só ~35% a mais em 5 s, a qualidade maior pode ser mais barata do que se temia: **só vale para 5 s**; a qualidade em si (A5) ainda não foi comparada.
- **Máquina do teste A1 (fato dito pelo dono):** o notebook, RTX 4050 (6 GB), **8 GB de RAM**, SSD NVMe na placa-mãe (modelo e velocidade **não informados**). Com ~35 GB de pesos int8, nada cabe na RAM: os pesos
  fora da placa passam pelo disco a cada passo.
- **Hipótese (não medida, premissas frágeis):** ~15 GB não residentes por passo em 13,8 s dão ~1 a 1,5 GB/s efetivos, compatível com um NVMe de notebook em acesso picado; então o estágio 1 seria limitado
  pelo caminho disco, RAM e placa. **Previsão que a derruba:** GPU perto de 100% durante o estágio 1 e disco ocioso. **Previsão que a reforça:** disco de leitura alta sustentada com a GPU ociosa, e s/it do estágio 1
  caindo junto com os bytes movidos num arquivo menor. **Consequência se confirmar:** o ganho do RODA seria reduzir bytes movidos por passo (pesos residentes entre as máquinas, quantização mais forte), e o tempo poderia
  **cair**, não apenas ficar igual; o preço seria a qualidade da quantização, a comparar.

## D-043 — Backend Vulkan no Windows: loader aberto só de `System32`, camada de plataforma em `vk_dynlib.hpp` (2026-11-16, pedido do dono; D-036, passo 2)

- **Pedido do dono:** usar o executável no Windows do notebook (RTX 4050 local) e, pelo cabo, o desktop ao vivo (RX 5700), para gerenciar as duas máquinas.
- **O que mudou (fato):** o `#error` do `vulkan_backend.cpp` fora do Linux saiu. `backends/vulkan/vk_dynlib.hpp` (novo, interno) abre o loader: `dlopen` no Linux,
  `LoadLibrary` no Windows. O `#ifdef _WIN32` do backend mora só ali. `CMakeLists.txt` ganhou `RODA_VULKAN_HEADERS` (pasta com `vulkan/vulkan.h`, para compilação cruzada,
  onde `/usr/include` é do Linux e não vale).
- **Decisão de segurança:** com o nome padrão, a DLL é procurada **só em `System32`** (`LOAD_LIBRARY_SEARCH_SYSTEM32`); sem isso, uma `vulkan-1.dll` plantada ao lado do
  `roda.exe` seria carregada e executada. Com `RODA_VULKAN_LIBRARY` o caminho é do usuário, aberto como foi dado.
- **Conferido (fato):** o `roda.exe` com Vulkan compila com MinGW-w64 GCC 13.2 (`-Wall -Wextra -Werror` no teste) e o Linux continua passando o `ctest` inteiro (103 testes, 4 pulados
  por falta de framework/shader). O teste `tools_win_vulkan` (pula com 77 sem MinGW) **falha** com o `#error` de volta e **falha** sem a restrição a `System32` (mutações conferidas).
- **NÃO conferido:** a execução. Sem Windows, sem GPU e sem Wine neste ambiente: não se sabe se `vulkan-1.dll` abre, se a RTX 4050 aparece, nem se a RX 5700 remota continua certa
  depois da mudança no cliente. **"Compila" ≠ "funciona no Windows"; a primeira execução real é do dono** (`roda-check.cmd` grava um relatório só de leitura).
- **Ainda não feito:** `tools/winpkg.sh` continua compilando com `-DRODA_WITH_VULKAN=OFF`; o pacote com Vulkan precisa de uma opção para a pasta dos cabeçalhos (pendência).

### D-042, atualização de 2026-11-16 — o planejador por papéis, primeira fatia: memória e bytes movidos (`roda plan`)

- **O que foi feito (fato):** `include/roda/plan.hpp` e `src/scheduler/plan.cpp`: `plan_placement` é uma função **pura** (a regra que a D-024 pedia no núcleo): recebe dispositivos e estágios (`once` ou `loop`) e devolve onde cada
  estágio roda, se cabe, quantos bytes ficam residentes e quantos são trazidos de novo a **cada execução**, as passagens pela rede e avisos. `roda plan --stage ...` (`make plan`) a usa com os dispositivos do registro, locais e `--remote`.
- **Por que assim:** o caso medido pelo dono (H-049) não é "falta VRAM": pesos de ~35 GB passam por 6 e 8 GB de VRAM e 8 GB de RAM; o que importa é **quanto se move a cada passo**. O plano diz isso em vez de fingir que coube.
- **Regras e limites (declarados no contrato):** placa antes de CPU; local antes de remoto (sem rede nem cópia do modelo); estágios `once` não disputam memória com os `loop`; o que não cabe vai à placa de maior sobra com a conta do transmitido.
  **Não estima tempo de cálculo** (pede os FLOPs do modelo), **não divide um estágio** entre dispositivos (o corte por camadas, modo 3 de D-023, não existe aqui) e **não copia modelos**: avisa que o arquivo tem de estar na máquina remota.
- **Conferido:** `test_plan` (o cenário de H-049 com os tamanhos do log, o codificador quantizado indo para a RAM do desktop, disputa de memória, estágio `once` que descarrega, placa antes de CPU, entradas inválidas) com 9 mutações que o derrubam
  (duas das minhas primeiras mutações não derrubavam por defeito **da mutação**: uma não compilava e outra mudava algo sem efeito; refeitas) e 4 mutações na CLI (`cli_cases`).
- **Escolha que o teste mostrou ser minha e discutível:** com o codificador de 14,6 GB, o plano escolhe a RX 5700 remota (a de maior sobra) e diz que ~8,4 GB são transmitidos; **isso não foi medido** nem comparado com rodar na CPU.
- **Não conferido:** `roda plan` nas máquinas do dono (aqui só CPU e lavapipe); a **velocidade** de cada dispositivo (hoje só a memória decide; o `bench` ainda não alimenta o plano); a banda real do cabo (`--link-mib-s` é dado à mão).
- **Falta:** alimentar o plano com a velocidade medida e a banda medida; "aplicar" (levar o estágio à máquina escolhida, incluindo a cópia do modelo com soma conferida); o corte por camadas.

### D-022, atualização de 2026-11-16 — reconexão da sessão remota com recuo (`--reconnect-s`), sem retomar buffers

- **O que foi feito (fato):** `RemoteConfig::reconnect_window_ms` (0 = nunca, o padrão e o comportamento do cabo; até 1 h). Com janela, depois de uma queda a **próxima operação** tenta reconectar com recuo (250 ms dobrando até 4 s) por até a janela contada da queda; se
  consegue, a sessão ganha uma **geração** nova. Janela vencida é definitivo (só um `probe` novo traz o dispositivo). `roda --reconnect-s S` e `REMOTE_RECONNECT_S` (só com `--remote`). Sem mudança de protocolo (`kProtocolVersion` igual): o aperto de mão com a prova HMAC é o mesmo de sempre.
- **O que **não** se retoma (decisão de projeto, não limite de pressa):** o servidor solta os buffers de uma conexão quando ela cai, então os handles velhos não existem mais. Cada `RemoteBuffer` guarda a geração em que nasceu; usá-lo depois de uma reconexão devolve
  `device_lost` ("created before a reconnect") **sem mandar o pedido**, nunca dado velho nem handle alheio. A operação que viu a queda **falha** (não se sabe se o servidor a executou). A liberação de buffer **não** espera nem reconecta (um destrutor não segura a janela).
- **Conferido:** `test_transport` (`test_reconnect_window`, `test_reconnect_window_expires`): servidor derrubado e religado na mesma porta, reconexão na operação seguinte, buffer velho recusado sem o servidor ver o pedido, sem janela nada reconecta, janela vencida não tenta mais e a liberação de buffer é imediata;
  **sete mutações do comportamento derrubam o teste**, mais duas lacunas que eu achei por mutações que sobreviviam (a semântica de "janela vencida é definitiva" e a liberação sem reconectar não estavam cobertas) e um limite de tempo que eu tinha errado (0,9 da janela; o certo é abaixo do primeiro recuo). O `transport` passou 20 de 20 rodadas numa CPU disputada.
- **NÃO feito (continua em aberto):** o **runtime** ainda trata `device_lost` como definitivo (`kills_device`, D-008): um dispositivo que cai deixa o runtime e as tarefas dele vão para outro, mesmo que a sessão reconecte depois. O estado "suspenso" do runtime (o dispositivo volta e recebe trabalho de novo) é um desenho à parte, com concorrência. Quem usa o dispositivo
  direto (a biblioteca, o Python) já pode reconectar; o runtime não. **Não foi testado em Wi-Fi de verdade**: só em loopback, com o servidor derrubado e religado.

### D-042, atualização de 2026-11-16 (2) — o planejador usa velocidade e banda medidas (`roda plan --measure`)

- **O que foi feito (fato):** `PlanDevice` ganhou `gflops` (GEMM float32 1024³) e `h2d_bytes_per_s` (escrever da RAM no dispositivo); `StagePlacement` ganhou `streamed_seconds_per_run`. Entre placas locais que cabem, o plano prefere a **mais rápida medida**
  (só quando as duas têm medida); para o que não cabe, diz o tempo **só de mover os pesos** (bytes transmitidos ÷ banda medida). A banda de escrita de um dispositivo **remoto** é a da rede e vale como `--link-mib-s` se este não foi dado.
- **Limites que o próprio código declara e que importam para o caso do dono (H-049):** a banda medida é **RAM → dispositivo**, **não o disco**; com ~35 GB de pesos e 8 GB de RAM o que limita é o disco e o plano **subestima**. Para um dispositivo **remoto** o custo de trazer pesos é o do disco e da RAM
  **da outra máquina**, que esta medição não vê: o tempo fica "desconhecido". E o tempo de **cálculo** continua fora (pede os FLOPs do modelo).
- **Conferido:** `test_plan` (desempate por velocidade com e sem medida; tempo só em local, só com banda medida, 0 quando cabe) e `cli_cases` (forma da saída e a ressalva do disco); **10 mutações** derrubam os testes. Rodado aqui (CPU e lavapipe: 2,6 GFLOP/s, ~5,9 GB/s de escrita, que é a RAM).
- **Não conferido:** nas máquinas do dono (RTX 4050, RX 5700, o cabo); o GEMM de 1024³ pode ser pouco para uma placa rápida medir bem (ruído); a banda do enlace via escrita num remoto inclui a sobrecarga do protocolo.
- **Falta (e é o que decide se o plano reproduz o seu caso):** medir a **leitura do disco** (e a banda disco → RAM) e usar no plano; a banda **do remoto** vista de lá (um pedido novo no protocolo, com tipo novo em `MsgType`, limite e caso hostil); "aplicar".

### D-042, atualização de 2026-11-16 (3) — o disco entra no plano (`--disk-path`, `--disk-mib-s`)

- **Por quê:** a medida de H-057 era RAM → dispositivo. No caso de H-049 (8 GB de RAM, ~35 GB de pesos) os pesos vêm do **disco**, que limita mais; sem medi-lo o plano subestimava.
- **O que foi feito (fato):** `include/roda/disk.hpp` + `src/memory/disk.cpp` (`measure_disk_read`): até 3 janelas de até 128 MiB, **sem sobreposição** (cada uma na sua fatia do arquivo), `posix_fadvise(DONTNEED)` antes de cada uma, `pread`, mediana. `plan_placement` ganhou `disk_bytes_per_s`: se os pesos de um estágio passam da RAM desta
  máquina (o maior orçamento entre os dispositivos de CPU **locais**), `StagePlacement::from_disk` é verdadeiro e a banda do tempo é o **menor** entre a do disco e a de escrita no dispositivo; sem o disco dado, o tempo é um **piso**, e a saída diz isso. `roda plan --disk-path ARQUIVO` mede; `--disk-mib-s N` dá à mão e ganha.
- **O que é suposição:** "a RAM da máquina" é o **orçamento** do dispositivo de CPU (`kCpuBudgetFraction` = 50% da RAM), não a RAM livre real nem o cache do sistema; um modelo que cabe no cache mas passa do orçamento seria tratado como vindo do disco (**conservador**).
- **Limites (ditos no contrato e na saída):** `posix_fadvise` é **melhor esforço** (outro processo com o arquivo mapeado, ou um sistema de arquivos que ignora a dica, deixam o número **otimista**); **Windows** devolve `not_supported` (precisaria de leitura sem cache) e só aceita `--disk-mib-s`; para dispositivo **remoto** o disco é o da outra máquina, que daqui não se mede.
- **Conferido:** `test_disk` (arquivo pequeno, janelas sem sobreposição com 300 MiB = 3 × 100 MiB, teto de 3 janelas num arquivo de 1 GiB, erros com o código certo) e `test_plan` (disco como limite, escrita como limite, piso sem disco, pesos que cabem na RAM não usam o disco, só a RAM **local** conta); `cli_cases` (4 formas de entrada). **10 mutações derrubam os testes**; uma sobreviveu (a RAM remota
  contando como local) e mostrou uma lacuna do teste, fechada. `disk.cpp` e `plan.cpp` compilam com MinGW (o ramo do Windows, só sintaxe).
- **Não conferido:** num disco de verdade do dono (aqui: o do contêiner, ~2,4 GB/s, que pode ser cache de host); se o `posix_fadvise` derrubou mesmo o cache aqui (não há como o teste saber); Windows.

### D-040, atualização de 2026-11-16 — o `alvo desfazer` devolve o nível de energia de antes

- **Antes:** o `desfazer` punha `auto` sempre. **Agora (fato, em simulação):** o `alvo` guarda o nível que cada placa AMD tinha (só o primeiro vence: rodar de novo não apaga o original) e o `desfazer` o devolve; sem nível guardado, vale `auto` (o padrão desta decisão).
- **Segurança:** o arquivo de estado (`$XDG_RUNTIME_DIR/roda-alvo-power.state` ou `/tmp`, modo 600) alimenta um `sudo tee`, então é tratado como **entrada não confiável**: só vale se for arquivo comum, **do próprio usuário** e **não link simbólico**; o nível tem de estar na lista fechada do `amdgpu`; e só se escreve nas placas AMD que o sistema lista na hora (um caminho que esteja só no arquivo de estado nunca é escrito).
- **Conferido:** `tools_link_alvo` (nível anterior diferente de `auto` volta; o primeiro vence; já no nível guardado não escreve; estado envenenado, link simbólico e, como root, estado de outro dono são ignorados) com **oito mutações** derrubando o caso; dois mutantes sobreviveram a princípio e mostraram lacunas do teste (escrita desnecessária; dono do arquivo), fechadas. O caso do dono do arquivo só roda como root (o `chown` pede privilégio): sem root, é pulado.
- **Não conferido:** no desktop real; `XDG_RUNTIME_DIR` na sessão ao vivo (cai em `/tmp` se não existir).

### D-022, atualização de 2026-11-16 (2) — o runtime suspende o dispositivo que cai e o espera (D-008 estendida)

- **O que foi feito (fato):** `Device::recoverable()` e `Device::try_recover()` (padrão: não recuperável); o dispositivo **remoto** é recuperável quando a sessão tem janela de reconexão (`try_recover` é um `ping`, que reconecta com recuo). No runtime, `device_lost`/`timeout` de um dispositivo recuperável o **suspende** (`DeviceMetrics::suspended`) em vez de o tirar de vez:
  a thread dele chama `try_recover` sem a trava; a tarefa que viu a queda **falha** como sempre (e pode ser refeita em outro, `tried`); as que já estavam na fila dele, as submetidas durante a queda para ele e as da fila compartilhada que só ele poderia rodar **esperam**; os outros dispositivos seguem trabalhando.
  Voltou: `healthy` e `recoveries`. Não voltou (a janela acabou): sai do runtime como em D-008 e o que esperava falha (`device_lost`; as compartilhadas, `unavailable`). Não recuperável: nada muda. C: `roda_set_reconnect`; Python: `Context(reconnect_s=N)`.
- **O que **não** volta (decisão da D-022 (1), mantida):** buffers, tensores e modelos residentes que viviam só no servidor; usá-los dá `device_lost` ("created before a reconnect"). O `ResidentModel` e os tensores **precisam ser recriados** pelo chamador; o runtime não os recria.
- **Risco declarado:** a thread do dispositivo fica bloqueada em `try_recover` até a janela (até 1 h) e `~Runtime()` espera as tarefas (`wait_idle`): um runtime com um dispositivo suspenso só fecha quando ele volta ou a janela acaba.
- **Conferido:** `test_runtime` (5 casos: volta e roda o que esperava, outros dispositivos não travam, a tarefa **já na fila** espera, não volta e o que esperava falha, não recuperável sai na hora) com **9 mutações** derrubando o teste; `test_transport` (servidor de verdade derrubado e religado: suspende, espera, recupera e trabalha; `recoverable()` só com janela) com 3 mutações; `test_capi` e `python_test` (faixa da janela). Lacunas **minhas** achadas por mutantes que sobreviveram: a tarefa já na fila (o teste só submetia depois da queda) e `recoverable()` sem janela. Estável em 24 de 24 rodadas numa CPU disputada.
- **Não conferido:** Wi-Fi de verdade (só loopback); o `matmul` e o Python **na prática** com uma queda no meio de uma conta longa (só a faixa do argumento e o runtime sob teste); a reconexão de vários servidores ao mesmo tempo.

## D-044 — "Aplicar" o plano: enviar arquivos de modelo ao servidor com soma conferida e medir banda e disco **lá** (2026-11-16, pedido do dono)

- **Pedido do dono:** "aplicar" o planejador de D-042: levar o estágio à máquina escolhida, com a cópia do modelo e a soma conferida, e enxergar a banda e o disco do remoto **vistos de lá**.
- **O que foi feito (fato):** `kProtocolVersion` **5 → 6** com seis `MsgType` novos: `measure_device = 36` (o servidor mede o dispositivo dele: GEMM e escrita da RAM **dele**), `model_put_begin = 38`, `model_put_chunk = 40`, `model_put_end = 42` (soma SHA-256 no fim: uma passada pelo arquivo),
  `model_put_abort = 46` e `model_disk_read = 44` (o servidor mede a leitura do disco **dele** num arquivo da pasta de modelos). Cliente: `remote_measure_device`, `remote_disk_read`, `remote_put_model` (`include/roda/remote.hpp`). CLI: `roda model-put`, `roda serve --model-dir/--max-model-gib`,
  `roda plan --remote-model` e `--measure` (agora a banda de um remoto é a **medida lá**, e a escrita pela rede vira o `link`). `make model-put`, `make serve MODEL_DIR=`. A medição de dispositivo saiu da CLI para o núcleo (`include/roda/measure.hpp`), porque o servidor também a usa.
- **Planejador:** `PlanDevice::disk_bytes_per_s` (disco da máquina do dispositivo) e RAM **por lado** (local/remoto): os pesos de um estágio vêm do disco se passam da RAM **da máquina do dispositivo onde ele ficou**; para um remoto, o tempo de trazer pesos passa a ser calculado (banda medida lá) em vez de "desconhecido".
  O aviso "o arquivo do modelo tem de estar lá" agora aponta o comando: `roda model-put`.
- **Segurança (regra de D-009; é a primeira operação que grava no disco do servidor):** **desligada por padrão** (`--model-dir`); só na pasta dada; nome validado por **uma** função compartilhada (`transport::valid_model_name`); tamanho limitado e conferido **antes** de abrir o arquivo; espaço livre exigido (tamanho + 256 MiB); um envio por conexão e **só em sequência**
  (offset = bytes já recebidos); temporário `O_EXCL|O_NOFOLLOW`, modo 0600, **apagado** em toda falha, no cancelamento e na queda da conexão; só **publica** (rename atômico) com tamanho e soma certos; a leitura para medir usa `O_NOFOLLOW`. Leitura por `ByteReader` exigindo `done()` (nome com limite antes de alocar).
  Valores numéricos vindos do servidor (`measure_device`, `model_disk_read`) são conferidos no cliente (finitos e ≥ 0).
- **Conferido:** `test_transport` com os casos hostis (sem `--model-dir`; 9 nomes inválidos; tamanho 0, acima do limite e 2^62; begin truncado e com bytes a mais; pedaço sem begin, com buraco, repetido, além do tamanho e vazio; segundo begin; fim com bytes faltando; soma errada; abort; queda da conexão no meio; link simbólico; `measure_device` com índice fora e bytes a mais; opções inválidas do servidor)
  e o caminho feliz (3 pedaços, conteúdo idêntico, 0600, sem temporário, substituição) e o cliente de ponta a ponta (1,5 MiB em dezenas de pedaços, andamento monótono, erros e **a sessão continua útil**); `tools_model_put_e2e` com **dois processos de verdade** (`roda serve --model-dir` e `roda model-put`/`plan --remote-model`, byte a byte, 0600, servidor sem `--model-dir` recusa com o passo anterior); `test_plan` (RAM e disco por máquina).
  **17 mutações do protocolo/servidor, 5 da CLI e 7 do planejador derrubam os testes.** Mutantes inválidos meus (não compilavam, ou o padrão não casava) e dois que sobreviveram a princípio mostraram lacunas dos testes, fechadas.
- **NÃO coberto por teste:** a conferência de **espaço livre** (`statvfs`) e o `O_EXCL`/`O_NOFOLLOW` do **temporário**; a conferência numérica do cliente (`sane`: um servidor hostil que devolve NaN); o servidor **no Windows** (não existe, D-036); **cota total** da pasta (falta: um cliente autenticado pode encher o disco com vários arquivos); **retomada** de envio interrompido; arquivos em claro (a soma dá integridade, não sigilo).
- **Não conferido:** em rede de verdade e nas suas máquinas (só dois processos em loopback); arquivos de dezenas de GB (o maior testado foi 40 MiB no fumaça e 1,5 MiB nos testes); que o desktop ao vivo tenha disco para o modelo (a sessão ao vivo usa RAM como disco: a pasta de modelos tem de estar num disco de verdade).
- **Mudaria se:** a cota total for exigida antes de qualquer uso fora do cabo direto.

## D-045 — Corte por camadas: o modo 3 como biblioteca (`LayeredModel`, `plan_layer_split`, `roda layers`) (2026-11-16, pedido do dono)

- **Pedido do dono:** um modelo maior que uma placa, dividido por camadas entre os dispositivos (o "modo 3 próprio do RODA"; até aqui só o llama.cpp via RPC fazia isso, D-023).
- **O que foi feito (fato):** `include/roda/layered.hpp` + `src/linalg/layered.cpp`. `plan_layer_split` é uma função **pura**: ordena os dispositivos do mais rápido ao mais lento (velocidade dada; sem ela, a ordem dada) e enche cada um, em ordem de camada, até a memória dele acabar (pesos, vieses e as ativações de um micro-lote;
  respeita o maior buffer do dispositivo); se tudo cabe no primeiro, **só ele** é usado (regra 2 de D-024); um dispositivo que não comporta nem a próxima camada é pulado e **nunca revisitado**; camada que não cabe em nenhum dá `out_of_memory` dizendo qual e quanto falta.
  `LayeredModel::create/forward`: cada trecho num dispositivo, **uma thread por estágio**, o lote cortado em **micro-lotes** que fluem em pipeline (o estágio *k* trabalha no micro-lote *i* enquanto o *k−1* faz o *i+1*); qualquer falha de um estágio acorda e encerra os outros e o `forward` devolve o erro do **primeiro**.
  `roda layers` (`make layers`) gera um MLP aleatório, corta, roda e confere com uma **referência independente no host**.
- **Defeito de desenho achado pelo teste (corrigido):** com `micro_batches` pequeno, o micro-lote passava das linhas que a colocação assumiu e estourava a memória reservada. Agora o `forward` **nunca** usa menos que `ceil(m / micro_rows)` micro-lotes.
- **Diferença para o modo 2 (`ResidentModel`, D-035):** lá cada dispositivo guarda o modelo inteiro e recebe uma fatia do lote (a **velocidade** soma); aqui cada um guarda um trecho (a **memória** soma) e o lote atravessa todos (o ganho de velocidade vem só do pipeline).
- **Conferido:** `test_layered` — colocação pura (cabe num só, enche o mais rápido, velocidade desconhecida por último, ativações contam, maior buffer, pular sem revisitar, camada grande demais, entradas inválidas) e execução com **dois dispositivos de CPU** de registros diferentes e memória limitada (`limit_memory_budget`) de modo que **nenhum cabe o modelo sozinho**, contra um **oráculo independente**
  em vários tamanhos de lote e de micro-lote, `uploads`, `release` devolvendo a memória, argumentos inválidos, modelo movido, e **três casos de falha sem travar** (inclusive o de um estágio do meio falhar depois de trabalho de milissegundos com o seguinte já esperando); `cli_cases` (largura, faixas, forma, referência estragada acusada, não cabe sai 1).
  **26 mutações** do corte e do pipeline derrubam os testes; **a mais difícil (a falha que não acorda quem espera) sobreviveu a três versões do meu teste** — cada uma tinha um motivo que a escondia (o estágio que espera chegava depois da falha; as notificações normais do estágio 0 o acordavam por acaso; o `micro_batches` automático não dava um micro-lote só) — e só morreu (travando 3 de 3) com o cenário final.
- **NÃO coberto por teste:** o erro do `forward` na **CLI** (exige um dispositivo que falha no meio); dispositivos **remotos** no corte (só CPU local nos testes; o mesmo código serve a `remote:N`, não conferido); desempenho (o pipeline ganhar tempo sobre um dispositivo só **não foi medido**: aqui os dois "dispositivos" são CPU e o llvmpipe, que disputam as mesmas CPUs).
- **Limites (ditos no contrato):** só float32 e camadas densas; **não refaz o corte se um dispositivo cai no meio** (e o runtime suspenso de D-022 **não** é usado aqui: o `LayeredModel` fala direto com os dispositivos); o micro-lote não é escolhido pela rede; uma thread por estágio, então um modelo não atende dois `forward` ao mesmo tempo; sem API em C nem Python.
- **Mudaria se:** a medição em máquinas reais mostrar que o pipeline não paga o custo de levar a ativação pela rede (então o corte só vale quando o modelo **não cabe**, que é o caso que ele existe para resolver).

## D-046 — Corte por camadas: API em C e Python, e refazer o corte quando um dispositivo cai no meio (2026-11-16, pedido do dono)

- **Pedido do dono:** as duas pendências de D-045: o `LayeredModel` não tinha API em C nem em Python, e o corte não era refeito se um dispositivo caía no meio do `forward`.
- **Refazer o corte (fato, `src/linalg/layered.cpp`):** se um estágio falha com `device_lost` ou `timeout` (o mesmo critério do runtime, D-022), o `forward` decide: um dispositivo que se declara `recoverable()` e responde a `try_recover()` **voltou sem os buffers de antes**, então o corte fica igual e os pesos sobem de novo
  (uma vez por dispositivo por `forward`); senão o dispositivo é **excluído deste modelo** e o corte é refeito com os candidatos que sobraram, pela mesma regra de D-045 (lendo a memória livre **de novo**, depois de soltar os pesos). O lote **recomeça do início**: a saída de uma passada interrompida é indefinida e não se aproveita nada dela.
  Se o resto não comporta o modelo, o `forward` devolve `device_lost` com a causa e o dispositivo perdido, o corte antigo continua valendo e nada fica excluído (a exclusão só é gravada junto com um corte novo que existe). Outros erros (`out_of_memory`, erro do driver) **não** refazem o corte: seriam outro problema, e refazer esconderia o defeito.
  Cada volta tira um dispositivo ou gasta a segunda chance de um, então o laço termina em no máximo 2 vezes o número de candidatos.
- **Por que excluir para sempre, e não tentar o dispositivo de novo:** voltar a usar um dispositivo que caiu exige decidir quando ele "voltou de verdade" e mexe no corte no meio de um uso; fica de fora. Quem quiser o dispositivo de volta cria um modelo novo. (Um dispositivo **recuperável** que volta durante o próprio `forward` fica, como acima.)
- **API em C (`roda_c.h`):** `roda_layered_create(ctx, camadas, n, opções)` (contexto **iniciado**; opções: `micro_rows`, `gpu_only`, `measure`, `only`), `roda_layered_forward`, `roda_layered_stage_count`/`roda_layered_stage_info`, `roda_layered_uploads`, `roda_layered_replacements`, `roda_layered_destroy`.
  As mesmas regras de posse de `roda_model` (órfão se o contexto morre antes). As camadas passam pela mesma conferência de `roda_model_create` (fatorada em `convert_layers`). **Python:** `Context.layered_model(camadas, micro_rows=, gpu_only=, measure=, only=)` devolve um `LayeredModel` com `forward`/`__call__`, `stages`, `uploads`, `replacements`, `close`.
  `roda_layered_forward` fica sob a trava do contexto, como as outras contas: não roda ao mesmo tempo que uma conta do runtime.
- **Conferido:** `test_layered` (casos novos, com o `FaultBackend` ganhando `dense` e a recuperação "diz que voltou mas continua falhando"): a queda do 2º trecho e a do 1º refazem o corte e batem com o oráculo, `timeout` refaz mas `out_of_memory` e `backend_error` não, sem espaço no resto dá `device_lost` sem excluir nada,
  dispositivo recuperável que volta / que não volta / que cai de novo no mesmo `forward`, e o corte que **cresce** (2 trechos viram 3); `test_transport` com um **servidor remoto de verdade** que cai (sem janela: o modelo passa ao `cpu:0` local; com janela e servidor de volta: fica no remoto e os pesos sobem de novo); `test_capi` (`test_layered_c`) e `python_layered`.
  **Mutações:** 14 no corte (todas derrubadas, menos duas que não dá para observar: ver abaixo), 3 sobre o servidor remoto, 9 na API em C, 2 no Python (uma sobreviveu: ver abaixo).
- **NÃO conferido / limites:** (a) refazer o corte com **placa de verdade** caindo, e por Wi-Fi: só o servidor em loopback e dispositivos falsos; (b) o teto de voltas (`2 * candidatos`) é uma salvaguarda que **não dá para alcançar** pela lógica (cada volta gasta uma chance finita): a mutação que o remove sobrevive e é esperada;
  (c) a regra "uma falha de refazer não grava a exclusão" é verdadeira por construção (a cópia só é gravada junto com o corte novo), mas **nenhum teste a distingue**: uma mutação que grava a exclusão sem corte sobrevive (para observá-la seria preciso um 4º dispositivo e uma segunda queda);
  (d) `measure` só muda a **ordem** dos dispositivos: um teste em Python/C não o distingue de `measure=0` (a ordem pela velocidade é testada em C++ com `speed` explícito); (e) `micro_batches` em C e Python é só repassado: nada o observa de fora; (f) o lote **recomeça** numa queda: um lote enorme perde o trabalho já feito;
  (g) um dispositivo excluído não volta ao modelo, mesmo que reapareça; (h) sem teste de desempenho do pipeline.

## D-047 — `model-put`: retomada do envio e cota total da pasta de modelos (protocolo 7) (2026-11-16, pedido do dono)

- **Pedido do dono:** as duas pendências de D-044 que o código resolve: um envio interrompido não recomeçava do zero e a pasta de modelos não tinha cota total. (Os arquivos continuam **em claro**: ver abaixo.)
- **Protocolo (fato):** `kProtocolVersion` **6 → 7**, tipo novo `model_put_resume = 48` (o número é do protocolo). O parcial agora tem **nome fixo**, `.part-<nome>` na pasta de modelos (antes era aleatório e sumia na queda). `model_put_resume(nome, tamanho)` abre o envio **continuando** o parcial do mesmo nome e devolve **quantos bytes ele tem e a soma SHA-256 deles**;
  sem parcial devolve 0. O próximo `model_put_chunk` começa nesse offset. `model_put_begin` continua existindo e **recomeça do zero** (apaga o parcial velho).
- **O que o servidor faz com um parcial (fato):** uma **queda de conexão deixa o parcial** (só `model_put_abort`, um `begin` novo, a soma final errada ou erro de escrita o apagam); no `resume` ele é **relido do disco** (para a soma e para o estado do SHA-256), e só vale se for **arquivo comum de tamanho até o prometido**: um link simbólico ou um parcial maior é descartado e o envio recomeça num arquivo novo
  (`O_EXCL`, `O_NOFOLLOW`, 0600). A soma final de `model_put_end` cobre o arquivo **todo**, incluindo o que veio de antes: **um parcial adulterado nunca é publicado**, só recusado (e apagado).
- **O que o cliente faz (fato):** `remote_put_model` retoma **por padrão** (`resume=false` e `roda model-put --no-resume` recomeçam): recebe o tamanho e a soma do servidor, calcula a soma do **mesmo começo do arquivo local** e só aproveita se batem; senão, recomeça. Erro de rede mantém o parcial; erro do lado do cliente (o arquivo local mudou durante a leitura) o cancela.
  A leitura do começo local custa uma passada pelos bytes já enviados (a retomada economiza **rede**, não leitura de disco).
- **Cota (fato):** `ServerOptions::max_model_total_bytes` / `roda serve --model-quota-gib Q` (0 = sem cota, o padrão; 1 a 16384): a soma dos **arquivos comuns** da pasta (publicados **e parciais**; links e diretórios não contam e não são seguidos) mais o tamanho do envio novo não pode passar da cota. O arquivo de mesmo nome que o envio vai **substituir** e o parcial do próprio nome **não contam**.
  Conferida **antes** de abrir ou criar qualquer arquivo (uma recusa não deixa rastro). A pasta é lida até **4096 entradas**; com mais que isso o envio é recusado.
- **Por que parciais ficam na pasta, com os riscos que isso traz:** sem eles não há retomada. Um cliente autenticado pode deixar parciais (um por nome); a **cota** os conta, mas **sem cota** eles se acumulam até o limite de cada arquivo e o espaço livre mínimo. Nenhum envio expira sozinho: quem administra o servidor apaga `.part-*` à mão, ou o cliente reenvia com `--no-resume`.
- **Conferido:** hostis no servidor (resume sem parcial, parcial que sobrevive à queda, retomada com soma e offsets, parcial adulterado, **maior** que o prometido, **link simbólico**, do tamanho exato, `begin` que apaga o parcial, malformados, nomes e tamanhos inválidos), cota (um byte acima, exatamente na cota, substituição, parcial de outro nome, parcial do próprio nome, link e diretório, pasta com entradas demais, opção fora da faixa),
  e o cliente de ponta a ponta (queda de verdade, parcial de **outro** arquivo, `resume=false`, parcial do tamanho todo, parcial maior que o arquivo local, sem parcial); `cli_cases`. **20 mutações** no servidor e no cliente: todas derrubadas (uma sobrevivente de `begin` que devolvia corpo virou uma checagem nova).
- **NÃO conferido / limites:** (a) os arquivos viajam **em claro**: **sigilo continua fora** (só cabo direto; antes de sair do cabo o item volta, regra do dono); (b) o `O_NOFOLLOW` do `open` da retomada e a conferência de espaço livre (`statvfs`) **não têm teste próprio** (o `lstat` antes já recusa o link; o espaço livre é difícil de provocar); (c) a corrida entre duas conexões do mesmo nome não foi testada (a segunda tende a falhar no `O_EXCL`);
  (d) parciais velhos não expiram; (e) Wi-Fi e hardware real: só loopback.

## D-048 — `roda apply`: executar o plano inteiro, e `model_stat` (protocolo 8) (2026-11-16, pedido do dono)

- **Pedido do dono:** "um comando que execute o plano inteiro" (hoje o `plan` diz onde e o `model-put` copia, em passos separados).
- **O que "executar" quer dizer aqui (decisão, não fato do mundo):** `roda apply --stage ... --model ESTÁGIO=ARQUIVO ...` faz **só o que o RODA sabe fazer sozinho**: (1) mede os dispositivos e planeja; (2) para cada `--model`, se o estágio caiu **num servidor**, leva o arquivo à pasta de modelos dele (soma SHA-256 conferida lá, envio cortado **retoma**, D-047) e, se o estágio ficou **aqui**, só confere que o arquivo existe;
  (3) planeja de novo, agora com o **disco do servidor medido de lá** (`remote_disk_read` no maior modelo que foi para o servidor), reaproveitando as medidas da primeira passada. **Ele não inicia o ComfyUI, o llama.cpp nem nenhum programa de inferência**: o RODA ainda não tem como falar com eles, então "executar" termina em "o modelo está na máquina do estágio e o plano final está impresso".
- **Protocolo:** `kProtocolVersion` **7 → 8**, tipo novo `model_stat = 50` (nome → existe u8 + tamanho u64; só metadados; `lstat`, então link simbólico, diretório e parcial **não contam**). `remote_model_stat` e `is_valid_model_name` na API. `apply` pula o envio se o servidor já tem um arquivo **de mesmo tamanho**.
- **Limite dito em voz alta:** tamanho igual **não prova** conteúdo igual. O `apply` imprime "the content was NOT compared" e tem `--force` (reenvia, sem retomar). Comparar a soma exigiria o servidor reler o arquivo todo a cada `apply` (dezenas de GB): fica como decisão do dono.
- **Outras mudanças:** `roda plan` e `roda apply` ganham `--local-mib N` (limita a memória dos dispositivos **locais** só no plano, para mostrar o que acontece numa máquina pequena; também é como o teste faz um estágio ir ao servidor, já que no contêiner as duas máquinas têm a mesma memória); `compute_plan`/`print_plan` saíram de `cmd_plan` (a mesma conta serve aos dois comandos).
  Os arquivos locais de **todos** os `--model` são conferidos **antes** de copiar qualquer um (um erro de digitação não deixa a metade copiada). `--dry-run` não envia nada.
- **Conferido:** `apply_e2e` com processos de verdade (dry-run sem envio; arquivo ruim sem cópia pela metade; modelo remoto chega byte a byte e o local fica; plano final com o disco do servidor; segundo `apply` pula dizendo que não comparou; `--force` reenvia; servidor sem `--model-dir` recusa com o passo anterior); `cli_cases`; hostis de `model_stat` (inexistente, link, diretório, parcial, nome inválido, sem nome, bytes a mais, servidor sem pasta); cliente. **12 mutações** (ver H-065).
- **NÃO conferido:** estágios que o plano coloca em **GPU** remota de verdade (aqui só CPU/lavapipe); modelos de dezenas de GB e Wi-Fi; mais de um servidor; um estágio com **vários** arquivos (um `--model` por estágio por enquanto: o `--model` repetido para o mesmo estágio envia os dois, mas o disco medido é o do maior); `--json` (o `apply` não tem).

## D-049 — Leitura de disco do planejador no Windows (sem o cache do sistema) (2026-11-16, pedido do dono)

- **Pedido do dono:** o `--disk-path` do planejador não existia no Windows (devolvia `not_supported`).
- **O que foi feito (fato):** o ramo de Windows de `measure_disk_read` (`src/memory/disk.cpp`) abre o arquivo com `CreateFileW` e `FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN`: o sistema **não** guarda o que lê (o equivalente do `posix_fadvise(DONTNEED)`, e mais forte: aqui o cache nem é usado). A leitura sem buffer **exige alinhamento**: o buffer vem de `VirtualAlloc` (páginas),
  e o deslocamento e o tamanho de cada leitura são múltiplos de 4096 bytes (múltiplo de setores de 512 e de 4096); a última janela lê curto e para no fim do arquivo. Mesmas janelas espalhadas e sem sobreposição do POSIX, mesma mediana. O caminho chega em UTF-8 e vira UTF-16. Com `no_follow`, abre o próprio link (`FILE_FLAG_OPEN_REPARSE_POINT`) e o recusa.
- **Conferido:** o caso `win_disk` (`tools_test.sh`): o ramo compila com MinGW-w64 sob `-Wall -Wextra -Wshadow -Wconversion -Werror`, o objeto usa `CreateFileW`, `ReadFile`, `VirtualAlloc` e `GetFileInformationByHandle` (não é o stub antigo) e o código pede `FILE_FLAG_NO_BUFFERING`; sem MinGW sai 77. **2 mutações** derrubadas (tirar a flag, trocar o `VirtualAlloc`); uma primeira versão do teste deixava a mutação da flag **sobreviver** (a palavra aparecia em comentários) e foi apertada.
- **NÃO conferido:** **nunca rodou, nem no Wine** (não há Wine neste contêiner, e Wine não é Windows). Não sei se o alinhamento de 4096 basta em todos os discos (setores lógicos maiores, volumes de rede, ReFS), nem o que acontece com arquivo comprimido/esparso/criptografado (BitLocker não muda a leitura, mas NTFS comprimido pode recusar `NO_BUFFERING`);
  um arquivo menor que 4096 bytes é lido com uma requisição de 4096 (leitura curta; não testado). O número pode sair diferente do POSIX por antivírus e drivers de filtro. **Não marque o Windows como medido** antes de o dono rodar (`docs/hardware-matrix.md`).

## D-050 — Energia das placas no `roda info`: NVIDIA, Intel e Windows, só leitura (2026-11-16, pedido do dono)

- **Pedido do dono:** a tabela de D-040 listava NVIDIA, Intel e Windows como "a conferir"; o `alvo` só mexia na AMD e o `roda info` não avisava de nada.
- **O que foi feito (fato):** `roda info` ganhou o bloco **Power** (e `"power"` no `--json`): para cada placa ou item, o que foi lido, se está no máximo (`yes`/`no`/`unknown`), o comando que sobe e o que desfaz (**mostrados, nunca executados**) e a **base** da conclusão. Fontes: sysfs da DRM (AMD: `power_dpm_force_performance_level`; Intel i915: `gt_max_freq_mhz` contra `gt_RP0_freq_mhz`), `nvidia-smi --query-gpu=...` (NVIDIA),
  `powerprofilesctl get` (perfil do sistema, Linux) e `powercfg /getactivescheme` (Windows, pelo **GUID**, não pelo nome: o nome muda com o idioma). A interpretação é a função pura `analyze_power` (`src/cli/power.cpp`); a leitura do sistema fica em `src/cli/power_probe.cpp`, o único arquivo da CLI com `_WIN32` (camada de plataforma, D-036).
- **Decisões de cuidado:** (1) **NVIDIA parada roda clock baixo de propósito** (P8): um clock baixo lido uma vez não prova que a placa está limitada, então só o **limite de potência abaixo do máximo da placa** vira "no"; o resto é `unknown`, com o aviso de que travar o clock (`nvidia-smi -lgc`) **não foi medido**.
  (2) Campos `[N/A]`, linhas de erro e linhas com número de campos errado **não inventam nada**. (3) `RODA_SYSFS_ROOT` aponta uma árvore falsa e então **nenhum programa é executado** (assim o teste não depende da máquina). (4) Programas de nome fixo, com prazo de 5 s no Linux; ver `SECURITY.md`.
- **"Conferir nas fontes": NÃO consegui.** Tentei ler a documentação do `nvidia-smi` e a do `powercfg` pela rede deste ambiente: as duas hospedagens estavam **fora dos domínios permitidos** (`docs.nvidia.com`, `learn.microsoft.com`). Os nomes de campos e opções do `nvidia-smi`, os GUIDs dos planos, `powercfg /setactive`, `powerprofilesctl` e os nomes do i915 vêm da **memória**, e cada linha do `info` diz isso na base.
- **"Medir": NÃO consegui.** Não há GPU NVIDIA, Intel nem Windows aqui. Só a AMD tem medida (H-042). **Nada foi automatizado:** o `link.sh alvo` continua só com a AMD.
- **Conferido:** `test_power` (a interpretação pura, com **entradas montadas** — formatos supostos, não colados de máquinas reais): AMD, Intel (cap menor, igual, texto que não é número), NVIDIA (parada, limite baixo, tolerância de 0,3 W, `[N/A]`, linha de erro, 6 campos, duas placas), perfil, Windows (GUID em inglês e em português com maiúsculas, Desempenho máximo, sem GUID, GUID curto), vendor desconhecido; `cli_cases` com uma árvore de sysfs falsa (AMD `auto` e `high`, Intel com teto, saída de vídeo que não é placa) em texto e em JSON.
  **14 mutações**: 11 derrubadas na hora; 3 sobreviveram: uma era **equivalente** (GUID de 35 caracteres: o `substr` já encurta e o teste de hexadecimal recusa), duas viraram casos novos (linha com 6 campos; saída de vídeo com arquivos de placa) e foram derrubadas. O teste da CLI também achou um **defeito meu** no caminho mostrado para a AMD (usava `card0/` em vez de `card0/device/`).
- **NÃO conferido:** qualquer saída **real** do `nvidia-smi`, do `powerprofilesctl`, do `powercfg` ou do i915/xe; o driver `xe` da Intel (caminhos diferentes: não lido); GPU AMD no Windows; se subir a energia ajuda o RODA na NVIDIA, na Intel e no Windows.

## D-052 — `roda-gui`: a interface gráfica de D-037, por enquanto só **sem janela** (2026-11-16, pedido do dono)

- **Pedido do dono:** o alvo `roda-gui` pendente desde D-037.
- **O que foi feito (fato):** alvo opcional `RODA_BUILD_GUI` (desligado por padrão) com o **Dear ImGui v1.91.9** de `.tools/imgui/` (`tools/gui.sh setup`: `git clone` do tag, **commit conferido** `97428e8a...`; **nota:** D-037 registrou a soma do **tarball**; o GitHub devolveu 403 ao baixar tarball neste ambiente, então a conferência passou a ser pelo commit do tag).
  `src/gui/`: `gui_model.*` (o estado e as ações, **sem desenhar**: lista de dispositivos, formulário de conexão, teste saxpy conferido), `gui_views.*` (as telas Connection, Devices e Cable e a linha de mensagem, em ImGui), `soft_render.*` (rasterizador por software das listas de desenho do ImGui, com PPM) e `main.cpp` (`--headless`, `--frames`, `--action`, `--out`...).
  `tools/gui.sh` (`setup`, `build`, `shot`, `status`) e `make gui`. O código de terceiros entra como `SYSTEM` (sem os `-Werror` do projeto).
- **O que "sem janela" quer dizer, e por que:** a janela de D-037 (GLFW + OpenGL 3 no Linux, Win32 + Direct3D 11 no Windows) pede uma tela, e **este ambiente não tem**: eu não teria como saber se a janela abre, se o mouse chega ou se o desenho aparece. Em vez de escrever a janela às cegas, a interface roda por um **rasterizador por software** e produz uma imagem: dá para testar de verdade (cores, recortes, cliques simulados) e para o dono **ver** o resultado.
  Sem `--headless` o programa diz que não há janela e sai com 1: nunca finge que abriu.
- **Decisões de cuidado:** (1) a janela **nunca** muda rede nem energia (D-040): a tela Cable só mostra texto e os comandos; (2) conectar é o mesmo caminho do cliente (`make_remote_backend`), com o formulário **conferido antes** de abrir conexão (host sem espaço, porta de 1 a 65535, chave legível); (3) os dados vão em claro (aviso na tela, como em D-009);
  (4) as ações bloqueiam o quadro (conectar e testar levam segundos): é protótipo de uma thread só.
- **Conferido:** `test_gui` (formulário, conexão a um `roda::Server` de verdade, segundo servidor com outro nome, servidor parado, teste de dispositivo, índice fora da faixa, **cliques simulados** nos botões pelo mouse do ImGui, o rasterizador contra desenhos conhecidos: recorte de cada lado, mistura por alfa, diagonal compartilhada pintada uma vez, PPM) e `gui_cli`; `tools_gui_*` com `git`/`cmake` falsos.
  **cerca de 45 execuções de mutação** (algumas repetidas depois de reforçar o teste) em modelo, telas, rasterizador e script: as que sobreviveram a princípio (a validação do host, os botões, os recortes, o alfa e `--jobs`) viraram testes novos e morrem; **duas ficam sem teste:** o `saxpy_mismatches` que marca "passou" mesmo com resultado errado (não há dispositivo de teste que erre a conta) e o limite de índice do `run_test` (só sob o ASan).
  O teste achou **um defeito meu** no rasterizador: um retângulo do ImGui são dois triângulos e o pixel exatamente na diagonal era pintado duas vezes (com alfa, mais opaco que o resto); o ponto de amostra ganhou um desvio minúsculo.
- **NÃO conferido:** a **janela** (nenhum backend escrito: GLFW/Win32 não compilados nem rodados); mouse e teclado **reais**; o `.exe` no Windows/Wine (o protótipo de D-037 já rodou no Wine, este código não); fonte além da embutida do ImGui; tela com escala (HiDPI); acessibilidade (o ponto fraco do ImGui já dito em D-037).

## D-051 — `tools/sd.sh`: compilar o stable-diffusion.cpp com Vulkan numa versão fixa (2026-11-16, pedido do dono; item de D-042)

- **Pedido do dono:** o "build do stable-diffusion.cpp" pendente de D-042 (e D-023: ferramenta de terceiros em `.tools/`, versão fixa, sem `apt install`).
- **O que foi feito (fato):** `tools/sd.sh` (`status`, `setup`; `make sd ARGS=...`) clona `leejet/stable-diffusion.cpp` no tag **`master-1106-532d2c1`** (commit `532d2c15c430a785a712b2d94281f04e733008a4`, conferido depois do clone) e o submódulo **só do `ggml`** (commit `eeda9ec48fc84a3df0bb9dcc19ae9053075a2539`, também conferido), configura com `-DSD_VULKAN=ON -DSD_WEBP=OFF -DSD_WEBM=OFF`
  (sem WebP/WebM: menos código de terceiros, e os submódulos deles nem são baixados) e compila o alvo **`sd-cli`** com `nice -n 15` e `--jobs` (padrão 2). O `glslc` e os cabeçalhos SPIR-V vêm por `apt download` + `dpkg -x` para `.tools/root/`, como no `llm.sh` (nunca `apt install`, nunca `sudo`).
  **Neste contêiner o setup terminou:** `sd-cli` de 75 MiB, que **liga** a `libvulkan.so.1` e imprime `stable-diffusion.cpp version master-1106-532d2c1, commit 532d2c1`.
- **Defeito real achado (e consertado):** a primeira compilação **falhou** em `ggml-vulkan.cpp` com `'spv' has not been declared`: o ggml escolhe o cabeçalho com `__has_include(<spirv/unified1/spirv.hpp>)` e o `find_package(SPIRV-Headers)` do CMake **não** põe a pasta dos cabeçalhos extraídos em `.tools/root` no caminho de inclusão.
  O `llm.sh` não tem o problema só se o sistema já tem o pacote. A correção é `-DCMAKE_CXX_FLAGS=-isystem .tools/root/usr/include`, e o `sd.sh` **sempre reconfigura** (uma configuração velha sem a flag continuaria quebrada); o teste confere as duas coisas. **Deslize meu no meio:** uma mutação do meu teste do script gravou um `glslc` e um `spirv.hpp` **falsos em `/usr`** (o `dpkg` falso extraiu em `/`);
  apaguei os dois e confirmei que sumiram, e passei a mutar para um destino dentro do projeto.
- **Conferido:** `sd_args`, `sd_setup`, `sd_status` (com `git`/`cmake`/`apt`/`dpkg` falsos): opções inválidas saem 2; commit do código **e** do `ggml` errados saem 1 antes de compilar; `--dry-run` não executa e **não** diz "pronto"; a configuração tem Vulkan, sem WebP/WebM e o `-isystem`; compilação com `-j` e `nice`; build sem binário sai 1; o `status` só lê e diz o passo anterior. **16 mutações**: todas derrubadas (duas viraram asserções novas: o passo anterior de cada FALTA e o destino do `dpkg -x`).
  E o build **real** acima (75 MiB, `--version` funciona).
- **NÃO conferido:** **rodar um modelo** (nenhum modelo foi baixado; LTX/Wan não foram tentados); rodar numa **GPU** (aqui só o lavapipe existe, e `sd-cli` nem foi levado a um dispositivo); o RPC do stable-diffusion.cpp; Windows (`.exe`); se o tag fixado **é** a melhor versão (é a de HEAD em 2026-11-15); a compilação em máquina de 8 GB (aqui são 16 GB, `--jobs 2`; o pico de memória não foi medido).

## D-053 — CI: o vazamento do Mesa do runner não derruba o passo ASan; o CI roda por `workflow_dispatch` só na PR (2026-11-16, pedido do dono)

- **Pedido do dono:** "habilite o workflow apenas nesse 18", acompanhe e corrija até ficar verde. **Como foi feito:** **não** liguei o `CI_ENABLED` (continua pausado, D-028); disparei o `ci.yml` por `workflow_dispatch` na branch da PR, depois de cada correção. A rodada `pull_request` da PR continua "skipped" (sem a variável).
- **Primeira rodada (fato, run 43908721329):** `make check` (GCC, Clang `-Werror`, sem Vulkan) e `make vk-validate` **passaram** no runner (20 e 2 minutos). O passo **ASan/UBSan falhou em 23 testes**, todos pelo **mesmo** motivo: o LeakSanitizer achou **128 bytes** vazados dentro do **driver Vulkan** (o Mesa do Ubuntu do runner; quadros "unknown module" chamados de `probe`, `backends/vulkan/vulkan_backend.cpp:1450`).
  O vazamento não aparece na máquina de desenvolvimento (Mesa 25.2): é do driver daquele runner, e atinge todo teste que abre o backend Vulkan.
- **Correção:** `tests/lsan.supp` com `leak:backends/vulkan/vulkan_backend.cpp` e `LSAN_OPTIONS` no **passo ASan do workflow** (só ali). **Limite dito em voz alta:** a supressão casa qualquer pilha com um quadro nesse arquivo, então um vazamento **do próprio backend** Vulkan também ficaria escondido; o driver não tem símbolos para um filtro mais estreito.
  O backend continua coberto pelas validation layers e pelo ASan sem a parte de vazamento. A alternativa mais ampla (`detect_leaks=0`) esconderia vazamentos do código inteiro: não a usei.
- **Segunda rodada (run 43915155565):** ASan/UBSan **passou** (a supressão resolveu no runner). O passo **TSan falhou por tempo**: o teste `transport` passou do limite de **120 s** (nenhum relatório de corrida; os outros 12 testes do passo passaram). Reproduzi **localmente**: `test_transport` sob TSan (Debug, sem otimização) termina em **179 s, sem corrida**,
  contra 6 s otimizado: a lentidão é do sanitizador, e os testes novos de retomada e cota (arquivos de MiB, SHA-256 sem otimização, 4097 arquivos) pesam nela. **Correção:** `TIMEOUT 600` no `transport` (era 120); os testes não dependem de `sleep`, o limite é só a rede de segurança.
- **Terceira rodada (run 43922828094):** `make check` e `vk-validate` passaram de novo; o **ASan** falhou em **1 teste**, `tools_apply_e2e`, por **tempo** (passou do limite de 300 s; na rodada anterior passou por pouco). **Causa (inferência, não medida no runner):** o `roda apply` mede os dispositivos a cada chamada (GEMM 1024³) e o caso chama o `apply` 6 vezes; sob ASan/Debug cada medida leva dezenas de segundos.
  **Correção:** (1) os arquivos locais passam a ser conferidos **antes** de medir (um erro de digitação agora falha na hora, sem medir); (2) `TIMEOUT 900` para esse caso. **Não** adicionei um atalho de medição só para teste. Os testes passam localmente (otimizado).
- **Quarta rodada (run 43931072865):** `make check`, `vk-validate` e **ASan passaram** (o `apply_e2e` levou 284 s: perto demais do limite antigo). O **TSan falhou de verdade** em `transport` (não por tempo): o teste chama `measure_device` por rede, o servidor roda um **GEMM 1024³ sem otimização sob TSan** e, no runner de 2 CPUs, isso passou dos prazos da sessão ("network deadline exceeded"), e a **sessão morreu**: seguiram-se 8 falhas em cascata (`measure_device` com índice fora, com bytes a mais, o cliente...).
  Local (4 CPUs) o mesmo teste passava em 179 s porque a medição ainda cabia no prazo. **A medição era o custo dominante**, também no `apply_e2e` (6 `apply`) e no `cli_cases` (243 s sob TSan, dos `plan --measure`).
  **Correção de verdade, e não mais um limite maior:** a variável **`RODA_MEASURE_GEMM_DIM`** (**só para testes**, 16 a 1024, valor ruim ignorado) encolhe o GEMM da medição; `measure_gemm_dim()` está no `measure.hpp`, documentada no `--help` e na `FERRAMENTAS`. Os testes `transport`, `apply_e2e` e os `plan --measure` do `cli_cases` a usam. **O GFLOP/s com ela não significa nada**, e nenhum teste de desempenho a usa.
  **Conferido:** `test_plan` (valores válidos, texto, zero, 15, 1025, negativo, com espaço, estouro, vazio; **e um dispositivo falso que conta o `m` do gemm** prova que a medição pede mesmo a dimensão do ambiente); 2 mutações derrubadas (medição que ignora a variável; mínimo não conferido). **Reproduzi o TSan com 2 CPUs** (`taskset -c 0,1`): `transport` passa em **6 s** (era 179 s com 4 CPUs).
  O `TIMEOUT 900` do `apply_e2e` e o `600` do `transport` ficam como folga.
- **NÃO conferido:** que ASan e TSan passam **no runner** com isto, e o passo da interface gráfica (as quatro rodadas pararam antes dele; o mesmo comando passa aqui).

## D-054 — Endereço PCI na `DeviceInfo`: o sensor certo quando há duas placas do mesmo modelo (2026-11-18, item da pendência "Rótulos de hardware nos logs")

- **Problema (fato):** `roda stability` casa os sensores do sysfs com a placa pelo ID PCI (`vendor`/`device`). Duas placas do **mesmo modelo** têm os mesmos IDs, então o relatório de uma mistura as temperaturas e o clock das duas. Hoje não há segunda placa igual na máquina do dono; o item vale para quem usar o RODA com duas.
- **Decisão:** `DeviceInfo::pci_address` (texto `dddd:bb:ss.f`, como o `lspci` e o `PCI_SLOT_NAME` do kernel, por exemplo `0000:03:00.0`; **vazio = desconhecido**, o caso da CPU, do lavapipe e de qualquer driver sem a extensão). Fonte no Vulkan: `VK_EXT_pci_bus_info` (domínio, barramento, dispositivo, função), só se o aparelho anuncia a extensão. `read_sensors` ganha o endereço: com ele, o `hwmon`/`card` entra **só** se o `device/uevent` tiver `PCI_SLOT_NAME=` igual; sem ele, o filtro é o de antes (IDs).
- **Protocolo (D-009):** a lista de dispositivos ganha o campo. **`kProtocolVersion` 8 → 9** (cliente e servidor têm de ser da mesma versão; sem tipo novo de `MsgType`, o formato do payload da lista é que muda). Leitura com limite **antes** de alocar (`kPciAddressMaxBytes` = 32; o endereço mais longo, `ffff:ff:1f.7`, tem 12). Caso hostil em `test_transport.cpp`: endereço maior que o limite faz a leitura falhar (`ok()` falso) sem alocar, e a mutação (tirar o limite) derruba o teste.
- **Não muda:** nada é instalado nem escrito; o endereço é só leitura e não é segredo (é do hardware, como o `vendor_id`). Não entra em chave nem em arquivo novo.
- **Limites declarados (inferência, a conferir numa GPU):** o `VK_EXT_pci_bus_info` precisa de uma GPU de verdade; o lavapipe **não** o anuncia, então o preenchimento no Vulkan **não foi rodado** aqui. A leitura do `uevent` foi conferida só numa árvore falsa de sysfs. No Windows não há `uevent`: lá o endereço aparece no `info` mas não filtra sensor (o `stability` lê sysfs, que só existe no Linux).

## D-055 — A política da fila (`pull` / `cost_aware`) na API em C e no Python (2026-11-18, item da pendência "política de fila para a cauda")

- **Problema (fato, lido no código):** a política de D-014 só se escolhia no construtor do `Runtime` (C++) e no `spread --policy`; quem usava o `matmul` por C ou Python rodava sempre `pull`.
- **Decisão:** `roda_set_policy(ctx, int)` (só antes de `roda_start`; valores de `roda_policy`: `RODA_POLICY_PULL = 0`, `RODA_POLICY_COST_AWARE = 1`, que não mudam entre versões; outro valor é `RODA_INVALID_ARGUMENT`), `roda_policy_get(ctx)` (a do runtime depois do start, a configurada antes; -1 para `ctx` NULL) e, no Python, `Context(policy="pull" | "cost_aware")` com a propriedade `Context.policy`. O padrão **continua `pull`**: nada muda para quem não escolhe. `Runtime::policy()` (acessor) deixa o teste ver a política **efetiva**, não só a guardada.
- **Fora desta decisão:** `hedge` (duplicar a última tarefa) segue só no C++ e no `spread`; blocos proporcionais à velocidade não foram feitos; não há variável de ambiente nem chave no `roda.toml` para a política (o `roda.config` não a conhece).
- **Limite declarado:** que `cost_aware` encurte o `matmul` numa GPU de verdade **não foi medido** (H-081 prova a decisão com dispositivos falsos; no `spread`, H-042 deu inconclusivo). Por isso a documentação diz "meça".

## D-056 — Blocos decrescentes no `matmul` (`MatmulOptions::decreasing`): opção experimental, desligada por padrão (2026-11-18, item "blocos proporcionais à velocidade")

- **Hipótese de partida:** o bloco do dispositivo lento fecha a chamada (a cauda); se os últimos blocos forem menores, o lento que pegar um deles atrasa menos.
- **O que foi feito (fato):** `split_matmul_rows(m, count, decreasing, max_rows)` (função pura, `matmul.hpp`): iguais (como antes) ou decrescentes, tamanho linear do primeiro ao último na razão `kDecreasingRatio` = 4:1, soma exata, mínimo de 1 linha, nunca cresce, e volta ao corte igual se o maior bloco passaria do limite do gemm. `MatmulOptions::decreasing` (padrão `false`: **nada muda** para quem não liga) é lido só pelo `matmul`; `batch_matmul` e os modelos (`model.cpp`, que corta por conta própria) não o leem. **Não** foi exposto na API em C nem no Python (lição de H-083: não expor botão antes de haver evidência de que serve).
- **Evidência (modelo, NÃO medição):** na fila `pull` simulada (o dispositivo que fica livre puxa o próximo bloco), 240 linhas, um dispositivo rápido e um lento: o decrescente **ajuda em umas combinações e piora em outras** (de −43% a +28% no tempo total, conforme a razão de velocidade e o número de blocos). **Não é ganho geral.** A causa, vista na conta: o lento que puxa cedo um bloco **grande** manda no fim, e o decrescente faz o segundo bloco maior que o do corte igual. Tabela completa em H-084.
- **Por que mesmo assim ficou no código, desligado:** para o dono poder **medir** (`roda::matmul` com `decreasing = true`) em placa de verdade, onde o custo fixo por bloco e a rede entram, e que o modelo não tem. Se a medição não mostrar ganho, a opção sai.
- **O que esta decisão não é:** o tamanho "proporcional à velocidade" de verdade (dar mais linhas a quem é mais rápido) pede **atribuir** blocos a dispositivos, e a fila `pull` não atribui; continua pendente e é uma decisão separada.

## D-057 — `matmul` deixa de fora o dispositivo lento demais, pela vazão medida (`MatmulOptions::skip_slow`), opção desligada por padrão (2026-11-18, item "deixar de fora o dispositivo que só atrasa")

- **Problema (fato, medido antes):** no `roda split` a regra de 8× (um dispositivo mais de 8 vezes mais lento que o mais rápido não recebe pedaço) levou de 0,38× para 1,04× (H-042). O `matmul` com 3 GPUs deu 0,39× da RTX sozinha (H-041), e lá não havia medida prévia de cada dispositivo.
- **Decisão:** o `Runtime` guarda, por dispositivo, a vazão sentida pelo chamador: média móvel (peso 0,5 da medida nova) de **ms por 10^9 multiplicações-somas**, com o instante da medida (`note_throughput`, `ms_per_gmac`; medida com mais de 5 min não vale, para quem foi deixado de fora poder voltar e ser medido de novo). O `matmul` **sempre grava** a medida de cada bloco que termina (tempo da tarefa inteira: subir, calcular, baixar; então a rede e o custo fixo entram). Com `MatmulOptions::skip_slow = true`, antes de cortar, quem passa de `kSkipSlowRatio` (8, o mesmo palpite do `split`) vezes o mais rápido **entre os que têm medida** fica de fora, e o número de blocos automático é refeito para os que sobram. A regra é a função pura `slow_devices`.
- **Garantias:** o mais rápido nunca sai; com medida de um só dispositivo (ou de nenhum) nada é excluído; **dispositivo sem medida entra** (é assim que passa a ter uma); `only` e as demais exclusões continuam valendo antes. Padrão **`false`**: nada muda para quem não liga.
- **Por que desligado (limite declarado):** a razão 8 foi calibrada no `split` e no MLP residente, não no `matmul`; o ganho no `matmul` **não foi medido**. A medida inclui o custo de subir B (uma vez por dispositivo por chamada), então a primeira chamada **superestima** a lentidão de um remoto com B grande: a regra pode excluir um dispositivo que, com a B já lá (matriz residente), seria útil.
- **Fora desta decisão:** API em C e Python (a opção é só C++, como `decreasing`, D-056, até haver medida: lição de H-083); o modelo residente (`model.cpp`, que corta por conta própria e não lê `MatmulOptions`) e `batch_matmul`.

## D-058 — `glslang` fixado em `.tools/` (`make glslang`): o teste do SPIR-V embutido deixa de pular na máquina do dono (2026-11-19, item "fixar um glslang em `.tools/`", D-023)

- **Problema (fato, lido no código):** o `vulkan_spirv_current_<shader>` regera o SPIR-V com o `glslangValidator` **da máquina** e compara com o `.spv.inc`; se a primeira linha (o carimbo da versão, `// 1115.1.0`) difere, **pula** (H-075). Os cinco embutidos vêm do glslang 15.1.0; quem tem outra versão (a do dono provavelmente é a 16.2.0, **hipótese**: não li o `glslang --version` de lá) pula os cinco e nada confere o conteúdo. O mesmo vale para `make shaders`: regerar com outra versão troca o carimbo dos cinco arquivos.
- **Decisão:** `tools/glslang.sh` (`make glslang ARGS=status|setup`) baixa **um** pacote fixo, `glslang-tools 15.1.0-2~ubuntu0.24.04.2` (amd64), do pool do `archive.ubuntu.com`, confere o **SHA-256** (`8767bba0e4cc781a5de0da3e662f656664cc3b8de2399aef6755bac61137727e`) **antes** de abrir o arquivo, extrai só `usr/bin/glslangValidator` (e o `copyright`) para `.tools/glslang/` com `dpkg -x` (nunca `apt install`; D-023) e confere que o binário diz `Glslang Version: 11:15.1.0`. Por que baixar o `.deb` por URL e não `apt download`: o `apt download` só alcança a versão que o índice da máquina conhece, e uma Ubuntu mais nova tem outra; a soma fixa é que dá a reprodutibilidade.
- **O que passa a usar o fixado:** (1) `make shaders` (`GLSLANG` ainda vence se o dono apontar o seu); (2) os cinco `vulkan_spirv_current_*`, que preferem o fixado quando ele existe. **Com o fixado, versão diferente deixa de ser pulo e vira falha** (o fixado e os embutidos saíram de sincronia: é defeito, não ambiente). Sem o fixado, o comportamento antigo (pular com glslang de outra versão) fica, e a mensagem do pulo passa a dizer o passo anterior (`make glslang`).
- **Segurança (D-009 não se aplica; é a cadeia de suprimento):** o script **executa** o binário baixado, então a soma conferida antes de extrair é a defesa; a URL é `http` (o pool do Ubuntu é assim) e **a integridade vem só da soma**. Sem `sudo`, nada fora do projeto. Atualiza a seção de segurança do `SECURITY.md` (pt e en).
- **Fato conferido aqui:** o binário desse pacote, extraído em `.tools/`, gera os cinco `.spv.inc` **byte a byte iguais** aos do repositório (`cmp`). Ele só pede `libc6 >= 2.38` e `libstdc++6 >= 13.1` (a mesma exigência do projeto, D-010).
- **Limites declarados:** só Linux amd64 com `dpkg` (Debian e derivados); em outro sistema o script diz `FALTA` e o dono aponta `GLSLANG=` para o seu, sem o teste de conteúdo garantido. **Hipótese:** o pool do `archive.ubuntu.com` pode **remover** esta versão quando a Ubuntu publicar a seguinte; aí o download dá 404, o script diz isso e a fixação tem de ser trocada junto com `make shaders` e o commit dos cinco `.spv.inc`. **Não conferido:** rodar na máquina do dono (Ubuntu 26.04) e na RX 5700/RTX 4050 o `gemm_half` regerado (pendência anterior, intacta).
- **Só para testes:** `RODA_GLSLANG_TOOLS` (pasta no lugar de `.tools/glslang`), `RODA_GLSLANG_URL` e `RODA_GLSLANG_SHA256` (para provar a conferência da soma com um pacote falso, sem rede).

## D-059 — Guarda de `Status`: toda construção, o texto do sistema num ponto só e o texto da rede filtrado (2026-11-19, item "o que o guarda ainda não vê", H-080)

- **Problema (fato, levantado na árvore):** o guarda `status_words` (D-004) só lia `Status(Errc::x, "literal")` e `Status(x.code(), ...)`. **(a)** Das 319 construções de `Status` do código, **cinco têm primeiro argumento que ele não reconhece** (uma variável `e` em `wire.cpp:598` e `vulkan_backend.cpp:200`, três ternários em `wire.cpp:526` e `remote_backend.cpp:138` e `201`): o texto delas escapava da lista de palavras e, se o segundo argumento deixasse de ser literal, também da recusa de H-080. **(b)** Texto do **sistema** entra por `std::strerror` (nove usos em `server.cpp`/`wire.cpp`, mais o de `sock.hpp`) e `gai_strerror` (dois): o idioma depende do `LC_MESSAGES` do **processo hospedeiro**. **Provado aqui, com catálogo e locale `pt_BR` montados numa pasta temporária (sem root):** com esse locale ativo, o `strerror` cru devolve "Arquivo ou diretório não encontrado" e `strerror_l` com o locale "C" continua em "No such file or directory". Ou seja, uma aplicação que embute a `libroda` e chama `setlocale(LC_ALL, "")` (um programa GTK, por exemplo) trocava o idioma das mensagens do RODA. **(c)** O texto de um erro **vindo da rede** (`parse_error`) tinha o tamanho limitado (1024 bytes) mas o **conteúdo** passava inteiro para o `Status`, e dali para `stderr`, logs e a coluna "detail" do `info`: um servidor hostil podia mandar bytes de controle (sequências de escape do terminal).
- **Decisão (a):** o guarda passa a ler **toda** construção `Status(a, b)` com parênteses balanceados e comentários apagados (qualquer forma do primeiro argumento) e exige que `b` seja literal, `std::format("literal", ...)` ou repasse `.message()`; as palavras de **todo** literal conferem com a lista, e não só as das formas `Errc::x,` e `.code(),`. As 317 construções reais (130 literais, 181 `std::format`, 6 repasses) já cumprem: **nenhum código de mensagem mudou por isso**.
- **Decisão (b):** `transport::system_error_text(errno)` e `transport::resolver_error_text(código)` em `sock.hpp` (a camada de plataforma) são o **único** lugar que chama `strerror`, `gai_strerror` e `FormatMessage`. No POSIX: `strerror_l` com um locale "C" criado uma vez (`newlocale(LC_MESSAGES_MASK, "C")`), imune ao `setlocale` do hospedeiro; sem `newlocale`, o texto é `errno N` (nunca em outro idioma). `gai_strerror` vira uma tabela própria em inglês. O guarda **falha** se `strerror`, `gai_strerror` ou `FormatMessage` aparecem fora de `sock.hpp`, e se `.what()` aparece fora de `runtime.cpp` e `layered.cpp` (os dois lugares que repassam a exceção de uma **tarefa do chamador**: texto do chamador, não do RODA; uma terceira ocorrência exige decisão).
- **Decisão (c):** `transport::sanitize_remote_text`, chamada em `parse_error` (único caminho do texto de erro do servidor para o `Status`, no handshake e nas respostas): só ASCII imprimível (0x20 a 0x7E); cada sequência de outros bytes (controle, ESC, DEL, NUL, UTF-8) vira **um** `?`; no máximo `kErrorMessageMaxBytes` (1024, hoje número solto nos dois lados). **O protocolo não muda** (mesmo payload, nenhum `MsgType` novo): `kProtocolVersion` fica. A defesa está no **receptor**, que é quem não confia no remetente.
- **Limites declarados:** **(1)** o **idioma** do texto da rede **não** é conferido em tempo de execução: português sem acento passa (o filtro garante ASCII imprimível e tamanho, que é o que um servidor hostil explora; o idioma de um servidor honesto é garantido pelo guarda deste mesmo projeto). **(2)** As **cadeias do `DeviceInfo`** que o servidor manda (`id`, `name`, `driver`, `api_version`, `pci_address`) **não** passam por esse filtro e vão ao `roda info`: mesma classe de risco, **pendência nova**. **(3)** `log(...)` segue em português (item à parte). **(4)** O ramo do Windows de `system_error_text` (`std::strerror` do runtime do Windows, que não traduz: **inferência**) e `resolver_error_text` (`sock_error_text`) **não foram compilados** (sem MinGW neste container).

## D-060 — As cadeias do `DeviceInfo` que o servidor manda passam pelo mesmo filtro do texto de erro (2026-11-20, achado de D-059)

- **Problema (fato, lido no código):** `get_device_info` lê seis cadeias do servidor (`id`, `backend`, `name`, `pci_address`, `driver`, `api_version`) com o limite de tamanho do leitor (4096 bytes; `pci_address` 32) mas **sem filtrar o conteúdo**. O cliente as imprime em `roda info` (texto e JSON), `stability` e nos logs, e `remote_backend.cpp` ainda cola o `id` do servidor no `name` do dispositivo local. Um servidor hostil podia pôr sequências de escape do terminal ali: a mesma classe de risco de D-059, por outro caminho.
- **Decisão:** `get_device_info` aplica `transport::sanitize_remote_text` em cada uma das seis cadeias (ASCII imprimível; cada sequência de outros bytes vira um `?`). `sanitize_remote_text` ganha o parâmetro `max_bytes` (padrão `kErrorMessageMaxBytes`, 1024); as cadeias do dispositivo usam `kDeviceTextMaxBytes` (4096), **igual ao limite de leitura que já existia**: não há truncamento novo, só filtro de conteúdo. **O protocolo não muda** (mesmo payload; `kProtocolVersion` fica). O servidor honesto não é afetado: nomes de GPU reais (`AMD Radeon RX 5700`, `NVIDIA GeForce RTX 4050 Laptop GPU`) são ASCII; um nome com caractere fora do ASCII sai com `?` no lugar (**inferência**: não vi um caso real).
- **Efeito no `pci_address`:** só é comparado como texto com o `PCI_SLOT_NAME` do sysfs (`pci_slot_matches`, D-054), nunca montado em caminho; o filtro não muda um endereço válido (`0000:03:00.0`).
- **Limites declarados:** (1) o **idioma** não é conferido (como em D-059); (2) o texto que o **servidor** imprime sobre o cliente (nomes de modelo recebidos em `model_put_*`, `kMaxModelNameBytes`) tem validação própria de nome (D-044) e **não foi relido aqui**; (3) **fato (grep de `ByteReader::str` em `src` e `backends`):** fora do servidor, as únicas leituras de cadeia livre pelo cliente são `get_device_info` e `parse_error`, as duas filtradas; uma operação nova do protocolo que leia cadeia tem de usar o filtro (e ganhar caso hostil, como a regra de rede do `CLAUDE.md`).

## D-061 — `roda matmul`: um caminho de linha de comando para medir `skip_slow`, `decreasing` e a política (2026-11-20, item "um caminho de medida na linha de comando" de H-085)

- **Problema (fato, lido no código):** `MatmulOptions::skip_slow` (D-057) e `decreasing` (D-056) e a política `cost_aware` no `matmul` só eram alcançáveis em C++. As três pendências de medida do dono ("medir se evita o 0,39× do `matmul` com 3 GPUs", "medir se `cost_aware` encurta o `matmul`", "medir os blocos decrescentes em hardware real") não tinham comando: dependiam de escrever um programa.
- **Decisão:** `roda matmul [--dim D] [--repeat R] [--parts P] [--policy pull|cost] [--skip-slow] [--decreasing] [--gpu-only] [--device ID] [--json]` (e `make matmul`). Faz `C = A·B` em float32, `D×D×D` (D: 1 a 4096, padrão 1024), **R chamadas no mesmo `Runtime`** (R: 1 a 10000, padrão 5): a vazão que `--skip-slow` usa vem das chamadas anteriores do **mesmo** runtime, então a primeira chamada nunca exclui nada e o efeito aparece da segunda em diante. Mostra, por chamada, o tempo, o GFLOP/s e a divisão por dispositivo (blocos, linhas, tempo ocupado), e no fim a vazão aprendida (ms por 10^9 multiplicações-somas, `Runtime::ms_per_gmac`) e a mediana de todas as chamadas e das chamadas 2 a R.
- **Conferência:** fora da janela medida, **8 linhas de C espalhadas** (a primeira, a última e as de permeio) contra a referência em double, com a tolerância do `gemm_reference` (`1e-5 * soma |a·b| + 1e-6`); `C` começa **cheio de NaN**, então uma linha amostrada que nenhum bloco escreveu é pega. Qualquer erro ou resultado fora da tolerância sai com 1 (nunca um número de desempenho sobre uma conta errada). `RODA_MATMUL_CORRUPT_RESULT=1` (**só para testes**) estraga `C[0]` para provar que a conferência ainda roda, como nos outros comandos.
- **Não é:** nenhuma afirmação de que `skip_slow`, `decreasing` ou `cost` **ajudam**: é a ferramenta para o dono medir (H-084, H-085). `hedge` não entra (H-083: o `matmul` nunca submete tarefa duplicável).
- **Limites declarados:** (1) a conferência é por **amostra de linhas**: um bloco inteiro nunca escrito que não contenha nenhuma das 8 linhas passa (**inferência**: com os blocos automáticos, 4 por dispositivo, as 8 linhas atingem blocos diferentes na maioria dos casos, mas não provei isso para todo `--parts`); (2) `cpu:0` e o lavapipe disputam os mesmos núcleos (o texto avisa, como o `spread`); (3) nenhum número de GPU **real** foi medido aqui.

## D-062 — Ficha no topo do `make report`: o que passou, o que não foi testado e o `--ficha-from` (2026-11-20, item "ficha técnica de cada avaliação de hardware")

- **Pergunta da pendência:** o `make report` (um arquivo por máquina) e o `make experiment` (um resumo por rodada) juntos dão uma ficha completa e legível por quem não conhece o projeto: hardware, driver, versões, medições com variação, o que passou e o que **não** foi testado?
- **Avaliação (fato, lendo a saída real de `make report --quick` aqui):** os **dados** estão lá (sistema, CPU, memória, `roda info` com tipo, driver e operações de cada dispositivo, versão e commit, `ctest`, `selftest`, `bench` com mediana, desvio e cv), e o `summary.md` do `experiment` já traz teto de sobreposição, ruído e ganho por carga. **O que faltava:** (1) o relatório é uma pilha de saídas de comando de centenas de linhas, **sem um resumo na frente**: quem não conhece o projeto não vê de cara se passou, se a GPU é de verdade ou o lavapipe, nem se o commit era "dirty"; (2) **"o que não foi testado" não aparecia em lugar nenhum**, só dava para deduzir (o que a regra 7 do plano e o `CLAUDE.md` mais pedem). O `experiment` fica como está: já é um resumo.
- **Decisão:** o `report.sh` gera, **antes** das seções, a **Ficha**, derivada só do texto das seções (nenhuma coleta nova): código (commit, e se estava com alterações não commitadas), sistema, dispositivos (id, nome, tipo, driver, e se é **GPU de verdade** ou **por software**), saída de cada etapa, resultado do `ctest` (passaram, falharam, pulados), `selftest` por dispositivo, o bench (rodadas, ou "não vale" com `--quick`) e a lista **"Não testado ou com limite"** montada por regras: nenhuma GPU de verdade exercitada (só CPU/software); GPU de verdade sem `PASS` no `selftest`; testes pulados; `--quick`; backend `unavailable`/`not_built`; avisos do preflight; e a linha fixa de que o relatório nunca usa `--remote` (nada foi medido pela rede). `tools/report.sh --ficha-from ARQ` imprime só a ficha de um relatório que já existe (sem binário, sem rodar nada): serve para relatórios antigos e é o ponto de teste. Passa pelo `sanitize.sh` como o resto.
- **O que a ficha não é:** não substitui a evidência (as seções continuam inteiras) e **não conclui nada sobre desempenho**; só resume e lista o que falta. Não toca `hardware-matrix.md`: marcar uma GPU como suportada continua exigindo teste rodado nela, por uma pessoa.
- **Limites declarados:** (1) a ficha **lê o texto** que os outros comandos imprimem (`roda info`, `ctest`, `selftest`): se esse formato mudar sem o parser, a ficha erra; por isso os testes alimentam o parser com relatórios de formato real e cobrem cada regra; (2) "GPU de verdade" é inferida de `type=discrete_gpu|integrated_gpu|virtual_gpu` sem `(software)`: um driver que se declare assim sem ser é problema do driver; (3) **nenhum relatório de máquina real foi usado** (o repositório não guarda nenhum: só o do experimento); os fixtures de teste são **montados** a partir do formato real e dizem isso no cabeçalho.

## D-063 — O mapa de arquivos do `architecture.md` é conferido por teste (2026-11-20, achado de H-093)

- **Problema (fato, medido):** o mapa de arquivos de `docs/architecture.md` é onde alguém de fora procura "onde fica cada coisa", e ficava para trás sem ninguém notar. Varrendo `src`, `include`, `backends`, `python`, `examples` e `tools`, **23 arquivos de código não eram citados**: `src/cli/matmul_cmd.cpp`, `split.cpp` e `stability.cpp`, `src/scheduler/policy.{hpp,cpp}`, `src/transport/sock.hpp` e `server_unsupported.cpp`, `include/roda/version.hpp`, `backends/vulkan/vk_dynlib.hpp` e 13 scripts de `tools/` (`link.sh`, `preflight.sh`, `report.sh`, `glslang.sh`...).
- **Correção de um erro meu em H-093:** ali eu listei como "desatualizado" o trecho que diz que a cifragem da rede ainda não existe. **Isso continua verdadeiro** (o sigilo é "por enquanto, não": D-009, `PENDENCIAS.md`); o que de fato faltava era só o mapa de arquivos.
- **Decisão:** (1) as linhas que faltavam entram no mapa (e na tradução); (2) o teste `architecture_map` (`tests/architecture_map_test.py`) falha, com a lista, quando um arquivo de código (`.cpp`, `.hpp`, `.h`, `.py`, `.sh` e `tools/mk`, em `src`, `include`, `backends`, `python/roda`, `python/examples`, `examples` e `tools`, menos `tools/reverse/`) não é citado: pelo caminho inteiro, pelo caminho com chaves expandidas (`crypto.{hpp,cpp}`) ou pelo nome entre crases numa linha de tabela que cita a pasta dele. Um arquivo novo sem linha no mapa deixa o `make check` vermelho.
- **O que o teste não é:** confere que o arquivo é **citado**, não que a descrição está **certa**; não olha `tests/` (que tem o `docs/testing.md`); não confere o resto do documento (os contratos).

## D-064 — `conformance_big`: `gemm` exatamente no limite de 2^30 e `reduce_sum` acima de 128 MiB, em todo dispositivo (2026-11-20, item "GEMM perto do limite e `reduce_sum` de verdade: não testados")

- **Problema (fato, lido nos testes):** a divisão do despacho em janelas era testada só com janelas **pequenas** (`RODA_VULKAN_WINDOW_BYTES`, `conformance_vulkan_window`) e o `gemm` só até 2100x2100x1 e 520^3 (1,4·10^8 multiplicações, longe de `kMaxGemmMacs` = 2^30). Nada exercitava um buffer maior que os 128 MiB que um kernel enxerga no lavapipe, nem o `gemm` no limite. A pendência dizia que isso "demora no lavapipe".
- **Decisão:** `tests/test_big_ops.cpp` (`conformance_big`, no CTest): em **todo** dispositivo aberto, (1) `gemm` 1024x1024x1024 e 8192x256x512, **cada um com m·n·k = 2^30 exatos**; (2) `reduce_sum` de 2^25 + 2^20 = 34 603 008 floats (132 MiB, acima de 128 MiB), com o último elemento valendo 5 e os outros 1, de modo que a soma é `n + 4`. **Oráculo independente, feito no teste:** as entradas são múltiplos de 1/4 e de 1/8 e todo parcial fica abaixo de 2^24/32, então o float32 tem de dar **exatamente** a conta em double, em qualquer ordem de soma; a comparação é bit a bit. Cada operação imprime o tempo no relógio do host: numa GPU de verdade, é a medida que a pendência pedia **antes de mexer em `kGemmMacsPerSubmit`**, que **não** mudou. Dispositivo sem a operação, ou sem espaço, é registrado como pulado, nunca como sucesso.
- **Medido aqui (fato; container Ubuntu 24.04, 4 núcleos, Mesa llvmpipe 25.2.8 com LLVM 20.1.2; **não** é uma GPU):** `gemm` de 0,30 a 0,60 s cada (CPU 0,30 e 0,34 s; lavapipe 0,59 e 0,43 s), `reduce_sum` 50 ms na CPU e 15 ms no lavapipe, tudo exato; o teste inteiro leva **2,9 s**. A crença de que "demora" estava errada. Sob `tools/vk-validate.sh` (as validation layers da Khronos, buffers mapeados e com staging) saiu `vk-validate: ok`, ou seja, as camadas não acusaram nada com o buffer de 132 MiB.
- **O teste tem dentes (fato):** três defeitos que só aparecem nesses tamanhos (o `reduce_sum` do Vulkan limitando `n` a 2^25, o `gemm` do Vulkan perdendo a última submissão quando `m > 4096`, o `reduce_sum` da CPU somando só os primeiros 2^25) caem **um a um** no `conformance_big`; com os três aplicados ao mesmo tempo, os outros 32 testes de C++ de operação (conformidade, runtime, transporte, API em C...) **passaram**: só este teste os pega.
- **Limites declarados:** nenhuma GPU de verdade (RX 5700, RTX 4050) foi medida: o tempo e a exatidão lá são do **[dono]** (`make test`, ou `build/tests/test_big_ops`); o teste usa a memória do dispositivo (cerca de 140 MiB para o `reduce_sum` e uns 50 MiB para o `gemm`).

## D-065 — ROCm e a RX 5700 (Navi 10, gfx1010): o que as fontes primárias dizem (2026-11-20, item "conferir a página oficial de compatibilidade")

- **Pergunta (D-014):** o ROCm suporta a RX 5700? D-014 tinha só fontes secundárias ("nunca oficialmente suportado", com um caminho da comunidade) e deixou a conferência da página oficial e do rusticl em aberto.
- **Fontes lidas (fato; arquivos públicos baixados em 2026-11-20 e guardados com a soma, para quem quiser comparar):**
  - `https://raw.githubusercontent.com/ROCm/rocm-install-on-linux/develop/docs/reference/system-requirements.rst` (branch `develop`; sha256 `7dd8d8f06daccaaca3d9022da3ce763a3e0db274ceab765d85468e5e83b0f0d4`): a tabela "Supported GPUs" diz "**If a GPU is not listed on this table, it's not officially supported by AMD**". A aba Radeon lista RDNA4 (gfx1200, gfx1201) e RDNA3 (gfx1100, gfx1101) com ✅, e a Radeon VII (gfx906) com ❌; a aba Radeon PRO lista a W6800 e a V620 (RDNA2, gfx1030). **Nenhuma RDNA1 (gfx1010, gfx1011, gfx1012) aparece.** A legenda diz o que ❌ quer dizer: o runtime HIP "might continue to run applications for an unsupported GPU, but prebuilt ROCm libraries are not officially supported and will cause runtime errors".
  - A mesma página traz uma nota: "If your GPU is not listed, it might be **community-enabled through TheRock nightly builds**" e aponta `https://raw.githubusercontent.com/ROCm/TheRock/main/SUPPORTED_GPUS.md` (sha256 `c9669c13d29740e314929d98958c64eeb4d6f811c0516670133ceeef69f6a770`). Essa lista, na tabela "AMD Radeon - Linux", marca **`gfx1010` (RDNA1) com ✅ em "Build Passing", "Sanity Tested" e "Release Ready"** (e também `gfx1011` e `gfx1012`; o mesmo vale na tabela do Windows). O documento diz que o TheRock é "the development branch of ROCm", que o projeto "is still under active development and is not yet stable for production use", e define as colunas: **Build Passing** é só "a wheel or tarball is produced and published" e "does **not** imply the runtime is functional on target hardware"; **Sanity Tested** é "either in CI or some light form of manual QA has been performed"; **Release Ready** é "supported and tested as part of our overall release process".
- **O que isso diz (fato do texto) e o que não diz:** na **versão oficial atual** do ROCm a RX 5700 **não** é suportada (a premissa de D-014 continua certa); na **branch de desenvolvimento** (TheRock) a `gfx1010` aparece como pronta nos builds noturnos, com a ressalva do próprio documento. **Que a RX 5700 rode HIP ou PyTorch/ROCm com esses builds não está provado:** é **hipótese** até alguém rodar na placa. O mapeamento "RX 5700 = gfx1010" vem de D-014 (fonte secundária): **inferência**, não está nos dois arquivos.
- **Consequência para o RODA:** o desenho (Vulkan/RADV, D-003) **não muda**. O que muda é a frase de D-014 de que um backend HIP na RX 5700 seria "trabalho de comunidade": hoje há um caminho que a própria AMD lista como em desenvolvimento. Se o dono quiser abrir esse caminho, o primeiro passo é um teste mínimo (instalar um build TheRock **numa pasta do projeto**, nunca no sistema, D-023; rodar o `hipinfo` ou equivalente na RX 5700 e dizer o que aparece), **antes** de qualquer backend.
- **Não conferido:** (1) **o rusticl (OpenCL do Mesa) na Navi 10**: as páginas do Mesa (`docs.mesa3d.org`, `gitlab.freedesktop.org`) estão **bloqueadas** nesta rede e os caminhos que tentei no espelho do GitHub deram 404; continua em aberto; (2) a **versão** do ROCm a que a tabela se refere (o texto baixado usa um marcador de versão do sistema de documentação, não um número); (3) as notas da versão mais recente do ROCm; (4) nada foi instalado nem executado: é só leitura de documento.

## D-066 — `dense` em meia precisão (fp16 e bf16) no dispositivo, no Vulkan e pela rede (2026-11-21, item "`dense` em meia precisão", D-026 e D-034)

- **Problema (fato, lido no código):** `Device::dense` (D-034) só existe em float32; o `gemm` já tem as versões fp16 e bf16 (D-026). Um modelo em meia precisão tem de passar pelo host a cada camada, ou usar `gemm` + viés + ReLU no host.
- **Decisão (esta fatia: dispositivo, CPU, Vulkan e rede; **fora**, por enquanto, a API em C, o Python e o `ResidentModel`):**
  - **Contrato:** `Device::dense(DType dtype, m, n, k, a, b, bias, act, c)`. A, B, **o viés** e C são do mesmo tipo (os tamanhos são em bytes do tipo; o viés tem n elementos). `f32` é a operação que já existia (a sobrecarga sem tipo passa a chamar esta). Um valor de `dtype` fora de `DType` é `invalid_argument`. Todas as outras regras de D-034 valem (k = 0 recusado, m ou n zero é sucesso, `c` distinto das entradas, o limite `kMaxGemmMacs`).
  - **Capacidade:** `DeviceInfo::has_dense_f16` e `has_dense_bf16` (independentes de `has_gemm_f16` e `has_dense`, como o gemm é de `has_gemm`). A base confere o anúncio antes do hook novo `do_dense_dtype`, uma vez, para todo backend; o remoto herda o do servidor pela lista.
  - **Aritmética:** cada produto e a soma, **mais o viés**, antes de um **único arredondamento ao tipo** (ao mais próximo, empate no par); a ReLU vem **depois** do arredondamento, com `v < 0 ? 0 : v`, então o NaN continua NaN e -inf é cortado, como no float32. Na CPU o produto e a soma são em double (o oráculo, como no `gemm`); no Vulkan são em float32.
  - **Vulkan:** `backends/vulkan/shaders/dense_half.comp` (o `gemm_half` com o viés da coluna e a ReLU do `dense`): os quatro buffers são vistos como `uint` com **dois elementos de 16 bits por palavra** e cada invocação calcula um **par** de elementos vizinhos de C (sem corrida de escrita); 24 bytes de push constants (`m`, `n`, `k`, `base`, `dtype`, `flags`). O arredondamento da escrita em fp16 é do driver (`packHalf2x16`): **tolerância de 1 ulp do tipo**, como em D-026. `RODA_VULKAN_NO_DENSE_HALF=1` tira os dois anúncios.
  - **Rede:** tipo novo `MsgType::dense_dtype = 52` (dtype u8, act u8, handles de A, B, viés (0 = sem viés) e C, depois m, n, k). **`kProtocolVersion` 9 → 10**: a lista de dispositivos ganha as duas capacidades. O servidor recusa um `dtype` fora de f16 e bf16 e uma ativação desconhecida **antes** de qualquer busca de handle; `ByteReader` exige `done()`.
- **Teste e oráculo (CLAUDE.md, D-026):** conformidade em todo dispositivo contra uma conta em **double** feita no teste, com entradas escolhidas para a soma ser **exata** (bit a bit onde o arredondamento é do RODA) e uma variante com tolerância de 1 ulp; NaN e infinito atravessam a camada; caso hostil em `test_transport.cpp` com mutação conferida; `vulkan_spirv_current_dense_half`.
- **Fora desta decisão (continua pendente):** a API em C e o Python para `dense` em meia precisão; `ResidentModel` em fp16 e bf16; outras ativações (sigmoide, GELU).
- **Limites declarados:** o que for medido aqui é no **lavapipe** e na CPU, não em GPU de verdade; o `packHalf2x16` de uma GPU real pode arredondar de outro jeito (por isso a tolerância de 1 ulp).

## D-067 — `LayeredModel::readmit`: trazer de volta o dispositivo que uma queda excluiu (2026-11-21, item "voltar a usar um dispositivo que foi excluído", D-045 e D-046)

- **Problema (fato, lido em `layered.cpp`):** um dispositivo que cai e não volta durante o `forward` é **excluído deste modelo para sempre** (`excluded`); se a rede ou a placa voltam depois, o modelo segue no corte menor e ninguém tem como reaproveitá-las sem criar outro modelo e subir tudo de novo.
- **Decisão:** método explícito `Result<std::size_t> LayeredModel::readmit() const`, chamado pelo usuário (nada acontece sozinho: uma readmissão no meio de um `forward` mudaria o corte sob quem espera a resposta, e reconectar pode demorar). Para cada candidato excluído que anuncia `recoverable()`, chama `try_recover()` (fora da trava de estado, como `replace_after_loss`); os que respondem ok saem de `excluded`. Se algum voltou, solta os pesos, **refaz o corte** com a memória livre lida na hora (os que voltam entram pela velocidade, como na criação) e conta em `replacements()`; os pesos sobem no próximo `forward`.
- **Retorno:** quantos voltaram (0 = nada mudou: sem excluídos, nenhum recuperável ou nenhum respondeu; nesse caso o corte e os pesos **não** são tocados e nenhuma contagem sobe); `invalid_argument` num modelo de onde se moveu; ou o erro do corte novo (o corte antigo vale e ninguém é readmitido). Um dispositivo que não anuncia `recoverable()` **nunca** é readmitido por aqui (ele não tem como dizer que voltou).
- **Concorrência:** pega o `forward_mutex` (espera um `forward` em curso terminar; um `forward` espera o `readmit`); a leitura de `excluded` e a troca do corte ficam sob a trava de estado.
- **Fora desta decisão:** readmissão automática por tempo ou a cada `forward`; API em C e Python para `readmit`; mover os pesos sem soltar tudo.
- **Limites declarados:** testado só com `FaultDevice` (o `recover_gate` do teste decide se volta); a reconexão real de um `RemoteDevice` com `reconnect_window_ms` não foi exercitada com `readmit`.

## D-068 — `readmit` na API em C e no Python (2026-11-21, item "API em C/Python para `readmit`", D-046 e D-067)

- **Decisão:** `int roda_layered_readmit(roda_ctx *ctx, const roda_layered *model, size_t *readmitted)` e `LayeredModel.readmit() -> int`. Mesmas regras de posse de `roda_layered_forward` (modelo NULL, de outro contexto ou órfão = `RODA_INVALID_ARGUMENT`). `readmitted` pode ser NULL; com erro ele **não** é escrito. O código de erro vem do corte novo (o antigo vale). Python: modelo fechado = `ValueError`; erro da biblioteca = `RodaError`. Função nova entra no `_load` com `argtypes`, em `tests/test_capi.cpp` e em `tests/python_test.py` (CLAUDE.md, D-021).
- **Limite declarado:** nenhum teste da ponte tem um dispositivo **excluído** (a injeção de falha é só do C++): as pontes provam os argumentos, o caminho "nada excluído = 0" e a posse; o mecanismo de readmitir é o de `test_layered_readmit` (D-067).

## D-069 — `LayeredOptions::readmit_every`: readmissão automática, só a cada N `forward` (2026-11-21, item "readmissão automática", D-067)

- **Problema (fato):** com D-067 o excluído só volta se alguém chamar `readmit`; um serviço que roda `forward` em laço teria de lembrar de chamá-lo.
- **Decisão:** campo `uint64_t readmit_every` em `LayeredOptions` (padrão **0 = nunca**, o comportamento de antes). Com N > 0, o `forward` faz o que `readmit` faz **no começo de todo N-ésimo `forward`** (a contagem é a de chamadas desde a criação, inclusive as que falham), já com o `forward_mutex` na mão. O erro do corte novo é ignorado: o corte antigo vale e o `forward` segue.
- **Por que contagem e não tempo:** o teste fica determinístico (CLAUDE.md: nunca depender de `sleep`), e o custo de esperar a reconexão de um excluído que não volta (`try_recover` pode bloquear até a janela de reconexão) é pago só a cada N chamadas, escolhido pelo dono do serviço.
- **Fora desta decisão:** disparo por tempo; o campo na API em C e no Python (a struct `roda_layered_opts` muda de tamanho: fica para uma decisão de ABI); readmitir no meio de um `forward`.
- **Limites declarados:** testado só com `FaultDevice`; o custo real de `try_recover` num `RemoteDevice` fora do ar não foi medido.

## D-070 — Lote com B residente compartilhada: já é `matmul` sobre `count*m` linhas (2026-11-21, item "`batch_matmul` com B residente")

- **Achado (fato, lido no código e conferido por teste):** `A (count, m, k) · B (k, n)` com a **mesma** B em todos os itens é exatamente `matmul` de `count*m` linhas contra a B residente: as linhas são independentes. `roda_matmul_resident(ctx, count*m, ...)` em C e `ctx.matmul(a3d, tensor)` em Python (que já trata as dimensões da frente como mais linhas) fazem isso e dividem os blocos entre os dispositivos como qualquer `matmul`.
- **Decisão:** **não** criar uma função `batch_matmul` com B residente: seria um nome novo para a mesma conta, com mais uma superfície para manter. O que faltava era o **teste** de que cada item bate com a conta avulsa e com o NumPy, e a frase na documentação. `batch_matmul` continua só para B **diferente** por item.
- **Fora desta decisão:** B residente **diferente** por item (um tensor por item), que não tem uso conhecido aqui.

## D-071 — `ResidentMatrix::create_view` e `roda_tensor_create_view`: a matriz empresta os bytes em vez de copiar (2026-11-21, item "a matriz emprestar os bytes do chamador")

- **Problema (fato):** `ResidentMatrix::create` copia os dados para o host; um modelo de vários GB ocupa a memória duas vezes (a do chamador e a cópia).
- **Decisão:** `create_view(dtype, rows, cols, bytes)` guarda um `std::span` dos bytes do chamador (mesmas validações e erros de `create`); C: `roda_tensor_create_view`; Python: `ctx.tensor(b, borrow=True)`, que só aceita um array NumPy C-contíguo já no tipo do tensor (nada de conversão nem cópia, `ValueError`) e **mantém o array vivo** no `Tensor` até `close()`. **Contrato do chamador:** os bytes ficam vivos, no mesmo lugar e sem mudar até o tensor morrer; mudar antes do primeiro envio muda o tensor, e depois disso a cópia que já está no dispositivo não muda (como na `create`, pesos novos pedem um tensor novo).
- **Por que não é seguro por construção (limite declarado):** C e C++ não têm como impedir o chamador de liberar a memória; só o Python a segura por referência. É por isso que `create` (copiando) continua sendo o padrão e o `borrow` é opt-in.
- **Fora desta decisão:** `release` não devolve nada ao chamador (ele é o dono); mapeamento de arquivo (`mmap`) como origem dos bytes.

## D-072 — `LayeredModel::forward` retoma o lote de onde parou depois de uma queda (2026-11-21, item "retomar o lote de onde parou em vez de recomeçar")

- **Problema (fato, lido em `layered.cpp`):** depois de uma queda o `forward` refazia o corte e rodava o lote **inteiro** de novo, inclusive as linhas que o último estágio já tinha entregue em `y`.
- **Decisão:** `run_pipeline` devolve `rows_completed` = `done[último] * linhas por micro-lote` (o último estágio anda em ordem, então é um **prefixo** do lote). O `forward` guarda `resume_row` e, depois de refazer o corte, roda só `x[resume_row:]` para `y[resume_row:]`. A conta vale porque as linhas de um MLP são independentes. Novo `LayeredModel::resumed_rows()` (C: `roda_layered_resumed_rows`; Python: `model.resumed_rows`) conta as linhas poupadas, e o teste enxerga assim a retomada.
- **Consequência a declarar:** as linhas do começo foram calculadas pelo dispositivo que caiu e as do fim pelo novo; dispositivos diferentes podem diferir em alguns ulps (a tolerância do oráculo dos testes já cobre isso). Com a falha em **outro** estágio que não o último a quantidade poupada depende do agendamento das threads (0 ou mais); só a queda do último estágio é determinística.
- **Fora desta decisão:** poupar também os micro-lotes que passaram por estágios intermediários (as ativações intermediárias não ficam guardadas); retomar dentro de um micro-lote.

## D-073 — `readmit_every` mutável depois da criação, na API em C e no Python (2026-11-21, item "`readmit_every` na API em C/Python", D-069)

- **Problema:** `LayeredOptions::readmit_every` (D-069) só se fixa na criação, e `roda_layered_opts` não pode ganhar um campo sem mudar o tamanho da struct (ABI).
- **Decisão:** em vez de mudar a struct: `LayeredModel::set_readmit_every(n)` / `readmit_every()` (um `std::atomic`, então pode mudar durante um `forward`; vale a partir do próximo), C: `roda_layered_set_readmit_every(model, n)` e `roda_layered_readmit_every(model)`, Python: a propriedade `model.readmit_every` (atribuível; negativo ou maior que 2**64-1 = `ValueError`; fechado = `ValueError` ao atribuir e 0 ao ler). `roda_layered_opts` **não muda**.
- **Limite declarado:** as pontes não têm injeção de falha, então provam os argumentos e o valor guardado; o efeito (readmitir no N-ésimo) é o de `test_layered_readmit_every` (C++), que agora também o liga pelo setter.

## D-074 — `Buffer::lost()`: tensor e modelo residentes sobem de novo sozinhos depois de uma reconexão (2026-11-21, item "tensores e modelos residentes se perdem na volta", D-022)

- **Problema (fato, lido no código e visto no teste):** com a janela de reconexão (D-022) o dispositivo remoto volta, mas os buffers da sessão anterior morreram (os handles só valem na **geração** em que nasceram). `ResidentMatrix` e `ResidentModel` guardam um buffer por dispositivo e o reusavam: toda conta seguinte dava `device_lost` e o chamador tinha de recriar o tensor ou o modelo (decisão de D-022 (1), que aqui é revista só para estes dois).
- **Decisão:** `virtual bool Buffer::lost() const noexcept` (padrão false); `RemoteBuffer` devolve `generation != session->generation()`. Antes de usar o buffer guardado, `ResidentMatrix` (em `piece_task`) e `ResidentModel` (em `block_task`) o conferem; se `lost()`, tiram a entrada do mapa (destruir um buffer de geração velha não manda nada à rede) e **sobem de novo** na mesma tarefa, com `uploads` contando o envio. No `ResidentModel` a entrada do bloco (primeira chamada ao dispositivo) passou a vir **antes** da conferência: num remoto é essa chamada que reconecta, e só depois dela a geração nova existe.
- **O que continua valendo de D-022:** a operação que **vê** a queda falha (não se sabe se o servidor a executou); buffers soltos criados pelo chamador se perdem; só com a janela ligada há reconexão.
- **Fora desta decisão:** `LayeredModel` já refazia o corte e os pesos (D-046); adaptadores do Python herdam o efeito (usam `Tensor`/`ResidentModel`), sem teste próprio.
- **Limites declarados:** provado com `roda serve` em loopback derrubado e levantado na mesma porta, **não** com Wi-Fi nem com placa de verdade.

## D-075 — Readmissão por tempo: `readmit_interval_ms` (2026-11-21, item "disparo por tempo", D-069)

- **Decisão:** `LayeredOptions::readmit_interval_ms` (0 = nunca, o padrão) e `LayeredModel::set_readmit_interval_ms`/`readmit_interval_ms()` (atômico). No começo de um `forward`, se já passaram ao menos N ms desde a última tentativa (ou a criação, ou o último `set`), o modelo faz o que `readmit` faz (um excluído que não volta custa só a espera do `try_recover`); a hora da última tentativa é gravada **a cada tentativa**, com ou sem sucesso, para um dispositivo fora do ar não ser consultado em todo `forward`. Soma-se a `readmit_every` (qualquer um dos dois dispara). C: `roda_layered_set_readmit_interval_ms` e `roda_layered_readmit_interval_ms`; Python: `model.readmit_interval_ms`. A struct `roda_layered_opts` não muda (como em D-073).
- **Relógio:** `std::chrono::steady_clock` (só diferenças; nunca o relógio de parede). O teste não dorme: com 1 ms o laço de `forward` (cada um é trabalho de verdade, com teto de 2000) acaba vendo o intervalo passar; com 0 ou 1 hora o excluído continua fora em 60 `forward`.
- **Limites declarados:** o teto de 2000 `forward` e o "1 ms" dependem da máquina não ser mais lenta que isso por chamada (o laço sai assim que o dispositivo reentra); as pontes provam só argumentos e valor guardado.

## D-076 — Ativações sigmoide e GELU no `dense` (2026-11-21, item "outras ativações (sigmoide, GELU)", D-034 e D-066)

- **Decisão:** `Activation` ganha `sigmoid = 2` e `gelu = 3` (valores fixos: vão no protocolo e na API em C, `RODA_ACT_SIGMOID`/`RODA_ACT_GELU`; Python: `"sigmoid"`, `"gelu"`). Valem em `dense` de f32, f16 e bf16, na CPU, no Vulkan e pela rede, em `ResidentModel` e `LayeredModel`.
- **Fórmulas (o contrato, `roda::activation_apply`):** sigmoide `1 / (1 + exp(-v))`; GELU **pela aproximação da tangente hiperbólica**, `0,5 v (1 + tanh(sqrt(2/pi) (v + 0,044715 v^3)))`, calculada como `v / (1 + exp(t))` com `t = -2 sqrt(2/pi) (v + 0,044715 v^3)` (a mesma coisa, sem `tanh`). **Não é o GELU exato** (o da função de erro): `torch.nn.GELU()` e o `gelu` padrão do Keras são exatos; só `approximate="tanh"` coincide. Por isso os adaptadores **não** mapeiam GELU sozinhos.
- **Limites e especiais:** o expoente `t` é cortado em ±88 (`exp(88)` = 1,6e38 cabe em float32; mais que isso o `exp` do shader seria indefinido): `t > 88` vale 0, `t < -88` vale 1 no sigmoide e `v` no GELU. Isso dá GELU(+inf) = +inf, GELU(-inf) = 0, sigmoide(±inf) = 1 e 0, sem `inf * 0`. NaN atravessa (as comparações são falsas e `exp(NaN)` é NaN). Um valor muito negativo cujo resultado exato é minúsculo e não zero sai 0 (diferença abaixo de 1e-37).
- **Meia precisão:** sigmoide e GELU valem sobre a soma em float32 (CPU: double), **antes** do arredondamento, que continua único; a ReLU segue depois dele (D-066).
- **Tolerância (o `exp` e a divisão são do driver):** f32 `4e-6 * (1 + |esperado|)`; meia precisão 1,5 ulp relativo do tipo (2^-10 no fp16, 2^-7 no bf16) mais 2e-4 absoluto. A CPU de referência calcula em double.
- **Vulkan:** `flags` das push constants guarda o código da ativação nos bits 1 e 2 (a ReLU, 1, fica no bit 1 como era); `dense.comp` e `dense_half.comp` regerados (`make shaders`, glslang 15.1.0). A função se chama `activate_smooth` porque `smooth` é palavra reservada em GLSL.
- **Rede:** `kProtocolVersion` 10 → 11: o formato é o mesmo, mas um servidor 10 recusaria as ativações novas; o servidor valida com `activation_known` (agora 0 a 3), e os casos hostis passaram a testar 4, 5 e 255.
- **Fora desta decisão:** mapear `nn.Sigmoid`/`nn.GELU(approximate="tanh")`/`activation="sigmoid"` nos adaptadores (precisam de PyTorch/TensorFlow para testar); GELU exato; softmax (não é por elemento); outras (tanh, swish).
- **Limites declarados:** conferido na CPU e no lavapipe (llvmpipe); o `exp` e o `tanh` de RADV e NVIDIA têm outra precisão: a tolerância acima é a do lavapipe com folga, **não** foi medida numa GPU real.

## D-077 — Relógio injetável na readmissão por tempo, e toda tentativa conta (2026-12-23, complemento de D-075)

- **Contexto (fato):** duas sessões fizeram `readmit_interval_ms` em paralelo (PR #33 e PR #34), com a mesma API. Vale a versão do PR #33 (D-075), inclusive o setter que reinicia a contagem; desta ficou só o que faltava lá.
- **Correção:** D-075 diz que a hora é gravada a cada tentativa, mas o código só gravava nas disparadas por tempo. Agora a gravação mora no miolo comum (`readmit_locked`): por tempo, por contagem (`readmit_every`) e `readmit()` manual reiniciam o intervalo.
- **Relógio:** `LayeredOptions::clock_ns` (`std::function<int64_t()>`, só C++; vazio = `steady_clock`; monotônico, sem exceção, chamável de várias threads). O teste confere o limite exato, sem depender da velocidade da máquina. O teste de D-075, com o relógio de verdade, continua.
- **Limite declarado:** C e Python não expõem o relógio.
