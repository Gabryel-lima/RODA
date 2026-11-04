#!/bin/sh
# tools_test.sh — testes de tools/preflight.sh, tools/bundle.sh, tools/report.sh e tools/reverse.sh.
# Uso: tests/tools_test.sh <caso> <raiz do projeto> <binário roda>
#   preflight_ok       esta máquina (que compila o projeto) passa: sai 0 e diz "pronto"
#   preflight_missing  sem cmake e sem compilador: sai 1, diz FALTA e imprime o comando (sem rodá-lo)
#   preflight_old_cxx  compilador que recusa <format> (GCC 12) e cabeçalhos do Vulkan ausentes: sai 1 com FALTA
#   preflight_args     opção inválida sai com 2
#   bundle             o pacote tem o código, não tem build/chave/inventário, extrai e configura
#   bundle_args        opção inválida sai com 2
#   report             --quick --stdout tem todas as seções e nenhum dado pessoal; falha sem binário
#   report_args        opções inválidas saem com 2
#   reverse_check          sem Node nem REA: sai 1, diz FALTA, imprime o comando e não instala nada
#   reverse_check_node_old Node fora das faixas do REA (20, 23, 22.0.0): FALTA com o motivo
#   reverse_install_gate   sem --yes e sem terminal: recusa e o npm nunca é chamado
#   reverse_install        com --yes: npm --prefix local, versão fixada, sem -g/sudo, sem `rea setup`
#   reverse_args           opções inválidas saem com 2
# Ferramentas: sh, tar, grep, mktemp, cmake (só no caso bundle).
set -u
unset MAKELEVEL MAKEFLAGS MFLAGS
case_=$1
root=$2
roda=${3:-}
fail() { echo "FALHOU: $*" >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

case $case_ in
preflight_ok)
    out=$(sh "$root/tools/preflight.sh" 2>&1) || fail "preflight falhou nesta máquina: $out"
    printf '%s\n' "$out" | grep -q "pronto para compilar" || fail "sem a frase final: $out"
    printf '%s\n' "$out" | grep -q "<format>" || fail "não testou <format>: $out"
    ;;
preflight_missing)
    mkdir "$tmp/bin"
    for b in sh awk sed grep cat ls uname head tr sort mktemp rm mkdir basename printf; do
        p=$(command -v "$b") && ln -s "$p" "$tmp/bin/$b"
    done
    out=$(PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/preflight.sh" 2>&1); rc=$?
    [ $rc -eq 1 ] || fail "esperava sair com 1, saiu com $rc: $out"
    printf '%s\n' "$out" | grep -q "FALTA  cmake" || fail "não apontou o cmake: $out"
    printf '%s\n' "$out" | grep -q "FALTA  compilador" || fail "não apontou o compilador: $out"
    printf '%s\n' "$out" | grep -q "não instala nada" || fail "não avisou que não instala: $out"
    ;;
preflight_old_cxx)
    # Um "g++" falso na frente do PATH: recusa o teste do <format> (como o GCC 12) e o do vulkan.h.
    mkdir "$tmp/fake"
    cat > "$tmp/fake/g++" <<'FAKE'
#!/bin/sh
[ "$1" = "--version" ] && { echo "g++ (falso) 12.0.0"; exit 0; }
for last; do :; done
case $(basename "$last") in
    f.cpp) echo "fatal error: format: No such file or directory" >&2; exit 1 ;;
    v.cpp) echo "fatal error: vulkan/vulkan.h: No such file or directory" >&2; exit 1 ;;
esac
exit 0
FAKE
    chmod +x "$tmp/fake/g++"
    out=$(PATH="$tmp/fake:$PATH" sh "$root/tools/preflight.sh" 2>&1); rc=$?
    [ $rc -eq 1 ] || fail "esperava sair com 1, saiu com $rc: $out"
    printf '%s\n' "$out" | grep -q "FALTA  g++ não compila C++20 com <format>" || fail "não acusou o <format>: $out"
    printf '%s\n' "$out" | grep -q "FALTA  cabeçalhos do Vulkan (vulkan/vulkan.h)" || fail "não acusou o vulkan.h ausente: $out"
    ;;
preflight_args)
    sh "$root/tools/preflight.sh" --bogus >/dev/null 2>&1; [ $? -eq 2 ] || fail "--bogus aceito"
    ;;
bundle)
    # Uma chave de verdade na árvore (o .gitignore a ignora) e a pasta build/: nenhuma pode entrar.
    key="$root/zz-teste-bundle-$$.key"
    trap 'rm -f "$key"; rm -rf "$tmp"' EXIT
    echo "segredo" > "$key"
    sh "$root/tools/bundle.sh" --out "$tmp/dist" >/dev/null || fail "bundle.sh falhou"
    t=$(ls "$tmp"/dist/roda-*.tar.gz 2>/dev/null | head -n1)
    [ -n "$t" ] || fail "sem .tar.gz em $tmp/dist"
    [ -f "$t.sha256" ] || fail "sem .sha256"
    list=$(tar tzf "$t")
    for f in roda/CMakeLists.txt roda/Makefile roda/docs/rede.md roda/src/cli/main.cpp roda/tools/preflight.sh; do
        printf '%s\n' "$list" | grep -qx "$f" || fail "$f ausente do pacote"
    done
    printf '%s\n' "$list" | grep -E '^roda/(build[^/]*|dist|inventory|\.git)/|\.key$' && fail "entrou o que não podia (acima)"
    mkdir "$tmp/x" && tar xzf "$t" -C "$tmp/x" || fail "não extraiu"
    (cd "$tmp/x/roda" && cmake -S . -B b >/dev/null 2>&1) || fail "o pacote extraído não configura no cmake"
    (cd "$tmp/dist" && sha256sum -c ./*.sha256 >/dev/null 2>&1) || fail "soma não confere"
    ;;
bundle_args)
    for a in "--bogus" "--out" "--out -x"; do
        # shellcheck disable=SC2086
        sh "$root/tools/bundle.sh" $a >/dev/null 2>&1; [ $? -eq 2 ] || fail "bundle.sh $a deveria sair com 2"
    done
    ;;
report)
    [ -x "$roda" ] || fail "binário roda não passado/inexistente: $roda"
    out=$(RODA_BUILD_DIR=$(dirname "$roda") sh "$root/tools/report.sh" --quick --label teste-ci --stdout 2>&1) || fail "report falhou: $out"
    for s in "Pré-requisitos" "Versão" "Backends e dispositivos" "Inventário da máquina" "Testes" "roda selftest" "roda bench"; do
        printf '%s\n' "$out" | grep -q "^## $s" || fail "seção '$s' ausente"
    done
    printf '%s\n' "$out" | grep -q "PASS cpu:0" || fail "selftest do cpu:0 sem PASS"
    # O relatório passa pelo sanitize? Finge que o "nome da máquina" é o rótulo, que aparece no cabeçalho.
    out=$(RODA_SANITIZE_HOST=teste-ci RODA_BUILD_DIR=$(dirname "$roda") sh "$root/tools/report.sh" --quick --label teste-ci --stdout 2>&1) || fail "report falhou (2)"
    printf '%s\n' "$out" | grep -qF "teste-ci" && fail "o relatório não passou pelo sanitize.sh"
    printf '%s\n' "$out" | grep -q '<host>' || fail "o marcador <host> não apareceu"
    # Sem binário: avisa e sai com 1 (nunca gera relatório vazio).
    RODA_BUILD_DIR="$tmp/inexistente" sh "$root/tools/report.sh" --quick --stdout >/dev/null 2>&1
    [ $? -eq 1 ] || fail "sem binário deveria sair com 1"
    ;;
report_args)
    for a in "--bogus" "--label" "--label -x" "--out" "--bench-repeat 0" "--bench-repeat 1001" "--bench-repeat abc"; do
        # shellcheck disable=SC2086
        sh "$root/tools/report.sh" $a --stdout >/dev/null 2>&1; [ $? -eq 2 ] || fail "report.sh $a deveria sair com 2"
    done
    RODA_REPORT_TIMEOUT=0 sh "$root/tools/report.sh" --stdout >/dev/null 2>&1; [ $? -eq 2 ] || fail "RODA_REPORT_TIMEOUT=0 aceito"
    ;;
reverse_check)
    # PATH só com o essencial: sem node, sem npm, sem rea, sem java.
    mkdir "$tmp/bin"
    for b in sh awk sed grep cat ls uname head tr sort mktemp rm mkdir basename dirname printf dirname; do
        p=$(command -v "$b") && ln -sf "$p" "$tmp/bin/$b"
    done
    out=$(RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" check 2>&1); rc=$?
    [ $rc -eq 1 ] || fail "esperava sair com 1, saiu com $rc: $out"
    printf '%s\n' "$out" | grep -q "FALTA  Node.js" || fail "não apontou o Node: $out"
    printf '%s\n' "$out" | grep -q "FALTA  REA não instalado" || fail "não apontou o REA: $out"
    printf '%s\n' "$out" | grep -q "npm install --prefix" || fail "não imprimiu o comando de instalação: $out"
    printf '%s\n' "$out" | grep -q "AVISO  craft-anything-cli ausente" || fail "Craft Anything deveria ser AVISO, não FALTA: $out"
    printf '%s\n' "$out" | grep -q "Nada foi instalado" || fail "não avisou que não instala: $out"
    [ ! -e "$tmp/local" ] || fail "o check criou a pasta local (deveria ser só leitura)"
    ;;
reverse_check_node_old)
    mkdir "$tmp/bin"
    for b in sh awk sed grep cat ls uname head tr sort mktemp rm mkdir basename dirname printf; do
        p=$(command -v "$b") && ln -sf "$p" "$tmp/bin/$b"
    done
    for v in 20.11.0 23.5.0 22.0.0 24.0.0 25.1.0 26.1.0; do
        printf '#!/bin/sh\necho v%s\n' "$v" > "$tmp/bin/node"; chmod +x "$tmp/bin/node"
        out=$(RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" check 2>&1)
        printf '%s\n' "$out" | grep -q "FALTA  Node.js" || fail "Node $v deveria ser recusado: $out"
    done
    # E as versões que servem: 22.23.4, 24.22.1, 26.12.1 e uma maior.
    for v in 22.23.4 22.99.0 24.22.1 26.12.1 27.0.0; do
        printf '#!/bin/sh\necho v%s\n' "$v" > "$tmp/bin/node"
        out=$(RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" check 2>&1)
        printf '%s\n' "$out" | grep -q "OK     Node.js $v" || fail "Node $v deveria ser aceito: $out"
    done
    ;;
reverse_install_gate|reverse_install)
    mkdir "$tmp/bin"
    for b in sh awk sed grep cat ls uname head tr sort mktemp rm mkdir basename dirname printf chmod wc; do
        p=$(command -v "$b") && ln -sf "$p" "$tmp/bin/$b"
    done
    printf '#!/bin/sh\necho v22.23.4\n' > "$tmp/bin/node"
    # npm falso: registra os argumentos e cria o executável que o npm de verdade criaria.
    cat > "$tmp/bin/npm" <<'FAKE'
#!/bin/sh
echo "$*" >> "$FAKE_LOG"
prefix=
while [ $# -gt 0 ]; do [ "$1" = "--prefix" ] && prefix=$2; shift; done
mkdir -p "$prefix/node_modules/.bin" "$prefix/node_modules/rea-agents"
printf '#!/bin/sh\necho "REA FALSO FOI EXECUTADO" >> "$FAKE_LOG"\n' > "$prefix/node_modules/.bin/rea"
chmod +x "$prefix/node_modules/.bin/rea"
printf '{\n  "version": "6.8.0"\n}\n' > "$prefix/node_modules/rea-agents/package.json"
FAKE
    chmod +x "$tmp/bin/node" "$tmp/bin/npm"
    : > "$tmp/log"
    if [ "$case_" = reverse_install_gate ]; then
        out=$(FAKE_LOG="$tmp/log" RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" install </dev/null 2>&1); rc=$?
        [ $rc -eq 1 ] || fail "sem --yes e sem terminal deveria sair com 1, saiu com $rc: $out"
        [ ! -s "$tmp/log" ] || fail "o npm foi chamado sem confirmação: $(cat "$tmp/log")"
        [ ! -e "$tmp/local" ] || fail "criou a pasta local sem confirmação"
        printf '%s\n' "$out" | grep -q "Nada foi alterado" || fail "não disse que nada mudou: $out"
        # Node velho: não instala nem com --yes.
        printf '#!/bin/sh\necho v20.0.0\n' > "$tmp/bin/node"
        out=$(FAKE_LOG="$tmp/log" RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" install --yes 2>&1); rc=$?
        [ $rc -eq 1 ] || fail "Node 20 com --yes deveria sair com 1: $out"
        [ ! -s "$tmp/log" ] || fail "o npm foi chamado com Node velho"
    else
        out=$(FAKE_LOG="$tmp/log" RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" install --yes 2>&1) || fail "install --yes falhou: $out"
        calls=$(cat "$tmp/log")
        [ "$(printf '%s\n' "$calls" | wc -l)" -eq 1 ] || fail "esperava uma chamada ao npm: $calls"
        printf '%s\n' "$calls" | grep -q -- "--prefix $tmp/local" || fail "sem --prefix da pasta local: $calls"
        printf '%s\n' "$calls" | grep -q "rea-agents@6.8.0" || fail "sem a versão fixada: $calls"
        printf '%s\n' "$calls" | grep -qE -- "(^| )(-g|--global)( |$)" && fail "instalou globalmente: $calls"
        printf '%s\n' "$calls" | grep -q "REA FALSO" && fail "o script executou o REA (rea setup): $calls"
        printf '%s\n' "$out" | grep -q "setup --client claude_code --dry-run" || fail "não imprimiu o comando do setup: $out"
        # Depois de instalado, o check enxerga a instalação local e a versão.
        out=$(RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" check 2>&1)
        printf '%s\n' "$out" | grep -q "OK     REA: instalação local.*versão 6.8.0" || fail "check não viu o REA local: $out"
        printf '%s\n' "$out" | grep -q "REA FALSO" && fail "check executou o REA"
        grep -q "REA FALSO" "$tmp/log" && fail "o REA foi executado em algum momento"
    fi
    ;;
reverse_args)
    for a in "--bogus" "foo" "check --yes" "--yes"; do
        # shellcheck disable=SC2086
        sh "$root/tools/reverse.sh" $a >/dev/null 2>&1; [ $? -eq 2 ] || fail "reverse.sh $a deveria sair com 2"
    done
    ;;
*) fail "caso desconhecido: $case_" ;;
esac
echo "tools $case_: ok"
