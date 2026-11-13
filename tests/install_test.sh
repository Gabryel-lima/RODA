#!/bin/sh
# install_test.sh — a instalação em C (D-025) funciona para um projeto de fora: `cmake --install` numa pasta temporária,
# um programa em C que só conhece `find_package(roda)` e `roda/roda_c.h`, e a conta conferida.
# Uso: tests/install_test.sh <pasta de build do RODA> <pasta de trabalho>
# Ferramentas: sh, cmake, um compilador C.
set -u
build=$1
work=$2
fail() { echo "FALHOU: $*" >&2; exit 1; }
rm -rf "$work" && mkdir -p "$work/consumidor" || fail "não criou $work"
cmake --install "$build" --prefix "$work/prefix" >/dev/null 2>&1 || fail "cmake --install falhou"
for f in lib/libroda.so include/roda/roda_c.h lib/cmake/roda/rodaConfig.cmake bin/roda; do
    [ -e "$work/prefix/$f" ] || fail "$f não foi instalado"
done
# Só a fronteira estável é instalada: nenhum cabeçalho de C++ (D-025).
[ "$(ls "$work/prefix/include/roda")" = "roda_c.h" ] || fail "cabeçalhos a mais instalados: $(ls "$work/prefix/include/roda")"
cat > "$work/consumidor/CMakeLists.txt" <<'CM'
cmake_minimum_required(VERSION 3.20)
project(consumidor LANGUAGES C)
find_package(roda 0.1 REQUIRED)
add_executable(usa usa.c)
target_link_libraries(usa PRIVATE roda::roda)
CM
cat > "$work/consumidor/usa.c" <<'C'
#include <roda/roda_c.h>
#include <stdio.h>
int main(void) {
    roda_ctx *ctx = roda_create();
    if (!ctx || roda_start(ctx) != RODA_OK) return 1;
    float a[4] = {1, 2, 3, 4}, b[4] = {5, 6, 7, 8}, c[4] = {0};
    int s = roda_matmul(ctx, 2, 2, 2, a, b, c, NULL);
    roda_destroy(ctx);
    printf("matmul=%s c=[%g %g; %g %g]\n", roda_status_name(s), c[0], c[1], c[2], c[3]);
    return s == RODA_OK && c[0] == 19 && c[1] == 22 && c[2] == 43 && c[3] == 50 ? 0 : 1;
}
C
cmake -S "$work/consumidor" -B "$work/consumidor/b" -DCMAKE_PREFIX_PATH="$work/prefix" >/dev/null 2>&1 || fail "find_package(roda) falhou"
cmake --build "$work/consumidor/b" >/dev/null 2>&1 || fail "o projeto de fora não compilou contra a instalação"
out=$(LD_LIBRARY_PATH="$work/prefix/lib" RODA_LOG=error "$work/consumidor/b/usa" 2>&1) || fail "o programa de fora falhou: $out"
echo "install_consumer: ok ($out)"
