<!-- roda-doc: source=CONTRIBUTING.md sha256=54aa2358600f27783d209b93151059c3a22262aa76bb1050323c37abf32481ee -->
# Contributing

**Português (source):** [`CONTRIBUTING.md`](../../CONTRIBUTING.md)

Contributions from different hardware are welcome: RODA's value depends on a real test
matrix ([`hardware-matrix.md`](../hardware-matrix.md), Portuguese).

## Reporting a hardware result

1. `make inventory LABEL=<your-machine>`; **review** the file in `inventory/` (see
   [`testing.md`](../testing.md), Portuguese).
2. `make test` and `make selftest`.
3. Open an issue with the reviewed inventory, the output of `build/roda info` and the selftest output.
   It failed? That is a result too: include the full message.

## Changing code

- Read [`CLAUDE.md`](../../CLAUDE.md) (Portuguese; it applies to people too): layout, Doxygen, Makefile rules.
- Small change, one subject per commit, commit message in Portuguese.
- Every feature or fix gets a test that **fails without the change**.
- Before opening the PR: `make check` (and `make vk-validate` if you touched Vulkan).
- Changed a document that has an English version (`make docs` lists them)? Update `docs/en/` in the same commit and run
  `tools/mk docs stamp`; `make check` fails if the translation fell behind (D-030).
- Do not declare support for a GPU/API without the test having run on it.

## What we do not accept

- A script that uses `sudo`, installs a package or changes a driver/kernel/firmware.
- A test that "passes" when the hardware is absent (use exit code 77, skipped).
