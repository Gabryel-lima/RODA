# RODA

Runtime para coordenar aceleradores heterogêneos (de início AMD e NVIDIA) em tarefas de
computação e inferência, localmente e, mais tarde, por rede. O plano completo, com as fases, está
em [`plan.md`](plan.md).

> **Estado (2026-11-03):** fundação do projeto. Há uma API comum de dispositivo e buffer, um
> backend de referência na CPU e um backend **Vulkan** que descobre os dispositivos e roda um
> kernel de computação (SAXPY) conferido contra a CPU. **Nenhuma GPU física foi testada ainda**:
> o Vulkan só foi exercitado no driver por software lavapipe (veja
> [`docs/hardware-matrix.md`](docs/hardware-matrix.md)). O primeiro marco é provar a execução na
> RX 5700 com `make selftest`.

## O que funciona hoje

| Peça | Onde | Estado |
|---|---|---|
| Inventário da máquina (Fase 0), só leitura e higienizado | `tools/inventory.sh` | testado no container de CI |
| Erros padronizados (`Status`, `Result`), log | `include/roda/status.hpp`, `log.hpp` | testado |
| Contrato de dispositivo e buffer, orçamento de memória | `include/roda/device.hpp` | testado |
| Registro de capacidades (backends, dispositivos, motivo de indisponível) | `include/roda/registry.hpp` | testado |
| Backend `cpu` (referência, oráculo dos testes) | `backends/cpu/` | testado |
| Backend `vulkan` (loader carregado na hora, SAXPY, staging) | `backends/vulkan/` | testado só no lavapipe |
| CLI `roda info` / `roda selftest` | `src/cli/main.cpp` | testado |

## Começo rápido

Precisa de CMake ≥ 3.20, GCC ≥ 12 ou Clang ≥ 16 e, para o backend Vulkan, só os **cabeçalhos**
do Vulkan (`libvulkan-dev` no Debian/Ubuntu). O loader (`libvulkan.so.1`) e o driver são usados
se existirem; sem eles, o backend aparece como `unavailable`, com o motivo.

```sh
make                 # compila (Release) em build/
make test            # testes; "pulado" = o hardware do teste não existe aqui
make info            # backends e dispositivos desta máquina
make selftest        # SAXPY em cada dispositivo, comparado com a CPU
make inventory LABEL=desktop-rx5700   # Fase 0: inventário em inventory/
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

1. `make inventory LABEL=desktop-rx5700` no desktop e `LABEL=notebook-rtx4050` no notebook.
   Nada é instalado nem alterado. **Revise** o arquivo (está em `inventory/`, fora do git) antes
   de publicar em `docs/inventory/`.
2. `make test` e `make selftest` em cada máquina. Se a RX 5700 aparecer como `vulkan:N` e o
   selftest disser `PASS`, a Fase 1 (passo 3, "teste mínimo de computação") está provada nela.
3. Atualize `docs/hardware-matrix.md` com o resultado (a linha diz o que preencher).

## Documentos

- [`plan.md`](plan.md): visão, fases e regras do projeto (documento vivo).
- [`docs/PENDENCIAS.md`](docs/PENDENCIAS.md) (o que falta) e [`docs/HISTORICO.md`](docs/HISTORICO.md) (o que foi feito).
- [`docs/DECISOES.md`](docs/DECISOES.md): decisões técnicas e o porquê.
- [`docs/architecture.md`](docs/architecture.md): módulos e contratos.
- [`docs/hardware-matrix.md`](docs/hardware-matrix.md): o que foi testado em qual hardware.
- [`docs/testing.md`](docs/testing.md): testes, o que cada um cobre e como ler "pulado".
- [`docs/recovery.md`](docs/recovery.md): segurança, reversão e falhas de GPU.
- [`docs/FERRAMENTAS.md`](docs/FERRAMENTAS.md): cada comando do Makefile e de `tools/`, com exemplo.
- [`CONTRIBUTING.md`](CONTRIBUTING.md), [`SECURITY.md`](SECURITY.md).

## Licença

MIT ([`LICENSE`](LICENSE)). As dependências em tempo de execução (loader e drivers do Vulkan)
não são distribuídas com o RODA.
