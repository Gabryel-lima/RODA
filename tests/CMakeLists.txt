# Testes do RODA (CTest). `make test` roda todos; `make test TEST=regex` filtra.
# Teste de dispositivo que não acha o hardware sai com 77 e aparece como "pulado"
# (SKIP_RETURN_CODE): nunca como "passou".

add_executable(test_core test_core.cpp)
target_link_libraries(test_core PRIVATE roda_core roda_warnings)
add_test(NAME core COMMAND test_core)

add_executable(test_runtime test_runtime.cpp)
target_link_libraries(test_runtime PRIVATE roda_core roda_warnings)
target_include_directories(test_runtime PRIVATE ${PROJECT_SOURCE_DIR}/src/cli)
add_test(NAME runtime COMMAND test_runtime)
set_tests_properties(runtime PROPERTIES TIMEOUT 120)

# Decisão pura da política de escalonamento com custo (D-014): sem relógio nem thread.
add_executable(test_policy test_policy.cpp)
target_link_libraries(test_policy PRIVATE roda_core roda_warnings)
target_include_directories(test_policy PRIVATE ${PROJECT_SOURCE_DIR}/src)
add_test(NAME policy COMMAND test_policy)
add_executable(test_plan test_plan.cpp)
target_link_libraries(test_plan PRIVATE roda_core roda_warnings)
add_test(NAME plan COMMAND test_plan)
add_executable(test_disk test_disk.cpp)
target_link_libraries(test_disk PRIVATE roda_core roda_warnings)
add_test(NAME disk COMMAND test_disk)
add_executable(test_layered test_layered.cpp)
target_link_libraries(test_layered PRIVATE roda_core roda_warnings)
add_test(NAME layered COMMAND test_layered)
set_tests_properties(layered PROPERTIES TIMEOUT 120)

add_executable(test_transport test_transport.cpp)
target_link_libraries(test_transport PRIVATE roda_core roda_warnings)
target_include_directories(test_transport PRIVATE ${PROJECT_SOURCE_DIR}/src)
add_test(NAME transport COMMAND test_transport)
set_tests_properties(transport PROPERTIES TIMEOUT 600) # ~6 s otimizado; sob o TSan (Debug, sem otimização) passa de 120 s no runner do CI (D-053)

# O texto de erro do sistema fica em inglês com o processo num locale traduzido (D-059): o programa só roda dentro do invólucro tools_syserr_locale.
add_executable(test_syserr test_syserr.cpp)
target_link_libraries(test_syserr PRIVATE roda_core roda_warnings)
target_include_directories(test_syserr PRIVATE ${PROJECT_SOURCE_DIR}/src)
add_test(NAME tools_syserr_locale COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tools_test.sh syserr_locale ${PROJECT_SOURCE_DIR} $<TARGET_FILE:test_syserr>)
set_tests_properties(tools_syserr_locale PROPERTIES SKIP_RETURN_CODE 77)

# Contas puras da CLI (conferência do saxpy com várias passadas, teto de sobreposição do bench).
add_executable(test_cli_util test_cli_util.cpp ${PROJECT_SOURCE_DIR}/src/cli/util.cpp ${PROJECT_SOURCE_DIR}/src/cli/matmul_cmd.cpp)
target_link_libraries(test_cli_util PRIVATE roda_core roda_warnings)
target_include_directories(test_cli_util PRIVATE ${PROJECT_SOURCE_DIR}/src/cli ${CMAKE_BINARY_DIR}/generated)
add_dependencies(test_cli_util roda_build_info)
add_test(NAME cli_util COMMAND test_cli_util)
set_tests_properties(cli_util PROPERTIES TIMEOUT 120)

# Energia das placas (D-050): a interpretação do que se leu, pura.
add_executable(test_power test_power.cpp ${PROJECT_SOURCE_DIR}/src/cli/power.cpp)
target_link_libraries(test_power PRIVATE roda_core roda_warnings)
target_include_directories(test_power PRIVATE ${PROJECT_SOURCE_DIR}/src/cli ${CMAKE_BINARY_DIR}/generated)
add_dependencies(test_power roda_build_info)
add_test(NAME power COMMAND test_power)
set_tests_properties(power PROPERTIES TIMEOUT 120)

add_executable(test_conformance test_conformance.cpp)
target_link_libraries(test_conformance PRIVATE roda_core roda_warnings)
# gemm exatamente no limite de 2^30 multiplicações e reduce_sum acima de 128 MiB, em todo dispositivo, com os tempos impressos (D-064).
add_executable(test_big_ops test_big_ops.cpp)
target_link_libraries(test_big_ops PRIVATE roda_core roda_warnings)
add_test(NAME conformance_big COMMAND test_big_ops)
set_tests_properties(conformance_big PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900)
add_test(NAME conformance_all COMMAND test_conformance)
add_test(NAME conformance_cpu COMMAND test_conformance cpu)
set_tests_properties(conformance_all conformance_cpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

if(RODA_HAVE_VULKAN)
  add_test(NAME conformance_vulkan COMMAND test_conformance vulkan)
  # O mesmo, sem buffers mapeados: exercita o caminho de staging + vkCmdCopyBuffer,
  # que é o de uma placa dedicada (RX 5700, RTX 4050) sem Resizable BAR.
  add_test(NAME conformance_vulkan_staging COMMAND test_conformance vulkan)
  set_tests_properties(conformance_vulkan_staging PROPERTIES ENVIRONMENT "RODA_VULKAN_FORCE_STAGING=1")
  # Janela do kernel bem pequena: o saxpy tem de dividir buffers maiores que maxStorageBufferRange
  # (128 MiB no lavapipe). 4096 bytes = 1024 floats, então quase todo tamanho do teste passa por isso.
  add_test(NAME conformance_vulkan_window COMMAND test_conformance vulkan)
  set_tests_properties(conformance_vulkan_window PROPERTIES ENVIRONMENT "RODA_VULKAN_WINDOW_BYTES=4096")
  # Buffers mapeados tratados como memória sem cache de CPU (a VRAM mapeada do RADV): escrita pelo mapeamento e leitura
  # por intermediário. É a combinação que a RX 5700 usa e que o lavapipe sozinho nunca exercita (D-031, H-013).
  add_test(NAME conformance_vulkan_write_combined COMMAND test_conformance vulkan)
  set_tests_properties(conformance_vulkan_write_combined PROPERTIES ENVIRONMENT "RODA_VULKAN_ASSUME_WRITE_COMBINED=1")
  set_tests_properties(conformance_vulkan_write_combined PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
  # Camada densa desligada (D-034): sem o anúncio (`has_dense`), a classe base recusa a operação, e as recusas de
  # argumento continuam valendo. Cai se o probe deixar de ler a variável (a conformidade rodaria o dense sem pular).
  add_test(NAME conformance_vulkan_no_dense COMMAND test_conformance vulkan)
  set_tests_properties(conformance_vulkan_no_dense PROPERTIES ENVIRONMENT "RODA_VULKAN_NO_DENSE=1"
    PASS_REGULAR_EXPRESSION "dense NÃO IMPLEMENTADO[^\n]*not advertised[^\n]*\n(.*\n)*conformance vulkan: ok")
  set_tests_properties(conformance_vulkan_no_dense PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
  set_tests_properties(conformance_vulkan conformance_vulkan_staging conformance_vulkan_window PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 120)

  # A conformidade Vulkan sob as validation layers da Khronos (tools/vk-validate.sh), de verdade, quando as camadas estão onde o
  # script as acha: no sistema (vulkan-validationlayers) ou extraídas em .tools/root (RODA_VK_LAYER_ROOT; D-023). Sem elas o teste
  # nem é registrado (nunca sai 0 sem ter validado); `make vk-validate` continua sendo o comando manual (H-040).
  set(RODA_LAYER_JSON "")
  foreach(d /usr/share/vulkan/explicit_layer.d /etc/vulkan/explicit_layer.d /usr/local/share/vulkan/explicit_layer.d)
    if(EXISTS ${d}/VkLayer_khronos_validation.json)
      set(RODA_LAYER_JSON ${d}/VkLayer_khronos_validation.json)
    endif()
  endforeach()
  set(RODA_LAYER_ROOT "")
  if(NOT RODA_LAYER_JSON AND EXISTS ${PROJECT_SOURCE_DIR}/.tools/root/usr/share/vulkan/explicit_layer.d/VkLayer_khronos_validation.json)
    set(RODA_LAYER_ROOT ${PROJECT_SOURCE_DIR}/.tools/root)
  endif()
  if(RODA_LAYER_JSON OR RODA_LAYER_ROOT)
    add_test(NAME vulkan_validation_layers COMMAND sh ${PROJECT_SOURCE_DIR}/tools/vk-validate.sh $<TARGET_FILE:test_conformance>)
    set_tests_properties(vulkan_validation_layers PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
    if(RODA_LAYER_ROOT)
      set_tests_properties(vulkan_validation_layers PROPERTIES ENVIRONMENT "RODA_VK_LAYER_ROOT=${RODA_LAYER_ROOT}")
    endif()
  endif()

  # Loader ausente: o backend tem de aparecer como unavailable com o motivo, sem travar.
  add_test(NAME vulkan_loader_missing COMMAND roda info --json)
  set_tests_properties(vulkan_loader_missing PROPERTIES
    ENVIRONMENT "RODA_VULKAN_LIBRARY=/nonexistent/libvulkan.so.1;RODA_LOG=error"
    PASS_REGULAR_EXPRESSION "\"name\":\"vulkan\",\"state\":\"unavailable\",\"detail\":\"unavailable: Vulkan loader did not open")

  # O SPIR-V embutido bate com a fonte GLSL. Prefere o glslang fixado de `make glslang` (.tools/glslang, D-058): com ele a versão difere = falha.
  # Sem o fixado usa o do sistema e PULA se a versão difere (ou se não há glslang).
  # Nas distribuições novas o programa se chama `glslang` (o nome antigo é glslangValidator).
  find_program(RODA_GLSLANG NAMES glslangValidator glslang)
  foreach(sh saxpy gemm reduce gemm_half dense dense_half)
    add_test(NAME vulkan_spirv_current_${sh}
      COMMAND ${CMAKE_COMMAND} -DGLSLANG=${RODA_GLSLANG} -DPINNED=${PROJECT_SOURCE_DIR}/.tools/glslang/glslangValidator -DSRC=${PROJECT_SOURCE_DIR}/backends/vulkan/shaders/${sh}.comp
              -DINC=${PROJECT_SOURCE_DIR}/backends/vulkan/${sh}.spv.inc -DTMP=${CMAKE_CURRENT_BINARY_DIR}/${sh}.spv.inc
              -P ${CMAKE_CURRENT_SOURCE_DIR}/spirv_current.cmake)
    set_tests_properties(vulkan_spirv_current_${sh} PROPERTIES SKIP_REGULAR_EXPRESSION "RODA_SKIP:")
    list(APPEND RODA_SPIRV_INCS ${PROJECT_SOURCE_DIR}/backends/vulkan/${sh}.spv.inc)
  endforeach()
  # Todos os embutidos da mesma versão do glslang (senão nenhuma máquina confere os cinco de uma vez); não precisa do glslang instalado.
  add_test(NAME vulkan_spirv_same_generator
    COMMAND ${CMAKE_COMMAND} "-DINCS=${RODA_SPIRV_INCS}" -P ${CMAKE_CURRENT_SOURCE_DIR}/spirv_same_generator.cmake)
else()
  add_test(NAME vulkan_not_built COMMAND roda info --json)
  set_tests_properties(vulkan_not_built PROPERTIES
    PASS_REGULAR_EXPRESSION "\"name\":\"vulkan\",\"state\":\"not_built\"")
endif()

# ---- CLI ----
add_test(NAME cli_cases COMMAND ${CMAKE_COMMAND} -DRODA=$<TARGET_FILE:roda>
         -DSRC=${PROJECT_SOURCE_DIR}/src/cli/main.cpp -DROOT=${PROJECT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/cli.cmake)
find_program(RODA_PYTHON3 python3)
if(RODA_PYTHON3)
  add_test(NAME cli_info_json_valid COMMAND sh -c "\"$1\" info --json | \"$2\" -c 'import json,sys; d=json.load(sys.stdin); assert any(x[\"id\"]==\"cpu:0\" for x in d[\"devices\"])'"
           sh $<TARGET_FILE:roda> ${RODA_PYTHON3})
endif()
if(RODA_PYTHON3)
  # JSON do bench: válido, com as três fases e o resumo estatístico completo em cada uma.
  add_test(NAME cli_bench_json_valid COMMAND sh -c "\"$1\" bench --device cpu:0 --elements 1000 --repeat 3 --warmup 1 --json | \"$2\" -c 'import json,sys; d=json.load(sys.stdin); p=d[\"devices\"][0][\"phases\"]; assert d[\"devices\"][0][\"ok\"]; assert all(p[k][\"host_ms\"][\"n\"]==3 and \"stddev\" in p[k][\"host_ms\"] for k in (\"upload\",\"compute\",\"download\"))'"
           sh $<TARGET_FILE:roda> ${RODA_PYTHON3})
endif()
add_test(NAME cli_selftest_cpu COMMAND roda selftest --device cpu:0 --elements 4097)
set_tests_properties(cli_selftest_cpu PROPERTIES PASS_REGULAR_EXPRESSION "PASS cpu:0")

# Fase 4, passo 2: servidor e cliente em processos separados.
add_test(NAME remote_two_processes COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/remote_cli_test.sh $<TARGET_FILE:roda>
         ${CMAKE_CURRENT_BINARY_DIR}/remote_cli_tmp)
set_tests_properties(remote_two_processes PROPERTIES TIMEOUT 120)

# ---- Ferramentas (Fase 0) ----
add_test(NAME inventory_sanitize COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/inventory_test.sh sanitize
         ${PROJECT_SOURCE_DIR})
add_test(NAME inventory_runs COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/inventory_test.sh runs ${PROJECT_SOURCE_DIR})
add_test(NAME inventory_bad_args COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/inventory_test.sh badargs ${PROJECT_SOURCE_DIR})
add_test(NAME inventory_sanitize_tty COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/inventory_test.sh tty ${PROJECT_SOURCE_DIR})
set_tests_properties(inventory_sanitize_tty PROPERTIES SKIP_RETURN_CODE 77)
set_tests_properties(inventory_runs PROPERTIES TIMEOUT 300)

# ---- Kit do pendrive: preflight, bundle, report ----
foreach(c preflight_ok preflight_missing preflight_old_cxx preflight_args bundle bundle_args report report_ficha report_args
         reverse_check reverse_check_node_old reverse_install_gate reverse_install reverse_args
         experiment_dry experiment_run experiment_remote experiment_fail experiment_args vk_validate
         link_args link_no_cable link_no_ip link_ready link_apply link_offer link_serve link_accept link_alvo link_remote link_desk link_droptest
         link_guide link_usb_args link_usb_list link_usb_prepare link_usb_auto
         ci_args ci_flow ci_workflow_gate docs_pdf resumo precedence model_put_e2e apply_e2e winpkg win_disk win_vulkan spread_seam status_english docs_args docs_check docs_stamp
         glslang_args glslang_setup glslang_status glslang_spirv gui_args gui_setup gui_build gui_shot sd_args sd_setup sd_status llm_args llm_setup llm_model llm_start llm_bench)
  add_test(NAME tools_${c} COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tools_test.sh ${c} ${PROJECT_SOURCE_DIR}
           $<TARGET_FILE:roda>)
  set_tests_properties(tools_${c} PROPERTIES TIMEOUT 300)
endforeach()
# O apply mede os dispositivos a cada chamada (um GEMM 1024^3): sob o ASan (Debug) cada medida leva dezenas de segundos e o caso chama o apply 6 vezes; passou de 300 s no runner do CI (D-053).
set_tests_properties(tools_apply_e2e PROPERTIES TIMEOUT 900)
set_tests_properties(tools_win_vulkan tools_win_disk PROPERTIES SKIP_RETURN_CODE 77) # sem MinGW: pulado (o tools_vk_validate não pula mais: troca a pasta de camadas do sistema)

# ---- Documentos: cada principal tem a versão em inglês em dia (D-030) ----
add_test(NAME docs_english_current COMMAND sh ${PROJECT_SOURCE_DIR}/tools/docs.sh check --root ${PROJECT_SOURCE_DIR})

# ---- Mensagens de Status: toda palavra em inglês, contra uma lista revisada (D-004; H-038). Só precisa do Python padrão. ----
find_program(RODA_STATUS_PYTHON NAMES python3 python)
if(RODA_STATUS_PYTHON)
  add_test(NAME status_words COMMAND ${RODA_STATUS_PYTHON} -I ${CMAKE_CURRENT_SOURCE_DIR}/status_words_test.py ${PROJECT_SOURCE_DIR})
  # A própria extração: literal, std::format e repasse de .message() passam; mensagem montada numa variável falha (H-080).
  add_test(NAME status_words_selftest COMMAND ${RODA_STATUS_PYTHON} -I ${CMAKE_CURRENT_SOURCE_DIR}/status_words_test.py --selftest)
  # O mapa de arquivos de docs/architecture.md cita todo arquivo de código (D-063) e a própria regra de "citado".
  add_test(NAME architecture_map COMMAND ${RODA_STATUS_PYTHON} -I ${CMAKE_CURRENT_SOURCE_DIR}/architecture_map_test.py ${PROJECT_SOURCE_DIR})
  add_test(NAME architecture_map_selftest COMMAND ${RODA_STATUS_PYTHON} -I ${CMAKE_CURRENT_SOURCE_DIR}/architecture_map_test.py --selftest)
endif()

# ---- Makefile ----
add_test(NAME make_help_lists_targets COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/make_test.sh ${PROJECT_SOURCE_DIR})

# ---- Ponte de ML (D-021): corte da multiplicação e API em C ----
# Conversões de meia precisão contra um oráculo independente (D-026).
add_executable(test_dtype test_dtype.cpp)
target_link_libraries(test_dtype PRIVATE roda_core roda_warnings)
add_test(NAME dtype COMMAND test_dtype)
set_tests_properties(dtype PROPERTIES TIMEOUT 120)

add_executable(test_capi test_capi.cpp)
target_link_libraries(test_capi PRIVATE roda_c roda_core roda_warnings)
add_test(NAME capi COMMAND test_capi)
set_tests_properties(capi PROPERTIES TIMEOUT 120)

# Módulo Python e adaptadores (D-021). O interpretador é o do ambiente do projeto (.venv, onde o dono instala
# PyTorch/TensorFlow) se existir, senão o python3 do sistema. Sem NumPy, PyTorch ou TensorFlow o caso sai com 77
# (pulado), nunca 0. Com sanitizador o Python não carrega a biblioteca (pediria LD_PRELOAD): os casos não entram.
find_program(RODA_PYTHON NAMES python3 python PATHS ${PROJECT_SOURCE_DIR}/.venv/bin NO_DEFAULT_PATH)
if(NOT RODA_PYTHON)
  find_program(RODA_PYTHON NAMES python3)
endif()
if(RODA_PYTHON AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  foreach(c numpy remote resident model layered torch tf checkpoint config half half_remote half_ml_dtypes)
    add_test(NAME python_${c} COMMAND ${RODA_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/python_test.py ${c}
             $<TARGET_FILE:roda_c> $<TARGET_FILE:roda>)
    set_tests_properties(python_${c} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300
                         ENVIRONMENT "TF_CPP_MIN_LOG_LEVEL=3")
  endforeach()
else()
  message(STATUS "RODA: testes do módulo Python fora desta build (sem python3, ou build com sanitizador)")
endif()

# Com ASan o interpretador só carrega a biblioteca instrumentada com o runtime pré-carregado (LD_PRELOAD): os casos que não
# trazem PyTorch/TensorFlow rodam assim (o caminho de C do Python sob ASan/UBSan; H-040). Vazamento desligado: o próprio
# interpretador do Python "vaza" de propósito ao sair. O runtime vem do compilador da build (GCC: libasan.so; Clang: libclang_rt).
if(RODA_PYTHON AND CMAKE_CXX_FLAGS MATCHES "-fsanitize=address")
  execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-file-name=libasan.so OUTPUT_VARIABLE RODA_ASAN_RT OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT IS_ABSOLUTE "${RODA_ASAN_RT}" OR NOT EXISTS "${RODA_ASAN_RT}")
    execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-file-name=libclang_rt.asan-x86_64.so OUTPUT_VARIABLE RODA_ASAN_RT OUTPUT_STRIP_TRAILING_WHITESPACE)
  endif()
  if(IS_ABSOLUTE "${RODA_ASAN_RT}" AND EXISTS "${RODA_ASAN_RT}")
    foreach(c numpy remote resident model layered checkpoint config half half_remote)
      add_test(NAME python_asan_${c} COMMAND ${RODA_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/python_test.py ${c}
               $<TARGET_FILE:roda_c> $<TARGET_FILE:roda>)
      set_tests_properties(python_asan_${c} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600
                           ENVIRONMENT "LD_PRELOAD=${RODA_ASAN_RT};ASAN_OPTIONS=detect_leaks=0;TF_CPP_MIN_LOG_LEVEL=3")
    endforeach()
  endif()
endif()


# ---- Programas de medição (examples/): rodam em qualquer máquina com --all-devices (a CPU de referência serve) ----
# Tamanhos pequenos: o que se confere é que rodam, que todo dispositivo concorda com o primeiro e os códigos de saída.
add_test(NAME example_gemm_phases COMMAND gemm_phases --dim 48 --repeat 1 --all-devices)
add_test(NAME example_mlp_chain COMMAND mlp_chain --batch 6 --repeat 1 --all-devices)
add_test(NAME example_gemm_phases_f16 COMMAND gemm_phases --dim 48 --repeat 1 --all-devices --dtype f16)
add_test(NAME example_gemm_phases_bf16 COMMAND gemm_phases --dim 48 --repeat 1 --all-devices --dtype bf16)
add_test(NAME example_bad_dtype COMMAND gemm_phases --dtype f64)
add_test(NAME example_dtype_not_accepted COMMAND mlp_chain --dtype f16) # o mlp_chain ainda é só float32
add_test(NAME example_bad_usage COMMAND gemm_phases --dim 5000)
add_test(NAME example_bad_option COMMAND mlp_chain --bogus)
set_tests_properties(example_bad_usage example_bad_option example_bad_dtype example_dtype_not_accepted PROPERTIES WILL_FAIL TRUE)
# Vale o código de saída (1 se um dispositivo falha ou discorda do primeiro). Sem exigir a linha do par: numa build
# sem Vulkan só existe cpu:0 e não há com quem dividir o lote (isso já derrubou o teste). "DIFFERS" nunca pode aparecer.
set_tests_properties(example_gemm_phases example_gemm_phases_f16 example_gemm_phases_bf16 example_mlp_chain PROPERTIES FAIL_REGULAR_EXPRESSION "DIFFERS|failed:" TIMEOUT 300)

# ---- Instalação (D-025): `cmake --install` numa pasta temporária e um projeto em C de fora que usa find_package(roda) ----
# Fora das builds com sanitizador: a libroda.so instrumentada só carrega num programa também instrumentado, e o programa
# "de fora" do teste não é (o mesmo motivo dos testes de Python). O caminho da API em C continua coberto por `capi`.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  add_test(NAME install_consumer COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/install_test.sh ${CMAKE_BINARY_DIR}
           ${CMAKE_CURRENT_BINARY_DIR}/install_consumer)
  set_tests_properties(install_consumer PROPERTIES TIMEOUT 300)
endif()

# ---- ASan (`make debug`): supressão de vazamento só de terceiros (tests/lsan.supp), em todos os testes ----
# Este bloco fica NO FIM do arquivo: um teste acrescentado depois dele ficaria sem a supressão (já aconteceu).
# APPEND: não apaga o ENVIRONMENT que um teste já tem. Sem sanitizador a variável não tem efeito.
# Aspas simples no caminho: o sanitizador separa opções por espaço, e a pasta do projeto pode ter um (já quebrou).
get_property(roda_all_tests DIRECTORY PROPERTY TESTS)
foreach(t ${roda_all_tests})
  set_property(TEST ${t} APPEND PROPERTY ENVIRONMENT "LSAN_OPTIONS=suppressions='${CMAKE_CURRENT_SOURCE_DIR}/lsan.supp':print_suppressions=0")
endforeach()

# Interface gráfica (D-052): só quando a build liga RODA_BUILD_GUI (precisa do Dear ImGui em .tools/imgui).
if(TARGET roda-gui)
  add_executable(test_gui test_gui.cpp)
  target_link_libraries(test_gui PRIVATE roda_gui_lib roda_warnings)
  add_test(NAME gui COMMAND test_gui)
  set_tests_properties(gui PROPERTIES TIMEOUT 120)
  add_test(NAME gui_cli COMMAND ${CMAKE_COMMAND} -DRODA_GUI=$<TARGET_FILE:roda-gui> -DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/gui-cli -P ${CMAKE_CURRENT_SOURCE_DIR}/gui_cli.cmake)
  set_tests_properties(gui_cli PROPERTIES TIMEOUT 120)
endif()
