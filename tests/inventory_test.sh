#!/bin/sh
# inventory_test.sh — testes do tools/inventory.sh e do tools/sanitize.sh.
# Uso: tests/inventory_test.sh <caso> <raiz do projeto>
#   sanitize  fixture bruta -> esperada, byte a byte (host/usuário/home fixados por variável)
#   runs      o inventário roda nesta máquina, tem as seções e não vaza host nem usuário
#   badargs   opções inválidas saem com 2
#   tty       num terminal de verdade (pty) o sanitize avisa no stderr de onde lê; sem terminal fica em silêncio (sai 77 sem `script`)
# Ferramentas: sh, diff, grep, mktemp (e `script`, do util-linux, no caso tty).
set -u
case_=$1
root=$2
fail() { echo "FALHOU: $*" >&2; exit 1; }

case $case_ in
sanitize)
    out=$(RODA_SANITIZE_HOST=estacao-teste RODA_SANITIZE_USER=fulano RODA_SANITIZE_HOME=/home/fulano \
          sh "$root/tools/sanitize.sh" < "$root/tests/fixtures/inventory_raw.txt")
    printf '%s\n' "$out" | diff -u "$root/tests/fixtures/inventory_expected.txt" - || fail "sanitize.sh mudou a saída"
    ;;
runs)
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
    RODA_INVENTORY_TIMEOUT=30 sh "$root/tools/inventory.sh" --label teste-ci --out "$tmp" >/dev/null || fail "saiu com erro"
    f=$(ls "$tmp"/*-teste-ci.md 2>/dev/null | head -n1)
    [ -n "$f" ] || fail "nenhum arquivo gravado em $tmp"
    for s in "Sistema operacional" "Kernel" "GPUs no barramento PCI" "Vulkan" "OpenCL" "NVIDIA SMI" \
             "Pacotes de driver/runtime" "RODA: backends e dispositivos"; do
        grep -q "^## $s" "$f" || fail "seção '$s' ausente"
    done
    h=$( (hostname 2>/dev/null || uname -n) | head -n1)
    if [ ${#h} -ge 3 ] && grep -qF "$h" "$f"; then fail "o nome da máquina ($h) vazou"; fi
    u=${USER:-$(id -un)}
    if [ ${#u} -ge 3 ] && [ "$u" != root ] && grep -qw "$u" "$f"; then fail "o usuário ($u) vazou"; fi
    ;;
badargs)
    for args in "--bogus" "--label" "--label a/b" "--out"; do
        # shellcheck disable=SC2086
        sh "$root/tools/inventory.sh" $args --stdout >/dev/null 2>&1
        rc=$?
        [ $rc -eq 2 ] || fail "inventory.sh $args saiu com $rc, esperado 2"
    done
    RODA_INVENTORY_TIMEOUT=0 sh "$root/tools/inventory.sh" --stdout >/dev/null 2>&1
    [ $? -eq 2 ] || fail "RODA_INVENTORY_TIMEOUT=0 aceito"
    sh "$root/tools/sanitize.sh" --bogus </dev/null >/dev/null 2>&1
    [ $? -eq 2 ] || fail "sanitize.sh --bogus aceito"
    ;;
tty)
    command -v script >/dev/null 2>&1 || { echo "sem 'script' (util-linux): pulado"; exit 77; }
    # Com redirecionamento (o uso normal), nada no stderr.
    err=$(printf 'abc\n' | sh "$root/tools/sanitize.sh" 2>&1 >/dev/null)
    [ -z "$err" ] || fail "sanitize.sh sem terminal devia ficar em silêncio no stderr: $err"
    # Num pty o stdin é um terminal: o aviso aparece, o texto sai e o EOF encerra (prazo de 10 s: sem ele, um travamento prenderia o teste).
    out=$(printf 'abc\n' | timeout 10 script -qec "sh '$root/tools/sanitize.sh'" /dev/null 2>&1); rc=$?
    [ $rc -eq 0 ] || fail "sanitize.sh num pty saiu com $rc: $out"
    printf '%s\n' "$out" | grep -q "lendo da entrada padrão (Ctrl+D termina)" || fail "sanitize.sh num terminal sem o aviso: $out"
    printf '%s\n' "$out" | grep -q "abc" || fail "sanitize.sh num pty perdeu o texto: $out"
    ;;
*) fail "caso desconhecido: $case_" ;;
esac
echo "inventory $case_: ok"
