# Ligar as duas máquinas: guia passo a passo

**English:** [`en/rede.md`](en/rede.md)

Este guia leva o desktop (RX 5700) e o notebook (RTX 4050) de "duas máquinas separadas" até
"o RODA usa os dispositivos das duas". Cobre as conexões do plano (seção 2) e a ordem em que
testar. Cada comando diz **em qual máquina** rodar.

> **Quer só os comandos na ordem certa?** [`CONECTAR.md`](CONECTAR.md) (`make connect` diz o próximo passo).

> **Estado honesto:** a rede do RODA foi testada **em loopback** (dois processos na mesma máquina) e
> por **cabo direto** de 1 Gb/s entre o notebook e o desktop ao vivo (2026-11-12, a seção 4B pelo
> `link.sh`; [`cabo-direto.md`](cabo-direto.md)). O cabo via roteador (4A), o Wi-Fi (4C), o túnel SSH
> (seção 9) e os comandos manuais com `sudo ip addr` **não foram rodados**; os números de velocidade
> das tabelas são estimativas para você conferir com o `make bench`, não medidas.

## 0. Antes de tudo

**Caminho testado:** notebook e desktop ao vivo por cabo direto, de ponta a ponta, em
[`cabo-direto.md`](cabo-direto.md) (2026-11-12). Este guia cobre as outras conexões e os detalhes.

**Requisito: Linux nas duas máquinas.** Hoje o servidor de rede e o backend Vulkan só compilam
no Linux. **Desktop com Windows:** use o pendrive com Ubuntu ao vivo, em
[`pendrive.md`](pendrive.md) (decisão [D-010](DECISOES.md)); o resto deste guia vale igual,
com o desktop ao vivo no papel de servidor. O port nativo para Windows está adiado.

**Quem faz o quê.** Uma máquina é o **servidor** (`roda serve`): ela *empresta* os dispositivos
dela. A outra é o **cliente**: é onde você roda os comandos (`selftest`, `bench`, `spread`) e ela
usa os dispositivos locais **mais** os do servidor. Sugestão: servidor = desktop (RX 5700,
fica ligado na tomada e no cabo), cliente = notebook. Dá para inverter.

```text
   DESKTOP (servidor)                              NOTEBOOK (cliente)
   make serve  ◄────── cabo / Wi-Fi ──────►  make selftest REMOTE=<IP do desktop>:7700
   cpu:0, vulkan:0 (RX 5700)                  cpu:0, vulkan:0 (RTX 4050) + remote:0, remote:1...
```

**Qual é a "terceira" conexão?** Você não lembra qual era, então vou listar as candidatas. O
`plan.md` (seção 2) tem três cenários: **1. Local** (os dispositivos no mesmo computador),
**2. Ethernet** e **3. Wi-Fi**. É quase certo que a que você esqueceu seja a **Local**; ela está
na seção 4D. Se você pensava em outra coisa, as variantes plausíveis são o **cabo direto** entre
as duas máquinas, sem roteador (seção 4B; é Ethernet, mas com um passo a mais) e **USB/Thunderbolt**
(seção 4E, não testado). Se era outra, me diga.

## 1. Preparar as duas máquinas (igual nas duas)

Só leitura e compilação; nada de sistema é alterado. Você precisa de `cmake`, de um compilador
C++20 com `<format>` (**g++ 13 ou mais novo**; o Ubuntu 24.04 traz) e dos cabeçalhos do Vulkan
(`libvulkan-dev`). **`make preflight` confere tudo isso** e, se faltar algo, imprime o comando de
instalação para você rodar (isso é decisão sua; o RODA não instala nada). Se você tem o código
num pendrive em vez de git: `make bundle` gera o pacote.

```sh
git clone <repositório do RODA> && cd RODA        # ou git pull, se já tem; ou extraia o pacote do make bundle
make preflight                                     # o que falta, sem instalar nada
make                                               # compila
make test                                          # "pulado" = hardware ausente, não é erro
make info                                          # confira: a sua GPU aparece como vulkan:N?
make selftest                                      # a GPU local tem de dar PASS
```

**Pare aqui se a GPU local não der `PASS`.** A rede só empresta o que funciona localmente.
Se o `make info` mostrar `vulkan unavailable`, o motivo está escrito na linha.

Anote o **nome** que o `make info` mostra para cada dispositivo (por exemplo `AMD Radeon RX 5700
(RADV NAVI10)`): é por ele que você vai saber qual é qual depois, porque os números `remote:N`
dependem da ordem do servidor.

## 2. A chave (uma vez)

A chave é o que autentica as duas pontas. Ela é criada numa máquina e **copiada** para a outra.

```sh
# DESKTOP
make keygen                    # cria roda.key (permissão 0600; não sobrescreve; fora do git)
```

Copie o arquivo para o notebook **por um meio que só você controle**: pendrive, ou
`scp roda.key usuario@<IP-DO-NOTEBOOK>:~/RODA/` (precisa do `sshd` ligado no notebook; ligar
serviço é decisão sua). Depois, no notebook:

```sh
# NOTEBOOK
chmod 600 ~/RODA/roda.key
```

Quem tiver esse arquivo pode usar os dispositivos do servidor: trate como uma senha. Ele está no
`.gitignore` (`*.key`); não o coloque no git, em e-mail ou em chat.

## 3. Descobrir os IPs

Em **cada** máquina:

```sh
ip -br addr          # uma linha por interface: nome, estado (UP) e IP
ip -br link          # nomes das interfaces: enp... / eth... (cabo), wlp... / wlan... (Wi-Fi)
```

O IP aparece como `192.168.0.12/24`. Para as duas máquinas se enxergarem, os três primeiros
números têm de ser iguais (nesse exemplo, `192.168.0.`). Se forem diferentes, elas estão em redes
diferentes (por exemplo, uma na rede principal e outra na rede de convidados do roteador).

## 4. Escolha a conexão

Resumo (as velocidades são o teto teórico e o que costuma se ver; **hipóteses**, meça com o bench):

| Conexão | Teto da banda | Latência | Estabilidade | Quando usar |
|---|---:|---|---|---|
| **A. Cabo, via roteador** | ~0,117 GB/s (1 Gb/s) | baixa (~0,2 ms) | alta | primeira escolha |
| **B. Cabo direto** | igual ao A (ou 0,29 GB/s com portas 2,5 Gb/s dos dois lados) | a menor | a maior | medida mais limpa, sem o roteador no meio |
| **C. Wi-Fi** | 0,02–0,1 GB/s na prática, varia muito | 2–10 ms, com oscilação | média/baixa | só depois de caracterizar o cabo (plano, fase 4) |
| **D. Local** | memória do próprio computador | — | — | testar a instalação antes de ligar a rede |
| **E. USB/Thunderbolt** | depende | — | — | não testado |

O plano manda **validar o cabo antes do Wi-Fi** para reduzir variáveis: se o Wi-Fi falhar, você
precisa saber que o RODA funciona no cabo.

### 4A. Cabo, via roteador (o mais simples)

1. Ligue **as duas** máquinas ao roteador (ou switch) por cabo de rede.
2. Nas duas, rode `ip -br addr` e confira que ambas têm IP da mesma faixa (`192.168.0.x`, por exemplo).
3. Recomendado: no roteador, reserve o IP do desktop (reserva de DHCP pelo endereço MAC), para ele
   não mudar quando reiniciar. Se não puder, rode `ip -br addr` de novo antes de cada sessão.
4. Siga para a **seção 5** com o IP do desktop (ex.: `192.168.0.10`).

### 4B. Cabo direto, sem roteador

Um cabo de rede comum ligando a porta de rede de uma máquina à da outra (portas modernas
detectam sozinhas; não precisa de cabo "crossover"). Sem roteador, ninguém distribui IP, então
você dá um IP fixo para cada ponta, numa faixa só delas (`192.168.50.x`).

**Atalho (D-019):** `tools/link.sh` faz este caminho inteiro. No notebook, `make link ARGS='apply --share-internet'`
põe o IP e empresta a internet pelo cabo, e `make link ARGS=offer` serve o RODA ao desktop. No desktop (sem `make`),
`sh link.sh serve --fetch http://192.168.50.2:8000` baixa, confere, testa e empresta a GPU. O `make link` sem
argumento só confere e imprime o que falta. Detalhes e opções em [`FERRAMENTAS.md`](FERRAMENTAS.md#make-link).

Em `ip -br link`, ache o nome da porta de cabo (algo como `enp3s0`) em cada máquina.

**Jeito temporário (some sozinho ao reiniciar; é o recomendado):**

```sh
# DESKTOP  (troque enp3s0 pelo nome da sua porta)
sudo ip addr add 192.168.50.1/24 dev enp3s0
sudo ip link set enp3s0 up

# NOTEBOOK (troque enp0s31f6 pelo nome da porta dele)
sudo ip addr add 192.168.50.2/24 dev enp0s31f6
sudo ip link set enp0s31f6 up
```

Teste: `ping -c 4 192.168.50.2` no desktop (e `192.168.50.1` no notebook).

**Desfazer:** `sudo ip addr del 192.168.50.1/24 dev enp3s0` (e o equivalente no notebook), ou
só reiniciar. Isso não mexe na rota padrão nem na sua internet.

**Jeito permanente** (se usar o NetworkManager): `sudo nmcli connection add type ethernet ifname
enp3s0 con-name roda-direto ipv4.method manual ipv4.addresses 192.168.50.1/24 ipv6.method
ignore` e `sudo nmcli connection up roda-direto`; para desfazer, `sudo nmcli connection delete
roda-direto`. Mesmo comando no notebook com `192.168.50.2/24` e o nome da porta dele.

Nesse arranjo, o servidor pode escutar **só** na placa do cabo (`192.168.50.1`), o que é mais
seguro que escutar em todas.

### 4C. Wi-Fi

Funciona igual ao 4A, mas com três cuidados que o cabo não tem:

1. **Isolamento de clientes** ("AP isolation", "isolamento de dispositivos"): muitos roteadores
   e redes de convidados impedem que dois aparelhos conversem entre si. Se o `ping` entre as
   máquinas falha mesmo com IPs na mesma faixa, procure essa opção no painel do roteador.
2. **Mesma rede e mesma faixa:** as duas na mesma rede (de preferência na de 5 GHz, mais rápida e
   menos congestionada que a de 2,4 GHz) e com IP da mesma faixa.
3. **Quadros menores ou prazo maior:** o RODA dá 30 s de prazo por pedido. Um quadro de 64 MiB num
   Wi-Fi que caia para 2 MB/s estoura o prazo. No servidor, use quadros menores:
   `make serve LISTEN=<IP>:7700 ARGS="--max-payload-mib 8"`. No cliente, dá para aumentar o prazo:
   `make bench REMOTE=<IP>:7700 REMOTE_TIMEOUT_MS=120000` (opção `--remote-timeout-ms`, 500 a 600000).
   Conferido só em loopback com o servidor congelado (`SIGSTOP`): o cliente desiste no prazo pedido.
   Prazo maior esconde falha de rede por mais tempo; use só para medir.

Se o Wi-Fi oscilar, o `bench` mostra isso como desvio grande (coluna `cv`); o RODA vai falhar com
`timeout` em vez de ficar travado, e isso é um resultado válido para a tabela do plano.

Opcional, mudança de sistema que é sua: o notebook costuma ligar a economia de energia do Wi-Fi,
que aumenta a latência. Para ver: `iw dev wlp2s0 get power_save` (precisa do pacote `iw`).

### 4D. Local (mesmo computador): o ensaio antes de ligar a rede

É o cenário 1 do plano. Para as suas duas placas não se aplica (estão em computadores
diferentes), mas é o **melhor primeiro teste**, porque prova que o binário, a chave e as portas
funcionam antes de a rede entrar como suspeita. Numa máquina só, em dois terminais:

```sh
# Terminal 1
make keygen
make serve                                    # escuta em 127.0.0.1:7700

# Terminal 2
make info REMOTE=127.0.0.1:7700               # tem de aparecer "remote available devices=N"
make selftest REMOTE=127.0.0.1:7700           # PASS em remote:0, remote:1...
```

Isso é o que o teste automático `remote_two_processes` faz, e foi o que rodou no container.
Se isso falhar na sua máquina, o problema não é a rede.

### 4E. USB ou Thunderbolt (não testado)

Um adaptador USB-Ethernet é só uma porta de cabo: vale o 4A ou 4B. Rede direta por
Thunderbolt/USB4 existe no Linux (módulo `thunderbolt-net`) e aparece como uma interface de rede
normal; depois de configurar um IP fixo como no 4B, o RODA não distingue. Eu não testei isso.
Bluetooth não serve: a banda real é da ordem de 0,2 MB/s.

## 5. Liberar a porta (só se o firewall estiver ligado)

Em muitas distribuições o firewall vem desligado (Ubuntu) ou bloqueando tudo (Fedora). A porta
padrão é a **7700/TCP**, no **servidor**. Veja se há firewall:

```sh
sudo ufw status               # Ubuntu/Debian: "inactive" = nada a fazer
sudo firewall-cmd --state     # Fedora/RHEL: "not running" = nada a fazer
```

São mudanças de sistema, então **são suas para rodar** (o RODA não as faz). Libere só para o IP
do outro computador, não para o mundo:

```sh
# DESKTOP, com ufw
sudo ufw allow from <IP-DO-NOTEBOOK> to any port 7700 proto tcp
#   desfazer:
sudo ufw delete allow from <IP-DO-NOTEBOOK> to any port 7700 proto tcp

# DESKTOP, com firewalld (vale até recarregar ou reiniciar o firewall)
sudo firewall-cmd --add-rich-rule='rule family="ipv4" source address="<IP-DO-NOTEBOOK>" port port="7700" protocol="tcp" accept'
#   desfazer:
sudo firewall-cmd --remove-rich-rule='rule family="ipv4" source address="<IP-DO-NOTEBOOK>" port port="7700" protocol="tcp" accept'
```

Usa outro firewall (nftables, iptables direto)? Me diga qual e eu escrevo o equivalente.

## 6. Ligar (as 3 etapas de sempre)

```sh
# DESKTOP (servidor): escute só no IP da conexão que está testando
make serve LISTEN=192.168.50.1:7700           # cabo direto; use o IP do desktop na sua rede
#   saída esperada:
#   listening on 192.168.50.1:7700 with 2 device(s); Ctrl+C to stop
#     cpu:0  CPU reference (...)
#     vulkan:0  AMD Radeon RX 5700 (...)
```

Deixe esse terminal aberto. `Ctrl+C` para. Em outro terminal do desktop, `ss -ltn | grep 7700`
confirma que está escutando.

```sh
# NOTEBOOK (cliente): confira a conexão ANTES de medir qualquer coisa
make info REMOTE=192.168.50.1:7700
#   a linha "remote  available  devices=2" diz que funcionou
```

Os dispositivos do desktop aparecem como `remote:0`, `remote:1`... na **ordem do servidor**
(geralmente `remote:0` = a CPU dele e `remote:1` = a RX 5700, mas **confira pelo nome** na
saída). Os dispositivos do próprio notebook continuam como `cpu:0` e `vulkan:0`.

## 7. Verificar, do mais simples ao mais completo

Faça nesta ordem; **pare no primeiro que falhar** e vá à seção 8. Cada degrau elimina uma causa.

| # | Comando | O que prova | Se falhar |
|---|---|---|---|
| 1 | `ping -c 4 <IP>` | as máquinas se enxergam | cabo, IP, isolamento do Wi-Fi |
| 2 | `make info REMOTE=<IP>:7700` | porta aberta, servidor no ar, chave certa | firewall, servidor parado, chave |
| 3 | `make selftest REMOTE=<IP>:7700` | um cálculo na GPU remota deu o resultado certo | veja a mensagem do `FAIL` |
| 4 | `make bench REMOTE=<IP>:7700 DEVICE=remote:1` | envio, cálculo e retorno medidos, com desvio | — |
| 5 | `make spread REMOTE=<IP>:7700 ARGS=--gpu-only` | se usar as duas GPUs juntas compensa | — |
| 6 | puxar o cabo no meio do passo 4 | falha limpa, sem travar | veja "prazo" abaixo |

**Como ler o passo 4.** Na linha do `upload` e do `download`, a taxa é a da **rede** (mais o
cálculo do HMAC). No Ethernet de 1 Gb/s, o esperado é algo perto de 0,1 GB/s; muito menos que
isso indica cabo ruim, porta de 100 Mb/s ou Wi-Fi. A linha do `compute` é a da GPU, e deve ficar
parecida com a do mesmo `bench` rodado no próprio desktop (`make bench DEVICE=vulkan:0` lá).
**A diferença entre o compute (GB/s) e o upload (0,1 GB/s) é o argumento inteiro do projeto:** a
GPU é centenas de vezes mais rápida que o cabo que a alimenta.

**Como ler o passo 5.** O número `all vs best single` é o ganho de usar as duas sobre a melhor
sozinha. **Abaixo de 1,00× significa que a rede custou mais que a segunda GPU ajudou.** No
container, com loopback, deu 0,70×. Com SAXPY (poucas contas por byte) é esperado que dê
abaixo de 1; cargas com mais conta por byte (multiplicação de matrizes, inferência dividida por
camadas) são as que podem compensar. O número só vale com `--repeat` (padrão 3); use `--repeat 5`
para ver a variação.

**Passo 6 (falha de verdade).** Com um `bench` remoto rodando, puxe o cabo. O esperado: o comando
termina com `timeout` ou `device_lost` em até 30 s (o prazo padrão; menor ou maior com `REMOTE_TIMEOUT_MS`), sem travar, e a próxima execução depois de
religar o cabo funciona. O RODA não reconecta **no meio** de um comando: cada comando abre as conexões ao começar (é o `Registry::probe`), então "reconectar" é rodar o comando de novo. Quem usa a biblioteca chama `probe()` outra vez, depois de destruir buffers e `Runtime` (veja o contrato em `registry.hpp`); isso está testado em loopback (`transport`, `test_reconnect_by_reprobe`: servidor cai, probe com ele fora do ar dá `unavailable` com o motivo, probe com ele de volta e na mesma porta traz o dispositivo e uma operação funciona). Se travar, é um
defeito: anote o que apareceu.

## 8. Quando dá errado

As mensagens abaixo são as reais, em inglês como o programa as imprime (testadas em loopback; as do cabo e do Wi-Fi
devem ser as mesmas). A exceção é o aviso da chave, que é linha de log e ainda sai em português.

| O que você vê | Causa provável | O que fazer |
|---|---|---|
| `Connection refused (is 'roda serve' running on that port?)` | servidor não iniciado, porta diferente, ou firewall com REJECT | confira `make serve` no desktop, a porta e `ss -ltn \| grep 7700`; seção 5 |
| `no answer in N ms (wrong IP, machine off, or a firewall dropping packets?)` | firewall com DROP (o mais comum), IP errado, máquina desligada, redes diferentes | `ping`; confira IP e faixa; seção 5 |
| `Name or service not known` | nome da máquina que o DNS não conhece | use o IP numérico |
| `the server did not prove it has the same key (different key or fake server)` | o `roda.key` do cliente não é o do servidor | copie de novo o mesmo arquivo; compare `sha256sum roda.key` nas duas |
| `authentication refused by the server (different key?)` | idem, visto do outro lado | idem |
| `listen on IP:7700: Address already in use` | outro `roda serve` (ou programa) já usa a porta | encerre o outro ou use `LISTEN=IP:7701` nos dois lados |
| `listen on IP:7700: Cannot assign requested address` | o IP em `LISTEN` não é de nenhuma placa desta máquina | `ip -br addr`; confira o IP |
| funcionava e parou, sem você mexer em nada | o IP mudou (DHCP do roteador) | `ip -br addr` e atualize `REMOTE`; reserve o IP no roteador (4A) |
| `roda[warn] arquivo de chave ... pode ser lido por outros usuários` | permissão da chave aberta | `chmod 600 roda.key` |
| `session lost: ...` / `device_lost` no meio de um comando | cabo saiu, servidor caiu, Wi-Fi caiu, ou prazo de 30 s | veja o motivo na mensagem; reinicie o comando |
| `timeout` só no Wi-Fi, com cabo OK | quadro grande demais para a banda do momento | `ARGS="--max-payload-mib 8"` no `make serve` |
| remote aparece, mas só a CPU, sem a GPU | o servidor não achou a GPU (driver) | rode `make info` **no próprio desktop** |

Para ver mais detalhe do que o servidor recebe, rode-o direto, com o log ligado (a opção `--log`
vai **antes** do comando): `build/roda --log info serve --key-file roda.key --listen <IP>:7700`.

## 9. Segurança

- A conexão tem **autenticação e integridade**, mas **não é cifrada**: quem estiver no meio do
  caminho consegue ler os dados (não consegue alterá-los nem se passar por você). Em cabo direto
  ou rede de casa isso é aceitável; em Wi-Fi público ou rede de terceiros, **não**.
- **Escute só no IP necessário** (`LISTEN=192.168.50.1:7700`), não em `0.0.0.0`. O servidor avisa
  quando escuta fora da própria máquina.
- Se quiser cifrar sem esperar uma versão futura, use um túnel SSH. O servidor escuta só no
  próprio desktop e o cliente fala com ele pelo túnel:

  ```sh
  # DESKTOP
  make serve                                          # 127.0.0.1:7700 (o padrão)
  # NOTEBOOK, terminal 1 (precisa do sshd no desktop):
  ssh -N -L 7700:127.0.0.1:7700 usuario@<IP-DO-DESKTOP>
  # NOTEBOOK, terminal 2:
  make selftest REMOTE=127.0.0.1:7700
  ```

  O túnel cifra tudo, mas gasta CPU nos dois lados e pode reduzir a velocidade; meça. **Este
  caminho não foi testado por mim** (não havia `ssh` no ambiente).
- Ao terminar: `Ctrl+C` no servidor, e remova a regra de firewall e o IP fixo que você criou
  (comandos de desfazer nas seções 4B e 5).

## 10. Registrar o resultado

Quando concluir, preencha as linhas "desktop ↔ notebook por Ethernet / por Wi-Fi" de
[`hardware-matrix.md`](hardware-matrix.md) e guarde as saídas:

```sh
make info REMOTE=<IP>:7700 ARGS=--json > rede-info.json
tools/mk bench --remote <IP>:7700 --key-file roda.key --device remote:1 --json > rede-bench.json
tools/mk spread --remote <IP>:7700 --key-file roda.key --gpu-only --repeat 5 --json > rede-spread.json
```

Anote também: tipo de conexão (cabo via roteador, cabo direto, Wi-Fi 5/6, banda e canal), distância
no caso do Wi-Fi, o `commit` que aparece em `build/roda --version`, e o que **falhou** (falha
documentada também é resultado).
