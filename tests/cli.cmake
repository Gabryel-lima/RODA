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
expect(2 serve --key-file x --idle-timeout-s 86401)
expect(2 serve --key-file x --idle-timeout-s nunca)
expect(2 info --idle-timeout-s 5)         # só vale no serve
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
expect(2 bench --kernel)                            # sem valor
expect(2 bench --kernel conv)
expect(2 bench --kernel gemm --elements 100)        # --elements é do saxpy
expect(2 bench --dim 8)                             # --dim precisa de --kernel gemm
expect(2 bench --kernel gemm --dim 0)
expect(2 bench --kernel gemm --dim 1025)
expect(2 bench --kernel gemm --iters 2)             # --iters não existe no bench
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
# Rótulo de hardware (H-020): selftest e split dizem o que cada dispositivo é, não só o nome.
expect(0 selftest --device cpu:0 --elements 64)
if(NOT last_out MATCHES "PASS cpu:0[^\n]*\n +\\(CPU, ")
  message(FATAL_ERROR "selftest sem a linha 'o que é' do dispositivo\n${last_out}")
endif()
expect(0 split --elements 64 --repeat 1)
if(NOT last_out MATCHES "cpu:0 [^\n]*\n +\\(CPU, ")
  message(FATAL_ERROR "split sem a linha 'o que é' do dispositivo\n${last_out}")
endif()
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
# --policy hedge (D-032): a duplicação liga só no caso conjunto; o relatório diz a política e as duplicatas (podem ser zero:
# duplicar depende de um dispositivo ocioso com média melhor), e o resultado continua conferido. Que a conferência lê a tentativa
# vencedora está no cli_util (com dispositivos falsos e portão), não aqui.
expect(0 spread --tasks 12 --elements 256 --repeat 2 --policy hedge)
if(NOT last_out MATCHES "queue policy of 'all': hedge" OR NOT last_out MATCHES "duplicates in 'all' \\(last run\\):")
  message(FATAL_ERROR "spread --policy hedge sem a política ou sem a linha das duplicatas\n${last_out}")
endif()
expect(0 spread --tasks 4 --elements 64 --repeat 1 --policy hedge --json)
if(NOT last_out MATCHES "\"policy\":\"hedge\"" OR NOT last_out MATCHES "\"hedges_started\":[0-9]+,\"hedges_lost\":[0-9]+")
  message(FATAL_ERROR "spread --policy hedge --json sem a política ou sem os contadores\n${last_out}")
endif()
expect(0 spread --tasks 4 --elements 64 --repeat 1 --policy pull)
if(last_out MATCHES "duplicates in 'all'")
  message(FATAL_ERROR "spread sem --policy hedge não deveria falar de duplicatas\n${last_out}")
endif()
set(ENV{RODA_SPREAD_CORRUPT_TASK} 1)
execute_process(COMMAND ${RODA} spread --tasks 4 --elements 64 --repeat 1 --policy hedge RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_QUIET)
unset(ENV{RODA_SPREAD_CORRUPT_TASK})
if(NOT rc EQUAL 1)
  message(FATAL_ERROR "spread --policy hedge com um resultado estragado deveria sair com 1, saiu com ${rc}\n${out}")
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
# Dispositivo que não anuncia o gemm tem de aparecer como pulado, em voz alta, e fora do caso conjunto: nunca como
# falha das tarefas dos outros, nem como sucesso silencioso. RODA_VULKAN_NO_GEMM tira a capacidade do Vulkan.
execute_process(COMMAND ${RODA} info OUTPUT_VARIABLE info_out ERROR_QUIET)
if(info_out MATCHES "vulkan:0")
  if(last_out MATCHES "SKIPPED" OR NOT last_out MATCHES "vulkan:0 +[0-9.]+ \\+-")
    message(FATAL_ERROR "vulkan:0 implementa o gemm e deveria ter rodado o caso dele\n${last_out}")
  endif()
  set(ENV{RODA_VULKAN_NO_GEMM} 1)
  expect(0 spread --kernel gemm --dim 24 --tasks 40 --repeat 1)
  if(NOT last_out MATCHES "vulkan:0 +SKIPPED" OR last_out MATCHES "vulkan:0=[1-9]")
    message(FATAL_ERROR "vulkan:0 sem gemm deveria estar SKIPPED e fora do 'all'\n${last_out}")
  endif()
  expect(0 info)
  if(NOT last_out MATCHES "reduce_sum=yes gemm=no")
    message(FATAL_ERROR "roda info não mostrou o gemm desligado\n${last_out}")
  endif()
  unset(ENV{RODA_VULKAN_NO_GEMM})
  # Meia precisão (D-026): a mesma variável própria tira só o fp16 e o bf16 do Vulkan; o cpu:0 continua com os dois.
  set(ENV{RODA_VULKAN_NO_GEMM_HALF} 1)
  expect(0 info --json)
  if(NOT last_out MATCHES "\"backend\":\"vulkan\"[^}]*\"gemm_f16\":false,\"gemm_bf16\":false")
    message(FATAL_ERROR "RODA_VULKAN_NO_GEMM_HALF não tirou o fp16 e o bf16 do vulkan\n${last_out}")
  endif()
  if(NOT last_out MATCHES "\"backend\":\"cpu\"[^}]*\"gemm_f16\":true,\"gemm_bf16\":true")
    message(FATAL_ERROR "o cpu:0 deveria manter o fp16 e o bf16\n${last_out}")
  endif()
  unset(ENV{RODA_VULKAN_NO_GEMM_HALF})
  # Camada densa (D-034): a variável própria tira só o dense do Vulkan; o cpu:0 continua com ele.
  expect(0 info --json)
  if(NOT last_out MATCHES "\"backend\":\"vulkan\"[^}]*\"dense\":true")
    message(FATAL_ERROR "o vulkan deveria anunciar o dense\n${last_out}")
  endif()
  set(ENV{RODA_VULKAN_NO_DENSE} 1)
  expect(0 info --json)
  if(NOT last_out MATCHES "\"backend\":\"vulkan\"[^}]*\"dense\":false")
    message(FATAL_ERROR "RODA_VULKAN_NO_DENSE não tirou o dense do vulkan\n${last_out}")
  endif()
  if(NOT last_out MATCHES "\"backend\":\"cpu\"[^}]*\"dense\":true")
    message(FATAL_ERROR "o cpu:0 deveria manter o dense\n${last_out}")
  endif()
  unset(ENV{RODA_VULKAN_NO_DENSE})
  # Leitura no Vulkan (H-013, D-031): um buffer mapeado SEM cache de CPU (a VRAM mapeada do RADV) nunca é lido direto do
  # mapeamento; a leitura vai por um intermediário. O log de depuração diz qual caminho cada leitura tomou. Só vale para um
  # dispositivo que mapeia os buffers; os que sempre usam staging não têm o caminho direto.
  execute_process(COMMAND ${RODA} --log debug selftest --device vulkan:0 --elements 1000
                  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE plain_log)
  if(plain_log MATCHES "mapeado com cache")
    if(NOT plain_log MATCHES "leitura de [0-9]+ bytes direto do mapeamento")
      message(FATAL_ERROR "buffer mapeado com cache deveria ser lido direto do mapeamento\n${plain_log}")
    endif()
    set(ENV{RODA_VULKAN_ASSUME_WRITE_COMBINED} 1)
    execute_process(COMMAND ${RODA} --log debug selftest --device vulkan:0 --elements 1000
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE wc_log)
    unset(ENV{RODA_VULKAN_ASSUME_WRITE_COMBINED})
    if(NOT rc EQUAL 0 OR NOT out MATCHES "PASS vulkan:0")
      message(FATAL_ERROR "selftest com RODA_VULKAN_ASSUME_WRITE_COMBINED falhou (rc=${rc})\n${out}${wc_log}")
    endif()
    if(NOT wc_log MATCHES "mapeado sem cache")
      message(FATAL_ERROR "RODA_VULKAN_ASSUME_WRITE_COMBINED não tirou o cache dos buffers mapeados\n${wc_log}")
    endif()
    if(wc_log MATCHES "direto do mapeamento")
      message(FATAL_ERROR "leitura direta de um mapeamento sem cache (o defeito de H-013 voltou)\n${wc_log}")
    endif()
    if(NOT wc_log MATCHES "leitura de [0-9]+ bytes por intermediário")
      message(FATAL_ERROR "nenhuma leitura passou pelo intermediário\n${wc_log}")
    endif()
  endif()
endif()
expect(0 info)
if(NOT last_out MATCHES "operations: saxpy=yes reduce_sum=yes gemm=yes gemm_f16=yes gemm_bf16=yes dense=yes")
  message(FATAL_ERROR "roda info sem a linha de operações (cpu:0 tem todas, inclusive meia precisão e a camada densa)\n${last_out}")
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
# bench --kernel gemm (H-021): três fases, GFLOP/s no compute e conferência contra a referência em double.
expect(0 bench --device cpu:0 --kernel gemm --dim 16 --repeat 2 --warmup 1)
if(NOT last_out MATCHES "bench gemm: 16x16x16" OR NOT last_out MATCHES "compute [^\n]*GFLOP/s" OR NOT last_out MATCHES "check: PASS")
  message(FATAL_ERROR "bench gemm sem cabeçalho, GFLOP/s ou conferência\n${last_out}")
endif()
if(last_out MATCHES "compute [^\n]*GB/s")
  message(FATAL_ERROR "bench gemm: o compute não deve imprimir GB/s\n${last_out}")
endif()
expect(0 bench --device cpu:0 --kernel gemm --dim 8 --repeat 2 --warmup 0 --json)
if(NOT last_out MATCHES "\"kernel\":\"gemm\"" OR NOT last_out MATCHES "\"dim\":8" OR last_out MATCHES "\"elements\"" OR NOT last_out MATCHES "\"gflop_per_s\"")
  message(FATAL_ERROR "bench gemm --json sem kernel, dim ou gflop_per_s\n${last_out}")
endif()
# A conferência do bench tem de pegar um resultado errado, nos dois kernels (senão um erro viraria 'passou').
set(ENV{RODA_BENCH_CORRUPT_RESULT} 1)
expect(1 bench --device cpu:0 --kernel gemm --dim 16 --repeat 1 --warmup 0)
if(NOT last_out MATCHES "check: FAIL")
  message(FATAL_ERROR "bench gemm com resultado estragado não acusou o erro\n${last_out}")
endif()
expect(1 bench --device cpu:0 --elements 64 --repeat 1 --warmup 0)
if(NOT last_out MATCHES "check: FAIL")
  message(FATAL_ERROR "bench saxpy com resultado estragado não acusou o erro\n${last_out}")
endif()
unset(ENV{RODA_BENCH_CORRUPT_RESULT})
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
# split: faixas, montagem de vários pedaços (mesmo dispositivo, em rodízio) e a conferência do resultado montado.
expect(2 split --parts 0)
expect(2 split --parts 65)
expect(2 split --weights rapido)
expect(2 split --weights)
expect(2 split --elements 0)
expect(2 split --repeat 0)
# reconexão da sessão remota (D-022): faixa, e só vale com --remote.
expect(2 --reconnect-s 3601 info)
expect(2 --reconnect-s x info)
expect(2 --reconnect-s)
expect(2 --reconnect-s 5 info)                     # sem --remote
# layers (modo 3): larguras e faixas; o corte entre dois dispositivos é conferido em test_layered (aqui o número de dispositivos varia por máquina).
expect(2 layers)
expect(2 layers --widths 8)
expect(2 layers --widths 8,x)
expect(2 layers --widths 8,0,4)
expect(2 layers --widths 8,4 --rows 0)
expect(2 layers --widths 8,4 --micro-rows 0)
expect(2 layers --widths 8,4 --device-mib 0)
expect(2 info --widths 4,4)
expect(2 info --device-mib 4)
expect(0 layers --widths 16,32,8 --rows 20)
if(NOT last_out MATCHES "Layer split: 2 layer\\(s\\)" OR NOT last_out MATCHES "checked against a host reference: max relative error")
  message(FATAL_ERROR "layers sem o corte e a conferência\n${last_out}")
endif()
expect(0 layers --widths 16,32,8 --rows 20 --json)
if(NOT last_out MATCHES "\"verified\":true" OR NOT last_out MATCHES "\"stages\":\\[")
  message(FATAL_ERROR "layers --json sem a forma esperada\n${last_out}")
endif()
set(ENV{RODA_LAYERS_CORRUPT_RESULT} 1)
expect(1 layers --widths 16,32,8 --rows 20)                         # resultado estragado: a conferência com a referência tem de acusar
if(NOT last_out MATCHES "TOO HIGH")
  message(FATAL_ERROR "layers com resultado estragado não acusou a diferença\n${last_out}")
endif()
unset(ENV{RODA_LAYERS_CORRUPT_RESULT})
expect(1 layers --widths 1024,1024,1024 --rows 8 --device-mib 1)   # não cabe em dispositivo nenhum: sai 1 e diz o que fazer
expect(1 layers --widths 65536,65536 --rows 1)                      # 16 GiB de pesos: recusado antes de gerar
# modelos no servidor (D-044): faixas e usos errados; o envio de verdade é conferido em tools_model_put_e2e.
expect(2 model-put)                                # sem --file
expect(2 model-put --file)
expect(2 model-put --name)
expect(2 model-put --file x.bin)                   # sem --remote
expect(2 info --file x)                            # opção do model-put em outro comando
expect(2 info --name x)
expect(2 plan --remote-model)
expect(1 plan --remote-model m --stage a:1:1:once) # sem --remote: sai 1 dizendo o que falta
expect(2 serve --key-file x --max-model-gib 0)
expect(2 serve --key-file x --max-model-gib 1025)
expect(2 serve --key-file x --model-quota-gib 16385)
expect(2 apply)                                      # sem --stage
expect(2 apply --stage a:1:1:loop --model b=x.bin)   # estágio desconhecido
expect(2 apply --stage a:1:1:loop --model x.bin)     # sem STAGE=
expect(2 apply --stage a:1:1:loop --model =x.bin)    # estágio vazio
expect(2 apply --stage a:1:1:loop --model a=)        # arquivo vazio
expect(2 apply --stage a:1:1:loop --local-mib 0)
expect(2 plan --stage a:1:1:loop --local-mib 0)
expect(2 plan --stage a:1:1:loop --force)            # opção do apply em outro comando
expect(2 plan --stage a:1:1:loop --dry-run)
expect(2 plan --stage a:1:1:loop --model a=x.bin)
expect(2 apply --stage a:1:1:loop --measure)         # o apply sempre mede: a opção não existe nele
expect(2 serve --key-file x --model-quota-gib abc)
expect(2 model-put --file x.bin --no-resume)         # sem --remote
expect(2 info --no-resume)                           # opção do model-put em outro comando
expect(2 info --model-quota-gib 1)                   # opção do serve em outro comando
expect(2 serve --key-file x --model-dir)
expect(2 info --model-dir x)
# plan (D-042): formato do --stage, faixas, nome repetido (erro da biblioteca: sai 1) e a forma da saída. Os dispositivos variam por máquina: confere só a forma.
expect(2 plan)
expect(2 plan --stage)
expect(2 plan --stage a:1:1)
expect(2 plan --stage a:1:1:twice)
expect(2 plan --stage a:x:1:once)
expect(2 plan --stage a:1048577:1:once)
expect(2 plan --stage ruim/nome:1:1:once)
expect(2 plan --stage a:1:1:once --link-mib-s 0)
expect(2 plan --stage a:1:1:once --link-mib-s 1000001)
expect(2 plan --link-mib-s 5)                      # sem estágio
expect(2 info --stage a:1:1:once)                  # opção do plan em outro comando
expect(2 info --measure)                           # idem
set(ENV{RODA_MEASURE_GEMM_DIM} 64)                     # só os testes: um GEMM pequeno (sob o TSan o de 1024 leva minutos); a forma da saída é a mesma
expect(0 plan --measure --stage w:10:1:loop)       # mede de verdade (GEMM e escrita): confere só a forma
if(NOT last_out MATCHES "[0-9.]+ GFLOP/s, [0-9]+ MiB/s host to device")
  message(FATAL_ERROR "plan --measure sem a velocidade e a banda medidas\n${last_out}")
endif()
expect(0 plan --measure --stage w:1000000:1:loop)   # não cabe e passa da RAM: o tempo é um piso, porque o disco não foi dado
unset(ENV{RODA_MEASURE_GEMM_DIM})
if(NOT last_out MATCHES "at least ~[0-9.]+ s per run: these weights exceed this machine's RAM, so they come from disk, whose speed was not given")
  message(FATAL_ERROR "plan --measure não disse que o disco limita mais e não foi medido\n${last_out}")
endif()
expect(0 plan --disk-mib-s 100 --stage w:1000000:1:loop)   # disco dado à mão
if(NOT last_out MATCHES "Disk read: 100 MiB/s \\(given\\)" OR NOT last_out MATCHES "read from disk and written to the device")
  message(FATAL_ERROR "plan --disk-mib-s não usou o disco dado\n${last_out}")
endif()
set(disk_model "${CMAKE_CURRENT_BINARY_DIR}/roda-cli-disk-model.bin")
string(REPEAT "x" 3145728 disk_content)
file(WRITE "${disk_model}" "${disk_content}")
expect(0 plan --disk-path "${disk_model}" --stage w:1000000:1:loop)   # mede a leitura de um arquivo de 3 MiB
if(NOT last_out MATCHES "Disk read: [0-9]+ MiB/s \\(1 window" OR NOT last_out MATCHES "best-effort basis")
  message(FATAL_ERROR "plan --disk-path não mediu o disco\n${last_out}")
endif()
file(REMOVE "${disk_model}")
expect(1 plan --disk-path /nao/existe/modelo.gguf --stage w:1:1:loop)   # arquivo que não existe: erro com o passo seguinte
expect(2 plan --disk-mib-s 0 --stage w:1:1:loop)
expect(2 plan --disk-mib-s 1000001 --stage w:1:1:loop)
expect(2 plan --disk-path)
expect(2 info --disk-path x)
expect(1 plan --stage a:1:1:once --stage a:1:1:loop)
expect(0 plan --stage enc:1:1:once:1 --stage dit:2:1:loop)
if(NOT last_out MATCHES "Plan: memory and bytes moved only" OR NOT last_out MATCHES "enc +once +-> +[a-z0-9:]+ +fits" OR NOT last_out MATCHES "dit +loop +-> +[a-z0-9:]+ +fits")
  message(FATAL_ERROR "plan sem a forma esperada\n${last_out}")
endif()
expect(0 plan --stage grande:1000000:1:loop --json)     # 1 000 000 MiB não cabe em dispositivo nenhum: o plano diz, não finge
if(NOT last_out MATCHES "\"fits\":false" OR NOT last_out MATCHES "\"streamed_bytes_per_run\":[1-9]")
  message(FATAL_ERROR "plan não disse que o estágio gigante não cabe\n${last_out}")
endif()
expect(2 info --parts 2)                           # opção do split em outro comando
expect(2 spread --weights equal)
expect(0 split --elements 1000 --parts 3 --repeat 2)
# Os limites dependem de quantos dispositivos há (1: terços; 2: o rodízio dá 250/500/250): confere só a forma.
if(NOT last_out MATCHES "cut into 3 contiguous piece" OR NOT last_out MATCHES "pieces: +cpu:0=\\[0,[0-9]+\\)" OR NOT last_out MATCHES ",1000\\)")
  message(FATAL_ERROR "split sem os 3 pedaços esperados\n${last_out}")
endif()
expect(0 split --elements 1000 --parts 4 --weights speed --repeat 1 --json)
if(NOT last_out MATCHES "\"parts\":4" OR NOT last_out MATCHES "\"weights\":\"speed\"")
  message(FATAL_ERROR "split --json sem parts/weights\n${last_out}")
endif()
# O resultado montado é conferido: um pedaço estragado tem de sair com 1 (senão um erro viraria 'passou').
set(ENV{RODA_SPLIT_CORRUPT_PIECE} 1)
expect(1 split --elements 1000 --parts 3 --repeat 1)
if(NOT last_out MATCHES "FAILED [0-9]+: .*wrong elements after assembling")
  message(FATAL_ERROR "split com pedaço estragado não acusou o erro\n${last_out}")
endif()
unset(ENV{RODA_SPLIT_CORRUPT_PIECE})
# stability: faixas, laço na CPU, sensores de uma árvore de sysfs falsa e a contagem de erros.
expect(2 stability --seconds 0)
expect(2 stability --seconds 86401)
expect(2 stability --seconds abc)
expect(2 stability --elements 0)
expect(2 info --seconds 5)                         # opção do stability em outro comando
expect(1 stability --device nada:0 --seconds 1)
set(fake_sys "${CMAKE_CURRENT_BINARY_DIR}/fake-sys")
file(REMOVE_RECURSE "${fake_sys}")
file(WRITE "${fake_sys}/class/hwmon/hwmon0/name" "amdgpu\n")
file(WRITE "${fake_sys}/class/hwmon/hwmon0/temp1_input" "65500\n")
file(WRITE "${fake_sys}/class/drm/card0/device/pp_dpm_sclk" "0: 300Mhz\n1: 1200Mhz *\n")
# Energia no `info` (D-050), com uma árvore de sysfs falsa: AMD em "auto" (mostra o comando e o desfazer), AMD em "high" (nada a subir) e Intel com o teto abaixo do máximo.
set(power_sys "${CMAKE_CURRENT_BINARY_DIR}/fake-power-sys")
file(REMOVE_RECURSE "${power_sys}")
file(WRITE "${power_sys}/class/drm/card0/device/vendor" "0x1002\n")
file(WRITE "${power_sys}/class/drm/card0/device/power_dpm_force_performance_level" "auto\n")
file(WRITE "${power_sys}/class/drm/card1/device/vendor" "0x1002\n")
file(WRITE "${power_sys}/class/drm/card1/device/power_dpm_force_performance_level" "high\n")
file(WRITE "${power_sys}/class/drm/card2/device/vendor" "0x8086\n")
file(WRITE "${power_sys}/class/drm/card2/gt_max_freq_mhz" "800\n")
file(WRITE "${power_sys}/class/drm/card2/gt_RP0_freq_mhz" "1100\n")
file(WRITE "${power_sys}/class/drm/card2/gt_cur_freq_mhz" "300\n")
file(WRITE "${power_sys}/class/drm/card0-HDMI-A-1/status" "connected\n") # saída de vídeo: não é uma placa
file(WRITE "${power_sys}/class/drm/card0-HDMI-A-1/device/vendor" "0x1002\n") # com arquivos que a fariam parecer uma placa AMD, se fosse lida
file(WRITE "${power_sys}/class/drm/card0-HDMI-A-1/device/power_dpm_force_performance_level" "low\n")
set(ENV{RODA_SYSFS_ROOT} "${power_sys}")
expect(0 --log error info)
if(NOT last_out MATCHES "Power \\(read only" OR NOT last_out MATCHES "card0 \\(AMD, amdgpu\\)[^\n]*\n[^\n]*power_dpm_force_performance_level = auto\n[^\n]*at maximum: no\n[^\n]*raise: echo high \\| sudo tee [^\n]*card0/device/power_dpm_force_performance_level\n[^\n]*undo:  echo auto \\|")
  message(FATAL_ERROR "info sem o aviso de energia da AMD em auto\n${last_out}")
endif()
if(NOT last_out MATCHES "card1 \\(AMD, amdgpu\\)[^\n]*\n[^\n]*= high\n[^\n]*at maximum: yes\n[^\n]*basis:")
  message(FATAL_ERROR "info sem a AMD em high como 'yes'\n${last_out}")
endif()
if(NOT last_out MATCHES "card2 \\(Intel, i915\\)[^\n]*\n[^\n]*cap 800 MHz[^\n]*\n[^\n]*at maximum: no\n[^\n]*raise: echo 1100 \\| sudo tee [^\n]*card2/gt_max_freq_mhz")
  message(FATAL_ERROR "info sem o teto da Intel\n${last_out}")
endif()
if(last_out MATCHES "HDMI")
  message(FATAL_ERROR "info tratou uma saída de vídeo como placa\n${last_out}")
endif()
expect(0 --log error info --json)
if(NOT last_out MATCHES "\"power\":\\[\\{\"device\":\"card0 \\(AMD, amdgpu\\)\",\"state\":\"[^\"]*\",\"at_max\":\"no\",\"raise\":\"echo high \\| sudo tee")
  message(FATAL_ERROR "info --json sem o bloco power\n${last_out}")
endif()
unset(ENV{RODA_SYSFS_ROOT})
set(ENV{RODA_SYSFS_ROOT} "${fake_sys}")
expect(0 stability --device cpu:0 --seconds 1 --elements 4096)
if(NOT last_out MATCHES "errors: 0" OR NOT last_out MATCHES "hwmon/amdgpu/temp1 +min 65.5" OR NOT last_out MATCHES "drm/card0/sclk +min 1200")
  message(FATAL_ERROR "stability sem erros/sensores esperados\n${last_out}")
endif()
expect(0 stability --device cpu:0 --seconds 1 --elements 4096 --json)
if(NOT last_out MATCHES "\"errors\":0" OR NOT last_out MATCHES "\"name\":\"hwmon/amdgpu/temp1\"")
  message(FATAL_ERROR "stability --json sem erros/sensores\n${last_out}")
endif()
# A conferência de cada iteração tem de pegar um resultado estragado (senão um erro viraria 'passou').
set(ENV{RODA_STABILITY_CORRUPT_ITER} 2)
expect(1 stability --device cpu:0 --seconds 1 --elements 4096)
if(NOT last_out MATCHES "errors: 1" OR NOT last_out MATCHES "first error: .*wrong elements")
  message(FATAL_ERROR "stability com iteração estragada não contou o erro\n${last_out}")
endif()
unset(ENV{RODA_STABILITY_CORRUPT_ITER})
unset(ENV{RODA_SYSFS_ROOT})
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

# Regra de precedência (D-041): quando falta um passo anterior, o erro diz QUAL rodar antes e por quê.
# Chave que não existe: sai com 1 e manda copiar a chave do servidor ou criar uma com keygen.
execute_process(COMMAND ${RODA} --remote 127.0.0.1:9 --key-file ${ROOT}/nao-existe.key info
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 1 OR NOT err MATCHES "before this, put the SAME key file" OR NOT err MATCHES "roda keygen --out PATH")
  message(FATAL_ERROR "chave ausente sem dizer o passo anterior (saiu ${rc})\n${err}")
endif()
# Servidor que não responde (porta 9, discard: nada escuta): a dica aponta o servidor do outro lado e o make link-remote.
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/cli-hint.key "0000000000000000000000000000000000000000000000000000000000000000\n")
execute_process(COMMAND ${RODA} --log error --remote 127.0.0.1:9 --key-file ${CMAKE_CURRENT_BINARY_DIR}/cli-hint.key info
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT err MATCHES "hint: remote is not serving: start the server on the other machine first" OR NOT err MATCHES "make link-remote")
  message(FATAL_ERROR "servidor fora do ar sem a dica do passo anterior (saiu ${rc})\n${err}")
endif()
