# Ligar um computador no outro: o passo a passo

**English:** [`en/CONECTAR.md`](en/CONECTAR.md)

Para quem não quer ler a documentação inteira. Um comando mostra **em que passo você está** e qual é o próximo:

```sh
make connect
```

Ele só lê (não muda nada), e pode ser repetido quantas vezes quiser. Quando algo falta, imprime uma linha `AGORA (passo N): <comando>`.
Rode o comando, depois rode `make connect` de novo, até aparecer `ORIGEM PRONTA`.

## Os dois papéis

| | Origem | Alvo |
|---|---|---|
| **O que é** | a máquina de onde você manda o trabalho e onde você digita (hoje: o notebook) | a máquina que **empresta** a GPU (hoje: o desktop da RX 5700) |
| **Tem** | o código, o compilador, o binário `roda`, a chave | só o necessário para rodar o `roda` (distro ao vivo no pendrive) |
| **Ordem** | **sempre primeiro** | só depois que a origem estiver pronta |

A origem vem primeiro porque o alvo não deve ligar tentando falar com uma máquina que ainda não está escutando nem
configurada. Os scripts do alvo conferem isso e **param** com o motivo, sem enviar nada.

## Caminho A: cabo direto + pendrive (o caminho da RX 5700)

Na **origem**:

| Passo | Comando | Se falhar |
|---|---|---|
| 1. compilar | `make` (máquina de 8 GB: `make JOBS=2`) | `make preflight` diz o que instalar; o comando de instalação é seu, o projeto não instala nada |
| 2. chave | `make keygen` | se já existe, ele não sobrescreve; está certo |
| 3. cabo | ligue o cabo nas duas pontas | `make link ARGS=check` mostra a porta e o sinal; várias portas: `make connect IFACE=<nome>` |
| 4. IP | `make link ARGS='apply --share-internet'` | cria só a conexão `roda-direto` do NetworkManager, sem sudo. Se o NetworkManager recusar, o comando com `sudo` vem impresso para você rodar. Desfazer: `make link ARGS=undo` |
| (confirme) | `make connect` | tem de dizer `ORIGEM PRONTA` |
| 5. pendrive | `make usb` e depois `make usb ARGS='prepare --to <pasta>'` | veja "O pendrive" abaixo |

No **alvo**: ligue com o pendrive e, num terminal, **uma linha** (o `prepare` imprime a forma exata para o seu pendrive):

```sh
sh /media/ubuntu/<nome do pendrive>/roda-kit/roda-auto.sh
```

Ele segue em ordem e **para na primeira etapa que falhar**, dizendo o que fazer: sessão ao vivo, cópia do kit, somas
(`SHA256SUMS`), IP do cabo, a origem responde, `roda info`, `roda selftest` e, só então, `roda serve`. O registro fica em
`auto.log` no pendrive. Quando aparecer `Emprestando em <IP>:7700`, na **origem**:

```sh
make link ARGS=check                          # cabo, IP, porta e chave
make selftest REMOTE=<IP>:7700                # a GPU do alvo, vista daqui como remote:N
make spread   REMOTE=<IP>:7700 ARGS=--gpu-only
make link ARGS=undo                           # no fim, desfaz a conexão roda-direto
```

### O pendrive

`make usb` (só leitura) lista os discos USB **removíveis** e diz qual partição é gravável. Regras de segurança, todas testadas:

- só aceita disco USB com `RM=1`; um SSD/HD externo (`RM=0`) é recusado, mesmo que seja USB. **No seu notebook o SSD do sistema é
  USB** (`sda`, montado em `/`): ele é recusado;
- recusa qualquer disco com partição ou volume (LVM, cripto) do sistema montado, seguindo a cadeia de pais;
- nunca formata, cria partição, escreve no disco cru nem usa `sudo`: só **copia arquivos** para uma partição **já montada,
  gravável** (FAT32, exFAT, ext4...) numa pasta `roda-kit/`;
- um pendrive só com a distro (ISO gravada) tem partição **somente leitura**: não há onde gravar. Use um **segundo pendrive
  pequeno** (como em [`pendrive.md`](pendrive.md)) para o kit.

O `prepare` se recusa a gravar se a origem não está pronta, e diz o que falta. A chave (`roda.key`) vai **sem cifragem** no
pendrive: guarde-o como uma senha e apague a pasta depois.

**Ainda não foi rodado com um pendrive de verdade nem num boot ao vivo** (só com `lsblk`, `ip` e `ping` falsos nos testes).

## Caminho B: cabo direto, alvo já ligado e com internet pelo cabo (sem pendrive)

Origem: passos 1 a 4 acima; depois `make link ARGS=offer` (imprime a linha que o alvo digita). Alvo, a única linha:
`cd && wget -qO link.sh http://192.168.50.2:8000/link.sh && sh link.sh serve`. Detalhes e o caminho por SSH (o notebook comanda
tudo): [`cabo-direto.md`](cabo-direto.md) e [`rede.md`](rede.md).

## Caminho C: sem cabo (as duas máquinas na mesma rede, Wi-Fi ou roteador)

**Não testado** (inferência: o `roda serve` escuta em qualquer IP). No alvo: `roda serve --listen <IP do alvo>:7700 --key-file roda.key`;
na origem: `make info REMOTE=<IP do alvo>:7700`. A chave precisa chegar ao alvo (pendrive). A rede **não tem sigilo** ([D-009](DECISOES.md)):
use só em rede em que você confia. Wi-Fi tem queda e latência; a reconexão automática ainda não existe
([`PENDENCIAS.md`](PENDENCIAS.md)).

## Mais de uma máquina alvo

Um alvo por vez, cada um com seu IP: o `make link` e o `roda-auto.sh` usam a faixa `192.168.50.x`. Para o segundo alvo, use uma
faixa ou um IP diferente (`--net`, `--peer`) e outro `REMOTE=`. O fluxo guiado para vários alvos ao mesmo tempo ainda não existe
([`PENDENCIAS.md`](PENDENCIAS.md)).

## O que ainda NÃO é automático

O alvo ainda precisa de **uma linha digitada** por boot. Abrir o terminal e rodar o `roda-auto.sh` sozinho no boot do ao vivo
é pesquisa (hipóteses em [D-027](DECISOES.md) e em [`PENDENCIAS.md`](PENDENCIAS.md)), e só vale depois de testado num boot real.
