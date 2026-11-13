# Como contribuir

**English:** [`docs/en/CONTRIBUTING.md`](docs/en/CONTRIBUTING.md)

Contribuições com hardware diferente são bem-vindas: o valor do RODA depende de uma matriz de
testes real ([`docs/hardware-matrix.md`](docs/hardware-matrix.md)).

## Relatar um resultado de hardware

1. `make inventory LABEL=<sua-máquina>`; **revise** o arquivo de `inventory/` (veja
   [`docs/testing.md`](docs/testing.md)).
2. `make test` e `make selftest`.
3. Abra uma issue com o inventário revisado, a saída de `build/roda info` e a do selftest.
   Falhou? Isso também é resultado: inclua a mensagem completa.

## Mudar código

- Leia [`CLAUDE.md`](CLAUDE.md) (vale para gente também): organização, Doxygen, regras do Makefile.
- Mudança pequena, um assunto por commit, mensagem em português.
- Todo recurso ou correção ganha um teste que **falha sem a mudança**.
- Antes de abrir o PR: `make check` (e `make vk-validate` se mexeu no Vulkan).
- Mudou um documento que tem versão em inglês (`make docs` lista)? Atualize `docs/en/` no mesmo commit e rode
  `tools/mk docs stamp`; o `make check` falha se a tradução ficou para trás (D-030).
- Não declare suporte a uma GPU/API sem o teste rodado nela.

## O que não aceitamos

- Script que use `sudo`, instale pacote ou altere driver/kernel/firmware.
- Teste que "passa" quando o hardware não existe (use o código 77, pulado).
