# RODA — Plano de projeto para orquestração de GPUs heterogêneas

**Versão:** 2.10  
**Data:** 2026-11-14  
**Status:** em implementação (Fases 0 a 4 com o que dá para fazer sem as máquinas do dono); o to-do vivo está em `docs/PENDENCIAS.md`  
**Hardware inicial:** AMD Radeon RX 5700 (8 GB VRAM) + NVIDIA RTX 4050 Laptop (6 GB VRAM)

> **Documento vivo:** este plano não é uma especificação imutável. O agente implementador pode revisar, reorganizar, substituir ferramentas, alterar prioridades e ajustar o escopo quando evidências técnicas justificarem a mudança. Alterações relevantes devem registrar motivação, efeitos esperados, testes e riscos. Mudanças que afetem kernel, drivers, firmware, bibliotecas do sistema ou dados do usuário exigem aprovação humana explícita.

## 1. Visão do projeto

O RODA pretende oferecer uma interface consistente para coordenar aceleradores heterogêneos — inicialmente AMD e NVIDIA — em tarefas de computação e inferência, localmente ou por rede.

A primeira meta é construir um **runtime próprio** que distribua tarefas entre dispositivos compatíveis. Fazer qualquer aplicativo existente enxergar duas placas como uma única GPU física é muito mais complexo: exige compatibilidade com APIs, runtimes, memória, sincronização e drivers específicos. Essa possibilidade fica para uma fase posterior e com uma aplicação-alvo definida.

### Escopo e público (D-013, proposta)

Objetivo principal: **aprender com rigor**; o produto público é bônus. O escopo é orquestrar por **APIs públicas** (Vulkan primeiro), sem modificar driver, kernel ou firmware. "Suporte" aqui significa uma linha da matriz de hardware com teste rodado naquele hardware, não suporte oficial do fabricante. A carga-alvo provisória é **tarefas independentes e genéricas**; inferência de modelo existe em outras ferramentas (por exemplo, llama.cpp com Vulkan e RPC) e só entra no caminho crítico se o dono a escolher, comparando antes com elas.

### Objetivos
- Detectar dispositivos e suas capacidades.
- Selecionar backends adequados.
- Executar computação e inferência em GPUs AMD e NVIDIA.
- Gerenciar buffers, transferências e limites de VRAM.
- Coordenar tarefas locais e remotas.
- Expor uma API comum, com logs, métricas, diagnóstico e recuperação.
- Manter um projeto público, modular, documentado e extensível.

### Limites que precisam ficar explícitos
- 8 GB + 6 GB não viram automaticamente um bloco contíguo de 14 GB.
- Nem toda operação de um modelo pode ser dividida com eficiência.
- Ethernet e Wi-Fi têm custos de latência e transferência muito superiores aos de conexões internas da GPU.
- A compatibilidade da RX 5700 com uma versão específica de ROCm precisa ser verificada, não presumida.
- Suporte a uma API não garante desempenho equivalente entre dispositivos.

## 2. Hardware e cenários

| Dispositivo | Caminhos a investigar | Memória |
|---|---|---:|
| AMD Radeon RX 5700 (RDNA 1 / Navi 10) | Vulkan, OpenCL, ROCm/HIP conforme compatibilidade | 8 GB |
| NVIDIA RTX 4050 Laptop | CUDA; Vulkan quando útil | 6 GB |

Cenários de conexão:
1. **Local:** dispositivos no mesmo computador, quando hardware e sistema permitirem.
2. **Ethernet:** desktop e notebook por rede cabeada.
3. **Wi-Fi:** desktop e notebook sem fio.

Validar Ethernet antes de Wi-Fi para reduzir variáveis. Em rede, a transferência de dados pode anular o ganho da computação distribuída.

## 3. Ferramentas de análise assistida

Repositórios a avaliar:
- REA: https://github.com/morluto/rea
- Craft Anything: https://github.com/storytold/craft-anything

Antes de integrá-los ao fluxo, o agente deve verificar o estado atual dos repositórios, capacidades, limitações, dependências, licença e modo de execução. Essas ferramentas são auxiliares, não fontes infalíveis.

### Regras para agentes
1. Ler código e documentação antes de propor mudanças.
2. Separar fatos observados, inferências e hipóteses não testadas.
3. Explicar a evidência que sustenta cada decisão técnica.
4. Fazer alterações pequenas, isoladas e revisáveis.
5. Adicionar testes reproduzíveis e registrar resultados.
6. Não alterar drivers, kernel, firmware ou bibliotecas do sistema sem autorização humana explícita.
7. Não declarar suporte a uma GPU/API sem teste verificável.
8. Revisar este plano quando necessário e registrar as alterações no histórico.

## 4. Arquitetura proposta

```text
Aplicação integrada ao RODA
          |
       API comum
          |
  Scheduler / Dispatcher
          |
  Device Manager + Capability Registry
      /             |             \\
 Backend Vulkan  Backend AMD   Backend NVIDIA
      |           OpenCL/HIP       CUDA
      \\             |             /
       Memory & Transfer Manager
                  |
       Transport (local / TCP)
                  |
       Serviço RODA em outro host
```

Módulos iniciais:
- `device-manager`: descobre dispositivos e suas capacidades.
- `backend-vulkan`: possível caminho portátil para computação e inferência.
- `backend-amd`: encapsula APIs AMD realmente testadas.
- `backend-nvidia`: encapsula CUDA e APIs adicionais, se úteis.
- `memory-manager`: gerencia buffers, alocações e vida útil da memória.
- `transfer-manager`: coordena cópias entre host, GPU e nós remotos.
- `scheduler`: considera capacidades, memória, carga e custo de transferência.
- `transport`: protocolo de comunicação entre processos e máquinas.
- `diagnostics`: logs, métricas e relatórios do ambiente.
- `recovery-manager`: ajuda a tratar falhas sem modificar o sistema automaticamente.
- `compat-api` (futuro): compatibilidade com uma API ou aplicação específica.

C++20 é uma opção inicial para o núcleo, devido ao ecossistema de computação de baixo nível, mas não é uma obrigação. Manter backends isolados evita espalhar dependências de CUDA, ROCm ou Vulkan por todo o projeto.

## 5. Fases de implementação

### Fase 0 — Inventário e segurança
Registrar em cada máquina: sistema operacional, kernel, CPU/GPU, driver, runtime, APIs disponíveis, RAM, VRAM, espaço em disco e logs de erros. Preservar o estado atual antes de alterar qualquer coisa.

Comandos de diagnóstico no Linux:

```bash
cat /etc/os-release
uname -r
lspci -nnk | grep -A4 -Ei 'VGA|3D|Display'
lsmod | grep -E 'amdgpu|radeon'
vulkaninfo --summary 2>&1 | head -80
```

Se `vulkaninfo` não estiver instalado, registrar isso e decidir depois se é necessário instalar o pacote. Não alterar drivers apenas para fazer o inventário.

**Saída esperada:** inventário reproduzível e procedimento de retorno ao estado anterior.

### Fase 1 — Provar computação na RX 5700
1. Verificar o estado do driver `amdgpu`.
2. Testar disponibilidade de Vulkan.
3. Executar um teste mínimo de computação e validar o resultado.
4. Testar inferência com uma implementação que tenha backend Vulkan.
5. Investigar OpenCL e ROCm/HIP conforme os resultados e a compatibilidade documentada.
6. Registrar desempenho, VRAM, erros e estabilidade.

Referência para estudo: https://github.com/ggml-org/llama.cpp

**Saída esperada:** computação reproduzível e, preferencialmente, inferência funcional na RX 5700. Não forçar instalação de ROCm incompatível como primeiro passo.

### Fase 2 — Abstração de dispositivos
Implementar interface comum, registro de capacidades, seleção explícita de dispositivo, buffers, operações básicas, erros padronizados, logs e testes.

**Saída esperada:** um teste de alto nível executa em cada backend declarado como suportado, sem mascarar incompatibilidades.

### Fase 3 — Runtime local e gestão de memória
Começar com tarefas independentes. Só depois medir se dividir uma tarefa única entre dispositivos traz benefício. Considerar memória disponível, sincronização e custo de cópia.

**Saída esperada:** atribuição explícita de tarefas, métricas de tempo e memória, e comportamento definido para falta de memória ou falha de GPU.

### Fase 4 — Comunicação entre máquinas
1. Criar serviço local e protocolo de mensagens.
2. Testar comunicação entre processos na mesma máquina.
3. Testar Ethernet.
4. Testar desconexão, timeout e falhas.
5. Investigar Wi-Fi após caracterizar Ethernet.

O protocolo deve autenticar pares, validar mensagens, limitar tamanhos e restringir operações. Não expor execução arbitrária em redes não confiáveis.

**Saída esperada:** um nó envia uma tarefa permitida, recebe o resultado e trata falhas sem travar indefinidamente.

### Fase 5 — Distribuição de inferência
Comparar separadamente:
- Tarefas independentes — caminho inicial mais simples.
- Divisão por camadas — cada GPU executa parte do modelo.
- Divisão por tensores/operações — mais complexa e potencialmente intensiva em comunicação.
- Execução remota de um modelo inteiro.

Medir latência, tokens/s, VRAM, RAM, tráfego de rede e estabilidade. Comparar RX 5700 sozinha, RTX 4050 sozinha e ambas juntas. Repetir medições e informar a variabilidade.

**Saída esperada:** benchmarks que mostrem quando a distribuição ajuda, não ajuda ou é inviável.

**Estado (2.1):** a "divisão por tensores/operações" começou pela multiplicação de matrizes (D-021): `roda::matmul` corta em
blocos de linhas e as GPUs locais e remotas puxam blocos. Primeira medição nas duas máquinas em H-012: funciona e confere;
ainda perde em velocidade para a CPU com BLAS.

### Fase 6 — Compatibilidade com aplicações existentes
**Aplicações-alvo escolhidas pelo dono (2.1, D-021):** PyTorch e TensorFlow/Keras, por uma **ponte** (API em C, módulo
Python, adaptadores), não por uma GPU virtual: o framework entrega a operação ao RODA. Só inferência e só `matmul` por ora.

Investigar uma aplicação-alvo e uma API concreta. Compatibilidade transparente pode exigir emulação de contextos, memória, sincronização, compilação e semântica da API. Não prometer uma GPU virtual universal.

**Saída esperada:** demonstração limitada e documentada para uma aplicação-alvo, ou decisão fundamentada de não seguir essa via.

## 6. Métricas e testes

Registrar ambiente, versão do código, comandos, entradas, resultado esperado e observado. Métricas mínimas:
- Correção numérica.
- Tempo total e latência por tarefa.
- Tokens por segundo, quando aplicável.
- VRAM e RAM usadas.
- Volume e tempo de transferência.
- Utilização de cada GPU.
- Taxa de erro e recuperação após falha.

Um único benchmark não prova desempenho geral. Começar com cargas pequenas e baselines individuais antes dos testes combinados.

## 7. Segurança e reversibilidade

- Manter o código em controle de versão.
- Registrar versões de driver, kernel e runtime antes dos experimentos.
- Preservar um kernel funcional, quando possível.
- Preferir ambientes isolados e testes mínimos.
- Separar alterações no projeto das alterações do sistema.
- Criar instruções de rollback para cada mudança arriscada.
- Não substituir bibliotecas sem identificar dependências.
- Exigir aprovação humana antes de mudanças privilegiadas em drivers, kernel, firmware, bootloader ou configurações críticas.
- Tratar falhas de GPU como eventos recuperáveis, registrando erros e cancelando tarefas afetadas com segurança.

Nenhum plano elimina todo risco. A meta é reduzir a probabilidade de falha e limitar seu impacto.

## 8. Critérios gerais de sucesso

1. Detectar corretamente os dispositivos testados.
2. Executar cargas reais em cada backend declarado como suportado.
3. Distribuir tarefas independentes entre dispositivos heterogêneos.
4. Comunicar-se entre desktop e notebook por Ethernet.
5. Demonstrar por benchmarks quando a distribuição de inferência compensa.
6. Documentar incompatibilidades e não mascarar falhas.
7. Oferecer instalação, diagnóstico e recuperação.
8. Permitir contribuições de usuários com hardware diferente.
9. (Hipótese a testar, D-013) Alguém com outra combinação de placas, a partir de uma máquina limpa e em tempo razoável, obtém um resultado ou um "não suportado" com o motivo.

A compatibilidade deve ser adicionada por backend e validada por uma matriz de testes. “AMD” ou “NVIDIA” não bastam para garantir suporte: geração da GPU, driver, sistema operacional, API e runtime importam.

## 9. Estrutura inicial do repositório

```text
roda/
├── README.md
├── LICENSE
├── CONTRIBUTING.md
├── SECURITY.md
├── docs/
│   ├── architecture.md
│   ├── hardware-matrix.md
│   ├── testing.md
│   └── recovery.md
├── include/roda/
├── src/
│   ├── core/
│   ├── memory/
│   ├── scheduler/
│   ├── transport/
│   └── diagnostics/
├── backends/
│   ├── vulkan/
│   ├── opencl/
│   ├── hip/
│   └── cuda/
├── python/          (2.1: módulo `roda`, adaptadores e exemplos)
├── examples/
├── tests/
└── tools/
```

A estrutura é ilustrativa e pode mudar conforme a implementação. Escolher a licença depois de avaliar objetivos e licenças das dependências.

## 10. Próxima tarefa prática

Começar pela Fase 0, sem alterar o sistema:
1. Executar os comandos de inventário no desktop com RX 5700.
2. Repetir no notebook com RTX 4050.
3. Guardar as saídas sem incluir dados sensíveis.
4. Verificar Vulkan e runtimes já instalados.
5. Escolher um teste mínimo para a RX 5700.
6. Só então decidir o primeiro backend oficialmente suportado.

O primeiro marco não é “unir as GPUs”; é provar uma execução confiável na RX 5700 e estabelecer testes reproduzíveis.

**Estado em 2026-11-03 (v1.2):** os itens 1 a 5 têm ferramenta pronta e falta rodá-los nas máquinas:
`make inventory` (itens 1 a 4) e `make selftest` (item 5, SAXPY no Vulkan comparado com a CPU). O
item 6 tem uma proposta (Vulkan, D-002 em `docs/DECISOES.md`) que só vira decisão depois do
selftest na RX 5700. O que falta, por fase, está em `docs/PENDENCIAS.md`.

## 11. Referências iniciais

- REA: https://github.com/morluto/rea
- Craft Anything: https://github.com/storytold/craft-anything
- llama.cpp: https://github.com/ggml-org/llama.cpp
- ROCm: https://rocm.docs.amd.com/
- Vulkan: https://www.vulkan.org/
- PyTorch: https://pytorch.org/

Verificar documentação atual, compatibilidade, licença e atividade de cada projeto antes de depender dele.

## 12. Histórico de alterações

- **2.10 (2026-11-14, agente, a pedido do dono "porte para Windows depois de fechar o Linux"):** D-036 (proposta) revê D-010: o porte para
  Windows entra, começando por **Windows na origem → Linux ao vivo no alvo**, com um executável de interface amigável; Windows como alvo vem
  depois. Os pares origem → alvo e o estado de cada um ficam em `docs/PENDENCIAS.md` ("Pares de sistemas"). Efeito: o critério 8 do plano
  (outros hardwares e sistemas) ganha um caminho; nada mudou no código. Riscos: o agente não tem Windows (MinGW + Wine só para compilar,
  rede e CPU); GPU, ICS e firewall só na máquina do dono. Também nesta data: H-032 a H-041 (rodadas de hardware, SHA-NI, adaptadores do
  modelo residente, guardas de mensagens e de documentos, `link desk`/`push`, conserto do `droptest`).

- **2.9 (2026-11-13, agente, a pedido do dono "escolha uma tarefa sem hardware"):** modelo residente (D-035, H-031): o MLP
  inteiro mora em cada dispositivo que o usa e só a entrada e a saída viajam (`roda::ResidentModel`, `roda_model_*`,
  `Context.model`). É a parte (b) do modo 2 de D-023 e a divisão "por lotes, não por operação" pela rede. Efeito medido só no
  container: ~29% a menos de tempo em loopback, nada fora do ruído localmente. Riscos: ABI da API em C mudou
  (`roda_device_desc` cresceu); cada dispositivo precisa caber o modelo todo; nada rodou nas placas.
- **2.8 (2026-11-13, agente, a pedido do dono "escolha uma tarefa complexa sem hardware"):** a camada densa virou operação do
  dispositivo (D-034, H-030): `Device::dense` = multiplicação + viés + ReLU, na CPU de referência, no Vulkan (shader novo) e
  pela rede (**protocolo na versão 5**: cliente e servidor do mesmo build). É a parte (a) do modo 2 de D-023; o
  `examples/mlp_chain` passa a ser um MLP de verdade. Efeito esperado: a ativação de uma camada fica no dispositivo e alimenta
  a seguinte. Riscos: conferido só na CPU, no lavapipe e em loopback; o ganho de tempo é hipótese até rodar nas placas; a API
  de modelo residente (C++, C, Python) continua pendente.
- **2.7 (2026-11-13, agente, a pedido do dono):** pesos residentes (D-033, H-028): a matriz de pesos de uma camada sobe a
  cada dispositivo uma vez e fica lá (`roda::ResidentMatrix`, `roda_tensor_*`, `Context.tensor`, padrão do adaptador do
  PyTorch). Motivo: a medição por fase mostrou o transporte como a maior parte do tempo. Efeito medido só no container: 1,2× a
  1,9× onde os pesos atravessam a rede, nada na mesma máquina. Riscos: a cópia residente não acompanha pesos alterados fora do
  contador de versão do PyTorch; os pesos ocupam a memória de cada placa; nada medido em GPU real; o Keras ficou de fora.
- **2.6 (2026-11-13, agente, a pedido do dono "continue as pendências"):** três pendências que não dependiam do hardware
  (H-027; D-031, D-032): o orçamento de memória passa a descontar o que o driver alocou; a leitura "write-combined" do Vulkan
  (o caminho da RX 5700) ganha uma variável e testes que a exercitam no lavapipe; e `roda spread --policy hedge` liga a
  duplicação da última tarefa (A3). Efeito: A2 e A3 ficam prontas para o dono medir com `make spread POLICY=...`. Riscos: nada
  disso foi medido em GPU real; uma mutação do `spread` não tem teste; o alinhamento do RADV e da NVIDIA é desconhecido.
- **2.5 (2026-11-13, agente, a pedido do dono):** os documentos principais passam a ter **sempre** a versão em inglês
  (D-030, H-026): `docs/en/`, com a soma da fonte na primeira linha e um teste (`docs_english_current`, ferramenta nova
  `make docs`) que falha quando a tradução fica para trás. Motivo: o repositório vai ficar público (decisão de 2.3). Efeito: toda
  mudança num guia custa a mesma mudança em inglês. Riscos: o teste prova que alguém carimbou a tradução depois da mudança,
  não que o inglês está certo; o inglês ainda não teve revisão humana; a saída dos scripts segue em português.
- **2.4 (2026-11-13, agente, com o dono):** o CI do GitHub passa a ser **pausável por código** (D-028): o job só roda com a variável
  `CI_ENABLED=true` ou numa execução manual, e `make ci` liga, desliga e dispara. Motivo: poupar a cota mensal de minutos (~13 min por
  execução) e usar o CI só para conferir e lançar versão. Risco: o efeito nos minutos é hipótese até conferir a página de uso.
- **2.3 (2026-11-13, agente, com o dono):** meia precisão (fp16 e bf16) na multiplicação de matrizes, do dispositivo ao Python
  (D-026): o transporte pela rede cai ~38% e o cálculo melhora ou piora conforme a placa. Passou a ser medido sob as validation
  layers (`make vk-validate`, antes nunca rodado fora do lavapipe), com as camadas extraídas sem instalar. Decisões do dono: a
  publicação no PyPI fica para o fim do projeto; a documentação passa a ser em português **e** inglês. Motivo: a maioria dos
  modelos usa fp16 ou bf16, e o transporte domina o tempo (H-013, H-014). Riscos: o kernel de meia precisão é mais lento na
  NVIDIA; acumulação em meia precisão e fp8 ficaram fora.
- **2.2 (2026-11-12, agente, com o dono):** a Fase 5 ganhou nomes e medidas para os três modos de dividir um modelo (D-023):
  por operação, por lote com pesos residentes e por camadas. O critério de parada da ponte de ML passou (por pouco); o
  llama.cpp com Vulkan e RPC foi acoplado como ferramenta (`make llm`) e roda um modelo de 9 GB que não cabe em nenhuma
  das placas. Motivo: decidir com medição o que entra na biblioteca. Efeito: o próximo trabalho é o modo 2 na biblioteca
  (operação de camada densa no dispositivo e modelo residente). Riscos: o ganho do modo 2 é modesto (1,25x); o RPC do
  llama.cpp não tem autenticação; a versão fixada envelhece.
- **2.1 (2026-11-12, agente, com o dono):** primeira execução nas duas máquinas reais (RX 5700 por RADV num Ubuntu ao vivo,
  RTX 4050 no notebook, cabo direto), com o fluxo `tools/link.sh` (D-019, D-020; H-010). O dono escolheu a carga-alvo de ML:
  **ponte para PyTorch e TensorFlow/Keras** (D-021), o que abre as Fases 5 e 6: `roda::matmul`, API em C (`libroda.so`),
  módulo Python e adaptadores. Motivo: a RX 5700 não tem backend nesses frameworks; por Vulkan ela entra sem tocar em driver
  (a sugestão de alterar o driver foi recusada, seção 7). Também: keepalive, prazo de conexão indeterminado e salvamento
  automático (D-022). Efeito esperado: o RODA vira uma biblioteca acoplável ao ambiente de ML. Riscos: só `matmul` e só
  inferência; a primeira medição perde para a CPU com BLAS; o kernel `gemm` e o transporte precisam de trabalho antes de
  haver ganho. O llama.cpp com Vulkan e RPC continua como linha de base a medir (D-013).

- **1.0:** plano inicial de investigação e implementação.
- **1.1:** inclusão explícita de documento vivo, revisão pelo agente implementador e aprovação humana para mudanças de risco.
- **1.2 (2026-11-03, agente):** começo da implementação. Fase 0: `tools/inventory.sh` (só leitura,
  higienizado). Fase 2 antecipada em parte: API comum (`Device`, `Buffer`, `Registry`, `Status`),
  backend de referência na CPU e backend Vulkan, porque o ambiente do agente não tem GPU e a
  abstração com a CPU como oráculo é o que permite testar sem ela. Fase 1, passo 3: `roda selftest`.
  Motivo da ordem: o teste mínimo de computação precisa de um backend; escrevê-lo já dentro da
  abstração evita reescrever. Efeito: a Fase 1 vira "rodar e registrar" na RX 5700. Risco: o backend
  Vulkan só foi testado no lavapipe (software); pode haver diferença em RADV/NVIDIA. O to-do saiu
  da seção 10 para `docs/PENDENCIAS.md`; decisões em `docs/DECISOES.md`; histórico em
  `docs/HISTORICO.md`. A estrutura do repositório segue a seção 9 só onde há código
  (`src/memory`, `src/scheduler`, `src/transport` ainda não existem).
- **1.3 (2026-11-03, agente):** Fase 2 ampliada (`copy`, `fill`, capacidades, relógio do
  dispositivo, janelas acima de `maxStorageBufferRange`, `transfer` entre dispositivos); `roda
  bench` (Fase 1, item 6, e métricas da seção 6); Fase 3: runtime local com fila compartilhada e
  regras de falha (D-008), `roda spread`; Fase 4, passos 1, 2 e 4 em loopback: `roda serve`,
  backend `remote`, protocolo autenticado com HMAC por quadro (D-009). Motivo: tudo isso é
  testável sem as GPUs, e deixa o trabalho no PC do dono reduzido a rodar e medir. Efeito
  esperado: os passos que faltam são os que só o hardware responde (RX 5700, RTX 4050, Ethernet,
  Wi-Fi). Riscos: nada disso rodou num driver de GPU real; a criptografia é implementação própria
  (conferida por vetores oficiais, sem auditoria); a rede não tem sigilo. Mudança de escopo: a
  primeira medição de distribuição (loopback) já mostrou o problema da cauda previsto em D-008.
- **1.4 (2026-11-03, agente, com o dono):** o desktop (RX 5700) só tem Windows e o RODA roda em
  Linux. Decisão D-010: provar a placa e testar a rede com **Ubuntu 24.04 ao vivo por pendrive**
  (reversível, sem tocar no Windows); o port nativo para Windows e o WSL2 ficam adiados. Para tornar a
  sessão ao vivo prática: `make preflight`, `make bundle` e `make report` (kit em `docs/pendrive.md`).
  Correção: o RODA precisa de **GCC 13+** (por causa de `<format>`), não 12 como estava escrito em
  alguns documentos. Risco: nada disso rodou ainda na máquina real; a sessão ao vivo pode falhar por
  BIOS, pendrive ou driver (tabela de problemas em `docs/pendrive.md`).
- **1.5 (2026-11-04, agente):** duas decisões novas, só em documento e ferramenta. D-011: plano de
  experimento para comparar execução síncrona × assíncrona e estratégias de escalonamento, com
  critérios fixados antes de medir (nenhum código de assincronia ainda). D-012: avaliação do REA
  (MIT, Node, Ghidra) e do Craft Anything (alfa) e integração **opcional** por `tools/reverse.sh`
  (`make reverse`), com a estrutura do `reverse/` do TurboTraffic-IV adaptada às regras do plano (sem
  `sudo`, nada global, nunca `rea setup`). Efeito de escopo: as duas são auxiliares (como a seção
  de ferramentas pede), **não** depuram driver; o driver proprietário da NVIDIA não é alvo. Riscos:
  a instalação real do REA não foi testada; o Craft Anything é alfa; os limiares de D-011 são palpite.
- **1.6 (2026-11-04, agente, a pedido do dono "ajuste para o que você considera recomendável"):**
  D-013. Premissas corrigidas na conversa: as GPUs estão em máquinas diferentes (o gargalo é a rede,
  não o driver), reverter driver não é caminho de correção, e já existem soluções parciais para
  GPUs de fabricantes diferentes (llama.cpp com Vulkan e RPC; fontes de certeza baixa a média). O
  escopo passa a ser orquestração por APIs públicas, com "suportado" definido pela matriz de testes e
  carga-alvo provisória em tarefas independentes. Ordem de D-011 revista (rede primeiro). Risco: a
  carga-alvo e a pergunta "valeria se ninguém mais usasse?" seguem sem resposta do dono; o plano muda
  de prioridade se a resposta for outra.
- **1.7 (2026-11-04, agente, a pedido do dono):** implementado o que não depende das máquinas
  (H-006): `spread` com a conferência fora da janela medida, `--iters`, teto de sobreposição no
  `bench`, `--remote-timeout-ms` e `make experiment` (etapa 0 e cargas L1 a L4 de D-011). Efeito: o
  trabalho no PC do dono fica em rodar `make experiment` em cada máquina e ler o `summary.md`.
  Risco: nenhum número foi medido numa GPU; a medição antiga do `spread` com lavapipe (1,69x) incluía
  trabalho de host na janela e foi marcada como superada. Backends CUDA/HIP/OpenCL, SHA-NI e o port
  para Windows seguem fora: não dá para testá-los sem o hardware ou o sistema.
- **1.8 (2026-11-04, agente, a pedido do dono):** implementado o que não depende do hardware (H-007; D-014, D-015,
  D-016): política de fila `cost` (A2), reconexão por `probe()`, `reduce_sum` e `gemm` (CPU e rede; **protocolo na versão
  2**, então cliente e servidor precisam da mesma versão), `spread --kernel gemm`, `roda stability`, `roda split` e a
  pesquisa documental sobre ROCm e o llama.cpp. Escopo: o Vulkan segue sem `reduce_sum`/`gemm` (o ambiente não tem
  cabeçalhos nem glslang). Risco: nada rodou numa GPU; A3 (duplicar a última tarefa) ficou de fora. Correção de
  postura: A2 a A4 tinham sido adiadas com o argumento errado de que "implementar antes de medir seria código sem dado";
  correção testável e benefício mensurável são coisas diferentes.
- **1.9 (2026-11-09, agente):** revisão com o Vulkan instalado no ambiente de desenvolvimento (H-008, D-017). Correção:
  a afirmação de que o ambiente não podia testar o Vulkan era hipótese não testada. Defeito corrigido: testes e caso
  conjunto do `spread --kernel gemm` quebravam em máquinas com Vulkan. Efeito de escopo: `reduce_sum`/`gemm` no Vulkan
  passam a ser trabalho testável sem o hardware do dono (lavapipe). Risco: lavapipe continua não sendo RADV nem NVIDIA.
- **2.0 (2026-11-09, agente, a pedido do dono "corrija tudo"):** H-009, D-018. `reduce_sum` e `gemm` no backend Vulkan
  (testados no lavapipe), capacidades por dispositivo no contrato e no protocolo (**versão 3**: cliente e servidor do mesmo
  build), `make vk-validate` pulado sai com 77, CI no GitHub Actions com lavapipe. Efeito: a carga limitada por cálculo
  (`spread --kernel gemm`, L5) passa a medir GPUs; o trabalho no PC do dono segue sendo rodar e medir. Riscos: nada em GPU
  real; o CI ainda não rodou nenhuma vez.
