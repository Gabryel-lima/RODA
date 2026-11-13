# RODA

**English:** [`docs/en/README.md`](docs/en/README.md)

Runtime para coordenar aceleradores heterogêneos (de início AMD e NVIDIA) em tarefas de
computação e inferência, localmente e, mais tarde, por rede. O plano completo, com as fases, está
em [`plan.md`](plan.md).

> **Estado (2026-11-13):** as Fases 0 a 4 estão implementadas (inventário, API comum, backends CPU e
> **Vulkan**, medição com estatística, runtime que distribui tarefas independentes e **rede**: um
> `roda serve` empresta as GPUs de uma máquina para outra), mais uma ponte para NumPy, PyTorch e Keras.
> **Testado em hardware** (uma combinação de cada; a linha exata está em
> [`docs/hardware-matrix.md`](docs/hardware-matrix.md)): AMD RX 5700 pelo RADV e NVIDIA RTX 4050 pelo
> driver proprietário, as duas pelo Vulkan, e a RX 5700 emprestada ao notebook por **cabo direto** de 1 Gb/s.
> **Não testado:** Wi-Fi, cabo via roteador, Windows, macOS, e os backends CUDA, HIP e OpenCL (não existem).
> **Desempenho:** o resultado confere, mas dividir uma multiplicação de matrizes entre as placas ainda perde
> para a CPU com BLAS nas medições feitas ([`docs/VIABILIDADE.md`](docs/VIABILIDADE.md)). O que falta está em
> [`docs/PENDENCIAS.md`](docs/PENDENCIAS.md).

## O que funciona hoje

| Peça | Onde | Estado |
|---|---|---|
| Inventário da máquina (Fase 0), só leitura e higienizado | `tools/inventory.sh` | testado no container |
| Erros padronizados, log, estatística (`summarize`) | `include/roda/status.hpp`, `log.hpp`, `stats.hpp` | testado |
| Dispositivo e buffer: escrever, ler, copiar, preencher, saxpy, orçamento, relógio próprio | `include/roda/device.hpp` | testado |
| Registro de capacidades (fp16/fp64/int8, limites, memória livre, motivo de indisponível) | `include/roda/registry.hpp` | testado |
| Backend `cpu` (referência, oráculo dos testes) | `backends/cpu/` | testado |
| Backend `vulkan` (loader na hora, staging, janelas, timestamps; saxpy, `reduce_sum`, `gemm` em float32, fp16 e bf16) | `backends/vulkan/` | testado no lavapipe, na RX 5700 (RADV) e na RTX 4050 (NVIDIA); veja a matriz |
| Transferência entre dispositivos | `include/roda/transfer.hpp` | testado |
| Runtime: tarefas independentes, fila compartilhada, falhas definidas | `include/roda/runtime.hpp` | testado (inclusive com falhas injetadas) |
| Rede: `roda serve` + backend `remote` (chave, HMAC, limites) | `include/roda/remote.hpp` | testado em loopback e por cabo direto de 1 Gb/s |
| Ponte de ML: API em C, módulo Python `roda`, adaptadores PyTorch e Keras | `include/roda/roda_c.h`, `python/roda/` | testado (só inferência; veja abaixo) |
| CLI `roda info / selftest / bench / spread / split / stability / serve / keygen` | `src/cli/` | testado |

## Usar de dentro do PyTorch, do TensorFlow ou do NumPy

O RODA também é uma biblioteca instalável: pacote Python **`roda-gpu`** (módulo `roda`) e API em C com
`find_package(roda)`. Uma multiplicação de matrizes é cortada em blocos, e cada GPU, desta máquina ou de outra pela rede,
calcula uma parte. Uma placa sem suporte no framework (a RX 5700 não tem ROCm) participa pelo Vulkan.
**Guia de uso num projeto: [`docs/USO.md`](docs/USO.md).**

```sh
pip install "roda-gpu @ git+ssh://git@github.com/Gabryel-lima/RODA.git"
python -m roda                                     # biblioteca, configuração e dispositivos
```

```python
import roda, roda.torch as rt
ctx = roda.Context()                               # servidores e chave de ~/.config/roda/config.toml ou RODA_REMOTES
rt.offload_linears(modelo, ctx, gpu_only=True)     # as nn.Linear do modelo passam a rodar nas placas
y = modelo(x)
print(ctx.last_shares)                             # quantas linhas cada placa calculou
```

Estado honesto: só inferência e só multiplicação de matrizes; o resultado confere com os frameworks, mas **ainda é mais
lento que a CPU** nas medições feitas ([H-012](docs/HISTORICO.md#h-012)). `make ml-demo REMOTE=<IP>:7700` repete o
experimento; `make ml-test` roda os testes. Detalhes em [docs/FERRAMENTAS.md](docs/FERRAMENTAS.md) e na decisão D-021.

## Começo rápido

Precisa de CMake ≥ 3.20, um compilador C++20 com `<format>` (**GCC 13+**, que o Ubuntu 24.04 traz;
Clang 18 testado) e, para o backend Vulkan, só os **cabeçalhos**
do Vulkan (`libvulkan-dev` no Debian/Ubuntu). O loader (`libvulkan.so.1`) e o driver são usados
se existirem; sem eles, o backend aparece como `unavailable`, com o motivo.

`make preflight` confere tudo isso (só leitura) e imprime o comando de instalação que falta.

```sh
make preflight       # o que falta nesta máquina (não instala nada)
make                 # compila (Release) em build/
make test            # testes; "pulado" = o hardware do teste não existe aqui
make info            # backends e dispositivos desta máquina
make selftest        # SAXPY em cada dispositivo, comparado com a CPU
make bench           # envio, cálculo e retorno medidos separados, com estatística
make spread          # tarefas independentes: cada dispositivo sozinho x todos juntos
make spread KERNEL=gemm DIM=256   # o mesmo com multiplicação de matrizes (limitada por cálculo)
make split           # UMA tarefa cortada entre os dispositivos x inteira em cada um
make stability SECONDS_RUN=600    # laço longo: erros, queda de vazão, temperatura e clock
make experiment LABEL=desktop-rx5700   # etapa 0 e cargas do plano de experimento (D-011), em experiments/
make vk-validate     # conformidade Vulkan sob as validation layers (sai 77 se nada foi validado)
make report LABEL=desktop-rx5700      # UM arquivo: pré-requisitos, inventário, testes, selftest, bench
make bundle                           # empacota o código para levar num pendrive (dist/)
make inventory LABEL=desktop-rx5700   # Fase 0: só o inventário, em inventory/
make docs            # confere que cada documento principal tem a versão em inglês em dia
make help            # todos os alvos, por seção
```

Saída do `roda info` no container de desenvolvimento (sem GPU, com lavapipe):

```text
Backends:
  cpu      available    devices=1
  vulkan   available    devices=1

Devices:
  cpu:0      CPU reference (4 threads)
  vulkan:0   llvmpipe (LLVM 20.1.2, 256 bits)
             type=cpu (software) vendor=0x10005 device=0x0000
             driver=llvmpipe Mesa 25.2.8-0ubuntu0.24.04.4 (LLVM 20.1.2) api=1.4.318
```

## Ligar duas máquinas

O servidor (`roda serve`) só roda em **Linux**. Uma máquina com Windows pode dar boot por um pendrive com
Ubuntu ao vivo, sem instalar nada e sem tocar no disco ([D-010](docs/DECISOES.md)); foi assim que a RX 5700 foi testada.

1. **`make connect`** diz em que passo você está e qual é o próximo comando; o guia curto é
   [`docs/CONECTAR.md`](docs/CONECTAR.md).
2. O caminho que funcionou de ponta a ponta (cabo direto, uma linha digitada na outra máquina) está em
   [`docs/cabo-direto.md`](docs/cabo-direto.md); o pendrive, em [`docs/pendrive.md`](docs/pendrive.md).
3. As outras conexões (roteador, Wi-Fi, ensaio local), o firewall e o que fazer quando falha:
   [`docs/rede.md`](docs/rede.md). Em resumo: `make keygen`, copie o `roda.key`,
   `make serve LISTEN=<IP>:7700` numa máquina e `make selftest REMOTE=<IP>:7700` na outra.
4. Testou num hardware novo? `make report LABEL=<máquina>` gera um arquivo só (**revise** antes de publicar) e
   [`CONTRIBUTING.md`](CONTRIBUTING.md) diz como relatar. A matriz só recebe o que rodou de verdade.

## Documentos

Os documentos principais têm versão em inglês em [`docs/en/`](docs/en/README.md) ([D-030](docs/DECISOES.md); `make docs` confere
que estão em dia). Decisões, histórico, pendências e o plano ficam só em português.

- [`docs/USO.md`](docs/USO.md): **usar a biblioteca num projeto** (NumPy, PyTorch, Keras, C).
- [`docs/CONECTAR.md`](docs/CONECTAR.md), [`docs/cabo-direto.md`](docs/cabo-direto.md), [`docs/rede.md`](docs/rede.md) e
  [`docs/pendrive.md`](docs/pendrive.md): **ligar as duas máquinas**, do mais curto ao mais completo.
- [`docs/FERRAMENTAS.md`](docs/FERRAMENTAS.md): cada comando do Makefile e de `tools/`, com exemplo.
- [`docs/hardware-matrix.md`](docs/hardware-matrix.md): o que foi testado em qual hardware.
- [`docs/VIABILIDADE.md`](docs/VIABILIDADE.md): as medições e o parecer sobre quando dividir compensa.
- [`docs/architecture.md`](docs/architecture.md): módulos e contratos.
- [`docs/testing.md`](docs/testing.md): testes, o que cada um cobre e como ler "pulado".
- [`docs/recovery.md`](docs/recovery.md): segurança, reversão e falhas de GPU.
- [`plan.md`](plan.md): visão, fases e regras do projeto (documento vivo).
- [`docs/PENDENCIAS.md`](docs/PENDENCIAS.md) (o que falta), [`docs/HISTORICO.md`](docs/HISTORICO.md) (o que foi feito) e
  [`docs/DECISOES.md`](docs/DECISOES.md) (decisões técnicas e o porquê).
- [`CONTRIBUTING.md`](CONTRIBUTING.md), [`SECURITY.md`](SECURITY.md).

## Licença

MIT ([`LICENSE`](LICENSE)). As dependências em tempo de execução (loader e drivers do Vulkan)
não são distribuídas com o RODA.
