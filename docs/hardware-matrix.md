# Matriz de hardware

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
| AMD Radeon RX 5700 (Navi 10, RDNA 1) | ⏳ (Ubuntu 24.04 ao vivo por pendrive, veja [`pendrive.md`](pendrive.md)) | ⏳ (esperado: RADV do Mesa) | vulkan | ⏳ | ⏳ | — |
| NVIDIA RTX 4050 Laptop (AD107) | ⏳ | ⏳ (driver NVIDIA proprietário) | vulkan | ⏳ | ⏳ | — |
| RX 5700 | ⏳ | ROCm/HIP | hip (não existe) | — | — | — |
| RTX 4050 | ⏳ | CUDA | cuda (não existe) | — | — | — |
| desktop ↔ notebook por Ethernet | ⏳ | — | remote | ⏳ | ⏳ | — |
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
