#!/bin/sh
# roda-auto.sh — roda NO ALVO (sessão ao vivo), copiado para o pendrive pelo `make usb` (D-027). Uma linha digitada:
#     sh <pendrive>/roda-kit/roda-auto.sh
# Cada etapa PARA se falhar; nada é instalado nem alterado no sistema (sem sudo), e não envia nada à origem: só escuta.
#   1 sessão ao vivo   2 copia o kit para a memória   3 somas   4 IP do cabo   5 a origem responde   6 info e selftest
#   7 roda serve
# Opções: --not-live (não exigir sessão ao vivo)  --wait S (segundos esperando o IP do cabo, 0 a 600; padrão 90)  -h
# Ambiente (só para os testes): RODA_AUTO_CMDLINE e RODA_AUTO_MOUNTS no lugar de /proc/cmdline e /proc/mounts.
# Saída: 0 se o serve terminou em ordem; 1 se uma etapa falhou (o motivo e o que fazer vêm na saída); 2 uso errado.
set -u
kit=$(cd "$(dirname "$0")" && pwd)
live_only=1
wait_s=90
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
        --not-live) live_only=0 ;;
        --wait) case ${2:-x} in ''|*[!0-9]*) echo "roda-auto.sh: --wait quer um número de 0 a 600" >&2; exit 2 ;; esac
                [ "$2" -le 600 ] || { echo "roda-auto.sh: --wait quer um número de 0 a 600" >&2; exit 2; }; wait_s=$2; shift ;;
        *) echo "roda-auto.sh: opção desconhecida: $1" >&2; exit 2 ;;
    esac
    shift
done
log=$kit/auto.log
say() { printf '%s\n' "$*"; printf '%s %s\n' "$(date +%H:%M:%S 2>/dev/null)" "$*" >> "$log" 2>/dev/null; }
stop() { say "PAROU: $*"; say "Nada foi enviado nem aberto para a rede. Corrija e rode a mesma linha de novo."; exit 1; }
env_of() { sed -n "s/^$1=//p" "$kit/kit.env" 2>/dev/null | head -n 1; }

say "1/7 sessão ao vivo?"
if grep -qE 'boot=casper|/casper/' "${RODA_AUTO_CMDLINE:-/proc/cmdline}" 2>/dev/null ||
    awk '$2 == "/cdrom" || $2 == "/rofs" { f = 1 } END { exit !f }' "${RODA_AUTO_MOUNTS:-/proc/mounts}" 2>/dev/null; then
    say "    ok: sessão ao vivo"
elif [ $live_only -eq 1 ]; then
    stop "isto não parece uma sessão ao vivo (o RODA do pendrive é para o alvo ao vivo). Em outra máquina: --not-live"
fi

say "2/7 copiando o kit para a memória (o pendrive pode estar sem permissão de executar)"
work=${TMPDIR:-/tmp}/roda-kit
rm -rf "$work"; mkdir -p "$work" || stop "não consegui criar $work"
cp "$kit"/roda "$kit"/roda.key "$kit"/link.sh "$kit"/kit.env "$kit"/SHA256SUMS "$kit"/roda-auto.sh "$kit"/LEIA-ME.txt "$work"/ || stop "a cópia falhou"
chmod +x "$work/roda"; chmod 600 "$work/roda.key"

say "3/7 conferindo as somas (SHA256SUMS)"
(cd "$work" && sha256sum -c SHA256SUMS >/dev/null 2>&1) || stop "as somas não conferem: o pendrive está corrompido ou foi alterado; prepare-o de novo no notebook (make usb)"
say "    ok: somas conferem"

origin_ip=$(env_of origin_ip); net=$(env_of net); port=$(env_of port)
case $origin_ip in *[!0-9.]*|'') stop "kit.env sem origin_ip válido" ;; esac
case $net in *[!0-9.]*|'') stop "kit.env sem net válido" ;; esac
case $port in *[!0-9]*|'') stop "kit.env sem port válida" ;; esac

say "4/7 esperando o IP do cabo ($net.x, até $wait_s s)"
mine=
i=0
while :; do
    mine=$(ip -4 -o addr show 2>/dev/null | awk -v p="$net." '{ a = $4; sub(/\/.*/, "", a); if (index(a, p) == 1) { print a; exit } }')
    [ -n "$mine" ] && break
    [ $i -ge $wait_s ] && break
    sleep 1; i=$((i + 1))
done
[ -n "$mine" ] || stop "sem IP $net.x. Confira: cabo ligado nas duas pontas; e NO NOTEBOOK o passo 4 do 'make connect' (make link ARGS='apply --share-internet'), que é quem dá o IP"
say "    ok: IP $mine"

say "5/7 a origem ($origin_ip) responde?"
if command -v ping >/dev/null 2>&1; then
    ping -c 2 -W 1 "$origin_ip" >/dev/null 2>&1 || stop "a origem $origin_ip não responde: no notebook rode 'make connect' (tem de chegar a ORIGEM PRONTA) e confira o cabo"
    say "    ok: responde"
else
    say "    aviso: sem ping neste sistema; não deu para conferir a origem"
fi

say "6/7 roda info e selftest"
"$work/roda" info >> "$log" 2>&1 || stop "roda info falhou (binário incompatível com esta distro? veja docs/pendrive.md)"
"$work/roda" selftest >> "$log" 2>&1 || stop "selftest falhou: não empreste um dispositivo que erra (detalhes em $log)"
say "    ok"

say "7/7 emprestando em $mine:$port até Ctrl+C. No notebook: make link ARGS=check ; make selftest REMOTE=$mine:$port"
exec "$work/roda" serve --listen "$mine:$port" --key-file "$work/roda.key" --idle-timeout-s 0
