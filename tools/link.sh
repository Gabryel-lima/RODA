#!/bin/sh
# link.sh — o cabo direto entre as duas máquinas (Fase 4, rede.md seção 4B), do começo ao `roda serve`, num
# fluxo só. Decisão e limites em D-019.
#
# Comandos (o primeiro argumento que não é opção; padrão: check):
#   check   SÓ LEITURA. Confere, em ordem: porta de cabo, sinal e velocidade, IPv4 na faixa NET.0/24, a outra
#           ponta (ping; no cliente, também a porta do `roda serve`) e a chave (existe, permissão 600). O que
#           falta vem com o comando para VOCÊ rodar e o jeito de desfazer.
#   apply   O mesmo, mas APLICA o que falta: cria e ativa a conexão `roda-direto` do NetworkManager (manual,
#           NET.1 no servidor e NET.2 no cliente; ou shared com --share-internet) e põe a chave em 600.
#           Sem sudo: o nmcli roda como você (polkit). Pergunta antes; sem terminal, só com --yes.
#   undo    Apaga a conexão `roda-direto` (a porta volta à conexão de antes; some o DHCP/NAT do shared).
#   offer   Na máquina que tem o RODA compilado: serve o binário, a chave e este script por HTTP, SÓ no IP do
#           cabo, por --minutes minutos (ou até Ctrl+C), e diz o comando para rodar na outra ponta.
#   serve   Na máquina que empresta a GPU (o desktop ao vivo): com --fetch URL, baixa e confere o que o offer
#           serve; espera um IP na faixa; roda `roda info` e `roda selftest` e, se passarem, `roda serve`
#           nesse IP. Papel: sempre server.
#
# Fluxo do cabo direto (notebook com o código e internet; desktop ao vivo sem nada):
#   notebook:  make link ARGS='apply --share-internet'      (o desktop ganha IP e internet sozinho)
#   notebook:  make link ARGS=offer                          (imprime o comando do desktop)
#   desktop:   wget -q http://NET.2:8000/link.sh && sh link.sh serve --fetch http://NET.2:8000
#   notebook:  make link PEER=<IP do desktop>                 (confere e imprime os make ... REMOTE=)
#   fim:       make link ARGS=undo                           (no notebook)
#
# Opções:
#   --role R          server (empresta os dispositivos) ou client (usa os da outra); padrão: client
#   --iface NOME      porta de cabo (padrão: a única física sem fio; se houver várias, a única com sinal)
#   --net A.B.C       faixa do cabo, três números de 0 a 255 (padrão: 192.168.50)
#   --peer IPv4       IP da outra ponta (padrão: NET.2 no servidor, NET.1 no cliente)
#   --port N          porta do `roda serve`, 1 a 65535 (padrão: 7700)
#   --key ARQUIVO     chave da rede (padrão: roda.key)
#   --share-internet  apply/check: modo shared (esta máquina empresta a internet dela pelo cabo; precisa do dnsmasq)
#   --yes             apply: não pergunta
#   --roda CAMINHO    offer/serve: o binário (padrão: ./roda ao lado deste script, senão build/roda do projeto)
#   --http-port N     offer: porta do HTTP, 1 a 65535 (padrão: 8000)
#   --minutes N       offer: quanto tempo servir, 1 a 120 minutos (padrão: 10)
#   --dry-run         offer: monta e lista o pacote e imprime o comando do outro lado, sem servir
#   --fetch URL       serve: baixa de http://HOST:PORTA (o que o offer imprime) para a pasta atual
#   --wait S          serve: segundos esperando o IP chegar (DHCP do shared), 0 a 600 (padrão: 30)
#   --check-only      serve: para depois do selftest, sem `roda serve`
#   -h, --help        esta ajuda
# Ambiente: RODA_LINK_SYSFS = pasta no lugar de /sys/class/net (só para os testes; vazio = a real).
# Ferramentas: sh POSIX, awk, sed, grep, ip; opcionais: nmcli, ping, nc (ou bash), stat, sha256sum,
# python3 (offer), wget ou curl (serve --fetch), timeout.
# Saída: 0 se nada FALTA (pode haver AVISO); 1 se algo FALTA ou falhou; 2 uso errado.
set -u

# ---------------------------------------------------------------- constantes e opções
conn=roda-direto        # nome da única conexão do NetworkManager que este script cria (D-019)
apply_wait_s=15         # segundos esperando o IP depois de ativar a conexão (1 por tentativa)
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)

command=
role=
iface=
net=192.168.50
peer=
port=7700
key=roda.key
share=0
yes=0
roda=
http_port=8000
minutes=10
dry_run=0
fetch=
wait_s=30
check_only=0

usage_err() { echo "link.sh: $*" >&2; exit 2; }
# 0 se $1 é um inteiro de 0 a $2, sem sinal nem zero à esquerda.
is_num() { case $1 in ''|*[!0-9]*|0?*) return 1 ;; esac; [ "${#1}" -le 5 ] && [ "$1" -le "$2" ]; }
is_net() {
    old_ifs=$IFS; IFS=.; set -- $1; IFS=$old_ifs
    [ $# -eq 3 ] && is_num "$1" 255 && is_num "$2" 255 && is_num "$3" 255
}
is_ipv4() { case $1 in *.*.*.*) is_net "${1%.*}" && is_num "${1##*.}" 255 ;; *) return 1 ;; esac; }
in_range() { is_num "$1" "$3" && [ "$1" -ge "$2" ]; }
need_val() { [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || usage_err "$1 precisa de um valor (veja --help)"; }

while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
        check|apply|undo|offer|serve)
            [ -z "$command" ] || usage_err "dois comandos: $command e $1"; command=$1 ;;
        --role) need_val "$@"; case $2 in server|client) role=$2 ;; *) usage_err "--role aceita server ou client, não '$2'" ;; esac; shift ;;
        --iface) need_val "$@"
                 case $2 in *[!A-Za-z0-9._-]*) usage_err "--iface: nome inválido '$2'" ;; esac
                 [ "${#2}" -le 15 ] || usage_err "--iface: nome com mais de 15 caracteres"
                 iface=$2; shift ;;
        --net) need_val "$@"; is_net "$2" || usage_err "--net quer três números de 0 a 255 (ex.: 192.168.50), não '$2'"; net=$2; shift ;;
        --peer) need_val "$@"; is_ipv4 "$2" || usage_err "--peer quer um IPv4 (ex.: 192.168.50.1), não '$2'"; peer=$2; shift ;;
        --port) need_val "$@"; in_range "$2" 1 65535 || usage_err "--port quer um número de 1 a 65535, não '$2'"; port=$2; shift ;;
        --key) need_val "$@"; key=$2; shift ;;
        --share-internet) share=1 ;;
        --yes) yes=1 ;;
        --roda) need_val "$@"; roda=$2; shift ;;
        --http-port) need_val "$@"; in_range "$2" 1 65535 || usage_err "--http-port quer um número de 1 a 65535, não '$2'"; http_port=$2; shift ;;
        --minutes) need_val "$@"; in_range "$2" 1 120 || usage_err "--minutes quer um número de 1 a 120, não '$2'"; minutes=$2; shift ;;
        --dry-run) dry_run=1 ;;
        --fetch) need_val "$@"
                 case $2 in http://*) ;; *) usage_err "--fetch quer http://HOST:PORTA, não '$2'" ;; esac
                 case ${2#http://} in ''|*[!A-Za-z0-9.:-]*) usage_err "--fetch quer só http://HOST:PORTA, não '$2'" ;; esac
                 fetch=${2%/}; shift ;;
        --wait) need_val "$@"; in_range "$2" 0 600 || usage_err "--wait quer um número de 0 a 600, não '$2'"; wait_s=$2; shift ;;
        --check-only) check_only=1 ;;
        *) usage_err "opção desconhecida: $1 (veja --help)" ;;
    esac
    shift
done
command=${command:-check}
if [ "$command" = serve ]; then
    [ "$role" = client ] && usage_err "serve é sempre o papel server"
    role=server
fi
role=${role:-client}

# ---------------------------------------------------------------- saída e utilidades
missing=0
warned=0
ok()   { printf '  OK     %s\n' "$*"; }
miss() { printf '  FALTA  %s\n' "$*"; missing=$((missing + 1)); }
warn() { printf '  AVISO  %s\n' "$*"; warned=$((warned + 1)); }
cmd()  { printf '           %s\n' "$*"; }
have() { command -v "$1" >/dev/null 2>&1; }
sys=${RODA_LINK_SYSFS:-/sys/class/net}
if [ "$role" = server ]; then want=$net.1; other=$net.2; else want=$net.2; other=$net.1; fi
[ -n "$peer" ] && other=$peer

# Pergunta antes de mudar algo. 0 = pode; 1 = não (sem --yes e sem terminal, ou resposta diferente de s).
confirm() {
    [ $yes -eq 1 ] && return 0
    if [ -t 0 ]; then
        printf '         %s [s/N] ' "$*"; read -r ans
        case $ans in s|S|sim|y|Y) return 0 ;; esac
        return 1
    fi
    warn "sem terminal e sem --yes: nada aplicado ($*)"
    return 1
}

# ---------------------------------------------------------------- porta, link, IP
# Física (tem device/), Ethernet (type 1), sem fio de fora (wireless/ ou phy80211).
is_wired() {
    [ -e "$1/device" ] && [ ! -e "$1/wireless" ] && [ ! -e "$1/phy80211" ] && [ "$(cat "$1/type" 2>/dev/null)" = 1 ]
}
carrier_of() { cat "$sys/$1/carrier" 2>/dev/null; }

# Escolhe a porta de cabo em $iface (vazio se não achou: já disse FALTA).
find_iface() {
    echo "Porta de cabo"
    if [ -n "$iface" ]; then
        if [ -d "$sys/$iface" ]; then ok "$iface (escolhida com --iface)"
        else miss "interface '$iface' não existe (veja 'ip -br link')"; iface=; fi
        return
    fi
    cands=
    for d in "$sys"/*; do [ -d "$d" ] && is_wired "$d" && cands="$cands ${d##*/}"; done
    set -- $cands
    if [ $# -eq 0 ]; then miss "nenhuma porta de cabo nesta máquina (só Wi-Fi?); um adaptador USB-Ethernet resolve"; return; fi
    if [ $# -eq 1 ]; then iface=$1; ok "$iface"; return; fi
    up=
    for c; do [ "$(carrier_of "$c")" = 1 ] && up="$up $c"; done
    set -- $up
    if [ $# -eq 1 ]; then iface=$1; ok "$iface (a única com cabo entre:$cands)"
    else miss "várias portas de cabo ($cands ); escolha uma com --iface (make link IFACE=...)"; fi
}

# 0 se $iface tem sinal; diz a velocidade.
check_link() {
    echo "Link"
    c=$(carrier_of "$iface")
    if [ "$c" = 1 ]; then
        sp=$(cat "$sys/$iface/speed" 2>/dev/null)
        case $sp in
            ''|-*) ok "cabo ligado (velocidade não informada)" ;;
            *) if [ "$sp" -ge 1000 ]; then ok "cabo ligado, $sp Mb/s"
               else warn "cabo ligado, mas só $sp Mb/s (esperado 1000): cabo ruim ou porta antiga; o bench vai medir isso"; fi ;;
        esac
        return 0
    elif [ -z "$c" ]; then
        miss "$iface está desligada (sem carrier); ligue-a:"
        cmd "sudo ip link set $iface up        # desfazer: sudo ip link set $iface down"
    else
        miss "sem sinal no cabo em $iface: cabo solto, outra máquina desligada ou a porta dela desligada"
    fi
    return 1
}

# Imprime o primeiro IPv4 da faixa em $1 (vazio = qualquer interface). Nada se não houver.
addr_in_net() {
    if [ -n "${1:-}" ]; then ip -4 -o addr show dev "$1" 2>/dev/null; else ip -4 -o addr show 2>/dev/null; fi |
        awk -v p="$net." '{ a = $4; sub(/\/.*/, "", a); if (index(a, p) == 1) { print a; exit } }'
}

# 0 se o NetworkManager cuida de $iface.
nm_manages() {
    have nmcli || return 1
    st=$(nmcli -t -f DEVICE,STATE device status 2>/dev/null | awk -F: -v i="$iface" '$1 == i { print $2 }')
    case $st in ''|unmanaged*) return 1 ;; esac
}
nm_method() { [ $share -eq 1 ] && echo shared || echo manual; }
nm_has_conn() { nmcli -t -f NAME connection show 2>/dev/null | grep -qx "$conn"; }

# Imprime os comandos de rede para VOCÊ (sem NetworkManager, ou quando ele recusou).
print_ip_commands() {
    if [ $1 -eq 1 ]; then
        cmd "sudo nmcli connection add type ethernet ifname $iface con-name $conn autoconnect no \\"
        cmd "     ipv4.method $(nm_method) ipv4.addresses $want/24 ipv6.method ignore"
        cmd "sudo nmcli connection up $conn"
        cmd "desfazer: sudo nmcli connection delete $conn   (ou: make link ARGS=undo)"
    elif [ $share -eq 1 ]; then
        cmd "(o NetworkManager não cuida de $iface; compartilhar a internet sem ele exige NAT manual, fora do escopo)"
    else
        cmd "sudo ip addr add $want/24 dev $iface"
        cmd "desfazer: sudo ip addr del $want/24 dev $iface   (ou reiniciar)"
    fi
}

# Cria e ativa a conexão (D-019). 0 = o IP chegou.
nm_apply() {
    nm_has_conn && { nmcli connection delete "$conn" >/dev/null 2>&1 || return 1; }
    nmcli connection add type ethernet ifname "$iface" con-name "$conn" autoconnect no \
        ipv4.method "$(nm_method)" ipv4.addresses "$want/24" ipv6.method ignore >/dev/null 2>&1 || return 1
    nmcli connection up "$conn" >/dev/null 2>&1 || return 1
    i=0
    while [ $i -lt $apply_wait_s ]; do
        [ -n "$(addr_in_net "$iface")" ] && return 0
        sleep 1; i=$((i + 1))
    done
    return 1
}

# Confere (e, com apply, põe) o IP da faixa em $iface; deixa-o em $mine.
check_ip() {
    echo "IP na faixa $net.0/24"
    mine=$(addr_in_net "$iface")
    if [ -n "$mine" ]; then
        ok "$iface tem $mine"
        [ "$role" = server ] && [ "$mine" != "$want" ] && warn "o cliente deve usar REMOTE=$mine:$port (PEER=$mine no make link)"
        return
    fi
    nm=0; nm_manages && nm=1
    addrs=$(ip -4 -o addr show dev "$iface" 2>/dev/null | awk '{ print $4 }')
    others=
    [ -n "$addrs" ] && others=" (tem só $(echo $addrs): de outra rede ou automático; 169.254 = ninguém deu IP)"
    what="$want/24 por $( [ $share -eq 1 ] && echo 'compartilhamento da internet desta máquina' || echo 'IP fixo')"
    if [ "$command" = apply ] && [ $nm -eq 1 ]; then
        if confirm "criar e ativar a conexão $conn ($what) em $iface?"; then
            if nm_apply; then
                mine=$(addr_in_net "$iface"); ok "$iface tem $mine (conexão $conn; desfazer: make link ARGS=undo)"
                [ $share -eq 1 ] && ! have dnsmasq && [ ! -x /usr/sbin/dnsmasq ] &&
                    warn "dnsmasq ausente: sem ele o shared não dá IP à outra ponta (pacote dnsmasq-base)"
                return
            fi
            miss "o NetworkManager recusou ou o IP não chegou em ${apply_wait_s} s; rode você:"
        else
            miss "$iface sem IP em $net.x$others; nada aplicado. Para aplicar à mão:"
        fi
        print_ip_commands 1
        return
    fi
    miss "$iface sem IP em $net.x$others; ponha $what:"
    print_ip_commands $nm
    if [ $nm -eq 1 ]; then
        cmd "(pelo NetworkManager porque ele cuida de $iface e desfaria um 'ip addr add'; ou: make link ARGS='apply$( [ $share -eq 1 ] && echo ' --share-internet')')"
    elif [ "$command" = apply ]; then
        cmd "(sem NetworkManager nesta porta, o apply não muda nada: D-019)"
    fi
    if [ $share -eq 1 ] && [ $nm -eq 1 ]; then
        cmd "na outra ponta: nada; ela pega um IP $net.x sozinha (o 'sh link.sh serve' de lá mostra qual)"
        have dnsmasq || [ -x /usr/sbin/dnsmasq ] || warn "dnsmasq ausente: o modo shared precisa dele (pacote dnsmasq-base)"
    fi
}

# ---------------------------------------------------------------- outra ponta e chave
# 0 = a porta TCP aceitou; 1 = recusou ou não respondeu; 2 = sem ferramenta para testar.
reach() {
    if have nc; then nc -z -w 3 "$1" "$2" >/dev/null 2>&1; return $?; fi
    if have bash && have timeout; then timeout 3 bash -c "exec 3<>/dev/tcp/$1/$2" >/dev/null 2>&1; return $?; fi
    return 2
}
check_peer() {
    echo "Outra ponta ($other)"
    if [ "$other" = "$mine" ]; then miss "a outra ponta ($other) tem o mesmo IP desta; use --peer com o IP dela"; return; fi
    if have ping; then
        if ping -c 2 -W 1 "$other" >/dev/null 2>&1; then ok "responde ao ping"
        else warn "não responde ao ping (ainda sem IP? Windows e firewalls costumam recusar ping; o teste da porta vale mais)"; fi
    else
        warn "ping ausente: não dá para testar a outra ponta"
    fi
    [ "$role" = client ] || return
    reach "$other" "$port"
    case $? in
        0) ok "o roda serve aceita conexão em $other:$port" ;;
        1) miss "nada escuta em $other:$port; no servidor: sh link.sh serve (ou make link ARGS=serve)"
           cmd "(se ele já está rodando: firewall do servidor; libere a porta $port só na interface do cabo)" ;;
        *) warn "sem nc nem bash: não dá para testar a porta $port" ;;
    esac
}

key_mode() { stat -c %a "$1" 2>/dev/null || stat -f %Lp "$1" 2>/dev/null; }
check_key() {
    echo "Chave ($key)"
    if [ ! -f "$key" ]; then
        miss "não existe; numa das máquinas: make keygen (uma vez); a outra recebe pelo offer ou por pendrive"
        return
    fi
    m=$(key_mode "$key")
    if [ "$m" = 600 ] || [ "$m" = 400 ]; then ok "existe, permissão $m"; return; fi
    if [ "$command" = apply ] && chmod 600 "$key" 2>/dev/null; then ok "permissão ${m:-?} corrigida para 600"; return; fi
    warn "existe, mas com permissão ${m:-?} (o roda pede 600): chmod 600 $key (ou make link ARGS=apply)"
}

# ---------------------------------------------------------------- comandos
finish() {
    echo
    if [ $missing -gt 0 ]; then
        echo "$missing item(ns) faltando ($warned aviso(s)). Depois de resolver: make link ARGS=$command"
        exit 1
    fi
    echo "$1 ($warned aviso(s))."
    exit 0
}

cmd_check() {
    echo "Papel: $role ($([ "$role" = server ] && echo 'empresta os dispositivos' || echo 'usa os dispositivos da outra')); comando: $command"
    mine=
    find_iface
    if [ -n "$iface" ] && check_link; then
        check_ip
        [ -n "$mine" ] && check_peer
    elif [ -n "$iface" ]; then
        check_ip
    fi
    check_key
    [ $missing -gt 0 ] && finish ""
    echo
    echo "cabo pronto ($warned aviso(s)). Próximo passo:"
    if [ "$role" = server ]; then
        echo "  sh tools/link.sh serve        # info, selftest e roda serve em $mine:$port"
        echo "  (no cliente: make link PEER=$mine)"
    else
        echo "  make info     REMOTE=$other:$port KEY=$key     # os dispositivos da outra viram remote:N"
        echo "  make selftest REMOTE=$other:$port KEY=$key"
        echo "  make bench    REMOTE=$other:$port KEY=$key DEVICE=remote:N"
        echo "  make spread   REMOTE=$other:$port KEY=$key ARGS=--gpu-only"
    fi
    exit 0
}

cmd_undo() {
    echo "Desfazer"
    if ! have nmcli; then miss "nmcli ausente: nada a desfazer por aqui"; finish ""; fi
    if ! nm_has_conn; then ok "a conexão $conn não existe; nada a desfazer"; finish "nada mudou"; fi
    if nmcli connection delete "$conn" >/dev/null 2>&1; then ok "conexão $conn apagada (a porta volta à conexão de antes)"
    else miss "o NetworkManager recusou; rode: sudo nmcli connection delete $conn"; fi
    finish "desfeito"
}

# O binário: --roda, senão ./roda ao lado deste script (pacote do offer), senão build/roda do projeto.
pick_roda() {
    [ -n "$roda" ] && return
    if [ -x "$here/roda" ]; then roda=$here/roda; else roda=$root/build/roda; fi
}

cmd_offer() {
    echo "Oferecer o RODA pelo cabo"
    pick_roda
    mine=$(addr_in_net "")
    if [ -z "$mine" ]; then
        miss "nenhum IP na faixa $net.x nesta máquina; antes: make link ARGS='apply --share-internet'"
    else
        ok "servir em $mine:$http_port (só o IP do cabo)"
    fi
    [ -x "$roda" ] && ok "binário $roda" || miss "sem o binário $roda (rode make, ou use --roda)"
    [ -f "$key" ] && ok "chave $key" || miss "sem a chave $key (make keygen)"
    have sha256sum || miss "sha256sum ausente"
    [ $dry_run -eq 1 ] || have python3 || miss "python3 ausente (é ele que serve os arquivos)"
    [ $missing -gt 0 ] && finish ""

    kit=$(mktemp -d) || exit 1
    trap 'rm -rf "$kit"' EXIT
    cp "$roda" "$kit/roda" && cp "$0" "$kit/link.sh" && cp "$key" "$kit/roda.key" && chmod 600 "$kit/roda.key" || exit 1
    (cd "$kit" && sha256sum roda roda.key link.sh > SHA256SUMS) || exit 1
    url=http://$mine:$http_port
    echo "Pacote: roda, roda.key, link.sh, SHA256SUMS"
    echo
    echo "Na outra máquina (terminal), numa pasta vazia:"
    echo "  mkdir -p ~/roda && cd ~/roda && wget -q $url/link.sh && sh link.sh serve --fetch $url"
    echo
    echo "A chave viaja sem cifragem: use só em cabo direto (D-019)."
    if [ $dry_run -eq 1 ]; then echo "(--dry-run: nada servido)"; exit 0; fi
    echo "Servindo por $minutes min (Ctrl+C encerra antes)..."
    if have timeout; then timeout "${minutes}m" python3 -m http.server "$http_port" --bind "$mine" --directory "$kit"; rc=$?
    else python3 -m http.server "$http_port" --bind "$mine" --directory "$kit"; rc=$?; fi
    # 124 = o timeout encerrou no prazo; 130 = Ctrl+C. Os dois são o fim normal.
    case $rc in 0|124|130) echo "encerrado; o pacote temporário foi apagado."; exit 0 ;; esac
    echo "link.sh: o servidor HTTP falhou (código $rc; porta $http_port ocupada?)" >&2
    exit 1
}

download() { # url arquivo
    if have wget; then wget -q -O "$2" "$1"; elif have curl; then curl -fsS -o "$2" "$1"; else return 2; fi
}

cmd_serve() {
    echo "Servir os dispositivos desta máquina pelo cabo"
    if [ -n "$fetch" ]; then
        for f in roda roda.key SHA256SUMS; do
            download "$fetch/$f" "$f" || { miss "não baixou $fetch/$f (o offer ainda está rodando?)"; finish ""; }
        done
        [ -f link.sh ] || download "$fetch/link.sh" link.sh || true
        if sha256sum -c SHA256SUMS >/dev/null 2>&1; then ok "baixado de $fetch e conferido (SHA256SUMS)"
        else miss "as somas não conferem: arquivo corrompido no caminho; baixe de novo"; finish ""; fi
        chmod +x roda; chmod 600 roda.key
        [ -z "$roda" ] && roda=./roda
    fi
    pick_roda
    [ -x "$roda" ] || { miss "sem o binário $roda (use --fetch URL, --roda ou make)"; finish ""; }
    [ -f "$key" ] || { miss "sem a chave $key"; finish ""; }

    mine=$(addr_in_net "")
    i=0
    while [ -z "$mine" ] && [ $i -lt $wait_s ]; do
        [ $i -eq 0 ] && echo "  ...esperando um IP $net.x (até $wait_s s)"
        sleep 1; i=$((i + 1)); mine=$(addr_in_net "")
    done
    if [ -z "$mine" ]; then
        miss "nenhum IP $net.x nesta máquina; no notebook: make link ARGS='apply --share-internet' (ou aqui: sh link.sh apply --role server)"
        finish ""
    fi
    ok "IP do cabo: $mine"

    echo "Dispositivos ($roda info)"
    "$roda" info || { miss "roda info falhou"; finish ""; }
    echo "Prova de computação ($roda selftest)"
    "$roda" selftest || { miss "selftest falhou: não empreste um dispositivo que erra (veja acima)"; finish ""; }
    ok "selftest passou"
    if [ $check_only -eq 1 ]; then
        echo; echo "pronto (--check-only). Para emprestar: $roda serve --listen $mine:$port --key-file $key"; exit 0
    fi
    echo
    echo "Emprestando em $mine:$port até Ctrl+C. No cliente: make link PEER=$mine"
    exec "$roda" serve --listen "$mine:$port" --key-file "$key"
}

case $command in
    check|apply) cmd_check ;;
    undo) cmd_undo ;;
    offer) cmd_offer ;;
    serve) cmd_serve ;;
esac
