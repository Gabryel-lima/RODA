# Decisões

Cada decisão: número, data, quem decidiu, o que, por quê, e o que a faria mudar. Decisão nova entra
aqui **antes** de ir para o código. "Proposta" = tomada pelo agente implementador dentro da
liberdade que o plano dá (seção "Documento vivo"); vale até o dono confirmar ou trocar.

## D-001 — C++20 e CMake; Makefile só como atalho (2026-11-03, proposta)

- **O quê:** núcleo e backends em C++20; build pelo CMake (≥ 3.20); o `Makefile` só guarda os
  comandos do dia a dia, como no CharyRick.
- **Por quê:** o plano sugere C++20 pelo ecossistema de baixo nível (Vulkan, CUDA, HIP têm API C/C++).
  `std::format`, `std::span` e `<variant>` evitam dependências externas. CMake acha cabeçalhos e
  compiladores em cada sistema; o Makefile dá o `make help` padrão dos projetos do dono.
- **Mudaria se:** um backend exigir outra linguagem no núcleo (improvável; backends são isolados).

## D-002 — Vulkan é o primeiro backend de GPU (2026-11-03, proposta)

- **O quê:** a primeira API de GPU é o Vulkan compute; HIP, OpenCL e CUDA vêm depois.
- **Por quê:** (fato) o plano manda não forçar ROCm na RX 5700 como primeiro passo e cita o
  Vulkan como caminho portátil. (Fato) uma API só cobre as duas placas: Mesa/RADV na AMD e o driver
  proprietário na NVIDIA expõem Vulkan. (Fato) dá para testar sem GPU com o lavapipe, o que permitiu
  escrever e conferir o backend neste ambiente. (Hipótese, a verificar) a RX 5700 funciona com o
  RADV da distribuição sem instalar nada.
- **Mudaria se:** o selftest falhar na RX 5700 por limitação do RADV, ou a Fase 5 mostrar que a
  inferência em Vulkan é muito mais lenta que em CUDA/HIP para o mesmo modelo.

## D-003 — Loader do Vulkan carregado em tempo de execução (2026-11-03, proposta)

- **O quê:** `dlopen("libvulkan.so.1")` + `vkGetInstanceProcAddr`; a build só precisa dos
  cabeçalhos (`VK_NO_PROTOTYPES`).
- **Por quê:** o mesmo binário abre em máquina sem Vulkan e relata `unavailable` com o motivo
  (regra "não mascarar"), em vez de nem iniciar por falta de biblioteca. Permite testar o caminho de
  "loader ausente" (`RODA_VULKAN_LIBRARY`). Vale para os próximos backends (CUDA driver API, HIP).
- **Custo:** cada função usada precisa entrar na tabela X-macro do backend.

## D-004 — Idiomas (2026-11-03, proposta)

- **O quê:** documentos, comentários e commits em português; saída da CLI e `--help` em inglês;
  mensagens internas de `Status` em português por enquanto.
- **Por quê:** segue o padrão dos outros projetos do dono (texto do programa em inglês para o
  público, documentação em português). Mensagens de `Status` devem ir para o inglês antes de a API
  ser pública; está nas pendências.

## D-005 — Erros sem exceção; teste sem hardware = pulado (2026-11-03, proposta)

- **O quê:** a API pública devolve `Status`/`Result<T>` com `Errc` estável. Teste de dispositivo
  sem hardware sai com 77 (pulado no CTest).
- **Por quê:** falha de GPU é evento esperado e recuperável (seção 7 do plano), não exceção; o
  código estável permite ao scheduler decidir (ex.: `out_of_memory` → outro dispositivo). "Pulado"
  impede que a ausência de hardware vire "passou" na matriz.

## D-006 — Operações síncronas e um command buffer por operação (2026-11-03, proposta)

- **O quê:** `write`, `read` e `saxpy` voltam só depois de terminar (fence com prazo de 10 s).
- **Por quê:** correto e fácil de auditar para provar a Fase 1; a assincronia (filas, sobreposição
  de cópia e computação) só entra na Fase 3, com medição que mostre o ganho.
- **Mudaria se:** a medição da Fase 3 mostrar que a espera domina o tempo.

## D-007 — Ferramentas de análise (REA, Craft Anything) ainda não avaliadas (2026-11-03)

- **O quê:** nada do fluxo depende delas por enquanto.
- **Por quê:** o plano pede verificar estado, licença e modo de execução antes de integrar; isso
  não foi feito nesta etapa (está nas pendências).

## D-008 — Runtime local: fila por dispositivo + fila compartilhada (2026-11-03, proposta)

- **O quê:** `roda::Runtime` tem uma thread por dispositivo. Tarefa com dispositivo explícito vai
  para a fila dele; tarefa "qualquer um" vai para uma fila compartilhada, de onde cada dispositivo
  puxa a próxima que cabe nele quando fica livre.
- **Por quê:** (fato) o plano manda começar por tarefas independentes e atribuição explícita.
  (Inferência) puxar da fila compartilhada equilibra dispositivos de velocidade diferente sem
  modelo de custo: o mais rápido volta antes e pega mais tarefas. Um escalonador com modelo de
  custo (estimar tempo por dispositivo) precisa de medições que ainda não existem.
- **Comportamento definido para falhas (exigência da Fase 3):**
  - `device_lost`/`timeout`: o dispositivo sai do runtime (não pega mais nada); tarefas na fila
    dele falham com `device_lost`; a tarefa que falhou volta para a fila compartilhada se era
    "qualquer um" e ainda tem tentativas (`max_attempts`), excluindo esse dispositivo.
  - `out_of_memory`: mesma regra de nova tentativa, sem tirar o dispositivo do runtime.
  - Tarefa que nenhum dispositivo saudável pode rodar (memória acima de todo orçamento, todos
    excluídos) falha na hora com `not_supported`/`unavailable`, em vez de esperar para sempre.
  - Exceção lançada pela tarefa vira `internal`; a thread continua.
- **Limite conhecido:** o dispositivo lento pode pegar a última tarefa e atrasar o fim (cauda).
  Medir com `roda spread` antes de inventar remédio.
- **Mudaria se:** as medições da Fase 3/5 mostrarem que a cauda domina; aí entra estimativa de
  custo ou duplicação da última tarefa.
