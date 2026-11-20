<!-- roda-doc: source=docs/pendrive.md sha256=3dc0c2fcc01039e5764c99350e138ed485ecca471064e516b2878fcdc5eb163a -->
# Windows desktop: live Ubuntu from a USB stick

**Português (source):** [`pendrive.md`](../pendrive.md)

> **Path that was tested (2026-11-12):** with no second USB stick and nothing compiled on the desktop, the files going over the cable and
> the laptop driving everything, is in [`cabo-direto.md`](cabo-direto.md). **Shortest step by step, with the USB stick already
> prepared by the project (`make connect`, `make usb`): [`CONECTAR.md`](CONECTAR.md).** This guide is still valid for sections 1 and 2
> (writing the stick and booting it) and as an alternative (compiling on the desktop, carrying everything on a stick B).

The desktop (RX 5700) only has Windows, and RODA today only runs on Linux. The solution we chose
([D-010](../DECISOES.md)) is to **boot from a USB stick with Ubuntu, use RODA there and shut down**:
the Windows disk **is not touched**. When you restart without the stick, Windows comes back as it was.

> **Honest state:** I do not have this hardware here. The RODA commands in this guide were
> tested in the container; whatever depends on your BIOS, on the stick and on the RX 5700 driver is written
> from the Ubuntu and Mesa documentation, and **nobody has run it on that machine yet**. If something
> does not match what you see on the screen, the right thing is to stop and tell me what appeared.

## What you need

| Item | What for | Note |
|---|---|---|
| **Stick A** (≥ 8 GB) | Ubuntu | **everything on it will be erased** when you write the image |
| **Stick B** (any) | carrying the code and bringing back the report | format it as **exFAT or FAT32** (NTFS may open read-only) |
| Network cable on the desktop | internet to install packages and, later, the connection to the laptop | the desktop's Wi-Fi may work, but the cable is simpler |
| ≥ 4 GB of free RAM | in a live session the "disk" is memory | check with `make preflight` |

You do not need Ubuntu installed anywhere, nor to change the BIOS beyond **choosing the
stick in the boot menu once**.

## 1. Prepare everything before restarting the desktop

**On the laptop (Linux), in the RODA folder:**

```sh
make bundle          # creates dist/roda-<commit>.tar.gz and the .sha256 (includes what you changed and did not commit)
make keygen          # creates roda.key (the network key; see why below)
```

Copy to **stick B**: `dist/roda-*.tar.gz`, `dist/roda-*.sha256` and `roda.key`.

*Why the key is born here:* in the live session everything disappears at shutdown. If the key were created
on the desktop, you would lose it. Created on the laptop and carried on the stick, it is good for as many
live sessions as you run. Treat the file like a password.

**On Windows (or any PC):**

1. Download **Ubuntu Desktop LTS** from ubuntu.com/download/desktop: **26.04** is the one that was tested (2026-11-12), and 24.04 is the
   minimum to compile. 22.04 ships a compiler that is too old and RODA does not build on it.
2. Optional but recommended: check the download. In PowerShell,
   `Get-FileHash .\ubuntu-24.04*.iso -Algorithm SHA256` and compare it with the `SHA256SUMS` on the same page.
3. Write the ISO to **stick A** with [Rufus](https://rufus.ie) or
   [balenaEtcher](https://etcher.balena.io) (choose the ISO, choose the stick, write; keep the
   default options the program proposes for an Ubuntu ISO).
4. **Save whatever is open in Windows.** If your Windows uses **BitLocker or "device
   encryption"**, write down the recovery key first (Microsoft account → Devices → recovery
   key). Choosing the stick in the boot menu, once, normally does not trigger it; changing
   Secure Boot or other BIOS options may trigger it. Therefore: **do not touch anything in the BIOS.**

## 2. Boot from the stick

1. With sticks A and B plugged in, **restart** and, as soon as the manufacturer's screen appears,
   press the **boot menu** key (it varies: F12, F11, F8, F10 or Esc; it is usually written on the screen).
2. Choose the entry for stick A (something like `UEFI: <stick name>`).
3. In the Ubuntu menu, keep the first option (**Try or Install Ubuntu**).
4. On the screen that asks what to do, click **"Try Ubuntu"**.
   **Never "Install Ubuntu"**: that is the button that formats disks.
5. Close the welcome wizard. **Do not click the Windows disks** in the file manager:
   nothing on them is needed.

Secure Boot being on does not stop Ubuntu (the official ISO is signed).

## 3. Prepare RODA in the live session

Open a terminal (`Ctrl+Alt+T`). Stick B shows up in the file manager and at
`/media/ubuntu/<stick name>`.

```sh
ls /media/ubuntu/                                  # check the name of stick B
cp /media/ubuntu/<name>/roda-*.tar.gz /media/ubuntu/<name>/roda-*.sha256 /media/ubuntu/<name>/roda.key ~/
cd ~ && sha256sum -c roda-*.sha256                 # must say OK
tar xzf roda-*.tar.gz && mv roda.key roda/ && cd roda
chmod 600 roda.key
sh tools/preflight.sh                              # what is missing, WITHOUT installing anything
```

`preflight` lists `OK`, `AVISO` (warning) and `FALTA` (missing). In a fresh live session almost everything will be missing, and
at the end it prints the install line. Copy and run that line **yourself** (the session is
disposable; the script does not install anything on its own). On Ubuntu 24.04 it is:

```sh
sudo apt update && sudo apt install -y git build-essential cmake libvulkan-dev vulkan-tools mesa-vulkan-drivers
sh tools/preflight.sh                              # again: now it must say "pronto para compilar" (ready to compile; the script prints Portuguese)
```

This is the check that matters before going on: **the RX 5700 must show up.**

```sh
vulkaninfo --summary | grep -E 'deviceName|driverName'
#   expected: something like "AMD Radeon RX 5700 (RADV NAVI10)" and driverName = radv
#   bad:      only "llvmpipe" (the software driver: the card is NOT being used; see section 6)
```


## 4. Prove the RX 5700 (Phase 1)

```sh
make                                               # builds (a few minutes; warnings are not errors)
make test                                          # "Skipped" = hardware absent, not an error
make info                                          # the RX 5700 must appear as vulkan:N, type=discrete_gpu
make selftest                                      # must PASS on vulkan:N
make report LABEL=desktop-rx5700                   # all of this and more, in a single file
```

`make report` gathers prerequisites, inventory, code version, tests, `selftest` and `bench`
into **one file**: `inventory/<date>-desktop-rx5700-relatorio.md`. It replaces the machine name,
user, IPs, MAC and serial numbers with markers, but read it before sharing. It takes a few
minutes; to only check that it works, `make report LABEL=teste ARGS=--quick` (seconds, no
tests, and the bench numbers **are not valid**).

**Save the report outside the session before shutting down:**

```sh
cp inventory/*relatorio.md /media/ubuntu/<stick B name>/
```

When you shut down, everything that is only in the session disappears. Afterwards, bring me the file (paste it here) and I
will fill in the RX 5700 row in [`hardware-matrix.md`](hardware-matrix.md) and the history
entry.

## 5. Connect to the laptop (the same session, if you like)

With the RX 5700 proven, the desktop becomes the **server**. The guide [`rede.md`](rede.md) has all the
details; on the live desktop:

```sh
ip -br addr                                        # the desktop's IP (cable via router: section 4A of rede.md)
make serve LISTEN=<DESKTOP-IP>:7700                # leave it running; Ctrl+C to stop
```

On the laptop: `make selftest REMOTE=<DESKTOP-IP>:7700`, and follow the step-by-step verification in section
7 of `rede.md`. The key is the same `roda.key` (you carried it on stick B). The live Ubuntu's firewall
comes **off**, so there is no firewall rule to create on that side. For a direct cable
(no router), use section 4B of `rede.md` on both sides; on the live desktop, the same
`ip addr add` commands apply and vanish at shutdown.

## 6. When it goes wrong

| What you see | Probable cause | What to do |
|---|---|---|
| The stick does not appear in the boot menu | USB port, or a badly written ISO | another port (preferably USB 2.0, at the back); write it again |
| Black screen when Ubuntu starts | graphics driver at startup | wait 1–2 min; if it persists, choose **"Ubuntu (safe graphics)"**. **Note:** safe mode turns off the GPU driver, so the RX 5700 test **is not valid** in it; tell me what happened |
| `vulkaninfo` lists only `llvmpipe` | the `amdgpu` driver did not load | `lspci -nnk \| grep -A3 -i vga` (look for `Kernel driver in use: amdgpu`); `ls /dev/dri` (it must have `renderD128`); `sudo dmesg \| grep -i amdgpu \| tail -20`; `dpkg -l mesa-vulkan-drivers`. Paste the output here |
| `make` fails on `<format>` | Ubuntu older than 24.04 | write the **24.04** ISO |
| `make preflight` says `FALTA cabeçalhos do Vulkan` (missing Vulkan headers) | `libvulkan-dev` is missing | the preflight's install line |
| "No space left on device" | RAM is the session's disk | close the browser; `df -h /`; 8 GB of RAM solves it |
| Stick B opens read-only | NTFS format | reformat as exFAT or FAT32, or paste the report in the chat |
| I forgot to copy the report and shut down | the session is disposable | run `make report` again in a new session; that is why `make bundle` is small and quick to carry |

## 7. Finish

1. Copy the report to stick B (section 4).
2. **Shut down** from the Ubuntu menu and, when asked, remove the sticks and press Enter.
3. The desktop goes back to starting Windows normally. Nothing was installed or changed on it.

## What about the native Windows port?

It is **postponed, not dropped** ([D-010](../DECISOES.md), [`PENDENCIAS.md`](../PENDENCIAS.md)). It is a small
job (~67 lines of code in 8 files use Linux-only features), but only the part without a GPU compiles and
runs here; the first real run on the RX 5700 would be yours anyway. The
stick proves the same thing today, with the driver (RADV) that the plan anticipated, without writing new code.
