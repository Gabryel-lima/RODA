<!-- roda-doc: source=docs/hardware-matrix.md sha256=162af112398cb15b26dd9163a863a380fcdffd618a3e2b09bfa7fdbe5cc59090 -->
# Hardware matrix

**Portuguese (source):** [`hardware-matrix.md`](../hardware-matrix.md)

Only what ran `make test` + `make selftest` on the exact combination of the row counts as **tested**
(plan rule 7). "AMD" or "NVIDIA" is not enough: generation, driver, system and API change the result.
(The matrix is a record: the "Data, commit, quem" column is *date, commit, who*; "agente" is the AI agent, "dono" is the owner;
H-NNN and D-NNN point to entries of `HISTORICO.md` and `DECISOES.md`, which are in Portuguese.)

Legend: ✅ passed · ❌ failed (see the note) · ⏳ not tested · — not applicable

| Device | System / kernel | Driver / runtime | Backend | `make test` | `selftest` | Date, commit, who |
|---|---|---|---|---|---|---|
| llvmpipe (lavapipe, **software**) | Ubuntu 24.04 (container) | Mesa 25.2.8, LLVM 20.1.2, Vulkan 1.4.318 | vulkan | ✅ (+ `vk-validate`) | ✅ | 2026-11-03, `aef7702` (H-001), agent |
| llvmpipe (lavapipe, **software**), review with `reduce_sum`/`gemm` skipped | Ubuntu 24.04 (container) | Mesa 25.2.8, LLVM 20.1.2 | vulkan | ✅ 39/39 (+ `vk-validate`, with and without staging) | — (not run in this review) | 2026-11-09, see H-008, agent |
| Reference CPU | Ubuntu 24.04 (container) | — | cpu | ✅ | ✅ | 2026-11-03, `aef7702` (H-001), agent |
| Reference CPU: `reduce_sum`, `gemm` | Ubuntu 24.04 (container) | — | cpu | ✅ (`conformance_cpu`, `transport`) | — | 2026-11-04, see H-007 (D-015), agent |
| llvmpipe (lavapipe, **software**): `reduce_sum`, `gemm` | Ubuntu 24.04 (container) | Mesa 25.2.8, LLVM 20.1.2 | vulkan | ✅ (`conformance_vulkan`, staging, window; + `vk-validate`) | — | 2026-11-09, see H-009 (D-018), agent |
| `remote:N` over loopback (two processes) | Ubuntu 24.04 (container) | the devices above, via `roda serve` | remote | ✅ (`transport`, `remote_two_processes`) | ✅ | 2026-11-03, `6123b38` (H-002), agent |
| AMD Radeon RX 5700 (Navi 10, RDNA 1), `0x1002:0x731f` | Ubuntu 26.04.1 **live** from a USB stick, kernel 7.0.0-30 | RADV, Mesa 26.0.8, Vulkan 1.4.335 | vulkan | ✅ `test_conformance vulkan`, with and without staging (test binary sent over SSH; H-013); the rest of `make test` did not run there | ✅ saxpy n=2^20, error 0 (local and as `remote:1`) | 2026-11-12, `1e1223b`+changes (H-010), owner and agent |
| NVIDIA RTX 4050 Laptop (AD107), `0x10de:0x28a1` | Ubuntu 26.04.1, kernel 7.0.0-43 | NVIDIA 595.99.02, Vulkan 1.4.329 | vulkan | ✅ `make check` on this machine (which devices each test covers was not checked) | ✅ saxpy n=2^20, error 0 | 2026-11-12, `1e1223b`+changes (H-010), agent |
| **Half-precision gemm** (fp16 and bf16; D-026): Intel RPL-P, RTX 4050 (NVIDIA 595.99.02), llvmpipe and RX 5700 (RADV Mesa 26.0.8) | the two machines above | Vulkan 1.0 (no extension) | vulkan + cpu + remote | ✅ `conformance` on the 4 devices (RX 5700 with and without staging); ✅ `make vk-validate` on the laptop (NVIDIA, Intel, llvmpipe), **not** on the RX 5700 | ✅ `gemm_phases --dtype f16/bf16`: equal results across devices; RX 5700 over the network −38% total time | 2026-11-13, H-017, agent |
| **Resident model** (`roda::ResidentModel`, `roda_model_*`, `Context.model`; D-035): reference CPU, llvmpipe (**software**) and `remote:N` over loopback | Ubuntu 24.04 (container) | Mesa 25.2.8, LLVM 20.1.2 | cpu + vulkan + remote | ✅ `capi` (C++ and C), `python_model` (also against a `roda serve` on loopback) | — | 2026-11-13, H-031, agent. **Did not run** on the RX 5700 nor on the RTX 4050 |
| **Dense layer** (`Device::dense`: multiplication + bias + ReLU; D-034): reference CPU, llvmpipe (**software**) and `remote:N` over loopback | Ubuntu 24.04 (container) | Mesa 25.2.8, LLVM 20.1.2 | cpu + vulkan + remote | ✅ `conformance` (with NaN and infinity), `transport`, `cli_cases`; ✅ `make vk-validate` with and without staging | ✅ `mlp_chain --all-devices`: equal outputs across devices | 2026-11-13, `1649cfd` (H-030), agent. **Did not run** on the RX 5700 nor on the RTX 4050 |
| **Round of 2026-11-14**: `conformance` (with `dense`, `reduce_sum`, `gemm`, half precision) + `make vk-validate` (with and without staging) on the **RX 5700** (RADV Mesa 26.0.8) and on the **RTX 4050** (NVIDIA 595.99.02); the laptop's `ctest` 96/96 | the two machines above | Vulkan | vulkan + remote | ✅ RX 5700 (`test_conformance`, `core`, `runtime`, `dtype`, `policy` on the desktop; the whole `ctest` did **not** run there), ✅ RTX 4050 (`ctest` 96/96), ✅ `vk-validate` on both | ✅ remote `selftest` (7 devices), `stability` 120 s with no error, `spread`/`split`/`modes`/`ml-demo`/`experiment` over the cable | 2026-11-14, `70aac91`, H-032, agent |
| **Second round, 2026-11-14 (by the owner)**: RTX 4050 (NVIDIA 595.99.02) and RX 5700 (RADV Mesa 26.0.8) | the two machines above | Vulkan | vulkan + remote | ✅ `make check`, `make debug`, `make tsan`, `vk-validate` on the laptop and on the RX 5700, tests on the desktop | ✅ remote `selftest`; `stability` **600 s** with no error on both; `droptest` ❌ because of a script defect (fixed, H-041) | 2026-11-14, `d49b665`, H-041, owner and agent |
| **RX 5700 with `power_dpm_force_performance_level=high`** (RADV Mesa 26.0.8) | Ubuntu 26.04.1 live | Vulkan | vulkan | — | ✅ `bench --kernel gemm --dim 1024`: 374.7 GFLOP/s (146.5 on `auto`); `droptest` with the cable: serve drops the connection after 26 s and stays up | 2026-11-14, H-042, owner and agent |
| **Windows x86-64 (client), built with MinGW-w64 GCC 13.2** — checked **under Wine 10**, not on a Windows | Ubuntu 26.04 (Wine) → live desktop | — (no Vulkan in this build) | cpu + remote | ✅ `test_core`, `dtype`, `policy`, `cli_util`, `runtime`, `conformance cpu` under Wine | ✅ remote `selftest`: RX 5700 over the cable, error 0 (under Wine) | 2026-11-14, H-043, agent. **Real Windows: ⏳** |
| `remote:N` over a **direct cable** 1 Gb/s (laptop → desktop) | the two above | `roda serve` on the live desktop, via `link.sh remote` | remote | — | ✅ the 3 remotes (CPU, RX 5700, llvmpipe), error 0 | 2026-11-12, H-010, agent |
| ML bridge (`roda::matmul` via NumPy, PyTorch 2.15 and TensorFlow 2.22): Intel RPL-P + RTX 4050 local + RX 5700 remote | the two machines above, direct cable | Vulkan on all three (ANV, NVIDIA 595.99.02, RADV 26.0.8) | vulkan + remote | ✅ `capi`, `python_*` on the laptop | ✅ `ml_demo.py`: outputs equal to the frameworks'; the 3 GPUs computed parts | 2026-11-12, H-012, agent |
| llama.cpp `b12321`, Vulkan + RPC (external tool, D-023): local RTX 4050 + RX 5700 over RPC | the two machines above, direct cable | Vulkan (NVIDIA 595.99.02; RADV 26.0.8) | — (not a RODA backend) | ✅ `tools_llm_*` (with fakes) | ✅ `llm.sh bench`: Qwen2.5-14B (9 GB) at 21.0 tokens/s split; does not load alone | 2026-11-12, H-014, agent |
| RX 5700 | ⏳ | ROCm/HIP | hip (does not exist) | — | — | — |
| RTX 4050 | ⏳ | CUDA | cuda (does not exist) | — | — | — |
| desktop ↔ laptop over Ethernet (direct cable 1 Gb/s) | ✅ | — | remote | ✅ `selftest`, `spread`, `split`, `experiment` (H-032); `droptest` did not | ✅ | 2026-11-14, H-032 |
| desktop ↔ laptop over Wi-Fi | ⏳ | — | remote | ⏳ | ⏳ | — |

## How to fill in a row

1. `make inventory LABEL=<machine>`; review the file and publish it in `docs/inventory/`.
2. `make test` and `make selftest`; copy the `roda info` and the selftest output into the history
   entry (`docs/HISTORICO.md`).
3. Fill in system, kernel, driver version (from `roda info`, field `driver=`), the result and the
   commit. If it fails, ❌ with the message: a documented failure is also a result.

## What is expected (hypothesis, not fact)

- **RX 5700 on Vulkan:** RADV (Mesa) has supported RDNA 1 for years, so the hypothesis is that the
  Vulkan backend works without installing anything beyond the distribution's Mesa. It needs
  `make selftest` to become fact.
- **RX 5700 on ROCm/HIP:** Navi 10 (gfx1010) is not in the official list of supported GPUs of
  recent ROCm versions (check the documentation of the version in use before any installation; the
  plan says not to force an incompatible ROCm).
- **RTX 4050 on Vulkan:** NVIDIA's proprietary driver exposes Vulkan; the same RODA binary should
  find it as `vulkan:N` on the laptop.
