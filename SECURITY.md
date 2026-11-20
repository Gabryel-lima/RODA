# Segurança

**English:** [`docs/en/SECURITY.md`](docs/en/SECURITY.md)

## Relatar uma vulnerabilidade

Não abra issue pública. Use o "Report a vulnerability" (GitHub Security Advisories) do
repositório. Diga a versão (`roda --version` e o commit), o sistema e como reproduzir.

## Modelo de ameaça atual

- Sem `roda serve`, o RODA é local: não abre porta e não executa código recebido. O único código
  de GPU é o SPIR-V embutido, gerado da fonte em `backends/vulkan/shaders/` (teste `vulkan_spirv_current`).
- `RODA_VULKAN_LIBRARY` carrega a biblioteca que o usuário indicar: quem controla o ambiente do
  processo já controla o processo.

## Rede (`roda serve`, D-009)

- **Garante:** autenticação mútua por chave de 256 bits (desafio e resposta com HMAC-SHA256,
  nonces dos dois lados); integridade de todo quadro (HMAC com chave de sessão e número de
  sequência: alterar, repetir ou reordenar fecha a conexão); só operações fechadas (buffers,
  cópias, preencher, saxpy, `reduce_sum`, `gemm`, `dense` (f32, fp16, bf16), medir, listar, ping e, só com `--model-dir`, arquivos de modelo), nunca execução de código enviado; limites de tamanho de
  quadro, de buffers e bytes por conexão e de conexões; prazo em toda espera; escuta em
  `127.0.0.1` a menos que outro endereço seja dado.
- **`tools/gui.sh` e `tools/sd.sh` (D-052, D-051):** baixam **código de terceiros** do GitHub (`git clone` de um tag; o commit é **conferido** depois do clone e o `sd.sh` também confere o do submódulo `ggml`) para `.tools/` e o compilam; não usam `sudo`; só o que falta para compilar (glslc, cabeçalhos SPIR-V) vem por `apt download` + `dpkg -x` para dentro do projeto, nunca `apt install`.
  O `roda-gui` abre conexões só quando o usuário aperta Connect (o mesmo cliente de `--remote`, com a chave do arquivo dado) e **nunca** muda rede ou energia. **Falta:** a janela (GLFW/Win32) ainda não existe; o código baixado é de terceiros e **não foi auditado**; só o commit fixado é conferido (um commit comprometido na origem, com o mesmo hash, não existe, mas o conteúdo dele não foi lido).
- **Texto de erro que vem do servidor (D-059):** o cliente trata a mensagem de erro de um `roda serve` como **não confiável**: só ASCII imprimível (0x20 a 0x7E), cada sequência de outros bytes (controle, ESC, UTF-8) vira um `?`, no máximo 1024 bytes (`sanitize_remote_text`; testado com um servidor hostil que responde ao handshake com sequências de escape do terminal). O protocolo não mudou. As cadeias do `DeviceInfo` que o servidor manda (`id`, `backend`, `name`, `driver`, `api_version`, `pci_address`) passam pelo mesmo filtro (D-060). **Falta:** o **idioma** do texto não é conferido; uma operação nova do protocolo que leia cadeia tem de usar o filtro.
- **`tools/glslang.sh` (D-058):** baixa um **binário de terceiros** (`glslang-tools`, um `.deb`) por `http` do pool do `archive.ubuntu.com` para `.tools/glslang/` e o **executa** (`--version`, depois no `make shaders` e nos testes). A defesa é o **SHA-256 fixado no script, conferido antes de abrir o pacote** (soma errada: o arquivo é descartado e nada é extraído); a extração é `dpkg -x`, sem `sudo` e sem `apt install`. **Falta:** não há assinatura (o transporte é `http` e a única raiz de confiança é a soma que mora neste repositório; quem muda o script muda a soma); o pool pode remover a versão (aí o download falha e a fixação precisa ser trocada).
- **Energia no `roda info` (D-050):** o `info` agora **lê** o sysfs da DRM e **executa programas de nome fixo**, resolvidos pelo `PATH` (`nvidia-smi`, `powerprofilesctl` no Linux; `nvidia-smi` e `powercfg` no Windows), só com argumentos de consulta e com prazo de 5 s no Linux; a saída é lida até 64 KiB e interpretada, nunca executada.
  Nada é gravado nem mudado: os comandos que sobem a energia são **mostrados**, nunca executados. **Falta:** um `PATH` hostil faria o `info` rodar outro programa com o nome `nvidia-smi` (a mesma confiança de qualquer ferramenta de linha de comando); o prazo de 5 s não existe no Windows.
- **Não garante:** **sigilo** (os dados vão em claro) nem proteção contra quem tem a chave. Um
  cliente autenticado pode ocupar a memória dos dispositivos até os limites configurados.
- **Arquivos de modelo (D-044, desligado por padrão):** com `roda serve --model-dir DIR`, um cliente **autenticado** pode **gravar arquivos em DIR**
  (`roda model-put`) e pedir ao servidor que meça a leitura do disco dele nesses arquivos ou diga se um nome existe e de que tamanho (`model_stat`: só metadados, por `lstat`, sem seguir link simbólico). É a primeira operação que **escreve no disco do servidor**, por isso: só com a opção
  (sem ela, tudo volta `not_supported`); só em `DIR`; nome validado (1 a 64 caracteres de `A-Z a-z 0-9 . _ -`, sem começar com ponto: nada de `..`, de `/` nem de arquivo oculto); tamanho limitado
  (`--max-model-gib`, padrão 64) e conferido **antes** de abrir o arquivo; espaço livre exigido (tamanho + 256 MiB); um envio por conexão, **só em sequência**; grava num parcial `.part-<nome>` (`O_EXCL`, `O_NOFOLLOW`, modo 0600) e **só publica**
  (troca atômica de nome) se o tamanho e a soma SHA-256 **do arquivo todo** batem (um parcial adulterado nunca é publicado); o parcial é apagado se algo falha ou se o cliente cancela, e **fica se a conexão cai**, para o envio ser **retomado** (D-047; um link simbólico ou um parcial maior que o prometido é descartado, não seguido); a leitura para medir **não segue link simbólico**.
  **Cota total** opcional (`--model-quota-gib`, D-047): os arquivos da pasta, parciais incluídos, mais o envio novo não passam dela; conferida antes de abrir qualquer arquivo. Nunca executa o que recebe.
  **Falta:** **sem cota (o padrão), parciais de nomes diferentes se acumulam** e nenhum expira sozinho; o `O_NOFOLLOW` da retomada e a conferência de espaço livre **não têm teste próprio**; os arquivos viajam **em claro** (a soma garante integridade, não sigilo).
- **Criptografia própria:** SHA-256 e HMAC implementados no projeto (~150 linhas), conferidos com
  os vetores oficiais. Para uso fora de uma rede de casa, prefira um túnel (SSH, WireGuard).
- **Chave:** `roda keygen` cria com permissão 0600 e não sobrescreve; o `roda` avisa se o arquivo
  for legível por outros. Nunca ponha a chave no git (`*.key` está no `.gitignore`).

## Uso local, o pacote do Windows e o que ainda falta (D-036, 2026-11-14)

O foco é **local**: duas máquinas no **cabo Ethernet direto**. Decisão do dono: **sem cifragem por enquanto**; antes de usar fora
do cabo (Wi-Fi, roteador, internet), este item volta (túnel SSH/WireGuard ou cifragem no protocolo).

- **Nada é instalado.** O pacote do Windows (`make win-package`) é uma pasta portátil: o `roda.exe` estático, um `roda-check.cmd`
  **só de leitura** e os leia-me. Não cria serviço, não grava no registro, não abre porta (o Windows é só **cliente** hoje). O
  único comando que pede administrador (endereço fixo da porta de cabo, `netsh`) é **mostrado** com o desfazer, nunca executado.
- **A chave nunca vai no pacote** (teste `tools_winpkg`): leve-a à parte. No Linux o `roda` avisa se ela for legível por outros; no
  Windows ela fica protegida só pela pasta do usuário.
- **O loader do Vulkan no Windows** (`vulkan-1.dll`) é aberto **só de `System32`** (D-043), nunca da pasta do programa nem da atual: uma DLL
  plantada ao lado do `roda.exe` não é executada. `RODA_VULKAN_LIBRARY` abre o caminho que o usuário der (mesma confiança do Linux).
  **Não conferido no Windows de verdade** (só compila e o teste `tools_win_vulkan` confere o código).
- **`link.sh alvo`** (D-040) usa `sudo` **só no desktop ao vivo** (sessão descartável): IP fixo da faixa do cabo e a energia das placas **AMD** em `high`. Mostra cada
  comando e o desfazer e pergunta antes; fora do ao vivo só com `--yes`; `alvo desfazer` reverte. A origem vira o **gateway e o DNS** do desktop (confie nela: cabo
  direto). **Não abre porta nova** (o `roda serve` é o de sempre) e **não mexe em NVIDIA nem Intel** (caminho a conferir). Só foi conferido com simulação.
  O nível de energia de antes fica num **arquivo de estado** (`$XDG_RUNTIME_DIR/roda-alvo-power.state` ou `/tmp/`, modo 600) que o `desfazer` usa num `sudo tee`: por isso só vale se for arquivo **seu**, não link simbólico, com
  níveis da lista fechada do `amdgpu` e só para placas AMD que o sistema lista na hora; qualquer outra coisa é ignorada e a placa volta a `auto`.
- **No Linux**, as mudanças de sistema que o projeto faz são as de D-019/D-020 (a conexão `roda-direto` do NetworkManager e o SSH da
  sessão ao vivo), sempre perguntando antes e com desfazer (`make link-down`).

**Falta (itens em aberto, por ordem de risco):**
1. **Sigilo** na rede (hoje os dados vão em claro; só cabo direto ou rede de confiança).
2. **ACL da chave no Windows** (hoje depende das permissões da pasta do usuário).
3. **Assinatura do executável** do Windows (o SmartScreen avisa; sem assinatura, confira o `SHA256SUMS` do pacote).
4. **Servidor no Windows** ainda não existe; quando existir, terá a mesma lista fechada de operações e os mesmos limites, e uma regra
   de firewall só para a porta, mostrada (não aplicada) pelo programa.
5. **Interface gráfica** (D-037): quando existir, não abre porta nem HTTP; chama a biblioteca por dentro.

## Inventário

`tools/inventory.sh` higieniza a saída (host, usuário, MAC, IP, UUID, serial), mas é rede de
proteção: revise antes de publicar.
