"""``python -m roda``: diagnóstico de quem usa a biblioteca num projeto (D-025).

Mostra a versão, de onde veio a biblioteca, a configuração em uso (e a origem de cada valor) e os dispositivos que o
contexto abriu, locais e remotos. Sai com 0 se abriu algum dispositivo; 1 se a biblioteca ou a configuração falharam.
Opção: ``--no-devices`` mostra só a configuração, sem abrir dispositivos nem conectar.
"""

import sys

import roda
from roda import config


def main(argv: list) -> int:
    """Ponto de entrada. :param argv: argumentos. :return: código de saída."""
    if any(a in ("-h", "--help") for a in argv):
        print("usage: python -m roda [--no-devices]\n"
              "  Shows the library found, the configuration in use (argument > environment > config file > default)\n"
              "  and the devices the context opens, local and remote.")
        return 0
    if any(a != "--no-devices" for a in argv):
        print(f"roda: unknown option(s): {argv}", file=sys.stderr)
        return 2
    try:
        s = config.load()
    except ValueError as exc:
        print(exc, file=sys.stderr)
        return 1
    print(f"library:    {roda.find_library()}")
    print(f"config:     {s.file or config.config_path()} ({'read' if s.file else 'not found, using defaults'})")
    print(f"remotes:    {', '.join(s.remotes) or '(none)'}  [{s.sources['remotes']}]")
    print(f"key_file:   {s.key_file}  [{s.sources['key_file']}]")
    print(f"timeout_ms: {s.timeout_ms or 'default (30000)'}  [{s.sources['timeout_ms']}]")
    if "--no-devices" in argv:
        return 0
    try:
        with roda.Context() as ctx:
            print(f"version:    {ctx.version}")
            print("devices:")
            for d in ctx.devices:
                kind = "software" if d.is_software else "GPU"
                half = "+".join(n for n, ok in (("f16", d.has_gemm_f16), ("bf16", d.has_gemm_bf16)) if ok) or "no"
                print(f"  {d.id:12s} {kind:8s} gemm={'yes' if d.has_gemm else 'no '} half={half:8s} {d.memory_bytes / 2**20:8.0f} MiB  {d.name}")
            missing = [r for r in s.remotes if not any(d.backend == "remote" for d in ctx.devices)]
            if s.remotes and missing:
                print("warning:    no remote device opened: are the servers up ('roda serve') and is the key the same?")
    except (OSError, roda.RodaError, ValueError) as exc:
        print(exc, file=sys.stderr)
        return 1
    return 0


sys.exit(main(sys.argv[1:]))
