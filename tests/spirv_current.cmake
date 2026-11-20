# spirv_current.cmake — confere que um backends/vulkan/<nome>.spv.inc é o que o
# glslangValidator gera hoje a partir de shaders/<nome>.comp (um teste por shader).
# Entrada: PINNED (o glslang fixado de `make glslang`, D-058; vale se o arquivo existe na hora do teste), GLSLANG (o do sistema; vazio = não há),
#          SRC (.comp), INC (o embutido), TMP (saída temporária).
# Com o PINNED existindo, é ele que gera: o carimbo da versão dele diferente do embutido é FALHA (a fixação e os .spv.inc saíram de sincronia),
# não pulo. Sem ele, usa o GLSLANG do sistema e PULA quando não há glslang ou a versão é outra (o SPIR-V muda de versão para versão).
# O pulo é a linha "RODA_SKIP:" na saída, que o CTest lê por SKIP_REGULAR_EXPRESSION: `cmake_language(EXIT)`
# só existe a partir do CMake 3.29 e o Ubuntu 24.04 traz o 3.28, onde ele virava falha em vez de pulo.
if(PINNED AND EXISTS "${PINNED}")
  set(prog "${PINNED}")
  set(pinned_in_use TRUE)
elseif(GLSLANG)
  set(prog "${GLSLANG}")
  set(pinned_in_use FALSE)
else()
  message("RODA_SKIP: glslangValidator não instalado: antes, make glslang ARGS=setup (baixa o glslang fixado para .tools/ sem sudo; D-058)")
  return()
endif()
execute_process(COMMAND ${prog} -V --target-env vulkan1.0 -x -o ${TMP} ${SRC} RESULT_VARIABLE rc OUTPUT_QUIET)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "glslangValidator falhou (${rc})")
endif()
file(STRINGS ${INC} old_first LIMIT_COUNT 1)
file(STRINGS ${TMP} new_first LIMIT_COUNT 1)
if(NOT old_first STREQUAL new_first)
  if(pinned_in_use)
    message(FATAL_ERROR "o glslang fixado (${PINNED}) gera o carimbo '${new_first}' e ${INC} tem '${old_first}': a fixação (tools/glslang.sh) e os .spv.inc saíram de sincronia; rode `make shaders` com o fixado e faça commit (D-058)")
  endif()
  message("RODA_SKIP: glslangValidator de outra versão (${new_first} vs ${old_first}): antes, make glslang ARGS=setup (baixa o glslang fixado para .tools/ sem sudo; D-058)")
  return()
endif()
file(READ ${INC} old)
file(READ ${TMP} new)
if(NOT old STREQUAL new)
  message(FATAL_ERROR "${INC} desatualizado: rode `make shaders` e faça commit junto com o .comp")
endif()
