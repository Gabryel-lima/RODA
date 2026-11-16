#!/bin/sh
# bundle.sh — empacota o código para levar a outra máquina (pendrive), sem precisar de git nem de
# conta do GitHub lá. Vale para o estado ATUAL da pasta (inclusive o que você mudou e ainda não
# commitou), sem pastas de build, chaves (*.key), inventários nem o histórico do git.
#
# Gera dist/roda-<commit>[-dirty].tar.gz e o .sha256 ao lado. Na outra máquina:
#     tar xzf roda-<commit>.tar.gz && cd roda && sha256sum -c ../roda-<commit>.tar.gz.sha256   (opcional)
#     make
#
# O que entra: tudo que o git conhece (rastreado, ou novo e não ignorado pelo .gitignore).
# Ferramentas: sh, git, tar, gzip, sha256sum (ou shasum).
#
# Uso: tools/bundle.sh [--out DIR]
#   --out DIR   pasta de saída (padrão: dist/)
#   -h, --help  esta ajuda
# Saída: 0 ok; 1 falhou (sem git, fora de um clone, sem sha256sum); 2 uso errado.
set -u
here=$(cd "$(dirname "$0")/.." && pwd)
out=dist
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
        --out) [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || { echo "bundle.sh: --out precisa de uma pasta" >&2; exit 2; }
               out=$2; shift ;;
        *) echo "bundle.sh: opção desconhecida: $1 (veja --help)" >&2; exit 2 ;;
    esac
    shift
done
command -v git >/dev/null 2>&1 || { echo "FALTA  git: antes, instale-o: sudo apt install git (o pacote leva só os arquivos que o git versiona)" >&2; exit 1; }
cd "$here" || exit 1
git rev-parse --git-dir >/dev/null 2>&1 || { echo "FALTA  um clone do git em $here: antes, rode de dentro do clone do projeto (git clone) (o pacote leva só os arquivos que o git versiona)" >&2; exit 1; }
if command -v sha256sum >/dev/null 2>&1; then sum=sha256sum; elif command -v shasum >/dev/null 2>&1; then sum="shasum -a 256"
else echo "FALTA  sha256sum ou shasum: antes, instale o coreutils: sudo apt install coreutils (a soma do pacote)" >&2; exit 1; fi

commit=$(git rev-parse --short HEAD 2>/dev/null || echo semcommit)
dirty=
[ -n "$(git status --porcelain --untracked-files=no 2>/dev/null)" ] && dirty=-dirty
mkdir -p "$out" || exit 1
name=roda-$commit$dirty
tarball=$out/$name.tar.gz

# Lista de arquivos: rastreados e novos não ignorados, só os que existem (um rastreado apagado
# na pasta faria o tar falhar), sem o próprio diretório de saída.
list=$(mktemp) || exit 1
trap 'rm -f "$list"' EXIT
git ls-files -co --exclude-standard | while IFS= read -r f; do
    [ -f "$f" ] || continue
    case $f in "$out"/*|dist/*) continue ;; esac
    printf '%s\n' "$f"
done > "$list"
[ -s "$list" ] || { echo "bundle.sh: nenhum arquivo para empacotar" >&2; exit 1; }

# --transform: tudo dentro de uma pasta roda/ ao extrair. Nomes com espaço funcionam (-T lê um por linha).
tar --transform 's,^,roda/,' -czf "$tarball" -T "$list" || { echo "bundle.sh: tar falhou" >&2; exit 1; }
( cd "$out" && $sum "$name.tar.gz" > "$name.tar.gz.sha256" ) || exit 1

echo "pacote: $tarball ($(wc -l < "$list") arquivos, $(du -h "$tarball" | cut -f1))"
echo "soma:   $out/$name.tar.gz.sha256"
[ -n "$dirty" ] && echo "aviso:  havia mudanças não commitadas; elas ESTÃO no pacote (o nome termina em -dirty)."
echo "Copie os dois arquivos para o pendrive de dados (não o que tem o Ubuntu)."
echo "Só quer emprestar a GPU do alvo sem compilar lá? make connect  e  make usb  (docs/CONECTAR.md)."
