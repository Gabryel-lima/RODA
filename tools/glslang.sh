#!/bin/sh
# glslang.sh — fixa o glslang (compilador GLSL → SPIR-V) numa versão só, em .tools/glslang/ (D-058, D-023).
# Por quê: o SPIR-V embutido (backends/vulkan/*.spv.inc) sai de uma versão do glslang e o teste vulkan_spirv_current_<shader> só confere o conteúdo
# quando o glslang da máquina é dessa versão (senão pula). Com o fixado, a conferência vale em toda máquina, e `make shaders` regera igual em todas.
# O programa baixa UM pacote .deb pela URL fixa, confere o SHA-256 ANTES de abri-lo, extrai só o glslangValidator (dpkg -x, nunca apt install),
# confere a versão que ele diz e o deixa em .tools/glslang/ (fora do git). Sem sudo; nada é instalado no sistema.
#
# Comandos (o primeiro argumento que não é opção; padrão: status):
#   status  SÓ LEITURA: o glslang fixado existe, roda, é da versão fixada e gera o mesmo carimbo dos .spv.inc embutidos?
#   setup   Baixa o pacote, confere a soma, extrai o glslangValidator e confere a versão. Já pronto: não baixa de novo.
#
# Opções:
#   --dry-run    imprime o que faria, sem baixar nem gravar
#   -h, --help   esta ajuda
# Ambiente (SÓ para os testes; vazio = o real): RODA_GLSLANG_TOOLS = pasta no lugar de .tools/glslang; RODA_GLSLANG_URL = outra URL do pacote;
#   RODA_GLSLANG_SHA256 = outra soma. Não use fora dos testes: a soma fixa é a defesa contra um pacote trocado.
# Ordem dos pré-requisitos: 1) make glslang ARGS=setup (curl, dpkg e sha256sum; precisa de internet uma vez) → 2) make shaders e o ctest o usam sozinhos.
# Ferramentas: sh POSIX, curl, dpkg, sha256sum, mktemp; o binário baixado pede glibc 2.38+ e libstdc++ do GCC 13+ (a mesma exigência do projeto).
# Saída: 0 ok; 1 falhou ou falta algo; 2 uso errado.
set -u

# ---------------------------------------------------------------- versão fixada (D-058)
deb_name='glslang-tools_15.1.0-2~ubuntu0.24.04.2_amd64.deb'
deb_url="http://archive.ubuntu.com/ubuntu/pool/universe/g/glslang/$deb_name"
deb_sha256=8767bba0e4cc781a5de0da3e662f656664cc3b8de2399aef6755bac61137727e
# A linha do `glslangValidator --version` que identifica a versão fixada (o carimbo "// 1115.1.0" dos .spv.inc sai dela).
version_line='Glslang Version: 11:15.1.0'

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
dir=${RODA_GLSLANG_TOOLS:-$root/.tools/glslang}
url=${RODA_GLSLANG_URL:-$deb_url}
want_sum=${RODA_GLSLANG_SHA256:-$deb_sha256}
bin=$dir/glslangValidator

command=
dry_run=0

usage_err() { echo "glslang.sh: $*" >&2; exit 2; }
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
        status|setup) [ -z "$command" ] || usage_err "dois comandos: $command e $1"; command=$1 ;;
        --dry-run) dry_run=1 ;;
        *) usage_err "opção desconhecida: $1 (veja --help)" ;;
    esac
    shift
done
command=${command:-status}
[ $dry_run -eq 0 ] || [ "$command" = setup ] || usage_err "--dry-run só vale no setup"

# ---------------------------------------------------------------- saída e utilidades
missing=0
ok()   { printf '  OK     %s\n' "$*"; }
miss() { printf '  FALTA  %s\n' "$*"; missing=$((missing + 1)); }
have() { command -v "$1" >/dev/null 2>&1; }
finish() {
    echo
    if [ $missing -gt 0 ]; then echo "$missing item(ns) faltando."; exit 1; fi
    [ -n "$1" ] && echo "$1"
    exit 0
}
# A versão que o binário fixado diz (a linha "Glslang Version: ..."), ou vazio se ele não roda.
bin_version() { [ -x "$bin" ] && "$bin" --version 2>/dev/null | sed -n '1p'; }

cmd_status() {
    echo "glslang fixado: $deb_name"
    echo "em $dir"
    if [ ! -x "$bin" ]; then
        miss "glslang fixado ausente: antes, make glslang ARGS=setup (baixa o pacote com a soma conferida para $dir; sem sudo)"
        finish ""
    fi
    got=$(bin_version)
    if [ -z "$got" ]; then
        miss "o $bin não roda: antes, apague $dir e rode make glslang ARGS=setup (ou ele pede glibc 2.38+ e libstdc++ do GCC 13+; nesse caso aponte GLSLANG= para o seu)"
        finish ""
    fi
    if [ "$got" = "$version_line" ]; then ok "versão fixada ($got)"
    else miss "o binário diz '$got', não '$version_line': antes, apague $dir e rode make glslang ARGS=setup (algo trocou o arquivo)"; fi
    # O carimbo que ele gera tem de ser o dos embutidos: é o que o teste vulkan_spirv_current_<shader> usa.
    inc=$root/backends/vulkan/saxpy.spv.inc
    src=$root/backends/vulkan/shaders/saxpy.comp
    if [ -f "$inc" ] && [ -f "$src" ]; then
        t=$(mktemp -d) || exit 1
        if "$bin" -V --target-env vulkan1.0 -x -o "$t/o.inc" "$src" >/dev/null 2>&1; then
            a=$(sed -n '1p' "$t/o.inc"); b=$(sed -n '1p' "$inc")
            if [ "$a" = "$b" ]; then ok "gera o mesmo carimbo dos .spv.inc embutidos ($(printf '%s' "$b" | sed 's/^[[:space:]]*//'))"
            else miss "gera o carimbo '$a' e os .spv.inc têm '$b': a fixação e os embutidos saíram de sincronia; troque a fixação e rode make shaders (D-058)"; fi
        else
            miss "o glslang fixado não compilou saxpy.comp: antes, apague $dir e rode make glslang ARGS=setup"
        fi
        rm -rf "$t"
    fi
    finish "pronto: make shaders e os testes vulkan_spirv_current_* usam este glslang."
}

cmd_setup() {
    echo "Fixar o glslang: $deb_name em $dir"
    for t in curl dpkg sha256sum mktemp; do
        have "$t" || miss "$t ausente: antes, instale você pelo gerenciador de pacotes (o RODA não instala); sem ele não dá para baixar e conferir o pacote; ou aponte GLSLANG= para o seu glslang"
    done
    [ $missing -gt 0 ] && finish ""
    if [ -x "$bin" ] && [ "$(bin_version)" = "$version_line" ]; then
        ok "já pronto em $bin ($version_line)"
        finish "nada a baixar."
    fi
    if [ $dry_run -eq 1 ]; then
        printf '  [dry-run] curl %s\n  [dry-run] conferir sha256 %s\n  [dry-run] dpkg -x ... e guardar glslangValidator em %s\n' "$url" "$want_sum" "$dir"
        finish "nada foi baixado (--dry-run)."
    fi
    mkdir -p "$dir/pkgs" || { miss "não consegui criar $dir/pkgs: antes, confira a permissão da pasta do projeto"; finish ""; }
    part=$dir/pkgs/$deb_name.part
    echo "  ...baixando $url"
    if ! curl -fsSL --retry 2 --max-time 300 -o "$part" "$url"; then
        rm -f "$part"
        miss "o download falhou: antes, confira a internet; se der 404 o pool removeu esta versão (D-058): troque a fixação e rode make shaders"
        finish ""
    fi
    got_sum=$(sha256sum < "$part" | sed 's/ .*//')
    if [ "$got_sum" != "$want_sum" ]; then
        rm -f "$part"
        miss "a soma do pacote baixado é $got_sum e a fixada é $want_sum: o arquivo foi descartado sem abrir; nada foi extraído"
        finish ""
    fi
    ok "soma conferida ($want_sum)"
    mv "$part" "$dir/pkgs/$deb_name" || exit 1
    x=$(mktemp -d "$dir/extract.XXXXXX") || exit 1
    if ! dpkg -x "$dir/pkgs/$deb_name" "$x"; then
        rm -rf "$x"
        miss "dpkg -x falhou em $dir/pkgs/$deb_name: antes, apague $dir e rode make glslang ARGS=setup"
        finish ""
    fi
    if [ ! -f "$x/usr/bin/glslangValidator" ]; then
        rm -rf "$x"
        miss "o pacote não traz usr/bin/glslangValidator: a fixação está errada (D-058)"
        finish ""
    fi
    cp "$x/usr/bin/glslangValidator" "$bin.new" && chmod 755 "$bin.new" && mv "$bin.new" "$bin" || exit 1
    [ -f "$x/usr/share/doc/glslang-tools/copyright" ] && cp "$x/usr/share/doc/glslang-tools/copyright" "$dir/copyright"
    rm -rf "$x"
    got=$(bin_version)
    if [ "$got" != "$version_line" ]; then
        rm -f "$bin"
        miss "o glslangValidator extraído não roda ou diz '${got:-nada}', não '$version_line': antes, confira glibc 2.38+ e libstdc++ do GCC 13+ (o binário foi apagado); ou aponte GLSLANG= para o seu"
        finish ""
    fi
    ok "glslangValidator em $bin ($got)"
    finish "pronto: make shaders e os testes vulkan_spirv_current_* passam a usar este glslang."
}

case $command in
    status) cmd_status ;;
    setup) cmd_setup ;;
esac
