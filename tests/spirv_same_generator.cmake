# spirv_same_generator.cmake — confere que todos os backends/vulkan/<nome>.spv.inc vêm da MESMA versão do glslang.
# Entrada: INCS (lista, separada por ';', dos .spv.inc embutidos).
# Por que existe: o teste vulkan_spirv_current_<shader> só confere um shader quando o glslang da máquina é da versão que o gerou
# e pula nas outras. Se os embutidos vierem de versões diferentes, nenhuma máquina confere os cinco de uma vez. Este teste não
# depende de glslang instalado: lê a primeira linha de cada arquivo (o glslang grava ali a versão: `// 1115.1.0`).
set(first "")
set(first_file "")
foreach(inc ${INCS})
  file(STRINGS ${inc} line LIMIT_COUNT 1)
  if(first_file STREQUAL "")
    set(first "${line}")
    set(first_file ${inc})
  elseif(NOT line STREQUAL first)
    message(FATAL_ERROR "SPIR-V de versões diferentes do glslang: ${first_file} (${first}) e ${inc} (${line}). Rode `make shaders` com um só glslang e faça commit de todos os .spv.inc juntos.")
  endif()
endforeach()
