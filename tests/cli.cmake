# cli.cmake — casos da linha de comando do `roda`: ajuda, versão, uso errado (sai com 2
# e mostra Usage:), id inexistente (sai com 1) e "toda opção lida no main.cpp aparece no --help".
# Entrada: RODA (binário), SRC (src/cli/main.cpp), ROOT (raiz do projeto).

function(expect code)
  execute_process(COMMAND ${RODA} ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT rc EQUAL code)
    message(FATAL_ERROR "roda ${ARGN}: saiu com ${rc}, esperado ${code}\n${out}${err}")
  endif()
  if(code EQUAL 2 AND NOT err MATCHES "Usage:")
    message(FATAL_ERROR "roda ${ARGN}: uso errado sem mostrar Usage:\n${err}")
  endif()
  set(last_out "${out}" PARENT_SCOPE)
endfunction()

expect(0 --help)
set(help "${last_out}")
expect(0 --version)
if(NOT last_out MATCHES "^roda [0-9]+\\.[0-9]+\\.[0-9]+")
  message(FATAL_ERROR "--version sem número: ${last_out}")
endif()
expect(2)                                  # sem comando
expect(2 frobnicate)                       # comando desconhecido
expect(2 info --bogus)
expect(2 info --elements 5)                # opção de outro comando
expect(2 --log verbose info)
expect(2 --log)
expect(2 selftest --elements 0)
expect(2 selftest --elements 268435457)
expect(2 selftest --elements -3)
expect(2 selftest --elements 12abc)
expect(2 selftest --device)
expect(1 selftest --device nada:7 --elements 1)
expect(0 --log error info)

# Toda opção longa citada no main.cpp ("--algo") precisa estar no texto do --help.
file(READ ${SRC} src)
string(REGEX MATCHALL "\"--[a-z][a-z-]*" opts "${src}")
list(REMOVE_DUPLICATES opts)
foreach(o IN LISTS opts)
  string(SUBSTRING "${o}" 1 -1 o)
  string(FIND "${help}" "${o}" pos)
  if(pos EQUAL -1)
    message(FATAL_ERROR "opção ${o} é lida no main.cpp mas não aparece no --help")
  endif()
endforeach()
# E toda variável RODA_* lida no código aparece no --help.
file(GLOB_RECURSE code ${ROOT}/src/*.cpp ${ROOT}/backends/*.cpp)
foreach(f IN LISTS code)
  file(READ ${f} txt)
  string(REGEX MATCHALL "getenv\\(\"RODA_[A-Z_]+\"|env_flag\\(\"RODA_[A-Z_]+\"" vars "${txt}")
  foreach(v IN LISTS vars)
    string(REGEX REPLACE ".*\"(RODA_[A-Z_]+)\"" "\\1" v "${v}")
    string(FIND "${help}" "${v}" pos)
    if(pos EQUAL -1)
      message(FATAL_ERROR "variável ${v} é lida em ${f} mas não aparece no --help")
    endif()
  endforeach()
endforeach()
