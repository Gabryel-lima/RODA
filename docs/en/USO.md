<!-- roda-doc: source=docs/USO.md sha256=8cea97957adf9df13987e7e4632e8e9c252481fb9192f844cf4321813591b133 -->
# Using RODA in your project

**Português (source):** [`USO.md`](../USO.md)

RODA lets several GPUs work together, from any vendor, on this machine or on others over the network, from
NumPy, PyTorch and Keras. A card the framework does not support (for example, an AMD card without ROCm) takes part through Vulkan.
This guide is for people who want to use the library in a project. To develop RODA itself, see the [`README.md`](README.md) and
[`CLAUDE.md`](../../CLAUDE.md) (Portuguese).

> **Status (0.1.0-dev):** Linux x86-64 only; inference only (no training); float32, float16 and bfloat16; the operation that runs
> on the device is matrix multiplication. The result matches the frameworks; speed depends on the case, and the measurements are in
> [`VIABILIDADE.md`](VIABILIDADE.md). Decisions in D-021 (ML bridge) and D-025 (package and configuration).

## 1. Install

**Prerequisites** (on the machine that will use it): Linux, Python 3.11+, a Vulkan driver for the GPU (Mesa for AMD and Intel;
the NVIDIA driver brings its own) and, to build, CMake 3.20+ and a C++20 compiler with `<format>` (GCC 13+). Check with
`make preflight` inside the repository.

```sh
# inside your project's virtual environment
pip install "roda-gpu @ git+ssh://git@github.com/Gabryel-lima/RODA.git"     # straight from the repository
# or, from a local copy:
pip install /path/to/RODA
# or, from a package built with `make wheel`:
pip install roda_gpu-0.1.0.dev0-py3-none-linux_x86_64.whl
```

`pip` compiles the core (a few minutes). On a low-memory machine, limit the processes:
`CMAKE_BUILD_PARALLEL_LEVEL=2 pip install ...`. The package brings the `roda` module, `libroda.so` and the `roda` program
(`roda info`, `roda serve`, `roda keygen`). PyTorch and TensorFlow are not mandatory dependencies:
`pip install "roda-gpu[torch]"` or `"roda-gpu[tensorflow]"` pulls them in.

A `.whl` built on one machine needs the same glibc or newer and the libstdc++ of GCC 13 or newer; for other
distributions, install from source.

**Check:** `python -m roda` shows where the library came from, the configuration in use and the devices that opened.

## 2. Using this machine only

```python
import numpy as np, roda

with roda.Context() as ctx:
    print([d.id for d in ctx.devices])        # ['cpu:0', 'vulkan:0', 'vulkan:1', ...]
    c = ctx.matmul(a, b, gpu_only=True)       # a: (..., m, k), b: (k, n); float32, float16 or bfloat16
    print(ctx.last_shares)                    # how many rows each card computed
```

**PyTorch**, with an existing model (the `nn.Linear` layers start running on RODA):

```python
import torch, roda, roda.torch as rt

ctx = roda.Context()
rt.offload_linears(model, ctx, gpu_only=True, min_weights=100_000)   # only large layers are worth the trip
with torch.no_grad():
    y = model(x)
```

**Resident weights (D-033).** In a layer the weights are the same on every call; only the activations change. A `Tensor`
uploads the weights to each card **once** (on the first computation it does with them) and leaves them there:

```python
w = ctx.tensor(weights)               # (k, n); the data is copied (`borrow=True`: no copy, D-071; the array must not change)
for batch in batches:
    y = ctx.matmul(batch, w)          # only `batch` and `y` travel
print(w.uploads)                      # how many cards received the weights
w.close()                             # gives the cards' memory back (closing the context does too)
```

In PyTorch this is already the default: `offload_linears` keeps each `nn.Linear`'s weights on the cards and re-sends them by
itself when they change (`resident=False` goes back to sending on every call). Three cautions: the weights take up each card's
memory for as long as the tensor lives; the copy does **not follow** the original array (new weights need `ctx.tensor` again);
and, in PyTorch, a write through `weight.data` is not noticed (call `layer.refresh()`). Keras has no resident weights yet. How
much it pays depends on how much transport weighs: over the network on loopback, 1.2× to 1.9×; on the same machine, within the
noise (measurements in [H-028](../HISTORICO.md#h-028); not measured on the real cards yet).

**Resident model (D-035).** One step further: the **whole** MLP lives on each card, and one layer's activation feeds the next
without going through the computer. Only the input goes up and only the output comes down; the batch is split into row blocks
among the cards that advertise the dense layer (`Device.has_dense`):

```python
model = ctx.model([
    (w1, b1, "relu"),                 # weights (inputs, outputs): the TRANSPOSE of PyTorch's weight
    (w2, None, "relu"),               # bias is optional
    (w3, b3, None),                   # the last one without activation
])
y = model(x)                          # x (..., inputs) -> y (..., outputs), in float32
print(model.uploads)                  # how many cards received the model
model.close()
```

Only float32, bias and ReLU for now, and each card must hold the whole model. The same cautions as for `Tensor` apply (copy,
memory, closing). The PyTorch and Keras adapters do not use it yet. Measured only in the container: over the network on
loopback, the model took ~29% less time than layer by layer with resident weights; on the same machine, within the noise
([H-031](../HISTORICO.md#h-031); not measured on the cards yet).

**A model bigger than one card: layer split (D-045, D-046).** When the model does not fit on one card, each card holds **only a run of
layers** and the batch crosses all of them, in a pipeline: what counts is the **sum** of the memories, not each one's.

```python
model = ctx.layered_model([(w1, b1, "relu"), (w2, None, "relu"), (w3, b3, None)], micro_rows=256)
y = model(x)                          # same shapes as Context.model
print([(s.device, s.first_layer, s.layer_count) for s in model.stages])    # where each run ended up
print(model.replacements)             # how many times the cut was redone after a drop
model.close()
```

If a card (or a server) drops in the middle of `model(x)`, the cut is **redone with the ones that are left** and **only what has not yet left the last stage starts
over** (finished rows stay, `model.resumed_rows`; D-072); a card that declares itself recoverable (`Context(reconnect_s=...)`) and comes back stays, with the weights sent again. If what is
left cannot hold the model, `RodaError` `device_lost` is raised. A card that dropped and did not come back stays **out of this model** until you call `model.readmit()`
(or set `model.readmit_every = N`, which does it every N calls, or `model.readmit_interval_ms = T`, which does it at the start of a call if T ms have passed since the last attempt, with no background thread; D-067, D-069, D-073, D-074). float32 and dense layers only. Checked on fake devices and with a local `roda serve` that drops; **not**
with a real card or over Wi-Fi. On the command line: `make layers` ([`FERRAMENTAS.md`](FERRAMENTAS.md)).

**Half precision (fp16 and bf16).** Pass arrays of the same type and the computation is done in that type: only **half the
bytes** go to the cards (over the network, transport dropped ~38% in the measurements: [`VIABILIDADE.md`](VIABILIDADE.md)).
Each product and the sum are done in float32 and only the result is rounded to the type.

```python
c = ctx.matmul(a.astype(np.float16), b.astype(np.float16))     # returns float16
c = ctx.matmul(a32, b32, dtype="bfloat16")                      # converts and returns bfloat16 (needs the ml_dtypes package)
bits = ctx.matmul_bits(a_bits, b_bits, "bfloat16")              # without ml_dtypes: uint16 arrays holding the bits
```

Mixing types (one in float16 and the other in float32) is an error, not a silent conversion. Only the cards that announce the
type take part (`python -m roda` shows `half=f16+bf16`). In PyTorch, `model.half()` or `.to(torch.bfloat16)` before
`offload_linears`; in Keras, a `Dense` with `dtype="float16"` or `"bfloat16"`.

**Keras:** `roda.tf.Dense(ctx, existing_dense_layer)`. **Batches of matrices:** `ctx.bmm(a, b)`.
**Automatic saving of long jobs:** `roda.checkpoint.Checkpointer` (see the docstring; docstrings are in Portuguese).

## 3. Using another machine's GPUs

The other machine runs `roda serve` and lends its cards. Both need the **same key**.

```sh
roda keygen --out ~/.config/roda/roda.key        # once, on one machine; copy the file to the other (USB stick, scp)
roda serve --listen 192.168.50.125:7700 --key-file ~/.config/roda/roda.key   # on the machine that lends
```

And tell the user side where the server is, **without touching the code**:

```toml
# ~/.config/roda/config.toml
remotes = ["192.168.50.125:7700"]
key_file = "roda.key"        # relative to this folder
timeout_ms = 30000           # deadline of each request; 0 = default
```

Priority order: argument of `roda.Context(...)` > environment variables (`RODA_REMOTES`, `RODA_KEY_FILE`,
`RODA_TIMEOUT_MS`, `RODA_CONFIG` for another file) > file > default (local devices only).
`roda.Context(remotes=[])` ignores the configuration and uses this machine only. An invalid value is an error, never ignored.

The other machine's devices show up as `remote:N`. A server that is down does not stop the context from opening: it
just does not contribute (`python -m roda` says so). If a card drops in the middle of a computation, its piece is redone on another.

**Who computes the tail.** By default (`pull`) the free card pulls the next block, so a slow card (the remote one) may take the last one and delay
the end of the computation. `roda.Context(policy="cost_aware")` (in C, `roda_set_policy(ctx, RODA_POLICY_COST_AWARE)` before `roda_start`) makes the
slow one leave the tail to a faster one that would finish earlier; the result of the computation is the same. Proven only with fake devices: **whether
it pays off on your machines, measure it** (in `spread`, `--policy cost` has already given an inconclusive result, [`FERRAMENTAS.md`](FERRAMENTAS.md)).

**Which system does the other machine need?** Today the server runs on Linux only. The paths, from most to least ready:

| The other machine has | Status | How |
|---|---|---|
| Linux installed | **Works; the network between two machines was not run this way.** `roda serve` on an installed Linux was tested on the laptop (Ubuntu 26.04) and in the container, over loopback; over the network it is the same binary (inference) | [`rede.md`](rede.md) |
| Another system, booted from a **live Linux USB stick** (does not touch the disk) | **Tested** on 2026-11-12: live Ubuntu 26.04, RX 5700, direct cable ([H-010](../HISTORICO.md#h-010)) | [`CONECTAR.md`](CONECTAR.md), [`cabo-direto.md`](cabo-direto.md); `tools/link.sh` automates the network and SSH from this machine |
| Windows with **WSL2** | **Not tested.** Hypothesis: the GPU in WSL2 goes through the Windows driver and Vulkan depends on Mesa's "dzn"; it may show up as `cpu:0` only | not promised; if you try, `roda info` says what opened and why |
| **Native Windows** or **macOS** | **Does not exist.** The Vulkan backend and the network do not compile outside Linux (the file stops with `#error`) | port postponed ([D-010](../DECISOES.md)); use the USB stick |

**Security:** the connection is authenticated by the key, but it is **not encrypted**. Use it on a home network or a direct
cable; to cross the internet, put it inside SSH or WireGuard. Treat the key like a password.

## 4. Language models larger than one card

For an LLM that does not fit on any of your cards, RODA orchestrates llama.cpp with Vulkan and RPC, which splits the model
by layers across the machines (`make llm` in the repository; [`FERRAMENTAS.md`](FERRAMENTAS.md)). Measured: a 9 GB
model across a 6 GB card and an 8 GB card, at 21 tokens/s. This is not in the Python module yet.

## 5. From C or C++

```sh
cmake --install build --prefix ~/.local         # or: make install PREFIX=~/.local
```

```cmake
find_package(roda 0.1 REQUIRED)                 # CMAKE_PREFIX_PATH=~/.local
target_link_libraries(my_program PRIVATE roda::roda)
```

The installed API is the C one (`#include <roda/roda_c.h>`): `roda_create`, `roda_add_remote`, `roda_start`, `roda_matmul`,
`roda_bmm`, `roda_tensor_create`, `roda_matmul_resident`, `roda_tensor_destroy` (resident weights), `roda_model_create`,
`roda_model_forward`, `roda_model_destroy` (resident model), `roda_layered_create`, `roda_layered_forward`, `roda_layered_destroy` (layer-split model), `roda_last_share`,
`roda_set_policy`, `roda_policy_get` (queue policy), `roda_last_error`, `roda_destroy`. Each function is documented in the header (Doxygen comments
in Portuguese). The C++ API is unstable and is for those who build together with RODA.

## 6. When something does not work

| Symptom | What to do |
|---|---|
| `OSError: could not load ... libroda.so` | reinstall the package; or point `RODA_LIB` at the library |
| Only `cpu:0` shows up | the card's Vulkan driver did not load: `roda info` shows the reason on the `vulkan` backend line |
| Error message in English | on purpose: the library's and `roda`'s messages are in English; the text states the cause and, when possible, what to check |
| No `remote:N` | is `roda serve` up? is the key the same on both sides? `python -m roda` shows the configuration it read |
| `RodaError: ... unavailable` with `gpu_only=True` | there is no real GPU (only CPU and software drivers) |
| Slower than without RODA | expected for small matrices and for light operations over the network; see [`VIABILIDADE.md`](VIABILIDADE.md) |
