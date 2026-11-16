#!/bin/sh
# ci.sh — liga, desliga e dispara o CI do GitHub por código, para só gastar a cota de minutos quando for preciso (D-028).
#
# Como funciona: o job do .github/workflows/ci.yml só roda se a variável do repositório CI_ENABLED for "true" ou se a
# execução for manual (workflow_dispatch). Este script mexe só nessa variável e dispara execuções; usa o `gh` já autenticado.
#
# Comandos (o primeiro argumento que não é opção; padrão: status):
#   status   SÓ LEITURA. Mostra se o CI está ATIVO ou PAUSADO (sem a variável = pausado) e as últimas execuções.
#   pause    CI_ENABLED=false: push e pull request passam a pular o job (não consomem minutos, ver D-028).
#   resume   CI_ENABLED=true: push e pull request voltam a rodar o CI inteiro.
#   run      Dispara UMA execução agora, mesmo pausado (workflow_dispatch), no branch --ref (padrão: o branch atual).
#
# Opções:
#   --repo DONO/NOME  o repositório (padrão: o do diretório atual, que o gh descobre)
#   --ref BRANCH      run: o branch ou tag a executar (padrão: o branch atual do git)
#   -h, --help        esta ajuda
# Ambiente (só para os testes; vazio = o real): RODA_GH = o programa no lugar de `gh`.
# Ferramentas: sh POSIX, gh (GitHub CLI, autenticado), git (só para achar o branch atual).
# Não usa sudo e não escreve em nenhum arquivo. Saída: 0 ok; 1 falhou ou faltou o gh (o motivo vem na saída); 2 uso errado.
set -u

gh_bin=${RODA_GH:-gh}
workflow=ci.yml
variable=CI_ENABLED

usage() {
    sed -n '2,/^# Ferramentas:/p' "$0" | sed 's/^# \{0,1\}//; /^Ferramentas:/d'
}
bad() { echo "ci.sh: $*" >&2; echo "uso: tools/ci.sh [status|pause|resume|run] [--repo DONO/NOME] [--ref BRANCH]  (-h para ajuda)" >&2; exit 2; }

cmd=
repo=
ref=
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) usage; exit 0 ;;
        --repo) [ $# -ge 2 ] || bad "--repo precisa de um valor"; repo=$2; shift ;;
        --ref) [ $# -ge 2 ] || bad "--ref precisa de um valor"; ref=$2; shift ;;
        status|pause|resume|run)
            [ -z "$cmd" ] || bad "só um comando por vez (já veio '$cmd')"
            cmd=$1 ;;
        *) bad "argumento desconhecido: $1" ;;
    esac
    shift
done
cmd=${cmd:-status}

# Valores vão para a linha de comando do gh: só caracteres previsíveis, e nada que comece com "-" (seria tomado por opção).
if [ -n "$repo" ]; then
    case $repo in
        -*|*[!A-Za-z0-9_./-]*|*//*) bad "--repo inválido: use DONO/NOME" ;;
        */*) ;;
        *) bad "--repo inválido: use DONO/NOME" ;;
    esac
fi
if [ -n "$ref" ]; then
    case $ref in
        -*|*[!A-Za-z0-9_./-]*) bad "--ref inválido: só letras, números, . _ / -" ;;
    esac
    [ "$cmd" = run ] || bad "--ref só vale com o comando run"
fi

manual() {
    cat >&2 <<EOF
Sem o gh a mudança é manual (o que este comando faria):
  - no GitHub: repositório > Settings > Secrets and variables > Actions > Variables > ${variable}
    ('true' liga, 'false' ou sem a variável pausa) e Actions > ci > Run workflow para uma execução avulsa.
EOF
}

if ! command -v "$gh_bin" >/dev/null 2>&1; then
    echo "FALTA  gh (GitHub CLI): antes, instale-o e rode 'gh auth login' (o script fala com o GitHub por ele e não instala nada)." >&2
    manual
    exit 1
fi

repo_args=
[ -n "$repo" ] && repo_args="--repo $repo"

# Lê a variável pela listagem (`gh variable get` não existe no gh 2.46 do Ubuntu 26.04, H-042; `list` existe em todos).
# Saída: o valor (vazio se a variável não existe); código diferente de 0 só em erro de verdade (login, rede, permissão).
read_flag() {
    # shellcheck disable=SC2086
    "$gh_bin" variable list --json name,value --jq ".[] | select(.name == \"$variable\") | .value" $repo_args
}

# Pausar/religar mexe numa configuração do repositório: diz o que fez e confere relendo.
set_flag() {
    value=$1
    # shellcheck disable=SC2086
    "$gh_bin" variable set "$variable" --body "$value" $repo_args || {
        echo "FALHOU gh variable set (sem login, sem permissão de admin no repositório, ou sem rede). Passo manual:" >&2
        manual
        exit 1
    }
    got=$(read_flag 2>/dev/null) || got=
    if [ "$got" != "$value" ]; then
        echo "FALHOU conferir: ${variable} deveria ser '$value' e o GitHub devolveu '${got:-nada}'." >&2
        exit 1
    fi
}

case $cmd in
    status)
        # Variável inexistente = listagem sem ela = pausado. Erro ao listar (login, rede, permissão) é "desconhecido": nunca vira "pausado".
        val=$(read_flag 2>"${TMPDIR:-/tmp}/ci-sh-err.$$") && rc=0 || rc=$?
        err=$(cat "${TMPDIR:-/tmp}/ci-sh-err.$$" 2>/dev/null); rm -f "${TMPDIR:-/tmp}/ci-sh-err.$$"
        unknown=0
        [ "$rc" -eq 0 ] || unknown=1
        if [ "$unknown" -eq 1 ]; then
            echo "CI: ESTADO DESCONHECIDO: não consegui ler ${variable} (${err:-sem mensagem}). Confira o login: gh auth status." >&2
        elif [ "$val" = true ]; then
            echo "CI: ATIVO (${variable}=true): push e pull request rodam o workflow inteiro."
        elif [ -z "$val" ]; then
            echo "CI: PAUSADO (${variable} não existe): push e pull request só mostram 'skipped'."
        else
            echo "CI: PAUSADO (${variable}=${val}): push e pull request só mostram 'skipped'."
        fi
        echo "Uma execução avulsa roda sempre: make ci ARGS=run"
        echo "Últimas execuções:"
        # shellcheck disable=SC2086
        "$gh_bin" run list --workflow "$workflow" --limit 5 $repo_args 2>&1 || echo "  (não consegui listar: sem login ou sem rede)"
        [ "$unknown" -eq 0 ] || exit 1
        ;;
    pause)
        set_flag false
        echo "CI PAUSADO. Para ligar: make ci ARGS=resume. Para rodar uma vez: make ci ARGS=run"
        ;;
    resume)
        set_flag true
        echo "CI ATIVO: cada push e pull request consome minutos. Para pausar: make ci ARGS=pause"
        ;;
    run)
        if [ -z "$ref" ]; then
            ref=$(git branch --show-current 2>/dev/null) || ref=
            [ -n "$ref" ] || { echo "FALHOU: sem --ref e fora de um branch (HEAD solto)." >&2; exit 1; }
        fi
        # shellcheck disable=SC2086
        "$gh_bin" workflow run "$workflow" --ref "$ref" $repo_args || {
            echo "FALHOU gh workflow run. O workflow precisa existir no branch padrão para aceitar execução manual (D-028)." >&2
            exit 1
        }
        echo "Execução pedida no branch '$ref' (consome minutos). Acompanhe: make ci"
        ;;
esac
