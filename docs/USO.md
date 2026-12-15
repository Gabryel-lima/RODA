# Usar o RODA no seu projeto

**English:** [`en/USO.md`](en/USO.md)

O RODA deixa várias GPUs trabalharem juntas, de qualquer fabricante, nesta máquina ou em outras pela rede, a partir do
NumPy, do PyTorch e do Keras. Uma placa que o framework não suporta (por exemplo, uma AMD sem ROCm) participa pelo Vulkan.
Este guia é para quem quer usar a biblioteca num projeto. Para desenvolver o próprio RODA, veja o `README.md` e o
[`CLAUDE.md`](../CLAUDE.md).

> **Estado (0.1.0-dev):** só Linux x86-64; só inferência (não treina); float32, float16 e bfloat16; a operação no dispositivo é a
> multiplicação de matrizes. O resultado confere com os frameworks; a velocidade depende do caso, e as medições estão em
> [`VIABILIDADE.md`](VIABILIDADE.md). Decisões em D-021 (ponte de ML) e D-025 (pacote e configuração).

## 1. Instalar

**Pré-requisitos** (a mesma máquina que vai usar): Linux, Python 3.11+, um driver Vulkan da GPU (Mesa para AMD e Intel;
o driver da NVIDIA traz o dela) e, para compilar, CMake 3.20+ e um compilador C++20 com `<format>` (GCC 13+). Confira com
`make preflight` dentro do repositório.

```sh
# dentro de um ambiente virtual do seu projeto
pip install "roda-gpu @ git+ssh://git@github.com/Gabryel-lima/RODA.git"     # direto do repositório
# ou, de uma cópia local:
pip install /caminho/do/RODA
# ou, de um pacote gerado com `make wheel`:
pip install roda_gpu-0.1.0.dev0-py3-none-linux_x86_64.whl
```

O `pip` compila o núcleo (alguns minutos). Numa máquina de pouca memória, limite os processos:
`CMAKE_BUILD_PARALLEL_LEVEL=2 pip install ...`. O pacote traz o módulo `roda`, a `libroda.so` e o programa `roda`
(`roda info`, `roda serve`, `roda keygen`). O PyTorch e o TensorFlow não são dependências obrigatórias:
`pip install "roda-gpu[torch]"` ou `"roda-gpu[tensorflow]"` os puxa junto.

Um `.whl` gerado numa máquina pede a mesma glibc ou mais nova e a libstdc++ do GCC 13 ou mais nova; para outras
distribuições, instale a partir do código.

**Conferir:** `python -m roda` mostra de onde veio a biblioteca, a configuração em uso e os dispositivos abertos.

## 2. Usar só esta máquina

```python
import numpy as np, roda

with roda.Context() as ctx:
    print([d.id for d in ctx.devices])        # ['cpu:0', 'vulkan:0', 'vulkan:1', ...]
    c = ctx.matmul(a, b, gpu_only=True)       # a: (..., m, k), b: (k, n); float32, float16 ou bfloat16
    print(ctx.last_shares)                    # quantas linhas cada placa calculou
```

**PyTorch**, com um modelo pronto (as camadas `nn.Linear` passam a rodar no RODA):

```python
import torch, roda, roda.torch as rt

ctx = roda.Context()
rt.offload_linears(model, ctx, gpu_only=True, min_weights=100_000)   # só camadas grandes valem a viagem
with torch.no_grad():
    y = model(x)
```

**Pesos residentes (D-033).** Numa camada, os pesos são os mesmos a cada chamada; só as ativações mudam. Um `Tensor` sobe
os pesos a cada placa **uma vez** (na primeira conta que ela faz com eles) e os deixa lá:

```python
w = ctx.tensor(pesos)                 # (k, n); os dados são copiados (`borrow=True`: sem cópia, D-071; o array não pode mudar)
for lote in lotes:
    y = ctx.matmul(lote, w)           # só `lote` e `y` viajam
print(w.uploads)                      # quantas placas receberam os pesos
w.close()                             # devolve a memória das placas (fechar o contexto também)
```

No PyTorch isso já é o padrão: `offload_linears` guarda os pesos de cada `nn.Linear` nas placas e os reenvia sozinho quando
mudam (`resident=False` volta ao envio a cada chamada). Três cuidados: os pesos ocupam a memória de cada placa enquanto o
tensor viver; a cópia **não acompanha** o array original (pesos novos pedem `ctx.tensor` de novo); e, no PyTorch, uma escrita
por `weight.data` não é percebida (chame `camada.refresh()`). No Keras ainda não há pesos residentes. Quanto rende depende de
quanto o transporte pesa: pela rede em loopback, 1,2× a 1,9×; na mesma máquina, dentro do ruído (medições em
[H-028](HISTORICO.md#h-028); nas placas de verdade ainda não foi medido).

**Modelo residente (D-035).** Um passo além: o MLP **inteiro** mora em cada placa, e a ativação de uma camada alimenta a
seguinte sem passar pelo computador. Só a entrada sobe e só a saída desce; o lote é dividido em blocos de linhas entre as
placas que anunciam a camada densa (`Device.has_dense`):

```python
modelo = ctx.model([
    (w1, b1, "relu"),                 # pesos (entradas, saídas): o TRANSPOSTO do weight do PyTorch
    (w2, None, "relu"),               # viés opcional
    (w3, b3, None),                   # a última sem ativação
])
y = modelo(x)                         # x (..., entradas) -> y (..., saídas), em float32
print(modelo.uploads)                 # quantas placas receberam o modelo
modelo.close()
```

Só float32, viés e ReLU por enquanto, e cada placa precisa caber o modelo todo. Os mesmos cuidados do `Tensor` valem (cópia,
memória, fechar). Os adaptadores do PyTorch e do Keras ainda não o usam. Medição só no container: pela rede em loopback, o
modelo levou ~29% menos tempo que camada por camada com pesos residentes; na mesma máquina, dentro do ruído
([H-031](HISTORICO.md#h-031); nas placas ainda não foi medido).

**Modelo maior que uma placa: corte por camadas (D-045, D-046).** Quando o modelo não cabe numa placa, cada placa guarda **só um trecho de
camadas** e o lote atravessa todas, em pipeline: o que conta é a **soma** das memórias, não a de cada uma.

```python
modelo = ctx.layered_model([(w1, b1, "relu"), (w2, None, "relu"), (w3, b3, None)], micro_rows=256)
y = modelo(x)                         # mesmas formas do Context.model
print([(s.device, s.first_layer, s.layer_count) for s in modelo.stages])   # onde ficou cada trecho
print(modelo.replacements)            # quantas vezes o corte foi refeito depois de uma queda
modelo.close()
```

Se uma placa (ou um servidor) cai no meio do `modelo(x)`, o corte é **refeito com as que sobraram** e **só o que ainda não saiu do último trecho recomeça** (as linhas prontas ficam, `model.resumed_rows`; D-072); uma placa
que se declara recuperável (`Context(reconnect_s=...)`) e volta fica, com os pesos enviados de novo. Se o que sobrou não comporta o
modelo, sai `RodaError` `device_lost`. Quem caiu e não voltou fica **fora deste modelo** até você chamar `model.readmit()` (ou ligar `model.readmit_every = N`, que o faz a cada N chamadas, ou `model.readmit_interval_ms = T`, que o faz no começo de uma chamada se passaram T ms desde a última tentativa, sem thread de fundo; D-067, D-069, D-073, D-074). Só float32 e
camadas densas. Verificado em dispositivos falsos e com um servidor `roda serve` local que cai; **não** com uma placa de verdade nem por Wi-Fi.
Na linha de comando: `make layers` ([`FERRAMENTAS.md`](FERRAMENTAS.md)).

**Meia precisão (fp16 e bf16).** Passe arrays do mesmo tipo e o cálculo é nesse tipo: só **metade dos bytes** vai às placas
(pela rede, o transporte caiu ~38% nas medições: [`VIABILIDADE.md`](VIABILIDADE.md)). Cada produto e a soma são em float32 e
só o resultado é arredondado ao tipo.

```python
c = ctx.matmul(a.astype(np.float16), b.astype(np.float16))     # devolve float16
c = ctx.matmul(a32, b32, dtype="bfloat16")                      # converte e devolve bfloat16 (precisa do pacote ml_dtypes)
bits = ctx.matmul_bits(a_bits, b_bits, "bfloat16")              # sem o ml_dtypes: arrays uint16 com os bits
```

Misturar tipos (um em float16 e outro em float32) é erro, não conversão calada. Só participam as placas que anunciam o tipo
(`python -m roda` mostra `half=f16+bf16`). No PyTorch, `model.half()` ou `.to(torch.bfloat16)` antes de `offload_linears`; no
Keras, a `Dense` com `dtype="float16"` ou `"bfloat16"`.

**Keras:** `roda.tf.Dense(ctx, camada_dense_pronta)`. **Lotes de matrizes:** `ctx.bmm(a, b)`.
**Salvamento automático de trabalhos longos:** `roda.checkpoint.Checkpointer` (veja a docstring).

## 3. Usar as GPUs de outra máquina

A outra máquina roda `roda serve` e empresta as placas dela. As duas precisam da **mesma chave**.

```sh
roda keygen --out ~/.config/roda/roda.key        # uma vez, numa máquina; copie o arquivo para a outra (pendrive, scp)
roda serve --listen 192.168.50.125:7700 --key-file ~/.config/roda/roda.key   # na máquina que empresta
```

E diga a quem usa onde está o servidor, **sem mexer no código**:

```toml
# ~/.config/roda/config.toml
remotes = ["192.168.50.125:7700"]
key_file = "roda.key"        # relativo a esta pasta
timeout_ms = 30000           # prazo de cada pedido; 0 = padrão
```

Ordem de prioridade: argumento de `roda.Context(...)` > variáveis de ambiente (`RODA_REMOTES`, `RODA_KEY_FILE`,
`RODA_TIMEOUT_MS`, `RODA_CONFIG` para outro arquivo) > arquivo > padrão (só os dispositivos locais).
`roda.Context(remotes=[])` ignora a configuração e usa só esta máquina. Um valor inválido é erro, nunca ignorado.

Os dispositivos da outra máquina aparecem como `remote:N`. Um servidor fora do ar não impede o contexto de abrir: ele
só não contribui (o `python -m roda` avisa). Uma placa que cai no meio de uma conta tem o pedaço refeito em outra.

**Quem calcula a cauda.** Por padrão (`pull`) a placa livre puxa o próximo bloco, então uma placa lenta (o remoto) pode pegar o último e atrasar o
fim da conta. `roda.Context(policy="cost_aware")` (em C, `roda_set_policy(ctx, RODA_POLICY_COST_AWARE)` antes do `roda_start`) faz a lenta deixar a
cauda para uma mais rápida que terminaria antes; o resultado da conta é o mesmo. Provado só com dispositivos falsos: **se compensa nas suas
máquinas, meça** (no `spread`, `--policy cost` já deu resultado inconclusivo, [`FERRAMENTAS.md`](FERRAMENTAS.md)).

**Que sistema a outra máquina precisa ter?** Hoje o servidor só roda em Linux. Os caminhos, do mais pronto ao menos:

| A outra máquina tem | Estado | Como |
|---|---|---|
| Linux instalado | **Funciona; a rede entre duas máquinas não foi rodada assim.** O `roda serve` num Linux instalado foi testado no notebook (Ubuntu 26.04) e no container, por loopback; pela rede é o mesmo binário (inferência) | [`rede.md`](rede.md) |
| Outro sistema, com boot por **pendrive de Linux ao vivo** (não toca no disco) | **Testado** em 2026-11-12: Ubuntu 26.04 ao vivo, RX 5700, cabo direto ([H-010](HISTORICO.md#h-010)) | [`CONECTAR.md`](CONECTAR.md), [`cabo-direto.md`](cabo-direto.md); o `tools/link.sh` automatiza a rede e o SSH a partir desta máquina |
| Windows com **WSL2** | **Não testado.** Hipótese: a GPU no WSL2 passa pelo driver do Windows e o Vulkan depende do Mesa "dzn"; pode aparecer só como `cpu:0` | não prometido; se tentar, `roda info` diz o que abriu e por quê |
| **Windows nativo** ou **macOS** | **Não existe.** O backend Vulkan e a rede não compilam fora do Linux (o arquivo para com `#error`) | port adiado ([D-010](DECISOES.md)); use o pendrive |

**Segurança:** a conexão é autenticada pela chave, mas **não é cifrada**. Use em rede de casa ou cabo direto; para
atravessar a internet, ponha dentro de SSH ou WireGuard. Trate a chave como uma senha.

## 4. Modelos de linguagem maiores que uma placa

Para um LLM que não cabe em nenhuma das suas placas, o RODA orquestra o llama.cpp com Vulkan e RPC, que divide o modelo
por camadas entre as máquinas (`make llm` no repositório; [`FERRAMENTAS.md`](FERRAMENTAS.md#make-llm)). Medido: um modelo
de 9 GB entre uma placa de 6 GB e uma de 8 GB, a 21 tokens/s. Isso ainda não está no módulo Python.

## 5. Em C ou C++

```sh
cmake --install build --prefix ~/.local         # ou: make install PREFIX=~/.local
```

```cmake
find_package(roda 0.1 REQUIRED)                 # CMAKE_PREFIX_PATH=~/.local
target_link_libraries(meu_programa PRIVATE roda::roda)
```

A API instalada é a em C (`#include <roda/roda_c.h>`): `roda_create`, `roda_add_remote`, `roda_start`, `roda_matmul`,
`roda_bmm`, `roda_tensor_create`, `roda_matmul_resident`, `roda_tensor_destroy` (pesos residentes), `roda_model_create`,
`roda_model_forward`, `roda_model_destroy` (modelo residente), `roda_layered_create`, `roda_layered_forward`, `roda_layered_destroy` (modelo cortado por camadas), `roda_last_share`,
`roda_set_policy`, `roda_policy_get` (política da fila), `roda_last_error`, `roda_destroy`. Cada função está documentada no cabeçalho. A API em
C++ é instável e serve a quem compila junto com o RODA.

## 6. Quando algo não funciona

| Sintoma | O que fazer |
|---|---|
| `OSError: could not load ... libroda.so` | reinstale o pacote; ou aponte `RODA_LIB` para a biblioteca |
| Só aparece `cpu:0` | o driver Vulkan da placa não carregou: `roda info` mostra o motivo na linha do backend `vulkan` |
| Mensagem de erro em inglês | é de propósito: as mensagens da biblioteca e do `roda` são em inglês; o texto diz a causa e, quando dá, o que conferir |
| Nenhum `remote:N` | o `roda serve` está no ar? a chave é a mesma dos dois lados? `python -m roda` mostra a configuração lida |
| `RodaError: ... unavailable` com `gpu_only=True` | não há GPU de verdade (só CPU e drivers por software) |
| Mais lento que sem o RODA | é esperado em matrizes pequenas e em operações leves pela rede; veja [`VIABILIDADE.md`](VIABILIDADE.md) |
