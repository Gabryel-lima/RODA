#!/bin/sh
# resumo.sh — UM arquivo de leitura com a capacidade das máquinas conectadas: os dispositivos desta máquina e da outra (pelo
# cabo), a prova de cálculo em cada um, a velocidade do gemm de cada GPU, e o "por dentro" de cada máquina (CPU, memória,
# modo de energia das placas, D-040). Para ler, guardar ou apagar: não vai para o git (/resumo-*.txt no .gitignore) e não é
# higienizado (tem IPs e nomes de máquina; para publicar, use make report).
#
# Ordem de precedência (D-041): cada parte que depende de um passo anterior confere esse passo e, se faltar, escreve no
# arquivo e na tela uma linha "FALTA <o quê>: antes, <comando> (<por quê>)" e segue com o resto.
#   1. o binário build/roda ............ make (o `make resumo` já compila antes)
#   2. com --remote: a chave ........... a MESMA do servidor (copie) ou make keygen (e copie para o servidor)
#   3. com --remote: o servidor ........ make link-remote (inicia o roda serve no desktop pelo SSH)
#   4. o "por dentro" do desktop ....... o SSH do RODA aceito no desktop (make link-offer + a linha do accept lá; rede.md)
#
# Uso: tools/resumo.sh [--remote HOST:PORTA] [--key ARQ] [--out ARQ] [--quick] [--roda CAMINHO]
#   --remote HOST:PORTA  a outra máquina (ex.: 192.168.50.1:7700); sem ela, só esta máquina
#   --key ARQ            a chave da rede (padrão: roda.key)
#   --out ARQ            o arquivo (padrão: resumo-maquinas.txt na raiz do projeto)
#   --quick              sem o bench (segundos em vez de ~1 minuto)
#   --roda CAMINHO       o binário (padrão: build/roda; para testes)
#   -h, --help           esta ajuda
# Ferramentas: sh, grep, awk; opcionais: lscpu, free, nvidia-smi. Só leitura; sem sudo.
# Saída: 0 arquivo gerado (mesmo com linhas FALTA dentro); 1 sem o binário; 2 uso errado.
set -u
root=$(cd "$(dirname "$0")/.." && pwd)
remote=
key=roda.key
out=
quick=0
roda=
bad() { echo "resumo.sh: $*" >&2; echo "uso: tools/resumo.sh [--remote HOST:PORTA] [--key ARQ] [--out ARQ] [--quick]  (-h para ajuda)" >&2; exit 2; }
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
        --remote) [ $# -ge 2 ] && [ -n "$2" ] || bad "--remote precisa de HOST:PORTA"
                  case $2 in *:*) ;; *) bad "--remote quer HOST:PORTA (ex.: 192.168.50.1:7700), não '$2'" ;; esac
                  remote=$2; shift ;;
        --key) [ $# -ge 2 ] && [ -n "$2" ] || bad "--key precisa de um arquivo"; key=$2; shift ;;
        --out) [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || bad "--out precisa de um arquivo"; out=$2; shift ;;
        --quick) quick=1 ;;
        --roda) [ $# -ge 2 ] && [ -n "$2" ] || bad "--roda precisa de um caminho"; roda=$2; shift ;;
        *) bad "opção desconhecida: $1" ;;
    esac
    shift
done
cd "$root" || exit 1
roda=${roda:-build/roda}
out=${out:-resumo-maquinas.txt}

# 1. O binário: sem ele nada roda.
if [ ! -x "$roda" ]; then
    echo "FALTA  $roda: antes, make (compila o roda; o 'make resumo' já faz isso sozinho)" >&2
    exit 1
fi

missing=0
exec 3>&2 # a tela: o bloco abaixo manda a saída de erro para o arquivo também
falta() { echo "FALTA  $*"; echo "FALTA  $*" >&3; missing=$((missing + 1)); }
section() { echo; echo "## $*"; }

{
    echo "# Resumo das máquinas — $(date '+%Y-%m-%d %H:%M')"
    echo "(gerado por make resumo; não higienizado: tem IPs e nomes de máquina. Para publicar, use make report.)"
    "$roda" --version 2>&1

    ropts=
    if [ -n "$remote" ]; then
        # 2. A chave da rede.
        if [ ! -f "$key" ]; then
            falta "a chave $key: antes, copie a MESMA chave do servidor para cá, ou crie uma com make keygen e copie-a para o servidor (o servidor só aceita quem tem a chave dele)"
        else
            # 3. O servidor responde? (um ping do protocolo: o info com prazo curto)
            if "$roda" --log error --remote "$remote" --key-file "$key" --remote-timeout-ms 3000 info 2>/dev/null | grep -q "^  remote:0 "; then
                ropts="--remote $remote --key-file $key"
            else
                falta "o roda serve em $remote: antes, make link-remote (inicia o servidor no desktop pelo SSH) e confira o cabo com make link"
            fi
        fi
    fi

    section "Dispositivos${ropts:+ (esta máquina + $remote)}"
    # shellcheck disable=SC2086
    "$roda" --log error $ropts info 2>&1

    section "Prova de cálculo (saxpy) em cada dispositivo"
    # shellcheck disable=SC2086
    "$roda" --log error $ropts selftest 2>&1

    if [ "$quick" -eq 0 ]; then
        section "Velocidade do gemm 1024 em cada GPU"
        # shellcheck disable=SC2086
        for dev in $("$roda" --log error $ropts info 2>/dev/null | awk '/^  [a-z0-9]+:[0-9]+ / { id = $1 } /type=(discrete_gpu|integrated_gpu)/ { print id }'); do
            # shellcheck disable=SC2086
            "$roda" --log error $ropts bench --device "$dev" --kernel gemm --dim 1024 --repeat 10 2>&1 | grep -E "^[a-z]+:[0-9]+ |compute|check"
        done
    else
        section "Velocidade do gemm (pulada: --quick)"
    fi

    section "Esta máquina por dentro"
    command -v lscpu >/dev/null 2>&1 && LC_ALL=C lscpu | grep -E "^Model name|^CPU\(s\)|^Thread|^CPU max MHz"
    command -v free >/dev/null 2>&1 && LC_ALL=C free -h | head -2
    for c in /sys/class/drm/card[0-9]*/device/power_dpm_force_performance_level; do
        [ -r "$c" ] && echo "energia da GPU AMD ($(echo "$c" | cut -d/ -f5)): $(cat "$c")  (padrão D-040: high)"
    done
    command -v nvidia-smi >/dev/null 2>&1 && nvidia-smi --query-gpu=name,memory.total,power.limit,pstate --format=csv 2>/dev/null

    if [ -n "$ropts" ]; then
        section "A outra máquina por dentro"
        # 4. O "por dentro" do desktop vem pelo SSH do RODA.
        host=${remote%:*}
        if ! sh tools/link.sh --peer "$host" desk -- 'LC_ALL=C lscpu | grep -E "^Model name|^CPU\(s\)|^Thread|^CPU max MHz"; LC_ALL=C free -h | head -2; for c in /sys/class/drm/card[0-9]*/device/power_dpm_force_performance_level; do [ -r "$c" ] && echo "energia da GPU AMD: $(cat "$c")  (padrão D-040: high)"; done; ip -4 -br addr | grep 192.168.50.' 2>/dev/null; then
            falta "o SSH do RODA no desktop: antes, make link-offer e, no desktop, a linha do accept (rede.md); sem ele o resumo não lê CPU, memória e energia de lá"
        fi
    fi
    echo
    if [ "$missing" -gt 0 ]; then echo "($missing passo(s) anterior(es) faltando: veja as linhas FALTA acima)"; else echo "(completo)"; fi
} > "$out" 2>&1
echo "resumo gravado em $out ($(wc -l < "$out") linhas)$( [ "$missing" -gt 0 ] && echo "; $missing linha(s) FALTA: o que rodar antes está no arquivo e acima" )"
