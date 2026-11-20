(FIXTURE REAL: saída verdadeira de `tools/report.sh --quick` num container sem GPU, 2026-11-20; entrada do teste report_ficha.)

# Relatório RODA — fixture-real

Data (UTC): 2026-11-20T01:13:54Z
Gerado por: tools/report.sh --quick (higienizado)
Como usar este arquivo: leia, tire o que for pessoal, e cole no chat ou copie para o pendrive de dados.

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

## Pré-requisitos

$ sh /home/user/RODA/tools/preflight.sh
Sistema
  OK     Ubuntu 24.04.5 LTS (kernel 6.18.44-fc-v726)
  OK     memória livre: 15602 MiB
Para compilar
  OK     make
  OK     cmake 3.28.3
  OK     g++ compila C++20 com <format> (g++ (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0)
  OK     cabeçalhos do Vulkan >= 1.2
  OK     git
Para usar a GPU
  OK     loader do Vulkan (libvulkan.so.1)
  OK     drivers Vulkan instalados: asahi_icd gfxstream_vk_icd intel_hasvk_icd intel_icd nouveau_icd radeon_icd virtio_icd
  AVISO  sem /dev/dri/renderD*: o driver da GPU não carregou (veja 'lspci -nnk' e as mensagens do kernel)
  AVISO  lspci ausente (pacote pciutils): não dá para listar as GPUs pelo PCI

pronto para compilar (2 aviso(s)).
[saída: 0]

## Versão

$ /home/user/RODA/build/roda --version
roda 0.1.0-dev (commit 451c0a7-dirty, GNU 13.3.0, Release)
[saída: 0]

## Backends e dispositivos

$ /home/user/RODA/build/roda info
roda 0.1.0-dev (commit 451c0a7-dirty, GNU 13.3.0, Release)

Backends:
  cpu      available    devices=1
  vulkan   available    devices=1

Devices:
  cpu:0      Intel(R) Xeon(R) Processor @ 2.10GHz [x86_64, 4 cores, 4 threads]
             what: CPU, roda reference kernels (C++)
             type=cpu (no PCI ids: not a PCI device)
             driver=roda reference kernels (C++)
             memory=16087.6 MiB budget=8043.8 MiB free_at_probe=unknown
             limits: max_alloc=unknown max_kernel_buffer=unknown workgroup=0 subgroup=0
             features: fp64=yes fp16=no int8=yes device_timer=no
             operations: saxpy=yes reduce_sum=yes gemm=yes gemm_f16=yes gemm_bf16=yes dense=yes
  vulkan:0   llvmpipe (LLVM 20.1.2, 256 bits)
             what: software GPU emulated on the CPU (shares the cores of cpu:0), used through Vulkan 1.4.318, driver: llvmpipe Mesa 25.2.8-0ubuntu0.24.04.5 (LLVM 20.1.2)
             type=cpu (software) vendor=software (Mesa) (PCI 0x10005) device=0x0000
             type=cpu (software) (no PCI ids: not a PCI device)
             driver=llvmpipe Mesa 25.2.8-0ubuntu0.24.04.5 (LLVM 20.1.2)  vulkan_api=1.4.318
             memory=16087.6 MiB budget=14478.9 MiB free_at_probe=15568.6 MiB
             limits: max_alloc=2048.0 MiB max_kernel_buffer=128.0 MiB workgroup=1024 subgroup=8
             features: fp64=yes fp16=yes int8=yes device_timer=yes
             operations: saxpy=yes reduce_sum=yes gemm=yes gemm_f16=yes gemm_bf16=yes dense=yes
[saída: 0]

## Inventário da máquina

## Sistema operacional

$ cat /etc/os-release
PRETTY_NAME="Ubuntu 24.04.5 LTS"
NAME="Ubuntu"
VERSION_ID="24.04"
VERSION="24.04.5 LTS (Noble Numbat)"
VERSION_CODENAME=noble
ID=ubuntu
ID_LIKE=debian
HOME_URL="https://www.ubuntu.com/"
SUPPORT_URL="https://help.ubuntu.com/"
BUG_REPORT_URL="https://bugs.launchpad.net/ubuntu/"
PRIVACY_POLICY_URL="https://www.ubuntu.com/legal/terms-and-policies/privacy-policy"
UBUNTU_CODENAME=noble
LOGO=ubuntu-logo
[saída: 0]

## Kernel

$ uname -srmo
Linux 6.18.44-fc-v726 x86_64 GNU/Linux
[saída: 0]

## CPU

$ lscpu | grep -E '^(Model name|Architecture|CPU\(s\)|Thread|Core|Socket|Vendor ID)'
Architecture:                            x86_64
CPU(s):                                  4
Vendor ID:                               GenuineIntel
Model name:                              Intel(R) Xeon(R) Processor @ 2.10GHz
Thread(s) per core:                      1
Core(s) per socket:                      4
Socket(s):                               1
[saída: 0]

## Memória

$ free -h
               total        used        free      shared  buff/cache   available
Mem:            15Gi       506Mi        15Gi        12Mi       352Mi        15Gi
Swap:             0B          0B          0B
[saída: 0]

## Disco (raiz e pasta atual)

$ df -h / .
Filesystem      Size  Used Avail Use% Mounted on
/dev/vda        252G  9.6G   30G  25% /
/dev/vda        252G  9.6G   30G  25% /
[saída: 0]

## GPUs no barramento PCI

$ lspci -nnk | grep -A4 -Ei 'VGA|3D|Display'
sh: 1: lspci: not found
[saída: 1]

## Módulos de kernel de GPU

$ lsmod | grep -E '^(amdgpu|radeon|nvidia|nvidia_drm|nvidia_uvm|nouveau|i915|xe) '
sh: 1: lsmod: not found
[saída: 1]

## Nós de dispositivo (render/kfd/nvidia)

$ ls -l /dev/dri /dev/kfd /dev/nvidia* 2>&1 | sed 's/ [0-9][0-9]* [A-Z][a-z][a-z] .*:[0-9][0-9] / /'
ls: cannot access '/dev/dri': No such file or directory
ls: cannot access '/dev/kfd': No such file or directory
ls: cannot access '/dev/nvidia*': No such file or directory
[saída: 0]

## Grupos do usuário (acesso a /dev/dri e /dev/kfd)

$ id -Gn
root
[saída: 0]

## Vulkan

$ vulkaninfo --summary 2>&1 | head -120
sh: 1: vulkaninfo: not found
[saída: 0]

## ICDs do Vulkan instalados

$ ls /usr/share/vulkan/icd.d /etc/vulkan/icd.d 2>&1
/etc/vulkan/icd.d:

/usr/share/vulkan/icd.d:
asahi_icd.json
gfxstream_vk_icd.json
intel_hasvk_icd.json
intel_icd.json
lvp_icd.json
nouveau_icd.json
radeon_icd.json
virtio_icd.json
[saída: 0]

## OpenCL

$ clinfo -l
(não instalado: clinfo)

## ROCm

$ if [ -r /opt/rocm/.info/version ]; then echo "/opt/rocm: $(cat /opt/rocm/.info/version)"; else echo '(sem /opt/rocm/.info/version)'; fi; command -v rocminfo >/dev/null && rocminfo 2>&1 | grep -E 'Marketing Name|Name:.*gfx|Compute Unit' | head -20
(sem /opt/rocm/.info/version)
[saída: 127]

## ROCm SMI

$ rocm-smi --showproductname
(não instalado: rocm-smi)

## NVIDIA SMI

$ nvidia-smi --query-gpu=name,driver_version,memory.total,pcie.link.gen.current,pcie.link.width.current --format=csv
(não instalado: nvidia-smi)

## CUDA (nvcc)

$ nvcc --version
(não instalado: nvcc)

## Erros recentes de GPU no log do kernel (deste boot)

$ journalctl -k -b --no-pager -p warning 2>&1 | grep -Ei 'amdgpu|radeon|nvidia|nouveau|drm|gpu' | tail -40
[saída: 0]

## Pacotes de driver/runtime (dpkg)

$ dpkg-query -W -f='${Package} ${Version}\n' | grep -Ei 'mesa|vulkan|amdgpu|radeon|rocm|hip|hsa|opencl|ocl-|clinfo|nvidia|cuda|libdrm|firmware|linux-image|linux-firmware|xserver-xorg-video' | sort
libdrm-amdgpu1 2.4.125-1ubuntu0.1~24.04.2
libdrm-common 2.4.125-1ubuntu0.1~24.04.2
libdrm-intel1 2.4.125-1ubuntu0.1~24.04.2
libdrm2 2.4.125-1ubuntu0.1~24.04.2
libgl1-mesa-dri 25.2.8-0ubuntu0.24.04.5
libglx-mesa0 25.2.8-0ubuntu0.24.04.5
libvulkan-dev 1.3.275.0-1build1
libvulkan1 1.3.275.0-1build1
mesa-libgallium 25.2.8-0ubuntu0.24.04.5
mesa-vulkan-drivers 25.2.8-0ubuntu0.24.04.5
ocl-icd-libopencl1 2.3.2-1build1
vulkan-validationlayers 1.3.275.0-1
[saída: 0]

## RODA: backends e dispositivos

$ /home/user/RODA/tools/../build/roda info
roda 0.1.0-dev (commit 451c0a7-dirty, GNU 13.3.0, Release)

Backends:
  cpu      available    devices=1
  vulkan   available    devices=1

Devices:
  cpu:0      Intel(R) Xeon(R) Processor @ 2.10GHz [x86_64, 4 cores, 4 threads]
             what: CPU, roda reference kernels (C++)
             type=cpu (no PCI ids: not a PCI device)
             driver=roda reference kernels (C++)
             memory=16087.6 MiB budget=8043.8 MiB free_at_probe=unknown
             limits: max_alloc=unknown max_kernel_buffer=unknown workgroup=0 subgroup=0
             features: fp64=yes fp16=no int8=yes device_timer=no
             operations: saxpy=yes reduce_sum=yes gemm=yes gemm_f16=yes gemm_bf16=yes dense=yes
  vulkan:0   llvmpipe (LLVM 20.1.2, 256 bits)
             what: software GPU emulated on the CPU (shares the cores of cpu:0), used through Vulkan 1.4.318, driver: llvmpipe Mesa 25.2.8-0ubuntu0.24.04.5 (LLVM 20.1.2)
             type=cpu (software) vendor=software (Mesa) (PCI 0x10005) device=0x0000
             type=cpu (software) (no PCI ids: not a PCI device)
             driver=llvmpipe Mesa 25.2.8-0ubuntu0.24.04.5 (LLVM 20.1.2)  vulkan_api=1.4.318
             memory=16087.6 MiB budget=14478.9 MiB free_at_probe=15567.2 MiB
             limits: max_alloc=2048.0 MiB max_kernel_buffer=128.0 MiB workgroup=1024 subgroup=8
             features: fp64=yes fp16=yes int8=yes device_timer=yes
             operations: saxpy=yes reduce_sum=yes gemm=yes gemm_f16=yes gemm_bf16=yes dense=yes
[saída: 0]

## Testes

(pulados por --quick)

## roda selftest

$ /home/user/RODA/build/roda selftest --elements 10000
saxpy, n=10000, a=2.5, tolerance=1e-06 (relative)
  PASS cpu:0      Intel(R) Xeon(R) Processor @ 2.10GHz [x86_64, 4 cores, 4 threads]: 0.049 ms, max_rel_error=0, mismatches=0
       (CPU, roda reference kernels (C++))
  PASS vulkan:0   llvmpipe (LLVM 20.1.2, 256 bits): 2.164 ms, max_rel_error=0, mismatches=0
       (software GPU emulated on the CPU (shares the cores of cpu:0), used through Vulkan 1.4.318, driver: llvmpipe Mesa 25.2.8-0ubuntu0.24.04.5 (LLVM 20.1.2))
[saída: 0]

## roda bench

$ /home/user/RODA/build/roda bench --elements 100000 --repeat 3 --warmup 1
roda 0.1.0-dev (commit 451c0a7-dirty, GNU 13.3.0, Release)
bench saxpy: n=100000 (0.4 MiB per buffer), warmup=1, repeat=3, 2026-11-20T01:13:55Z
times in ms; rates from the median: compute uses the device clock when there is one,
upload/download always use the host (end to end)

cpu:0  Intel(R) Xeon(R) Processor @ 2.10GHz [x86_64, 4 cores, 4 threads]
  (CPU, roda reference kernels (C++))
  phase       host med   host mean +- sd (cv)   host min   host max   device med  rate
  upload         0.030    0.031 +- 0.001 (4%)      0.030      0.032            -  26.41 GB/s (host)
  compute        0.012    0.012 +- 0.000 (1%)      0.012      0.012            -  100.02 GB/s, 16.67 GFLOP/s (host)
  download       0.011    0.011 +- 0.000 (1%)      0.011      0.011            -  35.19 GB/s (host)
  check: PASS (max_rel_error=0, mismatches=0)
  overlap ceiling: 22.4% = min(copy, compute) / (copy + compute), an upper bound on what
  overlapping copy and compute could save; not a measurement

vulkan:0  llvmpipe (LLVM 20.1.2, 256 bits)
  (software GPU emulated on the CPU (shares the cores of cpu:0), used through Vulkan 1.4.318, driver: llvmpipe Mesa 25.2.8-0ubuntu0.24.04.5 (LLVM 20.1.2))
  phase       host med   host mean +- sd (cv)   host min   host max   device med  rate
  upload         0.054   0.059 +- 0.009 (15%)      0.054      0.070            -  14.74 GB/s (host)
  compute        0.459   0.500 +- 0.128 (26%)      0.398      0.644        0.176  6.81 GB/s, 1.13 GFLOP/s (device)
  download       0.030    0.030 +- 0.001 (3%)      0.029      0.031            -  13.19 GB/s (host)
  check: PASS (max_rel_error=0, mismatches=0)
  overlap ceiling: 32.4% = min(copy, compute) / (copy + compute), an upper bound on what
  overlapping copy and compute could save; not a measurement
[saída: 0]
