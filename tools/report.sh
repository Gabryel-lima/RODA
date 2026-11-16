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
# Uso: tools/report.sh [--label NOME] [--out DIR] [--stdout] [--quick] [--bench-repeat R]
#   --label NOME       nome da máquina no arquivo (padrão "maquina"); ex.: desktop-rx5700
#   --out DIR          pasta de saída (padrão inventory/)
#   --stdout           imprime em vez de gravar
#   --quick            versão rápida (sem testes, bench pequeno)
#   --bench-repeat R   rodadas medidas do bench, 1 a 1000 (padrão 10)
#   -h, --help         esta ajuda
# Variável: RODA_REPORT_TIMEOUT (segundos por etapa, 1 a 3600; padrão 300).
# Saída: 0 relatório gerado (mesmo com etapas falhas dentro); 1 sem binário; 2 uso errado.
set -u
here=$(cd "$(dirname "$0")/.." && pwd)
label=maquina
out_dir=inventory
to_stdout=0
quick=0
repeat=10
build=${RODA_BUILD_DIR:-$here/build}
usage() { awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; }
bad() { echo "report.sh: $1 (veja --help)" >&2; exit 2; }
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) usage; exit 0 ;;
        --label) [ $# -ge 2 ] && [ "${2#-}" = "$2" ] || bad "--label precisa de um nome"; label=$2; shift ;;
        --out) [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || bad "--out precisa de uma pasta"; out_dir=$2; shift ;;
        --stdout) to_stdout=1 ;;
        --quick) quick=1 ;;
        --bench-repeat) [ $# -ge 2 ] || bad "--bench-repeat precisa de um número"
            case $2 in ''|*[!0-9]*) bad "--bench-repeat precisa de um número de 1 a 1000" ;; esac
            [ "$2" -ge 1 ] && [ "$2" -le 1000 ] || bad "--bench-repeat precisa de um número de 1 a 1000"
            repeat=$2; shift ;;
        *) bad "opção desconhecida: $1" ;;
    esac
    shift
done
case $label in ''|-*|*[!A-Za-z0-9._-]*) bad "--label aceita só letras, números, '.', '_' e '-' (sem '-' no começo)" ;; esac
limit=${RODA_REPORT_TIMEOUT:-300}
case $limit in ''|*[!0-9]*) bad "RODA_REPORT_TIMEOUT precisa ser um número de 1 a 3600" ;; esac
[ "$limit" -ge 1 ] && [ "$limit" -le 3600 ] || bad "RODA_REPORT_TIMEOUT precisa ser um número de 1 a 3600"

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

collect() {
    printf '# Relatório RODA — %s\n\n' "$label"
    printf 'Data (UTC): %s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')"
    printf 'Gerado por: tools/report.sh%s (higienizado)\n' "$([ $quick -eq 1 ] && echo ' --quick')"
    printf 'Como usar este arquivo: leia, tire o que for pessoal, e cole no chat ou copie para o pendrive de dados.\n'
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

if [ $to_stdout -eq 1 ]; then
    collect | sh "$here/tools/sanitize.sh"
    exit 0
fi
mkdir -p "$out_dir" || exit 1
file="$out_dir/$(date -u '+%Y%m%d-%H%M%S')-$label-relatorio.md"
collect | sh "$here/tools/sanitize.sh" > "$file"
echo "relatório gravado em $file ($(wc -l < "$file") linhas)"
echo "Revise (nome da máquina, usuário e IPs já foram trocados, mas confira) e copie para fora da sessão."
