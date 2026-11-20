# RODA — guia para quem trabalha no código (Claude e afins)

Runtime em C++20 para coordenar GPUs heterogêneas (AMD RX 5700 + NVIDIA RTX 4050 no começo).
O plano, as fases e as regras gerais estão em `plan.md` (documento vivo, versão no topo).

## Leia antes de mexer

- `plan.md` — visão, fases, segurança. Mudou fase, escopo ou ferramenta? Atualize o plano e o
  histórico de alterações dele (seção 12) no mesmo commit.
- `docs/PENDENCIAS.md` (o to-do) e `docs/HISTORICO.md` (o que saiu dele): veja abaixo.
- `docs/DECISOES.md` — decisões D-NNN. Decisão nova entra lá **antes** de ir para o código.
- `docs/architecture.md` — onde fica cada coisa, contratos e posse de memória.
- `docs/hardware-matrix.md` — o que foi testado em qual hardware. **Nunca** marque uma GPU ou
  API como suportada sem um teste rodado nela (regra 7 do plano).
- `docs/FERRAMENTAS.md` — cada comando do Makefile e de `tools/`, com exemplo rodado.

## Regras que vêm do plano (não negociáveis sem o dono)

- **Nada privilegiado:** não instale, remova ou altere driver, kernel, firmware, bootloader,
  biblioteca do sistema nem regra do sistema na máquina do dono. Scripts do projeto não usam
  `sudo`. Se algo exigir, escreva o comando, o rollback, e o dono roda.
- **Não mascare falhas:** backend sem API = `unavailable` com o motivo; teste sem hardware sai com
  77 (pulado no CTest), nunca 0. Um erro nunca vira sucesso no caminho.
- **Separe fato, inferência e hipótese** em documento, commit e relatório. "Testado no lavapipe" ≠
  "funciona na RX 5700".
- **Rede (Fase 4, D-009):** autenticar pares, validar e limitar mensagens, nunca execução
  arbitrária. Operação nova no protocolo: tipo novo em `MsgType` (o número é do protocolo; não
  reaproveite), leitura com `ByteReader` exigindo `done()`, limite conferido **antes** de alocar,
  caso hostil em `tests/test_transport.cpp` e mutação conferida (o teste tem de cair sem a defesa).
  Mudou o formato? Suba `kProtocolVersion`.

## To-do e histórico (regra)

- O to-do é `docs/PENDENCIAS.md`; só guarda o que **falta**.
- Concluiu um item? No mesmo trabalho: apague-o de lá e escreva a entrada `H-NNN` **no topo** de
  `docs/HISTORICO.md` (data, item, commit, o que mudou e o mecanismo, como foi conferido — o teste
  que falha sem a mudança — e o que **não** foi conferido). O hash vem do commit do código; a
  entrada pode ir num commit logo depois.
- Feito em parte: a parte feita vai para o histórico; o item fica com o que falta e aponta a entrada.
- Achado fora da lista também ganha entrada.
- `CHANGELOG.md` (quando existir): **proponha a entrada e deixe o dono decidir**; não escreva sozinho.

## Código

- **Módulo = `.hpp` (contrato) + `.cpp`.** Interface pública em `include/roda/`; tudo fora do
  contrato fica num `namespace {}` anônimo.
- **Backends isolados:** cabeçalho de API (Vulkan, CUDA, HIP, OpenCL) só dentro de
  `backends/<nome>/`. O núcleo não conhece API nenhuma. Backend novo: `make_<nome>_backend()` em
  `backend.hpp`, um stub quando não compilado (aparece como `not_built`), uma linha em
  `Registry::with_default_backends`, `conformance_<nome>` em `tests/CMakeLists.txt` e linha na
  matriz de hardware.
- **Loader carregado na hora** (`dlopen`), nunca ligado na build: o binário abre em qualquer
  máquina (D-003).
- **Erros:** a API pública devolve `Status`/`Result`, sem exceções. Validação de argumento mora na
  classe base (`Device::write` etc.), para todo backend errar igual.
- **Números com nome:** nada de número solto em conta; `constexpr` com Doxygen dizendo unidade e
  faixa (`kFenceTimeoutNs`, `kVkBudgetFraction`).
- **Doxygen em português** em todo símbolo público e em todo `static`/anônimo: `@brief`,
  `@param`, `@return`; `/**< */` em cada campo e enumerador; `@file` no topo de cada arquivo;
  nada entre o bloco e a declaração. Todo número com unidade e faixa; diga o que NULL/0/vazio faz.
- **Shader:** fonte GLSL em `backends/<b>/shaders/`, SPIR-V embutido em `.spv.inc` gerado por
  `make shaders`; os dois no mesmo commit (testes `vulkan_spirv_current_<shader>`).
- **Texto:** documentos, comentários e commits em português; texto do programa (CLI, mensagens do
  `--help`) em inglês (D-004). Mensagens de `Status::message` também em inglês (H-024; o teste `tools_status_english` barra português). Logs (`log(...)`) ainda em português.

- **Ponte de ML (D-021):** a ordem das camadas é C++ (`roda::matmul`) → C (`roda_c.h`, sem exceção nem tipo de C++ na
  fronteira; código = valor de `Errc`) → Python (`python/roda`, NumPy) → adaptador por framework. Função nova na API em C
  entra também no `_load` do Python (com `argtypes`) e em `tests/test_capi.cpp`. Framework novo = arquivo novo em
  `python/roda/`, caso novo em `tests/python_test.py` (sai 77 sem o framework) e linha na matriz só depois de rodar.
  Docstrings em português; mensagens de exceção em inglês.

- **Tipos de dado (D-026):** o tipo (`DType` em `dtype.hpp`, valores fixos) é argumento da operação, não do `Buffer`. Operação
  nova com tipo: capacidade em `DeviceInfo` anunciada pelo backend e conferida na base, tipo em `MsgType` novo (protocolo), caso
  hostil em `test_transport.cpp`, conformidade com NaN e infinito, e comparação contra um oráculo **independente** (não contra o
  código testado). Resultado de meia precisão: tolerância de 1 ulp do tipo (o `packHalf2x16` de um driver pode arredondar para
  zero); entradas escolhidas para a soma ser exata permitem exigir bit a bit onde o arredondamento é do RODA.

## Documentos em dois idiomas (D-030)

- A fonte é o português. Os documentos **principais** (`tools/mk docs list`: `README`, `CONTRIBUTING`, `SECURITY`, `USO`,
  `CONECTAR`, `cabo-direto`, `rede`, `FERRAMENTAS`, `recovery`, `hardware-matrix`, `pendrive`, `VIABILIDADE`, `architecture`, `testing`) têm a versão em inglês em `docs/en/<mesmo nome>.md`.
- **Mudou um deles? Atualize o inglês no mesmo commit** e rode `tools/mk docs stamp <fonte>`. O teste `docs_english_current`
  (dentro do `make check`) falha enquanto a soma da primeira linha da tradução não bater com a fonte. O `stamp` não lê o
  texto: carimbar sem traduzir é mentir para o teste.
- Documento principal novo: entra em `DOCS` (`tools/docs.sh`) junto com a tradução. Decisões, histórico, pendências, plano e
  este arquivo ficam só em português.
- Saída colada de programa não se traduz: fica como foi impressa, com uma frase em inglês dizendo o que ela mostra.

## Makefile e ferramentas

- `make help` lista tudo por seção (`##@ Seção`); todo alvo com `## descrição` está no `.PHONY` e
  termina com as variáveis que lê, em maiúsculas: `(DEVICE, ELEMENTS)`.
- **Todo comando que o projeto oferece aparece no `make help`** (teste `make_help_lists_targets`
  confere `.PHONY`, o help e que todo `tools/*.sh` tem alvo). Script com opções aceita `-h/--help`.
- Opção depois do alvo: `tools/mk info --json` (põe o `--`); no Makefile, palavras depois de
  `info`/`selftest`/`inventory` viram `ARGS`.
- Comando novo ou alterado atualiza `docs/FERRAMENTAS.md` no mesmo commit, com exemplo rodado.
- Toda opção nova do `roda` entra em: `main.cpp` (com faixa de valores), `kUsage` (o `--help`),
  um caso em `tests/cli.cmake` (valor fora da faixa sai com 2) e, se fizer sentido, uma variável
  no Makefile. O `cli_cases` falha se uma opção ou `RODA_*` lida no código faltar no `--help`.

- **Compilador:** o código usa `<format>`, que só existe a partir do **GCC 13** (Clang 18 testado com
  libstdc++ 13). Nunca escreva "GCC 12" em documento. Pré-requisito novo vira verificação no
  `tools/preflight.sh` **por teste de compilação**, não por número de versão.
- Scripts que o dono roda sozinho numa máquina nova (`preflight`, `bundle`, `report`) são só leitura,
  sem `sudo`, e **imprimem** o comando de instalação em vez de executá-lo. Tudo que sai deles passa
  pelo `sanitize.sh`. Teste novo deles em `tests/tools_test.sh`, com mutação conferida.
- **Única exceção (D-019, autorizada pelo dono):** `tools/link.sh apply`/`undo` cria e apaga **só** a conexão
  `roda-direto` do NetworkManager, sem `sudo`, perguntando antes. Não estenda isso a outra mudança de sistema sem o dono.

- **Ferramentas de terceiros (D-023):** o que o projeto baixa para usar (llama.cpp, `glslc`, modelos) vai para `.tools/`
  (fora do git), com versão ou soma conferida, por `apt download` + `dpkg -x` quando for pacote. Nunca `apt install`.
- **Máquina de pouca memória:** o notebook do dono tem 8 GB. Compilação pesada usa poucos processos (`JOBS=2`,
  `llm.sh --jobs 2`), uma de cada vez; modelo grande roda com `--mem-limit-mib`. Uma build com `-j 10` já derrubou a sessão.

## Arquitetura e regras de trabalho (o dono pediu que fiquem aqui, mesmo se outro documento atrasar)

- **Precedência e erros (D-041, regra do dono):** todo comando do projeto (alvo do Makefile, script de `tools/`, CLI `roda`, pacote do
  Windows) confere os passos anteriores de que depende. Se faltar um, a mensagem diz **o quê**, **qual comando rodar antes** e **por quê**,
  no formato `FALTA <o quê>: antes, <comando> (<por quê>)` (scripts) ou `roda: before this, ...` / `roda: hint: ...` (CLI, em inglês). Nunca
  só "erro" nem só o motivo técnico. Divisão: a **biblioteca** explica a causa (`Status`); quem conhece o `make` (CLI, scripts) diz o passo
  anterior. No Makefile, o antecessor barato vira **dependência** (ex.: `quiet-build`), para nem precisar avisar. Pré-requisito novo = caso
  no teste (`tests/tools_test.sh` ou `tests/cli.cmake`) que confere a frase do passo anterior, com mutação conferida. O cabeçalho de cada
  script lista a ordem dos pré-requisitos (ex.: `tools/resumo.sh`).
- **Camadas:** núcleo (C++, sem API de GPU nem de sistema) → plataforma (o que muda por sistema) → backends → pontes (C, Python) →
  aplicações (CLI, interface) → ferramentas e empacotamento. Cada camada só conhece as de baixo. A reorganização das pastas por essas
  camadas é a **D-039 (proposta, esperando o dono)**: até ele decidir, não mova pastas.
- **Sistemas (D-036):** `#ifdef _WIN32` só na camada de plataforma (hoje `src/transport/sock.hpp`, `crypto.cpp`, `cpu_backend.cpp`); o resto
  do código é igual nos dois sistemas. O Windows é compilado aqui com MinGW (`cmake/mingw-w64.cmake`, `make win-package`) e conferido no
  Wine; **Wine ≠ Windows**: nada vira "testado no Windows" sem rodar lá. Os pares origem → alvo e o estado de cada um ficam em `PENDENCIAS.md`.
- **Portátil e seguro:** nada é instalado (nem no Windows: pasta portátil); a chave **nunca** entra em pacote; comando que pede
  root/administrador na máquina do dono é **mostrado** com o desfazer, nunca executado. Toda superfície nova (porta, arquivo, comando de
  sistema) atualiza a seção de segurança do `SECURITY.md` (pt e en) no mesmo commit, inclusive o que **falta**. Sigilo na rede: "por enquanto
  não" (só cabo direto); antes de sair do cabo, o item volta.
- **Padrão das máquinas (D-040):** cabo direto `192.168.50.0/24` com IP fixo (`.1` quem empresta, `.2` a origem, `.3`+ as próximas) e toda placa no
  perfil de **desempenho máximo** (AMD: `high`, medido 2,6×). No desktop **ao vivo**, `sudo` para IP fixo e `high` é permitido, perguntando antes.
- **Interface (D-037):** Dear ImGui, compilado junto, chamando a biblioteca por dentro; sem porta nem HTTP.
- **Release e CI:** a build sai daqui (Linux e Windows por MinGW) e vai ao GitHub como **pré-lançamento** (`v0.1.0-alpha.N`) até rodar no
  hardware real; "beta" só depois disso. O CI fica **pausado** (`CI_ENABLED=false`) e só roda quando o dono pedir (`make ci ARGS=run`);
  nunca `resume` por conta própria.
- **Comandos para o dono:** prontos para o **zsh** (sem variável que precise de divisão em palavras; para o desktop, `make link-desk CMD=...` e
  `make link-push FILES=...`), cada um gravando em `experiments/<rodada>/` para eu ler depois. Arquivo de leitura na raiz: `make resumo`
  (`resumo-*.txt`, fora do git).
- **Makefile, até a D-039 ser decidida:** alvo novo = **um** comando (`domínio-ação`), receita de uma linha, lógica no script; script só quando
  há lógica de verdade; nada de script que só chama outro script. Abstração que esconde um comando simples é defeito, não conveniência.
- **Includes e imports sem uso (regra do dono, 2026-11-15):** todo arquivo que eu tocar (C++, C, Python, shell) sai sem `#include`,
  `import` ou `source` que não é usado nele; ao mexer num arquivo, confiro os dele. Critério do C++: o arquivo usa um símbolo
  declarado no cabeçalho (inclua o que usa, mesmo que venha por tabela de outro cabeçalho; tire o que não usa). Cabeçalho de sistema
  só dentro do `#if` do sistema que o usa. Hoje não há `clang-tidy` nem `include-what-you-use` na máquina: a conferência é à mão e a
  compilação (`make check`, com o Windows em `make win-package`) prova que nada faltou. Pendente: `clang-tidy` com
  `misc-include-cleaner` em `.tools/` (D-023) e um alvo que rode, para a conferência deixar de ser à mão.
- **Git (regra do dono, revista em 2026-11-18):** o agente **faz** `git add`, commit e push, **só na branch da sessão** (nunca em `main`, nunca
  force-push), e abre o PR em rascunho. **Continuam do dono:** tag, release, merge e `make ci ARGS=run/resume`. Um commit por assunto, mensagem em
  português. Entrada do `HISTORICO.md` leva o hash do commit do código (pode ir num commit logo depois).
- **Ciclo de cada etapa:** decisão (se nova) → código → teste que falha sem a mudança (mutação conferida) → `make check` → documentos
  (`HISTORICO`, `PENDENCIAS`, `FERRAMENTAS` pt+en se mudou comando) → **um** commit de um assunto só, na branch da sessão. "Faça N etapas" = N ciclos completos.
  No fim da resposta: o que foi feito (commit), o que **não** foi conferido e o próximo passo.

## Verificar antes de dar por pronto

```sh
make check        # GCC Release + Clang Debug -Werror + build sem Vulkan, todos com testes
make debug && ctest --test-dir build-debug   # ASan/UBSan
make vk-validate  # Vulkan sob as validation layers (precisa de vulkan-validationlayers)
make tsan         # ThreadSanitizer (mexeu no runtime ou em qualquer coisa com thread)
```

- Toda mecânica nova ganha um teste que **falha sem ela** (desfaça a mudança e confira).
- Mexeu no backend Vulkan: rode `make vk-validate` (com e sem staging) e diga no relatório em
  qual driver rodou (lavapipe ≠ RADV ≠ NVIDIA).
- Teste com tempo (runtime): nunca dependa de `sleep` para ordenar eventos; ocupe o dispositivo
  com uma tarefa explícita ou espere um contador (`FaultDevice::ops`), como em `test_runtime.cpp`.
- Benchmarks (Fase 3+): registre ambiente, versão, comando, repetições e variabilidade; um
  benchmark só não prova desempenho geral.
