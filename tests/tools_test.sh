#!/bin/sh
# tools_test.sh — testes de tools/preflight.sh, tools/bundle.sh, tools/report.sh, tools/reverse.sh e tools/experiment.sh.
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
#   experiment_dry         --dry-run imprime o plano sem binário, sem rodar nada e sem criar pasta
#   experiment_run         roda as cargas certas com as opções certas, grava os arquivos, higieniza e resume
#   experiment_remote      com --remote: as opções globais vêm antes do comando e só nas execuções remotas
#   experiment_fail        uma execução que falha não interrompe as outras: sai 1 e a falha vai para o resumo
#   experiment_args        opções inválidas saem com 2; sem binário sai com 1
#   vk_validate            teste pulado (77) faz o script sair com 77, nunca 0; VUID na saída sai com 1; ok sai com 0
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
experiment_dry|experiment_run|experiment_remote|experiment_fail|experiment_args)
    # "roda" falso: registra os argumentos e devolve JSON mínimo de cada subcomando.
    mkdir -p "$tmp/build"
    cat > "$tmp/build/roda" <<'FAKE'
#!/bin/sh
echo "$*" >> "$FAKE_LOG"
for a; do [ "$a" = "--version" ] && { echo "roda 0.0.0-fake"; exit 0; }; done
cmd=
for a; do case $a in info|bench|spread) cmd=$a; break ;; esac; done
case "$*" in *"--tasks 4 "*) [ -n "${FAKE_FAIL_L3:-}" ] && { echo "explodiu" >&2; exit 1; } ;; esac
case $cmd in
    info) echo '{"host":"fakehost","backends":[]}' ;;
    bench) echo '{"devices":[{"id":"cpu:0","overlap_ceiling":0.25},{"id":"vulkan:0","overlap_ceiling":0.05}]}' ;;
    spread) echo '{"cases":[{"label":"cpu:0","wall_ms":{"cv":0.03}}],"best_single":"cpu:0","speedup_vs_best_single":1.5}' ;;
esac
FAKE
    chmod +x "$tmp/build/roda"
    : > "$tmp/log"
    exp() { FAKE_LOG="$tmp/log" RODA_BUILD_DIR="$tmp/build" RODA_SANITIZE_HOST=fakehost sh "$root/tools/experiment.sh" --out "$tmp/out" "$@"; }
    case $case_ in
    experiment_dry)
        out=$(RODA_BUILD_DIR="$tmp/inexistente" FAKE_LOG="$tmp/log" sh "$root/tools/experiment.sh" --out "$tmp/out" --dry-run --loads L2,L4 --remote 10.0.0.2:7700 --key-file k.key 2>&1) \
            || fail "--dry-run falhou: $out"
        printf '%s\n' "$out" | grep -q "Plano" || fail "sem o plano: $out"
        printf '%s\n' "$out" | grep -q -- "--iters 32" || fail "plano sem a carga L4: $out"
        printf '%s\n' "$out" | grep -q "L2_remote.json" || fail "plano sem a execução remota: $out"
        [ ! -s "$tmp/log" ] || fail "--dry-run executou o binário: $(cat "$tmp/log")"
        [ ! -e "$tmp/out" ] || fail "--dry-run criou pasta"
        ;;
    experiment_run)
        out=$(exp --label maq-teste 2>&1) || fail "experiment falhou: $out"
        d=$(ls -d "$tmp"/out/maq-teste-* 2>/dev/null | head -n1)
        [ -n "$d" ] || fail "não criou a pasta: $out"
        for f in info.json bench.json noise_L2_local.json L1_local.json L2_local.json L3_local.json L4_local.json summary.md commands.log; do
            [ -s "$d/$f" ] || fail "faltou $f em $d"
        done
        [ "$(grep -c "spread" "$tmp/log")" -eq 5 ] || fail "esperava 5 spread (ruído + L1 a L4): $(cat "$tmp/log")"
        grep -q -- "--remote" "$tmp/log" && fail "usou --remote sem pedir: $(cat "$tmp/log")"
        [ "$(grep -c -- "--iters 32" "$tmp/log")" -eq 1 ] || fail "só a L4 leva --iters 32: $(cat "$tmp/log")"
        grep -- "--tasks 256 --elements 262144 " "$tmp/log" | grep -q "iters" && fail "L1 com --iters"
        grep -q -- "--tasks 32 --elements 1048576 --repeat 10 " "$tmp/log" || fail "ruído sem 10 rodadas: $(cat "$tmp/log")"
        grep -q -- "--tasks 4 --elements 16777216 --repeat 5 " "$tmp/log" || fail "L3 errada: $(cat "$tmp/log")"
        grep -q -- "--tasks 256 --elements 262144 --repeat 5 " "$tmp/log" || fail "L1 errada: $(cat "$tmp/log")"
        grep -q "<host>" "$d/info.json" || fail "info.json sem higienização: $(cat "$d/info.json")"
        grep -q "fakehost" "$d/info.json" && fail "o nome da máquina vazou em info.json"
        grep -q -- "- cpu:0: 25.0%" "$d/summary.md" || fail "resumo sem o teto: $(cat "$d/summary.md")"
        grep -q -- "- vulkan:0: 5.0%" "$d/summary.md" || fail "resumo sem o teto de vulkan:0"
        grep -q "maior cv: 0.0300" "$d/summary.md" || fail "resumo sem o ruído"
        grep -q "| L2_local.json | cpu:0 | 1.50 |" "$d/summary.md" || fail "resumo sem o ganho: $(cat "$d/summary.md")"
        grep -q "Nenhuma." "$d/summary.md" || fail "resumo diz que houve falha"
        ;;
    experiment_remote)
        out=$(exp --label r --loads L1 --repeat 2 --noise-repeat 3 --remote 127.0.0.1:1 --key-file chave.key --remote-timeout-ms 800 --gpu-only 2>&1) \
            || fail "experiment com remoto falhou: $out"
        d=$(ls -d "$tmp"/out/r-* | head -n1)
        [ -s "$d/L1_remote.json" ] && [ -s "$d/L1_local.json" ] || fail "faltou L1_local/L1_remote em $d"
        [ "$(grep -c -- "--remote" "$tmp/log")" -eq 3 ] || fail "esperava --remote em info, bench e L1 remota: $(cat "$tmp/log")"
        grep -q -- "^--remote 127.0.0.1:1 --key-file chave.key --remote-timeout-ms 800 info --json" "$tmp/log" || fail "info sem as opções globais antes do comando: $(cat "$tmp/log")"
        grep -q -- "^--remote 127.0.0.1:1 --key-file chave.key --remote-timeout-ms 800 spread --tasks 256 " "$tmp/log" || fail "L1 remota mal montada: $(cat "$tmp/log")"
        grep -- "spread" "$tmp/log" | grep -v -- "--remote" | grep -q -- "--gpu-only" || fail "--gpu-only não chegou ao spread local"
        grep -q -- "--repeat 3 " "$tmp/log" || fail "--noise-repeat não chegou"
        out=$(exp --label g --loads L5 2>&1) || fail "experiment --loads L5 falhou: $out"
        grep -q -- "--tasks 16 --kernel gemm --dim 256 --repeat 5 " "$tmp/log" || fail "L5 mal montada: $(cat "$tmp/log")"
        out=$(exp --label p --loads L1 --policy cost 2>&1) || fail "experiment --policy falhou: $out"
        grep -- "--tasks 256 " "$tmp/log" | grep -q -- "--policy cost" || fail "--policy não chegou à carga: $(cat "$tmp/log")"
        grep -- "--repeat 10 " "$tmp/log" | grep -q -- "--policy" && fail "o ruído (baseline) não deve levar --policy: $(cat "$tmp/log")"
        ;;
    experiment_fail)
        out=$(FAKE_FAIL_L3=1 exp --label f --loads L3,L4 2>&1); rc=$?
        [ $rc -eq 1 ] || fail "esperava sair com 1, saiu com $rc: $out"
        d=$(ls -d "$tmp"/out/f-* | head -n1)
        [ -s "$d/L4_local.json" ] || fail "a falha da L3 interrompeu a L4"
        grep -q "L3_local.json (saída 1)" "$d/summary.md" || fail "falha fora do resumo: $(cat "$d/summary.md")"
        grep -q "L3_local.json rc=1" "$d/commands.log" || fail "commands.log sem o rc=1"
        printf '%s\n' "$out" | grep -q "houve falhas" || fail "não avisou das falhas: $out"
        ;;
    experiment_args)
        for a in "--bogus" "--repeat 0" "--repeat 1001" "--repeat abc" "--noise-repeat 0" "--loads L9" "--loads L1,L9" "--label -x" "--label a/b" \
                 "--policy rapido" "--policy" "--remote h:1" "--key-file k" "--remote-timeout-ms 600" "--remote h:1 --key-file k --remote-timeout-ms 499" "--out"; do
            # shellcheck disable=SC2086
            exp $a >/dev/null 2>&1; [ $? -eq 2 ] || fail "experiment.sh $a deveria sair com 2"
        done
        RODA_EXPERIMENT_TIMEOUT=0 exp >/dev/null 2>&1; [ $? -eq 2 ] || fail "RODA_EXPERIMENT_TIMEOUT=0 aceito"
        RODA_BUILD_DIR="$tmp/nada" sh "$root/tools/experiment.sh" --out "$tmp/out" >/dev/null 2>&1; [ $? -eq 1 ] || fail "sem binário deveria sair com 1"
        [ ! -s "$tmp/log" ] || fail "alguma opção inválida chegou a rodar o binário: $(cat "$tmp/log")"
        ;;
    esac
    ;;
vk_validate)
    layer=0
    for d in /usr/share/vulkan/explicit_layer.d /etc/vulkan/explicit_layer.d /usr/local/share/vulkan/explicit_layer.d; do
        [ -f "$d/VkLayer_khronos_validation.json" ] && layer=1
    done
    if [ $layer -eq 0 ]; then
        # Sem as camadas o script sai com 1 antes de rodar qualquer coisa: confere isso e pula o resto.
        printf '#!/bin/sh\nexit 0\n' > "$tmp/conf"; chmod +x "$tmp/conf"
        sh "$root/tools/vk-validate.sh" "$tmp/conf" >/dev/null 2>&1; [ $? -eq 1 ] || fail "sem as validation layers deveria sair com 1"
        echo "tools vk_validate: camadas ausentes; resto pulado"; exit 77
    fi
    # test_conformance falso que diz "pulado" (77): o script tem de sair com 77, não com 0.
    printf '#!/bin/sh\necho "conformance vulkan: nenhum dispositivo; pulado"\nexit 77\n' > "$tmp/conf"; chmod +x "$tmp/conf"
    out=$(sh "$root/tools/vk-validate.sh" "$tmp/conf" 2>&1); rc=$?
    [ $rc -eq 77 ] || fail "teste pulado deveria fazer o script sair com 77, saiu com $rc: $out"
    printf '%s\n' "$out" | grep -q "nada foi validado" || fail "não disse que nada foi validado: $out"
    # Teste que passa: 0. Teste que passa mas com VUID na saída: 1. Teste que falha: o código dele.
    printf '#!/bin/sh\necho "conformance vulkan: ok"\nexit 0\n' > "$tmp/conf"
    sh "$root/tools/vk-validate.sh" "$tmp/conf" >/dev/null 2>&1 || fail "teste ok deveria sair com 0"
    printf '#!/bin/sh\necho "VUID-vkCmdDispatch-None-02699"\nexit 0\n' > "$tmp/conf"
    sh "$root/tools/vk-validate.sh" "$tmp/conf" >/dev/null 2>&1; [ $? -eq 1 ] || fail "VUID na saída deveria sair com 1"
    printf '#!/bin/sh\nexit 3\n' > "$tmp/conf"
    sh "$root/tools/vk-validate.sh" "$tmp/conf" >/dev/null 2>&1; [ $? -eq 3 ] || fail "falha do teste deveria repassar o código"
    sh "$root/tools/vk-validate.sh" >/dev/null 2>&1; [ $? -eq 2 ] || fail "sem argumento deveria sair com 2"
    ;;
*) fail "caso desconhecido: $case_" ;;
esac
echo "tools $case_: ok"
