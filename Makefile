# RODA — atalhos para os comandos do dia a dia. Quem compila de verdade é o CMake;
# este Makefile só guarda os comandos que você digitaria (equivalentes manuais em
# docs/FERRAMENTAS.md).
#
#   make            configura e compila (Release)
#   make help       lista todos os alvos, por seção, com as variáveis de cada um
#
# Opções de script depois do alvo (make info --json): o GNU make recusa "--x" antes de
# ler este arquivo. Use `make info ARGS=--json`, `make info -- --json` ou tools/mk
# (tools/mk info --json), que põe o "--" sozinho.

BUILD_DIR   ?= build
CHECK_DIR   ?= build-check
BUILD_TYPE  ?= Release
CMAKE       ?= cmake
CTEST       ?= ctest
# O glslang fixado por `make glslang ARGS=setup` (D-058) vence o do sistema: o SPIR-V embutido sai sempre da mesma versão.
GLSLANG_PINNED ?= .tools/glslang/glslangValidator
GLSLANG     ?= $(or $(wildcard $(GLSLANG_PINNED)),$(shell command -v glslangValidator 2>/dev/null),$(shell command -v glslang 2>/dev/null),glslangValidator)
JOBS        ?= $(shell nproc 2>/dev/null || echo 4)
# Filtro do `make test` (regex do ctest -R), ex.: TEST='conformance|cli'.
TEST        ?=
# Opções repassadas ao programa (roda info/selftest, tools/inventory.sh).
ARGS        ?=
# Dispositivo e tamanho do `make selftest` (vazio = todos / padrão do roda).
DEVICE      ?=
ELEMENTS    ?=
# Pedaços e pesos do `make split` (vazio = um pedaço por dispositivo, pesos iguais).
PARTS       ?=
WEIGHTS     ?=
# Duração do `make stability`, em segundos (vazio = 60). Não se chama SECONDS: o make já usa esse nome.
SECONDS_RUN ?=
# Rodadas medidas e descartadas do `make bench` (vazio = padrão do roda: 20 e 3).
REPEAT      ?=
WARMUP      ?=
# Tarefas do `make spread` (vazio = 32) e passadas do saxpy por tarefa (vazio = 1).
TASKS       ?=
ITERS       ?=
# Política da fila compartilhada do `make spread`: pull (padrão) ou cost.
POLICY      ?=
# Operação de cada tarefa do `make spread` (saxpy ou gemm) e dimensão das matrizes do gemm.
KERNEL      ?=
DIM         ?=
# `make plan` (D-042): estágios separados por espaço, banda do enlace em MiB/s e MEASURE=1 para medir cada dispositivo e o enlace.
STAGES      ?=
LINK_MIB_S  ?=
MEASURE     ?=
# Rede (Fase 4): servidor a usar nos comandos de uso, arquivo da chave e endereço do `make serve`.
REMOTE      ?=
KEY         ?= roda.key
# Prazo de cada pedido ao REMOTE, em ms (vazio = 30000 do roda).
REMOTE_TIMEOUT_MS ?=
# Segundos tentando reconectar ao REMOTE depois de uma queda (vazio = 0 = nunca reconecta; o cabo corta, o Wi-Fi pode esperar; D-022).
REMOTE_RECONNECT_S ?=
LISTEN      ?= 127.0.0.1:7700
# Segundos sem pedido até o `make serve` fechar uma conexão (vazio = 600 do roda; 0 = nunca).
IDLE_TIMEOUT_S ?=
# `make serve`: pasta onde clientes autenticados podem gravar arquivos de modelo (vazio = não aceita) e o maior arquivo, em GiB (D-044).
MODEL_DIR ?=
MAX_MODEL_GIB ?=
MODEL_QUOTA_GIB ?=
MODELS ?=
DRY_RUN ?=
FORCE ?=
LOCAL_MIB ?=
NO_RESUME ?=
# `make layers`: larguras do MLP (W0,W1,...,Wn), linhas do lote e o limite de memória por dispositivo da demonstração, em MiB (D-023, modo 3).
WIDTHS ?=
ROWS ?=
MICRO_ROWS ?=
DEVICE_MIB ?=
# `make model-put`: arquivo local a enviar ao REMOTE e o nome lá (vazio = o nome do arquivo).
FILE ?=
NAME ?=
# Conferência do cabo direto (`make link`): papel desta máquina (server ou client; vazio = client),
# porta de cabo (vazio = detectada) e IP da outra ponta (vazio = 192.168.50.1 / .2 pelo papel).
ROLE        ?=
IFACE       ?=
PEER        ?=
# Rodadas do bench dentro do `make report` (vazio = 10).
BENCH_REPEAT ?=
# Nome da máquina no arquivo do `make inventory` e do `make report` (ex.: desktop-rx5700).
LABEL       ?=
# Python da ponte de ML (`make ml-demo`): o do ambiente do projeto (.venv), se existir, senão o do sistema.
PYTHON      ?= $(if $(wildcard .venv/bin/python),.venv/bin/python,python3)
# Pasta de instalação do `make install` (a API em C, a libroda.so e o programa roda).
PREFIX      ?= $(HOME)/.local
# CMake extra (ex.: CMAKE_ARGS=-DRODA_WITH_VULKAN=OFF).
CMAKE_ARGS  ?=

ifneq (,$(filter . ./ .. ../ /,$(strip $(BUILD_DIR))))
$(error BUILD_DIR='$(BUILD_DIR)' é a raiz (ou fora) do projeto; use uma pasta própria, como build/)
endif

# Palavras depois de um destes alvos (tools/mk info --json -> make info -- --json) viram ARGS.
POS_GOALS := info selftest bench spread split stability serve report inventory reverse experiment link link-up link-offer link-remote link-halt link-down link-status ml-demo llm sd gui docs
ifneq ($(filter $(POS_GOALS),$(firstword $(MAKECMDGOALS))),)
POS_ARGS := $(wordlist 2,99,$(MAKECMDGOALS))
ifneq ($(POS_ARGS),)
ifeq ($(origin ARGS),file)
ARGS := $(POS_ARGS)
endif
# As palavras viram metas vazias e silenciosas. .PHONY: se uma for um arquivo que existe
# (--key-file roda.key), o make imprimiria "is up to date" e estragaria um --json redirecionado.
$(eval .PHONY: $(subst :,\:,$(POS_ARGS)))
$(eval $(subst :,\:,$(POS_ARGS)):;@:)
endif
endif
shq = $(foreach w,$(1),'$(w)')
# D-041: receita que chama um programa direto confere antes que ele existe e diz o passo anterior, no formato de todo o projeto
# (`FALTA <o quê>: antes, <comando> (<por quê>)`), em vez do "No such file" cru do shell. Uso: @$(call need,programa,comando anterior,por quê).
# Sem vírgula dentro dos argumentos (o make as tomaria por separador).
need = command -v $(1) >/dev/null 2>&1 || { echo "FALTA  $(1): antes, $(2) ($(3))" >&2; exit 1; }

EXE := $(BUILD_DIR)/roda
# Com REMOTE=host:porta, info/selftest/bench/spread também usam os dispositivos daquele `roda serve`.
REMOTE_ARGS = $(if $(REMOTE),--remote '$(REMOTE)' --key-file '$(KEY)' $(if $(REMOTE_TIMEOUT_MS),--remote-timeout-ms '$(REMOTE_TIMEOUT_MS)') $(if $(REMOTE_RECONNECT_S),--reconnect-s '$(REMOTE_RECONNECT_S)'))

.DEFAULT_GOAL := build
.PHONY: apply layers model-put plan help build configure debug clean shaders info selftest bench spread split stability serve keygen link link-up link-offer link-remote link-halt link-desk link-push link-down link-status connect usb ci ml-demo ml-test llm sd gui glslang modes matmul wheel install preflight win-package bundle resumo report inventory reverse experiment sanitize-help docs docs-pdf test test-help check vk-validate quiet-build tsan

##@ Construir

help: ## Lista os alvos por seção, com as variáveis de cada um
	@color=0; if [ -t 1 ] && [ -z "$$NO_COLOR" ]; then color=1; fi; \
	awk -v color=$$color '\
	function paint(code, text) { return color ? "\033[" code "m" text "\033[0m" : text } \
	BEGIN { print paint("1", "RODA") " - atalhos do make"; \
	        print "  uso: make " paint("36", "<alvo>") " [" paint("32", "VARIAVEL") "=valor ...]"; } \
	/^##@ / { print ""; print paint("1;33", substr($$0, 5)); next } \
	/^[a-zA-Z0-9_-]+:.*## / { \
	    name = $$0; sub(/:.*/, "", name); desc = $$0; sub(/^[^#]*## /, "", desc); \
	    if (match(desc, /\([A-Z][A-Z0-9_, ]*\)$$/)) \
	        desc = substr(desc, 1, RSTART - 1) paint("32", substr(desc, RSTART, RLENGTH)); \
	    printf "  %s %s\n", paint("36", sprintf("%-14s", name)), desc; }' $(MAKEFILE_LIST)
	@echo ""
	@echo "Exemplos: make | make test | make info ARGS=--json | make selftest DEVICE=vulkan:0"
	@echo "          make bench DEVICE=vulkan:0 REPEAT=50 | tools/mk bench --json > bench.json"
	@echo "          make inventory LABEL=desktop-rx5700 | tools/mk info --json"
	@echo "          make keygen && make serve LISTEN=0.0.0.0:7700 | make selftest REMOTE=192.168.0.10:7700"

configure: ## Configura o CMake na pasta de build (BUILD_DIR, BUILD_TYPE, CMAKE_ARGS)
	@$(call need,$(CMAKE),make preflight,diz o que instalar; o CMake configura e compila o projeto)
	$(CMAKE) -S . -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) $(CMAKE_ARGS)

build: configure ## Compila a biblioteca, o roda e os testes (BUILD_DIR, BUILD_TYPE, JOBS, CMAKE_ARGS)
	$(CMAKE) --build $(BUILD_DIR) -j $(JOBS)

debug: ## Compila em Debug com ASan/UBSan em build-debug/ (JOBS)
	$(MAKE) build BUILD_DIR=build-debug BUILD_TYPE=Debug \
	    CMAKE_ARGS="-DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer' $(CMAKE_ARGS)"

# Build silenciosa para os alvos de uso (info, selftest...): o log fica em
# $(BUILD_DIR)/quiet-build.log e só aparece se a build falhar.
quiet-build:
	@$(call need,$(CMAKE),make preflight,diz o que instalar; o CMake configura e compila o projeto)
	@mkdir -p $(BUILD_DIR); \
	{ [ -f $(BUILD_DIR)/CMakeCache.txt ] || $(CMAKE) -S . -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) $(CMAKE_ARGS); } \
	    >$(BUILD_DIR)/quiet-build.log 2>&1 && $(CMAKE) --build $(BUILD_DIR) -j $(JOBS) >>$(BUILD_DIR)/quiet-build.log 2>&1 \
	    || { cat $(BUILD_DIR)/quiet-build.log; exit 1; }

shaders: ## Regera o SPIR-V embutido a partir dos .comp; usa o glslang fixado de `make glslang` se existir (GLSLANG, GLSLANG_PINNED)
	@$(call need,$(GLSLANG),make glslang ARGS=setup,baixa o glslang fixado para .tools/ sem sudo; ou instale: sudo apt install glslang-tools; ou aponte GLSLANG= para o seu)
	$(GLSLANG) -V --target-env vulkan1.0 -x -o backends/vulkan/saxpy.spv.inc backends/vulkan/shaders/saxpy.comp
	$(GLSLANG) -V --target-env vulkan1.0 -x -o backends/vulkan/gemm.spv.inc backends/vulkan/shaders/gemm.comp
	$(GLSLANG) -V --target-env vulkan1.0 -x -o backends/vulkan/reduce.spv.inc backends/vulkan/shaders/reduce.comp
	$(GLSLANG) -V --target-env vulkan1.0 -x -o backends/vulkan/gemm_half.spv.inc backends/vulkan/shaders/gemm_half.comp
	$(GLSLANG) -V --target-env vulkan1.0 -x -o backends/vulkan/dense.spv.inc backends/vulkan/shaders/dense.comp
	$(GLSLANG) -V --target-env vulkan1.0 -x -o backends/vulkan/dense_half.spv.inc backends/vulkan/shaders/dense_half.comp

clean: ## Apaga as pastas de build: BUILD_DIR, CHECK_DIR, build-debug, build-tsan (BUILD_DIR, CHECK_DIR)
	rm -rf $(BUILD_DIR) $(CHECK_DIR) build-debug build-tsan

wheel: ## Gera o pacote Python roda-gpu (.whl) em dist/, compilando com JOBS processos; instale com pip install dist/roda_gpu-*.whl (PYTHON, JOBS)
	@$(call need,$(PYTHON),instale você: sudo apt install python3 python3-pip,o pacote Python é montado com o pip)
	@$(PYTHON) -m pip --version >/dev/null 2>&1 || { echo "FALTA  pip do $(PYTHON): antes, instale você: sudo apt install python3-pip (o pacote Python é montado com o pip)" >&2; exit 1; }
	CMAKE_BUILD_PARALLEL_LEVEL=$(JOBS) $(PYTHON) -m pip wheel --no-deps -w dist .

install: build ## Instala a API em C (libroda.so, roda_c.h, find_package(roda)) e o programa roda em PREFIX (PREFIX, BUILD_DIR)
	$(CMAKE) --install $(BUILD_DIR) --prefix '$(PREFIX)'

##@ Usar (sem janela)

info: quiet-build ## Mostra backends e dispositivos desta máquina (ARGS, REMOTE, KEY)
	@$(EXE) $(REMOTE_ARGS) info $(call shq,$(ARGS))

selftest: quiet-build ## Prova de computação (saxpy) em cada dispositivo contra a CPU (DEVICE, ELEMENTS, ARGS, REMOTE, KEY)
	@$(EXE) $(REMOTE_ARGS) selftest $(if $(DEVICE),--device '$(DEVICE)') $(if $(ELEMENTS),--elements '$(ELEMENTS)') $(call shq,$(ARGS))

bench: quiet-build ## Mede upload, cálculo e download separados, com estatística; KERNEL=gemm mede o GEMM (DEVICE, KERNEL, ELEMENTS, DIM, REPEAT, WARMUP, ARGS, REMOTE, KEY)
	@$(EXE) $(REMOTE_ARGS) bench $(if $(DEVICE),--device '$(DEVICE)') $(if $(KERNEL),--kernel '$(KERNEL)') $(if $(ELEMENTS),--elements '$(ELEMENTS)') $(if $(DIM),--dim '$(DIM)') \
	    $(if $(REPEAT),--repeat '$(REPEAT)') $(if $(WARMUP),--warmup '$(WARMUP)') $(call shq,$(ARGS))

spread: quiet-build ## Tarefas independentes em cada dispositivo e em todos juntos; compara (TASKS, ELEMENTS, ITERS, POLICY, KERNEL, DIM, ARGS, REMOTE, KEY, REMOTE_TIMEOUT_MS)
	@$(EXE) $(REMOTE_ARGS) spread $(if $(TASKS),--tasks '$(TASKS)') $(if $(ELEMENTS),--elements '$(ELEMENTS)') $(if $(ITERS),--iters '$(ITERS)') $(if $(POLICY),--policy '$(POLICY)') $(if $(KERNEL),--kernel '$(KERNEL)') $(if $(DIM),--dim '$(DIM)') $(call shq,$(ARGS))

matmul: quiet-build ## C = A*B (D x D x D) em blocos entre os dispositivos, R chamadas no MESMO runtime; ferramenta para medir skip_slow, decreasing e a política (D-061); ARGS=--skip-slow --decreasing --gpu-only (DIM, REPEAT, PARTS, POLICY, DEVICE, ARGS, REMOTE, KEY, REMOTE_TIMEOUT_MS)
	@$(EXE) $(REMOTE_ARGS) matmul $(if $(DIM),--dim '$(DIM)') $(if $(REPEAT),--repeat '$(REPEAT)') $(if $(PARTS),--parts '$(PARTS)') $(if $(POLICY),--policy '$(POLICY)') $(if $(DEVICE),--device '$(DEVICE)') $(call shq,$(ARGS))

plan: quiet-build ## Onde cada estágio de uma carga roda, pela memória dos dispositivos; diz o que não cabe e quanto é transmitido (STAGES, LINK_MIB_S, LOCAL_MIB, MEASURE, ARGS, REMOTE, KEY)
	@$(EXE) $(REMOTE_ARGS) plan $(foreach s,$(STAGES),--stage '$(s)') $(if $(LINK_MIB_S),--link-mib-s '$(LINK_MIB_S)') $(if $(LOCAL_MIB),--local-mib '$(LOCAL_MIB)') $(if $(MEASURE),--measure) $(call shq,$(ARGS))

apply: quiet-build ## Executa o plano inteiro: mede, planeja, leva cada modelo à máquina do estágio (soma conferida, retoma) e planeja de novo com o disco dele (STAGES, MODELS, LINK_MIB_S, LOCAL_MIB, DRY_RUN, FORCE, ARGS, REMOTE, KEY)
	@$(EXE) $(REMOTE_ARGS) apply $(foreach s,$(STAGES),--stage '$(s)') $(foreach m,$(MODELS),--model '$(m)') $(if $(LINK_MIB_S),--link-mib-s '$(LINK_MIB_S)') $(if $(LOCAL_MIB),--local-mib '$(LOCAL_MIB)') $(if $(DRY_RUN),--dry-run) $(if $(FORCE),--force) $(call shq,$(ARGS))

split: quiet-build ## UMA tarefa de saxpy cortada em pedaços entre os dispositivos, contra a tarefa inteira em cada um (ELEMENTS, PARTS, WEIGHTS, REPEAT, ARGS, REMOTE, KEY, REMOTE_TIMEOUT_MS)
	@$(EXE) $(REMOTE_ARGS) split $(if $(ELEMENTS),--elements '$(ELEMENTS)') $(if $(PARTS),--parts '$(PARTS)') $(if $(WEIGHTS),--weights '$(WEIGHTS)') $(if $(REPEAT),--repeat '$(REPEAT)') $(call shq,$(ARGS))

stability: quiet-build ## Laço do saxpy por S segundos em cada dispositivo: erros, queda de vazão, temperatura e clock do sysfs (DEVICE, ELEMENTS, SECONDS_RUN, ARGS, REMOTE, KEY, REMOTE_TIMEOUT_MS)
	@$(EXE) $(REMOTE_ARGS) stability $(if $(DEVICE),--device '$(DEVICE)') $(if $(ELEMENTS),--elements '$(ELEMENTS)') $(if $(SECONDS_RUN),--seconds '$(SECONDS_RUN)') $(call shq,$(ARGS))

keygen: quiet-build ## Cria a chave compartilhada da rede (0600; não sobrescreve) (KEY)
	@$(EXE) keygen --out '$(KEY)'

serve: quiet-build ## Compartilha os dispositivos desta máquina por TCP até Ctrl+C (LISTEN, KEY, IDLE_TIMEOUT_S, MODEL_DIR, MAX_MODEL_GIB, MODEL_QUOTA_GIB, ARGS)
	@$(EXE) serve --listen '$(LISTEN)' --key-file '$(KEY)' $(if $(IDLE_TIMEOUT_S),--idle-timeout-s '$(IDLE_TIMEOUT_S)') $(if $(MODEL_DIR),--model-dir '$(MODEL_DIR)') $(if $(MAX_MODEL_GIB),--max-model-gib '$(MAX_MODEL_GIB)') $(if $(MODEL_QUOTA_GIB),--model-quota-gib '$(MODEL_QUOTA_GIB)') $(call shq,$(ARGS))

layers: quiet-build ## Corta um MLP por CAMADAS entre os dispositivos (a soma das memórias decide) e confere com uma referência no host (WIDTHS, ROWS, MICRO_ROWS, DEVICE_MIB, MEASURE, ARGS, REMOTE, KEY)
	@$(EXE) $(REMOTE_ARGS) layers --widths '$(WIDTHS)' $(if $(ROWS),--rows '$(ROWS)') $(if $(MICRO_ROWS),--micro-rows '$(MICRO_ROWS)') $(if $(DEVICE_MIB),--device-mib '$(DEVICE_MIB)') $(if $(MEASURE),--measure) $(call shq,$(ARGS))

model-put: quiet-build ## Envia um arquivo de modelo para a pasta de modelos do servidor REMOTE, com a soma SHA-256 conferida lá (FILE, NAME, NO_RESUME, REMOTE, KEY, ARGS)
	@$(EXE) $(REMOTE_ARGS) model-put --file '$(FILE)' $(if $(NAME),--name '$(NAME)') $(if $(NO_RESUME),--no-resume) $(call shq,$(ARGS))

LINK_OPTS = $(if $(ROLE),--role '$(ROLE)') $(if $(IFACE),--iface '$(IFACE)') $(if $(PEER),--peer '$(PEER)') --key '$(KEY)'

link: ## Cabo direto, confere (só leitura): porta, sinal, IP, outra ponta, chave. Os outros comandos: link-up, link-down... (ROLE, IFACE, PEER, KEY, ARGS)
	@sh tools/link.sh $(call shq,$(ARGS)) $(LINK_OPTS)

link-up: ## Cabo direto 1/4, neste computador: cria a conexão roda-direto (IP + internet para a outra ponta; sem sudo; pergunta antes) (IFACE, KEY, ARGS)
	@sh tools/link.sh apply --share-internet $(call shq,$(ARGS)) $(LINK_OPTS)

link-offer: ## Cabo direto 2/4: serve o RODA e a chave só no IP do cabo e imprime a linha que a outra máquina digita; Ctrl+C encerra (KEY, ARGS)
	@sh tools/link.sh offer $(call shq,$(ARGS)) $(LINK_OPTS)

link-remote: ## Cabo direto 3/4: depois da linha digitada na outra máquina, envia o RODA por SSH, inicia o serve lá e confere (KEY, ARGS)
	@sh tools/link.sh remote $(call shq,$(ARGS)) $(LINK_OPTS)

link-halt: ## Para só o roda serve da outra máquina, por SSH, e deixa o cabo como está (KEY, ARGS)
	@sh tools/link.sh halt $(call shq,$(ARGS)) $(LINK_OPTS)

link-desk: ## Roda CMD no desktop pelo SSH do RODA e sai com o código dele (igual no zsh e no bash); ex.: CMD='cd ~/roda && ./roda info' (CMD, KEY)
	@sh tools/link.sh desk $(LINK_OPTS) -- '$(subst ','\'',$(value CMD))'

link-push: ## Envia FILES (separados por espaço) para ~/roda/ no desktop pelo SSH do RODA (FILES, KEY)
	@sh tools/link.sh push $(LINK_OPTS) -- $(FILES)

link-down: ## Cabo direto 4/4: DESFAZ TUDO daqui (serve do desktop, offer, serve local e conexão roda-direto); pode repetir (IFACE, ARGS)
	@sh tools/link.sh down $(call shq,$(ARGS)) $(LINK_OPTS)

link-status: ## Cabo direto, só leitura: mostra o que está ligado (o que o link-down desfaria) (IFACE, ARGS)
	@sh tools/link.sh status $(call shq,$(ARGS)) $(LINK_OPTS)

connect: ## Passo a passo para ligar duas máquinas: detecta onde você está e diz o próximo comando (só leitura; ROLE, IFACE, KEY, ARGS)
	@sh tools/link.sh guide $(call shq,$(ARGS)) $(if $(ROLE),--role '$(ROLE)') $(if $(IFACE),--iface '$(IFACE)') --key '$(KEY)'

usb: ## Pendrive do alvo: `list` mostra os pendrives seguros; `prepare --to PASTA` grava o kit sem formatar, só com a origem pronta (KEY, IFACE, ARGS)
	@sh tools/usb.sh $(call shq,$(ARGS)) $(if $(IFACE),--iface '$(IFACE)') --key '$(KEY)'

ci: ## CI do GitHub por código (D-028): status, pause, resume, run; só gasta minutos quando ligado ou mandado rodar (ARGS)
	@sh tools/ci.sh $(call shq,$(ARGS))

ml-demo: quiet-build ## Ponte de ML (D-021): NumPy, PyTorch e Keras dividindo multiplicações entre as GPUs, com conferência (REMOTE, KEY, PYTHON, ARGS)
	@$(call need,$(PYTHON),instale você: sudo apt install python3,a ponte de ML roda em Python)
	@$(PYTHON) -c 'import numpy' >/dev/null 2>&1 || { echo "FALTA numpy do $(PYTHON): antes, $(PYTHON) -m pip install numpy (a demo multiplica arrays do NumPy)" >&2; exit 1; }
	@RODA_LIB='$(BUILD_DIR)/libroda.so' $(PYTHON) python/examples/ml_demo.py $(if $(REMOTE),--remote '$(REMOTE)') --key-file '$(KEY)' $(call shq,$(ARGS))

preflight: ## Confere, só leitura, se esta máquina compila e usa a GPU; imprime o que instalar (sem instalar)
	@sh tools/preflight.sh

win-package: ## Windows portátil (D-036): compila o roda.exe com MinGW e monta dist/roda-windows-x86_64-<commit>.zip (nada é instalado; sem a chave) (JOBS, ARGS)
	@sh tools/winpkg.sh --jobs $(JOBS) $(call shq,$(ARGS))

bundle: ## Empacota o código (inclusive mudanças não commitadas) em dist/ para levar num pendrive
	@sh tools/bundle.sh

resumo: quiet-build ## Um arquivo de leitura na raiz (resumo-maquinas.txt) com a capacidade das máquinas conectadas; FALTA diz o passo anterior (REMOTE, KEY, ARGS)
	@sh tools/resumo.sh $(if $(REMOTE),--remote '$(REMOTE)') --key '$(KEY)' $(call shq,$(ARGS))

report: quiet-build ## Um arquivo com pré-requisitos, inventário, testes, selftest e bench desta máquina (LABEL, BENCH_REPEAT, ARGS)
	@sh tools/report.sh $(if $(LABEL),--label '$(LABEL)') $(if $(BENCH_REPEAT),--bench-repeat '$(BENCH_REPEAT)') $(call shq,$(ARGS))

inventory: ## Fase 0: inventário só leitura e higienizado em inventory/ (LABEL, ARGS)
	@sh tools/inventory.sh $(if $(LABEL),--label '$(LABEL)') $(call shq,$(ARGS))

experiment: quiet-build ## Etapa 0 e cargas L1 a L4 do plano D-011, higienizadas em experiments/ (LABEL, REPEAT, REMOTE, KEY, ARGS)
	@sh tools/experiment.sh $(if $(LABEL),--label '$(LABEL)') $(if $(REPEAT),--repeat '$(REPEAT)') $(if $(REMOTE),--remote '$(REMOTE)' --key-file '$(KEY)') $(call shq,$(ARGS))

reverse: ## Ferramentas opcionais REA/Craft Anything: `check` (só leitura) ou `install` do REA local (ARGS)
	@sh tools/reverse.sh $(call shq,$(ARGS))

docs: ## Confere que cada documento principal tem a versão em inglês em dia; `stamp` regrava a soma depois de traduzir; D-030 (ARGS)
	@sh tools/docs.sh $(call shq,$(ARGS))

docs-pdf: ## Compila a ficha técnica (docs/ficha-tecnica/ficha-tecnica.tex) em PDF ao lado, com duas passadas do pdflatex
	@command -v pdflatex >/dev/null 2>&1 || { echo "FALTA  pdflatex: antes, instale você: sudo apt install texlive-latex-recommended texlive-latex-extra texlive-pictures (o PDF é gerado do .tex)"; exit 1; }; cd docs/ficha-tecnica && for i in 1 2; do pdflatex -interaction=nonstopmode -halt-on-error ficha-tecnica.tex >/dev/null || { echo "docs-pdf: o pdflatex falhou; o erro está em docs/ficha-tecnica/ficha-tecnica.log (linhas com !)"; exit 1; }; done; echo "PDF: docs/ficha-tecnica/ficha-tecnica.pdf"

sanitize-help: ## Ajuda do tools/sanitize.sh (o filtro de dados pessoais do inventário)
	@sh tools/sanitize.sh --help

##@ Testes e conferência (sem janela)

test-help: ## Lista os testes do CTest, sem rodar (BUILD_DIR)
	@$(call need,$(CTEST),make preflight,o ctest vem com o CMake e lista os testes)
	@[ -f $(BUILD_DIR)/CTestTestfile.cmake ] || { echo "FALTA  $(BUILD_DIR)/CTestTestfile.cmake: antes, make (a compilação registra os testes no CTest; sem ela não há o que listar)" >&2; exit 1; }
	@$(CTEST) --test-dir $(BUILD_DIR) -N | sed -n 's/^ *Test *#[0-9]*: /  /p'

test: build ## Roda os testes; pulado = hardware ausente, nunca "passou" (TEST, BUILD_DIR)
	$(CTEST) --test-dir $(BUILD_DIR) --output-on-failure $(if $(TEST),-R '$(TEST)')

gui: ## Interface gráfica (D-052): baixa o Dear ImGui fixo e compila o roda-gui em build-gui/; ARGS = status, setup, build ou shot (captura sem janela) (ARGS)
	@sh tools/gui.sh $(call shq,$(ARGS))

sd: ## Compila o stable-diffusion.cpp com Vulkan numa versão fixa em .tools/ (D-051); ARGS = status ou setup (ARGS)
	@sh tools/sd.sh $(call shq,$(ARGS))

glslang: ## Fixa o glslang (GLSL → SPIR-V) em .tools/glslang/ com a soma conferida (D-058); ARGS = status ou setup (ARGS)
	@sh tools/glslang.sh $(call shq,$(ARGS))

llm: ## Modo 3 (D-023): llama.cpp com Vulkan e RPC dividindo um modelo entre as máquinas; ARGS = status, setup, model, start, stop ou bench (REMOTE, ARGS)
	@sh tools/llm.sh $(call shq,$(ARGS)) $(if $(REMOTE),--remote '$(firstword $(subst :, ,$(REMOTE)))')

modes: quiet-build ## Mede os modos 1 e 2 de D-023 nesta máquina e, com REMOTE, na outra: fases de uma multiplicação e MLP com pesos residentes (REMOTE, KEY, ARGS)
	@$(BUILD_DIR)/examples/gemm_phases $(if $(REMOTE),--remote '$(REMOTE)') --key-file '$(KEY)' $(call shq,$(ARGS))
	@echo
	@$(BUILD_DIR)/examples/mlp_chain $(if $(REMOTE),--remote '$(REMOTE)') --key-file '$(KEY)' $(call shq,$(ARGS))

ml-test: build ## Testes da ponte de ML: API em C, módulo Python, PyTorch, TensorFlow, salvamento automático; pulado = framework ausente (BUILD_DIR)
	$(CTEST) --test-dir $(BUILD_DIR) --output-on-failure -R 'capi|python_'

vk-validate: quiet-build ## Conformidade Vulkan sob as validation layers da Khronos, com e sem staging (BUILD_DIR)
	@RODA_VK_LAYER_ROOT='$(or $(RODA_VK_LAYER_ROOT),$(CURDIR)/.tools/root)' sh tools/vk-validate.sh $(BUILD_DIR)/tests/test_conformance

tsan: ## ThreadSanitizer no runtime e na CLI, sem Vulkan (o driver gera ruído), em build-tsan/ (JOBS)
	@$(call need,$(CMAKE),make preflight,diz o que instalar; o CMake configura e compila o projeto)
	@t=$$(mktemp) && printf 'int main() {}\n' | $(CXX) -x c++ -fsanitize=thread - -o $$t >/dev/null 2>&1; rc=$$?; rm -f -- "$$t"; \
	    [ $$rc -eq 0 ] || { echo "FALTA libtsan do $(CXX): antes, instale você: sudo apt install libtsan2 libgcc-13-dev (o $(CXX) não liga com -fsanitize=thread; o ThreadSanitizer vem num pacote à parte; para outro GCC use o libgcc-N-dev dele)" >&2; exit 1; }
	$(CMAKE) -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DRODA_WITH_VULKAN=OFF -DCMAKE_CXX_FLAGS='-fsanitize=thread -g'
	$(CMAKE) --build build-tsan -j $(JOBS)
	TSAN_OPTIONS=halt_on_error=1 $(CTEST) --test-dir build-tsan --output-on-failure -R 'runtime|transport|remote|core|conformance|^layered$$|cli_'

check: ## Antes do commit: GCC Release + Clang Debug -Werror + build sem Vulkan, com testes (JOBS)
	@$(call need,g++,instale você: sudo apt install g++,o check compila também com o GCC)
	@$(call need,clang++,instale você: sudo apt install clang,o check compila também com o Clang -Werror)
	$(MAKE) test BUILD_DIR=$(CHECK_DIR)/gcc CMAKE_ARGS="-DCMAKE_CXX_COMPILER=g++ -DRODA_WERROR=ON"
	$(MAKE) test BUILD_DIR=$(CHECK_DIR)/clang BUILD_TYPE=Debug CMAKE_ARGS="-DCMAKE_CXX_COMPILER=clang++ -DRODA_WERROR=ON"
	$(MAKE) test BUILD_DIR=$(CHECK_DIR)/novk CMAKE_ARGS="-DRODA_WITH_VULKAN=OFF -DRODA_WERROR=ON"
	@echo "check: ok"
