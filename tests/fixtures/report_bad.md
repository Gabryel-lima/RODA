(FIXTURE MONTADO PARA TESTE: o formato é o que o roda e o ctest imprimem; os valores são inventados e NÃO são medição de máquina nenhuma. Entrada do teste report_ficha.)

# Relatório RODA — fixture-ruim

## Pré-requisitos

$ sh tools/preflight.sh
Sistema
  OK     Ubuntu 26.04 LTS (kernel 7.0.0)
  OK     memória livre: 20000 MiB
Para usar a GPU
  AVISO  aviso numero 1
  AVISO  aviso numero 2
  AVISO  aviso numero 3
  AVISO  aviso numero 4
  AVISO  aviso numero 5
  AVISO  aviso numero 6
  AVISO  aviso numero 7
  OK     loader do Vulkan (libvulkan.so.1)

pronto para compilar (0 aviso(s)).
[saída: 0]

## Versão

$ build/roda --version
roda 0.1.0-dev (commit abc1234-dirty, GNU 13.3.0, Release)
[saída: 0]

## Backends e dispositivos

$ build/roda info
roda 0.1.0-dev (commit abc1234-dirty, GNU 13.3.0, Release)

Backends:
  cpu      available    devices=1
  vulkan   unavailable  unavailable: Vulkan loader did not open (libvulkan.so.1)
  opencl   not_built

Devices:
  cpu:0      Fake CPU [x86_64, 12 cores, 12 threads]
             what: CPU, roda reference kernels (C++)
             type=cpu (no PCI ids: not a PCI device)
             driver=roda reference kernels (C++)
  vulkan:0   fake llvmpipe
             what: software GPU emulated on the CPU
             type=cpu (software) vendor=software (Mesa) (PCI 0x10005) device=0x0000
             driver=llvmpipe Mesa 25.2  vulkan_api=1.4.0
[saída: 0]

## Inventário da máquina

## Sistema operacional

$ cat /etc/os-release
PRETTY_NAME="Ubuntu 26.04 LTS"
[saída: 0]

## Testes (ctest; 'Skipped' = hardware ausente, não é erro)

$ ctest --test-dir build --output-on-failure
 1/128 Test   #1: core ................................   Passed    0.00 sec
 2/128 Test  #26: cli_cases ........................***Failed    7.00 sec
 2/128 Test  #79: tools_win_disk ......................***Skipped   0.01 sec
 3/128 Test  #80: tools_win_vulkan ....................***Skipped   0.01 sec
 4/128 Test #113: python_torch ........................***Skipped   0.12 sec

99% tests passed, 1 tests failed out of 128

The following tests FAILED:
	 26 - cli_cases (Failed)
[saída: 0]

## roda selftest

$ build/roda selftest
saxpy, n=1048576, a=2.5, tolerance=1e-06 (relative)
  PASS cpu:0      Fake CPU: 0.4 ms, max_rel_error=0, mismatches=0
  FAIL vulkan:0   fake llvmpipe: 0.9 ms, max_rel_error=0, mismatches=0
[saída: 0]

## roda bench (cada fase com mediana, desvio e coeficiente de variação)

$ build/roda bench --repeat 10
bench saxpy: n=4194304 (16.0 MiB per buffer), warmup=3, repeat=10, 2026-11-20T00:00:00Z

vulkan:0  Fake Radeon GPU
  phase       host med   host mean +- sd (cv)   host min   host max   device med  rate
  upload         3.100   3.200 +- 0.220 (7%)      3.000      3.700            -  5.10 GB/s (host)
  compute        1.000   1.010 +- 0.020 (2%)      0.990      1.050        0.900  50.00 GB/s
  download       2.000   2.100 +- 0.300 (14%)      1.900      2.800            -  8.00 GB/s (host)
  check: PASS (max_rel_error=0, mismatches=0)
cpu:0  Fake CPU
  upload         0.500   0.510 +- 0.020 (4%)      0.490      0.560            -  30.00 GB/s (host)
  check: PASS (max_rel_error=0, mismatches=0)
(prazo de 300s estourado)
[saída: 124]
