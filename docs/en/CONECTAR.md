<!-- roda-doc: source=docs/CONECTAR.md sha256=6fa477827193546960d6c1f90bcb85c28168c6275376f2ee361646dd954aa2f7 -->
# Connecting one computer to another: step by step

**Português (source):** [`CONECTAR.md`](../CONECTAR.md)

For those who do not want to read the whole documentation. One command shows **which step you are at** and what the next one is:

```sh
make connect
```

It only reads (changes nothing), and can be repeated as many times as you like. When something is missing, it prints a line
`AGORA (passo N): <command>` ("NOW (step N)"; the scripts' output is in Portuguese). Run the command, then run `make connect`
again, until `ORIGEM PRONTA` ("source ready") appears.

## The two roles

| | Source (*origem*) | Target (*alvo*) |
|---|---|---|
| **What it is** | the machine you send the work from and type on (today: the laptop) | the machine that **lends** the GPU (today: the desktop with the RX 5700) |
| **Has** | the code, the compiler, the `roda` binary, the key | only what is needed to run `roda` (live distro on the USB stick) |
| **Order** | **always first** | only after the source is ready |

The source comes first because the target should not boot up trying to talk to a machine that is not listening or
configured yet. The target's scripts check this and **stop** with the reason, sending nothing.

## Path A: direct cable + USB stick (the RX 5700 path)

On the **source**:

| Step | Command | If it fails |
|---|---|---|
| 1. build | `make` (8 GB machine: `make JOBS=2`) | `make preflight` says what to install; the install command is yours to run, the project installs nothing |
| 2. key | `make keygen` | if it already exists, it does not overwrite; that is fine |
| 3. cable | plug the cable in at both ends | `make link ARGS=check` shows the port and the link; several ports: `make connect IFACE=<name>` |
| 4. IP | `make link ARGS='apply --share-internet'` | creates only the NetworkManager connection `roda-direto`, without sudo. If NetworkManager refuses, the command with `sudo` is printed for you to run. Undo: `make link ARGS=undo` |
| (confirm) | `make connect` | must say `ORIGEM PRONTA` |
| 5. USB stick | `make usb` and then `make usb ARGS='prepare --to <folder>'` | see "The USB stick" below |

On the **target**: boot from the USB stick and, in a terminal, **one line** (`prepare` prints the exact form for your stick):

```sh
sh /media/ubuntu/<name of the stick>/roda-kit/roda-auto.sh
```

It proceeds in order and **stops at the first stage that fails**, saying what to do: live session, copy of the kit, checksums
(`SHA256SUMS`), cable IP, the source answers, `roda info`, `roda selftest` and, only then, `roda serve`. The record stays in
`auto.log` on the stick. When `Emprestando em <IP>:7700` ("lending on") appears, on the **source**:

```sh
make link ARGS=check                          # cable, IP, port and key
make selftest REMOTE=<IP>:7700                # the target's GPU, seen from here as remote:N
make spread   REMOTE=<IP>:7700 ARGS=--gpu-only
make link ARGS=undo                           # at the end, removes the roda-direto connection
```

### The USB stick

`make usb` (read-only) lists the **removable** USB disks and says which partition is writable. Safety rules, all tested:

- it only accepts a USB disk with `RM=1`; an external SSD/HDD (`RM=0`) is refused, even if it is USB. **On the owner's laptop the
  system SSD is USB** (`sda`, mounted on `/`): it is refused;
- it refuses any disk with a mounted system partition or volume (LVM, crypto), following the chain of parents;
- it never formats, creates a partition, writes to the raw disk or uses `sudo`: it only **copies files** to an **already mounted,
  writable** partition (FAT32, exFAT, ext4...) into a `roda-kit/` folder;
- a stick holding only the distro (a written ISO) has a **read-only** partition: there is nowhere to write. Use a **second small
  stick** (as in [`pendrive.md`](../pendrive.md), Portuguese) for the kit.

`prepare` refuses to write if the source is not ready, and says what is missing. The key (`roda.key`) goes **unencrypted** onto
the stick: keep it like a password and delete the folder afterwards.

**Not run with a real USB stick or on a live boot yet** (only with fake `lsblk`, `ip` and `ping` in the tests).

## Path B: direct cable, target already booted and with internet through the cable (no USB stick)

Source: steps 1 to 4 above; then `make link ARGS=offer` (prints the line the target types). Target, the only line:
`cd && wget -qO link.sh http://192.168.50.2:8000/link.sh && sh link.sh serve`. Details and the SSH path (the laptop drives
everything): [`cabo-direto.md`](cabo-direto.md) and [`rede.md`](rede.md).

## Path C: no cable (both machines on the same network, Wi-Fi or router)

**Not tested** (inference: `roda serve` listens on any IP). On the target: `roda serve --listen <target IP>:7700 --key-file roda.key`;
on the source: `make info REMOTE=<target IP>:7700`. The key has to reach the target (USB stick). The network has **no
confidentiality** ([D-009](../DECISOES.md)): use it only on a network you trust. Wi-Fi drops and has latency; automatic reconnection
does not exist yet ([`PENDENCIAS.md`](../PENDENCIAS.md)).

## More than one target machine

One target at a time, each with its own IP: `make link` and `roda-auto.sh` use the `192.168.50.x` range. For the second target, use
a different range or IP (`--net`, `--peer`) and another `REMOTE=`. A guided flow for several targets at once does not exist yet
([`PENDENCIAS.md`](../PENDENCIAS.md)).

## What is NOT automatic yet

The target still needs **one typed line** per boot. Opening the terminal and running `roda-auto.sh` by itself at live boot
is research (hypotheses in [D-027](../DECISOES.md) and in [`PENDENCIAS.md`](../PENDENCIAS.md)), and only counts after being
tested on a real boot.
