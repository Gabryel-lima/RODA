# Ferramentas: cada comando do projeto

**English:** [`en/FERRAMENTAS.md`](en/FERRAMENTAS.md)

`make help` lista tudo. Os exemplos abaixo foram rodados de verdade: os primeiros em 2026-11-03 no container
de desenvolvimento (Ubuntu 24.04, sem GPU, Vulkan pelo lavapipe), os mais novos no notebook e no desktop; cada
saída diz onde e quando. O `roda` imprime em inglês; os scripts de `tools/` ainda imprimem em português.

**Opção depois do alvo.** O GNU make recusa `make info --json` antes de ler o Makefile. Três
jeitos que funcionam: `make info ARGS=--json`, `make info -- --json`, ou `tools/mk info --json`
(o `tools/mk` põe o `--` sozinho). Para digitar sempre `make ...`, ponha no `~/.bashrc`/`~/.zshrc`:
`make() { sh "$HOME/<caminho>/RODA/tools/mk" "$@"; }`.

**Quando falta um programa (D-041).** Os alvos que chamam um programa direto (`cmake`, `ctest`, `glslangValidator`, `python3` e
o `pip` dele, `g++`, `clang++`) conferem antes de rodar e dizem o passo anterior no mesmo formato dos scripts
(`FALTA <o quê>: antes, <comando> (<por quê>)`), em vez do "No such file" cru do shell; o `tools/mk` faz o mesmo sem o `make`.
Quando o passo anterior é instalar um pacote, o comando vem escrito e **você** o roda (o projeto não usa `sudo`). O `make test-help`
sem build diz `antes, make`. Exemplo rodado em 2026-11-17 no container, com um PATH que só tinha o `make` e o básico:

```text
$ make configure
FALTA  cmake: antes, make preflight (diz o que instalar; o CMake configura e compila o projeto)
make: *** [Makefile:141: configure] Error 1
```

## Construir

| Comando | O que faz |
|---|---|
| `make` / `make build` | configura (CMake) e compila em `build/` (Release) |
| `make configure CMAKE_ARGS=-DRODA_WITH_VULKAN=OFF` | só configura; `RODA_WITH_VULKAN` = `AUTO`/`ON`/`OFF` |
| `make debug` | Debug com ASan/UBSan em `build-debug/` |
| `roda --version` | versão, commit do git (com `-dirty` se havia mudança), compilador e tipo da build |
| `make shaders` | regera os `.spv.inc` do Vulkan (`saxpy`, `gemm`, `reduce`, `gemm_half`, `dense`) com o glslang fixado de `make glslang` se existir; senão com o `glslangValidator` ou, nas distribuições novas, o `glslang` do sistema (`GLSLANG=` troca) |
| `make glslang` | fixa o glslang 15.1.0 em `.tools/glslang/` (soma conferida antes de abrir o pacote, sem `sudo`): `ARGS=setup` baixa, `ARGS=status` só lê (D-058) |
| `make clean` | apaga `build/`, `build-check/`, `build-debug/` |
| `make wheel` | gera o pacote Python `roda-gpu` em `dist/` (`pip wheel`, compilando com `JOBS` processos; D-025) |
| `make install PREFIX=~/.local` | instala `libroda.so`, `roda/roda_c.h`, `find_package(roda)` e o programa `roda` em `PREFIX` |

**Pacote e instalação (D-025).** `pip install .` (ou `make wheel` e depois `pip install dist/roda_gpu-*.whl`) compila
o núcleo com CMake e põe a `libroda.so` dentro do pacote `roda`; o programa `roda` vai para a pasta de executáveis do
ambiente. Numa máquina de pouca RAM: `make wheel JOBS=2`. Saída real (2026-11-12, notebook com 8 GB):

```text
$ make wheel JOBS=2
Successfully built roda-gpu
$ unzip -l dist/roda_gpu-0.1.0.dev0-py3-none-linux_x86_64.whl   (resumo)
roda/__init__.py  roda/__main__.py  roda/checkpoint.py  roda/config.py  roda/libroda.so  roda/tf.py  roda/torch.py
roda_gpu-0.1.0.dev0.data/scripts/roda   roda_gpu-0.1.0.dev0.dist-info/licenses/LICENSE
```

O `python -m roda` (depois de instalado) mostra a biblioteca achada, a configuração em uso com a origem de cada valor e os
dispositivos; `--no-devices` não abre nada. O teste `install_consumer` instala com `cmake --install` numa pasta
temporária e compila um programa em C de fora que só conhece `find_package(roda)`. Guia completo: [`USO.md`](USO.md).

Equivalente manual: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j`.

## Usar

### `make info` — o que existe nesta máquina

```sh
make info                 # texto
tools/mk info --json      # JSON (para scripts)
```

Mostra cada backend (`available`, `unavailable` + motivo, `not_built`) e cada dispositivo (id,
nome, tipo, fabricante PCI, driver, versão da API, memória, orçamento). Binário: `build/roda info`.

**Energia (D-040, D-050).** Depois dos dispositivos, `info` mostra, **só lendo**, se cada placa está no desempenho máximo, e **mostra** (nunca executa) o comando que sobe e o que desfaz: AMD pelo `power_dpm_force_performance_level` (fato medido: `high` rendeu 2,6× o `auto`, H-042), Intel integrada pelo teto de
frequência do i915, NVIDIA pelo `nvidia-smi` (só afirma "fora do máximo" se o **limite de potência** está abaixo do máximo da placa; um clock baixo com a placa parada é normal e sai como `unknown`), o perfil do sistema pelo `powerprofilesctl` (Linux) e o plano de energia pelo `powercfg` (Windows, pelo GUID).
Cada linha diz a **base** da conclusão. Nada disso foi **conferido nas fontes** (a rede deste ambiente não alcançou a documentação da NVIDIA nem da Microsoft: nomes de opções e GUIDs vêm da memória) nem **medido** em NVIDIA, Intel ou Windows; só a AMD tem medida. `RODA_SYSFS_ROOT=DIR` lê só uma árvore falsa e não roda programa nenhum.
No `--json` o mesmo vem em `"power"`. Exemplo rodado em 2026-11-16 com uma **árvore de sysfs falsa** (`RODA_SYSFS_ROOT`; o contêiner não tem GPU; o caminho foi trocado por `/FAKE-SYS`; as linhas são saída do programa):

```text
Power (read only; RODA never changes it: the commands below are for you to run, with the way back):
  card0 (AMD, amdgpu)
             state: power_dpm_force_performance_level = auto
             at maximum: no
             raise: echo high | sudo tee /FAKE-SYS/class/drm/card0/device/power_dpm_force_performance_level
             undo:  echo auto | sudo tee /FAKE-SYS/class/drm/card0/device/power_dpm_force_performance_level
             basis: fact: read from the sysfs; 'high' was measured to be 2.6x faster than 'auto' on an RX 5700 (H-042)
  card1 (AMD, amdgpu)
             state: power_dpm_force_performance_level = high
             at maximum: yes
             basis: fact: read from the sysfs; 'high' was measured to be 2.6x faster than 'auto' on an RX 5700 (H-042)
  card2 (Intel, i915)
```

### `make selftest` — prova de computação

```sh
make selftest                                   # todos os dispositivos
make selftest DEVICE=vulkan:0 ELEMENTS=5000     # um só, 5000 floats
```

Saída real:

```text
saxpy, n=5000, a=2.5, tolerance=1e-06 (relative)
  PASS cpu:0      13th Gen Intel(R) Core(TM) i5-13420H [x86_64, 8 cores, 12 threads]: 0.006 ms, max_rel_error=0, mismatches=0
  PASS vulkan:0   Intel(R) Graphics (RPL-P): 3.921 ms, max_rel_error=0, mismatches=0
  PASS vulkan:1   NVIDIA GeForce RTX 4050 Laptop GPU: 2.428 ms, max_rel_error=0, mismatches=0
  PASS vulkan:2   llvmpipe (LLVM 21.1.8, 256 bits): 1.307 ms, max_rel_error=0, mismatches=0
```

Desde [H-020](HISTORICO.md#h-020), cada linha vem seguida de `(o que é)`, a mesma descrição do `info` e do `bench`
(tipo, fabricante, API, driver); `split` e `serve` também. A saída acima é anterior a isso. Saída real de hoje, neste
container (sem GPU de verdade, só llvmpipe), com `make selftest ELEMENTS=1000`:

```text
  PASS vulkan:0   llvmpipe (LLVM 20.1.2, 256 bits): 1.561 ms, max_rel_error=0, mismatches=0
       (software GPU emulated on the CPU (shares the cores of cpu:0), used through Vulkan 1.4.318, driver: llvmpipe Mesa 25.2.8-0ubuntu0.24.04.4 (LLVM 20.1.2))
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

**GEMM** (`KERNEL=gemm`, `DIM=D`, padrão 256, de 1 a 1024; `ELEMENTS` não vale aqui): a mesma medição por fase com
`C = A x B` de matrizes D x D. **upload** envia A e B, **compute** multiplica, **download** traz C, e o resultado é
conferido contra uma referência em `double` no host. O compute imprime só GFLOP/s (2 D³ operações); GB/s não faz sentido
num GEMM (depende de reuso de cache), então não sai. É a medição de [H-013](HISTORICO.md#h-013), que antes só existia
em `examples/gemm_phases`. Um dispositivo sem GEMM falha com o motivo (`not_supported`) e o comando sai com 1.
Saída real (lavapipe, container, `make bench DEVICE=vulkan:0 KERNEL=gemm DIM=256 REPEAT=10`; software, **não** diz nada sobre GPU de verdade):

```text
bench gemm: 256x256x256 (0.2 MiB per matrix), warmup=3, repeat=10, ...
vulkan:0  llvmpipe (LLVM 20.1.2, 256 bits)
  phase       host med   host mean +- sd (cv)   host min   host max   device med  rate
  upload         0.059   0.069 +- 0.030 (44%)      0.055      0.154            -  8.90 GB/s (host)
  compute        6.802    6.630 +- 0.429 (6%)      5.735      7.001        6.506  5.16 GFLOP/s (device)
  download       0.035   0.034 +- 0.004 (13%)      0.028      0.041            -  7.56 GB/s (host)
  check: PASS (max_rel_error=0, mismatches=0)
```

Cada dispositivo termina com o **teto de sobreposição** (D-011, etapa 0.3): `min(cópia, computação) /
(cópia + computação)`, com cópia = upload + download e computação = o tempo usado na taxa do compute.
É um **limite superior** do que sobrepor cópia e computação poderia economizar, não uma medição:
ignora disputa pelo mesmo barramento e custos fixos, e mistura o relógio do dispositivo (compute) com o
do host (cópias) quando há relógio próprio. Saída real (`cpu:0`, container, `--elements 1000000
--repeat 5 --warmup 1`); no JSON é o campo `overlap_ceiling` (fração, 0 a 0,5):

```text
  check: PASS (max_rel_error=0, mismatches=0)
  overlap ceiling: 21.4% = min(copy, compute) / (copy + compute), an upper bound on what
  overlapping copy and compute could save; not a measurement
```

Limites: um kernel só (SAXPY, limitado por memória, não por cálculo); o tempo do host inclui o
`memcpy` do `std::vector`; num driver por software o "dispositivo" é a própria CPU, então esses
números não dizem nada sobre uma GPU. Na `cpu:0` o teto não diz nada sobre sobreposição real: copiar e
computar já disputam os mesmos núcleos e a mesma RAM.

### `make spread` — tarefas independentes distribuídas (Fase 3)

```sh
make spread                                     # 32 tarefas de 1 Mi floats, 3 rodadas por caso
make spread TASKS=64 ELEMENTS=4000000
make spread ITERS=32                            # 32 passadas do saxpy por tarefa: mais cálculo por byte movido
make spread KERNEL=gemm DIM=256                 # uma multiplicação de matrizes 256^3 por tarefa (limitada por cálculo)
make spread POLICY=cost                         # na cauda, o dispositivo lento deixa a tarefa para o rápido (D-014)
make spread POLICY=hedge                        # um dispositivo ocioso duplica a tarefa que outro ainda roda; vale o primeiro resultado (D-032)
tools/mk spread --gpu-only --repeat 5           # sem cpu:0 nem driver por software
tools/mk spread --json > spread-desktop.json
```

Roda as mesmas T tarefas (alocar, enviar, saxpy `--iters` vezes, trazer) em cada dispositivo sozinho e
depois em todos pela fila compartilhada do runtime; compara com o **melhor** sozinho. **A conferência
dos resultados roda depois da janela medida**, em lote, na thread chamadora, e o tempo dela sai à parte
(`verify_ms` no JSON; "check outside the timing" no texto). Antes disso a conferência ficava dentro da
tarefa e, no caso "all", corria em paralelo nas threads dos dispositivos, misturando ganho de GPU com
ganho de paralelismo de host (D-011, etapa 0.1). Um resultado errado continua sendo um erro: a tarefa
conta como falha e o programa sai com 1. Custo: o lote guarda todos os resultados na RAM, então
`--tasks` x `--elements` x 4 bytes tem de caber em 1 GiB (senão sai com 2).

`--kernel gemm --dim D` (D de 1 a 1024, padrão 128) troca o saxpy por uma multiplicação de matrizes D x D x D por
tarefa: aí a carga **é** limitada por cálculo (a L5 de `make experiment --loads L5`). `--elements` e `--iters` não
valem com o gemm (sai com 2), e `--dim` só com ele. O resultado é conferido inteiro contra uma referência em double
calculada uma vez no host (as entradas são iguais em toda tarefa), com tolerância relativa a `sum|a*b|` por elemento.
CPU e Vulkan implementam o gemm (D-018). Um dispositivo que não o anuncia (`roda info`, linha `operations:`; por exemplo
com `RODA_VULKAN_NO_GEMM=1`) aparece como `SKIPPED` (campo `skipped` no JSON), não roda e fica **fora do caso conjunto**.
Se nenhum dispositivo implementa o gemm, sai com 1. Saída real no container (`cpu:0` + lavapipe, `--dim 128 --tasks 16
--repeat 3`; os dois são a mesma CPU, então isto mostra que funciona, não desempenho de GPU):

```text
  cpu:0            14.5 +-     3.1 ms    1105.3 tasks/s
  vulkan:0         36.0 +-     0.6 ms     444.0 tasks/s
  all              12.3 +-     2.5 ms    1304.4 tasks/s
```

Variáveis: `KERNEL`, `DIM`.

`--policy hedge` (D-029, D-032) liga, **só no caso conjunto**, a duplicação da última tarefa: com a fila vazia, um dispositivo
ocioso roda uma cópia da tarefa que outro ainda executa, se pela média de cada um a cópia termina antes; vale o primeiro
resultado e a outra tentativa é descartada. A janela medida fecha no primeiro resultado de cada tarefa; o comando espera as
tentativas perdedoras **fora** dela. Cada tentativa escreve numa saída própria e a conferência lê a da vencedora. O relatório
ganha a linha `duplicates` (no JSON, `hedges_started` e `hedges_lost` por dispositivo); pode ser `none`, porque duplicar
depende de haver um dispositivo ocioso com média melhor. Saída real no container (`cpu:0` + lavapipe, `--tasks 9 --kernel gemm
--dim 192 --repeat 3 --policy hedge`; trechos; os dois são a mesma CPU, então isto mostra o mecanismo, **não** um ganho):

```text
queue policy of 'all': hedge (an idle device duplicates the task another one is still running; the first result wins)
  cpu:0            21.0 +-     9.9 ms     428.4 tasks/s
  vulkan:0         43.7 +-     5.3 ms     205.8 tasks/s
  all              18.4 +-     2.3 ms     490.2 tasks/s
  split of 'all' (last run):  cpu:0=6 (busy 21 ms)  vulkan:0=3 (busy 24 ms)
  duplicates in 'all' (last run):  cpu:0 started 1, lost 0  vulkan:0 started 0, lost 1
  'all' vs best single (cpu:0): 1.14x
```

**Não medido:** se a duplicação encurta a cauda entre GPUs reais (a duplicata ocupa um dispositivo inteiro); é o que o
`make spread POLICY=hedge REMOTE=...` nas duas máquinas tem de responder.

`--iters I` (1 a 64, padrão 1) aplica o saxpy I vezes em sequência sobre o mesmo `y`: sobe a razão
cálculo/dado (carga L4 de D-011) sem tocar nos backends. A conferência usa o valor esperado
`y0 + I*a*x` e aceita o erro de arredondamento que pode se acumular; com `I = 1` vale só a tolerância
de sempre. **Limite:** repetir o mesmo kernel é um substituto fraco para uma carga limitada por cálculo
de verdade; para isso use `--kernel gemm` (acima).

Saída real no container (`cpu:0` apenas: sem cabeçalhos do Vulkan aqui; `make spread REPEAT=5` equivale
a `roda spread --repeat 5`):

```text
  cpu:0           319.4 +-    35.5 ms     100.2 tasks/s
  all             326.9 +-    31.6 ms      97.9 tasks/s

  check outside the timing (last run, ms):  cpu:0=139.8  all=102.4
  split of 'all' (last run):  cpu:0=32 (busy 365 ms)
  'all' vs best single (cpu:0): 0.98x  (slower: distributing did not pay off here)
```

**Como ler (e como não ler):** aqui o caso "all" é o mesmo dispositivo pela fila compartilhada, então
0,98× mostra o custo (e o ruído: o desvio é ~10%) do caminho da fila, não um ganho. A conferência levou
100 a 140 ms no lote: perto de um terço do tempo de cada caso, o que dá a ordem de grandeza do que
antes entrava no ganho do "all". **Não refeito:** a medição antiga com `cpu:0` + lavapipe (1,69× com 64
tarefas de 4 M floats; 1,77× e 2,38× em outras rodadas) foi feita com a conferência dentro da tarefa e
este container não tem o Vulkan para repeti-la; trate aqueles números como superados. Na máquina com
RX 5700 + RTX 4050 (Ethernet ou não), o número que interessa é o `--gpu-only`, e ele pode sair menor
que 1: se o barramento domina, duas placas disputam a mesma RAM e o mesmo processador. Use `--repeat`.

### `make matmul` — medir o `matmul` distribuído e as opções dele (D-061)

```sh
make matmul                                     # 1024^3 em float32, 5 chamadas no MESMO runtime
make matmul DIM=2048 REPEAT=10
make matmul ARGS=--skip-slow                    # deixa de fora o dispositivo mais de 8x mais lento, pela vazão das chamadas ANTERIORES (D-057)
make matmul ARGS=--decreasing                   # blocos decrescentes: os últimos, que podem cair num dispositivo lento, são menores (D-056)
make matmul POLICY=cost                         # na cauda, o dispositivo lento deixa o bloco para o rápido (D-014, D-055)
make matmul PARTS=16 DEVICE=vulkan:0            # 16 blocos, só neste dispositivo
make matmul ARGS=--gpu-only REMOTE=192.168.50.1:7700
```

É a **ferramenta de medida** das três pendências de `matmul` que dependiam de hardware: antes só C++ alcançava `skip_slow` e `decreasing`. Faz `C = A·B` (`DIM`: 1 a 4096, padrão 1024; float32), cortado em blocos de linhas, e repete `REPEAT` vezes (1 a 10000, padrão 5) **no mesmo runtime**: a vazão que `--skip-slow` usa vem das chamadas anteriores, então **a chamada 1 nunca exclui ninguém** e o efeito, se houver, aparece da 2 em diante (por isso o relatório dá a mediana das chamadas 2 a R à parte). Mostra, por chamada, o tempo, o GFLOP/s e a divisão por dispositivo (blocos, linhas, tempo ocupado), e no fim a vazão aprendida de cada um (ms por 10^9 multiplicações-somas). `PARTS`: 1 a 4096 (padrão: automático); `POLICY`: `pull` ou `cost` (`hedge` não existe no `matmul`, H-083).
**Conferência:** fora da janela medida, 8 linhas de `C` (da primeira à última) contra o host em double; `C` começa cheio de NaN, então uma linha amostrada que nenhum bloco escreveu é pega. Resultado errado ou erro de uma chamada sai com 1: nunca há número de desempenho sobre uma conta errada. **É por amostra:** um bloco inteiro nunca escrito que não contenha nenhuma das 8 linhas passa. `RODA_MATMUL_CORRUPT_RESULT=1` (só para testes) estraga `C[0]` para provar que a conferência ainda roda.
**O que ele não faz:** não afirma que `--skip-slow`, `--decreasing` ou `cost` ajudam; mede para você decidir (H-084, H-085). Saída real neste container (Ubuntu 24.04, CPU + Vulkan por software; o texto do programa é em inglês); aqui a CPU e o lavapipe estão a menos de 8× um do outro, então `--skip-slow` não exclui ninguém, como deve ser. O número **não diz nada sobre GPU de verdade**:

```text
roda 0.1.0-dev (commit abcdef0, GNU 13.3.0, Release)
matmul: C = A*B, 512x512x512 float32, 4 call(s) on ONE runtime (what a call measures feeds the next one's --skip-slow)
options: policy=pull parts=auto skip_slow=on decreasing=off gpu_only=off device=all
The check (8 rows of C against the host, in double) runs outside the timed window.

  call  1:      42.6 ms      6.30 GFLOP/s   cpu:0=6 blocks/384 rows/40 ms busy vulkan:0=2 blocks/128 rows/42 ms busy
  call  2:      40.7 ms      6.60 GFLOP/s   cpu:0=5 blocks/320 rows/28 ms busy vulkan:0=3 blocks/192 rows/40 ms busy
  call  3:      32.9 ms      8.17 GFLOP/s   cpu:0=6 blocks/384 rows/32 ms busy vulkan:0=2 blocks/128 rows/31 ms busy
  call  4:      40.4 ms      6.64 GFLOP/s   cpu:0=5 blocks/320 rows/27 ms busy vulkan:0=3 blocks/192 rows/40 ms busy

  all calls:        median 40.6 ms (sd 4.3, min 32.9, max 42.6)
  calls 2..4:      median 40.4 ms (sd 4.4, min 32.9, max 40.7)  <- where --skip-slow can act
  learned speed (ms per 10^9 multiply-adds, lower = faster):  cpu:0=321.6  vulkan:0=813.6
  note: vulkan:0 is the CPU emulating a GPU (llvmpipe (LLVM 20.1.2, 256 bits)); it competes with cpu:0 for the same cores
```

### `make keygen` / `make serve` / `REMOTE=` — rede (Fase 4)

```sh
make keygen                                       # cria roda.key (0600, fora do git; não sobrescreve)
make serve                                        # 127.0.0.1:7700, até Ctrl+C
make serve LISTEN=0.0.0.0:7700                    # aceita de outras máquinas (avisa: sem cifragem)
make serve IDLE_TIMEOUT_S=0                       # nunca fecha conexão parada (padrão: 600 s); D-022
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

No loopback, nesse container (sem SHA-NI), o limite era o HMAC-SHA256 em software (~231 MB/s por núcleo). Com SHA-NI
([H-033](HISTORICO.md#h-033)) o SHA-256 chega a ~1,95 GB/s por núcleo no notebook (microteste, uma medição); o mesmo `bench` em
loopback no notebook deu upload 1,37 GB/s e download 0,69 GB/s (**outra máquina** que o bloco acima: não é comparação direta).
Numa rede de 1 Gb/s o limite esperado é a própria rede (~117 MB/s). O `spread` com os remotos mostrou a cauda de D-008:
`remote:0=1 tarefa (246 ms)`, locais terminando em ~125 ms, conjunto 0,70× do melhor sozinho.

**Segurança:** autenticado e com integridade, **sem sigilo** (D-009). Use em rede de casa ou cabo
direto; para atravessar a internet, ponha dentro de SSH (`ssh -L 7700:127.0.0.1:7700 maquina`) ou
WireGuard.

### `make link` — o cabo direto até a outra máquina, num fluxo só (D-019)

Um script, `tools/link.sh`, com cinco comandos que dividem as mesmas funções (porta, IP, NetworkManager, opções):

| Comando | Onde | O que faz |
|---|---|---|
| `check` (padrão) | as duas | **só leitura**: porta de cabo, sinal e velocidade, IP em `192.168.50.0/24`, ping e porta do `roda serve`, chave 600; imprime o comando que falta com o desfazer |
| `apply` | as duas | o mesmo, mas **aplica**: cria e ativa a conexão `roda-direto` do NetworkManager (`autoconnect no`) e põe a chave em 600; sem `sudo`; pergunta antes (sem terminal, só com `--yes`) |
| `down` (antigo `undo`) | quem aplicou | **desfaz tudo daqui, numa ordem só**: para o `roda serve` do desktop (SSH, se responder), o `offer` e o `roda serve` desta máquina e, por último, apaga a `roda-direto` (a porta volta à conexão de antes). Sem `sudo`; pode repetir; sai 1 e imprime o comando se algo não saiu |
| `status` | as duas | **só leitura**: mostra o que está ligado (o que o `down` desfaria) |
| `offer` | quem tem o RODA | serve `roda`, `roda.key` e o próprio `link.sh` por HTTP **só no IP do cabo**, por 10 min (`--minutes`) |
| `serve` | quem empresta a GPU | `--fetch URL` baixa e confere as somas; espera o IP; `roda info`, `roda selftest` e, se passarem, `roda serve` |
| `accept` | desktop ao vivo, uma vez por boot | instala o SSH (D-020), aceita só a chave do RODA, só no IP do cabo, sem senha; confere com `sshd -T` |
| `remote` | notebook | por SSH: envia o RODA, inicia o `serve` no desktop e espera a porta |
| `halt` | notebook | para o `serve` do desktop por SSH |
| `droptest` | notebook, com alguém no cabo | teste da queda: manda puxar o cabo no meio de um bench remoto, mede em quantos segundos o cliente e o servidor perceberam (teto de 40 s), manda recolocar, religa a rede e confere uma sessão nova; `--hold S` = tempo com o cabo fora (padrão 35) |

Fluxo do cabo direto (notebook com o código e internet; desktop ao vivo sem nada), **rodado de verdade em 2026-11-12**:

```sh
make link-up                                # 1/4 notebook: IP 192.168.50.2 e DHCP/NAT para o desktop
make link-offer                             # 2/4 notebook: serve os arquivos e imprime a linha do desktop (Ctrl+C encerra)
# desktop (terminal, a ÚNICA linha digitada lá, uma vez por boot):
cd && wget -O link.sh http://192.168.50.2:8000/link.sh && sh link.sh accept
make link-remote                            # 3/4 notebook: envia, inicia o serve lá, espera a porta
make selftest REMOTE=192.168.50.125:7700    # notebook: o IP que o remote imprimir
make link-down                              # 4/4 notebook, no fim: desfaz TUDO (serve lá, offer, conexão)
make link-status                            # a qualquer hora: só mostra o que está ligado
```

Atalhos (`make help`): `link-up`, `link-offer`, `link-remote`, `link-halt` (só o serve do desktop), `link-desk`, `link-push`, `link-down`,
`link-status`; `make link` é a conferência só de leitura. Todos aceitam `IFACE`, `KEY`, `ARGS`. Exemplo rodado em
2026-11-14: `make link-status` com a conexão ativa mostra `LIGADO conexão roda-direto` e `LIGADO IP 192.168.50.2`
e termina com `status: nada foi alterado.`

**A rotina do desktop ao vivo a cada boot** (`alvo`; D-040; página [`rotina-desktop.md`](rotina-desktop.md)). No desktop ao vivo, com o cabo ligado e o `roda`
e o `roda.key` ao lado do `link.sh` (o kit do pendrive):

```sh
sh link.sh alvo              # no desktop ao vivo: IP fixo, energia AMD em high e emprestar a placa
sh link.sh alvo --check-only # os dois primeiros passos e o selftest, sem emprestar
sh link.sh alvo desfazer     # energia de volta ao nível de antes, apaga a conexão roda-direto, para o roda serve
```

Cada passo mostra o comando e o desfazer e **pergunta antes** (sem terminal, só com `--yes`); o `sudo` só vale na sessão **ao vivo** (fora dela, o comando recusa e só vai
adiante com `--yes`). Só a **AMD** tem a energia aplicada (medido, H-042); NVIDIA e Intel: a conferir, nada é mexido. Saída **simulada** pelo teste `tools_link_alvo` (sysfs, `nmcli`
e `sudo` falsos; **não é o desktop real**):

```text
Rotina do alvo a cada boot (D-040): IP fixo, energia no máximo e emprestar a placa
1. IP fixo 192.168.50.1/24, gateway e DNS 192.168.50.2
Porta de cabo
  OK     enp9s0
           sudo nmcli connection add type ethernet ifname enp9s0 con-name roda-direto autoconnect no \
                ipv4.method manual ipv4.addresses 192.168.50.1/24 ipv4.gateway 192.168.50.2 ipv4.dns 192.168.50.2 ipv6.method ignore
           sudo nmcli connection up roda-direto
           desfazer: sh link.sh alvo desfazer   (ou: sudo nmcli connection delete roda-direto)
  OK     enp9s0 com 192.168.50.1
2. Energia das placas no máximo (D-040)
           echo high | sudo tee <pasta>/card0/device/power_dpm_force_performance_level     # atual: auto; voltar: echo auto | sudo tee ...
  OK     <pasta>/card0/device/power_dpm_force_performance_level em high
  AVISO  só a AMD tem o caminho medido (H-042); NVIDIA e Intel: a conferir, nada foi aplicado
3. Emprestar a placa (para desfazer tudo isto: sh link.sh alvo desfazer)
Servir os dispositivos desta máquina pelo cabo
  OK     IP do cabo: 192.168.50.1
  OK     selftest passou

pronto (--check-only). Para emprestar: ./roda serve --listen 192.168.50.1:7700 --key-file roda.key
```

**Comandar o desktop sem variáveis de SSH no seu shell** (`desk` e `push`; D-020). Com o `link-remote` já feito (o SSH do
RODA aceito lá), estes dois rodam igual no zsh e no bash:

```sh
make link-desk CMD='cd ~/roda && ./roda --version'      # roda no desktop; sai com o código do comando de lá
make link-push FILES="build/tests/test_conformance"     # envia para ~/roda/ no desktop (executável continua executável)
sh tools/link.sh desk -- '~/roda/test_conformance vulkan'
```

O `desk` imprime na saída padrão só o que o comando remoto imprimiu (os passos de rede vão para a saída de erro), então
`| tee arquivo` guarda só o resultado. O `push` não aceita nome com espaço nem caractere fora de `A-Z a-z 0-9 . _ -`. Saída real
(2026-11-14, notebook → desktop ao vivo pelo cabo; o `2>/dev/null` esconde os passos de rede):

```text
$ make link-desk CMD='cd ~/roda && ./roda --version' 2>/dev/null; echo rc=$?
roda 0.1.0-dev (commit 8935c3c-dirty, Clang 21.1.8, Release)
rc=0
$ make link-push FILES="build/tests/test_policy" 2>&1 | tail -1
enviado (0 aviso(s)).
```

Sem SSH: no desktop, `sh link.sh serve` no lugar do `accept` (baixa o resto do notebook, que é o gateway dele).

Opções: `--role server|client`, `--iface`, `--net A.B.C`, `--peer IPv4`, `--port`, `--key`, `--share-internet`,
`--yes`, `--roda`, `--http-port`, `--minutes` (1 a 120), `--dry-run`, `--fetch http://HOST:PORTA`, `--wait` (0 a 600 s),
`--check-only`; faixas no `--help`. Variáveis do Makefile: `ROLE`, `IFACE`, `PEER`, `KEY`; o comando vai em `ARGS`
(ou `tools/mk link apply --yes`). Sai 0 se nada FALTA, 1 se falta ou falhou, 2 com opção errada.

Sem NetworkManager na porta, o `apply` não muda nada e imprime o `ip addr add` para você. Se o NetworkManager recusar
(polkit), imprime o `nmcli` com `sudo` e para. Testes: `tools_link_*` (sysfs, `ip`, `nmcli`, `nc`, `sudo`, `python3`,
`wget` e `roda` falsos). A variável `RODA_LINK_SYSFS` troca o `/sys/class/net` e só serve aos testes.

Saída real do `check` no notebook (2026-11-12, cabo direto ligado ao desktop ao vivo, `--share-internet`):

```text
Papel: client (usa os dispositivos da outra); comando: check
Porta de cabo
  OK     enp63s0
Link
  OK     cabo ligado, 1000 Mb/s
IP na faixa 192.168.50.0/24
  FALTA  enp63s0 sem IP em 192.168.50.x; ponha 192.168.50.2/24 por compartilhamento da internet desta máquina:
           sudo nmcli connection add type ethernet ifname enp63s0 con-name roda-direto autoconnect no \
                ipv4.method shared ipv4.addresses 192.168.50.2/24 ipv6.method ignore
           sudo nmcli connection up roda-direto
           desfazer: sudo nmcli connection delete roda-direto   (ou: make link-down)
           (pelo NetworkManager porque ele cuida de enp63s0 e desfaria um 'ip addr add'; ou: make link-up)
           na outra ponta: nada; ela pega um IP 192.168.50.x sozinha (o 'sh link.sh serve' de lá mostra qual)
Chave (roda.key)
  OK     existe, permissão 600

1 item(ns) faltando (0 aviso(s)). Depois de resolver: make link
```

### `make connect` — o passo a passo para ligar duas máquinas (D-027)

`tools/link.sh guide`, só leitura. Detecta o binário, a chave, a porta de cabo com sinal e o IP da faixa, marca cada passo
`[ok]` ou `[  ]` e imprime `AGORA (passo N): <comando>` para o primeiro que falta. Sai 0 só com a **origem pronta** (passos
1 a 4); numa sessão ao vivo mostra o lado do alvo. O guia completo, com o que fazer quando um passo falha, é
[`CONECTAR.md`](CONECTAR.md). Saída real no notebook, com a origem pronta:

```text
$ make connect
Passo a passo: esta máquina USA a GPU da outra (origem)
Uma máquina só precisa ficar pronta antes da outra: esta (origem). O alvo só liga depois.

  [ok] 1. RODA compilado (/home/gabry/Área de trabalho/RODA/build/roda)
  [ok] 2. chave da rede (roda.key)
  [ok] 3. cabo ligado nas duas pontas (porta enp63s0)
  [ok] 4. IP desta máquina na faixa 192.168.50.x (192.168.50.2)
  [  ] 5. o alvo ligar o pendrive (ou rodar a linha dele) e dizer "Emprestando"
  [  ] 6. conferir pela rede: make selftest REMOTE=<IP do alvo>:7700

ORIGEM PRONTA. Agora o alvo. Escolha UM caminho:
  A) Alvo com pendrive (o RODA já vai nele): make usb ...
  B) Alvo já ligado e com internet pelo cabo: make link ARGS=offer
```

Variáveis: `ROLE` (`server` mostra o lado do alvo), `IFACE`, `KEY`, `ARGS`. Testes: `tools_link_guide`.

### `make usb` — o pendrive do alvo (D-027)

`tools/usb.sh`. `list` (padrão, só leitura) mostra os discos USB removíveis e qual partição é gravável; `prepare --to PASTA`
copia o kit (`roda`, `roda.key`, `link.sh`, `roda-auto.sh`, `kit.env`, `SHA256SUMS`, `LEIA-ME.txt`) para `PASTA/roda-kit/`, **só**
se a origem já estiver pronta (o mesmo teste do `make connect`) e **só** em partição USB removível, montada e gravável. Nunca
formata nem usa `sudo`. Saída real no notebook (o SSD do sistema, que é USB, e o NVMe são recusados):

```text
$ make usb
Discos USB (só leitura; nada é gravado):
  nenhum pendrive removível encontrado. Espete-o e confira se o gerenciador de arquivos o montou (ou: lsblk).

Recusados (por segurança, nunca recebem nada daqui):
  /dev/sda  KINGSTON SA400S37480G 447,1G: não é removível (RM=0): é um SSD/HD externo, não um pendrive
  /dev/nvme0n1  SM2P41C8-512GC5 476,9G: não é USB (nvme)
```

No alvo, `roda-auto.sh` (copiado para o pendrive) para na primeira etapa que falhar. Variáveis: `KEY`, `IFACE`, `ARGS`.
**Não foi rodado com um pendrive de verdade nem num boot ao vivo** (só com `lsblk`, `ip` e `ping` falsos nos testes
`tools_link_usb_*`); veja [D-027](DECISOES.md).

### `make ci` — pausar, ligar e disparar o CI do GitHub por código (D-028)

```sh
make ci                       # estado (ATIVO/PAUSADO) e as 5 últimas execuções; só leitura
make ci ARGS=pause            # desliga: push e pull request só mostram "skipped"
make ci ARGS=resume           # liga: cada push e pull request roda o CI inteiro (~13 min de runner)
make ci ARGS=run              # UMA execução agora, no branch atual, mesmo pausado
tools/mk ci run --ref meu-branch --repo dono/nome
```

O job do `.github/workflows/ci.yml` só roda se a variável do repositório `CI_ENABLED` for `true` **ou** se a execução for manual
(`workflow_dispatch`). Sem a variável o CI está **pausado** (padrão seguro). O script usa só o `gh` já autenticado, não usa `sudo`
e **confere o que gravou relendo a variável**; erro de leitura (login, rede, permissão) vira `ESTADO DESCONHECIDO` e sai com 1, nunca
"pausado". Sem `gh`, para com o motivo e o passo manual (Settings > Secrets and variables > Actions > Variables).
`[skip ci]` na mensagem do commit também pula push e pull request (documentação do GitHub, não testado aqui).

Saída real deste container (o proxy da sessão **bloqueia a API de variáveis**, então `status` não consegue ler e diz isso, em vez de
dizer "pausado"):

```text
CI: ESTADO DESCONHECIDO: não consegui ler CI_ENABLED (failed to get variable CI_ENABLED: HTTP 403: Access to this GitHub Actions path is not permitted through this proxy. ...). Confira o login: gh auth status.
Uma execução avulsa roda sempre: make ci ARGS=run
Últimas execuções:
completed	success	bench --kernel gemm, ...	ci	ccr-0674a484-zyvavj	pull_request	43372820451	12m58s	2026-11-13T05:33:43Z
```

**Limites:** o efeito nos minutos (job pulado não consome) é hipótese até conferir a página de uso; o `pull_request` usa o workflow
do próprio PR, então um PR aberto antes desta mudança só respeita o interruptor depois de receber o commit dela.

### `make ml-demo` / `make ml-test` — ponte de ML (D-021)

O RODA como biblioteca dentro do ambiente de ML: `build/libroda.so` (API em C, `include/roda/roda_c.h`), o módulo
`python/roda/` (NumPy) e os adaptadores `roda.torch` e `roda.tf`. Uma multiplicação de matrizes é cortada em blocos de
linhas, e cada GPU (local ou de um `roda serve`) puxa blocos.

```sh
make ml-test                                    # API em C, NumPy, remoto em loopback, PyTorch, TensorFlow, checkpoint
make ml-demo                                    # só esta máquina
make ml-demo REMOTE=192.168.50.125:7700         # com as placas do desktop
tools/mk ml-demo --dim 4096 --batch 8192 --repeat 3 --all-devices
```

PyTorch e TensorFlow são opcionais: num ambiente do projeto (`python3 -m venv --system-site-packages .venv` e
`.venv/bin/pip install torch tensorflow`; nada vai para o sistema), o `make` os acha sozinho. Sem eles, os casos saem
**pulados** (77), nunca "passou". Uso no seu código (`PYTHONPATH=python`):

```python
import roda, roda.torch as rt
ctx = roda.Context(remotes=["192.168.50.125:7700"], key_file="roda.key")
rt.offload_linears(modelo, ctx, gpu_only=True)   # as nn.Linear passam a rodar nas placas do RODA
y = modelo(x); print(ctx.last_shares)            # quantas linhas cada placa calculou
```

Saída real (2026-11-12, notebook com RTX 4050 e Intel + RX 5700 do desktop por cabo de 1 Gb/s;
`ml_demo.py --remote 192.168.50.125:7700 --dim 4096 --batch 8192 --repeat 3`, só GPUs):

```text
[1] matmul 4096x4096 @ 4096x4096 float32, 3 run(s), median +- sd
  numpy (host CPU, BLAS)          324.1 +-   39.5 ms
  vulkan:0   alone              10923.7 +-   12.1 ms  ok
  vulkan:1   alone                821.3 +- 1102.5 ms  ok
  remote:1   alone               4080.0 +-   74.7 ms  ok
  all 3 together                 891.5 +-  187.8 ms  ok   0.92x the best single
  split: vulkan:0=320 rows/5 blk (840 ms)  vulkan:1=3520 rows/55 blk (847 ms)  remote:1=256 rows/4 blk (857 ms)
[2] PyTorch 2.15.0+cpu: MLP 1024-2048-2048-512, batch 8192
  torch (host CPU)                333.3 +-    0.9 ms
  roda (3 Linear layers)         1226.3 +-  143.8 ms
  PASS  same output as PyTorch (max abs diff 9.24e-07)
  PASS  every eligible device computed part of it (3 of 3)
[3] TensorFlow 2.22.0-rc0: Dense 1024->2048 + relu, batch 8192
  keras (host)                    105.0 +-   15.6 ms
  roda                            451.0 +-  101.5 ms
  PASS  same output as Keras (max abs diff 6.68e-06)
```

**Leitura:** as três GPUs dividem o trabalho e o resultado confere com os frameworks (fato). Em velocidade, hoje **perde**
para a CPU com BLAS nesses tamanhos (fato, uma medição; o desvio da RTX 4050 sozinha foi maior que a mediana). Causas
prováveis (hipóteses): o kernel `gemm` do Vulkan é o direto, sem blocos nem memória compartilhada; cada chamada sobe e
baixa os dados; pela rede o transporte domina. Limites e próximos passos em D-021 e nas pendências.

**Pesos residentes (D-033).** A seção `[4]` do `make ml-demo` mede a mesma camada com os pesos enviados a cada chamada e com
os pesos guardados nos dispositivos (`ctx.tensor`), em cada dispositivo sozinho e em todos; a `[2]` faz o mesmo com o modelo
do PyTorch. Saída real **no container** (2026-11-13, commit `d96e47a` mais as mudanças de H-028; `cpu:0`, lavapipe e um
`roda serve` em loopback na mesma máquina, todos a mesma CPU de 4 núcleos; `ml_demo.py --all-devices --remote 127.0.0.1:7791
--dim 1024 --batch 64 --repeat 10`; trechos):

```text
[2] PyTorch 2.15.0+cu132: MLP 1024-2048-2048-512, batch 64
  torch (host CPU)                  3.4 +-    0.7 ms
  roda, weights sent each call    537.9 +-   52.4 ms
  roda, resident weights          170.7 +-   15.5 ms  (3 Linear layers; first call not timed)
[4] resident weights: activations 64x1024 @ weights 1024x1024 float32 (4.0 MiB of weights), 10 run(s), median +- sd
  device         weights sent each call           resident weights   gain  uploads
  cpu:0                26.5 +-    1.9 ms           27.2 +-    3.7 ms   0.97x  1
  vulkan:0             50.9 +-    6.7 ms           48.6 +-    4.8 ms   1.05x  1
  remote:0             64.3 +-    7.7 ms           33.3 +-    5.0 ms   1.93x  1
  remote:1             84.2 +-    9.6 ms           56.6 +-    4.5 ms   1.49x  1
  all 4                80.1 +-    8.4 ms           43.0 +-    9.7 ms   1.86x  4
```

**Leitura:** onde os pesos atravessam a rede (aqui, o loopback com HMAC) o tempo cai 1,5× a 1,9×; no mesmo processo o ganho
fica dentro do desvio. O modelo do PyTorch cai de 538 para 171 ms e **continua ~50× mais lento** que o PyTorch na CPU neste
tamanho. Nada disto é uma GPU: o número que interessa é o mesmo comando com `REMOTE=` da RX 5700.

**Salvamento automático** (`roda.checkpoint.Checkpointer`, D-022): `maybe_save(estado, passo)` a cada passo do trabalho
grava no máximo a cada `every_s` segundos (e nunca gasta mais de 5% do tempo salvando), de forma atômica e com soma
conferida; `load()` devolve o último inteiro; `with ck.watching(...)` salva ao sair por erro, Ctrl+C ou SIGTERM.

### Meia precisão (fp16 e bf16): `gemm_phases --dtype`

```sh
build/examples/gemm_phases --dtype f16 --remote 192.168.50.125:7700    # f32 (padrão), f16 ou bf16
build/roda info                                                          # a linha "operations:" mostra gemm_f16, gemm_bf16 e dense
python -m roda                                                           # half=f16+bf16 em cada dispositivo
```

Só entram as placas que anunciam o tipo. A conta é em float32 e só o resultado é arredondado ao tipo (ao mais próximo, empate no
par). Saída real (2026-11-13, notebook com RTX 4050 e Intel, RX 5700 do desktop por cabo de 1 Gb/s; 5 rodadas; ms):

```text
gemm 1024x1024x1024 float32 (4.0 MiB per matrix) ...
vulkan:1         6.3       4.2       3.7       2.3      12.7  NVIDIA GeForce RTX 4050 Laptop GPU (matches)
remote:1        83.1      15.7      14.7      43.8     142.6  RX 5700 (RADV NAVI10) (matches)
gemm 1024x1024x1024 float16 (2.0 MiB per matrix) ...
vulkan:1         2.9       5.5       4.9       1.1       9.6  NVIDIA GeForce RTX 4050 Laptop GPU (matches)
remote:1        62.2      15.5      14.2      26.3     104.0  RX 5700 (RADV NAVI10) (matches)
```

Leitura (e por que há várias passadas em [H-017](HISTORICO.md#h-017)): pela rede, o envio e o retorno caem ~40 a 47% (não 50%: há
custo fixo por operação) e o total ~38%; na RTX 4050 o cálculo piora ~30% e o total ainda cai 16%; na RX 5700 o cálculo também
melhora. Um número isolado, como o 104,0 acima, oscila: veja as duas passadas no histórico.

### `make modes` — modos 1 e 2 de D-023, em qualquer máquina

```sh
make modes                                   # só as GPUs desta máquina
make modes REMOTE=192.168.50.125:7700        # com as da outra
tools/mk modes --all-devices --repeat 5      # inclui CPU e drivers por software (serve sem GPU nenhuma)
build/examples/gemm_phases --dim 512         # um programa só, com as opções dele (--help)
build/examples/mlp_chain --batch 2048
```

Roda `examples/gemm_phases` (as três fases de UMA multiplicação: enviar, calcular, trazer) e `examples/mlp_chain` (um
MLP inteiro, com viés e ReLU calculados no dispositivo e os pesos residentes em cada um, sozinho e em pares com o lote dividido pelas velocidades). Cada
resultado é conferido contra o do primeiro dispositivo: sai 1 se algum difere. Saída real (2026-11-14, notebook com RTX
4050 e Intel, RX 5700 do desktop por cabo de 1 Gb/s; 3 rodadas):

```text
gemm 1024x1024x1024 float32 (4.0 MiB per matrix), 3 run(s) after 1 warm-up; medians in ms
device        upload   compute  (device)  download     total  name
vulkan:0         3.3      64.1      63.0       1.4      68.8  Intel(R) Graphics (RPL-P) (reference)
vulkan:1         4.8       4.2       3.7       1.9      10.9  NVIDIA GeForce RTX 4050 Laptop GPU (matches)
remote:1        93.0      15.9      14.9      42.8     151.8  192.168.50.125:7700/vulkan:0 AMD Radeon RX 5700 (RADV NAVI10) (matches)

MLP 1024-2048-2048-512 (dense: bias + ReLU), batch 8192, resident weights, 3 run(s) after 1 warm-up; medians in ms
device                     total    upload   compute  download  name
vulkan:0                  4895.5      39.4    4851.3       4.9  Intel(R) Graphics (RPL-P) (reference)
vulkan:1                   292.9      16.8     269.5       6.1  NVIDIA GeForce RTX 4050 Laptop GPU (matches)
remote:1                   977.8     316.5     505.1     163.9  192.168.50.125:7700/vulkan:0 AMD Radeon RX 5700 (RADV NAVI10) (matches)
vulkan:1 + remote:1        253.4  batch split 6303 + 1889 rows; 1.16x the fastest alone (matches)
vulkan:1 + vulkan:0        320.4  batch split 7729 + 463 rows; 0.91x the fastest alone (matches)
```

O MLP usa `Device::dense` (viés em todas as camadas, ReLU nas ocultas; D-034), e só entra o dispositivo que anuncia a operação
(`roda info`, `dense=yes`; os outros aparecem como `skipped`). **A saída acima é da versão atual**, rodada nas placas em 2026-11-14
([H-032](HISTORICO.md#h-032); notebook com RTX 4050 e Intel, RX 5700 do desktop por cabo direto de 1 Gb/s; 3 rodadas; **uma**
medição). Fato: as saídas conferem entre os dispositivos; a RTX 4050 + RX 5700 com o lote dividido (6303 + 1889 linhas) ficou 1,16×
mais rápida que a RTX sozinha, e a RTX + Intel ficou 0,91× (a Intel só atrasa). Que o `dense` seja mais rápido que `gemm` + viés e
ReLU no host continua **hipótese**: nenhuma medição comparou os dois nas placas.

### `make gui` — a interface gráfica `roda-gui`, sem janela por enquanto (D-052)

```sh
make gui ARGS=setup       # baixa o Dear ImGui v1.91.9 (commit conferido) para .tools/imgui/ (fora do git; nada é instalado)
make gui ARGS=build       # compila o roda-gui e o teste dele em build-gui/ (RODA_BUILD_GUI=ON; precisa do setup)
make gui ARGS=shot        # roda sem janela, testa todos os dispositivos e grava uma captura em PPM
build-gui/roda-gui --headless --frames 3 --action test-all --out shot.ppm
```

O `roda-gui` tem três telas: **Connection** (host, porta, arquivo da chave e o botão Connect, que acrescenta um servidor `roda serve`), **Devices** (a tabela com memória, "Test" por linha e "Test all": o mesmo saxpy conferido do `selftest`; PASS em verde, FAIL em vermelho, dispositivo por software em amarelo) e **Cable** (o padrão de rede de D-040 e os comandos do `make link-*`:
**só texto**, a janela nunca muda rede nem energia). **Esta versão só desenha sem janela** (`--headless`): ela monta os quadros com o Dear ImGui, **rasteriza por software** (`src/gui/soft_render.cpp`, sem GPU nem OpenGL) e grava um PPM que qualquer visualizador abre; sem `--headless` o programa diz que ainda não há janela e sai com 1.
**A janela de verdade (GLFW + OpenGL 3 no Linux, Win32 + Direct3D 11 no Windows, como no protótipo de D-037) não foi escrita nem testada: este ambiente não tem tela.** Opções e faixas: `build-gui/roda-gui --help`; `--action connect|test-all` aperta o botão antes de desenhar. Saída rodada em 2026-11-16, **neste contêiner** (CPU e lavapipe, não as suas placas):

```text
drew 3 frame(s) of 1100x620; 2 device(s) in the table
saved shot-doc.ppm
```

### `make glslang` — o compilador de shaders numa versão só (D-058)

```sh
make glslang ARGS=status      # SÓ LEITURA: o glslang fixado existe, roda e gera o mesmo carimbo dos .spv.inc embutidos?
make glslang ARGS=setup       # baixa o .deb fixado, confere o SHA-256 ANTES de abrir, extrai só o glslangValidator para .tools/glslang/
sh tools/glslang.sh setup --dry-run
```

Por que existe: o SPIR-V embutido (`backends/vulkan/*.spv.inc`) sai do glslang 15.1.0, e o teste `vulkan_spirv_current_<shader>` só confere o **conteúdo** quando o glslang é dessa versão (senão **pula**, H-075). Com o fixado em `.tools/glslang/`, os cinco testes e o `make shaders` o usam em qualquer máquina, e **versão diferente deixa de ser pulo e vira falha** (a fixação e os embutidos saíram de sincronia).
O pacote é o `glslang-tools 15.1.0-2~ubuntu0.24.04.2` (amd64) do pool do `archive.ubuntu.com`, por URL e não por `apt download` (que só alcança a versão do índice da máquina). A defesa é a **soma fixa no script**: soma errada descarta o arquivo sem abrir; o script **executa** o binário, então não há outra. Sem `sudo`, nada fora do projeto, extração por `dpkg -x`. Só Linux amd64 com `dpkg`; o binário pede glibc 2.38+ e libstdc++ do GCC 13+. **Hipótese:** o pool pode remover esta versão quando a Ubuntu publicar a seguinte (o download daria 404; o script diz isso); aí troca-se a fixação junto com `make shaders` e o commit dos `.spv.inc`.
Para usar o seu glslang no lugar: `make shaders GLSLANG=/caminho/do/glslang`. Saída real neste container (Ubuntu 24.04, a rede deixou baixar):

```text
Fixar o glslang: glslang-tools_15.1.0-2~ubuntu0.24.04.2_amd64.deb em /home/user/RODA/.tools/glslang
  ...baixando http://archive.ubuntu.com/ubuntu/pool/universe/g/glslang/glslang-tools_15.1.0-2~ubuntu0.24.04.2_amd64.deb
  OK     soma conferida (8767bba0e4cc781a5de0da3e662f656664cc3b8de2399aef6755bac61137727e)
  OK     glslangValidator em /home/user/RODA/.tools/glslang/glslangValidator (Glslang Version: 11:15.1.0)

pronto: make shaders e os testes vulkan_spirv_current_* passam a usar este glslang.
```

```text
glslang fixado: glslang-tools_15.1.0-2~ubuntu0.24.04.2_amd64.deb
em /home/user/RODA/.tools/glslang
  OK     versão fixada (Glslang Version: 11:15.1.0)
  OK     gera o mesmo carimbo dos .spv.inc embutidos (// 1115.1.0)

pronto: make shaders e os testes vulkan_spirv_current_* usam este glslang.
```

**Fato conferido:** o binário extraído gera os cinco `.spv.inc` byte a byte iguais aos do repositório. **Não conferido:** rodar na máquina do dono (Ubuntu 26.04).

### `make sd` — compilar o stable-diffusion.cpp com Vulkan (D-051)

```sh
make sd ARGS=status       # SÓ LEITURA: ferramentas, código no commit fixado, binário
make sd ARGS=setup        # baixa o tag fixo, confere o commit (e o do ggml), configura com Vulkan e compila o sd-cli (2 processos; dezenas de minutos)
sh tools/sd.sh setup --jobs 2 --dry-run
```

O RODA **não inclui** o stable-diffusion.cpp: o script o baixa (tag `master-1106-532d2c1`, commit e o do submódulo `ggml` **conferidos**), compila com `-DSD_VULKAN=ON -DSD_WEBP=OFF -DSD_WEBM=OFF` em `.tools/stable-diffusion.cpp/` (fora do git) e deixa o binário em `.tools/stable-diffusion.cpp/build/bin/sd-cli`. Nada é instalado: o `glslc` e os cabeçalhos SPIR-V, se faltarem, vêm por `apt download` + `dpkg -x` para `.tools/root/`.
**Ele só compila:** não baixa modelo nem roda geração (isso é o próximo passo de D-042). O `setup` sempre reconfigura (o ggml só acha os cabeçalhos SPIR-V extraídos com o `-isystem` que o script passa). Saída do `status` depois de um `setup` que terminou, **neste contêiner** (16 GB, 4 CPUs; não é o seu notebook de 8 GB: lá use `--jobs 2` e uma coisa de cada vez):

```text
stable-diffusion.cpp master-1106-532d2c1 em .tools/stable-diffusion.cpp
  OK     git
  OK     cmake
  OK     compilador C++
  OK     glslc (compilador de shaders)
  OK     código no commit fixado 532d2c15c430a785a712b2d94281f04e733008a4
  OK     ggml no commit fixado eeda9ec48fc84a3df0bb9dcc19ae9053075a2539
  OK     sd-cli compilado em .tools/stable-diffusion.cpp/build/bin/sd-cli

pronto.
```

### `make llm` — modo 3: um modelo dividido por camadas (llama.cpp, Vulkan + RPC)

```sh
tools/mk llm status                                  # o que já existe (só leitura)
tools/mk llm setup                                   # baixa a versão fixa e compila em .tools/ (2 processos)
tools/mk llm model --model small                     # ~1 GB; --model large: ~9 GB
make llm ARGS=start REMOTE=192.168.50.125:7700       # envia e inicia o servidor RPC na outra máquina (SSH do link.sh)
tools/mk llm bench --remote 192.168.50.125 --model large --device Vulkan1 --rpc-device Vulkan1/RPC0 --mem-limit-mib 3000
make llm ARGS=stop REMOTE=192.168.50.125:7700
```

O RODA **não inclui** o llama.cpp: o script o baixa (tag `b12321`, commit conferido), compila com Vulkan e RPC numa pasta
do projeto fora do git e o orquestra. Nada é instalado: o `glslc` e os cabeçalhos SPIR-V, se faltarem, vêm por
`apt download` e são extraídos em `.tools/root`. Os nomes de `--device` são os que o llama.cpp lista
(`.tools/llama.cpp/build/bin/llama-bench --rpc HOST:50052 --list-devices`). `--mem-limit-mib` põe o `llama-bench` num
escopo do systemd do usuário: numa máquina de pouca RAM, um modelo grande que exagere é encerrado sozinho, sem derrubar a
sessão. Opções e faixas: `tools/llm.sh --help`. **O RPC do llama.cpp não autentica nem cifra: só em cabo direto.**

Saída real (2026-11-12; Qwen2.5-14B Q4_K_M, 9 GB, que passa dos 6 GB da RTX 4050 e dos 8 GB da RX 5700):

```text
Bench do modo 3: Qwen2.5-14B-Instruct-Q4_K_M.gguf, 2 repetição(ões), ngl 99
  FALTA  só esta máquina (Vulkan1): o llama-bench falhou (com teto de 3000 MiB: pode ter sido encerrado por ele): llama_model_load_from_file_impl: failed to load model ...
  prompt        325.7 +-    7.2 tokens/s  esta + 192.168.50.125 (Vulkan1/RPC0)
  generate       21.0 +-    0.4 tokens/s  esta + 192.168.50.125 (Vulkan1/RPC0)
```

Com o modelo de 1 GB, que cabe na RTX 4050: 155,9 tokens/s sozinha e 61,4 dividida. Dividir por camadas compra memória,
não velocidade (parecer em [`VIABILIDADE.md`](VIABILIDADE.md)).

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

### `make win-package` — o RODA portátil para Windows (D-036)

```sh
make win-package                               # compila o roda.exe com MinGW e monta dist/roda-windows-x86_64-<commit>.zip
tools/winpkg.sh --exe build-win/roda.exe       # só monta o pacote com um roda.exe já compilado
tools/winpkg.sh --vulkan-headers .tools/vulkan-headers/usr/include   # com o backend Vulkan (a GPU local no Windows; D-043)
```

`tools/winpkg.sh`. Compila aqui no Linux, com o MinGW-w64 (`cmake/mingw-w64.cmake`, saída em `build-win/`), um `roda.exe` **estático**
(sem DLL) e monta um `.zip` com ele, o `roda-check.cmd`, os leia-me (pt e en, com a seção de segurança) e o `SHA256SUMS`; ao lado, o
`.sha256` do zip. **Nada é instalado**, nem aqui nem no Windows, e a **chave nunca entra** (teste `tools_winpkg`). No Windows: descompacte,
ponha o `roda.key` ao lado do `roda.exe` e rode o `roda-check.cmd` (só leitura): ele roda `info`, `selftest` e `bench` contra a outra
máquina (padrão `192.168.50.1:7700`) e grava **um** `roda-report-<data>.txt` na pasta. Hoje o Windows é só **cliente** (sem `roda serve`).
**Com os cabeçalhos do Vulkan** o `roda.exe` leva o backend Vulkan (a GPU local; a `vulkan-1.dll` só de `System32`, D-043): `winpkg.sh` os procura em
`.tools/vulkan-headers/usr/include` (ou na pasta de `--vulkan-headers`; os do `/usr/include` são do Linux e não valem na compilação cruzada). Sem eles, o pacote
sai **sem Vulkan** e o script avisa o comando que falta (`AVISO ... antes, ...`); pasta pedida sem `vulkan/vulkan.h` sai com 1 (`FALTA`). Para obtê-los sem instalar nada
(D-023): `mkdir -p .tools/vulkan-headers && cd .tools/vulkan-headers && apt download libvulkan-dev && dpkg -x libvulkan-dev_*.deb .`. O MinGW também vale se estiver em
`.tools/mingw-root/usr/bin`. Saída real (2026-11-16; compilado, **não executado no Windows**):

```text
pacote: dist/roda-windows-x86_64-c08a342-dirty.zip (1156274 bytes)
soma:   dist/roda-windows-x86_64-c08a342-dirty.zip.sha256
vulkan: sim (GPU local no Windows; compilado, NÃO testado no Windows)
No Windows: descompacte, ponha o roda.key ao lado do roda.exe e rode roda-check.cmd (só leitura; grava um relatório).
```

Saída anterior, sem Vulkan (2026-11-14):

```text
pacote: dist/roda-windows-x86_64-b46b573-dirty.zip (1144347 bytes)
soma:   dist/roda-windows-x86_64-b46b573-dirty.zip.sha256
No Windows: descompacte, ponha o roda.key ao lado do roda.exe e rode roda-check.cmd (só leitura; grava um relatório).
```

Conferido no **Wine 10** (não é Windows): o `roda-check.cmd` desse pacote listou a RX 5700 do desktop e o `selftest` passou nos 4
dispositivos. Opções: `--exe`, `--out`, `--jobs` (1 a 16), `--vulkan-headers`; `tools/winpkg.sh --help`.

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

### `make resumo` — a capacidade das máquinas conectadas, num Markdown para ler

```sh
make resumo                                  # só esta máquina
make resumo REMOTE=192.168.50.1:7700         # esta + a do cabo
make resumo REMOTE=192.168.50.1:7700 ARGS=--full    # roda antes o experimento completo (alguns minutos): a validação mais forte
tools/resumo.sh --remote 192.168.50.1:7700 --quick --out resumo-hoje.md
```

`tools/resumo.sh`. Grava `resumo-maquinas.md` na raiz do projeto (fora do git: `/resumo-*.md` no `.gitignore`), para ler (o preview de
Markdown do VS Code mostra as tabelas), guardar ou apagar. **Não é higienizado** (tem IPs e nomes); para publicar, `make report`. O arquivo:

- **No topo:** versão, a outra máquina (respondeu ou não) e **qual validação foi usada**. Do mais forte ao mais fraco: com `--full`, o
  experimento completo rodado agora (cargas L1 a L5, só GPUs); senão, o experimento completo mais novo de `experiments/` (sem falhas e, com
  `REMOTE`, com as cargas remotas; avisa se é de outro commit ou tem mais de 7 dias); sem nenhum, só o teste rápido, com a sugestão do `--full`.
- **Tabelas:** dispositivos (id, nome, tipo, memória, driver), prova de cálculo (✅/❌, tempo, erro), gemm 1024 de cada GPU (GFLOP/s) e
  **"sua placa sozinha × todas juntas"** em duas cargas (muito cálculo e muito dado), com o ganho sobre cada GPU e uma linha de leitura.
- **Experimento completo:** as medidas do `summary.md` escolhido (teto de sobreposição, ruído, cargas, falhas).
- **As máquinas por dentro:** CPU, memória e energia das placas (padrão D-040); a outra pelo SSH do RODA.
- **No fim, recolhida em `<details>`:** a saída completa de cada comando.

Segue a regra de precedência (D-041): cada passo anterior que falta vira um aviso **FALTA** no arquivo e uma linha
`FALTA ...: antes, <comando> (<por quê>)` na tela, e o resto continua. Saída real (2026-11-15, notebook + desktop pelo cabo, ~30 s):

```text
resumo gravado em resumo-maquinas.md (308 linhas)
```

e, com um servidor que não responde:

```text
FALTA  o roda serve em 192.168.50.99:7700: antes, make link-remote (inicia o servidor no desktop pelo SSH) e confira o cabo com make link
```

A tabela do ganho, do mesmo dia (uma rodada; a RTX 4050 do notebook oscila entre rodadas, e o "compensa" pode mudar de uma vez para outra):

```text
| dispositivo | sozinho (ms) | ganho de todas juntas sobre ele |
|---|---:|---:|
| `vulkan:0` Intel(R) Graphics (RPL-P) | 369.3 | 2.45x |
| `vulkan:1` NVIDIA GeForce RTX 4050 Laptop GPU | 257.6 | 1.71x |
| `remote:1` 192.168.50.125:7700/vulkan:0 AMD Radeon RX 5700 (RADV NAVI10) | 1603.4 | 10.62x |
| **todas as GPUs juntas** | **151.0** | |
```

Opções: `--remote`, `--key`, `--out`, `--quick` (sem as medidas rápidas), `--full` (experimento completo antes), `--experiments`, `--roda`;
`tools/resumo.sh --help`. Sai 0 com o arquivo (mesmo com `FALTA` dentro), 1 sem o binário (diz "antes, make"), 2 com opção errada.

### `make report` — um arquivo com tudo

```sh
make report LABEL=desktop-rx5700                    # inventory/<data>-desktop-rx5700-relatorio.md
make report LABEL=teste ARGS=--quick                # segundos; pula os testes (os números do bench não valem)
make report LABEL=desktop-rx5700 BENCH_REPEAT=30    # bench com 30 rodadas medidas
sh tools/report.sh --help
sh tools/report.sh --ficha-from inventory/ARQUIVO-relatorio.md   # só a ficha de um relatório que já existe (sem binário, sem rodar nada)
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

**A ficha (D-062).** Antes das seções, o relatório traz um **resumo**, derivado só do texto delas (nenhuma coleta nova): o código (e se o
commit estava com alterações não commitadas), o sistema, os dispositivos (**GPU de verdade** ou **por software**), a saída de cada etapa, o
`ctest` (passaram, falharam, pulados), o `selftest` por dispositivo, o bench e a lista **"Não testado ou com limite"**: nenhuma GPU de verdade
exercitada, GPU de verdade sem `PASS`, testes pulados, `--quick`, backend fora, avisos do preflight e a linha fixa de que o relatório nunca
usa `--remote`. As seções seguem inteiras: são a evidência. A ficha **não conclui nada sobre desempenho** e **não** marca nenhuma GPU como
suportada no `hardware-matrix.md`; só diz o que falta. Ela **lê o texto** que `roda info`, `ctest` e `selftest` imprimem: se um formato mudar, a ficha erra (os testes alimentam o parser com relatórios de formato real). Saída real, de `--ficha-from` sobre o relatório gerado neste container
(sem GPU de verdade; o texto do programa é em inglês e o da ficha em português):

```text
## Ficha (resumo; o resto deste arquivo é a evidência)

- **Código:** roda 0.1.0-dev (commit 451c0a7-dirty, GNU 13.3.0, Release) **COM alterações não commitadas: o commit não reproduz este código**
- **Sistema:** Ubuntu 24.04.5 LTS (kernel 6.18.44-fc-v726)
- **Dispositivos (2):**
  - cpu:0: Intel(R) Xeon(R) Processor @ 2.10GHz [x86_64, 4 cores, 4 threads]: CPU; driver roda reference kernels (C++)
  - vulkan:0: llvmpipe (LLVM 20.1.2, 256 bits): GPU POR SOFTWARE (a CPU emulando); driver llvmpipe Mesa 25.2.8-0ubuntu0.24.04.5 (LLVM 20.1.2)
- **Etapas:** as 5 saíram com 0
- **Inventário:** 3 de 15 comando(s) sem saída 0 (normal quando faltam ferramentas como lspci)
- **Testes:** não rodaram (--quick)
- **Selftest:** PASS em 2 dispositivo(s)
- **Bench:** 3 rodada(s) por fase; conferência PASS em 2 e FAIL em 0; maior cv entre as fases: 26% (mediana, desvio e cv de cada fase na seção)
- **Não testado ou com limite (leia antes de concluir qualquer coisa):**
  - Nenhuma GPU de verdade foi exercitada: só CPU e, se houver, GPU por software (llvmpipe/lavapipe, que não é RADV nem NVIDIA). Nada aqui vale para uma placa.
  - Teste completo e bench completo pulados (--quick): os números do bench NÃO valem como medida.
  - Preflight com 2 aviso(s): sem /dev/dri/renderD*: o driver da GPU não carregou (veja 'lspci -nnk' e as mensagens do kernel); lspci ausente (pacote pciutils): não dá para listar as GPUs pelo PCI
  - Pela rede: este relatório nunca usa --remote; nada foi medido pela rede nem em outra máquina.
```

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

### `make split` — uma tarefa cortada entre dispositivos (D-011, A1 e A4)

```sh
make split                                      # 4 Mi floats, um pedaço por dispositivo, pesos iguais
make split WEIGHTS=speed ARGS=--gpu-only        # pesos proporcionais à velocidade de cada um sozinho
make split ELEMENTS=16000000 PARTS=8            # 8 pedaços em rodízio entre os dispositivos
tools/mk split --elements 100000 --parts 3 --repeat 5 --json
```

Roda UMA tarefa de saxpy inteira em cada dispositivo sozinho e depois cortada em pedaços contíguos, executados em
paralelo e remontados no host (a conferência do resultado inteiro roda **depois** da janela medida). Uma rodada de
aquecimento por caso é descartada. Saída real no container (só `cpu:0`; `--parts 3` põe os 3 pedaços no mesmo
dispositivo, que os roda em sequência, só para testar a montagem):

```text
  n=100000    cpu:0 0.8 ms, split 0.3 ms (3,06x)
  n=1000000   cpu:0 7.7 ms, split 4.5 ms (1,74x)
  n=4194304   cpu:0 29.4 ms, split 27.5 ms (1,07x)
```

**Como não ler:** esse "ganho" no mesmo dispositivo **não é paralelismo**: some quando o tamanho cresce, o que é o padrão
de um efeito de cache (inferência, não medida com contadores; D-016). Só a comparação entre dispositivos diferentes, com
tamanhos maiores que as caches, diz algo. Aqui não há um segundo dispositivo para testar isso.

### `make plan` — onde cada estágio de uma carga roda, pela memória (D-042)

```sh
make plan STAGES='text-encoder:14612:1000:once:8 diffusion:20484:2000:loop:100 vae:1404:3000:once' LINK_MIB_S=100
make plan STAGES='diffusion:20484:2000:loop' MEASURE=1 ARGS='--disk-path ~/models/ltx-2.5-22b.safetensors'
roda plan --stage text-encoder:14612:1000:once:8 --stage diffusion:20484:2000:loop:100 --stage vae:1404:3000:once --link-mib-s 100 --json
```

Campos de `--stage`: `NOME:PESOS_MIB:PICO_MIB:once|loop[:SAIDA_MIB]` (até 16; tamanhos em MiB inteiros, de 0 a 1 048 576). `once` roda uma vez e descarrega (um codificador de texto): não disputa
memória com os estágios em `loop`, cujos pesos ficam residentes (os passos da difusão). `--link-mib-s` (1 a 1 000 000) é a banda entre local e remoto, só para dar tempo às passagens pela rede.
O comando **confere se pesos e pico cabem** em algum dispositivo (os locais e os de `--remote`), diz **o que não cabe e quantos MiB são trazidos de novo a cada execução** (o caso do
ComfyUI com "dynamic VRAM loading", H-049), conta os bytes que atravessam a rede e avisa que o arquivo do modelo precisa estar na máquina remota (o RODA ainda não copia modelos).
**Não estima tempo de cálculo** (isso pede os FLOPs do modelo) e **não divide um estágio entre dispositivos** (o corte por camadas ainda não existe aqui). Regras de escolha em `include/roda/plan.hpp`;
os dispositivos por software contam como "CPU e RAM", um por lado. Saída real (2026-11-16, **neste contêiner**: só CPU e lavapipe, então tudo cai no mesmo dispositivo; o cenário do dono, com a RTX 4050 e a RX 5700, está no teste
`test_plan` e **não foi rodado nas máquinas dele**):

```text
Plan: memory and bytes moved only (no compute-time estimate)
Devices considered:
  vulkan:0     local  cpu  14478.9 MiB
Stages:
  text-encoder   once -> vulkan:0   DOES NOT FIT
      does not fit in any device (15612 MiB needed, most room 14479 MiB on vulkan:0): 13479 MiB stay resident, 1134 MiB are brought in again on every run
  diffusion      loop -> vulkan:0   DOES NOT FIT
      does not fit in any device (22484 MiB needed, most room 14479 MiB on vulkan:0): 12479 MiB stay resident, 8006 MiB are brought in again on every run
  vae            once -> vulkan:0   fits
      1404 MiB of weights and 3000 MiB of working memory fit in the 14479 MiB left on vulkan:0 (CPU and RAM: slower than a GPU)
Note: stage 'text-encoder' does not fit: 1134 MiB are brought in again on every run (the weights move, not only the results)
Note: stage 'diffusion' does not fit: 8006 MiB are brought in again on every run (the weights move, not only the results)
Note: this plan checks memory and counts bytes moved; it does not estimate compute time
```

**`--measure` (`MEASURE=1`):** mede cada dispositivo com um GEMM 1024³ (GFLOP/s) e uma escrita de 64 MiB da RAM no dispositivo (MiB/s), três rodadas e a mediana. O plano então **prefere o mais rápido
entre as placas locais que cabem** e diz **quanto tempo leva só mover os pesos** que não couberam. Num dispositivo remoto, a banda de escrita é a **da rede** e serve de `--link-mib-s` se você não deu um.
**Disco:** pesos maiores que a RAM da máquina (o orçamento do dispositivo de CPU local) não ficam no cache do sistema: cada execução os lê do **disco**, e é ele que limita (o seu caso: 8 GB de RAM e ~35 GB de
pesos). `--disk-path ARQUIVO` mede a leitura sequencial de até 3 janelas de 128 MiB do arquivo (de preferência o próprio modelo), sem sobreposição e soltando o cache com `posix_fadvise`: **melhor esforço, o número
pode sair otimista**; `--disk-mib-s N` dá o valor à mão. Com o disco, o tempo mostrado é o do **menor** entre o disco e a escrita no dispositivo; sem ele, para pesos que passam da RAM o tempo é um **piso** e a saída diz isso.
No Windows `--disk-path` lê **sem o cache do sistema** (`FILE_FLAG_NO_BUFFERING`; D-049), mas esse código **só foi compilado (MinGW), nunca rodado no Windows**: se a medida parecer boa demais, use `--disk-mib-s`. Num dispositivo **remoto**, o custo de trazer pesos é o do disco e da RAM **da outra máquina**, que daqui não se mede: o tempo fica "desconhecido". O custo do cálculo
continua fora. Saída real (2026-11-16, neste contêiner; o "GPU" é o lavapipe, então a escrita é a banda da RAM; o disco é o deste contêiner; arquivo de 300 MiB de dados aleatórios):

```text
Plan: memory and bytes moved only (no compute-time estimate)
Devices considered:
  vulkan:0     local  cpu  14478.9 MiB  3.7 GFLOP/s, 5586 MiB/s host to device
Disk read: 2395 MiB/s (3 window(s), 300.0 MiB read; the system cache was dropped on a best-effort basis, so this may be optimistic)
Stages:
  diffusion      loop -> vulkan:0   DOES NOT FIT
      does not fit in any device (22484 MiB needed, most room 14479 MiB on vulkan:0): 12479 MiB stay resident, 8006 MiB are brought in again on every run
      moving those weights takes ~3.3 s per run: read from disk and written to the device (compute time not included)
Note: stage 'diffusion' does not fit: 8006 MiB are brought in again on every run (the weights move, not only the results); reading them from disk and writing them to the device takes 3.3 s per run
Note: this plan checks memory and counts bytes moved; it does not estimate compute time
```

### `make layers` — um MLP cortado por camadas entre dispositivos (modo 3, D-045)

```sh
make layers WIDTHS=512,512,512,512 ROWS=256 MICRO_ROWS=16 DEVICE_MIB=3
roda layers --widths 512,512,512,512 --rows 256 --micro-rows 16 --device-mib 3 [--measure] [--gpu-only] [--json]
```

`roda layers --widths W0,W1,...,Wn` gera um MLP aleatório (camada *i*: Wi → Wi+1, ReLU menos na última), **corta por camadas** entre os dispositivos (locais e `--remote`) e roda um lote, conferindo o resultado contra uma **referência independente no host**
(laços ingênuos em double; erro relativo ≤ 1e-3, senão sai 1). Diferente do modo 2 (`ResidentModel`, cada dispositivo guarda o modelo **inteiro**), aqui cada dispositivo guarda **só um trecho contíguo de camadas**: o que conta é a **soma** das memórias, e o lote atravessa os dispositivos em
**pipeline de micro-lotes**. A colocação (`plan_layer_split`, função pura) enche o dispositivo **mais rápido** até a memória dele acabar (pesos, vieses e as ativações de um micro-lote), depois o seguinte; se tudo cabe num só, **só ele** é usado. `--measure` mede cada dispositivo para ordenar;
`--device-mib N` limita a memória de **cada** dispositivo (só neste comando) para mostrar o corte numa máquina com memória de sobra. `--micro-rows` (padrão 256) é o tamanho de micro-lote para o qual o corte reserva memória; o `forward` **nunca** usa menos micro-lotes que `ceil(linhas / micro-rows)`.
**Limites:** só float32 e camadas densas; **não refaz o corte se um dispositivo cai no meio** (devolve o erro); não escolhe o micro-lote pela rede; a velocidade vem do `--measure` (ou da ordem dos dispositivos). C e Python **ainda não têm** esta API. Saída real (2026-11-16, **neste contêiner**: `cpu:0` e o `vulkan:0` por software; `--device-mib 3` obriga o corte; **não são as suas placas**):

```text
Layer split: 3 layer(s) of a 512-wide MLP cut into 2 stage(s)
  cpu:0      layers 0-1  weights 2.0 MiB  activations of 16 rows 0.1 MiB
  vulkan:0   layers 2-2  weights 1.0 MiB  activations of 16 rows 0.1 MiB
forward of 256 rows: 73.2 ms (micro-batches: automatic; never fewer than 16, so none has more than 16 rows)
checked against a host reference: max relative error 7.77e-05
```

### `make apply` — executar o plano inteiro: medir, planejar, levar o modelo e planejar de novo (D-048)

```sh
make apply REMOTE=192.168.50.1:7700 STAGES="text:8:8:once unet:64:32:loop" MODELS="unet=unet.safetensors text=te.gguf" LOCAL_MIB=16
roda --remote 192.168.50.1:7700 --key-file roda.key apply --stage text:8:8:once --stage unet:64:32:loop --model unet=unet.safetensors --model text=te.gguf [--dry-run] [--force]
```

`roda apply` junta o que antes eram passos separados: (1) mede os dispositivos e calcula a colocação; (2) para cada `--model ESTÁGIO=ARQUIVO`, se o estágio ficou num **servidor**, envia o arquivo à pasta de modelos dele (nome do arquivo, soma SHA-256 conferida lá, **retoma** um envio cortado) e, se ficou **aqui**, só confere que o arquivo existe;
(3) planeja de novo com o **disco do servidor medido de lá**. `--dry-run` diz o que enviaria e não envia nada; um arquivo que o servidor já tem **com o mesmo tamanho** não é reenviado, **sem comparar o conteúdo** (a saída diz isso; `--force` reenvia, `FORCE=1`). Todos os arquivos locais são conferidos **antes** de copiar qualquer um.
`--local-mib N` (`LOCAL_MIB`; também no `plan`) limita a memória dos dispositivos **locais** só no plano, para mostrar uma máquina pequena. **Não inicia o ComfyUI nem o llama.cpp:** o RODA ainda não fala com eles; "executar" termina com o modelo na máquina do estágio e o plano final impresso. O servidor precisa de `--model-dir`
(sem ele, a mensagem diz o passo anterior). Saída rodada em 2026-11-16, **neste contêiner** (`--local-mib 16` faz o estágio de 64 MiB não caber aqui; as duas "máquinas" são este mesmo contêiner e só têm CPU/lavapipe, **não** são as suas placas; a primeira linha vai para o erro padrão):

```text
    unet: sent 4.8 MiB of 4.8 MiB (100%)
Apply: 1) plan with the devices measured, 2) bring each model to the machine its stage runs on, 3) plan again with that server's disk measured

Step 1 of 3, the plan before copying:
  text           -> cpu:0      fits
  unet           -> remote:1   fits

Step 2 of 3, the models:
  unet           sent 'unet.safetensors' (4.8 MiB) to remote:1; the server checked the sha256 and the size
  text           te.gguf (0.0 MiB) stays here: stage runs on cpu:0, nothing to copy

Step 3 of 3, the plan with the servers' disks measured:
Plan: memory and bytes moved only (no compute-time estimate)
Devices considered:
  cpu:0        local  cpu  16.0 MiB
  remote:1     remote cpu  14478.9 MiB
Remote disk read (remote): 1756 MiB/s on 'unet.safetensors'
Stages:
  text           once -> cpu:0      fits
      8 MiB of weights and 8 MiB of working memory fit in the 16 MiB left on cpu:0 (CPU and RAM: slower than a GPU)
  unet           loop -> remote:1   fits
      64 MiB of weights and 32 MiB of working memory fit in the 14479 MiB left on remote:1 (CPU and RAM: slower than a GPU)
Network: text -> unet moves 0.0 MiB (0.00 s at the given bandwidth)
Note: stage 'unet' runs on remote:1, a device on another machine: the model file must already be there (copy it with 'roda model-put')
Note: this plan checks memory and counts bytes moved; it does not estimate compute time
```

### `make model-put` — enviar um modelo ao servidor, com a soma conferida lá (D-044)

```sh
make serve LISTEN=192.168.50.1:7700 MODEL_DIR=~/modelos MAX_MODEL_GIB=64      # no desktop: aceita gravar modelos em ~/modelos
make model-put REMOTE=192.168.50.1:7700 FILE=ltx-2.5-22b.safetensors NAME=ltx-22b.safetensors   # no notebook (se cair, rode de novo: retoma)
roda --remote 192.168.50.1:7700 --key-file roda.key plan --measure --remote-model ltx-22b.safetensors --stage ...
```

`roda model-put --file ARQUIVO [--name NOME] [--no-resume]` envia o arquivo em pedaços; o servidor grava num parcial (`.part-NOME`) e **só publica** o arquivo se o **tamanho** e a **soma SHA-256 do arquivo todo** batem. **Retomada (D-047):** se a conexão cai, o parcial **fica** no servidor e o
próximo `model-put` do mesmo nome continua dele, depois de conferir que os bytes que o servidor tem são **o começo do seu arquivo** (compara a soma; senão recomeça); `--no-resume` (`NO_RESUME=1`) sempre recomeça. A retomada poupa a **rede**, não a leitura do começo local. **Cota (D-047):** `roda serve --model-quota-gib Q` (`MODEL_QUOTA_GIB=Q`, 1 a 16384, padrão sem cota)
limita a soma da pasta de modelos (publicados e parciais, mais o envio novo; o arquivo que será substituído não conta). Só funciona com um servidor iniciado com `--model-dir` (sem ele, a mensagem diz o passo anterior). Um arquivo de mesmo nome é substituído. **Segurança:** é a primeira operação que escreve no disco do servidor;
veja a seção da rede em `SECURITY.md` (pasta única, nome validado, limite de tamanho, cota opcional, espaço livre, 0600; **sem cota os parciais se acumulam**; os arquivos vão em claro).
No plano: `--remote-model NOME` pede ao servidor que meça a leitura do **disco dele** nesse arquivo, e `--measure` passa a pedir a banda dos dispositivos **dele** (medida lá), separada da escrita pela rede. Exemplo rodado em 2026-11-16 (contêiner, dois processos em loopback: o "remoto" é esta mesma máquina, então rede e disco são da RAM e do disco daqui, **não os do cabo**):

Retomada (exemplo rodado em 2026-11-16, **neste contêiner**, servidor com `--model-quota-gib 1`; o parcial de 15 MiB foi **posto à mão** com `head -c` para simular a queda; a saída é do programa):

```text
  sent 40.0 MiB of 40.0 MiB (100%)
resumed from the 15.0 MiB the server already had
sent 'm.bin' as 'ltx-test.safetensors' to remote:0; the server checked the sha256 and the size before publishing it
```

Um envio inteiro, sem retomada:

```text
  sent 40.0 MiB of 40.0 MiB (100%)
sent 'm.bin' as 'ltx-test.safetensors' to remote:0; the server checked the sha256 and the size before publishing it

  vulkan:0     local  cpu  14478.9 MiB  3.4 GFLOP/s, 5276 MiB/s host to device
  remote:1     remote cpu  14478.9 MiB  3.4 GFLOP/s, 4622 MiB/s host to device (measured on the server)
Network write to the remote device(s): 584 MiB/s
Remote disk read (remote): 2326 MiB/s on 'ltx-test.safetensors'
```

### `make stability` — modo longo (Fase 1)

```sh
make stability SECONDS_RUN=600 DEVICE=vulkan:0 ARGS=--json     # 10 minutos num dispositivo
make stability SECONDS_RUN=5 DEVICE=cpu:0                      # rápido, para conferir que funciona
RODA_SYSFS_ROOT=/caminho/de/teste tools/mk stability --device cpu:0 --seconds 1
```

Saxpy em laço por S segundos em cada dispositivo, **conferindo cada resultado**. Relata iterações, erros, se o
dispositivo se perdeu, a vazão do primeiro décimo contra o último e os sensores do sysfs (temperatura de
`class/hwmon` e o clock ativo do `amdgpu`; numa **GPU** só os do mesmo ID PCI `vendor:device`, H-022; na CPU, todos). Saída real no container (`cpu:0`, 2 s):

```text
cpu:0  13th Gen Intel(R) Core(TM) i5-13420H [x86_64, 8 cores, 12 threads]
  (CPU, roda reference kernels (C++))
  iterations: 534 in 2.0 s (266.9/s), errors: 0
  throughput, first tenth -> last tenth: 50 -> 55 iterations (+10.0%)
  hwmon/coretemp/temp1         min 46.0  mean 46.0  max 46.0 C (2 samples)
```

**Como ler:** o +10% aqui é o **aquecimento do programa** no primeiro décimo, não térmica; numa GPU, uma queda que se
repete e acompanha o clock é que indica estrangulamento. Numa GPU, o `stability` associa cada `hwmon` e cada carta `drm` ao dispositivo
comparando `device/vendor` e `device/device` com o ID PCI que o Vulkan informa; sem casamento, diz `none found for PCI id`
(a NVIDIA proprietária no Linux costuma não expor temperatura no sysfs). **Limites:** duas placas do mesmo modelo
continuam indistinguíveis; o casamento só foi exercitado com árvore falsa e com o llvmpipe (ID 0), não numa GPU real
(D-016, H-022). O nome da variável do Makefile é `SECONDS_RUN` porque `SECONDS` é do próprio make.

### `make experiment` — etapa 0 e cargas L1 a L4 do plano D-011

```sh
make experiment LABEL=desktop-rx5700 ARGS=--gpu-only      # local, só GPUs reais
make experiment LABEL=notebook REMOTE=192.168.0.10:7700 ARGS=--gpu-only      # também com a máquina do `make serve`
tools/mk experiment --label teste --loads L2,L4 --repeat 1 --noise-repeat 2  # rápido, para conferir que funciona
tools/experiment.sh --dry-run --remote 10.0.0.2:7700 --key-file roda.key     # só o plano, sem binário
```

Roda numa chamada o que D-011 manda medir e grava, em `experiments/<nome>-<data>/` (fora do git), tudo
higienizado pelo `sanitize.sh`: `info.json`, `bench.json` (inclui o **teto de sobreposição**),
`noise_L2_local.json` (o **ruído**, com `--noise-repeat` rodadas, padrão 10), `L1..L4_local.json`
(cada carga com os dispositivos desta máquina) e `L1..L4_remote.json` (com os de um `roda serve`),
`commands.log` (comando, código de saída, segundos) e `summary.md` (teto por dispositivo, maior
coeficiente de variação, melhor dispositivo e ganho de cada carga, falhas). Cargas: L1 256 tarefas de
262144 floats, L2 32 de 1048576, L3 4 de 16777216, L4 32 de 1048576 com 32 passadas, e L5 (só com `--loads L5`)
16 tarefas de GEMM 256^3 (dispositivo sem gemm é pulado). Uma execução que
falha **não** interrompe as outras: aparece no `summary.md` e o código de saída é 1. `--remote` precisa
de `--key-file` (o `make` usa `KEY`); `RODA_EXPERIMENT_TIMEOUT` (segundos por execução, padrão 900) evita
travar numa GPU em mau estado. O script **não decide nada**: os limiares de D-011 (10% e 20%) são
palpite e quem lê o resultado é você. Saída real do `summary.md` no container (só `cpu:0`,
`--loads L2,L4 --repeat 1 --noise-repeat 2`; números sem valor como medida):

```text
- cpu:0: 19.6%                      # teto de sobreposição (bench)
- maior cv: 0.0844                  # ruído: diferenças menores que isso não contam
| L2_local.json | cpu:0 | 1.28 |    # ganho do conjunto sobre o melhor sozinho
| L4_local.json | cpu:0 | 0.97 |
```

Aqui "1,28×" para um conjunto que é o mesmo dispositivo mostra o ruído (cv ~8% com 1 a 2 rodadas), que é o
motivo de a etapa 0.2 existir. Limites: a carga L4 repete o mesmo kernel (a L5 é a limitada por cálculo); os números
deste exemplo são do container. O experimento rodado nas duas máquinas está em [H-013](HISTORICO.md#h-013).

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

Sem redirecionar, num terminal, ele fica lendo da entrada padrão; desde 2026-11-18 avisa isso no stderr (a saída colada está como foi
impressa, num terminal de verdade, com a entrada `abc` e Ctrl+D):

```text
sanitize.sh: lendo da entrada padrão (Ctrl+D termina); o uso normal é: tools/sanitize.sh < bruto.txt > limpo.txt
abc
abc
```

### `make docs` — a versão em inglês de cada documento principal está em dia? (D-030)

```sh
make docs                               # check: só leitura; sai 1 se uma tradução falta ou ficou para trás
tools/mk docs list                      # fonte -> tradução
tools/mk docs stamp docs/USO.md         # DEPOIS de atualizar docs/en/USO.md: regrava a soma da fonte
tools/mk docs stamp                     # o mesmo para todos
```

`tools/docs.sh`. A fonte é o português; a versão em inglês de `X.md` mora em `docs/en/X.md` e a primeira linha dela guarda o
sha256 da fonte no momento da tradução. O `check` (também o teste `docs_english_current`, dentro do `make check`) falha se a
tradução não existe, se a fonte mudou depois dela, se falta o link de um lado para o outro, se há arquivo órfão em
`docs/en/` ou se os blocos `sh` não têm os **mesmos comandos** nos dois idiomas (alvos do `make`/`tools/mk`, opções `--x`,
variáveis `NOME=` e caminhos `tools/...`; comentários, `<...>` e valores livres não contam). O `stamp` só escreve a primeira linha de arquivos de `docs/en/`. Saída real neste container, depois de mudar uma
linha de `docs/USO.md` sem tocar na tradução (o script sai com 1; pelo `make`, o make repassa a falha):

```text
Documentos principais e a versão em inglês (D-030)
  OK     README.md -> docs/en/README.md
  OK     CONTRIBUTING.md -> docs/en/CONTRIBUTING.md
  OK     SECURITY.md -> docs/en/SECURITY.md
  FALTA  docs/en/USO.md: DESATUALIZADA: docs/USO.md mudou depois da tradução. Atualize o inglês e rode: tools/mk docs stamp docs/USO.md
  OK     docs/CONECTAR.md -> docs/en/CONECTAR.md
  OK     docs/cabo-direto.md -> docs/en/cabo-direto.md
  OK     docs/rede.md -> docs/en/rede.md
  OK     docs/FERRAMENTAS.md -> docs/en/FERRAMENTAS.md

1 item(ns) faltando. A tradução vai no mesmo commit que a mudança da fonte.
```

**Limite:** a soma prova que alguém rodou o `stamp` depois da última mudança da fonte; o `stamp` não lê o texto. Só os comandos
dos blocos `sh` são comparados: a prosa e a saída colada (blocos `text`) não são, e uma tradução carimbada sem atualizá-las
ainda passa. Testes: `tools_docs_*`.

### `make docs-pdf` — a ficha técnica em PDF

```sh
make docs-pdf        # docs/ficha-tecnica/ficha-tecnica.tex -> ficha-tecnica.pdf (duas passadas do pdflatex)
```

A ficha técnica reúne a matemática e o modelo de execução que o RODA usa, ligados ao código: ponto flutuante (IEEE 754, fp16, bf16,
erro de somas), as operações (saxpy, gemm, reduce, dense, MLP, o corte do gemm em blocos), o modelo de execução na GPU, desempenho (roofline,
teto de sobreposição, Amdahl), a divisão entre placas (pesos por velocidade, o corte de 8×, as políticas `cost` e `hedge`), estatística,
concorrência e sincronização (SO, Vulkan, rede), o protocolo (quadro, aperto de mão, HMAC, SHA-256), energia, e as referências para estudar.
O `.tex` e o `.pdf` vão para o git; os temporários do LaTeX não. Sem o `pdflatex`, o alvo diz o que instalar (D-041). Saída real
(2026-11-15):

```text
PDF: docs/ficha-tecnica/ficha-tecnica.pdf
```

## Testes e conferência

| Comando | O que faz |
|---|---|
| `make test` / `make test TEST='conformance\|cli'` | CTest; pulado = hardware ausente |
| `make test-help` | lista os testes sem rodar |
| `make check` | GCC Release + Clang Debug + sem Vulkan, todos com `-Werror` e testes (~1 min) |
| `make tsan` | ThreadSanitizer no runtime, no núcleo, no modelo por camadas (`layered`, com `readmit` em thread paralela a `forward`) e na CLI (sem Vulkan), em `build-tsan/` |
| `make vk-validate` | conformidade Vulkan sob as validation layers, com e sem staging (`tools/vk-validate.sh`) |

`make vk-validate` precisa do pacote `vulkan-validationlayers`; sem ele, avisa e sai com 1. **Sem instalar nada:** extraia o
pacote numa pasta do projeto (`apt download vulkan-validationlayers` e `dpkg -x vulkan-validationlayers_*.deb .tools/root`); o
alvo usa `.tools/root` sozinho (ou a pasta de `RODA_VK_LAYER_ROOT`) quando as camadas do sistema não existem.

## Variáveis do Makefile para rede

| Variável | Padrão | Efeito |
|---|---|---|
| `REMOTE` | vazio | `host:porta` de um `roda serve`; info/selftest/bench/spread passam a usá-lo |
| `KEY` | `roda.key` | arquivo da chave (keygen, serve e REMOTE) |
| `REMOTE_TIMEOUT_MS` | vazio (30000 no `roda`) | prazo de cada pedido ao `REMOTE`, 500 a 600000 ms (`--remote-timeout-ms`); sem `REMOTE` dá erro |
| `REMOTE_RECONNECT_S` | vazio (0 = nunca) | depois de uma queda, tenta reconectar ao `REMOTE` por até tantos segundos, 0 a 3600 (`--reconnect-s`; D-022): **a operação que viu a queda falha e os buffers de antes morrem** (`device_lost`); no runtime o dispositivo fica **suspenso** e as tarefas dele esperam em vez de falhar; o cabo corta (padrão), o Wi-Fi pode esperar; sem `REMOTE` dá erro; só provado com um servidor derrubado e religado no teste, **não no Wi-Fi real**; Python: `Context(reconnect_s=N)`; C: `roda_set_reconnect` |
| `ITERS` | vazio (1) | passadas do saxpy por tarefa no `make spread` (`--iters`, 1 a 64) |
| `LISTEN` | `127.0.0.1:7700` | endereço do `make serve` |
| `MODEL_DIR` | vazio (não aceita) | pasta onde o `make serve` aceita gravar arquivos de modelo de clientes autenticados (`--model-dir`, D-044) |
| `MAX_MODEL_GIB` | vazio (64 no `roda`) | maior arquivo de modelo aceito, 1 a 1024 GiB (`--max-model-gib`) |
| `MODEL_QUOTA_GIB` | vazio (sem cota) | cota da pasta de modelos, 1 a 16384 GiB (`--model-quota-gib`) |
| `FILE`, `NAME` | vazios | `make model-put`: o arquivo local e o nome dele no servidor (vazio = o nome do arquivo) |
| `MODELS`, `DRY_RUN`, `FORCE`, `LOCAL_MIB` | vazios | `make apply`: os `ESTÁGIO=ARQUIVO` (lista separada por espaço), `--dry-run`, `--force` e `--local-mib`; `LOCAL_MIB` também vale no `make plan` |
| `NO_RESUME` | vazio | `make model-put`: qualquer valor liga `--no-resume` (recomeça do zero em vez de retomar) |
| `IDLE_TIMEOUT_S` | vazio (600 no `roda`) | segundos sem pedido até o `make serve` fechar uma conexão, 0 a 86400; 0 = nunca (`--idle-timeout-s`). Queda de energia ou de cabo derruba as duas pontas em ~25 s pelo keepalive, com qualquer valor |
| `PYTHON` | `.venv/bin/python` se existir, senão `python3` | interpretador do `make ml-demo` |
| `ROLE` | vazio (`client`) | papel desta máquina no `make link`: `server` ou `client` |
| `IFACE` | vazio (detectada) | porta de cabo do `make link` (`--iface`) |
| `PEER` | vazio (`192.168.50.1`/`.2` pelo papel) | IP da outra ponta no `make link` (`--peer`) |

## Variáveis de ambiente do `roda`

| Variável | Efeito |
|---|---|
| `RODA_LOG` | `error`, `warn` (padrão), `info`, `debug` |
| `RODA_VULKAN_LIBRARY` | caminho do loader (padrão `libvulkan.so.1` no Linux; `vulkan-1.dll`, só de `System32`, no Windows) |
| `RODA_VULKAN_FORCE_STAGING=1` | nunca mapeia buffers Vulkan; toda cópia passa por staging |
| `RODA_VULKAN_WINDOW_BYTES=N` | janela menor do kernel (só diminui); para testar a divisão de buffers grandes |
| `RODA_VULKAN_ASSUME_WRITE_COMBINED=1` | trata os buffers mapeados do Vulkan como memória sem cache de CPU (a VRAM mapeada do RADV): a leitura passa por um intermediário com cache em vez do `memcpy` direto. Exercita em qualquer driver o caminho de leitura da RX 5700 (teste `conformance_vulkan_write_combined`; D-031). Reproduz a escolha de caminho, não o desempenho |
| `RODA_VULKAN_NO_GEMM=1` | o Vulkan recusa o gemm e anuncia `gemm=no`: testa o caminho "dispositivo sem a operação"; saída de emergência para um driver que calcule errado |
| `RODA_VULKAN_NO_GEMM_HALF=1` | o mesmo para o gemm em fp16 e bf16 (`gemm_f16=no gemm_bf16=no`); o `cpu:0` continua com os dois |
| `RODA_VULKAN_NO_DENSE=1` | o mesmo para a camada densa (`dense=no`; D-034): o `mlp_chain` lista o dispositivo como `skipped`; o `cpu:0` continua com ela |
| `RODA_VULKAN_NO_DENSE_HALF=1` | o mesmo para a camada densa em fp16 e bf16 (`dense_f16=no dense_bf16=no`; D-066): a base recusa com `not_supported` antes de chegar ao Vulkan; o `cpu:0` continua com elas |
| `RODA_SYSFS_ROOT=PATH` | onde o `stability` lê sensores (padrão `/sys`); os testes apontam para uma árvore falsa |
| `RODA_MEASURE_GEMM_DIM=N` | **só para testes:** a dimensão do GEMM da medição de dispositivo, 16 a 1024 (padrão 1024). Com um GEMM pequeno a medição acaba em milissegundos mesmo sob ASan/TSan, mas o GFLOP/s que sai **não significa nada**; valor ruim é ignorado (D-053) |
| `RODA_STABILITY_CORRUPT_ITER=I` | só para teste: estraga a iteração I do `stability`, e a conferência tem de contar um erro |
| `RODA_SPLIT_CORRUPT_PIECE=I` | só para teste: estraga o pedaço I do `split`, e a conferência do resultado montado tem de falhar |
| `RODA_SPREAD_CORRUPT_TASK=I` | só para teste: estraga o resultado da tarefa I do `spread`, e a conferência em lote tem de falhar |
