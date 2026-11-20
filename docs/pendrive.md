# Desktop com Windows: Ubuntu ao vivo pelo pendrive

**English:** [`en/pendrive.md`](en/pendrive.md)

> **Caminho testado (2026-11-12):** sem segundo pendrive e sem compilar no desktop, com os arquivos indo pelo cabo e o
> notebook comandando tudo, está em [`cabo-direto.md`](cabo-direto.md). **Passo a passo mais curto, com o pendrive já
> preparado pelo projeto (`make connect`, `make usb`): [`CONECTAR.md`](CONECTAR.md).** Este guia continua valendo para as seções 1 e 2
> (gravar e dar boot) e como alternativa (compilar no desktop, levar tudo num pendrive B).

O desktop (RX 5700) só tem Windows, e o RODA hoje só roda em Linux. A solução que escolhemos
([D-010](DECISOES.md)) é **dar boot por um pendrive com o Ubuntu, usar o RODA ali e desligar**:
o disco do Windows **não é tocado**. Ao reiniciar sem o pendrive, o Windows volta como estava.

> **Estado honesto:** eu não tenho esse hardware aqui. Os comandos do RODA deste guia foram
> testados no container; o que depende da sua BIOS, do pendrive e do driver da RX 5700 está escrito
> a partir da documentação do Ubuntu e do Mesa, e **ninguém o rodou nessa máquina ainda**. Se algo
> não bater com o que você vê na tela, o certo é parar e me contar o que apareceu.

## O que você precisa

| Item | Para quê | Observação |
|---|---|---|
| **Pendrive A** (≥ 8 GB) | o Ubuntu | **tudo que estiver nele será apagado** ao gravar |
| **Pendrive B** (qualquer um) | levar o código e trazer o relatório | formate como **exFAT ou FAT32** (o NTFS pode abrir só para leitura) |
| Cabo de rede no desktop | internet para instalar pacotes e, depois, a conexão com o notebook | Wi-Fi do desktop pode funcionar, mas o cabo é mais simples |
| ≥ 4 GB de RAM livres | numa sessão ao vivo o "disco" é a memória | confira com `make preflight` |

Não é preciso ter o Ubuntu instalado em lugar nenhum, nem mudar a BIOS além de **escolher o
pendrive no menu de boot uma vez**.

## 1. Preparar tudo antes de reiniciar o desktop

**No notebook (Linux), na pasta do RODA:**

```sh
make bundle          # cria dist/roda-<commit>.tar.gz e o .sha256 (inclui o que você mudou e não commitou)
make keygen          # cria roda.key (a chave da rede; veja o porquê abaixo)
```

Copie para o **pendrive B**: o `dist/roda-*.tar.gz`, o `dist/roda-*.sha256` e o `roda.key`.

*Por que a chave nasce aqui:* na sessão ao vivo tudo some ao desligar. Se a chave fosse criada
no desktop, você a perderia. Criada no notebook e levada no pendrive, ela vale para quantas
sessões ao vivo você fizer. Trate o arquivo como uma senha.

**No Windows (ou em qualquer PC):**

1. Baixe o **Ubuntu Desktop LTS** em ubuntu.com/download/desktop: a **26.04** foi a testada (2026-11-12), e a 24.04 é a
   mínima para compilar. A 22.04 traz um compilador antigo demais e o RODA não compila nela.
2. Opcional, mas recomendado: confira o download. No PowerShell,
   `Get-FileHash .\ubuntu-24.04*.iso -Algorithm SHA256` e compare com o `SHA256SUMS` da mesma página.
3. Grave a ISO no **pendrive A** com o [Rufus](https://rufus.ie) ou o
   [balenaEtcher](https://etcher.balena.io) (escolha a ISO, escolha o pendrive, gravar; deixe as
   opções padrão que o programa propõe para uma ISO do Ubuntu).
4. **Salve o que estiver aberto no Windows.** Se o seu Windows usa **BitLocker ou "criptografia de
   dispositivo"**, anote a chave de recuperação antes (conta Microsoft → Dispositivos → chave de
   recuperação). Escolher o pendrive no menu de boot, uma vez, normalmente não a aciona; mexer em
   Secure Boot ou outras opções da BIOS pode acioná-la. Por isso: **não mexa em nada da BIOS.**

## 2. Dar boot pelo pendrive

1. Com os pendrives A e B espetados, **reinicie** e, assim que a tela do fabricante aparecer,
   aperte a tecla do **menu de boot** (varia: F12, F11, F8, F10 ou Esc; costuma estar escrita na tela).
2. Escolha a entrada do pendrive A (algo como `UEFI: <nome do pendrive>`).
3. No menu do Ubuntu, deixe a primeira opção (**Try or Install Ubuntu**).
4. Na tela que pergunta o que fazer, clique em **"Try Ubuntu"** (Experimentar).
   **Nunca em "Install Ubuntu"**: é esse botão que formata discos.
5. Feche o assistente de boas-vindas. **Não clique nos discos do Windows** no gerenciador de arquivos:
   nada neles é necessário.

Secure Boot ligado não impede o Ubuntu (a ISO oficial é assinada).

## 3. Preparar o RODA na sessão ao vivo

Abra um terminal (`Ctrl+Alt+T`). O pendrive B aparece no gerenciador de arquivos e em
`/media/ubuntu/<nome do pendrive>`.

```sh
ls /media/ubuntu/                                  # confira o nome do pendrive B
cp /media/ubuntu/<nome>/roda-*.tar.gz /media/ubuntu/<nome>/roda-*.sha256 /media/ubuntu/<nome>/roda.key ~/
cd ~ && sha256sum -c roda-*.sha256                 # tem de dizer OK
tar xzf roda-*.tar.gz && mv roda.key roda/ && cd roda
chmod 600 roda.key
sh tools/preflight.sh                              # o que falta, SEM instalar nada
```

O `preflight` lista `OK`, `AVISO` e `FALTA`. Numa sessão ao vivo nova, vai faltar quase tudo, e
no fim ele imprime a linha de instalação. Copie e rode essa linha **você mesmo** (a sessão é
descartável; o script não instala por conta própria). No Ubuntu 24.04 é:

```sh
sudo apt update && sudo apt install -y git build-essential cmake libvulkan-dev vulkan-tools mesa-vulkan-drivers
sh tools/preflight.sh                              # de novo: agora tem de dizer "pronto para compilar"
```

Esta é a conferência que importa antes de seguir: **a RX 5700 tem de aparecer.**

```sh
vulkaninfo --summary | grep -E 'deviceName|driverName'
#   esperado: algo como "AMD Radeon RX 5700 (RADV NAVI10)" e driverName = radv
#   ruim:     só "llvmpipe" (é o driver por software: a placa NÃO está sendo usada; veja a seção 6)
```

## 4. Provar a RX 5700 (Fase 1)

```sh
make                                               # compila (alguns minutos; avisos não são erro)
make test                                          # "Skipped" = hardware ausente, não é erro
make info                                          # a RX 5700 tem de aparecer como vulkan:N, type=discrete_gpu
make selftest                                      # tem de dar PASS em vulkan:N
make report LABEL=desktop-rx5700                   # tudo isso e mais, num arquivo só
```

O `make report` junta pré-requisitos, inventário, versão do código, testes, `selftest` e `bench`
em **um arquivo**: `inventory/<data>-desktop-rx5700-relatorio.md`. Ele troca nome da máquina,
usuário, IPs, MAC e números de série por marcadores, mas leia antes de compartilhar. Leva alguns
minutos; para só conferir que funciona, `make report LABEL=teste ARGS=--quick` (segundos, sem
testes, e os números do bench **não valem**).

**Salve o relatório fora da sessão antes de desligar:**

```sh
cp inventory/*relatorio.md /media/ubuntu/<nome do pendrive B>/
```

Ao desligar, tudo o que estiver só na sessão some. Depois, me traga o arquivo (cole aqui) e eu
preencho a linha da RX 5700 em [`hardware-matrix.md`](hardware-matrix.md) e a entrada do
histórico.

## 5. Ligar ao notebook (a mesma sessão, se quiser)

Com a RX 5700 provada, o desktop vira o **servidor**. O guia [`rede.md`](rede.md) tem todos os
detalhes; no desktop ao vivo:

```sh
ip -br addr                                        # o IP do desktop (cabo via roteador: seção 4A do rede.md)
make serve LISTEN=<IP-DO-DESKTOP>:7700             # deixe rodando; Ctrl+C para parar
```

No notebook: `make selftest REMOTE=<IP-DO-DESKTOP>:7700`, e siga a verificação em degraus da seção
7 do `rede.md`. A chave é a mesma `roda.key` (você a levou no pendrive B). O firewall do Ubuntu ao
vivo vem **desligado**, então não há regra de firewall a criar nesse lado. Para cabo direto
(sem roteador), use a seção 4B do `rede.md` nos dois lados; no desktop ao vivo, os mesmos
comandos `ip addr add` valem e somem ao desligar.

## 6. Quando dá errado

| O que você vê | Causa provável | O que fazer |
|---|---|---|
| O pendrive não aparece no menu de boot | porta USB, ou ISO mal gravada | outra porta (de preferência USB 2.0, traseira); grave de novo |
| Tela preta ao iniciar o Ubuntu | driver gráfico ao iniciar | espere 1–2 min; se persistir, escolha **"Ubuntu (safe graphics)"**. **Atenção:** o modo seguro desliga o driver da GPU, então o teste da RX 5700 **não vale** nele; me conte o que aconteceu |
| `vulkaninfo` lista só `llvmpipe` | o driver `amdgpu` não carregou | `lspci -nnk \| grep -A3 -i vga` (procure `Kernel driver in use: amdgpu`); `ls /dev/dri` (tem de ter `renderD128`); `sudo dmesg \| grep -i amdgpu \| tail -20`; `dpkg -l mesa-vulkan-drivers`. Cole a saída aqui |
| `make` falha em `<format>` | Ubuntu mais antigo que 24.04 | grave a ISO **24.04** |
| `make preflight` diz `FALTA cabeçalhos do Vulkan` | falta o `libvulkan-dev` | a linha de instalação do preflight |
| "No space left on device" | a RAM é o disco da sessão | feche o navegador; `df -h /`; 8 GB de RAM resolvem |
| O pendrive B abre só para leitura | formato NTFS | reformate como exFAT ou FAT32, ou cole o relatório no chat |
| Esqueci de copiar o relatório e desliguei | a sessão é descartável | rode `make report` de novo numa sessão nova; por isso o `make bundle` é pequeno e rápido de levar |

## 7. Terminar

1. Copie o relatório para o pendrive B (seção 4).
2. **Desligue** pelo menu do Ubuntu e, quando pedir, remova os pendrives e aperte Enter.
3. O desktop volta a iniciar o Windows normalmente. Nada foi instalado nem alterado nele.

## E o port nativo para Windows?

Fica **adiado, não descartado** ([D-010](DECISOES.md), [`PENDENCIAS.md`](PENDENCIAS.md)). É um
trabalho pequeno (~67 linhas de código em 8 arquivos usam recursos só de Linux), mas só compila e
roda a parte sem GPU aqui; a primeira execução real na RX 5700 seria sua de qualquer forma. O
pendrive prova a mesma coisa hoje, com o driver (RADV) que o plano previa, sem escrever código novo.
