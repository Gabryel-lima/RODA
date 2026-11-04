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

### `make keygen` / `make serve` / `REMOTE=` — rede (Fase 4)

```sh
make keygen                                       # cria roda.key (0600, fora do git; não sobrescreve)
make serve                                        # 127.0.0.1:7700, até Ctrl+C
make serve LISTEN=0.0.0.0:7700                    # aceita de outras máquinas (avisa: sem cifragem)
tools/mk serve --max-connections 2 --max-payload-mib 16
make selftest REMOTE=192.168.0.10:7700            # usa também os dispositivos daquele servidor
build/roda --remote 127.0.0.1:7700 --key-file roda.key bench --device remote:1
```

O passo a passo completo (cabo via roteador, cabo direto, Wi-Fi, firewall, verificação e solução
de problemas) está em [`rede.md`](rede.md).

A chave tem de ser a mesma nos dois lados: copie o `roda.key` por um meio confiável (pendrive,
`scp`). Os dispositivos remotos aparecem como `remote:N` (o segundo `--remote` como `remote1:N`)
e entram em todo comando: `info`, `selftest`, `bench`, `spread`. Saída real, dois processos no
container (`bench --device remote:0 --elements 4194304 --repeat 10`, loopback):

```text
  upload       181.737 200.862 +- 37.174 (19%)    170.933    278.226            -  0.18 GB/s (host)
  compute        3.452    3.438 +- 0.259 (8%)      3.036      3.742            -  14.58 GB/s, 2.43 GFLOP/s (host)
  download     113.812  115.783 +- 9.480 (8%)    104.569    132.579            -  0.15 GB/s (host)
```

No loopback o limite é o HMAC-SHA256 em software (~231 MB/s por núcleo aqui); numa rede de 1 Gb/s
o limite esperado é a própria rede (~117 MB/s). O `spread` com os remotos mostrou a cauda de D-008:
`remote:0=1 tarefa (246 ms)`, locais terminando em ~125 ms, conjunto 0,70× do melhor sozinho.

**Segurança:** autenticado e com integridade, **sem sigilo** (D-009). Use em rede de casa ou cabo
direto; para atravessar a internet, ponha dentro de SSH (`ssh -L 7700:127.0.0.1:7700 maquina`) ou
WireGuard.

### `make preflight` — o que falta nesta máquina (só leitura)

```sh
make preflight
sh tools/preflight.sh --help
```

Confere, **sem instalar nada**, se a máquina compila e usa a GPU. O que impede compilar sai como
`FALTA` (make, cmake ≥ 3.20, compilador que compile `<format>`, cabeçalhos do Vulkan ≥ 1.2); o que
só deixa algo de fora sai como `AVISO` (loader, driver de GPU real, `/dev/dri/renderD*`, memória
livre < 2 GiB). O compilador e os cabeçalhos são testados **compilando um arquivo de teste**, não
comparando versão (o GCC 12 traz C++20 mas não `<format>`). Se algo falta, imprime a linha de
instalação (`apt`, `dnf` ou `pacman`) para você rodar; ele não a executa. Sai com 0 sem `FALTA`,
1 com `FALTA`, 2 se a opção for inválida. Saída real, no container de desenvolvimento (sem GPU):

```text
Sistema
  OK     Ubuntu 24.04.5 LTS (kernel 6.18.44-fc-v230)
  OK     memória livre: 15597 MiB
Para compilar
  OK     make
  OK     cmake 3.28.3
  OK     g++ compila C++20 com <format> (g++ 13.3.0)
  OK     cabeçalhos do Vulkan >= 1.2
  OK     git
Para usar a GPU
  OK     loader do Vulkan (libvulkan.so.1)
  OK     drivers Vulkan instalados: asahi_icd gfxstream_vk_icd intel_hasvk_icd intel_icd nouveau_icd radeon_icd virtio_icd
  AVISO  sem /dev/dri/renderD*: o driver da GPU não carregou (veja 'lspci -nnk' e as mensagens do kernel)
  AVISO  lspci ausente (pacote pciutils): não dá para listar as GPUs pelo PCI

pronto para compilar (2 aviso(s)).
```

Limites: não sabe instalar o driver proprietário da NVIDIA (avisa que é do sistema); os nomes de
pacote de `dnf` e `pacman` vieram da documentação, só o de `apt` foi usado de verdade.

### `make bundle` — levar o código num pendrive

```sh
make bundle                          # dist/roda-<commit>[-dirty].tar.gz + .sha256
sh tools/bundle.sh --out /media/pendrive
```

Empacota o estado **atual** da pasta (inclusive o que você mudou e não commitou, e o nome termina
em `-dirty` quando é o caso), sem `build/`, `.git`, `inventory/`, `dist/` nem chaves (`*.key`).
Assim a outra máquina não precisa de git nem de conta do GitHub. Saída real:

```text
pacote: /tmp/claude-0/b2/roda-57fb91a-dirty.tar.gz (78 arquivos, 160K)
soma:   /tmp/claude-0/b2/roda-57fb91a-dirty.tar.gz.sha256
```

Na outra máquina: `tar xzf roda-*.tar.gz && cd roda && make preflight && make`.

### `make report` — um arquivo com tudo

```sh
make report LABEL=desktop-rx5700                    # inventory/<data>-desktop-rx5700-relatorio.md
make report LABEL=teste ARGS=--quick                # segundos; pula os testes (os números do bench não valem)
make report LABEL=desktop-rx5700 BENCH_REPEAT=30    # bench com 30 rodadas medidas
sh tools/report.sh --help
```

Roda em sequência o `preflight`, `roda --version`, `roda info`, o inventário, o `ctest` (onde
`Skipped` significa hardware ausente, não erro), o `roda selftest` e o `roda bench`, e grava
**um** arquivo, passado pelo `sanitize.sh` (host, usuário, IPs, MAC, UUID e serial). Cada etapa
tem prazo (`RODA_REPORT_TIMEOUT`, padrão 300 s) e uma etapa que falha não interrompe as outras: a
falha aparece no arquivo, com o código de saída. É pensado para a sessão do pendrive
([`pendrive.md`](pendrive.md)): rode, copie o arquivo para fora antes de desligar e traga o
conteúdo. **Revise antes de publicar**: a higienização é uma rede de proteção, não uma garantia.
No container, a versão `--quick` gera ~320 linhas em ~2 s. Limite: não roda `make vk-validate`
(precisa do pacote `vulkan-validationlayers`) nem o `spread` (precisa de duas GPUs ou da rede).

### `make reverse` — REA e Craft Anything, opcionais (D-012)

```sh
make reverse                       # check: só leitura; diz o que falta e imprime o que instalar
tools/mk reverse install           # instala SÓ o REA, em tools/reverse/.local/ (pede confirmação)
tools/mk reverse install --yes     # idem, sem perguntar
RODA_REVERSE_LOCAL=/outra/pasta make reverse    # outra pasta para a instalação local do REA
```

Nada do build, do `make check` nem da CLI `roda` depende disto. As versões fixadas estão em
`tools/reverse/reverse.conf` (Node aceito pelo REA, REA 6.8.0, Ghidra, Craft Anything).
Estrutura herdada do `reverse/` do TurboTraffic-IV, **adaptada às regras daqui**: sem `sudo`, sem
`npm --global`, e o script **nunca** roda `rea setup` (ele edita a configuração do seu agente: o
script imprime o comando com `--dry-run` para você decidir) nem instala Ghidra, JDK ou Craft Anything
(imprime os comandos). Saída real no container (Node 22.23.4, JDK 21, REA ainda não instalado; sai 1):

```text
REA (rea-agents 6.8.0)
  OK     Node.js 22.23.4
  FALTA  REA não instalado
         Para instalar (pasta do projeto, sem sudo): make reverse install
         ou à mão: npm install --prefix '/home/user/RODA/tools/reverse/.local' --no-audit --no-fund rea-agents@6.8.0
Ghidra (opcional; o REA o usa para binários nativos)
  OK     JDK 21
  AVISO  Ghidra ausente. Comandos (você roda; nada é instalado no sistema):
         curl -fLO https://github.com/NationalSecurityAgency/ghidra/releases/download/Ghidra_12.1.4_build/ghidra_12.1.4_PUBLIC_20260921.zip
         echo 'ddac49f903da9d5bac833e5cc79395098b9c33cfd3279be5f31bd00387d2d4db  ghidra_12.1.4_PUBLIC_20260921.zip' | sha256sum -c -   # hash NÃO conferido aqui (D-012)
         unzip ghidra_12.1.4_PUBLIC_20260921.zip -d $HOME/tools   # depois: export GHIDRA_INSTALL_DIR=$HOME/tools/ghidra_12.1.4_PUBLIC
Craft Anything (opcional, alfa; nunca instalado por este script)
  AVISO  craft-anything-cli ausente. Releases: https://github.com/storytold/craft-anything/releases/latest (confira o SHA256SUMS.txt da release)
         Ou compile (Rust >= 1.97): git clone https://github.com/storytold/craft-anything && cargo install --path craft-anything/apps/craft-anything-cli

Uso responsável: só em software que você possui ou tem autorização para examinar. Isto NÃO autoriza
analisar o driver proprietário da NVIDIA (veja D-012 e a licença dele).
Resultado: 1 item(ns) FALTA: o REA ainda não pode rodar. Nada foi instalado.
```

Limites: o `check` não **executa** o REA nem o Craft Anything (só procura o arquivo e, para o REA local,
lê a versão do `package.json`); a instalação real e o `rea setup` ainda não foram rodados (testes com um
`npm` falso, `tests/tools_test.sh reverse_*`). Instalar o REA baixa e roda código de terceiros. O que o
REA pode ou não entender dos binários do projeto está por testar. O driver proprietário da NVIDIA não é
alvo autorizado por esta decisão (D-012).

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

## Variáveis do Makefile para rede

| Variável | Padrão | Efeito |
|---|---|---|
| `REMOTE` | vazio | `host:porta` de um `roda serve`; info/selftest/bench/spread passam a usá-lo |
| `KEY` | `roda.key` | arquivo da chave (keygen, serve e REMOTE) |
| `LISTEN` | `127.0.0.1:7700` | endereço do `make serve` |

## Variáveis de ambiente do `roda`

| Variável | Efeito |
|---|---|
| `RODA_LOG` | `error`, `warn` (padrão), `info`, `debug` |
| `RODA_VULKAN_LIBRARY` | caminho do loader (padrão `libvulkan.so.1`) |
| `RODA_VULKAN_FORCE_STAGING=1` | nunca mapeia buffers Vulkan; toda cópia passa por staging |
| `RODA_VULKAN_WINDOW_BYTES=N` | janela menor do kernel (só diminui); para testar a divisão de buffers grandes |
