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
  cópias, preencher, saxpy, `reduce_sum`, `gemm`, listar, ping), nunca execução de código enviado; limites de tamanho de
  quadro, de buffers e bytes por conexão e de conexões; prazo em toda espera; escuta em
  `127.0.0.1` a menos que outro endereço seja dado.
- **Não garante:** **sigilo** (os dados vão em claro) nem proteção contra quem tem a chave. Um
  cliente autenticado pode ocupar a memória dos dispositivos até os limites configurados.
- **Criptografia própria:** SHA-256 e HMAC implementados no projeto (~150 linhas), conferidos com
  os vetores oficiais. Para uso fora de uma rede de casa, prefira um túnel (SSH, WireGuard).
- **Chave:** `roda keygen` cria com permissão 0600 e não sobrescreve; o `roda` avisa se o arquivo
  for legível por outros. Nunca ponha a chave no git (`*.key` está no `.gitignore`).

## Inventário

`tools/inventory.sh` higieniza a saída (host, usuário, MAC, IP, UUID, serial), mas é rede de
proteção: revise antes de publicar.
