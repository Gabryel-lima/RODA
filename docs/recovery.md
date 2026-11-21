# Segurança, reversão e falhas

**English:** [`en/recovery.md`](en/recovery.md)

Resume a seção 7 do [`plan.md`](../plan.md) no que já vale para o código e para quem mexe na
máquina.

## O que o RODA faz e não faz na máquina

- `make`, `make test`, `make info`, `make selftest` e `make inventory` **não** pedem `sudo`, não
  instalam pacote, não carregam módulo de kernel e não mudam configuração do sistema.
- O RODA só **lê** o que o loader do Vulkan expõe e aloca memória de GPU durante o teste; ela é
  liberada no fim (ou quando o processo termina, pelo driver).

## Antes de mudar driver, kernel ou runtime (feito pelo dono, nunca por script)

1. Rode `make inventory LABEL=<máquina>-antes`. A seção "Pacotes de driver/runtime" lista as
   versões instaladas de Mesa, Vulkan, ROCm, NVIDIA, CUDA, firmware e kernel: é o que permite
   voltar ao estado anterior.
2. Garanta um kernel que já funciona no menu de boot (não remova o atual ao instalar outro).
3. Escreva a mudança e o rollback **antes** de fazer, em `docs/inventory/<máquina>-mudancas.md`:
   comando, versão de origem, versão de destino, como voltar.
4. Depois da mudança: `make inventory LABEL=<máquina>-depois`, `make test`, `make selftest`.

### Rollback genérico por gerenciador

| Sistema | Voltar um pacote a uma versão | Ver o que mudou |
|---|---|---|
| Debian/Ubuntu | `sudo apt install <pacote>=<versão>` (versão da lista "antes") | `/var/log/apt/history.log` |
| Fedora | `sudo dnf downgrade <pacote>` ou `sudo dnf history undo <id>` | `dnf history` |
| Arch | `sudo pacman -U /var/cache/pacman/pkg/<pacote>-<versão>.pkg.tar.zst` | `/var/log/pacman.log` |

Esses comandos são do dono, digitados à mão; nenhum script do projeto os executa.

## Falha de GPU durante o uso

- **Dispositivo perdido** (`device_lost`) ou **prazo estourado** (`timeout`, 10 s por operação):
  o dispositivo fica marcado como quebrado no processo; as operações seguintes devolvem o mesmo
  erro sem enviar mais trabalho. Os outros dispositivos seguem funcionando. Para usá-lo de novo,
  reinicie o processo.
- Num prazo estourado, os objetos Vulkan do dispositivo **não** são liberados (esperar poderia
  travar e liberar seria indefinido); o processo deve terminar.
- O RODA não tenta reiniciar a GPU nem o driver. Se `dmesg`/`journalctl -k` mostrar
  `amdgpu: ring ... timeout` ou `NVRM: Xid`, registre (o inventário já coleta essas linhas) e
  abra uma pendência com a carga que causou.

## Falha de rede (Fase 4)

- **Servidor caiu, cabo saiu ou prazo de 30 s estourou:** a sessão com aquele servidor fica
  quebrada; todos os `remote:N` dela devolvem `device_lost`/`timeout` sem tocar mais na rede, e o
  runtime passa as tarefas "qualquer um" para outros dispositivos (se tiverem tentativas). Por
  padrão (cabo direto) para voltar a usar é preciso reiniciar o processo cliente, ou chamar `probe()` de novo no registro.
- **Do lado do servidor**, a conexão que cai tem os buffers dela liberados na hora; os outros
  clientes não são afetados. `Ctrl+C` no `roda serve` derruba as conexões e libera tudo.
- **Reconexão é opt-in** (D-022; padrão: desligada, 0 = nunca). Com `--reconnect-s S` na CLI (com `--remote`), `Context(reconnect_s=N)` no Python ou
  `roda_set_reconnect` em C, depois de uma queda a **próxima operação** tenta reconectar por até `S` segundos (de 0 a 3600), com recuo, e o runtime
  suspende e espera o dispositivo em vez de descartá-lo. A operação que viu a queda **falha** (não se sabe se o servidor a executou), e
  buffers soltos que viviam só no servidor **se perdem**: o chamador os recria. Tensores (`ResidentMatrix`) e modelos residentes (`ResidentModel`) **se refazem sozinhos**: a conta seguinte vê que o buffer morreu (D-074) e sobe os pesos de novo. Fora da janela, a queda é definitiva.
  Só foi provada com servidor derrubado em loopback e com dispositivos falsos ([H-056](HISTORICO.md#h-056), [H-060](HISTORICO.md#h-060)); **não** em Wi-Fi nem com placa de verdade.
