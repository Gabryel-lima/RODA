<!-- roda-doc: source=SECURITY.md sha256=8fae9e054e23abbab3d6b9e10f8fae5b7d6c5d738aa6d84e46c81ec827cf9a29 -->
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
  copies, fill, saxpy, `reduce_sum`, `gemm`, `dense` (f32, fp16, bf16), measure, list, ping and, only with `--model-dir`, model files), never execution of code that was sent; limits on frame
  size, on buffers and bytes per connection, and on connections; a deadline on every wait; listens on
  `127.0.0.1` unless another address is given.
- **`tools/gui.sh` and `tools/sd.sh` (D-052, D-051):** they download **third-party code** from GitHub (`git clone` of a tag; the commit is **verified** after the clone and `sd.sh` also verifies the `ggml` submodule's) into `.tools/` and build it; they do not use `sudo`; only what is missing to build (glslc, SPIR-V headers) comes through `apt download` + `dpkg -x` into the project, never `apt install`.
  `roda-gui` opens connections only when the user presses Connect (the same client as `--remote`, with the key from the given file) and **never** changes the network or the power level. **Missing:** the window (GLFW/Win32) does not exist yet; the downloaded code is third-party and was **not audited**; only the pinned commit is verified (a compromised commit at the origin with the same hash does not exist, but its content was not read).
- **Error text coming from the server (D-059):** the client treats the error message of a `roda serve` as **untrusted**: only printable ASCII (0x20 to 0x7E), each run of other bytes (control, ESC, UTF-8) becomes a `?`, at most 1024 bytes (`sanitize_remote_text`; tested with a hostile server that answers the handshake with terminal escape sequences). The protocol did not change. The `DeviceInfo` strings the server sends (`id`, `backend`, `name`, `driver`, `api_version`, `pci_address`) go through the same filter (D-060). **Missing:** the **language** of the text is not checked; a new protocol operation that reads a string must use the filter.
- **`tools/glslang.sh` (D-058):** it downloads a **third-party binary** (`glslang-tools`, a `.deb`) over `http` from the `archive.ubuntu.com` pool into `.tools/glslang/` and **runs** it (`--version`, then in `make shaders` and in the tests). The defense is the **SHA-256 pinned in the script, verified before the package is opened** (wrong checksum: the file is discarded and nothing is extracted); extraction is `dpkg -x`, with no `sudo` and no `apt install`. **Missing:** there is no signature (the transport is `http` and the only root of trust is the checksum that lives in this repository; whoever changes the script changes the checksum); the pool may drop the version (the download then fails and the pin must be replaced).
- **Power in `roda info` (D-050):** `info` now **reads** the DRM sysfs and **runs fixed-name programs**, resolved through `PATH` (`nvidia-smi`, `powerprofilesctl` on Linux; `nvidia-smi` and `powercfg` on Windows), with query arguments only and a 5 s time limit on Linux; the output is read up to 64 KiB and interpreted, never executed.
  Nothing is written or changed: the commands that raise the power level are **shown**, never run. **Missing:** a hostile `PATH` would make `info` run another program named `nvidia-smi` (the same trust as any command-line tool); the 5 s limit does not exist on Windows.
- **Does not guarantee:** **confidentiality** (data travels in the clear) nor protection against someone who has the
  key. An authenticated client can fill the devices' memory up to the configured limits.
- **Model files (D-044, off by default):** with `roda serve --model-dir DIR`, an **authenticated** client can **write files into DIR**
  (`roda model-put`) and ask the server to time its disk's read speed on those files or say whether a name exists and its size (`model_stat`: metadata only, by `lstat`, without following a symlink). This is the first operation that **writes to the server's disk**, so: only with the option
  (without it everything returns `not_supported`); only into `DIR`; a validated name (1 to 64 characters of `A-Z a-z 0-9 . _ -`, not starting with a dot: no `..`, no `/`, no hidden file); a size limit
  (`--max-model-gib`, default 64) checked **before** the file is opened; free space required (size + 256 MiB); one upload per connection, **in sequence only**; it writes to a partial file `.part-<name>` (`O_EXCL`, `O_NOFOLLOW`, mode 0600) and **only publishes**
  (atomic rename) if the size and the SHA-256 **of the whole file** match (a tampered partial is never published); the partial is deleted if anything fails or if the client cancels, and **stays if the connection drops**, so the upload can be **resumed** (D-047; a symlink or a partial larger than promised is discarded, not followed); the read used to time **does not follow a symlink**.
  An optional **total quota** (`--model-quota-gib`, D-047): the folder's files, partials included, plus the new upload cannot exceed it; checked before any file is opened. It never executes what it receives.
  **Missing:** **without a quota (the default), partials with different names pile up** and none expires on its own; the resume's `O_NOFOLLOW` and the free-space check **have no test of their own**; the files travel **in the clear** (the checksum gives integrity, not confidentiality).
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
