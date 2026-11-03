# Ferramentas: cada comando do projeto

`make help` lista tudo. Os exemplos abaixo foram rodados de verdade em 2026-11-03 no container
de desenvolvimento (Ubuntu 24.04, sem GPU, Vulkan pelo lavapipe).

**Opção depois do alvo.** O GNU make recusa `make info --json` antes de ler o Makefile. Três
jeitos que funcionam: `make info ARGS=--json`, `make info -- --json`, ou `tools/mk info --json`
(o `tools/mk` põe o `--` sozinho). Para digitar sempre `make ...`, ponha no `~/.bashrc`/`~/.zshrc`:
`make() { sh "$HOME/<caminho>/RODA/tools/mk" "$@"; }`.

## Construir

| Comando | O que faz |
|---|---|
| `make` / `make build` | configura (CMake) e compila em `build/` (Release) |
| `make configure CMAKE_ARGS=-DRODA_WITH_VULKAN=OFF` | só configura; `RODA_WITH_VULKAN` = `AUTO`/`ON`/`OFF` |
| `make debug` | Debug com ASan/UBSan em `build-debug/` |
| `make shaders` | regera `backends/vulkan/saxpy.spv.inc` com o `glslangValidator` |
| `make clean` | apaga `build/`, `build-check/`, `build-debug/` |

Equivalente manual: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j`.

## Usar

### `make info` — o que existe nesta máquina

```sh
make info                 # texto
tools/mk info --json      # JSON (para scripts)
```

Mostra cada backend (`available`, `unavailable` + motivo, `not_built`) e cada dispositivo (id,
nome, tipo, fabricante PCI, driver, versão da API, memória, orçamento). Binário: `build/roda info`.

### `make selftest` — prova de computação

```sh
make selftest                                   # todos os dispositivos
make selftest DEVICE=vulkan:0 ELEMENTS=5000     # um só, 5000 floats
```

Saída real:

```text
saxpy, n=5000, a=2.5, tolerance=1e-06 (relative)
  PASS cpu:0      CPU reference (4 threads): 0.194 ms, max_rel_error=0, mismatches=0
  PASS vulkan:0   llvmpipe (LLVM 20.1.2, 256 bits): 4.444 ms, max_rel_error=0, mismatches=0
```

Sai com 0 se todos passaram, 1 se algum falhou. O tempo inclui alocação, cópias e cálculo; é um
número de sanidade, **não** benchmark (sem aquecimento nem repetição).

### `make inventory` — Fase 0, só leitura

```sh
make inventory LABEL=desktop-rx5700            # grava inventory/<data>-desktop-rx5700.md
tools/mk inventory --label teste --stdout      # imprime em vez de gravar
sh tools/inventory.sh --help                   # todas as opções
```

Coleta sistema, kernel, CPU, RAM, disco, `lspci`, módulos, nós de `/dev/dri`/`/dev/kfd`,
`vulkaninfo --summary`, `clinfo`, ROCm, `nvidia-smi`, `nvcc`, avisos de GPU do `journalctl -k`,
versões dos pacotes de driver/runtime e o `roda info`. Comando ausente vira "(não instalado)".
Cada comando tem prazo (`RODA_INVENTORY_TIMEOUT`, padrão 20 s). Limites: não lê `dmesg` (pede
root em muitas distros) e não sabe ler gerenciadores além de dpkg, rpm e pacman.

### `make sanitize-help` — o filtro de dados pessoais

```sh
sh tools/sanitize.sh < bruto.txt > limpo.txt
```

Troca host, usuário, `$HOME`, MAC, IPv4, IPv6, UUID e números de série por marcadores. Rede de
proteção: revise antes de publicar ([`testing.md`](testing.md#inventário-revisar-antes-de-publicar)).

## Testes e conferência

| Comando | O que faz |
|---|---|
| `make test` / `make test TEST='conformance\|cli'` | CTest; pulado = hardware ausente |
| `make test-help` | lista os testes sem rodar |
| `make check` | GCC Release + Clang Debug + sem Vulkan, todos com `-Werror` e testes (~1 min) |
| `make vk-validate` | conformidade Vulkan sob as validation layers, com e sem staging (`tools/vk-validate.sh`) |

`make vk-validate` precisa do pacote `vulkan-validationlayers`; sem ele, avisa e sai com 1.

## Variáveis de ambiente do `roda`

| Variável | Efeito |
|---|---|
| `RODA_LOG` | `error`, `warn` (padrão), `info`, `debug` |
| `RODA_VULKAN_LIBRARY` | caminho do loader (padrão `libvulkan.so.1`) |
| `RODA_VULKAN_FORCE_STAGING=1` | nunca mapeia buffers Vulkan; toda cópia passa por staging |
| `RODA_VULKAN_WINDOW_BYTES=N` | janela menor do kernel (só diminui); para testar a divisão de buffers grandes |
