<!-- roda-doc: source=docs/VIABILIDADE.md sha256=21745346d2cafdcedd0783dc491be79000603d0f3b673391c40701f62a717c0b -->
# Feasibility on the owner's hardware (assessment of 2026-11-12)

**Português (source):** [`VIABILIDADE.md`](../VIABILIDADE.md)

What the measurements say about using the two machines together, scenario by scenario. Each number points to where it came from
([H-010](../HISTORICO.md#h-010), [H-012](../HISTORICO.md#h-012), [H-013](../HISTORICO.md#h-013)). **Fact** is what was measured;
**inference** is arithmetic done on top of what was measured; **hypothesis** has not been tested yet. Almost everything here is **one run per
case**: it serves to decide the next step, not as a performance characterization.

## The hardware

| | Laptop | Desktop |
|---|---|---|
| CPU | Intel Core i5-13420H (12 threads) | AMD Ryzen 5 3600 (12 threads) |
| GPU | NVIDIA RTX 4050 Laptop (6 GB) + integrated Intel RPL-P | AMD Radeon RX 5700 (8 GB) |
| System | Ubuntu 26.04.1, NVIDIA driver 595.99.02 | Ubuntu 26.04.1 live, RADV (Mesa 26.0.8) |
| Network | 1000 Mb/s port (the most it advertises) | 1000 Mb/s port (same) |

Link: direct cable, 1000 Mb/s negotiated, ~0.56 ms ping.

## The numbers that decide

**A 1024x1024x1024 multiplication (4 MiB per matrix), by phase, in ms** (standalone meter, median of 5; after the
read fix of H-013):

| Where | Send A and B | Compute | Bring back C | Total |
|---|---:|---:|---:|---:|
| RTX 4050, local | 5.7 | **3.7** | 2.1 | 12.0 |
| RX 5700, local (measured inside the desktop) | 2.7 | **15.0** | 6.7 | 24.7 |
| Integrated Intel, local | 3.4 | 63 | 1.5 | 69 |
| RX 5700 **over the network** | 88.1 | 15.0 | 42.6 | 146.7 |
| NumPy on the laptop's CPU (BLAS), for comparison | — | ~8 | — | ~8 |

**Independent tasks** (`make experiment`, plan D-011; gain of the set over the best single device; measured noise
of 4.4%):

| Load | Laptop only (RTX + Intel) | Laptop + desktop over the network |
|---|---:|---:|
| L1: 256 small tasks (1 MiB) | 1.38x | **0.44x** |
| L2: 32 medium tasks (4 MiB) | 1.61x | 1.33x |
| L3: 4 large tasks (64 MiB) | 1.47x | **0.25x** |
| L4: 32 tasks with a lot of computation (32 passes) | 1.29x | **1.71x** |

## The three ways of splitting a model (D-023, measured in H-014)

| Mode | What each card keeps | What crosses the network | Uses the sum of | Measured (one run) | Worth it when |
|---|---|---|---|---|---|
| **1. Per operation** (`roda::matmul`, ML bridge) | nothing between calls | A, B and C on every multiplication | speed | MLP through PyTorch: 738 ms against 382 ms on the CPU | does not pay off yet: transport dominates |
| **2. Per batch, resident weights** (`examples/mlp_chain`) | the whole model | only the input and the output of the batch's slice | **speed** | RTX 4050: 295 ms; RTX + RX 5700 over the network: **236 ms (1.25x)**; PyTorch on the CPU: 333 to 382 ms | the model fits on each card and the batch is large |
| **3. Per layers** (llama.cpp, Vulkan + RPC, `make llm`) | a part of the layers | the activations between the parts, at every token | **memory** | 9 GB model: **does not load** on the RTX 4050 alone; split: **21.0 tokens/s** of generation | the model does not fit on a single card |

**Splitting by each card's capacity (H-015):** the right proportion depends on the work. More layers on the RTX 4050 speed up
reading the prompt (329 → 435 tokens/s) and not generation (21.3 → 19.2): generating text depends on memory speed, and there
the RX 5700 seems to be the fastest (hypothesis from the datasheets). The desktop's RAM and CPU also enter the same model,
but they cost a lot (10% of the model on them: generation from 21.3 to 11.3 tokens/s): they serve to **fit**, not to speed up.

Mode 3 with a model that **fits** on one card gets worse: the 1 GB one does 155.9 tokens/s on the RTX 4050 alone and 61.4 split with
the RX 5700 (fact). Splitting by layers buys memory, not speed.

## Assessment by scenario

| Scenario | Feasible today? | Why |
|---|---|---|
| **1. The laptop's two GPUs on independent tasks** | **Yes** | Fact: a gain of 1.29x to 1.61x on every load, above the noise. |
| **2. Laptop + desktop on tasks with a lot of computation and little data** | **Yes** | Fact: 1.71x on load L4 and 1.99x on 24 matrix multiplications (H-010). Computation weighs more than transport. |
| **3. Laptop + desktop on tasks with a lot of data and little computation** | **No** | Fact: 0.25x and 0.44x. The 1 Gb/s network carries ~0.1 GB/s; the remote's slow task delays the set (the tail of D-008). |
| **4. PyTorch/Keras sending each multiplication to RODA (today's bridge)** | **Works, but does not pay off** | Fact: same result as the framework, with the 3 GPUs working; 1.9x to 2.4x **slower** than the CPU (738 against 382 ms on the MLP; 219 against 92 ms on `Dense`). Each call uploads and downloads the data. |
| **5. The RX 5700 over the network, one multiplication at a time** | **No, with this cable** | Fact: 131 ms of transport for 15 ms of computation. Inference: computation grows with n³ and transport with n², so they would tie near n ≈ 10,000, beyond the limit of one block. |
| **5b. A model with the weights resident on each card and the batch split (mode 2)** | **Yes, with a modest gain** | Fact: RTX 4050 + RX 5700 in 236 ms against 295 ms for the RTX alone (1.25x) and 333 to 382 ms for PyTorch on the CPU. It is still a measurement program: the library does not have this mode. |
| **5c. A language model that fits on no card (mode 3)** | **Yes** | Fact: Qwen2.5-14B Q4_K_M (9 GB) runs at 21.0 tokens/s with the layers split between the RTX 4050 (6 GB) and the RX 5700 (8 GB); alone on the RTX 4050 it does not load. |
| **6. Adding up the memory of the two cards in one block (8 + 6 GB)** | **No** | Limit of the design (plan, section 1): each block has to fit on the card that takes it. A job can be **split** between them; the memory cannot be merged. |
| **7. Training a model across the two cards** | **Not implemented** | The bridge is inference only (no gradient). Automatic saving (D-022) exists, but the training itself would run in the framework. |
| **8. Wi-Fi** | **Not tested** | Hypothesis: worse than the cable in everything that has data (0.02 to 0.1 GB/s and variable latency). It would only make sense in scenario 2. |

## What would make the ML scenario viable (4 and 5)

In the order the numbers point to. What was at the top of the list in H-012 (the kernel) **went down**: the per-phase measurement
showed that, on the RTX 4050, computation is already faster than the CPU and the time went into the back-and-forth of the data.

1. **Keep the tensors on the card between operations.** Fact: of the 12 ms of a multiplication on the RTX 4050, 7.8 ms is
   local transport. Inference: with the weights sent once and the activations staying on the card, a multi-layer
   model would pay for transport only at the input and the output. It is the biggest gain and applies to both machines.
2. **Split the model, not the operation, when the other card is on the network.** Inference from scenario 5: over the network it only
   pays to send a big piece of work with little data (a whole batch going through layers that are already on the
   remote card; or half of the layers on each machine). It is the design of llama.cpp with RPC (D-014), the baseline to measure.
3. **A faster multiplication kernel.** Fact: the RTX 4050 did 2^31 operations in 3.7 ms, ~580 GFLOP/s. Inference: it is
   a small fraction of what the card reaches in float32; the CPU with BLAS did ~420 GFLOP/s. After item 1, this becomes
   the limit.
4. **A faster network** is not solved by code: both ports stop at 1000 Mb/s. Hypothesis: 2.5 Gb/s adapters at both
   ends would give ~2.5x on transport, still far from closing scenario 5.

## Stopping criterion: met (H-014)

The criterion was: a whole MLP on the **RTX 4050 alone**, with the weights on the card, has to be faster than PyTorch on the
laptop's CPU. **Fact:** 268 to 295 ms against 333 to 382 ms in the first runs; in the fair comparison (the **same**
model in PyTorch, in the same session, 5 runs), **288 ms against 330 ms: 1.15x**. **It passed, narrowly**, in two sessions.
Consequence (D-023): mode 2 enters the library; the small margin confirms that the multiplication kernel becomes the limit
right after. The measurement program has no bias or activation (RODA does not yet compute them on the device); a real model
needs them, and that is the first item of the pending list.

## Note of 2026-11-13: resident weights (D-033)

The first step this assessment pointed to (not re-sending the weights on every call) exists: `ctx.tensor` and the pattern of
`offload_linears` ([H-028](../HISTORICO.md#h-028)). **Measured only in the container** (CPU, lavapipe and loopback): where the weights cross
the network the time drops 1.2x to 1.9x; on the same machine, nothing measurable. The assessment above **does not change** until it is measured on the two cards:
the activations and the result keep traveling on every call.

## What this assessment does not cover

- PyTorch or TensorFlow with their own GPU (CUDA on the RTX 4050): not installed; the comparison is against the CPU. Strong hypothesis:
  PyTorch with CUDA on the RTX 4050 alone beats everything here for models that fit in 6 GB. What RODA adds is the
  RX 5700, which those frameworks do not use.
- Real models (convolution, attention): only dense multiplication was measured.
- The cable dropping in the middle of a job: the guided test exists (`make link ARGS=droptest`), but it depends on someone pulling
  the cable and has not been run yet.
- `make vk-validate` on the GPUs: the validation layers are not installed on either machine.
