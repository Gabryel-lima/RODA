#!/bin/sh
# docs.sh — confere que cada documento principal tem a versão em inglês, e que ela não ficou para trás (D-030).
#
# Como funciona: a fonte é o português. A versão em inglês de X.md (da raiz ou de docs/) mora em docs/en/X.md e começa com
#   <!-- roda-doc: source=<fonte> sha256=<soma da fonte> -->
# A soma é o sha256 do arquivo-fonte no momento em que a tradução foi atualizada. Mudou a fonte, a soma deixa de bater e o
# `check` falha até alguém atualizar a tradução e rodar o `stamp`.
#
# Comandos (o primeiro argumento que não é opção; padrão: check):
#   check    SÓ LEITURA. Para cada documento da lista: a tradução existe, a soma bate com a fonte de hoje, a fonte tem o
#            link para a tradução e a tradução tem o link de volta, e os blocos ```sh têm os **mesmos comandos** nos dois
#            idiomas (alvos do make e do tools/mk, opções `--x`, variáveis `NOME=`, caminhos `tools/...`; comentários,
#            texto entre <...> e valores livres não contam). Arquivo em docs/en/ fora da lista também é erro. Limite: não lê
#            prosa nem saída colada (blocos `text`): um carimbo ainda pode mentir sobre elas.
#   stamp    Regrava a soma na primeira linha da tradução. Rode DEPOIS de atualizar o texto em inglês: o script não
#            sabe se você atualizou (veja o limite em D-030). Com nomes de fonte depois do comando, só esses.
#   list     SÓ LEITURA. Imprime "fonte -> tradução", uma por linha.
#
# Opções:
#   --root PASTA   raiz do projeto (padrão: a pasta acima deste script)
#   -h, --help     esta ajuda
# Ambiente (só para os testes; vazio = a lista real): RODA_DOCS = lista de fontes separadas por espaço.
# Ferramentas: sh POSIX, sha256sum, grep, sed, awk, mktemp.
# Não usa sudo; o `stamp` só escreve na primeira linha de arquivos de docs/en/. Saída: 0 ok; 1 falta ou ficou para trás; 2 uso errado.
set -u

# A lista dos documentos principais (D-030). Documento novo na lista = tradução nova em docs/en/ no mesmo commit.
DOCS=${RODA_DOCS:-"README.md CONTRIBUTING.md SECURITY.md docs/USO.md docs/CONECTAR.md docs/cabo-direto.md docs/rede.md docs/FERRAMENTAS.md docs/recovery.md docs/hardware-matrix.md docs/pendrive.md docs/VIABILIDADE.md docs/architecture.md docs/testing.md"}

usage() {
    sed -n '2,/^# Ferramentas:/p' "$0" | sed 's/^# \{0,1\}//; /^Ferramentas:/d'
}
bad() { echo "docs.sh: $*" >&2; echo "uso: tools/docs.sh [check|stamp|list] [--root PASTA] [fonte...]  (-h para ajuda)" >&2; exit 2; }

cmd=
root=$(cd "$(dirname "$0")/.." && pwd)
only=
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) usage; exit 0 ;;
        --root) [ $# -ge 2 ] || bad "--root precisa de um valor"; root=$2; shift ;;
        check|stamp|list)
            [ -z "$cmd" ] || bad "só um comando por vez (já veio '$cmd')"
            cmd=$1 ;;
        -*) bad "opção desconhecida: $1" ;;
        *) [ "$cmd" = stamp ] || bad "argumento inesperado: $1 (nomes de fonte só valem depois de 'stamp')"
           only="$only $1" ;;
    esac
    shift
done
cmd=${cmd:-check}
[ -d "$root" ] || bad "--root '$root' não é uma pasta"
command -v sha256sum >/dev/null 2>&1 || { echo "FALTA  sha256sum: antes, instale o coreutils: sudo apt install coreutils (sem ele não dá para conferir as somas)" >&2; exit 1; }

# Caminho da tradução de uma fonte: docs/en/<nome do arquivo>.
en_of() { echo "docs/en/$(basename "$1")"; }
sum_of() { sha256sum < "$1" | sed 's/ .*//'; }
marker_of() { sed -n '1s/^<!-- roda-doc: source=\([^ ]*\) sha256=\([0-9a-f]\{64\}\) -->$/\1 \2/p' "$1"; }

for o in $only; do
    case " $DOCS " in *" $o "*) ;; *) bad "'$o' não está na lista de documentos principais (tools/docs.sh list)" ;; esac
done

# Assinatura dos comandos de cada bloco ```sh de um documento: uma linha "N: itens" por bloco, itens ordenados. Item: opção
# (--x, -x), variável (NOME=), alvo depois de `make` ou `mk` (T:alvo) e caminho tools/... (P:caminho). Comentários (# ...), o
# que está entre <...> e os valores livres ficam de fora: é onde a tradução muda de verdade (nomes de exemplo, placeholders).
sh_sigs() {
    awk '
        /^[ \t]*```/ {
            if (skip) { skip = 0; next }
            if (inblk) { n = 0; for (k in tok) { items[++n] = k }; for (i = 2; i <= n; i++) { v = items[i]; j = i - 1
                while (j >= 1 && items[j] > v) { items[j + 1] = items[j]; j-- } items[j + 1] = v }
                line = ""; for (i = 1; i <= n; i++) line = line " " items[i]
                print blk ":" line; delete tok; inblk = 0; next }
            lang = $0; sub(/^[ \t]*```[ \t]*/, "", lang)
            if (lang == "sh" || lang == "") { inblk = 1; blk++ } else { skip = 1 }
            next }
        inblk {
            l = $0; gsub(/(^|[ \t])#.*$/, "", l); gsub(/<[^>]*>/, "", l); gsub(/[\047"]/, " ", l)
            nf = split(l, f, /[ \t]+/); prev = ""
            for (i = 1; i <= nf; i++) { t = f[i]; gsub(/^[,;(]+|[,;)]+$/, "", t)
                if (t ~ /^--?[A-Za-z][A-Za-z0-9_-]*/) { match(t, /^--?[A-Za-z][A-Za-z0-9_-]*/); tok[substr(t, 1, RLENGTH)] = 1 }
                else if (t ~ /^[A-Z][A-Z0-9_]*=/) { sub(/=.*/, "=", t); tok[t] = 1 }
                else if ((prev == "make" || prev == "mk") && t ~ /^[a-z][a-z0-9_-]*$/) tok["T:" t] = 1
                else if (t ~ /^tools\/[A-Za-z0-9_.\/-]+/) { match(t, /^tools\/[A-Za-z0-9_.\/-]+/); tok["P:" substr(t, 1, RLENGTH)] = 1 }
                if (t != "") prev = t }
        }' "$1"
}

tmp_sig_a=$(mktemp); tmp_sig_b=$(mktemp); trap 'rm -f "$tmp_sig_a" "$tmp_sig_b"' EXIT
missing=0
miss() { echo "  FALTA  $*"; missing=$((missing + 1)); }

case $cmd in
list)
    for src in $DOCS; do echo "$src -> $(en_of "$src")"; done
    ;;
stamp)
    for src in ${only:-$DOCS}; do
        en=$(en_of "$src")
        [ -f "$root/$src" ] || { miss "$src: a fonte não existe"; continue; }
        [ -f "$root/$en" ] || { miss "$en: a tradução não existe; escreva-a antes (primeira linha: <!-- roda-doc: source=$src sha256=... -->)"; continue; }
        [ -n "$(marker_of "$root/$en")" ] || { miss "$en: a primeira linha não é o marcador '<!-- roda-doc: source=$src sha256=<64 hex> -->'"; continue; }
        new="<!-- roda-doc: source=$src sha256=$(sum_of "$root/$src") -->"
        if [ "$(sed -n 1p "$root/$en")" = "$new" ]; then
            echo "  OK     $en já estava em dia"
        else
            t=$(mktemp "$root/$en.XXXXXX") || exit 1
            { echo "$new"; sed 1d "$root/$en"; } > "$t" && mv "$t" "$root/$en" || { rm -f "$t"; miss "$en: não consegui gravar"; continue; }
            echo "  OK     $en carimbada com a soma de $src"
        fi
    done
    [ $missing -eq 0 ] || exit 1
    echo "Carimbo não confere conteúdo: você atualizou o texto em inglês antes? (D-030)"
    ;;
check)
    echo "Documentos principais e a versão em inglês (D-030)"
    for src in $DOCS; do
        en=$(en_of "$src")
        before=$missing
        if [ ! -f "$root/$src" ]; then miss "$src: a fonte não existe (tire-a da lista em tools/docs.sh ou restaure o arquivo)"; continue; fi
        if [ ! -f "$root/$en" ]; then miss "$en: não existe a versão em inglês de $src"; continue; fi
        m=$(marker_of "$root/$en")
        if [ -z "$m" ]; then
            miss "$en: a primeira linha não é o marcador '<!-- roda-doc: source=$src sha256=<64 hex> -->'"
        else
            [ "${m% *}" = "$src" ] || miss "$en: o marcador aponta para '${m% *}', e a fonte é '$src'"
            [ "${m#* }" = "$(sum_of "$root/$src")" ] || miss "$en: DESATUALIZADA: $src mudou depois da tradução. Atualize o inglês e rode: tools/mk docs stamp $src"
        fi
        grep -qF "en/$(basename "$src"))" "$root/$src" || miss "$src: falta o link para a versão em inglês ($en)"
        case $src in docs/*) back="../$(basename "$src")" ;; *) back="../../$src" ;; esac
        grep -qF "($back)" "$root/$en" || miss "$en: falta o link de volta para a fonte: ($back)"
        if [ -f "$root/$src" ] && [ -f "$root/$en" ]; then
            ps=$(sh_sigs "$root/$src"); es=$(sh_sigs "$root/$en")
            if [ "$ps" != "$es" ]; then
                miss "$en: os blocos sh não têm os mesmos comandos que $src (um bloco a mais ou a menos, ou alvo/opção/variável diferente); compare: tools/mk docs list e os blocos de comando dos dois"
                printf '%s\n' "$ps" > "$tmp_sig_a" 2>/dev/null; printf '%s\n' "$es" > "$tmp_sig_b" 2>/dev/null
                diff "$tmp_sig_a" "$tmp_sig_b" | sed -n 's/^< /           pt  /p; s/^> /           en  /p' | head -6
            fi
        fi
        [ $missing -ne $before ] || echo "  OK     $src -> $en"
    done
    if [ -d "$root/docs/en" ]; then
        for f in "$root"/docs/en/*.md; do
            [ -f "$f" ] || continue
            b=$(basename "$f"); found=
            for src in $DOCS; do [ "$(basename "$src")" = "$b" ] && found=1; done
            [ -n "$found" ] || miss "docs/en/$b: não corresponde a nenhum documento da lista (órfão: apague-o ou ponha a fonte na lista)"
        done
    fi
    if [ $missing -ne 0 ]; then
        echo ""
        echo "$missing item(ns) faltando. A tradução vai no mesmo commit que a mudança da fonte."
        exit 1
    fi
    echo ""
    echo "em dia: $(echo $DOCS | wc -w) documento(s)."
    ;;
esac
