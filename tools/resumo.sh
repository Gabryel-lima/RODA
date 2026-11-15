#!/bin/sh
# resumo.sh — UM arquivo Markdown de leitura com a capacidade das máquinas conectadas: os dispositivos desta máquina e da outra
# (pelo cabo), a prova de cálculo em cada um, o gemm de cada GPU, "sua placa sozinha × todas juntas", o "por dentro" de cada
# máquina (CPU, memória, energia das placas, D-040) e a MELHOR VALIDAÇÃO DISPONÍVEL: o último experimento completo (D-011).
# Tabelas no topo, saída bruta recolhida em <details> no fim. Para ler, guardar ou apagar: não vai para o git (/resumo-*.md no
# .gitignore) e não é higienizado (tem IPs e nomes de máquina; para publicar, use make report).
#
# Validação (do mais forte ao mais fraco; o arquivo diz qual foi usada e por quê):
#   1. --full: roda o experimento completo AGORA (tools/experiment.sh, cargas L1 a L5, só GPUs; alguns minutos) e usa ele.
#   2. o experimento completo mais novo em experiments/ (summary.md sem falhas e, com --remote, com as cargas remotas). Se tiver
#      mais de 7 dias ou for de outro commit, o arquivo avisa e sugere --full.
#   3. sem nenhum completo: só o teste rápido feito na hora (selftest, gemm e o ganho em conjunto), com a sugestão de --full.
# O teste rápido roda sempre, a menos que --quick.
#
# Ordem de precedência (D-041): cada parte que depende de um passo anterior confere esse passo e, se faltar, escreve no
# arquivo e na tela "FALTA <o quê>: antes, <comando> (<por quê>)" e segue com o resto.
#   1. o binário build/roda ............ make (o `make resumo` já compila antes)
#   2. com --remote: a chave ........... a MESMA do servidor (copie) ou make keygen (e copie para o servidor)
#   3. com --remote: o servidor ........ make link-remote (inicia o roda serve no desktop pelo SSH)
#   4. o "por dentro" do desktop ....... o SSH do RODA aceito no desktop (make link-offer + a linha do accept lá; rede.md)
#
# Uso: tools/resumo.sh [--remote HOST:PORTA] [--key ARQ] [--out ARQ] [--quick | --full] [--experiments DIR] [--roda CAMINHO]
#   --remote HOST:PORTA  a outra máquina (ex.: 192.168.50.1:7700); sem ela, só esta máquina
#   --key ARQ            a chave da rede (padrão: roda.key)
#   --out ARQ            o arquivo (padrão: resumo-maquinas.md na raiz do projeto)
#   --quick              sem o teste rápido de desempenho (dispositivos, selftest, experimento existente e "por dentro")
#   --full               roda o experimento completo antes (o mais confiável; alguns minutos)
#   --experiments DIR    onde procurar os experimentos (padrão: experiments/)
#   --roda CAMINHO       o binário (padrão: build/roda; para testes)
#   -h, --help           esta ajuda
# Ferramentas: sh, grep, awk, sed, date; opcionais: lscpu, free, nvidia-smi. Só leitura (o --full escreve em experiments/); sem sudo.
# Saída: 0 arquivo gerado (mesmo com FALTA dentro); 1 sem o binário; 2 uso errado.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
remote=
key=roda.key
out=
quick=0
full=0
expdir=experiments
roda=
bad() { echo "resumo.sh: $*" >&2; echo "uso: tools/resumo.sh [--remote HOST:PORTA] [--key ARQ] [--out ARQ] [--quick | --full]  (-h para ajuda)" >&2; exit 2; }
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
        --remote) [ $# -ge 2 ] && [ -n "$2" ] || bad "--remote precisa de HOST:PORTA"
                  case $2 in *:*) ;; *) bad "--remote quer HOST:PORTA (ex.: 192.168.50.1:7700), não '$2'" ;; esac
                  remote=$2; shift ;;
        --key) [ $# -ge 2 ] && [ -n "$2" ] || bad "--key precisa de um arquivo"; key=$2; shift ;;
        --out) [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || bad "--out precisa de um arquivo"; out=$2; shift ;;
        --quick) quick=1 ;;
        --full) full=1 ;;
        --experiments) [ $# -ge 2 ] && [ -n "$2" ] || bad "--experiments precisa de uma pasta"; expdir=$2; shift ;;
        --roda) [ $# -ge 2 ] && [ -n "$2" ] || bad "--roda precisa de um caminho"; roda=$2; shift ;;
        *) bad "opção desconhecida: $1" ;;
    esac
    shift
done
[ "$quick" -eq 1 ] && [ "$full" -eq 1 ] && bad "--quick e --full se contradizem (um pula a medida, o outro faz a completa)"
cd "$root" || exit 1
roda=${roda:-build/roda}
out=${out:-resumo-maquinas.md}

# 1. O binário: sem ele nada roda.
if [ ! -x "$roda" ]; then
    echo "FALTA  $roda: antes, make (compila o roda; o 'make resumo' já faz isso sozinho)" >&2
    exit 1
fi

tmp=$(mktemp -d) || exit 1 # saídas cruas (vão para o fim, recolhidas) e o mapa id -> nome
trap 'rm -rf "$tmp"' EXIT
names=$tmp/names
missing=0
exec 3>&2 # a tela: o bloco abaixo manda a saída de erro para o arquivo também
falta() { echo "> [!WARNING]"; echo "> **FALTA** $*"; echo; echo "FALTA  $*" | tr -d '`' >&3; missing=$((missing + 1)); } # na tela, sem as crases do Markdown
section() { echo; echo "## $*"; echo; }
# Saída crua guardada para o fim, recolhida: $1 = título; o resto = o comando.
raw() { t=$1; shift; { echo "<details><summary>$t</summary>"; echo; echo '```text'; "$@" 2>&1; echo '```'; echo; echo "</details>"; echo; } >> "$tmp/raw.md"; }
# Nome do dispositivo pelo id (vazio se não souber).
name_of() { awk -F'\t' -v d="$1" '$1 == d { print $2 }' "$names"; }

# Um "spread" como tabela: cada GPU sozinha, todas juntas e o ganho do conjunto sobre cada uma. $1 = título; resto = opções do
# spread. O awk roda com LC_ALL=C: com o sistema em português o mawk lia "383.7" como 383 e comparava como texto (H-045).
spread_table() {
    title=$1; shift
    echo "### $title"
    echo
    # shellcheck disable=SC2086
    "$roda" --log error $ropts spread --gpu-only --repeat 3 "$@" 2>&1 | LC_ALL=C awk -v names="$names" '
        BEGIN { while ((getline l < names) > 0) { split(l, f, "\t"); nm[f[1]] = f[2] } }
        /^  [a-z0-9]+:[0-9]+ +[0-9.]+ \+-/ { n++; id[n] = $1; ms[n] = $2 + 0 }
        /^  all +[0-9.]+ \+-/ { all = $2 + 0 }
        /FAILED/ { print "> " $0 }
        END {
            if (all == 0 || n == 0) { print "*(sem medida: o spread não rodou ou não achou GPU)*"; exit }
            print "| dispositivo | sozinho (ms) | ganho de todas juntas sobre ele |"
            print "|---|---:|---:|"
            best = 0
            for (i = 1; i <= n; i++) {
                g = ms[i] / all; if (best == 0 || ms[i] < ms[best]) best = i
                printf "| `%s` %s | %.1f | %.2fx%s |\n", id[i], nm[id[i]], ms[i], g, (g < 1 ? " ⚠ juntar atrasa" : "")
            }
            printf "| **todas as GPUs juntas** | **%.1f** | |\n", all
            g = ms[best] / all
            printf "\n**Leitura:** a mais rápida sozinha é `%s`; juntar dá **%.2fx** sobre ela%s\n", id[best], g,
                   (g >= 1.10 ? " — compensa." : (g >= 1.0 ? " — quase nada (dentro do ruído)." : " — **não** compensa nesta carga."))
        }'
    echo
}

# O experimento completo mais novo em $expdir: summary.md sem falhas e, se $1 = remote, com cargas remotas. Imprime a pasta.
latest_complete() {
    for d in $(ls -dt "$expdir"/*/ 2>/dev/null); do
        f=${d%/}/summary.md
        [ -f "$f" ] || continue
        awk '/^## Falhas/ { getline; getline; found = 1; ok = ($0 == "Nenhuma.") } END { exit (found && ok) ? 0 : 1 }' "$f" || continue
        grep -q "^| L[0-9]_local.json |" "$f" || continue
        if [ "$1" = remote ]; then grep -q "^| L[0-9]_remote.json |" "$f" || continue; fi
        echo "${d%/}"
        return 0
    done
    return 1
}

{
    echo "# Resumo das máquinas conectadas"
    echo
    echo "> Gerado por \`make resumo\` em $(date '+%Y-%m-%d %H:%M'). **Não higienizado** (tem IPs e nomes de máquina): para publicar, use \`make report\`."
    echo
    echo "| | |"
    echo "|---|---|"
    echo "| **Versão** | \`$("$roda" --version 2>&1)\` |"

    ropts=
    if [ -n "$remote" ]; then
        # 2. A chave da rede.  3. O servidor responde (o info com prazo curto)?
        if [ ! -f "$key" ]; then
            echo "| **Outra máquina** | \`$remote\` — sem a chave |"; echo
            falta "a chave \`$key\`: antes, copie a MESMA chave do servidor para cá, ou crie uma com \`make keygen\` e copie-a para o servidor (o servidor só aceita quem tem a chave dele)"
        elif "$roda" --log error --remote "$remote" --key-file "$key" --remote-timeout-ms 3000 info 2>/dev/null | grep -q "^  remote:0 "; then
            ropts="--remote $remote --key-file $key"
            echo "| **Outra máquina** | \`$remote\` — respondeu |"
        else
            echo "| **Outra máquina** | \`$remote\` — não respondeu |"; echo
            falta "o roda serve em \`$remote\`: antes, \`make link-remote\` (inicia o servidor no desktop pelo SSH) e confira o cabo com \`make link\`"
        fi
    else
        echo "| **Outra máquina** | nenhuma (sem \`REMOTE=\`) |"
    fi
    # shellcheck disable=SC2086
    "$roda" --log error $ropts info > "$tmp/info" 2>&1
    awk '/^  [a-z0-9]+:[0-9]+ / { id = $1; $1 = ""; sub(/^ +/, ""); print id "\t" $0 }' "$tmp/info" > "$names"

    # Validação: experimento completo (rodado agora com --full, ou o mais novo que existir).
    want=local; [ -n "$ropts" ] && want=remote
    if [ "$full" -eq 1 ]; then
        echo "Rodando o experimento completo agora (--full: cargas L1 a L5, só GPUs; alguns minutos)..." >&3
        rb=$(cd "$(dirname "$roda")" && pwd)
        # shellcheck disable=SC2086
        RODA_BUILD_DIR=$rb sh tools/experiment.sh --label resumo --out "$expdir" --loads L1,L2,L3,L4,L5 --gpu-only \
            ${ropts:+--remote $remote --key-file $key} >/dev/null 2>&1 ||
            { echo; falta "o experimento completo terminou com falha: veja o \`summary.md\` mais novo em \`$expdir/\` (seção Falhas)"; }
    fi
    exp=$(latest_complete "$want") || exp=
    if [ -n "$exp" ]; then
        stamp=$(sed -n 's/^Data (UTC): //p' "$exp/summary.md")
        ecommit=$(sed -n 's/.*(commit \([0-9a-f]*\).*/\1/p' "$exp/summary.md" | head -1)
        ncommit=$("$roda" --version 2>&1 | sed -n 's/.*(commit \([0-9a-f]*\).*/\1/p')
        when=$(echo "$stamp" | sed 's/^\(....\)\(..\)\(..\)T\(..\)\(..\)\(..\)Z$/\1-\2-\3 \4:\5:\6Z/')
        days=$(( ( $(date +%s) - $(date -d "$when" +%s 2>/dev/null || date +%s) ) / 86400 ))
        echo "| **Validação** | experimento completo \`$exp/\` (UTC $stamp, commit \`$ecommit\`, há $days dia(s))$( [ "$quick" -eq 0 ] && echo " + teste rápido agora") |"
        echo
        if [ "$days" -gt 7 ] || { [ -n "$ncommit" ] && [ "$ecommit" != "$ncommit" ]; }; then
            echo "> [!NOTE]"
            echo "> O experimento é de outro commit (\`$ecommit\`; agora \`$ncommit\`) ou tem mais de 7 dias. Para refazê-lo: \`make resumo ARGS=--full\`."
            echo
        fi
    else
        echo "| **Validação** | $( [ "$quick" -eq 0 ] && echo "só o teste rápido feito agora" || echo "nenhuma medida (--quick)") |"
        echo
        echo "> [!NOTE]"
        echo "> Nenhum experimento completo em \`$expdir/\`$( [ "$want" = remote ] && echo " com a outra máquina"). Para a validação mais forte (várias cargas, ruído, teto de sobreposição): \`make resumo ARGS=--full\` (alguns minutos)."
        echo
    fi

    section "Dispositivos"
    LC_ALL=C awk '
        /^  [a-z0-9]+:[0-9]+ / { if (id != "") row(); id = $1; $1 = ""; sub(/^ +/, ""); nm = $0; ty = mem = drv = "" }
        /type=/ { ty = $1; sub(/^type=/, "", ty) }
        /memory=/ { for (i = 1; i <= NF; i++) if ($i ~ /^memory=/) { mem = $i; sub(/^memory=/, "", mem); mem = mem " " $(i + 1) } }
        /driver=/ { drv = $0; sub(/^ *driver=/, "", drv); sub(/  (vulkan_)?api=.*/, "", drv) }
        function row() { printf "| `%s` | %s | %s | %s | %s |\n", id, nm, ty, (mem == "" ? "—" : mem), drv }
        BEGIN { print "| id | nome | tipo | memória | driver |"; print "|---|---|---|---:|---|" }
        END { if (id != "") row() }' "$tmp/info"
    raw "roda info (completo)" cat "$tmp/info"

    section "Prova de cálculo (saxpy contra a referência da CPU)"
    # shellcheck disable=SC2086
    "$roda" --log error $ropts selftest > "$tmp/selftest" 2>&1
    LC_ALL=C awk '
        BEGIN { print "| id | resultado | tempo | erro relativo máximo |"; print "|---|:---:|---:|---:|" }
        /^  (PASS|FAIL) / { r = $1; id = $2; t = "—"; e = "—"
            for (i = 3; i <= NF; i++) { if ($(i + 1) == "ms,") t = $i " ms"; if ($i ~ /^max_rel_error=/) { e = $i; sub(/^max_rel_error=/, "", e); sub(/,$/, "", e) } }
            printf "| `%s` | %s | %s | %s |\n", id, (r == "PASS" ? "✅ PASS" : "❌ FAIL"), t, e }' "$tmp/selftest"
    raw "roda selftest (completo)" cat "$tmp/selftest"

    if [ "$quick" -eq 0 ]; then
        section "Velocidade do gemm 1024 em cada GPU"
        echo "| GPU | GFLOP/s (relógio do dispositivo) |"
        echo "|---|---:|"
        # shellcheck disable=SC2086
        for dev in $(awk '/^  [a-z0-9]+:[0-9]+ / { id = $1 } /type=(discrete_gpu|integrated_gpu)/ { print id }' "$tmp/info"); do
            # shellcheck disable=SC2086
            "$roda" --log error $ropts bench --device "$dev" --kernel gemm --dim 1024 --repeat 10 > "$tmp/bench-$dev" 2>&1
            g=$(LC_ALL=C awk '/compute/ { for (i = 1; i <= NF; i++) if ($i == "GFLOP/s") print $(i - 1) }' "$tmp/bench-$dev")
            echo "| \`$dev\` $(name_of "$dev") | ${g:-sem medida} |"
            raw "roda bench --kernel gemm --dim 1024 em $dev" cat "$tmp/bench-$dev"
        done

        section "Sua placa sozinha × todas as GPUs juntas"
        echo "Cada carga roda em cada GPU sozinha e depois em todas juntas pela fila do RODA (\`roda spread --gpu-only\`, mediana de 3 rodadas)."
        echo "**Ganho** = tempo do dispositivo sozinho ÷ tempo de todas juntas: 2.00x = o conjunto termina na metade do tempo; abaixo de 1.00x,"
        echo "juntar **atrasa** (a rede ou a cópia pesa mais que a conta). Vale para esta carga, nesta hora: não é garantia."
        echo
        spread_table "Muito cálculo — 32 multiplicações de matriz 512×512 (gemm)" --kernel gemm --dim 512 --tasks 32
        spread_table "Muito dado, pouca conta — 32 saxpy de 1M elementos (cada tarefa sobe e desce 8 MiB)" --tasks 32
    fi

    if [ -n "$exp" ]; then
        section "Experimento completo (D-011)"
        echo "Fonte: \`$exp/summary.md\`."
        echo
        # As medidas do summary.md, até antes do "Como ler", com os títulos um nível abaixo.
        sed -n '/^## Teto de sobreposição/,/^## Como ler/p' "$exp/summary.md" | sed '$d' | sed 's/^## /### /'
    fi

    section "As máquinas por dentro"
    echo "### Esta máquina"
    echo
    echo '```text'
    command -v lscpu >/dev/null 2>&1 && LC_ALL=C lscpu | grep -E "^Model name|^CPU\(s\)|^Thread|^CPU max MHz"
    command -v free >/dev/null 2>&1 && LC_ALL=C free -h | head -2
    for c in /sys/class/drm/card[0-9]*/device/power_dpm_force_performance_level; do
        [ -r "$c" ] && echo "energia da GPU AMD ($(echo "$c" | cut -d/ -f5)): $(cat "$c")  (padrão D-040: high)"
    done
    command -v nvidia-smi >/dev/null 2>&1 && nvidia-smi --query-gpu=name,memory.total,power.limit,pstate --format=csv 2>/dev/null
    echo '```'
    if [ -n "$ropts" ]; then
        echo
        echo "### A outra máquina (\`${remote%:*}\`)"
        echo
        # 4. O "por dentro" do desktop vem pelo SSH do RODA.
        if inside=$(sh tools/link.sh --peer "${remote%:*}" desk -- 'LC_ALL=C lscpu | grep -E "^Model name|^CPU\(s\)|^Thread|^CPU max MHz"; LC_ALL=C free -h | head -2; for c in /sys/class/drm/card[0-9]*/device/power_dpm_force_performance_level; do [ -r "$c" ] && echo "energia da GPU AMD: $(cat "$c")  (padrão D-040: high)"; done; ip -4 -br addr | grep 192.168.50.' 2>/dev/null) && [ -n "$inside" ]; then
            printf '```text\n%s\n```\n' "$inside"
        else
            falta "o SSH do RODA no desktop: antes, \`make link-offer\` e, no desktop, a linha do accept (rede.md); sem ele o resumo não lê CPU, memória e energia de lá"
        fi
    fi

    if [ -s "$tmp/raw.md" ]; then
        section "Saída completa dos comandos"
        cat "$tmp/raw.md"
    fi
    echo "---"
    echo
    if [ "$missing" -gt 0 ]; then echo "**$missing passo(s) anterior(es) faltando:** veja os avisos FALTA acima."; else echo "*Completo: nenhum passo anterior faltando.*"; fi
} > "$out" 2>&1
echo "resumo gravado em $out ($(wc -l < "$out") linhas)$( [ "$missing" -gt 0 ] && echo "; $missing linha(s) FALTA: o que rodar antes está no arquivo e acima" )"
