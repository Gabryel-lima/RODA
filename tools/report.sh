#!/bin/sh
# report.sh — junta num ÚNICO arquivo o que o plano pede para registrar de uma máquina (Fases 0 e 1):
# verificação de pré-requisitos, inventário, versão do código, testes, selftest e bench. Foi feito
# para a sessão do pendrive: rode, copie UM arquivo para fora (ou cole o conteúdo) e pronto.
#
# Exige o binário já compilado (build/roda); o alvo `make report` compila antes. Passa tudo pelo
# tools/sanitize.sh (tira nome da máquina, usuário, MAC, IP, UUID e serial). Revise antes de publicar.
# Garantias: só leitura; sem sudo; cada etapa tem prazo (RODA_REPORT_TIMEOUT s) para não travar numa
# GPU em mau estado; uma etapa que falha não interrompe as outras (o relatório mostra a falha).
#
# Etapas: preflight, inventário, `roda --version`, `roda info`, testes (ctest), `roda selftest`,
# `roda bench`. Com --quick: pula os testes e usa tamanhos pequenos (segundos, para conferir que
# funciona; os números do bench não valem como medida).
#
# Ficha (D-062): antes das seções vai um resumo, derivado só do texto delas (nenhuma coleta nova): código (e se
# estava com alterações não commitadas), sistema, dispositivos (GPU de verdade ou por software), saída de cada
# etapa, testes, selftest, bench e a lista "Não testado ou com limite". As seções seguem inteiras: são a evidência.
#
# Uso: tools/report.sh [--label NOME] [--out DIR] [--stdout] [--quick] [--bench-repeat R]
#      tools/report.sh --ficha-from ARQUIVO
#   --label NOME       nome da máquina no arquivo (padrão "maquina"); ex.: desktop-rx5700
#   --out DIR          pasta de saída (padrão inventory/)
#   --stdout           imprime em vez de gravar
#   --quick            versão rápida (sem testes, bench pequeno)
#   --bench-repeat R   rodadas medidas do bench, 1 a 1000 (padrão 10)
#   --ficha-from ARQ   imprime só a ficha de um relatório que já existe (sem binário e sem rodar nada); não combina
#                      com as opções acima. Sai 1 se o arquivo não existe ou não parece um relatório do report.sh
#   -h, --help         esta ajuda
# Variável: RODA_REPORT_TIMEOUT (segundos por etapa, 1 a 3600; padrão 300).
# Saída: 0 relatório gerado (mesmo com etapas falhas dentro); 1 sem binário (ou, com --ficha-from, arquivo ruim); 2 uso errado.
set -u
here=$(cd "$(dirname "$0")/.." && pwd)
label=maquina
out_dir=inventory
to_stdout=0
quick=0
repeat=10
ficha_from=
others=0
build=${RODA_BUILD_DIR:-$here/build}
usage() { awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; }
bad() { echo "report.sh: $1 (veja --help)" >&2; exit 2; }
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) usage; exit 0 ;;
        --label) [ $# -ge 2 ] && [ "${2#-}" = "$2" ] || bad "--label precisa de um nome"; label=$2; others=1; shift ;;
        --out) [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || bad "--out precisa de uma pasta"; out_dir=$2; others=1; shift ;;
        --stdout) to_stdout=1 ;;
        --quick) quick=1; others=1 ;;
        --ficha-from) [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || bad "--ficha-from precisa do caminho de um relatório"; ficha_from=$2; shift ;;
        --bench-repeat) [ $# -ge 2 ] || bad "--bench-repeat precisa de um número"; others=1
            case $2 in ''|*[!0-9]*) bad "--bench-repeat precisa de um número de 1 a 1000" ;; esac
            [ "$2" -ge 1 ] && [ "$2" -le 1000 ] || bad "--bench-repeat precisa de um número de 1 a 1000"
            repeat=$2; shift ;;
        *) bad "opção desconhecida: $1" ;;
    esac
    shift
done
[ -z "$ficha_from" ] || [ $others -eq 0 ] || bad "--ficha-from não combina com --label, --out, --quick nem --bench-repeat"
case $label in ''|-*|*[!A-Za-z0-9._-]*) bad "--label aceita só letras, números, '.', '_' e '-' (sem '-' no começo)" ;; esac
limit=${RODA_REPORT_TIMEOUT:-300}
case $limit in ''|*[!0-9]*) bad "RODA_REPORT_TIMEOUT precisa ser um número de 1 a 3600" ;; esac
[ "$limit" -ge 1 ] && [ "$limit" -le 3600 ] || bad "RODA_REPORT_TIMEOUT precisa ser um número de 1 a 3600"

# ficha <relatório>: o resumo (D-062), só a partir do texto das seções. Sai 3 se não achou nenhuma etapa (não é um relatório).
ficha_awk=$(cat <<'AWK'
function trim(s) { sub(/^[ \t]+/, "", s); sub(/[ \t]+$/, "", s); return s }
function after(s, key,   p) { p = index(s, key); return p ? substr(s, p + length(key)) : "" }
function top(s) { return s ~ /^(Pré-requisitos|Versão|Backends e dispositivos|roda selftest|Testes|roda bench)/ }
function short(s,   p) { p = index(s, " ("); return p ? substr(s, 1, p - 1) : s }
function join(a, n, sep,   i, r) { r = ""; for (i = 1; i <= n; i++) r = r (i > 1 ? sep : "") a[i]; return r }
BEGIN { sec = "" }
/^## / { sec = substr($0, 4); next }
/^\[saída: [0-9]+\]$/ {
    v = $0; gsub(/[^0-9]/, "", v)
    if (top(sec)) { steps[++nsteps] = sec; src[nsteps] = v }
    else if (sec != "Inventário da máquina") { invtotal++; if (v != "0") invfail++ }
    next
}
/^\(prazo de [0-9]+s estourado\)$/ { if (top(sec)) timedout[sec] = 1; next }
sec == "Versão" && /^roda / && code == "" { code = $0; next }
sec == "Pré-requisitos" {
    if ($0 ~ /^  OK /) { if (os == "") os = trim(substr($0, 5)) }
    else if ($0 ~ /^  AVISO /) warn[++nwarn] = trim(substr($0, 9))
    next
}
sec == "Backends e dispositivos" {
    if ($0 ~ /^Backends:/) { mode = "b"; next }
    if ($0 ~ /^Devices:/) { mode = "d"; next }
    if (mode == "b" && $0 ~ /^  [a-z0-9_]+ +(available|unavailable|not_built)/) {
        split($0, f, " ")
        if (f[2] != "available") { rest = trim(after($0, f[2])); backend_bad[++nback] = f[1] " " f[2] (rest != "" ? " (" rest ")" : "") }
        next
    }
    if (mode == "d") {
        if ($0 ~ /^  [^ ]/) {
            split($0, f, " "); id = f[1]; dev[++ndev] = id
            name[id] = trim(substr($0, index($0, id) + length(id)))
            cur = id; next
        }
        if (cur != "" && index($0, "type=")) {
            if (!(cur in ty)) { t = after($0, "type="); sub(/[^a-z_].*$/, "", t); ty[cur] = t }
            if (index($0, "(software)")) soft[cur] = 1
        }
        if (cur != "" && index($0, "driver=") && !(cur in drv)) { d = after($0, "driver="); p = index(d, "  "); if (p) d = substr(d, 1, p - 1); drv[cur] = trim(d) }
    }
    next
}
sec ~ /^Testes/ {
    if ($0 ~ /\(pulados por --quick\)/) tq = 1
    else if ($0 ~ /\(ctest não instalado\)/) tn = 1
    else if ($0 ~ /tests passed, [0-9]+ tests failed out of [0-9]+/) { x = $0; gsub(/[^0-9]+/, " ", x); split(trim(x), g, " "); tpct = g[1]; tfail = g[2]; ttot = g[3]; tseen = 1 }
    if ($0 ~ /\*\*\*Skipped/) tskip++
    if ($0 ~ /\*\*\*(Failed|Timeout|Exception)/) { tbad++ }
    next
}
sec == "roda selftest" { if ($0 ~ /^  (PASS|FAIL) /) { split($0, f, " "); stat[f[2]] = f[1]; sid[++ns] = f[2] }; next }
sec ~ /^roda bench/ {
    if ($0 ~ /^bench .*repeat=/) { r = after($0, "repeat="); sub(/[^0-9].*$/, "", r); brep = r }
    if ($0 ~ /^  check: PASS/) bpass++
    if ($0 ~ /^  check: FAIL/) bfail++
    if (index($0, "+-") && match($0, /\([0-9]+%\)/)) { c = substr($0, RSTART + 1, RLENGTH - 3) + 0; if (c > cvmax) cvmax = c }
    next
}
END {
    if (nsteps == 0) { print "FALTA etapas: isto não parece um relatório do report.sh (nenhuma seção com '[saída: N]')" > "/dev/stderr"; exit 3 }
    printf "## Ficha (resumo; o resto deste arquivo é a evidência)\n\n"
    printf "- **Código:** %s%s\n", (code != "" ? code : "versão não encontrada"), (code ~ /-dirty/ ? " **COM alterações não commitadas: o commit não reproduz este código**" : "")
    printf "- **Sistema:** %s\n", (os != "" ? os : "não encontrado no preflight")
    printf "- **Dispositivos (%d):**\n", ndev
    for (i = 1; i <= ndev; i++) {
        id = dev[i]; t = ty[id]
        if (soft[id]) kind = "GPU POR SOFTWARE (a CPU emulando)"
        else if (t == "cpu") kind = "CPU"
        else if (t == "discrete_gpu" || t == "integrated_gpu" || t == "virtual_gpu") { kind = "GPU de verdade (" t ")"; nreal++; real[nreal] = id }
        else kind = "tipo " (t != "" ? t : "desconhecido")
        printf "  - %s: %s: %s%s\n", id, name[id], kind, (drv[id] != "" ? "; driver " drv[id] : "")
    }
    nbadstep = 0
    for (i = 1; i <= nsteps; i++) if (src[i] != "0" || (steps[i] in timedout)) badstep[++nbadstep] = short(steps[i]) " (saída " src[i] ((steps[i] in timedout) ? ", prazo estourado" : "") ")"
    if (nbadstep == 0) printf "- **Etapas:** as %d saíram com 0\n", nsteps
    else printf "- **Etapas:** %d de %d com falha: %s\n", nbadstep, nsteps, join(badstep, nbadstep, "; ")
    if (invfail > 0) printf "- **Inventário:** %d de %d comando(s) sem saída 0 (normal quando faltam ferramentas como lspci)\n", invfail, invtotal
    if (tq) printf "- **Testes:** não rodaram (--quick)\n"
    else if (tn) printf "- **Testes:** não rodaram (ctest não instalado)\n"
    else if (tseen) {
        printf "- **Testes:** %s%% passaram (%d de %d)", tpct, ttot - tfail, ttot
        if (tfail > 0) printf "; **%d teste(s) com FALHA: veja a seção Testes antes de qualquer outra coisa**", tfail
        if (tskip > 0) printf "; %d pulado(s)", tskip
        printf "\n"
    } else printf "- **Testes:** sem o resumo do ctest na seção (não dá para dizer)\n"
    npass = 0; nfailst = 0
    for (i = 1; i <= ns; i++) { if (stat[sid[i]] == "PASS") { npass++; passid[sid[i]] = 1 } else failst[++nfailst] = sid[i] }
    if (ns == 0) printf "- **Selftest:** sem PASS nem FAIL na seção\n"
    else if (nfailst == 0) printf "- **Selftest:** PASS em %d dispositivo(s)\n", npass
    else printf "- **Selftest:** PASS em %d, **FAIL em %d: %s**\n", npass, nfailst, join(failst, nfailst, ", ")
    if (brep != "" || bpass + bfail > 0) {
        printf "- **Bench:** %s rodada(s) por fase; conferência PASS em %d e FAIL em %d; maior cv entre as fases: %d%% (mediana, desvio e cv de cada fase na seção)\n", (brep != "" ? brep : "?"), bpass, bfail, cvmax
    } else printf "- **Bench:** sem resultado na seção\n"
    printf "- **Não testado ou com limite (leia antes de concluir qualquer coisa):**\n"
    if (nreal == 0) printf "  - Nenhuma GPU de verdade foi exercitada: só CPU e, se houver, GPU por software (llvmpipe/lavapipe, que não é RADV nem NVIDIA). Nada aqui vale para uma placa.\n"
    for (i = 1; i <= nreal; i++) if (!(real[i] in passid)) printf "  - GPU de verdade sem PASS no selftest: %s\n", real[i]
    if (tskip > 0) printf "  - %d teste(s) pulado(s) por falta de hardware ou ferramenta: pulado não é passou.\n", tskip
    if (tq) printf "  - Teste completo e bench completo pulados (--quick): os números do bench NÃO valem como medida.\n"
    if (tn) printf "  - O ctest não está instalado: os testes não rodaram.\n"
    for (i = 1; i <= nback; i++) printf "  - Backend sem uso: %s\n", backend_bad[i]
    if (nwarn > 0) { m = nwarn > 5 ? 5 : nwarn; printf "  - Preflight com %d aviso(s): %s%s\n", nwarn, join(warn, m, "; "), (nwarn > 5 ? "; ..." : "") }
    printf "  - Pela rede: este relatório nunca usa --remote; nada foi medido pela rede nem em outra máquina.\n"
    exit 0
}
AWK
)
ficha() { awk "$ficha_awk" "$1"; }

if [ -n "$ficha_from" ]; then
    [ -r "$ficha_from" ] || { echo "FALTA  $ficha_from: antes, gere o relatório (make report) ou passe o caminho de um que já exista (a ficha é lida dele)" >&2; exit 1; }
    ficha "$ficha_from" || exit 1
    exit 0
fi

roda=$build/roda
[ -x "$roda" ] || { echo "FALTA  $roda: antes, make (o relatório roda o binário, que ainda não foi compilado; 'make report' já compila antes)" >&2; exit 1; }

# step <título> <comando...>: seção com o comando, a saída (até o prazo) e o código de saída.
step() {
    title=$1; shift
    printf '\n## %s\n\n$ %s\n' "$title" "$*"
    if command -v timeout >/dev/null 2>&1; then timeout "$limit" "$@" 2>&1; else "$@" 2>&1; fi
    rc=$?
    [ $rc -eq 124 ] && printf '(prazo de %ss estourado)\n' "$limit"
    printf '[saída: %s]\n' "$rc"
}

# O corpo do relatório (as seções); a ficha é derivada dele.
collect_body() {
    step "Pré-requisitos" sh "$here/tools/preflight.sh"
    step "Versão" "$roda" --version
    step "Backends e dispositivos" "$roda" info
    # O inventário sai bruto aqui: a higienização acontece uma vez, no fim, em tudo.
    printf '\n## Inventário da máquina\n\n'
    RODA_INVENTORY_TIMEOUT=$([ "$limit" -lt 60 ] && echo "$limit" || echo 60) sh "$here/tools/inventory.sh" --raw --stdout --label "$label" 2>&1 | sed '1,/^## Sistema operacional/{/^## Sistema operacional/!d}'
    if [ $quick -eq 1 ]; then
        printf '\n## Testes\n\n(pulados por --quick)\n'
        step "roda selftest" "$roda" selftest --elements 10000
        step "roda bench" "$roda" bench --elements 100000 --repeat 3 --warmup 1
    else
        if command -v ctest >/dev/null 2>&1; then
            step "Testes (ctest; 'Skipped' = hardware ausente, não é erro)" ctest --test-dir "$build" --output-on-failure
        else
            printf '\n## Testes\n\n(ctest não instalado)\n'
        fi
        step "roda selftest" "$roda" selftest
        step "roda bench (cada fase com mediana, desvio e coeficiente de variação)" "$roda" bench --repeat "$repeat"
    fi
}

collect() {
    printf '# Relatório RODA — %s\n\n' "$label"
    printf 'Data (UTC): %s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')"
    printf 'Gerado por: tools/report.sh%s (higienizado)\n' "$([ $quick -eq 1 ] && echo ' --quick')"
    printf 'Como usar este arquivo: leia, tire o que for pessoal, e cole no chat ou copie para o pendrive de dados.\n\n'
    body=$(mktemp) || exit 1
    collect_body > "$body"
    ficha "$body"
    cat "$body"
    rm -f "$body"
}

if [ $to_stdout -eq 1 ]; then
    collect | sh "$here/tools/sanitize.sh"
    exit 0
fi
mkdir -p "$out_dir" || exit 1
file="$out_dir/$(date -u '+%Y%m%d-%H%M%S')-$label-relatorio.md"
collect | sh "$here/tools/sanitize.sh" > "$file"
echo "relatório gravado em $file ($(wc -l < "$file") linhas)"
echo "Revise (nome da máquina, usuário e IPs já foram trocados, mas confira) e copie para fora da sessão."
