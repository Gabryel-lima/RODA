#!/bin/sh
# experiment.sh — roda, numa só chamada, a etapa 0 e a matriz de cargas do plano de experimento de
# D-011 e guarda tudo numa pasta, para você só conectar as máquinas e executar. Não decide nada:
# registra números; quem lê é você, com os critérios de D-011 (10%/20% são palpite, não resultado).
#
# O que roda (com o binário build/roda; o alvo `make experiment` compila antes):
#   info.json            `roda info --json`: o que existe nesta máquina (e na remota, se houver).
#   bench.json           `roda bench --json`: cópia e computação por dispositivo e o TETO de
#                        sobreposição (etapa 0.3: se for < 10%, B1 a B3 de D-011 não entram).
#   noise_L2_local.json  `spread` da carga L2 com --noise-repeat rodadas: o RUÍDO (etapa 0.2), o
#                        piso abaixo do qual nenhuma diferença conta como ganho.
#   L1..L4_local.json    `spread --json` de cada carga com os dispositivos desta máquina.
#   L1..L4_remote.json   o mesmo com os dispositivos de um `roda serve` (só com --remote).
#   summary.md           comandos, ambiente, resumo (melhor dispositivo, ganho, ruído, teto) e falhas.
#   commands.log         cada comando, o código de saída e a duração, em segundos.
# Cargas (D-011): L1 256 tarefas de 262144 floats; L2 32 de 1048576 (o padrão do spread); L3 4 de
# 16777216; L4 32 de 1048576 com 32 passadas do saxpy por tarefa (mais cálculo por byte movido).
# L5 (só com --loads L5; D-015): 16 tarefas de GEMM 256x256x256, limitada por cálculo de verdade. Um
# dispositivo que não anuncia o gemm é pulado pelo spread (campo "skipped" do JSON) e fica fora do conjunto.
# O `spread` já mede cada dispositivo sozinho e todos juntos.
#
# Garantias: só leitura do sistema; sem sudo; tudo passa por tools/sanitize.sh antes de ser gravado
# (revise antes de publicar); cada execução tem prazo (RODA_EXPERIMENT_TIMEOUT s); uma execução que
# falha NÃO interrompe as outras (fica no summary.md e o código de saída é 1). Escreve só em --out.
#
# Uso: tools/experiment.sh [--label NOME] [--out DIR] [--repeat R] [--noise-repeat N] [--loads LISTA]
#                          [--gpu-only] [--policy pull|cost|hedge] [--remote HOST:PORTA --key-file ARQ [--remote-timeout-ms MS]]
#                          [--dry-run]
#   --label NOME          nome da máquina (padrão "maquina"); ex.: desktop-rx5700
#   --out DIR             pasta base (padrão experiments/); cria DIR/NOME-AAAAMMDDTHHMMSSZ/
#   --repeat R            rodadas de cada carga, 1 a 1000 (padrão 5)
#   --noise-repeat N      rodadas da medida de ruído, 1 a 1000 (padrão 10)
#   --loads LISTA         cargas a rodar, separadas por vírgula (L1 a L5; padrão L1,L2,L3,L4)
#   --policy P            política da fila nas cargas L1..L4: pull (padrão), cost (D-014) ou hedge (D-029); o ruído usa sempre pull
#   --gpu-only            exclui cpu:0 e drivers por software (o que vale para medir GPU)
#   --remote H:P          também mede com os dispositivos de um `roda serve` (precisa de --key-file)
#   --key-file ARQ        chave compartilhada (de `roda keygen`)
#   --remote-timeout-ms   prazo de cada pedido à máquina remota, 500 a 600000 (padrão do roda: 30000)
#   --dry-run             só imprime o plano; não roda nada nem cria pasta
#   -h, --help            esta ajuda
# Variáveis: RODA_BUILD_DIR (pasta do binário, padrão build/); RODA_EXPERIMENT_TIMEOUT (segundos por
# execução, 1 a 7200; padrão 900).
# Saída: 0 tudo rodou; 1 sem binário ou alguma execução falhou; 2 uso errado.
# Ferramentas: sh POSIX, sed, grep, date, mkdir; timeout se existir.
set -u
here=$(cd "$(dirname "$0")/.." && pwd)
label=maquina
out_base=experiments
repeat=5
noise_repeat=10
loads=L1,L2,L3,L4
gpu_only=0
policy=
remote=
key_file=
remote_timeout=
dry=0
build=${RODA_BUILD_DIR:-$here/build}
usage() { awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; }
bad() { echo "experiment.sh: $1 (veja --help)" >&2; exit 2; }
# num_arg <opção> <valor> <min> <max>: confere um inteiro na faixa.
num_arg() {
    case $2 in ''|*[!0-9]*) bad "$1 precisa de um número de $3 a $4" ;; esac
    [ "$2" -ge "$3" ] && [ "$2" -le "$4" ] || bad "$1 precisa de um número de $3 a $4"
}
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) usage; exit 0 ;;
        --label) [ $# -ge 2 ] && [ "${2#-}" = "$2" ] || bad "--label precisa de um nome"; label=$2; shift ;;
        --out) [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || bad "--out precisa de uma pasta"; out_base=$2; shift ;;
        --repeat) [ $# -ge 2 ] || bad "--repeat precisa de um número"; num_arg --repeat "$2" 1 1000; repeat=$2; shift ;;
        --noise-repeat) [ $# -ge 2 ] || bad "--noise-repeat precisa de um número"; num_arg --noise-repeat "$2" 1 1000; noise_repeat=$2; shift ;;
        --loads) [ $# -ge 2 ] || bad "--loads precisa de uma lista"; loads=$2; shift ;;
        --policy) [ $# -ge 2 ] || bad "--policy precisa de pull, cost ou hedge"
            case $2 in pull|cost|hedge) policy=$2 ;; *) bad "--policy precisa de pull, cost ou hedge" ;; esac
            shift ;;
        --gpu-only) gpu_only=1 ;;
        --remote) [ $# -ge 2 ] && [ "${2#-}" = "$2" ] || bad "--remote precisa de HOST:PORTA"; remote=$2; shift ;;
        --key-file) [ $# -ge 2 ] && [ "${2#-}" = "$2" ] || bad "--key-file precisa de um arquivo"; key_file=$2; shift ;;
        --remote-timeout-ms) [ $# -ge 2 ] || bad "--remote-timeout-ms precisa de um número"; num_arg --remote-timeout-ms "$2" 500 600000; remote_timeout=$2; shift ;;
        --dry-run) dry=1 ;;
        *) bad "opção desconhecida: $1" ;;
    esac
    shift
done
case $label in ''|-*|*[!A-Za-z0-9._-]*) bad "--label aceita só letras, números, '.', '_' e '-' (sem '-' no começo)" ;; esac
[ -n "$remote" ] && [ -z "$key_file" ] && bad "--remote precisa de --key-file"
[ -z "$remote" ] && [ -n "$key_file" ] && bad "--key-file só vale com --remote"
[ -z "$remote" ] && [ -n "$remote_timeout" ] && bad "--remote-timeout-ms só vale com --remote"
limit=${RODA_EXPERIMENT_TIMEOUT:-900}
case $limit in ''|*[!0-9]*) bad "RODA_EXPERIMENT_TIMEOUT precisa ser um número de 1 a 7200" ;; esac
[ "$limit" -ge 1 ] && [ "$limit" -le 7200 ] || bad "RODA_EXPERIMENT_TIMEOUT precisa ser um número de 1 a 7200"

# load_params <Lk>: opções do `spread` que definem a carga (vazio se a carga não existe).
load_params() {
    case $1 in
        L1) echo "--tasks 256 --elements 262144" ;;
        L2) echo "--tasks 32 --elements 1048576" ;;
        L3) echo "--tasks 4 --elements 16777216" ;;
        L4) echo "--tasks 32 --elements 1048576 --iters 32" ;;
        L5) echo "--tasks 16 --kernel gemm --dim 256" ;;
    esac
}
load_list=$(printf '%s' "$loads" | tr ',' ' ')
[ -n "$load_list" ] || bad "--loads está vazio"
for l in $load_list; do
    [ -n "$(load_params "$l")" ] || bad "carga desconhecida em --loads: $l (use L1, L2, L3, L4 ou L5)"
done

roda=$build/roda
gpu_flag=
[ $gpu_only -eq 1 ] && gpu_flag=--gpu-only
policy_flag=
[ -n "$policy" ] && policy_flag="--policy $policy"
remote_args=
if [ -n "$remote" ]; then
    remote_args="--remote $remote --key-file $key_file"
    [ -n "$remote_timeout" ] && remote_args="$remote_args --remote-timeout-ms $remote_timeout"
fi

# Plano: cada linha é "<nome do arquivo> <opções globais> <comando e opções>".
plan() {
    echo "info.json | $remote_args | info --json"
    echo "bench.json | $remote_args | bench --json"
    echo "noise_L2_local.json | | spread --tasks 32 --elements 1048576 --repeat $noise_repeat $gpu_flag --json"
    for l in $load_list; do
        p=$(load_params "$l")
        echo "${l}_local.json | | spread $p --repeat $repeat $policy_flag $gpu_flag --json"
        [ -n "$remote" ] && echo "${l}_remote.json | $remote_args | spread $p --repeat $repeat $policy_flag $gpu_flag --json"
    done
}

if [ $dry -eq 1 ]; then
    echo "Plano (nada é executado com --dry-run). Binário: $roda"
    plan | while IFS='|' read -r name globals cmd; do
        printf '  %-22s roda%s %s\n' "$name" "${globals:+ $(echo $globals)}" "$(echo $cmd)"
    done
    exit 0
fi

[ -x "$roda" ] || { echo "experiment.sh: $roda não existe; rode 'make' antes (ou use 'make experiment', que compila)" >&2; exit 1; }

stamp=$(date -u '+%Y%m%dT%H%M%SZ')
dir=$out_base/$label-$stamp
mkdir -p "$dir" || { echo "experiment.sh: não consegui criar $dir" >&2; exit 1; }
tmp=$(mktemp -d 2>/dev/null) || tmp=/tmp/roda-experiment-$$
mkdir -p "$tmp"
trap 'rm -rf "$tmp"' EXIT
: > "$tmp/commands.log"
: > "$tmp/failures"
sanitize() { sh "$here/tools/sanitize.sh"; }

# Roda cada linha do plano; uma falha vai para "failures" e o plano segue.
plan > "$tmp/plan.txt"
while IFS='|' read -r name globals cmd; do
    name=$(echo $name)
    globals=$(echo $globals)
    cmd=$(echo $cmd)
    t0=$(date +%s)
    # shellcheck disable=SC2086
    if command -v timeout >/dev/null 2>&1; then
        timeout "$limit" "$roda" $globals $cmd > "$tmp/$name.raw" 2> "$tmp/$name.err"
    else
        "$roda" $globals $cmd > "$tmp/$name.raw" 2> "$tmp/$name.err"
    fi
    rc=$?
    t1=$(date +%s)
    printf '%s rc=%s %ss  roda %s %s\n' "$name" "$rc" "$((t1 - t0))" "$globals" "$cmd" >> "$tmp/commands.log"
    sanitize < "$tmp/$name.raw" > "$dir/$name"
    if [ $rc -ne 0 ]; then
        reason=$(head -n 3 "$tmp/$name.err" | tr '\n' ' ')
        [ $rc -eq 124 ] && reason="prazo de ${limit}s estourado $reason"
        printf '%s (saída %s): %s\n' "$name" "$rc" "$reason" >> "$tmp/failures"
    fi
done < "$tmp/plan.txt"
sanitize < "$tmp/commands.log" > "$dir/commands.log"

# ---- Resumo (sed/grep sobre o JSON de uma linha; sem jq) ----
{
    printf '# Experimento RODA — %s\n\n' "$label"
    printf 'Data (UTC): %s\n' "$stamp"
    printf 'Gerado por: tools/experiment.sh (higienizado). Plano: D-011 (docs/DECISOES.md). Limiares de decisão de D-011 são palpite.\n\n'
    printf 'Versão: %s\n' "$("$roda" --version 2>&1 | head -n 1)"
    printf 'Sistema: %s\n\n' "$(uname -sr)"
    printf '## Teto de sobreposição (etapa 0.3, `bench.json`)\n\n'
    printf 'Limite superior do que sobrepor cópia e computação economizaria; **não é medição**. Abaixo de 10%% (D-011), B1 a B3 não entram.\n\n'
    if [ -s "$dir/bench.json" ]; then
        grep -o '"id":"[^"]*"\|"overlap_ceiling":[-0-9.eE+]*' "$dir/bench.json" | sed 's/"id"://;s/"overlap_ceiling"://' |
            LC_ALL=C awk 'NR % 2 == 1 { id = $0; next } { gsub(/"/, "", id); printf "- %s: %.1f%%\n", id, $0 * 100 }'
    else
        echo "(sem bench.json)"
    fi
    printf '\n## Ruído (etapa 0.2, `noise_L2_local.json`)\n\n'
    printf 'Maior coeficiente de variação entre os casos (fração; 0,05 = 5%%). Diferenças menores que isso não contam como ganho.\n\n'
    if [ -s "$dir/noise_L2_local.json" ]; then
        grep -o '"cv":[-0-9.eE+]*' "$dir/noise_L2_local.json" | sed 's/"cv"://' |
            LC_ALL=C awk 'BEGIN { m = 0 } { if ($1 + 0 > m) m = $1 + 0 } END { printf "- maior cv: %.4f\n", m }'
    else
        echo "(sem noise_L2_local.json)"
    fi
    printf '\n## Cargas (`spread`: melhor dispositivo sozinho e ganho do conjunto sobre ele)\n\n'
    printf '| arquivo | melhor sozinho | ganho (x) |\n|---|---|---|\n'
    for f in "$dir"/L*_*.json; do
        [ -e "$f" ] || continue
        b=$(sed -n 's/.*"best_single":"\([^"]*\)".*/\1/p' "$f")
        g=$(sed -n 's/.*"speedup_vs_best_single":\([-0-9.eE+]*\).*/\1/p' "$f")
        [ -n "$g" ] && g=$(LC_ALL=C awk -v v="$g" 'BEGIN { printf "%.2f", v }')
        printf '| %s | %s | %s |\n' "$(basename "$f")" "${b:--}" "${g:--}"
    done
    printf '\n"ganho" abaixo de 1 = o conjunto foi mais lento que o melhor sozinho; 0 ou "-" = sem medida (falha ou sem dispositivo).\n'
    printf '\n## Falhas\n\n'
    if [ -s "$tmp/failures" ]; then sanitize < "$tmp/failures" | sed 's/^/- /'; else echo "Nenhuma."; fi
    printf '\n## Como ler\n\n'
    printf -- '- Fato: o que está nos `.json` e no `commands.log`. Inferência: qualquer conclusão sobre CPU, rede ou driver.\n'
    printf -- '- Cada arquivo vale só para esta máquina, este driver e esta carga; lavapipe ≠ RADV ≠ NVIDIA.\n'
    printf -- '- Registre o resultado em docs/HISTORICO.md só depois de repetir; um benchmark só não prova desempenho geral.\n'
} | sanitize > "$dir/summary.md"

echo "experiment: $dir"
if [ -s "$tmp/failures" ]; then
    echo "experiment: houve falhas (veja $dir/summary.md):" >&2
    cat "$tmp/failures" >&2
    exit 1
fi
echo "experiment: ok"
