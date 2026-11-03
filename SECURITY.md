# Segurança

## Relatar uma vulnerabilidade

Não abra issue pública. Use o "Report a vulnerability" (GitHub Security Advisories) do
repositório. Diga a versão (`roda --version` e o commit), o sistema e como reproduzir.

## Modelo de ameaça atual

- Hoje o RODA é uma biblioteca e uma CLI **locais**: não abre porta de rede, não lê arquivo de
  entrada de terceiros e não executa código recebido.
- O único código de GPU executado é o SPIR-V embutido no binário, gerado da fonte em
  `backends/vulkan/shaders/` (o teste `vulkan_spirv_current` confere que bate com a fonte).
- `RODA_VULKAN_LIBRARY` carrega a biblioteca que o usuário indicar: quem controla o ambiente do
  processo já controla o processo; não a use em serviço que aceite ambiente de terceiros.

## Quando houver rede (Fase 4 do plano)

Requisitos que entram antes do primeiro byte na rede: autenticação dos pares, validação e limite
de tamanho de toda mensagem, lista fechada de operações permitidas (nunca execução arbitrária),
prazos em toda espera e escuta só em interface explícita.

## Inventário

`tools/inventory.sh` higieniza a saída (host, usuário, MAC, IP, UUID, serial), mas é rede de
proteção: revise antes de publicar.
