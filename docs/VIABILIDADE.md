# Viabilidade no hardware do dono (parecer de 2026-11-12)

**English:** [`en/VIABILIDADE.md`](en/VIABILIDADE.md)

O que as medições dizem sobre usar as duas máquinas juntas, cenário por cenário. Cada número aponta de onde veio
([H-010](HISTORICO.md#h-010), [H-012](HISTORICO.md#h-012), [H-013](HISTORICO.md#h-013)). **Fato** é o que foi medido;
**inferência** é conta feita em cima do medido; **hipótese** ainda não foi testada. Quase tudo aqui é **uma rodada por
caso**: serve para decidir o próximo passo, não como caracterização de desempenho.

## O hardware

| | Notebook | Desktop |
|---|---|---|
| CPU | Intel Core i5-13420H (12 threads) | AMD Ryzen 5 3600 (12 threads) |
| GPU | NVIDIA RTX 4050 Laptop (6 GB) + Intel RPL-P integrada | AMD Radeon RX 5700 (8 GB) |
| Sistema | Ubuntu 26.04.1, driver NVIDIA 595.99.02 | Ubuntu 26.04.1 ao vivo, RADV (Mesa 26.0.8) |
| Rede | porta de 1000 Mb/s (o máximo que ela anuncia) | porta de 1000 Mb/s (idem) |

Ligação: cabo direto, 1000 Mb/s negociados, ~0,56 ms de ping.

## Os números que decidem

**Uma multiplicação 1024x1024x1024 (4 MiB por matriz), por fase, em ms** (medidor avulso, mediana de 5; depois da
correção de leitura de H-013):

| Onde | Enviar A e B | Calcular | Trazer C | Total |
|---|---:|---:|---:|---:|
| RTX 4050, local | 5,7 | **3,7** | 2,1 | 12,0 |
| RX 5700, local (medido dentro do desktop) | 2,7 | **15,0** | 6,7 | 24,7 |
| Intel integrada, local | 3,4 | 63 | 1,5 | 69 |
| RX 5700 **pela rede** | 88,1 | 15,0 | 42,6 | 146,7 |
| NumPy na CPU do notebook (BLAS), para comparar | — | ~8 | — | ~8 |

**Tarefas independentes** (`make experiment`, plano D-011; ganho do conjunto sobre o melhor dispositivo sozinho; ruído
medido de 4,4%):

| Carga | Só o notebook (RTX + Intel) | Notebook + desktop pela rede |
|---|---:|---:|
| L1: 256 tarefas pequenas (1 MiB) | 1,38x | **0,44x** |
| L2: 32 tarefas médias (4 MiB) | 1,61x | 1,33x |
| L3: 4 tarefas grandes (64 MiB) | 1,47x | **0,25x** |
| L4: 32 tarefas com muito cálculo (32 passadas) | 1,29x | **1,71x** |

## Os três modos de dividir um modelo (D-023, medidos em H-014)

| Modo | O que cada placa guarda | O que atravessa a rede | Usa a soma de | Medido (uma rodada) | Vale quando |
|---|---|---|---|---|---|
| **1. Por operação** (`roda::matmul`, ponte de ML) | nada entre as chamadas | A, B e C a cada multiplicação | velocidade | MLP pelo PyTorch: 738 ms contra 382 ms na CPU | ainda não compensa: o transporte domina |
| **2. Por lote, pesos residentes** (`examples/mlp_chain`) | o modelo inteiro | só a entrada e a saída da fatia do lote | **velocidade** | RTX 4050: 295 ms; RTX + RX 5700 pela rede: **236 ms (1,25x)**; PyTorch na CPU: 333 a 382 ms | o modelo cabe em cada placa e o lote é grande |
| **3. Por camadas** (llama.cpp, Vulkan + RPC, `make llm`) | uma parte das camadas | as ativações entre as partes, a cada token | **memória** | modelo de 9 GB: **não carrega** na RTX 4050 sozinha; dividido: **21,0 tokens/s** de geração | o modelo não cabe numa placa só |

**Dividir pela capacidade de cada placa (H-015):** a proporção certa depende do trabalho. Mais camadas na RTX 4050 aceleram
a leitura do prompt (329 → 435 tokens/s) e não a geração (21,3 → 19,2): gerar texto depende da velocidade da memória, e aí
a RX 5700 parece ser a mais rápida (hipótese pelas fichas técnicas). A RAM e a CPU do desktop também entram no mesmo modelo,
mas custam caro (10% do modelo nelas: geração de 21,3 para 11,3 tokens/s): servem para **caber**, não para acelerar.

O modo 3 com um modelo que **cabe** numa placa piora: o de 1 GB faz 155,9 tokens/s só na RTX 4050 e 61,4 dividido com a
RX 5700 (fato). Dividir por camadas compra memória, não velocidade.

## Parecer por cenário

| Cenário | Viável hoje? | Por quê |
|---|---|---|
| **1. As duas GPUs do notebook em tarefas independentes** | **Sim** | Fato: ganho de 1,29x a 1,61x em todas as cargas, acima do ruído. |
| **2. Notebook + desktop em tarefas com muito cálculo e poucos dados** | **Sim** | Fato: 1,71x na carga L4 e 1,99x em 24 multiplicações de matriz (H-010). A conta pesa mais que o transporte. |
| **3. Notebook + desktop em tarefas com muitos dados e pouca conta** | **Não** | Fato: 0,25x e 0,44x. A rede de 1 Gb/s leva ~0,1 GB/s; a tarefa lenta do remoto atrasa o conjunto (a cauda de D-008). |
| **4. PyTorch/Keras enviando cada multiplicação ao RODA (a ponte de hoje)** | **Funciona, mas não compensa** | Fato: resultado igual ao do framework, com as 3 GPUs trabalhando; 1,9x a 2,4x **mais lento** que a CPU (738 contra 382 ms no MLP; 219 contra 92 ms na `Dense`). Cada chamada sobe e baixa os dados. |
| **5. A RX 5700 pela rede, uma multiplicação por vez** | **Não, com este cabo** | Fato: 131 ms de transporte para 15 ms de cálculo. Inferência: o cálculo cresce com n³ e o transporte com n², então empatariam perto de n ≈ 10 000, além do limite de um bloco. |
| **5b. Um modelo com os pesos residentes em cada placa e o lote dividido (modo 2)** | **Sim, com ganho modesto** | Fato: RTX 4050 + RX 5700 em 236 ms contra 295 ms da RTX sozinha (1,25x) e 333 a 382 ms do PyTorch na CPU. Ainda é um programa de medição: a biblioteca não tem esse modo. |
| **5c. Um modelo de linguagem que não cabe em nenhuma placa (modo 3)** | **Sim** | Fato: Qwen2.5-14B Q4_K_M (9 GB) roda a 21,0 tokens/s com as camadas divididas entre a RTX 4050 (6 GB) e a RX 5700 (8 GB); sozinho na RTX 4050 não carrega. |
| **6. Somar a memória das duas placas num bloco (8 + 6 GB)** | **Não** | Limite do desenho (plano, seção 1): cada bloco tem de caber na placa que o pega. Dá para **repartir** um trabalho entre elas, não fundir a memória. |
| **7. Treinar um modelo pelas duas placas** | **Não implementado** | A ponte é só de inferência (sem gradiente). O salvamento automático (D-022) existe, mas o treino em si rodaria no framework. |
| **8. Wi-Fi** | **Não testado** | Hipótese: pior que o cabo em tudo que tem dados (0,02 a 0,1 GB/s e latência variável). Só faria sentido no cenário 2. |

## O que tornaria viável o cenário de ML (4 e 5)

Em ordem do que os números apontam. O que estava no topo da lista em H-012 (o kernel) **desceu**: a medição por fase
mostrou que, na RTX 4050, o cálculo já é mais rápido que a CPU e o tempo ia no vaivém dos dados.

1. **Manter os tensores na placa entre as operações.** Fato: de 12 ms de uma multiplicação na RTX 4050, 7,8 ms são
   transporte local. Inferência: com os pesos enviados uma vez e as ativações ficando na placa, um modelo de várias
   camadas pagaria o transporte só na entrada e na saída. É o maior ganho e vale para as duas máquinas.
2. **Dividir o modelo, não a operação, quando a outra placa está na rede.** Inferência do cenário 5: pela rede só
   compensa mandar um pedaço grande de trabalho com poucos dados (um lote inteiro passando por camadas que já estão na
   placa remota; ou metade das camadas em cada máquina). É o desenho do llama.cpp com RPC (D-014), a linha de base a medir.
3. **Kernel de multiplicação mais rápido.** Fato: a RTX 4050 fez 2^31 operações em 3,7 ms, ~580 GFLOP/s. Inferência: é
   uma pequena fração do que a placa alcança em float32; a CPU com BLAS fez ~420 GFLOP/s. Depois do item 1, este passa a
   ser o limite.
4. **Rede mais rápida** não se resolve por código: as duas portas param em 1000 Mb/s. Hipótese: adaptadores de
   2,5 Gb/s nas duas pontas dariam ~2,5x no transporte, ainda longe de fechar o cenário 5.

## Critério de parada: atendido (H-014)

O critério era: um MLP inteiro na **RTX 4050 sozinha**, com os pesos na placa, tem de ser mais rápido que o PyTorch na
CPU do notebook. **Fato:** 268 a 295 ms contra 333 a 382 ms nas primeiras rodadas; na comparação justa (o **mesmo**
modelo no PyTorch, na mesma sessão, 5 rodadas), **288 ms contra 330 ms: 1,15x**. **Passou, por pouco**, em duas sessões.
Consequência (D-023): o modo 2 entra na biblioteca; a margem pequena confirma que o kernel de multiplicação vira o limite
logo em seguida. O programa de medição não tem viés nem ativação (o RODA ainda não os calcula no dispositivo); um modelo
de verdade precisa deles, e isso é o primeiro item das pendências.

## Nota de 2026-11-13: pesos residentes (D-033)

O primeiro passo que este parecer apontava (não reenviar os pesos a cada chamada) existe: `ctx.tensor` e o padrão do
`offload_linears` ([H-028](HISTORICO.md#h-028)). **Medido só no container** (CPU, lavapipe e loopback): onde os pesos atravessam
a rede o tempo cai 1,2× a 1,9×; na mesma máquina, nada mensurável. O parecer acima **não muda** até a medição nas duas placas:
as ativações e o resultado continuam viajando a cada chamada.

## O que este parecer não cobre

- PyTorch ou TensorFlow com GPU própria (CUDA na RTX 4050): não instalados; a comparação é contra a CPU. Hipótese forte:
  o PyTorch com CUDA na RTX 4050 sozinha ganha de tudo aqui para modelos que cabem em 6 GB. O que o RODA acrescenta é a
  RX 5700, que esses frameworks não usam.
- Modelos reais (convolução, atenção): só multiplicação densa foi medida.
- Queda do cabo no meio de um trabalho: o teste guiado existe (`make link ARGS=droptest`), mas depende de alguém puxar
  o cabo e ainda não foi rodado.
- `make vk-validate` nas GPUs: as validation layers não estão instaladas em nenhuma das duas máquinas.
