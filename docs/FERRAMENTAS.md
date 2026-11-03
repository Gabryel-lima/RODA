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
| `roda --version` | versão, commit do git (com `-dirty` se havia mudança), compilador e tipo da build |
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

### `make bench` — medição com estatística

```sh
make bench                                        # todos os dispositivos, 4 Mi floats, 3 + 20 rodadas
make bench DEVICE=vulkan:0 ELEMENTS=1000000 REPEAT=10
tools/mk bench --json > bench-desktop.json        # para guardar e comparar
```

Cada rodada mede três fases separadas: **upload** (x e y para o dispositivo), **compute**
(saxpy) e **download** (y de volta). Cada fase sai com mediana, média ± desvio (e o coeficiente
de variação), mínimo e máximo do tempo no host e, se o dispositivo tem relógio próprio, a mediana
medida nele. A taxa do compute usa o relógio do dispositivo quando existe (tira o custo de submeter
e esperar); a de upload/download usa sempre o host, de ponta a ponta. As rodadas de aquecimento
(`WARMUP`, padrão 3) são descartadas e o resultado da última é conferido (`check: PASS`).
O JSON leva versão, commit (com `dirty`), tipo da build, data, tamanho e repetições.

Saída real (lavapipe, container, `--elements 1000000 --repeat 10`):

```text
vulkan:0  llvmpipe (LLVM 20.1.2, 256 bits)  [llvmpipe Mesa 25.2.8-0ubuntu0.24.04.4 (LLVM 20.1.2)]
  phase       host med   host mean +- sd (cv)   host min   host max   device med  rate
  upload         1.453   1.458 +- 0.145 (10%)      1.170      1.642            -  5.51 GB/s (host)
  compute        2.982   2.906 +- 0.819 (28%)      1.576      4.040        2.163  5.55 GB/s, 0.92 GFLOP/s (device)
  download       0.707   0.721 +- 0.162 (22%)      0.558      1.130            -  5.66 GB/s (host)
  check: PASS (max_rel_error=0, mismatches=0)
```

Limites: um kernel só (SAXPY, limitado por memória, não por cálculo); o tempo do host inclui o
`memcpy` do `std::vector`; num driver por software o "dispositivo" é a própria CPU, então esses
números não dizem nada sobre uma GPU.

### `make spread` — tarefas independentes distribuídas (Fase 3)

```sh
make spread                                     # 32 tarefas de 1 Mi floats, 3 rodadas por caso
make spread TASKS=64 ELEMENTS=4000000
tools/mk spread --gpu-only --repeat 5           # sem cpu:0 nem driver por software
tools/mk spread --json > spread-desktop.json
```

Roda as mesmas T tarefas (enviar, saxpy, trazer, conferir) em cada dispositivo sozinho e depois em
todos pela fila compartilhada do runtime; compara com o **melhor** sozinho. Saída real no container
(`--tasks 64 --elements 4000000 --repeat 5`):

```text
  cpu:0          1805.3 +-   623.7 ms      35.5 tasks/s
  vulkan:0       2586.3 +-    75.0 ms      24.7 tasks/s
  all            1070.7 +-    27.9 ms      59.8 tasks/s

  split of 'all' (last run):  cpu:0=38 (busy 1075 ms)  vulkan:0=26 (busy 1090 ms)
  'all' vs best single (cpu:0): 1.69x
```

**Como ler (e como não ler):** aqui os dois "dispositivos" são a mesma CPU de 4 núcleos, então o
ganho vem de usar mais núcleos, não de duas placas. Além disso, a conferência de cada tarefa é
trabalho de host e roda em paralelo nas threads do caso "all", o que também entra no ganho. Na
máquina com RX 5700 + RTX 4050 (Ethernet ou não), o número que interessa é o `--gpu-only`, e ele
pode sair menor que 1: se o barramento domina, duas placas disputam a mesma RAM e o mesmo
processador. Uma rodada só já mostrou 1,77× e outra 2,38× no mesmo container: use `--repeat`.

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
| `make tsan` | ThreadSanitizer no runtime, no núcleo e na CLI (sem Vulkan), em `build-tsan/` |
| `make vk-validate` | conformidade Vulkan sob as validation layers, com e sem staging (`tools/vk-validate.sh`) |

`make vk-validate` precisa do pacote `vulkan-validationlayers`; sem ele, avisa e sai com 1.

## Variáveis de ambiente do `roda`

| Variável | Efeito |
|---|---|
| `RODA_LOG` | `error`, `warn` (padrão), `info`, `debug` |
| `RODA_VULKAN_LIBRARY` | caminho do loader (padrão `libvulkan.so.1`) |
| `RODA_VULKAN_FORCE_STAGING=1` | nunca mapeia buffers Vulkan; toda cópia passa por staging |
| `RODA_VULKAN_WINDOW_BYTES=N` | janela menor do kernel (só diminui); para testar a divisão de buffers grandes |
