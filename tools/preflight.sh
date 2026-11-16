#!/bin/sh
# preflight.sh — confere, SÓ LEITURA, se esta máquina compila e roda o RODA. Use antes do `make`,
# principalmente numa sessão nova (pendrive com Ubuntu ao vivo), onde nada está instalado.
#
# Garantias: não usa sudo, não instala, não escreve nada fora de uma pasta temporária (apagada ao
# sair). Quando falta algo, IMPRIME o comando de instalação para você rodar; nunca o executa.
#
# O que confere (FALTA = impede compilar; AVISO = compila, mas algo vai ficar de fora):
#   FALTA  make, cmake >= 3.20, compilador C++20 que compile <format> (GCC 13+ / Clang 17+ com
#          libstdc++ 13+), cabeçalhos do Vulkan >= 1.2 (vulkan/vulkan.h com VK_API_VERSION_1_2)
#   AVISO  loader do Vulkan (libvulkan.so.1), driver de GPU real (RADV, NVIDIA...) no lugar de só
#          o lavapipe, nó de render em /dev/dri, memória livre < 2 GiB, git ausente
# Também diz se é uma sessão ao vivo do Ubuntu (nada é gravado no disco) e qual GPU o PCI mostra.
#
# Ferramentas: sh POSIX, awk, sed, grep; o resto é opcional e só lido se existir.
#
# Uso: tools/preflight.sh
#      tools/preflight.sh --help
# Saída: 0 se nada FALTA (pode haver AVISO); 1 se algo FALTA; 2 uso errado.
case ${1:-} in
    -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
    '') ;;
    *) echo "preflight.sh: opção desconhecida: $1 (veja --help)" >&2; exit 2 ;;
esac

missing=0
warned=0
ok()    { printf '  OK     %s\n' "$*"; }
# miss <o quê> <por quê>: FALTA na frase-padrão (D-041); o comando de instalação vem no fim da saída, conforme o gerenciador de pacotes.
miss()  { printf '  FALTA  %s: antes, rode o comando de instalação impresso no fim desta saída (%s)\n' "$1" "$2"; missing=$((missing + 1)); }
warn()  { printf '  AVISO  %s\n' "$*"; warned=$((warned + 1)); }
have()  { command -v "$1" >/dev/null 2>&1; }

tmp=$(mktemp -d 2>/dev/null) || tmp=/tmp/roda-preflight-$$
mkdir -p "$tmp"
trap 'rm -rf "$tmp"' EXIT

echo "Sistema"
if [ -r /etc/os-release ]; then
    ok "$(sed -n 's/^PRETTY_NAME=//p' /etc/os-release | tr -d '"') (kernel $(uname -r))"
else
    warn "sem /etc/os-release: não parece Linux comum"
fi
# O pendrive atual dá boot por /casper/vmlinuz sem boot=casper; o /cdrom ou /rofs montado também denuncia.
if grep -qE 'boot=casper|/casper/' /proc/cmdline 2>/dev/null || awk '$2 == "/cdrom" || $2 == "/rofs" { f = 1 } END { exit !f }' /proc/mounts 2>/dev/null; then
    ok "sessão ao vivo do Ubuntu: nada é gravado no disco; ao desligar, tudo some (guarde os resultados fora)"
fi
mem_kib=$(awk '/^MemAvailable:/ {print $2}' /proc/meminfo 2>/dev/null)
if [ -n "$mem_kib" ]; then
    if [ "$mem_kib" -ge 2097152 ]; then ok "memória livre: $((mem_kib / 1024)) MiB"
    else warn "memória livre: $((mem_kib / 1024)) MiB (compilar e instalar pacotes pedem ~2 GiB; numa sessão ao vivo o disco é a RAM)"; fi
fi

echo "Para compilar"
have make && ok "make" || miss "make" "compila o projeto"
if have cmake; then
    v=$(cmake --version | sed -n '1s/[^0-9]*\([0-9][0-9.]*\).*/\1/p')
    if [ "$(printf '%s\n3.20\n' "$v" | sort -V | head -n1)" = "3.20" ]; then ok "cmake $v"; else miss "cmake $v" "precisa de 3.20 ou mais novo para gerar a build"; fi
else
    miss "cmake" "gera a build"
fi

cxx=
for c in g++ clang++ c++; do have "$c" && { cxx=$c; break; }; done
if [ -z "$cxx" ]; then
    miss "compilador C++ (g++ ou clang++)" "compila o código C++20"
else
    # Teste de verdade em vez de comparar versão: o código usa <format>, que só existe no GCC 13+.
    printf '#include <format>\n#include <span>\nint main() { return static_cast<int>(std::format("{}", 1).size()); }\n' > "$tmp/f.cpp"
    if "$cxx" -std=c++20 -fsyntax-only "$tmp/f.cpp" 2>"$tmp/f.err"; then
        ok "$cxx compila C++20 com <format> ($("$cxx" --version | head -n1))"
    else
        miss "$cxx não compila C++20 com <format>" "$("$cxx" --version | head -n1); precisa de GCC 13+ (o Ubuntu 24.04 traz) ou Clang 17+ com libstdc++ 13+"
    fi
fi

if [ -n "$cxx" ]; then
    printf '#include <vulkan/vulkan.h>\n#if !defined(VK_API_VERSION_1_2)\n#error "cabeçalhos do Vulkan antigos"\n#endif\nint main() {}\n' > "$tmp/v.cpp"
    if "$cxx" -std=c++20 -fsyntax-only "$tmp/v.cpp" 2>"$tmp/v.err"; then
        ok "cabeçalhos do Vulkan >= 1.2"
    elif grep -q 'No such file' "$tmp/v.err"; then
        miss "cabeçalhos do Vulkan (vulkan/vulkan.h)" "o backend Vulkan só precisa dos cabeçalhos para compilar"
    else
        miss "cabeçalhos do Vulkan são antigos" "precisa de 1.2 ou mais novo"
    fi
fi
have git && ok "git" || warn "git ausente (não precisa, se você levou o pacote de 'make bundle')"

echo "Para usar a GPU"
if have ldconfig && ldconfig -p 2>/dev/null | grep -q 'libvulkan\.so\.1'; then
    ok "loader do Vulkan (libvulkan.so.1)"
elif [ -e /usr/lib/x86_64-linux-gnu/libvulkan.so.1 ] || [ -e /usr/lib64/libvulkan.so.1 ] || [ -e /usr/lib/libvulkan.so.1 ]; then
    ok "loader do Vulkan (libvulkan.so.1)"
else
    warn "loader do Vulkan (libvulkan.so.1) ausente: o backend vulkan aparecerá como 'unavailable'"
fi

real=
soft=
for d in /usr/share/vulkan/icd.d /etc/vulkan/icd.d /usr/local/share/vulkan/icd.d; do
    [ -d "$d" ] || continue
    for f in "$d"/*.json; do
        [ -e "$f" ] || continue
        case $(basename "$f") in
            lvp_icd*) soft="$soft lavapipe" ;;
            *) real="$real $(basename "$f" .json)" ;;
        esac
    done
done
if [ -n "$real" ]; then
    ok "drivers Vulkan instalados:$real"
else
    warn "nenhum driver Vulkan de GPU instalado (só:${soft:- nenhum}): o RODA rodaria só em software, sem usar a placa"
fi
if ls /dev/dri/renderD* >/dev/null 2>&1; then
    ok "nó de render em /dev/dri ($(ls /dev/dri | tr '\n' ' '))"
else
    warn "sem /dev/dri/renderD*: o driver da GPU não carregou (veja 'lspci -nnk' e as mensagens do kernel)"
fi
if have lspci; then
    lspci 2>/dev/null | grep -Ei 'vga|3d|display' | sed 's/^[0-9a-f:.]* /  GPU    /' | head -n 4
else
    warn "lspci ausente (pacote pciutils): não dá para listar as GPUs pelo PCI"
fi

echo
if [ $missing -eq 0 ]; then
    echo "pronto para compilar ($warned aviso(s))."
    exit 0
fi

echo "$missing item(ns) faltando. Instale (comando para VOCÊ rodar; este script não instala nada):"
if have apt-get; then
    echo "  sudo apt update && sudo apt install -y git build-essential cmake libvulkan-dev vulkan-tools mesa-vulkan-drivers"
elif have dnf; then
    echo "  sudo dnf install -y git gcc-c++ make cmake vulkan-headers vulkan-loader-devel vulkan-tools mesa-vulkan-drivers"
elif have pacman; then
    echo "  sudo pacman -S --needed git base-devel cmake vulkan-headers vulkan-icd-loader vulkan-tools vulkan-radeon"
else
    echo "  (gerenciador de pacotes não reconhecido: instale make, cmake, g++ 13+ e os cabeçalhos do Vulkan)"
fi
echo "Placa NVIDIA: o driver proprietário vem do seu sistema (não está nesses pacotes)."
exit 1
