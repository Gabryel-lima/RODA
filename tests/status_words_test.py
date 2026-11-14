#!/usr/bin/env python3
"""Guarda forte das mensagens de Status (D-004: em inglês; H-024, H-031).

Extrai o texto de toda ``Status(Errc::x, "...")`` e de todo ``Status(outro.code(), "...")`` em src, backends e include (literais
vizinhos concatenados; ``{...}`` do ``std::format`` removido) e exige que **toda palavra** esteja em ``tests/status_words.txt``,
uma lista de inglês revisada à mão. Português sem acento e fora de qualquer lista de palavras passava no guarda por palavras
proibidas (``tools_status_english``); aqui, uma palavra nova só entra se alguém a puser na lista. A lista também não pode ter
palavra que nenhuma mensagem usa mais.

Limite: só vê mensagens escritas como literal logo depois de ``Errc::x,`` ou ``.code(),``; uma mensagem montada em outra
variável não é vista (o guarda por palavras proibidas olha o resto, mas só por lista negra).

Uso: status_words_test.py <raiz do projeto>   Sai com 0 se tudo bate, 1 se não (cada falha vem com arquivo e linha), 2 por uso errado.
"""
import re
import sys
from pathlib import Path

#: Uma mensagem: o código de erro e depois um ou mais literais seguidos (a concatenação do C++).
MESSAGE = re.compile(r'(?:Errc::[a-z_]+|\.code\(\))\s*,\s*(?:std::format\(\s*)?((?:"(?:[^"\\]|\\.)*"\s*)+)')
LITERAL = re.compile(r'"((?:[^"\\]|\\.)*)"')
PLACEHOLDER = re.compile(r"\{[^}]*\}")
WORD = re.compile(r"[A-Za-z]+")


def words_of(text: str):
    """Palavras (minúsculas, 2 letras ou mais) de uma mensagem, sem os campos ``{}`` e sem escapes como ``\\n``."""
    text = PLACEHOLDER.sub("", text.replace("\\n", " ").replace("\\t", " "))
    return [w.lower() for w in WORD.findall(text) if len(w) >= 2]


def collect(root: Path):
    """Todas as palavras usadas em mensagens: ``{palavra: [(arquivo, linha), ...]}``."""
    used = {}
    for d in ("src", "backends", "include"):
        for f in sorted((root / d).rglob("*")):
            if f.suffix not in (".cpp", ".hpp"):
                continue
            text = f.read_text(encoding="utf-8")
            for m in MESSAGE.finditer(text):
                line = text.count("\n", 0, m.start(1)) + 1
                for w in words_of("".join(LITERAL.findall(m.group(1)))):
                    used.setdefault(w, []).append((str(f.relative_to(root)), line))
    return used


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    root = Path(sys.argv[1])
    listed = {l.strip() for l in (root / "tests" / "status_words.txt").read_text(encoding="utf-8").splitlines()
              if l.strip() and not l.startswith("#")}
    used = collect(root)
    if len(used) < 100:  # a extração quebrou (o regex não casa mais): nunca passar calado
        print(f"FALHOU: só {len(used)} palavras extraídas; a extração das mensagens parou de funcionar", file=sys.stderr)
        return 1
    bad = 0
    for w, where in sorted(used.items()):
        if w not in listed:
            bad += 1
            f, line = where[0]
            print(f"FALHOU: '{w}' em {f}:{line} não está em tests/status_words.txt (é inglês? então acrescente; senão traduza a mensagem)",
                  file=sys.stderr)
    for w in sorted(listed - set(used)):
        bad += 1
        print(f"FALHOU: '{w}' está em tests/status_words.txt mas nenhuma mensagem usa (tire da lista)", file=sys.stderr)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
