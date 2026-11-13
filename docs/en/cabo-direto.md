<!-- roda-doc: source=docs/cabo-direto.md sha256=5b69d104a104d54674e276cf30b9356f10b0a47d63d93a7f66df3aa0df8dd8a3 -->
# Direct cable, laptop → live desktop: the tested step by step

**Português (source):** [`cabo-direto.md`](../cabo-direto.md)

This is the path that **worked end to end on 2026-11-12** ([H-010](../HISTORICO.md#h-010)): the laptop uses the desktop's
RX 5700 over the network, and **one line** is typed on the desktop. It is the reference for reproducing the result and the
fallback while the self-configuring USB stick does not exist (or if it fails), see
[`PENDENCIAS.md`](../PENDENCIAS.md). The reasons are in [D-019](../DECISOES.md) and [D-020](../DECISOES.md); the options, in
[`FERRAMENTAS.md`](FERRAMENTAS.md).

> **Fact, inference and hypothesis.** Everything marked "seen" came out of the 2026-11-12 run, on the machines in the table
> below. On another version of Ubuntu, Mesa or NetworkManager the steps should hold, but that is **inference** until
> someone runs it. The path without SSH (section 6) and the fully manual one (section 7) **were not run** in that exact form.

The output of `tools/link.sh` is in Portuguese; the blocks below show it as printed. `OK` = fine, `FALTA` = missing,
`AVISO` = warning.

## 0. The environment it was tested in

| | Laptop (client, has the code) | Desktop (server, lends the GPU) |
|---|---|---|
| System | Ubuntu 26.04.1 LTS installed, kernel 7.0.0-43 | Ubuntu 26.04.1 LTS **live** from a USB stick, kernel 7.0.0-30 |
| GPU used | NVIDIA RTX 4050 Laptop, driver 595.99.02 | AMD Radeon RX 5700, RADV (Mesa 26.0.8) |
| Network | wired port `enp63s0` + Wi-Fi with internet | wired port, **no internet of its own** |
| Link | an ordinary network cable, straight between the two, no router; 1000 Mb/s link | |
| Code | `1e1223b` plus the changes of H-010/H-011 | only the binary, carried ready-made (not compiled there) |

**Why the binary runs on the desktop without compiling:** it only requires `GLIBC_2.38` and `GLIBCXX_3.4.31`
(`objdump -T build/roda`), which Ubuntu 24.04 and 26.04 have. Seen on 26.04; on 24.04 it is inference.

## 1. Before booting the desktop (on the laptop)

```sh
make                 # the binary that goes to the desktop comes from here (build/roda)
make keygen          # only if roda.key does not exist (it does not overwrite)
```

Write a USB stick with Ubuntu (26.04 tested; 24.04 should do) following [`pendrive.md`](../pendrive.md) (Portuguese), sections
1 and 2: boot through the boot menu (on the Gigabyte board, **F12**), **"Try Ubuntu"**, never "Install". **Do not touch the
BIOS.** Plug the cable into both machines. **No second USB stick is needed**: the files travel over the cable.

## 2. Laptop: IP on the cable and shared internet

```sh
make link ARGS='apply --share-internet'
```

It asks `[s/N]` (yes/No); answer `s`. It creates the NetworkManager connection `roda-direto` in *shared* mode: the laptop gets
`192.168.50.2` and the desktop receives an IP by DHCP and internet through the laptop's Wi-Fi. It does not ask for `sudo`
(NetworkManager authorizes the session's user). Seen:

```text
IP na faixa 192.168.50.0/24
         criar e ativar a conexão roda-direto (192.168.50.2/24 por compartilhamento da internet desta máquina) em enp63s0? [s/N] s
  OK     enp63s0 tem 192.168.50.2 (conexão roda-direto; desfazer: make link ARGS=undo)
```

An `AVISO`/`FALTA` about the other end at this point is normal: the desktop is not serving anything yet.
**Undo:** `make link ARGS=undo` (section 5).

## 3. Laptop: serve the files over the cable

```sh
make link ARGS=offer        # or, to allow more time: tools/mk link offer --minutes 30
```

It serves `roda`, `roda.key`, `link.sh` and the public SSH key **only on the cable's IP** (`192.168.50.2:8000`), for 10 minutes
(up to 120 with `--minutes`), and prints the desktop's line. Leave the terminal open. The first time, it creates
`roda-ssh.key` in the project folder (outside git; treat it like a password).

## 4. Desktop: the only line typed there

Desktop terminal (`Ctrl+Alt+T`):

```sh
cd && wget -O link.sh http://192.168.50.2:8000/link.sh && sh link.sh accept
```

Check **port 8000**. `wget` without `-q` shows the error if something fails. `accept` downloads the laptop's key and checks the
checksum, installs `openssh-server` (one to two minutes, through the shared internet) and makes it accept **only** that key,
**only** on the cable's IP, with no password. Then it checks everything with `sshd -T`. It ends with
`pronto: o notebook assume daqui` ("done: the laptop takes over from here"). From here on, nothing else is typed on the desktop.

## 5. Laptop: drive the desktop and use the RX 5700

```sh
make link ARGS=remote
```

It sends the binary, the key and `link.sh` to `~/roda` on the desktop. There, it runs `info`, then `selftest` and, if they
pass, `roda serve`; it shows the desktop's log and waits for port 7700 to open. Seen (excerpt):

```text
  OK     SSH em ubuntu@192.168.50.125
  OK     enviados roda, roda.key e link.sh para ~/roda
  |   PASS vulkan:0   AMD Radeon RX 5700 (RADV NAVI10): 31.379 ms, max_rel_error=0, mismatches=0
  | listening on 192.168.50.125:7700 with 3 device(s); Ctrl+C to stop
  OK     o roda serve do desktop aceita conexão em 192.168.50.125:7700
```

The desktop's IP (here `.125`) comes from DHCP and may change; use the one `remote` prints:

```sh
make info     REMOTE=192.168.50.125:7700           # the RX 5700 shows up as remote:1
make selftest REMOTE=192.168.50.125:7700           # seen: all 7 devices PASS, error 0
make bench    REMOTE=192.168.50.125:7700 DEVICE=remote:1 REPEAT=10
make spread   REMOTE=192.168.50.125:7700 ARGS=--gpu-only
```

Seen in `bench` (n=2^22, a single measurement; it does not prove general performance): upload 307 ms (0.11 GB/s), compute
1.36 ms on the GPU, download 250 ms (0.07 GB/s). The network takes ~99.6% of the time.

**Testing a cable drop** (one person next to the cable; ~2 minutes):

```sh
make link ARGS=droptest     # it tells you when to PULL and when to PLUG BACK; at the end, OK/FALTA for each side
```

**Finishing:**

```sh
make link ARGS=halt         # stops the desktop's serve
make link ARGS=undo         # laptop: deletes roda-direto (the port goes back to what it was; the DHCP/NAT is gone)
```

On the desktop, shut down from the menu and remove the stick. The SSH, the key and the files vanish with the live session.
Windows is not touched. On the next boot, repeat from section 2 (section 1 only if the code changed).

## 6. Without SSH (if `accept` does not work)

Same sections 2 and 3. On the desktop, instead of section 4:

```sh
cd && wget -O link.sh http://192.168.50.2:8000/link.sh && sh link.sh serve
```

With no binary beside it, `serve` downloads the rest from the laptop (the desktop's gateway in shared mode) and checks the
checksums. Then it runs `info` and `selftest` and lends. The desktop's terminal stays busy until `Ctrl+C`. On the laptop,
`make link` alone finds the desktop's IP and prints the `make ... REMOTE=` lines. **Not run this way** (the path was covered
by the tests with fake programs).

## 7. Fully manual, without `link.sh`

For when the script fails in a way that cannot be fixed on the spot. These are the same effects, command by command; each
one says how to undo it. **Not run in this form**: they are the commands the script executes, written out.

**Laptop:**

```sh
nmcli connection add type ethernet ifname enp63s0 con-name roda-direto autoconnect no \
      ipv4.method shared ipv4.addresses 192.168.50.2/24 ipv6.method ignore
nmcli connection up roda-direto                     # if it refuses, put sudo in front
# undo: nmcli connection delete roda-direto

mkdir -p /tmp/roda-kit && cp build/roda roda.key /tmp/roda-kit/ && chmod 600 /tmp/roda-kit/roda.key
(cd /tmp/roda-kit && sha256sum roda roda.key > SHA256SUMS)
python3 -m http.server 8000 --bind 192.168.50.2 --directory /tmp/roda-kit   # Ctrl+C to stop
```

**Desktop:**

```sh
ip -br addr                                          # the wired port must have a 192.168.50.x
mkdir -p ~/roda && cd ~/roda
for f in roda roda.key SHA256SUMS; do wget -O $f http://192.168.50.2:8000/$f; done
sha256sum -c SHA256SUMS                              # all OK
chmod +x roda && chmod 600 roda.key
./roda info                                          # the RX 5700 as vulkan:N, type=discrete_gpu
./roda selftest                                      # PASS on all
./roda serve --listen <DESKTOP-IP>:7700 --key-file roda.key
```

**Laptop:** `make selftest REMOTE=<DESKTOP-IP>:7700` and the others from section 5.

Without shared mode (for example, without NetworkManager): a fixed IP at both ends, as in
[section 4B of `rede.md`](rede.md), and `--bind 192.168.50.2` still applies on the laptop.

## 8. What went wrong on 2026-11-12, and what to do

| What showed up | Cause | What to do |
|---|---|---|
| `wget` "connection refused" on the desktop | port typed wrong (`800` instead of `8000`) | check `:8000` |
| The desktop's line "ran fine", but nothing happened | `wget -q` failed silently (`offer` was closed) and `&&` stopped the rest | use `wget` without `-q` (as above); check that `offer` is up |
| `FALTA isto não é uma sessão ao vivo` ("this is not a live session") on the desktop | the current live image does not write `boot=casper` on the boot line | fixed in `link.sh` (it recognizes `/casper/`, `/cdrom`); download the new `link.sh` |
| The desktop offered a password on SSH and listened on every IP | the live image's `sshd_config` does not include the `.d` folder | fixed in `accept` (it puts the `Include` at the top and checks with `sshd -T`; if it does not match, it turns SSH off) |
| `remote` says SSH did not accept, but it works by hand | a project path with a space split the key | fixed in `link.sh` |
| `remote` hangs after "enviados" ("sent") | the background `serve` was holding the SSH session | fixed in `link.sh` |
| `make link ARGS=serve` run **on the laptop** | right command, wrong machine: it lent the laptop's GPUs | `serve` belongs on the desktop; on the laptop use `remote` |
| `FALTA nada escuta em 192.168.50.1:7700` ("nothing listens on") | in shared mode the desktop gets its IP by DHCP, not `.1` | `link.sh` now finds the IP through the neighbour table; or `PEER=<IP>` |
| `offer` stopped | 10 min limit | `tools/mk link offer --minutes 30` |
