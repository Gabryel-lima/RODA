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
expect(2 bench --repeat 0)
expect(2 bench --repeat 10001)
expect(2 bench --warmup 1001)
expect(2 bench --warmup -1)
expect(2 bench --elements 0)
expect(2 info --repeat 3)                  # opção do bench em outro comando
expect(2 selftest --warmup 1)
expect(2 selftest --json)
expect(1 bench --device nada:0 --repeat 1)
expect(2 spread --tasks 0)
expect(2 spread --tasks 100001)
expect(2 spread --device cpu:0)            # spread usa todos; não tem --device
expect(2 bench --gpu-only)
expect(2 keygen)                           # sem --out
expect(2 serve)                            # sem --key-file
expect(2 serve --key-file x --listen semporta)
expect(2 serve --key-file x --listen 1.2.3.4:70000)
expect(2 serve --key-file x --max-payload-mib 0)
expect(2 serve --key-file x --max-payload-mib 1025)
expect(2 serve --key-file x --max-connections 65)
expect(2 serve --key-file x --remote 1.2.3.4:1)
expect(2 info --remote 1.2.3.4:7700)       # sem --key-file
expect(2 info --remote 1.2.3.4)            # sem porta
expect(2 info --remote 1.2.3.4:0)
expect(2 info --remote ::1:7700)           # IPv6 sem colchetes
expect(2 info --listen 1.2.3.4:5)          # opção do serve em outro comando
expect(1 info --remote 127.0.0.1:9 --key-file /nao/existe)
expect(2 spread --repeat 0)
expect(2 spread --iters 0)
expect(2 spread --iters 65)
expect(2 spread --iters abc)
expect(2 spread --kernel)                           # sem valor
expect(2 spread --kernel conv)                      # valor desconhecido
expect(2 spread --kernel gemm --elements 100)       # --elements e --iters são do saxpy
expect(2 spread --kernel gemm --iters 2)
expect(2 spread --dim 8)                            # --dim precisa de --kernel gemm
expect(2 spread --kernel gemm --dim 0)
expect(2 spread --kernel gemm --dim 1025)
expect(2 spread --kernel gemm --dim 1024 --tasks 2000)   # tarefas x dim x dim x 4 bytes acima de 1 GiB
expect(2 info --kernel gemm)
expect(2 info --dim 4)
expect(2 spread --policy)                           # sem valor
expect(2 spread --policy rapido)                    # valor desconhecido
expect(2 info --policy pull)                        # opção do spread em outro comando
expect(2 spread --tasks 100 --elements 100000000)   # T x N x 4 bytes acima de 1 GiB: a conferência em lote não cabe
expect(2 info --iters 2)                            # opção do spread em outro comando
expect(2 info --remote-timeout-ms 1000)             # sem --remote
expect(2 info --remote 1.2.3.4:1 --key-file x --remote-timeout-ms 499)
expect(2 info --remote 1.2.3.4:1 --key-file x --remote-timeout-ms 600001)
expect(2 serve --key-file x --remote-timeout-ms 1000)
expect(0 spread --tasks 6 --elements 256 --repeat 2)
if(NOT last_out MATCHES "split of 'all'")
  message(FATAL_ERROR "spread sem a divisão do caso conjunto\n${last_out}")
endif()
expect(0 spread --tasks 6 --elements 256 --repeat 1 --policy cost)
if(NOT last_out MATCHES "queue policy of 'all': cost")
  message(FATAL_ERROR "spread --policy cost não chegou ao relatório\n${last_out}")
endif()
expect(0 spread --tasks 6 --elements 256 --repeat 1 --policy pull)
if(NOT last_out MATCHES "queue policy of 'all': pull")
  message(FATAL_ERROR "spread --policy pull sem o relatório\n${last_out}")
endif()
expect(0 spread --tasks 2 --elements 64 --repeat 1 --policy cost --json)
if(NOT last_out MATCHES "\"policy\":\"cost\"")
  message(FATAL_ERROR "spread --json sem a política\n${last_out}")
endif()
expect(0 spread --kernel gemm --dim 4 --tasks 1000 --repeat 1)    # 1000 x 4x4: o orçamento do gemm é dim*dim, não o do saxpy
expect(0 spread --kernel gemm --dim 24 --tasks 4 --repeat 1)
if(NOT last_out MATCHES "gemm 24x24x24")
  message(FATAL_ERROR "spread --kernel gemm sem o relatório\n${last_out}")
endif()
expect(0 spread --kernel gemm --dim 8 --tasks 2 --repeat 1 --json)
if(NOT last_out MATCHES "\"kernel\":\"gemm\"" OR NOT last_out MATCHES "\"dim\":8")
  message(FATAL_ERROR "spread --json sem kernel e dim\n${last_out}")
endif()
# A conferência em lote vale também para o GEMM: resultado estragado tem de sair com 1.
set(ENV{RODA_SPREAD_CORRUPT_TASK} 1)
expect(1 spread --kernel gemm --dim 16 --tasks 3 --repeat 1)
if(NOT last_out MATCHES "FAILED [0-9]+: .*wrong elements")
  message(FATAL_ERROR "spread gemm com resultado estragado não acusou o erro\n${last_out}")
endif()
unset(ENV{RODA_SPREAD_CORRUPT_TASK})
expect(0 spread --tasks 4 --elements 256 --iters 8 --repeat 1)   # várias passadas: a conferência aceita o acúmulo
if(NOT last_out MATCHES "saxpy x8" OR NOT last_out MATCHES "check outside the timing")
  message(FATAL_ERROR "spread sem --iters ou sem a conferência fora da janela\n${last_out}")
endif()
# A conferência em lote tem de pegar um resultado errado (senão um erro viraria 'passou').
set(ENV{RODA_SPREAD_CORRUPT_TASK} 1)
expect(1 spread --tasks 4 --elements 256 --repeat 1)
if(NOT last_out MATCHES "FAILED [0-9]+: .*wrong elements")
  message(FATAL_ERROR "spread com resultado estragado não acusou o erro\n${last_out}")
endif()
unset(ENV{RODA_SPREAD_CORRUPT_TASK})
expect(0 bench --device cpu:0 --elements 64 --repeat 2 --warmup 0)
if(NOT last_out MATCHES "check: PASS")
  message(FATAL_ERROR "bench na cpu sem check: PASS\n${last_out}")
endif()
if(NOT last_out MATCHES "overlap ceiling: [0-9.]+%")
  message(FATAL_ERROR "bench sem o teto de sobreposição\n${last_out}")
endif()
expect(0 bench --device cpu:0 --elements 64 --repeat 2 --warmup 0 --json)
if(NOT last_out MATCHES "\"overlap_ceiling\":")
  message(FATAL_ERROR "bench --json sem overlap_ceiling\n${last_out}")
endif()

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
