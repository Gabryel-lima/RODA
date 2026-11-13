# spirv_current.cmake — confere que um backends/vulkan/<nome>.spv.inc é o que o
# glslangValidator gera hoje a partir de shaders/<nome>.comp (um teste por shader).
# Entrada: GLSLANG (programa; vazio = pula), SRC (.comp), INC (o embutido), TMP (saída temporária).
# Pula quando não há glslangValidator ou a versão dele é outra (o SPIR-V muda de versão para versão).
# O pulo é a linha "RODA_SKIP:" na saída, que o CTest lê por SKIP_REGULAR_EXPRESSION: `cmake_language(EXIT)`
# só existe a partir do CMake 3.29 e o Ubuntu 24.04 traz o 3.28, onde ele virava falha em vez de pulo.
if(NOT GLSLANG)
  message("RODA_SKIP: glslangValidator não instalado")
  return()
endif()
execute_process(COMMAND ${GLSLANG} -V --target-env vulkan1.0 -x -o ${TMP} ${SRC} RESULT_VARIABLE rc OUTPUT_QUIET)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "glslangValidator falhou (${rc})")
endif()
file(STRINGS ${INC} old_first LIMIT_COUNT 1)
file(STRINGS ${TMP} new_first LIMIT_COUNT 1)
if(NOT old_first STREQUAL new_first)
  message("RODA_SKIP: glslangValidator de outra versão (${new_first} vs ${old_first})")
  return()
endif()
file(READ ${INC} old)
file(READ ${TMP} new)
if(NOT old STREQUAL new)
  message(FATAL_ERROR "${INC} desatualizado: rode `make shaders` e faça commit junto com o .comp")
endif()
