# Testes do RODA (CTest). `make test` roda todos; `make test TEST=regex` filtra.
# Teste de dispositivo que não acha o hardware sai com 77 e aparece como "pulado"
# (SKIP_RETURN_CODE): nunca como "passou".

add_executable(test_core test_core.cpp)
target_link_libraries(test_core PRIVATE roda_core roda_warnings)
add_test(NAME core COMMAND test_core)

add_executable(test_runtime test_runtime.cpp)
target_link_libraries(test_runtime PRIVATE roda_core roda_warnings)
add_test(NAME runtime COMMAND test_runtime)
set_tests_properties(runtime PROPERTIES TIMEOUT 120)

# Decisão pura da política de escalonamento com custo (D-014): sem relógio nem thread.
add_executable(test_policy test_policy.cpp)
target_link_libraries(test_policy PRIVATE roda_core roda_warnings)
target_include_directories(test_policy PRIVATE ${PROJECT_SOURCE_DIR}/src)
add_test(NAME policy COMMAND test_policy)

add_executable(test_transport test_transport.cpp)
target_link_libraries(test_transport PRIVATE roda_core roda_warnings)
target_include_directories(test_transport PRIVATE ${PROJECT_SOURCE_DIR}/src)
add_test(NAME transport COMMAND test_transport)
set_tests_properties(transport PROPERTIES TIMEOUT 120)

# Contas puras da CLI (conferência do saxpy com várias passadas, teto de sobreposição do bench).
add_executable(test_cli_util test_cli_util.cpp ${PROJECT_SOURCE_DIR}/src/cli/util.cpp)
target_link_libraries(test_cli_util PRIVATE roda_core roda_warnings)
target_include_directories(test_cli_util PRIVATE ${PROJECT_SOURCE_DIR}/src/cli ${CMAKE_BINARY_DIR}/generated)
add_dependencies(test_cli_util roda_build_info)
add_test(NAME cli_util COMMAND test_cli_util)

add_executable(test_conformance test_conformance.cpp)
target_link_libraries(test_conformance PRIVATE roda_core roda_warnings)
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
  set_tests_properties(conformance_vulkan conformance_vulkan_staging conformance_vulkan_window PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 120)

  # Loader ausente: o backend tem de aparecer como unavailable com o motivo, sem travar.
  add_test(NAME vulkan_loader_missing COMMAND roda info --json)
  set_tests_properties(vulkan_loader_missing PROPERTIES
    ENVIRONMENT "RODA_VULKAN_LIBRARY=/nonexistent/libvulkan.so.1;RODA_LOG=error"
    PASS_REGULAR_EXPRESSION "\"name\":\"vulkan\",\"state\":\"unavailable\",\"detail\":\"unavailable: loader do Vulkan")

  # O SPIR-V embutido bate com a fonte GLSL (pula se não houver glslangValidator ou se a versão difere).
  find_program(RODA_GLSLANG glslangValidator)
  foreach(sh saxpy gemm reduce)
    add_test(NAME vulkan_spirv_current_${sh}
      COMMAND ${CMAKE_COMMAND} -DGLSLANG=${RODA_GLSLANG} -DSRC=${PROJECT_SOURCE_DIR}/backends/vulkan/shaders/${sh}.comp
              -DINC=${PROJECT_SOURCE_DIR}/backends/vulkan/${sh}.spv.inc -DTMP=${CMAKE_CURRENT_BINARY_DIR}/${sh}.spv.inc
              -P ${CMAKE_CURRENT_SOURCE_DIR}/spirv_current.cmake)
    set_tests_properties(vulkan_spirv_current_${sh} PROPERTIES SKIP_RETURN_CODE 77)
  endforeach()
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
set_tests_properties(inventory_runs PROPERTIES TIMEOUT 300)

# ---- Kit do pendrive: preflight, bundle, report ----
foreach(c preflight_ok preflight_missing preflight_old_cxx preflight_args bundle bundle_args report report_args
         reverse_check reverse_check_node_old reverse_install_gate reverse_install reverse_args
         experiment_dry experiment_run experiment_remote experiment_fail experiment_args vk_validate
         link_args link_no_cable link_no_ip link_ready link_apply link_offer link_serve link_accept link_remote)
  add_test(NAME tools_${c} COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tools_test.sh ${c} ${PROJECT_SOURCE_DIR}
           $<TARGET_FILE:roda>)
  set_tests_properties(tools_${c} PROPERTIES TIMEOUT 300)
endforeach()
set_tests_properties(tools_vk_validate PROPERTIES SKIP_RETURN_CODE 77) # sem as validation layers: pulado

# ---- Makefile ----
add_test(NAME make_help_lists_targets COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/make_test.sh ${PROJECT_SOURCE_DIR})
