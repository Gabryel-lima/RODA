# RODA

Runtime para coordenar aceleradores heterogêneos (de início AMD e NVIDIA) em tarefas de
computação e inferência, localmente e, mais tarde, por rede. O plano completo, com as fases, está
em [`plan.md`](plan.md).

> **Estado (2026-11-03):** as Fases 0 a 4 têm o que dá para fazer sem as máquinas do dono:
> inventário, API comum, backends CPU e **Vulkan**, medição com estatística, runtime que distribui
> tarefas independentes e **rede** (um `roda serve` empresta as GPUs de uma máquina para outra).
> **Nenhuma GPU física foi testada ainda**: o Vulkan só rodou no lavapipe (driver por software) e a
> rede só por loopback (veja [`docs/hardware-matrix.md`](docs/hardware-matrix.md)). O próximo passo
> é rodar tudo no desktop (RX 5700) e no notebook (RTX 4050): a lista está no topo de
> [`docs/PENDENCIAS.md`](docs/PENDENCIAS.md).

## O que funciona hoje

| Peça | Onde | Estado |
|---|---|---|
| Inventário da máquina (Fase 0), só leitura e higienizado | `tools/inventory.sh` | testado no container |
| Erros padronizados, log, estatística (`summarize`) | `include/roda/status.hpp`, `log.hpp`, `stats.hpp` | testado |
| Dispositivo e buffer: escrever, ler, copiar, preencher, saxpy, orçamento, relógio próprio | `include/roda/device.hpp` | testado |
| Registro de capacidades (fp16/fp64/int8, limites, memória livre, motivo de indisponível) | `include/roda/registry.hpp` | testado |
| Backend `cpu` (referência, oráculo dos testes) | `backends/cpu/` | testado |
| Backend `vulkan` (loader na hora, staging, janelas, timestamps) | `backends/vulkan/` | testado só no lavapipe |
| Transferência entre dispositivos | `include/roda/transfer.hpp` | testado |
| Runtime: tarefas independentes, fila compartilhada, falhas definidas | `include/roda/runtime.hpp` | testado (inclusive com falhas injetadas) |
| Rede: `roda serve` + backend `remote` (chave, HMAC, limites) | `include/roda/remote.hpp` | testado só em loopback |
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

## Próximo passo na sua máquina

**O desktop (RX 5700) só tem Windows, e o RODA roda em Linux.** Decisão ([D-010](docs/DECISOES.md)):
dar boot por um pendrive com Ubuntu 24.04 ao vivo, sem instalar nada e sem tocar no Windows. O
passo a passo, com a lista do que levar e o que fazer se algo falhar, está em
**[`docs/pendrive.md`](docs/pendrive.md)**.

1. No notebook: `make bundle` e `make keygen`; leve o pacote e a chave no pendrive (o guia explica).
2. No desktop ao vivo: `make preflight`, instalar o que faltar, `make`, e
   `make report LABEL=desktop-rx5700`; salve o arquivo gerado no pendrive e me traga. No
   notebook, o mesmo com `LABEL=notebook-rtx4050`. **Revise** o arquivo antes de publicar.
   O relatório já inclui `make test`, `make selftest` e `make bench`. Se a RX 5700 aparecer como
   `vulkan:N` e o `selftest` disser `PASS`, a Fase 1 (passo 3, "teste mínimo de computação")
   está provada nela.
3. `make spread ARGS=--gpu-only` (precisa das duas GPUs na mesma máquina ou da rede): se
   distribuir compensa.
4. Rede: **siga o guia [`docs/rede.md`](docs/rede.md)** (cabo via roteador, cabo direto, Wi-Fi,
   ensaio local, firewall, verificação em degraus e o que fazer quando falha). Em resumo:
   `make keygen`, copie o `roda.key`, `make serve LISTEN=<IP>:7700` no desktop e
   `make selftest REMOTE=<IP>:7700` no notebook.
5. Atualize `docs/hardware-matrix.md` com os resultados (a linha diz o que preencher).

## Documentos

- [`plan.md`](plan.md): visão, fases e regras do projeto (documento vivo).
- [`docs/PENDENCIAS.md`](docs/PENDENCIAS.md) (o que falta) e [`docs/HISTORICO.md`](docs/HISTORICO.md) (o que foi feito).
- [`docs/DECISOES.md`](docs/DECISOES.md): decisões técnicas e o porquê.
- [`docs/pendrive.md`](docs/pendrive.md): **desktop com Windows**: Ubuntu ao vivo pelo pendrive, passo a passo.
- [`docs/rede.md`](docs/rede.md): **como ligar as duas máquinas** (cabo, cabo direto, Wi-Fi), passo a passo.
- [`docs/architecture.md`](docs/architecture.md): módulos e contratos.
- [`docs/hardware-matrix.md`](docs/hardware-matrix.md): o que foi testado em qual hardware.
- [`docs/testing.md`](docs/testing.md): testes, o que cada um cobre e como ler "pulado".
- [`docs/recovery.md`](docs/recovery.md): segurança, reversão e falhas de GPU.
- [`docs/FERRAMENTAS.md`](docs/FERRAMENTAS.md): cada comando do Makefile e de `tools/`, com exemplo.
- [`CONTRIBUTING.md`](CONTRIBUTING.md), [`SECURITY.md`](SECURITY.md).

## Licença

MIT ([`LICENSE`](LICENSE)). As dependências em tempo de execução (loader e drivers do Vulkan)
não são distribuídas com o RODA.
