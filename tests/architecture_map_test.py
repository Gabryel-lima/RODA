#!/usr/bin/env python3
"""Confere que o mapa de arquivos de ``docs/architecture.md`` cita todo arquivo de código do projeto (D-063).

Por que existe: o mapa é o primeiro lugar onde alguém de fora procura "onde fica cada coisa", e ele ficava para trás sem ninguém notar
(a conferência de H-093 achou vinte arquivos sem menção, entre eles ``matmul_cmd.cpp`` e os scripts de ``tools/``). Aqui o teste falha, com a
lista, quando um arquivo novo entra no código sem entrar no mapa.

O que conta como arquivo de código: ``.cpp``, ``.hpp``, ``.h``, ``.py`` e ``.sh`` (e ``tools/mk``) em ``src``, ``include``, ``backends``,
``python/roda``, ``python/examples``, ``examples`` e ``tools`` (menos ``tools/reverse/``, a integração opcional do REA, que tem a própria página).
Um arquivo está citado se aparece: pelo caminho inteiro; pelo caminho com chaves expandidas (``src/transport/crypto.{hpp,cpp}``); ou
pelo nome (sem a pasta) numa linha da tabela que cita a pasta dele (``src/gui/`` com ``gui_model`` entre crases).

Limite: confere que o arquivo é **citado**, não que a descrição está certa; e não olha ``tests/`` (que tem o próprio documento, ``docs/testing.md``).

Uso: architecture_map_test.py <raiz do projeto>   Sai com 0 se tudo está citado, 1 se não (lista o que falta), 2 por uso errado.
     architecture_map_test.py --selftest          Confere a própria expansão e a regra com trechos montados (sai 0 ou 1).
"""
import re
import sys
from pathlib import Path

#: Pastas varridas, a partir da raiz.
DIRS = ("src", "include", "backends", "python/roda", "python/examples", "examples", "tools")
#: Extensões de código que o mapa tem de citar.
SUFFIXES = (".cpp", ".hpp", ".h", ".py", ".sh")
#: Arquivo sem extensão que também conta.
EXTRA_FILES = ("tools/mk",)
#: Pasta que fica de fora (a integração opcional do REA, D-012).
SKIP_PREFIXES = ("tools/reverse/",)

BRACE = re.compile(r"([\w./\-]*)\{([^{}]*)\}([\w./\-]*)")
CODE_SPAN = re.compile(r"`([^`]+)`")


def expand_braces(text: str):
    """Todo ``prefixo{a,b}sufixo`` do texto, expandido: ``crypto.{hpp,cpp}`` dá ``crypto.hpp`` e ``crypto.cpp``."""
    out = set()
    for m in BRACE.finditer(text):
        pre, items, post = m.groups()
        for item in items.split(","):
            out.add(pre + item.strip() + post)
    return out


def table_rows(text: str):
    """As linhas de tabela (começam com ``|``) do documento."""
    return [l for l in text.splitlines() if l.lstrip().startswith("|")]


def is_code_file(rel: str) -> bool:
    """O arquivo, dado pelo caminho relativo, é um dos que o mapa tem de citar?"""
    if any(rel.startswith(p) for p in SKIP_PREFIXES):
        return False
    return rel.endswith(SUFFIXES) or rel in EXTRA_FILES


def is_mentioned(rel: str, text: str, expanded: set, rows: list) -> bool:
    """O arquivo ``rel`` está citado em ``text``? Veja o cabeçalho do módulo para as três formas."""
    if rel in text or rel in expanded:
        return True
    folder, _, base = rel.rpartition("/")
    stem = base.rsplit(".", 1)[0]
    for row in rows:
        if folder + "/" in row:
            words = {w.strip() for span in CODE_SPAN.findall(row) for w in re.split(r"[,\s]+", span)}
            if base in words or stem in words:
                return True
    return False


def selftest() -> int:
    """A expansão de chaves e as três formas de citar, com trechos montados."""
    doc = ("| `src/transport/crypto.{hpp,cpp}` | x |\n"
           "| `src/gui/` (`gui_model`, `soft_render`) | y |\n"
           "| `tools/inventory.sh` | z |\n"
           "| `src/cli/{info,bench}.cpp`, `cli.hpp` | w |\n")
    exp = expand_braces(doc)
    rows = table_rows(doc)
    failed = 0

    def check(cond: bool, what: str) -> None:
        nonlocal failed
        if not cond:
            failed += 1
            print(f"FALHOU: {what}", file=sys.stderr)

    check({"src/transport/crypto.hpp", "src/transport/crypto.cpp", "src/cli/info.cpp", "src/cli/bench.cpp"} <= exp, "expansão de chaves")
    check(is_mentioned("src/transport/crypto.cpp", doc, exp, rows), "chaves: crypto.cpp")
    check(is_mentioned("src/gui/gui_model.cpp", doc, exp, rows), "pasta + nome entre crases: gui_model")
    check(is_mentioned("src/gui/soft_render.hpp", doc, exp, rows), "pasta + nome entre crases: soft_render")
    check(is_mentioned("tools/inventory.sh", doc, exp, rows), "caminho inteiro")
    check(is_mentioned("src/cli/cli.hpp", doc, exp, rows), "pasta (por chaves) + nome entre crases na mesma linha")
    check(not is_mentioned("src/gui/gui_views.cpp", doc, exp, rows), "gui_views não foi citado")
    check(not is_mentioned("src/cli/split.cpp", doc, exp, rows), "split.cpp não foi citado")
    check(not is_mentioned("tools/glslang.sh", doc, exp, rows), "glslang.sh não foi citado")
    check(not is_mentioned("src/scheduler/policy.cpp", doc, exp, rows), "policy.cpp não foi citado (outra pasta com o mesmo nome de pasta não vale)")
    check(is_code_file("src/cli/main.cpp") and is_code_file("tools/mk") and is_code_file("tools/usb/roda-auto.sh"), "arquivos de código")
    check(not is_code_file("tools/reverse/reverse.conf") and not is_code_file("tools/reverse/x.sh"), "REA fica de fora")
    check(not is_code_file("backends/vulkan/saxpy.spv.inc") and not is_code_file("src/cli/CMakeLists.txt"), "o que não é código")
    return 1 if failed else 0


def main() -> int:
    if sys.argv[1:] == ["--selftest"]:
        return selftest()
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    root = Path(sys.argv[1])
    doc = root / "docs" / "architecture.md"
    if not doc.is_file():
        print(f"FALTA {doc}: o mapa de arquivos não existe", file=sys.stderr)
        return 1
    text = doc.read_text(encoding="utf-8")
    expanded = expand_braces(text)
    rows = table_rows(text)
    files = []
    for d in DIRS:
        base = root / d
        if base.is_dir():
            for f in sorted(base.rglob("*")):
                if f.is_file():
                    rel = f.relative_to(root).as_posix()
                    if is_code_file(rel):
                        files.append(rel)
    for extra in EXTRA_FILES:
        if (root / extra).is_file() and extra not in files:
            files.append(extra)
    if len(files) < 50:  # a varredura quebrou (pasta errada): nunca passar calado
        print(f"FALHOU: só {len(files)} arquivos de código achados em {root}; a varredura parou de funcionar", file=sys.stderr)
        return 1
    missing = [f for f in files if not is_mentioned(f, text, expanded, rows)]
    for f in missing:
        print(f"FALHOU: {f} não está em docs/architecture.md (mapa dos arquivos): acrescente uma linha dizendo o papel dele", file=sys.stderr)
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
