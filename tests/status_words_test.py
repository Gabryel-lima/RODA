#!/usr/bin/env python3
"""Guarda forte das mensagens de Status (D-004: em inglês; H-024, H-031).

Extrai o texto de toda ``Status(Errc::x, "...")`` e de todo ``Status(outro.code(), "...")`` em src, backends e include (literais
vizinhos concatenados; ``{...}`` do ``std::format`` removido) e exige que **toda palavra** esteja em ``tests/status_words.txt``,
uma lista de inglês revisada à mão. Português sem acento e fora de qualquer lista de palavras passava no guarda por palavras
proibidas (``tools_status_english``); aqui, uma palavra nova só entra se alguém a puser na lista. A lista também não pode ter
palavra que nenhuma mensagem usa mais.

Limite que ficou: só vê o texto de mensagens escritas como literal logo depois de ``Errc::x,`` ou ``.code(),``. Desde H-080 o
que **não** é literal deixou de passar calado: um ``Status(código, X)`` em que X não é um literal (nem ``std::format("...")``) só é
aceito se X termina em ``.message()`` (repassa o texto de outro ``Status``, que é conferido onde nasceu); uma mensagem montada numa
variável antes (``Status(Errc::x, msg)``) **falha** e a falha pede o literal no lugar. Ainda não vê: texto que entra por dentro de
``.message()`` vindo de fora do projeto (por exemplo o ``strerror`` do sistema, que é do sistema e não é conferido).

Uso: status_words_test.py <raiz do projeto>   Sai com 0 se tudo bate, 1 se não (cada falha vem com arquivo e linha), 2 por uso errado.
     status_words_test.py --selftest          Confere a própria extração com trechos de C++ montados (sai 0 ou 1).
"""
import re
import sys
from pathlib import Path

#: Uma mensagem: o código de erro e depois um ou mais literais seguidos (a concatenação do C++).
MESSAGE = re.compile(r'(?:Errc::[a-z_]+|\.code\(\))\s*,\s*(?:std::format\(\s*)?((?:"(?:[^"\\]|\\.)*"\s*)+)')
LITERAL = re.compile(r'"((?:[^"\\]|\\.)*)"')
PLACEHOLDER = re.compile(r"\{[^}]*\}")
WORD = re.compile(r"[A-Za-z]+")


#: Início de um ``Status(código, ...)``: o que vem depois da vírgula é a mensagem.
CALL = re.compile(r"Status\(\s*(?:(?:roda::)?Errc::\w+|[\w.>()-]+\.code\(\))\s*,\s*")
#: Mensagem que repassa o texto de outro Status: ``x.message()``, ``f(a, b).message()``, até o ``)`` que fecha a chamada.
FORWARD = re.compile(r"[\w:.>()\[\]\-,\s\"]*?\.message\(\)\s*\)")


def non_literal_messages(text: str):
    """Chamadas ``Status(código, X)`` em que X não é literal nem repasse de ``.message()``: ``[(posição, trecho), ...]``."""
    bad = []
    for m in CALL.finditer(text):
        rest = text[m.end():]
        if rest.startswith('"') or re.match(r'std::format\(\s*"', rest):
            continue
        if FORWARD.match(rest):
            continue
        bad.append((m.start(), " ".join(rest[:60].split())))
    return bad


def selftest() -> int:
    """A extração com C++ montado: literal, format e repasse passam; variável e função que devolve texto falham."""
    ok_cases = [
        'return Status(Errc::unavailable, "no device");',
        'return Status(Errc::unavailable, std::format("{}: no device", id));',
        'return Status(Errc::unavailable, r.status().message());',
        'return Status(Errc::unavailable, vk_status(r, "vkEnumerate").message());',
        'return Status(st.code(), st.message());',
    ]
    bad_cases = [
        'return Status(Errc::unavailable, msg);',
        'return roda::Status(roda::Errc::internal, msg);',
        'return Status(Errc::unavailable, build_text(id));',
        'return Status(Errc::unavailable, std::string("x") + y);',
        'return Status(s.code(), text);',
    ]
    failed = 0
    for c in ok_cases:
        if non_literal_messages(c):
            failed += 1
            print(f"FALHOU: devia aceitar: {c}", file=sys.stderr)
    for c in bad_cases:
        if not non_literal_messages(c):
            failed += 1
            print(f"FALHOU: devia recusar: {c}", file=sys.stderr)
    return 1 if failed else 0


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
    if sys.argv[1:] == ["--selftest"]:
        return selftest()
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
    for d in ("src", "backends", "include"):
        for f in sorted((root / d).rglob("*")):
            if f.suffix not in (".cpp", ".hpp"):
                continue
            text = f.read_text(encoding="utf-8")
            for pos, snippet in non_literal_messages(text):
                bad += 1
                print(f"FALHOU: {f.relative_to(root)}:{text.count(chr(10), 0, pos) + 1}: mensagem de Status que não é literal nem repasse de .message() "
                      f"('{snippet}'): use um literal em inglês, para o guarda poder lê-la", file=sys.stderr)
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
