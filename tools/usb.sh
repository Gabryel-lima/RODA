#!/bin/sh
# usb.sh — prepara um pendrive com o RODA para a máquina-alvo (a que empresta a GPU), sem formatar nada (D-027).
#
# Comandos (o primeiro argumento que não é opção; padrão: list):
#   list     SÓ LEITURA. Mostra os discos USB removíveis, suas partições, se têm distro Linux ao vivo e se alguma
#            partição é gravável. Recusa, com o motivo, tudo que não for removível ou que contenha o sistema.
#   prepare  Copia o kit (binário, chave, link.sh, roda-auto.sh, somas e LEIA-ME) para a pasta roda-kit/ DENTRO de uma
#            partição JÁ MONTADA e gravável do pendrive (--to). Só com a ORIGEM (esta máquina) já pronta
#            (binário, chave, cabo, IP: `make connect`); senão recusa e diz o que falta. Não formata, não cria
#            partição, não escreve no disco cru, não usa sudo.
#
# Fluxo: notebook: make connect  (até "ORIGEM PRONTA")  ->  make usb  ->  make usb ARGS='prepare --to <pasta>'
#        alvo: liga com o pendrive e digita UMA linha (o prepare imprime qual): sh <pendrive>/roda-kit/roda-auto.sh
#
# Opções:
#   --to PASTA   prepare: o ponto de montagem de uma partição do pendrive (veja o list). Obrigatório.
#   --key ARQ    prepare: a chave da rede (padrão: roda.key)
#   --roda ARQ   prepare: o binário (padrão: build/roda)
#   --net A.B.C  prepare: a faixa do cabo (padrão: 192.168.50), a mesma do link.sh
#   --iface NOME prepare: porta de cabo (se houver várias com sinal)
#   -h, --help   esta ajuda
# Ambiente (só para os testes; vazio = o real): RODA_USB_LSBLK = arquivo com a saída de `lsblk -P -o NAME,KNAME,TYPE,RM,
#   HOTPLUG,TRAN,MODEL,SIZE,LABEL,FSTYPE,MOUNTPOINT,PKNAME` no lugar de rodar o lsblk; RODA_USB_MOUNTS = arquivo no lugar de
#   /proc/mounts.
# Ferramentas: sh POSIX, awk, sed, grep, lsblk, sha256sum, cp, sync.
# Saída: 0 ok; 1 recusou ou falhou (o motivo vem na saída); 2 uso errado.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)

command=
to=
key=roda.key
roda=$root/build/roda
net=192.168.50
iface=
kit_dir=roda-kit    # pasta criada dentro do pendrive
min_free_kib=65536  # espaço livre mínimo na partição, em KiB (64 MiB: o binário, a chave e os scripts)

usage_err() { echo "usb.sh: $*" >&2; exit 2; }
need_val() { [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || usage_err "$1 precisa de um valor (veja --help)"; }
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
        list|prepare) [ -z "$command" ] || usage_err "dois comandos: $command e $1"; command=$1 ;;
        --to) need_val "$@"; to=${2%/}; shift ;;
        --key) need_val "$@"; key=$2; shift ;;
        --roda) need_val "$@"; roda=$2; shift ;;
        --net) need_val "$@"; net=$2; shift ;;
        --iface) need_val "$@"; iface=$2; shift ;;
        *) usage_err "opção desconhecida: $1 (veja --help)" ;;
    esac
    shift
done
command=${command:-list}
[ "$command" = prepare ] && [ -z "$to" ] && usage_err "prepare precisa de --to <pasta do pendrive> (veja: make usb)"
[ "$command" = list ] && [ -n "$to" ] && usage_err "--to é do prepare"

have() { command -v "$1" >/dev/null 2>&1; }
lsblk_data() {
    if [ -n "${RODA_USB_LSBLK:-}" ]; then cat "$RODA_USB_LSBLK"; return; fi
    have lsblk || { echo "FALTA  lsblk: antes, instale-o: sudo apt install util-linux (sem ele não dá para saber quais discos são pendrives seguros)" >&2; return 1; }
    lsblk -P -o NAME,KNAME,TYPE,RM,HOTPLUG,TRAN,MODEL,SIZE,LABEL,FSTYPE,MOUNTPOINT,PKNAME 2>/dev/null
}
mounts=${RODA_USB_MOUNTS:-/proc/mounts}

# Analisa a saída do lsblk. Para cada DISCO imprime uma linha "D|kname|veredito|modelo|tamanho|motivo" e, para cada
# partição ou volume sob ele, "P|disco|kname|fstype|label|mountpoint|tamanho". Veredito: ok ou recusado.
# Disco aceito = TYPE=disk, TRAN=usb, RM=1 e NENHUM descendente (partição, LVM, cripto) montado num caminho do sistema.
# A cadeia de pais (PKNAME) é seguida até o disco: um volume LVM fica DOIS níveis abaixo (já enganaria um teste raso).
analyze() {
    awk '
    function val(k,   m, r) {
        r = "(^| )" k "=\"[^\"]*\""
        if (!match($0, r)) return ""
        m = substr($0, RSTART, RLENGTH); sub(/^ ?[A-Z]+="/, "", m); sub(/"$/, "", m)
        gsub(/\\x20/, " ", m); return m
    }
    function sysmount(m) {
        return (m == "/" || m == "/boot" || m == "/boot/efi" || m == "/home" || m == "/usr" || m == "/var" || m == "/etc" ||
                m == "/cdrom" || m == "/rofs" || m == "/target" || m == "[SWAP]" || m ~ /^\/boot\// || m ~ /^\/snap\//)
    }
    function top(k,   g) { g = 0; while (par[k] != "" && g++ < 16) k = par[k]; return k }
    { n++; nm[n] = val("KNAME"); ty[n] = val("TYPE"); rm[n] = val("RM"); tr[n] = val("TRAN"); md[n] = val("MODEL")
      sz[n] = val("SIZE"); lb[n] = val("LABEL"); fs[n] = val("FSTYPE"); mp[n] = val("MOUNTPOINT"); par[nm[n]] = val("PKNAME") }
    END {
        for (i = 1; i <= n; i++) if (ty[i] == "loop" || ty[i] == "rom") continue
        else if (ty[i] != "disk") { d = top(nm[i]); if (sysmount(mp[i])) sys[d] = sys[d] " " mp[i] }
        else if (sysmount(mp[i])) sys[nm[i]] = sys[nm[i]] " " mp[i]
        for (i = 1; i <= n; i++) {
            if (ty[i] != "disk" || nm[i] ~ /^(zram|ram)/) continue
            why = ""
            if (tr[i] != "usb") why = "não é USB (" (tr[i] == "" ? "sem transporte" : tr[i]) ")"
            else if (rm[i] != "1") why = "não é removível (RM=0): é um SSD/HD externo, não um pendrive"
            else if (sys[nm[i]] != "") why = "contém o sistema em uso (montado em" sys[nm[i]] ")"
            printf "D|%s|%s|%s|%s|%s\n", nm[i], why == "" ? "ok" : "recusado", md[i] == "" ? "?" : md[i], sz[i], why
            for (j = 1; j <= n; j++) if (ty[j] != "disk" && ty[j] != "loop" && top(nm[j]) == nm[i])
                printf "P|%s|%s|%s|%s|%s|%s\n", nm[i], nm[j], fs[j], lb[j], mp[j], sz[j]
        }
    }'
}

# 0 se $1 é um tipo de sistema de arquivos em que dá para gravar sem formatar.
writable_fs() { case $1 in vfat|exfat|ext2|ext3|ext4|ntfs|ntfs3|f2fs|btrfs|xfs) return 0 ;; esac; return 1; }
# 0 se $1 está montado como leitura e escrita segundo /proc/mounts.
mounted_rw() {
    awk -v m="$1" '{ p = $2; gsub(/\\040/, " ", p) } p == m { n = split($4, o, ","); for (i = 1; i <= n; i++) if (o[i] == "rw") f = 1 } END { exit !f }' "$mounts" 2>/dev/null
}

cmd_list() {
    data=$(lsblk_data) || exit 1
    res=$(printf '%s\n' "$data" | analyze)
    echo "Discos USB (só leitura; nada é gravado):"
    found=0
    printf '%s\n' "$res" | awk -F'|' '$1 == "D" && $3 == "ok" { f = 1 } END { exit !f }' && found=1
    if [ $found -eq 0 ]; then
        echo "  nenhum pendrive removível encontrado. Espete-o e confira se o gerenciador de arquivos o montou (ou: lsblk)."
    fi
    printf '%s\n' "$res" | while IFS='|' read -r tag a b c d e f; do
        case $tag in
            D) [ "$b" = ok ] || continue
               echo; echo "  /dev/$a  $c  $d" ;;
            P) disk_ok=$(printf '%s\n' "$res" | awk -F'|' -v k="$a" '$1 == "D" && $2 == k { print $3 }')
               [ "$disk_ok" = ok ] || continue
               # P|disco|kname|fstype|label|montagem|tamanho  ->  a=disco b=kname c=fstype d=label e=montagem f=tamanho
               case $c in iso9660|squashfs) kind="distro ao vivo (somente leitura: não dá para gravar aqui)" ;;
                   *) if [ -z "$e" ]; then kind="não montada (monte-a no gerenciador de arquivos)"
                      elif writable_fs "$c" && mounted_rw "$e"; then kind="GRAVÁVEL: serve para o kit  -> make usb ARGS='prepare --to $e'"
                      else kind="montada, mas não serve (sistema de arquivos '${c:-?}' ou somente leitura)"; fi ;;
               esac
               printf '      %-9s %-8s %-14s %s  %s\n' "$b" "${c:--}" "${d:--}" "${e:-(sem montagem)}" "$f" | sed 's/  *$//'
               echo "                -> $kind" ;;
        esac
    done
    refused=$(printf '%s\n' "$res" | awk -F'|' '$1 == "D" && $3 == "recusado" { printf "  /dev/%s  %s %s: %s\n", $2, $4, $5, $6 }')
    if [ -n "$refused" ]; then echo; echo "Recusados (por segurança, nunca recebem nada daqui):"; printf '%s\n' "$refused"; fi
    echo
    echo "Um pendrive só com a distro (ISO gravada) não tem onde gravar o kit: use um SEGUNDO pendrive pequeno, em FAT32/exFAT/ext4,"
    echo "como em docs/pendrive.md. Este script nunca formata nem cria partição (D-027)."
}

# Imprime o veredito para o ponto de montagem $to: "ok|<disco>" ou "no|<motivo>".
verdict() {
    data=$(lsblk_data) || { echo "no|lsblk indisponível"; return; }
    res=$(printf '%s\n' "$data" | analyze)
    disk=$(printf '%s\n' "$res" | awk -F'|' -v m="$to" '$1 == "P" && $6 == m { print $2; exit }')
    if [ -z "$disk" ]; then echo "no|'$to' não é uma partição montada de um disco USB removível (rode: make usb)"; return; fi
    v=$(printf '%s\n' "$res" | awk -F'|' -v k="$disk" '$1 == "D" && $2 == k { print $3 "|" $6; exit }')
    if [ "${v%%|*}" != ok ]; then echo "no|/dev/$disk recusado: ${v#*|}"; return; fi
    fs=$(printf '%s\n' "$res" | awk -F'|' -v m="$to" '$1 == "P" && $6 == m { print $4; exit }')
    writable_fs "$fs" || { echo "no|'$to' tem o sistema de arquivos '${fs:-?}', que não é gravável aqui (precisa de FAT32/exFAT/ext4...)"; return; }
    mounted_rw "$to" || { echo "no|'$to' está montado como somente leitura"; return; }
    echo "ok|$disk"
}

cmd_prepare() {
    echo "Preparar o pendrive em $to"
    v=$(verdict)
    if [ "${v%%|*}" != ok ]; then echo "  RECUSADO  ${v#*|}"; exit 1; fi
    ok_disk=${v#*|}
    echo "  OK        /dev/$ok_disk é um disco USB removível, sem o sistema, e '$to' é gravável"
    # A ORIGEM primeiro: o alvo não pode ligar esperando uma máquina que ainda não está pronta.
    echo "A origem (esta máquina) está pronta?"
    # O guia da origem é o link.sh: sem ele o `sh` falharia e a mensagem abaixo culparia a origem, não o arquivo que falta.
    [ -f "$here/link.sh" ] || { echo "  FALTA  o arquivo $here/link.sh: antes, git checkout -- link.sh (é um arquivo do projeto: confere a origem e o kit o copia)"; exit 1; }
    set --; [ -n "$iface" ] && set -- --iface "$iface"
    if ! out=$(sh "$here/link.sh" guide --role client --net "$net" --key "$key" --roda "$roda" "$@" 2>&1); then
        printf '%s\n' "$out" | sed -n '/^  \[/p; /^AGORA/,/^Quando/p' | sed 's/^/  /'
        echo "  FALTA  a origem pronta: antes, make connect (o alvo não pode ligar esperando uma máquina que ainda não está pronta); termine o passo acima e rode de novo."
        exit 1
    fi
    origin_ip=$(ip -4 -o addr show 2>/dev/null | awk -v p="$net." '{ a = $4; sub(/\/.*/, "", a); if (index(a, p) == 1) { print a; exit } }')
    [ -n "$origin_ip" ] || origin_ip=$net.2
    echo "  OK        origem pronta (binário, chave, cabo e IP $origin_ip na faixa $net.x)"
    for f in "$roda" "$key" "$here/link.sh" "$here/usb/roda-auto.sh"; do
        [ -f "$f" ] || {
            case $f in
                "$roda") how="make (o kit leva o binário compilado)" ;;
                "$key") how="make keygen (o kit leva a chave que o alvo vai exigir)" ;;
                *) how="git checkout -- ${f#"$here"/} (é um arquivo do projeto e o kit o copia)" ;;
            esac
            echo "  FALTA  o arquivo $f: antes, $how"; exit 1
        }
    done
    free_kib=$(df -Pk "$to" 2>/dev/null | awk 'NR == 2 { print $4 }')
    case $free_kib in ''|*[!0-9]*) echo "  RECUSADO  não consegui medir o espaço livre em $to"; exit 1 ;; esac
    [ "$free_kib" -ge "$min_free_kib" ] || { echo "  RECUSADO  só $free_kib KiB livres em $to (preciso de $min_free_kib)"; exit 1; }

    dest=$to/$kit_dir
    mkdir -p "$dest" || { echo "  FALHOU    não consegui criar $dest"; exit 1; }
    cp "$roda" "$dest/roda" && cp "$key" "$dest/roda.key" && cp "$here/link.sh" "$dest/link.sh" &&
        cp "$here/usb/roda-auto.sh" "$dest/roda-auto.sh" || { echo "  FALHOU    a cópia para $dest falhou"; exit 1; }
    commit=$(cd "$root" && git rev-parse --short HEAD 2>/dev/null || echo desconhecido)
    {
        echo "origin_ip=$origin_ip"
        echo "net=$net"
        echo "port=7700"
        echo "commit=$commit"
    } > "$dest/kit.env"
    cat > "$dest/LEIA-ME.txt" <<README
RODA — kit do pendrive (alvo: a máquina que empresta a GPU)

ANTES: no computador de ORIGEM, o passo a passo ('make connect') tem de ter chegado a "ORIGEM PRONTA", com o cabo ligado.
Se não, o roda-auto.sh vai parar e dizer o que falta; ele nunca começa a enviar nem a escutar sozinho sem isso.

NO ALVO (sessão ao vivo do Ubuntu), abra um terminal e digite UMA linha:
    sh $to/$kit_dir/roda-auto.sh
(o ponto de montagem muda de máquina para máquina: no ao vivo costuma ser /media/ubuntu/<nome do pendrive>)

O que ele faz, nesta ordem, parando na primeira falha: confere a sessão ao vivo; copia o kit para a memória; confere as somas
(SHA256SUMS); espera o IP do cabo; confere que a origem ($origin_ip) responde; roda 'roda info' e 'roda selftest'; só então
'roda serve'. O registro fica em $kit_dir/auto.log neste pendrive.

A chave (roda.key) está neste pendrive SEM cifragem: guarde o pendrive como guarda uma senha e apague a pasta depois.
O binário foi compilado na origem (commit $commit); se não rodar no alvo, veja docs/pendrive.md (compilar lá).
README
    (cd "$dest" && sha256sum roda roda.key link.sh roda-auto.sh kit.env LEIA-ME.txt > SHA256SUMS) || { echo "  FALHOU    sha256sum"; exit 1; }
    sync
    echo "  OK        kit gravado em $dest ($(ls "$dest" | wc -l) arquivos, soma em SHA256SUMS)"
    echo
    echo "Próximo: desmonte o pendrive pelo gerenciador de arquivos (ejetar), leve ao ALVO e, lá, num terminal:"
    echo "    sh <ponto de montagem>/$kit_dir/roda-auto.sh      (a forma exata está no LEIA-ME.txt do pendrive)"
    echo "Depois que ele disser \"Emprestando\": make link ; make selftest REMOTE=<IP do alvo>:7700"
}

case $command in
    list) cmd_list ;;
    prepare) cmd_prepare ;;
esac
