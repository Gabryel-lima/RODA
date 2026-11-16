#!/bin/sh
# reverse.sh — ferramentas OPCIONAIS de análise (REA e Craft Anything; decisão D-012). Nada do build
# nem da CLI `roda` depende delas.
#
# Subcomandos:
#   check     (padrão) SÓ LEITURA. Confere Node, REA, JDK, Ghidra e o craft-anything-cli; imprime o
#             comando de instalação do que faltar. Não executa nada de terceiros.
#   install   Instala SÓ o REA, na versão de tools/reverse/reverse.conf, numa pasta do projeto
#             (tools/reverse/.local/, fora do git) com `npm install --prefix`. Mostra o plano e
#             pede confirmação, a menos que --yes.
#
# Garantias: sem sudo; sem `npm --global`; nunca roda `rea setup` (ele edita a configuração do seu
# agente: o script IMPRIME o comando com --dry-run para você decidir); nunca instala Ghidra, JDK
# nem Craft Anything (imprime os comandos). Instalar o REA baixa e roda código de terceiros (os
# scripts de instalação das dependências do npm): leia o plano antes de confirmar.
#
# Variável: RODA_REVERSE_LOCAL = pasta da instalação local do REA (padrão: tools/reverse/.local).
# O que sai de `check`: FALTA = o REA não pode rodar (Node ausente/velho, ou REA não instalado);
# AVISO = opcional ausente (JDK, Ghidra, Craft Anything).
#
# Uso: tools/reverse.sh [check]
#      tools/reverse.sh install [--yes]
#      tools/reverse.sh --help
# Saída: 0 REA pronto (check) ou instalado (install); 1 algo FALTA ou a instalação não ocorreu;
# 2 uso errado.
# Ferramentas: sh POSIX, sed, sort, grep; npm e node só para `install`.
case ${1:-} in -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;; esac

here=$(cd "$(dirname "$0")" && pwd)
conf="$here/reverse/reverse.conf"
local_dir=${RODA_REVERSE_LOCAL:-$here/reverse/.local}

cmd=check
yes=0
for a in "$@"; do
    case $a in
        check|install) cmd=$a ;;
        --yes) yes=1 ;;
        *) echo "reverse.sh: argumento desconhecido: $a (veja --help)" >&2; exit 2 ;;
    esac
done
[ $yes -eq 1 ] && [ "$cmd" != install ] && { echo "reverse.sh: --yes só vale para 'install'" >&2; exit 2; }
[ -r "$conf" ] || { echo "reverse.sh: não achei $conf" >&2; exit 1; }

# Valor de uma chave do reverse.conf (primeira ocorrência; vazio se não houver).
conf_get() { sed -n "s/^$1=//p" "$conf" | head -n1; }
have() { command -v "$1" >/dev/null 2>&1; }
# ver_ge A B: A >= B (ordem de versão do sort -V).
ver_ge() { [ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | head -n1)" = "$2" ]; }

rea_package=$(conf_get REA_PACKAGE)
rea_version=$(conf_get REA_VERSION)
[ -n "$rea_package" ] && [ -n "$rea_version" ] || { echo "reverse.sh: REA_PACKAGE/REA_VERSION ausentes em $conf" >&2; exit 1; }

missing=0
ok()   { printf '  OK     %s\n' "$*"; }
miss() { printf '  FALTA  %s\n' "$*"; missing=$((missing + 1)); }
warn() { printf '  AVISO  %s\n' "$*"; }

# Confere o Node contra as faixas do REA. Devolve 0 se serve; senão diz o motivo em $node_why.
node_why=
node_ok() {
    if ! have node; then node_why="node não está no PATH"; return 1; fi
    v=$(node --version 2>/dev/null | sed 's/^v//')
    [ -n "$v" ] || { node_why="'node --version' não respondeu"; return 1; }
    major=${v%%.*}
    case $major in
        22) min=$(conf_get NODE_MIN_22) ;;
        24) min=$(conf_get NODE_MIN_24) ;;
        ''|*[!0-9]*) node_why="versão ilegível: $v"; return 1 ;;
        *) if [ "$major" -ge 26 ]; then min=$(conf_get NODE_MIN_26)
           else node_why="Node $v: o REA aceita 22.x, 24.x e 26+ (não 23, 25 nem 20 e anteriores)"; return 1; fi ;;
    esac
    if ver_ge "$v" "$min"; then node_why=$v; return 0; fi
    node_why="Node $v é mais velho que o mínimo $min da série $major.x"
    return 1
}

# Onde o REA está: instalação local deste script, ou um `rea` no PATH. Preenche rea_bin/rea_how.
rea_bin=
rea_how=
find_rea() {
    if [ -x "$local_dir/node_modules/.bin/rea" ]; then
        rea_bin="$local_dir/node_modules/.bin/rea"
        inst=$(sed -n 's/^[[:space:]]*"version":[[:space:]]*"\([^"]*\)".*/\1/p' "$local_dir/node_modules/$rea_package/package.json" 2>/dev/null | head -n1)
        rea_how="instalação local ($local_dir), versão ${inst:-desconhecida}"
        rea_inst=$inst
    elif have rea; then
        rea_bin=$(command -v rea)
        rea_how="$rea_bin (no PATH; versão não conferida: o check não executa o REA)"
        rea_inst=
    fi
}

install_cmd() {
    printf 'npm install --prefix %s --no-audit --no-fund %s@%s\n' "'$local_dir'" "$rea_package" "$rea_version"
}

print_setup_hint() {
    echo "Registrar o REA no seu agente (NÃO é feito por este script: edita a configuração do agente):"
    echo "  $1 setup --client claude_code --dry-run     # só mostra o plano"
    echo "  $1 setup --client claude_code               # aplica, com aprovação sua"
}

do_check() {
    echo "REA ($rea_package $rea_version)"
    if node_ok; then ok "Node.js $node_why"; else
        miss "Node.js: $node_why: antes, instale o Node 22.x, 24.x ou 26+ (o comando está acima; o REA roda em Node)"
        echo "         Instale o Node pelo nvm (nvm install 22) ou pelo site nodejs.org; este script não instala."
        echo "         (Inferência, confira com 'apt-cache policy nodejs') o pacote 'nodejs' do Ubuntu 24.04 é o 18, velho demais."
    fi
    find_rea
    if [ -n "$rea_bin" ]; then
        ok "REA: $rea_how"
        if [ -n "${rea_inst:-}" ] && [ "$rea_inst" != "$rea_version" ]; then
            warn "versão fixada é $rea_version; para trocar: $(install_cmd)"
        fi
    else
        miss "REA não instalado: antes, make reverse install (o check só confere; o REA vem do npm e a instalação pede a sua confirmação)"
        echo "         Para instalar (pasta do projeto, sem sudo): make reverse install"
        echo "         ou à mão: $(install_cmd)"
    fi
    if [ -n "$rea_bin" ]; then print_setup_hint "$rea_bin"; fi

    echo "Ghidra (opcional; o REA o usa para binários nativos)"
    jdk_min=$(conf_get JDK_MIN_MAJOR)
    if have java; then
        jv=$(java -version 2>&1 | sed -n 's/.*version "\([0-9]*\).*/\1/p' | head -n1)
        if [ -n "$jv" ] && [ "$jv" -ge "$jdk_min" ] 2>/dev/null; then ok "JDK $jv"; else warn "JDK ${jv:-?}: o Ghidra pede >= $jdk_min"; fi
    else
        warn "JDK ausente (o Ghidra pede >= $jdk_min); no Ubuntu: sudo apt install openjdk-$jdk_min-jdk  (você roda; rollback: sudo apt remove openjdk-$jdk_min-jdk)"
    fi
    gh_found=
    for d in "${GHIDRA_INSTALL_DIR:-/nonexistent}" "$HOME"/tools/ghidra_*_PUBLIC /opt/ghidra*; do
        [ -x "$d/ghidraRun" ] && { gh_found=$d; break; }
    done
    [ -z "$gh_found" ] && have ghidraRun && gh_found=$(dirname "$(command -v ghidraRun)")
    if [ -n "$gh_found" ]; then ok "Ghidra em $gh_found"; else
        warn "Ghidra ausente. Comandos (você roda; nada é instalado no sistema):"
        echo "         curl -fLO $(conf_get GHIDRA_URL)"
        echo "         echo '$(conf_get GHIDRA_SHA256)  $(basename "$(conf_get GHIDRA_URL)")' | sha256sum -c -   # hash NÃO conferido aqui (D-012)"
        echo "         unzip $(basename "$(conf_get GHIDRA_URL)") -d \$HOME/tools   # depois: export GHIDRA_INSTALL_DIR=\$HOME/tools/ghidra_$(conf_get GHIDRA_VERSION)_PUBLIC"
    fi

    echo "Craft Anything (opcional, alfa; nunca instalado por este script)"
    craft=$(conf_get CRAFT_CLI)
    if have "$craft"; then ok "$craft em $(command -v "$craft") (rode '$craft doctor' você mesmo; o check não o executa)"; else
        warn "$craft ausente. Releases: $(conf_get CRAFT_RELEASES) (confira o SHA256SUMS.txt da release)"
        echo "         Ou compile (Rust >= 1.97): git clone $(conf_get CRAFT_REPO) && cargo install --path craft-anything/apps/craft-anything-cli"
    fi

    echo
    echo "Uso responsável: só em software que você possui ou tem autorização para examinar. Isto NÃO autoriza"
    echo "analisar o driver proprietário da NVIDIA (veja D-012 e a licença dele)."
    if [ $missing -gt 0 ]; then
        echo "Resultado: $missing item(ns) FALTA: o REA ainda não pode rodar. Nada foi instalado."
        return 1
    fi
    echo "Resultado: REA pronto. (Opcionais ausentes aparecem como AVISO.)"
    return 0
}

do_install() {
    if ! node_ok; then
        echo "FALTA  Node.js utilizável: antes, instale o Node 22.x, 24.x ou 26+ ('make reverse' mostra o comando) ($node_why; o REA roda em Node). Nada foi alterado." >&2
        return 1
    fi
    if ! have npm; then
        echo "FALTA  npm: antes, instale o Node com o npm ('make reverse' mostra o comando) (o REA vem do registro npm). Nada foi alterado." >&2
        return 1
    fi
    echo "Plano (nada é feito antes da sua confirmação):"
    echo "  1. $(install_cmd)"
    echo "     Baixa $rea_package@$rea_version do registro npm para $local_dir (fora do git)."
    echo "     Isso baixa e RODA código de terceiros (scripts de instalação das dependências)."
    echo "  Não toca em: sudo, npm global, configuração do seu agente, Ghidra, JDK, Craft Anything."
    if [ $yes -ne 1 ]; then
        if [ -t 0 ]; then
            printf 'Instalar? [s/N] '
            read -r ans
            case $ans in s|S|sim|y|Y|yes) ;; *) echo "Cancelado. Nada foi alterado."; return 1 ;; esac
        else
            echo "reverse.sh: sem terminal para confirmar; use --yes se concorda com o plano. Nada foi alterado." >&2
            return 1
        fi
    fi
    mkdir -p "$local_dir" || return 1
    npm install --prefix "$local_dir" --no-audit --no-fund "$rea_package@$rea_version" || {
        echo "reverse.sh: npm install falhou; o REA não foi instalado." >&2
        return 1
    }
    if [ ! -x "$local_dir/node_modules/.bin/rea" ]; then
        echo "reverse.sh: o npm terminou, mas $local_dir/node_modules/.bin/rea não existe." >&2
        return 1
    fi
    echo "REA $rea_version instalado em $local_dir"
    print_setup_hint "$local_dir/node_modules/.bin/rea"
    return 0
}

case $cmd in
    check) do_check ;;
    install) do_install ;;
esac
