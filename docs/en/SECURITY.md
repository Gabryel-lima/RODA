<!-- roda-doc: source=SECURITY.md sha256=63f504bc4eb86a79d2b137db77dd929b0708483d594b30893ef5f8cd8acaa9f8 -->
# Security

**Português (source):** [`SECURITY.md`](../../SECURITY.md)

## Reporting a vulnerability

Do not open a public issue. Use the repository's "Report a vulnerability" (GitHub Security Advisories).
State the version (`roda --version` and the commit), the system and how to reproduce it.

## Current threat model

- Without `roda serve`, RODA is local: it opens no port and executes no received code. The only GPU
  code is the embedded SPIR-V, generated from the source in `backends/vulkan/shaders/` (test `vulkan_spirv_current`).
- `RODA_VULKAN_LIBRARY` loads whatever library the user points to: whoever controls the process
  environment already controls the process.

## Network (`roda serve`, D-009)

- **Guarantees:** mutual authentication with a 256-bit key (challenge and response with HMAC-SHA256,
  nonces from both sides); integrity of every frame (HMAC with a session key and a sequence
  number: altering, replaying or reordering closes the connection); a closed set of operations only (buffers,
  copies, fill, saxpy, `reduce_sum`, `gemm`, list, ping), never execution of code that was sent; limits on frame
  size, on buffers and bytes per connection, and on connections; a deadline on every wait; listens on
  `127.0.0.1` unless another address is given.
- **Does not guarantee:** **confidentiality** (data travels in the clear) nor protection against someone who has the
  key. An authenticated client can fill the devices' memory up to the configured limits.
- **Home-grown cryptography:** SHA-256 and HMAC are implemented in the project (~150 lines), checked against
  the official test vectors. For use outside a home network, prefer a tunnel (SSH, WireGuard).
- **Key:** `roda keygen` creates it with mode 0600 and does not overwrite; `roda` warns if the file
  is readable by others. Never put the key in git (`*.key` is in `.gitignore`).

## Local use, the Windows package and what is still missing (D-036, 2026-11-14)

The focus is **local**: two machines on a **direct Ethernet cable**. Owner's decision: **no encryption for now**; before using it
off the cable (Wi-Fi, router, internet), this item comes back (SSH/WireGuard tunnel or encryption in the protocol).

- **Nothing is installed.** The Windows package (`make win-package`) is a portable folder: the static `roda.exe`, a **read-only**
  `roda-check.cmd` and the readme files. It creates no service, writes nothing to the registry and opens no port (Windows is only a
  **client** today). The one command that needs an administrator (a fixed address on the cable port, `netsh`) is **shown** with its
  undo, never run.
- **The key never goes into the package** (test `tools_winpkg`): carry it separately. On Linux `roda` warns if it is readable by
  others; on Windows it is protected only by the user's folder.
- **The Vulkan loader on Windows** (`vulkan-1.dll`) is opened **from `System32` only** (D-043), never from the program's folder or the
  current one: a DLL planted next to `roda.exe` is not run. `RODA_VULKAN_LIBRARY` opens the path the user gives (same trust as Linux).
  **Not checked on a real Windows** (it only compiles, and the `tools_win_vulkan` test checks the code).
- **`link.sh alvo`** (D-040) uses `sudo` **only on the live desktop** (a disposable session): the fixed IP on the cable range and the **AMD** cards' power level set to `high`. It shows
  each command and its undo and asks first; outside a live session only with `--yes`; `alvo desfazer` reverts. The origin becomes the desktop's **gateway and DNS** (trust it: direct
  cable). It **opens no new port** (`roda serve` is the usual one) and **does not touch NVIDIA or Intel** (path still to be checked). Only checked with a simulation.
  The previous power level is kept in a **state file** (`$XDG_RUNTIME_DIR/roda-alvo-power.state` or `/tmp/`, mode 600) that `desfazer` feeds to a `sudo tee`: so it is only honored if it is **your** file, not a
  symlink, with levels from the closed `amdgpu` list and only for AMD cards the system lists right then; anything else is ignored and the card goes back to `auto`.
- **On Linux**, the system changes the project makes are those of D-019/D-020 (the NetworkManager `roda-direto` connection and the SSH
  of the live session), always asking first and with an undo (`make link-down`).

**Missing (open items, by risk):**
1. **Confidentiality** on the network (data travels in the clear today; direct cable or a trusted network only).
2. **Key ACL on Windows** (today it depends on the permissions of the user's folder).
3. **Code signing** of the Windows executable (SmartScreen warns; without a signature, check the package's `SHA256SUMS`).
4. **A Windows server** does not exist yet; when it does, it will have the same closed set of operations and the same limits, and a
   firewall rule for the port only, shown (not applied) by the program.
5. **Graphical interface** (D-037): when it exists, it opens no port and no HTTP; it calls the library in-process.

## Inventory

`tools/inventory.sh` sanitizes its output (host, user, MAC, IP, UUID, serial), but that is a safety
net: review it before publishing.
