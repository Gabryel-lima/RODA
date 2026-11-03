#!/bin/sh
# make_test.sh — o Makefile segue as regras de docs/FERRAMENTAS.md:
#   - todo alvo com "## descrição" está no .PHONY;
#   - todo alvo com "##" aparece no `make help`;
#   - todo script de tools/ aparece em alguma receita do Makefile (comando oferecido = comando no help);
#   - `tools/mk inventory --label x --stdout` repassa as opções ao script.
# Uso: tests/make_test.sh <raiz do projeto>. Ferramentas: sh, make, grep, sed.
set -u
# O teste roda sob `make check`/`make test` (um make pai): o make filho herdaria MAKEFLAGS/MAKELEVEL e
# imprimiria "Entering/Leaving directory" na saída. Quem digita tools/mk no terminal não tem pai.
unset MAKELEVEL MAKEFLAGS MFLAGS
root=$1
mk="$root/Makefile"
fail() { echo "FALHOU: $*" >&2; exit 1; }
targets=$(grep -E '^[a-zA-Z0-9_-]+:.*## ' "$mk" | sed 's/:.*//')
phony=$(sed -n 's/^\.PHONY:[[:space:]]*//p' "$mk" | tr ' ' '\n')
help=$(make -s -C "$root" help NO_COLOR=1) || fail "make help falhou"
for t in $targets; do
    printf '%s\n' "$phony" | grep -qx "$t" || fail "alvo '$t' tem ## mas não está no .PHONY"
    printf '%s\n' "$help" | grep -qE "^  $t( |$)" || fail "alvo '$t' não aparece no make help"
done
for s in "$root"/tools/*.sh; do
    n=$(basename "$s")
    grep -q "tools/$n" "$mk" || fail "tools/$n não é oferecido por nenhum alvo do Makefile"
done
# Opção depois do alvo, como se digita (tools/mk põe o "--"): vira ARGS do script.
out=$(cd "$root" && sh tools/mk -s inventory --label make-test --stdout 2>&1) || fail "tools/mk inventory --label ... falhou: $out"
printf '%s\n' "$out" | grep -q '^# Inventário RODA — make-test' || fail "tools/mk não repassou --label ao inventory.sh"
# Valor com ":" depois do alvo (id de dispositivo): o make não pode tomá-lo por regra (já quebrou).
out=$(cd "$root" && sh tools/mk -n bench --device cpu:0 --repeat 1 2>&1) || fail "tools/mk -n bench --device cpu:0 falhou: $out"
printf '%s\n' "$out" | grep -q "'--device' 'cpu:0'" || fail "tools/mk não repassou --device cpu:0: $out"
# Palavra depois do alvo que é um ARQUIVO existente (--key-file roda.key): o make não pode imprimir
# "is up to date" na saída, senão um --json redirecionado vira lixo (já quebrou).
mkdir -p "$root/build"; : > "$root/build/arquivo-existente.key"
out=$(cd "$root" && sh tools/mk bench --key-file build/arquivo-existente.key --device cpu:0 --elements 10 --repeat 1 --json 2>&1)
printf '%s\n' "$out" | grep -q "up to date" && fail "make sujou a saída com 'up to date': $out"
printf '%s\n' "$out" | tail -1 | grep -q '^{.*}$' || fail "a última linha do --json não é o JSON puro: $out"
rm -f "$root/build/arquivo-existente.key"
echo "make: ok ($(printf '%s\n' $targets | wc -l) alvos)"
