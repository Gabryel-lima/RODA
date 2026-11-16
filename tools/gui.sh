#!/bin/sh
# gui.sh — prepara e compila o `roda-gui` (D-037, D-052): baixa o Dear ImGui numa versão fixa para .tools/imgui/, compila a interface em build-gui/ e tira uma captura sem janela.
# O RODA não inclui o código do Dear ImGui: este script o baixa (tag e commit fixos, MIT), confere o commit e o deixa em .tools/ (fora do git). Nada é instalado no sistema e não há sudo.
#
# Comandos (o primeiro argumento que não é opção; padrão: status):
#   status  SÓ LEITURA: o Dear ImGui no commit fixado? a interface compilada?
#   setup   Baixa o Dear ImGui (git clone do tag fixo) e confere o commit.
#   build   Compila o roda-gui e o teste dele em build-gui/ (precisa do setup antes) com --jobs processos.
#   shot    Roda o roda-gui sem janela, com o teste de todos os dispositivos, e grava a captura em PPM (--out; padrão build-gui/roda-gui-shot.ppm). Precisa do build antes.
#
# Opções:
#   --jobs N     processos da compilação, 1 a 64 (padrão: 2)
#   --out FILE   shot: onde gravar a captura (PPM)
#   --dry-run    imprime o que faria, sem baixar nem compilar
#   -h, --help   esta ajuda
# Ambiente (só para os testes; vazio = o real): RODA_GUI_TOOLS = pasta no lugar de .tools; RODA_GUI_BUILD = pasta no lugar de build-gui.
# Ferramentas: sh POSIX, git, cmake, um compilador C++.
# Aviso: esta versão do roda-gui só roda SEM janela (--headless): a janela de verdade (GLFW + OpenGL no Linux, Win32 + Direct3D no Windows) ainda não existe (D-052).
# Saída: 0 ok; 1 falhou ou falta algo; 2 uso errado.
set -u

# ---------------------------------------------------------------- versão fixada (D-037)
imgui_repo=https://github.com/ocornut/imgui
imgui_tag=v1.91.9
imgui_commit=97428e8ac99e339ce05eee531cf55b77b29ea709

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
tools=${RODA_GUI_TOOLS:-$root/.tools}
build=${RODA_GUI_BUILD:-$root/build-gui}
src=$tools/imgui

command=
jobs=2
out=
dry_run=0

usage_err() { echo "gui.sh: $*" >&2; exit 2; }
is_num() { case $1 in ''|*[!0-9]*|0?*) return 1 ;; esac; [ "${#1}" -le 5 ] && [ "$1" -ge "$2" ] && [ "$1" -le "$3" ]; }
need_val() { [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || usage_err "$1 precisa de um valor (veja --help)"; }

while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
        status|setup|build|shot) [ -z "$command" ] || usage_err "dois comandos: $command e $1"; command=$1 ;;
        --jobs) need_val "$@"; is_num "$2" 1 64 || usage_err "--jobs quer um número de 1 a 64, não '$2'"; jobs=$2; shift ;;
        --out) need_val "$@"; out=$2; shift ;;
        --dry-run) dry_run=1 ;;
        *) usage_err "opção desconhecida: $1 (veja --help)" ;;
    esac
    shift
done
command=${command:-status}
[ -z "$out" ] || [ "$command" = shot ] || usage_err "--out só vale no shot"
out=${out:-$build/roda-gui-shot.ppm}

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
run() { if [ $dry_run -eq 1 ]; then printf '  [dry-run] %s\n' "$*"; return 0; fi; "$@"; }
# O commit do Dear ImGui em $src, ou vazio se não há.
imgui_head() { git -C "$src" rev-parse HEAD 2>/dev/null; }

cmd_status() {
    echo "Dear ImGui $imgui_tag em $src"
    for t in git cmake; do have "$t" && ok "$t" || miss "$t ausente: instale pelo gerenciador de pacotes (o RODA não instala)"; done
    if have c++ || have g++ || have clang++; then ok "compilador C++"; else miss "compilador C++ ausente"; fi
    if [ -f "$src/imgui.cpp" ]; then
        got=$(imgui_head)
        if [ "$got" = "$imgui_commit" ]; then ok "Dear ImGui no commit fixado $imgui_commit"
        else miss "o Dear ImGui em $src é o commit ${got:-?}, não o fixado $imgui_commit: apague a pasta e rode 'sh tools/gui.sh setup'"; fi
    else
        miss "Dear ImGui ausente: antes, 'sh tools/gui.sh setup' (baixa o tag fixo)"
    fi
    if [ -x "$build/roda-gui" ]; then ok "roda-gui compilado em $build/roda-gui"
    else miss "roda-gui não compilado: antes, 'sh tools/gui.sh build' (precisa do setup)"; fi
    finish "pronto."
}

cmd_setup() {
    echo "Preparar o Dear ImGui $imgui_tag em $src"
    have git || { miss "git ausente: instale pelo gerenciador de pacotes (o RODA não instala)"; finish ""; }
    if [ ! -f "$src/imgui.cpp" ]; then
        run git clone -q --depth 1 --branch "$imgui_tag" "$imgui_repo" "$src" || { miss "git clone falhou (sem internet?)"; finish ""; }
    fi
    [ $dry_run -eq 1 ] && finish "(--dry-run: nada foi baixado)"
    got=$(imgui_head)
    # A tag pode ser movida no repositório de origem; o commit fixado é o que vale.
    [ "$got" = "$imgui_commit" ] || { miss "o código em $src é o commit ${got:-?}, não o fixado $imgui_commit; apague a pasta e rode de novo"; finish ""; }
    ok "Dear ImGui no commit fixado $imgui_commit"
    finish "pronto: agora 'sh tools/gui.sh build'."
}

cmd_build() {
    echo "Compilar o roda-gui em $build"
    have cmake || { miss "cmake ausente: instale pelo gerenciador de pacotes (o RODA não instala)"; finish ""; }
    [ -f "$src/imgui.cpp" ] || { miss "Dear ImGui ausente: antes, 'sh tools/gui.sh setup'"; finish ""; }
    run cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=Release -DRODA_BUILD_GUI=ON "-DRODA_IMGUI_DIR=$src" > "$tools/gui-configure.log" 2>&1 ||
        { miss "o cmake falhou; veja $tools/gui-configure.log"; finish ""; }
    run nice -n 15 cmake --build "$build" -j "$jobs" --target roda-gui test_gui > "$tools/gui-build.log" 2>&1 ||
        { miss "a compilação falhou; veja $tools/gui-build.log"; finish ""; }
    [ $dry_run -eq 1 ] && finish "(--dry-run: nada foi configurado nem compilado)"
    [ -x "$build/roda-gui" ] || { miss "a compilação terminou sem o binário $build/roda-gui"; finish ""; }
    ok "roda-gui em $build/roda-gui"
    finish "pronto: 'sh tools/gui.sh shot' grava uma captura sem janela."
}

cmd_shot() {
    echo "Captura sem janela em $out"
    [ -x "$build/roda-gui" ] || { miss "roda-gui não compilado: antes, 'sh tools/gui.sh build' (precisa do setup)"; finish ""; }
    run "$build/roda-gui" --headless --frames 3 --action test-all --out "$out" || { miss "o roda-gui saiu com erro (algum dispositivo não passou?)"; finish ""; }
    [ $dry_run -eq 1 ] && finish "(--dry-run: nada foi desenhado)"
    ok "captura gravada em $out (PPM: abra com qualquer visualizador de imagens)"
    finish ""
}

case $command in
    status) cmd_status ;;
    setup) cmd_setup ;;
    build) cmd_build ;;
    shot) cmd_shot ;;
esac
