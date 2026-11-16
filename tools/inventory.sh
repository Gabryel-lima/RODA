#!/bin/sh
# inventory.sh — Fase 0 do plano: inventário da máquina para GPU, SÓ LEITURA.
#
# Registra sistema, kernel, CPU, RAM, disco, GPUs (lspci), módulos de kernel,
# Vulkan, OpenCL, ROCm, CUDA, versões dos pacotes de driver/runtime (para saber
# voltar ao estado anterior) e erros recentes de GPU no log do kernel. Passa tudo
# por tools/sanitize.sh (tira host, usuário, MAC, IP, UUID e números de série).
#
# Garantias (regra 6 do plano e docs/recovery.md):
#   - não usa sudo, não instala, não carrega módulo, não muda configuração;
#   - comando que falta vira a linha "(não instalado: <cmd>)", não erro;
#   - cada comando tem prazo (timeout de RODA_INVENTORY_TIMEOUT s), para não travar
#     numa GPU em mau estado;
#   - a saída fica em inventory/ (fora do git); revise antes de publicar.
#
# Ferramentas: sh POSIX, sed, awk, date; o resto é opcional e só lido se existir
# (lspci, lsmod, vulkaninfo, clinfo, rocminfo, rocm-smi, nvidia-smi, nvcc,
# journalctl, dpkg-query/rpm/pacman, ./build/roda).
#
# Uso: tools/inventory.sh [--label NOME] [--out DIR] [--stdout] [--raw]
#   --label NOME  nome da máquina no arquivo (padrão: "maquina"); ex.: desktop-rx5700
#   --out DIR     pasta de saída (padrão: inventory/)
#   --stdout      imprime em vez de gravar arquivo
#   --raw         NÃO higieniza (só para depurar o sanitize.sh; nunca publique)
#   -h, --help    esta ajuda
# Variáveis: RODA_INVENTORY_TIMEOUT (segundos por comando, 1 a 600; padrão 20).
# Saída: 0 ok; 2 uso errado.
set -u

here=$(cd "$(dirname "$0")" && pwd)
label=maquina
out_dir=inventory
to_stdout=0
raw=0

usage() { awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; }

while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) usage; exit 0 ;;
        --label) [ $# -ge 2 ] && [ "${2#-}" = "$2" ] || { echo "inventory.sh: --label precisa de um nome" >&2; exit 2; }
                 label=$2; shift ;;
        --out) [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || { echo "inventory.sh: --out precisa de uma pasta" >&2; exit 2; }
               out_dir=$2; shift ;;
        --stdout) to_stdout=1 ;;
        --raw) raw=1 ;;
        *) echo "inventory.sh: opção desconhecida: $1 (veja --help)" >&2; exit 2 ;;
    esac
    shift
done
case $label in
    ''|-*|*[!A-Za-z0-9._-]*) echo "inventory.sh: --label aceita só letras, números, '.', '_' e '-' (sem '-' no começo)" >&2; exit 2 ;;
esac
limit=${RODA_INVENTORY_TIMEOUT:-20}
case $limit in
    ''|*[!0-9]*) echo "inventory.sh: RODA_INVENTORY_TIMEOUT precisa ser um número de 1 a 600" >&2; exit 2 ;;
esac
if [ "$limit" -lt 1 ] || [ "$limit" -gt 600 ]; then
    echo "inventory.sh: RODA_INVENTORY_TIMEOUT precisa ser um número de 1 a 600" >&2; exit 2
fi

have() { command -v "$1" >/dev/null 2>&1; }

# run <título> <comando...>: uma seção com o comando, a saída e o código de saída.
run() {
    title=$1; shift
    printf '\n## %s\n\n$ %s\n' "$title" "$*"
    if ! have "$1"; then
        printf '(não instalado: %s)\n' "$1"
        return 0
    fi
    if have timeout; then
        timeout "$limit" "$@" 2>&1
    else
        "$@" 2>&1
    fi
    rc=$?
    [ $rc -eq 124 ] && printf '(prazo de %ss estourado)\n' "$limit"
    printf '[saída: %s]\n' "$rc"
}

# shell <título> <texto do comando>: igual a run, para pipelines (sh -c).
shell() {
    title=$1; cmd=$2
    printf '\n## %s\n\n$ %s\n' "$title" "$cmd"
    if have timeout; then
        timeout "$limit" sh -c "$cmd" 2>&1
    else
        sh -c "$cmd" 2>&1
    fi
    rc=$?
    [ $rc -eq 124 ] && printf '(prazo de %ss estourado)\n' "$limit"
    printf '[saída: %s]\n' "$rc"
}

# Padrão dos pacotes que importam para voltar atrás (driver, firmware, runtime, kernel).
pkg_re='mesa|vulkan|amdgpu|radeon|rocm|hip|hsa|opencl|ocl-|clinfo|nvidia|cuda|libdrm|firmware|linux-image|linux-firmware|xserver-xorg-video'

collect() {
    printf '# Inventário RODA — %s\n\n' "$label"
    printf 'Data (UTC): %s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')"
    printf 'Gerado por: tools/inventory.sh (só leitura; higienizado: %s)\n' "$([ $raw -eq 1 ] && echo NÃO || echo sim)"
    if have git && git -C "$here/.." rev-parse --short HEAD >/dev/null 2>&1; then
        printf 'Versão do RODA: %s\n' "$(git -C "$here/.." rev-parse --short HEAD)"
    fi

    shell "Sistema operacional" "cat /etc/os-release"
    run "Kernel" uname -srmo
    shell "CPU" "lscpu | grep -E '^(Model name|Architecture|CPU\\(s\\)|Thread|Core|Socket|Vendor ID)'"
    run "Memória" free -h
    run "Disco (raiz e pasta atual)" df -h / .
    shell "GPUs no barramento PCI" "lspci -nnk | grep -A4 -Ei 'VGA|3D|Display'"
    shell "Módulos de kernel de GPU" "lsmod | grep -E '^(amdgpu|radeon|nvidia|nvidia_drm|nvidia_uvm|nouveau|i915|xe) '"
    shell "Nós de dispositivo (render/kfd/nvidia)" "ls -l /dev/dri /dev/kfd /dev/nvidia* 2>&1 | sed 's/ [0-9][0-9]* [A-Z][a-z][a-z] .*:[0-9][0-9] / /'"
    shell "Grupos do usuário (acesso a /dev/dri e /dev/kfd)" "id -Gn"
    shell "Vulkan" "vulkaninfo --summary 2>&1 | head -120"
    shell "ICDs do Vulkan instalados" "ls /usr/share/vulkan/icd.d /etc/vulkan/icd.d 2>&1"
    run "OpenCL" clinfo -l
    shell "ROCm" "if [ -r /opt/rocm/.info/version ]; then echo \"/opt/rocm: \$(cat /opt/rocm/.info/version)\"; else echo '(sem /opt/rocm/.info/version)'; fi; command -v rocminfo >/dev/null && rocminfo 2>&1 | grep -E 'Marketing Name|Name:.*gfx|Compute Unit' | head -20"
    run "ROCm SMI" rocm-smi --showproductname
    run "NVIDIA SMI" nvidia-smi --query-gpu=name,driver_version,memory.total,pcie.link.gen.current,pcie.link.width.current --format=csv
    run "CUDA (nvcc)" nvcc --version
    shell "Erros recentes de GPU no log do kernel (deste boot)" "journalctl -k -b --no-pager -p warning 2>&1 | grep -Ei 'amdgpu|radeon|nvidia|nouveau|drm|gpu' | tail -40"
    if have dpkg-query; then
        shell "Pacotes de driver/runtime (dpkg)" "dpkg-query -W -f='\${Package} \${Version}\n' | grep -Ei '$pkg_re' | sort"
    elif have rpm; then
        shell "Pacotes de driver/runtime (rpm)" "rpm -qa --qf '%{NAME} %{VERSION}-%{RELEASE}\n' | grep -Ei '$pkg_re' | sort"
    elif have pacman; then
        shell "Pacotes de driver/runtime (pacman)" "pacman -Q | grep -Ei '$pkg_re' | sort"
    else
        printf '\n## Pacotes de driver/runtime\n\n(nenhum gerenciador conhecido: dpkg, rpm, pacman)\n'
    fi
    if [ -x "$here/../build/roda" ]; then
        run "RODA: backends e dispositivos" "$here/../build/roda" info
    else
        printf '\n## RODA: backends e dispositivos\n\nFALTA  build/roda: antes, make (sem o binário o inventário não lista os backends e dispositivos do RODA; o resto segue)\n'
    fi
}

filter() { if [ $raw -eq 1 ]; then cat; else sh "$here/sanitize.sh"; fi; }

if [ $to_stdout -eq 1 ]; then
    collect | filter
    exit 0
fi
mkdir -p "$out_dir" || exit 1
file="$out_dir/$(date -u '+%Y%m%d-%H%M%S')-$label.md"
collect | filter > "$file"
echo "inventário gravado em $file"
echo "revise antes de publicar (docs/testing.md, \"Inventário\")."
