#!/bin/sh
# sd.sh — compila o stable-diffusion.cpp com o backend Vulkan numa versão fixa (D-023, D-051), para medir um modelo de imagem/vídeo (por exemplo o LTX)
# numa placa. O RODA não inclui código do stable-diffusion.cpp: este script o baixa, confere o commit, compila em .tools/ (fora do git) e diz onde ficou o binário.
# É o item "stable-diffusion.cpp com Vulkan em .tools/" da D-042; ele NÃO roda um modelo (isso é outro passo) e NÃO usa o RPC dele.
#
# Garantias: não usa sudo e não instala nada no sistema. O que falta para compilar (glslc, cabeçalhos SPIR-V) é baixado com `apt download` e extraído em
# .tools/root/ (como o llm.sh). O código vem de um commit fixo, conferido depois do clone; o submódulo ggml também é conferido. Sem WebP e sem WebM (menos código de terceiros).
#
# Comandos (o primeiro argumento que não é opção; padrão: status):
#   status  SÓ LEITURA: o que já existe (ferramentas, código no commit fixado, binário compilado).
#   setup   Baixa o código (tag e commit fixos), completa as ferramentas, configura com Vulkan e compila o `sd-cli` com --jobs processos.
#
# Opções:
#   --jobs N     processos da compilação, 1 a 64 (padrão: 2; o ggml com Vulkan usa muita memória por processo; num notebook de 8 GB, deixe em 2)
#   --dry-run    imprime o que faria, sem baixar, configurar nem compilar
#   -h, --help   esta ajuda
# Ambiente (só para os testes; vazio = o real): RODA_SD_TOOLS = pasta no lugar de .tools.
# Ferramentas: sh POSIX, git, cmake, um compilador C++; apt e dpkg só se faltar o glslc ou os cabeçalhos SPIR-V.
# Saída: 0 ok; 1 falhou ou falta algo; 2 uso errado.
set -u

# ---------------------------------------------------------------- versões fixadas (D-051)
sd_repo=https://github.com/leejet/stable-diffusion.cpp
sd_tag=master-1106-532d2c1
sd_commit=532d2c15c430a785a712b2d94281f04e733008a4
ggml_commit=eeda9ec48fc84a3df0bb9dcc19ae9053075a2539

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
tools=${RODA_SD_TOOLS:-$root/.tools}
src=$tools/stable-diffusion.cpp
bin=$src/build/bin

command=
jobs=2
dry_run=0

usage_err() { echo "sd.sh: $*" >&2; exit 2; }
is_num() { case $1 in ''|*[!0-9]*|0?*) return 1 ;; esac; [ "${#1}" -le 5 ] && [ "$1" -ge "$2" ] && [ "$1" -le "$3" ]; }
need_val() { [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || usage_err "$1 precisa de um valor (veja --help)"; }

while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
        status|setup) [ -z "$command" ] || usage_err "dois comandos: $command e $1"; command=$1 ;;
        --jobs) need_val "$@"; is_num "$2" 1 64 || usage_err "--jobs quer um número de 1 a 64, não '$2'"; jobs=$2; shift ;;
        --dry-run) dry_run=1 ;;
        *) usage_err "opção desconhecida: $1 (veja --help)" ;;
    esac
    shift
done
command=${command:-status}

# ---------------------------------------------------------------- saída e utilidades
missing=0
ok()   { printf '  OK     %s\n' "$*"; }
miss() { printf '  FALTA  %s\n' "$*"; missing=$((missing + 1)); }
have() { command -v "$1" >/dev/null 2>&1; }
finish() {
    echo
    if [ $missing -gt 0 ]; then echo "$missing item(ns) faltando."; exit 1; fi
    [ -n "$1" ] && echo "$1"
    exit 0
}
# Executa, ou só imprime com --dry-run.
run() { if [ $dry_run -eq 1 ]; then printf '  [dry-run] %s\n' "$*"; return 0; fi; "$@"; }
# O PATH e o prefixo das ferramentas extraídas em .tools/root (glslc), sem instalar nada.
with_tools() { PATH="$tools/root/usr/bin:$PATH" LD_LIBRARY_PATH="$tools/root/usr/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}" "$@"; }

cmd_status() {
    echo "stable-diffusion.cpp $sd_tag em $src"
    for t in git cmake; do have "$t" && ok "$t" || miss "$t ausente: instale pelo gerenciador de pacotes (o RODA não instala)"; done
    if have c++ || have g++ || have clang++; then ok "compilador C++"; else miss "compilador C++ ausente"; fi
    if have glslc || [ -x "$tools/root/usr/bin/glslc" ]; then ok "glslc (compilador de shaders)"
    else miss "glslc ausente: antes, 'sh tools/sd.sh setup' o baixa para .tools/ (sem instalar)"; fi
    if [ -d "$src/.git" ]; then
        got=$(git -C "$src" rev-parse HEAD 2>/dev/null)
        if [ "$got" = "$sd_commit" ]; then ok "código no commit fixado $sd_commit"
        else miss "o código em $src é o commit ${got:-?}, não o fixado $sd_commit: apague a pasta e rode 'sh tools/sd.sh setup'"; fi
        ggot=$(git -C "$src/ggml" rev-parse HEAD 2>/dev/null)
        if [ "$ggot" = "$ggml_commit" ]; then ok "ggml no commit fixado $ggml_commit"
        else miss "o ggml em $src/ggml não está no commit fixado $ggml_commit (veio ${ggot:-nada}): antes, 'sh tools/sd.sh setup'"; fi
    else
        miss "código ausente: antes, 'sh tools/sd.sh setup' (baixa o commit fixado)"
    fi
    if [ -x "$bin/sd-cli" ]; then ok "sd-cli compilado em $bin/sd-cli"
    else miss "sd-cli não compilado: antes, 'sh tools/sd.sh setup' (leva dezenas de minutos)"; fi
    finish "pronto."
}

# Baixa e extrai, em .tools/root, os pacotes que faltam para compilar. Só leitura no sistema.
fetch_tools() {
    need=
    have glslc || [ -x "$tools/root/usr/bin/glslc" ] || need="$need glslc libshaderc1"
    [ -f /usr/include/spirv/unified1/spirv.hpp ] || [ -f "$tools/root/usr/include/spirv/unified1/spirv.hpp" ] || need="$need spirv-headers"
    [ -z "$need" ] && { ok "ferramentas de compilação presentes"; return 0; }
    if ! have apt || ! have dpkg; then
        miss "faltam:$need, e não há apt/dpkg para baixá-los sem instalar. Instale glslc (shaderc) e os cabeçalhos SPIR-V pelo gerenciador de pacotes"
        return 1
    fi
    echo "  ...baixando$need com 'apt download' e extraindo em .tools/root (nada é instalado)"
    [ $dry_run -eq 1 ] && { printf '  [dry-run] apt download%s; dpkg -x\n' "$need"; return 0; }
    mkdir -p "$tools/pkgs" "$tools/root" || return 1
    # shellcheck disable=SC2086
    (cd "$tools/pkgs" && apt download $need >/dev/null 2>&1) || { miss "apt download falhou (sem internet?)"; return 1; }
    for p in "$tools"/pkgs/*.deb; do dpkg -x "$p" "$tools/root" || { miss "dpkg -x falhou em $p"; return 1; }; done
    ok "extraídos em .tools/root:$need"
}

cmd_setup() {
    echo "Preparar o stable-diffusion.cpp $sd_tag em $src"
    for t in git cmake; do have "$t" || miss "$t ausente: instale pelo gerenciador de pacotes (o RODA não instala)"; done
    have c++ || have g++ || have clang++ || miss "compilador C++ ausente"
    [ $missing -gt 0 ] && finish ""
    fetch_tools || finish ""
    if [ ! -d "$src/.git" ]; then
        run git clone -q --depth 1 --branch "$sd_tag" "$sd_repo" "$src" || { miss "git clone falhou (sem internet?)"; finish ""; }
    fi
    if [ $dry_run -eq 0 ]; then
        got=$(git -C "$src" rev-parse HEAD 2>/dev/null)
        # A tag pode ser movida no repositório de origem; o commit fixado é o que vale.
        [ "$got" = "$sd_commit" ] || { miss "o código em $src é o commit ${got:-?}, não o fixado $sd_commit; apague a pasta e rode de novo"; finish ""; }
        ok "código no commit fixado $sd_commit"
    fi
    # Só o submódulo ggml (WebP, WebM, cutlass e o frontend do servidor não entram: SD_WEBP=OFF, SD_WEBM=OFF, sem CUDA, sem servidor).
    run git -C "$src" submodule update --init --depth 1 ggml || { miss "o submódulo ggml não baixou"; finish ""; }
    if [ $dry_run -eq 0 ]; then
        ggot=$(git -C "$src/ggml" rev-parse HEAD 2>/dev/null)
        [ "$ggot" = "$ggml_commit" ] || { miss "o ggml em $src/ggml é o commit ${ggot:-?}, não o fixado $ggml_commit; apague a pasta e rode de novo"; finish ""; }
        ok "ggml no commit fixado $ggml_commit"
    fi
    # Configura sempre (é incremental e barato): o cache de uma configuração antiga, sem o -isystem abaixo, compilaria sem achar os cabeçalhos SPIR-V. O ggml usa `__has_include(<spirv/unified1/spirv.hpp>)`
    # e o find_package do CMake **não** põe a pasta dos cabeçalhos extraídos em .tools/root no caminho de inclusão: sem o -isystem, o ggml-vulkan.cpp falha com "'spv' has not been declared".
    gen=; have ninja && gen="-G Ninja"
    # shellcheck disable=SC2086
    run with_tools cmake -S "$src" -B "$src/build" $gen -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$tools/root/usr" "-DCMAKE_CXX_FLAGS=-isystem $tools/root/usr/include" \
        -DSD_VULKAN=ON -DSD_WEBP=OFF -DSD_WEBM=OFF -DSD_BUILD_EXAMPLES=ON -DSD_BUILD_SHARED_LIBS=OFF > "$tools/sd-configure.log" 2>&1 ||
        { miss "o cmake falhou; veja $tools/sd-configure.log"; finish ""; }
    echo "  ...compilando com $jobs processo(s), prioridade baixa (pode levar dezenas de minutos; log em .tools/sd-build.log)"
    run with_tools nice -n 15 cmake --build "$src/build" -j "$jobs" --target sd-cli > "$tools/sd-build.log" 2>&1 ||
        { miss "a compilação falhou; veja $tools/sd-build.log"; finish ""; }
    [ $dry_run -eq 1 ] && finish "(--dry-run: nada foi baixado, configurado nem compilado)"
    [ -x "$bin/sd-cli" ] || { miss "a compilação terminou sem o binário em $bin/sd-cli"; finish ""; }
    ok "sd-cli em $bin/sd-cli"
    finish "stable-diffusion.cpp pronto (não rodou nenhum modelo: isso é o próximo passo da D-042)."
}

case $command in
    status) cmd_status ;;
    setup) cmd_setup ;;
esac
