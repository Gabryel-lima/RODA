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

## H-118 — 2026-12-23 — Relógio injetável e reinício em toda tentativa na readmissão por tempo (achado ao resolver o conflito do PR #34)

- **Commit:** e21546f (o merge do `main` no ramo do PR #34).
- **O que foi feito (D-077):** o PR #34 trazia um `readmit_interval_ms` igual ao de H-114 e H-115; a duplicata saiu e vale a versão de lá. Ficaram `LayeredOptions::clock_ns` e a gravação da hora em `readmit_locked`: antes, um `readmit()` manual ou por `readmit_every` não reiniciava o intervalo, ao contrário do que D-075 diz.
- **Como foi conferido:** `test_layered_readmit_interval_clock` (a 1 ns do prazo não tenta, no prazo tenta; a tentativa que falha, por tempo ou manual, reinicia). Mutações: sem o reinício, contar só a tentativa por tempo (o comportamento anterior) e `>` no lugar de `>=` derrubam o teste. GCC Release, Clang Debug e sem Vulkan, com `-Werror`: só falha `tools_preflight_ok` (o container não tem os cabeçalhos do Vulkan). ThreadSanitizer no `layered`: ok.
- **O que não foi conferido:** o reinício pela tentativa por contagem (`readmit_every`) não tem teste próprio (passa pela mesma função); dispositivo real e Wi-Fi.
- **O que ficou:** nada novo.

## H-117 — 2026-11-21 — Ativações sigmoide e GELU no `dense` (item "outras ativações (sigmoide, GELU)")

- **Commit:** 5e18406.
- **O que foi feito (D-076):** `Activation::sigmoid = 2` e `gelu = 3`; `activation_apply` (contrato e CPU), `dense.comp` e `dense_half.comp` regerados (o código da ativação nos bits 1 e 2 das push constants), `RODA_ACT_SIGMOID`/`RODA_ACT_GELU`, `"sigmoid"`/`"gelu"` no Python, `kProtocolVersion` 11, `LayeredModel` valida com `activation_known`. GELU é a aproximação da tangente hiperbólica, **não** o exato.
- **Como foi conferido (fato, CPU e lavapipe):** `check_dense_smooth` (f32, f16, bf16; oráculo independente em double, forma clássica com `tanh`; NaN, ±inf, ±100; dos dois lados da curva); round trip remoto igual bit a bit à CPU local (f32 e f16); `python_model` com GELU e sigmoide no modelo e no modelo por camadas contra o NumPy; casos hostis de rede com 4, 5 e 255. Mutações: coeficiente do GELU (4 falhas), deslocamento do código nas push constants (119), shader de meia precisão sem a ativação (26) derrubam a conformidade. Achado: `smooth` é palavra reservada em GLSL.
- **O que não foi conferido:** a precisão de `exp`/`tanh` de RADV e NVIDIA (a tolerância é a do lavapipe com folga); os adaptadores (PyTorch/Keras) não mapeiam as ativações novas (precisam das bibliotecas para testar; o GELU padrão delas é o exato, que não coincide).
- **O que ficou:** mapear nos adaptadores, tanh/swish, GELU exato (`PENDENCIAS.md`).

## H-116 — 2026-11-21 — Teste do desconhecido, primeira rodada neste container (item "Teste do desconhecido", critério 9 do plano)

- **Commit:** nenhum (só execução; o relatório vai para `inventory/`, fora do git).
- **O que foi feito:** `sh tools/preflight.sh` e `make report` num ambiente sem GPU (container: Ubuntu 24.04, 4 núcleos, lavapipe, sem `/dev/dri/renderD*`, sem `lspci`).
- **Resultado (fato):** o `preflight` saiu com "pronto para compilar (2 aviso(s))", cada aviso com o motivo e o comando a rodar; o `report` gerou 583 linhas e a ficha no topo dá os números (134 de 134 testes, 5 pulados; `selftest` PASS em 2 dispositivos; `bench` com conferência PASS) e **diz o que não foi testado** (nenhuma GPU de verdade, os 5 pulados, os 2 avisos, nada pela rede), e marca o código como **com alterações não commitadas**. Ou seja, o resultado foi "número ou não suportado com motivo", como o critério pede, para este ambiente.
- **O que não foi conferido:** isto **não** é uma máquina limpa de outra pessoa nem tem hardware desconhecido (é o ambiente de desenvolvimento, com o repositório e as ferramentas já presentes); o critério 9 de verdade pede uma máquina que o projeto nunca viu.
- **O que ficou:** **[dono]** ou alguém com outra máquina: rodar `preflight` e `report` lá (`PENDENCIAS.md`).

## H-115 — 2026-11-21 — Readmissão por tempo na API em C e no Python (parte do item "disparo por tempo")

- **Commit:** 8276844.
- **O que foi feito (D-075):** `roda_layered_set_readmit_interval_ms`/`roda_layered_readmit_interval_ms` e a propriedade `model.readmit_interval_ms`; a struct `roda_layered_opts` não mudou.
- **Como foi conferido:** `test_capi` (0 de saída, 250, UINT64_MAX, 0, NULL recusado) e `python_layered` (atribuir e ler, negativo e 2**64 recusados, modelo fechado). **Não conferido:** o efeito pelas pontes (sem injeção de falha); é o de H-114.
- **O que ficou:** nada novo.

## H-114 — 2026-11-21 — Readmissão por tempo: `readmit_interval_ms` (item "disparo por tempo")

- **Commit:** 8276844.
- **O que foi feito (D-075):** `LayeredOptions::readmit_interval_ms` e `set_readmit_interval_ms` (atômicos, relógio estável); o `forward` readmite se passaram N ms desde a última **tentativa**.
- **Como foi conferido:** `test_layered_readmit_interval`: com 1 ms o excluído que voltou reentra em alguns `forward` (laço com teto de 2000, sem `sleep`); com 0 ou 1 hora continua fora em 60; o setter vale no próximo. Mutações: sem a checagem de tempo e com o setter sem efeito derrubam o teste.
- **O que não foi conferido:** o teto de 2000 `forward` supõe que cada chamada não leve mais que alguns ms numa máquina muito lenta (o laço sai assim que reentra); só com `FaultDevice`.
- **O que ficou:** nada novo.

## H-113 — 2026-11-21 — `ResidentModel` sobe os pesos de novo depois de uma reconexão (parte do item "tensores e modelos residentes se perdem na volta")

- **Commit:** 8276844.
- **O que foi feito (D-074):** `block_task` (`model.cpp`) confere `weights.front()->lost()`; a entrada do bloco foi para antes da conferência (num remoto é a primeira chamada que reconecta).
- **Como foi conferido:** a segunda metade de `test_resident_weights_survive_reconnect`: `uploads()` 1 → 2 e resultado certo contra `double` (com ReLU e viés) depois de derrubar e levantar `roda serve` na mesma porta; sem a conferência o `forward` dá `device_lost` (mutação conferida).
- **O que não foi conferido:** Wi-Fi e placa de verdade; os adaptadores do Python (herdam, sem teste próprio).
- **O que ficou:** buffers soltos criados pelo chamador ainda se perdem (D-022 (1)).

## H-112 — 2026-11-21 — `ResidentMatrix` sobe os pesos de novo depois de uma reconexão (parte do item "tensores e modelos residentes se perdem na volta")

- **Commit:** 8276844.
- **O que foi feito (D-074):** `Buffer::lost()` (padrão false) em `device.hpp`; `RemoteBuffer` compara a geração com a da sessão; `piece_task` (`matmul.cpp`) tira o buffer morto do mapa e sobe de novo.
- **Como foi conferido:** a primeira metade do mesmo teste (`matmul` com `ResidentMatrix` contra `double`, `uploads()` 1 → 2, sem novo envio na conta seguinte). Mutações: sem a conferência na matriz, no modelo e (sem o `lost()` do `RemoteBuffer`) nos dois derrubam o teste. Achado do teste: a primeira chamada depois da queda é a que a vê e **falha**; o ping seguinte reconecta (por isso o teste chama `try_recover` duas vezes).
- **O que não foi conferido:** Wi-Fi e placa de verdade; queda **no meio** de uma conta longa (só depois da volta).
- **O que ficou:** provar a queda no meio de uma conta longa (`PENDENCIAS.md`).

## H-111 — 2026-11-21 — Retomada do lote: `resumed_rows` em C e Python (parte do item "retomar o lote de onde parou")

- **Commit:** 2ec793b.
- **O que foi feito (D-072):** `roda_layered_resumed_rows` e `model.resumed_rows`, ao lado do `LayeredModel::resumed_rows()` de H-109.
- **Como foi conferido:** `test_capi` (0 de saída, NULL = 0) e `python_layered` (0 de saída). **Não conferido:** valor maior que zero pelas pontes (sem injeção de falha); o efeito é o de H-109.
- **O que ficou:** nada novo.

## H-110 — 2026-11-21 — `readmit_every` mutável, em C e no Python (item "`readmit_every` na API em C/Python")

- **Commit:** 2ec793b.
- **O que foi feito (D-073):** `LayeredModel::set_readmit_every`/`readmit_every()` (`std::atomic`), `roda_layered_set_readmit_every`/`roda_layered_readmit_every` e a propriedade `model.readmit_every`; a struct `roda_layered_opts` **não** mudou (nenhuma decisão de ABI).
- **Como foi conferido:** `test_layered_readmit_every` agora liga o N = 2 pelo setter; `test_capi` (0 de saída, 7, UINT64_MAX, 0, NULL recusado) e `python_layered` (atribuir e ler, negativo e 2**64 recusados, modelo fechado). Mutação: setter sem efeito derruba os três.
- **O que não foi conferido:** o efeito pelas pontes (sem injeção de falha); mudar o valor **durante** um `forward` em outra thread só é seguro por ser atômico (sem teste próprio).
- **O que ficou:** disparo por tempo.

## H-109 — 2026-11-21 — Retomar o lote de onde parou depois de uma queda (item "retomar o lote de onde parou em vez de recomeçar")

- **Commit:** 2ec793b.
- **O que foi feito (D-072):** `run_pipeline` devolve `rows_completed` (prefixo do lote que o último estágio terminou) e o `forward` roda só o resto no corte novo; `LayeredModel::resumed_rows()` conta as linhas poupadas.
- **Como foi conferido (fato, dispositivos falsos):** `test_layered_resumes_the_batch`: queda do último estágio em cada operação de 8 a 79 do `fault:1`: sempre bate com o oráculo, `resumed_rows` par (micro-lote de 2) e menor que 20, e em algum ponto maior que zero; sem queda, 0. Mutações: `rows_completed = 0` → `with_resume > 0` falha; contar um micro-lote a mais → resultado errado em vários pontos.
- **O que não foi conferido:** queda de um estágio que **não** é o último (a quantidade poupada depende do agendamento; só o resultado é conferido, pelos testes de queda já existentes); com placa de verdade ou Wi-Fi; as linhas do começo e do fim saem de dispositivos diferentes (diferença de ulps, dentro da tolerância do oráculo).
- **O que ficou:** poupar também o que já passou pelos estágios intermediários.

## H-108 — 2026-11-21 — Tensor emprestado: `create_view`, `roda_tensor_create_view` e `ctx.tensor(borrow=True)` (item "a matriz emprestar os bytes do chamador")

- **Commit:** 2ec793b.
- **O que foi feito (D-071):** `State::borrowed` (span) e `data()` em `matmul.cpp`; `make_matrix` compartilhado por `create`/`create_view`; C com `make_tensor(..., borrow)`; Python mantém o array vivo no `Tensor`.
- **Como foi conferido:** `test_capi` e `python_resident`: mudar os bytes depois de criar e antes de usar muda o emprestado e **não** o copiado; NULL, dimensão 0, tipo 256/3/-1, estouro recusados; no Python, `float64`, Fortran e lista com `borrow` dão `ValueError`. Mutação: `create_view` copiando derruba os dois testes.
- **O que não foi conferido:** C/C++ não impedem o chamador de liberar a memória (só o Python a segura); modelo de vários GB de verdade (ganho de memória não medido); ASan/TSan desta rodada (ver o PR).
- **O que ficou:** nada novo; `mmap` como origem dos bytes ficou fora (D-071).

## H-107 — 2026-11-21 — Lote com B residente compartilhada: já era `matmul` sobre `count*m` linhas (item "`batch_matmul` com B residente")

- **Commit:** 2ec793b.
- **O que foi feito (D-070):** nenhuma função nova. `python_resident` ganhou a conferência de que, para `a` 3-D contra um tensor, cada item é igual à conta avulsa (bit a bit) e perto do NumPy; a pendência sai da lista com o motivo.
- **O que não foi conferido:** B residente **diferente** por item (sem uso conhecido).
- **O que ficou:** nada.

## H-106 — 2026-11-21 — `readmit` concorrente com `forward` agora tem teste, e o `make tsan` roda o `layered` (item de H-104)

- **Commit:** 0c86f95.
- **O que foi feito:** `test_layered_readmit_concurrent`: uma thread chama `forward` 40 vezes (cada um conferido contra o oráculo) enquanto a principal chama `readmit` em laço; o primeiro que passa readmite o `fault:1` (soma de retornos = 1) e o corte final é o de antes da queda. `make tsan` passou a incluir `^layered$` no `ctest -R`.
- **Como foi conferido (fato, neste container):** sem o `forward_mutex` no `readmit`, o teste sob o TSan acusa `data race` (em `std::vector<Device*>` e `std::vector<LayerPlacement>`, ou seja, no corte trocado no meio de um `forward`) e `bad.load() == 0` falha; com ele, `layered` passa limpo no `build-tsan`.
- **O que não foi conferido:** sem o TSan o teste concorrente pode passar mesmo sem a trava (a corrida depende do agendamento): o dente dele é o `make tsan`. Só `FaultDevice`.
- **O que ficou:** nada.

## H-105 — 2026-11-21 — `LayeredOptions::readmit_every`: readmissão automática a cada N `forward` (parte do item "readmissão automática")

- **Commit:** 0c86f95.
- **O que foi feito (D-069):** campo `readmit_every` (0 = nunca, o padrão); com N > 0, o `forward` chama o miolo de `readmit` (`readmit_locked`, agora compartilhado) no começo de todo N-ésimo `forward`, ignorando o erro do corte novo. Contagem de chamadas desde a criação, não tempo.
- **Como foi conferido:** `test_layered_readmit_every`: com N = 2 o excluído volta no 2º `forward` (corte `fault:0, fault:1`, `replacements` +1) e o 3º não faz nada; com 0 ele continua fora depois de dois `forward`. Mutações: sem a chamada, e contador trocado (`== 1`), derrubam o teste.
- **O que não foi conferido:** o campo **não** está na API em C nem no Python (a struct `roda_layered_opts` muda de tamanho: decisão de ABI); o custo de `try_recover` de um remoto fora do ar a cada N chamadas não foi medido.
- **O que ficou:** `readmit_every` na API em C/Python (ABI); disparo por tempo (`PENDENCIAS.md`).

## H-104 — 2026-11-21 — Sanitizadores sobre `dense` em meia precisão e `LayeredModel::readmit` (achado fora da lista: conferência de H-101 a H-103)

- **Commit:** nenhum (só execução; nada mudou no código por causa dela).
- **O que foi feito:** `make debug` (ASan/UBSan) + `ctest --test-dir build-debug` e `make tsan` na árvore com D-066, D-067 e D-068.
- **Resultado (fato, neste container, CPU e lavapipe):** ASan/UBSan: 130 de 130 testes passam (os de hardware ausente pulam, 77); TSan: 14 de 14, nenhum aviso `ThreadSanitizer` no log.
- **O que não foi conferido:** o `readmit` **concorrente** com `forward` não tem teste próprio (a trava é por construção: `forward_mutex`), então o TSan só provou que os testes existentes não correm; nenhum teste do TSan chama `readmit`. Nada disso roda em GPU de verdade.
- **O que ficou:** um teste de `readmit` em thread paralela a `forward` (em `PENDENCIAS.md`).

## H-103 — 2026-11-21 — `readmit` na API em C e no Python (parte do item "API em C/Python para `readmit`")

- **Commit:** 02e8faa.
- **O que foi feito (D-068):** `roda_layered_readmit(ctx, model, &count)` em `roda_c.h`/`capi.cpp`, `_load` com `argtypes` e `LayeredModel.readmit()` no Python; posse como a de `roda_layered_forward`; `readmitted` NULL aceito e não escrito com erro.
- **Como foi conferido:** `test_capi` (NULL, de outro contexto, nada excluído = 0 sem mexer no corte, contagem sem subir) e `python_layered` (0 sem excluídos, `forward` depois, modelo fechado = `ValueError`). Mutações: sem a checagem de dono → `test_capi` falha (2 asserts); sem a de modelo fechado → `python_layered` falha.
- **O que não foi conferido:** o caminho **com** dispositivo excluído pelas pontes (só há injeção de falha no C++); o mecanismo é o de H-102.
- **O que ficou:** nada novo além do já registrado em H-102.

## H-102 — 2026-11-21 — `LayeredModel::readmit`: voltar a usar o dispositivo que uma queda excluiu (item "voltar a usar um dispositivo que foi excluído")

- **Commit:** 8f5e385.
- **O que foi feito (D-067):** `Result<std::size_t> LayeredModel::readmit() const` (`layered.hpp`, `layered.cpp`). Pega o `forward_mutex`, e para cada candidato excluído que anuncia `recoverable()` chama `try_recover()` fora da trava de estado; os que respondem ok saem de `excluded`, os pesos são soltos, o corte é refeito com a memória livre lida na hora e `replacements()` sobe. Nada voltou = nada tocado, retorno 0. Chamada explícita: nada readmite sozinho.
- **Como foi conferido (fato, neste container):** `test_layered_readmit` (em `layered`): sem excluídos o portão fechado não é consultado e nada conta; excluído com portão em "não volta" segue fora (sem contagem); com portão em "volta" retorna 1, o corte volta a `fault:0, fault:1` (pela velocidade) e o `forward` bate com o oráculo; um segundo `readmit` devolve 0; modelo movido dá `invalid_argument`. Mutações: sem limpar `excluded` → falha (corte e contagem); sem `++replacements` → falha. **Mutação que não derruba (fato):** tirar `recoverable()` da condição não muda o resultado, porque o `try_recover` padrão já devolve `not_supported`; a guarda só evita a chamada.
- **O que não foi conferido:** a reconexão real de um `RemoteDevice` (`reconnect_window_ms`) com `readmit`; corrida de `readmit` com `forward` em outra thread (a trava é por construção, sem `make tsan` dedicado a este caso).
- **O que ficou:** API em C e Python para `readmit`; readmissão automática; está em `PENDENCIAS.md`.

## H-101 — 2026-11-21 — `dense` em meia precisão (fp16, bf16) no dispositivo, no Vulkan e pela rede (parte do item "`dense` em meia precisão")

- **Commit:** c0d15c1.
- **O que foi feito (D-066):** `Device::dense(DType, ...)` com capacidades `has_dense_f16/bf16` e hook `do_dense_dtype` (validação na base, com tamanhos em bytes do tipo e viés de n elementos); CPU (soma e viés em `double`, **um** arredondamento, ReLU depois); Vulkan: `dense_half.comp` (uma invocação por par de elementos de C, sem extensão, `RODA_VULKAN_NO_DENSE_HALF=1` tira o anúncio); rede: `MsgType::dense_dtype = 52` e `kProtocolVersion` 10 (lista de dispositivos com as duas capacidades); `roda info` mostra `dense_f16`/`dense_bf16`.
- **Como foi conferido (fato, neste container: CPU e lavapipe):** conformidade (`check_dense_dtype`) com conta à mão 2x3x2, oráculo em `double` com entradas exatas, NaN, infinito, tamanhos ímpares, viés e ReLU; `vulkan_spirv_current_dense_half`; `cli_cases`; pela rede, `transport`: round trip bit a bit igual à CPU local e perto do `double`, e casos hostis (handles e viés inexistentes, tipo 0/3/255, ativação inválida, bytes a mais, truncado, vazio, estouro, limite 2^30 recusado rápido, maior que buffer, k=0, viés igual ao destino, pedido legítimo aceito, ping final). Mutações no servidor: sem `done()` e sem a recusa de tipo derrubam o teste; as do shader/CPU (V1–V5, V8) derrubaram a conformidade.
- **O que não foi conferido:** nenhuma GPU de verdade (RX 5700, RTX 4050): o `packHalf2x16` de uma GPU real pode arredondar diferente (por isso 1 ulp no fp16); desempenho do `dense_half` não medido; `make vk-validate` só no lavapipe.
- **O que ficou:** API em C e Python, `ResidentModel` em fp16/bf16, outras ativações, medir em GPU (`PENDENCIAS.md`).

## H-100 — 2026-11-20 — `reduce_sum` do Vulkan acima de 128 MiB: o backend lê o buffer em janelas, mas nada detecta a falta delas (achado aberto de H-097)

- **Commit:** nenhum (só leitura de código e um experimento descartado; o backend voltou ao que era e foi conferido com `cmp`).
- **Pergunta (de H-097):** o `reduce_sum` conferia só que o vetor **parcial** (`n/64`) cabe no que um kernel enxerga, e o buffer de entrada de 132 MiB passou dos 128 MiB sem a validação acusar nada: por quê?
- **Resposta (fato, lido em `vulkan_backend.cpp`):** o primeiro passo do `reduce_sum` **lê `x` em janelas** de `saxpy_window_bytes()` (o `maxStorageBufferRange` do dispositivo, alinhado), uma passada por janela, e os passos seguintes operam sobre o vetor parcial, que cabe inteiro numa janela; o buffer de 132 MiB foi lido em duas janelas (128 MiB + 4 MiB). Então **não há violação da norma**, e a validação não acusar é coerente.
- **O que o experimento mostrou (fato, neste container: lavapipe com `maxStorageBufferRange` = 128 MiB; camada de validação da Khronos 1.3.275, a do pacote do Ubuntu 24.04):** com o janelamento **removido** (uma janela só, de `n` elementos, ou seja, um descritor de 132 MiB, acima do limite do dispositivo), o `conformance_big` **passou** (o lavapipe é permissivo: dá a soma exata) e o `tools/vk-validate.sh` **também saiu `ok`**, com as camadas confirmadamente carregadas (`VK_LOADER_DEBUG=layer` mostra `Insert instance layer "VK_LAYER_KHRONOS_validation"`). Ou seja, **nada que roda aqui detecta a falta do janelamento no tamanho de verdade**: nem o resultado, nem a validação.
- **Não conferido:** por que a camada 1.3.275 não acusou um descritor acima de `maxStorageBufferRange` (não investiguei: pode ser que essa versão não confira, que confira só em outro caminho, ou que o limite efetivo seja outro); uma camada **mais nova** (o pacote do Ubuntu 24.04 é de 2024); e o comportamento numa GPU de verdade cujo driver **recuse** o descritor grande (aí o teste `conformance_big` pegaria: é uma hipótese, não foi rodado).
- **O que ficou:** `PENDENCIAS.md`: nada novo além de rodar `conformance_big` nas GPUs (já pendente). Registro apenas que o janelamento do `reduce_sum` **existe, está correto e é exercitado com janelas pequenas** (`RODA_VULKAN_WINDOW_BYTES`), mas que a **necessidade** dele no limite real não é observável no lavapipe.

## H-099 — 2026-11-20 — `LayeredModel`: a exclusão só é gravada com corte novo, agora com teste (parte do item "modelo maior que a memória de uma placa")

- **Commit:** be2ff12.
- **O que foi feito:** `test_layered_exclusion_needs_a_new_cut` em `tests/test_layered.cpp` e `FaultSpec::fail_once_at` em `tests/fault_backend.hpp` (o teste arma a falha de uma operação só gravando o `ops` atual do dispositivo: sem contar operações e sem `sleep`). **Fato novo:** a pendência estimava que "precisa de 4 dispositivos"; **bastaram 3** (D0 leva 1 camada, D1 leva 2, D2 de reserva). Rodada 1: D1 cai uma vez e sem ele o corte não cabe: erro `device_lost` e nada excluído. Rodada 2: D1 voltou e o mesmo corte funciona. Rodada 3: D0 cai uma vez e D1+D2 levam as três camadas, o que só é possível porque D1 **não** foi excluído na rodada 1; resultado conferido contra o oráculo do teste. Os dois testes que já existiam não distinguiam, porque quando o corte falha ele não muda e a mesma falha se repete.
- **Como foi conferido:** a **mutação** que grava a exclusão antes de saber se o corte novo existe derruba o teste (a rodada 3 falha com `fault:0 was lost ... cannot hold the model`, 5 falhas); sem a mutação, passa. `make check`: 133 + 133 + 121 testes, 0 falhas.
- **Não conferido:** uma segunda mutação que improvisei (ignorar a falha do corte novo) fez o teste **abortar**, sem linha de falha: não conta como conferência; **placa de verdade** (só dispositivos falsos); os outros itens que a pendência ainda lista (voltar a usar um dispositivo excluído, a velocidade do corte vinda de uma medição guardada, retomar o lote de onde parou).
- **O que ficou:** `PENDENCIAS.md`: o item do teste saiu; o resto do `LayeredModel` segue.

## H-098 — 2026-11-20 — ROCm e a RX 5700 (Navi 10): conferência em fonte primária (D-065; item "ROCm/HIP e OpenCL para a Navi 10")

- **Commit:** 798d67c.
- **O que foi feito:** li dois arquivos públicos do GitHub da AMD (baixados em 2026-11-20; as somas estão no D-065). **Fato do texto:** (1) a tabela oficial de GPUs suportadas do ROCm (`system-requirements.rst`, branch `develop`) **não lista nenhuma RDNA1** e diz que GPU fora da tabela "is not officially supported by AMD": a premissa de D-014 continua certa para a versão oficial; (2) a lista do **TheRock** (a branch de desenvolvimento do ROCm, que a própria página oficial aponta para GPUs "community-enabled") marca **`gfx1010` com ✅ em Build Passing, Sanity Tested e Release Ready** (e `gfx1011`, `gfx1012`), com a ressalva do documento de que Build Passing não implica runtime funcional e de que o projeto "is not yet stable for production use". D-014 ganhou uma nota datada.
- **Como foi conferido:** só leitura de documento (não há teste: a evidência é a URL e a soma). Os trechos citados no D-065 foram copiados do arquivo baixado, não de memória.
- **Não conferido:** **o rusticl (OpenCL do Mesa) na Navi 10** (as páginas do Mesa estão bloqueadas nesta rede; os caminhos que tentei no espelho do GitHub deram 404); a **versão** do ROCm a que a tabela se refere; as notas da versão mais recente; e, sobretudo, **que a RX 5700 rode HIP com esses builds**: é **hipótese** até alguém rodar na placa. O mapeamento "RX 5700 = gfx1010" vem de D-014 (fonte secundária): **inferência**. Nada foi instalado nem executado.
- **O que ficou:** `PENDENCIAS.md`: o rusticl; **[dono]** decidir se testa o caminho TheRock na RX 5700.

## H-097 — 2026-11-20 — `conformance_big`: `gemm` no limite de 2^30 e `reduce_sum` acima de 128 MiB (D-064; item "GEMM perto do limite e `reduce_sum` de verdade: não testados")

- **Commit:** 96eb97b.
- **O que foi feito:** `tests/test_big_ops.cpp` (`conformance_big`), em **todo** dispositivo: `gemm` 1024x1024x1024 e 8192x256x512 (m·n·k = 2^30 exatos, o `kMaxGemmMacs`) e `reduce_sum` de 34 603 008 floats (132 MiB, acima dos 128 MiB de um kernel no lavapipe). Entradas escolhidas para a soma ser exata em float32: bit a bit contra uma conta em double feita no teste (oráculo independente). Imprime o tempo de cada operação. `kGemmMacsPerSubmit` **não** mudou.
- **Como foi conferido (fato, neste container: CPU e lavapipe, **não** GPU):** o teste inteiro leva **2,9 s** e tudo é exato (a crença da pendência de que "demora no lavapipe" estava errada); sob `tools/vk-validate.sh` (validation layers da Khronos, mapeado e staging) saiu `vk-validate: ok`; **ASan/UBSan: passou em 34 s; TSan: 14 de 14 testes passaram** (o `conformance_big` leva 92 s sob o TSan, dentro do `TIMEOUT 900`); `make check`: 133 + 133 + 121 testes, 0 falhas. **Mutações:** três defeitos que só aparecem nesses tamanhos (`reduce_sum` do Vulkan limitando `n` a 2^25, `gemm` do Vulkan perdendo a última submissão com `m > 4096`, `reduce_sum` da CPU somando só os primeiros 2^25) caem um a um; **com os três ao mesmo tempo, os outros 32 testes de C++ de operação passaram**: só este teste os pega.
- **Não conferido:** **nenhuma GPU de verdade** (RX 5700, RTX 4050): o tempo e a exatidão lá são do **[dono]**. **Um achado em aberto sobre o `reduce_sum` do Vulkan (inferência, não investiguei):** o código só confere que o vetor **parcial** (`n/64`) cabe no que um kernel enxerga, e o buffer de entrada de 132 MiB passou dos 128 MiB sem a camada de validação acusar nada; não sei dizer **por quê** (se o backend divide a leitura em janelas ou se o lavapipe é permissivo): numa GPU com `maxStorageBufferRange` menor isso pode se comportar diferente. **Nota de 2026-11-20: respondido em [H-100](HISTORICO.md#h-100)** (o backend lê o buffer em janelas; a pergunta que restou é se alguma coisa detecta a falta delas, e a resposta aqui é não).
- **O que ficou:** `PENDENCIAS.md`: **[dono]** rodar na RX 5700 e na RTX 4050 e ler os tempos.

## H-096 — 2026-11-20 — ASan/UBSan e TSan sobre o `main` com o código dos PRs #21 a #24 (conferências que ficavam devendo)

- **O que foi feito:** `make debug JOBS=2` e `ctest --test-dir build-debug` (ASan e UBSan) e `make tsan JOBS=2` (ThreadSanitizer) sobre o `main` no merge do #24 (d1add31), que traz o código de D-058 a D-062 (glslang fixado, guarda de `Status`, `sanitize_remote_text`, filtro das cadeias do `DeviceInfo`, `roda matmul`, ficha do `report`). Eram as duas conferências que o `CLAUDE.md` pede e que eu vinha adiando desde o #21.
- **Resultado (fato):** ASan/UBSan: **126 de 126 testes passaram**; TSan: **13 de 13 passaram** (`runtime|transport|remote|core|conformance|cli_`), sem aviso de nenhum dos dois.
- **Não conferido:** só o `main` daquele momento (esta branch muda só testes em Python, CMake e documentos, não C++ de produção); sem Vulkan de GPU de verdade (o TSan roda sem Vulkan, por desenho, e o ASan usa o lavapipe do container); o `vk-validate` não foi rodado.
- **O que ficou:** nada novo.

## H-095 — 2026-11-20 — `testing.md` em inglês e na lista de principais (D-030; último documento do item "traduzir os que ficaram só em português")

- **Commit:** 9e6b131.
- **O que foi feito:** `docs/en/testing.md` (a tabela de testes, as mutações conferidas e as conferências extras; os nomes de teste, de arquivo e de decisão ficam como estão), `testing.md` em `DOCS` (14 documentos), a fonte aponta para a tradução, o carimbo foi regravado; três links de `docs/en/` (README, FERRAMENTAS, CONTRIBUTING) que diziam "Portuguese" passaram a apontar para a tradução; a lista do `CLAUDE.md` ganhou `testing`. **Com este, todos os documentos que a pendência listava estão traduzidos.**
- **Como foi conferido:** `docs_english_current` (no `make check`: 132 + 132 + 120 testes, 0 falhas). **Mutações:** fonte mudada sem recarimbar e tradução sem o marcador: o conferidor cai nas duas.
- **Não conferido:** a **qualidade** da tradução (só eu a li; é longa e densa, com linhas de mais de 500 caracteres: o risco de um deslize é maior do que nos outros documentos); o conferidor **não** compara o texto, só os comandos `make`/`tools/`/`NOME=` dos blocos `sh`, e este documento não tem nenhum bloco `sh`: para ele, a tradução podia dizer qualquer coisa e passar.
- **O que ficou:** `PENDENCIAS.md`: o **[dono]** revisar o inglês dos 14 documentos.

## H-094 — 2026-11-20 — Mapa de arquivos do `architecture.md` completo e conferido por teste (D-063; achado de H-093)

- **Commit:** 734218f.
- **O que foi feito:** (1) **medição (fato):** 23 arquivos de código não eram citados no mapa de `docs/architecture.md` (`src/cli/matmul_cmd.cpp`, `split.cpp`, `stability.cpp`, `src/scheduler/policy.{hpp,cpp}`, `src/transport/sock.hpp` e `server_unsupported.cpp`, `include/roda/version.hpp`, `backends/vulkan/vk_dynlib.hpp` e 13 scripts de `tools/`); as linhas que faltavam entraram no mapa e na tradução. (2) o teste `architecture_map` (`tests/architecture_map_test.py`) falha, com a lista, quando um arquivo de código de `src`, `include`, `backends`, `python/roda`, `python/examples`, `examples` ou `tools` (menos `tools/reverse/`) não é citado: pelo caminho inteiro, com chaves expandidas (`crypto.{hpp,cpp}`) ou pelo nome entre crases numa linha de tabela que cita a pasta; e o `architecture_map_selftest` confere a própria regra.
- **Correção de um erro meu em H-093 (nota datada de 2026-11-20):** ali eu disse que o `architecture.md` estava "um pouco atrás do código" porque dizia que a cifragem da rede ainda não existe. **Isso continua verdadeiro** (sigilo: "por enquanto, não", D-009 e `PENDENCIAS.md`). O que de fato faltava era só o mapa de arquivos, corrigido aqui. O PR #24 repetiu o erro na descrição.
- **Como foi conferido:** o teste falhou com os 23 arquivos antes de eu escrever as linhas e passou depois; `make check`: 132 + 132 + 120 testes, 0 falhas. **Cinco mutações derrubadas:** tirar do mapa a linha de dois scripts, um arquivo novo sem linha, chaves sem expansão, a regra "pasta + nome" removida e a regra que aceita tudo (o selftest cai).
- **Não conferido:** o teste confere que o arquivo é **citado**, não que a descrição está **certa**; não olha `tests/` nem o resto do documento (os contratos); a regra "pasta + nome entre crases" é frouxa por desenho (aceita um nome citado numa linha da mesma pasta).
- **O que ficou:** nada novo.

## H-093 — 2026-11-20 — `architecture.md` em inglês e na lista de principais (D-030; parte do item "traduzir os que ficaram só em português")

- **Commit:** 97aa491.
- **O que foi feito:** `docs/en/architecture.md` (mapa de arquivos, contratos e as seções de Vulkan, runtime, rede, ponte de ML, meia precisão, camada densa e modelo residente; os diagramas foram traduzidos, por serem documentação e não saída de programa), `architecture.md` em `DOCS` (13 documentos), a fonte aponta para a tradução e o carimbo foi regravado; o link do README em inglês passou a apontar para a tradução; a lista do `CLAUDE.md` ganhou `architecture`.
- **Como foi conferido:** `docs_english_current` (no `make check`: 130 + 130 + 118 testes, 0 falhas); com a fonte mudada sem recarimbar ele cai. **Um deslize meu, pego na releitura antes do commit:** "Janelas" (janelas de buffer do Vulkan) tinha virado "Windows", que em inglês lembra o sistema operacional; virou "Buffer windows".
- **Não conferido:** a **qualidade** da tradução (só eu a li; o item **[dono]** de revisar o inglês cresce com mais um documento); a mutação "fonte sem o link para o inglês" **não** mostrou a frase específica nesse documento, porque apagar a linha também muda a soma e o conferidor acusou "desatualizada" primeiro (a frase do link aparece nos outros documentos, H-089 e H-091). **Achado (fato):** a fonte diz que "ainda não existem ... cifragem da rede" e a lista de arquivos não menciona `roda matmul`, `tools/glslang.sh` nem `tools/report.sh`: está um pouco atrás do código; a tradução segue a fonte.
- **O que ficou:** `PENDENCIAS.md`: só o `testing.md` segue sem tradução; o `architecture.md` desatualizado nesses pontos é item para o dono (ou próxima etapa).

## H-092 — 2026-11-20 — Ficha no topo do `make report` (D-062; item "ficha técnica de cada avaliação de hardware")

- **Commit:** 8ff7c75.
- **O que foi feito:** a **avaliação** (fato, lendo a saída real): o `report` tinha os dados (sistema, dispositivos com tipo e driver, versão e commit, `ctest`, `selftest`, bench com mediana, desvio e cv) e o `experiment` já tinha um resumo, mas o relatório era uma pilha de saídas **sem resumo** e **"o que não foi testado" não aparecia em lugar nenhum**. O `tools/report.sh` agora gera, antes das seções, a **Ficha**, derivada só do texto delas: código (e commit com alterações não commitadas), sistema, dispositivos (**GPU de verdade** ou **por software**), saída de cada etapa, `ctest` (passaram, falharam, pulados), `selftest`, bench e a lista **"Não testado ou com limite"** (nenhuma GPU de verdade, GPU sem `PASS`, pulados, `--quick`, backend fora, avisos do preflight, nada pela rede). `--ficha-from ARQ` imprime só a ficha de um relatório que já existe.
- **Como foi conferido:** `report_ficha` (novo) alimenta o parser com **três relatórios de formato real**: dois montados para o teste (o cabeçalho diz que os valores são inventados) e **um real**, gerado neste container, guardado em `tests/fixtures/report_quick_real.md`; mais a posição da ficha (antes das seções) no caso `report`. **Doze mutações derrubadas:** software não detectado, dirty, regra "nenhuma GPU de verdade", GPU sem `PASS`, testes que falharam, pulados não contados, ficha depois do corpo, prazo estourado, `--ficha-from` combinável com `--quick`, backend fora, avisos sem corte, selftest `FAIL`. **A nona primeira vez foi mal feita por mim** (`false || bad` quebrava todo uso, não só a combinação); refeita neutralizando só o teste da combinação, e caiu. Erros meus pegos no caminho: uma função de teste chamada `fi` (palavra reservada do shell) e títulos longos de etapa na ficha. `make check`: 130 + 130 + 118 testes, 0 falhas.
- **Não conferido:** **nenhum relatório de máquina real** com GPU de verdade (o repositório não guarda nenhum): o parser foi testado com o formato que o código imprime, não com a saída de uma RX 5700 ou RTX 4050; a ficha **lê o texto** de `roda info`, `ctest` e `selftest` e erra se esses formatos mudarem sem o parser; o `experiment` não ganhou lista de "não testado" própria.
- **O que ficou:** `PENDENCIAS.md`: **[dono]** rodar `make report` numa máquina com GPU de verdade e ver se a ficha sai certa.

## H-091 — 2026-11-20 — `VIABILIDADE.md` em inglês e na lista de principais (D-030; parte do item "traduzir os que ficaram só em português")

- **Commit:** 1641dff.
- **O que foi feito:** `docs/en/VIABILIDADE.md` (números com ponto decimal; as referências `H-NNN`/`D-NNN` apontam para os documentos em português que não têm tradução), `VIABILIDADE.md` em `DOCS` (12 documentos), a fonte aponta para a tradução e o carimbo foi regravado; seis links de `docs/en/` (USO, README, FERRAMENTAS) que diziam "Portuguese" passaram a apontar para a tradução; a lista do `CLAUDE.md` ganhou `VIABILIDADE`.
- **Como foi conferido:** `docs_english_current` (no `make check`: 129 + 129 + 117 testes, 0 falhas). **Mutações:** fonte mudada sem recarimbar e fonte sem o link para o inglês: o conferidor cai nas duas.
- **Não conferido:** a **qualidade** da tradução (só eu a li; o item **[dono]** de revisar o inglês cresce com mais um documento). **Achado (fato):** o último item de "O que este parecer não cobre" diz que as validation layers não estão instaladas em nenhuma das duas máquinas, e isso foi superado (o `vk-validate` rodou no desktop em 2026-11-14, H-032); a tradução segue a fonte e **não** corrige isso, para fonte e tradução não divergirem: é um item para o dono atualizar o parecer.
- **O que ficou:** `PENDENCIAS.md`: `testing.md` e `architecture.md` ainda só em português; o parecer desatualizado nesse ponto.

## H-090 — 2026-11-20 — `roda matmul`: medir `skip_slow`, `decreasing` e a política pela linha de comando (D-061; item (d) de "deixar de fora o dispositivo que só atrasa")

- **Commit:** d8b02de.
- **O que foi feito:** o comando `roda matmul [--dim D] [--repeat R] [--parts P] [--policy pull|cost] [--skip-slow] [--decreasing] [--gpu-only] [--device ID] [--json]` e `make matmul` (`src/cli/matmul_cmd.cpp`). Faz `C = A·B` (D de 1 a 4096, padrão 1024) em R chamadas no **mesmo** `Runtime`: a vazão que `--skip-slow` usa vem das chamadas anteriores, então a primeira nunca exclui ninguém; o relatório separa a mediana das chamadas 2 a R, mostra a divisão por dispositivo e a vazão aprendida (`Runtime::ms_per_gmac`). Conferência fora da janela medida: 8 linhas de `C` contra o host em double (tolerância do `gemm_reference`), com `C` pré-preenchido com NaN; erro ou resultado errado sai com 1. `RODA_MATMUL_CORRUPT_RESULT=1` (só testes) prova que a conferência roda.
- **Como foi conferido:** rodado de verdade aqui (CPU + lavapipe: 6,3 a 8,2 GFLOP/s a 512³; CPU a 322 e lavapipe a 814 ms por 10^9 multiplicações-somas, menos de 8× de diferença, então `--skip-slow` corretamente não excluiu ninguém). Testes: `test_matmul_cmd` (mapeamento de opções campo a campo, linhas amostradas, conferência contra o 2×2 feito à mão e contra um produto em double escrito no teste) e os casos novos de `cli_cases` (cabeçalho, mediana 2..R, JSON, eco das opções, faixas com saída 2, resultado estragado com saída 1, dispositivo inexistente com 1). **Seis mutações derrubadas:** `skip_slow` fora do mapeamento, `main` sem repassar `--skip-slow`, `--policy` e `--decreasing`, conferência desligada, amostra sem a última linha. Um erro meu pegou na primeira rodada: o caso `--gpu-only` esperava saída 0, mas sem GPU de verdade o comando sai 1 (correto); o caso passou a conferir só o eco da opção. `make check`: 129 + 129 + 117 testes, 0 falhas.
- **Não conferido:** **nenhum número de GPU de verdade** (**[dono]**: `make matmul ARGS=--skip-slow REMOTE=...` com as 3 GPUs); a conferência é **por amostra** (um bloco inteiro nunca escrito que não contenha nenhuma das 8 linhas passa); o `C` começar cheio de NaN **não tem mutação** (nenhum teste usa um dispositivo que deixe um bloco sem escrever); ASan/UBSan e TSan não foram rodados.
- **O que ficou:** `PENDENCIAS.md`: as medições do dono (`skip_slow`, `cost_aware`, `decreasing`), agora com o comando; expor `skip_slow` na API em C e no Python só se a medida servir (lição de H-083).

## H-089 — 2026-11-20 — `pendrive.md` em inglês e na lista de principais (D-030; parte do item "traduzir os que ficaram só em português")

- **Commit:** b21b106.
- **O que foi feito:** `docs/en/pendrive.md` (tradução; comandos dos blocos `sh` idênticos, comentários traduzidos; a saída do `preflight` fica em português, como impressa, com a explicação em inglês), `pendrive.md` em `DOCS` (`tools/docs.sh`, agora 11 documentos), a fonte aponta para a tradução e o carimbo foi regravado; seis links de `docs/en/` que apontavam para a fonte em português ("Portuguese") passaram a apontar para a tradução; a lista de principais do `CLAUDE.md` ganhou `pendrive`.
- **Como foi conferido:** `docs_english_current` (dentro do `make check`: 129 + 129 + 117 testes, 0 falhas). **Mutações:** fonte mudada sem recarimbar, tradução sem o marcador, `make selftest` → `make selftestx` e `tools/preflight.sh` → `tools/preflightx.sh` na tradução: o conferidor cai em todas. Antes de a lista ser atualizada ele também acusou o arquivo como **órfão** e a fonte sem o link para a versão em inglês (as duas falhas apareceram de verdade no meu primeiro `make check`, que parou no primeiro build por causa disso).
- **Não conferido:** a **qualidade** da tradução (só eu a li; o item **[dono]** de revisar o inglês continua valendo, agora com mais um documento); e o conferidor **não compara** comandos fora de `make`, `tools/` e `NOME=`: uma mutação de `chmod 600` para `chmod 644` na tradução **passou** sem cair (é o escopo declarado dele, H-039).
- **O que ficou:** `PENDENCIAS.md`: `testing.md`, `architecture.md` e `VIABILIDADE.md` ainda só em português.

## H-088 — 2026-11-20 — Cadeias do `DeviceInfo` vindas da rede passam pelo filtro (D-060; achado de D-059)

- **Commit:** 214aade.
- **O que foi feito:** `get_device_info` aplica `sanitize_remote_text` em `id`, `backend`, `name`, `pci_address`, `driver` e `api_version`; o filtro ganhou o parâmetro `max_bytes` e as cadeias do dispositivo usam `kDeviceTextMaxBytes` (4096), igual ao limite de leitura que já existia (nenhum truncamento novo). Protocolo inalterado. **Fato (grep de `ByteReader::str`):** fora do servidor, as únicas leituras de cadeia livre pelo cliente são `get_device_info` e `parse_error`, as duas filtradas agora.
- **Como foi conferido:** `test_device_info_text` (seis campos hostis com escape, UTF-8 e NUL; nome de GPU e driver do Mesa legítimos intactos; 4096 bytes passam e 4097 são recusados; o filtro com limite próprio). **Três mutações derrubadas:** nenhum campo filtrado, só `api_version` sem filtro (prova que cada campo é conferido) e `max_bytes` ignorado. `make check`: 129 + 129 + 117 testes, 0 falhas.
- **Não conferido:** o **idioma** do texto (como em D-059); um nome de GPU com caractere fora do ASCII sairia com `?` (**inferência**: não vi um caso real); o ramo do Windows (sem MinGW aqui); ASan/UBSan e TSan **não** foram rodados nesta etapa (o TSan passou na etapa anterior, D-059, no mesmo arquivo, mas o código mudou).
- **O que ficou:** `PENDENCIAS.md`: o idioma não conferido; `log(...)` em português; o ramo do Windows.

## H-087 — 2026-11-20 — Guarda de `Status`: toda construção, texto do sistema num ponto só e texto da rede filtrado (D-059; item "o que o guarda ainda não vê", H-080)

- **Commit:** d84c45a.
- **O que foi feito:** (a) `tests/status_words_test.py` lê **toda** construção `Status(a, b)` (parênteses balanceados, comentários apagados, qualquer primeiro argumento) e confere as palavras de todo literal; **fato levantado:** das 319 construções, cinco (variável `e` em `wire.cpp:598` e `vulkan_backend.cpp:200`, ternários em `wire.cpp:526` e `remote_backend.cpp:138`/`201`) escapavam; as 317 construções reais já cumprem, **nenhuma mensagem mudou**. (b) `transport::system_error_text` (`strerror_l` com locale "C" criado uma vez) e `resolver_error_text` (tabela própria) em `sock.hpp`; nove `std::strerror` e dois `gai_strerror` passaram a usá-los; o guarda falha com `strerror`/`gai_strerror` fora de `sock.hpp`, `FormatMessage` sem `LANG_ENGLISH` e `.what()` fora de `runtime.cpp` e `layered.cpp`. (c) `transport::sanitize_remote_text` em `parse_error`: só ASCII imprimível, cada sequência de outros bytes vira um `?`, até `kErrorMessageMaxBytes` (1024, antes número solto). Protocolo inalterado (`kProtocolVersion` fica).
- **Como foi conferido:** **fato, provado aqui:** com locale `pt_BR` e catálogo `libc.mo` montados em pasta temporária (sem root), o `strerror` cru devolve português e `strerror_l` com "C" fica em inglês (é a premissa do `tools_syserr_locale`, que pula se ela não valer). Testes novos: `test_remote_text` (fronteiras do filtro, `parse_error` com 1024 e 1025 bytes, **servidor hostil de verdade** que responde ao handshake com escapes), `tools_syserr_locale`, selftest ampliado do guarda. **Mutações derrubadas:** no filtro (sem ele, deixar passar DEL, sem o limite, aceitar 1023) → `transport` cai nas quatro; `system_error_text` com o `strerror` cru → `tools_syserr_locale` **falha** (não pula); quatro na própria extração do guarda → `--selftest` cai; **seis violações injetadas em arquivos reais** (variável com texto em português, ternário com texto solto, `strerror`, `gai_strerror`, terceiro `.what()`, `FormatMessage` sem inglês): todas caem no guarda novo e **passavam no guarda antigo** (rc 0). `make check` (GCC, Clang `-Werror`, sem Vulkan): 129 + 129 + 117 testes, 0 falhas.
- **Não conferido:** o **ramo do Windows** de `system_error_text` e `resolver_error_text` (sem MinGW neste container; `std::strerror` do runtime do Windows não traduzir é **inferência**); que o `gai_strerror` cru traduz de verdade (o catálogo de teste só tem duas mensagens: essa parte é coberta só pelo guarda estático); o **idioma** do texto da rede (o filtro garante ASCII imprimível e tamanho, não inglês).
- **O que ficou:** `PENDENCIAS.md`: as cadeias do `DeviceInfo` que o servidor manda (`id`, `name`, `driver`, `api_version`, `pci_address`) **não** são filtradas e vão ao `roda info` (achado novo, mesma classe de risco); `log(...)` em português; compilar o ramo do Windows.

## H-086 — 2026-11-19 — glslang fixado em `.tools/` (`make glslang`, D-058; item "fixar um glslang em `.tools/`" de H-075/H-030)

- **Commit:** 1de642e.
- **O que foi feito:** `tools/glslang.sh` (`make glslang ARGS=status|setup`) baixa por URL o `.deb` `glslang-tools 15.1.0-2~ubuntu0.24.04.2` (amd64) do pool do `archive.ubuntu.com`, confere o **SHA-256 fixado no script antes de abrir** o arquivo (soma errada: descarta e nada é extraído), extrai só `usr/bin/glslangValidator` (e o `copyright`) com `dpkg -x` para `.tools/glslang/` e confere que o binário diz `Glslang Version: 11:15.1.0` (senão o apaga). Sem `sudo` e sem `apt install` (D-023). `make shaders` prefere o fixado (`GLSLANG_PINNED`; `GLSLANG=` ainda vence) e `tests/spirv_current.cmake` também: **com o fixado, carimbo diferente do embutido é falha, não pulo**; sem ele, o pulo continua para o glslang de outra versão, agora com a frase do passo anterior (D-041).
- **Como foi conferido:** (fato, aqui) o binário extraído do pacote gera os cinco `.spv.inc` **byte a byte iguais** aos do repositório (`cmp`) e `make glslang ARGS=setup` + `status` rodaram de verdade com a rede deste container. Testes novos, sem rede (pacote falso montado com `dpkg-deb`): `tools_glslang_args`, `_setup`, `_status`, `_spirv`. **Mutações derrubadas:** (1) `setup` sem conferir a soma (o caso de soma errada passa a sair 0); (2) sem conferir a versão extraída; (3) um `apt install` no meio do `setup`; (4) `status` sem conferir o carimbo; (5) `spirv_current.cmake` preferindo o glslang do sistema ao fixado; (6) `spirv_current.cmake` pulando em vez de falhar com o fixado de outro carimbo; (7) a mensagem antiga de `make shaders` (o caso `tools_precedence`). **A (5) sobreviveu na primeira tentativa:** o caso só conferia o código de saída, e o pulo também sai 0; passou a exigir que não haja `RODA_SKIP`, e então caiu. `make check` inteiro (GCC Release, Clang Debug `-Werror`, sem Vulkan): 128 + 128 + 116 testes, 0 falhas; os cinco `vulkan_spirv_current_*` passaram com o fixado.
- **Não conferido:** rodar na **máquina do dono** (Ubuntu 26.04: o pacote é do noble e só pede glibc 2.38+ e libstdc++ do GCC 13+, o que o projeto já exige, mas **não rodei lá**), e que ela de fato pulava os cinco antes (**hipótese**: não li o `glslang --version` de lá). **Hipótese:** o pool do `archive.ubuntu.com` remove esta versão quando a Ubuntu publicar a seguinte (aí o download dá 404 e a fixação precisa ser trocada junto com `make shaders`). A integridade do pacote vem só da soma (o transporte é `http`, sem assinatura). O `gemm_half` regerado numa GPU de verdade continua pendente.
- **O que ficou:** `PENDENCIAS.md`: o **[dono]** rodar `make glslang ARGS=setup` na máquina dele; o `gemm_half` em GPU real; trocar a fixação se o pool remover a versão.

## H-085 — 2026-11-18 — `matmul` deixa de fora o dispositivo lento pela vazão medida (D-057; item "deixar de fora o dispositivo que só atrasa", parte do `matmul`)

- **Commit:** 83a27ae (PR #20).
- **O que foi feito:** `Runtime::note_throughput`/`ms_per_gmac` (livro de vazão por dispositivo: média móvel de ms por 10^9 multiplicações-somas, peso 0,5, medida válida por 5 min, `value` ignora lixo e NaN) e, no `matmul`, (1) a gravação da vazão de cada bloco que termina (sempre, mesmo sem a opção), (2) `MatmulOptions::skip_slow` (padrão `false`): antes de cortar, quem passa de `kSkipSlowRatio` = 8 vezes o mais rápido **entre os medidos** sai, e o número de blocos é refeito (a seleção roda duas vezes, na contagem e no teste de memória do maior bloco). `slow_devices` é a regra pura. **Sem API em C nem Python** (como `decreasing`, D-056; lição de H-083).
- **Como foi conferido:** `test_slow_devices_pure` (limites exatos: 8,0 fica, 8,01 sai; um só medido não exclui; razão ≤ 1 não exclui; NaN, infinito, zero e negativo ignorados), `test_throughput_ledger` (primeira medida, média móvel 5 → 7, sete medidas inválidas ignoradas, validade 0 invalida, a padrão vale) e `test_matmul_skip_slow` com dispositivos falsos (1 ms e 150 ms por bloco): aquecimento determinístico por `only`; (a) medida só do lento: ninguém é excluído (8 blocos); (b) medida dos dois: o lento sai, **não pega nenhum bloco** e o rápido recebe exatamente 4 (e não 8: o número de blocos foi refeito); (c) sem a opção nada é excluído. **Quatro mutações derrubadas:** a opção ignorada, a vazão não gravada (primeiro derrubou por **abort** num `.value()` de optional vazio; troquei por `value_or` e checagens, e a mutação passou a cair limpa), blocos não refeitos, limite exclusivo vira inclusivo. `make test JOBS=2`: **124/124**; Clang Debug `-Werror`: `runtime` e `capi` passam; `make tsan`: 13/13 (o livro tem mutex próprio).
- **Não conferido:** o **ganho de verdade** (se a regra evita o 0,39× do `matmul` com 3 GPUs; **[dono]**): a razão 8 foi calibrada no `split` e no MLP residente, não no `matmul`; a vazão medida **inclui subir B**, então a primeira chamada pode superestimar a lentidão de um remoto com B grande e excluí-lo à toa; o efeito de a medida vencer (5 min) e o dispositivo voltar (só o relógio, não testei); chamadas simultâneas de `matmul` no mesmo runtime (o livro é thread-safe pelo TSan do `runtime`, mas nenhum teste chama duas ao mesmo tempo); `make check`, `make debug`.
- **O que ficou:** `PENDENCIAS.md`: medir (**[dono]**) e, se servir, API em C e Python; o modelo residente (`model.cpp`) tem corte próprio e não lê a opção.


## H-084 — 2026-11-18 — Blocos decrescentes no `matmul` (D-056; parte do item "blocos proporcionais à velocidade"): feito, mas **o modelo diz que não é ganho geral**

- **Commit:** 22eab0f (PR #20).
- **O que foi feito:** `split_matmul_rows` (pura) e `MatmulOptions::decreasing` (padrão `false`; só o `matmul` lê; sem API em C nem Python). O corte decrescente é linear, razão 4:1, soma exata, mínimo de 1 linha, nunca cresce e cai no corte igual se o maior bloco passa do limite do gemm. Também passei a calcular o maior bloco (`max_rows`) a partir dos tamanhos reais, para a checagem de memória por dispositivo valer no corte decrescente.
- **Resultado principal (modelo, não medição):** a hipótese "bloco menor no fim encurta a cauda" **não se sustenta em geral**. Simulação da fila `pull` (o dispositivo livre puxa o próximo bloco; empate no menor índice), 240 linhas, um dispositivo rápido (1 linha/u) e um lento (1/razão); tempo total, igual → decrescente: razão 1,5 com 8 blocos 150 → 145,5 (+3%); razão 2 com 8 blocos 180 → 174 (+3%); razão 3 com 8 blocos 180 → 195 (**−8%**); razão 5 com 8 blocos 300 → 215 (+28%); razão 10 com 4 blocos 600 → 720 (**−20%**), com 8 blocos 300 → 430 (**−43%**), com 16 blocos 300 → 230 (+23%), com 32 blocos 230 → 240 (−4%); dispositivos iguais: sem diferença. A causa é visível na conta: o lento que puxa cedo um bloco **grande** manda no fim, e o decrescente faz o segundo bloco maior que o do corte igual. **A tabela inteira saiu de um script Python meu, fora do repositório; as cinco linhas que o teste fixa estão em `test_split_model` (a razão 1,5/8 blocos, 10/8 e 10/16, e os dispositivos iguais).** O resto da tabela eu não coloquei em teste.
- **Como foi conferido:** `test_split_rows` (valores exatos: 10 em 4 → {3,3,2,2}, 100 em 5 decrescente → {32,26,20,14,8}, 2 blocos → {8,2}; limite do gemm com e sem queda para o corte igual, e **toda combinação** m ≤ 150, count ≤ 40, nos dois modos: soma = m, cada bloco ≥ 1, nunca cresce, o decrescente nunca começa menor que o igual); `test_split_model` (o modelo acima, com as duas direções); `test_decreasing_cpu` (a conta na CPU confere, as linhas somam m, 6 blocos; e um **dispositivo falso** mostra que a opção chega ao corte: o `m` do último gemm é o do último bloco, menor no decrescente). **Três mutações derrubadas:** `matmul` ignora a opção, corte sempre igual, soma não acertada. `make test JOBS=2`: **124/124** (o `status_words` caiu uma vez por duas palavras novas da mensagem, `blocks` e `into`; acrescentadas). Clang Debug `-Werror`: `capi` passa.
- **Não conferido:** **qualquer ganho em placa de verdade** (o custo fixo por bloco, a rede e a variação da RTX 4050 não estão no modelo; o modelo usa custo proporcional às linhas, sem custo fixo); `make check`, `make debug` e `make tsan` depois desta mudança; o `model.cpp` (modelo residente) tem o corte igual próprio e **não** foi tocado.
- **O que ficou:** `PENDENCIAS.md`: **[dono]** medir `decreasing = true` com `roda::matmul` em GPU e remoto reais; se não houver ganho, a opção sai; o tamanho **de fato proporcional à velocidade** (pede atribuir blocos a dispositivos, que a fila `pull` não faz); só então pensar em API em C e Python.


## H-083 — 2026-11-18 — `hedge` na API em C e no Python: **não feito**, o item estava mal formulado (achado fora da lista)

- **Commit:** só documentos (este commit).
- **O que aconteceu:** em H-082 eu deixei nas pendências "`hedge` na API em C e no Python" e propus fazê-lo no mesmo molde da política. Ao ir implementar, **conferi o código antes** (fato): `run_pieces` (`src/linalg/matmul.cpp`) entrega cada bloco com `rt.submit(...)` e **nunca** com `Runtime::submit_hedged`; `RuntimeOptions::hedge` só age sobre tarefas de `submit_hedged` (`runtime.cpp`, `opt_.hedge && t->hedgeable`). Então expor `hedge` em `roda_c.h` e em `Context(...)` seria uma opção **sem efeito** no `matmul` e em tudo que passa por ele: um botão falso. **Não implementei.**
- **Por que não é pequeno (leitura do código, não rodado):** (1) o `run_pieces` teria de usar `submit_hedged` (que recusa colocação explícita, então o `only` precisaria de outro caminho); (2) uma duplicata do bloco escreveria nas **mesmas linhas de C**, na memória do chamador, ao mesmo tempo que a original: corrida de dados (valores iguais, mas continua corrida, e o TSan a acusaria). O `spread` contorna isso com saída por tentativa (`cli.hpp`, `submit_spread_task`); o `matmul` não tem. E o item original de "Fase 3" já dizia "a duplicação no `matmul`, **depois da medida**": A2/A3 seguem inconclusivos (H-041, H-042).
- **Como foi conferido:** só por leitura e `grep` (`submit_hedged`/`hedgeable`/`.hedge` em `src` e `include`). Nenhum código mudou.
- **Não conferido:** o custo real de implementar a saída por tentativa; se a duplicação ajudaria o `matmul` (nunca foi medida nele).
- **O que ficou:** `PENDENCIAS.md`, item (c) reescrito: o que de fato falta é `hedge` **no `matmul`**, não na API.


## H-082 — 2026-11-18 — Política da fila na API em C e no Python (D-055; parte do item "política de fila para a cauda")

- **Commit:** 597bbfe (PR #20).
- **O que foi feito:** `roda_set_policy(ctx, policy)` (só antes de `roda_start`; `RODA_POLICY_PULL = 0`, `RODA_POLICY_COST_AWARE = 1`) e `roda_policy_get(ctx)` em `roda_c.h`/`capi.cpp` (o `roda_start` agora cria o `Runtime` com a política escolhida); `Runtime::policy()` (acessor); no Python, `_load` com os `argtypes`, `Context(policy="pull"|"cost_aware")` (desconhecida é `ValueError` **antes** de abrir a biblioteca) e a propriedade `Context.policy`. Padrão continua `pull`. Documentado em `docs/USO.md` (pt+en: parágrafo "quem calcula a cauda" e a lista da API em C).
- **Como foi conferido:** `test_policy` em `tests/test_capi.cpp` (ctx NULL, faixa -1 e 2, valor inválido não muda nada, **lê de volta a política efetiva do runtime depois do start**, recusa mudar depois do start, a conta sai igual, e sem escolher o runtime usa `pull`) e o caso novo em `tests/python_test.py` (padrão, `cost_aware` chega ao runtime, `matmul` igual, nome desconhecido e vazio, contexto fechado). **Três mutações derrubadas:** (1) `roda_start` ignora `c.policy` → `capi` e `python_numpy` caem; (2) o Python não chama `roda_set_policy` → `python_numpy` cai; (3) `roda_set_policy` sem checar a faixa → `capi` cai. `make test JOBS=2`: o `status_words` **caiu** na primeira rodada (as palavras `aware`, `cost`, `policy` e `pull` das mensagens novas não estavam na lista de inglês revisada): acrescentadas, e o guarda segue passando; é o guarda de H-038/H-080 fazendo o trabalho dele.
- **Não conferido:** o **ganho** de `cost_aware` numa GPU real (H-081 prova a decisão com falsos); o `make check` inteiro, `make debug` e `make tsan` depois desta mudança (rodei o `tsan` antes dela, em H-081); o header em C puro (o teste inclui `roda_c.h` de um `.cpp`; o enum novo segue o padrão dos outros); o `roda.config`/`roda.toml` não conhecem a política (decisão registrada em D-055).
- **O que ficou:** `PENDENCIAS.md`: medir em GPU real [dono] e blocos proporcionais à velocidade.


## H-081 — 2026-11-18 — `cost_aware` no `matmul`: a cauda vai ao dispositivo rápido (parte do item "política de fila para a cauda")

- **Commit:** 92da80d (PR #20).
- **O que foi feito:** teste, sem código novo do runtime: `FaultSpec::gemm_delay_ms` (o `gemm` falso espera, para simular um dispositivo lento no `matmul`) e `test_cost_aware_matmul_tail` em `tests/test_runtime.cpp`. Dois falsos, rápido (1 ms por bloco) e lento (150 ms); um `Runtime` com `SchedPolicy::cost_aware`; o aquecimento é **determinístico** (`MatmulOptions::only` manda os 2 blocos de uma chamada a um dispositivo e a chamada só volta com tudo pronto, então os dois têm média); depois uma chamada livre com 2 blocos: **os 2 vão ao rápido e o lento não pega nenhum** (métricas `tasks_ok` por dispositivo). Sem média de ninguém, `cost_aware` puxa e a chamada termina.
- **Como foi conferido:** o teste passou **10 de 10** execuções e sob o **TSan** (`make tsan`: 13/13). **Mutação:** trocar `cost_aware` por `pull` na primeira parte derruba o `runtime` em **6 de 6** execuções (o lento pega um bloco e a conta muda). A decisão pura (`should_defer`) já tinha `test_policy`; isto prova que o `matmul` chega nela pela fila, com a média vinda das chamadas anteriores. A folga é de duas ordens de grandeza: o rápido teria de levar mais de 75 ms por bloco para a decisão mudar.
- **Achado (fato):** a política **só é escolhida no construtor do `Runtime`** (C++). A API em C (`roda_c.h`) e o Python (`Context`) não têm opção de política, então **quem usa o `matmul` por Python ou C sempre roda `pull`**; `cost_aware` só é alcançável por C++ ou pelo `spread --policy cost`.
- **Não conferido:** o **ganho de verdade** (se `cost_aware` encurta o `matmul` com uma GPU real e um remoto lento): é medida, **[dono]**, e `spread --policy cost` no gemm já tinha dado "inconclusivo" (H-042); o `gemm` falso não calcula, então a **conta de C** não foi conferida aqui (a conformidade confere); blocos de tamanho proporcional à velocidade (nada foi feito); `make check` inteiro.
- **O que ficou:** `PENDENCIAS.md`: expor a política na API em C e no Python (função nova em `roda_c.h` + `_load` + `test_capi.cpp`), medir em hardware real e os blocos proporcionais.


## H-080 — 2026-11-18 — Guarda de `Status`: mensagem montada fora de literal deixa de passar calada (limite de H-038)

- **Commit:** 563296b (PR #20).
- **O que foi feito:** o guarda `status_words` (D-004) só lia `Status(Errc::x, "literal")`; uma mensagem montada numa variável antes não era vista. Agora `tests/status_words_test.py` também varre toda `Status(código, X)` (aceita o prefixo `roda::`) e **falha, com arquivo e linha**, se X não é literal, nem `std::format("...")`, nem repasse de `.message()` de outro `Status` (esse texto nasceu em outro lugar e é conferido lá). **Levantamento (fato, na árvore de hoje):** só seis chamadas não são literal, todas repasses de `.message()` (`remote_backend.cpp` 141, 417, 420; `vulkan_backend.cpp` 355, 1452, 1457), então a regra nova não exigiu mudar código nenhum. `--selftest` confere a própria extração com C++ montado.
- **Como foi conferido:** `status_words` passa na árvore real e `status_words_selftest` (novo no CTest) passa. **Mutações:** (1) uma função `Status(roda::Errc::internal, msg)` anexada a `src/core/status.cpp` derruba o guarda (`status.cpp:42`, "não é literal nem repasse"); (2) tirar a recusa do `non_literal_messages` derruba o `--selftest`. **A primeira tentativa de mutação passou calada** (rc 0): a regex não aceitava `roda::Errc::`; corrigi e acrescentei o caso qualificado ao selftest.
- **Não conferido:** `Status` construído por outros caminhos que não a forma `Status(código, mensagem)` (fábricas, `Result` com mensagem própria, texto que vem do sistema, como `strerror`): o guarda continua sem vê-los; e o repasse de `.message()` **confia** na origem, inclusive a que vem da rede (`remote_backend.cpp` 141 repassa texto do servidor, que **não** é conferido em inglês). O `make check` inteiro.
- **O que ficou:** `PENDENCIAS.md`: o que o guarda ainda não vê (acima).


## H-079 — 2026-11-18 — `hardware-matrix.md` em inglês (D-030; parte do item "traduzir os que ficaram só em português")

- **Commit:** 9396d79 (PR #20).
- **O que foi feito:** `docs/en/hardware-matrix.md`, na lista `DOCS` de `tools/docs.sh` e na lista de principais do `CLAUDE.md`; a fonte ganhou o link para a versão em inglês. O cabeçalho da coluna "Data, commit, quem" ficou em inglês com uma nota dizendo o que é, e "agente"/"dono" viraram "agent"/"owner"; as entradas H-NNN e D-NNN seguem apontando para arquivos em português.
- **Como foi conferido:** `make docs` em dia (10 documentos) e `docs_english_current`, `tools_docs_*` passando. Conferência de conteúdo **por contagem**, não por leitura de um segundo revisor: mesmas 24 linhas de tabela e os mesmos hashes de commit, versões de driver e números nos dois lados (a vírgula decimal virou ponto: 21,0 → 21.0). A mutação do carimbo (alterar a fonte sem retraduzir faz o `check` sair 1) já era a de D-030 e foi conferida em `recovery.md`.
- **Não conferido:** a **qualidade** do inglês (ninguém além do agente leu; vale o item "[dono] Revisar o inglês"); o carimbo não lê o texto.
- **O que ficou:** `pendrive.md`, `testing.md`, `architecture.md` e `VIABILIDADE.md`, em `PENDENCIAS.md`.


## H-078 — 2026-11-18 — `recovery.md` em inglês e trecho de reconexão corrigido (D-030)

- **Commit:** 97b8cdb (PR #20).
- **O que foi feito:** `docs/en/recovery.md` + lista `DOCS` + `CLAUDE.md`. **Achado fora da lista (fato):** ao traduzir, o trecho "o RODA não reconecta sozinho (de propósito: ...)" estava desatualizado desde a reconexão opt-in (D-022, `--reconnect-s`; H-056 e H-060); a fonte foi corrigida antes de traduzir: reconexão é **opt-in** (padrão 0 = nunca), o que ela faz (a próxima operação tenta por até `S` segundos, o runtime suspende e espera, a operação que viu a queda falha, buffers/tensores/modelos residentes se perdem) e que só foi provada em loopback e com dispositivos falsos. Também: com o padrão, o caminho de volta é reiniciar o processo ou chamar `probe()` de novo (o que `test_reconnect_by_reprobe` prova).
- **Como foi conferido:** `make docs` em dia; **mutação do carimbo:** acrescentar uma linha à fonte e rodar `tools/docs.sh check` sai 1; restaurada, sai 0. Também conferi que sem `recovery.md` na lista o `list` não o mostra.
- **Não conferido:** a qualidade do inglês (só o agente leu); o texto novo sobre reconexão repete D-022 e as entradas H-056/H-060, que eu **não** reli nesta sessão além das linhas de D-022 citadas nas pendências.
- **O que ficou:** o mesmo item de tradução (veja H-079).


## H-077 — 2026-11-18 — `sanitize.sh` sem redirecionar: aviso no stderr (resto da revisão de precedência)

- **Commit:** 3dc4d74 (PR #20).
- **O que foi feito:** o último "não conferi" da revisão de H-071 era o `sanitize.sh` sem redirecionamento. **Conferi (fato, num pty pelo `script`):** ele lê a entrada padrão, escreve o texto filtrado e o EOF (Ctrl+D) o encerra, sem travar; mas não dizia nada. Agora, com `[ -t 0 ]`, avisa no stderr de onde lê e como termina; com redirecionamento (o uso normal) o stderr continua vazio, então nada muda para `inventory.sh` nem para os scripts que o usam em pipe.
- **Como foi conferido:** caso `tty` em `tests/inventory_test.sh` (teste `inventory_sanitize_tty`): sem terminal, stderr vazio; no pty, o aviso aparece, o texto sai e a saída é 0 dentro de 10 s; pula com 77 sem `script`. **Mutação conferida:** sem a linha do aviso o caso sai 1. `inventory_sanitize` (fixture byte a byte) segue passando. `docs/FERRAMENTAS.md` (pt e en) ganhou o exemplo rodado; `make docs` em dia.
- **Não conferido:** num terminal de **outro** sistema (macOS, Windows): o `[ -t 0 ]` é POSIX, mas só rodei no Linux; o `make check` inteiro.
- **O que ficou:** nada deste item.


## H-076 — 2026-11-18 — Endereço PCI na `DeviceInfo` (D-054): sensor certo com duas placas do mesmo modelo

- **Commit:** 81a783b (PR #20).
- **O que foi feito:** `DeviceInfo::pci_address` (`dddd:bb:ss.f`; vazio = desconhecido). No Vulkan vem de `VK_EXT_pci_bus_info` (só se o aparelho anuncia a extensão). Na rede, a lista de dispositivos ganhou o campo: **`kProtocolVersion` 8 → 9**, leitura com limite `kPciAddressMaxBytes` = 32 conferido **antes** de alocar. `roda info` mostra o endereço (texto e `--json`: `pci_address`). `read_sensors(root, vendor, device, pci_address)`: com endereço, o `hwmon`/`card` entra só se o `device/uevent` tiver `PCI_SLOT_NAME=<endereço>` (o endereço decide sozinho); sem ele, o filtro por IDs de antes. `roda stability` passa o endereço e o JSON ganhou `sensors_pci_address`; a frase de texto diz "address" ou "id" e avisa quando o driver não deu endereço.
- **Como foi conferido:** `test_read_sensors_pci_address` (duas RX 5700 iguais, mesmos IDs, endereços diferentes, numa árvore falsa de sysfs: pelos IDs as quatro leituras se misturam; pelo endereço cada placa vê só as suas; o endereço decide mesmo com IDs de outro modelo; prefixo não casa; endereço inexistente e `uevent` ausente dão vazio sem erro) e `test_device_info_pci_address` (ida e volta pelo fio, vazio, **caso hostil de 100 bytes recusado** com `ok()` falso, e o limite exato de 32 passando). **Duas mutações derrubadas:** tirar o limite na leitura derruba o `transport`; ignorar o endereço no filtro derruba o `cli_util`. `make test JOBS=2` (GCC 13 Release, com Vulkan/lavapipe): **122 testes, 0 falhas**; pulados (não mudaram): `tools_win_disk`, `tools_win_vulkan`, `python_torch`, `python_tf`, `python_half_ml_dtypes`. Build **sem Vulkan** sem erro nem aviso; build **Clang Debug `-Werror`** passa, com `cli_util` e `transport` passando. `vulkan_validation_layers` e `conformance_vulkan` passam (lavapipe).
- **Não foi conferido:** (1) o **preenchimento no Vulkan** (`pci_address_of`): o lavapipe **não** anuncia `VK_EXT_pci_bus_info`, então só o caminho "sem extensão" rodou (vazio); o formato `dddd:bb:ss.f` e a extensão numa **GPU de verdade** (RX 5700, RTX 4050) **não foram vistos**; (2) o `PCI_SLOT_NAME` num `uevent` **real** (a árvore falsa foi montada com o formato que eu conheço do kernel: **inferência**); (3) o `stability` ponta a ponta numa placa; (4) o `make check` inteiro, `make debug` (ASan) e `make tsan` (o `transport` é o teste com thread); (5) um cliente da versão 8 contra servidor da 9 (a conferência da versão já existia; não escrevi caso novo); (6) no Windows o endereço aparece no `info` mas não filtra sensor (o `stability` lê sysfs).
- **O que ficou:** `PENDENCIAS.md`: rodar o `info` e o `stability` na RX 5700 e na RTX 4050 para ver o endereço de verdade e o casamento do `uevent`.


## H-075 — 2026-11-18 — Os cinco `.spv.inc` da mesma versão do glslang (achado de 2026-11-13, parte feita)

- **Commit:** 7aa71f1 (PR #20).
- **O que foi feito:** `gemm_half.spv.inc` regerado com o glslang 15.1.0 desta máquina (`make shaders`); os outros quatro saíram **byte a byte iguais** (só o `gemm_half` aparece no diff), o que mostra que o gerador é determinístico. Teste novo `vulkan_spirv_same_generator` (`tests/spirv_same_generator.cmake`): lê a primeira linha de cada `.spv.inc` (onde o glslang grava a versão, `// 1115.1.0`) e falha, com os dois arquivos e as duas versões, se não forem todas iguais. Não depende de glslang instalado, então roda em qualquer máquina.
- **Como foi conferido:** com o `gemm_half.spv.inc` antigo (16.2.0) de volta, `vulkan_spirv_same_generator` **falha** e `vulkan_spirv_current_gemm_half` volta a **pular** (o problema original); com o novo, os cinco `vulkan_spirv_current_*` **passam** aqui, pela primeira vez sem pular o `gemm_half`. `conformance_vulkan` (os cinco: normal, `staging`, `window`, `write_combined`, `no_dense`) e `python_half`/`python_half_remote` passam com o shader regerado. **Driver: lavapipe** (CPU); não rodei na RX 5700 nem na RTX 4050.
- **Não foi conferido:** o `gemm_half` regerado em **GPU de verdade** (o SPIR-V é de outro compilador, mesmo fonte; a conformidade passou no lavapipe, que **não** prova o mesmo nas placas) nem sob `make vk-validate`; o `make check` inteiro. **Efeito colateral:** numa máquina com o glslang 16.2.0 (a do dono, pelo que o `gemm_half` antigo indica: **inferência**), agora pulam os **cinco** `vulkan_spirv_current_*` em vez de um; o `vulkan_spirv_same_generator` roda lá do mesmo jeito.
- **O que ficou:** `PENDENCIAS.md`: fixar um glslang em `.tools/` (D-023) para o teste de conteúdo rodar em toda máquina, não só onde a versão coincide.


## H-074 — 2026-11-18 — Precedência (D-041): `make tsan` sem libtsan

- **Commit:** d6536c3 (PR #20).
- **O que foi feito:** o alvo `tsan` do `Makefile` tenta ligar um programa mínimo com `$(CXX) -fsanitize=thread` num arquivo temporário antes de chamar o CMake e, se falhar, imprime `FALTA libtsan do <compilador>: antes, instale você: sudo apt install libtsan2 libgcc-13-dev (...)` e sai 1. Antes, o erro era o do ligador, no meio da build. Segue a ordem das conferências do alvo: `cmake` primeiro, depois a libtsan.
- **Como foi conferido:** caso novo em `tools_precedence` (`make tsan CXX=<g++ falso que sai 1>` com `cmake` falso; o `mktemp` entrou no PATH reduzido do caso). **Mutação conferida:** com a condição neutralizada (`[ 0 -eq 0 ]`) o `make` segue para o `cmake`/`ctest` falsos e o teste cai. **Caminho feliz de verdade:** `make tsan JOBS=2` com o GCC 13 desta máquina (que tem a libtsan): a conferência passa, a build sai e os 13 testes do filtro passam com `halt_on_error=1`.
- **Não foi conferido:** com uma máquina **sem** libtsan de verdade (o falso só simula a falha de ligação; não vi a mensagem real do ligador). **Inferência:** o nome dos pacotes (`libtsan2` e `libgcc-13-dev`, no Ubuntu 24.04 com GCC 13) vem de como o Ubuntu empacota, não de uma instalação que eu tenha feito (não instalo nada nesta máquina). Também não rodei o `make check` inteiro.
- **O que ficou:** nada deste item. Sobrou só o `sanitize.sh` sem redirecionamento (inferência, não rodei).


## H-073 — 2026-11-18 — Precedência (D-041): `ml-demo` sem NumPy

- **Commit:** 3ee95c1 (PR #20).
- **O que foi feito:** `make ml-demo` confere, antes de rodar, que o `$(PYTHON)` importa `numpy` e, se não, imprime `FALTA numpy do python3: antes, python3 -m pip install numpy (a demo multiplica arrays do NumPy)`. O script `python/examples/ml_demo.py` também captura o `ImportError` e sai 1 com a frase em inglês (`ml_demo: numpy not found: before this, run 'python3 -m pip install numpy' ...`), para quem o roda direto. Antes: traceback cru `ModuleNotFoundError`. A leitura do Python mostrou que o NumPy é o único import de terceiros do script no topo; PyTorch e Keras são tratados nas seções próprias (não relidos aqui).
- **Como foi conferido:** dois casos novos em `tools_precedence` (`make ml-demo` com python que existe mas não importa NumPy; o script direto com um `numpy.py` falso que levanta `ImportError`, exigindo saída 1, a frase e nenhum `Traceback`). **Duas mutações:** sem a linha do Makefile o caso do `make` cai; trocando o `sys.exit(...)` por `raise` o caso do script cai. `ctest -R "make_help|cli_cases|tools_status"` passou.
- **Não foi conferido:** `make check` inteiro e `make test` completo (só rodei o `tools_precedence` e três testes vizinhos); a frase com um Python sem `pip` (o comando sugerido supõe `pip`); a seção de PyTorch/Keras sem os pacotes.
- **O que ficou:** (a) `make tsan` sem libtsan, em `PENDENCIAS.md`.


## H-072 — 2026-11-18 — Precedência (D-041): `make` com compilador sem `<format>` para na configuração

- **Commit:** d420b39 (PR #20).
- **O que foi feito:** `CMakeLists.txt` confere, por teste de compilação (`check_cxx_source_compiles` com `<format>` e `<span>`, em biblioteca estática para não ligar e valer na compilação cruzada), que o compilador serve, e só então segue. Se não serve, `message(FATAL_ERROR ...)` na frase-padrão: `FALTA compilador C++20 com <format>: antes, make preflight (...)`, com o caminho e a versão do compilador. Antes, um GCC 12 só caía no meio da build, com `fatal error: format`. Como o `quiet-build` imprime o log quando a build falha, a frase aparece também em `make info`, `make selftest` etc. Não é número de versão: é o mesmo critério do `tools/preflight.sh`.
- **Como foi conferido:** caso novo em `tools_precedence`: um `g++` falso (envoltório que repassa ao g++ de verdade, menos para fontes que incluem `<format>`) passado a `cmake -DCMAKE_CXX_COMPILER`; exige saída diferente de 0 e a frase-padrão. **Mutação conferida:** trocando a condição por `if(FALSE)` o CMake configura com sucesso e o teste cai ("devia falhar"). Com o compilador de verdade a configuração passa (`RODA_HAVE_STD_FORMAT - Success`). `make test JOBS=2` (GCC 13 Release, com Vulkan): 0 falhas; pulados (não mudaram): `vulkan_spirv_current_gemm_half`, `tools_win_disk`, `tools_win_vulkan`, `python_torch`, `python_tf`, `python_half_ml_dtypes`. **Não rodei o `make check` inteiro** (Clang Debug `-Werror` e build sem Vulkan).
- **Não foi conferido:** com um GCC 12 **de verdade** (o envoltório simula a recusa do `<format>`, não a mensagem real do compilador antigo); com Clang e MinGW (compilação cruzada) o teste de compilação deve valer, mas rodei só com o GCC 13 daqui; `make debug` e `make tsan`.
- **O que ficou:** (a) `make tsan` sem libtsan e (c) `ml-demo` sem NumPy, em `PENDENCIAS.md`.


## H-071 — 2026-11-17 — Precedência (D-041): `tools/mk` e os alvos do Makefile que chamam programa direto

- **Commit:** pendente: vai no mesmo commit do código, na branch do PR #19 (o hash fica no merge).
- **O que foi feito:** revisão de `tools/mk`, `tools/sanitize.sh` e de todos os alvos do `Makefile` que chamam programa externo. Achado (fato, rodado com um PATH só com `make` e o básico): sem `cmake`, `ctest`, `glslangValidator`, `python3`, `pip`, `clang++` ou sem build, o `make` só mostrava o erro cru do shell (`cmake: No such file`, `Error 127`, `Failed to change working directory`), sem o passo anterior. Agora: (1) uma **função** do Makefile, `need` (não é alvo; a receita continua de uma linha), imprime `FALTA <programa>: antes, <comando> (<por quê>)` em stderr e sai 1; (2) usada em `configure` e `quiet-build` (que cobre `info`, `selftest`, `bench`, `report`, etc.), `tsan`, `shaders`, `wheel` (e o `pip`), `ml-demo`, `test-help` (e a pasta de build) e `check` (`g++` e `clang++`); (3) `tools/mk` confere o `make` antes do `exec`. Quando o passo anterior é instalar pacote, o comando vem escrito e o dono o roda (sem `sudo` no projeto). `tools/sanitize.sh` **não mudou**: é filtro de `stdin`, sem passo anterior, como o próprio arquivo diz.
- **Como foi conferido:** 12 casos novos em `tools_precedence` (PATH reduzido, falsos que só saem 0 para chegar à conferência seguinte, `env -u MAKE` para a variável de fora não esconder a falta de `make`) e **11 mutações**, cada uma remove uma conferência e o teste cai (código de saída 1 conferido, com a mensagem do caso): `configure`, `quiet-build`, `shaders`, `wheel`/python, `wheel`/pip, `ml-demo`, `test-help`/ctest, `test-help`/build, `tsan`, `check`/g++, `check`/clang++, e `tools/mk`. `make help` continua listando tudo; `tools_docs_*` passam; o teste não grava nada no projeto (conferido por `git status`).
- **`make check` (2026-11-17, `JOBS=2`, depois desta mudança):** GCC Release, Clang Debug `-Werror` e build sem Vulkan, `check: ok`; 121, 121 e 110 testes, 0 falhas. Pulados (não mudaram): `vulkan_spirv_current_gemm_half`, `tools_win_disk`, `tools_win_vulkan`, `python_torch`, `python_tf`, `python_half_ml_dtypes`.
- **Não foi conferido:** `make debug` (ASan/UBSan); (a) `make tsan` sem a libtsan (o erro vem do compilador); (b) `make` com compilador sem `<format>` (GCC < 13): o `preflight.sh` confere por teste de compilação, mas o `make` não o chama antes e eu **não vi** o que o CMake imprime; (c) `ml-demo` sem NumPy: não li o Python. Sobre o `sanitize.sh`: lido num terminal sem redirecionar, ele deve esperar a entrada em silêncio (**inferência**: o `sed` lê a entrada padrão; não rodei num terminal).
- **O que ficou:** `PENDENCIAS.md`.


## H-070 — 2026-11-17 — Precedência (D-041): casos de `usb prepare` e de `vk-validate` sem as camadas

- **Commit:** `1424013` (PR #19).
- **O que foi feito:** (1) `tools/vk-validate.sh` ganhou `RODA_VK_SYSTEM_LAYER_DIRS` (só para teste; vazio = as três pastas de sempre): troca as pastas de camadas **do sistema**, então o teste não depende de a máquina tê-las. A pendência dizia que essa variável "ainda não existe": a `RODA_VK_LAYER_ROOT` já existia, mas ela só vale **depois** de as pastas do sistema falharem, então não servia para simular a ausência onde as camadas estão instaladas (como aqui). (2) `tools/usb.sh`: com `tools/link.sh` ausente, o `prepare` rodava `sh link.sh` (que falha), caía no ramo "falta a origem pronta" e mandava rodar `make connect`, **culpando a origem em vez do arquivo**; agora confere o arquivo antes e diz `FALTA o arquivo ...link.sh: antes, git checkout -- link.sh (...)`. (3) Testes: `tools_vk_validate` reescrito para rodar **inteiro em qualquer máquina** (antes, onde as camadas não existiam, saía com 77 depois de conferir só a ausência e pulava o resto: os caminhos 77/0/VUID/código do teste nunca rodavam lá), com a frase-padrão da ausência conferida e a prova de que o teste não roda sem as camadas; `tools_precedence` ganhou o caso "vk-validate sem as camadas"; `tools_link_usb_prepare` ganhou `roda-auto.sh` ausente, `link.sh` ausente, binário ausente e chave ausente, todos sem gravar nada no pendrive. `tests/CMakeLists.txt`: o `tools_vk_validate` saiu da lista de `SKIP_RETURN_CODE 77`, porque já não pula.
- **Como foi conferido:** quatro mutações, cada uma derruba o teste (código de saída 1 conferido, não só a última linha): tirar a checagem do `link.sh` do `usb.sh` (derruba `link_usb_prepare`); trocar a frase do `roda-auto.sh` (derruba `link_usb_prepare`); fazer o `vk-validate.sh` ignorar `RODA_VK_SYSTEM_LAYER_DIRS` (derruba `vk_validate` e `precedence`, porque aqui as camadas do sistema existem e o script as acharia); trocar a frase `FALTA validation layers` (derruba os dois). O caso do `link.sh` ausente **falhou antes da correção** do `usb.sh`, com a mensagem que culpava a origem. Rodados, sem as mutações: `link_usb_prepare`, `link_usb_list`, `link_usb_auto`, `link_usb_args`, `vk_validate`, `precedence`.
- **Fato achado e não mexido:** em `usb.sh`, os ramos do laço de arquivos para `$roda` e `$key` ("antes, make", "antes, make keygen") só alcançam o `prepare` se o `link.sh guide` passar sem eles; o teste mostra que ele recusa antes (a mensagem sai como "falta a origem pronta"). Os dois ramos parecem inalcançáveis hoje. Não removi: é código defensivo e tirá-lo muda comportamento sem pedido.
- **`make check` (2026-11-17, `JOBS=2`):** GCC Release, Clang Debug `-Werror` e build sem Vulkan, `check: ok`; 121 testes, 0 falhas. Pulados (não mudaram): `vulkan_spirv_current_gemm_half`, `tools_win_disk`, `tools_win_vulkan`, `python_torch`, `python_tf`, `python_half_ml_dtypes`. O `tools_vk_validate` **não** pulou.
- **Não foi conferido:** `make debug` (ASan/UBSan) e `make vk-validate` com um driver; os seis casos foram rodados antes, direto pelo `tools_test.sh`. O `vk-validate` com as validation layers **de verdade** sob um driver (já coberto por H-032, que não mudou). Em máquina **sem** as camadas instaladas o `vk_validate` agora roda inteiro, mas eu só rodei numa **com** elas (a variável as esconde, o que é o ponto do teste).
- **O que ficou:** `PENDENCIAS.md` (revisar `tools/mk`, `sanitize.sh` e os alvos do Makefile).


## H-069 — 2026-11-16 — Build do stable-diffusion.cpp com Vulkan (D-051)

- **Commit:** pendente (o dono commita).
- **O que foi feito:** `tools/sd.sh` (`status`, `setup`), `make sd`, três casos `sd_*` do script; o build **real** neste contêiner terminou (`sd-cli`, 75 MiB, `--version` funciona, liga a `libvulkan.so.1`). Documentos: D-051, `FERRAMENTAS` (pt/en, com a saída do `status`), `SECURITY` (pt/en), `architecture.md`, `PENDENCIAS.md`.
- **Como foi conferido:** os casos `sd_*` com ferramentas falsas (16 mutações derrubadas) e o build real. **Defeito real achado:** o ggml-vulkan não achava os cabeçalhos SPIR-V extraídos (faltava o `-isystem`); corrigido e travado por teste. **Deslize meu:** uma mutação do meu teste gravou arquivos falsos em `/usr`; removi e conferi.
- **Não foi conferido:** **rodar um modelo** e **rodar numa GPU**; o RPC; Windows; o pico de memória da compilação numa máquina de 8 GB.
- **O que ficou:** `PENDENCIAS.md`.


## H-068 — 2026-11-16 — `roda-gui`: a interface gráfica, por enquanto sem janela (D-052)

- **Commit:** pendente (o dono commita).
- **O que foi feito:** o alvo `RODA_BUILD_GUI` com `src/gui/` (modelo sem desenho, telas em Dear ImGui, rasterizador por software, `--headless`), `tools/gui.sh` (`setup`, `build`, `shot`, `status`), `make gui`, `test_gui` e `gui_cli`, quatro casos `gui_*` do script. Documentos: D-052, `FERRAMENTAS` (pt/en), `SECURITY` (pt/en), `architecture.md`, `PENDENCIAS.md`.
- **Como foi conferido:** `test_gui` e `gui_cli`; **cerca de 45 execuções de mutação** (as sobreviventes viraram testes: validação do host, cada botão por **clique simulado**, recorte de cada lado, alfa, `--jobs`); duas ficam sem teste (resultado errado do saxpy; limite de índice, só sob ASan). Defeito meu achado pelo teste: pixel na diagonal de um retângulo pintado duas vezes.
  Uma **captura de verdade** foi gerada e olhada (tabela com PASS em verde, mensagem de estado, telas de conexão e cabo).
- **Não foi conferido:** a **janela** (GLFW/Win32 não existem aqui); mouse e teclado reais; Windows/Wine; HiDPI.
- **O que ficou:** `PENDENCIAS.md`.


## H-067 — 2026-11-16 — Energia das placas no `roda info`: NVIDIA, Intel e Windows, só leitura (D-050)

- **Commit:** pendente (o dono commita).
- **O que foi feito:** o bloco **Power** do `roda info` (texto e `"power"` no JSON): `analyze_power` pura + `read_power_inputs` (sysfs da DRM, `nvidia-smi`, `powerprofilesctl`, `powercfg`); os comandos que sobem a energia e os que desfazem são mostrados, nunca executados; cada linha diz sua base. Documentos: D-050, `FERRAMENTAS` (pt/en, com saída de uma árvore falsa), `SECURITY` (pt/en: o `info` agora executa programas de nome fixo), `architecture.md`, `PENDENCIAS.md`.
- **Como foi conferido:** `test_power` e `cli_cases` (árvore de sysfs falsa); **14 mutações** (3 sobreviveram: 1 equivalente, 2 viraram casos novos). O teste da CLI achou um defeito meu (caminho da AMD).
- **Não foi conferido:** **nenhuma saída real** dos programas (formatos supostos); **as fontes**: a documentação da NVIDIA e a da Microsoft estavam fora dos domínios permitidos da rede; **medição** em NVIDIA, Intel e Windows; o driver `xe`.
- **O que ficou:** `PENDENCIAS.md`.


## H-066 — 2026-11-16 — Leitura de disco do planejador no Windows (D-049)

- **Commit:** pendente (o dono commita).
- **O que foi feito:** o ramo de Windows de `measure_disk_read` (leitura sem o cache do sistema, `FILE_FLAG_NO_BUFFERING`, buffer e leituras alinhados a 4096, caminho UTF-8 → UTF-16, link recusado com `no_follow`); o caso `win_disk`; documentos (D-049, `disk.hpp`, `FERRAMENTAS` pt/en, `architecture.md`, `PENDENCIAS.md`, uso do `--help`).
- **Como foi conferido:** compila com MinGW sob `-Werror`; o objeto usa a API de arquivos do Windows; 2 mutações derrubadas (a da flag só depois de apertar o teste).
- **Não foi conferido:** **rodar**: nunca executou, nem no Wine (sem Wine aqui). Nenhum número de disco do Windows existe.
- **O que ficou:** **[dono]** rodar `roda plan --disk-path` no Windows e comparar com `--disk-mib-s`.


## H-065 — 2026-11-16 — `roda apply`: executar o plano inteiro (D-048, protocolo 8)

- **Commit:** pendente (o dono commita).
- **O que foi feito:** `roda apply` / `make apply` (`src/cli/apply.cpp`): mede e planeja; para cada `--model ESTÁGIO=ARQUIVO` leva o arquivo ao servidor do estágio (soma conferida, retomada, pula o de mesmo tamanho dizendo que **não comparou o conteúdo**, `--force`, `--dry-run`) ou confere que existe, se o estágio é local; planeja de novo com o disco do servidor medido de lá.
  `MsgType::model_stat = 50` (`kProtocolVersion` 7 → 8), `remote_model_stat`, `is_valid_model_name`; `cmd_plan` dividido em `compute_plan`/`print_plan`; `--local-mib` no `plan` e no `apply`. Documentos: D-048, `FERRAMENTAS.md` (pt/en, com saída rodada), `SECURITY.md` (pt/en), `architecture.md`, `PENDENCIAS.md`.
- **Como foi conferido:** `apply_e2e` (processos de verdade), hostis de `model_stat` e o cliente em `test_transport`, `cli_cases`. **12 mutações**: 10 derrubadas na hora; a de "pular sem conferir o tamanho" e a de "retomada desligada no apply" **sobreviveram** e viraram dois casos novos no `apply_e2e` (arquivo de outro tamanho é enviado; parcial é retomado), que as derrubam;
  uma ficou **sem teste possível**: a conferência de resposta malformada do `remote_model_stat` (precisa de um servidor hostil de mentira). Um deslize meu: uma rodada de testes falhou porque o binário ainda era o do último mutante; reconstruí e conferi com o binário certo.
- **Não foi conferido:** estágio em **GPU** remota de verdade (aqui só CPU/lavapipe, duas "máquinas" no mesmo contêiner); arquivos de dezenas de GB; Wi-Fi; mais de um servidor; que o RODA **inicie** o ComfyUI/llama.cpp (não faz).
- **O que ficou:** `PENDENCIAS.md`.


## H-064 — 2026-11-16 — `model-put`: retomada do envio e cota total da pasta de modelos (D-047, protocolo 7)

- **Commit:** pendente (o dono commita).
- **O que foi feito:** `kProtocolVersion` 6 → 7 e `MsgType::model_put_resume = 48`; o parcial passa a ter nome fixo `.part-<nome>` e **sobrevive à queda da conexão**; o `resume` relê o parcial (tamanho e SHA-256 voltam ao cliente), descarta link simbólico e parcial maior que o prometido; o cliente retoma por padrão depois de **conferir a soma do começo do arquivo local** (`--no-resume`, `NO_RESUME=1`);
  `ServerOptions::max_model_total_bytes` / `roda serve --model-quota-gib` (arquivos comuns da pasta, parciais incluídos, mais o envio novo; o arquivo substituído e o parcial do próprio nome não contam; conferida antes de abrir arquivo; teto de 4096 entradas). Documentos: D-047, `SECURITY.md` (pt/en), `FERRAMENTAS.md` (pt/en, com saída rodada), `PENDENCIAS.md`.
- **Como foi conferido:** `test_model_resume_server`, `test_model_quota`, `test_model_client_resume` (queda de verdade) e o caso `model_put_e2e` com processos de verdade (retomada e `--no-resume`); `cli_cases`. **20 mutações** no servidor e no cliente, todas derrubadas (duas não compilavam na primeira tentativa e foram refeitas; uma sobrevivente virou checagem nova).
- **Não foi conferido:** sigilo (os arquivos continuam **em claro**); o `O_NOFOLLOW` do `open` da retomada e o `statvfs` sem teste próprio; corrida entre duas conexões do mesmo nome; expiração de parciais velhos; Wi-Fi e hardware real; Windows.
- **O que ficou:** `PENDENCIAS.md`.


## H-063 — 2026-11-16 — Corte por camadas: API em C e Python, e o corte refeito quando um dispositivo cai (D-046)

- **Commit:** pendente (o dono commita).
- **O que foi feito:** (1) `LayeredModel::forward` refaz o corte se um estágio falha com `device_lost`/`timeout`: dispositivo recuperável que volta fica (pesos de novo), senão é excluído **do modelo** e o corte é refeito com os que sobraram; o lote recomeça; `replacements()`; `forward` serializados. (2) `roda_layered_*` em `roda_c.h`/`capi.cpp` (a conferência de camadas de `roda_model_create` virou `convert_layers`)
  e `Context.layered_model`/`LayeredModel` no Python (`_pack_layers` compartilhado com `Context.model`). (3) `FaultBackend` ganhou `dense` e o portão de recuperação "3" (diz que voltou, mas continua falhando). Documentos: D-046, `USO.md` (pt/en), `architecture.md`, `PENDENCIAS.md`.
- **Como foi conferido:** `test_layered` (7 casos novos), `test_transport` com servidor remoto de verdade que cai (com e sem janela de reconexão), `test_capi` (`test_layered_c`), `python_layered`. **28 mutações** (corte 14, remoto 3, API em C 9, Python 2): todas derrubadas **menos** as que não dá para observar (teto de voltas, exclusão gravada sem corte, `measure` e `micro_batches` repassados; ver D-046).
  O teste de crescimento do corte (2 trechos → 3) existe porque a lista de pesos residentes tinha de acompanhar o corte novo.
- **Não foi conferido:** placa de verdade caindo; Wi-Fi; desempenho; Windows (sem teste novo de Windows nesta entrada; `-fsyntax-only` do MinGW nos arquivos novos); o caminho de queda pela CLI `roda layers`.
- **O que ficou:** `PENDENCIAS.md` (item do corte por camadas).


## H-062 — 2026-11-16 — Corte por camadas: `LayeredModel`, `plan_layer_split` e `roda layers` (D-045, modo 3)

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi feito:** `include/roda/layered.hpp` + `src/linalg/layered.cpp` (colocação pura; estágios em threads com micro-lotes em pipeline; falha de um estágio encerra os outros); `src/cli/layers.cpp` (`roda layers`, `make layers`, `RODA_LAYERS_CORRUPT_RESULT`); `test_layered`; `FERRAMENTAS` (pt e en, com saída real), `architecture.md`, D-045, `PENDENCIAS`.
- **Como foi conferido:** `test_layered` (colocação pura, execução com dois dispositivos de CPU de memória limitada contra um oráculo independente, três casos de falha sem travar), `cli_cases`; **26 mutações** derrubam os testes. O teste achou **um defeito de desenho meu** (micro-lote maior que a memória reservada), corrigido. A mutação "a falha não acorda quem espera" **sobreviveu a três versões do teste**
  (cada uma com um motivo que a escondia) até eu medir o que realmente acontecia; no cenário final trava 3 de 3 e o código real passa 5 de 5. Um corte real nesta máquina: `cpu:0` (camadas 0-1) e `vulkan:0` (camada 2), erro relativo 7,8e-5.
- **Não foi conferido:** desempenho do pipeline; dispositivo remoto no corte; o erro do `forward` na CLI; Windows; `make check` completo.
- **O que ficou:** `PENDENCIAS.md` (API em C e Python; medir em máquina real; refazer o corte numa queda; remoto no corte).


## H-061 — 2026-11-16 — "Aplicar" o plano: `roda model-put`, medidas e disco do servidor vistos de lá (D-044, protocolo 6)

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi feito:** protocolo **v6** com `measure_device`, `model_put_begin/chunk/end/abort` e `model_disk_read`; servidor (`--model-dir`, `--max-model-gib`) com o envio validado, em sequência, com soma e temporário apagado; cliente (`remote_put_model`, `remote_disk_read`, `remote_measure_device`); `roda model-put`, `plan --remote-model`;
  `measure_device` movida da CLI para o núcleo; planejador com RAM e disco **por máquina**; `make model-put`/`serve MODEL_DIR=`; `SECURITY` (pt e en), `FERRAMENTAS` (pt e en), `architecture.md`, D-044.
- **Como foi conferido:** `test_transport` (casos hostis e feliz, cliente de ponta a ponta), `tools_model_put_e2e` (dois processos reais), `test_plan` e `cli_cases`; **17 + 5 + 7 mutações** derrubam os testes. Dois mutantes meus não compilavam e dois ficaram inválidos (padrão que não casou): refeitos antes de eu contar como "mortos".
  Um fumaça manual enviou 40 MiB e o SHA bateu.
- **Não coberto por teste (dito em D-044 e SECURITY):** espaço livre (`statvfs`), `O_EXCL`/`O_NOFOLLOW` do temporário, `sane()` do cliente, cota total, retomada, Windows (sem servidor).
- **Não foi conferido:** rede de verdade, arquivos de dezenas de GB, o desktop ao vivo (disco para o modelo); `make check` completo.
- **O que ficou:** `PENDENCIAS.md` (cota, retomada, executar o plano inteiro, rede real, testes que faltam).


## H-060 — 2026-11-16 — Runtime suspenso: o dispositivo que cai é esperado e volta a receber tarefa (D-022, D-008)

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi feito:** `Device::recoverable()`/`try_recover()`; `RemoteDevice` as implementa pela reconexão da sessão; `Runtime`: estado **suspenso** (`DeviceMetrics::suspended`, `recoveries`), `could_run_locked` e o `submit` explícito o aceitam, a recuperação roda na thread do dispositivo sem a trava; `roda_set_reconnect` (C) e `Context(reconnect_s=)` (Python);
  `FERRAMENTAS` (pt e en), D-022 (atualização 2), `kUsage`.
- **Como foi conferido:** 5 casos em `test_runtime` (FaultDevice com portão de recuperação, sem `sleep` para ordenar) e **9 mutações** derrubando-os; `test_transport` com servidor de verdade (3 mutações); `test_capi` e `python_test`. Mutantes que **sobreviveram** a princípio mostraram lacunas do teste (nenhuma tarefa já na fila quando o dispositivo caiu; `recoverable()` de remoto sem janela): fechadas.
  Uma das mutações travava o destrutor do runtime (a espera por tarefas que nunca terminam): o teste usa prazos nos futuros. `ctest` inteiro 108 de 108; `transport` e `runtime` 24 de 24 numa CPU disputada.
- **Não foi conferido:** Wi-Fi real; uma queda no meio de uma conta longa do `matmul`/Python; vários servidores caindo juntos; `make check` completo.
- **O que ficou:** `PENDENCIAS.md` (matmul e adaptadores sob queda no meio; CLI longa com `--reconnect-s`; Wi-Fi real).


## H-059 — 2026-11-16 — `alvo desfazer` devolve o nível de energia de antes (D-040)

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi feito:** `tools/link.sh`: `remember_level`/`saved_level`/`restore_amd_power`/`set_amd_power_high`; arquivo de estado em `$XDG_RUNTIME_DIR` ou `/tmp` (modo 600, só vale se for seu e não link simbólico, níveis da lista fechada do `amdgpu`); `rotina-desktop.md`, `FERRAMENTAS` (pt e en), `SECURITY` (pt e en), D-040 (atualização).
- **Como foi conferido:** `tools_link_alvo` ampliado; **oito mutações** o derrubam. Dois mutantes sobreviveram (escrita desnecessária numa placa já no nível guardado; estado de outro dono) e mostraram lacunas do **teste**, fechadas; o caso do dono do arquivo só roda como root.
- **Não foi conferido:** o desktop real; `XDG_RUNTIME_DIR` na sessão ao vivo.
- **O que ficou:** nada deste item.


## H-058 — 2026-11-16 — O disco entra no planejador: `measure_disk_read`, `--disk-path` e `--disk-mib-s` (D-042)

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi feito:** `include/roda/disk.hpp` + `src/memory/disk.cpp` (leitura sequencial em janelas sem sobreposição, cache solto com `posix_fadvise`; Windows: `not_supported`); `plan_placement(..., disk_bytes_per_s)` e `StagePlacement::from_disk`; `roda plan --disk-path/--disk-mib-s`; `test_disk`;
  `FERRAMENTAS` (pt e en, com saída real), `architecture.md`, D-042 (atualização 3).
- **Como foi conferido:** `test_disk`, `test_plan` e `cli_cases`; **10 mutações derrubam os testes**. Defeito meu achado antes dos testes, ao olhar a saída: com 300 MiB e janelas de 128 MiB, as janelas **se sobrepunham** (356 MiB lidos de um arquivo de 300) e depois um alinhamento a bloco ainda deixava até 4 MiB de sobreposição; refeito em fatias
  exatas. O teste de `plan` que escrevi para "pesos na RAM mas fora da placa" estava errado (os pesos cabiam na CPU); corrigido. Um mutante sobreviveu (a RAM remota contando como local): lacuna do teste, fechada.
- **Não foi conferido:** num disco do dono; se o cache foi mesmo solto (melhor esforço); Windows; `make check` completo.
- **O que ficou:** `PENDENCIAS.md` (disco no Windows; disco e banda do remoto vistos de lá; "aplicar").


## H-057 — 2026-11-16 — Planejador com velocidade e banda medidas (`roda plan --measure`, D-042)

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi feito:** `PlanDevice::gflops` e `h2d_bytes_per_s`, `StagePlacement::streamed_seconds_per_run`; desempate pelo mais rápido medido entre placas locais que cabem; tempo só de mover pesos (bytes transmitidos ÷ banda). `roda plan --measure` (`MEASURE=1`): GEMM 1024³ e escrita de 64 MiB, mediana
  de 3 rodadas por dispositivo; a escrita num remoto vira o enlace. `FERRAMENTAS` (pt e en), D-042 (atualização 2), Makefile (`STAGES`, `LINK_MIB_S`, `MEASURE` declaradas).
- **Como foi conferido:** `test_plan` (2 casos novos) e `cli_cases` (forma da saída e a ressalva); **10 mutações** (7 do planejador, 3 da CLI) derrubam os testes. Rodado aqui: CPU e lavapipe, ~3,9 s, 2,6 GFLOP/s e ~5,9 GB/s.
- **Não foi conferido:** nas máquinas do dono; GEMM de 1024³ pequeno para placa rápida (ruído); o enlace medido por escrita no remoto inclui a sobrecarga do protocolo.
- **Achado que limita o resultado:** a banda medida é RAM → dispositivo e **não inclui o disco**; no caso de H-049 o disco é provavelmente o limite e o plano **subestima**. Dito na saída, no contrato e em `FERRAMENTAS`.
- **O que ficou:** medir o disco, a banda do remoto vista de lá, "aplicar" (`PENDENCIAS.md`).


## H-056 — 2026-11-16 — Reconexão da sessão remota com recuo e geração de buffers (`--reconnect-s`, D-022)

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi feito:** `backends/remote/remote_backend.cpp`: `Session` reconecta na operação seguinte a uma queda, com recuo (250 ms a 4 s) e janela contada da queda (`RemoteConfig::reconnect_window_ms`); cada reconexão sobe a **geração**; o `RemoteBuffer` guarda a geração em que nasceu e, depois de uma
  reconexão, devolve `device_lost` sem mandar o pedido; a liberação de buffer não reconecta. `roda --reconnect-s S` (0 a 3600; só com `--remote`), `REMOTE_RECONNECT_S` no Makefile, `kUsage`, `cli.cmake` (4 casos), `FERRAMENTAS` (pt e en), D-022 (atualização). Sem mudança de protocolo.
- **Como foi conferido:** dois casos novos em `test_transport` (servidor derrubado e religado na mesma porta; janela vencida). **Sete mutações** derrubam o teste. Duas mutações **sobreviveram** a princípio e mostraram lacunas do **teste** (janela vencida definitiva; liberação de buffer sem reconectar), fechadas; uma terceira só morreu depois de eu medir
  que o limite de tempo era errado (a liberação com a mutação leva ~750 ms, não 1000). O `transport` passou 20 de 20 numa CPU disputada (como em H-052).
- **Não foi conferido:** **Wi-Fi de verdade** (só loopback); o **runtime** não usa a reconexão (`kills_device`, D-008); o Python e o `matmul`; Windows; o `make check` completo.
- **O que ficou:** o item da reconexão em `PENDENCIAS.md` (runtime suspenso, ML/Python, Wi-Fi real).


## H-055 — 2026-11-16 — Planejador por papéis, primeira fatia: `roda plan` (D-042, D-024)

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi feito:** `include/roda/plan.hpp` + `src/scheduler/plan.cpp` (`plan_placement`, função pura), `src/cli/plan.cpp` (`roda plan --stage NOME:PESOS_MIB:PICO_MIB:once|loop[:SAIDA_MIB] [--link-mib-s N] [--json]`),
  `make plan`, `kUsage`, `FERRAMENTAS` (pt e en), `architecture.md`, `D-042` (atualização). Decide onde cada estágio roda **pela memória**, diz o que não cabe e quantos MiB são trazidos de novo a cada execução, conta a rede e avisa
  que o modelo precisa estar na máquina remota.
- **Como foi conferido:** `test_plan` (6 casos) e 9 mutações que o derrubam; `cli_cases` com 13 casos novos (faixas, formato, nome repetido sai 1, forma da saída, estágio gigante dito como "não cabe") e 4 mutações. **Defeito de método achado:** duas das mutações
  do planejador "sobreviveram" a princípio por defeito da própria mutação (uma não compilava e o teste antigo rodou no lugar; outra mexia onde não tinha efeito); refeitas, morrem. `ctest` inteiro conferido no fim (ver abaixo).
- **Não foi conferido:** nas **máquinas do dono** (aqui só CPU e lavapipe); a velocidade dos dispositivos e a banda real (não entram no plano); a escolha da RX 5700 para o codificador gigante (discutível, não medida); Windows.
- **O que ficou:** os itens de `PENDENCIAS.md` (velocidade e banda medidas, "aplicar", corte por camadas, rodar nas máquinas do dono).


## H-054 — 2026-11-16 — Rotina do desktop ao vivo: `link.sh alvo` e `alvo desfazer` (D-040), em simulação

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi feito:** `tools/link.sh` ganhou `alvo` (papel sempre server): 1) IP fixo `NET.1/24` com gateway e DNS `NET.2` por `sudo nmcli` (sem NetworkManager, `sudo ip addr add`); 2) energia das placas **AMD**
  (vendor `0x1002`) em `high` por `sudo tee`; 3) o `serve` de sempre. Cada passo mostra o comando e o desfazer e pergunta antes (`confirm`; sem terminal, só com `--yes`); fora do ao vivo recusa e só vai com `--yes`.
  `alvo desfazer`: energia a `auto`, apaga `roda-direto`, para o `roda serve`. `nm_apply` aceita `nmc`/`nm_extra` (padrão igual ao de antes). Página `docs/rotina-desktop.md`; `FERRAMENTAS` (pt e en) e `SECURITY` (pt e en).
- **Como foi conferido:** caso novo `tools_link_alvo` (sysfs, DRM, `nmcli` e `sudo` falsos). **Nove mutações, todas derrubam o caso:** sem o gate do ao vivo, sem gateway, sem `sudo`, energia errada, mexer em qualquer
  vendor (a NVIDIA mudaria), sem perguntar, `desfazer` sem voltar a energia, sem apagar a conexão e `desfazer` aceito sem `alvo`.
- **Não foi conferido:** **o desktop real**: nada disto rodou em Ubuntu ao vivo, com o NetworkManager dele, com a RX 5700 ou com o `sudo` dele. O exemplo em `FERRAMENTAS` é saída simulada e diz isso.
- **O que ficou:** os itens da seção "Rotina do desktop" em `PENDENCIAS.md` (rodar no real; NVIDIA/Intel/Windows; guardar o nível de energia anterior).


## H-053 — 2026-11-16 — Regra de precedência (D-041) nos scripts que faltavam

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi feito:** a mensagem de pré-requisito ausente passou para `FALTA <o quê>: antes, <comando> (<por quê>)` em `preflight` (cada FALTA, com o comando de instalação impresso no fim), `report`
  (binário), `inventory` (build/roda, dentro do relatório; o resto segue), `bundle` (git, clone, sha256sum), `usb` (lsblk, origem não pronta, arquivos do kit), `vk-validate` (binário e camadas),
  `docs` (sha256sum), `ci` (gh), `reverse` (Node e npm, no check e no install) e `roda-check.cmd` (a chave, em inglês). Os testes antigos que conferiam o começo da frase continuam valendo.
- **Como foi conferido:** caso novo `tools_precedence` (PATH mínimo para simular a falta). **Mutação por script:** tirando a frase do passo anterior de um script de cada vez, o caso **cai nos 10**,
  cada um no seu passo. Uma primeira versão do caso "morria" nos últimos por um motivo errado (a cópia mutada não era um clone do git); corrigido com um repositório temporário. `ctest` inteiro: 105 de 105
  (4 pulados por falta de framework/shader).
- **Não foi conferido:** `usb prepare` com os arquivos do kit ausentes e `vk-validate` sem as camadas (ver `PENDENCIAS.md`); o `make check` completo (Clang Debug, build sem Vulkan) e Windows.
- **O que ficou:** os dois itens da seção "Regra de precedência" em `PENDENCIAS.md`.


## H-052 — 2026-11-16 — Teste `transport` instável sob carga: esperas por contador no lugar de `sleep` e de corrida com `max_connections`

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi achado (fato):** com testes e laços de CPU presos a **uma só CPU**, `test_transport` falhou em `tests/test_transport.cpp:478` (`creg.reports()[0].state == available`) 1 vez em 33 rodadas; com 6 e depois 8 laços em
  4 CPUs, 60 de 60 passaram (não reproduz). **Causa (inferida do código, não de um log):** `max_connections` vale 4 e o servidor recusa a conexão nova quando `active >= max_connections` (`server.cpp:211`); `active` só cai quando a thread
  da conexão termina (`server.cpp:279`). Em `test_hostile_frames`, as conexões hostis (forjada, grande, lixo) já foram fechadas pelo cliente, mas as vagas ainda não foram soltas quando o cliente novo chega: ele é recusado por excesso.
  Um segundo ponto com a mesma espécie de defeito: `test_wrong_key` esperava o contador de recusas com `sleep_for(50 ms)` (a regra do `CLAUDE.md` manda esperar o contador).
- **O que mudou:** `wait_active_at_most` e `wait_auth_failures` (esperam o evento, com prazo máximo nomeado `kServerEventDeadlineMs` = 5 s só como limite); usadas nos dois casos e em `test_both_sides_verify`.
- **Como foi conferido:** o binário antigo e o novo, alternados sob a mesma carga numa CPU, 33 rodadas cada: **antes 1 falha (mesma linha 478), depois 0**. É amostra pequena e a falha é rara: **não é uma mutação determinística**; a evidência mais forte é a leitura do código.
- **Não foi conferido:** o `ctest` inteiro e o `make check` depois da mudança do teste (só o `transport`); o `transport` em Windows/Wine.
- **O que ficou:** nada deste item. Se voltar a falhar, guardar o log antes de rodar de novo.


## H-051 — 2026-11-16 — `winpkg.sh` monta o pacote do Windows com o backend Vulkan (`--vulkan-headers`, D-043)

- **Commit:** pendente (o dono commita) / ver o commit que traz esta entrada.
- **O que foi feito:** `tools/winpkg.sh` ganhou `--vulkan-headers DIR` (e procura `.tools/vulkan-headers/usr/include`); com cabeçalhos, configura o CMake com `-DRODA_WITH_VULKAN=ON -DRODA_VULKAN_HEADERS=...`;
  sem eles, o pacote sai sem Vulkan e o script avisa o comando que falta (D-041); pasta pedida sem `vulkan/vulkan.h` sai com 1 dizendo o passo anterior. Também acha o MinGW em `.tools/mingw-root/usr/bin`.
  Os leia-me do pacote (pt e en) deixaram de dizer que não há Vulkan local e dizem que **não foi testado no Windows**. `FERRAMENTAS` (pt e en) com a saída real.
- **Como foi conferido:** execução real do script (compilação cruzada completa, `roda.exe` com a string `vulkan-1.dll`, zip e soma). Caso novo em `tools_winpkg` (cabeçalhos ausentes: sai 1, com `FALTA ... antes,` e o comando):
  **cai** quando a conferência de `vulkan/vulkan.h` é removida (mutação conferida).
- **Não foi conferido:** execução do pacote no Windows (nem Wine neste ambiente); o caminho "sem cabeçalhos, só aviso" não tem teste próprio (depende do que existe em `.tools/`).
- **O que ficou:** rodar no Windows do dono (par 4 em `PENDENCIAS.md`).


## H-050 — 2026-11-16 — Backend Vulkan no Windows: loader por `LoadLibrary` só de `System32` (D-043, D-036 passo 2)

- **Commit:** pendente (o dono commita).
- **O que foi feito:** `backends/vulkan/vk_dynlib.hpp` (novo) abre o loader (`dlopen` no Linux; `LoadLibraryExW` com `LOAD_LIBRARY_SEARCH_SYSTEM32` no Windows, `LoadLibraryW` quando o usuário
  dá `RODA_VULKAN_LIBRARY`); o `#error` do `vulkan_backend.cpp` saiu; `CMakeLists.txt` ganhou `RODA_VULKAN_HEADERS` para a compilação cruzada; ajuda da CLI, `FERRAMENTAS` (pt e en) e
  `SECURITY` (pt e en) atualizados.
- **Como foi conferido (fato):** MinGW-w64 GCC 13.2, baixado para `.tools/mingw-root` com `apt download` + `dpkg -x` (nada instalado), compilou o `roda.exe` com Vulkan sem aviso; o
  Linux (GCC, `-Werror`) passou o `ctest` inteiro: 103 de 103, 4 pulados. Teste novo `tools_win_vulkan` (pula com 77 sem MinGW): **falha** com o `#error` de volta e **falha** sem a
  restrição a `System32` (as duas mutações conferidas); com o código restaurado, passa.
- **Não foi conferido:** **qualquer execução no Windows**: sem Windows, sem GPU e sem Wine aqui. Não se sabe se a `vulkan-1.dll` abre, se a RTX 4050 aparece, nem se o cliente
  remoto continua certo. Clang Debug e o `make check` inteiro não foram rodados; só o GCC Release com `-Werror`.
- **O que ficou:** `winpkg.sh` com Vulkan (opção `--vulkan-headers`); rodar no Windows do dono (`PENDENCIAS.md`, par 4).


## H-049 — 2026-11-15 — Medição A1 de D-042: LTX-2.5 no ComfyUI em 0,4 e 0,9 MP (5 s)

- **Commit:** pendente (o dono commita). Só documentos; a medição foi feita pelo dono.
- **O que foi feito:** o dono rodou o fluxo de imagem para vídeo do LTX-2.5 (5 s, 24 fps, 9:16) em 0,4 e 0,9 MP e colou a configuração e o log. Os números e as correções estão em D-042
  ("atualização (2)"): o 22B é o modelo de difusão, o codificador é um Gemma de 12B, os pesos int8 somam ~35 GB, o ComfyUI transmite os pesos (dynamic VRAM loading), 0,9 MP custou 1,35× o tempo.
- **Como foi conferido:** conta feita a partir do log (tempos por passo, razões). Nada rodou no RODA.
- **O que não foi conferido:** pico de VRAM e RAM; a duração de 30 s que dava OOM; o que ocupa os ~135 a 168 s fora das amostragens; a hipótese de que o estágio 1 é limitado por mover pesos; a qualidade
  das saídas; o significado de "convrot" no nome dos arquivos.
- **O que ficou:** o item A1 em `PENDENCIAS.md`, com o que falta.


## H-048 — 2026-11-15 — Planejador por papéis (D-042, C1) e leitura das fontes sobre `stable-diffusion.cpp`, LTX e ROCm (C6)

- **Commit:** pendente (o dono commita). Só documentos.
- **O que foi feito:** a D-042 ganhou a seção do planejador por papéis (medir, planejar, mostrar, aplicar) e o registro do que as fontes dizem. Lida a documentação do
  `stable-diffusion.cpp` (README, `models/ltx2.md`, `models/wan.md`, `guides/rpc.md`, `guides/backend.md`, `guides/performance.md`, `build.md`) por dois subagentes de leitura; o que o doc
  afirma e o que é inferência ficaram separados na decisão. Fontes secundárias (buscas) marcadas como tais.
- **Como foi conferido:** só leitura de documentação; **nenhum código rodou**, nenhuma ferramenta foi compilada.
- **O que não foi conferido:** a página oficial do LTX no Hugging Face e a documentação do LTX (rede da sessão bloqueou `huggingface.co` e `docs.ltx.video`); a matriz oficial do ROCm; o
  README oficial do ComfyUI-MultiGPU; se o Vulkan do `stable-diffusion.cpp` roda LTX/Wan e se o RPC cobre o módulo de difusão; o final do `wan.md` (cortado na leitura).
- **O que ficou:** os passos (a) a (d) da pendência de D-042 em `PENDENCIAS.md`.


## H-047 — 2026-11-15 — Ficha técnica em LaTeX e PDF (`make docs-pdf`)

- **Commit:** pendente (o dono commita).
- **O que é:** `docs/ficha-tecnica/ficha-tecnica.tex` e o PDF (12 páginas): a matemática e o modelo de execução do RODA, cada fórmula ligada à
  constante, ao shader ou ao arquivo que a usa (caixas "No código") e às medidas do histórico (caixas "Medido"), com 18 referências para estudar
  (IEEE 754, Higham, Goldberg, Vulkan, roofline, Amdahl, Gustafson, Graham, Dean e Barroso, Lamport, FIPS 180-4, RFC 2104/4231/1122/5482, Intel SHA, Mudge).
  `make docs-pdf` compila (duas passadas; sem `pdflatex`, diz o que instalar: teste `tools_docs_pdf`). Temporários do LaTeX no `.gitignore`.
- **Como foi conferido:** compila sem erro e sem linha passando da margem; as páginas foram vistas como imagem (capa, roofline, rede). As contas do texto
  conferidas: pesos do MLP 1024–2048–2048–512 = 28 MiB (uma primeira versão dizia 14,7: erro meu, corrigido), entrada e saída do lote 8192 = 48 MiB, saxpy a
  0,11 GB/s ≤ 0,018 GFLOP/s, keepalive 10 + 3·5 = 25 s (o `droptest` viu 26 s). As constantes vêm do código (`kRelTol`, `kReduceChunk`, `kMaxGemmMacs`, `kMinSplitMacs`,
  `kPiecesPerDevice`, `kMaxShareSlowdown`, `kOverrunFactor`, `kTailTasks`, `kKeep*`, `kFenceTimeoutNs`, `kVkBudgetFraction`) e dos shaders.
- **Limites:** sem o `babel` português instalado (hifenização em inglês; os títulos foram traduzidos à mão); o teto do gráfico roofline é ilustrativo (dito no texto);
  só o ponto da RTX 4050 é medida.

## H-046 — 2026-11-15 — `make resumo` em Markdown com a melhor validação disponível; VS Code com IntelliSense de verdade; regra dos includes

- **Commit:** pendente (o dono commita).
- **`resumo` (`tools/resumo.sh`):** agora `resumo-maquinas.md`, com tabelas no topo (dispositivos, selftest, gemm, ganho em conjunto) e a saída crua
  recolhida em `<details>`. Usa a **melhor validação disponível**: `--full` roda o experimento completo antes; senão, o experimento completo mais novo de
  `experiments/` (sem falhas; com `REMOTE`, com cargas remotas; avisa se é de outro commit ou tem mais de 7 dias); sem nenhum, só o teste rápido, com a
  sugestão do `--full`. `--quick` e `--full` juntos é uso errado. `/resumo-*.md` no `.gitignore`. As linhas `FALTA` na tela saem sem as crases do Markdown.
- **Conferido:** contra o desktop (308 linhas, completo; escolheu `experiments/rodada-20261114T230047Z/` e avisou que é de outro commit). `tools_resumo`
  com três experimentos falsos (o mais novo com falha, um só local, um com remoto): escolhe o certo com e sem `--remote`; **mutação:** aceitar experimento
  com falha derruba o teste.
- **VS Code (`.vscode/` e a configuração global do dono, com cópia em `~/.config/Code/User/settings.json.bak-roda-20261115`):** o `clangd`
  existe (baixado pela própria extensão em `globalStorage`, versão 23.1.0; não está no PATH) e entende o projeto (`clangd --check` no
  `spread.cpp`: carrega o `compile_commands.json`, acha os cabeçalhos do GCC 15). O conflito vinha de configurações misturadas: a global apontava
  a extensão da Microsoft para o CMake Tools e para cabeçalhos do GCC 11 (`/usr/include/c++/11`, que não existem aqui), com o CMake Tools e o
  Makefile Tools configurando sozinhos ao abrir. Agora: **clangd = IntelliSense** (`.clangd` com `UnusedIncludes: Strict`, para a regra dos
  includes aparecer no editor; `.vscode/settings.json` com o `--compile-commands-dir`); **cpptools = só o depurador** (IntelliSense, autocompletar,
  sublinhado e formatação dele desligados, global e no projeto); CMake Tools e Makefile Tools sem configurar ao abrir (global). `tasks.json`
  (Ctrl+Shift+B = `make`) e `launch.json` (F5 depura o `roda` na build com ASan). `/.cache/` no `.gitignore`. **Não conferido** pelo agente: o
  Ctrl+clique e o aviso de include sem uso no editor (o `clangd --check` não mostra esse aviso; é preciso recarregar a janela).
- **Regra dos includes** no `CLAUDE.md` (pedido do dono): arquivo tocado sai sem include/import sem uso; aplicada aos arquivos desta sessão
  (`<csignal>` do `serve.cpp` foi para dentro do `#if` do Linux; o `server_unsupported.cpp` passou a incluir o `<memory>` que usa).

## H-045 — 2026-11-14 — `make resumo` com "sua placa sozinha × todas juntas"; o agente deixa o git com o dono

- **Commit:** pendente (o dono commita; regra nova no `CLAUDE.md`: o agente não faz stage, commit nem push).
- **O que mudou:** o `resumo` ganhou a seção do ganho em conjunto: `roda spread --gpu-only --repeat 3` em duas cargas (gemm 512 × 32, muito cálculo;
  saxpy de 1M × 32, muito dado), com o tempo de cada GPU sozinha, o de todas juntas, o ganho sobre cada uma e uma linha de leitura.
- **Achado no caminho (defeito meu, corrigido):** com o sistema em português, o `mawk` lia "383.7" como 383 e comparava os tempos como texto, e a
  primeira versão da tabela apontou a RX 5700 pela rede (1 596 ms) como a mais rápida. O `awk` agora roda com `LC_ALL=C` e a comparação é numérica. O
  teste `tools_resumo` usa números que expõem isso em `pt_BR` (**mutação:** sem a correção, ele cai).
- **Medido (uma rodada, fato):** gemm: RTX 4050 sozinha 131 ms, todas juntas 149 ms (0,88×: juntar atrasou); saxpy: Intel sozinha 348 ms, todas 261 ms
  (1,33×). A RTX oscilou de 131 a 366 ms entre rodadas do mesmo dia; **inferência:** gerência de energia da NVIDIA no notebook (D-040, a conferir).
- **Não foi conferido:** a causa da oscilação da RTX; o ganho com a RX 5700 local (sem rede) num desktop com placa e monitor.

## H-044 — 2026-11-14 — Regra de precedência (D-041): `make resumo`, dicas do passo anterior na CLI e as regras no `CLAUDE.md`

- **O que mudou:**
  - `tools/resumo.sh` + `make resumo`: um arquivo de leitura na raiz (`resumo-maquinas.txt`, fora do git) com dispositivos, selftest, gemm de cada
    GPU e o "por dentro" das duas máquinas (CPU, memória, energia das placas). Cada passo anterior ausente (binário, chave, servidor, SSH do desktop)
    vira `FALTA ...: antes, <comando> (<por quê>)` na tela e no arquivo.
  - CLI: chave ausente agora diz copiar a do servidor ou `roda keygen`/`make keygen`; servidor fora do ar dá `roda: hint:` com o servidor do outro lado
    e o `make link-remote`.
  - `CLAUDE.md`: seção "Arquitetura e regras de trabalho" (precedência D-041, camadas, sistemas D-036, portátil e seguro, padrão D-040, interface
    D-037, release e CI, comandos para o dono em zsh, Makefile, ciclo de cada etapa). Decisão D-041.
- **Como foi conferido:** `make resumo` contra o desktop (130 linhas, completo, ~8 s; RTX 4050 578 e RX 5700 379 GFLOP/s, energia `high`); servidor errado,
  chave ausente e binário ausente ao vivo, cada um com o passo anterior. Testes: `tools_resumo` (seções, três `FALTA` com o passo anterior, saída 1 sem
  binário, usos errados) e dois casos novos em `tests/cli.cmake`. **Mutações:** fingir que o servidor sempre responde derruba o `tools_resumo`; tirar a
  dica do servidor derruba o `cli_cases`.
- **Não foi conferido:** os outros scripts contra a frase-padrão (pendente em D-041); o `resumo` com o desktop no IP fixo `.1`.

## H-043 — 2026-11-14 — Windows como origem, passo 1: `roda.exe` cliente (Winsock) e pacote portátil (D-036, par 4)

- **O que mudou:**
  - `src/transport/sock.hpp` (novo, interno): socket por sistema — no Linux, as mesmas chamadas POSIX de antes; no Windows, Winsock
    (`WSAStartup` uma vez, `WSAPoll`, `ioctlsocket`, `closesocket`, `WSASocketW` sem herança, erros em inglês por `FormatMessage`).
    `wire.cpp` passou a usá-la; o `Connection` guarda um `sock_t`. `TCP_USER_TIMEOUT` só onde existe (Linux).
  - Aleatório no Windows por `BCryptGenRandom`; chave criada com `_open(_O_EXCL)`; o aviso de permissão da chave só no Linux.
  - Servidor: no Windows o CMake troca o `server.cpp` por `server_unsupported.cpp` (`roda serve` responde `not_supported` com o motivo);
    `load_key`/`create_key_file` saíram do `server.cpp` para o `remote_backend.cpp` (são do cliente também).
  - CPU no Windows: modelo pelo registro, arquitetura e núcleos pela API, RAM por `GlobalMemoryStatusEx` (antes, `arch unknown` e orçamento de 1 GiB).
  - `bench`: `gmtime_s` no Windows. `serve`: no Windows diz que não existe ainda.
  - `cmake/mingw-w64.cmake`, `tools/winpkg.sh` + `make win-package` (pacote portátil, sem a chave, com `roda-check.cmd` só de leitura e
    leia-me pt/en com a seção de segurança) e `packaging/windows/`. `SECURITY.md` (pt e en): seção "Uso local, o pacote do Windows e o que ainda falta".
- **Como foi conferido (fato):**
  - Compilação cruzada com **MinGW-w64 GCC 13.2** (`-static`, sem Vulkan). No **Wine 10**: `roda.exe info --remote` listou os 3 dispositivos do
    desktop e o `selftest` passou nos 4 (erro 0); `test_core`, `test_dtype`, `test_policy`, `test_cli_util`, `test_runtime` e `test_conformance cpu`
    passaram. O `roda-check.cmd` do pacote, rodado pelo `cmd` do Wine, gravou o relatório com `info`, `selftest` e `bench` da RX 5700 (rc=0 em todos).
  - `tools_winpkg` (zip, CRLF, somas, recusa de exe sem `MZ`, usos errados); **mutação:** copiar a chave para o pacote faz o teste cair. O teste
    também achou um defeito: com `--out` absoluto o zip ia para um caminho errado (corrigido).
  - No Linux, `make check` depois da mudança no transporte (ver o commit).
- **Commit e release:** `ded7091`; pré-lançamento **`v0.1.0-alpha.1`** no GitHub com `roda-windows-x86_64-ded7091.zip` (sha256
  `4e7ae75362551d9c619a06475e085a405ced0d5110a0a722189611b68278d6ad`), compilado aqui (sem workflow; o CI segue pausado).
- **Não foi conferido:** **Windows de verdade** (o primeiro teste é do dono); `test_capi` e `test_transport` no Windows (o primeiro usa `setenv`, o
  segundo precisa do servidor); keepalive do TCP no Windows; a data do relatório (o Wine não tem PowerShell: saiu `now`).

## H-042 — 2026-11-14 — `droptest` com cabo de verdade, RX 5700 em `high` (2,6×), dispositivo lento fora do `split`, `ci.sh` no gh 2.46, interface validada

- **`droptest` (dono, com o cabo):** o dono relatou que os dois lados encerraram certo. O arquivo da pasta é o da tentativa antiga (a nova rodou sem
  `tee`); do lado do servidor, o log do vigia (`~/roda/drop.log`, lido com `make link-desk`): cabo caiu aos 7 s, o `roda serve` soltou a conexão
  **26 s depois** (aos 33 s), o cabo voltou aos 53 s, e o mesmo processo do serve (PID 9105) seguiu no ar. O tempo do lado do cliente não ficou registrado.
- **RX 5700 com `power_dpm_force_performance_level=high`** (dono rodou o `sudo` no desktop; agente leu o estado depois: `high`): `bench --kernel gemm --dim 1024`
  local no desktop: **374,7 GFLOP/s** contra 146,5 no `auto` (2,6×); upload 3,27 GB/s. Confirma a hipótese de H-041: o limite era a gerência de energia.
  As medições seguintes desta entrada já são com `high` (vale até o desktop reiniciar).
- **Dispositivo lento fora do `split` (código):** `speed_weights` dá peso 0 a quem é mais de `kMaxShareSlowdown` = 8 vezes mais lento que o mais rápido válido
  (palpite calibrado nos dados de H-041); o relatório diz quem ficou de fora (`left out ...`, e `left_out` no JSON). Pelo cabo: `split speed` de **0,38× para 1,04×**
  (o remoto ficou fora). Teste em `test_cli_util` com os números reais; **mutação:** sem o corte o `cli_util` cai. Falta o mesmo no `matmul` e no modelo residente.
- **A2/A3 no gemm** (`spread --kernel gemm --dim 512 --tasks 32 --gpu-only --repeat 7`, pela rede, `experiments/rodada2/`): as três GPUs juntas deram
  **1,81× (pull), 1,88× (cost) e 2,01× (hedge)** a melhor sozinha; mas o desvio do conjunto é ~25% (203 ± 49, 188 ± 55, 179 ± 44 ms): **não dá para dizer que A2/A3 ganham**.
- **CI pausado a pedido do dono:** o `tools/ci.sh` usava `gh variable get`, que o gh 2.46 do Ubuntu 26.04 não tem (o `status` dizia "ESTADO DESCONHECIDO").
  Passou a ler por `gh variable list --jq`. O `gh` falso do `tools_ci_flow` agora imita o 2.46 (sem `get`); **mutação:** o script antigo faz o teste cair.
  Depois: `make ci ARGS=pause` gravou `CI_ENABLED=false` e o `status` confirma `PAUSADO`.
- **Interface:** Dear ImGui validado no Linux (ligado ao RODA, 7 dispositivos e selftest pela janela) e num `.exe` de Windows feito com MinGW e rodado no Wine
  (Direct3D 11, Winsock até o `roda serve` do desktop). Detalhes e limites em D-037.
- **Não foi conferido:** o tempo do cliente no `droptest`; a RX 5700 em `high` pela rede; `.exe` no Windows de verdade.

## H-041 — 2026-11-14 — Segunda rodada de hardware (pelo dono), `droptest` consertado, `link desk`/`push` para zsh, RX 5700 em clock baixo

- **Rodada do dono** (saídas em `experiments/rodada/`, fora do git; commit `d49b665`): passaram `make check` (99/99/88), `make debug` + ctest (95),
  `make tsan` (13), `make vk-validate` no notebook e **na RX 5700**, `make docs`, `selftest` remoto (7), conformidade e `core`/`runtime`/`dtype`/
  `policy`/`transport` no desktop, `stability` de **600 s** sem erro nas duas placas (RTX 4050: 48603 iterações, −4,3%, sem sensor; RX 5700: 49183, −0,2%,
  48 a 60 °C). Falhou só o `droptest` (abaixo).
- **`droptest`: causa e conserto.** O comando remoto que inicia o vigia fazia `pkill -f "[w]atch.sh"`, e a mesma linha tinha `nohup sh watch.sh`: o pkill
  matava o próprio shell remoto e o ssh voltava com erro ("não iniciou o vigia no desktop"). Agora o vigia é parado pelo PID que ele grava (`watch.pid`).
  O `ssh` falso de `tests/tools_test.sh` passou a **executar** o comando de partida num `sh` em pasta isolada; **mutação:** com o pkill antigo o
  `tools_link_droptest` cai (e, ao rodar a mutação, o pkill antigo matou o meu próprio shell, cuja linha também tinha o nome: o mesmo mecanismo).
  O teste com o cabo de verdade continua por fazer.
- **`link.sh desk` e `push`** (`make link-desk CMD=...`, `make link-push FILES=...`): rodar um comando no desktop e enviar arquivos sem variáveis de SSH
  no shell do usuário (a lista de comandos que dei pedia `bash` porque o zsh não divide `$SSHO` em palavras). `desk` devolve a saída e o código do
  comando remoto; os passos de rede vão para a saída de erro. Achado ao usar: o `make` expandia os `$` do `CMD`; corrigido com `$(value CMD)`.
  Testes no `tools_link_desk` (comando inteiro, código 7 repassado, saída limpa, modos do `push`, arquivo ausente, usos errados, `$`/aspas pelo make);
  **mutações:** `exit 0` no lugar do código remoto e `$(CMD)` no lugar de `$(value CMD)` fazem o teste cair. Rodado ao vivo no zsh.
- **Leitura dos experimentos (fato = está nos arquivos; inferência = marcada):**
  - A2/A3 com 10 rodadas (`spread`, 32 saxpy, `--gpu-only`): pull 260,9 ± 4,1 ms, cost 254,9 ± 9,0, hedge 251,4 ± 8,2. Diferenças de 2 a 4%, dentro
    do desvio e abaixo dos 10% de D-011: **nesta carga A2 e A3 não compensam**. O hedge duplicou 1 tarefa.
  - Dividir uma operação só com o remoto junto **piora**: `split speed` 0,38× (o remoto recebeu 2,9% do vetor e mesmo assim fechou em ~64 ms, contra 24 ms
    da RTX sozinha), `ml-demo [1]` matmul 2048 com 3 GPUs 0,39× da RTX sozinha. Inferência: o peso por velocidade não conta o custo fixo da rede por
    pedaço; um dispositivo cujo pedaço não termina antes de o melhor fazer tudo deveria ficar de fora.
  - Pesos residentes: 1,14× (RTX), 1,11× (RX 5700 pela rede), 1,54× no conjunto. Modelo residente RTX + RX 5700: 1,19× a RTX sozinha.
  - Teto de sobreposição: com **gemm 1024** a RTX 4050 dá **35,6%** e a RX 5700 local **38,7%** (o `experiment` usa saxpy: 0,7% e 0,3%). Pelo critério de
    D-011 (> 10%), a sobreposição de cópia e cálculo (B1 a B3) passa a ter justificativa **para cargas de gemm**; é teto, não medição.
  - **RX 5700 em clock baixo** (medido agora com `make link-desk`): `power_dpm_force_performance_level=auto`; com o gemm rodando, núcleo em 995 MHz (máx.
    1750) e memória no estado mais baixo, 100 MHz (máx. 875), `gpu_busy_percent` 60%; no `stability` o núcleo ficou em 800 MHz o tempo todo. Inferência: o
    gemm de 146 GFLOP/s na RX 5700 está limitado em parte pela gerência de energia, que não sobe com rajadas curtas; hipótese a testar com o nível `high`.
- **Não foi conferido:** o `droptest` com o cabo de verdade; o desempenho da RX 5700 com `power_dpm_force_performance_level=high` (exige sudo no desktop).

## H-040 — 2026-11-14 — Manutenção: guarda do `spread`, Python sob ASan, `vk-validate` no `ctest`, números do `mlp_chain`, bloco de saída do `link`

- **O que mudou:**
  1. `tools_spread_seam` (`tests/tools_test.sh`): `spread.cpp` tem de chamar `submit_spread_task` e não pode chamar `submit`/`submit_hedged` direto.
     Fecha o que H-034 deixou de fora. **Mutação:** trocar a chamada por `rt.submit(...)` fez o teste cair.
  2. `python_asan_*` (`tests/CMakeLists.txt`): numa build com `-fsanitize=address` (a do `make debug`) os casos Python sem PyTorch/TensorFlow
     (`numpy remote resident model checkpoint config half half_remote`) rodam com o runtime do ASan em `LD_PRELOAD` (achado pelo compilador da build; `detect_leaks=0`).
     Conferido: 8/8 passam em `build-debug`; sem o `LD_PRELOAD` o mesmo caso aborta ("ASan runtime does not come first"), então o teste depende mesmo dele.
  3. `vulkan_validation_layers`: o `vk-validate.sh` roda de verdade dentro do `ctest` quando as camadas existem no sistema ou em `.tools/root` (`RODA_VK_LAYER_ROOT`
     posto pelo CMake); sem elas o teste nem é registrado. Passou aqui em 12,8 s (Intel, RTX 4050, llvmpipe). **Não** foi feita mutação do backend para ver a camada acusar erro: o que se
     conferiu é que o script roda e sai 0; a lógica de sair 1 com VUID já era coberta pelo `tools_vk_validate` com falsos.
  4. `FERRAMENTAS.md` (pt e en): a tabela do `make modes` agora é a saída da versão nova (com `dense`), rodada nas placas hoje (H-032); o aviso de "ainda não rodou nas placas" saiu,
     e a hipótese de `dense` ser mais rápido que `gemm` + viés + ReLU no host continua dita como hipótese.
  5. `FERRAMENTAS.md` (en): o bloco de saída do `link.sh` dizia `make link ARGS=undo`; o script real imprime `make link-down` (a divergência que H-039 achou).
- **Não foi conferido:** o `python_asan_*` fora do GCC (com Clang o runtime tem outro nome; o CMake tenta os dois, mas só o GCC foi rodado); PyTorch/TensorFlow sob ASan.

## H-039 — 2026-11-14 — `docs check` compara os comandos dos blocos `sh` nos dois idiomas

- **O que mudou:** `tools/docs.sh check` extrai de cada bloco ```` ```sh ```` (de fonte e tradução) uma assinatura: alvos depois de `make`/`mk`, opções `--x`,
  variáveis `NOME=` e caminhos `tools/...`; comentários, `<...>`, valores e aspas ficam de fora. Número de blocos ou assinatura diferente = falha, com as linhas que diferem.
  Blocos `text` (saída colada) não entram (CLAUDE.md manda não traduzir saída, mas o inglês traduz as frases ao redor).
- **Como foi conferido:** nos 8 documentos reais o `check` passa (a primeira versão apontou um falso positivo, de um bug meu no awk: o fecho de um bloco ignorado abria outro; corrigido). Fixture do
  `tools_docs_check` ganhou blocos sh com comentário e placeholder traduzidos (têm de passar) e quatro casos que têm de falhar: opção trocada, alvo trocado, variável trocada e bloco ausente. **Mutação:**
  desligar a comparação fez o `tools_docs_check` cair; restaurado, passa.
- **Achado:** a comparação ampla que fiz antes de escrever a regra mostrou, nos blocos `text` (saída colada) de `FERRAMENTAS.md`, que o português cita `make link-down` e o inglês `make link ARGS=undo`
  (mesma saída, dois comandos de desfazer): é divergência entre os dois idiomas **que o check novo não pega**, porque é saída colada. **Corrigido depois** (H-040): a saída real do `link.sh` de hoje diz `make link-down`; o inglês estava velho.
- **Não foi conferido:** prosa; blocos de outras linguagens (`python`, `toml`, `cmake` são ignorados).

## H-038 — 2026-11-14 — Guarda forte das mensagens de `Status`: toda palavra contra uma lista de inglês revisada

- **O que mudou:** `tests/status_words_test.py` (teste `status_words`, só biblioteca padrão do Python) extrai o texto de cada `Status(Errc::x, "...")` e
  `Status(y.code(), "...")` (literais vizinhos concatenados, `{}` fora) e exige que **toda palavra** esteja em `tests/status_words.txt` (283 palavras, revisadas
  à mão); palavra da lista que nenhuma mensagem usa mais também falha, e extrair menos de 100 palavras falha (a extração quebrou). O `tools_status_english`
  (lista negra de português) continua.
- **Achado fora da lista:** o guarda antigo deixava passar `"{} quebrado: {}"` (`VulkanDevice`, `broken_`): português sem acento e sem palavra da lista.
  Passou para `"{} broken: {}"`. Nenhuma outra das 195 mensagens extraídas estava em português (lista lida inteira).
- **Como foi conferido:** **mutação:** `"{} estragado: {}"` fez o `status_words` falhar (apontando arquivo e linha) enquanto o `tools_status_english` seguiu passando (saiu 0):
  é o buraco que o guarda novo fecha. Restaurado, passa.
- **Não foi conferido:** mensagens montadas em variável antes do `Status(...)` (não são extraídas); logs (`log(...)`, ainda em português por decisão pendente).

## H-037 — 2026-11-14 — Adaptador Keras do modelo residente: `roda.tf.ResidentMLP` com `refresh()` explícito

- **O que mudou** (`python/roda/tf.py`): `ResidentMLP(ctx, layers, **opções de Model.forward)` embrulha um `Sequential` (ou lista) de `Dense` com
  `relu`/linear, `ReLU` simples e `InputLayer` como **um** `roda.Model`. Recusas já na criação (`ValueError`): outra ativação (`tanh`, `softmax`),
  `Dropout` e outros módulos, `ReLU` com limite/inclinação/limiar, `ReLU` solta ou dupla, `Dense` não construída, lista vazia. Os pesos são
  copiados na **primeira chamada** e não são relidos: o `tf.Variable` não tem contador de versão (limite que esta pendência já registrava), então o
  desenho é `refresh()` explícito e opt-in, documentado na classe. Funciona em modo imediato e em `tf.function` (via `tf.numpy_function`).
- **Como foi conferido:** `python_tf` contra o próprio Keras: ReLU que corta e deixa (pré-ativação conferida), 1 envio em 4 chamadas, `tf.function`
  sem novo envio, entrada `(2, 5, 24)` (a referência é o Keras com reshape: o `Sequential` dele recusa posto 3), **o limite documentado** (pesos
  trocados sem `refresh()` dão a saída antiga, e o teste confere que a troca mudaria a saída do Keras), `refresh()` traz os novos, sete recusas.
  **Mutação:** `refresh()` sem efeito fez o caso cair em duas verificações; restaurado, passa.
- **Não foi conferido:** nas placas e pela rede (só `cpu:0`); bfloat16/float16 (a entrada vira float32 e volta no tipo dela, sem teste em meia precisão); gradiente.

## H-036 — 2026-11-14 — HMAC remedido com SHA-NI; `FERRAMENTAS.md` (pt e en) corrigido

- **O que mudou:** a frase de `FERRAMENTAS.md` que dizia que o limite do loopback é o HMAC em software (~231 MB/s) agora diz que isso valia
  para o container sem SHA-NI; o inglês foi atualizado no mesmo commit e carimbado (`docs_english_current` passa).
- **Medido (fato, uma medição):** `roda serve` em loopback no notebook e `bench --device remote:0 --elements 4194304 --repeat 10`, duas
  rodadas: upload 1,37 e 1,41 GB/s, download 0,69 e 0,71 GB/s (cv ≤ 3%). O bloco antigo (0,18 e 0,15 GB/s) é de **outra máquina**: não é
  comparação direta; a comparação na mesma máquina é a do microteste de H-033 (0,37 → 1,95 GB/s).
- **Não foi conferido:** o mesmo `bench` no notebook sem SHA-NI (não há variável para desligá-lo no `roda`); o ganho pelo cabo de 1 Gb/s (o limite lá é a rede).

## H-035 — 2026-11-14 — Adaptador PyTorch do modelo residente: `ResidentMLP` e `offload_sequentials` (ponte de ML, parte (c) do modo 2)

- **Commit:** o do código (ver `git log`: "feat: roda.torch.ResidentMLP").
- **O que mudou** (`python/roda/torch.py`): `ResidentMLP(ctx, sequential, **opções de Model.forward)` reconhece um `nn.Sequential` só de
  `Linear`, `ReLU` e `Identity` (cada `Linear` ganha a `ReLU` seguinte; ReLU solta, dupla, ou qualquer outro módulo = `ValueError`, já na
  criação) e o roda como **um** `roda.Model`. Pesos do PyTorch são `(saídas × entradas)`: o adaptador transpõe. A chave de versão (objeto, contador
  `_version`, `data_ptr`, forma, de pesos e vieses; a regra de D-033) recria o modelo e fecha o antigo; `refresh()` para escrita por `.data`.
  A entrada pode ser de qualquer ponto flutuante (cálculo em float32, resultado no tipo da entrada). `offload_sequentials(módulo, ctx,
  min_weights, ...)` troca no lugar os `Sequential` que são MLP, inclusive aninhados, e percorre por dentro os que não são.
- **Como foi conferido:** `python_torch` contra o próprio PyTorch (`mlp(x)`), com a ReLU cortando e deixando valores, um envio (`uploads == 1`) em 4 chamadas, pesos e viés
  alterados no lugar (modelo novo, antigo fechado), entrada `(2, 5, 24)` e fp16, quatro recusas, aninhado com `Tanh`/`Dropout`, `min_weights`.
  **Mutação:** a chave de versão fixa fez o caso cair em três verificações; restaurada, passa.
- **Não foi conferido:** nas placas e pela rede (só `cpu:0`); gradiente (inferência apenas, como o `Linear`); `Dropout` em treino (recusado).

## H-034 — 2026-11-14 — Teste do caso conjunto do `spread` com duplicação (fecha o item de H-027)

- **Commit:** o do código (ver `git log`: "test: caso conjunto do spread usa submit_hedged").
- **O que mudou:** a escolha entre `submit_hedged` (fila compartilhada) e `submit` (dispositivo exigido) saiu de `run_case` para
  `roda::cli::submit_spread_task` (inline em `src/cli/cli.hpp`; decide pelo `placement`). `spread.cpp` só chama essa função.
  `tests/test_runtime.cpp` ganhou `test_spread_task_is_hedgeable` no rig de duplicação (dispositivo lento e rápido falsos, sem `sleep`
  para ordenar: portões): pela fila compartilhada a cópia vence (`winner_attempt == 1`, `hedged`); com `Placement::on` a tarefa roda
  uma vez, sem erro de `submit_hedged`.
- **Como foi conferido:** **mutação:** trocar `submit_hedged` por `submit` dentro de `submit_spread_task` fez o `runtime` cair; restaurado, passa
  (`runtime` e `cli_cases`).
- **Não foi conferido:** que `spread.cpp` continue chamando `submit_spread_task` (trocar a chamada por `rt.submit` direto no `run_case` não é
  pego); que a duplicação aconteça com dispositivos reais (isso é do H-032: 1 duplicata vista).

## H-033 — 2026-11-14 — SHA-256 com SHA-NI, `experiment --policy hedge`, ramo morto do `gemm_half`

- **Commit:** `e67f053`.
- **O que mudou:**
  - `src/transport/crypto.cpp`: `Sha256::compress_blocks` usa as instruções SHA (`target("sha,sse4.1,ssse3")`) quando o CPUID (folha 7,
    EBX bit 29, e SSE4.1) as anuncia; o caminho portátil continua e é o de reserva (outras arquiteturas, CPUs sem a extensão).
    `update` passa todos os blocos inteiros de uma vez. `sha_ni_supported()` e `set_sha_ni_enabled(bool)` (esta só para teste).
  - `tools/experiment.sh --policy` aceita `hedge` (além de `pull` e `cost`); o ruído continua só com `pull`.
  - `VulkanDevice::do_gemm_dtype`: saiu o ramo e o membro `no_gemm_half_` (a base já recusa pela capacidade; a variável é lida só no probe).
- **Como foi conferido:**
  - `test_sha256` roda os vetores do NIST e a entrada incremental **duas vezes** (automático e portátil) e compara os dois caminhos em
    tamanhos de 0 a 300 bytes e num bloco de 4099. **Mutação:** trocar `abef` por `cdgh` na soma final do SHA-NI fez o `transport` cair
    (309 falhas); restaurado, passa. Caso `--policy hedge` em `tests/tools_test.sh`; com `hedge` fora do `case` o `tools_experiment_remote` caiu.
  - `make check` (GCC Release, Clang Debug `-Werror`, sem Vulkan): 96, 96 e 86 testes, todos passaram.
  - Medida (notebook, i5-13420H, clang -O2, 4 × 64 MiB, uma vez): portátil 0,37 GB/s, SHA-NI 1,95 GB/s (~5,3×). Um benchmark só.
- **Também rodou:** `test_transport` no Ryzen 5 3600 do desktop (SHA-NI disponível): ok.
- **Não foi conferido:** o HMAC pela rede (o limite de 231 MB/s de `FERRAMENTAS.md` não foi remedido); a máquina **sem** SHA-NI (só o caminho portátil forçado por `set_sha_ni_enabled`).

## H-032 — 2026-11-14 — Rodada de hardware: RTX 4050 local e RX 5700 pelo cabo (sem mudança de código)

- **Commit:** `70aac91` (notebook); o `roda` do desktop é da build de `8935c3c-dirty` (só `link`/docs mudaram depois).
- **Ambiente:** notebook Ubuntu 26.04.1 (Intel RPL-P, RTX 4050 NVIDIA 595.99.02, llvmpipe); desktop ao vivo (Ryzen 5 3600, RX 5700
  RADV Mesa 26.0.8, llvmpipe) a `192.168.50.125`, cabo direto 1 Gb/s. Binários de teste enviados ao `/tmp` do desktop por SSH
  (`ubuntu`, chave do RODA; o servidor não tem sftp, então por stdin). Camadas de validação extraídas em `/tmp/vkroot` (nada instalado).
- **Fatos (rodou e passou):**
  - Notebook: `ctest` 96/96 (pulados: 5 `vulkan_spirv_current_*` por versão do glslang; `tools_vk_validate` sem `RODA_VK_LAYER_ROOT`).
  - `make vk-validate` (`RODA_VK_LAYER_ROOT=.tools/root`): ok na RTX 4050, Intel e llvmpipe; **e na RX 5700** (com e sem staging).
  - `test_conformance vulkan` **na RX 5700** (com `dense`, NaN pela ReLU), normal, staging e `RODA_VULKAN_NO_DENSE=1`: ok. `test_core`,
    `test_runtime`, `test_dtype`, `test_policy`: ok no desktop.
  - `selftest` remoto: os 7 dispositivos passam, erro 0. `bench` remoto da RX 5700: compute 55 GB/s, upload 0,11 GB/s (a rede limita).
  - `modes` (gemm 1024): RTX 4,2 ms, RX 5700 pela rede 15,9 ms de cálculo e 152 ms no total. MLP residente, lote 8192: RTX 293 ms,
    RX 5700 remota 978 ms, RTX + RX 5700 **253 ms (1,16× a mais rápida sozinha)**; RTX + Intel 0,91×.
  - `ml-demo` com `REMOTE`: saídas iguais às do PyTorch e do Keras. Pesos residentes: 1,33× na RTX, 1,12× na RX 5700 remota, 1,06× no conjunto.
    Mas o PyTorch na CPU do host (195 ms) ainda ganha do RODA (496 ms) nesse MLP, e o NumPy/BLAS ganha de qualquer GPU no matmul 2048.
  - `spread` (32 tarefas saxpy, `--gpu-only`): `pull` 1,04×, `cost` 1,27×, `hedge` 1,28× o melhor sozinho. O hedge duplicou 1 tarefa
    (vulkan:0 começou, vulkan:1 perdeu). **Ruído alto**: o "melhor sozinho" mudou de dispositivo entre as rodadas (vulkan:1 280 ms ou 694 ± 281 ms).
  - `split`: `speed` 1,03× (o remoto recebe só 3,5% do vetor); `equal` 0,19× (o remoto de 470 ms domina).
  - `experiment` (D-011): sem falhas; teto de sobreposição na RX 5700 0,2%, RTX 0,7%, Intel 12,1% (CPU/llvmpipe 33%: não conta);
    ruído máximo cv 3,1%; ganho do conjunto local 1,12× a 1,59×; remoto 0,24× (L3) a 1,76× (L4). Em `experiments/notebook-rede-20261114T200503Z`.
  - `stability` 120 s: RTX 4050 10291 iterações, 0 erros, −5,8%, **sem sensor** (driver NVIDIA não expõe no sysfs); RX 5700 **local no desktop**
    9893 iterações, 0 erros, −0,6%, sensores casados pelo PCI `1002:731f` (temp 52 a 60 °C, sclk 800 MHz fixo).
  - Orçamento: buffer de 4 MiB = 4 MiB alocados em RADV, NVIDIA e Intel (sem arredondamento nesse tamanho).
- **Inferência:** o limite do conjunto com a RX 5700 pelo cabo é o transporte (0,11 GB/s de upload), não o kernel; a sobreposição
  (B1 a B3) continua sem justificativa (teto < 10% nas GPUs discretas).
- **Não foi conferido:** `droptest` (precisa de alguém no cabo); `stability` de 600 s; `llm.sh bench`; `make test` completo (CTest)
  no desktop (só os binários listados); Python no desktop; benchmarks com o desktop em outra versão de build; sensores da RTX 4050.

## H-031 — 2026-11-13 — Modelo residente: o MLP inteiro mora no dispositivo (D-035; ponte de ML, parte (b) do modo 2)

- **Commit(s):** `47bdb8a` (feat: modelo residente: o MLP inteiro mora no dispositivo e só a entrada e a saída viajam).
- **O que foi feito:**
  - **C++** (`include/roda/model.hpp`, `src/linalg/model.cpp`): `roda::ResidentModel::create(camadas)` confere encaixe,
    larguras, pesos, viés, ativação, número de camadas (1 a `kMaxModelLayers` = 256) e o custo de uma linha
    (`entradas × saídas ≤ kMaxGemmMacs`), e copia tudo. `forward(rt, reg, m, x, y, opt)` corta o lote com o mesmo
    `plan_matmul_pieces` (custo por linha da camada mais larga; a decisão automática de cortar usa o modelo inteiro), e cada
    bloco é uma tarefa que: acha ou sobe o modelo no dispositivo (tudo ou nada; mapa por dispositivo sob mutex), sobe a
    entrada, chama `Device::dense` camada a camada com só duas ativações vivas, e desce a saída. Elegíveis: `has_dense`,
    `only`, `allow_software` e os limites de buffer. `uploads()`, `resident_on()`, `release()`, `device_bytes()`.
  - **API em C:** `roda_layer`, `roda_activation`, `roda_model_create`, `roda_model_forward`, `roda_model_uploads`,
    `roda_model_destroy`; o contexto conhece os modelos vivos e `roda_destroy` os deixa órfãos. `roda_device_desc.has_dense`
    no **fim** da estrutura (ABI: o tamanho mudou; a biblioteca é 0.1.0-dev, sem promessa de ABI).
  - **Python:** `Context.model([(pesos, viés, ativação), ...])`, classe `Model` (`forward`/`__call__`, `uploads`, `widths`,
    `close`, `with`), `Device.has_dense`; as quatro funções no `_load` com `argtypes`.
  - **Achado fora da lista:** o guarda `status_english` só olhava `Status(Errc::...)` e deixava passar `Status(s.code(), ...)`.
    Ampliado, ele achou `"bloco {} de {}"` (`matmul.cpp`) e `"transfer: leitura de"` (`transfer.cpp`); lendo o código, achei
    ao lado `"transfer: escrita em"`, que a lista de palavras não pega. As três passaram para o inglês.
- **Como foi conferido:**
  - **Oráculos independentes:** `mlp_oracle` em double no `test_capi.cpp` (C++ e C) e `mlp_reference` em NumPy float64 no
    `python_test.py`; os casos têm ReLU que corta e deixa (conferido pelo próprio oráculo), uma camada sem viés e a última sem
    ativação.
  - **Subida única:** por contador (`uploads` = 1 depois de várias chamadas e de 4 e 5 blocos no mesmo dispositivo; = número
    de dispositivos que trabalharam quando todos participam) e pelo **orçamento** (`memory_in_use` = base + `device_bytes`
    depois do primeiro `forward`; = base depois de `release`).
  - **Tudo ou nada:** orçamento que comporta a primeira camada e não a segunda: `out_of_memory`, `uploads` = 0, nada
    residente, `memory_in_use` de volta à base.
  - **Elegíveis:** um dispositivo falso sem `has_dense` no registro nunca recebe uma operação (`FaultDevice::ops` = 0); só
    ele, ou `gpu_only` sem GPU, dá `unavailable`.
  - **Remoto:** `python_model` num `roda serve` em loopback: três chamadas, um envio.
  - **Mutações, 29 aplicadas, 29 derrubam um teste** (cada uma recompilada, e a árvore restaurada e recompilada depois): no
    modelo (subir a cada bloco, ignorar `has_dense`, pular a última camada, ignorar viés ou ativação, relatório errado, blocos
    escrevendo ou lendo no início, cada validação de `create`, sobreposição, `release` sem soltar, `uploads` sem contar,
    subida sem o viés); na API em C (`has_dense` sempre 0, ativação 256 aceita, modelo de outro contexto aceito, destruição sem
    orfanar, pesos NULL, camadas demais); no Python (`has_dense` falso, `forward` sem conferir fechado ou o contexto, viés
    ignorado). **Uma passava na primeira rodada** ("lote vazio aceito"): era equivalente (o corte recusa `m = 0` logo depois,
    com o mesmo código); o teste passou a exigir a mensagem própria ("at least one row") e ela cai.
  - **Primeira versão do teste de falta de memória estava errada:** o orçamento comportava o modelo, e o que faltava era
    memória para a ativação; o caso não exercitava a subida tudo-ou-nada. Corrigido para blocos de 1 linha e um orçamento
    abaixo do modelo.
  - `make check`: 96/96 (GCC), 96/96 (Clang `-Werror`), 86/86 (sem Vulkan). ASan/UBSan 84/84. `make tsan` 13/13, e o
    `test_capi` à parte sob TSan sem aviso (o alvo `make tsan` não roda o `capi`, que é onde o modelo é usado por várias
    threads). `make vk-validate` não foi rodado: o backend Vulkan não mudou.
- **Medição (container, não é GPU):** Xeon de 4 núcleos, `1fbca73` mais estas mudanças, build Release, MLP 256-512-512-128 com
  viés e ReLU, 10 rodadas depois de 1 de aquecimento; "camada por camada" = `ctx.matmul` com pesos residentes (D-033), mais
  viés e ReLU no NumPy; mediana (desvio padrão) em ms:

  | Dispositivo | Lote | Camada por camada | Modelo residente |
  |---|---|---|---|
  | `cpu:0` local | 256 | 45,1 (0,5) | 41,8 (0,3) |
  | llvmpipe local | 256 | 91,8 (8,9) | 91,1 (9,0) |
  | `remote:0` (cpu, loopback) | 256 | 78,7 (11,1) | 55,9 (7,2) |
  | `cpu:0` local | 16 | 3,2 (1,0) | 3,0 (0,9) |
  | llvmpipe local | 16 | 7,9 (5,4) | 7,3 (1,1) |
  | `remote:0` (cpu, loopback) | 16 | 5,5 (0,5) | 4,2 (2,1) |

  Leitura: onde a ativação atravessa a rede (loopback), o modelo leva ~29% menos tempo com lote 256 (a diferença, 23 ms, é
  ~2× o desvio; 10 rodadas). Localmente, o ganho está perto do ruído, como esperado: o "transporte" é `memcpy`. O llvmpipe
  disputa a mesma CPU. Nada disso diz quanto ganha uma GPU de verdade pelo cabo. O script ficou fora do repositório.
- **O que não foi conferido:** nada rodou numa GPU real; `vk-validate` não rodou (Vulkan intacto); o modelo com várias
  tentativas que caem no meio de um bloco (perda de dispositivo) não tem caso próprio: o caminho é o das tentativas do
  runtime, coberto pelos testes dele, e a subida tudo-ou-nada.
- **O que ficou:** medir nas placas; adaptadores do PyTorch e do Keras sobre o modelo; modelo maior que uma placa (divisão por
  camadas); meia precisão; um alvo de medição no `make`; um guarda de idioma mais forte que a lista de palavras.

---

## H-030 — 2026-11-13 — Camada densa como operação do dispositivo: `Device::dense` (D-034; ponte de ML, parte (a) do modo 2)

- **Commit(s):** `1649cfd` (feat: camada densa como operação do dispositivo: Device::dense).
- **O que foi feito:**
  - **Contrato** (`device.hpp`): `Device::dense(m, n, k, a, b, bias, act, c)` = `act(A·B + bias)`, float32, por linhas; `bias`
    NULL = sem viés; `Activation {none = 0, relu = 1}` com valores fixos; `DeviceInfo::has_dense`. A **base** (`device.cpp`)
    valida tamanhos, donos, `c` distinto de A, B e viés, `k > 0`, a ativação conhecida, o limite `kMaxGemmMacs` e a
    capacidade, nessa ordem, antes do hook `do_dense`.
  - **CPU:** produto, soma e viés em `double`; arredonda para float e só então corta. ReLU como `v < 0 ? 0 : v`, para o NaN
    atravessar.
  - **Vulkan:** `shaders/dense.comp` → `dense.spv.inc` (4 storage buffers; viés e ReLU por bits nas push constants; sem viés, o
    binding recebe o buffer de A, que o shader não lê), fatiado como o gemm. `RODA_VULKAN_NO_DENSE=1` tira o anúncio.
  - **Rede:** protocolo 5; `has_dense` na lista; `MsgType::dense = 34`; `transport::kNoBufferHandle = 0` = sem viés (o servidor
    passou a nomear a origem dos handles por essa constante).
  - **CLI:** `roda info` mostra `dense=` (texto e JSON); `--help` documenta `RODA_VULKAN_NO_DENSE`.
  - **`examples/mlp_chain`:** cada camada é um `dense` (viés em todas, ReLU nas ocultas); dispositivo sem a operação aparece
    como `skipped`; saída de referência toda zero é falha (uma ReLU que matasse tudo faria qualquer dispositivo "concordar").
- **Como foi conferido:**
  - **Oráculo independente:** `check_dense` em `test_conformance.cpp` refaz a conta em `double` no teste (não chama a CPU de
    referência), nas quatro combinações de viés × ativação, em 7 formatos e nas fatias do Vulkan (2100×2100×1 e 520³);
    exige que a ReLU tenha cortado **e** deixado elementos. `check_dense_special`: NaN atravessa, +inf fica, −inf é cortado.
    Recusas (k = 0, viés curto, `c` igual a cada entrada, ativação 2 e 255, estouro, limite) e viés de outro dispositivo.
  - **Rede:** `test_remote_ops` (as quatro combinações em loopback) e `test_hostile_new_ops` (13 casos hostis: handles
    inexistentes, viés inexistente, ativação inválida, bytes a mais, truncado, vazio, estouro, limite de MACs em < 1,5 s,
    maior que os buffers, k = 0, viés igual ao destino; e um pedido legítimo aceito na mesma sessão).
  - **CLI:** `cli_cases` confere `dense=yes` e que `RODA_VULKAN_NO_DENSE` tira só o do Vulkan; `conformance_vulkan_no_dense`
    confere que o dispositivo pula a operação em voz alta.
  - **Mutações, 29 aplicadas, 29 derrubam ao menos um teste** (cada uma recompilada, depois a árvore restaurada e
    recompilada): na CPU (sem ReLU, sem viés, ReLU que engole NaN); no shader (sem ReLU, sem viés, `max(s, 0)`, ReLU que
    engole NaN); no backend Vulkan (bit do viés, bit da ReLU, binding do viés trocado pelo de A, base da fatia, só a primeira
    submissão, probe que ignora a variável); na base (cada uma das validações acima e a capacidade); no servidor (ativação
    desconhecida aceita, handle 0 buscado como buffer, viés ignorado, ativação ignorada, sem `done()`); no cliente (viés
    nunca enviado); na lista (`has_dense` não lido; lido e descartado) e no quadro (`dense` como tipo desconhecido).
  - **Achado no próprio teste de mutação:** a primeira rodada restaurava os arquivos com o mesmo horário de modificação da
    versão mutada e não recompilava, e a árvore "limpa" parecia falhar. O script passou a tocar o arquivo e recompilar ao
    restaurar; a árvore limpa passa.
  - **Achado nos testes que escrevi:** um caso hostil ("maior que os buffers") era um pedido **válido** (1100×1100×2 cabe em
    1100² floats) e derrubava a sessão por resposta grande demais; corrigido para 1100×1100×1101. E o ramo `no_dense_` em
    `do_dense` nunca era alcançado (a base recusa antes, pela capacidade): removido; a variável só é lida no probe.
  - `make check`: 95/95 (GCC Release), 95/95 (Clang Debug `-Werror`), 85/85 (sem Vulkan). ASan/UBSan (`make debug`): 84/84.
    `make vk-validate` no **llvmpipe** (Mesa 25.2.8, camadas 1.3.275), com e sem staging: sem nenhum aviso da camada. `make
    tsan`: 13/13. Pulados de sempre: `vulkan_spirv_current_gemm_half` (glslang de outra versão; ver as pendências) e os
    casos Python sem PyTorch, TensorFlow ou `ml_dtypes`.
- **Medição (container, não é GPU):** `mlp_chain --batch 2048 --all-devices`, 3 rodadas, Xeon de 4 núcleos: `cpu:0` 6477 ms,
  llvmpipe 9728 ms, os dois juntos 4870 ms (1,33×), saídas iguais. Não diz nada sobre uma GPU: o llvmpipe disputa a mesma CPU.
- **O que não foi conferido:** nada rodou em GPU real (RADV, NVIDIA); o NaN atravessar a ReLU no Vulkan depende de o driver
  respeitar a comparação ordenada, visto só no llvmpipe. **Não medi** `dense` contra `gemm` + viés e ReLU no host: o ganho é
  hipótese (apoiada em H-013). `dense` não está na API em C nem no Python.
- **O que ficou:** rodar nas placas e refazer a tabela do `mlp_chain` em `FERRAMENTAS.md`; API de modelo residente (C++, C,
  Python) e adaptadores; `dense` em meia precisão; os dois achados novos nas pendências (SPIR-V de versões diferentes do
  glslang; ramo inalcançável em `do_gemm_dtype`).

---

## H-029 — 2026-11-13 — Vigia no teste da ordem de destruição da API em C (achado de H-028)

- **Commit(s):** `4970865` (test: vigia na ordem de destruição da API em C).
- **O que foi feito:** `Watchdog` em `tests/test_capi.cpp`: thread que, passados `kDestroyWatchdogSeconds` (30 s), escreve em
  stderr "travou em 'destruction order (tensor/context)'" e sai com 1; armada no bloco que destrói tensor e contexto em
  ordens trocadas, desarmada ao sair dele. Antes, um deadlock ali só caía no `TIMEOUT 120` do CTest, sem dizer onde.
- **Como foi conferido:** com o prazo em 0 o teste sai com 1 e imprime a mensagem; com 30 s, `capi` passa (2,4 s).
- **O que não foi conferido:** um deadlock **real** na destruição (não há como provocá-lo sem quebrar o código de produção);
  só foi provado que o vigia dispara e que não atrapalha o caminho feliz. Não rodei `make check` completo nem ASan/TSan.
- **O que ficou:** nada deste item.

---

## H-028 — 2026-11-13 — Pesos residentes: a matriz de pesos sobe uma vez por dispositivo e fica lá (D-033; ponte de ML)

- **Commit(s):** `717dd92` (feat: pesos residentes: a matriz de pesos sobe uma vez por dispositivo).
- **O que foi feito:**
  - **C++:** `roda::ResidentMatrix` (`matmul.hpp`/`matmul.cpp`) guarda uma cópia dos bytes no host e um `Buffer` por
    dispositivo que já a usou; `matmul(rt, reg, m, a, B_residente, c)` usa o mesmo corte e a mesma fila, e a tarefa só sobe B
    se aquele dispositivo ainda não a tem. A reserva de memória por bloco deixa de contar B. `uploads()`, `resident_on()`,
    `release()`.
  - **API em C:** `roda_tensor_create`, `roda_matmul_resident`, `roda_tensor_uploads`, `roda_tensor_destroy`. O contexto conhece
    os tensores vivos; `roda_destroy` tira os buffers deles com os dispositivos ainda abertos e os deixa órfãos.
  - **Python:** `Context.tensor`, `Context.tensor_bits`, classe `Tensor`, aceito como `b` em `matmul` e `matmul_bits`.
  - **PyTorch:** `roda.torch.Linear` guarda os pesos num `Tensor` (padrão `resident=True`) e o recria quando a chave
    `(tipo, objeto, versão, endereço, forma)` do peso muda; `refresh()` para escritas por `weight.data`.
  - **Medição:** seção `[4]` no `ml_demo.py` (`make ml-demo`) e a comparação "pesos a cada chamada × residentes" na `[2]`.
  - `roda_last_error(NULL)` devolvia um texto em português; agora "NULL context" (texto de API é inglês).
- **Como foi conferido:**
  - `capi` (C++ e C), `python_resident` (NumPy e um `roda serve` em loopback) e `python_torch`. O que prova que os pesos não
    viajam de novo é o contador de envios: várias contas e blocos, um envio por dispositivo.
  - **Mutações, 15 aplicadas:** 13 derrubam um teste (reenviar B em toda tarefa; não guardar B; usar zeros em vez da cópia;
    `release` sem soltar; matriz movida aceita; reserva contando B; tensor de outro contexto aceito em C e em Python;
    `roda_destroy` sem deixar órfão; tipo misturado aceito; tensor fechado aceito; chave do PyTorch sem a versão do peso;
    tensor recriado a cada chamada). **Duas passam e são equivalentes:** a chave sem o tipo (o tipo é propriedade do
    armazenamento do peso; mudou o tipo, mudou o endereço) e `refresh()` sem zerar o campo (o tensor fechado já força a recriação).
  - **A primeira versão do contador deixava passar a mutação principal** ("reenviar B em toda tarefa"): ele só subia quando
    o buffer entrava no mapa, então reenvios redundantes não apareciam. Passou a contar todo envio feito.
  - `make check`: 93/93 (GCC), 93/93 (Clang `-Werror`), 85/85 (sem Vulkan). ASan/UBSan 82/82. `make tsan` 13/13 e, à parte,
    `test_capi` sob TSan sem aviso (é ele que exercita o mapa por dispositivo com várias threads).
- **Medições (container; não é GPU):** Xeon de 4 núcleos, `cpu:0` + lavapipe + um `roda serve` em loopback na mesma máquina
  (todos disputam a mesma CPU), commit `d96e47a` mais estas mudanças, build Release, 10 repetições, mediana ± desvio, comando
  `ml_demo.py --all-devices --remote 127.0.0.1:7791 --dim 1024 --batch 64 --repeat 10`:
  - Camada 64x1024 @ 1024x1024 (4 MiB de pesos): `cpu:0` 26,5 → 27,2 ms (0,97×); lavapipe 50,9 → 48,6 (1,05×);
    `remote:0` 64,3 → 33,3 (1,93×); `remote:1` 84,2 → 56,6 (1,49×); os 4 juntos 80,1 → 43,0 (1,86×).
  - Com 256x2048 @ 2048x2048 (16 MiB), sem o PyTorch: locais 1,03× e 1,08×; remotos 1,34× e 1,20×; os 4 juntos 1,47×.
  - MLP 1024-2048-2048-512 do PyTorch, lote 64: 537,9 ± 52,4 ms com os pesos a cada chamada, 170,7 ± 15,5 ms residentes
    (3,2×); o PyTorch na CPU faz em 3,4 ms. Saída igual à do PyTorch (diferença máxima 4,9e-07).
  - **Leitura:** o ganho aparece onde os pesos atravessam a rede (fato, neste ambiente) e some no mesmo processo (dentro do
    desvio). O ganho cai com o lote maior porque o cálculo passa a pesar mais (inferência a partir de dois tamanhos).
- **O que não foi conferido:** **nenhuma GPU real e nenhum cabo** (o loopback tem o HMAC como limite, ~0,15 GB/s; o cabo de
  1 Gb/s da medição de H-013 é mais lento, então a hipótese é que o ganho lá seja maior, não menor); o **Keras** (sem o
  TensorFlow aqui; ficou sem pesos residentes); o `python_torch` **dentro** do `make check` (rodou à mão com o `.venv`, duas
  vezes mais as mutações; no `make check` saiu pulado porque as pastas de build já guardavam o `python3` do sistema, sem o
  PyTorch); o comportamento com a memória do dispositivo cheia em vários dispositivos (só o caso de um, que recusa); uso
  simultâneo do mesmo tensor por duas threads do chamador (a API em C serializa por contexto; em C++ só o TSan do `capi`).
- **Ambiente:** o PyTorch 2.15 foi instalado num `.venv` do projeto (fora do git, 5,3 GB com as bibliotecas CUDA que ele
  exige para importar; o índice só-CPU é bloqueado pela rede desta sessão). Nada foi para o sistema.
- **O que ficou:** medir nas placas; o resultado residente entre camadas (modo 2); Keras; despejo e empréstimo de bytes (em
  PENDENCIAS).

---

## H-027 — 2026-11-13 — Orçamento pelo tamanho alocado, caminho de teste da leitura "write-combined" e `spread --policy hedge` (D-031, D-032)

- **Commit(s):** `d1bdfa8` (feat: orçamento pelo tamanho alocado, leitura write-combined testável e spread --policy hedge).
- **O que foi feito** (três pendências `[agente]` que não dependiam do dono nem do hardware dele):
  - **Orçamento (Fase 2, D-031).** `Buffer::allocated_bytes()` e `Buffer::set_allocated_bytes` (protegido, para o backend em
    `do_create_buffer`). `Device::create_buffer` reserva o pedido antes de ir ao driver e a diferença na volta; se ela não cabe,
    destrói o buffer e devolve `out_of_memory` com os dois números, sem deixar reserva. O destrutor devolve o alocado. O Vulkan
    informa `VkMemoryRequirements::size` (`alloc_raw` ganhou `out_allocated`). `memory_peak` passou a contar só buffer que
    existiu: antes uma tentativa recusada pelo driver subia o pico.
  - **Leitura do Vulkan (ponte de ML, D-031).** `RODA_VULKAN_ASSUME_WRITE_COMBINED=1` trata os buffers mapeados como sem cache de
    CPU, e `do_read`/`do_create_buffer` dizem no log de depuração o caminho tomado. Teste novo `conformance_vulkan_write_combined`
    (escrita pelo mapeamento + leitura por intermediário: a combinação da RX 5700, que o lavapipe não exercitava) e um caso no
    `cli_cases` que cai se uma leitura sair direto de um mapeamento sem cache.
  - **A3 no `spread` (Fase 3, D-032).** `--policy hedge`; a tarefa virou `HedgedTaskFn` com saída por tentativa
    (`SpreadOutputs`, `spread_task`, `spread_result`, `spread_runtime_options`, em `util.cpp` para serem testáveis); a conferência
    lê a tentativa vencedora; o caso espera as perdedoras fora da janela; contadores no relatório.
- **Achados fora da lista:**
  - `saxpy_mismatches` **lia fora do vetor** quando o resultado vinha vazio ou menor que a entrada (segfault, visto ao escrever o
    teste). Agora tamanho errado conta todos os elementos como errados. No `spread` de antes isso não era alcançável (tarefa sem
    erro sempre gravava o vetor inteiro); ficou alcançável com a saída por tentativa.
  - O `--help` do `spread` dizia que um dispositivo sem gemm, "e.g. Vulkan today", falhava o caso: falso desde D-017/D-018 (fica
    `SKIPPED`). Corrigido, e o comentário igual em `cli.hpp`.
  - A primeira versão do teste da duplicação **travava em vez de cair** quando a duplicata não acontecia (o destrutor do runtime
    esperava uma tarefa presa num portão que só abriria depois). Corrigido pela ordem de destruição e por um prazo de falha de
    20 s; o `cli_util` ganhou `TIMEOUT 120`.
- **Como foi conferido** (cada mutação foi aplicada, o teste rodado e o código restaurado):
  - Orçamento, 6 mutações, todas derrubam: não somar a diferença; destrutor devolvendo o pedido; não conferir a diferença;
    recusar sem desfazer o alocado; pico contando tentativa recusada (as cinco no `core`, com um dispositivo falso que arredonda
    a 1024 bytes e orçamento de 4000); Vulkan sem informar o alocado (`conformance`).
  - Leitura, 3 mutações: ler direto de mapeamento sem cache (**o defeito de H-013**) e ignorar a variável derrubam o
    `cli_cases`; cópia do intermediário sem o deslocamento derruba `conformance_vulkan_write_combined` e `_staging`.
  - `spread`, 7 mutações: 6 derrubam (ler sempre a tentativa 0, escrever sempre na posição 0, runtime sem duplicação, conferência
    sem o teste de tamanho, tentativa fora da faixa aceita, CLI sem ligar o hedge). **Uma passa:** trocar `submit_hedged` por
    `submit` no caso conjunto de `run_case`; nada determinístico na CLI força uma duplicata, então isso não tem teste.
  - 40 execuções seguidas do `test_cli_util` sem falha. Numa execução real no container a `cpu:0` duplicou e venceu uma tarefa
    do lavapipe (saída em `FERRAMENTAS.md`).
  - Bateria completa no container: `make check` 92/92 (GCC Release), 92/92 (Clang Debug `-Werror`) e 84/84 (sem Vulkan);
    ASan/UBSan 82/82; `make tsan` 13/13; `make vk-validate` no **lavapipe** (Mesa 25.2.8), com e sem staging, e uma terceira
    vez com `RODA_VULKAN_ASSUME_WRITE_COMBINED=1`: sem VUID. A primeira passada do `make check` **falhou no Clang**
    (`-Wstring-conversion` num `CHECK(!"texto")` do teste novo); corrigido e rodado de novo. Depois dessa correção de uma linha
    de teste, o ASan foi repetido só em `cli_util`, `core`, `conformance` e `cli_cases` (9/9) e o TSan não foi repetido.
- **Fatos medidos aqui:** o lavapipe aloca exatamente o pedido (4000 → 4000, 4 → 4): neste driver a única diferença é o
  arredondamento a 4 bytes do próprio RODA (1 byte ocupa 4).
- **O que não foi conferido:** quanto o **RADV e a NVIDIA** arredondam, e portanto quanto o orçamento muda nas placas do dono;
  que `RODA_VULKAN_ASSUME_WRITE_COMBINED` reproduz o **desempenho** do RADV (reproduz a escolha de caminho); o pedido do
  intermediário de leitura **com cache** não é distinguível no lavapipe (todo tipo de memória dele tem cache), então tirar o
  `HOST_CACHED` desse pedido não derruba nada aqui; que a duplicação **encurta a cauda** entre GPUs reais (no container são a
  mesma CPU); o custo de memória da tentativa perdedora perto do limite de 1 GiB da conferência.
- **O que ficou:** medir A2 e A3 e o arredondamento no hardware (dono); `experiment.sh --policy hedge` e `matmul`; o teste da
  mutação que passa (em PENDENCIAS).

---

## H-026 — 2026-11-13 — Documentos principais em português e em inglês, amarrados por soma; guias desatualizados corrigidos (D-030)

- **Commit(s):** `0cae4ef` (docs: documentos principais em português e inglês, amarrados por soma).
- **O que foi feito:**
  - **Traduções:** `docs/en/` com a versão em inglês de `README.md`, `CONTRIBUTING.md`, `SECURITY.md`, `docs/USO.md`,
    `docs/CONECTAR.md`, `docs/cabo-direto.md`, `docs/rede.md` e `docs/FERRAMENTAS.md` (~1 900 linhas). A fonte é o português; cada
    lado tem o link para o outro no topo. As saídas coladas ficaram como o programa imprimiu (o `roda` em inglês, os scripts em
    português, com `OK`/`FALTA`/`AVISO` explicados).
  - **Amarra (`tools/docs.sh`, `make docs`):** a primeira linha de cada tradução guarda o sha256 da fonte. `check` (só leitura)
    falha com tradução ausente, fonte alterada depois da tradução, marcador de outra fonte, link faltando de qualquer lado e
    arquivo órfão em `docs/en/`; `stamp` regrava só essa primeira linha. O teste `docs_english_current` roda o `check` na árvore
    real dentro do `make check`. A lista dos documentos mora só em `tools/docs.sh` (`DOCS`).
  - **Guias que estavam errados (achados ao traduzir):** o `README.md` dizia "nenhuma GPU física foi testada ainda" e "rede só em
    loopback" (falso desde H-010) e mandava o dono fazer passos já feitos; o `rede.md` dizia o mesmo e listava as mensagens de
    erro **em português**, que o programa não imprime mais desde H-024 (trocadas pelas atuais, lidas em `wire.cpp`, `server.cpp`
    e `remote_backend.cpp`); o `FERRAMENTAS.md` dizia que GEMM "ainda não existe", comentava "+47%" sob uma saída que mostra
    +10,0%, tinha uma cerca de código quebrada (` ``` Variáveis:`) e dizia que o `experiment` nunca rodou numa GPU (rodou, H-013);
    o `SECURITY.md` listava as operações da rede sem `reduce_sum` e `gemm`.
  - **"A outra máquina em qualquer sistema":** tabela em `USO.md` (seção 3) com Linux instalado, pendrive ao vivo, WSL2 e
    Windows/macOS nativos, cada um com o que foi testado.
  - **Histórico:** as 16 entradas H-010 a H-025 diziam "Commit(s): pendente"; cada uma recebeu o hash do commit que a trouxe
    (`git log --reverse -S"## H-0NN "`).
  - `CLAUDE.md`, `CONTRIBUTING.md` e o plano (2.5) ganharam a regra: mudou documento da lista, a tradução vai no mesmo commit.
- **Como foi conferido:** `tools_docs_args`, `tools_docs_check`, `tools_docs_stamp` (árvore falsa, o `check` não escreve nada).
  **11 mutações no `docs.sh`, as 11 derrubam um teste:** sem comparar a soma; sem conferir a fonte do marcador; sem o link da
  fonte; sem o link de volta; sem órfãos; tradução ausente aceita; `stamp` perdendo o corpo; `stamp` com a soma do arquivo
  errado; `stamp` criando tradução vazia; fonte fora da lista aceita; e `stamp <uma>` carimbando todas, que **passou na primeira
  versão do teste** (a outra fonte estava em dia, então carimbá-la não mudava nada) e só caiu depois que o teste passou a
  deixar as duas fontes desatualizadas. Na árvore real: mudar uma linha de `docs/USO.md` derruba o `make docs` (saída colada em
  `FERRAMENTAS.md`). Conferência à mão das traduções: nenhum link relativo quebrado nos 25 arquivos `.md` da raiz, de `docs/` e de `docs/en/`; mesmo número de
  cercas de código, títulos e linhas de tabela em cada par. `make check` no container (GCC Release, Clang Debug `-Werror`, sem
  Vulkan): 91/91, 91/91 e 84/84, com os pulados de sempre por falta de hardware e de frameworks. ASan, TSan e `vk-validate`
  **não foram rodados**: nenhuma linha de C++, de shader ou de CMake de biblioteca mudou (só `tests/CMakeLists.txt`, scripts e documentos).
- **O que não foi conferido:** **a qualidade e a fidelidade do inglês** (ninguém além do agente leu; a soma só prova que o
  `stamp` rodou depois da última mudança da fonte); que os comandos dentro dos blocos são idênticos nos dois idiomas (a contagem
  de cercas bate, o conteúdo não foi comparado por programa); as âncoras `#...` dos links (só a existência do arquivo); os
  exemplos antigos de `FERRAMENTAS.md` não foram rodados de novo (são datados, e os do notebook e do desktop não dá para refazer
  daqui). O `README` novo afirma o que a matriz de hardware afirma, não mais.
- **O que ficou:** revisão humana do inglês; traduzir `pendrive`, `hardware-matrix`, `testing`, `architecture`, `recovery` e
  `VIABILIDADE`; decidir o idioma da saída dos scripts e do `make help` (em PENDENCIAS).

---

## H-025 — 2026-11-13 — Duplicação da última tarefa (A3) no runtime, opt-in (D-029)

- **Commit(s):** `a9e6f8f` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **O que foi feito:** `Runtime::submit_hedged(HedgedTaskFn, opt)` e `RuntimeOptions::hedge` (padrão desligado). Um dispositivo ocioso, com a
  fila compartilhada vazia, roda uma cópia da tarefa que outro ainda executa se `sched::should_hedge` (nova, pura, em `policy.cpp`)
  disser que pelas médias a cópia termina antes (ou que a original já estourou a média e a cópia é mais rápida); sem média dos dois,
  não duplica. Vale o primeiro sucesso, o futuro fica pronto na hora, a perdedora termina depois (conta em `busy_ms` e
  `hedges_lost`, não em `tasks_ok`). `TaskResult` ganhou `winner_attempt` e `hedged`; `DeviceMetrics`, `hedges_started` e `hedges_lost`.
  `Task` virou `shared_ptr` (duas threads a seguram); `wait_idle` e o destrutor esperam as tentativas perdedoras (`running_attempts_`);
  `tried` passou a ser mexido sob a trava. Com tarefa duplicável rodando, os ociosos reavaliam a cada `kHedgePollMs` (2 ms).
- **O desenho que difere do item da lista:** duplicar uma `TaskFn` arbitrária é inseguro (corrida de dados no mesmo destino; a perdedora
  escreve em memória morta se o chamador sai). Por isso é opt-in, com índice da tentativa e contrato escrito em `runtime.hpp`.
- **Como foi conferido:** `test_policy` (`test_hedge`: 11 casos puros) e `test_runtime` (7 casos novos com dispositivos falsos e portões,
  sem `sleep` para ordenar: a cópia vence e o futuro fica pronto com a original ainda presa; desligado por padrão não duplica; sem
  média não duplica; as duas falham = erro da última, uma vez só; a original falha com a cópia em curso e a cópia vale; erros de
  uso; estresse com 60 tarefas). 30 execuções seguidas do `test_runtime` sem falha. **Mutações que derrubam o teste:** duplicação
  que nunca escolhe; ignorar `opt_.hedge`; a perdedora também entregar (aborta por promessa dupla); `wait_idle` sem esperar as
  tentativas; a falha da original encerrar a tarefa com a cópia em curso; duplicar sem histórico (derruba o `test_policy`; no
  runtime ela é coberta por outra condição, médias 0). `make check` (87/87, 87/87, 80/80), ASan/UBSan (77/77) e `make tsan` (13/13) limpos.
- **O que não foi conferido:** que isso **encurta a cauda numa GPU real** (a duplicata ocupa um dispositivo; o ganho é a hipótese de
  D-011); o `kHedgePollMs`; **TSan não foi derrubado por mutação** (limpo no estado atual, mas eu não plantei uma corrida para ver o
  detector acusá-la); nada usa `submit_hedged` fora dos testes (o `spread` e o `matmul` não foram ligados).
- **O que ficou:** ligar no `spread`/`matmul` com estado por tentativa e `--policy hedge`; medir A2/A3 no hardware (em PENDENCIAS).

---

## H-024 — 2026-11-13 — Mensagens de `Status` em inglês (D-004)

- **Commit(s):** `4c9ff0b` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **O que foi feito:** as ~140 mensagens de `Status` (`Status(Errc::..., "texto")`) em `src/linalg`, `src/scheduler`, `src/memory`, `src/core`,
  `src/transport`, `src/capi`, `backends/cpu`, `backends/vulkan`, `backends/remote` e `include/roda/status.hpp` passaram para o inglês, sem
  mudar código nem formato: o texto já viajava como string no protocolo, então **não houve bump de `kProtocolVersion`**. A tabela de tradução também pegou, por casar o mesmo trecho, uma linha de **log** em `runtime.cpp` (`left the runtime`); o resto dos logs segue em português. Cinco testes que
  comparavam fragmentos em português foram ajustados (`test_transport`, `test_conformance`, `test_capi`, regex do `vulkan_loader_missing`).
- **Como foi conferido:** `ctest` 87/87 (inclui o guarda novo). Guarda `tools_status_english` (varre as linhas de texto de `Errc::x, "..."` em
  `src`, `backends` e `include`; barra acento e uma lista de palavras do português; ignora comentário e `log(...)`). **Mutações:** `"buffer de 0 bytes"`
  e `"n grande demais"` derrubam o guarda; restaurado, passa. Ele **não** pega português sem nenhuma palavra da lista (mutação com
  "dimensoes excessivas, verifique" passou): é um lint, não uma tradução verificada.
- **O que não foi conferido:** a qualidade do inglês (revisão humana); que nenhum texto de `Status` venha de fora do padrão
  `Errc::x, "..."` (por exemplo montado por concatenação em outra função); logs (`log(...)`) continuam em português e fora do guarda;
  os documentos (`docs/*.md`) que citam mensagens antigas (histórico, decisões) não foram reescritos de propósito (são registro).
- **O que ficou:** logs em português (em PENDENCIAS); a documentação em inglês é outra pendência.

---

## H-023 — 2026-11-13 — CI do GitHub pausável por código (`make ci`, interruptor `CI_ENABLED`; D-028)

- **Commit(s):** `f0b0664` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Origem:** o dono quer gastar a cota mensal de minutos só quando preciso (ver testes, corrigir, lançar versão) e poder dizer
  "pode usar" sem abrir o repositório.
- **O que foi feito:** `ci.yml` ganhou `workflow_dispatch` e `if: github.event_name == 'workflow_dispatch' || vars.CI_ENABLED == 'true'`
  no job (sem a variável: pausado). `tools/ci.sh` (`make ci`): `status`, `pause`, `resume`, `run`, só com o `gh`; grava e **relê**
  para conferir; entradas validadas (`--repo`, `--ref` não aceitam `-x` nem `;`). Decisão e hipóteses em D-028.
- **Como foi conferido:** `tools_ci_args` (14 usos inválidos saem com 2 sem chamar o `gh`), `tools_ci_flow` (com `gh` falso:
  sem variável = PAUSADO e só lê; resume/pause gravam e conferem; run dispara no `--ref`/`--repo` certos e não mexe no interruptor;
  gh recusando, valor que não colou e gh ausente saem com 1; nunca `sudo`) e `tools_ci_workflow_gate` (o YAML tem o `if` e o
  dispatch). **Mutações que derrubam o teste:** sem a releitura de conferência; `pause` gravando `true`; sem o `if` no YAML;
  erro de leitura tratado como "não existe". Rodado de verdade aqui: `make ci` e `gh run list`.
- **Achado no teste real (bug meu, corrigido):** o primeiro `status` dizia "PAUSADO" com o `gh` sem login/permissão (tratei qualquer
  erro de leitura como variável inexistente). Agora só o 404 é "pausado"; o resto é `ESTADO DESCONHECIDO` e sai com 1.
- **Fatos novos sobre o CI (de `gh run list` e `gh run view`):** já rodou; ~12 a 13 min por execução (make check ~7 min, vk-validate
  ~1,5 min, ASan ~3 min); passou no PR #5; em `main` falhou no passo ASan/UBSan em 2a90fa6 e a execução seguinte passou (log não
  lido: 502 do GitHub). A pendência "o workflow nunca rodou" estava desatualizada.
- **O que não foi conferido:** o efeito real nos minutos (um job pulado por `if` não consome: **hipótese**, conferir na página de uso);
  `pause`/`resume`/`run` contra o GitHub de verdade (o proxy desta sessão devolve 403 na API de variáveis); `[skip ci]`.
- **O que ficou:** o dono liga/desliga com `make ci`; investigar a falha do ASan em 2a90fa6 se voltar; (opcional) `paths-ignore`
  para mudanças só de documentação, não feito porque testes leem a documentação.

---

## H-022 — 2026-11-13 — `stability` associa os sensores do sysfs à GPU testada (resto de H-018)

- **Commit(s):** `b2fe728` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **O que foi feito:** `read_sensors(root, vendor_id, device_id)` (`util.cpp`): com `vendor_id != 0`, só entram o `hwmon` e a carta
  `drm` cujo `device/vendor` e `device/device` (hexadecimal) batem com o ID PCI do dispositivo (`DeviceInfo`); diretório sem esses
  arquivos (CPU, ACPI) ou com lixo sai. Sem filtro (CPU, ID 0) o comportamento é o antigo. O `stability` passa o ID de cada
  dispositivo, diz "matched by PCI id" ou "none found for PCI id ...", e o JSON ganhou `sensors_pci_filtered`.
- **Como foi conferido:** `test_read_sensors_pci_filter` (árvore falsa com AMD, NVIDIA, CPU sem ID e `vendor` lixo; confere os
  dois filtros, modelo inexistente, fabricante sem sensor e que sem filtro a contagem é a antiga). Mutação: com o filtro
  desligado o teste **falha**; religado, passa. O teste existente de `read_sensors` e o `cli_cases` seguem passando.
- **O que não foi conferido:** numa GPU real (RADV, NVIDIA): se o `deviceID` do Vulkan é igual ao `device/device` do sysfs é
  **inferência** (vale para GPU PCI; não vi nas duas placas do dono). No llvmpipe o ID é 0, então só vi o ramo "none found".
- **O que ficou:** duas placas do mesmo modelo continuam ambíguas; conferir nas máquinas do dono (em PENDENCIAS).

---

## H-021 — 2026-11-13 — `roda bench --kernel gemm` com as fases separadas (ponte de ML)

- **Commit(s):** `570f669` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **O que foi feito:** `bench` aceita `--kernel saxpy|gemm` e `--dim D` (1 a 1024, padrão 256; `--elements` com gemm e `--dim`
  sem gemm saem com 2, como no `spread`). `bench.cpp`: laço de medida único (`run_phases`) com três chamáveis (upload,
  compute, download), usado por `run_saxpy` e `run_gemm`; `PhaseModel` guarda bytes e operações por kernel (GEMM: 2 D³
  operações). O compute do GEMM imprime só GFLOP/s (GB/s de um GEMM não é uma grandeza bem definida). O resultado é conferido
  com `gemm_reference`/`gemm_mismatches` (os mesmos do `spread`). `make bench` ganhou `KERNEL` e `DIM`. Variável de teste
  `RODA_BENCH_CORRUPT_RESULT=1` (no `--help`, como as outras) estraga o primeiro elemento lido.
- **Como foi conferido:** `cli_cases` ganhou 7 casos de uso errado, a saída do GEMM (cabeçalho, GFLOP/s, sem GB/s no compute,
  `check: PASS`), o JSON (`kernel`, `dim`, `gflop_per_s`, sem `elements`) e a conferência: com a variável, `bench` sai com 1 e
  `check: FAIL`, nos dois kernels. **Mutação:** com `gemm_mismatches` trocado por `mismatches = 0` o `cli_cases` **falha**;
  restaurado, passa. Rodado aqui: CPU e llvmpipe, 128 e 256.
- **O que não foi conferido:** nenhuma GPU de verdade (o 5,16 GFLOP/s do llvmpipe é emulação na CPU, não um número de placa);
  dimensões perto de 1024 (a referência em `double` do host custa segundos); o comando com `REMOTE=`.
  A comparação com o `examples/gemm_phases` (mesmos números) não foi feita; o exemplo continua existindo.
- **O que ficou:** `examples/gemm_phases` pode virar redundante; decidir quando o dono tiver os números reais pelo `bench`.

---

## H-020 — 2026-11-13 — Linha "o que é" em `selftest`, `serve` e `split` (rótulos de hardware, resto de H-018)

- **Commit(s):** `b5c6e36` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Decisão (minha, o item pedia para decidir):** o `selftest` **ganha** a linha. Um PASS sem o driver é ambíguo: llvmpipe, RADV e
  NVIDIA passam o mesmo teste e não provam a mesma coisa (regra do plano: "testado no lavapipe" ≠ "funciona na RX 5700").
- **O que foi feito:** `selftest.cpp` imprime `(device_detail)` sob cada PASS/FAIL com resposta; `serve.cpp` sob cada dispositivo
  anunciado; `split.cpp` lista os dispositivos com a linha antes da tabela. Reaproveita `device_detail` (`util.cpp`), sem texto novo.
- **Como foi conferido:** `tests/cli.cmake` ganhou dois casos (`selftest` e `split` precisam mostrar `(CPU, ` na linha seguinte ao
  `cpu:0`). Mutação: com `selftest.cpp` e `split.cpp` revertidos o `cli_cases` **falha**; restaurados, passa. Rodado aqui: `selftest`
  e `split` no container (CPU + llvmpipe).
- **O que não foi conferido:** `serve` não tem caso novo (precisa de socket e chave; a mudança é a mesma chamada de uma linha);
  nenhuma GPU real.
- **O que ficou:** `stability` sem associar `hwmon` ao dispositivo; nome da CPU fora do Linux (em PENDENCIAS).

---

## H-019 — 2026-11-13 — `vulkan_spirv_current_*` falhava em vez de pular no CMake 3.28 (achado fora da lista)

- **Commit(s):** `45f5361` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Origem:** `ctest` de base nesta sessão (Ubuntu 24.04, CMake 3.28.3, glslang 1115.1.0): `vulkan_spirv_current_gemm_half` saía
  com `cmake_language called with unknown meta-operation`.
- **Causa (fato):** `cmake_language(EXIT 77)` só existe a partir do CMake 3.29. O ramo "glslang de outra versão: pulado" nunca
  chegava ao 77; virava erro. O `.spv.inc` do `gemm_half` foi gerado com glslang 1116.2.0 (o do dono), então esta máquina cai nesse ramo.
- **O que foi feito:** `tests/spirv_current.cmake` imprime `RODA_SKIP: <motivo>` e dá `return()`; `tests/CMakeLists.txt` troca
  `SKIP_RETURN_CODE 77` por `SKIP_REGULAR_EXPRESSION "RODA_SKIP:"` (existe desde o CMake 3.16; o projeto pede 3.20).
- **Como foi conferido:** `gemm_half` passou a "Skipped"; os outros três seguem "Passed". Mutação: com um dígito trocado no
  `saxpy.spv.inc` (mesmo cabeçalho) o teste **falha**; com o arquivo restaurado, passa. O pulo não esconde um `.inc` velho.
- **O que não foi conferido:** CMake ≥ 3.29 (não há aqui); o ramo "sem glslang" (`GLSLANG` vazio) foi só lido, não rodado.
- **O que ficou:** nada novo; o `.inc` de `gemm_half` continua de outra versão do glslang, só confere de verdade com 1116.2.0.

---

## H-018 — 2026-11-13 — Passo a passo de ligação, pendrive do alvo sem formatar e rótulos de hardware nos logs (D-027)

- **Commit(s):** `e8ef8c8` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Origem:** o dono colou os resultados do notebook (`vk-validate`, `ctest`, `spread`, `selftest`, `bench`, `stability`,
  `experiment`) e pediu: comandos de ligação mais simples e explicados, o `make bundle`/pendrive preparando o alvo com a
  origem configurada antes, e logs de hardware claros (CPU sem nome nem arquitetura; driver do Vulkan aparecendo numa NVIDIA).
- **Resultados do dono neste notebook (fatos colados, 2026-11-13):** `make vk-validate` ok com e sem staging nas três
  implementações (Intel Mesa 26.0.8, NVIDIA 595.99.02, llvmpipe); `ctest` 78 de 78, 5 pulados (os 4 `vulkan_spirv_current_*` e
  `tools_vk_validate`, sem `glslc` e sem as camadas no PATH do teste); `spread` local: `all` 1,10× o melhor sozinho (`cpu:0`),
  as tarefas divididas entre os quatro; `stability` de 10 s sem erro nos quatro. A RTX 4050 subiu 110% do primeiro ao último
  décimo (28 → 59 iterações): aquecimento/clock, não térmica; **não conferido** com os sensores da GPU (o `stability` não
  associa o `hwmon` ao dispositivo). Nenhum desses rodou com `REMOTE=`: o desktop não participou.
- **O que foi feito:**
  - **`link.sh guide` / `make connect`:** passo a passo só de leitura; o primeiro passo que falta vira `AGORA (passo N)`; sai 0
    só com a origem pronta; ao vivo mostra o lado do alvo. Guia: `docs/CONECTAR.md` (origem × alvo, três caminhos, o que fazer
    quando um passo falha).
  - **`tools/usb.sh` / `make usb`:** `list` e `prepare --to`. Só disco USB removível (`RM=1`) sem nada do sistema montado
    (cadeia de pais até o disco), partição montada, gravável e de sistema de arquivos conhecido; recusa o resto com o motivo. O
    kit (`roda`, `roda.key`, `link.sh`, `roda-auto.sh`, `kit.env`, `SHA256SUMS`, `LEIA-ME.txt`) vai para `roda-kit/`. Não
    formata, não usa sudo, não escreve em disco cru. O `prepare` recusa se a origem não está pronta.
  - **`tools/usb/roda-auto.sh`:** no alvo; ao vivo → copia para a memória → somas → IP do cabo → a origem responde → `info` e
    `selftest` → `serve`; para na primeira falha, só escuta, log em `auto.log` no pendrive.
  - **Rótulos de hardware:** `cpu:0` com modelo, arquitetura, núcleos e threads (`/proc/cpuinfo`, `uname`); `device_detail()` e
    `vendor_name()` em `src/cli/util.cpp` (fabricante pelo PCI, "usado pelo Vulkan X", "driver da GPU: Y", llvmpipe como GPU por
    software); `info`, `bench`, `stability` mostram a linha; `info` mostra "sem limite informado" no lugar de 16 EiB da NVIDIA e
    "n/a" onde a CPU não tem ID PCI; o `spread` avisa que o llvmpipe disputa os núcleos do `cpu:0`; o log da conformidade diz
    `(driver: ...)`. `vk-validate.sh` passou a usar `VK_LAYER_VALIDATE_SYNC=1` quando a camada acusa o `VK_LAYER_ENABLES` como
    obsoleto (era o bloco de aviso no log do dono). Sem mudança de protocolo.
- **Como foi conferido:** `tools_link_guide`, `tools_link_usb_args`, `tools_link_usb_list` (inclui o disco removível com o `/`
  dois níveis abaixo, num LVM), `tools_link_usb_prepare`, `tools_link_usb_auto`, `test_cli_util` (rótulos). **Mutação:** sem a
  conferência da origem no `prepare`, sem o ping no `roda-auto.sh`, sem a recusa de montagem do sistema, e com "GPU driver"
  trocado por "driver" — em cada uma o teste certo caiu. Dois erros meus apareceram nos testes novos (campos trocados na
  listagem; variável sobrescrita no teste) e foram corrigidos. `make usb` e `make connect` rodados neste notebook (o SSD do
  sistema, que é USB, foi recusado); `make vk-validate` rodado (Intel, NVIDIA, llvmpipe): sem o aviso obsoleto.
- **O que não foi conferido:** um pendrive de verdade e o `prepare` gravando nele; o `roda-auto.sh` num boot ao vivo do
  desktop; se o binário compilado aqui roda na distro do alvo (inferência de H-010); se `VK_LAYER_VALIDATE_SYNC=1` realmente liga
  a validação de sincronização (a conformidade passou, mas nenhum teste provoca um hazard); o caminho por Wi-Fi/roteador
  (só impresso, marcado como não testado); CPU não-x86 e não-Linux nos rótulos.
- **O que ficou:** `PENDENCIAS.md`, seções "Pendrive que se configura sozinho" (boot sem digitar, gravar pendrive inteiro,
  vários alvos, Wi-Fi) e "Rótulos de hardware nos logs".

## H-017 — 2026-11-13 — Meia precisão (fp16 e bf16) na multiplicação de matrizes: do dispositivo ao Python (D-026)

- **Commit(s):** `2a90fa6` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Origem:** o dono pediu o suporte a fp16/bf16 ("a maioria dos modelos usa as outras"), deixou a publicação no PyPI para o
  fim do projeto e pediu a documentação também em inglês (anotado nas pendências).
- **O que foi feito (por camada):**
  - **`include/roda/dtype.hpp`:** `DType {f32, f16, bf16}` e as conversões à mão (ao mais próximo, empate no par, NaN e
    infinito, subnormais).
  - **Dispositivo:** `Device::gemm(DType, ...)` (o de float32 delega), hook `do_gemm_dtype`, capacidades `has_gemm_f16` e
    `has_gemm_bf16` conferidas na base; tamanhos em bytes do tipo.
  - **CPU de referência:** acumula em double e arredonda ao tipo. **Vulkan:** `shaders/gemm_half.comp` (Vulkan 1.0, sem extensão;
    dois elementos de 16 bits por palavra; uma invocação por **par** de elementos de C), `VkBuffer` com tamanho arredondado a
    múltiplo de 4, `RODA_VULKAN_NO_GEMM_HALF`. Gerado com o `glslang` 16.2 (os outros `.spv.inc` são da 15.1: o teste de "SPIR-V
    atual" pula quando a versão difere).
  - **Protocolo 4:** capacidades na lista de dispositivos e `MsgType::gemm_dtype = 32`.
  - **Biblioteca:** `roda::matmul`/`batch_matmul` em bytes com tipo; API em C `roda_matmul_t`, `roda_bmm_t`, `roda_dtype` e os
    dois campos novos de `roda_device_desc`. **Python:** `Context.matmul/bmm` (por `dtype=` ou pelo tipo dos arrays),
    `matmul_bits/bmm_bits` (sem `ml_dtypes`), `linear`; adaptadores `roda.torch` (`float16`, `bfloat16`) e `roda.tf`
    (`tf.float16`, `tf.bfloat16`); `python -m roda` e `roda info` mostram as capacidades.
  - **Ferramentas:** `gemm_phases --dtype`; `make vk-validate` aceita camadas extraídas fora do sistema
    (`RODA_VK_LAYER_ROOT`, padrão `.tools/root`); `make shaders` e o teste de SPIR-V acham `glslang` além de `glslangValidator`.
- **Medições** (notebook Ubuntu 26.04.1 com RTX 4050 595.99.02 e Intel; desktop Ubuntu 26.04.1 ao vivo com a RX 5700, RADV Mesa
  26.0.8; cabo de 1 Gb/s; `gemm_phases` 1024³, 9 rodadas, duas passadas; ms, mediana):

  | | envio | cálculo | retorno | total |
  |---|---:|---:|---:|---:|
  | RTX 4050, float32 | 4,9 | 4,2 | 2,0 | 11,1 |
  | RTX 4050, float16 / bfloat16 | 2,7 a 3,0 | 5,4 a 5,5 | 1,1 a 1,3 | 9,3 a 9,8 |
  | RX 5700 no desktop (sem rede), float32 | 2,7 | 15,3 | 6,8 | 24,7 |
  | RX 5700 no desktop, float16 / bfloat16 | 1,4 | 13,0 a 13,1 | 3,4 | 17,8 a 17,9 |
  | RX 5700 pela rede, float32 | 88,6 a 88,7 | 15,6 a 15,7 | 42,6 a 42,9 | 147,1 |
  | RX 5700 pela rede, float16 | 51,2 a 54,4 | 15,3 a 15,5 | 22,5 a 22,6 | 89,1 a 92,5 |
  | RX 5700 pela rede, bfloat16 | 49,9 a 51,2 | 15,2 a 15,3 | 22,6 a 26,3 | 89,0 a 91,5 |

  - **Fato:** pela rede o envio caiu ~42% e o retorno ~47%; o total, 38%. Na RTX 4050 o cálculo ficou ~30% **mais lento**
    (o kernel de meia precisão faz conversões e divisões a mais) e mesmo assim o total caiu 16%; na RX 5700 o cálculo ficou
    ~15% mais rápido. Uma primeira passada isolada deu 104 ms para o float16 remoto: era ruído, e as duas passadas seguintes o
    corrigiram (por isso as duas passadas).
  - **Hipótese (não investigada):** o envio não caiu 50% por um custo fixo por operação de rede (a reta por dois pontos dá
    ~41 ms fixos para as duas escritas); o HMAC em software e o recuo do TCP são suspeitos.
- **Como foi conferido:** `dtype` (todos os 65536 padrões de cada tipo, todos os pontos médios entre vizinhos ± 1 ulp e 4 milhões
  de floats contra um **oráculo independente**: tabela dos valores com `ldexp` e busca do vizinho mais próximo); `conformance`
  em **Intel, RTX 4050, llvmpipe** (notebook) e **RX 5700 / RADV** (desktop, com e sem staging), com dimensões de contagem ímpar,
  2100x2100x1 e 520³ (mais de uma submissão), k = 0, m = 0, recusas por tamanho em bytes do tipo, NaN e infinito; `transport`
  (resultado idêntico ao da CPU pela rede e 10 casos hostis de `gemm_dtype`); `capi` (API em C e C++ direto); `python_half`,
  `python_half_remote`, `python_half_ml_dtypes`, `python_torch`, `python_tf` (fp16 e bf16 nos dois adaptadores); `cli_cases`
  (capacidades no `info` e no JSON); `example_*`. **`make vk-validate` rodou e passou** (normal e staging; NVIDIA, Intel,
  llvmpipe): a primeira vez nas GPUs reais deste notebook, com as camadas extraídas por `apt download` + `dpkg -x` em
  `.tools/root` (nada instalado). **Controle:** sem o arredondamento do `VkBuffer`, a camada acusa 20 erros
  `VUID-VkDescriptorBufferInfo-range-00342`; com ele, zero.
  **Sabotagens (cerca de 50), cada uma derrubando o teste certo, e as exceções:** 13 nas conversões (3 eram equivalentes: o
  empate em 2^-25 e o limite 65520 já saem certos pelo vai-um; e um NaN de carga baixa sem teste, agora coberto); 5 no
  protocolo; 8 na biblioteca e 4 na API em C (1 equivalente: o tipo inválido é recusado de novo pelo `Device::gemm`); 12 no
  Python e nos adaptadores (a do viés da `Dense` revelou que o Keras começa com viés zero: o teste passou a usar viés não
  nulo; a do tipo misturado no TensorFlow é equivalente); 7 no shader, regenerando o SPIR-V (a do bit "quieto" do NaN de
  bf16 só importa para NaN sinalizador, que a aritmética de GPU não produz: equivalente na prática); 3 no `vk-validate.sh`.
- **Achados no caminho:** (1) o `VkBuffer` precisava de tamanho múltiplo de 4 (provado pela camada de validação); (2) a
  `rtf.Dense` herdava a política de tipo padrão do Keras e convertia a entrada de volta para float32: passou a herdar a da camada
  embrulhada; (3) `roda_matmul_t` com tipo 256 virava 0 ao cortar para 8 bits e passava como float32: a comparação passou a ser
  do inteiro inteiro; (4) a conferência de tamanho em bytes do `roda::matmul` não era exercida por nenhum teste (a API em C
  calcula os tamanhos): `test_half_cpp_direct` a cobre.
- **Verificação final** (tudo com 2 processos e prioridade baixa, por causa dos 8 GB do notebook): `make check` 78/78 (GCC),
  78/78 (Clang `-Werror`), 71/71 (sem Vulkan); ASan/UBSan 68/68; TSan 13/13; `make vk-validate` ok.
- **O que não foi conferido:** se algum driver arredonda o `packHalf2x16` para zero (o teste aceita o vizinho); o `vk-validate`
  na RX 5700 (as camadas rodaram só no notebook; o RADV passou na conformidade sem elas); PyTorch ou TensorFlow com GPU própria;
  `mixed_bfloat16` do Keras; acumulação em meia precisão, fp8 e tipos misturados (fora do escopo, D-026); a build com o
  `glslang` da 24.04 do CI (o teste de SPIR-V atual pula se a versão difere).
- **O que ficou:** viés e ativação em meia precisão no dispositivo; o kernel de meia precisão na NVIDIA; o custo fixo por
  operação remota; `mlp_chain`, `bench` e `spread` com tipo.

## H-016 — 2026-11-12 — A biblioteca instalável: `pip install` (pacote `roda-gpu`), `cmake --install` com `find_package(roda)`, configuração e guia de uso (ponto 1)

- **Commit(s):** `4f1b004` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Origem:** o dono escolheu começar por "usar a biblioteca nos meus repositórios e em qualquer projeto de ML", com o
  repositório indo a público depois. Decisão em [D-025](DECISOES.md).
- **O que foi feito:**
  - **`pyproject.toml`** (`scikit-build-core`): distribuição `roda-gpu`, módulo `roda`, NumPy obrigatório, `torch` e
    `tensorflow` como extras; o wheel é `py3-none-linux_x86_64` (a biblioteca não depende da versão do Python).
  - **CMake:** com `SKBUILD`, uma cópia só da `libroda.so` dentro do pacote, o programa `roda` na pasta de executáveis e o
    código Python; sem ele, `install` de `libroda.so` (com `SOVERSION`), `roda/roda_c.h` (só a API em C), do programa e de
    `rodaConfig.cmake` (`roda::roda`). Os caminhos de inclusão exportados passaram a usar `BUILD_INTERFACE`/`INSTALL_INTERFACE`.
  - **`roda.config`** e **`python -m roda`**: argumento > `RODA_REMOTES`/`RODA_KEY_FILE`/`RODA_TIMEOUT_MS`/`RODA_CONFIG` >
    `~/.config/roda/config.toml` > padrão, com a origem de cada valor; erro de configuração nunca passa calado.
    `roda.Context()` sem argumentos usa a configuração; `remotes=[]` a ignora. O módulo acha a biblioteca dentro do pacote.
  - **`make wheel`**, **`make install`**, guia [`USO.md`](USO.md), README e FERRAMENTAS.
- **Como foi conferido:**
  - `python_config` (precedência, chave relativa ao arquivo, `RODA_REMOTES` vazio, `RODA_CONFIG`, quatro arquivos
    inválidos, o `Context` pegando um `roda serve` em loopback só pelo arquivo, `remotes=[]`, `python -m roda` e opção
    errada saindo com 2) e `install_consumer` (`cmake --install` numa pasta temporária + um programa em C de fora com
    `find_package(roda)`, conferindo a conta). **9 mutações**, todas derrubando o teste certo: ambiente não vencendo o
    arquivo, `RODA_REMOTES` vazio não zerando, chave não relativa, chave desconhecida, prazo fora da faixa, `remotes` que não
    é lista, `Context` ignorando a configuração, `remotes=[]` virando "use a configuração", cabeçalhos de C++ instalados.
  - **À mão:** `pip install .` num ambiente novo; o `.whl` do `make wheel JOBS=2` instalado numa pasta separada e usado, de
    uma pasta fora do repositório, por um modelo do PyTorch com `RODA_REMOTES` apontando o desktop: 2 camadas no RODA,
    diferença máxima 1,3e-6, divisão Intel 1024 / RTX 4050 2730 / **RX 5700 remota 342** linhas.
- **Verificação final** (tudo com 2 processos): `make check` 69/69 (GCC), 69/69 (Clang `-Werror`), 63/63 (sem Vulkan);
  ASan/UBSan 62/62. O `install_consumer` fica fora das builds com sanitizador (a biblioteca instrumentada só carrega num
  programa instrumentado; o mesmo motivo dos testes de Python).
- **O que não foi conferido:** `pip install` direto do GitHub (o repositório é privado; o comando do guia é o esperado);
  outra distribuição ou outra glibc; Python 3.11 a 3.13 (só 3.14); `cmake --install` de sistema (só em pasta própria).
- **O que ficou:** confirmar o nome antes do PyPI; wheels `manylinux` no CI.

## H-015 — 2026-11-12 — Dividir pela capacidade de cada placa: varredura de proporções no modo 3 e a RAM e a CPU do desktop no mesmo modelo (D-024)

- **Commit(s):** `da0a8b7` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Origem:** o dono propôs mandar à RX 5700 (mais memória) o que pesa e à RTX 4050 (mais rápida) o que precisa de
  velocidade, e depois usar também a RAM e as CPUs das máquinas, com a escolha automática da estratégia (D-024).
- **O que foi feito:** varredura da proporção de camadas (`llama-bench -ts`) no Qwen2.5-14B Q4_K_M dividido entre a RTX 4050
  (`Vulkan1`) e a RX 5700 (`RPC0`); `llm.sh start --serve-devices` para o servidor da outra máquina expor também a CPU
  (`ggml-rpc-server -d Vulkan0,CPU`), com teste.
- **Medições** (2 repetições; tokens/s; prompt de 512, geração de 128):

  | RTX/RX | prompt | geração |
  |---|---:|---:|
  | padrão do llama.cpp (pela memória livre; mais camadas na RX) | 329,2 ± 7,7 | **21,3** |
  | 40/60 | 323,8 ± 6,6 | 20,0 |
  | 50/50 | 362,3 ± 9,6 | 20,7 |
  | 55/45 | 381,5 ± 9,8 | 20,4 |
  | 60/40 | 410,4 ± 14,1 | 18,2 |
  | 64/36 (o máximo que coube na RTX) | **434,6 ± 15,0** | 19,2 ± 0,5 |

  - **Fato:** mais camadas na RTX aceleram a leitura do prompt (+32%, 329 → 435) e **não** aceleram a geração (21,3 → 19,2).
  - **Inferência:** a leitura do prompt é limitada por conta (a RTX tem mais); a geração token a token é limitada pela
    velocidade da memória. **Hipótese** (fichas técnicas, não medido aqui): RX 5700 ~448 GB/s contra ~192 GB/s da RTX 4050
    de notebook. Se for isso, a RX 5700 é a placa "rápida" para gerar texto e a RTX para ler e para multiplicações grandes.
  - **A RAM e a CPU do desktop no mesmo modelo** (`--serve-devices Vulkan0,CPU`; o notebook passou a ver `RPC1`, Ryzen 5
    3600 com 15,9 GB): RTX/RX/CPU do desktop **45/45/10: 172,5 ± 1,0 e 11,3 ± 0,5**; **35/35/30: 65,5 e 6,7 ± 0,1**. **Fato:**
    funciona, e cada fatia na RAM custa caro (10% do modelo nela já reduz a geração à metade). **Inferência:** a RAM entra só
    para **caber** um modelo maior que a soma das placas (aqui, até ~29 GB: 5,8 + 7,9 + 15,9), nunca para acelerar.
  - **Consequência para D-024:** não existe uma ordem única de velocidade; o planejador tem de medir conta e memória e
    escolher pelo tipo de trabalho. A regra "encher a mais rápida primeiro" vale para conta, não para geração.
- **Como foi conferido:** `tools_llm_start` (o `-d` chega ao servidor) e `tools_llm_args`. A varredura em si é medição.
- **Achado no caminho:** a primeira varredura falhou inteira por um erro meu, não do llama.cpp: no `zsh` uma variável não se
  parte em palavras, e `-ts 64/36` chegou como um argumento só. Iniciar o servidor à mão com `cd roda && nohup ... &`
  repetiu o defeito de H-010 (morre com a sessão SSH); o `llm.sh start` faz certo e passou a aceitar `--serve-devices`.
- **O que não foi conferido:** um modelo maior que a soma das placas rodando de verdade (não baixado: ~20 GB não cabem no
  disco em RAM do desktop ao vivo sem outro meio); a CPU e a RAM do **notebook** no mesmo modelo; a velocidade de memória de
  cada placa (só as fichas); outras proporções no modo 3 com o
  modelo pequeno; 3 ou mais máquinas.

## H-014 — 2026-11-12 — Os três modos de dividir um modelo: critério de parada, `mlp_chain`, llama.cpp com Vulkan e RPC (`make llm`), auditoria de hardware

- **Commit(s):** `fc2527e` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Origem:** o dono pediu para aplicar o critério de parada, acoplar o llama.cpp com RPC, avaliar os demais cenários e
  garantir independência de hardware. Decisão em [D-023](DECISOES.md).
- **O que foi feito:**
  - **Auditoria:** busca por fabricante, modelo, IP e nome de interface em `src`, `backends`, `include`, `python` e
    `tools`: só exemplos de ajuda e o padrão configurável do `link.sh`. Nenhuma decisão do código depende do hardware do
    dono. Dependências reais anotadas em D-023 (Linux, Vulkan 1.2, `apt` em dois comandos).
  - **`examples/gemm_phases` e `examples/mlp_chain`** (com `examples/common.hpp`; alvo `make modes`): os medidores avulsos
    de H-013 viraram programas do projeto, com opções, ajuda, conferência entre dispositivos (sai 1 se um difere) e
    `--all-devices` para rodar em qualquer máquina. O `mlp_chain` mede o **modo 2**: pesos residentes, ativações no
    dispositivo, lote dividido pelas velocidades medidas.
  - **`tools/llm.sh`** (alvo `make llm`; `status`, `setup`, `model`, `start`, `stop`, `bench`): llama.cpp `b12321`
    (commit conferido), compilado com Vulkan e RPC em `.tools/` com `-j 2` e `nice`; `glslc`, `libshaderc1` e
    `spirv-headers` vêm por `apt download` + `dpkg -x` para `.tools/root` (nada instalado); modelos com SHA-256 conferida;
    servidor RPC enviado pelo SSH de D-020 e iniciado só no IP do cabo; `bench` com `--device`, `--rpc-device`, `--out` e
    `--mem-limit-mib` (escopo do systemd do usuário, para um modelo grande não derrubar uma máquina de pouca RAM).
- **Medições** (notebook Ubuntu 26.04.1, RTX 4050 e Intel RPL-P; desktop Ubuntu 26.04.1 ao vivo, RX 5700, RADV Mesa 26.0.8;
  cabo direto de 1 Gb/s; uma rodada por caso):
  - **Critério de parada: passou.** `mlp_chain` (MLP 1024-2048-2048-512, lote 8192, 3 rodadas): RTX 4050 268 ms (protótipo)
    e 295 ms (programa do projeto, com um download em paralelo); Intel 4,9 s; RX 5700 pela rede 955 a 978 ms; RX 5700
    dentro do desktop 464 ms. PyTorch na CPU do notebook (H-012/H-013): 333 a 382 ms.
  - **Modo 2:** RTX 4050 + RX 5700 pela rede, lote 6294 + 1898 linhas: 225 e 236 ms, **1,19x e 1,25x** a RTX sozinha.
    RTX + Intel: 1,02x (a Intel só atrapalha menos do que ajuda). Todas as saídas iguais entre dispositivos.
  - **Modo 3** (`llm.sh bench`, llama-bench com 512 tokens de prompt e 128 de geração): Qwen2.5-1.5B Q4_K_M (1 GB), 3
    repetições: só RTX 4050 6308 ± 273 (prompt) e 155,9 ± 0,3 tokens/s (geração); RTX + RX 5700 por RPC 2508 ± 33 e
    61,4 ± 5,6. Qwen2.5-14B Q4_K_M (9 GB), 2 repetições, teto de 3000 MiB no notebook: só RTX 4050 **não carrega**
    (`failed to load model`); RTX + RX 5700 por RPC **325,7 ± 7,2 e 21,0 ± 0,4 tokens/s**.
  - **Repetido noutra sessão** (o desktop foi reiniciado; o ambiente foi refeito com `link.sh apply`, `offer`, `accept` e
    `remote`, e o servidor RPC com `llm.sh start`), 5 rodadas: `gemm_phases` RTX 4050 11,0 ms, RX 5700 remota 147,6 ms;
    `mlp_chain` RTX 4050 **288,2 ms**, RX 5700 remota 970 ms, par **247,5 ms (1,16x)**. **PyTorch 2.15 na CPU com o mesmo
    modelo** (sem viés nem ativação, lote 8192, 8 threads), na mesma sessão: **329,9 ms** (327,6 a 334,3): o critério passa
    com 1,15x. Modo 3, 14B, 3 repetições: 333,7 ± 9,5 (prompt) e **21,5 ± 0,0 tokens/s** (geração). A falha da RTX sozinha
    foi conferida no log: `ErrorOutOfDeviceMemory` ao alocar 1 GiB na `Vulkan1`, ou seja, **memória da placa**, não o teto
    de RAM; o `bench` passou a dizer isso (teste e mutação em `tools_llm_bench`).
  - **Fato:** o modo 3 roda um modelo que não cabe em nenhuma placa sozinha; com um modelo que cabe, dividir piora 2,5x.
    **Inferência:** modo 2 soma velocidade, modo 3 soma memória; nenhum dos dois soma as duas coisas.
- **Achados no caminho:** o `bench` tinha o defeito de locale de H-011 (o `mawk` em pt_BR lia `155.9` como 155): corrigido
  com `LC_ALL=C` e teste em pt_BR. A primeira tentativa de compilar o llama.cpp com `-j 10`, junto com outra compilação e
  um download, esgotou os 8 GB do notebook e derrubou a sessão: o padrão passou a `-j 2` com `nice`, e há o teto de memória.
- **Como foi conferido:** `tools_llm_args`, `_setup`, `_model`, `_start`, `_bench` (git, cmake, apt, dpkg, curl, ssh, nc,
  systemd-run e llama-bench falsos; nenhum toca na rede nem em `experiments/`), com **13 mutações**, todas derrubando o
  teste certo (commit não conferido, `-j`, `nice`, binários ausentes, `--dry-run` que executa, soma, tamanho, servidor em
  `0.0.0.0`, porta que não abre, locale, RPC fora do ar, JSON sem medidas, teto de memória). `example_gemm_phases`,
  `example_mlp_chain`, `example_bad_usage`, `example_bad_option` no CTest. Verificação final abaixo.
- **O que não foi conferido:** o modo 2 **não está na biblioteca** (é um programa de medição, sem viés nem ativação). O
  RPC do llama.cpp não autentica nem cifra. A RX 5700 sozinha no modo 3 (o modelo não cabe no disco em RAM do ao vivo).
  `llm.sh setup` do zero numa máquina limpa (aqui o código e os pacotes já estavam baixados quando o script ficou pronto).
  Distribuições sem `apt`. ARM.
- **O que ficou:** modo 2 na biblioteca (primeiro item de "Ponte de ML"); `droptest`.

## H-013 — 2026-11-12 — Medição por fase, leitura lenta no Vulkan corrigida, experimento D-011 nas duas máquinas, parecer de viabilidade e `droptest`

- **Commit(s):** `2a898d4` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Origem:** o dono pediu que eu deixasse os testes prontos, rodasse os que não dependem dele e anotasse se o cenário é
  viável no hardware dele.
- **O que foi feito:**
  - **`link.sh droptest`:** teste guiado da queda do cabo (pendência 6 de "No PC do dono"): bench remoto longo, manda
    puxar, mede em quantos segundos o cliente desistiu; um vigia enviado ao desktop anota, a cada segundo, o sinal da
    porta e as conexões abertas no `serve`, o que dá o tempo do **servidor**; manda recolocar, reativa a `roda-direto`,
    confere que o `serve` continua de pé e que uma sessão nova passa no `selftest`. Teto de 40 s por lado; `--hold`.
  - **Leitura lenta no backend Vulkan** (`vulkan_backend.cpp`, `do_read`): o buffer mapeado do RADV é a VRAM
    "write-combined" e era lido por `memcpy`; o intermediário de leitura da NVIDIA era pedido sem `HOST_CACHED`. Agora só
    se lê direto do mapeamento com `VulkanBuffer::host_cached`; senão, cópia para um intermediário **com cache** (sem um
    tipo assim, o caminho antigo). Escrita não mudou.
  - **`docs/VIABILIDADE.md`:** o parecer, cenário por cenário, com o critério de parada proposto.
- **Medições (uma rodada de 5 por caso, medidor avulso fora do projeto; gemm 1024³, 4 MiB por matriz, ms):**
  - Trazer C de volta: RTX 4050 **13,5 → 2,1**; RX 5700 (dentro do desktop) **27,2 → 6,7**. Total da multiplicação:
    RTX 4050 24,0 → 12,0; RX 5700 45,6 → 24,7. Cálculo: RTX 4050 3,7; RX 5700 15,0; Intel 63; NumPy na CPU ~8.
  - RX 5700 pela rede depois da correção: enviar 88,1, calcular 15,0, trazer 42,6 (total 146,7).
  - `ml_demo.py --dim 4096 --batch 8192` de novo: PyTorch 1226 → 738 ms (CPU 382); Keras 451 → 219 ms (CPU 92); RTX 4050
    sozinha 821 → 639 ms; as três juntas 892 → 736 ms (0,87× a melhor).
  - **Correção de H-012:** lá a primeira hipótese para a lentidão era o kernel `gemm`. A medição por fase mostrou que na
    RTX 4050 o cálculo já é mais rápido que a CPU e o tempo ia no transporte dos dados; a ordem das pendências mudou.
  - **`make experiment LABEL=notebook-rtx4050 REMOTE=... ARGS=--gpu-only`** (D-011; resumo em
    `docs/inventory/2026-11-12-notebook-rtx4050-com-desktop-experimento.md`): ruído 4,4%; só o notebook ganha em todas as
    cargas (1,29× a 1,61×); com o desktop: L1 0,44×, L2 1,33×, L3 0,25×, L4 1,71×. Teto de sobreposição: RTX 4050 0,7%,
    remotos ≤ 1,4% (abaixo dos 10% de D-011: **B1 a B3 não entram**); Intel integrada 11,1%.
- **Como foi conferido:** `tools_link_droptest` (cabo falso que cai e volta; 6 mutações derrubaram o teste: conexão presa
  dada como solta, teto do servidor, bench que não falha, religar a rede, `serve` morto, começar sem o `serve`). A mudança
  do Vulkan: `conformance_vulkan` (normal, staging e janela) no notebook em **NVIDIA 595.99.02, Intel ANV e llvmpipe**, e
  `test_conformance vulkan`, com e sem `RODA_VULKAN_FORCE_STAGING`, **na RX 5700 (RADV Mesa 26.0.8)**, com o binário de
  teste enviado por SSH: é a primeira conformidade completa rodada nessa placa. `make check` e ASan ao fim (abaixo).
- **O que não foi conferido:** a correção de leitura **não tem teste que falhe sem ela** (é desempenho; a conformidade só
  garante que o resultado continua certo nos dois caminhos); ficou conferida pelas medições acima. `make vk-validate`:
  as validation layers não estão instaladas em nenhuma das máquinas. O `droptest` de verdade: depende de o dono puxar o
  cabo. Tudo é uma rodada por caso; o desvio da RTX 4050 sozinha no `ml_demo` foi maior que a mediana.
- **O que ficou:** rodar o `droptest`; tensores que ficam no dispositivo (o primeiro item de "Ponte de ML").

## H-012 — 2026-11-12 — Ponte de ML: `roda::matmul`, API em C, módulo Python, PyTorch e TensorFlow; keepalive, prazo indeterminado e salvamento automático (Fases 5 e 6)

- **Commit(s):** `2a898d4` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Origem:** o dono pediu que os frameworks de ML usem as duas placas juntas, escolheu a ponte Python/PyTorch (D-021) e,
  no meio do trabalho, pediu TensorFlow/Keras, conexão sem prazo, corte dos dois lados numa queda e salvamento automático
  (D-022). A sugestão de alterar o driver da RX 5700 foi recusada (D-021): ela entra por Vulkan.
- **O que foi feito:**
  - **`roda::matmul` / `batch_matmul`** (`include/roda/matmul.hpp`, `src/linalg/matmul.cpp`): corte em blocos de linhas,
    tarefas `needs_gemm` na fila compartilhada, B guardada por dispositivo durante a chamada, relatório por dispositivo,
    nova tentativa do bloco em outro dispositivo. `plan_matmul_pieces` é função pura.
  - **API em C** (`include/roda/roda_c.h`, `src/capi/capi.cpp`, alvo `roda_c` → `libroda.so`): `roda_create`,
    `roda_add_remote`, `roda_start`, `roda_device_get`, `roda_matmul`, `roda_bmm`, `roda_last_share`, `roda_last_error`.
    O núcleo passou a ser compilado com código independente de posição.
  - **Python** (`python/roda/`): `Context` (NumPy, `ctypes`), `roda.torch` (`matmul`, `Linear`, `offload_linears`),
    `roda.tf` (`matmul` por `tf.numpy_function`, `Dense`), `roda.checkpoint.Checkpointer`, `examples/ml_demo.py`.
  - **Rede (D-022):** keepalive e `TCP_USER_TIMEOUT` em toda `Connection`; `roda serve --idle-timeout-s` (0 = nunca);
    `link.sh serve/remote --idle-timeout-s` (padrão 0). Alvos `make ml-test` e `make ml-demo`.
- **Como foi conferido:** `capi` (C++, contra referência em double), `python_numpy`, `python_remote` (um `roda serve` em
  loopback), `python_torch` (PyTorch 2.15.0 CPU), `python_tf` (TensorFlow 2.22.0-rc0), `python_checkpoint`; `transport`
  ganhou `test_keepalive_is_on` e `test_idle_timeout`; `cli_cases` e `tools_link_*` cobrem as opções novas. **Mutações**
  (35 ao todo; as que sobreviveram na primeira rodada viraram teste novo ou código removido, e passaram a cair): deslocamento
  de A e de C nos blocos, resto das linhas, B do lote, `only`, `gpu_only`, limite de corte, limite do gemm, sobreposição,
  id inexistente, contexto não iniciado, relatório velho depois de erro; no Python, transposta, viés, formas, camadas
  aninhadas, `min_weights`; na rede, keepalive, `TCP_USER_TIMEOUT`, prazo negativo, faixa da opção; no checkpoint, soma,
  arquivo vazio, intervalo, teto de custo, reserva, salvar no erro, SIGTERM, tratador devolvido, estado montado à toa.
- **Experimento nas duas máquinas** (notebook Ubuntu 26.04.1: RTX 4050 por Vulkan, driver 595.99.02, e Intel RPL-P;
  desktop Ubuntu 26.04.1 ao vivo: RX 5700, RADV Mesa 26.0.8, por cabo direto de 1 Gb/s; binário do desktop ainda o de
  antes desta entrada; `python/examples/ml_demo.py --remote 192.168.50.125:7700 --repeat 3`, só GPUs, mediana ± desvio):
  - `--dim 1024 --batch 1024`: NumPy 8,2 ms; Intel 75 ms; RTX 4050 30 ms; RX 5700 remota 202 ms; as três juntas 60 ms
    (0,51× a melhor sozinha), divisão 171/767/86 linhas. MLP do PyTorch: 49 ms na CPU, 429 ms pelo RODA, diferença máxima
    7e-7. `Dense` do Keras: 14 ms contra 109 ms, diferença 5e-6.
  - `--dim 4096 --batch 8192`: NumPy 324 ms; Intel 10,9 s; RTX 4050 821 ± 1102 ms; RX 5700 remota 4,08 s; juntas 892 ms
    (0,92×), divisão 320/3520/256 linhas. PyTorch 333 ms contra 1226 ms (diferença 9e-7); Keras 105 ms contra 451 ms.
  - **Fato:** as três GPUs calcularam partes de toda multiplicação, e o resultado confere com NumPy, PyTorch e Keras.
    **Fato:** nesses tamanhos é mais lento que a CPU com BLAS, e juntar as placas não passou da melhor sozinha.
    **Hipóteses** (não testadas): kernel `gemm` direto; subir e baixar os dados a cada chamada; a cauda do bloco remoto.
    Uma rodada por tamanho, com ruído alto na RTX 4050: não é uma caracterização de desempenho.
- **Verificação final:** `make check` 57/57 (GCC), 57/57 (Clang `-Werror`), 51/51 (sem Vulkan); ASan/UBSan 52/52;
  TSan 13/13. **Achado no ASan desta máquina:** o driver Vulkan da NVIDIA (595.99.02) deixa ~2 KiB vazados dentro da
  `libdbus` a cada processo, o que derrubava 10 testes, inclusive em código não tocado (no container só havia o
  lavapipe). Nenhuma pilha passa por código do RODA. Entrou `tests/lsan.supp` (só `libdbus`), aplicado a todos os testes
  por `LSAN_OPTIONS`; conferido que um vazamento plantado em `capi.cpp` continua derrubando o teste.
- **O que não foi conferido:** o keepalive derrubando uma conexão numa queda real (tirar o cabo; só as opções do socket
  foram conferidas); `--idle-timeout-s 0` no desktop (o `serve` de lá é o binário anterior); PyTorch/TensorFlow com GPU
  própria (as rodas instaladas são de CPU); treino; `make vk-validate` não foi repetido (o backend Vulkan não mudou).
- **O que ficou:** a seção "Ponte de ML" das pendências (kernel mais rápido, tensores no dispositivo, Wi-Fi com espera).

## H-011 — 2026-11-12 — `make experiment`: teto e ruído zerados em locale de vírgula decimal (achado fora da lista)

- **Commit(s):** `6ee122b` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Origem:** o `make check` no notebook do dono (Ubuntu 26.04, `LANG=pt_BR.UTF-8`, awk = `mawk 1.3.4`) falhou em
  `tools_experiment_run`, que passava no container (locale C).
- **O que foi feito:** em pt_BR o `mawk` lê `0.25` como **0** (`echo 0.25 | awk '{printf "%.1f", $0*100}'` dá `0,0`). O
  `summary.md` do `tools/experiment.sh` mostraria **teto 0,0%** e **cv 0** para qualquer máquina: pela D-011, isso descartaria
  B1 a B3 sem motivo, calado. As três contas com decimal (teto, maior cv, ganho) passaram a rodar com `LC_ALL=C awk`. Nenhum
  outro `tools/*.sh` faz conta com decimal no awk (conferido por grep).
- **Como foi conferido:** `tools_experiment_run` agora roda num locale pt_BR quando a máquina o tem; tirar o `LC_ALL=C` faz o
  teste cair mesmo chamado de um shell em locale C. `make check` 46/46 (GCC), 46/46 (Clang `-Werror`), 40/40 (sem Vulkan).
- **O que não foi conferido:** no CI (sem locale pt_BR instalado) o teste não pega a regressão; o `gawk` não foi testado em
  pt_BR (por padrão ele não usa a vírgula, mas não é o awk desta máquina).
- **O que ficou:** nada.

## H-010 — 2026-11-12 — `make link`: o cabo direto do começo ao `roda serve`, num script só (Fase 4, passo 3)

- **Commit(s):** `6ee122b` (o commit que trouxe esta entrada; achado com `git log -S` e preenchido em 2026-11-13, [H-026](#h-026). Antes dizia "pendente".)
- **Origem:** o dono ligou o notebook ao desktop (Ubuntu ao vivo) por cabo e pediu, nesta ordem: um script que verificasse;
  que também aplicasse as mudanças dos dois lados; e "tudo no mesmo fluxo unificado". Decisão em [D-019](DECISOES.md).
- **O que foi feito:** `tools/link.sh` (alvo `make link`; `ROLE`, `IFACE`, `PEER`, `KEY`; comando em `ARGS`), com
  comandos que dividem as mesmas funções:
  - **`check`** (só leitura): porta de cabo pelo `/sys/class/net` (`device/`, `type` 1, sem `wireless/`/`phy80211`; com
    várias, a única com carrier), sinal e velocidade, IPv4 em `NET.0/24`, ping, porta do `roda serve` (`nc -z` ou
    `/dev/tcp`) e chave 600. O que falta sai com o comando e o desfazer: pelo NetworkManager quando ele cuida da porta
    (porque ele desfaria um `ip addr add`), senão pelo `ip`.
  - **`apply`/`undo`:** cria, ativa e apaga a conexão `roda-direto` (`autoconnect no`, `manual` ou `shared`) com `nmcli`
    como usuário, sem `sudo`; pergunta antes; sem terminal, só com `--yes`; espera o IP até 15 s.
  - **`offer`/`serve`:** o notebook serve `roda`, `roda.key` e o `link.sh` por HTTP só no IP do cabo, com prazo; o desktop
    baixa, confere `SHA256SUMS`, põe a chave em 600, espera o IP (DHCP do shared), roda `info` e `selftest` e só então
    `roda serve` no IP do cabo.
  - O binário do notebook pede só `GLIBC_2.38` e `GLIBCXX_3.4.31` (`objdump -T`), por isso deve rodar no ao vivo sem compilar.
  - Docs: `FERRAMENTAS.md`, `rede.md` 4B, D-019. O `Makefile` perdeu o `experiment` duplicado no `POS_GOALS`.
- **Como foi conferido:** `tools_link_args`, `_no_cable`, `_no_ip`, `_ready`, `_apply`, `_offer` e `_serve`, com sysfs, `ip`,
  `nmcli`, `ping`, `nc`, `sudo`, `python3`, `wget` e `roda` falsos (o `sudo` falso deixa marca; os outros anotam as
  chamadas). **20 mutações, cada uma derrubou o teste certo:** Wi-Fi contado como cabo, `sudo` executado, NetworkManager
  ignorado, porta sempre aberta, permissão da chave ignorada, validação de número e de URL desligadas, apply sem `--yes`,
  `autoconnect yes`, chave não corrigida, conexão antiga não trocada, `undo` que não apaga, `offer` sem IP do cabo, com
  `--dry-run` servindo e em `0.0.0.0`, somas ignoradas, `selftest` ignorado, chave baixada sem 600, `serve` em `0.0.0.0` e
  sem esperar o IP. Duas delas sobreviveram na primeira rodada por furo no teste (caía no `build/roda` real; chave já 600
  na origem); o teste foi corrigido e as duas passaram a cair. `check` e `offer --dry-run` rodados de verdade no notebook.
- **SSH (D-020), pedido no meio do trabalho:** `accept` (desktop ao vivo, uma vez por boot: instala o `openssh-server`,
  autoriza só `roda-ssh.key.pub` com `restrict`, `ListenAddress` no IP do cabo, sem senha, conferido com `sshd -T`; se não
  bater, desliga o SSH), `remote` (envia `roda`, `roda.key` e `link.sh` por `tar` sobre SSH, para o `serve` antigo, inicia
  o novo com `nohup` e espera a porta) e `halt`. A chave SSH fica em `roda-ssh.key` no projeto (`*.key`, `*.key.pub` no
  `.gitignore`); o `~/.ssh` do dono não é tocado. O `offer` serve também a chave pública.
- **Rodado de verdade em 2026-11-12** (notebook: Ubuntu 26.04.1, RTX 4050; desktop: Ubuntu 26.04.1 ao vivo, RX 5700; cabo
  direto 1000 Mb/s): `apply --share-internet` (o desktop pegou `192.168.50.125` por DHCP), `offer`, `accept` no desktop,
  `remote` daqui. `make info REMOTE=` mostrou `remote:1 AMD Radeon RX 5700 (RADV NAVI10)`; `make selftest REMOTE=`: os 7
  dispositivos PASS, erro 0. `make bench DEVICE=remote:1 REPEAT=10` (n=2^22, 16 MiB por buffer): upload 307 ms (0,11 GB/s,
  cv 1%), cálculo 1,36 ms no relógio da GPU (37 GB/s), download 250 ms (0,07 GB/s, cv 2%); teto de sobreposição 0,2%.
  **Uma medição só**, numa carga só: não prova desempenho geral. Fato: a rede domina (~99,6% do tempo). Depois, com o desktop na rede
  (commit `6ee122b`+mudanças, 3 rodadas por caso): `spread --kernel gemm --dim 1024 --tasks 24 --gpu-only` dividiu as tarefas
  em Intel 9, RTX 4050 11 e **RX 5700 4 (remota)**, as três ocupadas ~670 a 700 ms; conjunto **1,99×** a melhor sozinha
  (RTX 4050; cv dela 34%, ruidosa). `split --elements 2^24 --weights speed --gpu-only` (saxpy, operação leve): **0,64×** a
  melhor sozinha; a RX 5700 recebeu 3,5% dos dados e mesmo assim a coordenação e a rede não compensaram. Inferência: dividir
  pela rede compensa quando o cálculo pesa mais que o transporte (gemm), não numa operação limitada por memória (saxpy). Hipótese a conferir:
  o upload perto de 1 Gb/s e o download abaixo (HMAC? tamanho de janela?).
- **Bugs que só a máquina real mostrou** (cada um com teste que cai sem a correção):
  1. o ao vivo atual dá boot por `/casper/vmlinuz` **sem** `boot=casper`: o `accept` recusava (o `preflight.sh` tinha a
     mesma checagem); agora vale `/casper/` ou `/cdrom`/`/rofs` montado;
  2. o `sshd_config` do ao vivo não tem `Include` da pasta `.d`: a configuração do RODA era ignorada e o SSH ficou em
     `0.0.0.0` com senha (o usuário `ubuntu` não tem senha e o padrão recusa senha vazia, então o risco foi limitado);
     corrigido no desktop por SSH na hora e no script (Include no topo, conferência com `sshd -T`);
  3. caminho do projeto com espaço ("Área de trabalho") partia o `-i` do `ssh`;
  4. `cd roda && nohup ... &` mandava um subshell para o fundo segurando a sessão SSH: o `remote` travava.
  Também: no shared, o IP do outro vem do DHCP; o cliente agora acha a outra ponta na tabela de vizinhos, e o `serve` sem
  binário baixa do gateway.
- **O que não foi conferido:** `undo` e `halt` de verdade; `make test`/`vk-validate` na RX 5700 (o binário foi levado
  pronto); o caminho sem NetworkManager; Wi-Fi.
- **O que ficou:** `spread`, `experiment` e a queda do cabo (itens 4 a 6 de "No PC do dono"); o pendrive que se configura
  sozinho (seção própria nas pendências).

## H-009 — 2026-11-09 — Os cinco itens da revisão: `reduce_sum`/`gemm` no Vulkan, capacidades, `vk-validate` 77, idioma e CI

- **Commit(s):** `5ec84e5` (Vulkan, capacidades, protocolo 3, vk-validate, CI, D-018).
- **Origem:** o dono respondeu "corrija tudo" à lista de melhorias de H-008. Decisão e limites em [D-018](DECISOES.md).
- **O que foi feito:**
  - **Vulkan:** `shaders/gemm.comp` e `shaders/reduce.comp` (SPIR-V em `gemm.spv.inc` e `reduce.spv.inc`), kernel genérico no
    backend, `do_gemm` (fatias por despacho e por submissão de 2^27 multiplicações) e `do_reduce_sum` (árvore de leque 64,
    janelas na entrada, dois temporários fora do orçamento).
  - **Capacidades:** `DeviceInfo::has_reduce_sum`/`has_gemm`, `TaskOptions::needs_*`, linha `operations:` no `roda info`,
    dois bytes na lista de dispositivos do protocolo (**versão 3**). O `spread --kernel gemm` deixou de sondar.
  - **`RODA_VULKAN_NO_GEMM=1`** para manter testável o caminho "dispositivo sem a operação".
  - **`tools/vk-validate.sh`:** pulado sai com 77 e diz que nada foi validado.
  - **Idioma:** mensagens do `split` e do `stability` em inglês. **README** com os comandos novos.
  - **CI:** `.github/workflows/ci.yml`.
- **Como foi conferido:** `conformance_vulkan` (normal, staging, janela de 4096 bytes), com casos que forçam mais de um
  despacho (2100x2100x1) e mais de uma submissão (520^3). **Mutações, cada uma derrubou o teste certo:** no Vulkan,
  deslocamento da janela do reduce, pedaço do host diferente do shader, base do despacho ignorada, só a primeira submissão,
  cópia final do buffer errado e B transposta no shader (com `make shaders`); nas capacidades, runtime ignora `needs_gemm`,
  rede não leva `has_gemm`, `spread` não marca `needs_gemm`, Vulkan anuncia gemm desligado; no `vk-validate`, pulado saindo 0.
  Uma mutação não compilou na primeira tentativa e foi refeita. **Verificação final:** `make check` 42/42 (GCC), 42/42
  (Clang `-Werror`), 36/36 (sem Vulkan); `make vk-validate` ok com e sem staging; ASan/UBSan 42/42; TSan 12/12. Driver:
  **lavapipe** (llvmpipe, Mesa 25.2.8, LLVM 20.1.2).
- **O que não foi conferido:** nenhuma GPU real (RADV e NVIDIA podem diferir em FMA, limites e tempo por submissão); o
  workflow de CI nunca rodou (só os mesmos comandos, à mão); GEMM perto de 2^30 multiplicações e `reduce_sum` acima de 128 MiB
  no Vulkan; um script de edição meu abortou no meio uma vez e foi reaplicado inteiro (os testes de capacidade só valem a
  partir daí).
- **O que ficou:** ver "Depois da revisão de 2026-11-09" em `PENDENCIAS.md`.

---

## H-008 — 2026-11-09 — Revisão com o Vulkan instalado: defeito do GEMM em máquinas com Vulkan e `TaskOptions::exclude`

- **Commit(s):** `e2a76a3` (correção do GEMM com Vulkan, `TaskOptions::exclude`, D-017).
- **Origem:** o dono pediu para verificar o que dá para fazer e melhorar. Ao conferir o ambiente, testei a hipótese
  (minha, nunca testada) de que o Vulkan não era instalável aqui: era, bastava `apt-get update`.
- **O que foi achado (fatos, com o lavapipe):** `cli_cases` falhava em qualquer máquina com Vulkan (casos de
  `spread --kernel gemm`); no caso conjunto do GEMM, tarefas que caíam no Vulkan se perdiam; um caso do `split`
  dependia de haver um dispositivo só. Decisão e detalhes em [D-017](DECISOES.md).
- **O que foi feito:** `TaskOptions::exclude` no runtime; o `spread --kernel gemm` sonda os dispositivos, mostra os
  sem gemm como `SKIPPED` (campo `skipped` no JSON) e os tira do caso conjunto; teste do `split` conferindo a forma e
  não limites fixos; textos corrigidos em `FERRAMENTAS.md`, `experiment.sh` e D-015; script de preparação do ambiente
  de nuvem com os pacotes do Vulkan.
- **Como foi conferido:** `runtime` (`test_exclude`) e `cli_cases` (com Vulkan presente, `vulkan:0` tem de estar
  `SKIPPED` e sem tarefas no conjunto). Mutações, cada uma derrubou o teste certo: runtime ignora `exclude`; `spread` não
  passa a exclusão ao conjunto; `spread` não sonda. **`make check` verde pela primeira vez nos três estágios** (39/39
  GCC, 39/39 Clang `-Werror`, 35/35 sem Vulkan); ASan/UBSan 39/39; TSan 12/12; `make vk-validate` ok com e sem staging
  no **lavapipe** (llvmpipe, Mesa 25.2.8, LLVM 20.1.2). Primeira execução do `split` com dois dispositivos de verdade
  (`cpu:0` + lavapipe, 4 Mi floats, 5 rodadas): pesos iguais 0,91x; por velocidade 1,30x.
- **O que não foi conferido:** nenhuma GPU real; os dois "dispositivos" são a mesma CPU, então os números do `split`
  mostram que o mecanismo funciona, **não** que dividir compensa. O script de preparação do ambiente não rodou numa
  sessão nova. A primeira execução do `make vk-validate` usou um `build/` antigo sem Vulkan e saiu "pulado" com código
  0; só valeu depois de apagar a pasta (melhoria anotada nas pendências).
- **O que ficou:** `reduce_sum`/`gemm` no Vulkan (agora testável aqui); ver a lista em `PENDENCIAS.md`.

---

## H-007 — 2026-11-04 — O que não depende do hardware: política `cost`, reconexão, `reduce_sum`/`gemm`, `stability`, `split` e pesquisa

- **Commit(s):** `7f4fa1e` (política `cost`, D-014), `e4d81af` (reconexão), `430fd86` (operações e protocolo v2, D-015),
  `0d5b75d` (GEMM no spread) e `18672d1` (stability, split, D-016 e docs).
- **Origem:** o dono perguntou se faltava algo que não precisasse do hardware e pediu para implementar o que restava.
  Admiti que tinha descartado A2/A3/A4 com um argumento errado (confundi "correção testável" com "benefício mensurável").
- **O que foi feito (cada item: onde mora, o que o teste prova):**
  - **Política `cost`** (A2 de D-011; D-014): `src/scheduler/policy.*` (decisão pura) + `Runtime`; `spread --policy cost`.
  - **Reconexão** por `Registry::probe()`: contrato de posse documentado em `registry.hpp`, teste de recuperação em
    loopback (servidor cai, probe com ele fora do ar dá `unavailable`, com ele de volta traz o dispositivo).
  - **`reduce_sum` e `gemm`** (D-015): CPU, protocolo (MsgType 28 e 30, **`kProtocolVersion` 2**), limite de 2^30
    multiplicações, conformidade em todo dispositivo, casos hostis. **Vulkan: `not_supported` de propósito.**
  - **`spread --kernel gemm --dim D`** e a carga L5 do `experiment.sh` (opt-in).
  - **`roda stability`** (D-016): laço com conferência de cada resultado, erros, queda de vazão e sensores do sysfs.
  - **`roda split`** (D-016): UMA tarefa cortada entre dispositivos (iguais ou por velocidade).
  - **Pesquisa documental** (D-014): ROCm e a Navi 10; fontes primárias do llama.cpp (PR #5321, issue #16767, RPC).
- **Como foi conferido:** 15 testes novos ou ampliados (`policy`, `runtime`, `transport`, `conformance_cpu`, `cli_util`,
  `cli_cases`, `tools_experiment_*`). **Mutações conferidas, cada uma derrubou o teste certo:** política (7: ignora a
  política, sempre adia, nunca adia, empate, fila própria, teto da cauda, memória), reconexão (2), operações novas (8),
  GEMM no spread (7), stability (8) e split (6 mais 3 de pesos). **Várias primeiras tentativas não valeram** (não
  compilavam e rodaram contra binário velho; um teste não era sensível; um teste de segurar travava em vez de falhar) e
  foram refeitas; duas mutações (rodízio e pesos por velocidade no `split`) só viraram detectáveis ao extrair a conta
  para funções puras, porque com **um** dispositivo não há como distingui-las.
- **Verificação final (no commit dos testes e do código):** GCC Release, Clang Debug `-Werror`, build sem Vulkan e ASan/UBSan:
  34 de 35 testes em cada, a falha é só `tools_preflight_ok` (falta `vulkan/vulkan.h` neste container; já falhava antes de
  tudo isto), sem erro de runtime. TSan (`make tsan`): 12 de 12, sem corrida de dados; o alvo roda `runtime`, `transport`,
  `remote`, `core`, `conformance` e `cli_`, então a política `cost` (dentro do teste `runtime`) e o `spread` passaram por ele,
  mas **com um dispositivo real só** (`cpu:0`): duas threads de dispositivos reais gravando resultados ao mesmo tempo não
  foram exercitadas. O teste `policy` (função pura, sem thread) não entra no TSan.
- **O que não foi conferido, e por quê:**
  - **Nada rodou numa GPU.** Política, `split`, `stability`, GEMM e o protocolo v2 só passaram por CPU, dispositivos falsos,
    loopback e árvore de sysfs falsa. Se a política `cost` ajuda na rede real é pergunta aberta (D-011).
  - **Vulkan sem `reduce_sum`/`gemm`**: o container não tem `vulkan/vulkan.h` nem `glslangValidator`.
  - **O `split` com 2+ dispositivos reais**; o "ganho" no mesmo dispositivo é efeito de cache (inferência).
  - **A3 (duplicar a última tarefa) não foi implementada**: mexe em posse e resultado das tarefas no runtime e exige que
    a tarefa seja idempotente; fazê-la sem hardware para medir seria complexidade sem como validar o ganho. Segue nas pendências.
  - **Mensagens de `Status` em inglês (D-004)**, orçamento por tamanho real alocado, CUDA/HIP/OpenCL, SHA-NI e Windows
    seguem fora (hardware, sistema ou churn sem ganho agora).
  - O texto sobre ROCm vem de resultados de busca (lista do Debian de 2021, issues do GitHub), **não** da página oficial de
    compatibilidade, que não foi aberta.
- **Efeito no que o dono tem de fazer:** `make experiment` (com `--policy cost` e `--loads L5` opcionais), `make split`
  com 2 dispositivos, `make stability SECONDS_RUN=600` em cada GPU. Cliente e servidor têm de ser da **mesma versão do
  RODA** (protocolo 2).

---

## H-006 — 2026-11-04 — Etapa 0 de D-011 e prazo do cliente remoto (Fases 3 e 4, sem hardware)

- **Commit(s):** `b996a32` (etapa 0 de D-011, `--remote-timeout-ms`, `make experiment`).
- **Origem:** o dono pediu implementar o que dá para fazer sem as máquinas conectadas, para só ter de
  ligá-las e testar. Verificado antes: `main` só ganhou a configuração do clangd (PR #2), já na branch.
- **O que foi feito:**
  - **`spread` sem trabalho de host medido** (`src/cli/spread.cpp`): a tarefa só envia, roda o saxpy e
    traz; a conferência roda em lote depois da janela medida e o tempo dela sai à parte (`verify_ms`).
    Resultado errado continua sendo falha (sai 1). Custo: guarda os resultados na RAM, então tarefas x
    elementos x 4 bytes tem de caber em 1 GiB (senão sai 2).
  - **`--iters I`** (1 a 64): I passadas do saxpy por tarefa (carga L4). A conferência
    (`saxpy_mismatches(..., iters)`) usa `y0 + I*a*x` e aceita o arredondamento acumulado de I passadas.
  - **Teto de sobreposição no `bench`** (`overlap_ceiling`, texto e campo `overlap_ceiling` no JSON):
    `min(cópia, computação) / (cópia + computação)`, limite superior, não medição.
  - **`--remote-timeout-ms`** (500 a 600000; `REMOTE_TIMEOUT_MS` no Makefile): liga `RemoteConfig::timeout_ms`
    à CLI. Antes era fixo em 30 s.
  - **`tools/experiment.sh` / `make experiment`:** roda `info`, `bench`, o ruído (L2 com 10 rodadas) e as
    cargas L1 a L4, local e remoto, tudo higienizado, com `summary.md` (teto, maior cv, ganho por carga,
    falhas). Não decide nada.
  - Gancho de teste `RODA_SPREAD_CORRUPT_TASK` (documentado no `--help`): estraga uma tarefa para provar
    que a conferência em lote pega erro.
  - Documentado em `docs/FERRAMENTAS.md` (saídas reais), `docs/testing.md` e `docs/rede.md`.
- **Como foi conferido:** `cli_util` (conferência com 1 e várias passadas, teto), `cli_cases` (faixas,
  `--iters`, conferência em lote, `overlap ceiling` no texto e no JSON), `remote_two_processes` (servidor
  congelado com `SIGSTOP`: o cliente desiste em segundos) e `tools_experiment_*` (com um `roda` falso).
  **Mutações conferidas, cada uma derrubou o teste certo:** tirar a conferência em lote; gancho de
  corrupção desligado; ignorar `iters`; `min` por `max` no teto; tirar a tolerância de acúmulo; sem a
  linha do teto no `bench`; ignorar `--remote-timeout-ms` (levou 30 s e falhou); e 7 mutações do
  `experiment.sh`. Duas primeiras tentativas não valeram (não compilou; o teste de acúmulo usava valores
  exatos em float) e foram refeitas. Verificação: GCC Release, Clang Debug `-Werror` e build sem Vulkan:
  33 de 34 testes em cada, a falha é só `tools_preflight_ok` (falta `vulkan/vulkan.h` neste container,
  já falhava antes). ASan/UBSan (`make debug`): 33 de 34, só `tools_preflight_ok` (a mesma falha), sem erro de runtime. TSan (`make tsan`): 12 de 12, sem corrida de dados; o alvo inclui `cli_cases`, que roda o `spread` (inclusive `--iters` e a conferência em lote), então esse caminho passou sob TSan, **mas só com `cpu:0`**: duas threads de dispositivo gravando resultados ao mesmo tempo (cada uma na própria posição de `outs`) não foram exercitadas aqui.
- **O que não foi conferido:** nada disto rodou numa GPU. Este container só tem `cpu:0` (sem cabeçalhos do
  Vulkan), então a medição antiga com lavapipe (1,69x) **não foi refeita**: foi feita com a conferência
  dentro da tarefa e está marcada como superada em `FERRAMENTAS.md`. `--iters` repete o mesmo kernel: não
  substitui GEMM ou redução. O `experiment.sh` nunca rodou com GPU nem com `--remote` de verdade (só com
  o `roda` falso e, local, na CPU).
- **O que ficou:** rodar `make experiment` no desktop e no notebook; decidir B1 a B3 pelo teto medido;
  GEMM/redução; A1 a A4 e pipelining remoto (D-011, ordem de D-013).

---

## H-005 — 2026-11-04 — REA e Craft Anything: avaliação e integração opcional (D-007 → D-012)

- **Commit(s):** `315e9bc` (tools/reverse.sh, D-012, testes, docs).
- **Origem:** o dono pediu usar o REA e o Craft Anything para depurar drivers (RX 5700 é RDNA 1, fora
  do suporte do ROCm) e reaproveitar a estrutura de instalação/configuração que montou no mod do
  GTA IV (`reverse/` do TurboTraffic-IV).
- **O que foi feito:**
  - Avaliação lida nos repositórios (licença, versão, modo de execução, efeitos colaterais,
    limites), registrada em [D-012](DECISOES.md); D-007 aponta para ela.
  - `tools/reverse.sh` (`make reverse`) e `tools/reverse/reverse.conf` (versões fixadas):
    `check` só leitura; `install` instala só o REA em `tools/reverse/.local/` por
    `npm install --prefix`, com plano e confirmação; **nunca** `rea setup`, `sudo`, `npm --global`,
    nem instala Ghidra/JDK/Craft Anything (imprime os comandos).
  - O que mudou em relação à estrutura do mod (e por quê): lá o setup instala JDK por `winget` e
    baixa Ghidra; aqui isso viola a regra "scripts do dono só leem e imprimem". Config em
    `CHAVE=valor` (lida com `sed`, sem `jq`) em vez de JSON. Node conferido pelas faixas do REA 6.8.0
    (o mod pede 24.11+, que o REA 6.8.0 não aceita como mínimo da série 24: precisa de 24.22.1).
  - Documentado em `docs/FERRAMENTAS.md` (com saída real) e no `plan.md` 1.5.
- **Como foi conferido:** `tests/tools_test.sh reverse_check`, `reverse_check_node_old`,
  `reverse_install_gate`, `reverse_install`, `reverse_args` (com um `npm` falso). **Mutação conferida,
  cada uma derrubou o teste esperado:** remover a trava de confirmação, trocar `--prefix` por
  `--global`, rodar `rea setup` na instalação, aceitar Node 23 e fazer o `check` criar pasta.
  `make_help_lists_targets` confere o alvo no `make help`/`.PHONY`. `make reverse` rodou de verdade
  neste container (Node 22.23.4: aceito; REA ausente: FALTA, sai 1).
- **O que não foi conferido:** a instalação real do REA pelo npm (rede e scripts das dependências), o
  `rea setup`, o Craft Anything (nada dele foi compilado nem executado) e o URL/SHA-256 do Ghidra
  (copiados do mod do dono). Nada disso foi testado numa GPU: REA e Craft Anything **não** são
  depuradores de driver (D-012); a pergunta "o REA ajuda a depurar o RADV/NVIDIA?" segue sem prova.
- **O que ficou:** rodar o REA nos binários do próprio projeto e fixar versão do Craft Anything só
  depois de testá-lo ([`PENDENCIAS.md`](PENDENCIAS.md), "Fase 5 em diante").

## H-004 — 2026-11-03 — Kit do pendrive (desktop só com Windows) e correção do GCC 13

- **Commit(s):** `4f596c5` (Kit do pendrive: preflight, bundle e report; guia do Ubuntu ao vivo; GCC 13).
- **Origem:** o dono informou que o desktop (RX 5700) só tem Windows e escolheu o **Ubuntu 24.04
  ao vivo por pendrive** (D-010) em vez de WSL2 ou de um port nativo, "seguindo o plano".
- **O que foi feito:**
  - [`docs/pendrive.md`](pendrive.md): o que levar, como gravar e dar boot sem tocar no Windows
    (inclusive o cuidado com BitLocker e a regra de nunca clicar em "Install Ubuntu"), preparar o
    RODA na sessão ao vivo, provar a RX 5700, ligar ao notebook, tabela de problemas e como terminar.
  - `tools/preflight.sh` (`make preflight`): só leitura; testa **compilando** se há compilador com
    `<format>` e cabeçalhos do Vulkan ≥ 1.2; avisa de loader, driver de GPU real, `/dev/dri` e
    memória; detecta sessão ao vivo; imprime o comando de instalação (apt/dnf/pacman) sem executá-lo.
  - `tools/bundle.sh` (`make bundle`): pacote do estado atual da pasta (inclusive não commitado),
    sem build, `.git`, inventário nem chaves, com `.sha256`; a outra máquina não precisa de git.
  - `tools/report.sh` (`make report`): preflight, versão, `info`, inventário, `ctest`, `selftest` e
    `bench` num arquivo só, higienizado, com prazo por etapa e `--quick`.
  - D-010 em `DECISOES.md`; `plan.md` 1.4; links e correções em README, `rede.md`, `PENDENCIAS.md`.
- **Erro meu corrigido:** eu tinha escrito "GCC ≥ 12 / Clang ≥ 16" (README, `CMakeLists.txt` e
  `rede.md`). O código usa `<format>`, que só chegou ao **GCC 13**; num Debian 12 ou Ubuntu 22.04 o
  projeto não compilaria. Corrigido, e o `preflight` agora testa compilando. (Esta entrada é a nota
  datada: H-001 e H-002 não citavam a versão, mas o README e o `CMakeLists.txt` sim.)
- **Como foi conferido:** `make check` e `make tsan` limpos; 8 testes novos (`tools_*`). Mutações,
  uma por uma: tirar `--exclude-standard` (o pacote passa a levar build e chave), tirar o `sanitize`
  do relatório, `exit 0` no lugar de `exit 1` no preflight, trocar o teste do `<format>` e o do
  `vulkan.h` por `if true`: **cada uma derruba o teste certo**. Duas lacunas dos meus próprios
  testes foram achadas assim (veja `testing.md`) e corrigidas. Todos os comandos escritos em
  `pendrive.md` que dependem só do projeto foram executados (`make bundle`, `make preflight`,
  `make report ... ARGS=--quick`, extração do pacote e `cmake` configurando a partir dele).
- **O que não foi conferido:** **tudo que acontece no desktop**: gravar o pendrive, o menu de boot da
  sua placa-mãe, BitLocker, o driver `amdgpu` na RX 5700, o `apt` numa sessão ao vivo de verdade
  (os nomes de pacote do `apt` são os que o `preflight` usa e foram conferidos só por existirem no
  Ubuntu 24.04 do container), o tempo de compilação ali e o ponto de montagem do pendrive em
  `/media/ubuntu/`. O `preflight` em dnf/pacman nunca rodou. Eu não vi o Ubuntu ao vivo iniciar.
- **O que ficou:** rodar o guia no desktop; port para Windows e WSL2 (adiados, D-010); tudo da lista
  em [`PENDENCIAS.md`](PENDENCIAS.md).

---

## H-003 — 2026-11-03 — Guia de rede e dois defeitos achados ao executá-lo

- **Commit(s):** `83a953c` (Guia de rede (docs/rede.md) e dois defeitos achados ao executá-lo).
- **Origem:** pedido do dono por instruções claras para ligar as duas máquinas por cabo, Wi-Fi
  e a outra conexão que não lembrava (o plano, seção 2, tem três cenários: Local, Ethernet e Wi-Fi).
- **O que foi feito:** [`docs/rede.md`](rede.md): requisitos, papéis servidor/cliente, chave,
  descoberta de IP, cabo via roteador, cabo direto (IP fixo reversível), Wi-Fi (isolamento de
  clientes, quadros menores), ensaio local, USB/Thunderbolt, firewall (`ufw`/`firewalld`, com
  como desfazer), verificação em seis degraus, tabela de erros com as **mensagens reais**,
  segurança (túnel SSH) e como registrar o resultado.
- **Achados ao executar os comandos do guia** (todos corrigidos, cada um com teste que falha sem a correção):
  1. Porta sem ninguém escutando dava só `erro no socket`. `connect_to` agora lê `SO_ERROR` e diz
     `Connection refused (o 'roda serve' está rodando nessa porta?)`; prazo estourado explica as
     causas prováveis (IP errado, máquina desligada, firewall descartando). Teste: caso
     "recusada" em `test_transport.cpp`.
  2. `tools/mk bench --key-file roda.key --json > arquivo` gravava `make: 'roda.key' is up to
     date.` junto do JSON: palavra depois do alvo que é um arquivo existente virava meta do
     make. Agora essas palavras são `.PHONY`. Teste: `make_help_lists_targets`.
- **Como foi conferido:** todos os comandos do guia que dá para rodar em loopback foram
  executados (`make info/selftest/bench/spread REMOTE=...`, `make serve ARGS=...`, `tools/mk ... --json`,
  `--log info`), com a saída conferida por um parser de JSON. `make check` e `make tsan` limpos.
- **O que não foi conferido:** **cabo, Wi-Fi e firewall de verdade**: os comandos `ip`, `nmcli`,
  `ufw`, `firewall-cmd`, `iw` e `ssh -L` foram escritos a partir da documentação das ferramentas e
  **não** foram executados (o ambiente não tem acesso de rede nem permissão para isso). Podem ter
  nomes de interface e de serviço diferentes na sua distribuição. As velocidades das tabelas são
  estimativas, não medidas. O túnel SSH nunca rodou.
- **O que ficou:** rodar o guia nas máquinas; rede e Vulkan no Windows; opção de prazo por pedido
  (veja [`PENDENCIAS.md`](PENDENCIAS.md)).

---

## H-002 — 2026-11-03 — Fase 2 ampliada, bench, runtime (Fase 3) e rede em loopback (Fase 4)

- **Commit(s):** `5db3633` (Fase 2: copy, fill, capacidades, relógio, janelas, transfer), `343ff47`
  (roda bench), `e6d7854` (Fase 3: runtime e roda spread), `6123b38` (Fase 4: serve, remote, protocolo).
- **Origem:** pedido do dono para continuar as fases até onde for recomendável sem o PC.
- **O que foi feito:**
  - **Fase 2** — `Device::copy`/`fill` validados na classe base; `DeviceInfo` com subgrupo,
    limites, memória livre (`VK_EXT_memory_budget`), fp16/fp64/int8; timestamps Vulkan no começo e
    no fim de cada command buffer (`last_device_time_ms`); SAXPY em janelas de
    `maxStorageBufferRange` (128 MiB no lavapipe) com deslocamento alinhado; `roda::transfer`
    entre dispositivos pelo host, em pedaços.
  - **Medição** — `roda::summarize` (mediana, desvio amostral, CV); `roda bench` separa upload,
    cálculo e download, com aquecimento descartado e conferência; a taxa do cálculo usa o relógio
    do dispositivo e a das cópias usa sempre o host (o staging esconderia o `memcpy`); `--version`
    e o JSON levam o commit.
  - **Fase 3** — `roda::Runtime` (D-008): thread por dispositivo, fila própria + fila
    compartilhada de onde o dispositivo livre puxa o que cabe na memória livre dele; regras de
    falha (dispositivo perdido sai, nova tentativa em outro, tarefa impossível falha na hora,
    exceção vira `internal`, `cancel_pending`); `roda spread` compara cada dispositivo sozinho com
    todos juntos, com `--repeat`.
  - **Fase 4, passos 1, 2 e 4** — protocolo TCP (D-009) com aperto de mão por chave compartilhada,
    HMAC por quadro com sequência, operações fechadas e limites; SHA-256/HMAC próprios;
    `roda serve`/`keygen`, `--remote`; backend `remote` (cada dispositivo do servidor vira
    `remote:N` e entra no runtime como qualquer outro).
  - **Achados no caminho:** `make bench DEVICE=cpu:0` quebrava (o `:` virava regra do make); o
    `spread` com dois "dispositivos" na mesma CPU deu ganho **superlinear** (2,38×) porque também
    paralelizava trabalho de host; o HMAC em série deixava o upload em 0,09 GB/s.
- **Como foi conferido** (container Ubuntu 24.04, 4 núcleos, sem GPU, Mesa 25.2.8 lavapipe):
  - `make check` (19 testes no GCC e no Clang com `-Werror`, 15 sem Vulkan), `make debug` (ASan e
    UBSan), `make tsan` (runtime, transporte, dois processos), `make vk-validate` (com e sem
    staging): todos limpos.
  - Mutações que derrubam os testes, uma de cada vez (lista em `docs/testing.md`): janela sem
    deslocamento; runtime sem nova tentativa, com dispositivo perdido "saudável", ignorando
    memória livre ou orçamento; servidor sem conferir a prova do cliente; cliente sem conferir a do
    servidor; HMAC de quadro ignorado; limites de conexões e de tamanho ignorados. **Duas delas
    passavam** na primeira versão dos testes (servidor sem conferir a prova do cliente; limite de
    tamanho) e ganharam casos novos.
  - Medidas reais (container): bench local e remoto em `docs/FERRAMENTAS.md`; `spread` com
    remotos por loopback deu 0,70× do melhor sozinho: a cauda prevista em D-008, observada.
- **O que não foi conferido:**
  - **Nenhuma GPU física** e **nenhuma rede física**: Vulkan só no lavapipe, rede só em loopback.
    Prazos reais de driver, VRAM de verdade, BAR, Ethernet, Wi-Fi e queda de cabo não foram vistos.
  - Os números de desempenho do container não dizem nada sobre as placas (o "dispositivo" Vulkan
    é a mesma CPU).
  - A criptografia é implementação própria, conferida por vetores oficiais e por testes de ataque
    simples; não foi auditada. Não há sigilo.
  - Nenhum caminho de SHA-NI (o container não tem a extensão para testá-lo).
- **O que ficou:** rodar tudo nas duas máquinas e por Ethernet (lista no topo de
  [`PENDENCIAS.md`](PENDENCIAS.md)); cauda do runtime; filas assíncronas; dividir uma tarefa entre
  dispositivos; inferência (Fase 5).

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
