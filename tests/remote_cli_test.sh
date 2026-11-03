#!/bin/sh
# remote_cli_test.sh — Fase 4, passo 2: dois processos na mesma máquina.
# Sobe `roda serve` (porta livre, chave nova), roda `roda --remote ... selftest` contra ele,
# confere que chave errada é recusada, que o servidor para com SIGINT e libera tudo.
# Uso: tests/remote_cli_test.sh <binário roda> <pasta temporária>
# Ferramentas: sh, sed, grep, kill, sleep.
set -u
roda=$1
tmp=$2
fail() { echo "FALHOU: $*" >&2; [ -n "${sp:-}" ] && kill -9 "$sp" 2>/dev/null; exit 1; }
mkdir -p "$tmp" && rm -f "$tmp/k.key" "$tmp/w.key" "$tmp/serve.log"
"$roda" keygen --out "$tmp/k.key" >/dev/null || fail "keygen"
"$roda" keygen --out "$tmp/w.key" >/dev/null || fail "keygen 2"
"$roda" keygen --out "$tmp/k.key" >/dev/null 2>&1 && fail "keygen sobrescreveu a chave"
perm=$(ls -l "$tmp/k.key" | cut -c1-10)
[ "$perm" = "-rw-------" ] || fail "permissão da chave: $perm"

"$roda" --log error serve --key-file "$tmp/k.key" --listen 127.0.0.1:0 > "$tmp/serve.log" 2>&1 &
sp=$!
port=
i=0
while [ $i -lt 100 ]; do
    port=$(sed -n 's/.*listening on 127\.0\.0\.1:\([0-9][0-9]*\).*/\1/p' "$tmp/serve.log")
    [ -n "$port" ] && break
    sleep 0.1
    i=$((i + 1))
done
[ -n "$port" ] || fail "serve não disse a porta: $(cat "$tmp/serve.log")"

out=$("$roda" --remote "127.0.0.1:$port" --key-file "$tmp/k.key" selftest --device remote:0 --elements 100000 2>&1) \
    || fail "selftest remoto: $out"
printf '%s\n' "$out" | grep -q "PASS remote:0" || fail "selftest remoto sem PASS: $out"

out=$("$roda" --remote "127.0.0.1:$port" --key-file "$tmp/w.key" info 2>&1)
printf '%s\n' "$out" | grep -q "remote *unavailable" || fail "chave errada não foi recusada: $out"

kill -INT "$sp"
wait "$sp" || fail "serve saiu com erro"
sp=
grep -q "auth failure(s)" "$tmp/serve.log" || fail "serve não imprimiu o resumo"
grep -q "1 auth failure(s)" "$tmp/serve.log" || fail "recusa não contada: $(tail -1 "$tmp/serve.log")"
echo "remote cli: ok"
