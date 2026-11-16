#!/bin/sh
# winpkg.sh — pacote PORTÁTIL do RODA para Windows x86-64 (D-036): compila o roda.exe com o MinGW-w64 aqui no Linux e
# monta dist/roda-windows-x86_64-<commit>.zip com o programa, o roda-check.cmd (conferência só de leitura que grava um
# relatório), os leia-me (pt e en) e o SHA256SUMS. Nada é instalado, nem aqui nem no Windows: lá, descompacte e rode.
#
# A chave (roda.key) NUNCA entra no pacote: leve-a à parte (pendrive) e ponha ao lado do roda.exe.
#
# Uso: tools/winpkg.sh [--exe CAMINHO] [--out DIR] [--jobs N]
#   --exe CAMINHO  usa este roda.exe em vez de compilar (para testes ou para reaproveitar uma build)
#   --out DIR      pasta de saída (padrão: dist/)
#   --jobs N       processos de compilação, 1 a 16 (padrão: 2; o notebook tem 8 GB)
#   --vulkan-headers DIR  pasta com vulkan/vulkan.h para compilar o backend Vulkan no Windows (D-043); sem a opção, usa
#                  .tools/vulkan-headers/usr/include se existir; sem cabeçalhos, o pacote sai SEM Vulkan (só CPU e GPUs remotas), avisando
#   -h, --help     esta ajuda
# Ferramentas: sh, cmake, ninja ou make, x86_64-w64-mingw32-g++-posix (pacote g++-mingw-w64-x86-64-posix; no PATH ou em
# .tools/mingw-root/usr/bin, D-023), zip, sha256sum. Sem o MinGW: diz o pacote que falta (não instala). Saída: 0 ok; 1 falhou (ferramenta ausente, compilação); 2 uso errado.
set -u
here=$(cd "$(dirname "$0")/.." && pwd)
out=dist
exe=
jobs=2
vkdir=
bad() { echo "winpkg.sh: $*" >&2; exit 2; }
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
        --exe) [ $# -ge 2 ] && [ -n "$2" ] || bad "--exe precisa de um caminho"; exe=$2; shift ;;
        --out) [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || bad "--out precisa de uma pasta"; out=$2; shift ;;
        --jobs) [ $# -ge 2 ] || bad "--jobs precisa de um número de 1 a 16"
                case $2 in ''|*[!0-9]*) bad "--jobs quer um número de 1 a 16, não '$2'" ;; esac
                [ "$2" -ge 1 ] && [ "$2" -le 16 ] || bad "--jobs quer um número de 1 a 16, não '$2'"; jobs=$2; shift ;;
        --vulkan-headers) [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || bad "--vulkan-headers precisa de uma pasta"; vkdir=$2; shift ;;
        *) bad "opção desconhecida: $1 (veja --help)" ;;
    esac
    shift
done
cd "$here" || exit 1
for t in zip sha256sum; do command -v "$t" >/dev/null 2>&1 || { echo "FALTA  $t (instale você: sudo apt install $t)" >&2; exit 1; }; done

vulkan=nao
if [ -z "$exe" ]; then
    # O MinGW baixado para .tools/mingw-root (apt download + dpkg -x, D-023) funciona sem estar no PATH.
    [ -x "$here/.tools/mingw-root/usr/bin/x86_64-w64-mingw32-g++-posix" ] && PATH="$here/.tools/mingw-root/usr/bin:$PATH"
    command -v x86_64-w64-mingw32-g++-posix >/dev/null 2>&1 || {
        echo "FALTA  x86_64-w64-mingw32-g++-posix: antes, instale você: sudo apt install g++-mingw-w64-x86-64-posix (compila o roda.exe)" >&2; exit 1; }
    gen=; command -v ninja >/dev/null 2>&1 && gen="-G Ninja"
    # Cabeçalhos do Vulkan: os do /usr/include são do Linux e não valem na compilação cruzada (D-043).
    vkflag="-DRODA_WITH_VULKAN=OFF"
    if [ -n "$vkdir" ]; then
        [ -f "$vkdir/vulkan/vulkan.h" ] || {
            echo "FALTA  vulkan/vulkan.h em $vkdir: antes, ponha os cabeçalhos lá (ex.: mkdir -p .tools/vulkan-headers && cd .tools/vulkan-headers && apt download libvulkan-dev && dpkg -x libvulkan-dev_*.deb .; use --vulkan-headers .tools/vulkan-headers/usr/include) (sem eles o roda.exe não tem a GPU local)" >&2; exit 1; }
    elif [ -f "$here/.tools/vulkan-headers/usr/include/vulkan/vulkan.h" ]; then
        vkdir=$here/.tools/vulkan-headers/usr/include
    fi
    if [ -n "$vkdir" ]; then
        vkdir=$(cd "$vkdir" && pwd); vkflag="-DRODA_WITH_VULKAN=ON -DRODA_VULKAN_HEADERS=$vkdir"; vulkan=sim
    else
        echo "AVISO  pacote SEM Vulkan (sem a GPU local no Windows): antes, ponha os cabeçalhos em .tools/vulkan-headers (mkdir -p .tools/vulkan-headers && cd .tools/vulkan-headers && apt download libvulkan-dev && dpkg -x libvulkan-dev_*.deb .) (a compilação cruzada não usa o /usr/include do Linux)" >&2
    fi
    # shellcheck disable=SC2086
    cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release $vkflag $gen >/dev/null ||
        { echo "winpkg.sh: o cmake falhou ao configurar build-win/" >&2; exit 1; }
    cmake --build build-win -j "$jobs" --target roda || { echo "winpkg.sh: a compilação para Windows falhou" >&2; exit 1; }
    exe=build-win/roda.exe
fi
[ -f "$exe" ] || { echo "winpkg.sh: $exe não existe" >&2; exit 1; }
head -c 2 "$exe" | grep -q MZ || { echo "winpkg.sh: $exe não é um executável do Windows (sem a assinatura MZ)" >&2; exit 1; }

rev=$(git rev-parse --short HEAD 2>/dev/null || echo semgit)
[ -n "$(git status --porcelain 2>/dev/null)" ] && rev="$rev-dirty"
name=roda-windows-x86_64-$rev
stage=$(mktemp -d) || exit 1
trap 'rm -rf "$stage"' EXIT
mkdir -p "$stage/$name"
cp "$exe" "$stage/$name/roda.exe"
# Os textos vão com fim de linha do Windows (CRLF): o cmd.exe e o Bloco de Notas antigo esperam isso.
for f in roda-check.cmd README-WINDOWS.txt LEIA-ME-WINDOWS.txt; do
    sed 's/\r$//; s/$/\r/' "packaging/windows/$f" > "$stage/$name/$f"
done
(cd "$stage/$name" && sha256sum roda.exe roda-check.cmd README-WINDOWS.txt LEIA-ME-WINDOWS.txt > SHA256SUMS)
mkdir -p "$out" && out=$(cd "$out" && pwd) || { echo "winpkg.sh: não consegui criar $out" >&2; exit 1; } # absoluto daqui em diante
rm -f "$out/$name.zip"
(cd "$stage" && zip -qr "$out/$name.zip" "$name") || { echo "winpkg.sh: o zip falhou" >&2; exit 1; }
(cd "$out" && sha256sum "$name.zip" > "$name.zip.sha256")
echo "pacote: $out/$name.zip ($(wc -c < "$out/$name.zip") bytes)"
echo "soma:   $out/$name.zip.sha256"
[ "$vulkan" = sim ] && echo "vulkan: sim (GPU local no Windows; compilado, NÃO testado no Windows)" || echo "vulkan: não (ou --exe: não sei como foi compilado)"
echo "No Windows: descompacte, ponha o roda.key ao lado do roda.exe e rode roda-check.cmd (só leitura; grava um relatório)."
