<!-- roda-doc: source=docs/architecture.md sha256=a6e00e9a45ebdec1ecf13b4239fb5b78410e712286dc36c8ff1e969566677b7e -->
# Architecture

**Português (source):** [`architecture.md`](../architecture.md)

The overall design is in section 4 of [`plan.md`](../../plan.md) (Portuguese). This document describes **what already
exists in the code** and the contracts between the parts. What does not exist yet is marked.

```text
roda (CLI)  ──►  Registry  ──►  Backend "cpu"     ──►  CpuDevice     ─┐
 info            (capability     Backend "vulkan"  ──►  VulkanDevice  ─┼─► Buffer (memory of ONE device)
 selftest         registry)      ("not_built" stub without headers)   ─┘
                     │
                     └── BackendReport: available / unavailable (+reason) / not_built
```

```text
Runtime (Phase 3): one thread per device
  submit(task, Placement::on("vulkan:0"))  ──► vulkan:0's own queue
  submit(task, Placement::any())           ──► shared queue ──► each free device pulls
                                                                the next one that fits it
```

```text
Network (Phase 4, D-009)
  machine A: roda serve ──► Server ──► A's devices (cpu:0, vulkan:0...)
                              ▲ TCP: key handshake + HMAC per frame
  machine B: Registry ── "remote" backend ──► remote:0, remote:1... (they are Devices like the others)
```

Do not exist yet: a recovery manager beyond the runtime's rules, CUDA/HIP/OpenCL backends, asynchronous
queues, network encryption (see [`PENDENCIAS.md`](../PENDENCIAS.md), Portuguese).

## File map

| File | Role |
|---|---|
| `include/roda/status.hpp`, `src/core/status.cpp` | `Errc` (stable categories), `Status`, `Result<T>` |
| `include/roda/log.hpp`, `src/core/log.cpp` | leveled log (`RODA_LOG`) with a replaceable destination |
| `include/roda/device.hpp`, `src/core/device.cpp` | `DeviceInfo`, `Device`, `Buffer`; common validation and budget |
| `include/roda/backend.hpp` | the `Backend` contract and the factories `make_cpu_backend`, `make_vulkan_backend` |
| `include/roda/transfer.hpp`, `src/memory/transfer.cpp` | `transfer`: copy between buffers of any devices (through the host, in pieces) |
| `include/roda/stats.hpp`, `src/core/stats.cpp` | `summarize`: n, mean, sample standard deviation, minimum, maximum, median, CV |
| `src/cli/apply.cpp`, `src/cli/plan.cpp` (`compute_plan`/`print_plan`) | `roda apply` (D-048): measures and plans, takes each stage's model to the chosen machine (`remote_put_model`, `remote_model_stat`) and plans again with the server's disk measured from there |
| `src/cli/power.cpp`, `src/cli/power_probe.cpp` | the cards' power in `roda info` (D-050): `analyze_power` (pure) interprets what `read_power_inputs` read (DRM sysfs, `nvidia-smi`, `powerprofilesctl`, `powercfg`); read-only, the commands are shown |
| `src/gui/` (`gui_model`, `gui_views`, `soft_render`, `main`), `tools/gui.sh` | `roda-gui` (D-052, optional: `RODA_BUILD_GUI`): the state and the actions **without drawing** (`gui_model`), the Dear ImGui screens (`gui_views`), a software rasterizer that needs no window or GPU (`soft_render`) and the `--headless` CLI; the real window does not exist yet |
| `tools/sd.sh` | `make sd` (D-051): clones stable-diffusion.cpp at the pinned tag (commit and `ggml`'s verified), configures with Vulkan and builds `sd-cli` in `.tools/`; it only builds, it does not run a model |
| `include/roda/layered.hpp`, `src/linalg/layered.cpp`, `src/cli/layers.cpp` | `plan_layer_split` (pure) and `LayeredModel`: the MLP cut by **layers** across devices, in a micro-batch pipeline (mode 3, D-045); if a device drops in the middle of `forward`, the cut is redone with the ones left (or the recoverable one comes back) and the batch restarts (D-046); `LayeredModel::readmit` (on a call, every N `forward` calls or every N ms: D-069, D-075) brings back, on an explicit call, an excluded device that returned (D-067; `roda_layered_readmit` in the C API and `readmit()` in Python, D-068); `roda layers`; `roda_layered_*` in the C API and `roda.LayeredModel` in Python |
| `include/roda/measure.hpp`, `src/core/measure.cpp` | `measure_device`: GEMM and RAM write on the device, used by `roda plan` and by the server (`measure_device` of the protocol; D-044) |
| `src/cli/model.cpp`, `remote_put_model` (`backends/remote/`) and the server's `model_*` (`src/transport/server.cpp`) | sending a model file with a verified checksum and measurements made **on the server** (D-044) |
| `include/roda/disk.hpp`, `src/memory/disk.cpp` | `measure_disk_read`: sequential read of a file, in non-overlapping windows and dropping the cache (platform layer: POSIX with `posix_fadvise`; Windows unbuffered, `FILE_FLAG_NO_BUFFERING`, built with MinGW and **not run yet**; D-042, D-049) |
| `include/roda/plan.hpp`, `src/scheduler/plan.cpp`, `src/cli/plan.cpp` | `plan_placement`: a pure function that decides where each stage of a workload runs by memory and counts the bytes that cross the network (D-042); `roda plan` |
| `include/roda/runtime.hpp`, `src/scheduler/runtime.cpp` | `Runtime`: independent tasks, per-device + shared queue, failures (D-008) |
| `include/roda/remote.hpp` | `Server`, `ServerOptions`, `RemoteConfig`, `make_remote_backend`, key |
| `src/transport/crypto.{hpp,cpp}` | SHA-256, HMAC-SHA256, constant-time comparison, random bytes (internal) |
| `src/transport/wire.{hpp,cpp}` | frame, `ByteWriter`/`ByteReader`, `Connection` (deadline, HMAC), key file (internal) |
| `src/transport/server.cpp` | `Server`: handshake, closed set of operations, limits |
| `backends/remote/remote_backend.cpp` | the `remote` backend: each of the server's devices becomes a `Device` |
| `include/roda/registry.hpp`, `src/core/registry.cpp` | `Registry`: joins backends, does the probe, reports state |
| `backends/cpu/cpu_backend.cpp` | `cpu:0`, the obvious reference (no SIMD/threads) |
| `backends/vulkan/vulkan_backend.cpp` | `vulkan:N`: loader through `dlopen`, buffers, staging, SAXPY |
| `backends/vulkan/shaders/saxpy.comp` → `saxpy.spv.inc` | the GLSL shader and the embedded SPIR-V (`make shaders`) |
| `backends/vulkan/vulkan_stub.cpp` | replacement when built without Vulkan |
| `src/cli/main.cpp` | the `roda` program: options and dispatch |
| `src/cli/{info,selftest,bench,spread,serve}.cpp`, `cli.hpp`, `util.cpp` | one file per command; `JsonWriter` and common pieces |
| `include/roda/dtype.hpp` | `DType {f32, f16, bf16}` and the 16-bit conversions (to nearest, ties to even); fixed values in the C API and in the protocol (D-026) |
| `include/roda/matmul.hpp`, `src/linalg/matmul.cpp` | `matmul`, `batch_matmul`, `plan_matmul_pieces`: multiplication cut into row blocks on the runtime's queue, in any `DType` (D-021, D-026) |
| `include/roda/model.hpp`, `src/linalg/model.cpp` | `roda::ResidentModel`: the whole MLP on each device; `forward` in row blocks, each going through all the layers with `Device::dense` (D-035); `roda_model_*` in the C API, `roda.Model` in Python |
| `roda::ResidentMatrix` (in `matmul.hpp`) | the weight matrix that goes up to each device once and stays there between calls (D-033); `create_view` borrows the caller's bytes instead of copying (D-071); after a reconnect `Buffer::lost()` makes the weights go up again (D-074); `roda_tensor_*` in the C API, `roda.Tensor` in Python |
| `backends/vulkan/shaders/gemm_half.comp` → `gemm_half.spv.inc` | fp16 and bf16 gemm: `uint` with 2 elements per word, one invocation per pair of C elements (D-026) |
| `backends/vulkan/shaders/dense_half.comp` → `dense_half.spv.inc` | dense layer in fp16 and bf16: the half-precision gemm with the column bias (also 16-bit) and the ReLU after the rounding (D-066) |
| `backends/vulkan/shaders/dense.comp` → `dense.spv.inc` | dense layer: the gemm loop, plus the column bias and the ReLU (`s < 0 ? 0 : s`, so NaN stays NaN), switched by bits in the push constants (D-034) |
| `include/roda/roda_c.h`, `src/capi/capi.cpp` | C API (`libroda.so`): context, remotes, devices, `roda_matmul`, `roda_bmm`; no exceptions at the boundary |
| `python/roda/__init__.py` | Python module (`ctypes` + NumPy): `Context`, `matmul`, `bmm`, `linear` |
| `python/roda/torch.py`, `python/roda/tf.py` | adapters: `Linear`/`offload_linears` (PyTorch), `Dense` (Keras); inference only |
| `python/roda/config.py`, `python/roda/__main__.py` | configuration (argument > `RODA_REMOTES`/`RODA_KEY_FILE`/`RODA_TIMEOUT_MS` > `~/.config/roda/config.toml` > default) and `python -m roda` (D-025) |
| `pyproject.toml` | the `roda-gpu` package: `scikit-build-core` calls CMake; with `SKBUILD`, `libroda.so` goes inside the package |
| `python/roda/checkpoint.py` | `Checkpointer`: atomic automatic saving with checksum and a cost limit (D-022) |
| `examples/gemm_phases.cpp`, `examples/mlp_chain.cpp`, `examples/common.hpp` | measurements of modes 1 and 2 of D-023: the phases of a multiplication; MLP (`dense` layers: bias and ReLU) with resident weights and a split batch |
| `tools/llm.sh` | mode 3 of D-023: downloads, builds and orchestrates llama.cpp (Vulkan + RPC) in `.tools/`; it is not a dependency of RODA |
| `python/examples/ml_demo.py` | experiment: NumPy, PyTorch and Keras splitting multiplications, with a check |
| `tools/build_info.cmake` | generates `build_info.hpp` (commit, compiler) on every build |
| `tests/fault_backend.hpp` | fake backend with delay and scheduled failures (tests only) |
| `tools/inventory.sh`, `tools/sanitize.sh` | Phase 0: inventory and sanitizing |
| `tools/docs.sh`, `docs/en/` | the English version of the main documents and the check that it has not fallen behind (D-030) |
| `src/cli/{split,stability,matmul_cmd}.cpp` | `roda split` (ONE saxpy task cut into pieces across the devices), `roda stability` (saxpy in a loop for seconds, with the sysfs sensors) and `roda matmul` (D-061: `C = A·B` in R calls on the same runtime, to measure `skip_slow`, `decreasing` and the policy) |
| `include/roda/version.hpp` | RODA's version (SemVer); it goes up together with the `CHANGELOG` entry the owner decides |
| `src/scheduler/policy.{hpp,cpp}` | pure decisions of cost-aware scheduling: `sched::should_defer` (D-014: the slow device leaves the tail to a faster one) and `sched::should_hedge` (D-029) |
| `src/transport/sock.hpp` | the network's platform layer (D-036): POSIX sockets or Winsock, and the **only** place that turns a system error into English text (`system_error_text`, `resolver_error_text`; D-059) |
| `src/transport/server_unsupported.cpp` | `Server` where the server has not been ported yet (Windows): it builds and answers `not_supported` with the reason; the remote client works |
| `backends/vulkan/vk_dynlib.hpp` | opens the Vulkan loader on the spot (`dlopen` on Linux, `LoadLibrary` on Windows); the backend's platform layer (D-036, D-043) |
| `tools/preflight.sh`, `tools/report.sh` | `preflight`: checks, read-only, whether the machine builds and runs RODA; `report`: one file with everything (prerequisites, inventory, tests, selftest, bench) and, at the top, the **summary sheet** ("ficha") with what passed and what was not tested (D-062) |
| `tools/bundle.sh`, `tools/usb.sh`, `tools/usb/roda-auto.sh`, `tools/link.sh` | taking RODA to the other machine: the code package (`bundle`), the USB stick kit (`usb`, D-027) and the `roda-auto.sh` that runs **on the target**, and the direct cable up to `roda serve` (`link`, D-019) |
| `tools/experiment.sh`, `tools/resumo.sh` | the experiment plan of D-011 in one call and the reading file with the capability of the connected machines |
| `tools/glslang.sh`, `tools/vk-validate.sh` | the glslang pinned in `.tools/` (D-058) and Vulkan conformance under the validation layers |
| `tools/winpkg.sh`, `tools/ci.sh`, `tools/reverse.sh`, `tools/mk` | the portable Windows package (D-036), the CI switch (D-028), the optional REA and Craft Anything (D-012) and the `make` that accepts `--option` after the target |
| `tests/architecture_map_test.py` | checks that this map cites every code file (D-063) |

## Contracts

**Device (`Device`).** Synchronous operations: when the function returns, it has finished or failed. The public
functions validate (size 0, range outside the buffer, buffer of another device,
budget) and only then call the backend's `do_*`; this way every backend returns the same `Errc` for the
same caller error. Thread-safe (the Vulkan backend serializes with a mutex).

**Operations.** `write`, `read`, `copy` (on the same device, no overlap), `fill`
(32-bit pattern, aligned to 4), `saxpy`, `reduce_sum` and `gemm` (D-015). `reduce_sum` and `gemm` exist on the CPU, in Vulkan and over the network
(D-018); `DeviceInfo::has_reduce_sum`/`has_gemm` say who implements them, and `TaskOptions::needs_*` makes the runtime filter.
`dense` (D-034) is the whole dense layer, `C = act(A·B + bias)`, with an optional bias and an activation `none` or `relu`; whoever has it
advertises `DeviceInfo::has_dense`, and the base checks the advertisement before the `do_dense` hook. It serves to keep a layer's activation
on the device and feed the next one (mode 2 of D-023).
In Vulkan: gemm and dense with one invocation per element of C, sliced into submissions of up to 2^27 multiplications; reduce_sum in a
fan-out-64 tree with two temporaries outside the budget. `last_device_time_ms` returns the time measured on the
device itself (timestamps in Vulkan), separate from the host time.

**Capabilities.** `DeviceInfo` carries, besides the name and the memory: subgroup, largest allocation,
largest buffer visible to a kernel (`max_kernel_buffer_bytes`), free memory at the probe
(`VK_EXT_memory_budget`), fp64/fp16/int8 and whether there is a clock of its own. An unknown field stays 0/false.
Asking for a buffer larger than `max_allocation_bytes` gives `not_supported` before going to the driver.

**Between devices.** `transfer` uses `copy` on the same device and, between devices,
reads and writes through the host in pieces (8 MiB by default). There is no P2P between AMD and NVIDIA.

**Memory.** Each `Buffer` lives whole on one device. The budget (`memory_budget`) is
checked **before** going to the driver, so that running out of memory is a predictable `out_of_memory` and
not a driver error in the middle of the work. Default budget: 90% of the largest `DEVICE_LOCAL` heap in
Vulkan (limited by the free memory at the probe), 50% of RAM on the CPU; `limit_memory_budget` only lowers it.
What is charged is what the driver allocated (`Buffer::allocated_bytes`, the request rounded to its alignment), not the
request; `Buffer::size` remains the limit of the operations. Copy intermediates and gemm temporaries stay out (D-031).

**Ownership.** `Buffer` is the caller's `unique_ptr` and has to die before the device; the
device belongs to the `Registry`. Destroying a `VulkanDevice` with live buffers logs an error.

**Unavailable backend.** `Backend::probe` returns `unavailable` with the reason (loader missing,
`vkCreateInstance` failed). A device seen but not opened (no compute queue, `vkCreateDevice`
failed) goes to `BackendReport::skipped`, with the reason.

## Vulkan backend: internal decisions

- **Memory:** buffer in a `DEVICE_LOCAL` type. If that type is also `HOST_VISIBLE|HOST_COHERENT`
  (lavapipe, integrated GPU, Resizable BAR), the buffer stays mapped and copies are `memcpy`. Otherwise,
  each copy goes through a staging buffer on the host + `vkCmdCopyBuffer`. `RODA_VULKAN_FORCE_STAGING=1`
  forces staging to test it where mapping would exist (test `conformance_vulkan_staging`).
- **Synchronization:** one command buffer per operation, with a global memory barrier at the start and another
  for host/copy at the end; it waits for the fence with a 10 s deadline (`kFenceTimeoutNs`). Correct and simple,
  without overlapping copy and compute (left for Phase 3, with measurement).
- **Failures:** `VK_ERROR_DEVICE_LOST` or an expired deadline leave the device "broken": every following
  operation returns the same error, without touching the driver. Nothing restarts by itself.
- **Buffer windows:** a kernel only sees `maxStorageBufferRange` bytes of each buffer (128 MiB on
  lavapipe, the minimum of the specification). SAXPY splits larger buffers into windows aligned to
  `minStorageBufferOffsetAlignment`, one submission per window. `RODA_VULKAN_WINDOW_BYTES` reduces the
  window to test the split with small buffers (test `conformance_vulkan_window`).
- **Budget:** 90% of the largest local heap, limited by the free memory reported by
  `VK_EXT_memory_budget` at the probe (another program may be using the VRAM).
- **SAXPY:** a group of 64 invocations (below the guaranteed minimum of 128); if `n/64` exceeds
  `maxComputeWorkGroupCount[0]`, the dispatch is split into slices (`base` in the push constants).
- **Numeric results:** the GPU may fuse `a*x + y` into an FMA; the comparison uses a relative
  tolerance of 1e-6 (≈ 8 float ulp), justified in `kSelftestRelTol`.

**Reading buffers (H-013).** `do_read` only copies directly from the mapping when the memory has a CPU cache
(`VulkanBuffer::host_cached`). The card's memory mapped on RADV is "write-combined": good for writing, ~0.15 GB/s for
reading. Otherwise, the read goes through `vkCmdCopyBuffer` to an intermediate requested with `HOST_CACHED` (without such a type,
no cache). Measured: 4 MiB in 27 → 6.7 ms on the RX 5700 and 13.5 → 2.1 ms on the RTX 4050.

## Runtime (Phase 3)

Decision and failure rules in [D-008](../DECISOES.md). Summary of the contract:

- **Task** = `std::function<Status(Device&)>` + `TaskOptions` (placement, estimated memory,
  attempts, software filter). `submit` returns a `std::future<TaskResult>` (status, where it
  ran, devices tried, queue wait, duration).
- **Choice in the shared queue:** the free device takes the first task that fits in its **free**
  budget right now and that it has not tried yet. There is no cost model: the fastest one
  simply comes back sooner and takes more.
- **Failure:** `device_lost`/`timeout` remove the device from the runtime and fail its own queue;
  `out_of_memory`, `device_lost` and `timeout` return the shared task to the queue (up to
  `max_attempts`, excluding whoever already tried). A task that no healthy device can hold fails
  at once, instead of waiting forever.
- **Duplication (A3, [D-029](../DECISOES.md)), opt-in:** with `RuntimeOptions::hedge` and `submit_hedged(HedgedTaskFn, ...)`, an
  idle device may run a **copy** of the task another one is still executing, if by the averages the copy finishes sooner
  (`sched::should_hedge`). The first success wins; the future is ready without waiting for the loser, which finishes later. The function
  receives the **attempt index** and each attempt writes only to its own state (contract in `runtime.hpp`).
- **Metrics:** per device, tasks ok/failed/cancelled, duplicates started and lost, busy time, queue, memory peak.
- **No preemption:** a running task is not interrupted; the deadline of each GPU operation
  (10 s in Vulkan) is what avoids hanging forever.

## Network (Phase 4)

Decision, threats and cost in [D-009](../DECISOES.md); the frame and handshake format is at the
top of `src/transport/wire.hpp`. Summary of the contract:

- **Server:** listens on `127.0.0.1` by default; another address only if given. One thread per
  connection, up to `max_connections`; the next one is closed at once. Each connection has its own table
  of buffers (handle → `Buffer`), with a limit on count and bytes; everything is freed when the
  connection ends, for any reason.
- **Hostile input:** size checked before allocating; `ByteReader` never goes past the end; a request
  with extra or missing bytes is refused; a wrong magic, version, type or HMAC closes the connection.
- **Client:** one `Session` per server, shared by its devices, one request at a
  time. Writes and reads larger than the frame go in pieces. A dropped network or an expired deadline
  break the session (`device_lost`/`timeout`) and the runtime removes those devices (D-008); an error from the
  device on the other side arrives with the original code.
- **A broken connection does not release the descriptor** until the owner closes it: this way the server's `stop()`
  can bring down connections from another thread without hitting a reused descriptor.

## ML bridge (D-021)

Three layers, each knowing only the one below: **C++** (`roda::matmul` over `Runtime`) → **C** (`roda_c.h`, the
stable boundary for other languages) → **Python** (`roda.Context` with NumPy) → **adapters** per framework.

- **Cut:** `C = A·B` becomes row blocks of A; each block is a `needs_gemm` task of the shared queue, so the
  fastest device pulls more (D-008). `plan_matmul_pieces` is a pure function: 1 block below `kMinSplitMacs`
  (2^24), otherwise `kPiecesPerDevice` (4) per eligible device, never fewer than `kMaxGemmMacs` (2^30) requires.
- **Ownership:** the matrices belong to the caller and the tasks read and write directly in them (disjoint regions of C), so the
  function waits for **all** the tasks before returning, even on error. `B` stays in one buffer per device during the
  call (`Shared::b_cache`) and is released before the return, with the runtime free of tasks that use it.
- **Who is left out:** no `gemm`, software with `gpu_only`, outside `only`, or whose buffer limit cannot hold a
  block. With no one left: `unavailable`, before queueing.
- **Failure:** a block that fails by memory, loss or deadline is redone on another device (`max_attempts`); the first
  definitive error is returned with the block number.
- **C boundary:** no exception crosses (`guarded`); error = a `roda_status` code (the values of `Errc`) plus
  `roda_last_error`. A context serializes calls with a mutex.
- **Python:** `ctypes` with declared `argtypes` (without them 64-bit pointers are truncated); the call releases the GIL.
  The adapters convert tensor → NumPy float32 on the host → tensor; the result comes out without gradient (inference only).

## Half precision (D-026)

- **Where the type lives:** the `Buffer` is bytes; the type is an argument of the operation (`Device::gemm(DType, ...)`). The base validates sizes in
  bytes of the type, the known type and the capability (`has_gemm_f16`, `has_gemm_bf16`) before the `do_gemm_dtype` hook.
- **Vulkan:** the shader reads and writes `uint` (2 16-bit elements per word). A word with two writers would be a race:
  each invocation computes a **pair** of neighboring elements of C and writes the whole word. The `VkBuffer` has its size rounded up to a
  multiple of 4 bytes (the `Buffer`'s does not change) so that the last pair of a matrix with an odd count fits; without it the validation
  layer reports `VUID-VkDescriptorBufferInfo-range-00342`. fp16 uses `unpackHalf2x16`/`packHalf2x16` (the rounding of the write
  is the driver's); bf16 is done by hand.
- **Network:** protocol 4 (capabilities in the list and `MsgType::gemm_dtype = 32`).
- **C and Python boundary:** `roda_matmul_t` and `roda_bmm_t` take `void *` and `roda_dtype`; Python works with `uint16` (the
  bits) for half precision and only uses `ml_dtypes` to deliver NumPy `bfloat16` arrays.

## Dense layer (D-034)

- **Contract:** `Device::dense(m, n, k, a, b, bias, act, c)`; `bias` NULL = no bias; `Activation {none = 0, relu = 1}` with
  fixed values (they go in the protocol). The base validates sizes, owners, `c` distinct from the inputs, `k > 0`, the known activation,
  the `kMaxGemmMacs` limit and the `has_dense` capability, in that order, before the `do_dense` hook.
- **ReLU:** `v < 0 ? 0 : v` in both backends. The comparison is false for NaN, so NaN goes through the layer.
- **CPU:** product, sum and bias in `double`; rounds to float and only then cuts.
- **Vulkan:** `dense.comp`, 4 storage buffers (A, B, bias, C) and 20 bytes of push constants (`m`, `n`, `k`, `base`, `flags`).
  With no bias, the bias binding receives A's buffer (every binding needs a valid buffer) and the bit stays zero. The slices
  are the gemm's. `RODA_VULKAN_NO_DENSE=1` removes the advertisement.
- **Network:** protocol 5 (`has_dense` in the list and `MsgType::dense = 34`); bias handle 0 (`kNoBufferHandle`) = no bias.
- **Outside the C API and Python** for now: they come with the resident model API (an ML bridge pending item).
- **Sigmoid and GELU (D-076):** `Activation::sigmoid = 2` and `gelu = 3` (tanh approximation; `activation_apply` is the contract), in f32, f16 and bf16; protocol 11; Vulkan keeps the activation code in bits 1 and 2 of the push constants.
- **Half precision (D-066):** `Device::dense(DType, m, n, k, a, b, bias, act, c)` with `f16` or `bf16`; the overload without a type is `f32`.
  Capabilities `has_dense_f16` and `has_dense_bf16` (hook `do_dense_dtype`); the bias has `n` elements of the type. CPU: product, sum
  and bias in `double`, **one** rounding to the type, and the ReLU after it. Vulkan: `dense_half.comp` (one invocation per pair of C
  elements, 24 bytes of push constants, no extension; `RODA_VULKAN_NO_DENSE_HALF=1` removes the advertisement; 1 ulp tolerance on fp16,
  as in the gemm). Network: protocol 10 (`MsgType::dense_dtype = 52`, both capabilities in the device list).

## Resident model (D-035)

- **Contract:** `ResidentModel::create(layers)` checks and copies; `forward(rt, reg, m, x, y, opt)` cuts the batch into row
  blocks (the same `plan_matmul_pieces`, with the cost per row of the widest layer) and puts them on the runtime's queue.
- **In a block:** it ensures the model is on the device (everything or nothing goes up, once; the per-device map is protected by a mutex,
  as in D-033), uploads the input, calls `Device::dense` layer by layer with only two live activations at a time, and downloads the
  output. The task's reservation counts only those two activations.
- **Eligible:** `has_dense`, `only`, `allow_software` and the buffer limits; the others go in `TaskOptions::exclude`.
- **Ownership in the C API:** like the tensors: the context knows the live models and `roda_destroy` leaves them orphaned.
- **Weights `(inputs × outputs)`:** the B of `C = A·B`, as in `dense` and in `roda_tensor`.
