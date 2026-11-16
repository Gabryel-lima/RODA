#!/bin/sh
# link.sh — o cabo direto entre as duas máquinas (Fase 4, rede.md seção 4B), do começo ao `roda serve`, num
# fluxo só. Decisão e limites em D-019.
#
# Comandos (o primeiro argumento que não é opção; padrão: check):
#   guide   SÓ LEITURA. O passo a passo desta máquina: detecta onde você está (binário, chave, cabo, IP) e imprime os
#           passos na ordem, com o comando exato do primeiro que falta. Sai 0 se a ORIGEM está pronta (passos 1 a 4),
#           1 se falta algo. Numa sessão ao vivo, mostra o lado do alvo. `make connect` chama este comando.
#   check   SÓ LEITURA. Confere, em ordem: porta de cabo, sinal e velocidade, IPv4 na faixa NET.0/24, a outra
#           ponta (ping; no cliente, também a porta do `roda serve`) e a chave (existe, permissão 600). O que
#           falta vem com o comando para VOCÊ rodar e o jeito de desfazer.
#   apply   O mesmo, mas APLICA o que falta: cria e ativa a conexão `roda-direto` do NetworkManager (manual,
#           NET.1 no servidor e NET.2 no cliente; ou shared com --share-internet) e põe a chave em 600.
#           Sem sudo: o nmcli roda como você (polkit). Pergunta antes; sem terminal, só com --yes.
#   down    DESFAZ TUDO daqui, numa ordem só: para o `roda serve` do desktop (por SSH, se der), o `roda serve` e o
#           `offer` desta máquina e, por último, apaga a conexão `roda-direto` (a porta volta à conexão de antes;
#           some o DHCP/NAT do shared). Sem sudo; o que não der para fazer sozinho vem com o comando. Pode rodar
#           de novo sem estrago. `undo` é o nome antigo e faz o mesmo. `make link-down` chama este comando.
#   status  SÓ LEITURA. Mostra o que está ligado (o que o `down` desfaria): conexão, IP, offer, serve, serve do desktop.
#   offer   Na máquina que tem o RODA compilado: serve o binário, a chave e este script por HTTP, SÓ no IP do
#           cabo, por --minutes minutos (ou até Ctrl+C), e diz o comando para rodar na outra ponta.
#   serve   Na máquina que empresta a GPU (o desktop ao vivo): com --fetch URL, baixa e confere o que o offer
#           serve; espera um IP na faixa; roda `roda info` e `roda selftest` e, se passarem, `roda serve`
#           nesse IP. Papel: sempre server.
#   alvo    No desktop AO VIVO, a rotina de cada boot (D-040), mostrando cada passo e o desfazer e perguntando antes (o sudo
#           só vale aqui): 1) IP fixo NET.1/24 com gateway e DNS NET.2; 2) energia das placas AMD em `high` (2,6x no gemm,
#           H-042; NVIDIA e Intel ainda a conferir: nada aplicado); 3) o mesmo do `serve` (info, selftest, roda serve).
#           Precisa do roda e da chave ao lado (o kit do pendrive, `make usb`). `alvo desfazer` devolve a energia ao nível que cada placa tinha (guardado; `auto` se não houver),
#           apaga a conexão roda-direto e para o roda serve. Fora do ao vivo, só com --yes.
#   accept  No desktop AO VIVO, uma vez por boot (D-020): baixa a chave SSH do RODA do offer, instala o
#           openssh-server com sudo e o deixa aceitar só essa chave, só no IP do cabo. Depois, o notebook
#           comanda tudo. Fora de sessão ao vivo, só com --yes.
#   remote  No notebook (D-020): por SSH, envia roda, roda.key e link.sh ao desktop, para um serve antigo,
#           inicia `link.sh serve` lá e espera a porta abrir; depois confere como o check.
#   halt    No notebook: para o `roda serve` do desktop por SSH.
#   droptest  No notebook, com o serve do desktop no ar (Fase 4, passo 4): roda um bench remoto longo, manda PUXAR
#           o cabo, mede em quantos segundos o cliente desistiu e em quantos o servidor soltou a conexão (um
#           vigia no desktop anota), manda RECOLOCAR, religa a `roda-direto` e confere que o serve continua de
#           pé e que uma sessão nova funciona. Exige alguém para mexer no cabo.
#   desk    No notebook (D-020): roda no desktop, pelo SSH do RODA, o comando que vier depois de `--` (um argumento só,
#           entre aspas simples; ele roda no shell de lá) e sai com o código dele. O que ele imprime sai aqui como veio;
#           os passos de rede vão para a saída de erro. Ex.: sh tools/link.sh desk -- 'cd ~/roda && ./roda info'
#   push    No notebook (D-020): envia os arquivos depois de `--` para ~/roda/ no desktop (só o nome, sem a pasta; o
#           executável continua executável). Ex.: sh tools/link.sh push -- build/tests/test_conformance
#           Os dois dispensam variáveis de SSH no seu shell (funcionam igual no zsh e no bash).
#
# Fluxo do cabo direto (notebook com o código e internet; desktop ao vivo sem nada):
#   notebook:  make link-up                                  (o desktop ganha IP e internet sozinho)
#   notebook:  make link-offer                               (serve os arquivos; imprime a linha do desktop)
#   desktop:   wget -qO link.sh http://NET.2:8000/link.sh && sh link.sh accept   (a ÚNICA linha digitada lá)
#   notebook:  make link-remote                              (envia, inicia o serve lá e confere)
#   notebook:  make info REMOTE=<IP>:7700 ...                (o que o remote imprimir)
#   fim:       make link-down                               (no notebook; desfaz tudo)
# Sem SSH: no desktop, `sh link.sh serve` no lugar do accept (baixa o resto do gateway e serve).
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
#   --fetch URL       serve: baixa de http://HOST:PORTA (o que o offer imprime) para a pasta atual; sem ele e sem
#                     binário, baixa do gateway da faixa (no shared, o notebook) na --http-port
#   --wait S          serve: segundos esperando o IP chegar (DHCP do shared), 0 a 600 (padrão: 30)
#   --check-only      serve: para depois do selftest, sem `roda serve`
#   --idle-timeout-s S  serve/remote: segundos sem pedido até o `roda serve` fechar uma conexão, 0 a 86400;
#                     0 = nunca (padrão aqui: uma ponta morta ainda cai em ~25 s pelo keepalive do TCP)
#   --ssh-user NOME   remote/halt/droptest: usuário do desktop (padrão: ubuntu, o da sessão ao vivo)
#   --hold S          droptest: segundos com o cabo fora antes de pedir para recolocar, 0 a 300 (padrão: 35, mais
#                     que os ~25 s do keepalive, para o servidor soltar a conexão sozinho)
#   -h, --help        esta ajuda
# Ambiente (só para os testes; vazio = o real): RODA_LINK_SYSFS = pasta no lugar de /sys/class/net;
#   RODA_LINK_SSHD_DIR = pasta no lugar de /etc/ssh/sshd_config.d; RODA_LINK_CMDLINE = arquivo no lugar de /proc/cmdline;
#   RODA_LINK_SSH_KEY = caminho da chave SSH no lugar de roda-ssh.key do projeto; RODA_LINK_MOUNTS = arquivo no lugar de /proc/mounts;
#   RODA_LINK_SSHD_CONFIG = arquivo no lugar de /etc/ssh/sshd_config.
# Ferramentas: sh POSIX, awk, sed, grep, ip; opcionais: nmcli, ping, nc (ou bash), stat, sha256sum,
# python3 (offer), wget ou curl (serve --fetch), timeout.
# Saída: 0 se nada FALTA (pode haver AVISO); 1 se algo FALTA ou falhou; 2 uso errado.
set -u

# ---------------------------------------------------------------- constantes e opções
conn=roda-direto        # nome da única conexão do NetworkManager que este script cria (D-019)
apply_wait_s=15         # segundos esperando o IP depois de ativar a conexão (1 por tentativa)
remote_wait_s=90        # segundos esperando o serve remoto abrir a porta (o selftest roda antes)
drop_limit_s=40         # teto, em segundos, para cada lado perceber a queda (30 s do prazo do pedido + folga)
drop_wait_s=180         # segundos esperando alguém puxar ou recolocar o cabo, e a rede voltar
ssh_key_name=roda-ssh.key   # chave SSH própria do RODA, na raiz do projeto (D-020; *.key no .gitignore)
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
ssh_user=ubuntu
idle_timeout_s=0
hold_s=35
alvo_undo=0
nmc=nmcli         # como chamar o nmcli: "sudo nmcli" no alvo ao vivo (D-040)
nm_extra=         # opções a mais da conexão (gateway e DNS no alvo)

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
        --) shift; break ;;  # o resto é do desk (o comando) ou do push (os arquivos)
        check|apply|undo|down|status|offer|serve|accept|alvo|remote|halt|droptest|guide|desk|push)
            [ -z "$command" ] || usage_err "dois comandos: $command e $1"; command=$1 ;;
        desfazer) [ "$command" = alvo ] || usage_err "desfazer só vale depois de alvo (sh link.sh alvo desfazer)"; alvo_undo=1 ;;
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
        --hold) need_val "$@"; in_range "$2" 0 300 || usage_err "--hold quer um número de 0 a 300, não '$2'"; hold_s=$2; shift ;;
        --idle-timeout-s) need_val "$@"; in_range "$2" 0 86400 || usage_err "--idle-timeout-s quer um número de 0 a 86400 (0 = nunca), não '$2'"; idle_timeout_s=$2; shift ;;
        --ssh-user) need_val "$@"
                    case $2 in *[!a-z0-9_-]*) usage_err "--ssh-user: nome inválido '$2'" ;; esac
                    [ "${#2}" -le 32 ] || usage_err "--ssh-user: nome com mais de 32 caracteres"
                    ssh_user=$2; shift ;;
        *) usage_err "opção desconhecida: $1 (veja --help)" ;;
    esac
    shift
done
command=${command:-check}
[ "$command" = undo ] && command=down
case $command in
    desk) [ $# -eq 1 ] && [ -n "$1" ] || usage_err "desk quer exatamente um comando depois de --, entre aspas: desk -- 'cd ~/roda && ./roda info'" ;;
    push) [ $# -ge 1 ] || usage_err "push quer um ou mais arquivos depois de --" ;;
    *) [ $# -eq 0 ] || usage_err "argumentos depois de -- só valem para desk e push" ;;
esac
role_given=$role
case $command in serve|accept|alvo)
    [ "$role" = client ] && usage_err "$command é sempre o papel server"
    role=server ;;
esac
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
        cmd "desfazer: sudo nmcli connection delete $conn   (ou: make link-down)"
    elif [ $share -eq 1 ]; then
        cmd "(o NetworkManager não cuida de $iface; compartilhar a internet sem ele exige NAT manual, fora do escopo)"
    else
        cmd "sudo ip addr add $want/24 dev $iface"
        cmd "desfazer: sudo ip addr del $want/24 dev $iface   (ou reiniciar)"
    fi
}

# Cria e ativa a conexão (D-019). 0 = o IP chegou.
nm_apply() {
    # shellcheck disable=SC2086  # $nmc e $nm_extra são listas de palavras de propósito
    nm_has_conn && { $nmc connection delete "$conn" >/dev/null 2>&1 || return 1; }
    # shellcheck disable=SC2086
    $nmc connection add type ethernet ifname "$iface" con-name "$conn" autoconnect no \
        ipv4.method "$(nm_method)" ipv4.addresses "$want/24" $nm_extra ipv6.method ignore >/dev/null 2>&1 || return 1
    # shellcheck disable=SC2086
    $nmc connection up "$conn" >/dev/null 2>&1 || return 1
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
                mine=$(addr_in_net "$iface"); ok "$iface tem $mine (conexão $conn; desfazer: make link-down)"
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
        cmd "(pelo NetworkManager porque ele cuida de $iface e desfaria um 'ip addr add'; ou: make link-up)"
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
# Sem --peer: se a tabela de vizinhos da porta tem exatamente um IP da faixa (fora o desta máquina), é a outra
# ponta. No shared, o IP dela vem do DHCP e não é o NET.1/NET.2 do padrão.
find_peer() {
    [ -n "$peer" ] && return
    n=$(ip neigh show dev "$iface" 2>/dev/null | awk -v p="$net." -v me="$mine" \
        'index($1, p) == 1 && $1 != me && $0 !~ /FAILED|INCOMPLETE/ { print $1 }' | sort -u)
    set -- $n
    [ $# -eq 1 ] && other=$1
}

check_peer() {
    find_peer
    echo "Outra ponta ($other$( [ -z "$peer" ] && [ "$other" != "$net.1" ] && [ "$other" != "$net.2" ] && echo ', achada na tabela de vizinhos'))"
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
        1) if [ "$command" = apply ]; then
               warn "nada escuta em $other:$port ainda (normal antes do serve; próximo: make link-offer)"
           else
               miss "nada escuta em $other:$port; NA OUTRA MÁQUINA: sh link.sh serve"
               cmd "(se ele já está rodando lá: firewall dela; libere a porta $port só na interface do cabo)"
           fi ;;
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
    warn "existe, mas com permissão ${m:-?} (o roda pede 600): chmod 600 $key (ou make link-up)"
}

# ---------------------------------------------------------------- comandos
finish() {
    echo
    if [ $missing -gt 0 ]; then
        if [ -f "$root/Makefile" ]; then again=$(case $command in apply) echo make link-up ;; down|status) echo "make link-$command" ;; check) echo make link ;; *) echo "make link ARGS=$command" ;; esac); else again="sh $0 $command"; fi
        echo "$missing item(ns) faltando ($warned aviso(s)); veja as linhas FALTA acima. Depois de resolver: $again"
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

# Encerra (ou, com $act = 0, só mostra) os processos do usuário que casam com o padrão $2 (rótulo em $1).
stop_proc() {
    have pgrep || { warn "pgrep ausente: não dá para ver $1"; return 0; }
    pids=$(pgrep -u "$(id -u)" -f "$2" 2>/dev/null | tr '\n' ' ')
    if [ -z "$pids" ]; then ok "$1: não está rodando"; return 0; fi
    if [ $act -eq 0 ]; then printf '  LIGADO %s (pid %s)\n' "$1" "$pids"; return 0; fi
    kill $pids >/dev/null 2>&1; sleep 1
    if pgrep -u "$(id -u)" -f "$2" >/dev/null 2>&1; then
        miss "$1 não encerrou; force: kill -9 $pids"
    else
        ok "$1 encerrado"
    fi
}

# down (desfaz tudo) e status (só mostra). Ordem: o que precisa da rede vem antes de apagar a conexão.
cmd_down() {
    act=1; [ "$command" = status ] && act=0
    if [ $act -eq 1 ]; then echo "Desligar tudo do cabo direto (nada de sudo)"; else echo "Estado do cabo direto (só leitura; make link-down desfaz)"; fi
    netre=$(printf '%s' "$net" | sed 's/\./\\./g')

    echo "serve do desktop (SSH)"
    quiet_iface
    mine=; [ -n "$iface" ] && mine=$(addr_in_net "$iface")
    ssh_key=${RODA_LINK_SSH_KEY:-$root/$ssh_key_name}
    if [ -z "$mine" ]; then ok "sem IP $net.x aqui: nada a parar pelo cabo"
    elif ! have ssh || [ ! -f "$ssh_key" ]; then ok "sem chave SSH do RODA aqui: o desktop não é comandado por esta máquina"
    else
        find_peer
        if ! rsh true >/dev/null 2>&1; then ok "o desktop ($other) não responde por SSH: nada a parar por lá (desligado ou sem accept)"
        elif rsh 'pgrep -f "[r]oda serve"' >/dev/null 2>&1; then
            if [ $act -eq 0 ]; then printf '  LIGADO roda serve no desktop (%s)\n' "$other"
            elif rsh 'pkill -f "[r]oda serve"' >/dev/null 2>&1; then ok "roda serve parado no desktop ($other)"
            else miss "não consegui parar o serve do desktop; lá: pkill -f 'roda serve'"; fi
        else ok "o desktop ($other) está sem roda serve"; fi
    fi

    echo "Processos desta máquina"
    stop_proc "offer (HTTP do pacote)" "[h]ttp.server .*--bind $netre\\."
    stop_proc "roda serve na faixa $net.x" "[r]oda serve --listen $netre\\."

    echo "Conexão $conn"
    if ! have nmcli; then ok "nmcli ausente: não há conexão do NetworkManager para apagar"
    elif ! nm_has_conn; then ok "a conexão $conn não existe"
    elif [ $act -eq 0 ]; then printf '  LIGADO conexão %s (make link-down apaga; a porta volta à conexão de antes)\n' "$conn"
    elif nmcli connection delete "$conn" >/dev/null 2>&1; then ok "conexão $conn apagada (a porta volta à conexão de antes)"
    else miss "o NetworkManager recusou; rode: sudo nmcli connection delete $conn"; fi

    # IP da faixa que sobrou sem ser da conexão (ex.: um 'ip addr add' feito à mão): o script não mexe nisso.
    left=$(addr_in_net "")
    if [ -n "$left" ]; then
        if [ $act -eq 0 ]; then printf '  LIGADO IP %s na faixa %s.x\n' "$left" "$net"
        else
            ifn=$(ip -4 -o addr show 2>/dev/null | awk -v a="$left" '{ x = $4; sub(/\/.*/, "", x); if (x == a) { print $2; exit } }')
            warn "o IP $left ainda está em ${ifn:-?} (não veio da conexão $conn); para tirar: sudo ip addr del $left/24 dev ${ifn:-<porta>}"
        fi
    fi
    [ $act -eq 1 ] && [ -n "${mine:-}" ] && echo "  (o SSH que o accept deixou no desktop é da sessão ao vivo dele: some quando ele desliga)"
    if [ $act -eq 0 ]; then echo; echo "status: nada foi alterado."; exit 0; fi
    finish "tudo desfeito"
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
        miss "nenhum IP na faixa $net.x nesta máquina; antes: make link-up"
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
    ensure_ssh_key || finish ""
    cp "$roda" "$kit/roda" && cp "$0" "$kit/link.sh" && cp "$key" "$kit/roda.key" && chmod 600 "$kit/roda.key" &&
        cp "$ssh_key.pub" "$kit/roda-ssh.pub" || exit 1
    (cd "$kit" && sha256sum roda roda.key link.sh roda-ssh.pub > SHA256SUMS) || exit 1
    url=http://$mine:$http_port
    echo "Pacote: roda, roda.key, link.sh, roda-ssh.pub, SHA256SUMS"
    echo
    echo "Na OUTRA máquina (terminal), UMA linha; depois o notebook assume (make link-remote):"
    echo "  cd && wget -qO link.sh $url/link.sh && sh link.sh accept"
    echo "(sem SSH: troque 'accept' por 'serve')"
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

# A chave SSH do RODA (D-020): cria se faltar, na raiz do projeto. Deixa o caminho em $ssh_key.
ensure_ssh_key() {
    ssh_key=${RODA_LINK_SSH_KEY:-$root/$ssh_key_name}
    [ -f "$ssh_key" ] && [ -f "$ssh_key.pub" ] && return 0
    have ssh-keygen || { miss "ssh-keygen ausente (pacote openssh-client)"; return 1; }
    rm -f "$ssh_key" "$ssh_key.pub"
    ssh-keygen -q -t ed25519 -N "" -C roda-link -f "$ssh_key" >/dev/null 2>&1 || { miss "ssh-keygen falhou"; return 1; }
    ok "chave SSH do RODA criada: $ssh_key (fora do git; trate como senha)"
}

download() { # url arquivo
    if have wget; then wget -q -O "$2" "$1"; elif have curl; then curl -fsS -o "$2" "$1"; else return 2; fi
}

cmd_serve() {
    echo "Servir os dispositivos desta máquina pelo cabo"
    # Sem --fetch, sem --roda e sem binário ao lado: baixa do gateway da faixa (no shared, é quem roda o offer).
    if [ -z "$fetch" ] && [ -z "$roda" ] && [ ! -x "$here/roda" ] && [ ! -x "$root/build/roda" ]; then
        default_fetch
        [ -n "$fetch" ] && echo "  ...sem binário aqui; baixando de $fetch (o offer do notebook)"
    fi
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
    [ -x "$roda" ] || { miss "sem o binário $roda e sem gateway $net.x para baixar (use --fetch http://IP:$http_port)"; finish ""; }
    [ -f "$key" ] || { miss "sem a chave $key"; finish ""; }

    wait_mine
    if [ -z "$mine" ]; then
        miss "nenhum IP $net.x nesta máquina; no notebook: make link-up (ou aqui: sh link.sh apply --role server)"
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
    exec "$roda" serve --listen "$mine:$port" --key-file "$key" --idle-timeout-s "$idle_timeout_s"
}

# 0 se é uma sessão ao vivo do Ubuntu. O pendrive atual dá boot por /casper/vmlinuz sem escrever boot=casper
# (já enganou este teste); por isso vale também o sistema montado de /cdrom ou /rofs.
is_live() {
    grep -qE 'boot=casper|/casper/' "${RODA_LINK_CMDLINE:-/proc/cmdline}" 2>/dev/null ||
        awk '$2 == "/cdrom" || $2 == "/rofs" { f = 1 } END { exit !f }' "${RODA_LINK_MOUNTS:-/proc/mounts}" 2>/dev/null
}

# Base de download: --fetch, senão o gateway da faixa na --http-port. Deixa em $fetch (vazio se não achou).
default_fetch() {
    [ -n "$fetch" ] && return
    gw=$(ip -4 route show default 2>/dev/null | awk -v p="$net." '$1 == "default" && index($3, p) == 1 { print $3; exit }')
    [ -n "$gw" ] && fetch=http://$gw:$http_port
}

wait_mine() { # espera um IP da faixa por --wait segundos; deixa em $mine
    mine=$(addr_in_net "")
    i=0
    while [ -z "$mine" ] && [ $i -lt $wait_s ]; do
        [ $i -eq 0 ] && echo "  ...esperando um IP $net.x (até $wait_s s)"
        sleep 1; i=$((i + 1)); mine=$(addr_in_net "")
    done
}

cmd_accept() {
    echo "Aceitar o notebook por SSH (D-020)"
    if ! is_live && [ $yes -eq 0 ]; then
        miss "isto não é uma sessão ao vivo: instalar um servidor SSH aqui ficaria permanente; só com --yes"
        finish ""
    fi
    wait_mine
    [ -n "$mine" ] || { miss "nenhum IP $net.x; no notebook: make link-up"; finish ""; }
    ok "IP do cabo: $mine"
    default_fetch
    [ -n "$fetch" ] || { miss "sem gateway $net.x para baixar a chave; use --fetch http://IP:$http_port"; finish ""; }
    download "$fetch/roda-ssh.pub" roda-ssh.pub && download "$fetch/SHA256SUMS" SHA256SUMS ||
        { miss "não baixou de $fetch (o offer do notebook está rodando?)"; finish ""; }
    grep ' roda-ssh.pub$' SHA256SUMS | sha256sum -c - >/dev/null 2>&1 ||
        { miss "a soma da chave SSH não confere; baixe de novo"; finish ""; }
    pub=$(cat roda-ssh.pub)
    case $pub in "ssh-ed25519 "*) ok "chave do notebook baixada e conferida" ;; *) miss "roda-ssh.pub não é uma chave ed25519"; finish "" ;; esac

    if ! have sshd && [ ! -x /usr/sbin/sshd ]; then
        echo "  ...instalando o openssh-server (sudo; só nesta sessão ao vivo)"
        sudo apt-get update -qq >/dev/null 2>&1
        sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq openssh-server >/dev/null 2>&1 ||
            { miss "apt-get install openssh-server falhou (sem internet? no notebook: apply --share-internet)"; finish ""; }
    fi
    ok "openssh-server presente"

    mkdir -p "$HOME/.ssh" && chmod 700 "$HOME/.ssh" || exit 1
    ak=$HOME/.ssh/authorized_keys
    grep -qF "$pub" "$ak" 2>/dev/null || printf 'restrict %s\n' "$pub" >> "$ak"
    chmod 600 "$ak"
    ok "só a chave do RODA autorizada (restrict) em $ak"

    dir=${RODA_LINK_SSHD_DIR:-/etc/ssh/sshd_config.d}
    printf 'ListenAddress %s\nPasswordAuthentication no\nKbdInteractiveAuthentication no\nAllowUsers %s\n' "$mine" "$(id -un)" |
        sudo tee "$dir/roda-link.conf" >/dev/null || { miss "não gravou $dir/roda-link.conf"; finish ""; }
    # O sshd_config do ao vivo é mínimo (só "PasswordAuthentication yes") e não inclui a pasta .d: sem o Include
    # no TOPO (no sshd vale o primeiro valor lido), o arquivo acima seria ignorado. Já aconteceu no desktop.
    main=${RODA_LINK_SSHD_CONFIG:-/etc/ssh/sshd_config}
    grep -q "^Include $dir/\*.conf" "$main" 2>/dev/null ||
        sudo sed -i "1i Include $dir/*.conf" "$main" || { miss "não pôs o Include em $main"; finish ""; }
    sudo systemctl daemon-reload >/dev/null 2>&1
    sudo systemctl restart ssh.socket >/dev/null 2>&1 || sudo systemctl restart ssh >/dev/null 2>&1 ||
        { miss "não reiniciou o ssh"; finish ""; }
    sudo systemctl restart ssh.service >/dev/null 2>&1
    # Confere o que o sshd usa de fato; se não for o prometido em D-020, desliga em vez de deixar aberto.
    eff=$(sudo sshd -T 2>/dev/null)
    if printf '%s\n' "$eff" | grep -qx "passwordauthentication no" &&
       [ "$(printf '%s\n' "$eff" | sed -n 's/^listenaddress //p' | tr '\n' ' ')" = "$mine:22 " ]; then
        ok "SSH escutando só em $mine:22, sem senha (conferido com sshd -T)"
    else
        sudo systemctl stop ssh.socket ssh.service >/dev/null 2>&1
        miss "o sshd não ficou como pedido (só $mine:22, sem senha); desliguei o SSH. Efetivo: $(printf '%s\n' "$eff" | grep -E '^(passwordauthentication|listenaddress)' | tr '\n' ' ')"
        finish ""
    fi
    finish "pronto: o notebook assume daqui (make link-remote lá; usuário $(id -un))"
}

# ---------------------------------------------------------------- alvo: a rotina do desktop a cada boot (D-040)
drm=${RODA_LINK_DRM:-/sys/class/drm}

# Caminhos do nível de energia das placas AMD (vendor 0x1002), um por linha; nada se não houver.
amd_power_files() {
    for f in "$drm"/card*/device/power_dpm_force_performance_level; do
        [ -f "$f" ] || continue
        [ "$(cat "$(dirname "$f")/vendor" 2>/dev/null)" = 0x1002 ] && printf '%s\n' "$f"
    done
    return 0
}

# Nível de energia que o `alvo` guarda para o `desfazer`: um arquivo só do usuário (modo 600) em $XDG_RUNTIME_DIR ou /tmp, com linhas "<arquivo do nível> <nível>".
state_file=${RODA_LINK_STATE:-${XDG_RUNTIME_DIR:-/tmp}/roda-alvo-power.state}

# 0 se $1 é um nível que o amdgpu aceita (a lista fechada: o que vem do arquivo de estado nunca vira comando sem passar por aqui).
valid_level() {
    case $1 in auto|low|high|manual|profile_standard|profile_min_sclk|profile_min_mclk|profile_peak) return 0 ;; esac
    return 1
}

# O arquivo de estado só vale se é um arquivo comum, **nosso** e não um link simbólico (o conteúdo alimenta um `sudo tee`).
state_ok() { [ -f "$state_file" ] && [ ! -L "$state_file" ] && [ -O "$state_file" ]; }

# Imprime o nível guardado para o arquivo $1, ou nada (sem estado, estado não confiável ou nível fora da lista fechada).
saved_level() {
    state_ok || return 0
    lvl=$(awk -v p="$1" '$1 == p { print $2; exit }' "$state_file" 2>/dev/null)
    valid_level "$lvl" && printf '%s' "$lvl"
    return 0
}

# Guarda o nível de antes de $1 (o primeiro vence: rodar o alvo de novo não apaga o original).
remember_level() {
    [ -z "$(saved_level "$1")" ] || return 0
    [ ! -L "$state_file" ] || return 1
    ( umask 077; printf '%s %s\n' "$1" "$2" >> "$state_file" )
}

# Põe `high` nas placas AMD que ainda não estão nele, guardando o nível de antes. Mostra o comando e o desfazer, pergunta uma vez, confere a leitura.
set_amd_power_high() {
    todo=
    for f in $(amd_power_files); do
        cur=$(cat "$f" 2>/dev/null)
        if [ "$cur" = high ]; then ok "$f já está em high"; else todo="$todo $f"; fi
    done
    [ -n "$todo" ] || return 0
    for f in $todo; do cmd "echo high | sudo tee $f     # atual: $(cat "$f" 2>/dev/null) (guardado para o desfazer)"; done
    confirm "Pôr em high?" || { miss "a energia não foi mudada (sem confirmação); antes: rode de novo e confirme, ou use --yes"; return 1; }
    for f in $todo; do
        valid_level "$(cat "$f" 2>/dev/null)" && remember_level "$f" "$(cat "$f")"
        echo high | sudo tee "$f" >/dev/null 2>&1
        if [ "$(cat "$f" 2>/dev/null)" = high ]; then ok "$f em high"
        else miss "$f não ficou em high; rode você: echo high | sudo tee $f"; fi
    done
    [ $missing -eq 0 ]
}

# Devolve cada placa AMD ao nível guardado (ou `auto`, o padrão de D-040, se não há nível guardado). Só toca nas placas que o sistema lista agora.
restore_amd_power() {
    todo=
    for f in $(amd_power_files); do
        cur=$(cat "$f" 2>/dev/null); tgt=$(saved_level "$f"); [ -n "$tgt" ] || tgt=auto
        if [ "$cur" = "$tgt" ]; then ok "$f já está em $tgt"; else todo="$todo $f"; fi
    done
    if [ -n "$todo" ]; then
        for f in $todo; do
            tgt=$(saved_level "$f")
            if [ -n "$tgt" ]; then cmd "echo $tgt | sudo tee $f     # o nível de antes, guardado pelo alvo"
            else cmd "echo auto | sudo tee $f     # sem nível guardado: o padrão (D-040)"; fi
        done
        confirm "Voltar a energia?" || { miss "a energia não foi devolvida (sem confirmação); antes: rode de novo e confirme, ou use --yes"; return 1; }
        for f in $todo; do
            tgt=$(saved_level "$f"); [ -n "$tgt" ] || tgt=auto
            echo "$tgt" | sudo tee "$f" >/dev/null 2>&1
            if [ "$(cat "$f" 2>/dev/null)" = "$tgt" ]; then ok "$f em $tgt"
            else miss "$f não voltou a $tgt; rode você: echo $tgt | sudo tee $f"; fi
        done
        [ $missing -eq 0 ] || return 1
    fi
    state_ok && rm -f "$state_file"
    return 0
}

cmd_alvo() {
    if [ $alvo_undo -eq 1 ]; then alvo_desfazer; return; fi
    echo "Rotina do alvo a cada boot (D-040): IP fixo, energia no máximo e emprestar a placa"
    if ! is_live && [ $yes -eq 0 ]; then
        miss "isto não é uma sessão ao vivo: o sudo para o IP fixo e a energia só está autorizado no desktop ao vivo (D-040); antes: use --yes se você tem certeza (muda esta máquina até reiniciar a rede)"
        finish ""
    fi
    echo "1. IP fixo $want/24, gateway e DNS $other"
    find_iface
    [ -n "$iface" ] || { miss "sem porta de cabo escolhida; antes: ligue o cabo (confira com make link no notebook) ou use --iface"; finish ""; }
    if [ "$(addr_in_net "$iface")" = "$want" ]; then
        ok "$iface já tem $want"
    else
        nm=0; nm_manages && nm=1
        if [ $nm -eq 1 ]; then
            cmd "sudo nmcli connection add type ethernet ifname $iface con-name $conn autoconnect no \\"
            cmd "     ipv4.method manual ipv4.addresses $want/24 ipv4.gateway $other ipv4.dns $other ipv6.method ignore"
            cmd "sudo nmcli connection up $conn"
            cmd "desfazer: sh link.sh alvo desfazer   (ou: sudo nmcli connection delete $conn)"
        else
            cmd "sudo ip addr add $want/24 dev $iface"
            cmd "desfazer: sh link.sh alvo desfazer   (ou: sudo ip addr del $want/24 dev $iface)"
        fi
        confirm "Aplicar o IP fixo?" || { miss "o IP fixo não foi aplicado (sem confirmação); antes: rode de novo e confirme, ou use --yes"; finish ""; }
        if [ $nm -eq 1 ]; then
            nmc="sudo nmcli"; nm_extra="ipv4.gateway $other ipv4.dns $other"
            nm_apply || { miss "o IP $want não chegou em $iface; veja: nmcli connection show $conn"; finish ""; }
        else
            sudo ip addr add "$want/24" dev "$iface" || { miss "sudo ip addr add falhou em $iface"; finish ""; }
        fi
        ok "$iface com $want"
    fi

    echo "2. Energia das placas no máximo (D-040)"
    if [ -z "$(amd_power_files)" ]; then
        warn "nenhuma placa AMD com nível de energia em $drm; NVIDIA e Intel: o caminho ainda está a conferir (D-040), nada foi aplicado"
    else
        set_amd_power_high || finish ""
        warn "só a AMD tem o caminho medido (H-042); NVIDIA e Intel: a conferir, nada foi aplicado"
    fi

    echo "3. Emprestar a placa (para desfazer tudo isto: sh link.sh alvo desfazer)"
    cmd_serve
}

alvo_desfazer() {
    echo "Desfazer a rotina do alvo (D-040)"
    echo "1. Energia de volta ao nível de antes (ou auto, se não houver nível guardado)"
    if [ -z "$(amd_power_files)" ]; then ok "nenhuma placa AMD com nível de energia: nada a voltar"
    else restore_amd_power || finish ""; fi
    echo "2. Conexão $conn"
    if ! have nmcli; then ok "nmcli ausente: não há conexão do NetworkManager para apagar"
    elif ! nm_has_conn; then ok "a conexão $conn não existe"
    else
        cmd "sudo nmcli connection delete $conn     # a porta volta à conexão de antes"
        confirm "Apagar a conexão $conn?" || { miss "a conexão não foi apagada (sem confirmação); antes: rode de novo e confirme, ou use --yes"; finish ""; }
        sudo nmcli connection delete "$conn" >/dev/null 2>&1 && ok "conexão $conn apagada" ||
            miss "o NetworkManager recusou; rode você: sudo nmcli connection delete $conn"
    fi
    echo "3. roda serve nesta máquina"
    act=1; netre=$(printf '%s' "$net" | sed 's/\./\\./g')
    stop_proc "roda serve na faixa $net.x" "[r]oda serve --listen $netre\\."
    finish "tudo desfeito (o SSH do accept, se houve, some com a sessão ao vivo)"
}

# ssh com a chave própria, sem perguntar nada, sem conferir o host (sessão ao vivo; D-020). As opções vão como
# argumentos separados: o caminho do projeto pode ter espaço ("Área de trabalho"; já quebrou).
rsh() {
    ssh -i "$ssh_key" -o IdentitiesOnly=yes -o BatchMode=yes -o ConnectTimeout=5 -o StrictHostKeyChecking=no \
        -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR "$ssh_user@$other" "$@"
}

# Acha a porta, o IP desta máquina e a outra ponta, para remote e halt. 0 = achou tudo.
locate_peer() {
    find_iface
    [ -n "$iface" ] || return 1
    mine=$(addr_in_net "$iface")
    [ -n "$mine" ] || { miss "$iface sem IP $net.x; antes: make link-up"; return 1; }
    find_peer
    ok "esta máquina: $mine; a outra: $other"
    ssh_key=${RODA_LINK_SSH_KEY:-$root/$ssh_key_name}
    [ -f "$ssh_key" ] || { miss "sem $ssh_key; rode make link-offer (cria a chave e a serve ao desktop)"; return 1; }
    if ! rsh true >/dev/null 2>&1; then
        miss "o SSH de $ssh_user@$other não aceitou; no desktop, uma vez: cd && wget -qO link.sh http://$mine:$http_port/link.sh && sh link.sh accept"
        cmd "(com o offer rodando aqui: make link-offer)"
        return 1
    fi
    ok "SSH em $ssh_user@$other"
}

cmd_remote() {
    echo "Comandar o desktop por SSH (D-020)"
    locate_peer || finish ""
    pick_roda
    [ -x "$roda" ] || { miss "sem o binário $roda (rode make)"; finish ""; }
    [ -f "$key" ] || { miss "sem a chave $key (make keygen)"; finish ""; }
    kit=$(mktemp -d) || exit 1
    trap 'rm -rf "$kit"' EXIT
    cp "$roda" "$kit/roda" && cp "$0" "$kit/link.sh" && cp "$key" "$kit/roda.key" || exit 1
    tar -C "$kit" -cf - roda roda.key link.sh |
        rsh 'mkdir -p roda && tar -C roda -xf - && chmod 600 roda/roda.key && chmod +x roda/roda' ||
        { miss "não enviou os arquivos por SSH"; finish ""; }
    ok "enviados roda, roda.key e link.sh para ~/roda"
    rsh 'pkill -f "[r]oda serve" >/dev/null 2>&1; true'
    # Só o nohup vai para o fundo, já sem a saída da sessão: com "cd roda && nohup ... &" o shell manda o grupo
    # inteiro para um subshell que segura a saída do SSH, e o ssh daqui espera para sempre (já travou).
    rsh "cd roda || exit 1; nohup sh link.sh serve --port $port --net $net --idle-timeout-s $idle_timeout_s > serve.log 2>&1 < /dev/null &" ||
        { miss "não iniciou o serve remoto"; finish ""; }
    echo "  ...serve iniciado lá (info e selftest primeiro); esperando $other:$port (até $remote_wait_s s)"
    i=0
    while ! reach "$other" "$port" && [ $i -lt $remote_wait_s ]; do sleep 1; i=$((i + 1)); done
    echo "--- serve.log do desktop ---"
    rsh 'cat roda/serve.log' | sed 's/^/  | /'
    echo "----------------------------"
    reach "$other" "$port" || { miss "a porta $other:$port não abriu (veja o log acima)"; finish ""; }
    ok "o roda serve do desktop aceita conexão em $other:$port"
    peer=$other
    echo
    echo "Próximo passo (aqui no notebook):"
    echo "  make info     REMOTE=$other:$port KEY=$key"
    echo "  make selftest REMOTE=$other:$port KEY=$key"
    echo "  make bench    REMOTE=$other:$port KEY=$key DEVICE=remote:N"
    echo "  make spread   REMOTE=$other:$port KEY=$key ARGS=--gpu-only"
    echo "  make link-halt               # para o serve do desktop"
    finish "desktop emprestando"
}

# Roda um comando no desktop e sai com o código dele (os passos de rede vão para a saída de erro). $1 = o comando.
cmd_desk() {
    locate_peer >&2 || finish "" >&2
    rsh "$1"
    exit $?
}

# Envia arquivos para ~/roda/ no desktop, um por vez, pela entrada do ssh (o desktop ao vivo não tem sftp, então scp não serve).
cmd_push() {
    echo "Enviar ao desktop (~/roda/)"
    locate_peer || finish ""
    for f in "$@"; do
        [ -f "$f" ] || { miss "$f não existe"; continue; }
        b=$(basename "$f")
        case $b in *[!A-Za-z0-9._-]*) miss "$b: nome com caractere fora de A-Z a-z 0-9 . _ - (renomeie)"; continue ;; esac
        if [ -x "$f" ]; then mode=755; else mode=644; fi
        if rsh "mkdir -p roda && cat > roda/$b && chmod $mode roda/$b" < "$f"; then ok "$f -> ~/roda/$b"
        else miss "não enviou $f"; fi
    done
    finish "enviado"
}

cmd_halt() {
    echo "Parar o serve do desktop"
    locate_peer || finish ""
    if rsh 'pkill -f "[r]oda serve"' >/dev/null 2>&1; then ok "roda serve parado em $other"
    else ok "nenhum roda serve rodando em $other"; fi
    finish "parado"
}

# Espera a porta de cabo chegar ao estado $1 (1 = com sinal; 0 = sem). 0 = chegou em até $drop_wait_s s.
wait_carrier() {
    i=0
    while [ $i -lt $drop_wait_s ]; do
        c=$(carrier_of "$iface")
        if [ "$1" = 1 ]; then [ "$c" = 1 ] && return 0; else [ "$c" != 1 ] && return 0; fi
        sleep 1; i=$((i + 1))
    done
    return 1
}

cmd_droptest() {
    echo "Teste de queda do cabo (Fase 4, passo 4)"
    locate_peer || finish ""
    pick_roda
    [ -x "$roda" ] || { miss "sem o binário $roda (rode make)"; finish ""; }
    [ -f "$key" ] || { miss "sem a chave $key"; finish ""; }
    reach "$other" "$port" || { miss "o roda serve não responde em $other:$port; antes: make link-remote"; finish ""; }
    # A GPU do outro lado: o primeiro remote:N que é uma GPU de verdade; sem nenhuma, remote:0.
    dev=$("$roda" --remote "$other:$port" --key-file "$key" info 2>/dev/null | awk '
        /^  [a-z0-9]+:[0-9]+ / { id = $1 }
        /type=/ { if (id ~ /^remote/ && $0 ~ /type=(discrete_gpu|integrated_gpu)/) { print id; exit } }')
    dev=${dev:-remote:0}
    ok "dispositivo do teste: $dev"

    work=$(mktemp -d) || exit 1
    bench_pid=
    trap '[ -n "$bench_pid" ] && kill "$bench_pid" 2>/dev/null; rm -rf "$work"' EXIT
    # Vigia no desktop: uma linha por segundo com hora, sinal da porta de cabo e conexões abertas no serve.
    cat > "$work/watch.sh" <<WATCH
#!/bin/sh
ifc=\$(ip -4 -o addr show | awk -v p="$net." '{ a = \$4; if (index(a, p) == 1) { print \$2; exit } }')
i=0
while [ \$i -lt 600 ]; do
    echo "\$(date +%s) \$(cat /sys/class/net/\$ifc/carrier 2>/dev/null || echo 0) \$(ss -Htn state established "( sport = :$port )" | wc -l)"
    sleep 1; i=\$((i + 1))
done
WATCH
    rsh 'mkdir -p roda && cat > roda/watch.sh' < "$work/watch.sh" || { miss "não enviou o vigia ao desktop"; finish ""; }
    # O vigia anterior é parado pelo PID que ele deixou, nunca por `pkill -f`: o nome dele aparece na própria linha deste
    # comando (`nohup sh watch.sh`), e o pkill mataria o shell remoto que o executa (já aconteceu: "não iniciou o vigia").
    rsh 'cd roda || exit 1; [ -f watch.pid ] && kill "$(cat watch.pid)" 2>/dev/null; nohup sh watch.sh > drop.log 2>&1 < /dev/null & echo $! > watch.pid' ||
        { miss "não iniciou o vigia no desktop"; finish ""; }

    "$roda" --remote "$other:$port" --key-file "$key" bench --device "$dev" --repeat 500 > "$work/bench.log" 2>&1 &
    bench_pid=$!
    sleep 3 # o bench conecta e começa a enviar antes do pedido de puxar o cabo
    kill -0 "$bench_pid" 2>/dev/null || { miss "o bench remoto terminou antes do teste: $(tail -n 2 "$work/bench.log")"; finish ""; }
    echo
    echo "  >>> PUXE O CABO DE REDE AGORA (de qualquer uma das pontas) <<<"
    wait_carrier 0 || { miss "o cabo não foi puxado em $drop_wait_s s"; finish ""; }
    t0=$(date +%s)
    echo "  ...cabo fora; esperando o cliente desistir"
    i=0
    while kill -0 "$bench_pid" 2>/dev/null && [ $i -lt $((drop_limit_s + 30)) ]; do sleep 1; i=$((i + 1)); done
    if kill -0 "$bench_pid" 2>/dev/null; then
        miss "o cliente continuou esperando mais de $((drop_limit_s + 30)) s depois da queda (travou)"
    else
        wait "$bench_pid"; rc=$?
        client_s=$(($(date +%s) - t0))
        last=$(grep -iE 'device_lost|timeout|lost|error' "$work/bench.log" | tail -n 1)
        if [ $rc -eq 0 ]; then miss "o bench terminou com sucesso apesar da queda (o cabo saiu mesmo?)"
        elif [ $client_s -le $drop_limit_s ]; then ok "cliente desistiu em $client_s s, código $rc: ${last:-sem mensagem}"
        else miss "cliente demorou $client_s s para desistir (teto $drop_limit_s s): ${last:-sem mensagem}"; fi
    fi
    bench_pid=

    while [ $(($(date +%s) - t0)) -lt $hold_s ]; do
        printf '  ...mantenha o cabo fora: faltam %s s   \r' "$((hold_s - ($(date +%s) - t0)))"; sleep 1
    done
    echo
    echo "  >>> RECOLOQUE O CABO AGORA <<<"
    wait_carrier 1 || { miss "o cabo não voltou em $drop_wait_s s"; finish ""; }
    echo "  ...cabo de volta; religando a rede"
    if have nmcli && nm_has_conn; then nmcli connection up "$conn" >/dev/null 2>&1 || warn "o NetworkManager não reativou a $conn"; fi
    i=0
    while [ $i -lt $drop_wait_s ]; do
        [ -n "$(addr_in_net "$iface")" ] && { find_peer; rsh true >/dev/null 2>&1 && break; }
        sleep 1; i=$((i + 1))
    done
    [ $i -lt $drop_wait_s ] || { miss "a rede ou o SSH do desktop não voltaram em $drop_wait_s s (make link-up)"; finish ""; }
    ok "rede de volta; desktop em $other"

    # O que o vigia anotou: quando o sinal caiu lá e quando o serve ficou sem conexões.
    rsh '[ -f roda/watch.pid ] && kill "$(cat roda/watch.pid)" 2>/dev/null; rm -f roda/watch.pid; cat roda/drop.log' > "$work/drop.log" 2>/dev/null
    verdict=$(awk '
        down == 0 && $2 != 1 { down = $1; before = prev }
        down != 0 && cut == 0 && $3 == 0 { cut = $1 }
        { prev = $3 }
        END {
            if (down == 0) print "nodown";
            else if (before + 0 < 1) print "noconn";
            else if (cut == 0) print "stuck";
            else print cut - down
        }' "$work/drop.log")
    case $verdict in
        nodown) miss "o vigia do desktop não viu o cabo cair (log vazio ou cortado)" ;;
        noconn) warn "não havia conexão aberta no serve quando o cabo caiu: o lado do servidor ficou sem medição" ;;
        stuck) miss "o servidor NÃO soltou a conexão com o cabo fora (ficou presa: sem keepalive no binário do desktop?)" ;;
        *) if [ "$verdict" -le $drop_limit_s ]; then ok "servidor soltou a conexão em $verdict s depois da queda"
           else miss "servidor levou $verdict s para soltar a conexão (teto $drop_limit_s s)"; fi ;;
    esac
    if rsh 'pgrep -f "[r]oda serve"' >/dev/null 2>&1; then ok "o roda serve do desktop continua de pé"
    else miss "o roda serve do desktop morreu com a queda"; fi
    if "$roda" --remote "$other:$port" --key-file "$key" selftest --device "$dev" > "$work/self.log" 2>&1; then
        ok "sessão nova depois da queda: selftest de $dev passou"
    else
        miss "sessão nova falhou: $(tail -n 2 "$work/self.log")"
    fi
    finish "queda tratada dos dois lados"
}

# ---------------------------------------------------------------- guide: o passo a passo (só leitura)
# Imprime "[ok]" ou "[  ]" e o texto; $1 = 0 (feito) ou 1 (falta).
step() { # feito número texto
    if [ "$1" -eq 0 ]; then printf '  [ok] %s. %s\n' "$2" "$3"; else printf '  [  ] %s. %s\n' "$2" "$3"; fi
}
# Porta de cabo com sinal, em silêncio: deixa em $iface (vazio se não achou ou se são várias).
quiet_iface() {
    [ -n "$iface" ] && return
    cands=
    for d in "$sys"/*; do [ -d "$d" ] && is_wired "$d" && [ "$(carrier_of "${d##*/}")" = 1 ] && cands="$cands ${d##*/}"; done
    set -- $cands
    [ $# -eq 1 ] && iface=$1
    return 0
}

guide_target() {
    echo "Passo a passo: esta máquina EMPRESTA a GPU (alvo, sessão ao vivo)"
    echo "A ORIGEM (a máquina que usa a GPU daqui) tem de estar pronta ANTES: nada daqui tenta enviar nem receber sem ela."
    echo
    pick_roda
    have_bin=1; [ -x "$roda" ] || have_bin=0
    have_key=1; [ -f "$key" ] || have_key=0
    quiet_iface
    mine=; [ -n "$iface" ] && mine=$(addr_in_net "$iface")
    step $((1 - have_bin)) 1 "o binário do RODA está aqui ($roda)"
    step $((1 - have_key)) 2 "a chave $key está aqui"
    sig=1; [ -n "$iface" ] && sig=0
    step $sig 3 "cabo de rede com sinal${iface:+ em $iface}"
    ip_ok=1; [ -n "$mine" ] && ip_ok=0
    step $ip_ok 4 "IP da faixa $net.x${mine:+ ($mine)}"
    step 1 5 "serve: info, selftest e depois o roda serve"
    echo
    if [ $have_bin -eq 0 ] || [ $have_key -eq 0 ]; then
        echo "Falta o binário ou a chave. Pelo pendrive preparado no notebook (make usb):"
        echo "  sh /media/ubuntu/<nome do pendrive>/roda-kit/roda-auto.sh"
        echo "Ou, com o notebook já oferecendo (nele: make link-offer), a linha que ele imprimiu:"
        echo "  cd && wget -qO link.sh http://$net.2:$http_port/link.sh && sh link.sh serve"
    elif [ $sig -ne 0 ]; then
        echo "Ligue o cabo nas duas pontas e rode de novo: sh $0 guide"
    elif [ $ip_ok -ne 0 ]; then
        echo "Sem IP em $net.x: o notebook precisa estar com o passo 4 dele feito (make connect, lá). Depois: sh $0 serve"
    else
        echo "Pronto: sh $0 serve"
    fi
    exit 0
}

cmd_guide() {
    is_live && [ -z "$role_given" ] && guide_target
    [ "$role" = server ] && guide_target
    echo "Passo a passo: esta máquina USA a GPU da outra (origem)"
    echo "Uma máquina só precisa ficar pronta antes da outra: esta (origem). O alvo só liga depois."
    echo
    pick_roda
    have_bin=1; [ -x "$roda" ] || have_bin=0
    have_key=1; [ -f "$key" ] || have_key=0
    quiet_iface
    mine=; [ -n "$iface" ] && mine=$(addr_in_net "$iface")
    sig=1; [ -n "$iface" ] && sig=0
    ip_ok=1; [ -n "$mine" ] && ip_ok=0
    step $((1 - have_bin)) 1 "RODA compilado ($roda)"
    step $((1 - have_key)) 2 "chave da rede ($key)"
    step $sig 3 "cabo ligado nas duas pontas${iface:+ (porta $iface)}"
    step $ip_ok 4 "IP desta máquina na faixa $net.x${mine:+ ($mine)}"
    step 1 5 "o alvo ligar o pendrive (ou rodar a linha dele) e dizer \"Emprestando\""
    step 1 6 "conferir pela rede: make selftest REMOTE=<IP do alvo>:$port"
    echo
    n=0
    if [ $have_bin -eq 0 ]; then n=1; echo "AGORA (passo 1):  make          # compila; numa máquina de 8 GB: make JOBS=2"
    elif [ $have_key -eq 0 ]; then n=2; echo "AGORA (passo 2):  make keygen   # cria $key (0600); depois ela vai junto no pendrive"
    elif [ $sig -ne 0 ]; then
        n=3
        if [ -z "$iface" ] && ls "$sys" >/dev/null 2>&1; then
            echo "AGORA (passo 3):  ligue o cabo nas duas pontas (um USB-Ethernet serve); se há várias portas, make connect IFACE=<nome>"
        else
            echo "AGORA (passo 3):  ligue o cabo nas duas pontas; se há várias portas com cabo: make connect IFACE=<nome>"
        fi
    elif [ $ip_ok -ne 0 ]; then
        n=4
        echo "AGORA (passo 4):  make link-up"
        echo "                  (cria só a conexão roda-direto do NetworkManager, sem sudo; empresta IP e internet ao alvo;"
        echo "                   desfazer: make link-down; sem --share-internet, o alvo precisa de IP fixo $net.1)"
    fi
    if [ $n -ne 0 ]; then
        echo; echo "Quando fizer, rode de novo: make connect"; exit 1
    fi
    echo "ORIGEM PRONTA. Agora o alvo. Escolha UM caminho:"
    echo
    echo "  A) Alvo com pendrive (o RODA já vai nele):"
    echo "       make usb                            # lista os pendrives que servem"
    echo "       make usb ARGS='prepare --to <pasta do pendrive>'"
    echo "     Ligue o alvo com o pendrive, e nele UMA linha (o prepare imprime qual)."
    echo
    echo "  B) Alvo já ligado e com internet pelo cabo (ao vivo, sem pendrive):"
    echo "       make link-offer                # imprime a linha que o alvo digita"
    echo
    echo "Depois que o alvo disser \"Emprestando em <IP>:$port\":"
    echo "       make link                # confere cabo, IP, porta e chave"
    echo "       make selftest REMOTE=<IP>:$port KEY=$key"
    echo "       make spread   REMOTE=<IP>:$port KEY=$key ARGS=--gpu-only"
    echo "Desfazer no fim (neste computador): make link-down"
    echo
    echo "Sem cabo direto (as duas máquinas na mesma rede Wi-Fi/roteador) — NÃO testado (inferência):"
    echo "  alvo:    roda serve --listen <IP do alvo>:$port --key-file $key"
    echo "  origem:  make info REMOTE=<IP do alvo>:$port KEY=$key"
    echo "  A chave tem de ir ao alvo por pendrive; a rede não tem sigilo (D-009): só em rede em que você confia."
    exit 0
}

case $command in
    guide) cmd_guide ;;
    droptest) cmd_droptest ;;
    accept) cmd_accept ;;
    alvo) cmd_alvo ;;
    remote) cmd_remote ;;
    halt) cmd_halt ;;
    desk) cmd_desk "$1" ;;
    push) cmd_push "$@" ;;
    check|apply) cmd_check ;;
    down|status) cmd_down ;;
    offer) cmd_offer ;;
    serve) cmd_serve ;;
esac
