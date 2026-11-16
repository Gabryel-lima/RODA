RODA for Windows - portable test build (prototype, D-036)
=========================================================

What this is
  roda.exe is the RODA command-line program built for Windows x86-64. It runs from this folder:
  nothing is installed, no service is created, no setting of the system is changed. Delete the
  folder and it is gone. Today the Windows build is the CLIENT side: it uses the GPUs of another
  machine (Linux, for example Ubuntu from a USB stick) over a direct Ethernet cable. The server side
  (roda serve) is not in this build yet. The local GPU through Vulkan (the driver's vulkan-1.dll, opened
  from System32 only) is compiled into packages made with the Vulkan headers, but it is NOT tested on
  Windows: roda-check.cmd records what showed up.

Steps
  1. Put roda.key (the SAME key file the target uses) next to roda.exe.
  2. On the target (Linux): roda serve listening on 192.168.50.1:7700 (make link-remote / link.sh serve).
  3. Give this PC's Ethernet port a fixed address ONCE (needs an administrator prompt; roda-check
     prints the exact command and how to undo it). Without it the two machines do not see each other.
  4. Double-click roda-check.cmd (or run it in a terminal). It writes roda-report-<date>.txt here.
     Bring that file back to the Linux side.

Security (read this)
  - The connection is AUTHENTICATED (both sides prove they have the key; HMAC on every message) but
    NOT ENCRYPTED: anyone on the same cable or network can read the data. Use it only on a direct
    cable or a network you trust (D-009). Encryption is a known open item.
  - roda.key is a password: keep it in your user folder, never share it, never commit it.
  - The target only runs fixed, validated operations (no arbitrary code execution); message sizes
    are limited before any memory is allocated.
  - On Windows the key file is protected by your user folder's permissions; RODA does not set an
    ACL on it yet (open item).
  - Windows Defender SmartScreen may warn because the program is not signed (open item).

Files
  roda.exe              the program (static: no extra DLL)
  roda-check.cmd        read-only check that writes one report file
  README-WINDOWS.txt    this file (English);  LEIA-ME-WINDOWS.txt  the same in Portuguese
  SHA256SUMS            checksums of the files above
