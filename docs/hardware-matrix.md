# Matriz de hardware

**English:** [`en/hardware-matrix.md`](en/hardware-matrix.md)

Só entra como **testado** o que rodou `make test` + `make selftest` na combinação exata da linha
(regra 7 do plano). "AMD" ou "NVIDIA" não bastam: geração, driver, sistema e API mudam o resultado.

Legenda: ✅ passou · ❌ falhou (veja a nota) · ⏳ não testado · — não se aplica

| Dispositivo | Sistema / kernel | Driver / runtime | Backend | `make test` | `selftest` | Data, commit, quem |
|---|---|---|---|---|---|---|
| llvmpipe (lavapipe, **software**) | Ubuntu 24.04 (container) | Mesa 25.2.8, LLVM 20.1.2, Vulkan 1.4.318 | vulkan | ✅ (+ `vk-validate`) | ✅ | 2026-11-03, `aef7702` (H-001), agente |
| llvmpipe (lavapipe, **software**), revisão com `reduce_sum`/`gemm` pulados | Ubuntu 24.04 (container) | Mesa 25.2.8, LLVM 20.1.2 | vulkan | ✅ 39/39 (+ `vk-validate`, com e sem staging) | — (não rodado nesta revisão) | 2026-11-09, ver H-008, agente |
| CPU de referência | Ubuntu 24.04 (container) | — | cpu | ✅ | ✅ | 2026-11-03, `aef7702` (H-001), agente |
| CPU de referência: `reduce_sum`, `gemm` | Ubuntu 24.04 (container) | — | cpu | ✅ (`conformance_cpu`, `transport`) | — | 2026-11-04, ver H-007 (D-015), agente |
| llvmpipe (lavapipe, **software**): `reduce_sum`, `gemm` | Ubuntu 24.04 (container) | Mesa 25.2.8, LLVM 20.1.2 | vulkan | ✅ (`conformance_vulkan`, staging, janela; + `vk-validate`) | — | 2026-11-09, ver H-009 (D-018), agente |
| `remote:N` por loopback (dois processos) | Ubuntu 24.04 (container) | os dispositivos acima, via `roda serve` | remote | ✅ (`transport`, `remote_two_processes`) | ✅ | 2026-11-03, `6123b38` (H-002), agente |
| AMD Radeon RX 5700 (Navi 10, RDNA 1), `0x1002:0x731f` | Ubuntu 26.04.1 **ao vivo** por pendrive, kernel 7.0.0-30 | RADV, Mesa 26.0.8, Vulkan 1.4.335 | vulkan | ✅ `test_conformance vulkan`, com e sem staging (binário de teste enviado por SSH; H-013); o resto do `make test` não rodou lá | ✅ saxpy n=2^20, erro 0 (local e como `remote:1`) | 2026-11-12, `1e1223b`+mudanças (H-010), dono e agente |
| NVIDIA RTX 4050 Laptop (AD107), `0x10de:0x28a1` | Ubuntu 26.04.1, kernel 7.0.0-43 | NVIDIA 595.99.02, Vulkan 1.4.329 | vulkan | ✅ `make check` nesta máquina (que dispositivos cada teste cobre não foi conferido) | ✅ saxpy n=2^20, erro 0 | 2026-11-12, `1e1223b`+mudanças (H-010), agente |
| **gemm em meia precisão** (fp16 e bf16; D-026): Intel RPL-P, RTX 4050 (NVIDIA 595.99.02), llvmpipe e RX 5700 (RADV Mesa 26.0.8) | as duas máquinas acima | Vulkan 1.0 (sem extensão) | vulkan + cpu + remote | ✅ `conformance` nos 4 dispositivos (RX 5700 com e sem staging); ✅ `make vk-validate` no notebook (NVIDIA, Intel, llvmpipe), **não** na RX 5700 | ✅ `gemm_phases --dtype f16/bf16`: resultados iguais entre dispositivos; RX 5700 pela rede −38% de tempo total | 2026-11-13, H-017, agente |
| **Modelo residente** (`roda::ResidentModel`, `roda_model_*`, `Context.model`; D-035): CPU de referência, llvmpipe (**software**) e `remote:N` por loopback | Ubuntu 24.04 (container) | Mesa 25.2.8, LLVM 20.1.2 | cpu + vulkan + remote | ✅ `capi` (C++ e C), `python_model` (também num `roda serve` em loopback) | — | 2026-11-13, H-031, agente. **Não rodou** na RX 5700 nem na RTX 4050 |
| **Camada densa** (`Device::dense`: multiplicação + viés + ReLU; D-034): CPU de referência, llvmpipe (**software**) e `remote:N` por loopback | Ubuntu 24.04 (container) | Mesa 25.2.8, LLVM 20.1.2 | cpu + vulkan + remote | ✅ `conformance` (com NaN e infinito), `transport`, `cli_cases`; ✅ `make vk-validate` com e sem staging | ✅ `mlp_chain --all-devices`: saídas iguais entre os dispositivos | 2026-11-13, `1649cfd` (H-030), agente. **Não rodou** na RX 5700 nem na RTX 4050 |
| **Rodada de 2026-11-14**: `conformance` (com `dense`, `reduce_sum`, `gemm`, meia precisão) + `make vk-validate` (com e sem staging) na **RX 5700** (RADV Mesa 26.0.8) e na **RTX 4050** (NVIDIA 595.99.02); `ctest` do notebook 96/96 | as duas máquinas acima | Vulkan | vulkan + remote | ✅ RX 5700 (`test_conformance`, `core`, `runtime`, `dtype`, `policy` no desktop; o `ctest` inteiro **não** rodou lá), ✅ RTX 4050 (`ctest` 96/96), ✅ `vk-validate` nas duas | ✅ `selftest` remoto (7 dispositivos), `stability` 120 s sem erro, `spread`/`split`/`modes`/`ml-demo`/`experiment` pelo cabo | 2026-11-14, `70aac91`, H-032, agente |
| **Segunda rodada, 2026-11-14 (pelo dono)**: RTX 4050 (NVIDIA 595.99.02) e RX 5700 (RADV Mesa 26.0.8) | as duas máquinas acima | Vulkan | vulkan + remote | ✅ `make check`, `make debug`, `make tsan`, `vk-validate` no notebook e na RX 5700, testes no desktop | ✅ `selftest` remoto; `stability` **600 s** sem erro nas duas; `droptest` ❌ por defeito do script (consertado, H-041) | 2026-11-14, `d49b665`, H-041, dono e agente |
| **RX 5700 com `power_dpm_force_performance_level=high`** (RADV Mesa 26.0.8) | Ubuntu 26.04.1 ao vivo | Vulkan | vulkan | — | ✅ `bench --kernel gemm --dim 1024`: 374,7 GFLOP/s (146,5 no `auto`); `droptest` com cabo: serve solta a conexão em 26 s e segue de pé | 2026-11-14, H-042, dono e agente |
| **Windows x86-64 (cliente), compilado com MinGW-w64 GCC 13.2** — conferido **no Wine 10**, não num Windows | Ubuntu 26.04 (Wine) → desktop ao vivo | — (sem Vulkan nesta build) | cpu + remote | ✅ `test_core`, `dtype`, `policy`, `cli_util`, `runtime`, `conformance cpu` no Wine | ✅ `selftest` remoto: RX 5700 pelo cabo, erro 0 (no Wine) | 2026-11-14, H-043, agente. **Windows real: ⏳** |
| `remote:N` por **cabo direto** 1 Gb/s (notebook → desktop) | as duas acima | `roda serve` no desktop ao vivo, via `link.sh remote` | remote | — | ✅ os 3 remotos (CPU, RX 5700, llvmpipe), erro 0 | 2026-11-12, H-010, agente |
| Ponte de ML (`roda::matmul` via NumPy, PyTorch 2.15 e TensorFlow 2.22): Intel RPL-P + RTX 4050 locais + RX 5700 remota | as duas máquinas acima, cabo direto | Vulkan nas três (ANV, NVIDIA 595.99.02, RADV 26.0.8) | vulkan + remote | ✅ `capi`, `python_*` no notebook | ✅ `ml_demo.py`: saídas iguais às dos frameworks; as 3 GPUs calcularam partes | 2026-11-12, H-012, agente |
| llama.cpp `b12321`, Vulkan + RPC (ferramenta externa, D-023): RTX 4050 local + RX 5700 por RPC | as duas máquinas acima, cabo direto | Vulkan (NVIDIA 595.99.02; RADV 26.0.8) | — (não é backend do RODA) | ✅ `tools_llm_*` (com falsos) | ✅ `llm.sh bench`: Qwen2.5-14B (9 GB) a 21,0 tokens/s dividido; não carrega sozinho | 2026-11-12, H-014, agente |
| RX 5700 | ⏳ | ROCm/HIP | hip (não existe) | — | — | — |
| RTX 4050 | ⏳ | CUDA | cuda (não existe) | — | — | — |
| desktop ↔ notebook por Ethernet (cabo direto 1 Gb/s) | ✅ | — | remote | ✅ `selftest`, `spread`, `split`, `experiment` (H-032); `droptest` não | ✅ | 2026-11-14, H-032 |
| desktop ↔ notebook por Wi-Fi | ⏳ | — | remote | ⏳ | ⏳ | — |

## Como preencher uma linha

1. `make inventory LABEL=<máquina>`; revise o arquivo e publique em `docs/inventory/`.
2. `make test` e `make selftest`; copie o `roda info` e a saída do selftest para a entrada do
   histórico (`docs/HISTORICO.md`).
3. Preencha sistema, kernel, versão do driver (do `roda info`, campo `driver=`), o resultado e o
   commit. Se falhar, ❌ com a mensagem: falha documentada também é resultado.

## O que se espera (hipótese, não fato)

- **RX 5700 no Vulkan:** o RADV (Mesa) dá suporte a RDNA 1 há anos, então a hipótese é que o
  backend Vulkan funcione sem instalar nada além do Mesa da distribuição. Precisa do
  `make selftest` para virar fato.
- **RX 5700 no ROCm/HIP:** a Navi 10 (gfx1010) não aparece na lista oficial de GPUs suportadas
  das versões recentes do ROCm (verificar na documentação da versão em uso antes de qualquer
  instalação; o plano manda não forçar ROCm incompatível).
- **RTX 4050 no Vulkan:** o driver proprietário da NVIDIA expõe Vulkan; o mesmo binário do RODA
  deve achá-la como `vulkan:N` no notebook.
