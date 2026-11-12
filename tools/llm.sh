#!/bin/sh
# llm.sh — "modo 3" de D-023: um modelo de linguagem dividido por camadas entre as placas de duas máquinas, com o
# llama.cpp (Vulkan + RPC). O RODA não inclui código do llama.cpp: este script o baixa numa versão fixa, compila
# numa pasta do projeto (.tools/, fora do git), envia o servidor RPC à outra máquina pelo SSH do link.sh (D-020)
# e mede tokens por segundo. É também a linha de base para comparar com a ponte própria (D-013).
#
# Garantias: não usa sudo e não instala nada no sistema. O que falta para compilar (glslc, cabeçalhos SPIR-V) é
# baixado com `apt download` e extraído em .tools/root/. Tudo que é baixado tem a versão ou a soma conferida.
#
# Comandos (o primeiro argumento que não é opção; padrão: status):
#   status  SÓ LEITURA: o que já existe (ferramentas, llama.cpp compilado, modelos, servidor RPC remoto).
#   setup   Baixa o llama.cpp (tag e commit fixos), completa as ferramentas e compila llama-bench,
#           ggml-rpc-server e llama-completion com --jobs processos.
#   model   Baixa um modelo GGUF para .tools/models/ e confere a soma SHA-256.
#   start   Envia o ggml-rpc-server à outra máquina e o inicia lá, escutando só no IP dela no cabo.
#   stop    Para o servidor RPC da outra máquina.
#   bench   Mede o modelo: só nesta máquina e, com --remote, dividido com a outra; grava o resultado em
#           experiments/ e imprime tokens/s de cada caso.
#
# Opções:
#   --remote HOST     IP da outra máquina (a do `link.sh remote`); obrigatório em start/stop
#   --rpc-port N      porta do servidor RPC lá, 1 a 65535 (padrão: 50052)
#   --model M         small (padrão), large ou o caminho de um .gguf
#                       small: Qwen2.5-1.5B-Instruct Q4_K_M, ~1 GB, Apache 2.0 (cabe em qualquer placa)
#                       large: Qwen2.5-14B-Instruct Q4_K_M, ~9 GB, Apache 2.0 (não cabe em 6 nem em 8 GB)
#   --jobs N          processos da compilação, 1 a 64 (padrão: 2; o llama.cpp usa mais de 1 GiB por processo)
#   --repeat R        repetições do bench, 1 a 20 (padrão: 3)
#   --ngl N           camadas enviadas às placas, 0 a 999 (padrão: 99 = todas)
#   --device D        bench: dispositivos do llama.cpp no caso "só esta máquina", como ele os lista
#                     (ex.: Vulkan1); vazio = automático (todos os locais)
#   --rpc-device D    bench: dispositivos no caso dividido (ex.: Vulkan1/RPC0); vazio = automático
#                     Os nomes vêm de: .tools/llama.cpp/build/bin/llama-bench --rpc HOST:PORTA --list-devices
#   --mem-limit-mib N bench: teto de memória do llama-bench, em MiB, 256 a 1048576; 0 = sem teto (padrão). Com teto,
#                     ele roda num escopo do systemd do usuário (sem sudo) e, se passar, só ele é encerrado, não
#                     a sua sessão. Use em máquina com pouca RAM e modelo grande (ex.: 3000 num notebook de 8 GB)
#   --serve-devices D start: dispositivos que o servidor RPC da outra máquina expõe, como ele os lista (ex.:
#                     Vulkan0,CPU para emprestar também a CPU e a RAM dela); vazio = automático (as GPUs dela)
#   --out DIR         bench: pasta dos resultados (padrão: experiments/llm-<data UTC> na raiz do projeto)
#   --ssh-user NOME   usuário da outra máquina (padrão: ubuntu, o da sessão ao vivo)
#   --dry-run         imprime o que faria, sem baixar, compilar, conectar nem medir
#   -h, --help        esta ajuda
# Ambiente (só para os testes; vazio = o real): RODA_LLM_TOOLS = pasta no lugar de .tools;
#   RODA_LINK_SSH_KEY = chave SSH no lugar de roda-ssh.key do projeto.
# Ferramentas: sh POSIX, git, cmake, um compilador C++, curl, sha256sum, ssh; apt e dpkg só se faltar o glslc.
# Aviso: o RPC do llama.cpp não autentica nem cifra. Use só em cabo direto (D-023).
# Saída: 0 ok; 1 falhou ou falta algo; 2 uso errado.
set -u

# ---------------------------------------------------------------- versões fixadas (D-023)
llama_repo=https://github.com/ggml-org/llama.cpp
llama_tag=b12321
llama_commit=09338b85e8b230742fa56f93a1d9f0bf006ca2d3
small_name=Qwen2.5-1.5B-Instruct-Q4_K_M.gguf
small_url=https://huggingface.co/bartowski/Qwen2.5-1.5B-Instruct-GGUF/resolve/main/$small_name
small_sha=1adf0b11065d8ad2e8123ea110d1ec956dab4ab038eab665614adba04b6c3370
small_bytes=986048768
large_name=Qwen2.5-14B-Instruct-Q4_K_M.gguf
large_url=https://huggingface.co/bartowski/Qwen2.5-14B-Instruct-GGUF/resolve/main/$large_name
large_sha=e47ad95dad6ff848b431053b375adb5d39321290ea2c638682577dafca87c008
large_bytes=8988110976
start_wait_s=30         # segundos esperando o servidor RPC abrir a porta

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
tools=${RODA_LLM_TOOLS:-$root/.tools}
src=$tools/llama.cpp
bin=$src/build/bin
models=$tools/models
ssh_key=${RODA_LINK_SSH_KEY:-$root/roda-ssh.key}

command=
remote=
rpc_port=50052
model=small
jobs=2
repeat=3
ngl=99
ssh_user=ubuntu
device=
rpc_device=
out_dir=
serve_devices=
mem_limit=0
dry_run=0

usage_err() { echo "llm.sh: $*" >&2; exit 2; }
is_num() { case $1 in ''|*[!0-9]*|0?*) return 1 ;; esac; [ "${#1}" -le 5 ] && [ "$1" -ge "$2" ] && [ "$1" -le "$3" ]; }
need_val() { [ $# -ge 2 ] && [ -n "$2" ] && [ "${2#-}" = "$2" ] || usage_err "$1 precisa de um valor (veja --help)"; }

while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
        status|setup|model|start|stop|bench)
            [ -z "$command" ] || usage_err "dois comandos: $command e $1"; command=$1 ;;
        --remote) need_val "$@"
                  case $2 in *[!A-Za-z0-9.:-]*) usage_err "--remote quer um nome ou IP, não '$2'" ;; esac
                  remote=$2; shift ;;
        --rpc-port) need_val "$@"; is_num "$2" 1 65535 || usage_err "--rpc-port quer um número de 1 a 65535, não '$2'"; rpc_port=$2; shift ;;
        --model) need_val "$@"; model=$2; shift ;;
        --jobs) need_val "$@"; is_num "$2" 1 64 || usage_err "--jobs quer um número de 1 a 64, não '$2'"; jobs=$2; shift ;;
        --repeat) need_val "$@"; is_num "$2" 1 20 || usage_err "--repeat quer um número de 1 a 20, não '$2'"; repeat=$2; shift ;;
        --ngl) need_val "$@"; is_num "$2" 0 999 || usage_err "--ngl quer um número de 0 a 999, não '$2'"; ngl=$2; shift ;;
        --device|--rpc-device) need_val "$@"
                    case $2 in *[!A-Za-z0-9/,]*) usage_err "$1 quer nomes como Vulkan1/RPC0, não '$2'" ;; esac
                    if [ "$1" = --device ]; then device=$2; else rpc_device=$2; fi; shift ;;
        --ssh-user) need_val "$@"
                    case $2 in *[!a-z0-9_-]*) usage_err "--ssh-user: nome inválido '$2'" ;; esac
                    ssh_user=$2; shift ;;
        --out) need_val "$@"; out_dir=$2; shift ;;
        --serve-devices) need_val "$@"
                    case $2 in *[!A-Za-z0-9,]*) usage_err "--serve-devices quer nomes como Vulkan0,CPU, não '$2'" ;; esac
                    serve_devices=$2; shift ;;
        --mem-limit-mib) need_val "$@"
                    [ "$2" = 0 ] || { case $2 in ''|*[!0-9]*|0?*) false ;; *) [ "${#2}" -le 7 ] && [ "$2" -ge 256 ] && [ "$2" -le 1048576 ] ;; esac; } ||
                        usage_err "--mem-limit-mib quer 0 ou um número de 256 a 1048576, não '$2'"
                    mem_limit=$2; shift ;;
        --dry-run) dry_run=1 ;;
        *) usage_err "opção desconhecida: $1 (veja --help)" ;;
    esac
    shift
done
command=${command:-status}

# ---------------------------------------------------------------- saída e utilidades
missing=0
ok()   { printf '  OK     %s\n' "$*"; }
miss() { printf '  FALTA  %s\n' "$*"; missing=$((missing + 1)); }
note() { printf '         %s\n' "$*"; }
have() { command -v "$1" >/dev/null 2>&1; }
finish() {
    echo
    if [ $missing -gt 0 ]; then echo "$missing item(ns) faltando; veja as linhas FALTA acima."; exit 1; fi
    echo "$1"
    exit 0
}
# Roda um comando, ou só o mostra com --dry-run.
run() {
    if [ $dry_run -eq 1 ]; then printf '  [dry-run] %s\n' "$*"; return 0; fi
    "$@"
}

# O modelo escolhido: deixa o caminho em $model_path e, para os conhecidos, $model_url e $model_sha.
pick_model() {
    model_url=; model_sha=
    case $model in
        small) model_path=$models/$small_name; model_url=$small_url; model_sha=$small_sha ;;
        large) model_path=$models/$large_name; model_url=$large_url; model_sha=$large_sha ;;
        *) model_path=$model ;;
    esac
}

# Ambiente da compilação: as ferramentas extraídas em .tools/root entram na frente. CPATH e não -I: o caminho do
# projeto pode ter espaço ("Área de trabalho"), e uma opção com espaço dentro de CMAKE_CXX_FLAGS se parte.
with_tools() {
    CPATH="$tools/root/usr/include${CPATH:+:$CPATH}" PATH="$tools/root/usr/bin:$PATH" \
        LD_LIBRARY_PATH="$tools/root/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$@"
}

# ssh com a chave do link.sh, sem perguntar nada, sem conferir o host (sessão ao vivo; D-020).
rsh() {
    ssh -i "$ssh_key" -o IdentitiesOnly=yes -o BatchMode=yes -o ConnectTimeout=5 -o StrictHostKeyChecking=no \
        -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR "$ssh_user@$remote" "$@"
}
# 0 = a porta TCP aceitou.
reach() {
    if have nc; then nc -z -w 3 "$1" "$2" >/dev/null 2>&1; return $?; fi
    have bash && have timeout && timeout 3 bash -c "exec 3<>/dev/tcp/$1/$2" >/dev/null 2>&1
}
need_remote() {
    [ -n "$remote" ] || usage_err "$command precisa de --remote HOST (o IP que o 'make link ARGS=remote' mostra)"
    [ $dry_run -eq 1 ] && return 0
    [ -f "$ssh_key" ] || { miss "sem a chave SSH $ssh_key; antes: make link ARGS=offer e o accept no desktop"; finish ""; }
    rsh true >/dev/null 2>&1 || { miss "o SSH de $ssh_user@$remote não aceitou; antes: make link ARGS=remote"; finish ""; }
}

# ---------------------------------------------------------------- comandos
cmd_status() {
    echo "llama.cpp para o modo 3 (D-023): tag $llama_tag"
    if have glslc || [ -x "$tools/root/usr/bin/glslc" ]; then ok "glslc (compilador de shaders)"
    else miss "glslc ausente: 'llm.sh setup' o baixa para .tools/ (sem instalar)"; fi
    if [ -x "$bin/llama-bench" ] && [ -x "$bin/ggml-rpc-server" ]; then ok "llama.cpp compilado em $bin"
    else miss "llama.cpp ainda não compilado: tools/mk llm setup"; fi
    for pair in "small:$small_name:$small_bytes" "large:$large_name:$large_bytes"; do
        kind=${pair%%:*}; rest=${pair#*:}; m=${rest%%:*}; want=${rest#*:}
        if [ ! -f "$models/$m" ]; then note "modelo $m: não baixado (tools/mk llm model --model $kind)"; continue; fi
        got=$(wc -c < "$models/$m" | tr -d ' ')
        # Só o tamanho aqui (a soma de 9 GB demora); quem confere a soma é o comando model.
        if [ "$got" = "$want" ]; then ok "modelo $m ($(du -h "$models/$m" | cut -f1))"
        else note "modelo $m: incompleto ($got de $want bytes); tools/mk llm model --model $kind continua o download"; fi
    done
    if [ -n "$remote" ]; then
        if reach "$remote" "$rpc_port"; then ok "servidor RPC respondendo em $remote:$rpc_port"
        else note "nada escuta em $remote:$rpc_port (tools/mk llm start --remote $remote)"; fi
    fi
    finish "pronto para o bench."
}

# Baixa e extrai, em .tools/root, os pacotes que faltam para compilar. Só leitura no sistema.
fetch_tools() {
    need=
    have glslc || [ -x "$tools/root/usr/bin/glslc" ] || need="$need glslc libshaderc1"
    [ -f /usr/include/spirv/unified1/spirv.hpp ] || [ -f "$tools/root/usr/include/spirv/unified1/spirv.hpp" ] || need="$need spirv-headers"
    [ -z "$need" ] && { ok "ferramentas de compilação presentes"; return 0; }
    if ! have apt || ! have dpkg; then
        miss "faltam:$need, e não há apt/dpkg para baixá-los sem instalar. Instale glslc (shaderc) e os cabeçalhos SPIR-V pelo gerenciador de pacotes da sua distribuição"
        return 1
    fi
    echo "  ...baixando$need com 'apt download' e extraindo em .tools/root (nada é instalado)"
    [ $dry_run -eq 1 ] && { printf '  [dry-run] apt download%s; dpkg -x\n' "$need"; return 0; }
    mkdir -p "$tools/pkgs" "$tools/root" || return 1
    # shellcheck disable=SC2086
    (cd "$tools/pkgs" && apt download $need >/dev/null 2>&1) || { miss "apt download falhou (sem internet?)"; return 1; }
    for p in "$tools"/pkgs/*.deb; do dpkg -x "$p" "$tools/root" || { miss "dpkg -x falhou em $p"; return 1; }; done
    ok "extraídos em .tools/root:$need"
}

cmd_setup() {
    echo "Preparar o llama.cpp $llama_tag em $src"
    for t in git cmake; do have "$t" || miss "$t ausente"; done
    have c++ || have g++ || have clang++ || miss "compilador C++ ausente"
    [ $missing -gt 0 ] && finish ""
    fetch_tools || finish ""
    if [ ! -d "$src/.git" ]; then
        run git clone -q --depth 1 --branch "$llama_tag" "$llama_repo" "$src" || { miss "git clone falhou"; finish ""; }
    fi
    if [ $dry_run -eq 0 ]; then
        got=$(git -C "$src" rev-parse HEAD 2>/dev/null)
        # A tag pode ser movida no repositório de origem; o commit fixado é o que vale.
        [ "$got" = "$llama_commit" ] || { miss "o código em $src é o commit ${got:-?}, não o fixado $llama_commit; apague a pasta e rode de novo"; finish ""; }
        ok "código no commit fixado $llama_commit"
    fi
    if [ ! -f "$src/build/build.ninja" ] && [ ! -f "$src/build/Makefile" ]; then
        gen=; have ninja && gen="-G Ninja"
        # shellcheck disable=SC2086
        run with_tools cmake -S "$src" -B "$src/build" $gen -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$tools/root/usr" \
            -DGGML_VULKAN=ON -DGGML_RPC=ON -DBUILD_SHARED_LIBS=OFF -DLLAMA_CURL=OFF -DLLAMA_BUILD_TESTS=OFF \
            -DLLAMA_BUILD_EXAMPLES=OFF -DLLAMA_BUILD_SERVER=OFF > "$tools/llama-configure.log" 2>&1 ||
            { miss "o cmake falhou; veja $tools/llama-configure.log"; finish ""; }
    fi
    echo "  ...compilando com $jobs processo(s), prioridade baixa (pode levar dezenas de minutos; log em .tools/llama-build.log)"
    run with_tools nice -n 15 cmake --build "$src/build" -j "$jobs" --target llama-bench ggml-rpc-server llama-completion \
        > "$tools/llama-build.log" 2>&1 || { miss "a compilação falhou; veja $tools/llama-build.log"; finish ""; }
    [ $dry_run -eq 1 ] || { [ -x "$bin/llama-bench" ] && [ -x "$bin/ggml-rpc-server" ]; } || { miss "a compilação terminou sem os binários em $bin"; finish ""; }
    ok "llama-bench e ggml-rpc-server em $bin"
    finish "llama.cpp pronto."
}

cmd_model() {
    pick_model
    echo "Modelo: $model_path"
    [ -n "$model_url" ] || { [ -f "$model_path" ] && ok "arquivo próprio (soma não conferida: não é um dos fixados)" || miss "o arquivo não existe"; finish "modelo pronto."; }
    have curl || { miss "curl ausente"; finish ""; }
    have sha256sum || { miss "sha256sum ausente"; finish ""; }
    mkdir -p "$models" || exit 1
    # -C -: continua um download interrompido. A soma no fim é o que garante o arquivo.
    run curl -fL -C - --retry 5 -sS -o "$model_path" "$model_url" || { miss "o download falhou (rode de novo: ele continua de onde parou)"; finish ""; }
    [ $dry_run -eq 1 ] && finish "(--dry-run: nada baixado)"
    got=$(sha256sum "$model_path" | cut -d' ' -f1)
    if [ "$got" = "$model_sha" ]; then ok "soma SHA-256 confere"
    else miss "a soma NÃO confere (veio $got, esperado $model_sha); apague o arquivo e baixe de novo"; fi
    finish "modelo pronto."
}

cmd_start() {
    echo "Servidor RPC do llama.cpp em $remote"
    need_remote
    [ $dry_run -eq 1 ] || [ -x "$bin/ggml-rpc-server" ] || { miss "sem $bin/ggml-rpc-server; antes: tools/mk llm setup"; finish ""; }
    if [ $dry_run -eq 1 ]; then
        echo "  [dry-run] enviar ggml-rpc-server para ~/roda de $ssh_user@$remote e iniciar em $remote:$rpc_port"
        finish "(--dry-run: nada enviado)"
    fi
    rsh 'mkdir -p roda && cat > roda/ggml-rpc-server && chmod +x roda/ggml-rpc-server' < "$bin/ggml-rpc-server" ||
        { miss "não enviou o servidor por SSH"; finish ""; }
    ok "ggml-rpc-server enviado para ~/roda"
    rsh 'pkill -f "[g]gml-rpc-server" >/dev/null 2>&1; true'
    # Só o nohup vai para o fundo, já sem a saída da sessão (senão o ssh daqui espera para sempre; H-010).
    rsh "cd roda || exit 1; nohup ./ggml-rpc-server -H $remote -p $rpc_port${serve_devices:+ -d $serve_devices} > rpc.log 2>&1 < /dev/null &" ||
        { miss "não iniciou o servidor"; finish ""; }
    i=0
    while ! reach "$remote" "$rpc_port" && [ $i -lt $start_wait_s ]; do sleep 1; i=$((i + 1)); done
    if reach "$remote" "$rpc_port"; then
        ok "servidor RPC escutando em $remote:$rpc_port (só o IP do cabo; sem autenticação: D-023)"
        rsh 'grep -A4 "Devices:" roda/rpc.log' 2>/dev/null | sed 's/^/  | /'
    else
        miss "a porta $remote:$rpc_port não abriu em $start_wait_s s"
        rsh 'tail -n 8 roda/rpc.log' 2>/dev/null | sed 's/^/  | /'
    fi
    finish "servidor RPC no ar."
}

cmd_stop() {
    echo "Parar o servidor RPC em $remote"
    need_remote
    if [ $dry_run -eq 1 ]; then echo "  [dry-run] pkill ggml-rpc-server em $remote"; finish "(--dry-run)"; fi
    if rsh 'pkill -f "[g]gml-rpc-server"' >/dev/null 2>&1; then ok "servidor RPC parado"; else ok "nenhum servidor RPC rodando"; fi
    finish "parado."
}

# Roda um comando sob o teto de memória de --mem-limit-mib (escopo do systemd do usuário, sem swap, para o teto
# valer de verdade); sem teto, roda direto.
limited() {
    if [ "$mem_limit" -gt 0 ]; then
        systemd-run --user --scope -q -p "MemoryMax=${mem_limit}M" -p MemorySwapMax=0 "$@"
    else
        "$@"
    fi
}

# Roda o llama-bench num caso e imprime as linhas de resultado. $1 = nome do arquivo (sem extensão); $2 = rótulo;
# o resto são opções do llama-bench.
bench_case() {
    out=$outdir/$1.json; label=$2; shift 2
    if [ $dry_run -eq 1 ]; then printf '  [dry-run] %s: llama-bench -m %s -ngl %s -r %s -o json %s\n' "$label" "$model_path" "$ngl" "$repeat" "$*"; return 0; fi
    if limited "$bin/llama-bench" -m "$model_path" -ngl "$ngl" -r "$repeat" -o json "$@" > "$out" 2> "$out.log"; then
        # Uma linha por teste do llama-bench: prompt (n_gen = 0) e geração (n_gen > 0).
        # LC_ALL=C: num locale de vírgula decimal o mawk lê "155.3" como 155 (o mesmo defeito de H-011).
        LC_ALL=C awk -v label="$label" '
            /"n_prompt"/ { gsub(/[^0-9]/, "", $2); np = $2 }
            /"n_gen"/    { gsub(/[^0-9]/, "", $2); ng = $2 }
            /"avg_ts"/   { gsub(/[^0-9.]/, "", $2); ts = $2 }
            /"stddev_ts"/ { gsub(/[^0-9.]/, "", $2); sd = $2
                            printf "  %-9s %9.1f +- %6.1f tokens/s  %s\n", (ng + 0 > 0 ? "generate" : "prompt"), ts, sd, label; n++ }
            END { if (n == 0) exit 1 }' "$out" || { miss "$label: o llama-bench não devolveu medidas (veja $out)"; return 1; }
    else
        # O motivo, quando dá para saber: memória da PLACA (o driver recusou) não é o teto de RAM desta máquina.
        if grep -q "ErrorOutOfDeviceMemory\|failed to allocate .* buffer" "$out.log"; then why=" (não coube na memória da placa)"
        elif [ "$mem_limit" -gt 0 ]; then why=" (com teto de $mem_limit MiB de RAM: pode ter sido encerrado por ele)"
        else why=; fi
        miss "$label: o llama-bench falhou$why: $(tail -n 2 "$out.log" | tr '\n' ' ')"
        return 1
    fi
}

cmd_bench() {
    pick_model
    echo "Bench do modo 3: $(basename "$model_path"), $repeat repetição(ões), ngl $ngl"
    if [ $dry_run -eq 0 ]; then
        [ -x "$bin/llama-bench" ] || { miss "sem $bin/llama-bench; antes: tools/mk llm setup"; finish ""; }
        [ -f "$model_path" ] || { miss "sem o modelo $model_path; antes: tools/mk llm model --model $model"; finish ""; }
        [ "$mem_limit" -eq 0 ] || have systemd-run || { miss "--mem-limit-mib precisa do systemd-run (systemd do usuário); sem ele, rode sem o teto"; finish ""; }
        if [ -n "$remote" ] && ! reach "$remote" "$rpc_port"; then
            miss "o servidor RPC não responde em $remote:$rpc_port; antes: tools/mk llm start --remote $remote"; finish ""
        fi
    fi
    outdir=${out_dir:-$root/experiments/llm-$(date -u +%Y%m%dT%H%M%SZ)}
    [ $dry_run -eq 1 ] || mkdir -p "$outdir" || exit 1
    # shellcheck disable=SC2086
    bench_case local "só esta máquina${device:+ ($device)}" ${device:+-dev $device}
    # shellcheck disable=SC2086
    [ -n "$remote" ] && bench_case rpc "esta + $remote${rpc_device:+ ($rpc_device)}" --rpc "$remote:$rpc_port" ${rpc_device:+-dev $rpc_device}
    [ $dry_run -eq 1 ] || echo "  arquivos: $outdir"
    finish "bench concluído (uma medição não prova desempenho geral; registre ambiente e variação)."
}

case $command in
    status) cmd_status ;;
    setup) cmd_setup ;;
    model) cmd_model ;;
    start) cmd_start ;;
    stop) cmd_stop ;;
    bench) cmd_bench ;;
esac
