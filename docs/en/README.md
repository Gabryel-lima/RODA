<!-- roda-doc: source=README.md sha256=81faa7b2b6b650d4bf01221279ee186cc528f8149e6d82fc36e3804a2b56799f -->
# RODA

**Português (source):** [`README.md`](../../README.md). This page is a translation; if the two disagree, the Portuguese one wins.
Decision records (`D-NNN`), the history (`H-NNN`), the to-do list and the project plan exist in Portuguese only.

A runtime that coordinates heterogeneous accelerators (AMD and NVIDIA to begin with) for compute and
inference tasks, locally and over a network. The full plan, with its phases, is in
[`plan.md`](../../plan.md) (Portuguese).

> **Status (2026-11-13):** Phases 0 to 4 are implemented (inventory, common API, CPU and **Vulkan**
> backends, measurement with statistics, a runtime that distributes independent tasks, and
> **networking**: a `roda serve` lends one machine's GPUs to another), plus a bridge to NumPy, PyTorch and Keras.
> **Tested on hardware** (one combination of each; the exact row is in
> [`hardware-matrix.md`](../hardware-matrix.md)): AMD RX 5700 through RADV and NVIDIA RTX 4050 through the
> proprietary driver, both via Vulkan, and the RX 5700 lent to the laptop over a 1 Gb/s **direct cable**.
> **Not tested:** Wi-Fi, cable through a router, Windows, macOS, and the CUDA, HIP and OpenCL backends (they do not exist).
> **Performance:** results are correct, but splitting a matrix multiplication across the cards is still slower
> than the CPU with BLAS in the measurements taken ([`VIABILIDADE.md`](../VIABILIDADE.md)). What is missing is in
> [`PENDENCIAS.md`](../PENDENCIAS.md).

## What works today

| Piece | Where | Status |
|---|---|---|
| Machine inventory (Phase 0), read-only and sanitized | `tools/inventory.sh` | tested in the container |
| Standard errors, log, statistics (`summarize`) | `include/roda/status.hpp`, `log.hpp`, `stats.hpp` | tested |
| Device and buffer: write, read, copy, fill, saxpy, budget, device clock | `include/roda/device.hpp` | tested |
| Capability registry (fp16/fp64/int8, limits, free memory, reason when unavailable) | `include/roda/registry.hpp` | tested |
| `cpu` backend (reference, the tests' oracle) | `backends/cpu/` | tested |
| `vulkan` backend (loader opened at run time, staging, windows, timestamps; saxpy, `reduce_sum`, `gemm` in float32, fp16 and bf16) | `backends/vulkan/` | tested on lavapipe, on the RX 5700 (RADV) and on the RTX 4050 (NVIDIA); see the matrix |
| Transfer between devices | `include/roda/transfer.hpp` | tested |
| Runtime: independent tasks, shared queue, defined failures | `include/roda/runtime.hpp` | tested (including injected failures) |
| Network: `roda serve` + `remote` backend (key, HMAC, limits) | `include/roda/remote.hpp` | tested on loopback and over a 1 Gb/s direct cable |
| ML bridge: C API, Python module `roda`, PyTorch and Keras adapters | `include/roda/roda_c.h`, `python/roda/` | tested (inference only; see below) |
| CLI `roda info / selftest / bench / spread / split / stability / serve / keygen` | `src/cli/` | tested |

## Using it from PyTorch, TensorFlow or NumPy

RODA is also an installable library: the Python package **`roda-gpu`** (module `roda`) and a C API with
`find_package(roda)`. A matrix multiplication is cut into blocks, and each GPU, on this machine or on another one over the
network, computes a part. A card the framework does not support (the RX 5700 has no ROCm) takes part through Vulkan.
**Guide for using it in a project: [`USO.md`](USO.md).**

```sh
pip install "roda-gpu @ git+ssh://git@github.com/Gabryel-lima/RODA.git"
python -m roda                                     # library, configuration and devices
```

```python
import roda, roda.torch as rt
ctx = roda.Context()                               # servers and key from ~/.config/roda/config.toml or RODA_REMOTES
rt.offload_linears(model, ctx, gpu_only=True)      # the model's nn.Linear layers now run on the cards
y = model(x)
print(ctx.last_shares)                             # how many rows each card computed
```

Honest status: inference only, and matrix multiplication only; the result matches the frameworks, but it is **still
slower than the CPU** in the measurements taken ([H-012](../HISTORICO.md#h-012)). `make ml-demo REMOTE=<IP>:7700` repeats
the experiment; `make ml-test` runs the tests. Details in [FERRAMENTAS.md](FERRAMENTAS.md) and in decision D-021.

## Quick start

You need CMake ≥ 3.20, a C++20 compiler with `<format>` (**GCC 13+**, which Ubuntu 24.04 ships;
Clang 18 tested) and, for the Vulkan backend, only the Vulkan **headers**
(`libvulkan-dev` on Debian/Ubuntu). The loader (`libvulkan.so.1`) and the driver are used
if they exist; without them, the backend shows up as `unavailable`, with the reason.

`make preflight` checks all of that (read-only) and prints the install command that is missing.

```sh
make preflight       # what is missing on this machine (installs nothing)
make                 # builds (Release) into build/
make test            # tests; "skipped" = the hardware for that test is not here
make info            # backends and devices of this machine
make selftest        # SAXPY on each device, compared with the CPU
make bench           # upload, compute and download measured separately, with statistics
make spread          # independent tasks: each device alone vs all together
make spread KERNEL=gemm DIM=256   # the same with matrix multiplication (compute-bound)
make split           # ONE task cut across the devices vs whole on each one
make stability SECONDS_RUN=600    # long loop: errors, throughput drop, temperature and clock
make experiment LABEL=desktop-rx5700   # step 0 and the loads of the experiment plan (D-011), in experiments/
make vk-validate     # Vulkan conformance under the validation layers (exits 77 if nothing was validated)
make report LABEL=desktop-rx5700      # ONE file: prerequisites, inventory, tests, selftest, bench
make bundle                           # packs the code to carry on a USB stick (dist/)
make inventory LABEL=desktop-rx5700   # Phase 0: just the inventory, in inventory/
make docs            # checks that every main document has an up-to-date English version
make help            # every target, by section
```

The Makefile's help text and the output of the scripts in `tools/` are in Portuguese; the `roda` program itself
(`--help`, messages, errors) is in English.

Output of `roda info` in the development container (no GPU, with lavapipe):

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

## Connecting two machines

The server (`roda serve`) runs on **Linux** only. A Windows machine can boot from a USB stick with a live
Ubuntu, installing nothing and without touching its disk ([D-010](../DECISOES.md)); that is how the RX 5700 was tested.

1. **`make connect`** tells you which step you are at and what the next command is; the short guide is
   [`CONECTAR.md`](CONECTAR.md).
2. The path that worked end to end (direct cable, one line typed on the other machine) is in
   [`cabo-direto.md`](cabo-direto.md); the USB stick, in [`pendrive.md`](../pendrive.md) (Portuguese).
3. The other connections (router, Wi-Fi, local rehearsal), the firewall and what to do when it fails:
   [`rede.md`](rede.md). In short: `make keygen`, copy `roda.key`,
   `make serve LISTEN=<IP>:7700` on one machine and `make selftest REMOTE=<IP>:7700` on the other.
4. Tested on new hardware? `make report LABEL=<machine>` produces a single file (**review it** before publishing) and
   [`CONTRIBUTING.md`](CONTRIBUTING.md) says how to report it. The matrix only takes what actually ran.

## Documents

In English (this folder; `make docs` checks they are current, [D-030](../DECISOES.md)):

- [`USO.md`](USO.md): **using the library in a project** (NumPy, PyTorch, Keras, C).
- [`CONECTAR.md`](CONECTAR.md), [`cabo-direto.md`](cabo-direto.md) and [`rede.md`](rede.md): **connecting the two
  machines**, from the shortest to the most complete.
- [`FERRAMENTAS.md`](FERRAMENTAS.md): every Makefile and `tools/` command, with an example.
- [`CONTRIBUTING.md`](CONTRIBUTING.md), [`SECURITY.md`](SECURITY.md).

In Portuguese only:

- [`pendrive.md`](../pendrive.md): booting the other machine from a live USB stick.
- [`hardware-matrix.md`](../hardware-matrix.md): what was tested on which hardware.
- [`VIABILIDADE.md`](../VIABILIDADE.md): the measurements and the verdict on when splitting pays off.
- [`architecture.md`](../architecture.md): modules and contracts.
- [`testing.md`](../testing.md): tests, what each one covers and how to read "skipped".
- [`recovery.md`](../recovery.md): safety, rollback and GPU failures.
- [`plan.md`](../../plan.md): vision, phases and project rules (living document).
- [`PENDENCIAS.md`](../PENDENCIAS.md) (what is missing), [`HISTORICO.md`](../HISTORICO.md) (what was done) and
  [`DECISOES.md`](../DECISOES.md) (technical decisions and why).

## License

MIT ([`LICENSE`](../../LICENSE)). Run-time dependencies (the Vulkan loader and drivers)
are not distributed with RODA.
