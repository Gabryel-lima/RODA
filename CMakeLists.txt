# RODA — build do núcleo, dos backends, da CLI e dos testes.
#
# Ferramentas: CMake >= 3.20 e um compilador C++20 com <format> (GCC 13+; Clang 18 testado com
# libstdc++ 13). O GCC 12 NÃO serve: o <format> só chegou ao GCC 13. `make preflight` testa isso
# compilando, em vez de comparar versão. O backend Vulkan só precisa dos CABEÇALHOS (pacote libvulkan-dev / vulkan-headers):
# o loader é aberto em tempo de execução. Sem os cabeçalhos, ele sai da build e aparece
# como "not_built" no `roda info`.
#
#   RODA_WITH_VULKAN   AUTO (padrão: usa se achar os cabeçalhos), ON (exige) ou OFF
#   RODA_WERROR        ON transforma avisos em erro (o `make check` liga)
cmake_minimum_required(VERSION 3.20)
project(roda VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# D-041: o código usa <format> (GCC 13+). Conferido compilando, como o `tools/preflight.sh`, e não por número de versão. Sem isto,
# um GCC 12 só falharia no meio da build, com "fatal error: format". Biblioteca estática: não liga, vale também na compilação cruzada.
include(CheckCXXSourceCompiles)
set(_roda_try_type ${CMAKE_TRY_COMPILE_TARGET_TYPE})
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
check_cxx_source_compiles("#include <format>\n#include <span>\nint f() { return static_cast<int>(std::format(\"{}\", 1).size()); }" RODA_HAVE_STD_FORMAT)
set(CMAKE_TRY_COMPILE_TARGET_TYPE ${_roda_try_type})
if(NOT RODA_HAVE_STD_FORMAT)
  message(FATAL_ERROR "FALTA compilador C++20 com <format>: antes, make preflight (diz o que instalar; o código precisa de GCC 13+ ou Clang 17+ com libstdc++ 13+; ${CMAKE_CXX_COMPILER} ${CMAKE_CXX_COMPILER_VERSION} não compila <format>)")
endif()

set(RODA_WITH_VULKAN AUTO CACHE STRING "Backend Vulkan: AUTO, ON ou OFF")
set_property(CACHE RODA_WITH_VULKAN PROPERTY STRINGS AUTO ON OFF)
set(RODA_VULKAN_HEADERS "" CACHE PATH "Pasta com vulkan/vulkan.h (compilação cruzada); vazio = busca no sistema")
option(RODA_WERROR "Avisos viram erro" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

add_library(roda_warnings INTERFACE)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(roda_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
  if(RODA_WERROR)
    target_compile_options(roda_warnings INTERFACE -Werror)
  endif()
endif()

# ---- Vulkan: só os cabeçalhos ----
set(RODA_HAVE_VULKAN OFF)
if(NOT RODA_WITH_VULKAN STREQUAL "OFF")
  if(RODA_VULKAN_HEADERS)
    # Compilação cruzada (Windows por MinGW): /usr/include é do Linux e não vale; o dono do comando diz onde estão os cabeçalhos.
    find_path(RODA_VULKAN_INCLUDE_DIR vulkan/vulkan.h PATHS ${RODA_VULKAN_HEADERS} NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  else()
    find_path(RODA_VULKAN_INCLUDE_DIR vulkan/vulkan.h)
  endif()
  if(RODA_VULKAN_INCLUDE_DIR)
    set(RODA_HAVE_VULKAN ON)
  elseif(RODA_WITH_VULKAN STREQUAL "ON")
    message(FATAL_ERROR "RODA_WITH_VULKAN=ON, mas vulkan/vulkan.h não foi achado (instale libvulkan-dev)")
  endif()
endif()
message(STATUS "RODA: backend Vulkan ${RODA_HAVE_VULKAN}")

# ---- Núcleo + backends ----
add_library(roda_core STATIC
  src/core/status.cpp
  src/core/log.cpp
  src/core/device.cpp
  src/core/registry.cpp
  src/core/measure.cpp
  src/core/stats.cpp
  src/memory/transfer.cpp
  src/memory/disk.cpp
  src/scheduler/runtime.cpp
  src/scheduler/policy.cpp
  src/scheduler/plan.cpp
  src/linalg/matmul.cpp
  src/linalg/model.cpp
  src/linalg/layered.cpp
  src/transport/crypto.cpp
  src/transport/wire.cpp
  backends/remote/remote_backend.cpp
  backends/cpu/cpu_backend.cpp
)
target_include_directories(roda_core PUBLIC include PRIVATE src)
target_link_libraries(roda_core PRIVATE roda_warnings)
# O servidor (`roda serve`) só existe no Linux por enquanto; no Windows o cliente remoto funciona e o servidor responde
# not_supported (D-036). Winsock e o gerador aleatório do sistema (BCryptGenRandom) vêm destas bibliotecas.
if(WIN32)
  target_sources(roda_core PRIVATE src/transport/server_unsupported.cpp)
  target_compile_definitions(roda_core PUBLIC _WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(roda_core PUBLIC ws2_32 bcrypt)
else()
  target_sources(roda_core PRIVATE src/transport/server.cpp)
endif()
if(RODA_HAVE_VULKAN)
  target_sources(roda_core PRIVATE backends/vulkan/vulkan_backend.cpp)
  target_include_directories(roda_core PRIVATE ${RODA_VULKAN_INCLUDE_DIR} backends/vulkan)
  target_link_libraries(roda_core PRIVATE ${CMAKE_DL_LIBS})
else()
  target_sources(roda_core PRIVATE backends/vulkan/vulkan_stub.cpp)
endif()
find_package(Threads REQUIRED)
target_link_libraries(roda_core PUBLIC Threads::Threads)
# O núcleo também vai dentro da biblioteca compartilhada (libroda.so): precisa de código independente de posição.
set_target_properties(roda_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---- Biblioteca compartilhada com a API em C (D-021): o que o módulo Python e outros programas carregam ----
add_library(roda_c SHARED src/capi/capi.cpp)
set_target_properties(roda_c PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR})
set_target_properties(roda_c PROPERTIES OUTPUT_NAME roda)
target_link_libraries(roda_c PRIVATE roda_core roda_warnings)
target_include_directories(roda_c PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)

# ---- Versão do código no binário (commit do git, refeito a cada build) ----
set(RODA_BUILD_INFO ${CMAKE_BINARY_DIR}/generated/roda/build_info.hpp)
add_custom_target(roda_build_info
  COMMAND ${CMAKE_COMMAND} -DSRC=${PROJECT_SOURCE_DIR} -DOUT=${RODA_BUILD_INFO}
          "-DCOMPILER=${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}" -DBUILD_TYPE=${CMAKE_BUILD_TYPE}
          -P ${PROJECT_SOURCE_DIR}/tools/build_info.cmake
  BYPRODUCTS ${RODA_BUILD_INFO})

# ---- Interface gráfica (D-037, D-052): opcional; precisa do Dear ImGui em .tools/imgui/ (sh tools/gui.sh setup) ----
option(RODA_BUILD_GUI "Compila o roda-gui (Dear ImGui de .tools/imgui; só o modo --headless)" OFF)
if(RODA_BUILD_GUI)
  set(RODA_IMGUI_DIR "${PROJECT_SOURCE_DIR}/.tools/imgui" CACHE PATH "Pasta do Dear ImGui (o tag fixado por tools/gui.sh)")
  if(NOT EXISTS "${RODA_IMGUI_DIR}/imgui.cpp")
    message(FATAL_ERROR "RODA_BUILD_GUI: falta o Dear ImGui em ${RODA_IMGUI_DIR}: antes, 'sh tools/gui.sh setup' (baixa o tag fixado, sem instalar nada)")
  endif()
  add_library(roda_imgui STATIC ${RODA_IMGUI_DIR}/imgui.cpp ${RODA_IMGUI_DIR}/imgui_draw.cpp ${RODA_IMGUI_DIR}/imgui_tables.cpp ${RODA_IMGUI_DIR}/imgui_widgets.cpp)
  target_include_directories(roda_imgui SYSTEM PUBLIC ${RODA_IMGUI_DIR})  # código de terceiros: sem os avisos do projeto
  add_library(roda_gui_lib STATIC src/gui/gui_model.cpp src/gui/gui_views.cpp src/gui/soft_render.cpp src/cli/util.cpp)
  target_include_directories(roda_gui_lib PUBLIC src/gui src/cli ${CMAKE_BINARY_DIR}/generated)
  target_link_libraries(roda_gui_lib PUBLIC roda_core roda_imgui PRIVATE roda_warnings)
  add_dependencies(roda_gui_lib roda_build_info)
  add_executable(roda-gui src/gui/main.cpp)
  target_link_libraries(roda-gui PRIVATE roda_gui_lib roda_warnings)
endif()

# ---- CLI ----
add_executable(roda src/cli/main.cpp src/cli/util.cpp src/cli/info.cpp src/cli/selftest.cpp src/cli/bench.cpp src/cli/spread.cpp src/cli/matmul_cmd.cpp src/cli/stability.cpp src/cli/split.cpp src/cli/plan.cpp src/cli/model.cpp src/cli/apply.cpp src/cli/power.cpp src/cli/power_probe.cpp
    src/cli/layers.cpp src/cli/serve.cpp)
target_include_directories(roda PRIVATE ${CMAKE_BINARY_DIR}/generated src/cli)
add_dependencies(roda roda_build_info)
target_link_libraries(roda PRIVATE roda_core roda_warnings)

# ---- Programas de medição dos modos de D-023 (examples/): fases de uma multiplicação e MLP com pesos residentes ----
foreach(e gemm_phases mlp_chain)
  add_executable(${e} examples/${e}.cpp)
  target_link_libraries(${e} PRIVATE roda_core roda_warnings)
  set_target_properties(${e} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/examples)
endforeach()

# ---- Instalação (D-025) ----
# Duas formas, com a mesma biblioteca:
#  - `pip install .` (scikit-build-core define SKBUILD): libroda.so dentro do pacote Python `roda`, o programa `roda`
#    (serve, keygen, info) na pasta de executáveis do ambiente, e nada de testes;
#  - `cmake --install`: libroda.so em lib/, roda_c.h em include/roda/, o programa em bin/ e rodaConfig.cmake
#    (find_package(roda) -> roda::roda). A API em C é a fronteira instalada; a de C++ é para quem compila junto.
include(GNUInstallDirs)
if(SKBUILD)
  # Um arquivo só, com o nome que o módulo procura: o formato wheel não guarda atalhos (symlinks), e instalar o alvo
  # deixaria três cópias iguais (libroda.so, .so.0, .so.0.1.0). O ctypes abre pelo caminho; o SONAME não importa aqui.
  install(FILES $<TARGET_FILE:roda_c> DESTINATION roda RENAME libroda.so)
  install(TARGETS roda RUNTIME DESTINATION ${SKBUILD_SCRIPTS_DIR})
  install(DIRECTORY python/roda/ DESTINATION roda FILES_MATCHING PATTERN "*.py" PATTERN "__pycache__" EXCLUDE)
else()
  include(CMakePackageConfigHelpers)
  install(TARGETS roda_c EXPORT rodaTargets LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
          INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(FILES include/roda/roda_c.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/roda)
  install(TARGETS roda RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(EXPORT rodaTargets NAMESPACE roda:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/roda)
  # roda::roda é o nome público; o alvo interno se chama roda_c.
  file(WRITE ${CMAKE_BINARY_DIR}/rodaConfig.cmake
       "include(\"\${CMAKE_CURRENT_LIST_DIR}/rodaTargets.cmake\")\n"
       "if(NOT TARGET roda::roda)\n  add_library(roda::roda ALIAS roda::roda_c)\nendif()\n")
  write_basic_package_version_file(${CMAKE_BINARY_DIR}/rodaConfigVersion.cmake COMPATIBILITY SameMinorVersion)
  install(FILES ${CMAKE_BINARY_DIR}/rodaConfig.cmake ${CMAKE_BINARY_DIR}/rodaConfigVersion.cmake
          DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/roda)
endif()

# ---- Testes ----
include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
