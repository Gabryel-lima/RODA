<!-- roda-doc: source=SECURITY.md sha256=4171191b1928dbd52b4c2072d6fe4ec80b3d5a2b4e433346211c070cd6c96fe0 -->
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

## Inventory

`tools/inventory.sh` sanitizes its output (host, user, MAC, IP, UUID, serial), but that is a safety
net: review it before publishing.
