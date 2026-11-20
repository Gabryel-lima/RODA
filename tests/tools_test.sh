#!/bin/sh
# tools_test.sh — testes de tools/preflight.sh, tools/bundle.sh, tools/report.sh, tools/reverse.sh, tools/experiment.sh, tools/link.sh e tools/docs.sh.
# Uso: tests/tools_test.sh <caso> <raiz do projeto> <binário roda>
#   preflight_ok       esta máquina (que compila o projeto) passa: sai 0 e diz "pronto"
#   preflight_missing  sem cmake e sem compilador: sai 1, diz FALTA e imprime o comando (sem rodá-lo)
#   preflight_old_cxx  compilador que recusa <format> (GCC 12) e cabeçalhos do Vulkan ausentes: sai 1 com FALTA
#   preflight_args     opção inválida sai com 2
#   bundle             o pacote tem o código, não tem build/chave/inventário, extrai e configura
#   bundle_args        opção inválida sai com 2
#   report             --quick --stdout tem todas as seções e nenhum dado pessoal; falha sem binário
#   report_ficha       a ficha do report.sh (D-062), lida de relatórios de formato real: GPU de verdade x por software, dirty, testes que falharam e pulados,
#                      selftest FAIL, backend fora, prazo estourado, "Não testado ou com limite"; arquivo que não é relatório sai 1; combina mal com --quick (2)
#   report_args        opções inválidas saem com 2
#   reverse_check          sem Node nem REA: sai 1, diz FALTA, imprime o comando e não instala nada
#   reverse_check_node_old Node fora das faixas do REA (20, 23, 22.0.0): FALTA com o motivo
#   reverse_install_gate   sem --yes e sem terminal: recusa e o npm nunca é chamado
#   reverse_install        com --yes: npm --prefix local, versão fixada, sem -g/sudo, sem `rea setup`
#   reverse_args           opções inválidas saem com 2
#   experiment_dry         --dry-run imprime o plano sem binário, sem rodar nada e sem criar pasta
#   experiment_run         roda as cargas certas com as opções certas, grava os arquivos, higieniza e resume
#   experiment_remote      com --remote: as opções globais vêm antes do comando e só nas execuções remotas
#   experiment_fail        uma execução que falha não interrompe as outras: sai 1 e a falha vai para o resumo
#   experiment_args        opções inválidas saem com 2; sem binário sai com 1
#   gui_args           gui.sh: opções e comandos inválidos saem com 2 sem chamar nada
#   gui_setup          gui.sh com git falso: clona o tag fixo do Dear ImGui e confere o commit (outro commit sai 1); --dry-run não executa
#   gui_build          gui.sh: sem o setup diz o passo anterior; configura com -DRODA_BUILD_GUI=ON, compila roda-gui e test_gui com -j 2 e nice; build sem binário sai 1
#   gui_shot           gui.sh: roda o roda-gui sem janela com test-all e grava a captura; sem build diz o passo anterior
#   sd_args            sd.sh: opções e comandos inválidos saem com 2 sem chamar nada
#   sd_setup           sd.sh com git/cmake falsos: clona a tag fixa, confere o commit e o do ggml, configura SEMPRE com Vulkan, sem WebP/WebM e com o -isystem dos cabeçalhos SPIR-V extraídos, compila sd-cli com -j 2 e nice; commit errado, ggml errado e build sem binário saem 1; --dry-run não executa
#   sd_status          sd.sh status só lê: aponta o que falta e o passo anterior
#   llm_args           opções e comandos inválidos saem com 2 sem chamar nada
#   llm_setup          clona a tag fixa, confere o commit, configura com Vulkan e RPC, compila com -j 2 e nice;
#                      commit diferente do fixado ou compilação sem binários: sai 1; --dry-run não executa
#   llm_model          soma errada sai 1; modelo cortado aparece como incompleto; arquivo próprio é aceito com aviso
#   llm_bench          lê prompt e geração do JSON (também em locale de vírgula), passa -ngl/-r/-dev, usa --rpc só
#                      com --remote; servidor fora, llama-bench falhando ou sem medidas: sai 1
#   llm_start          envia o binário compilado, para o antigo, inicia só no IP dado sem prender o SSH; porta que não
#                      abre ou SSH recusado: sai 1
#   link_desk          desk passa o comando inteiro e devolve o código e a saída dele; push manda cada arquivo com o modo certo
#   link_droptest      cabo falso que cai e volta: mede o cliente e o servidor (vigia), religa e abre sessão nova;
#                      servidor que não solta a conexão, bench que não falha ou serve morto: sai 1
#   vk_validate            sem as camadas sai com 1 e a frase-padrão, sem rodar o teste (a pasta do sistema é trocada: vale em qualquer máquina,
#                          nunca pula); teste pulado (77) faz o script sair com 77, nunca 0; VUID na saída sai com 1; ok sai com 0
#   link_guide         o passo a passo da origem (cada passo que falta vira AGORA, em ordem; pronto sai 0), o lado do alvo ao vivo,
#                      e nada muda no sistema
#   link_usb_args      opções inválidas de usb.sh e roda-auto.sh saem com 2
#   link_usb_list      só discos USB removíveis; recusa o do sistema (inclusive com LVM dois níveis abaixo), o interno e o não-removível
#   link_usb_prepare   recusa origem sem IP, destino do sistema, ISO e montagem somente leitura; sem roda-auto.sh, link.sh, binário ou chave
#                      diz o que falta e o passo anterior, sem gravar nada; pronto grava o kit com somas
#   link_usb_auto      roda-auto.sh para na primeira etapa que falha (ao vivo, somas, IP, origem) e só então info, selftest, serve
#   link_args          opções e comandos inválidos saem com 2 sem chamar nada; o --help lista os comandos
#   link_no_cable      porta sem sinal: sai 1 com FALTA; o Wi-Fi não conta como porta; duas portas: pede --iface
#   link_no_ip         check sem IP na faixa: sai 1 e IMPRIME o comando (nmcli se ele cuida da porta, senão ip) e o
#                      desfazer, sem mudar nada nem chamar sudo; sem NetworkManager, o apply também não muda nada
#   link_ready         cliente com IP e servidor escutando: sai 0 com o REMOTE certo; servidor parado: sai 1;
#                      chave 644: AVISO; sem chave: FALTA com o make keygen
#   link_alvo          alvo (D-040): recusa fora do ao vivo; sem confirmação não aplica; com --yes põe IP fixo com gateway e DNS por sudo e a AMD em high (a NVIDIA fica); desfazer volta tudo
#   link_apply         apply sem --yes nem terminal recusa; com --yes cria roda-direto certa, ativa e corrige a chave,
#                      sem sudo; troca a conexão existente; NetworkManager recusando: FALTA com o comando; undo
#   link_offer         sem IP do cabo recusa; --dry-run não serve; serve só no IP do cabo, na porta pedida
#   link_serve         baixa, confere as somas, chave 600; info, selftest e só então serve no IP do cabo; selftest
#                      falhando, somas erradas ou sem IP: sai 1 sem emprestar nada
#   ci_args            opções inválidas de ci.sh saem com 2 (repo/ref com caractere perigoso, --ref fora do run) sem chamar o gh
#   ci_flow            status sem variável = PAUSADO e só lê; resume/pause gravam e CONFEREM relendo; run dispara no --ref certo;
#                      gh falhando, valor que não colou e gh ausente saem com 1; --repo chega ao gh; nunca sudo
#   ci_workflow_gate   o ci.yml tem o interruptor (CI_ENABLED) no job e o workflow_dispatch (senão a pausa não pausa)
#   docs_args          opções e comandos inválidos de docs.sh saem com 2; fonte fora da lista no stamp também
#   docs_check         árvore falsa em dia sai 0; tradução ausente, fonte alterada, marcador de outra fonte, link faltando
#                      (de cada lado) e arquivo órfão em docs/en/ saem com 1, cada um com o seu motivo; o check não escreve nada
#   docs_stamp         o stamp regrava só a primeira linha da tradução e o check volta a passar; sem marcador ou sem tradução sai 1
#   docs_pdf           sem pdflatex, make docs-pdf diz o que instalar antes (D-041)
#   resumo             Markdown com as tabelas; escolhe o experimento completo certo; FALTA com o passo anterior (D-041)
#   apply_e2e          roda apply com processos de verdade: o estágio vai ao servidor, o modelo chega byte a byte, o segundo apply pula, --force reenvia, --dry-run não envia, arquivo ruim não deixa metade copiada (D-048)
#   model_put_e2e      roda serve --model-dir e roda model-put/plan --remote-model de verdade: arquivo byte a byte, 0600, sem temporário, erros e servidor sem --model-dir (D-044)\n#   precedence         cada pré-requisito ausente diz o quê, o passo anterior e o porquê (D-041): preflight, report, inventory, bundle, usb, vk-validate, docs, ci, reverse, roda-check.cmd,
#                      tools/mk sem make e os alvos do Makefile que chamam programa direto (cmake, ctest, glslang, python, pip, g++, clang++, build ausente) e o CMake com compilador sem <format>, `ml-demo` sem NumPy
#   win_disk           a leitura de disco sem cache do Windows compila com MinGW (-Werror) e é o ramo do Windows, não o stub; sem MinGW: 77 (D-049)
#   win_vulkan         o backend Vulkan compila para Windows (MinGW) e o loader padrão só abre de System32; sem MinGW: 77
#   winpkg             o pacote do Windows tem os arquivos, CRLF, somas certas e nunca a chave; exe sem MZ é recusado
#   spread_seam        o spread entrega as tarefas por submit_spread_task (nada de submit/submit_hedged direto em spread.cpp)
#   glslang_args       glslang.sh: opções e comandos inválidos saem com 2 sem chamar curl nem dpkg; o --help lista os comandos
#   glslang_setup      glslang.sh com pacote falso (sem rede): a soma errada descarta o arquivo SEM abrir (dpkg nunca roda) e sai 1; soma certa extrai só o
#                      glslangValidator, confere a versão e não baixa de novo; pacote sem o binário ou com versão errada sai 1; sem curl diz o passo anterior; sem sudo nem apt
#   glslang_status     glslang.sh status só lê: sem o fixado diz o passo anterior; fixado com o carimbo dos .spv.inc passa; carimbo diferente ou binário que não roda sai 1
#   glslang_spirv      spirv_current.cmake: com o glslang fixado, carimbo diferente FALHA (não pula) e conteúdo diferente falha; o fixado vence o do sistema;
#                      sem o fixado, versão de outra pula com o passo anterior (D-058)
#   syserr_locale      o texto de erro do sistema (system_error_text) sai em inglês com o processo num locale pt_BR traduzido: monta o locale e um catálogo libc.mo
#                      em pasta temporária (sem root) e roda o test_syserr (3º argumento); sem localedef, python3 ou a fonte do pt_BR sai 77
#   status_english     nenhuma mensagem de Status (Errc::..., "texto") em src, backends e include tem português (D-004; H-024)
#                      (o guarda forte, por lista de palavras em inglês, é o teste `status_words`: tests/status_words_test.py)
# Ferramentas: sh, tar, grep, mktemp, cmake (só no caso bundle).
set -u
unset MAKELEVEL MAKEFLAGS MFLAGS
case_=$1
root=$2
roda=${3:-}
fail() { echo "FALHOU: $*" >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

case $case_ in
preflight_ok)
    out=$(sh "$root/tools/preflight.sh" 2>&1) || fail "preflight falhou nesta máquina: $out"
    printf '%s\n' "$out" | grep -q "pronto para compilar" || fail "sem a frase final: $out"
    printf '%s\n' "$out" | grep -q "<format>" || fail "não testou <format>: $out"
    ;;
preflight_missing)
    mkdir "$tmp/bin"
    for b in sh awk sed grep cat ls uname head tr sort mktemp rm mkdir basename printf; do
        p=$(command -v "$b") && ln -s "$p" "$tmp/bin/$b"
    done
    out=$(PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/preflight.sh" 2>&1); rc=$?
    [ $rc -eq 1 ] || fail "esperava sair com 1, saiu com $rc: $out"
    printf '%s\n' "$out" | grep -q "FALTA  cmake" || fail "não apontou o cmake: $out"
    printf '%s\n' "$out" | grep -q "FALTA  compilador" || fail "não apontou o compilador: $out"
    printf '%s\n' "$out" | grep -q "não instala nada" || fail "não avisou que não instala: $out"
    ;;
preflight_old_cxx)
    # Um "g++" falso na frente do PATH: recusa o teste do <format> (como o GCC 12) e o do vulkan.h.
    mkdir "$tmp/fake"
    cat > "$tmp/fake/g++" <<'FAKE'
#!/bin/sh
[ "$1" = "--version" ] && { echo "g++ (falso) 12.0.0"; exit 0; }
for last; do :; done
case $(basename "$last") in
    f.cpp) echo "fatal error: format: No such file or directory" >&2; exit 1 ;;
    v.cpp) echo "fatal error: vulkan/vulkan.h: No such file or directory" >&2; exit 1 ;;
esac
exit 0
FAKE
    chmod +x "$tmp/fake/g++"
    out=$(PATH="$tmp/fake:$PATH" sh "$root/tools/preflight.sh" 2>&1); rc=$?
    [ $rc -eq 1 ] || fail "esperava sair com 1, saiu com $rc: $out"
    printf '%s\n' "$out" | grep -q "FALTA  g++ não compila C++20 com <format>" || fail "não acusou o <format>: $out"
    printf '%s\n' "$out" | grep -q "FALTA  cabeçalhos do Vulkan (vulkan/vulkan.h)" || fail "não acusou o vulkan.h ausente: $out"
    ;;
preflight_args)
    sh "$root/tools/preflight.sh" --bogus >/dev/null 2>&1; [ $? -eq 2 ] || fail "--bogus aceito"
    ;;
bundle)
    # Uma chave de verdade na árvore (o .gitignore a ignora) e a pasta build/: nenhuma pode entrar.
    key="$root/zz-teste-bundle-$$.key"
    trap 'rm -f "$key"; rm -rf "$tmp"' EXIT
    echo "segredo" > "$key"
    sh "$root/tools/bundle.sh" --out "$tmp/dist" >/dev/null || fail "bundle.sh falhou"
    t=$(ls "$tmp"/dist/roda-*.tar.gz 2>/dev/null | head -n1)
    [ -n "$t" ] || fail "sem .tar.gz em $tmp/dist"
    [ -f "$t.sha256" ] || fail "sem .sha256"
    list=$(tar tzf "$t")
    for f in roda/CMakeLists.txt roda/Makefile roda/docs/rede.md roda/src/cli/main.cpp roda/tools/preflight.sh; do
        printf '%s\n' "$list" | grep -qx "$f" || fail "$f ausente do pacote"
    done
    printf '%s\n' "$list" | grep -E '^roda/(build[^/]*|dist|inventory|\.git)/|\.key$' && fail "entrou o que não podia (acima)"
    mkdir "$tmp/x" && tar xzf "$t" -C "$tmp/x" || fail "não extraiu"
    (cd "$tmp/x/roda" && cmake -S . -B b >/dev/null 2>&1) || fail "o pacote extraído não configura no cmake"
    (cd "$tmp/dist" && sha256sum -c ./*.sha256 >/dev/null 2>&1) || fail "soma não confere"
    ;;
bundle_args)
    for a in "--bogus" "--out" "--out -x"; do
        # shellcheck disable=SC2086
        sh "$root/tools/bundle.sh" $a >/dev/null 2>&1; [ $? -eq 2 ] || fail "bundle.sh $a deveria sair com 2"
    done
    ;;
report)
    [ -x "$roda" ] || fail "binário roda não passado/inexistente: $roda"
    out=$(RODA_BUILD_DIR=$(dirname "$roda") sh "$root/tools/report.sh" --quick --label teste-ci --stdout 2>&1) || fail "report falhou: $out"
    for s in "Pré-requisitos" "Versão" "Backends e dispositivos" "Inventário da máquina" "Testes" "roda selftest" "roda bench"; do
        printf '%s\n' "$out" | grep -q "^## $s" || fail "seção '$s' ausente"
    done
    printf '%s\n' "$out" | grep -q "PASS cpu:0" || fail "selftest do cpu:0 sem PASS"
    # A ficha (D-062) vem ANTES das seções e diz que a GPU deste container é por software.
    fl=$(printf '%s\n' "$out" | grep -n "^## Ficha" | head -n1 | cut -d: -f1)
    pl=$(printf '%s\n' "$out" | grep -n "^## Pré-requisitos" | head -n1 | cut -d: -f1)
    [ -n "$fl" ] && [ -n "$pl" ] && [ "$fl" -lt "$pl" ] || fail "a ficha não vem antes das seções (ficha na linha '$fl', pré-requisitos na '$pl')"
    printf '%s\n' "$out" | grep -q "Não testado ou com limite" || fail "a ficha não lista o que não foi testado"
    # O relatório passa pelo sanitize? Finge que o "nome da máquina" é o rótulo, que aparece no cabeçalho.
    out=$(RODA_SANITIZE_HOST=teste-ci RODA_BUILD_DIR=$(dirname "$roda") sh "$root/tools/report.sh" --quick --label teste-ci --stdout 2>&1) || fail "report falhou (2)"
    printf '%s\n' "$out" | grep -qF "teste-ci" && fail "o relatório não passou pelo sanitize.sh"
    printf '%s\n' "$out" | grep -q '<host>' || fail "o marcador <host> não apareceu"
    # Sem binário: avisa e sai com 1 (nunca gera relatório vazio).
    RODA_BUILD_DIR="$tmp/inexistente" sh "$root/tools/report.sh" --quick --stdout >/dev/null 2>&1
    [ $? -eq 1 ] || fail "sem binário deveria sair com 1"
    ;;
report_ficha)
    fx=$root/tests/fixtures
    fch() { sh "$root/tools/report.sh" --ficha-from "$1" 2>&1; }
    # Máquina com GPU de verdade, tudo passou, commit limpo.
    out=$(fch "$fx/report_gpu_ok.md") || fail "ficha do gpu_ok falhou: $out"
    printf '%s\n' "$out" | grep -q "^## Ficha" || fail "sem o título da ficha: $out"
    printf '%s\n' "$out" | grep -q "GPU de verdade (discrete_gpu); driver radv Mesa 26.0" || fail "a GPU de verdade não foi reconhecida: $out"
    printf '%s\n' "$out" | grep -q "Nenhuma GPU de verdade" && fail "disse que não houve GPU de verdade, mas houve: $out"
    printf '%s\n' "$out" | grep -q "COM alterações não commitadas" && fail "commit limpo marcado como dirty: $out"
    printf '%s\n' "$out" | grep -q "Testes:\*\* 100% passaram (128 de 128); 3 pulado(s)" || fail "resumo dos testes errado: $out"
    printf '%s\n' "$out" | grep -q "Selftest:\*\* PASS em 2 dispositivo(s)" || fail "selftest errado: $out"
    printf '%s\n' "$out" | grep -q "Etapas:\*\* as 6 saíram com 0" || fail "etapas erradas: $out"
    printf '%s\n' "$out" | grep -q "Bench:\*\* 10 rodada(s) por fase; conferência PASS em 2 e FAIL em 0; maior cv entre as fases: 14%" || fail "bench errado: $out"
    printf '%s\n' "$out" | grep -q "3 teste(s) pulado(s) por falta de hardware ou ferramenta: pulado não é passou" || fail "faltou o aviso dos testes pulados: $out"
    printf '%s\n' "$out" | grep -q "Pela rede: este relatório nunca usa --remote" || fail "faltou a linha fixa da rede: $out"
    # A GPU de verdade sem PASS no selftest aparece como não testada.
    sed 's/  PASS vulkan:0/  FAIL vulkan:0/' "$fx/report_gpu_ok.md" > "$tmp/gpu_nopass.md"
    out=$(fch "$tmp/gpu_nopass.md") || fail "ficha do gpu_nopass falhou: $out"
    printf '%s\n' "$out" | grep -q "GPU de verdade sem PASS no selftest: vulkan:0" || fail "GPU de verdade sem PASS não apareceu como não testada: $out"
    printf '%s\n' "$out" | grep -q "FAIL em 1: vulkan:0" || fail "o selftest FAIL não apareceu: $out"
    # Relatório ruim: software, dirty, teste falhou, selftest FAIL, backend fora, prazo, muitos avisos.
    out=$(fch "$fx/report_bad.md") || fail "ficha do bad falhou: $out"
    printf '%s\n' "$out" | grep -q "GPU POR SOFTWARE (a CPU emulando); driver llvmpipe" || fail "o lavapipe não foi marcado como software: $out"
    printf '%s\n' "$out" | grep -q "Nenhuma GPU de verdade foi exercitada" || fail "faltou 'Nenhuma GPU de verdade': $out"
    printf '%s\n' "$out" | grep -q "abc1234-dirty.*COM alterações não commitadas" || fail "dirty não marcado: $out"
    printf '%s\n' "$out" | grep -q "99% passaram (127 de 128); \*\*1 teste(s) com FALHA" || fail "testes que falharam não aparecem: $out"
    printf '%s\n' "$out" | grep -q "PASS em 1, \*\*FAIL em 1: vulkan:0\*\*" || fail "selftest FAIL não aparece: $out"
    printf '%s\n' "$out" | grep -q "Etapas:\*\* 1 de 6 com falha: roda bench (saída 124, prazo estourado)" || fail "prazo estourado não aparece: $out"
    printf '%s\n' "$out" | grep -q "Backend sem uso: vulkan unavailable (unavailable: Vulkan loader did not open" || fail "backend fora não aparece: $out"
    printf '%s\n' "$out" | grep -q "Backend sem uso: opencl not_built" || fail "backend not_built não aparece: $out"
    printf '%s\n' "$out" | grep -q "Preflight com 7 aviso(s): aviso numero 1; .*aviso numero 5; \.\.\." || fail "avisos do preflight (cortados em 5) errados: $out"
    # Relatório real deste container (--quick): software, sem testes, números do bench não valem.
    out=$(fch "$fx/report_quick_real.md") || fail "ficha do relatório real falhou: $out"
    printf '%s\n' "$out" | grep -q "vulkan:0: llvmpipe.*GPU POR SOFTWARE" || fail "lavapipe real não marcado como software: $out"
    printf '%s\n' "$out" | grep -q "Testes:\*\* não rodaram (--quick)" || fail "--quick não aparece nos testes: $out"
    printf '%s\n' "$out" | grep -q "os números do bench NÃO valem como medida" || fail "faltou o aviso do bench --quick: $out"
    printf '%s\n' "$out" | grep -q "Inventário:\*\* 3 de 15 comando(s) sem saída 0" || fail "inventário errado: $out"
    # Não é um relatório / não existe: sai 1 dizendo o que fazer.
    printf 'isto não é um relatório\n' > "$tmp/lixo.md"
    out=$(fch "$tmp/lixo.md"); rc=$?
    [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "isto não parece um relatório do report.sh" || fail "arquivo que não é relatório deveria sair 1 ($rc): $out"
    out=$(fch "$tmp/nao-existe.md"); rc=$?
    [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "FALTA  .*nao-existe.md: antes, gere o relatório (make report)" || fail "arquivo ausente deveria sair 1 com a frase-padrão ($rc): $out"
    # Combinar com opção de geração é uso errado.
    sh "$root/tools/report.sh" --ficha-from "$fx/report_gpu_ok.md" --quick >/dev/null 2>&1; [ $? -eq 2 ] || fail "--ficha-from com --quick deveria sair 2"
    sh "$root/tools/report.sh" --ficha-from >/dev/null 2>&1; [ $? -eq 2 ] || fail "--ficha-from sem caminho deveria sair 2"
    ;;
report_args)
    for a in "--bogus" "--label" "--label -x" "--out" "--bench-repeat 0" "--bench-repeat 1001" "--bench-repeat abc"; do
        # shellcheck disable=SC2086
        sh "$root/tools/report.sh" $a --stdout >/dev/null 2>&1; [ $? -eq 2 ] || fail "report.sh $a deveria sair com 2"
    done
    RODA_REPORT_TIMEOUT=0 sh "$root/tools/report.sh" --stdout >/dev/null 2>&1; [ $? -eq 2 ] || fail "RODA_REPORT_TIMEOUT=0 aceito"
    ;;
reverse_check)
    # PATH só com o essencial: sem node, sem npm, sem rea, sem java.
    mkdir "$tmp/bin"
    for b in sh awk sed grep cat ls uname head tr sort mktemp rm mkdir basename dirname printf dirname; do
        p=$(command -v "$b") && ln -sf "$p" "$tmp/bin/$b"
    done
    out=$(RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" check 2>&1); rc=$?
    [ $rc -eq 1 ] || fail "esperava sair com 1, saiu com $rc: $out"
    printf '%s\n' "$out" | grep -q "FALTA  Node.js" || fail "não apontou o Node: $out"
    printf '%s\n' "$out" | grep -q "FALTA  REA não instalado" || fail "não apontou o REA: $out"
    printf '%s\n' "$out" | grep -q "npm install --prefix" || fail "não imprimiu o comando de instalação: $out"
    printf '%s\n' "$out" | grep -q "AVISO  craft-anything-cli ausente" || fail "Craft Anything deveria ser AVISO, não FALTA: $out"
    printf '%s\n' "$out" | grep -q "Nada foi instalado" || fail "não avisou que não instala: $out"
    [ ! -e "$tmp/local" ] || fail "o check criou a pasta local (deveria ser só leitura)"
    ;;
reverse_check_node_old)
    mkdir "$tmp/bin"
    for b in sh awk sed grep cat ls uname head tr sort mktemp rm mkdir basename dirname printf; do
        p=$(command -v "$b") && ln -sf "$p" "$tmp/bin/$b"
    done
    for v in 20.11.0 23.5.0 22.0.0 24.0.0 25.1.0 26.1.0; do
        printf '#!/bin/sh\necho v%s\n' "$v" > "$tmp/bin/node"; chmod +x "$tmp/bin/node"
        out=$(RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" check 2>&1)
        printf '%s\n' "$out" | grep -q "FALTA  Node.js" || fail "Node $v deveria ser recusado: $out"
    done
    # E as versões que servem: 22.23.4, 24.22.1, 26.12.1 e uma maior.
    for v in 22.23.4 22.99.0 24.22.1 26.12.1 27.0.0; do
        printf '#!/bin/sh\necho v%s\n' "$v" > "$tmp/bin/node"
        out=$(RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" check 2>&1)
        printf '%s\n' "$out" | grep -q "OK     Node.js $v" || fail "Node $v deveria ser aceito: $out"
    done
    ;;
reverse_install_gate|reverse_install)
    mkdir "$tmp/bin"
    for b in sh awk sed grep cat ls uname head tr sort mktemp rm mkdir basename dirname printf chmod wc; do
        p=$(command -v "$b") && ln -sf "$p" "$tmp/bin/$b"
    done
    printf '#!/bin/sh\necho v22.23.4\n' > "$tmp/bin/node"
    # npm falso: registra os argumentos e cria o executável que o npm de verdade criaria.
    cat > "$tmp/bin/npm" <<'FAKE'
#!/bin/sh
echo "$*" >> "$FAKE_LOG"
prefix=
while [ $# -gt 0 ]; do [ "$1" = "--prefix" ] && prefix=$2; shift; done
mkdir -p "$prefix/node_modules/.bin" "$prefix/node_modules/rea-agents"
printf '#!/bin/sh\necho "REA FALSO FOI EXECUTADO" >> "$FAKE_LOG"\n' > "$prefix/node_modules/.bin/rea"
chmod +x "$prefix/node_modules/.bin/rea"
printf '{\n  "version": "6.8.0"\n}\n' > "$prefix/node_modules/rea-agents/package.json"
FAKE
    chmod +x "$tmp/bin/node" "$tmp/bin/npm"
    : > "$tmp/log"
    if [ "$case_" = reverse_install_gate ]; then
        out=$(FAKE_LOG="$tmp/log" RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" install </dev/null 2>&1); rc=$?
        [ $rc -eq 1 ] || fail "sem --yes e sem terminal deveria sair com 1, saiu com $rc: $out"
        [ ! -s "$tmp/log" ] || fail "o npm foi chamado sem confirmação: $(cat "$tmp/log")"
        [ ! -e "$tmp/local" ] || fail "criou a pasta local sem confirmação"
        printf '%s\n' "$out" | grep -q "Nada foi alterado" || fail "não disse que nada mudou: $out"
        # Node velho: não instala nem com --yes.
        printf '#!/bin/sh\necho v20.0.0\n' > "$tmp/bin/node"
        out=$(FAKE_LOG="$tmp/log" RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" install --yes 2>&1); rc=$?
        [ $rc -eq 1 ] || fail "Node 20 com --yes deveria sair com 1: $out"
        [ ! -s "$tmp/log" ] || fail "o npm foi chamado com Node velho"
    else
        out=$(FAKE_LOG="$tmp/log" RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" install --yes 2>&1) || fail "install --yes falhou: $out"
        calls=$(cat "$tmp/log")
        [ "$(printf '%s\n' "$calls" | wc -l)" -eq 1 ] || fail "esperava uma chamada ao npm: $calls"
        printf '%s\n' "$calls" | grep -q -- "--prefix $tmp/local" || fail "sem --prefix da pasta local: $calls"
        printf '%s\n' "$calls" | grep -q "rea-agents@6.8.0" || fail "sem a versão fixada: $calls"
        printf '%s\n' "$calls" | grep -qE -- "(^| )(-g|--global)( |$)" && fail "instalou globalmente: $calls"
        printf '%s\n' "$calls" | grep -q "REA FALSO" && fail "o script executou o REA (rea setup): $calls"
        printf '%s\n' "$out" | grep -q "setup --client claude_code --dry-run" || fail "não imprimiu o comando do setup: $out"
        # Depois de instalado, o check enxerga a instalação local e a versão.
        out=$(RODA_REVERSE_LOCAL="$tmp/local" PATH="$tmp/bin" "$tmp/bin/sh" "$root/tools/reverse.sh" check 2>&1)
        printf '%s\n' "$out" | grep -q "OK     REA: instalação local.*versão 6.8.0" || fail "check não viu o REA local: $out"
        printf '%s\n' "$out" | grep -q "REA FALSO" && fail "check executou o REA"
        grep -q "REA FALSO" "$tmp/log" && fail "o REA foi executado em algum momento"
    fi
    ;;
reverse_args)
    for a in "--bogus" "foo" "check --yes" "--yes"; do
        # shellcheck disable=SC2086
        sh "$root/tools/reverse.sh" $a >/dev/null 2>&1; [ $? -eq 2 ] || fail "reverse.sh $a deveria sair com 2"
    done
    ;;
experiment_dry|experiment_run|experiment_remote|experiment_fail|experiment_args)
    # "roda" falso: registra os argumentos e devolve JSON mínimo de cada subcomando.
    mkdir -p "$tmp/build"
    cat > "$tmp/build/roda" <<'FAKE'
#!/bin/sh
echo "$*" >> "$FAKE_LOG"
for a; do [ "$a" = "--version" ] && { echo "roda 0.0.0-fake"; exit 0; }; done
cmd=
for a; do case $a in info|bench|spread) cmd=$a; break ;; esac; done
case "$*" in *"--tasks 4 "*) [ -n "${FAKE_FAIL_L3:-}" ] && { echo "explodiu" >&2; exit 1; } ;; esac
case $cmd in
    info) echo '{"host":"fakehost","backends":[]}' ;;
    bench) echo '{"devices":[{"id":"cpu:0","overlap_ceiling":0.25},{"id":"vulkan:0","overlap_ceiling":0.05}]}' ;;
    spread) echo '{"cases":[{"label":"cpu:0","wall_ms":{"cv":0.03}}],"best_single":"cpu:0","speedup_vs_best_single":1.5}' ;;
esac
FAKE
    chmod +x "$tmp/build/roda"
    : > "$tmp/log"
    exp() { FAKE_LOG="$tmp/log" RODA_BUILD_DIR="$tmp/build" RODA_SANITIZE_HOST=fakehost sh "$root/tools/experiment.sh" --out "$tmp/out" "$@"; }
    case $case_ in
    experiment_dry)
        out=$(RODA_BUILD_DIR="$tmp/inexistente" FAKE_LOG="$tmp/log" sh "$root/tools/experiment.sh" --out "$tmp/out" --dry-run --loads L2,L4 --remote 10.0.0.2:7700 --key-file k.key 2>&1) \
            || fail "--dry-run falhou: $out"
        printf '%s\n' "$out" | grep -q "Plano" || fail "sem o plano: $out"
        printf '%s\n' "$out" | grep -q -- "--iters 32" || fail "plano sem a carga L4: $out"
        printf '%s\n' "$out" | grep -q "L2_remote.json" || fail "plano sem a execução remota: $out"
        [ ! -s "$tmp/log" ] || fail "--dry-run executou o binário: $(cat "$tmp/log")"
        [ ! -e "$tmp/out" ] || fail "--dry-run criou pasta"
        ;;
    experiment_run)
        # Com um locale de vírgula decimal (pt_BR), o mawk lia "0.25" como 0 e o teto saía 0,0% calado.
        # Roda nele quando a máquina o tem; senão, no locale de quem chamou (no CI, C: não pega isso).
        lc=$(locale -a 2>/dev/null | grep -im1 '^pt_BR\.utf-\?8$')
        out=$(LC_ALL=${lc:-${LC_ALL:-}} exp --label maq-teste 2>&1) || fail "experiment falhou: $out"
        d=$(ls -d "$tmp"/out/maq-teste-* 2>/dev/null | head -n1)
        [ -n "$d" ] || fail "não criou a pasta: $out"
        for f in info.json bench.json noise_L2_local.json L1_local.json L2_local.json L3_local.json L4_local.json summary.md commands.log; do
            [ -s "$d/$f" ] || fail "faltou $f em $d"
        done
        [ "$(grep -c "spread" "$tmp/log")" -eq 5 ] || fail "esperava 5 spread (ruído + L1 a L4): $(cat "$tmp/log")"
        grep -q -- "--remote" "$tmp/log" && fail "usou --remote sem pedir: $(cat "$tmp/log")"
        [ "$(grep -c -- "--iters 32" "$tmp/log")" -eq 1 ] || fail "só a L4 leva --iters 32: $(cat "$tmp/log")"
        grep -- "--tasks 256 --elements 262144 " "$tmp/log" | grep -q "iters" && fail "L1 com --iters"
        grep -q -- "--tasks 32 --elements 1048576 --repeat 10 " "$tmp/log" || fail "ruído sem 10 rodadas: $(cat "$tmp/log")"
        grep -q -- "--tasks 4 --elements 16777216 --repeat 5 " "$tmp/log" || fail "L3 errada: $(cat "$tmp/log")"
        grep -q -- "--tasks 256 --elements 262144 --repeat 5 " "$tmp/log" || fail "L1 errada: $(cat "$tmp/log")"
        grep -q "<host>" "$d/info.json" || fail "info.json sem higienização: $(cat "$d/info.json")"
        grep -q "fakehost" "$d/info.json" && fail "o nome da máquina vazou em info.json"
        grep -q -- "- cpu:0: 25.0%" "$d/summary.md" || fail "resumo sem o teto: $(cat "$d/summary.md")"
        grep -q -- "- vulkan:0: 5.0%" "$d/summary.md" || fail "resumo sem o teto de vulkan:0"
        grep -q "maior cv: 0.0300" "$d/summary.md" || fail "resumo sem o ruído"
        grep -q "| L2_local.json | cpu:0 | 1.50 |" "$d/summary.md" || fail "resumo sem o ganho: $(cat "$d/summary.md")"
        grep -q "Nenhuma." "$d/summary.md" || fail "resumo diz que houve falha"
        ;;
    experiment_remote)
        out=$(exp --label r --loads L1 --repeat 2 --noise-repeat 3 --remote 127.0.0.1:1 --key-file chave.key --remote-timeout-ms 800 --gpu-only 2>&1) \
            || fail "experiment com remoto falhou: $out"
        d=$(ls -d "$tmp"/out/r-* | head -n1)
        [ -s "$d/L1_remote.json" ] && [ -s "$d/L1_local.json" ] || fail "faltou L1_local/L1_remote em $d"
        [ "$(grep -c -- "--remote" "$tmp/log")" -eq 3 ] || fail "esperava --remote em info, bench e L1 remota: $(cat "$tmp/log")"
        grep -q -- "^--remote 127.0.0.1:1 --key-file chave.key --remote-timeout-ms 800 info --json" "$tmp/log" || fail "info sem as opções globais antes do comando: $(cat "$tmp/log")"
        grep -q -- "^--remote 127.0.0.1:1 --key-file chave.key --remote-timeout-ms 800 spread --tasks 256 " "$tmp/log" || fail "L1 remota mal montada: $(cat "$tmp/log")"
        grep -- "spread" "$tmp/log" | grep -v -- "--remote" | grep -q -- "--gpu-only" || fail "--gpu-only não chegou ao spread local"
        grep -q -- "--repeat 3 " "$tmp/log" || fail "--noise-repeat não chegou"
        out=$(exp --label g --loads L5 2>&1) || fail "experiment --loads L5 falhou: $out"
        grep -q -- "--tasks 16 --kernel gemm --dim 256 --repeat 5 " "$tmp/log" || fail "L5 mal montada: $(cat "$tmp/log")"
        out=$(exp --label p --loads L1 --policy cost 2>&1) || fail "experiment --policy falhou: $out"
        grep -- "--tasks 256 " "$tmp/log" | grep -q -- "--policy cost" || fail "--policy não chegou à carga: $(cat "$tmp/log")"
        out=$(exp --label h --loads L1 --policy hedge 2>&1) || fail "experiment --policy hedge falhou: $out"
        grep -- "--tasks 256 " "$tmp/log" | grep -q -- "--policy hedge" || fail "--policy hedge não chegou à carga: $(cat "$tmp/log")"
        grep -- "--repeat 10 " "$tmp/log" | grep -q -- "--policy" && fail "o ruído (baseline) não deve levar --policy: $(cat "$tmp/log")"
        ;;
    experiment_fail)
        out=$(FAKE_FAIL_L3=1 exp --label f --loads L3,L4 2>&1); rc=$?
        [ $rc -eq 1 ] || fail "esperava sair com 1, saiu com $rc: $out"
        d=$(ls -d "$tmp"/out/f-* | head -n1)
        [ -s "$d/L4_local.json" ] || fail "a falha da L3 interrompeu a L4"
        grep -q "L3_local.json (saída 1)" "$d/summary.md" || fail "falha fora do resumo: $(cat "$d/summary.md")"
        grep -q "L3_local.json rc=1" "$d/commands.log" || fail "commands.log sem o rc=1"
        printf '%s\n' "$out" | grep -q "houve falhas" || fail "não avisou das falhas: $out"
        ;;
    experiment_args)
        for a in "--bogus" "--repeat 0" "--repeat 1001" "--repeat abc" "--noise-repeat 0" "--loads L9" "--loads L1,L9" "--label -x" "--label a/b" \
                 "--policy rapido" "--policy" "--remote h:1" "--key-file k" "--remote-timeout-ms 600" "--remote h:1 --key-file k --remote-timeout-ms 499" "--out"; do
            # shellcheck disable=SC2086
            exp $a >/dev/null 2>&1; [ $? -eq 2 ] || fail "experiment.sh $a deveria sair com 2"
        done
        RODA_EXPERIMENT_TIMEOUT=0 exp >/dev/null 2>&1; [ $? -eq 2 ] || fail "RODA_EXPERIMENT_TIMEOUT=0 aceito"
        RODA_BUILD_DIR="$tmp/nada" sh "$root/tools/experiment.sh" --out "$tmp/out" >/dev/null 2>&1; [ $? -eq 1 ] || fail "sem binário deveria sair com 1"
        [ ! -s "$tmp/log" ] || fail "alguma opção inválida chegou a rodar o binário: $(cat "$tmp/log")"
        ;;
    esac
    ;;
docs_pdf)
    # Sem o pdflatex no PATH, o make docs-pdf sai 1 e diz o que instalar antes (D-041); o .tex existe e não é tocado.
    mkdir "$tmp/bin"
    for b in sh make cat dirname; do p=$(command -v "$b") && ln -s "$p" "$tmp/bin/$b"; done
    out=$(cd "$root" && PATH="$tmp/bin" make -s docs-pdf 2>&1); rc=$?
    [ $rc -ne 0 ] || fail "docs-pdf sem pdflatex deveria falhar: $out"
    printf '%s\n' "$out" | grep -q "FALTA  pdflatex: antes, instale você: sudo apt install texlive" || fail "docs-pdf sem o passo anterior: $out"
    [ -f "$root/docs/ficha-tecnica/ficha-tecnica.tex" ] || fail "a fonte da ficha técnica sumiu"
    ;;
resumo)
    # roda falso: info com uma GPU local e, com --remote, os remotos; o resto responde ok. O arquivo sai com as seções; cada
    # pré-requisito ausente vira FALTA com o passo anterior (D-041), na tela E no arquivo; sem binário sai 1.
    cat > "$tmp/roda" <<FAKE
#!/bin/sh
case " \$* " in
    *" --version "*) echo "roda falso" ;;
    *" info "*) printf '  vulkan:0   GPU falsa\n             type=discrete_gpu vendor=0x10de\n'
                case " \$* " in *" --remote 127.0.0.1:1 "*) printf '  remote:0   h/cpu:0\n             type=cpu\n' ;; esac ;;
    *" bench "*) printf 'vulkan:0  GPU falsa\n  compute  1.0  9.9 GFLOP/s (device)\n  check: PASS\n' ;;
    *" selftest "*) echo "  PASS vulkan:0" ;;
    *" spread "*) printf '  vulkan:0       1500.5 +-     1.0 ms      9.0 tasks/s\n  vulkan:1        262.5 +-     1.0 ms      9.0 tasks/s\n  all             200.0 +-     1.0 ms      9.0 tasks/s\n' ;;
esac
exit 0
FAKE
    chmod +x "$tmp/roda"; echo chave > "$tmp/k.key"
    rs() { (cd "$root" && sh tools/resumo.sh --roda "$tmp/roda" --experiments "$tmp/exp" "$@"); }
    mkdir -p "$tmp/exp"
    # Ganho em conjunto: 262.5 ms a melhor sozinha, 200 juntas = 1.31x. Os números foram escolhidos para expor o defeito de idioma:
    # com o sistema em português o mawk lia "262.5" como 262 e comparava os tempos como TEXTO ("1500.5" < "262.5"), e a tabela
    # apontava o mais lento como o mais rápido. Só passa com ponto decimal e comparação numérica.
    if locale -a 2>/dev/null | grep -qi '^pt_BR.utf-\{0,1\}8$'; then lc=pt_BR.UTF-8; else lc=C; fi
    out=$(export LC_ALL=$lc; rs --out "$tmp/r.md" 2>&1) || fail "resumo em $lc falhou: $out"
    grep -qF '| `vulkan:1`  | 262.5 | 1.31x |' "$tmp/r.md" || fail "tabela do ganho errada ($lc): $(grep -A7 '^### ' "$tmp/r.md")"
    grep -qF '**Leitura:** a mais rápida sozinha é `vulkan:1`; juntar dá **1.31x** sobre ela — compensa.' "$tmp/r.md" || fail "leitura do ganho errada ($lc): $(grep Leitura "$tmp/r.md")"
    for t in "# Resumo das máquinas conectadas" "## Dispositivos" '| `vulkan:0` | GPU falsa | discrete_gpu |' "## Prova de cálculo" '| `vulkan:0` | ✅ PASS |' \
             "## Velocidade do gemm" '| 9.9 |' "## Sua placa sozinha" "### Esta máquina" "<details><summary>roda info (completo)</summary>" \
             "*Completo: nenhum passo anterior faltando.*" "Nenhum experimento completo"; do
        grep -qF "$t" "$tmp/r.md" || fail "resumo sem '$t': $(cat "$tmp/r.md")"
    done
    # Validação: o experimento completo mais novo. O mais novo de todos tem falha (pula); o seguinte é só local (vale sem --remote);
    # o mais velho tem as cargas remotas (vale com --remote).
    mkexp() { mkdir -p "$tmp/exp/$1"; { printf '# Experimento\n\nData (UTC): %s\n\nVersão: roda (commit abc1234, X)\n\n## Teto de sobreposição\n\n- vulkan:0: 1%%\n\n## Cargas\n\n| arquivo | melhor | ganho |\n|---|---|---|\n| L1_local.json | vulkan:0 | 1.50 |\n' "$2"
                [ "$3" = remote ] && printf '| L1_remote.json | vulkan:0 | 0.40 |\n'
                printf '\n## Falhas\n\n%s\n\n## Como ler\n\nfim\n' "$4"; } > "$tmp/exp/$1/summary.md"; touch -d "$5" "$tmp/exp/$1"; }
    mkexp velho-remoto 20261101T000000Z remote "Nenhuma." "2026-11-01"
    mkexp meio-local 20261105T000000Z local "Nenhuma." "2026-11-05"
    mkexp novo-falhou 20261110T000000Z remote "- L2: rc=1" "2026-11-10"
    rs --quick --out "$tmp/r4.md" >/dev/null 2>&1
    grep -qF 'experimento completo `'"$tmp"'/exp/meio-local/`' "$tmp/r4.md" || fail "sem --remote devia usar o completo local mais novo: $(grep Validação "$tmp/r4.md")"
    grep -qF "### Teto de sobreposição" "$tmp/r4.md" && grep -qF "| L1_local.json | vulkan:0 | 1.50 |" "$tmp/r4.md" || fail "não trouxe as medidas do experimento"
    grep -qF "Como ler" "$tmp/r4.md" && fail "trouxe o 'Como ler' do experimento (devia parar antes)"
    grep -qF "make resumo ARGS=--full" "$tmp/r4.md" || fail "experimento de outro commit sem a sugestão do --full"
    rs --remote 127.0.0.1:1 --key "$tmp/k.key" --quick --out "$tmp/r5.md" >/dev/null 2>&1
    grep -qF 'experimento completo `'"$tmp"'/exp/velho-remoto/`' "$tmp/r5.md" || fail "com --remote devia usar o completo com cargas remotas: $(grep Validação "$tmp/r5.md")"
    # Pré-requisitos (D-041): na tela sem crases, no arquivo como aviso.
    out=$(rs --remote 127.0.0.1:1 --key "$tmp/nao.key" --quick --out "$tmp/r2.md" 2>&1) || fail "chave ausente devia sair 0: $out"
    printf '%s\n' "$out" | grep -q "FALTA  a chave .*: antes, copie a MESMA chave do servidor.*make keygen" || fail "chave ausente sem o passo anterior na tela: $out"
    grep -qF "> **FALTA** a chave" "$tmp/r2.md" || fail "chave ausente sem FALTA no arquivo"
    out=$(rs --remote 127.0.0.2:1 --key "$tmp/k.key" --quick --out "$tmp/r3.md" 2>&1)
    printf '%s\n' "$out" | grep -q "FALTA  o roda serve em 127.0.0.2:1: antes, make link-remote" || fail "servidor fora sem o passo anterior: $out"
    out=$(cd "$root" && sh tools/resumo.sh --roda "$tmp/nao-existe" 2>&1); rc=$?
    [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "FALTA  .*nao-existe: antes, make" || fail "sem binário devia sair 1 dizendo 'antes, make' ($rc): $out"
    for a in "--remote" "--remote semporta" "--out" "--nope" "--quick --full"; do
        (cd "$root" && sh tools/resumo.sh $a >/dev/null 2>&1); [ $? -eq 2 ] || fail "'$a' deveria sair com 2"
    done
    ;;
model_put_e2e)
    # D-044 com processos de verdade: `roda serve --model-dir` e `roda model-put` / `roda plan --remote-model`. Confere o arquivo byte a byte, o modo 0600, nenhum temporário, e os erros.
    cd "$tmp" || fail "cd"
    "$roda" keygen --out k.key >/dev/null || fail "keygen"
    mkdir models
    "$roda" serve --key-file k.key --listen 127.0.0.1:0 --model-dir "$tmp/models" --max-model-gib 1 > serve.log 2>&1 &
    spid=$!
    trap 'kill $spid $spid2 2>/dev/null; rm -rf "$tmp"' EXIT
    port=; i=0
    while [ -z "$port" ] && [ $i -lt 100 ]; do
        port=$(grep -o '127\.0\.0\.1:[0-9]*' serve.log | head -1 | cut -d: -f2)
        [ -n "$port" ] || { sleep 0.1; i=$((i + 1)); }
    done
    [ -n "$port" ] || fail "o servidor não subiu: $(cat serve.log)"
    head -c 3000000 /dev/urandom > m.bin
    r() { "$roda" --remote "127.0.0.1:$1" --key-file k.key "$2" ; }
    out=$("$roda" --remote "127.0.0.1:$port" --key-file k.key model-put --file m.bin --name m.safetensors 2>&1) || fail "model-put falhou: $out"
    printf '%s\n' "$out" | grep -q "the server checked the sha256 and the size before publishing it" || fail "sem a frase de conferência: $out"
    cmp -s m.bin models/m.safetensors || fail "o arquivo no servidor difere do enviado"
    [ "$(stat -c %a models/m.safetensors)" = 600 ] || fail "o arquivo publicado não é 0600"
    ls -A models | grep -q 'part' && fail "sobrou arquivo temporário: $(ls -A models)"
    # Sem --name: usa o nome do arquivo.
    "$roda" --remote "127.0.0.1:$port" --key-file k.key model-put --file m.bin >/dev/null 2>&1 || fail "model-put sem --name falhou"
    [ -f models/m.bin ] || fail "sem --name devia usar o nome do arquivo"
    # Retomada (D-047): um parcial que é o começo do arquivo é aproveitado; o resultado final é o arquivo inteiro, byte a byte.
    rm models/m.bin
    head -c 1000000 m.bin > models/.part-m.bin
    out=$("$roda" --remote "127.0.0.1:$port" --key-file k.key model-put --file m.bin 2>&1) || fail "model-put com parcial falhou: $out"
    printf '%s\n' "$out" | grep -q "resumed from the 1.0 MiB the server already had" || fail "não disse que retomou: $out"
    cmp -s m.bin models/m.bin || fail "depois de retomar o arquivo difere do enviado"
    ls -A models | grep -q 'part' && fail "sobrou parcial depois de retomar: $(ls -A models)"
    # --no-resume ignora o parcial.
    rm models/m.bin
    head -c 1000000 m.bin > models/.part-m.bin
    out=$("$roda" --remote "127.0.0.1:$port" --key-file k.key model-put --file m.bin --no-resume 2>&1) || fail "model-put --no-resume falhou: $out"
    printf '%s\n' "$out" | grep -q "resumed" && fail "--no-resume não devia retomar: $out"
    cmp -s m.bin models/m.bin || fail "com --no-resume o arquivo difere do enviado"
    # O disco do servidor entra no plano; arquivo que não existe lá: sai 1 com a dica do passo anterior.
    out=$("$roda" --remote "127.0.0.1:$port" --key-file k.key plan --remote-model m.safetensors --stage a:1:1:loop 2>&1) || fail "plan --remote-model falhou: $out"
    printf '%s\n' "$out" | grep -q "Remote disk read (remote): [0-9]* MiB/s on 'm.safetensors'" || fail "o plano não trouxe o disco do servidor: $out"
    out=$("$roda" --remote "127.0.0.1:$port" --key-file k.key plan --remote-model nao-existe --stage a:1:1:loop 2>&1); rc=$?
    [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "hint: put the file there first with 'roda model-put" || fail "arquivo inexistente no servidor ($rc): $out"
    # Nome inválido e arquivo local inexistente: sai 1 e nada aparece no servidor.
    "$roda" --remote "127.0.0.1:$port" --key-file k.key model-put --file m.bin --name '../x' >/dev/null 2>&1; [ $? -eq 1 ] || fail "nome inválido deveria sair 1"
    "$roda" --remote "127.0.0.1:$port" --key-file k.key model-put --file nao-existe.bin >/dev/null 2>&1; [ $? -eq 1 ] || fail "arquivo local inexistente deveria sair 1"
    [ "$(ls -A models | wc -l)" -eq 2 ] || fail "a pasta ganhou arquivos que não deviam estar lá: $(ls -A models)"
    # Servidor SEM --model-dir recusa, e a mensagem diz o passo anterior.
    "$roda" serve --key-file k.key --listen 127.0.0.1:0 > serve2.log 2>&1 &
    spid2=$!
    port2=; i=0
    while [ -z "$port2" ] && [ $i -lt 100 ]; do
        port2=$(grep -o '127\.0\.0\.1:[0-9]*' serve2.log | head -1 | cut -d: -f2)
        [ -n "$port2" ] || { sleep 0.1; i=$((i + 1)); }
    done
    [ -n "$port2" ] || fail "o segundo servidor não subiu"
    out=$("$roda" --remote "127.0.0.1:$port2" --key-file k.key model-put --file m.bin 2>&1); rc=$?
    [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "start the server with 'roda serve --model-dir DIR'" || fail "servidor sem --model-dir deveria recusar com o passo anterior ($rc): $out"
    ;;
apply_e2e)
    # O apply mede os dispositivos a cada chamada; sob ASan/TSan um GEMM 1024^3 levaria minutos. O teste só precisa de que a medição responda (D-053).
    export RODA_MEASURE_GEMM_DIM=64
    # D-048 com processos de verdade: `roda apply` leva o modelo à máquina do estágio. `--local-mib 16` faz o estágio de 64 MiB não caber aqui, então ele vai ao servidor.
    cd "$tmp" || fail "cd"
    "$roda" keygen --out k.key >/dev/null || fail "keygen"
    mkdir models
    "$roda" serve --key-file k.key --listen 127.0.0.1:0 --model-dir "$tmp/models" > serve.log 2>&1 &
    spid=$!
    trap 'kill $spid 2>/dev/null; rm -rf "$tmp"' EXIT
    port=; i=0
    while [ -z "$port" ] && [ $i -lt 100 ]; do
        port=$(grep -o '127\.0\.0\.1:[0-9]*' serve.log | head -1 | cut -d: -f2)
        [ -n "$port" ] || { sleep 0.1; i=$((i + 1)); }
    done
    [ -n "$port" ] || fail "o servidor não subiu: $(cat serve.log)"
    head -c 2000000 /dev/urandom > unet.safetensors
    head -c 1000 /dev/urandom > te.gguf
    ap() { "$roda" --remote "127.0.0.1:$port" --key-file k.key apply --stage text:8:8:once --stage unet:64:32:loop --local-mib 16 "$@" 2>&1; }
    # --dry-run: diz o que enviaria e não envia nada.
    out=$(ap --model unet=unet.safetensors --model text=te.gguf --dry-run) || fail "apply --dry-run falhou: $out"
    printf '%s\n' "$out" | grep -q "would send 'unet.safetensors'" || fail "o dry-run não disse o que enviaria: $out"
    [ -z "$(ls -A models)" ] || fail "o dry-run enviou algo: $(ls -A models)"
    # Arquivo local ruim: sai 1 e nada é copiado (nem o bom que vem antes).
    out=$(ap --model unet=unet.safetensors --model text=nao-existe.gguf); rc=$?
    [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "not a non-empty regular file" || fail "arquivo local inexistente deveria sair 1 ($rc): $out"
    [ -z "$(ls -A models)" ] || fail "um arquivo ruim deixou o outro copiado pela metade: $(ls -A models)"
    # De verdade: o modelo do estágio remoto chega byte a byte; o do estágio local fica aqui; o plano final traz o disco do servidor.
    head -c 700000 unet.safetensors > models/.part-unet.safetensors # um envio cortado antes: o apply retoma dele (D-047)
    out=$(ap --model unet=unet.safetensors --model text=te.gguf) || fail "apply falhou: $out"
    printf '%s\n' "$out" | grep -q "sent 'unet.safetensors'" || fail "não disse que enviou: $out"
    printf '%s\n' "$out" | grep -q "resuming from the 0.7 MiB it already had" || fail "o apply devia retomar do parcial: $out"
    printf '%s\n' "$out" | grep -q "stays here" || fail "o modelo do estágio local devia ficar aqui: $out"
    printf '%s\n' "$out" | grep -q "Remote disk read (remote): [0-9]* MiB/s on 'unet.safetensors'" || fail "o plano final não trouxe o disco do servidor: $out"
    printf '%s\n' "$out" | grep -q "must already be there" && fail "a nota 'copie o modelo' devia sumir depois de enviar: $out"
    cmp -s unet.safetensors models/unet.safetensors || fail "o arquivo no servidor difere do enviado"
    [ ! -e models/te.gguf ] || fail "o modelo do estágio local foi enviado sem precisar"
    # De novo: o mesmo tamanho já está lá, não reenvia (e diz que não comparou o conteúdo); --force reenvia.
    out=$(ap --model unet=unet.safetensors) || fail "segundo apply falhou: $out"
    printf '%s\n' "$out" | grep -q "already on remote.*the content was NOT compared" || fail "o segundo apply devia pular dizendo que não comparou: $out"
    printf '%s\n' "$out" | grep -q "sent 'unet" && fail "o segundo apply reenviou: $out"
    # Tamanho DIFERENTE: não é "o mesmo arquivo", então envia (substituindo o de lá).
    printf 'x' >> unet.safetensors
    out=$(ap --model unet=unet.safetensors) || fail "apply com arquivo de outro tamanho falhou: $out"
    printf '%s\n' "$out" | grep -q "sent 'unet.safetensors'" || fail "arquivo de outro tamanho devia ser enviado: $out"
    cmp -s unet.safetensors models/unet.safetensors || fail "depois de trocar o arquivo, o do servidor difere"
    out=$(ap --model unet=unet.safetensors --force) || fail "apply --force falhou: $out"
    printf '%s\n' "$out" | grep -q "sent 'unet.safetensors'" || fail "--force devia reenviar: $out"
    # Servidor SEM --model-dir: sai 1 com o passo anterior.
    "$roda" serve --key-file k.key --listen 127.0.0.1:0 > serve2.log 2>&1 &
    spid2=$!
    trap 'kill $spid $spid2 2>/dev/null; rm -rf "$tmp"' EXIT
    port2=; i=0
    while [ -z "$port2" ] && [ $i -lt 100 ]; do
        port2=$(grep -o '127\.0\.0\.1:[0-9]*' serve2.log | head -1 | cut -d: -f2)
        [ -n "$port2" ] || { sleep 0.1; i=$((i + 1)); }
    done
    [ -n "$port2" ] || fail "o segundo servidor não subiu"
    out=$("$roda" --remote "127.0.0.1:$port2" --key-file k.key apply --stage unet:64:32:loop --local-mib 16 --model unet=unet.safetensors 2>&1); rc=$?
    [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "start the server with 'roda serve --model-dir DIR'" || fail "servidor sem --model-dir deveria recusar com o passo anterior ($rc): $out"
    ;;
precedence)
    # D-041: todo pré-requisito ausente diz o quê, o passo anterior e o porquê (`FALTA <o quê>: antes, <comando> (<por quê>)`).
    # PATH mínimo: só o que os scripts usam antes da conferência, sem git, sha256sum, lsblk, cmake nem compilador.
    bin=$tmp/bin; mkdir -p "$bin"
    for t in dirname cat sed awk grep tr head sort mktemp mkdir rm date uname id basename cut printf expr tail wc; do
        p=$(command -v $t 2>/dev/null) && ln -s "$p" "$bin/$t"
    done
    nobin() { env PATH="$bin" /bin/sh "$@" 2>&1; }
    need() { printf '%s\n' "$1" | grep -q -- "$2" || fail "$3: $1"; }
    # preflight: sem make, cmake e compilador, cada FALTA traz o passo anterior e o porquê
    out=$(cd "$root" && nobin tools/preflight.sh); rc=$?
    [ $rc -eq 1 ] || fail "preflight sem nada devia sair 1 ($rc): $out"
    for w in make cmake "compilador C++"; do
        printf '%s\n' "$out" | grep -q "FALTA  $w.*: antes, rode o comando de instalação impresso no fim desta saída (" || fail "preflight: '$w' sem a frase-padrão: $out"
    done
    # report: sem o binário
    out=$(cd "$root" && RODA_BUILD_DIR="$tmp/sem-build" sh tools/report.sh --stdout 2>&1); rc=$?
    [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "FALTA  .*/roda: antes, make (" || fail "report sem binário ($rc): $out"
    # inventory: sem build/roda o resto segue e a falta aparece com o passo anterior
    mkdir -p "$tmp/inv/tools" && cp "$root/tools/inventory.sh" "$root/tools/sanitize.sh" "$tmp/inv/tools/"
    out=$(sh "$tmp/inv/tools/inventory.sh" --stdout 2>&1)
    printf '%s\n' "$out" | grep -q "FALTA  build/roda: antes, make (" || fail "inventory sem build/roda sem o passo anterior"
    # bundle: sem git; fora de um clone; sem sha256sum nem shasum
    out=$(cd "$root" && nobin tools/bundle.sh --out "$tmp/o1"); need "$out" "FALTA  git: antes, instale-o: sudo apt install git (" "bundle sem git"
    mkdir -p "$tmp/fake/tools" && cp "$root/tools/bundle.sh" "$tmp/fake/tools/"
    out=$(sh "$tmp/fake/tools/bundle.sh" --out "$tmp/o2" 2>&1); need "$out" "FALTA  um clone do git em .*: antes, rode de dentro do clone do projeto" "bundle fora de um clone"
    mkdir -p "$tmp/bin2"; ln -s "$(command -v git)" "$tmp/bin2/git"; for t in dirname cat sed awk grep tr head sort mktemp mkdir rm; do ln -s "$(command -v $t)" "$tmp/bin2/$t" 2>/dev/null; done
    # (num repositório temporário: a raiz do teste pode não ser um clone, e a conferência do git vem antes da das somas)
    mkdir -p "$tmp/gitrepo/tools" && cp "$root/tools/bundle.sh" "$tmp/gitrepo/tools/" && git -C "$tmp/gitrepo" init -q
    out=$(cd "$tmp/gitrepo" && env PATH="$tmp/bin2" /bin/sh tools/bundle.sh --out "$tmp/o3" 2>&1); need "$out" "FALTA  sha256sum ou shasum: antes, instale o coreutils" "bundle sem sha256sum"
    # usb: sem lsblk
    out=$(cd "$root" && nobin tools/usb.sh list); need "$out" "FALTA  lsblk: antes, instale-o: sudo apt install util-linux (" "usb sem lsblk"
    # vk-validate: sem o binário (sai 2); sem as camadas (sai 1; a pasta do sistema é trocada por uma vazia, então o caso vale em qualquer máquina)
    out=$(cd "$root" && sh tools/vk-validate.sh "$tmp/nao-existe" 2>&1); rc=$?
    [ $rc -eq 2 ] && printf '%s\n' "$out" | grep -q "FALTA  .*nao-existe: antes, make (" || fail "vk-validate sem binário ($rc): $out"
    printf '#!/bin/sh\nexit 0\n' > "$tmp/conf-vk"; chmod +x "$tmp/conf-vk"; mkdir -p "$tmp/sem-camadas"
    out=$(cd "$root" && RODA_VK_SYSTEM_LAYER_DIRS="$tmp/sem-camadas" sh tools/vk-validate.sh "$tmp/conf-vk" 2>&1); rc=$?
    [ $rc -eq 1 ] || fail "vk-validate sem as camadas deveria sair 1 ($rc): $out"
    need "$out" "FALTA  validation layers do Vulkan: antes, sudo apt install vulkan-validationlayers (" "vk-validate sem as camadas"
    # docs: sem sha256sum
    out=$(cd "$root" && nobin tools/docs.sh check); need "$out" "FALTA  sha256sum: antes, instale o coreutils" "docs sem sha256sum"
    # ci: sem o gh (o caso ci_flow confere o resto)
    out=$(cd "$root" && env PATH="$bin" RODA_GH=nao-existe-gh /bin/sh tools/ci.sh status 2>&1); need "$out" "FALTA  gh (GitHub CLI): antes, instale-o" "ci sem gh"
    # reverse: instalar sem Node
    out=$(cd "$root" && nobin tools/reverse.sh install --yes); need "$out" "FALTA  Node.js utilizável: antes, instale o Node 22.x, 24.x ou 26+" "reverse install sem Node"
    # Makefile (D-041): programa que a receita chama direto e não está no PATH. PATH só com o make e o básico (sem cmake, ctest,
    # glslang, python nem clang++); `fk` leva falsos que só saem 0, para chegar à conferência seguinte. Nada disto grava no projeto:
    # sem a conferência o make falharia ao chamar o programa que falta (ou, nos casos com falsos, não faria nada).
    mkbin=$tmp/mkbin; fk=$tmp/fk; mkdir -p "$mkbin" "$fk"
    for t in make sh awk sed grep cat ls mkdir rm printf dirname tr head mktemp; do p=$(command -v $t 2>/dev/null) && ln -s "$p" "$mkbin/$t"; done
    for t in cmake ctest g++; do printf '#!/bin/sh\nexit 0\n' > "$fk/$t"; chmod +x "$fk/$t"; done
    p0() { env PATH="$mkbin" make -C "$root" "$@" 2>&1; }          # sem nenhum dos programas
    p1() { env PATH="$mkbin:$fk" make -C "$root" "$@" 2>&1; }      # com cmake, ctest e g++ falsos
    out=$(p0 configure BUILD_DIR="$tmp/b1"); need "$out" "FALTA  cmake: antes, make preflight (" "make configure sem cmake"
    out=$(p0 info BUILD_DIR="$tmp/b1"); need "$out" "FALTA  cmake: antes, make preflight (" "make info (quiet-build) sem cmake"
    out=$(p0 tsan); need "$out" "FALTA  cmake: antes, make preflight (" "make tsan sem cmake"
    # tsan: com cmake presente mas um compilador que não liga com -fsanitize=thread (sem libtsan), diz o pacote antes de configurar
    mkdir -p "$tmp/notsan" && printf '#!/bin/sh\nexit 1\n' > "$tmp/notsan/g++" && chmod +x "$tmp/notsan/g++"
    out=$(p1 tsan CXX="$tmp/notsan/g++"); need "$out" "FALTA libtsan do .*/notsan/g++: antes, instale você: sudo apt install libtsan2 libgcc-13-dev (" "make tsan sem libtsan"
    out=$(p0 shaders GLSLANG_PINNED="$tmp/nao-existe"); need "$out" "FALTA  glslangValidator: antes, make glslang ARGS=setup (" "make shaders sem glslang"
    out=$(p0 test-help BUILD_DIR="$tmp/b1"); need "$out" "FALTA  ctest: antes, make preflight (" "make test-help sem ctest"
    out=$(p1 test-help BUILD_DIR="$tmp/b1"); need "$out" "FALTA  .*/b1/CTestTestfile.cmake: antes, make (" "make test-help sem build"
    out=$(p0 check CHECK_DIR="$tmp/ck"); need "$out" "FALTA  g++: antes, instale você: sudo apt install g++ (" "make check sem g++"
    out=$(p1 check CHECK_DIR="$tmp/ck"); need "$out" "FALTA  clang++: antes, instale você: sudo apt install clang (" "make check sem clang++"
    out=$(p0 wheel); need "$out" "FALTA  python3: antes, instale você: sudo apt install python3 python3-pip (" "make wheel sem python3"
    out=$(p1 ml-demo BUILD_DIR="$tmp/b1"); need "$out" "FALTA  python3: antes, instale você: sudo apt install python3 (" "make ml-demo sem python3"
    printf '#!/bin/sh\nexit 1\n' > "$fk/python3"; chmod +x "$fk/python3"     # python que existe, mas sem pip (-m pip falha)
    out=$(p1 wheel); need "$out" "FALTA  pip do python3: antes, instale você: sudo apt install python3-pip (" "make wheel sem pip"
    printf '#!/bin/sh\nexit 1\n' > "$fk/python3"                                # python que existe, mas sem NumPy (import falha)
    out=$(p1 ml-demo BUILD_DIR="$tmp/b1"); need "$out" "FALTA numpy do python3: antes, python3 -m pip install numpy (" "make ml-demo sem numpy"
    # o script direto, com um numpy que não importa: frase em inglês, saída 1, sem traceback
    mkdir -p "$tmp/nonumpy" && printf 'raise ImportError("sem numpy")\n' > "$tmp/nonumpy/numpy.py"
    out=$(cd "$tmp" && PYTHONPATH="$tmp/nonumpy" python3 "$root/python/examples/ml_demo.py" 2>&1); rc=$?
    [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "ml_demo: numpy not found: before this, run 'python3 -m pip install numpy'" && ! printf '%s\n' "$out" | grep -q Traceback || fail "ml_demo.py sem numpy ($rc): $out"
    # tools/mk sem o make (a variável MAKE de fora não pode esconder a falta)
    out=$(env -u MAKE PATH="$bin" /bin/sh "$root/tools/mk" info 2>&1); need "$out" "FALTA  make: antes, sh tools/preflight.sh (" "tools/mk sem make"
    # CMake (D-041): compilador que não compila <format> (como o GCC 12) para na configuração com a frase-padrão, e não no meio da build.
    # O envoltório repassa ao g++ de verdade, menos os fontes que incluem <format> (o teste do CMake e o código do projeto).
    cxx=$(command -v g++ || command -v c++) && cmk=$(command -v cmake) || { echo "sem g++ ou cmake: pulado"; exit 77; }
    mkdir -p "$tmp/oldcxx" && cat > "$tmp/oldcxx/g++" <<FAKE
#!/bin/sh
for a; do [ -f "\$a" ] && grep -q '<format>' "\$a" 2>/dev/null && { echo "fatal error: format: No such file or directory" >&2; exit 1; }; done
exec "$cxx" "\$@"
FAKE
    chmod +x "$tmp/oldcxx/g++"
    out=$("$cmk" -S "$root" -B "$tmp/oldb" -DCMAKE_CXX_COMPILER="$tmp/oldcxx/g++" 2>&1); rc=$?
    [ $rc -ne 0 ] || fail "cmake com compilador sem <format> devia falhar: $out"
    need "$out" "FALTA compilador C++20 com <format>: antes, make preflight (" "cmake sem <format>"
    # roda-check.cmd do Windows (em inglês: é texto do programa)
    grep -q "roda.key not found next to roda.exe: before this, copy the same key" "$root/packaging/windows/roda-check.cmd" || fail "roda-check.cmd sem o passo anterior da chave"
    ;;
win_disk)
    # D-049: o ramo do Windows de src/memory/disk.cpp compila (MinGW-w64, -Werror), usa a API de arquivos do Windows e pede a leitura SEM o cache do sistema. Não roda (sem Windows aqui; Wine não é Windows). Sem MinGW: pulado (77), nunca 0.
    cxx=$(command -v x86_64-w64-mingw32-g++-posix || ls "$root"/.tools/mingw-root/usr/bin/x86_64-w64-mingw32-g++-posix 2>/dev/null)
    [ -n "$cxx" ] || { echo "sem x86_64-w64-mingw32-g++-posix (pacote g++-mingw-w64-x86-64-posix): pulado"; exit 77; }
    nm=$(dirname "$cxx")/x86_64-w64-mingw32-nm
    [ -x "$nm" ] || nm=$(command -v x86_64-w64-mingw32-nm) || { echo "sem x86_64-w64-mingw32-nm: pulado"; exit 77; }
    PATH=$(dirname "$cxx"):$PATH
    out=$("$cxx" -std=c++20 -c -Wall -Wextra -Wshadow -Wconversion -Werror -D_WIN32_WINNT=0x0A00 -DWIN32_LEAN_AND_MEAN -DNOMINMAX \
          -I"$root/include" -I"$root/src" "$root/src/memory/disk.cpp" -o "$tmp/disk.o" 2>&1) || fail "a leitura de disco não compila para Windows: $out"
    syms=$("$nm" "$tmp/disk.o") || fail "nm falhou"
    for s in CreateFileW ReadFile VirtualAlloc GetFileInformationByHandle; do
        printf '%s\n' "$syms" | grep -q "$s" || fail "o objeto do Windows não usa $s: sobrou o stub?"
    done
    grep -q 'const DWORD flags = FILE_FLAG_NO_BUFFERING' "$root/src/memory/disk.cpp" || fail "a leitura do Windows não pede FILE_FLAG_NO_BUFFERING (mediria o cache do sistema)"
    grep -q 'not implemented on Windows' "$root/src/memory/disk.cpp" && fail "voltou o stub do Windows"
    ;;
win_vulkan)
    # O backend Vulkan compila para Windows (D-043): MinGW-w64 sobre o vulkan_backend.cpp, só a sintaxe. Sem MinGW: pulado (77), nunca 0.
    # Também confere o que a compilação não vê: o loader padrão do Windows é aberto só de System32 (LOAD_LIBRARY_SEARCH_SYSTEM32).
    cxx=$(command -v x86_64-w64-mingw32-g++-posix || ls "$root"/.tools/mingw-root/usr/bin/x86_64-w64-mingw32-g++-posix 2>/dev/null)
    [ -n "$cxx" ] || { echo "sem x86_64-w64-mingw32-g++-posix (pacote g++-mingw-w64-x86-64-posix): pulado"; exit 77; }
    [ -f /usr/include/vulkan/vulkan.h ] || { echo "sem os cabeçalhos do Vulkan (libvulkan-dev): pulado"; exit 77; }
    mkdir -p "$tmp/vkinc" && ln -s /usr/include/vulkan "$tmp/vkinc/vulkan" && ln -s /usr/include/vk_video "$tmp/vkinc/vk_video"
    PATH=$(dirname "$cxx"):$PATH
    out=$("$cxx" -std=c++20 -fsyntax-only -Wall -Wextra -Werror -D_WIN32_WINNT=0x0A00 -DWIN32_LEAN_AND_MEAN -DNOMINMAX \
          -I"$root/include" -I"$root/src" -I"$root/backends/vulkan" -isystem "$tmp/vkinc" \
          "$root/backends/vulkan/vulkan_backend.cpp" 2>&1) || fail "o backend Vulkan não compila para Windows: $out"
    grep -q 'LOAD_LIBRARY_SEARCH_SYSTEM32' "$root/backends/vulkan/vk_dynlib.hpp" || fail "o loader padrão do Windows não está restrito a System32"
    grep -q '#error' "$root/backends/vulkan/vulkan_backend.cpp" && grep -q '_WIN32' "$root/backends/vulkan/vulkan_backend.cpp" && fail "voltou o #error de Windows"
    ;;
winpkg)
    # Empacotador do Windows sem compilar (--exe com um "exe" falso que começa com MZ): o zip tem os arquivos, os textos em CRLF,
    # as somas conferem, e a chave NUNCA entra, mesmo existindo uma na raiz.
    printf 'MZfalso' > "$tmp/roda.exe"
    out=$(cd "$root" && sh tools/winpkg.sh --exe "$tmp/roda.exe" --out "$tmp/dist" 2>&1) || fail "winpkg falhou: $out"
    z=$(ls "$tmp"/dist/roda-windows-x86_64-*.zip 2>/dev/null | head -1)
    [ -n "$z" ] || fail "sem o zip: $out"
    (cd "$tmp/dist" && sha256sum -c "$(basename "$z").sha256" >/dev/null) || fail "a soma do zip não confere"
    mkdir "$tmp/x" && (cd "$tmp/x" && unzip -q "$z") || fail "unzip falhou"
    d=$(ls -d "$tmp"/x/roda-windows-x86_64-*)
    for f in roda.exe roda-check.cmd README-WINDOWS.txt LEIA-ME-WINDOWS.txt SHA256SUMS; do [ -f "$d/$f" ] || fail "falta $f no pacote"; done
    (cd "$d" && sha256sum -c SHA256SUMS >/dev/null) || fail "SHA256SUMS do pacote não confere"
    find "$tmp/x" -name '*.key' | grep -q . && fail "a chave entrou no pacote"
    head -1 "$d/roda-check.cmd" | od -c | grep -q '\\r' || fail "roda-check.cmd sem CRLF"
    grep -q "NOT ENCRYPTED" "$d/README-WINDOWS.txt" || fail "o leia-me não fala da segurança"
    # Não é executável do Windows (sem MZ): recusa. Uso errado: 2.
    printf 'ELF' > "$tmp/nao.exe"
    (cd "$root" && sh tools/winpkg.sh --exe "$tmp/nao.exe" --out "$tmp/d2" >/dev/null 2>&1); [ $? -eq 1 ] || fail "aceitou um exe sem MZ"
    for a in "--jobs 0" "--jobs 17" "--jobs x" "--out" "--nope" "--vulkan-headers"; do
        (cd "$root" && sh tools/winpkg.sh $a >/dev/null 2>&1); [ $? -eq 2 ] || fail "'$a' deveria sair com 2"
    done
    # D-043/D-041: pasta de cabeçalhos do Vulkan pedida e sem vulkan/vulkan.h: sai 1 dizendo o quê, o passo anterior e o porquê (sem compilar).
    mkdir -p "$tmp/bin" "$tmp/semvk" && printf '#!/bin/sh\nexit 0\n' > "$tmp/bin/x86_64-w64-mingw32-g++-posix" && chmod +x "$tmp/bin/x86_64-w64-mingw32-g++-posix"
    out=$(cd "$root" && PATH="$tmp/bin:$PATH" sh tools/winpkg.sh --vulkan-headers "$tmp/semvk" --out "$tmp/d3" 2>&1); rc=$?
    [ $rc -eq 1 ] || fail "cabeçalhos do Vulkan ausentes deviam sair 1 ($rc): $out"
    printf '%s\n' "$out" | grep -q "FALTA  vulkan/vulkan.h em .*: antes, " || fail "sem a frase do passo anterior: $out"
    printf '%s\n' "$out" | grep -q "apt download libvulkan-dev" || fail "sem o comando que resolve: $out"
    ;;
spread_seam)
    # O caso conjunto do spread tem de entregar a tarefa por submit_spread_task (que usa submit_hedged na fila compartilhada):
    # o teste `runtime` cobre a função, este cobre a chamada (H-034 deixou isso de fora). O spread não chama submit nem
    # submit_hedged direto.
    f="$root/src/cli/spread.cpp"
    grep -q 'submit_spread_task(' "$f" || fail "spread.cpp não chama submit_spread_task"
    out=$(grep -nE '(\.|->)submit(_hedged)?\(' "$f" | grep -vE '^[0-9]+:[[:space:]]*(//|\*)' || true)
    [ -z "$out" ] || fail "spread.cpp chama submit/submit_hedged direto (use submit_spread_task):
$out"
    ;;
syserr_locale)
    # roda = o binário test_syserr. Sem o que monta o locale ou o catálogo: pulado (77), nunca "passou".
    for t in localedef python3; do command -v $t >/dev/null 2>&1 || { echo "sem $t: não dá montar o locale de teste"; exit 77; }; done
    [ -f /usr/share/i18n/locales/pt_BR ] || { echo "sem /usr/share/i18n/locales/pt_BR: não dá montar o locale de teste"; exit 77; }
    [ -x "$roda" ] || fail "sem o binário test_syserr em '$roda'"
    mkdir -p "$tmp/locales" "$tmp/cat/pt_BR/LC_MESSAGES"
    localedef -i pt_BR -f UTF-8 "$tmp/locales/pt_BR.UTF-8" >/dev/null 2>&1
    [ -d "$tmp/locales/pt_BR.UTF-8" ] || { echo "o localedef não montou o locale em $tmp/locales"; exit 77; }
    # Catálogo mínimo (formato .mo, escrito à mão: não há msgfmt em toda máquina) com duas mensagens da libc em português.
    python3 -I - "$tmp/cat/pt_BR/LC_MESSAGES/libc.mo" <<'PY' || fail "não montou o catálogo"
import struct, sys
msgs = {"": "Content-Type: text/plain; charset=UTF-8\n", "No such file or directory": "Arquivo ou diretório não encontrado", "Connection refused": "Conexão recusada"}
keys = sorted(msgs); ids = b""; strs = b""; offs = []
for k in keys:
    kb, vb = k.encode(), msgs[k].encode()
    offs.append((len(ids), len(kb), len(strs), len(vb))); ids += kb + b"\0"; strs += vb + b"\0"
n = len(keys); ko = 28 + 16 * n; vo = ko + len(ids)
out = struct.pack("Iiiiiii", 0x950412de, 0, n, 28, 28 + 8 * n, 0, 0)
out += b"".join(struct.pack("ii", l, ko + o) for o, l, _, _ in offs) + b"".join(struct.pack("ii", l, vo + o) for _, _, o, l in offs) + ids + strs
open(sys.argv[1], "wb").write(out)
PY
    out=$(LOCPATH="$tmp/locales" LANGUAGE=pt_BR RODA_TEST_CATALOG="$tmp/cat" "$roda" 2>&1); rc=$?
    [ $rc -eq 77 ] && { echo "$out"; exit 77; }
    [ $rc -eq 0 ] || fail "test_syserr saiu com $rc: $out"
    ;;
glslang_args)
    # Curl e dpkg falsos que só registram: uma opção inválida não pode chamá-los.
    mkdir "$tmp/bin"
    for t in curl dpkg; do printf '#!/bin/sh\necho "%s $*" >> "%s/calls"\nexit 1\n' "$t" "$tmp" > "$tmp/bin/$t"; done
    chmod +x "$tmp/bin"/*; : > "$tmp/calls"
    for a in "--bogus" "bogus" "setup status" "status setup" "--dry-run" "status --dry-run" "-x"; do
        # shellcheck disable=SC2086
        PATH="$tmp/bin:$PATH" RODA_GLSLANG_TOOLS="$tmp/t" sh "$root/tools/glslang.sh" $a >/dev/null 2>&1; rc=$?
        [ $rc -eq 2 ] || fail "'glslang.sh $a' deveria sair com 2, saiu com $rc"
    done
    [ -s "$tmp/calls" ] && fail "uma opção inválida chamou uma ferramenta: $(cat "$tmp/calls")"
    out=$(sh "$root/tools/glslang.sh" --help) || fail "--help falhou"
    printf '%s\n' "$out" | grep -q "setup" || fail "o --help não lista o setup: $out"
    printf '%s\n' "$out" | grep -q -- "--dry-run" || fail "o --help não lista --dry-run: $out"
    ;;
glslang_setup|glslang_status)
    command -v dpkg-deb >/dev/null 2>&1 || { echo "sem dpkg-deb: não dá montar o pacote falso"; exit 77; }
    pk=$tmp/pk; gt=$tmp/t/glslang; mkdir -p "$pk" "$tmp/bin"
    # Pacote falso: um glslangValidator que diz a versão fixada e, com -o, grava um carimbo (o mesmo dos .spv.inc embutidos, ou outro).
    stamp_real=$(sed -n '1p' "$root/backends/vulkan/saxpy.spv.inc")
    mkdeb() { # mkdeb <nome do .deb> <linha de versão> <carimbo> [sem-binario]
        d=$pk/tree-$1; rm -rf "$d"; mkdir -p "$d/DEBIAN" "$d/usr/share/doc/glslang-tools"
        printf 'Package: glslang-tools\nVersion: 0\nArchitecture: all\nMaintainer: teste <t@example.com>\nDescription: falso\n' > "$d/DEBIAN/control"
        echo "licença falsa" > "$d/usr/share/doc/glslang-tools/copyright"
        if [ "${4:-}" != sem-binario ]; then
            mkdir -p "$d/usr/bin"
            printf '#!/bin/sh\n[ "$1" = "--version" ] && { echo "%s"; exit 0; }\nwhile [ $# -gt 0 ]; do [ "$1" = -o ] && out=$2; shift; done\nprintf "%s\\n0x07230203,\\n" > "$out"\n' "$2" "$3" > "$d/usr/bin/glslangValidator"
            chmod +x "$d/usr/bin/glslangValidator"
        fi
        dpkg-deb --root-owner-group -Zgzip -b "$d" "$pk/$1" >/dev/null 2>&1 || fail "dpkg-deb não montou $1"
    }
    sum_of() { sha256sum < "$pk/$1" | sed 's/ .*//'; }
    ver='Glslang Version: 11:15.1.0'
    mkdeb bom.deb "$ver" "$stamp_real"
    # curl e dpkg reais, mas registrados; sudo e apt falsos que só registram (não podem ser chamados).
    for t in curl dpkg; do printf '#!/bin/sh\necho "%s $*" >> "%s/calls"\nexec %s "$@"\n' "$t" "$tmp" "$(command -v $t)" > "$tmp/bin/$t"; done
    for t in sudo apt apt-get; do printf '#!/bin/sh\necho "%s $*" >> "%s/calls"\nexit 1\n' "$t" "$tmp" > "$tmp/bin/$t"; done
    chmod +x "$tmp/bin"/*; : > "$tmp/calls"
    gl() { RODA_GLSLANG_TOOLS=$gt RODA_GLSLANG_URL="file://$pk/${PKG:-bom.deb}" RODA_GLSLANG_SHA256="${SUM:-$(sum_of "${PKG:-bom.deb}")}" PATH="$tmp/bin:$PATH" sh "$root/tools/glslang.sh" "$@" 2>&1 </dev/null; }
    calls() { cat "$tmp/calls"; }
    case $case_ in
    glslang_setup)
        out=$(gl setup --dry-run) || fail "setup --dry-run falhou: $out"
        printf '%s\n' "$out" | grep -q "nada foi baixado" || fail "o dry-run não disse que nada foi feito: $out"
        [ -e "$gt" ] && fail "--dry-run criou a pasta"
        [ -s "$tmp/calls" ] && fail "--dry-run chamou uma ferramenta: $(calls)"
        # Soma errada: descarta SEM abrir. O dpkg nunca roda e o binário não existe.
        out=$(SUM=0000000000000000000000000000000000000000000000000000000000000000 gl setup); rc=$?
        [ $rc -eq 1 ] || fail "soma errada deveria sair com 1, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "descartado sem abrir" || fail "soma errada não disse que descartou sem abrir: $out"
        calls | grep -q "^dpkg " && fail "abriu o pacote de soma errada: $(calls)"
        [ -e "$gt/glslangValidator" ] && fail "soma errada deixou um binário"
        ls "$gt/pkgs" 2>/dev/null | grep -q . && fail "soma errada deixou o arquivo baixado em $gt/pkgs: $(ls "$gt/pkgs")"
        # Soma certa.
        out=$(gl setup) || fail "setup falhou: $out"
        [ -x "$gt/glslangValidator" ] || fail "sem o binário em $gt: $out"
        [ -f "$gt/copyright" ] || fail "sem o copyright ao lado do binário"
        calls | grep -q "^dpkg -x " || fail "não extraiu com dpkg -x: $(calls)"
        calls | grep -qE "^(sudo|apt|apt-get) " && fail "usou sudo ou apt: $(calls)"
        ls "$gt" | grep -qv -e glslangValidator -e copyright -e pkgs && fail "sobrou lixo em $gt: $(ls "$gt")"
        # Idempotente: pronto não baixa de novo.
        : > "$tmp/calls"
        out=$(gl setup) || fail "segundo setup falhou: $out"
        printf '%s\n' "$out" | grep -q "nada a baixar" || fail "segundo setup baixou de novo: $out"
        calls | grep -q "^curl " && fail "segundo setup chamou o curl"
        # Pacote sem o binário.
        rm -rf "$gt"; mkdeb sem.deb "$ver" "$stamp_real" sem-binario
        out=$(PKG=sem.deb gl setup); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "não traz usr/bin/glslangValidator" || fail "pacote sem binário deveria sair 1 e dizer ($rc): $out"
        [ -e "$gt/glslangValidator" ] && fail "pacote sem binário deixou binário"
        # Versão errada: o binário é apagado.
        rm -rf "$gt"; mkdeb velho.deb "Glslang Version: 11:14.0.0" "$stamp_real"
        out=$(PKG=velho.deb gl setup); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "não '$ver'" || fail "versão errada deveria sair 1 e dizer ($rc): $out"
        [ -e "$gt/glslangValidator" ] && fail "versão errada deixou o binário"
        # Sem curl: a frase-padrão com o passo anterior (D-041); sem chamar nada.
        rm -rf "$gt"; mkdir "$tmp/nocurl"
        for t in sh awk sed grep cat ls mkdir rm mv cp chmod printf mktemp dirname sha256sum dpkg; do p=$(command -v "$t") && ln -s "$p" "$tmp/nocurl/$t"; done
        out=$(RODA_GLSLANG_TOOLS=$gt PATH="$tmp/nocurl" "$tmp/nocurl/sh" "$root/tools/glslang.sh" setup 2>&1); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "FALTA  curl ausente: antes, instale você" || fail "sem curl deveria sair 1 com a frase-padrão ($rc): $out"
        ;;
    glslang_status)
        out=$(gl status); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "antes, make glslang ARGS=setup" || fail "sem o fixado deveria sair 1 e dizer o passo anterior ($rc): $out"
        [ -e "$gt" ] && fail "o status criou a pasta"
        [ -s "$tmp/calls" ] && fail "o status chamou uma ferramenta: $(calls)"
        gl setup >/dev/null || fail "setup falhou"
        out=$(gl status) || fail "status com o fixado deveria sair 0: $out"
        printf '%s\n' "$out" | grep -q "gera o mesmo carimbo" || fail "o status não conferiu o carimbo: $out"
        # Fixado que gera outro carimbo que os embutidos: fora de sincronia.
        rm -rf "$gt"; mkdeb outro.deb "$ver" "	// 9999.9.9"
        PKG=outro.deb gl setup >/dev/null || fail "setup do pacote de outro carimbo falhou"
        out=$(PKG=outro.deb gl status); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "saíram de sincronia" || fail "carimbo diferente deveria sair 1 ($rc): $out"
        # Binário que não roda.
        printf '#!/bin/sh\nexit 1\n' > "$gt/glslangValidator"
        out=$(gl status); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "não roda" || fail "binário que não roda deveria sair 1 ($rc): $out"
        ;;
    esac
    ;;
glslang_spirv)
    command -v cmake >/dev/null 2>&1 || fail "sem cmake"
    cm=$root/tests/spirv_current.cmake
    printf 'x\n' > "$tmp/s.comp"
    printf '\t// 1115.1.0\n0xAAAA,\n' > "$tmp/o.inc"
    fake() { # fake <nome> <carimbo> <conteúdo>: um glslang que grava <carimbo>\n<conteúdo> no -o
        printf '#!/bin/sh\nwhile [ $# -gt 0 ]; do [ "$1" = -o ] && out=$2; shift; done\nprintf "\\t// %s\\n%s,\\n" > "$out"\n' "$2" "$3" > "$tmp/$1"; chmod +x "$tmp/$1"
    }
    fake pin_ok 1115.1.0 0xAAAA; fake pin_stamp 1116.2.0 0xAAAA; fake pin_body 1115.1.0 0xBBBB
    fake sys_ok 1115.1.0 0xAAAA; fake sys_other 1116.2.0 0xCCCC
    spv() { cmake -DPINNED="$1" -DGLSLANG="$2" -DSRC="$tmp/s.comp" -DINC="$tmp/o.inc" -DTMP="$tmp/novo.inc" -P "$cm" 2>&1; }
    # 1. O fixado confere: passa, sem pulo.
    out=$(spv "$tmp/pin_ok" ""); rc=$?; [ $rc -eq 0 ] || fail "fixado igual deveria passar ($rc): $out"
    printf '%s\n' "$out" | grep -q "RODA_SKIP" && fail "fixado igual pulou: $out"
    # 2. Fixado com outro carimbo: FALHA, não pulo (a fixação e os embutidos saíram de sincronia).
    out=$(spv "$tmp/pin_stamp" ""); rc=$?; [ $rc -ne 0 ] || fail "fixado de outro carimbo deveria falhar: $out"
    printf '%s\n' "$out" | grep -q "saíram de sincronia" || fail "a falha não disse que saíram de sincronia: $out"
    printf '%s\n' "$out" | grep -q "RODA_SKIP" && fail "fixado de outro carimbo virou pulo: $out"
    # 3. Fixado com o mesmo carimbo e conteúdo diferente: desatualizado.
    out=$(spv "$tmp/pin_body" ""); rc=$?; [ $rc -ne 0 ] || fail "conteúdo diferente deveria falhar: $out"
    printf '%s\n' "$out" | grep -q "desatualizado" || fail "a falha não disse desatualizado: $out"
    # 4. O fixado vence o do sistema (o do sistema aqui falharia: outro conteúdo e outro carimbo).
    out=$(spv "$tmp/pin_ok" "$tmp/sys_other"); rc=$?; [ $rc -eq 0 ] || fail "o fixado deveria vencer o do sistema ($rc): $out"
    printf '%s\n' "$out" | grep -q "RODA_SKIP" && fail "usou o glslang do sistema (de outra versão, que pula) em vez do fixado: $out"
    # 5. Sem o fixado (caminho que não existe), o do sistema de outra versão PULA e diz o passo anterior.
    out=$(spv "$tmp/nao-existe" "$tmp/sys_other"); rc=$?; [ $rc -eq 0 ] || fail "sem o fixado, versão de outra deveria pular com 0 ($rc): $out"
    printf '%s\n' "$out" | grep -q "RODA_SKIP: glslangValidator de outra versão" || fail "não pulou: $out"
    printf '%s\n' "$out" | grep -q "antes, make glslang ARGS=setup" || fail "o pulo não disse o passo anterior: $out"
    # 6. Sem o fixado, o do sistema da mesma versão confere.
    out=$(spv "" "$tmp/sys_ok"); rc=$?; [ $rc -eq 0 ] || fail "sistema igual deveria passar ($rc): $out"
    printf '%s\n' "$out" | grep -q "RODA_SKIP" && fail "sistema igual pulou: $out"
    # 7. Nenhum dos dois: pula dizendo o passo anterior.
    out=$(spv "" ""); rc=$?; [ $rc -eq 0 ] || fail "sem nenhum glslang deveria pular com 0 ($rc): $out"
    printf '%s\n' "$out" | grep -q "RODA_SKIP: glslangValidator não instalado: antes, make glslang ARGS=setup" || fail "sem nenhum glslang: $out"
    ;;
status_english)
    # A mensagem do Status é texto de API pública: em inglês (D-004). Pega acento e palavras comuns do português nas linhas de
    # texto até 3 linhas depois de um "Errc::x," ou de um "Status(r.status.code()," (o código de outro erro com o texto
    # trocado; H-031), porque o texto às vezes quebra a linha. Comentários não entram.
    words='[áéíóúãõçâêô]|\<(não|sem|fora|para|pelo|pela|uma|nenhum|nenhuma|erro|arquivo|chave|dispositivo|tamanho|tipo de|passa do|precisa|esperado|esperados|desconhecid[oa]|recusou|falhou|pedido|resposta|conexão|limite|de|da|dos|das|demais|grande|ou|com|uso|usado|existe|lançou|saiu|valem|deu|aceito|aceita|obrigatórios|estoura|estouram|maiores|menor|maior|abaixo|acima|errados|errado)\>'
    out=$(cd "$root" && grep -rnE -A3 'Errc::[a-z_]+,[[:space:]]*(std::format\()?("|$)|Status\(Errc::|roda::Status\(|Status\([a-z_.]+\.code\(\),' src backends include --include=*.cpp --include=*.hpp \
          | grep -E '"[^"]*"' | grep -vE '^[^:]+[-:][0-9]+[-:][[:space:]]*(//|\*|/\*)|log\(|LogLevel' | grep -E "$words" || true)
    [ -z "$out" ] || fail "mensagem de Status em português (D-004: em inglês):
$out"
    ;;
docs_*)
    # Árvore falsa: uma fonte na raiz e uma em docs/, com as traduções em dia.
    d="$tmp/proj"; mkdir -p "$d/docs/en"
    printf '# Raiz\n\n**English:** [en](docs/en/README.md)\n\ntexto\n' > "$d/README.md"
    printf '# Guia\n\n**English:** [en](en/GUIA.md)\n\ntexto\n\n```sh\n# comentário em português\nmake link ARGS=undo LABEL=teste   # explica\ntools/mk spread --repeat 5 <IP-DO-DESKTOP>\n```\n\n```text\nsaída colada em português\n```\n' > "$d/docs/GUIA.md"
    mark() { echo "<!-- roda-doc: source=$1 sha256=$(sha256sum < "$d/$1" | sed 's/ .*//') -->"; }
    { mark README.md; printf '# Root\n\n**Português:** [pt](../../README.md)\n\ntext\n'; } > "$d/docs/en/README.md"
    { mark docs/GUIA.md; printf '# Guide\n\n**Português:** [pt](../GUIA.md)\n\ntext\n\n```sh\n# comment in English\nmake link ARGS=undo LABEL=test   # explains\ntools/mk spread --repeat 5 <DESKTOP-IP>\n```\n\n```text\npasted output, translated words are allowed here\n```\n'; } > "$d/docs/en/GUIA.md"
    run() { RODA_DOCS="README.md docs/GUIA.md" sh "$root/tools/docs.sh" "$@" --root "$d" 2>&1; }
    snapshot() { (cd "$d" && find . -type f | sort | xargs sha256sum); }
case $case_ in
docs_args)
    for a in "--nope" "check stamp" "check README.md" "--root" "stamp docs/NAO-ESTA.md"; do
        out=$(run $a); rc=$?
        [ $rc -eq 2 ] || fail "'$a' devia sair com 2, saiu com $rc: $out"
    done
    out=$(sh "$root/tools/docs.sh" --root "$tmp/nao-existe" 2>&1); rc=$?
    [ $rc -eq 2 ] || fail "--root inexistente devia sair com 2, saiu com $rc: $out"
    out=$(sh "$root/tools/docs.sh" --help) || fail "--help falhou"
    printf '%s\n' "$out" | grep -q "stamp" || fail "--help não lista o stamp: $out"
    out=$(run list) || fail "list falhou: $out"
    printf '%s\n' "$out" | grep -qx "docs/GUIA.md -> docs/en/GUIA.md" || fail "list errado: $out"
    ;;
docs_check)
    before=$(snapshot)
    out=$(run check) || fail "árvore em dia devia passar: $out"
    printf '%s\n' "$out" | grep -q "em dia: 2 documento" || fail "sem o resumo: $out"
    # expect <motivo esperado na saída>: o check tem de sair com 1 e dizer o motivo certo.
    expect() {
        out=$(run check); rc=$?
        [ $rc -eq 1 ] || fail "esperava sair com 1 ($1), saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "$1" || fail "não disse '$1': $out"
    }
    cp -r "$d" "$tmp/ok"
    restore() { rm -rf "$d"; cp -r "$tmp/ok" "$d"; }
    echo "linha nova" >> "$d/docs/GUIA.md";                 expect "docs/en/GUIA.md: DESATUALIZADA"; restore
    printf '%s\n' "$out" | grep -q "OK     README.md" || fail "a outra tradução devia continuar OK: $out"
    rm "$d/docs/en/README.md";                              expect "docs/en/README.md: não existe a versão em inglês"; restore
    sed -i '1s/source=README.md/source=docs\/GUIA.md/' "$d/docs/en/README.md"; expect "o marcador aponta para 'docs/GUIA.md'"; restore
    sed -i '1d' "$d/docs/en/GUIA.md";                       expect "a primeira linha não é o marcador"; restore
    sed -i 's/\.\.\/GUIA\.md/GUIA.md/' "$d/docs/en/GUIA.md"; expect "falta o link de volta"; restore
    # Tirar o link da fonte muda a soma dela: carimba de novo para sobrar só a falta do link.
    sed -i '/English/d' "$d/README.md"; { mark README.md; sed 1d "$d/docs/en/README.md"; } > "$tmp/x" && mv "$tmp/x" "$d/docs/en/README.md"
    expect "README.md: falta o link para a versão em inglês"; restore
    # Comandos diferentes nos blocos sh (a soma está em dia, para sobrar só o motivo do conteúdo).
    restamp() { { mark docs/GUIA.md; sed 1d "$d/docs/en/GUIA.md"; } > "$tmp/x" && mv "$tmp/x" "$d/docs/en/GUIA.md"; }
    sed -i 's/--repeat 5/--warmup 5/' "$d/docs/en/GUIA.md"; restamp
    expect "docs/en/GUIA.md: os blocos sh não têm os mesmos comandos"; printf '%s\n' "$out" | grep -q -- "--warmup" || fail "não mostrou a diferença: $out"; restore
    sed -i 's/make link ARGS=undo/make link-down/' "$d/docs/en/GUIA.md"; restamp
    expect "os blocos sh não têm os mesmos comandos"; restore
    sed -i 's/LABEL=test/NAME=test/' "$d/docs/en/GUIA.md"; restamp
    expect "os blocos sh não têm os mesmos comandos"; restore
    sed -i '/^```sh/,/^```$/d' "$d/docs/en/GUIA.md"; restamp
    expect "os blocos sh não têm os mesmos comandos"; restore
    echo "# Orphan" > "$d/docs/en/SOBRA.md";                expect "docs/en/SOBRA.md: não corresponde"; restore
    rm "$d/README.md";                                      expect "README.md: a fonte não existe"; restore
    [ "$(snapshot)" = "$before" ] || fail "o check (ou o teste) deixou a árvore diferente"
    out=$(run check) || fail "depois de restaurar devia passar: $out"
    ;;
docs_stamp)
    echo "linha nova" >> "$d/docs/GUIA.md"; echo "linha nova" >> "$d/README.md"
    body_before=$(sed 1d "$d/docs/en/GUIA.md"); other_before=$(sha256sum < "$d/docs/en/README.md")
    run check >/dev/null && fail "a fonte mudou e o check passou"
    out=$(run stamp docs/GUIA.md) || fail "stamp falhou: $out"
    printf '%s\n' "$out" | grep -q "não confere conteúdo" || fail "o stamp não avisou do limite: $out"
    [ "$(sed 1d "$d/docs/en/GUIA.md")" = "$body_before" ] || fail "o stamp mexeu no corpo da tradução"
    [ "$(sha256sum < "$d/docs/en/README.md")" = "$other_before" ] || fail "o stamp mexeu numa tradução que não foi pedida"
    [ "$(sed -n 1p "$d/docs/en/GUIA.md")" = "$(mark docs/GUIA.md)" ] || fail "soma errada na primeira linha"
    # Só a pedida foi carimbada: a outra fonte também mudou e continua acusada.
    out=$(run check); rc=$?
    [ $rc -eq 1 ] || fail "stamp de uma fonte carimbou a outra também (o check passou): $out"
    printf '%s\n' "$out" | grep -q "docs/en/README.md: DESATUALIZADA" || fail "a tradução não pedida devia continuar desatualizada: $out"
    printf '%s\n' "$out" | grep -q "OK     docs/GUIA.md" || fail "a tradução carimbada devia estar OK: $out"
    ls "$d/docs/en" | grep -qv '^\(README\|GUIA\)\.md$' && fail "o stamp deixou arquivo temporário: $(ls "$d/docs/en")"
    out=$(run stamp) || fail "stamp de todos falhou: $out"
    run check >/dev/null || fail "depois do stamp de todos o check devia passar"
    out=$(run stamp) || fail "stamp repetido falhou: $out"
    printf '%s\n' "$out" | grep -q "já estava em dia" || fail "stamp repetido devia dizer que já estava em dia: $out"
    sed -i '1d' "$d/docs/en/GUIA.md"
    out=$(run stamp); rc=$?
    [ $rc -eq 1 ] || fail "stamp sem marcador devia sair com 1, saiu com $rc: $out"
    rm "$d/docs/en/README.md"
    out=$(run stamp README.md); rc=$?
    [ $rc -eq 1 ] || fail "stamp sem tradução devia sair com 1, saiu com $rc: $out"
    [ -e "$d/docs/en/README.md" ] && fail "o stamp criou uma tradução vazia"
    ;;
esac
    ;;
ci_*)
case $case_ in
ci_args)
    : > "$tmp/calls"
    cat > "$tmp/gh" <<FAKE
#!/bin/sh
echo "\$*" >> "$tmp/calls"
exit 0
FAKE
    chmod +x "$tmp/gh"
    for a in "--bogus" "pause resume" "--repo" "--repo x" "--repo -x/y" "--repo a/b;c" "--repo a//b" "--ref" "run --ref" \
             "run --ref -x" "run --ref a;b" "run --ref a\$b" "status --ref main" "pause --ref main"; do
        # shellcheck disable=SC2086
        RODA_GH="$tmp/gh" sh "$root/tools/ci.sh" $a >/dev/null 2>&1; rc=$?
        [ $rc -eq 2 ] || fail "ci.sh $a deveria sair com 2, saiu com $rc"
    done
    [ ! -s "$tmp/calls" ] || fail "opção inválida chegou a chamar o gh: $(cat "$tmp/calls")"
    out=$(RODA_GH="$tmp/gh" sh "$root/tools/ci.sh" --help) || fail "--help falhou"
    for w in status pause resume run CI_ENABLED workflow_dispatch; do
        printf '%s\n' "$out" | grep -q -- "$w" || fail "--help sem '$w'"
    done
    ;;
ci_flow)
    cat > "$tmp/gh" <<FAKE
#!/bin/sh
# gh falso: a variável vive no arquivo $tmp/var; FAKE_FAIL=1 faz o "set" falhar; FAKE_IGNORE=1 faz o "set" não colar.
echo "\$*" >> "$tmp/calls"
case "\$1 \$2" in
    "variable set")
        [ "\${FAKE_FAIL:-}" = 1 ] && { echo "HTTP 403" >&2; exit 1; }
        [ "\${FAKE_IGNORE:-}" = 1 ] && exit 0
        printf '%s' "\$5" > "$tmp/var"; exit 0 ;;
    # Como o gh 2.46 do Ubuntu 26.04: não tem "variable get" (H-042); a listagem com --jq devolve só o valor (vazio se não existe).
    "variable get") echo 'unknown command "get" for "gh variable"' >&2; exit 1 ;;
    "variable list")
        [ "\${FAKE_GET_ERR:-}" = 1 ] && { echo "error validating token: HTTP 401" >&2; exit 1; }
        case "\$*" in *"--jq"*'select(.name == "CI_ENABLED")'*) ;; *) echo "listagem sem o filtro esperado: \$*" >&2; exit 1 ;; esac
        [ -f "$tmp/var" ] && { cat "$tmp/var"; echo; }; exit 0 ;;
    "run list") echo "completed success ci main push"; exit 0 ;;
    "workflow run") exit 0 ;;
esac
exit 0
FAKE
    chmod +x "$tmp/gh"
    ci() { RODA_GH="$tmp/gh" sh "$root/tools/ci.sh" "$@" 2>&1; }
    : > "$tmp/calls"
    out=$(ci status) || fail "status deveria sair 0: $out"
    printf '%s\n' "$out" | grep -q "CI: PAUSADO (CI_ENABLED não existe)" || fail "sem variável deveria estar PAUSADO: $out"
    printf '%s\n' "$out" | grep -q "completed success ci main push" || fail "status sem as últimas execuções: $out"
    grep -qE "variable set|workflow run" "$tmp/calls" && fail "status mudou algo: $(cat "$tmp/calls")"
    out=$(ci resume) || fail "resume falhou: $out"
    printf '%s\n' "$out" | grep -q "CI ATIVO" || fail "resume sem aviso de consumo: $out"
    grep -q "variable set CI_ENABLED --body true" "$tmp/calls" || fail "resume não gravou true: $(cat "$tmp/calls")"
    out=$(ci status); printf '%s\n' "$out" | grep -q "CI: ATIVO (CI_ENABLED=true)" || fail "status depois do resume: $out"
    out=$(ci pause) || fail "pause falhou: $out"
    grep -q "variable set CI_ENABLED --body false" "$tmp/calls" || fail "pause não gravou false: $(cat "$tmp/calls")"
    out=$(ci status); printf '%s\n' "$out" | grep -q "CI: PAUSADO (CI_ENABLED=false)" || fail "status depois do pause: $out"
    # Erro ao LER (login, rede) não é "pausado": é estado desconhecido, e o comando sai com 1.
    out=$(FAKE_GET_ERR=1 ci status); rc=$?
    [ $rc -eq 1 ] || fail "status com erro de leitura deveria sair 1, saiu $rc: $out"
    printf '%s\n' "$out" | grep -q "ESTADO DESCONHECIDO" || fail "erro de leitura sem 'DESCONHECIDO': $out"
    printf '%s\n' "$out" | grep -q "CI: PAUSADO" && fail "erro de leitura virou PAUSADO: $out"
    # run: no --ref pedido, e o --repo chega ao gh; nunca liga o interruptor sozinho.
    : > "$tmp/calls"
    out=$(ci run --ref minha/branch --repo dono/nome) || fail "run falhou: $out"
    grep -q "workflow run ci.yml --ref minha/branch --repo dono/nome" "$tmp/calls" || fail "run com --ref/--repo errado: $(cat "$tmp/calls")"
    grep -q "variable set" "$tmp/calls" && fail "run mexeu no interruptor: $(cat "$tmp/calls")"
    # Falhas não viram sucesso: gh recusando, valor que não colou, gh ausente.
    out=$(FAKE_FAIL=1 ci resume); rc=$?
    [ $rc -eq 1 ] || fail "gh recusando deveria sair 1, saiu $rc: $out"
    printf '%s\n' "$out" | grep -q "CI ATIVO" && fail "disse ATIVO com o gh recusando: $out"
    printf '%s\n' "$out" | grep -q "Settings" || fail "falha sem o passo manual: $out"
    printf 'false' > "$tmp/var"
    out=$(FAKE_IGNORE=1 ci resume); rc=$?
    [ $rc -eq 1 ] || fail "valor que não colou deveria sair 1, saiu $rc: $out"
    printf '%s\n' "$out" | grep -q "CI ATIVO" && fail "disse ATIVO sem conferir: $out"
    out=$(RODA_GH="$tmp/nao-existe" sh "$root/tools/ci.sh" resume 2>&1); rc=$?
    [ $rc -eq 1 ] || fail "sem gh deveria sair 1, saiu $rc: $out"
    printf '%s\n' "$out" | grep -q "FALTA  gh" || fail "sem gh sem o aviso: $out"
    grep -q "^sudo" "$tmp/calls" && fail "chamou sudo"
    ;;
ci_workflow_gate)
    wf="$root/.github/workflows/ci.yml"
    grep -q "^  workflow_dispatch:" "$wf" || fail "o ci.yml perdeu o workflow_dispatch (sem ele não há 'rodar uma vez')"
    grep -q "if: github.event_name == 'workflow_dispatch' || vars.CI_ENABLED == 'true'" "$wf" || fail "o job do ci.yml perdeu o interruptor CI_ENABLED"
    ;;
*) fail "caso desconhecido: $case_" ;;
esac
;;
gui_*)
    # tools/gui.sh com tudo falso (D-052): pastas próprias; git/cmake/nice só anotam; o roda-gui falso grava um arquivo.
    gt=$tmp/tools; gb=$tmp/build-gui; bin=$tmp/bin; mkdir -p "$gt" "$bin"
    : > "$tmp/calls"
    commit=97428e8ac99e339ce05eee531cf55b77b29ea709
    cat > "$bin/git" <<FAKE
#!/bin/sh
echo "git \$*" >> "$tmp/calls"
case " \$* " in
    *" clone "*) for last; do :; done; mkdir -p "\$last/.git"; : > "\$last/imgui.cpp" ;;
    *" rev-parse "*) cat "$tmp/commit" 2>/dev/null || echo $commit ;;
esac
FAKE
    cat > "$bin/cmake" <<FAKE
#!/bin/sh
echo "cmake \$*" >> "$tmp/calls"
case " \$* " in
    *" --build "*) [ -e "$tmp/no-bins" ] && exit 0
                   mkdir -p "$gb"; printf '#!/bin/sh\necho "roda-gui \$*" >> "%s/calls"\n[ -e "%s/gui-fails" ] && exit 1\nfor a; do last=\$a; prev_=\$prev; prev=\$a; done\nout=; while [ \$# -gt 0 ]; do [ "\$1" = --out ] && out=\$2; shift; done\n[ -n "\$out" ] && echo ppm > "\$out"\n' "$tmp" "$tmp" > "$gb/roda-gui"; chmod +x "$gb/roda-gui" ;;
esac
FAKE
    printf '#!/bin/sh\necho "nice $*" >> "%s/calls"\nshift 2\nexec "$@"\n' "$tmp" > "$bin/nice"
    printf '#!/bin/sh\necho "sudo $*" >> "%s/calls"\n' "$tmp" > "$bin/sudo"
    chmod +x "$bin"/*
    gui() { RODA_GUI_TOOLS=$gt RODA_GUI_BUILD=$gb PATH="$bin:$PATH" sh "$root/tools/gui.sh" "$@" 2>&1 </dev/null; }
    calls() { cat "$tmp/calls"; }
    case $case_ in
    gui_args)
        for a in "--jobs 0" "--jobs 65" "--jobs x" "--jobs" "--bogus" "setup build" "--out x.ppm" "build --out x.ppm"; do
            # shellcheck disable=SC2086
            gui $a >/dev/null; rc=$?
            [ $rc -eq 2 ] || fail "'gui.sh $a' deveria sair com 2, saiu com $rc"
        done
        calls | grep -qE "^(git|cmake|nice) " && fail "uma opção inválida chamou uma ferramenta: $(calls)"
        gui --help | grep -q -- "--jobs N" || fail "o --help não lista --jobs"
        ;;
    gui_setup)
        out=$(gui setup --dry-run) || fail "setup --dry-run falhou: $out"
        printf '%s\n' "$out" | grep -q "nada foi baixado" || fail "o dry-run não disse que nada foi feito: $out"
        calls | grep -qE "^git " && fail "--dry-run executou: $(calls)"
        out=$(gui setup) || fail "setup falhou: $out"
        calls | grep -q "git clone -q --depth 1 --branch v1.91.9 https://github.com/ocornut/imgui" || fail "clone errado: $(calls)"
        calls | grep -qE "^sudo " && fail "usou sudo"
        : > "$tmp/calls"
        gui setup >/dev/null
        calls | grep -q " clone " && fail "clonou de novo com a pasta já existindo"
        echo 0000000000000000000000000000000000000000 > "$tmp/commit"
        out=$(gui setup); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "não o fixado" || fail "commit errado deveria sair com 1 e dizer ($rc): $out"
        ;;
    gui_build)
        out=$(gui build); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "antes, 'sh tools/gui.sh setup'" || fail "build sem setup deveria dizer o passo anterior ($rc): $out"
        calls | grep -qE "^cmake " && fail "configurou sem o Dear ImGui: $(calls)"
        gui setup >/dev/null || fail "setup falhou"
        : > "$tmp/calls"
        out=$(gui build); rc=$?
        [ $rc -eq 0 ] || fail "build deveria sair com 0 ($rc): $out"
        calls | grep -q -- "-DRODA_BUILD_GUI=ON -DRODA_IMGUI_DIR=$gt/imgui" || fail "configuração sem RODA_BUILD_GUI e o Dear ImGui do projeto: $(calls)"
        calls | grep -q "nice -n 15 cmake --build $gb -j 2 --target roda-gui test_gui" || fail "compilação sem -j 2, nice ou os alvos: $(calls)"
        : > "$tmp/calls"; gui build --jobs 5 >/dev/null
        calls | grep -q -- "-j 5 --target roda-gui test_gui" || fail "--jobs ignorado: $(calls)"
        rm -rf "$gb"; : > "$tmp/no-bins"
        out=$(gui build); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "sem o binário" || fail "build sem binário deveria sair com 1 ($rc): $out"
        ;;
    gui_shot)
        out=$(gui shot); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "antes, 'sh tools/gui.sh build'" || fail "shot sem build deveria dizer o passo anterior ($rc): $out"
        gui setup >/dev/null; gui build >/dev/null || fail "build falhou"
        : > "$tmp/calls"
        out=$(gui shot --out "$tmp/foto.ppm"); rc=$?
        [ $rc -eq 0 ] || fail "shot deveria sair com 0 ($rc): $out"
        calls | grep -q -- "roda-gui --headless --frames 3 --action test-all --out $tmp/foto.ppm" || fail "o shot não rodou o roda-gui sem janela com test-all: $(calls)"
        [ -f "$tmp/foto.ppm" ] || fail "a captura não foi gravada"
        : > "$tmp/gui-fails"
        out=$(gui shot --out "$tmp/foto2.ppm"); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "saiu com erro" || fail "roda-gui com erro deveria sair 1 ($rc): $out"
        ;;
    esac
    ;;
sd_*)
    # tools/sd.sh com tudo falso (D-051): pasta de ferramentas própria; git/cmake/apt/dpkg/nice só anotam.
    st=$tmp/tools; bin=$tmp/bin; mkdir -p "$st" "$bin"
    : > "$tmp/calls"
    commit=532d2c15c430a785a712b2d94281f04e733008a4
    ggml=eeda9ec48fc84a3df0bb9dcc19ae9053075a2539
    # git falso: clone cria a pasta; rev-parse devolve o commit do código ($tmp/commit) ou o do ggml ($tmp/ggml-commit, quando o -C aponta para a pasta ggml).
    cat > "$bin/git" <<FAKE
#!/bin/sh
echo "git \$*" >> "$tmp/calls"
case " \$* " in
    *" clone "*) for last; do :; done; mkdir -p "\$last/.git" ;;
    *" rev-parse "*) case " \$* " in
                         *"/ggml "*) cat "$tmp/ggml-commit" 2>/dev/null || echo $ggml ;;
                         *) cat "$tmp/commit" 2>/dev/null || echo $commit ;;
                     esac ;;
esac
FAKE
    cat > "$bin/cmake" <<FAKE
#!/bin/sh
echo "cmake \$*" >> "$tmp/calls"
case " \$* " in
    *" -S "*) mkdir -p "$st/stable-diffusion.cpp/build" && : > "$st/stable-diffusion.cpp/build/build.ninja" ;;
    *" --build "*) [ -e "$tmp/no-bins" ] && exit 0
                   mkdir -p "$st/stable-diffusion.cpp/build/bin"; printf '#!/bin/sh\n' > "$st/stable-diffusion.cpp/build/bin/sd-cli"; chmod +x "$st/stable-diffusion.cpp/build/bin/sd-cli" ;;
esac
FAKE
    cat > "$bin/apt" <<FAKE
#!/bin/sh
echo "apt \$*" >> "$tmp/calls"
[ "\$1" = download ] || exit 1
shift
for p; do : > "\$p.deb"; done
FAKE
    cat > "$bin/dpkg" <<FAKE
#!/bin/sh
echo "dpkg \$*" >> "$tmp/calls"
[ "\$1" = -x ] || exit 1
mkdir -p "\$3/usr/bin" "\$3/usr/include/spirv/unified1"
printf '#!/bin/sh\n' > "\$3/usr/bin/glslc"; chmod +x "\$3/usr/bin/glslc"
: > "\$3/usr/include/spirv/unified1/spirv.hpp"
FAKE
    printf '#!/bin/sh\necho "sudo $*" >> "%s/calls"\n' "$tmp" > "$bin/sudo"
    printf '#!/bin/sh\necho "nice $*" >> "%s/calls"\nshift 2\nexec "$@"\n' "$tmp" > "$bin/nice"
    chmod +x "$bin"/*
    sd() { RODA_SD_TOOLS=$st PATH="$bin:$PATH" sh "$root/tools/sd.sh" "$@" 2>&1 </dev/null; }
    calls() { cat "$tmp/calls"; }
    case $case_ in
    sd_args)
        for a in "--jobs 0" "--jobs 65" "--jobs x" "--jobs" "--bogus" "setup status" "--jobs 2 --jobs"; do
            # shellcheck disable=SC2086
            sd $a >/dev/null; rc=$?
            [ $rc -eq 2 ] || fail "'sd.sh $a' deveria sair com 2, saiu com $rc"
        done
        calls | grep -qE "^(git|cmake|apt|dpkg|nice) " && fail "uma opção inválida chamou uma ferramenta: $(calls)"
        out=$(sd --help) || fail "--help falhou"
        printf '%s\n' "$out" | grep -q -- "--jobs N" || fail "o --help não lista --jobs: $out"
        ;;
    sd_setup)
        # --dry-run: mostra o plano, não executa nada e diz que nada foi feito (nunca "pronto").
        out=$(sd setup --dry-run) || fail "setup --dry-run falhou: $out"
        printf '%s\n' "$out" | grep -q "nada foi baixado, configurado nem compilado" || fail "o dry-run não disse que nada foi feito: $out"
        printf '%s\n' "$out" | grep -q "OK     sd-cli" && fail "o dry-run afirmou que o binário existe: $out"
        calls | grep -qE "^(git|cmake|apt|dpkg|nice) " && fail "--dry-run executou: $(calls)"
        # De verdade (com os falsos): ferramentas só por apt download + dpkg -x, clone da tag fixa, submódulo ggml, configuração e compilação com -j 2 e nice.
        out=$(sd setup); rc=$?
        [ $rc -eq 0 ] || fail "setup deveria sair com 0, saiu com $rc: $out"
        calls | grep -qE "^sudo |^apt (install|-y)|^dpkg -i" && fail "instalou algo no sistema: $(calls)"
        if ! command -v glslc >/dev/null 2>&1; then
            calls | grep -q "^apt download .*glslc" || fail "não baixou o glslc: $(calls)"
            calls | grep -q "^dpkg -x .* $st/root$" || fail "não extraiu em .tools/root (e sim fora dele?): $(calls)"
        fi
        calls | grep -q "git clone -q --depth 1 --branch master-1106-532d2c1 https://github.com/leejet/stable-diffusion.cpp" || fail "clone errado: $(calls)"
        calls | grep -q "submodule update --init --depth 1 ggml" || fail "o submódulo ggml não foi baixado: $(calls)"
        calls | grep -q -- "-DSD_VULKAN=ON -DSD_WEBP=OFF -DSD_WEBM=OFF" || fail "configuração sem Vulkan e sem WebP/WebM: $(calls)"
        calls | grep -q -- "-DCMAKE_CXX_FLAGS=-isystem $st/root/usr/include" || fail "configuração sem o -isystem dos cabeçalhos SPIR-V extraídos (o ggml-vulkan não os acha): $(calls)"
        calls | grep -q "nice -n 15 cmake --build .* -j 2 --target sd-cli" || fail "compilação sem -j 2, sem nice ou sem o alvo sd-cli: $(calls)"
        [ -x "$st/stable-diffusion.cpp/build/bin/sd-cli" ] || fail "o binário não ficou onde o script diz"
        : > "$tmp/calls"
        sd setup --jobs 5 >/dev/null
        calls | grep -q -- " -j 5 " || fail "--jobs ignorado: $(calls)"
        calls | grep -q " clone " && fail "clonou de novo com a pasta já existindo"
        calls | grep -q -- "-DCMAKE_CXX_FLAGS=-isystem" || fail "o segundo setup não reconfigurou (uma configuração velha ficaria valendo): $(calls)"
        # Commit diferente do fixado (tag movida na origem): recusa antes de compilar.
        echo 0000000000000000000000000000000000000000 > "$tmp/commit"; : > "$tmp/calls"
        out=$(sd setup); rc=$?
        [ $rc -eq 1 ] || fail "commit errado deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "não o fixado" || fail "não acusou o commit: $out"
        calls | grep -q "cmake --build" && fail "compilou um commit que não é o fixado"
        rm "$tmp/commit"
        # ggml em outro commit: recusa antes de compilar.
        echo 1111111111111111111111111111111111111111 > "$tmp/ggml-commit"; : > "$tmp/calls"
        out=$(sd setup); rc=$?
        [ $rc -eq 1 ] || fail "ggml errado deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "ggml.*não o fixado" || fail "não acusou o ggml: $out"
        calls | grep -q "cmake --build" && fail "compilou com o ggml fora do commit fixado"
        rm "$tmp/ggml-commit"
        # Compilação que "passa" sem deixar o binário: FALTA.
        rm -rf "$st/stable-diffusion.cpp/build/bin"; : > "$tmp/no-bins"
        out=$(sd setup); rc=$?
        [ $rc -eq 1 ] || fail "sem binário deveria sair com 1: $out"
        ;;
    sd_status)
        # Sem nada: sai 1 e cada FALTA diz o passo anterior; não baixa nem compila (só lê).
        out=$(sd status); rc=$?
        [ $rc -eq 1 ] || fail "status sem nada deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "antes, 'sh tools/sd.sh setup'" || fail "o status não disse o passo anterior: $out"
        printf '%s\n' "$out" | grep -q "glslc ausente: antes, 'sh tools/sd.sh setup'" || fail "o status não disse o passo anterior para o glslc: $out"
        printf '%s\n' "$out" | grep -q "código ausente: antes, 'sh tools/sd.sh setup'" || fail "o status não disse o passo anterior para o código: $out"
        printf '%s\n' "$out" | grep -q "sd-cli não compilado: antes, 'sh tools/sd.sh setup'" || fail "o status não disse o passo anterior para o binário: $out"
        calls | grep -qE "^(cmake|apt|dpkg|nice) |git (clone|submodule)" && fail "o status executou algo além de ler: $(calls)"
        # Depois do setup: tudo OK e sai 0.
        sd setup >/dev/null || fail "setup falhou"
        out=$(sd status); rc=$?
        [ $rc -eq 0 ] || fail "status depois do setup deveria sair com 0 ($rc): $out"
        printf '%s\n' "$out" | grep -q "OK     sd-cli compilado" || fail "o status não achou o binário: $out"
        # O commit errado aparece como FALTA no status.
        echo 0000000000000000000000000000000000000000 > "$tmp/commit"
        out=$(sd status); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "não o fixado" || fail "status com commit errado ($rc): $out"
        ;;
    esac
    ;;
llm_*)
    # tools/llm.sh com tudo falso: pasta de ferramentas própria, git/cmake/curl/ssh/nc/nice que só anotam.
    lt=$tmp/tools; bin=$tmp/bin; mkdir -p "$lt" "$bin" "$tmp/com espaço"
    echo segredo > "$tmp/com espaço/ssh.key"
    : > "$tmp/calls"
    commit=09338b85e8b230742fa56f93a1d9f0bf006ca2d3
    # git falso: clone cria a pasta; rev-parse devolve o commit de $tmp/commit (padrão: o fixado).
    cat > "$bin/git" <<FAKE
#!/bin/sh
echo "git \$*" >> "$tmp/calls"
case " \$* " in
    *" clone "*) for last; do :; done; mkdir -p "\$last/.git" ;;
    *" rev-parse "*) cat "$tmp/commit" 2>/dev/null || echo $commit ;;
esac
FAKE
    # cmake falso: a configuração cria build.ninja; a compilação cria os binários (a menos de $tmp/no-bins).
    cat > "$bin/cmake" <<FAKE
#!/bin/sh
echo "cmake \$*" >> "$tmp/calls"
case " \$* " in
    *" -S "*) mkdir -p "$lt/llama.cpp/build" && : > "$lt/llama.cpp/build/build.ninja" ;;
    *" --build "*) [ -e "$tmp/no-bins" ] && exit 0
                   mkdir -p "$lt/llama.cpp/build/bin"
                   for b in llama-bench ggml-rpc-server llama-completion; do cp "$tmp/fake-bench" "$lt/llama.cpp/build/bin/\$b"; done ;;
esac
FAKE
    # apt e dpkg falsos: o teste não toca na rede. "apt download" cria um .deb vazio por pacote; "dpkg -x" põe o
    # glslc e o cabeçalho SPIR-V na pasta de destino. Qualquer "install" ou sudo fica anotado para o teste acusar.
    cat > "$bin/apt" <<FAKE
#!/bin/sh
echo "apt \$*" >> "$tmp/calls"
[ "\$1" = download ] || exit 1
shift
for p; do : > "\$p.deb"; done
FAKE
    cat > "$bin/dpkg" <<FAKE
#!/bin/sh
echo "dpkg \$*" >> "$tmp/calls"
[ "\$1" = -x ] || exit 1
mkdir -p "\$3/usr/bin" "\$3/usr/include/spirv/unified1"
printf '#!/bin/sh\n' > "\$3/usr/bin/glslc"; chmod +x "\$3/usr/bin/glslc"
: > "\$3/usr/include/spirv/unified1/spirv.hpp"
FAKE
    printf '#!/bin/sh\necho "sudo $*" >> "%s/calls"\n' "$tmp" > "$bin/sudo"
    printf '#!/bin/sh\necho "nice $*" >> "%s/calls"\nshift 2\nexec "$@"\n' "$tmp" > "$bin/nice"
    printf '#!/bin/sh\necho "curl $*" >> "%s/calls"\nwhile [ $# -gt 1 ]; do [ "$1" = -o ] && out=$2; shift; done\necho conteudo-falso > "$out"\n' "$tmp" > "$bin/curl"
    cat > "$bin/ssh" <<FAKE
#!/bin/sh
echo "ssh \$*" >> "$tmp/calls"
[ "\$1" = -i ] && [ ! -f "\$2" ] && exit 255
for last; do :; done
case \$last in
    true) [ -e "$tmp/ssh-refuses" ] && exit 255 ;;
    *"cat > roda/ggml-rpc-server"*) cat > "$tmp/sent-rpc" ;;
    *nohup*) : > "$tmp/listening" ;;
esac
exit 0
FAKE
    printf '#!/bin/sh\n[ -e "%s/listening" ]\n' "$tmp" > "$bin/nc"
    # systemd-run falso: anota e roda o comando depois das 7 opções que o script passa (--user --scope -q -p X -p Y).
    printf '#!/bin/sh\necho "systemd-run $1 $2 $3 $4 $5 $6 $7" >> "%s/calls"\nshift 7\nexec "$@"\n' "$tmp" > "$bin/systemd-run"
    # llama-bench falso: anota os argumentos e devolve o JSON de $tmp/bench.json.
    printf '#!/bin/sh\necho "llama-bench $*" >> "%s/calls"\n[ -e "%s/bench-fails" ] && { echo "erro de vulkan" >&2; exit 1; }\ncat "%s/bench.json"\n' "$tmp" "$tmp" "$tmp" > "$tmp/fake-bench"
    chmod +x "$bin"/* "$tmp/fake-bench"
    # --out: os resultados do bench vão para a pasta temporária, nunca para experiments/ do projeto.
    llm() { RODA_LLM_TOOLS=$lt RODA_LINK_SSH_KEY="$tmp/com espaço/ssh.key" PATH="$bin:$PATH" sh "$root/tools/llm.sh" --out "$tmp/out" "$@" 2>&1 </dev/null; }
    calls() { cat "$tmp/calls"; }
    case $case_ in
    llm_args)
        for a in "--bogus" "setup bench" "--jobs 0" "--jobs 65" "--repeat 21" "--rpc-port 0" "--ngl 1000" "--remote a;b" \
                 "--ssh-user Root" "--model" "start" "stop" "--mem-limit-mib 100" "--mem-limit-mib x" "--device a;b" "--serve-devices a;b"; do
            llm $a >/dev/null; rc=$?
            [ $rc -eq 2 ] || fail "'$a' deveria sair com 2, saiu com $rc"
        done
        [ ! -s "$tmp/calls" ] || fail "opção inválida chegou a chamar algo: $(calls)"
        out=$(llm --help)
        for w in setup model start stop bench --jobs "não autentica" D-023; do
            printf '%s\n' "$out" | grep -q -- "$w" || fail "--help sem '$w'"
        done
        ;;
    llm_setup)
        # --dry-run: mostra o plano e não chama git nem cmake.
        out=$(llm setup --dry-run) || fail "setup --dry-run falhou: $out"
        printf '%s\n' "$out" | grep -q "git clone -q --depth 1 --branch b12321" || fail "plano sem o clone da tag fixa: $out"
        calls | grep -qE "^(git|cmake) " && fail "--dry-run executou: $(calls)"
        calls | grep -qE "^(apt|dpkg) " && fail "--dry-run baixou ferramentas: $(calls)"
        # De verdade (com os falsos): clona, confere o commit, configura e compila com 2 processos e nice.
        out=$(llm setup); rc=$?
        [ $rc -eq 0 ] || fail "setup deveria sair com 0, saiu com $rc: $out"
        # Ferramentas: só "apt download" e "dpkg -x" para dentro da pasta do projeto; nunca install nem sudo.
        if ! command -v glslc >/dev/null 2>&1; then
            calls | grep -q "^apt download .*glslc" || fail "não baixou o glslc: $(calls)"
            calls | grep -q "^dpkg -x .* $lt/root$" || fail "não extraiu em .tools/root: $(calls)"
        fi
        calls | grep -qE "^sudo |^apt (install|-y)|^dpkg -i" && fail "instalou algo no sistema: $(calls)"
        calls | grep -q "git clone -q --depth 1 --branch b12321 https://github.com/ggml-org/llama.cpp" || fail "clone errado: $(calls)"
        calls | grep -q -- "-DGGML_VULKAN=ON -DGGML_RPC=ON -DBUILD_SHARED_LIBS=OFF" || fail "configuração sem Vulkan/RPC: $(calls)"
        calls | grep -q "nice -n 15 cmake --build .* -j 2 --target llama-bench ggml-rpc-server" || fail "compilação sem -j 2 ou sem nice: $(calls)"
        : > "$tmp/calls"
        llm setup --jobs 5 >/dev/null
        calls | grep -q -- " -j 5 " || fail "--jobs ignorado: $(calls)"
        calls | grep -q " clone " && fail "clonou de novo com a pasta já existindo"
        # Commit diferente do fixado (tag movida na origem): recusa antes de compilar.
        echo 0000000000000000000000000000000000000000 > "$tmp/commit"; : > "$tmp/calls"
        out=$(llm setup); rc=$?
        [ $rc -eq 1 ] || fail "commit errado deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "não o fixado" || fail "não acusou o commit: $out"
        calls | grep -q "cmake --build" && fail "compilou um commit que não é o fixado"
        rm "$tmp/commit"
        # Compilação que "passa" sem deixar os binários: FALTA.
        rm -rf "$lt/llama.cpp/build/bin"; : > "$tmp/no-bins"
        out=$(llm setup); rc=$?
        [ $rc -eq 1 ] || fail "sem binários deveria sair com 1: $out"
        ;;
    llm_model)
        # O curl falso baixa lixo: a soma fixada não confere e o comando sai com 1.
        out=$(llm model --model small); rc=$?
        [ $rc -eq 1 ] || fail "soma errada deveria sair com 1, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "a soma NÃO confere" || fail "não acusou a soma: $out"
        calls | grep -q "curl -fL -C - .*Qwen2.5-1.5B-Instruct-Q4_K_M.gguf" || fail "download errado: $(calls)"
        # status: o arquivo de tamanho errado aparece como incompleto, não como pronto.
        out=$(llm status)
        printf '%s\n' "$out" | grep -q "Qwen2.5-1.5B-Instruct-Q4_K_M.gguf: incompleto" || fail "status deu o modelo cortado como pronto: $out"
        # Arquivo próprio: aceito, avisando que a soma não foi conferida; inexistente: FALTA.
        echo x > "$tmp/meu.gguf"
        out=$(llm model --model "$tmp/meu.gguf") || fail "modelo próprio recusado: $out"
        printf '%s\n' "$out" | grep -q "soma não conferida" || fail "não avisou do modelo próprio: $out"
        llm model --model "$tmp/nao-existe.gguf" >/dev/null; [ $? -eq 1 ] || fail "modelo inexistente aceito"
        : > "$tmp/calls"
        llm model --model large --dry-run >/dev/null || fail "model --dry-run falhou"
        calls | grep -q "^curl " && fail "--dry-run baixou"
        ;;
    llm_bench)
        mkdir -p "$lt/llama.cpp/build/bin" "$lt/models"; cp "$tmp/fake-bench" "$lt/llama.cpp/build/bin/llama-bench"
        echo modelo > "$tmp/m.gguf"
        # JSON no formato do llama-bench b12321: um teste de prompt (n_gen 0) e um de geração.
        cat > "$tmp/bench.json" <<'JSON'
[
  {
    "n_prompt": 512,
    "n_gen": 0,
    "avg_ts": 6144.178099,
    "stddev_ts": 273.486056,
    "samples_ts": [ 5950.79, 6337.56 ]
  },
  {
    "n_prompt": 0,
    "n_gen": 128,
    "avg_ts": 155.749,
    "stddev_ts": 0.951,
    "samples_ts": [ 155.1, 156.4 ]
  }
]
JSON
        # Roda num locale de vírgula decimal quando a máquina o tem: o mawk lia "155.749" como 155 (H-011).
        lc=$(locale -a 2>/dev/null | grep -im1 '^pt_BR\.utf-\?8$')
        cd "$tmp" || fail "cd"
        out=$(LC_ALL=${lc:-${LC_ALL:-}} llm bench --model "$tmp/m.gguf" --repeat 4 --ngl 7 --device Vulkan1); rc=$?
        [ $rc -eq 0 ] || fail "bench deveria sair com 0, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "prompt  *6144.2 +-  273.5 tokens/s" || fail "prompt mal lido: $out"
        printf '%s\n' "$out" | grep -q "generate  *155.7 +-    1.0 tokens/s" || fail "geração mal lida (locale?): $out"
        calls | grep -q "llama-bench -m $tmp/m.gguf -ngl 7 -r 4 -o json -dev Vulkan1$" || fail "argumentos errados: $(calls)"
        calls | grep -q -- "--rpc" && fail "usou RPC sem --remote: $(calls)"
        [ -s "$tmp/out/local.json" ] && [ ! -e "$tmp/out/rpc.json" ] || fail "arquivos de resultado errados: $(ls "$tmp/out")"
        calls | grep -q "^systemd-run" && fail "usou teto de memória sem ser pedido: $(calls)"
        # Com teto: o llama-bench roda dentro do escopo, sem swap.
        : > "$tmp/calls"
        llm bench --model "$tmp/m.gguf" --mem-limit-mib 3000 >/dev/null || fail "bench com teto falhou"
        calls | grep -qx "systemd-run --user --scope -q -p MemoryMax=3000M -p MemorySwapMax=0" || fail "teto errado: $(calls)"
        calls | grep -q "^llama-bench -m" || fail "com teto o llama-bench não rodou: $(calls)"
        # Com --remote: um segundo caso, com --rpc e os dispositivos pedidos.
        : > "$tmp/listening"; : > "$tmp/calls"
        out=$(llm bench --model "$tmp/m.gguf" --remote 10.0.0.5 --rpc-port 50099 --rpc-device Vulkan1/RPC0) || fail "bench com RPC falhou: $out"
        calls | grep -q -- "-o json --rpc 10.0.0.5:50099 -dev Vulkan1/RPC0$" || fail "caso RPC errado: $(calls)"
        [ "$(calls | grep -c '^llama-bench')" = 2 ] || fail "esperava 2 execuções: $(calls)"
        # Servidor RPC fora do ar: FALTA antes de medir.
        rm "$tmp/listening"; : > "$tmp/calls"
        out=$(llm bench --model "$tmp/m.gguf" --remote 10.0.0.5); rc=$?
        [ $rc -eq 1 ] || fail "sem servidor RPC deveria sair com 1: $out"
        calls | grep -q "^llama-bench" && fail "mediu sem o servidor RPC"
        # llama-bench que falha, ou que não devolve medidas: sai 1.
        : > "$tmp/bench-fails"
        llm bench --model "$tmp/m.gguf" >/dev/null; [ $? -eq 1 ] || fail "llama-bench falhando deveria sair com 1"
        # Falta de memória da placa é dita como tal, mesmo com teto de RAM (não pode culpar o teto).
        printf '#!/bin/sh\necho "ggml_vulkan: vk::Device::allocateMemory: ErrorOutOfDeviceMemory" >&2\nexit 1\n' > "$lt/llama.cpp/build/bin/llama-bench"
        out=$(llm bench --model "$tmp/m.gguf" --mem-limit-mib 3000)
        printf '%s\n' "$out" | grep -q "não coube na memória da placa" || fail "não disse que faltou memória da placa: $out"
        printf '%s\n' "$out" | grep -q "teto de 3000" && fail "culpou o teto de RAM por falta de memória da placa: $out"
        cp "$tmp/fake-bench" "$lt/llama.cpp/build/bin/llama-bench"
        rm "$tmp/bench-fails"; echo "[]" > "$tmp/bench.json"
        out=$(llm bench --model "$tmp/m.gguf"); rc=$?
        [ $rc -eq 1 ] || fail "JSON sem medidas deveria sair com 1: $out"
        llm bench --model "$tmp/nao-existe.gguf" >/dev/null; [ $? -eq 1 ] || fail "modelo inexistente aceito"
        : > "$tmp/calls"
        llm bench --model large --dry-run >/dev/null || fail "bench --dry-run falhou"
        calls | grep -q "^llama-bench" && fail "--dry-run mediu"
        ;;
    llm_start)
        mkdir -p "$lt/llama.cpp/build/bin"; cp "$tmp/fake-bench" "$lt/llama.cpp/build/bin/ggml-rpc-server"
        out=$(llm start --remote 10.0.0.5); rc=$?
        [ $rc -eq 0 ] || fail "start deveria sair com 0, saiu com $rc: $out"
        calls | grep -q "ssh -i $tmp/com espaço/ssh.key -o IdentitiesOnly=yes" || fail "ssh sem a chave do link.sh: $(calls)"
        cmp -s "$tmp/sent-rpc" "$lt/llama.cpp/build/bin/ggml-rpc-server" || fail "o binário enviado não é o compilado"
        calls | grep -q 'pkill -f "\[g\]gml-rpc-server"' || fail "não parou o servidor antigo: $(calls)"
        calls | grep -q 'cd roda || exit 1; nohup ./ggml-rpc-server -H 10.0.0.5 -p 50052 > rpc.log 2>&1 < /dev/null &$' ||
            fail "servidor iniciado fora do IP do cabo ou prendendo a sessão: $(calls)"
        # --serve-devices: o servidor expõe também a CPU (e a RAM) da outra máquina.
        : > "$tmp/calls"
        llm start --remote 10.0.0.5 --serve-devices Vulkan0,CPU >/dev/null || fail "start com --serve-devices falhou"
        calls | grep -q 'nohup ./ggml-rpc-server -H 10.0.0.5 -p 50052 -d Vulkan0,CPU > rpc.log' || fail "-d não chegou ao servidor: $(calls)"
        : > "$tmp/calls"
        llm stop --remote 10.0.0.5 >/dev/null || fail "stop falhou"
        calls | grep -q 'pkill -f "\[g\]gml-rpc-server"' || fail "stop não parou: $(calls)"
        # A porta não abre: FALTA.
        printf '#!/bin/sh\nexit 1\n' > "$bin/nc"
        out=$(RODA_LLM_TOOLS=$lt RODA_LINK_SSH_KEY="$tmp/com espaço/ssh.key" PATH="$bin:$PATH" sh -c "sed 's/^start_wait_s=.*/start_wait_s=1/' '$root/tools/llm.sh' > '$tmp/llm-fast.sh'; sh '$tmp/llm-fast.sh' start --remote 10.0.0.5" 2>&1 </dev/null); rc=$?
        [ $rc -eq 1 ] || fail "porta fechada deveria sair com 1: $out"
        # SSH recusado: nem envia.
        : > "$tmp/ssh-refuses"; rm -f "$tmp/sent-rpc"
        out=$(llm start --remote 10.0.0.5); rc=$?
        [ $rc -eq 1 ] || fail "ssh recusado deveria sair com 1: $out"
        [ ! -e "$tmp/sent-rpc" ] || fail "enviou com o SSH recusado"
        ;;
    esac
    ;;
link_*)
    # Árvore falsa de /sys/class/net e ip/nmcli/ping/nc/sudo/python3/wget falsos na frente do PATH. Cada falso
    # anota a chamada em $tmp/calls; o sudo falso deixa uma marca: se o script chamar sudo, o teste vê.
    sys=$tmp/sys; bin=$tmp/bin; mkdir -p "$sys" "$bin"
    mkport() { # nome carrier speed [wifi]
        mkdir -p "$sys/$1"; : > "$sys/$1/device"; echo 1 > "$sys/$1/type"
        echo "$2" > "$sys/$1/carrier"; echo "$3" > "$sys/$1/speed"
        [ $# -ge 4 ] && mkdir "$sys/$1/wireless"; true
    }
    mkdir -p "$sys/lo"; echo 772 > "$sys/lo/type"
    mkport wlp1s0 1 -1 wifi
    printf '#!/bin/sh\necho chamou > "%s/sudo-chamado"\nexit 0\n' "$tmp" > "$bin/sudo"
    # ip falso: "neigh" lê $tmp/neigh, "route" lê $tmp/route; o resto, o IP de $tmp/addr no formato do `ip -4 -o addr`.
    cat > "$bin/ip" <<FAKE
#!/bin/sh
case "\$*" in
    *neigh*) cat "$tmp/neigh" 2>/dev/null ;;
    *route*) cat "$tmp/route" 2>/dev/null ;;
    *) [ -s "$tmp/addr" ] && echo "2: enp9s0    inet \$(cat $tmp/addr) brd + scope global enp9s0" ;;
esac
exit 0
FAKE
    # nmcli falso: estado da porta em $tmp/nm; conexões em $tmp/conns; "up" põe o IP em $tmp/addr (de $tmp/up-addr).
    cat > "$bin/nmcli" <<FAKE
#!/bin/sh
echo "nmcli \$*" >> "$tmp/calls"
case "\$*" in
    *"device status"*) cat "$tmp/nm" 2>/dev/null ;;
    *"connection show"*) cat "$tmp/conns" 2>/dev/null ;;
    "connection add"*) [ -e "$tmp/nm-refuses" ] && exit 4; echo roda-direto >> "$tmp/conns" ;;
    "connection up"*) cp "$tmp/up-addr" "$tmp/addr" ;;
    "connection delete"*) [ -e "$tmp/nm-refuses-delete" ] && exit 4; : > "$tmp/conns" ;;
esac
exit 0
FAKE
    printf '#!/bin/sh\nexit 0\n' > "$bin/ping"
    printf '#!/bin/sh\n[ -e "%s/listening" ]\n' "$tmp" > "$bin/nc"
    printf '#!/bin/sh\necho "python3 $*" >> "%s/calls"\nexit 0\n' "$tmp" > "$bin/python3"
    # wget falso: copia de $tmp/site/<arquivo> (wget -q -O destino URL).
    printf '#!/bin/sh\nf=${4##*/}\n[ -f "%s/site/$f" ] && cp "%s/site/$f" "$3"\n' "$tmp" "$tmp" > "$bin/wget"
    # roda falso: anota o comando; selftest falha se existir $tmp/selftest-fails.
    printf '#!/bin/sh\necho "roda $*" >> "%s/calls"\n[ "$1" = selftest ] && [ -e "%s/selftest-fails" ] && exit 1\nexit 0\n' "$tmp" "$tmp" > "$bin/roda"
    chmod +x "$bin"/*
    echo segredo > "$tmp/k.key"; chmod 600 "$tmp/k.key"
    : > "$tmp/calls"
    # ssh-keygen falso: cria o par em -f. ssh falso: anota; "true" falha se existir $tmp/ssh-refuses; o envio guarda
    # o tar em $tmp/sent.tar; o nohup "abre" a porta; cat devolve um log.
    printf '#!/bin/sh\nwhile [ $# -gt 1 ]; do [ "$1" = -f ] && f=$2; shift; done\necho segredo > "$f"; echo "ssh-ed25519 AAAAteste roda-link" > "$f.pub"\n' > "$bin/ssh-keygen"
    cat > "$bin/ssh" <<FAKE
#!/bin/sh
echo "ssh \$*" >> "$tmp/calls"
# Como o de verdade: o argumento do -i tem de ser um arquivo (um caminho partido no espaço não é).
[ "\$1" = -i ] && [ ! -f "\$2" ] && { echo "chave \$2 não existe" >&2; exit 255; }
for last; do :; done
case \$last in
    true) [ -e "$tmp/ssh-refuses" ] && exit 255 ;;
    *"tar -C roda -xf -"*) cat > "$tmp/sent.tar" ;;
    *"cat > roda/watch.sh"*) cat > "$tmp/watch-sent.sh" ;;
    # A partida do vigia RODA DE VERDADE (num sh, numa pasta isolada, com um vigia que só termina): um comando que mate o
    # próprio shell (pkill -f com o nome que está na mesma linha; H-041) faz este ssh falhar como o de verdade falhou.
    *"desk-probe"*) echo "saida remota: \$last"; exit 7 ;;
    *"cat > roda/"*) n=\${last#*cat > roda/}; n=\${n%% *}; cat > "$tmp/pushed-\$n" ;;
    *"nohup sh watch.sh"*) mkdir -p "$tmp/remote/roda"; printf 'exit 0\n' > "$tmp/remote/roda/watch.sh"
                         (cd "$tmp/remote" && sh -c "\$last") || exit \$? ;;
    *drop.log*) cat "$tmp/droplog" 2>/dev/null ;;
    *pgrep*) [ ! -e "$tmp/serve-dead" ] || exit 1 ;;
    *nohup*) : > "$tmp/listening" ;;
    *serve.log*) echo "selftest passou" ;;
esac
exit 0
FAKE
    chmod +x "$bin"/*
    mkdir -p "$tmp/sshd" "$tmp/home"
    : > "$tmp/mounts"
    run() { RODA_LINK_STATE=$tmp/alvo-state RODA_LINK_DRM=$tmp/drm RODA_LINK_SYSFS=$sys RODA_LINK_SSH_KEY=$tmp/ssh.key RODA_LINK_SSHD_DIR=$tmp/sshd RODA_LINK_CMDLINE=$tmp/cmdline RODA_LINK_MOUNTS=$tmp/mounts \
            HOME=$tmp/home PATH="$bin:$PATH" sh "$root/tools/link.sh" --key "$tmp/k.key" "$@" 2>&1 </dev/null; }
    calls() { cat "$tmp/calls"; }
    case $case_ in
    link_args)
        for a in "--role x" "--role" "--net 1.2" "--net 256.1.1" "--net 01.2.3" "--peer 1.2.3" "--peer a.b.c.d" \
                 "--port 0" "--port 65536" "--port 7a" "--iface a/b" "--iface abcdefghijklmnop" "--key" "--bogus" \
                 "check apply" "talvez" "--http-port 0" "--minutes 0" "--minutes 121" "--wait 601" \
                 "--fetch ftp://x" "--fetch http://a;rm" "serve --role client" "--idle-timeout-s 86401" "--idle-timeout-s x"; do
            run $a >/dev/null; rc=$?
            [ $rc -eq 2 ] || fail "'$a' deveria sair com 2, saiu com $rc"
        done
        [ ! -s "$tmp/calls" ] || fail "opção inválida chegou a chamar algo: $(calls)"
        out=$(run --help)
        for w in check apply undo offer serve share-internet --fetch D-019; do
            printf '%s\n' "$out" | grep -q -- "$w" || fail "--help sem '$w'"
        done
        ;;
    link_no_cable)
        mkport enp9s0 0 -1
        out=$(run); rc=$?
        [ $rc -eq 1 ] || fail "sem sinal deveria sair com 1, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "FALTA  sem sinal no cabo em enp9s0" || fail "não acusou o cabo: $out"
        printf '%s\n' "$out" | grep -q "wlp1s0" && fail "tomou o Wi-Fi por porta de cabo: $out"
        mkport enp8s0 0 -1
        out=$(run); rc=$?
        [ $rc -eq 1 ] || fail "duas portas sem sinal deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "escolha uma com --iface" || fail "não pediu --iface: $out"
        echo 1 > "$sys/enp9s0/carrier"
        out=$(run)
        printf '%s\n' "$out" | grep -q "OK     enp9s0 (a única com cabo" || fail "não escolheu a porta com cabo: $out"
        ;;
    link_no_ip)
        mkport enp9s0 1 1000
        echo "169.254.10.20/16" > "$tmp/addr"
        echo "enp9s0:unmanaged" > "$tmp/nm"
        out=$(run --role server); rc=$?
        [ $rc -eq 1 ] || fail "sem IP na faixa deveria sair com 1, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "sudo ip addr add 192.168.50.1/24 dev enp9s0" || fail "sem o comando do ip: $out"
        printf '%s\n' "$out" | grep -q "desfazer: sudo ip addr del 192.168.50.1/24 dev enp9s0" || fail "sem o desfazer: $out"
        printf '%s\n' "$out" | grep -q "169.254.10.20" || fail "não mostrou o IP automático que a porta tem: $out"
        # Sem NetworkManager na porta, o apply não muda nada (D-019).
        out=$(run apply --yes --role server)
        calls | grep -q "connection add" && fail "apply sem NetworkManager criou conexão: $(calls)"
        echo "enp9s0:connecting (getting IP configuration)" > "$tmp/nm"
        out=$(run --net 10.9.8); rc=$?
        [ $rc -eq 1 ] || fail "cliente sem IP deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "ipv4.method manual ipv4.addresses 10.9.8.2/24" || fail "sem o nmcli com o IP do cliente: $out"
        printf '%s\n' "$out" | grep -q "desfazer: sudo nmcli connection delete roda-direto" || fail "sem o desfazer do nmcli: $out"
        out=$(run --share-internet)
        printf '%s\n' "$out" | grep -q "ipv4.method shared ipv4.addresses 192.168.50.2/24" || fail "sem o modo shared: $out"
        calls | grep -q "connection add" && fail "o check mudou o sistema: $(calls)"
        [ ! -e "$tmp/sudo-chamado" ] || fail "o script chamou sudo"
        ;;
    link_ready)
        mkport enp9s0 1 1000
        echo "192.168.50.2/24" > "$tmp/addr"
        : > "$tmp/listening"
        out=$(run); rc=$?
        [ $rc -eq 0 ] || fail "tudo pronto deveria sair com 0, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "make selftest REMOTE=192.168.50.1:7700" || fail "sem o próximo comando: $out"
        # No shared o IP do outro vem do DHCP: sem --peer, o único vizinho da faixa na porta é a outra ponta.
        printf '192.168.50.125 lladdr aa:bb:cc:dd:ee:ff REACHABLE\n192.168.50.1 FAILED\n10.0.0.9 lladdr 11:22:33:44:55:66 STALE\n' > "$tmp/neigh"
        out=$(run)
        printf '%s\n' "$out" | grep -q "Outra ponta (192.168.50.125, achada na tabela de vizinhos)" || fail "não achou o vizinho: $out"
        printf '%s\n' "$out" | grep -q "REMOTE=192.168.50.125:7700" || fail "REMOTE sem o vizinho: $out"
        rm "$tmp/neigh"
        out=$(run --peer 192.168.50.77 --port 7801)
        printf '%s\n' "$out" | grep -q "REMOTE=192.168.50.77:7801" || fail "--peer/--port ignorados: $out"
        rm "$tmp/listening"
        out=$(run); rc=$?
        [ $rc -eq 1 ] || fail "servidor sem escutar deveria sair com 1, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "nada escuta em 192.168.50.1:7700" || fail "não acusou o servidor parado: $out"
        echo "192.168.50.1/24" > "$tmp/addr"
        out=$(run --role server); rc=$?
        [ $rc -eq 0 ] || fail "servidor pronto deveria sair com 0: $out"
        printf '%s\n' "$out" | grep -q "link.sh serve" || fail "servidor sem o próximo passo: $out"
        chmod 644 "$tmp/k.key"
        out=$(run --role server)
        printf '%s\n' "$out" | grep -q "AVISO  existe, mas com permissão 644" || fail "não avisou da permissão: $out"
        rm "$tmp/k.key"
        out=$(run --role server); rc=$?
        [ $rc -eq 1 ] || fail "sem chave deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "make keygen" || fail "sem chave não disse o make keygen: $out"
        ;;
    link_apply)
        mkport enp9s0 1 1000
        echo "enp9s0:connecting (getting IP configuration)" > "$tmp/nm"
        echo "192.168.50.1/24" > "$tmp/up-addr"
        chmod 644 "$tmp/k.key"
        # Sem --yes e sem terminal: recusa e não muda nada.
        out=$(run apply --share-internet); rc=$?
        [ $rc -eq 1 ] || fail "apply sem --yes nem terminal deveria sair com 1: $out"
        calls | grep -q "connection add" && fail "apply sem --yes mudou o sistema: $(calls)"
        # Com --yes: cria a conexão certa (shared, autoconnect no), ativa, o IP chega, a chave vira 600.
        out=$(run apply --yes --share-internet --role server); rc=$?
        [ $rc -eq 0 ] || fail "apply --yes deveria sair com 0, saiu com $rc: $out"
        calls | grep -q "connection add type ethernet ifname enp9s0 con-name roda-direto autoconnect no ipv4.method shared ipv4.addresses 192.168.50.1/24" ||
            fail "conexão errada: $(calls)"
        calls | grep -q "connection up roda-direto" || fail "não ativou: $(calls)"
        [ "$(stat -c %a "$tmp/k.key")" = 600 ] || fail "não corrigiu a permissão da chave"
        [ ! -e "$tmp/sudo-chamado" ] || fail "o apply chamou sudo"
        # Cliente: o servidor ainda não roda no apply; é AVISO, não FALTA (sai 0).
        echo "192.168.50.2/24" > "$tmp/up-addr"; : > "$tmp/addr"
        out=$(run apply --yes); rc=$?
        [ $rc -eq 0 ] || fail "apply do cliente com o servidor ainda parado deveria sair com 0: $out"
        printf '%s\n' "$out" | grep -q "AVISO  nada escuta" || fail "não avisou do servidor parado: $out"
        # De novo, com a conexão já existindo: apaga a antiga antes de criar (não duplica).
        : > "$tmp/addr"; : > "$tmp/calls"
        run apply --yes >/dev/null
        calls | grep -q "connection delete roda-direto" || fail "não trocou a conexão existente: $(calls)"
        # NetworkManager recusa (polkit): FALTA com o comando com sudo, sem rodá-lo.
        : > "$tmp/addr"; : > "$tmp/conns"; : > "$tmp/nm-refuses"
        out=$(run apply --yes); rc=$?
        [ $rc -eq 1 ] || fail "NetworkManager recusando deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "sudo nmcli connection add" || fail "não imprimiu o comando: $out"
        [ ! -e "$tmp/sudo-chamado" ] || fail "chamou sudo quando o NetworkManager recusou"
        # undo apaga só a roda-direto; sem ela, não faz nada e sai 0.
        rm "$tmp/nm-refuses"; echo roda-direto > "$tmp/conns"; : > "$tmp/calls"
        run undo >/dev/null || fail "undo falhou"
        calls | grep -qx "nmcli connection delete roda-direto" || fail "undo não apagou: $(calls)"
        : > "$tmp/calls"
        run undo >/dev/null || fail "undo sem conexão deveria sair com 0"
        calls | grep -q "delete" && fail "undo apagou sem a conexão existir: $(calls)"
        # status só lê: com a conexão existindo, não apaga e diz que está LIGADA; down apaga e sai 0; repetir também sai 0.
        echo roda-direto > "$tmp/conns"; : > "$tmp/calls"
        out=$(run status); rc=$?
        [ $rc -eq 0 ] || fail "status deveria sair com 0: $out"
        printf '%s\n' "$out" | grep -q "LIGADO conexão roda-direto" || fail "status não mostrou a conexão: $out"
        calls | grep -q "delete" && fail "status apagou a conexão: $(calls)"
        out=$(run down); rc=$?
        [ $rc -eq 0 ] || fail "down deveria sair com 0: $out"
        calls | grep -qx "nmcli connection delete roda-direto" || fail "down não apagou a conexão: $(calls)"
        printf '%s\n' "$out" | grep -q "tudo desfeito" || fail "down sem o fecho: $out"
        # NetworkManager recusa o delete: down sai 1 e imprime o comando com sudo, sem rodá-lo.
        echo roda-direto > "$tmp/conns"; : > "$tmp/nm-refuses-delete"
        out=$(run down); rc=$?
        [ $rc -eq 1 ] || fail "down com o NetworkManager recusando deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "sudo nmcli connection delete roda-direto" || fail "down não imprimiu o comando: $out"
        [ ! -e "$tmp/sudo-chamado" ] || fail "down chamou sudo"
        rm -f "$tmp/nm-refuses-delete"
        ;;
    link_offer)
        # Sem IP na faixa: recusa (nunca serve no Wi-Fi).
        out=$(run offer --roda "$bin/roda"); rc=$?
        [ $rc -eq 1 ] || fail "offer sem IP do cabo deveria sair com 1: $out"
        calls | grep -q python3 && fail "serviu sem IP do cabo: $(calls)"
        echo "192.168.50.2/24" > "$tmp/addr"
        out=$(run offer --dry-run --roda "$bin/roda"); rc=$?
        [ $rc -eq 0 ] || fail "offer --dry-run deveria sair com 0: $out"
        printf '%s\n' "$out" | grep -q "wget -qO link.sh http://192.168.50.2:8000/link.sh" ||
            fail "sem o comando do outro lado: $out"
        calls | grep -q python3 && fail "--dry-run serviu: $(calls)"
        out=$(run offer --roda "$bin/roda" --http-port 8123 --minutes 1); rc=$?
        [ $rc -eq 0 ] || fail "offer deveria sair com 0: $out"
        calls | grep -q "python3 -m http.server 8123 --bind 192.168.50.2 --directory " || fail "não serviu só no IP do cabo: $(calls)"
        [ -f "$tmp/ssh.key.pub" ] || fail "offer não criou a chave SSH (D-020)"
        printf '%s\n' "$out" | grep -q "sh link.sh accept" || fail "sem a linha do accept: $out"
        ;;
    link_alvo)
        # D-040: a rotina do desktop ao vivo. sudo falso que anota e executa; DRM falso: card0 AMD e card1 NVIDIA, os dois em "auto".
        mkport enp9s0 1 1000
        echo "enp9s0:connected" > "$tmp/nm"; echo "192.168.50.1/24" > "$tmp/up-addr"; : > "$tmp/addr"
        printf '#!/bin/sh\necho "sudo $*" >> "%s/calls"\nexec env "$@"\n' "$tmp" > "$bin/sudo"; chmod +x "$bin/sudo"
        for c in card0:0x1002 card1:0x10de; do
            mkdir -p "$tmp/drm/${c%%:*}/device"; echo "${c##*:}" > "$tmp/drm/${c%%:*}/device/vendor"
            echo auto > "$tmp/drm/${c%%:*}/device/power_dpm_force_performance_level"
        done
        level() { cat "$tmp/drm/$1/device/power_dpm_force_performance_level"; }
        # Fora do ao vivo e sem --yes: recusa, diz o passo anterior e não chama sudo.
        echo "BOOT_IMAGE=/vmlinuz root=UUID=x" > "$tmp/cmdline"
        out=$(run alvo --check-only --wait 0 --roda "$bin/roda"); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "FALTA  isto não é uma sessão ao vivo.*antes: use --yes" || fail "fora do ao vivo ($rc): $out"
        calls | grep -q sudo && fail "fora do ao vivo chamou sudo: $(calls)"
        # Ao vivo, sem terminal e sem --yes: mostra os comandos, mas não aplica nada (nem IP, nem energia).
        echo "BOOT_IMAGE=/casper/vmlinuz boot=casper" > "$tmp/cmdline"
        out=$(run alvo --check-only --wait 0 --roda "$bin/roda"); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "FALTA  o IP fixo não foi aplicado" || fail "sem confirmação ($rc): $out"
        printf '%s\n' "$out" | grep -q "desfazer: sh link.sh alvo desfazer" || fail "sem o desfazer: $out"
        calls | grep -q "connection add" && fail "sem confirmação mudou a rede: $(calls)"
        [ "$(level card0)" = auto ] || fail "sem confirmação mudou a energia"
        # Com --yes: IP fixo com gateway e DNS na outra ponta, por sudo; AMD em high; a NVIDIA fica como estava; segue ao serve (--check-only).
        out=$(run alvo --yes --check-only --wait 0 --roda "$bin/roda"); rc=$?
        [ $rc -eq 0 ] || fail "alvo --yes deveria sair com 0, saiu com $rc: $out"
        calls | grep -q "sudo nmcli connection add type ethernet ifname enp9s0 con-name roda-direto autoconnect no ipv4.method manual ipv4.addresses 192.168.50.1/24 ipv4.gateway 192.168.50.2 ipv4.dns 192.168.50.2" ||
            fail "conexão errada: $(calls)"
        [ "$(level card0)" = high ] || fail "a AMD não foi para high"
        [ "$(level card1)" = auto ] || fail "mexeu numa placa que não é AMD"
        printf '%s\n' "$out" | grep -q "AVISO  só a AMD tem o caminho medido" || fail "não avisou que NVIDIA e Intel estão a conferir: $out"
        printf '%s\n' "$out" | grep -q "pronto (--check-only)" || fail "não seguiu para o serve: $out"
        # De novo, já configurado: não refaz o IP nem a energia.
        : > "$tmp/calls"; echo "192.168.50.1/24" > "$tmp/addr"
        out=$(run alvo --yes --check-only --wait 0 --roda "$bin/roda"); rc=$?
        [ $rc -eq 0 ] || fail "segunda rodada deveria sair com 0 ($rc): $out"
        calls | grep -q "connection add" && fail "refez o IP que já estava certo: $(calls)"
        printf '%s\n' "$out" | grep -q "já está em high" || fail "não viu que a energia já estava em high: $out"
        # Desfazer: a energia da AMD volta a auto, a conexão é apagada com sudo, o serve some.
        : > "$tmp/calls"; echo roda-direto > "$tmp/conns"
        out=$(run alvo desfazer --yes); rc=$?
        [ $rc -eq 0 ] && printf '%s\n' "$out" | grep -q "tudo desfeito" || fail "desfazer ($rc): $out"
        [ "$(level card0)" = auto ] || fail "desfazer não voltou a AMD para auto"
        calls | grep -q "sudo nmcli connection delete roda-direto" || fail "não apagou a conexão: $(calls)"
        # O nível de antes volta: a placa estava em profile_standard (não em auto); o desfazer a devolve a ele e apaga o estado.
        pl=$tmp/drm/card0/device/power_dpm_force_performance_level
        rm -f "$tmp/alvo-state"; echo profile_standard > "$pl"; : > "$tmp/calls"
        run alvo --yes --check-only --wait 0 --roda "$bin/roda" >/dev/null
        [ "$(level card0)" = high ] || fail "o alvo não pôs a AMD em high"
        grep -q "card0/device/power_dpm_force_performance_level profile_standard" "$tmp/alvo-state" || fail "não guardou o nível de antes: $(cat "$tmp/alvo-state" 2>/dev/null)"
        [ "$(stat -c %a "$tmp/alvo-state")" = 600 ] || fail "o arquivo de estado não é 600"
        # O primeiro vence: alguém muda o nível e o alvo roda de novo; o original não é sobrescrito nem duplicado.
        echo manual > "$pl"
        run alvo --yes --check-only --wait 0 --roda "$bin/roda" >/dev/null
        [ "$(wc -l < "$tmp/alvo-state")" -eq 1 ] || fail "o estado ganhou mais de uma linha: $(cat "$tmp/alvo-state")"
        out=$(run alvo desfazer --yes); rc=$?
        [ $rc -eq 0 ] && [ "$(level card0)" = profile_standard ] || fail "desfazer não devolveu o nível de antes ($rc, $(level card0)): $out"
        [ ! -e "$tmp/alvo-state" ] || fail "o estado não foi apagado depois de devolver"
        # Estado envenenado: nível fora da lista fechada e caminho alheio nunca viram comando; sem nível válido, volta a auto.
        echo high > "$pl"
        printf '%s evil;touch_x\n%s high\n' "$pl" "$tmp/fora.txt" > "$tmp/alvo-state"
        : > "$tmp/calls"
        run alvo desfazer --yes >/dev/null
        [ "$(level card0)" = auto ] || fail "nível inválido do estado foi aceito ($(level card0))"
        calls | grep -q "fora.txt\|evil" && fail "o estado envenenado chegou a um comando: $(calls)"
        [ ! -e "$tmp/fora.txt" ] || fail "escreveu num arquivo fora da lista das placas"
        # Estado que é um link simbólico não vale (o conteúdo alimenta um sudo tee): volta a auto.
        rm -f "$tmp/alvo-state"; printf '%s profile_peak\n' "$pl" > "$tmp/real-state"; ln -s "$tmp/real-state" "$tmp/alvo-state"; echo high > "$pl"
        run alvo desfazer --yes >/dev/null
        [ "$(level card0)" = auto ] || fail "um estado que é link simbólico foi usado ($(level card0))"
        rm -f "$tmp/alvo-state" "$tmp/real-state"
        # Já no nível guardado: o desfazer não escreve nada (nem chama sudo tee) e diz que já está.
        printf '%s profile_standard\n' "$pl" > "$tmp/alvo-state"; chmod 600 "$tmp/alvo-state"; echo profile_standard > "$pl"; : > "$tmp/calls"
        out=$(run alvo desfazer --yes)
        calls | grep -q "sudo tee" && fail "escreveu a energia numa placa que já estava no nível guardado: $(calls)"
        printf '%s\n' "$out" | grep -q "já está em profile_standard" || fail "não disse que a placa já estava no nível guardado: $out"
        # Estado de outro dono não vale (só dá para simular como root: o chown pede privilégio; sem ele, este trecho é pulado).
        if [ "$(id -u)" -eq 0 ]; then
            printf '%s profile_peak\n' "$pl" > "$tmp/alvo-state"; chown 65534 "$tmp/alvo-state"; echo high > "$pl"
            run alvo desfazer --yes >/dev/null
            [ "$(level card0)" = auto ] || fail "um estado de outro dono foi usado ($(level card0))"
        fi
        rm -f "$tmp/alvo-state"
        # "desfazer" sem "alvo" é uso errado.
        run desfazer >/dev/null; [ $? -eq 2 ] || fail "'desfazer' sem alvo deveria sair com 2"
        ;;
    link_accept)
        # O "site" do offer só com a chave pública e as somas; sudo falso que anota e executa.
        mkdir "$tmp/site" "$tmp/desk"
        echo "ssh-ed25519 AAAAteste roda-link" > "$tmp/site/roda-ssh.pub"
        (cd "$tmp/site" && sha256sum roda-ssh.pub > SHA256SUMS)
        printf '#!/bin/sh\necho "sudo $*" >> "%s/calls"\nexec env "$@"\n' "$tmp" > "$bin/sudo"
        printf '#!/bin/sh\necho "systemctl $*" >> "%s/calls"\n' "$tmp" > "$bin/systemctl"
        # sshd_config mínimo, como o do ao vivo; sshd falso: com o Include no topo, vale o roda-link.conf.
        echo "PasswordAuthentication yes" > "$tmp/sshd_config"
        cat > "$tmp/sshd-fake" <<FAKE
#!/bin/sh
if head -n1 "$tmp/sshd_config" | grep -q "^Include $tmp/sshd/"; then
    sed -n 's/^ListenAddress \\(.*\\)/listenaddress \\1:22/p; s/^PasswordAuthentication /passwordauthentication /p' "$tmp/sshd/roda-link.conf"
else
    printf 'listenaddress 0.0.0.0:22\\npasswordauthentication yes\\n'
fi
FAKE
        chmod +x "$tmp/sshd-fake"
        # O apt-get falso "instala" o sshd falso; numa máquina que já tem sshd (CI), ele vem antes, para o
        # sshd -T do script nunca pegar o de verdade.
        printf '#!/bin/sh\necho "apt-get $*" >> "%s/calls"\ncp "%s/sshd-fake" "%s/sshd"\n' "$tmp" "$tmp" "$bin" > "$bin/apt-get"
        command -v sshd >/dev/null 2>&1 || [ -x /usr/sbin/sshd ] && cp "$tmp/sshd-fake" "$bin/sshd"
        chmod +x "$bin"/*
        echo "192.168.50.125/24" > "$tmp/addr"
        echo "default via 192.168.50.2 dev enp9s0" > "$tmp/route"
        acc() { (cd "$tmp/desk" && RODA_LINK_SSHD_CONFIG=$tmp/sshd_config run accept --wait 0 "$@"); }
        # Fora de sessão ao vivo: recusa sem --yes, nada de sudo.
        echo "BOOT_IMAGE=/vmlinuz root=UUID=x" > "$tmp/cmdline"
        out=$(acc); rc=$?
        [ $rc -eq 1 ] || fail "accept fora do ao vivo deveria sair com 1: $out"
        calls | grep -q sudo && fail "accept fora do ao vivo chamou sudo: $(calls)"
        printf '%s\n' "$out" | grep -q "veja as linhas FALTA acima" || fail "o resumo não aponta as FALTA: $out"
        # Linha de boot sem casper, mas /cdrom montado: também é ao vivo (passa da checagem e pede a chave).
        echo "overlay / overlay rw 0 0" > "$tmp/mounts"; echo "/dev/sdb1 /cdrom iso9660 ro 0 0" >> "$tmp/mounts"
        acc >/dev/null; grep -q "GET\|roda-ssh" "$tmp/calls" 2>/dev/null
        out=$(acc)
        printf '%s\n' "$out" | grep -q "não é uma sessão ao vivo" && fail "com /cdrom montado não reconheceu o ao vivo: $out"
        : > "$tmp/mounts"; : > "$tmp/calls"; rm -f "$tmp/home/.ssh/authorized_keys" "$bin/sshd"
        echo "PasswordAuthentication yes" > "$tmp/sshd_config"
        command -v sshd >/dev/null 2>&1 || [ -x /usr/sbin/sshd ] && cp "$tmp/sshd-fake" "$bin/sshd"
        # Como o pendrive do Ubuntu atual dá boot: /casper/vmlinuz, sem boot=casper (já enganou o accept).
        echo "BOOT_IMAGE=/casper/vmlinuz --- quiet splash" > "$tmp/cmdline"
        # Soma errada: recusa antes de instalar.
        echo "0000000000000000000000000000000000000000000000000000000000000000  roda-ssh.pub" > "$tmp/site/SHA256SUMS.bom"
        mv "$tmp/site/SHA256SUMS" "$tmp/site/SHA256SUMS.ok"; mv "$tmp/site/SHA256SUMS.bom" "$tmp/site/SHA256SUMS"
        out=$(acc); rc=$?
        [ $rc -eq 1 ] || fail "accept com soma errada deveria sair com 1: $out"
        calls | grep -q sudo && fail "instalou com a soma errada: $(calls)"
        mv "$tmp/site/SHA256SUMS.ok" "$tmp/site/SHA256SUMS"
        out=$(acc); rc=$?
        [ $rc -eq 0 ] || fail "accept deveria sair com 0, saiu com $rc: $out"
        if ! command -v sshd >/dev/null 2>&1 && [ ! -x /usr/sbin/sshd ]; then   # máquina com sshd não instala
            calls | grep -q "apt-get install -y -qq openssh-server" || fail "não instalou o openssh-server: $(calls)"
        fi
        grep -qx "restrict ssh-ed25519 AAAAteste roda-link" "$tmp/home/.ssh/authorized_keys" || fail "authorized_keys sem restrict"
        [ "$(stat -c %a "$tmp/home/.ssh/authorized_keys")" = 600 ] || fail "authorized_keys não é 600"
        c=$tmp/sshd/roda-link.conf
        grep -qx "ListenAddress 192.168.50.125" "$c" || fail "sshd não ficou só no IP do cabo: $(cat "$c")"
        grep -qx "PasswordAuthentication no" "$c" || fail "sshd aceita senha: $(cat "$c")"
        calls | grep -q "systemctl restart ssh" || fail "não reiniciou o ssh: $(calls)"
        head -n1 "$tmp/sshd_config" | grep -qx "Include $tmp/sshd/\*.conf" || fail "não pôs o Include no topo: $(cat "$tmp/sshd_config")"
        printf '%s\n' "$out" | grep -q "conferido com sshd -T" || fail "não conferiu o efetivo: $out"
        # sshd que ignora o pedido (Include tirado de volta e sem poder pôr): desliga o SSH e sai 1.
        printf '#!/bin/sh\nprintf "listenaddress 0.0.0.0:22\\npasswordauthentication yes\\n"\n' > "$bin/sshd"; : > "$tmp/calls"
        out=$(acc); rc=$?
        [ $rc -eq 1 ] || fail "sshd fora do pedido deveria sair com 1: $out"
        calls | grep -q "systemctl stop ssh.socket ssh.service" || fail "não desligou o SSH: $(calls)"
        printf '%s\n' "$out" | grep -q "desliguei o SSH" || fail "não avisou: $out"
        # De novo: não duplica a chave.
        acc >/dev/null
        [ "$(grep -c roda-link "$tmp/home/.ssh/authorized_keys")" = 1 ] || fail "duplicou a chave em authorized_keys"
        ;;
    link_desk)
        mkport enp9s0 1 1000
        echo "192.168.50.2/24" > "$tmp/addr"; printf '192.168.50.125 lladdr aa:bb:cc:dd:ee:ff REACHABLE\n' > "$tmp/neigh"
        echo segredo > "$tmp/ssh.key"
        # desk: o comando chega como UM argumento ao ssh, a saída dele sai na saída padrão e o código dele é o do script.
        out=$(RODA_LINK_SYSFS=$sys RODA_LINK_SSH_KEY=$tmp/ssh.key HOME=$tmp/home PATH="$bin:$PATH" \
              sh "$root/tools/link.sh" --key "$tmp/k.key" desk -- 'echo desk-probe "com espaço"' 2>/dev/null </dev/null); rc=$?
        [ $rc -eq 7 ] || fail "desk deveria sair com o código do comando remoto (7), saiu com $rc: $out"
        [ "$out" = 'saida remota: echo desk-probe "com espaço"' ] || fail "desk: saída padrão diferente do que o remoto imprimiu: $out"
        calls | grep -q -- "ubuntu@192.168.50.125 echo desk-probe \"com espaço\"" || fail "desk: comando não chegou inteiro: $(calls)"
        # Pelo make (link-desk): o `$` e as aspas do CMD chegam ao desktop como foram digitados (o make não os expande).
        : > "$tmp/calls"
        RODA_LINK_SYSFS=$sys RODA_LINK_SSH_KEY=$tmp/ssh.key HOME=$tmp/home PATH="$bin:$PATH" \
            make -s -C "$root" link-desk CMD='echo desk-probe $X $(Y) "it'"'"'s"' >/dev/null 2>&1 </dev/null
        calls | grep -qF "ubuntu@192.168.50.125 echo desk-probe \$X \$(Y) \"it's\"" || fail "make link-desk mudou o CMD no caminho: $(calls)"
        # push: cada arquivo pela entrada do ssh, com o modo certo; arquivo que falta é FALTA e sai 1.
        printf 'conteudo\n' > "$tmp/um.txt"; printf '#!/bin/sh\n' > "$tmp/exe"; chmod +x "$tmp/exe"
        out=$(run push -- "$tmp/um.txt" "$tmp/exe"); rc=$?
        [ $rc -eq 0 ] || fail "push deveria sair com 0, saiu com $rc: $out"
        [ "$(cat "$tmp/pushed-um.txt")" = conteudo ] || fail "push não enviou o conteúdo: $out"
        calls | grep -q "cat > roda/um.txt && chmod 644 roda/um.txt" || fail "push: modo do arquivo comum: $(calls)"
        calls | grep -q "cat > roda/exe && chmod 755 roda/exe" || fail "push: modo do executável: $(calls)"
        out=$(run push -- "$tmp/nao-existe"); rc=$?
        [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "FALTA  .*nao-existe não existe" || fail "push de arquivo ausente deveria sair 1 com FALTA ($rc): $out"
        # Uso errado: sem comando, dois comandos, argumentos depois de -- em outro comando.
        for a in "desk" "desk --" "push --" "check -- x"; do
            run $a >/dev/null 2>&1; rc=$?
            [ $rc -eq 2 ] || fail "'$a' deveria sair com 2, saiu com $rc"
        done
        run desk -- a b >/dev/null 2>&1; [ $? -eq 2 ] || fail "desk com dois argumentos deveria sair com 2"
        ;;
    link_droptest)
        mkport enp9s0 1 1000
        echo "192.168.50.2/24" > "$tmp/addr"; cp "$tmp/addr" "$tmp/up-addr"
        printf '192.168.50.125 lladdr aa:bb:cc:dd:ee:ff REACHABLE\n' > "$tmp/neigh"
        echo roda-direto > "$tmp/conns"; : > "$tmp/listening"
        mkdir -p "$tmp/com espaço"; echo segredo > "$tmp/com espaço/ssh.key"; echo "ssh-ed25519 AAAAteste" > "$tmp/com espaço/ssh.key.pub"
        # roda falso: info lista uma GPU remota; o bench "perde o cabo" aos 5 s (o script pede para puxar aos 3 s),
        # sai com erro, e o cabo "volta" 2 s depois; selftest passa.
        cat > "$bin/roda" <<FAKE
#!/bin/sh
echo "roda \$*" >> "$tmp/calls"
case " \$* " in
    *" info "*) printf '  cpu:0      CPU\n             type=cpu (software)\n  remote:0   h/cpu:0 CPU\n             type=cpu (software)\n  remote:1   h/vulkan:0 RX\n             type=discrete_gpu vendor=0x1002\n' ;;
    *" bench "*) sleep 5; echo 0 > "$sys/enp9s0/carrier"; (sleep 2; echo 1 > "$sys/enp9s0/carrier") &
                 [ -e "$tmp/bench-ok" ] && exit 0; echo "roda: device_lost: recv: conexão caiu"; exit 1 ;;
esac
exit 0
FAKE
        chmod +x "$bin/roda"
        drop() { RODA_LINK_SYSFS=$sys RODA_LINK_SSH_KEY="$tmp/com espaço/ssh.key" PATH="$bin:$PATH" \
                 sh "$root/tools/link.sh" droptest --key "$tmp/k.key" --roda "$bin/roda" --hold 0 "$@" 2>&1 </dev/null; }
        # Vigia: o cabo cai no segundo 101 com 1 conexão aberta; o serve fica sem conexões no 110 (9 s depois).
        printf '100 1 1\n101 0 1\n102 0 1\n110 0 0\n111 1 0\n' > "$tmp/droplog"
        out=$(drop); rc=$?
        [ $rc -eq 0 ] || fail "droptest deveria sair com 0, saiu com $rc: $out"
        printf '%s\n' "$out" | grep -q "dispositivo do teste: remote:1" || fail "não escolheu a GPU remota: $out"
        printf '%s\n' "$out" | grep -q "PUXE O CABO" || fail "não mandou puxar o cabo: $out"
        printf '%s\n' "$out" | grep -q "OK     cliente desistiu em [0-9]* s, código 1: roda: device_lost" || fail "cliente: $out"
        printf '%s\n' "$out" | grep -q "OK     servidor soltou a conexão em 9 s" || fail "servidor: $out"
        printf '%s\n' "$out" | grep -q "continua de pé" || fail "serve: $out"
        printf '%s\n' "$out" | grep -q "sessão nova depois da queda: selftest de remote:1 passou" || fail "sessão nova: $out"
        calls | grep -q "bench --device remote:1 --repeat 500" || fail "bench errado: $(calls)"
        calls | grep -q "nmcli connection up roda-direto" || fail "não religou a roda-direto: $(calls)"
        grep -q 'sport = :7700' "$tmp/watch-sent.sh" || fail "o vigia enviado não olha a porta do serve: $(cat "$tmp/watch-sent.sh")"
        # O servidor nunca solta a conexão (binário sem keepalive): FALTA.
        printf '100 1 1\n101 0 1\n102 0 1\n150 0 1\n' > "$tmp/droplog"
        out=$(drop); rc=$?
        [ $rc -eq 1 ] || fail "conexão presa no servidor deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "NÃO soltou a conexão" || fail "não acusou a conexão presa: $out"
        # O servidor demora além do teto, e o serve morre: duas FALTA.
        printf '100 1 1\n101 0 1\n160 0 0\n' > "$tmp/droplog"; : > "$tmp/serve-dead"
        out=$(drop); rc=$?
        [ $rc -eq 1 ] || fail "servidor lento deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "servidor levou 59 s" || fail "não mediu o servidor lento: $out"
        printf '%s\n' "$out" | grep -q "morreu com a queda" || fail "não acusou o serve morto: $out"
        rm "$tmp/serve-dead"
        # O bench termina com sucesso (o cabo não saiu de verdade): FALTA.
        printf '100 1 1\n101 0 1\n110 0 0\n' > "$tmp/droplog"; : > "$tmp/bench-ok"
        out=$(drop); rc=$?
        [ $rc -eq 1 ] || fail "bench que não falha deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "terminou com sucesso apesar da queda" || fail "não acusou: $out"
        # Sem o serve no ar: nem começa.
        rm "$tmp/listening" "$tmp/bench-ok"; : > "$tmp/calls"
        out=$(drop); rc=$?
        [ $rc -eq 1 ] || fail "sem serve deveria sair com 1: $out"
        calls | grep -q " bench " && fail "rodou o bench sem o serve no ar"
        ;;
    link_guide)
        # Origem: cada passo que falta aparece como "AGORA", em ordem; tudo pronto sai 0; nada muda no sistema.
        out=$(run guide --roda "$tmp/nada"); rc=$?
        [ $rc -eq 1 ] || fail "sem binário deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "AGORA (passo 1):  make" || fail "sem o passo 1: $out"
        out=$(run guide --roda "$bin/roda" --key "$tmp/sem-chave.key"); rc=$?
        [ $rc -eq 1 ] || fail "sem chave deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "AGORA (passo 2):  make keygen" || fail "sem o passo 2: $out"
        mkport enp9s0 0 -1
        out=$(run guide --roda "$bin/roda"); rc=$?
        [ $rc -eq 1 ] || fail "sem cabo deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "AGORA (passo 3)" || fail "sem o passo 3: $out"
        echo 1 > "$sys/enp9s0/carrier"
        out=$(run guide --roda "$bin/roda"); rc=$?
        [ $rc -eq 1 ] || fail "sem IP deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "AGORA (passo 4):  make link-up" || fail "sem o passo 4: $out"
        echo "192.168.50.2/24" > "$tmp/addr"
        out=$(run guide --roda "$bin/roda"); rc=$?
        [ $rc -eq 0 ] || fail "origem pronta deveria sair com 0: $out"
        printf '%s\n' "$out" | grep -q "ORIGEM PRONTA" || fail "sem ORIGEM PRONTA: $out"
        printf '%s\n' "$out" | grep -q "make usb" || fail "sem o caminho do pendrive: $out"
        printf '%s\n' "$out" | grep -q "NÃO testado" || fail "o caminho por Wi-Fi/roteador não está marcado como não testado: $out"
        # Sessão ao vivo = lado do alvo; sem o binário aponta o pendrive.
        echo "boot=casper" > "$tmp/cmdline"
        out=$(run guide --roda "$tmp/nada"); rc=$?
        printf '%s\n' "$out" | grep -q "EMPRESTA a GPU" || fail "ao vivo deveria mostrar o lado do alvo: $out"
        printf '%s\n' "$out" | grep -q "roda-auto.sh" || fail "o alvo sem binário não aponta o pendrive: $out"
        [ ! -s "$tmp/calls" ] || fail "o guide chamou algo que muda o sistema: $(calls)"
        [ ! -e "$tmp/sudo-chamado" ] || fail "o guide chamou sudo"
        run guide --role server >/dev/null; [ $? -eq 0 ] || fail "guide --role server deveria sair 0"
        ;;
    link_usb_args)
        for a in "--bogus" "prepare" "list --to x" "list prepare" "--to" "prepare --to"; do
            sh "$root/tools/usb.sh" $a >/dev/null 2>&1; [ $? -eq 2 ] || fail "usb.sh $a deveria sair com 2"
        done
        sh "$root/tools/usb/roda-auto.sh" --bogus >/dev/null 2>&1; [ $? -eq 2 ] || fail "roda-auto.sh --bogus deveria sair com 2"
        sh "$root/tools/usb/roda-auto.sh" --wait 601 >/dev/null 2>&1; [ $? -eq 2 ] || fail "roda-auto.sh --wait 601 deveria sair com 2"
        ;;
    link_usb_list|link_usb_prepare|link_usb_auto)
        pen=$tmp/mnt/PEN; mkdir -p "$pen"
        cat > "$tmp/lsblk" <<LS
NAME="sda" KNAME="sda" TYPE="disk" RM="0" HOTPLUG="1" TRAN="usb" MODEL="SSD EXTERNO" SIZE="447G" LABEL="" FSTYPE="" MOUNTPOINT="" PKNAME=""
NAME="sda3" KNAME="sda3" TYPE="part" RM="0" HOTPLUG="1" TRAN="" MODEL="" SIZE="445G" LABEL="" FSTYPE="LVM2_member" MOUNTPOINT="" PKNAME="sda"
NAME="vg-root" KNAME="dm-0" TYPE="lvm" RM="0" HOTPLUG="0" TRAN="" MODEL="" SIZE="445G" LABEL="" FSTYPE="ext4" MOUNTPOINT="/" PKNAME="sda3"
NAME="nvme0n1" KNAME="nvme0n1" TYPE="disk" RM="0" HOTPLUG="0" TRAN="nvme" MODEL="NVME INTERNO" SIZE="476G" LABEL="" FSTYPE="" MOUNTPOINT="" PKNAME=""
NAME="nvme0n1p4" KNAME="nvme0n1p4" TYPE="part" RM="0" HOTPLUG="0" TRAN="nvme" MODEL="" SIZE="1G" LABEL="Recovery" FSTYPE="ntfs" MOUNTPOINT="$tmp/mnt/NVME" PKNAME="nvme0n1"
NAME="sdd" KNAME="sdd" TYPE="disk" RM="1" HOTPLUG="1" TRAN="usb" MODEL="USB DO SISTEMA" SIZE="29G" LABEL="" FSTYPE="" MOUNTPOINT="" PKNAME=""
NAME="sdd3" KNAME="sdd3" TYPE="part" RM="1" HOTPLUG="1" TRAN="" MODEL="" SIZE="28G" LABEL="" FSTYPE="LVM2_member" MOUNTPOINT="" PKNAME="sdd"
NAME="vg-sys" KNAME="dm-1" TYPE="lvm" RM="0" HOTPLUG="0" TRAN="" MODEL="" SIZE="28G" LABEL="" FSTYPE="ext4" MOUNTPOINT="/" PKNAME="sdd3"
NAME="sdb" KNAME="sdb" TYPE="disk" RM="1" HOTPLUG="1" TRAN="usb" MODEL="PENDRIVE" SIZE="14G" LABEL="" FSTYPE="" MOUNTPOINT="" PKNAME=""
NAME="sdb1" KNAME="sdb1" TYPE="part" RM="1" HOTPLUG="1" TRAN="" MODEL="" SIZE="6G" LABEL="Ubuntu 24.04" FSTYPE="iso9660" MOUNTPOINT="$tmp/mnt/ISO" PKNAME="sdb"
NAME="sdb2" KNAME="sdb2" TYPE="part" RM="1" HOTPLUG="1" TRAN="" MODEL="" SIZE="8G" LABEL="RODADADOS" FSTYPE="vfat" MOUNTPOINT="$pen" PKNAME="sdb"
LS
        printf '/dev/sdb2 %s vfat rw,nosuid,nodev 0 0\n/dev/sdb1 %s iso9660 ro 0 0\n/dev/nvme0n1p4 %s ntfs3 rw 0 0\n' "$pen" "$tmp/mnt/ISO" "$tmp/mnt/NVME" > "$tmp/umounts"
        mkdir -p "$tmp/mnt/NVME" "$tmp/mnt/ISO"
        urun() { RODA_LINK_SYSFS=$sys RODA_USB_LSBLK=$tmp/lsblk RODA_USB_MOUNTS=${MOUNTS_OVERRIDE:-$tmp/umounts} HOME=$tmp/home PATH="$bin:$PATH" \
                 sh "$root/tools/usb.sh" --key "$tmp/k.key" --roda "$bin/roda" "$@" 2>&1 </dev/null; }
        case $case_ in
        link_usb_list)
            out=$(urun list); rc=$?
            [ $rc -eq 0 ] || fail "list deveria sair com 0: $out"
            printf '%s\n' "$out" | grep -q "/dev/sdb  PENDRIVE" || fail "não listou o pendrive: $out"
            printf '%s\n' "$out" | grep -q "GRAVÁVEL: serve para o kit  -> make usb ARGS='prepare --to $pen'" || fail "não apontou a partição gravável: $out"
            printf '%s\n' "$out" | grep -q "distro ao vivo (somente leitura" || fail "não reconheceu a partição da distro: $out"
            # Os recusados ficam fora da lista de aceitos e vêm com o motivo. O sdd é removível mas tem o "/" DOIS níveis abaixo (LVM).
            acc=$(printf '%s\n' "$out" | sed '/^Recusados/,$d')
            for d in sda sdd nvme0n1; do printf '%s\n' "$acc" | grep -q "/dev/$d " && fail "$d aceito como pendrive: $out"; done
            printf '%s\n' "$out" | grep -q "/dev/sdd .*contém o sistema em uso (montado em /)" || fail "não seguiu a cadeia LVM do sdd: $out"
            printf '%s\n' "$out" | grep -q "/dev/sda .*não é removível" || fail "sem o motivo do sda: $out"
            printf '%s\n' "$out" | grep -q "/dev/nvme0n1 .*não é USB (nvme)" || fail "sem o motivo do nvme: $out"
            ;;
        link_usb_prepare)
            # Origem sem IP: recusa, e nada é criado no pendrive.
            out=$(urun prepare --to "$pen"); rc=$?
            [ $rc -eq 1 ] || fail "origem sem IP deveria recusar: $out"
            printf '%s\n' "$out" | grep -q "FALTA  a origem pronta: antes, make connect" || fail "sem o passo anterior da origem: $out"
            [ ! -e "$pen/roda-kit" ] || fail "gravou no pendrive com a origem sem IP"
            mkport enp9s0 1 1000; echo "192.168.50.2/24" > "$tmp/addr"
            # Destinos que NUNCA recebem: o disco do sistema, o interno, o ISO (somente leitura) e um caminho qualquer.
            for t in "$tmp/mnt/NVME" "$tmp/mnt/ISO" "$tmp/nao-e-pendrive"; do
                out=$(urun prepare --to "$t"); rc=$?
                [ $rc -eq 1 ] || fail "prepare --to $t deveria recusar: $out"
                printf '%s\n' "$out" | grep -q "RECUSADO" || fail "sem RECUSADO para $t: $out"
                [ ! -e "$t/roda-kit" ] || fail "gravou em $t"
            done
            # Partição gravável montada como somente leitura: recusa.
            sed 's/rw,nosuid,nodev/ro,nosuid,nodev/' "$tmp/umounts" > "$tmp/umounts-ro"
            out=$(MOUNTS_OVERRIDE=$tmp/umounts-ro urun prepare --to "$pen"); rc=$?
            [ $rc -eq 1 ] || fail "somente leitura deveria recusar: $out"
            [ ! -e "$pen/roda-kit" ] || fail "gravou numa montagem somente leitura"
            # Arquivo ausente (D-041): a origem está pronta e o pendrive é bom, mas falta algo que o kit leva. Cada caso diz o
            # arquivo e o passo anterior, e nada é gravado. Árvore de projeto incompleta: só os arquivos de que o caso precisa.
            mkkit() { rm -rf "$tmp/kit"; mkdir -p "$tmp/kit/tools/usb"; cp "$root/tools/usb.sh" "$tmp/kit/tools/"
                      for f in "$@"; do cp "$root/tools/$f" "$tmp/kit/tools/$f"; done; }
            ukit() { RODA_LINK_SYSFS=$sys RODA_USB_LSBLK=$tmp/lsblk RODA_USB_MOUNTS=$tmp/umounts HOME=$tmp/home PATH="$bin:$PATH" \
                     sh "$tmp/kit/tools/usb.sh" --key "$tmp/k.key" --roda "$bin/roda" "$@" 2>&1 </dev/null; }
            mkkit link.sh                                  # falta tools/usb/roda-auto.sh
            out=$(ukit prepare --to "$pen"); rc=$?
            [ $rc -eq 1 ] || fail "sem roda-auto.sh deveria recusar ($rc): $out"
            printf '%s\n' "$out" | grep -q "FALTA  o arquivo .*/usb/roda-auto.sh: antes, git checkout -- usb/roda-auto.sh (" || fail "sem roda-auto.sh sem a frase-padrão: $out"
            [ ! -e "$pen/roda-kit" ] || fail "gravou no pendrive sem o roda-auto.sh"
            mkkit usb/roda-auto.sh                         # falta tools/link.sh (é ele que confere a origem)
            out=$(ukit prepare --to "$pen"); rc=$?
            [ $rc -eq 1 ] || fail "sem link.sh deveria recusar ($rc): $out"
            printf '%s\n' "$out" | grep -q "FALTA  o arquivo .*/link.sh: antes, git checkout -- link.sh (" || fail "sem link.sh sem a frase-padrão (a mensagem culpou a origem?): $out"
            [ ! -e "$pen/roda-kit" ] || fail "gravou no pendrive sem o link.sh"
            # Binário e chave ausentes: quem confere é o guia da origem (o link.sh guide), que já diz o passo anterior.
            out=$(urun prepare --to "$pen" --roda "$tmp/nao-existe/roda"); rc=$?
            [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "FALTA  a origem pronta: antes, make connect" || fail "sem o binário deveria recusar com o passo anterior ($rc): $out"
            out=$(urun prepare --to "$pen" --key "$tmp/nao-existe.key"); rc=$?
            [ $rc -eq 1 ] && printf '%s\n' "$out" | grep -q "FALTA  a origem pronta: antes, make connect" || fail "sem a chave deveria recusar com o passo anterior ($rc): $out"
            [ ! -e "$pen/roda-kit" ] || fail "gravou no pendrive sem o binário ou a chave"
            # Pronto: grava o kit inteiro, com somas que conferem.
            out=$(urun prepare --to "$pen"); rc=$?
            [ $rc -eq 0 ] || fail "prepare deveria sair com 0: $out"
            for f in roda roda.key link.sh roda-auto.sh kit.env SHA256SUMS LEIA-ME.txt; do [ -f "$pen/roda-kit/$f" ] || fail "kit sem $f: $out"; done
            grep -qx "origin_ip=192.168.50.2" "$pen/roda-kit/kit.env" || fail "kit.env sem o IP da origem: $(cat "$pen/roda-kit/kit.env")"
            (cd "$pen/roda-kit" && sha256sum -c SHA256SUMS >/dev/null 2>&1) || fail "as somas do kit não conferem"
            grep -q "sh $pen/roda-kit/roda-auto.sh" "$pen/roda-kit/LEIA-ME.txt" || fail "LEIA-ME sem a linha do alvo"
            printf '%s\n' "$out" | grep -q "roda-auto.sh" || fail "sem a linha do alvo na saída: $out"
            [ ! -e "$tmp/sudo-chamado" ] || fail "o prepare chamou sudo"
            calls | grep -q "nmcli\|mkfs\|parted\|dd " && fail "o prepare mexeu em rede ou disco: $(calls)"
            ;;
        link_usb_auto)
            out=$(urun prepare --to "$pen"); rc=$?
            [ $rc -eq 0 ] && fail "sem IP na origem o prepare deveria recusar"
            mkport enp9s0 1 1000; echo "192.168.50.2/24" > "$tmp/addr"
            urun prepare --to "$pen" >/dev/null || fail "prepare falhou"
            auto=$pen/roda-kit/roda-auto.sh
            printf '#!/bin/sh\n[ -e "%s/ping-fails" ] && exit 1\nexit 0\n' "$tmp" > "$bin/ping"; chmod +x "$bin/ping"
            : > "$tmp/mounts"; : > "$tmp/cmdline"
            arun() { RODA_AUTO_CMDLINE=$tmp/cmdline RODA_AUTO_MOUNTS=$tmp/mounts TMPDIR=$tmp/work HOME=$tmp/home PATH="$bin:$PATH" \
                     sh "$auto" --wait 0 "$@" 2>&1 </dev/null; }
            mkdir -p "$tmp/work"
            # 1) Fora de sessão ao vivo: para antes de copiar qualquer coisa.
            out=$(arun); rc=$?
            [ $rc -eq 1 ] || fail "fora do ao vivo deveria parar: $out"
            printf '%s\n' "$out" | grep -q "PAROU: isto não parece uma sessão ao vivo" || fail "sem o motivo: $out"
            [ ! -d "$tmp/work/roda-kit" ] || fail "copiou o kit antes de conferir a sessão"
            echo "boot=casper" > "$tmp/cmdline"
            # 2) Soma errada (pendrive adulterado): para na etapa 3, sem rodar o roda.
            : > "$tmp/calls"; echo adulterado >> "$pen/roda-kit/link.sh"
            out=$(arun); rc=$?
            [ $rc -eq 1 ] || fail "soma errada deveria parar: $out"
            printf '%s\n' "$out" | grep -q "PAROU: as somas não conferem" || fail "sem o motivo das somas: $out"
            calls | grep -q "^roda " && fail "rodou o roda com as somas erradas: $(calls)"
            urun prepare --to "$pen" >/dev/null || fail "prepare de novo falhou"
            # 3) Sem IP do cabo: para sem escutar.
            : > "$tmp/addr"
            out=$(arun); rc=$?
            [ $rc -eq 1 ] || fail "sem IP deveria parar: $out"
            printf '%s\n' "$out" | grep -q "PAROU: sem IP 192.168.50.x" || fail "sem o motivo do IP: $out"
            printf '%s\n' "$out" | grep -q "make connect\|passo 4" || fail "não mandou voltar à origem: $out"
            # 4) A origem não responde: para ANTES do info, do selftest e do serve.
            echo "192.168.50.1/24" > "$tmp/addr"; : > "$tmp/ping-fails"; : > "$tmp/calls"
            out=$(arun); rc=$?
            [ $rc -eq 1 ] || fail "origem muda deveria parar: $out"
            printf '%s\n' "$out" | grep -q "PAROU: a origem 192.168.50.2 não responde" || fail "sem o motivo da origem: $out"
            calls | grep -q "^roda " && fail "rodou o roda com a origem fora do ar: $(calls)"
            # 5) Tudo certo: info, selftest e só então serve no IP do cabo.
            rm "$tmp/ping-fails"; : > "$tmp/calls"
            out=$(arun); rc=$?
            [ $rc -eq 0 ] || fail "tudo pronto deveria sair com 0: $out"
            calls | sed -n '1p' | grep -q "^roda info" || fail "a primeira chamada não foi info: $(calls)"
            calls | sed -n '2p' | grep -q "^roda selftest" || fail "a segunda chamada não foi selftest: $(calls)"
            calls | sed -n '3p' | grep -q "^roda serve --listen 192.168.50.1:7700 --key-file $tmp/work/roda-kit/roda.key" || fail "o serve não foi o esperado: $(calls)"
            [ ! -e "$tmp/sudo-chamado" ] || fail "o roda-auto chamou sudo"
            ;;
        esac
        ;;
    link_remote)
        mkport enp9s0 1 1000
        echo "192.168.50.2/24" > "$tmp/addr"
        printf '192.168.50.125 lladdr aa:bb:cc:dd:ee:ff REACHABLE\n' > "$tmp/neigh"
        # Sem a chave SSH: manda rodar o offer.
        out=$(run remote --roda "$bin/roda"); rc=$?
        [ $rc -eq 1 ] || fail "remote sem chave SSH deveria sair com 1: $out"
        # Caminho com espaço, como o do projeto ("Área de trabalho"): a chave não pode se partir.
        mkdir -p "$tmp/com espaço"; echo segredo > "$tmp/com espaço/ssh.key"; echo "ssh-ed25519 AAAAteste" > "$tmp/com espaço/ssh.key.pub"
        run() { RODA_LINK_SYSFS=$sys RODA_LINK_SSH_KEY="$tmp/com espaço/ssh.key" PATH="$bin:$PATH" \
                sh "$root/tools/link.sh" --key "$tmp/k.key" "$@" 2>&1 </dev/null; }
        # O desktop ainda não aceitou: imprime a linha do accept, não envia nada.
        : > "$tmp/ssh-refuses"
        out=$(run remote --roda "$bin/roda"); rc=$?
        [ $rc -eq 1 ] || fail "remote sem accept deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "sh link.sh accept" || fail "não disse a linha do accept: $out"
        [ ! -e "$tmp/sent.tar" ] || fail "enviou sem o SSH aceitar"
        rm "$tmp/ssh-refuses"; : > "$tmp/calls"
        out=$(run remote --roda "$bin/roda"); rc=$?
        [ $rc -eq 0 ] || fail "remote deveria sair com 0, saiu com $rc: $out"
        calls | grep -q "ssh -i $tmp/com espaço/ssh.key -o IdentitiesOnly=yes -o BatchMode=yes" || fail "ssh sem a chave própria: $(calls)"
        calls | grep -q "ubuntu@192.168.50.125" || fail "ssh no endereço errado: $(calls)"
        [ "$(tar tf "$tmp/sent.tar" | sort | tr '\n' ' ')" = "link.sh roda roda.key " ] || fail "pacote errado: $(tar tf "$tmp/sent.tar")"
        # Ordem: envia, para o serve antigo (sem se matar: [r]oda), inicia o novo.
        calls | grep -q 'pkill -f "\[r\]oda serve"' || fail "não parou o serve antigo com o padrão seguro: $(calls)"
        [ "$(calls | grep -n 'tar -C roda' | cut -d: -f1)" -lt "$(calls | grep -n nohup | cut -d: -f1)" ] || fail "iniciou antes de enviar"
        printf '%s\n' "$out" | grep -q "make info     REMOTE=192.168.50.125:7700" || fail "sem o próximo passo: $out"
        # O serve remoto vai para o fundo sozinho e sem a saída da sessão (com "&& nohup ... &" o ssh travava).
        calls | grep -q 'cd roda || exit 1; nohup sh link.sh serve --port 7700 --net 192.168.50 --idle-timeout-s 0 > serve.log 2>&1 < /dev/null &$' ||
            fail "o serve remoto prenderia a sessão SSH: $(calls)"
        : > "$tmp/calls"
        run halt >/dev/null || fail "halt falhou"
        calls | grep -q 'pkill -f "\[r\]oda serve"' || fail "halt não parou: $(calls)"
        ;;
    link_serve)
        # O "site" do offer: roda, chave, link.sh e as somas.
        mkdir "$tmp/site" "$tmp/desk"
        cp "$bin/roda" "$tmp/site/roda"; cp "$tmp/k.key" "$tmp/site/roda.key"; cp "$root/tools/link.sh" "$tmp/site/link.sh"
        chmod 644 "$tmp/site/roda.key"   # como chega pelo HTTP: o serve tem de pôr em 600
        (cd "$tmp/site" && sha256sum roda roda.key link.sh > SHA256SUMS)
        echo "192.168.50.37/24" > "$tmp/addr"
        srv() { (cd "$tmp/desk" && RODA_LINK_SYSFS=$sys PATH="$bin:$PATH" sh "$root/tools/link.sh" serve --wait 0 "$@" 2>&1 </dev/null); }
        out=$(srv --fetch http://192.168.50.2:8000); rc=$?
        [ $rc -eq 0 ] || fail "serve deveria sair com 0 (o serve falso sai 0), saiu com $rc: $out"
        [ "$(stat -c %a "$tmp/desk/roda.key")" = 600 ] || fail "a chave baixada não ficou 600"
        [ -x "$tmp/desk/roda" ] || fail "o binário baixado não ficou executável"
        # Ordem: info, selftest e só então serve, no IP do cabo.
        [ "$(calls | sed -n 's/^roda \([a-z]*\).*/\1/p' | tr '\n' ' ')" = "info selftest serve " ] || fail "ordem errada: $(calls)"
        calls | grep -q "roda serve --listen 192.168.50.37:7700 --key-file roda.key --idle-timeout-s 0$" || fail "serve com endereço ou prazo errado: $(calls)"
        : > "$tmp/calls"
        srv --roda ./roda --idle-timeout-s 900 >/dev/null
        calls | grep -q -- "--idle-timeout-s 900$" || fail "--idle-timeout-s não chegou ao roda serve: $(calls)"
        # selftest falhando: nada de serve.
        : > "$tmp/calls"; : > "$tmp/selftest-fails"
        # Daqui em diante sem --fetch: o binário é o falso já baixado (senão cairia no build/roda de verdade).
        out=$(srv --roda ./roda); rc=$?
        [ $rc -eq 1 ] || fail "selftest falhando deveria sair com 1: $out"
        calls | grep -q "roda serve" && fail "emprestou um dispositivo que falhou no selftest: $(calls)"
        rm "$tmp/selftest-fails"; : > "$tmp/calls"
        srv --roda ./roda --check-only >/dev/null || fail "--check-only falhou"
        calls | grep -q "roda serve" && fail "--check-only chamou serve"
        # Arquivo corrompido no caminho: as somas pegam, nada roda.
        echo lixo >> "$tmp/site/roda"; rm -f "$tmp/desk/roda"; : > "$tmp/calls"
        out=$(srv --fetch http://192.168.50.2:8000); rc=$?
        [ $rc -eq 1 ] || fail "somas erradas deveria sair com 1: $out"
        printf '%s\n' "$out" | grep -q "as somas não conferem" || fail "não acusou as somas: $out"
        [ ! -s "$tmp/calls" ] || fail "rodou o binário corrompido: $(calls)"
        # Sem --fetch e sem binário em lugar nenhum: baixa do gateway da faixa (o notebook no shared).
        mkdir "$tmp/solo"; cp "$root/tools/link.sh" "$tmp/solo/link.sh"
        echo lixo > /dev/null; (cd "$tmp/site" && cp "$bin/roda" roda && sha256sum roda roda.key link.sh > SHA256SUMS)
        echo "default via 192.168.50.2 dev enp9s0 proto dhcp" > "$tmp/route"; : > "$tmp/calls"
        out=$(cd "$tmp/solo" && RODA_LINK_SYSFS=$sys PATH="$bin:$PATH" sh ./link.sh serve --wait 0 2>&1 </dev/null); rc=$?
        [ $rc -eq 0 ] || fail "serve pelo gateway deveria sair com 0: $out"
        printf '%s\n' "$out" | grep -q "baixando de http://192.168.50.2:8000" || fail "não baixou do gateway: $out"
        calls | grep -q "roda serve --listen 192.168.50.37:7700" || fail "não serviu depois de baixar: $(calls)"
        # Sem IP na faixa: espera --wait e desiste sem rodar nada.
        : > "$tmp/addr"; cp "$bin/roda" "$tmp/desk/roda"; : > "$tmp/calls"
        out=$(srv --roda ./roda); rc=$?
        [ $rc -eq 1 ] || fail "sem IP deveria sair com 1: $out"
        [ ! -s "$tmp/calls" ] || fail "rodou algo sem IP do cabo: $(calls)"
        ;;
    esac
    ;;
vk_validate)
    # As pastas de camadas "do sistema" são trocadas (RODA_VK_SYSTEM_LAYER_DIRS): o resultado não depende de a máquina ter as
    # camadas instaladas. Antes, onde elas não estavam o caso saía com 77 e pulava o resto; onde estavam, não via a ausência.
    sem=$tmp/sem-camadas; mkdir -p "$sem"                                        # pasta de sistema SEM as camadas
    com=$tmp/com-camadas; mkdir -p "$com"; : > "$com/VkLayer_khronos_validation.json"  # pasta de sistema COM as camadas
    vk() { RODA_VK_SYSTEM_LAYER_DIRS=$com sh "$root/tools/vk-validate.sh" "$@"; }
    # Sem as camadas: sai com 1, com a frase-padrão (o quê, passo anterior, porquê), antes de rodar o teste.
    printf '#!/bin/sh\necho "rodou" >> "%s/rodou"\nexit 0\n' "$tmp" > "$tmp/conf"; chmod +x "$tmp/conf"
    out=$(RODA_VK_SYSTEM_LAYER_DIRS=$sem sh "$root/tools/vk-validate.sh" "$tmp/conf" 2>&1); rc=$?
    [ $rc -eq 1 ] || fail "sem as validation layers deveria sair com 1, saiu com $rc: $out"
    printf '%s\n' "$out" | grep -q "FALTA  validation layers do Vulkan: antes, sudo apt install vulkan-validationlayers (" || fail "sem a frase-padrão: $out"
    [ ! -e "$tmp/rodou" ] || fail "rodou o teste sem as camadas (um 'ok' sem validar)"
    # Camadas extraídas fora do sistema (RODA_VK_LAYER_ROOT): usadas, com o aviso, se o json E a biblioteca existem.
    root_l="$tmp/layers"; mkdir -p "$root_l/usr/share/vulkan/explicit_layer.d" "$root_l/usr/lib/x86_64-linux-gnu"
    printf '#!/bin/sh\necho "layers=$VK_LAYER_PATH ld=$LD_LIBRARY_PATH"\necho "conformance vulkan: ok"\nexit 0\n' > "$tmp/conf0"; chmod +x "$tmp/conf0"
    : > "$root_l/usr/share/vulkan/explicit_layer.d/VkLayer_khronos_validation.json"
    RODA_VK_SYSTEM_LAYER_DIRS=$sem RODA_VK_LAYER_ROOT="$root_l" sh "$root/tools/vk-validate.sh" "$tmp/conf0" >/dev/null 2>&1; [ $? -eq 1 ] ||
        fail "raiz de camadas sem a biblioteca deveria sair com 1"
    : > "$root_l/usr/lib/x86_64-linux-gnu/libVkLayer_khronos_validation.so"
    out=$(RODA_VK_SYSTEM_LAYER_DIRS=$sem RODA_VK_LAYER_ROOT="$root_l" sh "$root/tools/vk-validate.sh" "$tmp/conf0" 2>&1); rc=$?
    [ $rc -eq 0 ] || fail "raiz de camadas completa deveria sair com 0, saiu com $rc: $out"
    printf '%s\n' "$out" | grep -q "usando as camadas extraídas" || fail "não avisou que usou a raiz: $out"
    printf '%s\n' "$out" | grep -q "layers=$root_l/usr/share/vulkan/explicit_layer.d ld=$root_l/usr/lib/x86_64-linux-gnu" ||
        fail "não passou VK_LAYER_PATH e LD_LIBRARY_PATH ao teste: $out"
    # test_conformance falso que diz "pulado" (77): o script tem de sair com 77, não com 0.
    printf '#!/bin/sh\necho "conformance vulkan: nenhum dispositivo; pulado"\nexit 77\n' > "$tmp/conf"; chmod +x "$tmp/conf"
    out=$(vk "$tmp/conf" 2>&1); rc=$?
    [ $rc -eq 77 ] || fail "teste pulado deveria fazer o script sair com 77, saiu com $rc: $out"
    printf '%s\n' "$out" | grep -q "nada foi validado" || fail "não disse que nada foi validado: $out"
    # Teste que passa: 0. Teste que passa mas com VUID na saída: 1. Teste que falha: o código dele.
    printf '#!/bin/sh\necho "conformance vulkan: ok"\nexit 0\n' > "$tmp/conf"
    vk "$tmp/conf" >/dev/null 2>&1 || fail "teste ok deveria sair com 0"
    printf '#!/bin/sh\necho "VUID-vkCmdDispatch-None-02699"\nexit 0\n' > "$tmp/conf"
    vk "$tmp/conf" >/dev/null 2>&1; [ $? -eq 1 ] || fail "VUID na saída deveria sair com 1"
    printf '#!/bin/sh\nexit 3\n' > "$tmp/conf"
    vk "$tmp/conf" >/dev/null 2>&1; [ $? -eq 3 ] || fail "falha do teste deveria repassar o código"
    vk >/dev/null 2>&1; [ $? -eq 2 ] || fail "sem argumento deveria sair com 2"
    ;;
*) fail "caso desconhecido: $case_" ;;
esac
echo "tools $case_: ok"
