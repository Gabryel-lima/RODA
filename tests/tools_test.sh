#!/bin/sh
# tools_test.sh — testes de tools/preflight.sh, tools/bundle.sh, tools/report.sh, tools/reverse.sh, tools/experiment.sh e tools/link.sh.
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
#   link_args          opções e comandos inválidos saem com 2 sem chamar nada; o --help lista os comandos
#   link_no_cable      porta sem sinal: sai 1 com FALTA; o Wi-Fi não conta como porta; duas portas: pede --iface
#   link_no_ip         check sem IP na faixa: sai 1 e IMPRIME o comando (nmcli se ele cuida da porta, senão ip) e o
#                      desfazer, sem mudar nada nem chamar sudo; sem NetworkManager, o apply também não muda nada
#   link_ready         cliente com IP e servidor escutando: sai 0 com o REMOTE certo; servidor parado: sai 1;
#                      chave 644: AVISO; sem chave: FALTA com o make keygen
#   link_apply         apply sem --yes nem terminal recusa; com --yes cria roda-direto certa, ativa e corrige a chave,
#                      sem sudo; troca a conexão existente; NetworkManager recusando: FALTA com o comando; undo
#   link_offer         sem IP do cabo recusa; --dry-run não serve; serve só no IP do cabo, na porta pedida
#   link_serve         baixa, confere as somas, chave 600; info, selftest e só então serve no IP do cabo; selftest
#                      falhando, somas erradas ou sem IP: sai 1 sem emprestar nada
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
        # Com um locale de vírgula decimal (pt_BR), o mawk lia "0.25" como 0 e o teto saía 0,0% calado.
        # Roda nele quando a máquina o tem; senão, no locale de quem chamou (no CI, C: não pega isso).
        lc=$(locale -a 2>/dev/null | grep -im1 '^pt_BR\.utf-\?8$')
        out=$(LC_ALL=${lc:-${LC_ALL:-}} exp --label maq-teste 2>&1) || fail "experiment falhou: $out"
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
link_*)
    # Árvore falsa de /sys/class/net e ip/nmcli/ping/nc/sudo/python3/wget falsos na frente do PATH. Cada falso
    # anota a chamada em $tmp/calls; o sudo falso deixa uma marca: se o script chamar sudo, o teste vê.
    sys=$tmp/sys; bin=$tmp/bin; mkdir -p "$sys" "$bin"
    mkport() { # nome carrier speed [wifi]
        mkdir -p "$sys/$1"; : > "$sys/$1/device"; echo 1 > "$sys/$1/type"
        echo "$2" > "$sys/$1/carrier"; echo "$3" > "$sys/$1/speed"
        [ $# -ge 4 ] && mkdir "$sys/$1/wireless"; true
    }
    mkdir -p "$sys/lo"; echo 772 > "$sys/lo/type"
    mkport wlp1s0 1 -1 wifi
    printf '#!/bin/sh\necho chamou > "%s/sudo-chamado"\nexit 0\n' "$tmp" > "$bin/sudo"
    # ip falso: o conteúdo de $tmp/addr (vazio = sem IPv4) no formato do `ip -4 -o addr`.
    printf '#!/bin/sh\n[ -s "%s/addr" ] && echo "2: enp9s0    inet $(cat %s/addr) brd + scope global enp9s0"\nexit 0\n' "$tmp" "$tmp" > "$bin/ip"
    # nmcli falso: estado da porta em $tmp/nm; conexões em $tmp/conns; "up" põe o IP em $tmp/addr (de $tmp/up-addr).
    cat > "$bin/nmcli" <<FAKE
#!/bin/sh
echo "nmcli \$*" >> "$tmp/calls"
case "\$*" in
    *"device status"*) cat "$tmp/nm" 2>/dev/null ;;
    *"connection show"*) cat "$tmp/conns" 2>/dev/null ;;
    "connection add"*) [ -e "$tmp/nm-refuses" ] && exit 4; echo roda-direto >> "$tmp/conns" ;;
    "connection up"*) cp "$tmp/up-addr" "$tmp/addr" ;;
    "connection delete"*) : > "$tmp/conns" ;;
esac
exit 0
FAKE
    printf '#!/bin/sh\nexit 0\n' > "$bin/ping"
    printf '#!/bin/sh\n[ -e "%s/listening" ]\n' "$tmp" > "$bin/nc"
    printf '#!/bin/sh\necho "python3 $*" >> "%s/calls"\nexit 0\n' "$tmp" > "$bin/python3"
    # wget falso: copia de $tmp/site/<arquivo> (wget -q -O destino URL).
    printf '#!/bin/sh\nf=${4##*/}\n[ -f "%s/site/$f" ] && cp "%s/site/$f" "$3"\n' "$tmp" "$tmp" > "$bin/wget"
    # roda falso: anota o comando; selftest falha se existir $tmp/selftest-fails.
    printf '#!/bin/sh\necho "roda $*" >> "%s/calls"\n[ "$1" = selftest ] && [ -e "%s/selftest-fails" ] && exit 1\nexit 0\n' "$tmp" "$tmp" > "$bin/roda"
    chmod +x "$bin"/*
    echo segredo > "$tmp/k.key"; chmod 600 "$tmp/k.key"
    : > "$tmp/calls"
    run() { RODA_LINK_SYSFS=$sys PATH="$bin:$PATH" sh "$root/tools/link.sh" --key "$tmp/k.key" "$@" 2>&1 </dev/null; }
    calls() { cat "$tmp/calls"; }
    case $case_ in
    link_args)
        for a in "--role x" "--role" "--net 1.2" "--net 256.1.1" "--net 01.2.3" "--peer 1.2.3" "--peer a.b.c.d" \
                 "--port 0" "--port 65536" "--port 7a" "--iface a/b" "--iface abcdefghijklmnop" "--key" "--bogus" \
                 "check apply" "talvez" "--http-port 0" "--minutes 0" "--minutes 121" "--wait 601" \
                 "--fetch ftp://x" "--fetch http://a;rm" "serve --role client"; do
            run $a >/dev/null; rc=$?
            [ $rc -eq 2 ] || fail "'$a' deveria sair com 2, saiu com $rc"
        done
        [ ! -s "$tmp/calls" ] || fail "opção inválida chegou a chamar algo: $(calls)"
        out=$(run --help)
        for w in check apply undo offer serve share-internet --fetch D-019; do
            printf '%s\n' "$out" | grep -q -- "$w" || fail "--help sem '$w'"
        done
        ;;
    link_no_cable)
        mkport enp9s0 0 -1
        out=$(run); rc=$?
        [ $rc -eq 1 ] || fail "sem sinal deveria sair com 1, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "FALTA  sem sinal no cabo em enp9s0" || fail "não acusou o cabo: $out"
        printf '%s\n' "$out" | grep -q "wlp1s0" && fail "tomou o Wi-Fi por porta de cabo: $out"
        mkport enp8s0 0 -1
        out=$(run); rc=$?
        [ $rc -eq 1 ] || fail "duas portas sem sinal deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "escolha uma com --iface" || fail "não pediu --iface: $out"
        echo 1 > "$sys/enp9s0/carrier"
        out=$(run)
        printf '%s\n' "$out" | grep -q "OK     enp9s0 (a única com cabo" || fail "não escolheu a porta com cabo: $out"
        ;;
    link_no_ip)
        mkport enp9s0 1 1000
        echo "169.254.10.20/16" > "$tmp/addr"
        echo "enp9s0:unmanaged" > "$tmp/nm"
        out=$(run --role server); rc=$?
        [ $rc -eq 1 ] || fail "sem IP na faixa deveria sair com 1, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "sudo ip addr add 192.168.50.1/24 dev enp9s0" || fail "sem o comando do ip: $out"
        printf '%s\n' "$out" | grep -q "desfazer: sudo ip addr del 192.168.50.1/24 dev enp9s0" || fail "sem o desfazer: $out"
        printf '%s\n' "$out" | grep -q "169.254.10.20" || fail "não mostrou o IP automático que a porta tem: $out"
        # Sem NetworkManager na porta, o apply não muda nada (D-019).
        out=$(run apply --yes --role server)
        calls | grep -q "connection add" && fail "apply sem NetworkManager criou conexão: $(calls)"
        echo "enp9s0:connecting (getting IP configuration)" > "$tmp/nm"
        out=$(run --net 10.9.8); rc=$?
        [ $rc -eq 1 ] || fail "cliente sem IP deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "ipv4.method manual ipv4.addresses 10.9.8.2/24" || fail "sem o nmcli com o IP do cliente: $out"
        printf '%s\n' "$out" | grep -q "desfazer: sudo nmcli connection delete roda-direto" || fail "sem o desfazer do nmcli: $out"
        out=$(run --share-internet)
        printf '%s\n' "$out" | grep -q "ipv4.method shared ipv4.addresses 192.168.50.2/24" || fail "sem o modo shared: $out"
        calls | grep -q "connection add" && fail "o check mudou o sistema: $(calls)"
        [ ! -e "$tmp/sudo-chamado" ] || fail "o script chamou sudo"
        ;;
    link_ready)
        mkport enp9s0 1 1000
        echo "192.168.50.2/24" > "$tmp/addr"
        : > "$tmp/listening"
        out=$(run); rc=$?
        [ $rc -eq 0 ] || fail "tudo pronto deveria sair com 0, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "make selftest REMOTE=192.168.50.1:7700" || fail "sem o próximo comando: $out"
        out=$(run --peer 192.168.50.77 --port 7801)
        printf '%s\n' "$out" | grep -q "REMOTE=192.168.50.77:7801" || fail "--peer/--port ignorados: $out"
        rm "$tmp/listening"
        out=$(run); rc=$?
        [ $rc -eq 1 ] || fail "servidor sem escutar deveria sair com 1, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "nada escuta em 192.168.50.1:7700" || fail "não acusou o servidor parado: $out"
        echo "192.168.50.1/24" > "$tmp/addr"
        out=$(run --role server); rc=$?
        [ $rc -eq 0 ] || fail "servidor pronto deveria sair com 0: $out"
        printf '%s\n' "$out" | grep -q "link.sh serve" || fail "servidor sem o próximo passo: $out"
        chmod 644 "$tmp/k.key"
        out=$(run --role server)
        printf '%s\n' "$out" | grep -q "AVISO  existe, mas com permissão 644" || fail "não avisou da permissão: $out"
        rm "$tmp/k.key"
        out=$(run --role server); rc=$?
        [ $rc -eq 1 ] || fail "sem chave deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "make keygen" || fail "sem chave não disse o make keygen: $out"
        ;;
    link_apply)
        mkport enp9s0 1 1000
        echo "enp9s0:connecting (getting IP configuration)" > "$tmp/nm"
        echo "192.168.50.1/24" > "$tmp/up-addr"
        chmod 644 "$tmp/k.key"
        # Sem --yes e sem terminal: recusa e não muda nada.
        out=$(run apply --share-internet); rc=$?
        [ $rc -eq 1 ] || fail "apply sem --yes nem terminal deveria sair com 1: $out"
        calls | grep -q "connection add" && fail "apply sem --yes mudou o sistema: $(calls)"
        # Com --yes: cria a conexão certa (shared, autoconnect no), ativa, o IP chega, a chave vira 600.
        out=$(run apply --yes --share-internet --role server); rc=$?
        [ $rc -eq 0 ] || fail "apply --yes deveria sair com 0, saiu com $rc: $out"
        calls | grep -q "connection add type ethernet ifname enp9s0 con-name roda-direto autoconnect no ipv4.method shared ipv4.addresses 192.168.50.1/24" ||
            fail "conexão errada: $(calls)"
        calls | grep -q "connection up roda-direto" || fail "não ativou: $(calls)"
        [ "$(stat -c %a "$tmp/k.key")" = 600 ] || fail "não corrigiu a permissão da chave"
        [ ! -e "$tmp/sudo-chamado" ] || fail "o apply chamou sudo"
        # De novo, com a conexão já existindo: apaga a antiga antes de criar (não duplica).
        : > "$tmp/addr"; : > "$tmp/calls"
        run apply --yes >/dev/null
        calls | grep -q "connection delete roda-direto" || fail "não trocou a conexão existente: $(calls)"
        # NetworkManager recusa (polkit): FALTA com o comando com sudo, sem rodá-lo.
        : > "$tmp/addr"; : > "$tmp/conns"; : > "$tmp/nm-refuses"
        out=$(run apply --yes); rc=$?
        [ $rc -eq 1 ] || fail "NetworkManager recusando deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "sudo nmcli connection add" || fail "não imprimiu o comando: $out"
        [ ! -e "$tmp/sudo-chamado" ] || fail "chamou sudo quando o NetworkManager recusou"
        # undo apaga só a roda-direto; sem ela, não faz nada e sai 0.
        rm "$tmp/nm-refuses"; echo roda-direto > "$tmp/conns"; : > "$tmp/calls"
        run undo >/dev/null || fail "undo falhou"
        calls | grep -qx "nmcli connection delete roda-direto" || fail "undo não apagou: $(calls)"
        : > "$tmp/calls"
        run undo >/dev/null || fail "undo sem conexão deveria sair com 0"
        calls | grep -q "delete" && fail "undo apagou sem a conexão existir: $(calls)"
        ;;
    link_offer)
        # Sem IP na faixa: recusa (nunca serve no Wi-Fi).
        out=$(run offer --roda "$bin/roda"); rc=$?
        [ $rc -eq 1 ] || fail "offer sem IP do cabo deveria sair com 1: $out"
        calls | grep -q python3 && fail "serviu sem IP do cabo: $(calls)"
        echo "192.168.50.2/24" > "$tmp/addr"
        out=$(run offer --dry-run --roda "$bin/roda"); rc=$?
        [ $rc -eq 0 ] || fail "offer --dry-run deveria sair com 0: $out"
        printf '%s\n' "$out" | grep -q "wget -q http://192.168.50.2:8000/link.sh && sh link.sh serve --fetch http://192.168.50.2:8000" ||
            fail "sem o comando do outro lado: $out"
        calls | grep -q python3 && fail "--dry-run serviu: $(calls)"
        out=$(run offer --roda "$bin/roda" --http-port 8123 --minutes 1); rc=$?
        [ $rc -eq 0 ] || fail "offer deveria sair com 0: $out"
        calls | grep -q "python3 -m http.server 8123 --bind 192.168.50.2 --directory " || fail "não serviu só no IP do cabo: $(calls)"
        ;;
    link_serve)
        # O "site" do offer: roda, chave, link.sh e as somas.
        mkdir "$tmp/site" "$tmp/desk"
        cp "$bin/roda" "$tmp/site/roda"; cp "$tmp/k.key" "$tmp/site/roda.key"; cp "$root/tools/link.sh" "$tmp/site/link.sh"
        chmod 644 "$tmp/site/roda.key"   # como chega pelo HTTP: o serve tem de pôr em 600
        (cd "$tmp/site" && sha256sum roda roda.key link.sh > SHA256SUMS)
        echo "192.168.50.37/24" > "$tmp/addr"
        srv() { (cd "$tmp/desk" && RODA_LINK_SYSFS=$sys PATH="$bin:$PATH" sh "$root/tools/link.sh" serve --wait 0 "$@" 2>&1 </dev/null); }
        out=$(srv --fetch http://192.168.50.2:8000); rc=$?
        [ $rc -eq 0 ] || fail "serve deveria sair com 0 (o serve falso sai 0), saiu com $rc: $out"
        [ "$(stat -c %a "$tmp/desk/roda.key")" = 600 ] || fail "a chave baixada não ficou 600"
        [ -x "$tmp/desk/roda" ] || fail "o binário baixado não ficou executável"
        # Ordem: info, selftest e só então serve, no IP do cabo.
        [ "$(calls | sed -n 's/^roda \([a-z]*\).*/\1/p' | tr '\n' ' ')" = "info selftest serve " ] || fail "ordem errada: $(calls)"
        calls | grep -q "roda serve --listen 192.168.50.37:7700 --key-file roda.key" || fail "serve com endereço errado: $(calls)"
        # selftest falhando: nada de serve.
        : > "$tmp/calls"; : > "$tmp/selftest-fails"
        # Daqui em diante sem --fetch: o binário é o falso já baixado (senão cairia no build/roda de verdade).
        out=$(srv --roda ./roda); rc=$?
        [ $rc -eq 1 ] || fail "selftest falhando deveria sair com 1: $out"
        calls | grep -q "roda serve" && fail "emprestou um dispositivo que falhou no selftest: $(calls)"
        rm "$tmp/selftest-fails"; : > "$tmp/calls"
        srv --roda ./roda --check-only >/dev/null || fail "--check-only falhou"
        calls | grep -q "roda serve" && fail "--check-only chamou serve"
        # Arquivo corrompido no caminho: as somas pegam, nada roda.
        echo lixo >> "$tmp/site/roda"; rm -f "$tmp/desk/roda"; : > "$tmp/calls"
        out=$(srv --fetch http://192.168.50.2:8000); rc=$?
        [ $rc -eq 1 ] || fail "somas erradas deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "as somas não conferem" || fail "não acusou as somas: $out"
        [ ! -s "$tmp/calls" ] || fail "rodou o binário corrompido: $(calls)"
        # Sem IP na faixa: espera --wait e desiste sem rodar nada.
        : > "$tmp/addr"; cp "$bin/roda" "$tmp/desk/roda"; : > "$tmp/calls"
        out=$(srv --roda ./roda); rc=$?
        [ $rc -eq 1 ] || fail "sem IP deveria sair com 1: $out"
        [ ! -s "$tmp/calls" ] || fail "rodou algo sem IP do cabo: $(calls)"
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
