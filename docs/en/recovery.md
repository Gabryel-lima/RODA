<!-- roda-doc: source=docs/recovery.md sha256=db844967a4c7344984740c7fbdb3a8c61bfe9cd50256d31cb241c33546b507fa -->
# Safety, rollback and failures

**Portuguese (source):** [`recovery.md`](../recovery.md)

Summarizes section 7 of [`plan.md`](../../plan.md) as far as it already applies to the code and to
whoever changes the machine.

## What RODA does and does not do to the machine

- `make`, `make test`, `make info`, `make selftest` and `make inventory` do **not** ask for `sudo`,
  do not install packages, do not load kernel modules and do not change system configuration.
- RODA only **reads** what the Vulkan loader exposes and allocates GPU memory during the test; that
  memory is released at the end (or when the process exits, by the driver).

## Before changing a driver, kernel or runtime (done by the owner, never by a script)

1. Run `make inventory LABEL=<machine>-before`. The "Driver/runtime packages" section lists the
   installed versions of Mesa, Vulkan, ROCm, NVIDIA, CUDA, firmware and kernel: it is what lets you
   go back to the previous state.
2. Make sure a kernel that already works is in the boot menu (do not remove the current one when
   installing another).
3. Write the change and the rollback **before** doing it, in `docs/inventory/<machine>-mudancas.md`:
   command, source version, target version, how to go back.
4. After the change: `make inventory LABEL=<machine>-after`, `make test`, `make selftest`.

### Generic rollback by package manager

| System | Go back to a package version | See what changed |
|---|---|---|
| Debian/Ubuntu | `sudo apt install <package>=<version>` (version from the "before" list) | `/var/log/apt/history.log` |
| Fedora | `sudo dnf downgrade <package>` or `sudo dnf history undo <id>` | `dnf history` |
| Arch | `sudo pacman -U /var/cache/pacman/pkg/<package>-<version>.pkg.tar.zst` | `/var/log/pacman.log` |

These commands are the owner's, typed by hand; no project script runs them.

## GPU failure during use

- **Lost device** (`device_lost`) or **deadline exceeded** (`timeout`, 10 s per operation): the
  device is marked as broken in the process; the following operations return the same error without
  sending more work. The other devices keep working. To use it again, restart the process.
- On an exceeded deadline, the device's Vulkan objects are **not** released (waiting could hang and
  releasing would be undefined); the process must end.
- RODA does not try to restart the GPU or the driver. If `dmesg`/`journalctl -k` shows
  `amdgpu: ring ... timeout` or `NVRM: Xid`, record it (the inventory already collects those lines)
  and open a pending item with the workload that caused it.

## Network failure (Phase 4)

- **Server went down, cable came out or the 30 s deadline was exceeded:** the session with that
  server becomes broken; all its `remote:N` devices return `device_lost`/`timeout` without touching
  the network again, and the runtime passes the "any device" tasks to other devices (if they have
  attempts left). By default (direct cable), to use it again you must restart the client process, or
  call `probe()` again on the registry.
- **On the server side**, the connection that drops has its buffers released at once; the other
  clients are not affected. `Ctrl+C` on `roda serve` drops the connections and releases everything.
- **Reconnection is opt-in** (D-022; default: off, 0 = never). With `--reconnect-s S` on the CLI (with
  `--remote`), `Context(reconnect_s=N)` in Python or `roda_set_reconnect` in C, after a drop the **next
  operation** tries to reconnect for up to `S` seconds (0 to 3600), with backoff, and the runtime
  suspends and waits for the device instead of discarding it. The operation that saw the drop **fails**
  (there is no way to know whether the server ran it), and loose buffers that
  lived only on the server are **lost**: the caller recreates them. Tensors (`ResidentMatrix`) and resident models (`ResidentModel`) **rebuild themselves**: the next computation sees the buffer died (D-074) and sends the weights again. Outside the window, the drop is
  final. It was proven only with a server shut down on loopback and with fake devices
  ([H-056](../HISTORICO.md#h-056), [H-060](../HISTORICO.md#h-060)); **not** on Wi-Fi nor with a real card.
