<!-- roda-doc: source=docs/rede.md sha256=4a6f7add9657bf724c336d822ce4e5c8a7abed0d3c2a17497a176e11c19bddb4 -->
# Connecting the two machines: step-by-step guide

**Português (source):** [`rede.md`](../rede.md)

This guide takes the desktop (RX 5700) and the laptop (RTX 4050) from "two separate machines" to
"RODA uses the devices of both". It covers the connections in the plan (section 2) and the order in
which to test them. Each command says **on which machine** to run it.

> **Just want the commands in the right order?** [`CONECTAR.md`](CONECTAR.md) (`make connect` tells you the next step).

> **Honest status:** RODA's network was tested **on loopback** (two processes on the same machine) and
> over a 1 Gb/s **direct cable** between the laptop and the live desktop (2026-11-12, section 4B through
> `link.sh`; [`cabo-direto.md`](cabo-direto.md)). Cable through a router (4A), Wi-Fi (4C), the SSH tunnel
> (section 9) and the manual `sudo ip addr` commands **were not run**; the speed figures in the tables
> are estimates for you to check with `make bench`, not measurements.

## 0. Before anything else

**Tested path:** laptop and live desktop over a direct cable, end to end, in
[`cabo-direto.md`](cabo-direto.md) (2026-11-12). This guide covers the other connections and the details.

**Requirement: Linux on both machines.** Today the network server and the Vulkan backend only compile
on Linux. **Desktop with Windows:** use the USB stick with live Ubuntu, in
[`pendrive.md`](../pendrive.md) (Portuguese; decision [D-010](../DECISOES.md)); the rest of this guide applies unchanged,
with the live desktop in the server role. The native Windows port is postponed.

**Who does what.** One machine is the **server** (`roda serve`): it *lends* its
devices. The other is the **client**: it is where you run the commands (`selftest`, `bench`, `spread`) and it
uses its local devices **plus** the server's. Suggestion: server = desktop (RX 5700,
stays plugged into power and cable), client = laptop. It can be reversed.

```text
   DESKTOP (server)                                LAPTOP (client)
   make serve  ◄────── cable / Wi-Fi ─────►  make selftest REMOTE=<desktop IP>:7700
   cpu:0, vulkan:0 (RX 5700)                  cpu:0, vulkan:0 (RTX 4050) + remote:0, remote:1...
```

**Which is the "third" connection?** (A note to the project owner, who did not remember which one it was; the candidates are
listed.) `plan.md` (section 2) has three scenarios: **1. Local** (the devices in the same computer),
**2. Ethernet** and **3. Wi-Fi**. The forgotten one is almost certainly **Local**; it is
in section 4D. Otherwise, the plausible variants are the **direct cable** between
the two machines, with no router (section 4B; it is Ethernet, with one extra step) and **USB/Thunderbolt**
(section 4E, not tested).

## 1. Prepare both machines (the same on both)

Reading and compiling only; nothing in the system is changed. You need `cmake`, a
C++20 compiler with `<format>` (**g++ 13 or newer**; Ubuntu 24.04 ships it) and the Vulkan headers
(`libvulkan-dev`). **`make preflight` checks all of that** and, if something is missing, prints the
install command for you to run (that is your decision; RODA installs nothing). If you have the code
on a USB stick instead of git: `make bundle` produces the package.

```sh
git clone <RODA repository> && cd RODA             # or git pull, if you already have it; or extract the make bundle package
make preflight                                     # what is missing, installing nothing
make                                               # builds
make test                                          # "skipped" = hardware absent, not an error
make info                                          # check: does your GPU show up as vulkan:N?
make selftest                                      # the local GPU must say PASS
```

**Stop here if the local GPU does not say `PASS`.** The network only lends what works locally.
If `make info` shows `vulkan unavailable`, the reason is written on that line.

Write down the **name** `make info` shows for each device (for example `AMD Radeon RX 5700
(RADV NAVI10)`): that is how you will tell which is which later, because the `remote:N` numbers
depend on the server's order.

## 2. The key (once)

The key is what authenticates the two ends. It is created on one machine and **copied** to the other.

```sh
# DESKTOP
make keygen                    # creates roda.key (mode 0600; does not overwrite; outside git)
```

Copy the file to the laptop **by a means only you control**: a USB stick, or
`scp roda.key user@<LAPTOP-IP>:~/RODA/` (needs `sshd` running on the laptop; turning on a
service is your decision). Then, on the laptop:

```sh
# LAPTOP
chmod 600 ~/RODA/roda.key
```

Whoever has this file can use the server's devices: treat it like a password. It is in
`.gitignore` (`*.key`); do not put it in git, e-mail or chat.

## 3. Find the IPs

On **each** machine:

```sh
ip -br addr          # one line per interface: name, state (UP) and IP
ip -br link          # interface names: enp... / eth... (cable), wlp... / wlan... (Wi-Fi)
```

The IP looks like `192.168.0.12/24`. For the two machines to see each other, the first three
numbers must be equal (in this example, `192.168.0.`). If they differ, the machines are on different
networks (for example, one on the main network and the other on the router's guest network).

## 4. Choose the connection

Summary (the speeds are the theoretical ceiling and what is usually seen; **hypotheses**, measure with bench):

| Connection | Bandwidth ceiling | Latency | Stability | When to use |
|---|---:|---|---|---|
| **A. Cable, through a router** | ~0.117 GB/s (1 Gb/s) | low (~0.2 ms) | high | first choice |
| **B. Direct cable** | same as A (or 0.29 GB/s with 2.5 Gb/s ports on both sides) | the lowest | the highest | the cleanest measurement, with no router in between |
| **C. Wi-Fi** | 0.02–0.1 GB/s in practice, varies a lot | 2–10 ms, with jitter | medium/low | only after characterizing the cable (plan, phase 4) |
| **D. Local** | the computer's own memory | — | — | testing the installation before bringing up the network |
| **E. USB/Thunderbolt** | depends | — | — | not tested |

The plan says to **validate the cable before Wi-Fi** to reduce variables: if Wi-Fi fails, you
need to know that RODA works on the cable.

### 4A. Cable, through a router (the simplest)

1. Connect **both** machines to the router (or switch) with network cables.
2. On both, run `ip -br addr` and check that both have an IP in the same range (`192.168.0.x`, for example).
3. Recommended: on the router, reserve the desktop's IP (DHCP reservation by MAC address), so it
   does not change on reboot. If you cannot, run `ip -br addr` again before each session.
4. Go on to **section 5** with the desktop's IP (e.g. `192.168.0.10`).

### 4B. Direct cable, no router

An ordinary network cable connecting one machine's network port to the other's (modern ports
detect this by themselves; no "crossover" cable is needed). With no router, nobody hands out IPs, so
you give each end a fixed IP, in a range of their own (`192.168.50.x`).

**Shortcut (D-019):** `tools/link.sh` does this whole path. On the laptop, `make link ARGS='apply --share-internet'`
sets the IP and shares the internet over the cable, and `make link ARGS=offer` serves RODA to the desktop. On the desktop
(without `make`), `sh link.sh serve --fetch http://192.168.50.2:8000` downloads, verifies, tests and lends the GPU. `make link`
with no argument only checks and prints what is missing. Details and options in [`FERRAMENTAS.md`](FERRAMENTAS.md).

In `ip -br link`, find the name of the wired port (something like `enp3s0`) on each machine.

**Temporary way (disappears by itself on reboot; the recommended one):**

```sh
# DESKTOP  (replace enp3s0 with the name of your port)
sudo ip addr add 192.168.50.1/24 dev enp3s0
sudo ip link set enp3s0 up

# LAPTOP (replace enp0s31f6 with the name of its port)
sudo ip addr add 192.168.50.2/24 dev enp0s31f6
sudo ip link set enp0s31f6 up
```

Test: `ping -c 4 192.168.50.2` on the desktop (and `192.168.50.1` on the laptop).

**Undo:** `sudo ip addr del 192.168.50.1/24 dev enp3s0` (and the equivalent on the laptop), or
just reboot. This does not touch the default route or your internet.

**Permanent way** (if you use NetworkManager): `sudo nmcli connection add type ethernet ifname
enp3s0 con-name roda-direto ipv4.method manual ipv4.addresses 192.168.50.1/24 ipv6.method
ignore` and `sudo nmcli connection up roda-direto`; to undo, `sudo nmcli connection delete
roda-direto`. Same command on the laptop with `192.168.50.2/24` and the name of its port.

In this arrangement the server can listen **only** on the cable's interface (`192.168.50.1`), which is
safer than listening on all of them.

### 4C. Wi-Fi

It works like 4A, but with three cautions the cable does not need:

1. **Client isolation** ("AP isolation", "device isolation"): many routers
   and guest networks stop two devices from talking to each other. If `ping` between the
   machines fails even with IPs in the same range, look for this option in the router's panel.
2. **Same network and same range:** both on the same network (preferably the 5 GHz one, faster and
   less crowded than 2.4 GHz) and with an IP in the same range.
3. **Smaller frames or a longer deadline:** RODA gives each request a 30 s deadline. A 64 MiB frame on a
   Wi-Fi that drops to 2 MB/s blows the deadline. On the server, use smaller frames:
   `make serve LISTEN=<IP>:7700 ARGS="--max-payload-mib 8"`. On the client, the deadline can be raised:
   `make bench REMOTE=<IP>:7700 REMOTE_TIMEOUT_MS=120000` (option `--remote-timeout-ms`, 500 to 600000).
   Checked only on loopback with the server frozen (`SIGSTOP`): the client gives up at the requested deadline.
   A longer deadline hides a network failure for longer; use it only for measuring.

If the Wi-Fi fluctuates, `bench` shows it as a large deviation (column `cv`); RODA will fail with
`timeout` instead of hanging, and that is a valid result for the plan's table.

Optional, a system change that is yours to make: laptops usually turn on Wi-Fi power saving,
which increases latency. To see it: `iw dev wlp2s0 get power_save` (needs the `iw` package).

### 4D. Local (same computer): the rehearsal before bringing up the network

This is scenario 1 of the plan. It does not apply to the two cards here (they are in different
computers), but it is the **best first test**, because it proves that the binary, the key and the ports
work before the network becomes a suspect. On a single machine, in two terminals:

```sh
# Terminal 1
make keygen
make serve                                    # listens on 127.0.0.1:7700

# Terminal 2
make info REMOTE=127.0.0.1:7700               # "remote available devices=N" must appear
make selftest REMOTE=127.0.0.1:7700           # PASS on remote:0, remote:1...
```

This is what the automated test `remote_two_processes` does, and it is what ran in the container.
If this fails on your machine, the problem is not the network.

### 4E. USB or Thunderbolt (not tested)

A USB-Ethernet adapter is just a wired port: 4A or 4B applies. Direct networking over
Thunderbolt/USB4 exists on Linux (module `thunderbolt-net`) and shows up as a normal network
interface; after setting a fixed IP as in 4B, RODA cannot tell the difference. This was not tested.
Bluetooth is no use: the real bandwidth is in the order of 0.2 MB/s.

## 5. Open the port (only if the firewall is on)

On many distributions the firewall comes turned off (Ubuntu) or blocking everything (Fedora). The
default port is **7700/TCP**, on the **server**. See whether there is a firewall:

```sh
sudo ufw status               # Ubuntu/Debian: "inactive" = nothing to do
sudo firewall-cmd --state     # Fedora/RHEL: "not running" = nothing to do
```

These are system changes, so **they are yours to run** (RODA does not make them). Open it only for the
other computer's IP, not for the world:

```sh
# DESKTOP, with ufw
sudo ufw allow from <LAPTOP-IP> to any port 7700 proto tcp
#   undo:
sudo ufw delete allow from <LAPTOP-IP> to any port 7700 proto tcp

# DESKTOP, with firewalld (lasts until the firewall is reloaded or restarted)
sudo firewall-cmd --add-rich-rule='rule family="ipv4" source address="<LAPTOP-IP>" port port="7700" protocol="tcp" accept'
#   undo:
sudo firewall-cmd --remove-rich-rule='rule family="ipv4" source address="<LAPTOP-IP>" port port="7700" protocol="tcp" accept'
```

Using another firewall (nftables, raw iptables)? The equivalent rule is: accept TCP to port 7700 from the other machine's IP only.

## 6. Connect (the usual 3 stages)

```sh
# DESKTOP (server): listen only on the IP of the connection you are testing
make serve LISTEN=192.168.50.1:7700           # direct cable; use the desktop's IP on your network
#   expected output:
#   listening on 192.168.50.1:7700 with 2 device(s); Ctrl+C to stop
#     cpu:0  CPU reference (...)
#     vulkan:0  AMD Radeon RX 5700 (...)
```

Leave that terminal open. `Ctrl+C` stops it. In another terminal on the desktop, `ss -ltn | grep 7700`
confirms that it is listening.

```sh
# LAPTOP (client): check the connection BEFORE measuring anything
make info REMOTE=192.168.50.1:7700
#   the line "remote  available  devices=2" says it worked
```

The desktop's devices show up as `remote:0`, `remote:1`... in the **server's order**
(usually `remote:0` = its CPU and `remote:1` = the RX 5700, but **check by name** in the
output). The laptop's own devices remain `cpu:0` and `vulkan:0`.

## 7. Verify, from the simplest to the most complete

Do it in this order; **stop at the first one that fails** and go to section 8. Each rung rules out one cause.

| # | Command | What it proves | If it fails |
|---|---|---|---|
| 1 | `ping -c 4 <IP>` | the machines see each other | cable, IP, Wi-Fi isolation |
| 2 | `make info REMOTE=<IP>:7700` | port open, server up, right key | firewall, server stopped, key |
| 3 | `make selftest REMOTE=<IP>:7700` | a computation on the remote GPU gave the right result | see the `FAIL` message |
| 4 | `make bench REMOTE=<IP>:7700 DEVICE=remote:1` | upload, compute and download measured, with deviation | — |
| 5 | `make spread REMOTE=<IP>:7700 ARGS=--gpu-only` | whether using the two GPUs together pays off | — |
| 6 | pull the cable in the middle of step 4 | clean failure, no hang | see "deadline" below |

**How to read step 4.** On the `upload` and `download` lines, the rate is the **network's** (plus the
HMAC computation). On 1 Gb/s Ethernet, expect something near 0.1 GB/s; much less than
that points to a bad cable, a 100 Mb/s port or Wi-Fi. The `compute` line is the GPU's, and should be
close to the one from the same `bench` run on the desktop itself (`make bench DEVICE=vulkan:0` there).
**The gap between compute (GB/s) and upload (0.1 GB/s) is the project's whole argument:** the
GPU is hundreds of times faster than the cable that feeds it.

**How to read step 5.** The number `all vs best single` is the gain of using both over the best one
alone. **Below 1.00× means the network cost more than the second GPU helped.** In the
container, on loopback, it came out at 0.70×. With SAXPY (little computation per byte) it is expected to come out
below 1; loads with more computation per byte (matrix multiplication, inference split by
layers) are the ones that can pay off. The number only counts with `--repeat` (default 3); use `--repeat 5`
to see the variation.

**Step 6 (a real failure).** With a remote `bench` running, pull the cable. Expected: the command
ends with `timeout` or `device_lost` within 30 s (the default deadline; shorter or longer with `REMOTE_TIMEOUT_MS`), without
hanging, and the next run after plugging the cable back in works. RODA does not reconnect **in the middle** of a command: each
command opens its connections when it starts (that is `Registry::probe`), so "reconnecting" means running the command again.
Library users call `probe()` again, after destroying buffers and the `Runtime` (see the contract in `registry.hpp`); this is
tested on loopback (`transport`, `test_reconnect_by_reprobe`: the server goes down, a probe with it down gives `unavailable`
with the reason, a probe with it back on the same port brings the device back and an operation works). If it hangs, that is a
defect: write down what appeared.

## 8. When it goes wrong

The messages below are the real ones, in English as the program prints them (tested on loopback; the ones on cable and Wi-Fi
should be the same). The exception is the key warning, which is a log line and still comes out in Portuguese.

| What you see | Likely cause | What to do |
|---|---|---|
| `Connection refused (is 'roda serve' running on that port?)` | server not started, different port, or a firewall with REJECT | check `make serve` on the desktop, the port and `ss -ltn \| grep 7700`; section 5 |
| `no answer in N ms (wrong IP, machine off, or a firewall dropping packets?)` | firewall with DROP (the most common), wrong IP, machine off, different networks | `ping`; check IP and range; section 5 |
| `Name or service not known` | a machine name DNS does not know | use the numeric IP |
| `the server did not prove it has the same key (different key or fake server)` | the client's `roda.key` is not the server's | copy the same file again; compare `sha256sum roda.key` on both |
| `authentication refused by the server (different key?)` | same, seen from the other side | same |
| `listen on IP:7700: Address already in use` | another `roda serve` (or program) already uses the port | stop the other one or use `LISTEN=IP:7701` on both sides |
| `listen on IP:7700: Cannot assign requested address` | the IP in `LISTEN` does not belong to any interface of this machine | `ip -br addr`; check the IP |
| it worked and then stopped, without you touching anything | the IP changed (router DHCP) | `ip -br addr` and update `REMOTE`; reserve the IP on the router (4A) |
| `roda[warn] arquivo de chave ... pode ser lido por outros usuários` ("key file ... can be read by other users") | the key's permissions are open | `chmod 600 roda.key` |
| `session lost: ...` / `device_lost` in the middle of a command | the cable came out, the server died, Wi-Fi dropped, or the 30 s deadline | see the reason in the message; restart the command |
| `timeout` only on Wi-Fi, with the cable fine | frame too large for the bandwidth at that moment | `ARGS="--max-payload-mib 8"` on `make serve` |
| remote shows up, but only the CPU, no GPU | the server did not find the GPU (driver) | run `make info` **on the desktop itself** |

To see more detail about what the server receives, run it directly, with logging on (the `--log` option
goes **before** the command): `build/roda --log info serve --key-file roda.key --listen <IP>:7700`.

## 9. Security

- The connection has **authentication and integrity**, but it is **not encrypted**: someone in the middle of the
  path can read the data (they cannot alter it or impersonate you). On a direct cable
  or a home network that is acceptable; on public Wi-Fi or someone else's network, **it is not**.
- **Listen only on the IP you need** (`LISTEN=192.168.50.1:7700`), not on `0.0.0.0`. The server warns
  when it listens beyond the machine itself.
- If you want encryption without waiting for a future version, use an SSH tunnel. The server listens only on the
  desktop itself and the client talks to it through the tunnel:

  ```sh
  # DESKTOP
  make serve                                          # 127.0.0.1:7700 (the default)
  # LAPTOP, terminal 1 (needs sshd on the desktop):
  ssh -N -L 7700:127.0.0.1:7700 user@<DESKTOP-IP>
  # LAPTOP, terminal 2:
  make selftest REMOTE=127.0.0.1:7700
  ```

  The tunnel encrypts everything, but it spends CPU on both sides and may reduce speed; measure it. **This
  path was not tested** (there was no `ssh` in the environment).
- When you finish: `Ctrl+C` on the server, and remove the firewall rule and the fixed IP you created
  (undo commands in sections 4B and 5).

## 10. Record the result

When you are done, fill in the "desktop ↔ notebook por Ethernet / por Wi-Fi" rows of
[`hardware-matrix.md`](../hardware-matrix.md) (Portuguese) and keep the outputs:

```sh
make info REMOTE=<IP>:7700 ARGS=--json > rede-info.json
tools/mk bench --remote <IP>:7700 --key-file roda.key --device remote:1 --json > rede-bench.json
tools/mk spread --remote <IP>:7700 --key-file roda.key --gpu-only --repeat 5 --json > rede-spread.json
```

Also note: the type of connection (cable through a router, direct cable, Wi-Fi 5/6, band and channel), the distance
in the Wi-Fi case, the `commit` shown by `build/roda --version`, and what **failed** (a documented
failure is a result too).
