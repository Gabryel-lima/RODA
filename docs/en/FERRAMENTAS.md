<!-- roda-doc: source=docs/FERRAMENTAS.md sha256=58e45d9f2e16d53f34515ec4582f4f5ddeabde76c736fa34486aac6ce243018b -->
# Tools: every command in the project

**Português (source):** [`FERRAMENTAS.md`](../FERRAMENTAS.md)

`make help` lists everything. The examples below were actually run: the first ones on 2026-11-03 in the development
container (Ubuntu 24.04, no GPU, Vulkan through lavapipe), the newer ones on the laptop and the desktop; each
output says where and when. `roda` prints in English; the scripts in `tools/` (and `make help`) still print in Portuguese, and
their output is shown here as printed: `OK` = fine, `FALTA` = missing (counts as a failure), `AVISO` = warning.

**Option after the target.** GNU make rejects `make info --json` before it reads the Makefile. Three
ways that work: `make info ARGS=--json`, `make info -- --json`, or `tools/mk info --json`
(`tools/mk` adds the `--` by itself). To always type `make ...`, put this in `~/.bashrc`/`~/.zshrc`:
`make() { sh "$HOME/<path>/RODA/tools/mk" "$@"; }`.

**When a program is missing (D-041).** The targets that call a program directly (`cmake`, `ctest`, `glslangValidator`, `python3` and
its `pip`, `g++`, `clang++`) check first and name the previous step in the same format as the scripts
(`FALTA <what>: antes, <command> (<why>)`), instead of the shell's raw "No such file"; `tools/mk` does the same when `make` is missing.
When the previous step is installing a package, the command is printed and **you** run it (the project never uses `sudo`). `make test-help`
with no build says `antes, make` (before this, run `make`). Example run on 2026-11-17 in the container, with a PATH that had only `make` and the basics
(the output is shown as printed; it says `cmake` is missing and to run `make preflight` first, which prints what to install):

```text
$ make configure
FALTA  cmake: antes, make preflight (diz o que instalar; o CMake configura e compila o projeto)
make: *** [Makefile:141: configure] Error 1
```

## Build

| Command | What it does |
|---|---|
| `make` / `make build` | configures (CMake) and builds into `build/` (Release) |
| `make configure CMAKE_ARGS=-DRODA_WITH_VULKAN=OFF` | configures only; `RODA_WITH_VULKAN` = `AUTO`/`ON`/`OFF` |
| `make debug` | Debug with ASan/UBSan in `build-debug/` |
| `roda --version` | version, git commit (with `-dirty` if there were changes), compiler and build type |
| `make shaders` | regenerates the Vulkan `.spv.inc` files (`saxpy`, `gemm`, `reduce`, `gemm_half`, `dense`) with the pinned glslang from `make glslang` if it exists; otherwise with the system's `glslangValidator` or, on newer distributions, `glslang` (`GLSLANG=` overrides) |
| `make glslang` | pins glslang 15.1.0 in `.tools/glslang/` (checksum verified before the package is opened, no `sudo`): `ARGS=setup` downloads, `ARGS=status` only reads (D-058) |
| `make clean` | deletes `build/`, `build-check/`, `build-debug/` |
| `make wheel` | builds the Python package `roda-gpu` into `dist/` (`pip wheel`, compiling with `JOBS` processes; D-025) |
| `make install PREFIX=~/.local` | installs `libroda.so`, `roda/roda_c.h`, `find_package(roda)` and the `roda` program into `PREFIX` |

**Package and installation (D-025).** `pip install .` (or `make wheel` and then `pip install dist/roda_gpu-*.whl`) compiles
the core with CMake and puts `libroda.so` inside the `roda` package; the `roda` program goes to the environment's
executables folder. On a low-RAM machine: `make wheel JOBS=2`. Real output (2026-11-12, 8 GB laptop):

```text
$ make wheel JOBS=2
Successfully built roda-gpu
$ unzip -l dist/roda_gpu-0.1.0.dev0-py3-none-linux_x86_64.whl   (summary)
roda/__init__.py  roda/__main__.py  roda/checkpoint.py  roda/config.py  roda/libroda.so  roda/tf.py  roda/torch.py
roda_gpu-0.1.0.dev0.data/scripts/roda   roda_gpu-0.1.0.dev0.dist-info/licenses/LICENSE
```

`python -m roda` (once installed) shows the library it found, the configuration in use with the origin of each value and the
devices; `--no-devices` opens nothing. The test `install_consumer` installs with `cmake --install` into a temporary
folder and compiles an outside C program that only knows `find_package(roda)`. Full guide: [`USO.md`](USO.md).

Manual equivalent: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j`.

## Use

### `make info` — what exists on this machine

```sh
make info                 # text
tools/mk info --json      # JSON (for scripts)
```

Shows each backend (`available`, `unavailable` + reason, `not_built`) and each device (id,
name, type, PCI vendor, driver, API version, memory, budget). Binary: `build/roda info`.

**Power (D-040, D-050).** After the devices, `info` shows, **read only**, whether each card is at maximum performance, and **shows** (never runs) the command that raises it and the one that undoes it: AMD through `power_dpm_force_performance_level` (a measured fact: `high` gave 2.6x `auto`, H-042), integrated Intel through the i915 frequency cap,
NVIDIA through `nvidia-smi` (it only says "not at maximum" if the **power limit** is below the card's maximum; a low clock on an idle card is normal and comes out as `unknown`), the system profile through `powerprofilesctl` (Linux) and the power plan through `powercfg` (Windows, by GUID).
Each line states the **basis** of its conclusion. None of this was **checked against the sources** (this environment's network did not reach NVIDIA's or Microsoft's documentation: option names and GUIDs come from memory) nor **measured** on NVIDIA, Intel or Windows; only AMD has a measurement. `RODA_SYSFS_ROOT=DIR` reads only a fake tree and runs no program.
With `--json` the same comes in `"power"`. Example run on 2026-11-16 with a **fake sysfs tree** (`RODA_SYSFS_ROOT`; the container has no GPU; the path was replaced by `/FAKE-SYS`; the lines are program output):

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

### `make selftest` — proof of computation

```sh
make selftest                                   # all devices
make selftest DEVICE=vulkan:0 ELEMENTS=5000     # just one, 5000 floats
```

Real output:

```text
saxpy, n=5000, a=2.5, tolerance=1e-06 (relative)
  PASS cpu:0      13th Gen Intel(R) Core(TM) i5-13420H [x86_64, 8 cores, 12 threads]: 0.006 ms, max_rel_error=0, mismatches=0
  PASS vulkan:0   Intel(R) Graphics (RPL-P): 3.921 ms, max_rel_error=0, mismatches=0
  PASS vulkan:1   NVIDIA GeForce RTX 4050 Laptop GPU: 2.428 ms, max_rel_error=0, mismatches=0
  PASS vulkan:2   llvmpipe (LLVM 21.1.8, 256 bits): 1.307 ms, max_rel_error=0, mismatches=0
```

Since [H-020](../HISTORICO.md#h-020), each line is followed by a "what it is" line, the same description `info` and `bench` give
(type, vendor, API, driver); `split` and `serve` too. The output above predates that. Real output today, in this
container (no real GPU, llvmpipe only), with `make selftest ELEMENTS=1000`:

```text
  PASS vulkan:0   llvmpipe (LLVM 20.1.2, 256 bits): 1.561 ms, max_rel_error=0, mismatches=0
       (software GPU emulated on the CPU (shares the cores of cpu:0), used through Vulkan 1.4.318, driver: llvmpipe Mesa 25.2.8-0ubuntu0.24.04.4 (LLVM 20.1.2))
```

Exits 0 if all passed, 1 if any failed. The time includes allocation, copies and computation; it is a
sanity number, **not** a benchmark (no warm-up, no repetition).

### `make bench` — measurement with statistics

```sh
make bench                                        # all devices, 4 Mi floats, 3 + 20 rounds
make bench DEVICE=vulkan:0 ELEMENTS=1000000 REPEAT=10
tools/mk bench --json > bench-desktop.json        # to keep and compare
```

Each round measures three separate phases: **upload** (x and y to the device), **compute**
(saxpy) and **download** (y back). Each phase comes with median, mean ± deviation (and the coefficient
of variation), minimum and maximum of the host time and, if the device has its own clock, the median
measured on it. The compute rate uses the device clock when there is one (it removes the cost of submitting
and waiting); upload/download always use the host, end to end. The warm-up rounds
(`WARMUP`, default 3) are discarded and the result of the last one is verified (`check: PASS`).
The JSON carries version, commit (with `dirty`), build type, date, size and repetitions.

Real output (lavapipe, container, `--elements 1000000 --repeat 10`):

```text
vulkan:0  llvmpipe (LLVM 20.1.2, 256 bits)  [llvmpipe Mesa 25.2.8-0ubuntu0.24.04.4 (LLVM 20.1.2)]
  phase       host med   host mean +- sd (cv)   host min   host max   device med  rate
  upload         1.453   1.458 +- 0.145 (10%)      1.170      1.642            -  5.51 GB/s (host)
  compute        2.982   2.906 +- 0.819 (28%)      1.576      4.040        2.163  5.55 GB/s, 0.92 GFLOP/s (device)
  download       0.707   0.721 +- 0.162 (22%)      0.558      1.130            -  5.66 GB/s (host)
  check: PASS (max_rel_error=0, mismatches=0)
```

**GEMM** (`KERNEL=gemm`, `DIM=D`, default 256, from 1 to 1024; `ELEMENTS` does not apply here): the same per-phase measurement
with `C = A x B` for D x D matrices. **upload** sends A and B, **compute** multiplies, **download** brings C back, and the result
is verified against a `double` reference on the host. Compute prints only GFLOP/s (2 D³ operations); GB/s makes no sense
for a GEMM (it depends on cache reuse), so it is not printed. This is the measurement of [H-013](../HISTORICO.md#h-013), which
used to exist only in `examples/gemm_phases`. A device without GEMM fails with the reason (`not_supported`) and the command exits 1.
Real output (lavapipe, container, `make bench DEVICE=vulkan:0 KERNEL=gemm DIM=256 REPEAT=10`; software, it says **nothing** about a real GPU):

```text
bench gemm: 256x256x256 (0.2 MiB per matrix), warmup=3, repeat=10, ...
vulkan:0  llvmpipe (LLVM 20.1.2, 256 bits)
  phase       host med   host mean +- sd (cv)   host min   host max   device med  rate
  upload         0.059   0.069 +- 0.030 (44%)      0.055      0.154            -  8.90 GB/s (host)
  compute        6.802    6.630 +- 0.429 (6%)      5.735      7.001        6.506  5.16 GFLOP/s (device)
  download       0.035   0.034 +- 0.004 (13%)      0.028      0.041            -  7.56 GB/s (host)
  check: PASS (max_rel_error=0, mismatches=0)
```

Each device ends with the **overlap ceiling** (D-011, step 0.3): `min(copy, compute) /
(copy + compute)`, with copy = upload + download and compute = the time used in the compute rate.
It is an **upper bound** on what overlapping copy and compute could save, not a measurement:
it ignores contention for the same bus and fixed costs, and mixes the device clock (compute) with the
host's (copies) when there is a device clock. Real output (`cpu:0`, container, `--elements 1000000
--repeat 5 --warmup 1`); in the JSON it is the field `overlap_ceiling` (a fraction, 0 to 0.5):

```text
  check: PASS (max_rel_error=0, mismatches=0)
  overlap ceiling: 21.4% = min(copy, compute) / (copy + compute), an upper bound on what
  overlapping copy and compute could save; not a measurement
```

Limits: a single kernel (SAXPY, memory-bound, not compute-bound); the host time includes the
`std::vector` `memcpy`; with a software driver the "device" is the CPU itself, so these
numbers say nothing about a GPU. On `cpu:0` the ceiling says nothing about real overlap: copying and
computing already compete for the same cores and the same RAM.

### `make spread` — independent tasks, distributed (Phase 3)

```sh
make spread                                     # 32 tasks of 1 Mi floats, 3 rounds per case
make spread TASKS=64 ELEMENTS=4000000
make spread ITERS=32                            # 32 saxpy passes per task: more computation per byte moved
make spread KERNEL=gemm DIM=256                 # one 256^3 matrix multiplication per task (compute-bound)
make spread POLICY=cost                         # at the tail, the slow device leaves the task to the fast one (D-014)
make spread POLICY=hedge                        # an idle device duplicates the task another is still running; the first result wins (D-032)
tools/mk spread --gpu-only --repeat 5           # without cpu:0 or software drivers
tools/mk spread --json > spread-desktop.json
```

Runs the same T tasks (allocate, upload, saxpy `--iters` times, download) on each device alone and
then on all of them through the runtime's shared queue; compares with the **best** one alone. **The verification
of the results runs after the measured window**, as a batch, on the calling thread, and its time is reported separately
(`verify_ms` in the JSON; "check outside the timing" in the text). Before that the verification sat inside the
task and, in the "all" case, ran in parallel on the device threads, mixing GPU gain with
host-parallelism gain (D-011, step 0.1). A wrong result is still an error: the task
counts as failed and the program exits 1. Cost: the batch keeps all results in RAM, so
`--tasks` x `--elements` x 4 bytes must fit in 1 GiB (otherwise it exits 2).

`--kernel gemm --dim D` (D from 1 to 1024, default 128) replaces the saxpy with one D x D x D matrix multiplication per
task: then the load **is** compute-bound (L5 of `make experiment --loads L5`). `--elements` and `--iters` do not
apply with gemm (exits 2), and `--dim` only with it. The whole result is verified against a double reference
computed once on the host (the inputs are the same in every task), with a tolerance relative to `sum|a*b|` per element.
CPU and Vulkan implement gemm (D-018). A device that does not announce it (`roda info`, line `operations:`; for example
with `RODA_VULKAN_NO_GEMM=1`) shows up as `SKIPPED` (field `skipped` in the JSON), does not run and stays **out of the joint case**.
If no device implements gemm, it exits 1. Real output in the container (`cpu:0` + lavapipe, `--dim 128 --tasks 16
--repeat 3`; both are the same CPU, so this shows that it works, not GPU performance):

```text
  cpu:0            14.5 +-     3.1 ms    1105.3 tasks/s
  vulkan:0         36.0 +-     0.6 ms     444.0 tasks/s
  all              12.3 +-     2.5 ms    1304.4 tasks/s
```

Variables: `KERNEL`, `DIM`.

`--policy hedge` (D-029, D-032) turns on, **in the joint case only**, the duplication of the last task: with the queue empty,
an idle device runs a copy of the task another one is still executing, if by each one's average the copy finishes first; the
first result wins and the other attempt is discarded. The measured window closes at the first result of each task; the command
waits for the losing attempts **outside** it. Each attempt writes to its own output and the verification reads the winner's.
The report gains the `duplicates` line (in the JSON, `hedges_started` and `hedges_lost` per device); it may say `none`, because
duplicating depends on there being an idle device with a better average. Real output in the container (`cpu:0` + lavapipe,
`--tasks 9 --kernel gemm --dim 192 --repeat 3 --policy hedge`; excerpts; both are the same CPU, so this shows the mechanism,
**not** a gain):

```text
queue policy of 'all': hedge (an idle device duplicates the task another one is still running; the first result wins)
  cpu:0            21.0 +-     9.9 ms     428.4 tasks/s
  vulkan:0         43.7 +-     5.3 ms     205.8 tasks/s
  all              18.4 +-     2.3 ms     490.2 tasks/s
  split of 'all' (last run):  cpu:0=6 (busy 21 ms)  vulkan:0=3 (busy 24 ms)
  duplicates in 'all' (last run):  cpu:0 started 1, lost 0  vulkan:0 started 0, lost 1
  'all' vs best single (cpu:0): 1.14x
```

**Not measured:** whether duplication shortens the tail between real GPUs (the duplicate takes up a whole device); that is
what `make spread POLICY=hedge REMOTE=...` on the two machines has to answer.

`--iters I` (1 to 64, default 1) applies the saxpy I times in a row over the same `y`: it raises the
compute/data ratio (load L4 of D-011) without touching the backends. The verification uses the expected value
`y0 + I*a*x` and accepts the rounding error that may accumulate; with `I = 1` only the usual tolerance
applies. **Limit:** repeating the same kernel is a weak substitute for a truly compute-bound load;
for that, use `--kernel gemm` (above).

Real output in the container (`cpu:0` only: no Vulkan headers there at the time; `make spread REPEAT=5` equals
`roda spread --repeat 5`):

```text
  cpu:0           319.4 +-    35.5 ms     100.2 tasks/s
  all             326.9 +-    31.6 ms      97.9 tasks/s

  check outside the timing (last run, ms):  cpu:0=139.8  all=102.4
  split of 'all' (last run):  cpu:0=32 (busy 365 ms)
  'all' vs best single (cpu:0): 0.98x  (slower: distributing did not pay off here)
```

**How to read it (and how not to):** here the "all" case is the same device through the shared queue, so
0.98× shows the cost (and the noise: the deviation is ~10%) of the queue path, not a gain. The verification took
100 to 140 ms in the batch: close to a third of each case's time, which gives the order of magnitude of what
used to leak into the "all" gain. **Not redone:** the old measurement with `cpu:0` + lavapipe (1.69× with 64
tasks of 4 M floats; 1.77× and 2.38× in other rounds) was taken with the verification inside the task and
that container did not have Vulkan to repeat it; treat those numbers as superseded. On the machine with
RX 5700 + RTX 4050 (Ethernet or not), the number that matters is the `--gpu-only` one, and it may come out below
1: if the bus dominates, two cards compete for the same RAM and the same processor. Use `--repeat`.

### `make matmul` — measure the distributed `matmul` and its options (D-061)

```sh
make matmul                                     # 1024^3 in float32, 5 calls on the SAME runtime
make matmul DIM=2048 REPEAT=10
make matmul ARGS=--skip-slow                    # leaves out a device more than 8x slower, by the speed of the PREVIOUS calls (D-057)
make matmul ARGS=--decreasing                   # decreasing blocks: the last ones, which may land on a slow device, are smaller (D-056)
make matmul POLICY=cost                         # at the tail, the slow device leaves the block to the fast one (D-014, D-055)
make matmul PARTS=16 DEVICE=vulkan:0            # 16 blocks, on this device only
make matmul ARGS=--gpu-only REMOTE=192.168.50.1:7700
```

It is the **measurement tool** for the three `matmul` pending items that depended on hardware: until now only C++ could reach `skip_slow` and `decreasing`. It computes `C = A·B` (`DIM`: 1 to 4096, default 1024; float32), cut into row blocks, and repeats it `REPEAT` times (1 to 10000, default 5) **on the same runtime**: the speed `--skip-slow` uses comes from the previous calls, so **call 1 never excludes anyone** and the effect, if any, shows from call 2 on (that is why the report gives the median of calls 2 to R separately). For each call it shows the time, the GFLOP/s and the split per device (blocks, rows, busy time), and at the end the speed each device was learned to have (ms per 10^9 multiply-adds). `PARTS`: 1 to 4096 (default: automatic); `POLICY`: `pull` or `cost` (`hedge` does not exist in `matmul`, H-083).
**Check:** outside the timed window, 8 rows of `C` (from the first to the last) against the host in double; `C` starts full of NaN, so a sampled row that no block wrote is caught. A wrong result or an error in a call exits 1: there is never a performance number over a wrong computation. **It is a sample:** a whole block that was never written and contains none of the 8 rows passes. `RODA_MATMUL_CORRUPT_RESULT=1` (tests only) spoils `C[0]` to prove the check still runs.
**What it does not do:** it does not claim that `--skip-slow`, `--decreasing` or `cost` help; it measures so you can decide (H-084, H-085). Real output in this container (Ubuntu 24.04, CPU + software Vulkan; the program's text is in English); here the CPU and lavapipe are less than 8x apart, so `--skip-slow` excludes no one, as it should. The number **says nothing about a real GPU**:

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

### `make keygen` / `make serve` / `REMOTE=` — network (Phase 4)

```sh
make keygen                                       # creates roda.key (0600, outside git; does not overwrite)
make serve                                        # 127.0.0.1:7700, until Ctrl+C
make serve LISTEN=0.0.0.0:7700                    # accepts other machines (warns: no encryption)
make serve IDLE_TIMEOUT_S=0                       # never closes an idle connection (default: 600 s); D-022
tools/mk serve --max-connections 2 --max-payload-mib 16
make selftest REMOTE=192.168.0.10:7700            # also uses that server's devices
build/roda --remote 127.0.0.1:7700 --key-file roda.key bench --device remote:1
```

The full step by step (cable through a router, direct cable, Wi-Fi, firewall, verification and
troubleshooting) is in [`rede.md`](rede.md).

The key must be the same on both sides: copy `roda.key` by a trusted means (USB stick,
`scp`). Remote devices show up as `remote:N` (those of the second `--remote` as `remote1:N`)
and take part in every command: `info`, `selftest`, `bench`, `spread`. Real output, two processes in the
container (`bench --device remote:0 --elements 4194304 --repeat 10`, loopback):

```text
  upload       181.737 200.862 +- 37.174 (19%)    170.933    278.226            -  0.18 GB/s (host)
  compute        3.452    3.438 +- 0.259 (8%)      3.036      3.742            -  14.58 GB/s, 2.43 GFLOP/s (host)
  download     113.812  115.783 +- 9.480 (8%)    104.569    132.579            -  0.15 GB/s (host)
```

On loopback, in that container (no SHA-NI), the limit was the software HMAC-SHA256 (~231 MB/s per core). With SHA-NI
([H-033](../HISTORICO.md#h-033)) SHA-256 reaches ~1.95 GB/s per core on the laptop (micro-benchmark, one measurement); the same
`bench` on loopback on the laptop gave upload 1.37 GB/s and download 0.69 GB/s (**a different machine** from the block above: not a
direct comparison). On a 1 Gb/s network the expected limit is the network itself (~117 MB/s). `spread` with the remotes showed the tail of D-008:
`remote:0=1 task (246 ms)`, the local ones finishing in ~125 ms, the set at 0.70× of the best one alone.

**Security:** authenticated and with integrity, **no confidentiality** (D-009). Use it on a home network or a direct
cable; to cross the internet, put it inside SSH (`ssh -L 7700:127.0.0.1:7700 machine`) or
WireGuard.

### `make link` — the direct cable to the other machine, in a single flow (D-019)

One script, `tools/link.sh`, whose commands share the same functions (port, IP, NetworkManager, options):

| Command | Where | What it does |
|---|---|---|
| `check` (default) | both | **read-only**: wired port, link and speed, IP in `192.168.50.0/24`, ping and the `roda serve` port, key at 600; prints the missing command with its undo |
| `apply` | both | the same, but it **applies**: creates and activates the NetworkManager connection `roda-direto` (`autoconnect no`) and sets the key to 600; no `sudo`; asks first (without a terminal, only with `--yes`) |
| `down` (formerly `undo`) | whoever applied | **undoes everything from here, in one order**: stops the desktop's `roda serve` (SSH, if it answers), this machine's `offer` and `roda serve` and, last, deletes `roda-direto` (the port goes back to its previous connection). No `sudo`; safe to repeat; exits 1 and prints the command if something did not work |
| `status` | both | **read-only**: shows what is on (what `down` would undo) |
| `offer` | whoever has RODA | serves `roda`, `roda.key` and `link.sh` itself over HTTP **only on the cable's IP**, for 10 min (`--minutes`) |
| `serve` | whoever lends the GPU | `--fetch URL` downloads and checks the checksums; waits for the IP; `roda info`, `roda selftest` and, if they pass, `roda serve` |
| `accept` | live desktop, once per boot | installs SSH (D-020), accepts only RODA's key, only on the cable's IP, no password; verifies with `sshd -T` |
| `remote` | laptop | over SSH: sends RODA, starts `serve` on the desktop and waits for the port |
| `halt` | laptop | stops the desktop's `serve` over SSH |
| `droptest` | laptop, with someone at the cable | drop test: tells you to pull the cable in the middle of a remote bench, measures how many seconds the client and the server took to notice (40 s ceiling), tells you to plug it back, brings the network up again and checks a new session; `--hold S` = time with the cable out (default 35) |

Direct-cable flow (laptop with the code and internet; live desktop with nothing), **actually run on 2026-11-12**:

```sh
make link-up                                # 1/4 laptop: IP 192.168.50.2 and DHCP/NAT for the desktop
make link-offer                             # 2/4 laptop: serves the files and prints the desktop's line
# desktop (terminal, the ONLY line typed there, once per boot):
cd && wget -O link.sh http://192.168.50.2:8000/link.sh && sh link.sh accept
make link-remote                            # 3/4 laptop: sends, starts serve there, waits for the port
make selftest REMOTE=192.168.50.125:7700    # laptop: the IP that remote prints
make link-down                              # 4/4 laptop, at the end: undoes EVERYTHING (serve there, offer, connection)
make link-status                            # any time: read-only, shows what is on
```

**The live desktop's per-boot routine** (`alvo`; D-040; page [`rotina-desktop.md`](rotina-desktop.md), Portuguese only). On the live desktop, with the cable plugged in and `roda`
and `roda.key` next to `link.sh` (the USB-stick kit):

```sh
sh link.sh alvo              # no desktop ao vivo: IP fixo, energia AMD em high e emprestar a placa
sh link.sh alvo --check-only # os dois primeiros passos e o selftest, sem emprestar
sh link.sh alvo desfazer     # energia de volta ao nível de antes, apaga a conexão roda-direto, para o roda serve
```

Each step shows the command and its undo and **asks first** (without a terminal, only with `--yes`); `sudo` is only used in the **live** session (outside it the command refuses and goes
ahead only with `--yes`). Only **AMD** gets its power level applied (measured, H-042); NVIDIA and Intel: to be checked, nothing is touched. Output **simulated** by the `tools_link_alvo` test (fake
sysfs, `nmcli` and `sudo`; **not the real desktop**; the lines are program output, in Portuguese: it shows the fixed IP with gateway and DNS, AMD power to `high`, then the self-test):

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

**Driving the desktop without SSH variables in your shell** (`desk` and `push`; D-020). Once `link-remote` is done (RODA's SSH
accepted there), these two behave the same in zsh and bash:

```sh
make link-desk CMD='cd ~/roda && ./roda --version'      # runs on the desktop; exits with the remote command's code
make link-push FILES="build/tests/test_conformance"     # sends to ~/roda/ on the desktop (an executable stays executable)
sh tools/link.sh desk -- '~/roda/test_conformance vulkan'
```

`desk` prints on standard output only what the remote command printed (the network steps go to standard error), so
`| tee file` keeps just the result. `push` does not accept names with spaces or characters outside `A-Z a-z 0-9 . _ -`. Real output
(2026-11-14, laptop → live desktop over the cable; `2>/dev/null` hides the network steps; `enviado` = sent):

```text
$ make link-desk CMD='cd ~/roda && ./roda --version' 2>/dev/null; echo rc=$?
roda 0.1.0-dev (commit 8935c3c-dirty, Clang 21.1.8, Release)
rc=0
$ make link-push FILES="build/tests/test_policy" 2>&1 | tail -1
enviado (0 aviso(s)).
```

Without SSH: on the desktop, `sh link.sh serve` instead of `accept` (it downloads the rest from the laptop, which is its gateway).

Options: `--role server|client`, `--iface`, `--net A.B.C`, `--peer IPv4`, `--port`, `--key`, `--share-internet`,
`--yes`, `--roda`, `--http-port`, `--minutes` (1 to 120), `--dry-run`, `--fetch http://HOST:PORT`, `--wait` (0 to 600 s),
`--check-only`; ranges in `--help`. Makefile variables: `ROLE`, `IFACE`, `PEER`, `KEY`; the command goes in `ARGS`
(or `tools/mk link apply --yes`). Exits 0 if nothing is `FALTA`, 1 if something is missing or failed, 2 on a wrong option.

Without NetworkManager on the port, `apply` changes nothing and prints the `ip addr add` for you. If NetworkManager refuses
(polkit), it prints the `nmcli` with `sudo` and stops. Tests: `tools_link_*` (fake sysfs, `ip`, `nmcli`, `nc`, `sudo`, `python3`,
`wget` and `roda`). The variable `RODA_LINK_SYSFS` replaces `/sys/class/net` and is for the tests only.

Real output of `check` on the laptop (2026-11-12, direct cable plugged into the live desktop, `--share-internet`):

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

(In short: role client; wired port and link fine; no IP in the range yet, with the command to set it and to undo it; key fine;
one item missing.)

### `make connect` — the step by step for connecting two machines (D-027)

`tools/link.sh guide`, read-only. It detects the binary, the key, the wired port with link and the IP in the range, marks each
step `[ok]` or `[  ]` and prints `AGORA (passo N): <command>` ("NOW (step N)") for the first missing one. It exits 0 only with
the **source ready** (steps 1 to 4); in a live session it shows the target's side. The full guide, with what to do when a step
fails, is [`CONECTAR.md`](CONECTAR.md). Real output on the laptop, with the source ready:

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

Variables: `ROLE` (`server` shows the target's side), `IFACE`, `KEY`, `ARGS`. Tests: `tools_link_guide`.

### `make usb` — the target's USB stick (D-027)

`tools/usb.sh`. `list` (default, read-only) shows the removable USB disks and which partition is writable; `prepare --to FOLDER`
copies the kit (`roda`, `roda.key`, `link.sh`, `roda-auto.sh`, `kit.env`, `SHA256SUMS`, `LEIA-ME.txt`) into `FOLDER/roda-kit/`,
**only** if the source is already ready (the same test as `make connect`) and **only** onto a removable, mounted, writable USB
partition. It never formats and never uses `sudo`. Real output on the laptop (the system SSD, which is USB, and the NVMe are refused):

```text
$ make usb
Discos USB (só leitura; nada é gravado):
  nenhum pendrive removível encontrado. Espete-o e confira se o gerenciador de arquivos o montou (ou: lsblk).

Recusados (por segurança, nunca recebem nada daqui):
  /dev/sda  KINGSTON SA400S37480G 447,1G: não é removível (RM=0): é um SSD/HD externo, não um pendrive
  /dev/nvme0n1  SM2P41C8-512GC5 476,9G: não é USB (nvme)
```

On the target, `roda-auto.sh` (copied to the stick) stops at the first stage that fails. Variables: `KEY`, `IFACE`, `ARGS`.
**It was not run with a real USB stick or on a live boot** (only with fake `lsblk`, `ip` and `ping` in the tests
`tools_link_usb_*`); see [D-027](../DECISOES.md).

### `make ci` — pause, enable and trigger GitHub's CI from code (D-028)

```sh
make ci                       # state (ATIVO/PAUSADO = active/paused) and the last 5 runs; read-only
make ci ARGS=pause            # turns it off: push and pull request only show "skipped"
make ci ARGS=resume           # turns it on: every push and pull request runs the whole CI (~13 min of runner)
make ci ARGS=run              # ONE run now, on the current branch, even when paused
tools/mk ci run --ref my-branch --repo owner/name
```

The job in `.github/workflows/ci.yml` only runs if the repository variable `CI_ENABLED` is `true` **or** if the run is manual
(`workflow_dispatch`). Without the variable the CI is **paused** (the safe default). The script uses only the already authenticated
`gh`, does not use `sudo` and **verifies what it wrote by reading the variable back**; a read error (login, network, permission)
becomes `ESTADO DESCONHECIDO` ("unknown state") and exits 1, never "paused". Without `gh`, it stops with the reason and the manual
step (Settings > Secrets and variables > Actions > Variables). `[skip ci]` in the commit message also skips push and pull request
(GitHub documentation, not tested here).

Real output from a development container (that session's proxy **blocked the variables API**, so `status` cannot read it and
says so, instead of saying "paused"):

```text
CI: ESTADO DESCONHECIDO: não consegui ler CI_ENABLED (failed to get variable CI_ENABLED: HTTP 403: Access to this GitHub Actions path is not permitted through this proxy. ...). Confira o login: gh auth status.
Uma execução avulsa roda sempre: make ci ARGS=run
Últimas execuções:
completed	success	bench --kernel gemm, ...	ci	ccr-0674a484-zyvavj	pull_request	43372820451	12m58s	2026-11-13T05:33:43Z
```

**Limits:** the effect on minutes (a skipped job does not consume any) is a hypothesis until the usage page is checked;
`pull_request` uses the PR's own workflow, so a PR opened before this change only obeys the switch after it receives that commit.

### `make ml-demo` / `make ml-test` — ML bridge (D-021)

RODA as a library inside the ML environment: `build/libroda.so` (C API, `include/roda/roda_c.h`), the module
`python/roda/` (NumPy) and the adapters `roda.torch` and `roda.tf`. A matrix multiplication is cut into blocks of
rows, and each GPU (local or from a `roda serve`) pulls blocks.

```sh
make ml-test                                    # C API, NumPy, remote over loopback, PyTorch, TensorFlow, checkpoint
make ml-demo                                    # this machine only
make ml-demo REMOTE=192.168.50.125:7700         # with the desktop's cards
tools/mk ml-demo --dim 4096 --batch 8192 --repeat 3 --all-devices
```

PyTorch and TensorFlow are optional: in a project environment (`python3 -m venv --system-site-packages .venv` and
`.venv/bin/pip install torch tensorflow`; nothing goes into the system), `make` finds them by itself. Without them, those cases
come out **skipped** (77), never "passed". Use in your code (`PYTHONPATH=python`):

```python
import roda, roda.torch as rt
ctx = roda.Context(remotes=["192.168.50.125:7700"], key_file="roda.key")
rt.offload_linears(model, ctx, gpu_only=True)    # the nn.Linear layers now run on RODA's cards
y = model(x); print(ctx.last_shares)             # how many rows each card computed
```

Real output (2026-11-12, laptop with RTX 4050 and Intel + the desktop's RX 5700 over a 1 Gb/s cable;
`ml_demo.py --remote 192.168.50.125:7700 --dim 4096 --batch 8192 --repeat 3`, GPUs only):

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

**Reading:** the three GPUs share the work and the result matches the frameworks (fact). In speed, today it **loses**
to the CPU with BLAS at these sizes (fact, one measurement; the deviation of the RTX 4050 alone was larger than the median).
Probable causes (hypotheses): the Vulkan `gemm` kernel is the direct one, with no blocking and no shared memory; every call
uploads and downloads the data; over the network transport dominates. Limits and next steps in D-021 and in the to-do list.

**Resident weights (D-033).** Section `[4]` of `make ml-demo` measures the same layer with the weights sent on every call and
with the weights kept on the devices (`ctx.tensor`), on each device alone and on all of them; `[2]` does the same with the
PyTorch model. Real output **in the container** (2026-11-13, commit `d96e47a` plus the changes of H-028; `cpu:0`, lavapipe and
a `roda serve` on loopback on the same machine, all of them the same 4-core CPU; `ml_demo.py --all-devices --remote
127.0.0.1:7791 --dim 1024 --batch 64 --repeat 10`; excerpts):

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

**Reading:** where the weights cross the network (here, loopback with HMAC) the time drops 1.5× to 1.9×; within the same
process the gain stays inside the deviation. The PyTorch model drops from 538 to 171 ms and is **still ~50× slower** than
PyTorch on the CPU at this size. None of this is a GPU: the number that matters is the same command with the RX 5700's `REMOTE=`.

**Automatic saving** (`roda.checkpoint.Checkpointer`, D-022): `maybe_save(state, step)` at each step of the job
writes at most every `every_s` seconds (and never spends more than 5% of the time saving), atomically and with a verified
checksum; `load()` returns the last complete one; `with ck.watching(...)` saves on exit by error, Ctrl+C or SIGTERM.

### Half precision (fp16 and bf16): `gemm_phases --dtype`

```sh
build/examples/gemm_phases --dtype f16 --remote 192.168.50.125:7700    # f32 (default), f16 or bf16
build/roda info                                                          # the "operations:" line shows gemm_f16, gemm_bf16 and dense
python -m roda                                                           # half=f16+bf16 on each device
```

Only the cards that announce the type take part. The arithmetic is in float32 and only the result is rounded to the type (to
nearest, ties to even). Real output (2026-11-13, laptop with RTX 4050 and Intel, the desktop's RX 5700 over a 1 Gb/s cable; 5 rounds; ms):

```text
gemm 1024x1024x1024 float32 (4.0 MiB per matrix) ...
vulkan:1         6.3       4.2       3.7       2.3      12.7  NVIDIA GeForce RTX 4050 Laptop GPU (matches)
remote:1        83.1      15.7      14.7      43.8     142.6  RX 5700 (RADV NAVI10) (matches)
gemm 1024x1024x1024 float16 (2.0 MiB per matrix) ...
vulkan:1         2.9       5.5       4.9       1.1       9.6  NVIDIA GeForce RTX 4050 Laptop GPU (matches)
remote:1        62.2      15.5      14.2      26.3     104.0  RX 5700 (RADV NAVI10) (matches)
```

Reading (and why there are several passes in [H-017](../HISTORICO.md#h-017)): over the network, upload and download drop ~40 to 47%
(not 50%: there is a fixed cost per operation) and the total ~38%; on the RTX 4050 compute gets ~30% worse and the total still
drops 16%; on the RX 5700 compute improves too. A single number, like the 104.0 above, fluctuates: see the two passes in the history.

### `make modes` — modes 1 and 2 of D-023, on any machine

```sh
make modes                                   # only this machine's GPUs
make modes REMOTE=192.168.50.125:7700        # with the other one's
tools/mk modes --all-devices --repeat 5      # includes CPU and software drivers (works with no GPU at all)
build/examples/gemm_phases --dim 512         # a single program, with its own options (--help)
build/examples/mlp_chain --batch 2048
```

Runs `examples/gemm_phases` (the three phases of ONE multiplication: upload, compute, download) and `examples/mlp_chain` (a
whole MLP, with bias and ReLU computed on the device and the weights resident on each one, alone and in pairs with the batch split by the speeds). Each
result is verified against the first device's: exits 1 if any differs. Real output (2026-11-14, laptop with RTX
4050 and Intel, the desktop's RX 5700 over a 1 Gb/s cable; 3 rounds):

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

The MLP uses `Device::dense` (bias on every layer, ReLU on the hidden ones; D-034), and only a device that advertises the
operation takes part (`roda info`, `dense=yes`; the others are listed as `skipped`). **The output above is from the current
version**, run on the cards on 2026-11-14 ([H-032](../HISTORICO.md#h-032); laptop with RTX 4050 and Intel, desktop RX 5700 over a
1 Gb/s direct cable; 3 runs; **one** measurement). Fact: the outputs match across devices; the RTX 4050 + RX 5700 with the batch
split (6303 + 1889 rows) was 1.16× faster than the RTX alone, and the RTX + Intel was 0.91× (the Intel only slows it down). That
`dense` is faster than `gemm` + bias and ReLU on the host is still a **hypothesis**: no measurement compared the two on the cards.

### `make gui` — the `roda-gui` graphical interface, windowless for now (D-052)

```sh
make gui ARGS=setup       # downloads Dear ImGui v1.91.9 (commit verified) into .tools/imgui/ (outside git; nothing is installed)
make gui ARGS=build       # builds roda-gui and its test in build-gui/ (RODA_BUILD_GUI=ON; needs the setup)
make gui ARGS=shot        # runs without a window, tests every device and saves a PPM screenshot
build-gui/roda-gui --headless --frames 3 --action test-all --out shot.ppm
```

`roda-gui` has three screens: **Connection** (host, port, key file and the Connect button, which adds a `roda serve` server), **Devices** (the table with memory, a "Test" per row and "Test all": the same checked saxpy as `selftest`; PASS in green, FAIL in red, software devices in yellow) and **Cable** (the D-040 network standard and the `make link-*` commands:
**text only**, the window never changes the network or the power level). **This version only draws without a window** (`--headless`): it builds the frames with Dear ImGui, **rasterizes them in software** (`src/gui/soft_render.cpp`, no GPU and no OpenGL) and saves a PPM that any viewer opens; without `--headless` the program says there is no window yet and exits with 1.
**The real window (GLFW + OpenGL 3 on Linux, Win32 + Direct3D 11 on Windows, as in the D-037 prototype) was neither written nor tested: this environment has no display.** Options and ranges: `build-gui/roda-gui --help`; `--action connect|test-all` presses the button before drawing. Output run on 2026-11-16, **in this container** (CPU and lavapipe, not your GPUs; the lines are program output):

```text
drew 3 frame(s) of 1100x620; 2 device(s) in the table
saved shot-doc.ppm
```

### `make glslang` — the shader compiler in a single version (D-058)

```sh
make glslang ARGS=status      # READ ONLY: does the pinned glslang exist, run, and produce the same stamp as the embedded .spv.inc files?
make glslang ARGS=setup       # downloads the pinned .deb, verifies its SHA-256 BEFORE opening it, extracts only glslangValidator into .tools/glslang/
sh tools/glslang.sh setup --dry-run
```

Why it exists: the embedded SPIR-V (`backends/vulkan/*.spv.inc`) comes from glslang 15.1.0, and the `vulkan_spirv_current_<shader>` test only checks the **content** when the machine's glslang is that version (otherwise it **skips**, H-075). With the pinned one in `.tools/glslang/`, the five tests and `make shaders` use it on any machine, and **a different version stops being a skip and becomes a failure** (the pin and the embedded files are out of sync).
The package is `glslang-tools 15.1.0-2~ubuntu0.24.04.2` (amd64) from the `archive.ubuntu.com` pool, fetched by URL rather than `apt download` (which only reaches the version in the machine's index). The defense is the **checksum pinned in the script**: a wrong checksum discards the file without opening it; the script **runs** the binary, so there is no other defense. No `sudo`, nothing outside the project, extraction by `dpkg -x`. Linux amd64 with `dpkg` only; the binary needs glibc 2.38+ and the libstdc++ of GCC 13+. **Hypothesis:** the pool may drop this version once Ubuntu publishes the next one (the download would then return 404; the script says so); the pin is then replaced together with `make shaders` and a commit of the `.spv.inc` files.
To use your own glslang instead: `make shaders GLSLANG=/path/to/glslang`. Real output in this container (Ubuntu 24.04, the network allowed the download); the first block is the `setup`, the second the `status` afterwards:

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

**Verified:** the extracted binary produces the five `.spv.inc` files byte for byte identical to the repository's. **Not verified:** running on the owner's machine (Ubuntu 26.04).

### `make sd` — build stable-diffusion.cpp with Vulkan (D-051)

```sh
make sd ARGS=status       # READ ONLY: tools, code at the pinned commit, binary
make sd ARGS=setup        # downloads the pinned tag, verifies the commit (and ggml's), configures with Vulkan and builds sd-cli (2 processes; tens of minutes)
sh tools/sd.sh setup --jobs 2 --dry-run
```

RODA **does not include** stable-diffusion.cpp: the script downloads it (tag `master-1106-532d2c1`, its commit and the `ggml` submodule's commit **verified**), builds it with `-DSD_VULKAN=ON -DSD_WEBP=OFF -DSD_WEBM=OFF` in `.tools/stable-diffusion.cpp/` (outside git) and leaves the binary at `.tools/stable-diffusion.cpp/build/bin/sd-cli`. Nothing is installed: `glslc` and the SPIR-V headers, if missing, come through `apt download` + `dpkg -x` into `.tools/root/`.
**It only builds:** it does not download a model or run a generation (that is D-042's next step). `setup` always reconfigures (ggml only finds the extracted SPIR-V headers through the `-isystem` the script passes). `status` output after a `setup` that finished, **in this container** (16 GB, 4 CPUs; not your 8 GB laptop: there use `--jobs 2` and one thing at a time; the lines are program output, in Portuguese):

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

### `make llm` — mode 3: one model split by layers (llama.cpp, Vulkan + RPC)

```sh
tools/mk llm status                                  # what already exists (read-only)
tools/mk llm setup                                   # downloads the pinned version and builds it in .tools/ (2 processes)
tools/mk llm model --model small                     # ~1 GB; --model large: ~9 GB
make llm ARGS=start REMOTE=192.168.50.125:7700       # sends and starts the RPC server on the other machine (link.sh's SSH)
tools/mk llm bench --remote 192.168.50.125 --model large --device Vulkan1 --rpc-device Vulkan1/RPC0 --mem-limit-mib 3000
make llm ARGS=stop REMOTE=192.168.50.125:7700
```

RODA **does not include** llama.cpp: the script downloads it (tag `b12321`, commit verified), builds it with Vulkan and RPC in a
project folder outside git and orchestrates it. Nothing is installed: `glslc` and the SPIR-V headers, if missing, come through
`apt download` and are extracted into `.tools/root`. The `--device` names are the ones llama.cpp lists
(`.tools/llama.cpp/build/bin/llama-bench --rpc HOST:50052 --list-devices`). `--mem-limit-mib` puts `llama-bench` in a
user systemd scope: on a low-RAM machine, a large model that overreaches is terminated by itself, without taking down the
session. Options and ranges: `tools/llm.sh --help`. **llama.cpp's RPC neither authenticates nor encrypts: direct cable only.**

Real output (2026-11-12; Qwen2.5-14B Q4_K_M, 9 GB, which exceeds the RTX 4050's 6 GB and the RX 5700's 8 GB):

```text
Bench do modo 3: Qwen2.5-14B-Instruct-Q4_K_M.gguf, 2 repetição(ões), ngl 99
  FALTA  só esta máquina (Vulkan1): o llama-bench falhou (com teto de 3000 MiB: pode ter sido encerrado por ele): llama_model_load_from_file_impl: failed to load model ...
  prompt        325.7 +-    7.2 tokens/s  esta + 192.168.50.125 (Vulkan1/RPC0)
  generate       21.0 +-    0.4 tokens/s  esta + 192.168.50.125 (Vulkan1/RPC0)
```

(The `FALTA` line: this machine alone fails to load the model. The other two: this machine plus the remote one.)

With the 1 GB model, which fits on the RTX 4050: 155.9 tokens/s alone and 61.4 split. Splitting by layers buys memory,
not speed (verdict in [`VIABILIDADE.md`](VIABILIDADE.md)).

### `make preflight` — what is missing on this machine (read-only)

```sh
make preflight
sh tools/preflight.sh --help
```

Checks, **installing nothing**, whether the machine can build and use the GPU. What prevents building comes out as
`FALTA` (make, cmake ≥ 3.20, a compiler that compiles `<format>`, Vulkan headers ≥ 1.2); what
only leaves something out comes out as `AVISO` (loader, real GPU driver, `/dev/dri/renderD*`, free
memory < 2 GiB). The compiler and the headers are tested **by compiling a test file**, not
by comparing versions (GCC 12 ships C++20 but not `<format>`). If something is missing, it prints the
install line (`apt`, `dnf` or `pacman`) for you to run; it does not execute it. Exits 0 with no `FALTA`,
1 with `FALTA`, 2 if the option is invalid. Real output, in the development container (no GPU):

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

(Sections: system, to build, to use the GPU; last line: "ready to build (2 warnings)".)

Limits: it does not know how to install NVIDIA's proprietary driver (it warns that this belongs to the system); the `dnf` and
`pacman` package names came from documentation, only the `apt` one was actually used.

### `make win-package` — portable RODA for Windows (D-036)

```sh
make win-package                               # builds roda.exe with MinGW and assembles dist/roda-windows-x86_64-<commit>.zip
tools/winpkg.sh --exe build-win/roda.exe       # only assembles the package from an already built roda.exe
tools/winpkg.sh --vulkan-headers .tools/vulkan-headers/usr/include   # with the Vulkan backend (the local GPU on Windows; D-043)
```

`tools/winpkg.sh`. It builds, here on Linux with MinGW-w64 (`cmake/mingw-w64.cmake`, output in `build-win/`), a **static** `roda.exe`
(no DLL) and assembles a `.zip` with it, `roda-check.cmd`, the readme files (pt and en, with the security section) and `SHA256SUMS`; next
to it, the zip's `.sha256`. **Nothing is installed**, neither here nor on Windows, and **the key never goes in** (test `tools_winpkg`). On
Windows: unzip, put `roda.key` next to `roda.exe` and run `roda-check.cmd` (read-only): it runs `info`, `selftest` and `bench` against the
other machine (default `192.168.50.1:7700`) and writes **one** `roda-report-<date>.txt` in the folder. Today Windows is only a **client**
(no `roda serve`). **With the Vulkan headers**, `roda.exe` carries the Vulkan backend (the local GPU; `vulkan-1.dll` from `System32` only, D-043):
`winpkg.sh` looks for them in `.tools/vulkan-headers/usr/include` (or in the `--vulkan-headers` folder; the ones in `/usr/include` are Linux's and do not
work for cross-compiling). Without them the package comes out **without Vulkan** and the script prints the missing command (`AVISO ... antes, ...`); a requested
folder without `vulkan/vulkan.h` exits 1 (`FALTA`). To get them without installing anything (D-023): `mkdir -p .tools/vulkan-headers && cd .tools/vulkan-headers && apt download libvulkan-dev && dpkg -x libvulkan-dev_*.deb .`.
MinGW is also found in `.tools/mingw-root/usr/bin`. Real output (2026-11-16; built, **not run on Windows**; `pacote` = package, `soma` = checksum, `vulkan: sim` = Vulkan: yes):

```text
pacote: dist/roda-windows-x86_64-c08a342-dirty.zip (1156274 bytes)
soma:   dist/roda-windows-x86_64-c08a342-dirty.zip.sha256
vulkan: sim (GPU local no Windows; compilado, NÃO testado no Windows)
No Windows: descompacte, ponha o roda.key ao lado do roda.exe e rode roda-check.cmd (só leitura; grava um relatório).
```

Earlier output, without Vulkan (2026-11-14):

```text
pacote: dist/roda-windows-x86_64-b46b573-dirty.zip (1144347 bytes)
soma:   dist/roda-windows-x86_64-b46b573-dirty.zip.sha256
No Windows: descompacte, ponha o roda.key ao lado do roda.exe e rode roda-check.cmd (só leitura; grava um relatório).
```

Checked under **Wine 10** (not Windows): that package's `roda-check.cmd` listed the desktop's RX 5700 and `selftest` passed on the 4
devices. Options: `--exe`, `--out`, `--jobs` (1 to 16), `--vulkan-headers`; `tools/winpkg.sh --help`.

### `make bundle` — carrying the code on a USB stick

```sh
make bundle                          # dist/roda-<commit>[-dirty].tar.gz + .sha256
sh tools/bundle.sh --out /media/pendrive
```

Packs the **current** state of the folder (including what you changed and did not commit, and the name ends
in `-dirty` when that is the case), without `build/`, `.git`, `inventory/`, `dist/` or keys (`*.key`).
That way the other machine needs neither git nor a GitHub account. Real output:

```text
pacote: /tmp/claude-0/b2/roda-57fb91a-dirty.tar.gz (78 arquivos, 160K)
soma:   /tmp/claude-0/b2/roda-57fb91a-dirty.tar.gz.sha256
```

On the other machine: `tar xzf roda-*.tar.gz && cd roda && make preflight && make`.

### `make resumo` — the capacity of the connected machines, in a Markdown file to read

```sh
make resumo                                  # this machine only
make resumo REMOTE=192.168.50.1:7700         # this one + the one on the cable
make resumo REMOTE=192.168.50.1:7700 ARGS=--full    # runs the full experiment first (a few minutes): the strongest validation
tools/resumo.sh --remote 192.168.50.1:7700 --quick --out resumo-hoje.md
```

`tools/resumo.sh` (*resumo* = summary). It writes `resumo-maquinas.md` at the project root (outside git: `/resumo-*.md` is in `.gitignore`),
to read (VS Code's Markdown preview shows the tables), keep or delete. **It is not sanitized** (it has IPs and names); to publish, use
`make report`. The file:

- **At the top:** version, the other machine (answered or not) and **which validation was used**. From strongest to weakest: with `--full`,
  the full experiment run now (loads L1 to L5, GPUs only); otherwise, the newest full experiment in `experiments/` (no failures and, with
  `REMOTE`, with the remote loads; it warns if it is from another commit or older than 7 days); with none, only the quick test, suggesting `--full`.
- **Tables:** devices (id, name, type, memory, driver), the computation proof (✅/❌, time, error), each GPU's 1024 gemm (GFLOP/s) and
  **"your card alone × all together"** in two loads (compute-heavy and data-heavy), with the gain over each GPU and a reading line.
- **Full experiment:** the measurements of the chosen `summary.md` (overlap ceiling, noise, loads, failures).
- **The machines inside:** CPU, memory and the cards' power mode (the D-040 default); the other one through RODA's SSH.
- **At the end, collapsed in `<details>`:** the full output of each command.

It follows the precedence rule (D-041): each missing earlier step becomes a **FALTA** ("missing") warning in the file and a line
`FALTA ...: antes, <command> (<why>)` on screen, and the rest goes on. Real output (2026-11-15, laptop + desktop over the cable, ~30 s;
`resumo gravado em` = summary written to):

```text
resumo gravado em resumo-maquinas.md (308 linhas)
```

and, with a server that does not answer:

```text
FALTA  o roda serve em 192.168.50.99:7700: antes, make link-remote (inicia o servidor no desktop pelo SSH) e confira o cabo com make link
```

The gain table, same day (one run; the laptop's RTX 4050 swings between runs, so "worth it" can change from one time to the next;
`sozinho` = alone, `ganho de todas juntas sobre ele` = gain of all together over it):

```text
| dispositivo | sozinho (ms) | ganho de todas juntas sobre ele |
|---|---:|---:|
| `vulkan:0` Intel(R) Graphics (RPL-P) | 369.3 | 2.45x |
| `vulkan:1` NVIDIA GeForce RTX 4050 Laptop GPU | 257.6 | 1.71x |
| `remote:1` 192.168.50.125:7700/vulkan:0 AMD Radeon RX 5700 (RADV NAVI10) | 1603.4 | 10.62x |
| **todas as GPUs juntas** | **151.0** | |
```

Options: `--remote`, `--key`, `--out`, `--quick` (no quick measurements), `--full` (full experiment first), `--experiments`, `--roda`;
`tools/resumo.sh --help`. Exits 0 with the file (even with `FALTA` inside), 1 without the binary (it says "antes, make", i.e. run make first),
2 on a wrong option.

### `make report` — one file with everything

```sh
make report LABEL=desktop-rx5700                    # inventory/<date>-desktop-rx5700-relatorio.md
make report LABEL=test ARGS=--quick                 # seconds; skips the tests (the bench numbers are not valid)
make report LABEL=desktop-rx5700 BENCH_REPEAT=30    # bench with 30 measured rounds
sh tools/report.sh --help
sh tools/report.sh --ficha-from inventory/FILE-relatorio.md   # only the summary of an existing report (no binary, runs nothing)
```

Runs in sequence `preflight`, `roda --version`, `roda info`, the inventory, `ctest` (where
`Skipped` means absent hardware, not an error), `roda selftest` and `roda bench`, and writes
**one** file, passed through `sanitize.sh` (host, user, IPs, MAC, UUID and serial). Each stage
has a time limit (`RODA_REPORT_TIMEOUT`, default 300 s) and a stage that fails does not interrupt the others: the
failure appears in the file, with the exit code. It is meant for the USB-stick session
([`pendrive.md`](pendrive.md)): run it, copy the file out before shutting down and bring back the
contents. **Review before publishing**: the sanitizing is a safety net, not a guarantee.
In the container, the `--quick` version produces ~320 lines in ~2 s. Limit: it does not run `make vk-validate`
(needs the `vulkan-validationlayers` package) nor `spread` (needs two GPUs or the network).

**The summary sheet, "ficha" (D-062).** Before the sections, the report carries a **summary** derived only from their text (no new collection): the code (and whether the
commit had uncommitted changes), the system, the devices (**real GPU** or **software**), the output of each stage, `ctest` (passed, failed, skipped),
`selftest` per device, the bench, and the list **"Não testado ou com limite" (not tested or limited)**: no real GPU exercised, a real GPU without `PASS`, skipped tests, `--quick`,
a backend that is out, preflight warnings, and the fixed line that the report never uses `--remote`. The sections stay whole: they are the evidence. The sheet
**concludes nothing about performance** and does **not** mark any GPU as supported in `hardware-matrix.md`; it only says what is missing. It **reads the text** that `roda info`, `ctest` and
`selftest` print: if a format changes, the sheet is wrong (the tests feed the parser with reports of the real format). Real output, from `--ficha-from` over the report generated in this container
(no real GPU; the program's text is in English and the sheet's is in Portuguese; the sheet's lines say: the code with a dirty commit, the system, two devices of which the GPU is a software one, all 5 stages exited 0, tests not run because of `--quick`, selftest PASS, and the list of what was not tested):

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

### `make reverse` — REA and Craft Anything, optional (D-012)

```sh
make reverse                       # check: read-only; says what is missing and prints what to install
tools/mk reverse install           # installs ONLY REA, into tools/reverse/.local/ (asks for confirmation)
tools/mk reverse install --yes     # same, without asking
RODA_REVERSE_LOCAL=/other/folder make reverse    # another folder for REA's local installation
```

Nothing in the build, in `make check` or in the `roda` CLI depends on this. The pinned versions are in
`tools/reverse/reverse.conf` (Node accepted by REA, REA 6.8.0, Ghidra, Craft Anything).
Structure inherited from the `reverse/` of TurboTraffic-IV, **adapted to the rules here**: no `sudo`, no
`npm --global`, and the script **never** runs `rea setup` (it edits your agent's configuration: the
script prints the command with `--dry-run` for you to decide) nor installs Ghidra, a JDK or Craft Anything
(it prints the commands). Real output in the container (Node 22.23.4, JDK 21, REA not installed yet; exits 1):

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

(Note in the output: the Ghidra hash was **not** verified here. Last paragraph: responsible use, only on software you own or are
authorized to examine; this does not authorize analysing NVIDIA's proprietary driver.)

Limits: `check` does not **execute** REA or Craft Anything (it only looks for the file and, for the local REA,
reads the version from `package.json`); the real installation and `rea setup` have not been run yet (tests with a
fake `npm`, `tests/tools_test.sh reverse_*`). Installing REA downloads and runs third-party code. What
REA can or cannot understand about the project's binaries is yet to be tested. NVIDIA's proprietary driver is not
an authorized target under this decision (D-012).

### `make split` — one task cut across devices (D-011, A1 and A4)

```sh
make split                                      # 4 Mi floats, one piece per device, equal weights
make split WEIGHTS=speed ARGS=--gpu-only        # weights proportional to each one's speed alone
make split ELEMENTS=16000000 PARTS=8            # 8 pieces round-robin across the devices
tools/mk split --elements 100000 --parts 3 --repeat 5 --json
```

Runs ONE whole saxpy task on each device alone and then cut into contiguous pieces, executed in
parallel and reassembled on the host (the verification of the whole result runs **after** the measured window). One warm-up
round per case is discarded. Real output in the container (`cpu:0` only; `--parts 3` puts the 3 pieces on the same
device, which runs them in sequence, just to test the assembly):

```text
  n=100000    cpu:0 0.8 ms, split 0.3 ms (3,06x)
  n=1000000   cpu:0 7.7 ms, split 4.5 ms (1,74x)
  n=4194304   cpu:0 29.4 ms, split 27.5 ms (1,07x)
```

**How not to read it:** this "gain" on the same device **is not parallelism**: it vanishes as the size grows, which is the
pattern of a cache effect (inference, not measured with counters; D-016). Only the comparison across different devices, with
sizes larger than the caches, says anything. There is no second device here to test that.

### `make plan` — where each stage of a workload runs, by memory (D-042)

```sh
make plan STAGES='text-encoder:14612:1000:once:8 diffusion:20484:2000:loop:100 vae:1404:3000:once' LINK_MIB_S=100
make plan STAGES='diffusion:20484:2000:loop' MEASURE=1 ARGS='--disk-path ~/models/ltx-2.5-22b.safetensors'
roda plan --stage text-encoder:14612:1000:once:8 --stage diffusion:20484:2000:loop:100 --stage vae:1404:3000:once --link-mib-s 100 --json
```

`--stage` fields: `NAME:WEIGHTS_MIB:PEAK_MIB:once|loop[:OUT_MIB]` (up to 16; sizes in whole MiB, 0 to 1 048 576). `once` runs once and unloads (a text encoder): it does not compete for memory with `loop`
stages, whose weights stay resident (the diffusion steps). `--link-mib-s` (1 to 1 000 000) is the bandwidth between local and remote, only to time the network crossings. The command **checks whether
weights and peak fit** on some device (local ones and those of `--remote`), says **what does not fit and how many MiB are brought in again on every run** (the ComfyUI "dynamic VRAM loading" case,
H-049), counts the bytes that cross the network and warns that the model file must already be on the remote machine (RODA does not copy models yet). It **does not estimate compute time** (that needs the
model's FLOPs) and **does not split one stage across devices** (the layer cut does not exist here yet). The choice rules are in `include/roda/plan.hpp`; software devices count as "CPU and RAM", one per side.
Real output (2026-11-16, **in this container**: only CPU and lavapipe, so everything lands on the same device; the owner's scenario, with the RTX 4050 and the RX 5700, is in the `test_plan` test and
**was not run on their machines**; the lines are program output; "DOES NOT FIT" marks a stage that does not fit, "brought in again on every run" is the streaming cost):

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

**`--measure` (`MEASURE=1`):** times each device with a 1024³ GEMM (GFLOP/s) and a 64 MiB write from RAM to the device (MiB/s), three runs and the median. The plan then **prefers the faster one among the
local GPUs that fit** and says **how long moving just the weights that did not fit takes**. On a remote device the write bandwidth is **the network's** and stands in for `--link-mib-s` if you gave none.
**Disk:** weights larger than the machine's RAM (the local CPU device's budget) do not stay in the system cache: every run reads them from the **disk**, and that is what limits (your case: 8 GB of RAM and ~35 GB of
weights). `--disk-path FILE` times a sequential read of up to 3 windows of 128 MiB of the file (preferably the model itself), without overlap and dropping the cache with `posix_fadvise`: **best effort, the number
may come out optimistic**; `--disk-mib-s N` gives the value by hand. With the disk, the time shown is the **smaller** of the disk and the write to the device; without it, for weights beyond RAM the time is a **floor** and
the output says so. On Windows `--disk-path` reads **without the system cache** (`FILE_FLAG_NO_BUFFERING`; D-049), but that code was **only compiled (MinGW), never run on Windows**: if the number looks too good, use `--disk-mib-s`. On a **remote** device, the cost of bringing weights is that of **the other machine's** disk and RAM, which cannot be measured from here: the time
stays "unknown". Compute cost is still left out. Real output (2026-11-16, in this container; the "GPU" is lavapipe, so the write is the RAM's bandwidth; the disk is this container's; a 300 MiB file of random data; the lines are program output):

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

### `make layers` — an MLP cut by layers across devices (mode 3, D-045)

```sh
make layers WIDTHS=512,512,512,512 ROWS=256 MICRO_ROWS=16 DEVICE_MIB=3
roda layers --widths 512,512,512,512 --rows 256 --micro-rows 16 --device-mib 3 [--measure] [--gpu-only] [--json]
```

`roda layers --widths W0,W1,...,Wn` generates a random MLP (layer *i*: Wi → Wi+1, ReLU except the last), **cuts it by layers** across the devices (local and `--remote`) and runs one batch, checking the result against an **independent host reference**
(naive loops in double; relative error ≤ 1e-3, otherwise exit 1). Unlike mode 2 (`ResidentModel`, every device holds the **whole** model), here each device holds **only a contiguous run of layers**: what counts is the **sum** of the memories, and the batch crosses the devices in a
**micro-batch pipeline**. The placement (`plan_layer_split`, a pure function) fills the **fastest** device until its memory runs out (weights, biases and one micro-batch's activations), then the next; if everything fits on one, **only that one** is used. `--measure` times each device to order them;
`--device-mib N` caps **each** device's memory (this command only) to show the cut on a machine with memory to spare. `--micro-rows` (default 256) is the micro-batch size the cut reserves memory for; `forward` **never** uses fewer micro-batches than `ceil(rows / micro-rows)`.
**Limits:** float32 and dense layers only; it **does not redo the cut if a device drops mid-run** (it returns the error); it does not pick the micro-batch by the network; speed comes from `--measure` (or the order of the devices). C and Python **do not have** this API yet. Real output (2026-11-16, **in this container**: `cpu:0` and the software `vulkan:0`; `--device-mib 3` forces the cut; **not your GPUs**; the lines are program output):

```text
Layer split: 3 layer(s) of a 512-wide MLP cut into 2 stage(s)
  cpu:0      layers 0-1  weights 2.0 MiB  activations of 16 rows 0.1 MiB
  vulkan:0   layers 2-2  weights 1.0 MiB  activations of 16 rows 0.1 MiB
forward of 256 rows: 73.2 ms (micro-batches: automatic; never fewer than 16, so none has more than 16 rows)
checked against a host reference: max relative error 7.77e-05
```

### `make apply` — run the whole plan: measure, plan, bring the model, plan again (D-048)

```sh
make apply REMOTE=192.168.50.1:7700 STAGES="text:8:8:once unet:64:32:loop" MODELS="unet=unet.safetensors text=te.gguf" LOCAL_MIB=16
roda --remote 192.168.50.1:7700 --key-file roda.key apply --stage text:8:8:once --stage unet:64:32:loop --model unet=unet.safetensors --model text=te.gguf [--dry-run] [--force]
```

`roda apply` joins what used to be separate steps: (1) it measures the devices and computes the placement; (2) for each `--model STAGE=FILE`, if the stage landed on a **server**, it sends the file to that server's model directory (the file's name, SHA-256 checked there, a cut transfer **resumes**) and, if it landed **here**, it only checks that the file exists;
(3) it plans again with the **server's disk measured from there**. `--dry-run` says what it would send and sends nothing; a file the server already has **with the same size** is not sent again, **without comparing the content** (the output says so; `--force` sends it again, `FORCE=1`). Every local file is checked **before** any is copied.
`--local-mib N` (`LOCAL_MIB`; also in `plan`) caps this machine's devices to N MiB for the plan only, to show a small machine. **It does not start ComfyUI or llama.cpp:** RODA does not talk to them yet; "run" ends with the model on the stage's machine and the final plan printed. The server needs `--model-dir`
(without it, the message says the previous step). Output run on 2026-11-16, **in this container** (`--local-mib 16` makes the 64 MiB stage not fit here; both "machines" are this same container and only have CPU/lavapipe, they are **not** your GPUs; the first line goes to standard error):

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

### `make model-put` — send a model to the server, with the checksum verified there (D-044)

```sh
make serve LISTEN=192.168.50.1:7700 MODEL_DIR=~/modelos MAX_MODEL_GIB=64      # on the desktop: accepts writing models into ~/modelos
make model-put REMOTE=192.168.50.1:7700 FILE=ltx-2.5-22b.safetensors NAME=ltx-22b.safetensors   # on the laptop (if it drops, run it again: it resumes)
roda --remote 192.168.50.1:7700 --key-file roda.key plan --measure --remote-model ltx-22b.safetensors --stage ...
```

`roda model-put --file FILE [--name NAME] [--no-resume]` sends the file in chunks; the server writes to a partial file (`.part-NAME`) and **only publishes** the file if the **size** and the **SHA-256 of the whole file** match. **Resume (D-047):** if the connection drops, the partial **stays** on the server and the
next `model-put` of the same name continues from it, after checking that the bytes the server has are **the start of your file** (it compares a checksum; otherwise it starts over); `--no-resume` (`NO_RESUME=1`) always starts over. Resuming saves **network**, not the read of the local start. **Quota (D-047):** `roda serve --model-quota-gib Q` (`MODEL_QUOTA_GIB=Q`, 1 to 16384, default no quota)
caps the sum of the model folder (finished files and partials, plus the new upload; the file about to be replaced does not count). It only works against a server started with `--model-dir` (without it, the message says the previous step). A file of the same name is replaced. **Security:** the first operation that writes to the server's disk;
see the network section of `SECURITY.md` (a single folder, a validated name, a size limit, an optional quota, free space, 0600; **without a quota partials pile up**; files travel in the clear).
In the plan: `--remote-model NAME` asks the server to time **its own disk's** read on that file, and `--measure` now also asks for the bandwidth of **its** devices (measured there), separate from the write over the network. Example run on 2026-11-16 (container, two processes on loopback: the "remote" is this same machine, so network and disk are this machine's RAM and disk, **not the cable's**; the lines are program output):

Resume (run on 2026-11-16, **in this container**, server with `--model-quota-gib 1`; the 15 MiB partial was **planted by hand** with `head -c` to simulate the drop; the lines are program output):

```text
  sent 40.0 MiB of 40.0 MiB (100%)
resumed from the 15.0 MiB the server already had
sent 'm.bin' as 'ltx-test.safetensors' to remote:0; the server checked the sha256 and the size before publishing it
```

A whole upload, without resuming:

```text
  sent 40.0 MiB of 40.0 MiB (100%)
sent 'm.bin' as 'ltx-test.safetensors' to remote:0; the server checked the sha256 and the size before publishing it

  vulkan:0     local  cpu  14478.9 MiB  3.4 GFLOP/s, 5276 MiB/s host to device
  remote:1     remote cpu  14478.9 MiB  3.4 GFLOP/s, 4622 MiB/s host to device (measured on the server)
Network write to the remote device(s): 584 MiB/s
Remote disk read (remote): 2326 MiB/s on 'ltx-test.safetensors'
```

### `make stability` — long mode (Phase 1)

```sh
make stability SECONDS_RUN=600 DEVICE=vulkan:0 ARGS=--json     # 10 minutes on one device
make stability SECONDS_RUN=5 DEVICE=cpu:0                      # quick, to check that it works
RODA_SYSFS_ROOT=/test/path tools/mk stability --device cpu:0 --seconds 1
```

Saxpy in a loop for S seconds on each device, **verifying every result**. It reports iterations, errors, whether the
device was lost, the throughput of the first tenth against the last and the sysfs sensors (temperature from
`class/hwmon` and the active clock of `amdgpu`; on a **GPU** only those with the same PCI ID `vendor:device`, H-022; on the
CPU, all of them). Real output in the container (`cpu:0`, 2 s):

```text
cpu:0  13th Gen Intel(R) Core(TM) i5-13420H [x86_64, 8 cores, 12 threads]
  (CPU, roda reference kernels (C++))
  iterations: 534 in 2.0 s (266.9/s), errors: 0
  throughput, first tenth -> last tenth: 50 -> 55 iterations (+10.0%)
  hwmon/coretemp/temp1         min 46.0  mean 46.0  max 46.0 C (2 samples)
```

**How to read it:** the +10% here is the **program warming up** in the first tenth, not thermals; on a GPU, a drop that
repeats and follows the clock is what points to throttling. On a GPU, `stability` matches each `hwmon` and each `drm` card to
the device by comparing `device/vendor` and `device/device` with the PCI ID Vulkan reports; with no match, it says
`none found for PCI id` (the proprietary NVIDIA driver on Linux usually exposes no temperature in sysfs). **Limits:** two cards
of the same model remain indistinguishable; the matching was only exercised with a fake tree and with llvmpipe (ID 0), not on a
real GPU (D-016, H-022). The Makefile variable is named `SECONDS_RUN` because `SECONDS` belongs to make itself.

### `make experiment` — step 0 and loads L1 to L4 of plan D-011

```sh
make experiment LABEL=desktop-rx5700 ARGS=--gpu-only      # local, real GPUs only
make experiment LABEL=notebook REMOTE=192.168.0.10:7700 ARGS=--gpu-only      # also with the `make serve` machine
tools/mk experiment --label test --loads L2,L4 --repeat 1 --noise-repeat 2   # quick, to check that it works
tools/experiment.sh --dry-run --remote 10.0.0.2:7700 --key-file roda.key     # just the plan, no binary
```

Runs in one call what D-011 says to measure and writes, in `experiments/<name>-<date>/` (outside git), everything
sanitized by `sanitize.sh`: `info.json`, `bench.json` (includes the **overlap ceiling**),
`noise_L2_local.json` (the **noise**, with `--noise-repeat` rounds, default 10), `L1..L4_local.json`
(each load with this machine's devices) and `L1..L4_remote.json` (with those of a `roda serve`),
`commands.log` (command, exit code, seconds) and `summary.md` (ceiling per device, largest
coefficient of variation, best device and gain of each load, failures). Loads: L1 256 tasks of
262144 floats, L2 32 of 1048576, L3 4 of 16777216, L4 32 of 1048576 with 32 passes, and L5 (only with `--loads L5`)
16 tasks of GEMM 256^3 (a device without gemm is skipped). A run that
fails does **not** interrupt the others: it appears in `summary.md` and the exit code is 1. `--remote` needs
`--key-file` (`make` uses `KEY`); `RODA_EXPERIMENT_TIMEOUT` (seconds per run, default 900) avoids
hanging on a GPU in a bad state. The script **decides nothing**: the thresholds of D-011 (10% and 20%) are a
guess and you are the one who reads the result. Real `summary.md` output in the container (`cpu:0` only,
`--loads L2,L4 --repeat 1 --noise-repeat 2`; numbers with no value as measurements):

```text
- cpu:0: 19.6%                      # overlap ceiling (bench)
- maior cv: 0.0844                  # noise: differences smaller than this do not count
| L2_local.json | cpu:0 | 1.28 |    # gain of the set over the best one alone
| L4_local.json | cpu:0 | 0.97 |
```

Here "1.28×" for a set that is the same device shows the noise (cv ~8% with 1 to 2 rounds), which is the
reason step 0.2 exists. Limits: load L4 repeats the same kernel (L5 is the compute-bound one); the numbers in
this example are from the container. The experiment run on both machines is in [H-013](../HISTORICO.md#h-013).

### `make inventory` — Phase 0, read-only

```sh
make inventory LABEL=desktop-rx5700            # writes inventory/<date>-desktop-rx5700.md
tools/mk inventory --label test --stdout       # prints instead of writing
sh tools/inventory.sh --help                   # all options
```

Collects system, kernel, CPU, RAM, disk, `lspci`, modules, `/dev/dri`/`/dev/kfd` nodes,
`vulkaninfo --summary`, `clinfo`, ROCm, `nvidia-smi`, `nvcc`, GPU warnings from `journalctl -k`,
versions of the driver/runtime packages and `roda info`. A missing command becomes "(não instalado)" ("not installed").
Each command has a time limit (`RODA_INVENTORY_TIMEOUT`, default 20 s). Limits: it does not read `dmesg` (it asks for
root on many distros) and cannot read package managers other than dpkg, rpm and pacman.

### `make sanitize-help` — the personal-data filter

```sh
sh tools/sanitize.sh < raw.txt > clean.txt
```

Replaces host, user, `$HOME`, MAC, IPv4, IPv6, UUID and serial numbers with markers. A safety
net: review before publishing ([`testing.md`](testing.md)).

Without redirection, on a terminal, it keeps reading standard input; since 2026-11-18 it says so on stderr (the pasted output is as it
was printed, on a real terminal, typing `abc` and Ctrl+D; the message is in Portuguese, as the tools' output is, and says: reading from
standard input, Ctrl+D ends it, the normal use is `tools/sanitize.sh < raw.txt > clean.txt`):

```text
sanitize.sh: lendo da entrada padrão (Ctrl+D termina); o uso normal é: tools/sanitize.sh < bruto.txt > limpo.txt
abc
abc
```

### `make docs` — is the English version of every main document current? (D-030)

```sh
make docs                               # check: read-only; exits 1 if a translation is missing or fell behind
tools/mk docs list                      # source -> translation
tools/mk docs stamp docs/USO.md         # AFTER updating docs/en/USO.md: rewrites the source's checksum
tools/mk docs stamp                     # the same for all of them
```

`tools/docs.sh`. Portuguese is the source; the English version of `X.md` lives in `docs/en/X.md` and its first line stores the
sha256 of the source at the time of translation. `check` (also the test `docs_english_current`, inside `make check`) fails if the
translation does not exist, if the source changed after it, if the link from one side to the other is missing, if there is an
orphan file in `docs/en/`, or if the `sh` blocks do not have the **same commands** in both languages (`make`/`tools/mk` targets,
`--x` options, `NAME=` variables and `tools/...` paths; comments, `<...>` and free values do not count). `stamp` writes only the first line of files in `docs/en/`. Real output in this container, after
changing one line of `docs/USO.md` without touching the translation (the script exits 1; through `make`, make passes the failure on):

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

(`DESATUALIZADA` = out of date: the source changed after the translation.)

**Limit:** the checksum proves that someone ran `stamp` after the source's last change; `stamp` does not read the text. Only the
commands in `sh` blocks are compared: prose and pasted output (`text` blocks) are not, and a translation stamped without updating
them still passes. Tests: `tools_docs_*`.

### `make docs-pdf` — the technical sheet as a PDF

```sh
make docs-pdf        # docs/ficha-tecnica/ficha-tecnica.tex -> ficha-tecnica.pdf (two pdflatex passes)
```

The technical sheet (*ficha técnica*, in Portuguese) gathers the mathematics and the execution model RODA uses, tied to the code: floating
point (IEEE 754, fp16, bf16, summation error), the operations (saxpy, gemm, reduce, dense, MLP, how gemm is cut into blocks), the GPU execution
model, performance (roofline, overlap ceiling, Amdahl), splitting across cards (speed weights, the 8× cut, the `cost` and `hedge` policies),
statistics, concurrency and synchronization (OS, Vulkan, network), the protocol (frame, handshake, HMAC, SHA-256), power, and references to
study. The `.tex` and the `.pdf` go into git; LaTeX's temporary files do not. Without `pdflatex`, the target says what to install (D-041).
Real output (2026-11-15):

```text
PDF: docs/ficha-tecnica/ficha-tecnica.pdf
```

## Tests and checks

| Command | What it does |
|---|---|
| `make test` / `make test TEST='conformance\|cli'` | CTest; skipped = absent hardware |
| `make test-help` | lists the tests without running them |
| `make check` | GCC Release + Clang Debug + no Vulkan, all with `-Werror` and tests (~1 min) |
| `make tsan` | ThreadSanitizer on the runtime, the core, the layered model (`layered`, with `readmit` on a thread parallel to `forward`) and the CLI (no Vulkan), in `build-tsan/` |
| `make vk-validate` | Vulkan conformance under the validation layers, with and without staging (`tools/vk-validate.sh`) |

`make vk-validate` needs the `vulkan-validationlayers` package; without it, it warns and exits 1. **Without installing anything:**
extract the package into a project folder (`apt download vulkan-validationlayers` and `dpkg -x vulkan-validationlayers_*.deb
.tools/root`); the target uses `.tools/root` by itself (or the folder in `RODA_VK_LAYER_ROOT`) when the system layers do not exist.

## Makefile variables for the network

| Variable | Default | Effect |
|---|---|---|
| `REMOTE` | empty | `host:port` of a `roda serve`; info/selftest/bench/spread start using it |
| `KEY` | `roda.key` | key file (keygen, serve and REMOTE) |
| `REMOTE_TIMEOUT_MS` | empty (30000 in `roda`) | deadline of each request to `REMOTE`, 500 to 600000 ms (`--remote-timeout-ms`); an error without `REMOTE` |
| `REMOTE_RECONNECT_S` | empty (0 = never) | after a drop, keep trying to reconnect to `REMOTE` for up to this many seconds, 0 to 3600 (`--reconnect-s`; D-022): **the operation that saw the drop fails and buffers from before are lost** (`device_lost`); in the runtime the device is **suspended** and its tasks wait instead of failing; a cable cuts (the default), Wi-Fi may wait; an error without `REMOTE`; only proven with a server taken down and brought back in the test, **not on real Wi-Fi**; Python: `Context(reconnect_s=N)`; C: `roda_set_reconnect` |
| `ITERS` | empty (1) | saxpy passes per task in `make spread` (`--iters`, 1 to 64) |
| `LISTEN` | `127.0.0.1:7700` | address of `make serve` |
| `MODEL_DIR` | empty (not accepted) | folder where `make serve` accepts writing model files from authenticated clients (`--model-dir`, D-044) |
| `MAX_MODEL_GIB` | empty (64 in `roda`) | largest model file accepted, 1 to 1024 GiB (`--max-model-gib`) |
| `MODEL_QUOTA_GIB` | empty (no quota) | model folder quota, 1 to 16384 GiB (`--model-quota-gib`) |
| `FILE`, `NAME` | empty | `make model-put`: the local file and its name on the server (empty = the file's name) |
| `MODELS`, `DRY_RUN`, `FORCE`, `LOCAL_MIB` | empty | `make apply`: the `STAGE=FILE` items (space-separated list), `--dry-run`, `--force` and `--local-mib`; `LOCAL_MIB` also applies to `make plan` |
| `NO_RESUME` | empty | `make model-put`: any value turns on `--no-resume` (start over instead of resuming) |
| `IDLE_TIMEOUT_S` | empty (600 in `roda`) | seconds without a request until `make serve` closes a connection, 0 to 86400; 0 = never (`--idle-timeout-s`). A power or cable loss brings both ends down in ~25 s through keepalive, with any value |
| `PYTHON` | `.venv/bin/python` if it exists, otherwise `python3` | interpreter for `make ml-demo` |
| `ROLE` | empty (`client`) | this machine's role in `make link`: `server` or `client` |
| `IFACE` | empty (detected) | wired port for `make link` (`--iface`) |
| `PEER` | empty (`192.168.50.1`/`.2` by role) | IP of the other end in `make link` (`--peer`) |

## Environment variables of `roda`

| Variable | Effect |
|---|---|
| `RODA_LOG` | `error`, `warn` (default), `info`, `debug` |
| `RODA_VULKAN_LIBRARY` | path of the loader (default `libvulkan.so.1` on Linux; `vulkan-1.dll`, from `System32` only, on Windows) |
| `RODA_VULKAN_FORCE_STAGING=1` | never maps Vulkan buffers; every copy goes through staging |
| `RODA_VULKAN_WINDOW_BYTES=N` | smaller kernel window (it only shrinks); to test the splitting of large buffers |
| `RODA_VULKAN_ASSUME_WRITE_COMBINED=1` | treats mapped Vulkan buffers as memory with no CPU cache (RADV's mapped VRAM): reads go through a cached staging buffer instead of a direct `memcpy`. Exercises the RX 5700's read path on any driver (test `conformance_vulkan_write_combined`; D-031). It reproduces the choice of path, not the performance |
| `RODA_VULKAN_NO_GEMM=1` | Vulkan refuses gemm and announces `gemm=no`: tests the "device without the operation" path; an emergency exit for a driver that computes wrong |
| `RODA_VULKAN_NO_GEMM_HALF=1` | the same for gemm in fp16 and bf16 (`gemm_f16=no gemm_bf16=no`); `cpu:0` keeps both |
| `RODA_VULKAN_NO_DENSE=1` | the same for the dense layer (`dense=no`; D-034): `mlp_chain` lists the device as `skipped`; `cpu:0` keeps it |
| `RODA_VULKAN_NO_DENSE_HALF=1` | the same for the fp16 and bf16 dense layer (`dense_f16=no dense_bf16=no`; D-066): the base refuses with `not_supported` before reaching Vulkan; `cpu:0` keeps them |
| `RODA_SYSFS_ROOT=PATH` | where `stability` reads sensors (default `/sys`); the tests point it at a fake tree |
| `RODA_MEASURE_GEMM_DIM=N` | **tests only:** the GEMM size of the device measurement, 16 to 1024 (default 1024). With a small GEMM the measurement ends in milliseconds even under ASan/TSan, but the GFLOP/s it gives **mean nothing**; a bad value is ignored (D-053) |
| `RODA_STABILITY_CORRUPT_ITER=I` | for testing only: corrupts iteration I of `stability`, and the verification must count an error |
| `RODA_SPLIT_CORRUPT_PIECE=I` | for testing only: corrupts piece I of `split`, and the verification of the assembled result must fail |
| `RODA_SPREAD_CORRUPT_TASK=I` | for testing only: corrupts the result of task I of `spread`, and the batch verification must fail |
