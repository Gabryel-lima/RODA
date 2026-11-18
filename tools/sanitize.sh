#!/bin/sh
# sanitize.sh — tira dados pessoais de um texto de inventário (stdin -> stdout).
#
# Usado por tools/inventory.sh; separado para ser testado sozinho (teste
# inventory_sanitize, com tests/fixtures/inventory_raw.txt).
# Ferramentas: sh POSIX, sed (-E). Não lê nem escreve arquivo nenhum.
#
# O que troca:
#   nome da máquina (hostname e uname -n)   -> <host>
#   usuário ($USER / id -un) e $HOME        -> <user> / <home>
#   endereço MAC (aa:bb:cc:dd:ee:ff)        -> <mac>
#   IPv4 (cada octeto 0-255)                -> <ipv4>
#   IPv6 com "::" (fe80::1a2b:...) ou com os 8 grupos -> <ipv6>
#     (horas como 12:34:56 e endereços PCI como 03:00.0 ficam como estão)
#   UUID (8-4-4-4-12 hex, ex.: deviceUUID)  -> <uuid>
#   linhas "Serial"/"serial number"         -> valor trocado por <serial>
#
# Limites: é uma rede de proteção, não garantia. Revise o arquivo antes de publicar
# (docs/testing.md, "Inventário"). Uma versão de 4 números com todos <= 255
# (ex.: 1.2.3.4) também vira <ipv4>: prefira perder uma versão a vazar um IP.
#
# Variáveis (para os testes; o padrão é a máquina atual):
#   RODA_SANITIZE_HOST, RODA_SANITIZE_USER, RODA_SANITIZE_HOME
#
# Uso: tools/sanitize.sh < bruto.txt > limpo.txt
#      (sem redirecionar, num terminal, avisa no stderr que lê da entrada padrão)
#      tools/sanitize.sh --help
case ${1:-} in
    -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
    '') ;;
    *) echo "sanitize.sh: opção desconhecida: $1 (veja --help)" >&2; exit 2 ;;
esac

# Rodado direto num terminal, o filtro ficaria esperando texto em silêncio: avisa de onde lê e como termina (só no stderr).
[ -t 0 ] && echo "sanitize.sh: lendo da entrada padrão (Ctrl+D termina); o uso normal é: tools/sanitize.sh < bruto.txt > limpo.txt" >&2

# Escapa um texto para usar como padrão literal no sed -E.
esc() { printf '%s' "$1" | sed -e 's/[][\.*^$/|(){}?+]/\\&/g'; }

host=${RODA_SANITIZE_HOST:-$( (hostname 2>/dev/null || uname -n) | head -n1)}
user=${RODA_SANITIZE_USER:-${USER:-$(id -un 2>/dev/null)}}
home=${RODA_SANITIZE_HOME:-${HOME:-}}

script=''
# Ordem: $HOME antes do usuário (o usuário costuma estar dentro do caminho).
[ -n "$home" ] && [ "$home" != "/" ] && script="$script;s|$(esc "$home")|<home>|g"
# Nomes muito curtos (1-2 letras) trocariam pedaços de palavras comuns: ficam de fora.
[ ${#host} -ge 3 ] && script="$script;s/$(esc "$host")/<host>/g"
# Duas vezes: o separador consumido numa troca não serve de início para a vizinha ("fulano fulano").
if [ ${#user} -ge 3 ] && [ "$user" != "root" ]; then
    u="s/(^|[^A-Za-z0-9_])$(esc "$user")([^A-Za-z0-9_]|\$)/\1<user>\2/g"
    script="$script;$u;$u"
fi

oct='(25[0-5]|2[0-4][0-9]|1[0-9][0-9]|[1-9]?[0-9])'
hex='[0-9A-Fa-f]'
sed -E \
    -e "s/$hex{2}(:$hex{2}){5}/<mac>/g" \
    -e "s/$hex{8}-$hex{4}-$hex{4}-$hex{4}-$hex{12}/<uuid>/g" \
    -e "s/(^|[^0-9.])$oct\\.$oct\\.$oct\\.$oct([^0-9.]|\$)/\\1<ipv4>\\6/g" \
    -e "s/(^|[^0-9.])$oct\\.$oct\\.$oct\\.$oct([^0-9.]|\$)/\\1<ipv4>\\6/g" \
    -e "s/(^|[^0-9A-Fa-f:])($hex{1,4}:){1,6}(:$hex{1,4}){1,6}(\\/[0-9]+)?/\\1<ipv6>/g" \
    -e "s/(^|[^0-9A-Fa-f:])$hex{1,4}(:$hex{1,4}){7}(\\/[0-9]+)?/\\1<ipv6>/g" \
    -e 's/([Ss]erial( [Nn]umber)?[[:space:]]*[:=][[:space:]]*).*/\1<serial>/' \
    ${script:+-e "${script#;}"}
