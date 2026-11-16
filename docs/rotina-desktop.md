# Rotina do desktop ao vivo a cada boot

O desktop só tem Windows e entra como alvo por um **Ubuntu ao vivo de pendrive** ([D-010](DECISOES.md)): a sessão some no desligamento, então a
configuração se repete a cada boot. Esta página é a fonte de verdade do que a rotina faz, e o `link.sh alvo` ([D-040](DECISOES.md)) a executa
na ordem. **Estado:** o comando foi conferido só com simulação (`tools_link_alvo`: sysfs, `nmcli` e `sudo` falsos). **Não foi rodado no desktop real.**

## O que você precisa antes

- O cabo direto ligado entre as duas máquinas.
- O `roda` e o `roda.key` ao lado do `link.sh` no desktop (o kit do pendrive: `make usb`, [`pendrive.md`](pendrive.md)). O `roda.key` tem de ser **o mesmo** da origem.
- Uma sessão **ao vivo**: o `sudo` para IP fixo e energia só está autorizado aí (D-040). Numa máquina instalada o comando recusa, e só vai adiante com `--yes`.

## O comando

```sh
sh link.sh alvo              # IP fixo, energia no máximo e emprestar a placa
sh link.sh alvo --check-only # os dois primeiros passos e o selftest, sem emprestar
sh link.sh alvo desfazer     # volta tudo
```

Cada passo **mostra o comando e o desfazer e pergunta antes** (sem terminal, só com `--yes`).

| # | O que faz | Comando (com `sudo`) | Desfazer |
|---|---|---|---|
| 1 | IP fixo `192.168.50.1/24` na porta do cabo, gateway e DNS `192.168.50.2` (a origem) | `nmcli connection add ... ipv4.method manual ...` e `connection up` (sem NetworkManager: `ip addr add`) | `sh link.sh alvo desfazer` (apaga a conexão `roda-direto`) |
| 2 | Energia das placas **AMD** em `high` (RX 5700: 2,6× no gemm, [H-042](HISTORICO.md#h-042)); guarda o nível que a placa tinha | `echo high \| sudo tee .../power_dpm_force_performance_level` | o `desfazer` devolve **o nível de antes** (ou `auto`, se não houver nível guardado) |
| 3 | Confere `roda info` e `selftest` e empresta a placa (`roda serve`) | o mesmo do `link.sh serve` | `Ctrl+C`, ou `desfazer` |

## O que não faz

- **NVIDIA e Intel:** a energia não é mexida (o caminho ainda está **a conferir**, D-040); o comando avisa.
- **SSH** (`accept`): não faz parte da rotina; é o fluxo com o notebook em Linux (`make link-offer`, [`cabo-direto.md`](cabo-direto.md)). Com o notebook no Windows, a origem usa o `roda.exe` direto no `roda serve`.
- **Internet:** gateway e DNS apontam para a origem; com o notebook em Linux no modo compartilhado a internet continua pelo cabo, com o Windows não há internet pelo cabo (e não precisa).

## Segurança

O nível de energia de antes fica em `$XDG_RUNTIME_DIR/roda-alvo-power.state` (ou `/tmp/`), modo 600. Como o `desfazer` o usa num `sudo tee`, ele só vale se for um arquivo **seu**, não um link simbólico, com níveis da lista fechada do `amdgpu` e só para as placas AMD que o sistema lista na hora.

A origem passa a ser o **gateway e o DNS** do desktop: confie nela (o cabo é direto). A mudança some com a sessão ao vivo; `alvo desfazer` a tira antes. Veja a seção de segurança do [`SECURITY.md`](../SECURITY.md).
