# Cabo direto, notebook → desktop ao vivo: o passo a passo testado

**English:** [`en/cabo-direto.md`](en/cabo-direto.md)

Este é o caminho que **funcionou de ponta a ponta em 2026-11-12** ([H-010](HISTORICO.md#h-010)): o notebook usa a
RX 5700 do desktop pela rede, e no desktop se digita **uma linha**. É a referência para reproduzir o resultado e o
caminho de reserva enquanto o pendrive que se configura sozinho não existir (ou se ele falhar), veja
[`PENDENCIAS.md`](PENDENCIAS.md). Os porquês estão em [D-019](DECISOES.md) e [D-020](DECISOES.md); as opções, em
[`FERRAMENTAS.md`](FERRAMENTAS.md#make-link).

> **Fato, inferência e hipótese.** Tudo marcado como "visto" saiu da execução de 2026-11-12, nas máquinas da tabela
> abaixo. Em outra versão do Ubuntu, do Mesa ou do NetworkManager, os passos devem valer, mas isso é **inferência** até
> alguém rodar. O caminho sem SSH (seção 6) e o totalmente manual (seção 7) **não foram rodados** nessa forma exata.

## 0. O ambiente em que foi testado

| | Notebook (cliente, tem o código) | Desktop (servidor, empresta a GPU) |
|---|---|---|
| Sistema | Ubuntu 26.04.1 LTS instalado, kernel 7.0.0-43 | Ubuntu 26.04.1 LTS **ao vivo** por pendrive, kernel 7.0.0-30 |
| GPU usada | NVIDIA RTX 4050 Laptop, driver 595.99.02 | AMD Radeon RX 5700, RADV (Mesa 26.0.8) |
| Rede | porta de cabo `enp63s0` + Wi-Fi com internet | porta de cabo, **sem internet própria** |
| Ligação | um cabo de rede comum, direto entre as duas, sem roteador; link de 1000 Mb/s | |
| Código | `1e1223b` mais as mudanças de H-010/H-011 | só o binário, levado pronto (não compila lá) |

**Por que o binário roda no desktop sem compilar:** ele pede só `GLIBC_2.38` e `GLIBCXX_3.4.31`
(`objdump -T build/roda`), que o Ubuntu 24.04 e o 26.04 têm. Visto no 26.04; no 24.04 é inferência.

## 1. Antes de ligar o desktop (no notebook)

```sh
make                 # o binário que vai para o desktop sai daqui (build/roda)
make keygen          # só se não existir roda.key (não sobrescreve)
```

Grave um pendrive com o Ubuntu (26.04 testado; 24.04 deve servir) seguindo [`pendrive.md`](pendrive.md), seções 1 e 2:
boot pelo menu (na placa Gigabyte, **F12**), **"Try Ubuntu"**, nunca "Install". **Não mexa na BIOS.** Ligue o cabo nas
duas máquinas. **Não é preciso um segundo pendrive**: os arquivos vão pelo cabo.

## 2. Notebook: IP no cabo e internet emprestada

```sh
make link ARGS='apply --share-internet'
```

Pergunta `[s/N]`; responda `s`. Cria a conexão `roda-direto` do NetworkManager em modo *shared*: o notebook fica com
`192.168.50.2` e o desktop recebe um IP por DHCP e internet através do Wi-Fi do notebook. Não pede `sudo` (o
NetworkManager autoriza o usuário da sessão). Visto:

```text
IP na faixa 192.168.50.0/24
         criar e ativar a conexão roda-direto (192.168.50.2/24 por compartilhamento da internet desta máquina) em enp63s0? [s/N] s
  OK     enp63s0 tem 192.168.50.2 (conexão roda-direto; desfazer: make link ARGS=undo)
```

Um `AVISO`/`FALTA` sobre a outra ponta nesta hora é normal: o desktop ainda não serve nada.
**Desfazer:** `make link ARGS=undo` (seção 5).

## 3. Notebook: servir os arquivos pelo cabo

```sh
make link ARGS=offer        # ou, para dar mais tempo: tools/mk link offer --minutes 30
```

Serve `roda`, `roda.key`, `link.sh` e a chave SSH pública **só no IP do cabo** (`192.168.50.2:8000`), por 10 minutos
(até 120 com `--minutes`), e imprime a linha do desktop. Deixe o terminal aberto. Na primeira vez, cria
`roda-ssh.key` na pasta do projeto (fora do git; trate como senha).

## 4. Desktop: a única linha digitada lá

Terminal do desktop (`Ctrl+Alt+T`):

```sh
cd && wget -O link.sh http://192.168.50.2:8000/link.sh && sh link.sh accept
```

Confira a **porta 8000**. O `wget` sem `-q` mostra o erro se algo falhar. O `accept` baixa a chave do notebook e confere a
soma, instala o `openssh-server` (um a dois minutos, pela internet emprestada) e o deixa aceitar **só** essa chave, **só**
no IP do cabo, sem senha. Depois, confere tudo com `sshd -T`. Termina com
`pronto: o notebook assume daqui`. Daqui em diante, nada mais é digitado no desktop.

## 5. Notebook: comandar o desktop e usar a RX 5700

```sh
make link ARGS=remote
```

Envia o binário, a chave e o `link.sh` para `~/roda` do desktop. Lá, roda `info`, depois `selftest` e, se passarem,
`roda serve`; mostra o log do desktop e espera a porta 7700 abrir. Visto (trecho):

```text
  OK     SSH em ubuntu@192.168.50.125
  OK     enviados roda, roda.key e link.sh para ~/roda
  |   PASS vulkan:0   AMD Radeon RX 5700 (RADV NAVI10): 31.379 ms, max_rel_error=0, mismatches=0
  | listening on 192.168.50.125:7700 with 3 device(s); Ctrl+C to stop
  OK     o roda serve do desktop aceita conexão em 192.168.50.125:7700
```

O IP do desktop (aqui `.125`) vem do DHCP e pode mudar; use o que o `remote` imprimir:

```sh
make info     REMOTE=192.168.50.125:7700           # a RX 5700 aparece como remote:1
make selftest REMOTE=192.168.50.125:7700           # visto: os 7 dispositivos PASS, erro 0
make bench    REMOTE=192.168.50.125:7700 DEVICE=remote:1 REPEAT=10
make spread   REMOTE=192.168.50.125:7700 ARGS=--gpu-only
```

Visto no `bench` (n=2^22, uma medição só; não prova desempenho geral): envio 307 ms (0,11 GB/s), cálculo 1,36 ms na GPU,
retorno 250 ms (0,07 GB/s). A rede leva ~99,6% do tempo.

**Testar a queda do cabo** (uma pessoa junto ao cabo; ~2 minutos):

```sh
make link ARGS=droptest     # ele avisa quando PUXAR e quando RECOLOCAR; no fim, OK/FALTA para cada lado
```

**Terminar:**

```sh
make link ARGS=halt         # para o serve do desktop
make link ARGS=undo         # notebook: apaga a roda-direto (a porta volta ao que era; some o DHCP/NAT)
```

No desktop, desligue pelo menu e tire o pendrive. O SSH, a chave e os arquivos somem com a sessão ao vivo. O Windows não é
tocado. No próximo boot, repita a partir da seção 2 (a seção 1 só se o código mudou).

## 6. Sem SSH (se o `accept` não der certo)

Mesmas seções 2 e 3. No desktop, no lugar da seção 4:

```sh
cd && wget -O link.sh http://192.168.50.2:8000/link.sh && sh link.sh serve
```

Sem binário ao lado, o `serve` baixa o resto do notebook (o gateway do desktop no modo shared) e confere as somas. Depois,
roda `info` e `selftest` e empresta. O terminal do desktop fica ocupado até `Ctrl+C`. No notebook, `make link` sozinho
acha o IP do desktop e imprime os `make ... REMOTE=`. **Não rodado assim** (o caminho foi coberto pelos testes com
programas falsos).

## 7. Totalmente manual, sem o `link.sh`

Para quando o script falhar de um jeito que não dá para corrigir na hora. São os mesmos efeitos, comando a comando; cada
um diz como desfazer. **Não rodado nesta forma**: são os comandos que o script executa, escritos por extenso.

**Notebook:**

```sh
nmcli connection add type ethernet ifname enp63s0 con-name roda-direto autoconnect no \
      ipv4.method shared ipv4.addresses 192.168.50.2/24 ipv6.method ignore
nmcli connection up roda-direto                     # se recusar, ponha sudo na frente
# desfazer: nmcli connection delete roda-direto

mkdir -p /tmp/roda-kit && cp build/roda roda.key /tmp/roda-kit/ && chmod 600 /tmp/roda-kit/roda.key
(cd /tmp/roda-kit && sha256sum roda roda.key > SHA256SUMS)
python3 -m http.server 8000 --bind 192.168.50.2 --directory /tmp/roda-kit   # Ctrl+C para parar
```

**Desktop:**

```sh
ip -br addr                                          # a porta de cabo tem de ter um 192.168.50.x
mkdir -p ~/roda && cd ~/roda
for f in roda roda.key SHA256SUMS; do wget -O $f http://192.168.50.2:8000/$f; done
sha256sum -c SHA256SUMS                              # tudo OK
chmod +x roda && chmod 600 roda.key
./roda info                                          # a RX 5700 como vulkan:N, type=discrete_gpu
./roda selftest                                      # PASS em todos
./roda serve --listen <IP-DO-DESKTOP>:7700 --key-file roda.key
```

**Notebook:** `make selftest REMOTE=<IP-DO-DESKTOP>:7700` e os demais da seção 5.

Sem o modo shared (por exemplo, sem NetworkManager): IP fixo nas duas pontas, como na
[seção 4B do `rede.md`](rede.md), e `--bind 192.168.50.2` continua valendo no notebook.

## 8. O que deu errado em 2026-11-12, e o que fazer

| O que apareceu | Causa | O que fazer |
|---|---|---|
| `wget` "conexão recusada" no desktop | porta digitada errada (`800` em vez de `8000`) | confira `:8000` |
| A linha do desktop "rodou normal", mas nada aconteceu | `wget -q` falhou calado (o `offer` estava fechado) e o `&&` parou o resto | use `wget` sem `-q` (como acima); confira se o `offer` está no ar |
| `FALTA isto não é uma sessão ao vivo` no desktop | o ao vivo atual não escreve `boot=casper` na linha de boot | corrigido no `link.sh` (reconhece `/casper/`, `/cdrom`); baixe o `link.sh` novo |
| O desktop oferecia senha no SSH e escutava em todos os IPs | o `sshd_config` do ao vivo não inclui a pasta `.d` | corrigido no `accept` (põe o `Include` no topo e confere com `sshd -T`; se não bater, desliga o SSH) |
| `remote` diz que o SSH não aceitou, mas a mão funciona | caminho do projeto com espaço partia a chave | corrigido no `link.sh` |
| `remote` trava depois de "enviados" | o `serve` em segundo plano segurava a sessão SSH | corrigido no `link.sh` |
| `make link ARGS=serve` rodado **no notebook** | comando certo, máquina errada: emprestou as GPUs do notebook | o `serve` é do desktop; no notebook use `remote` |
| `FALTA nada escuta em 192.168.50.1:7700` | no shared o desktop pega IP por DHCP, não `.1` | o `link.sh` agora acha o IP pela tabela de vizinhos; ou `PEER=<IP>` |
| O `offer` parou | prazo de 10 min | `tools/mk link offer --minutes 30` |
