# Testes

`make test` roda tudo pelo CTest; `make test TEST='conformance|cli'` filtra; `make test-help`
lista. Teste de dispositivo que não acha o hardware sai com **77** e aparece como
**pulado** (`SKIP_RETURN_CODE`), nunca como "passou".

| Teste | O que cobre | Falha quando |
|---|---|---|
| `core` | `Status`/`Result`, `summarize` (média, desvio amostral, mediana, NaN ignorado), log, registro com backends falsos (`unavailable` com motivo, `not_built`), validação de `Device` e orçamento, SAXPY da CPU com valores à mão | um erro vira sucesso, orçamento não é devolvido, validação some |
| `runtime` | `Runtime` com o backend falso (`tests/fault_backend.hpp`): colocação explícita, fila compartilhada dando mais tarefas ao mais rápido, `device_lost` tira o dispositivo e a tarefa vai a outro, sem nova tentativa o erro chega ao chamador, memória (total e livre), filtro de software, `cancel_pending`, exceção na tarefa; e 24 tarefas nos dispositivos reais | uma regra de D-008 quebra |
| `transport` | SHA-256 (vetores do NIST, inclusive 1 milhão de "a"), HMAC (RFC 4231, casos 1, 2 e 6), `ByteReader` contra entrada mentirosa; servidor real em 127.0.0.1: saxpy/copy/fill remotos com pedaços de 64 KiB, `transfer` local↔remoto, runtime com remoto, erro remoto com o código certo, buffer liberado no servidor; chave errada (cada lado confere o outro: cliente sem chave e servidor falso), HMAC adulterado, quadro acima do limite, lixo HTTP, limite de conexões, servidor mudo (prazo), servidor que cai (device_lost em < 2 s) | uma regra de D-009 quebra |
| `transport` (caso "reconexão") | servidor cai; `probe()` com ele fora do ar mostra `unavailable` com o motivo e some com o dispositivo; com o servidor de volta na mesma porta, `probe()` traz o dispositivo e uma operação funciona | `probe` não fecha os dispositivos antigos ou não atualiza o estado (conferido: as duas mutações derrubam o teste) |
| `transport` (caso "recusada") | porta sem ninguém escutando: o motivo diz `Connection refused` e sugere checar o `roda serve` (antes era só "erro no socket"; o caso falha sem a correção) | mensagem genérica volta |
| `tools_preflight_ok` / `_missing` / `_old_cxx` | `tools/preflight.sh`: passa onde compila; sem cmake e compilador sai 1 com FALTA e imprime o comando sem rodá-lo; com um `g++` falso que recusa `<format>` e `vulkan.h` (como o GCC 12) sai 1 acusando os dois | o teste do `<format>` vira texto fixo (conferido: o `_old_cxx` cai) |
| `tools_bundle` | pacote com código, `docs/` e `tools/`; **sem** `build/`, `.git`, `inventory/` nem uma `.key` criada de propósito; extrai, `cmake` configura e a soma confere | ignorados entram no pacote (conferido: tirar `--exclude-standard` derruba) |
| `tools_report` | `--quick --stdout` tem todas as seções, `PASS cpu:0`, e **passa pelo sanitize** (finge que o rótulo é o hostname e confere que sumiu); sem binário sai com 1 | o relatório sai sem higienizar (conferido) |
| `tools_reverse_*` | `tools/reverse.sh` (REA e Craft Anything opcionais, D-012): `check` só leitura; Node fora das faixas do REA recusado (20, 23, 22.0.0...); `install` sem `--yes` e sem terminal recusa sem chamar o `npm`; com `--yes` usa `npm --prefix` local, versão fixada, sem `-g` e sem rodar `rea setup`; tudo com um `npm` falso | trava de confirmação, `--prefix`, `rea setup` ou faixa de Node removidos (conferido: 5 mutações, cada uma derruba o teste certo) |
| `tools_experiment_*` | `tools/experiment.sh` (D-011) com um `roda` falso: `--dry-run` sem binário e sem criar nada; cargas L1 a L4 com as opções certas (`--iters 32` só na L4, ruído com `--noise-repeat`); opções globais do `--remote` antes do comando e só nas execuções remotas; higienização; resumo; uma falha não interrompe o plano (sai 1) | conferido por 7 mutações (L4 sem `--iters`, sem sanitize, falha aborta, globais depois do comando, remoto vazando no local, `--dry-run` executando, ruído com repeat errado) |
| `cli_util` | contas puras da CLI (`tests/test_cli_util.cpp`): a referência do GEMM (2x2 conferida à mão, A*B ≠ B*A, NaN e tamanho errado contam como erro), a conferência do saxpy com 1 e com várias passadas (arredondamento acumulado aceito, uma passada a menos e elemento estragado recusados, NaN conta como erro) e o teto de sobreposição do `bench` (fórmula, simetria, entradas sem medida) | conferido: ignorar `iters`, trocar `min` por `max` e tirar a tolerância de acúmulo derrubam o teste |
| `cli_cases` (`stability`, `split`) | faixas e opções de outro comando saem com 2; `stability` na CPU lê sensores de uma árvore de sysfs falsa (`RODA_SYSFS_ROOT`), conta erros e uma iteração estragada tem de sair com 1; `split` com 3 pedaços no mesmo dispositivo monta o resultado e um pedaço estragado tem de sair com 1 | conferido: sem a conferência (stability e split), erro de operação não contado, `--seconds` e `--parts` sem faixa, exit 0 com erros, pedaço lido no deslocamento errado |
| `cli_util` (sensores e divisão) | `read_sensors` numa árvore falsa (milésimos de grau, nome ausente, valor não numérico ignorado, linha `*` do clock, conectores `card0-DP-1` ignorados); `split_ranges` (contíguos, somam n, proporcionais, pesos zero e NaN, sobra no último); `speed_weights` e `part_weights` (o que um teste com um dispositivo não distingue) | conferido: 9 mutações (unidade, `*`, conectores, não numérico, sobra, rodízio, peso invertido, falha com peso...) |
| `cli_util` (sensores por endereço PCI) | duas placas do mesmo modelo numa árvore falsa de sysfs: pelos IDs as leituras se misturam; pelo `PCI_SLOT_NAME` do `uevent` cada uma vê só as suas (D-054) | o endereço é ignorado (conferido: o teste cai) |
| `transport` (endereço PCI na lista) | ida e volta do endereço; 100 bytes recusados sem alocar; o limite de 32 passa (D-054) | o limite some (conferido: o teste cai) |
| `cli_util` (duplicação no spread) | dois dispositivos falsos e um portão no saxpy do lento: a duplicata vence com a original ainda parada, cada tentativa escreve só na posição dela, a conferência lê a da vencedora, e tentativa fora da faixa é erro; `saxpy_mismatches` com resultado ausente ou cortado conta tudo como errado (antes lia fora do vetor) | conferido por 5 mutações (ler sempre a tentativa 0, escrever sempre na posição 0, runtime sem duplicação, conferência sem o teste de tamanho, tentativa fora da faixa aceita). **Não cobre** o `run_case` trocar `submit_hedged` por `submit`: essa mutação passa |
| `cli_cases` (`--policy hedge`) | a política e a linha das duplicatas no texto, os contadores no JSON, nada disso sem a opção, e um resultado estragado ainda sai com 1 | a opção não liga a duplicação (conferido) |
| `capi` (tensor residente) | `roda::ResidentMatrix` e `roda_tensor_*` (D-033): mesmo resultado da `matmul` (bit a bit no mesmo dispositivo), **um envio por dispositivo** em várias contas e blocos, cópia dos dados no host, a memória do dispositivo sobe ao usar e volta com `release`/destruição, B que não cabe dá `out_of_memory` sem deixar nada, matriz movida, tensor de outro contexto, e as duas ordens de destruição (tensor antes ou depois do contexto) | conferido por 8 mutações (reenviar B em toda tarefa, não guardar, usar os bytes do chamador, `release` sem soltar, matriz movida aceita, reserva contando B, tensor de outro contexto aceito, `roda_destroy` sem deixar órfão; esta última o teste acusa **travando** até o prazo de 120 s) |
| `python_resident` | `Context.tensor`/`Tensor`: o mesmo, pelo NumPy; num `roda serve` em loopback, 3 contas = 1 envio; tipos misturados, tensor fechado, de outro contexto ou de contexto fechado são `ValueError` | conferido por 3 mutações |
| `python_torch` (pesos residentes) | `roda.torch.Linear` guarda os pesos, não recria o tensor sem motivo, e **recria quando os pesos mudam no lugar** (`mul_`, `load_state_dict`); `weight.data` é o limite documentado e `refresh()` o resolve; `resident=False` | conferido: chave sem a versão do peso e tensor recriado a cada chamada derrubam. Pulado (77) sem o PyTorch |
| `tools_*_args` | opções inválidas saem com 2 | — |
| `docs_english_current` | a árvore **real**: cada documento principal (D-030) tem a tradução em `docs/en/`, com a soma da fonte de hoje na primeira linha e os links dos dois lados | um guia mudou e a versão em inglês não (conferido: uma linha a mais em `docs/USO.md` derruba) |
| `tools_docs_args` / `_check` / `_stamp` | `tools/docs.sh` numa árvore falsa: em dia passa; tradução ausente, fonte alterada, marcador de outra fonte, link faltando de cada lado e órfão em `docs/en/` saem com 1 e o motivo certo; o `check` não escreve; o `stamp` regrava só a primeira linha, só das fontes pedidas, e não cria tradução | conferido por 11 mutações (H-026); **não** confere que o inglês diz o mesmo que o português |
| `remote_two_processes` | `roda serve` e `roda --remote ... selftest` em **processos separados**; chave errada recusada e contada; permissão 0600; keygen não sobrescreve; Ctrl+C encerra limpo; `--remote-timeout-ms 700` contra um servidor **congelado** (`SIGSTOP`) desiste em poucos segundos, e não nos 30 s padrão | o prazo não chega ao cliente (conferido: ignorar a opção leva 30 s e o teste cai) |
| `conformance_all` | o mesmo teste de alto nível em **todo** dispositivo aberto: SAXPY de 1 a 4 194 369 elementos, deslocamentos, x e y no mesmo buffer, `copy`/`fill` (com as recusas), relógio do dispositivo, `transfer` nos dois sentidos com pedaços incompletos, orçamento, buffer de outro dispositivo | qualquer elemento fora da tolerância em qualquer dispositivo |
| `conformance_all` (`reduce_sum`, `gemm`) | em todo dispositivo: soma (1 a 2^20 elementos, também gravando no próprio buffer de x, soma vazia = 0) e GEMM (dimensões de 1x1x1 a 100x100x100, `k = 0` zera, `m = 0` não mexe), recusas (`c == a`, buffer pequeno, dimensões que estouram) e o limite de multiplicações; **backend sem a operação é registrado como "NÃO IMPLEMENTADO", nunca como sucesso silencioso** | resultado errado (conferido: A transposta na CPU, soma vazia, `c == a`, limite) |
| `transport` (casos "hostis das operações novas" e remoto) | `reduce_sum`/`gemm` pela rede com o mesmo resultado da CPU; handles inexistentes, bytes a mais, pedido truncado, dimensões e `n` que estouram e o limite de multiplicações: sempre erro, nunca travar nem calcular, e a sessão segue viva | cai sem cada defesa (conferido: sem limite, sem `done()` em gemm e em reduce_sum, sem checagem de overflow, n e k trocados no cliente) |
| `conformance_cpu` / `conformance_vulkan` | só um backend; pula sem dispositivo | idem |
| `conformance_vulkan_staging` | Vulkan com `RODA_VULKAN_FORCE_STAGING=1`: caminho de cópia de uma placa dedicada | cópia por staging quebrada (conferido: tirar o `vkCmdCopyBuffer` só derruba este) |
| `conformance_vulkan_write_combined` | Vulkan com `RODA_VULKAN_ASSUME_WRITE_COMBINED=1`: buffers mapeados tratados como sem cache de CPU, então escreve pelo mapeamento e lê por intermediário, a combinação da RX 5700 (RADV) que o lavapipe sozinho não exercita (D-031) | leitura por intermediário quebrada (conferido: tirar o deslocamento da cópia derruba este e o `_staging`) |
| `cli_cases` (leitura do Vulkan) | o log de depuração diz o caminho de cada leitura: com cache, direto do mapeamento; com a variável acima, **nunca** direto e sempre por intermediário | o defeito de H-013 volta (conferido: ler direto de mapeamento sem cache derruba; ignorar a variável derruba) |
| `core` (orçamento) | dispositivo falso que arredonda a alocação a 1024 bytes: o orçamento desconta o alocado (`Buffer::allocated_bytes`), recusa quando o arredondado não cabe sem deixar reserva, devolve o alocado ao destruir e o pico não conta tentativa recusada (D-031) | conferido por 5 mutações no núcleo |
| `conformance_*` (orçamento) | em todo dispositivo: `memory_in_use` sobe e desce pelo alocado, nunca menos que o pedido; no Vulkan 1 byte ocupa pelo menos 4 | o backend não informa o alocado (conferido no Vulkan) |
| `conformance_vulkan_window` | Vulkan com janela de 4096 bytes: o SAXPY divide os buffers como faria acima de `maxStorageBufferRange` | descritor sem deslocamento por janela (conferido: só este cai) |
| `vulkan_loader_missing` | loader inexistente → `unavailable` com o motivo, sem travar | o backend some ou finge que está disponível |
| `vulkan_spirv_same_generator` | os cinco `.spv.inc` vêm da mesma versão do glslang (lê a primeira linha de cada um; não precisa de glslang instalado) | um shader regerado com outro glslang (conferido: o `gemm_half` antigo faz o teste cair) |
| `vulkan_spirv_current_<shader>` (cinco) | cada `.spv.inc` bate com o `.comp`. **Com o glslang fixado de `make glslang` (`.tools/glslang/`) versão diferente é falha**; sem ele usa o do sistema e pula se não há glslang ou a versão é outra (D-058) | shader mudou sem `make shaders`; fixação fora de sincronia com os embutidos |
| `tools_glslang_args` / `_setup` / `_status` / `_spirv` | `tools/glslang.sh` com pacote falso, sem rede: soma errada descarta sem abrir (o `dpkg` nunca roda), versão errada e pacote sem o binário saem 1, sem curl diz o passo anterior, sem `sudo` nem `apt`; e a lógica do `spirv_current.cmake` (fixado vence o do sistema, outro carimbo com o fixado falha, sem o fixado pula com o passo anterior) | sete mutações derrubadas (H-086); uma sobreviveu e fortaleceu o caso (o fixado vencer o do sistema só conferia o código de saída) |
| `conformance_vulkan*` (`reduce_sum`, `gemm`) | as duas operações no Vulkan contra a conta em double; `gemm` 2100x2100x1 (mais de um despacho) e 520^3 (mais de uma submissão); `reduce_sum` com janela de 4096 bytes; capacidade anunciada bate com o comportamento | conferido por 6 mutações: deslocamento da janela, pedaço diferente do shader, base do despacho, só a primeira submissão, cópia final do buffer errado, B transposta no shader |
| `capi` (`test_policy`) e `python_numpy` (política) | `roda_set_policy`/`roda_policy_get` e `Context(policy=...)`: faixa, só antes do start, a política **efetiva** do runtime lida de volta, a conta igual; nome desconhecido é `ValueError` (D-055) | o start ignora a política, o Python não a repassa, a faixa sem checar (conferido: cada um derruba) |
| `capi` (`test_split_rows`, `test_split_model`, `test_decreasing_cpu`) | o corte das linhas em blocos: valores exatos, soma/mínimo/ordem em toda combinação pequena, limite do gemm; um **modelo** (não medição) mostra que o decrescente ajuda em umas combinações e piora noutras; a conta na CPU confere; um dispositivo falso prova que `decreasing` chega ao corte (D-056) | o `matmul` ignora a opção, o corte vira sempre igual, a soma não é acertada (conferido: cada um derruba) |
| `runtime` (`skip_slow` no `matmul`: `test_slow_devices_pure`, `test_throughput_ledger`, `test_matmul_skip_slow`) | a regra de 8× pura (limites exatos, lixo ignorado); o livro de vazão (média móvel, medida ruim ignorada, validade); com dispositivos falsos de 1 ms e 150 ms o lento fica de fora, não pega bloco e o número de blocos é refeito para o que sobra (D-057) | a opção ignorada, a vazão não gravada, blocos não refeitos, limite inclusivo (conferido: cada um derruba) |
| `runtime` (`cost_aware` no `matmul`) | rápido (1 ms) e lento (150 ms por bloco) com média conhecida: a chamada livre manda os 2 blocos ao rápido e o lento não pega nenhum; sem média, puxa (H-081) | a política vira `pull` (conferido: cai em 6 de 6 execuções) |
| `runtime` (`exclude`, `needs_gemm`) | dispositivo excluído ou sem a capacidade nunca recebe a tarefa; ninguém serve = falha na hora | o filtro some (conferido) |
| `tools_vk_validate` | teste pulado faz o `vk-validate.sh` sair com 77 e dizer que nada foi validado; VUID na saída sai com 1; falha repassa o código | pulado volta a sair com 0 (conferido) |
| `vulkan_not_built` | (build sem Vulkan) o backend aparece como `not_built` | o backend some do relatório |
| `cli_cases` | `--help`, `--version`, uso errado sai com 2 e mostra `Usage:` (inclusive opção de outro comando e faixas do bench), id inexistente sai com 1, bench na CPU dá `check: PASS` e o `overlap ceiling`; `spread --iters` e a conferência em lote (com `RODA_SPREAD_CORRUPT_TASK`, um resultado estragado **tem** de sair com 1); `--remote-timeout-ms` e `--iters` fora da faixa saem com 2; toda opção e toda `RODA_*` lida no código está no `--help` | opção nova sem ajuda, faixa não conferida |
| `cli_info_json_valid` | `roda info --json` é JSON válido e tem `cpu:0` (precisa de python3) | JSON quebrado |
| `cli_bench_json_valid` | `roda bench --json` é JSON válido, com as três fases e o resumo completo | campo ou fase some |
| `cli_selftest_cpu` | `roda selftest --device cpu:0` diz PASS | — |
| `inventory_sanitize` | fixture bruta → esperada, byte a byte (host, usuário, home, MAC, IPv4, IPv6, UUID, serial; versões, horas e endereços PCI intactos) | o filtro vaza ou come dado útil |
| `status_words_selftest` | a extração do guarda de `Status`: literal, `std::format` e repasse de `.message()` passam; mensagem numa variável, função que devolve texto e `roda::Status(...)` qualificado falham (H-080) | a recusa some (conferido: o teste cai) |
| `inventory_sanitize_tty` | num terminal de verdade (pty, pelo `script`) o `sanitize.sh` avisa no stderr de onde lê; com redirecionamento fica em silêncio; pula (77) sem `script` | o aviso some (conferido: o teste cai) |
| `inventory_runs` | o inventário roda nesta máquina, tem as seções e não contém host nem usuário | seção some, dado pessoal vaza |
| `inventory_bad_args` | opções inválidas saem com 2 | — |
| `make_help_lists_targets` | todo alvo `##` está no `.PHONY` e no `make help`; todo `tools/*.sh` tem alvo; `tools/mk` repassa `--opção`, inclusive valor com `:` (`--device cpu:0`) e arquivo existente (`--key-file roda.key`) sem sujar a saída com "up to date" (o `--json` redirecionado continua JSON puro) | comando sem atalho ou sem ajuda |

## Mutações conferidas (o teste falha sem a mudança)

Feitas em 2026-11-03, cada uma desfeita depois:

- Despacho com divisão para baixo (`count / 64`): `conformance_vulkan*` e `conformance_all` falham.
- Só a primeira fatia do despacho: `conformance_vulkan` falha (128 elementos errados em n = 4 194 369).
- Staging sem `vkCmdCopyBuffer`: só `conformance_vulkan_staging` falha (o caminho mapeado não passa por ali).
- `--label --stdout` aceito como nome: `inventory_bad_args` pegou (e o script foi corrigido).
- `make bench DEVICE=cpu:0` dava "No rule to make target 'cpu:0'": o `make_help_lists_targets` ganhou o caso e falha com o defeito de volta.
- Runtime (cada uma derruba o `runtime`): sem nova tentativa; dispositivo perdido continuar
  "saudável"; pegar tarefa sem olhar a memória **livre** (foi preciso um caso novo: o orçamento
  total sozinho não pegava); `could_run` ignorando o orçamento (trava; o `TIMEOUT` do CTest pega).
- Rede (cada uma derruba o `transport`): servidor sem conferir a prova do cliente (o primeiro
  teste **não** pegava, porque o intruso também falhava do lado dele; entrou a contagem de recusas
  do servidor); cliente sem conferir a prova do servidor; HMAC do quadro ignorado; limite de
  conexões ignorado; limite de tamanho de quadro ignorado (também não era pego; entrou o caso do
  quadro de 200 KiB).
- Kit do pendrive: o `tools_bundle` não criava a `.key` que dizia conferir, e o `tools_report` só
  detectava hostname com 3+ letras (o daqui tem 2): reforçados, depois conferidos por mutação
  (tirar `--exclude-standard`; tirar o `sanitize` do relatório). O `tools_preflight_ok` **passava**
  com o teste do `<format>` trocado por `if true` (só procurava o texto): ganhou o
  `tools_preflight_old_cxx`, com um compilador falso.
- Usuário repetido na mesma linha ("fulano fulano"): `inventory_sanitize` pegou (corrigido).

## Conferências extras

- `make check`: GCC Release, Clang Debug e build sem Vulkan, todas com `-Werror` e testes.
- `make debug` + `ctest --test-dir build-debug`: ASan e UBSan (inclui `python_asan_*`: os casos Python sem PyTorch/TensorFlow, com o runtime do ASan em `LD_PRELOAD`).
- `make tsan`: ThreadSanitizer no runtime, no transporte, no teste de dois processos e na CLI
  (sem Vulkan, porque o driver gera ruído próprio). Limpo em 2026-11-03.
- `make vk-validate`: conformidade Vulkan com as validation layers da Khronos (sincronização
  ligada), com e sem staging. Conferido que a camada está ativa: um `maxSets = 0` proposital no
  pool de descritores gera `VUID-VkDescriptorPoolCreateInfo-...`.

## Inventário: revisar antes de publicar

`tools/sanitize.sh` é rede de proteção, não garantia. Antes de copiar um arquivo de `inventory/`
para `docs/inventory/`, leia-o procurando: nome da máquina ou da rede Wi-Fi, usuário, caminhos
pessoais, números de série, endereços. O arquivo diz no cabeçalho se foi higienizado.
