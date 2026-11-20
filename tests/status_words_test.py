#!/usr/bin/env python3
"""Guarda forte das mensagens de Status (D-004: em inglês; H-024, H-031, H-080, D-059).

Lê **toda** construção ``Status(a, b)`` de src, backends e include (parênteses balanceados, comentários apagados, qualquer forma do
primeiro argumento: ``Errc::x``, ``x.code()``, uma variável, um ternário) e exige que ``b`` seja um literal, ``std::format("literal", ...)``
ou o repasse de ``.message()`` de outro ``Status`` (que é conferido onde nasceu). Toda palavra dos literais (``{...}`` do ``std::format``
removido) tem de estar em ``tests/status_words.txt``, uma lista de inglês revisada à mão; a lista também não pode ter palavra que
nenhuma mensagem usa mais. Português sem acento e fora de qualquer lista passava no guarda por palavras proibidas
(``tools_status_english``); aqui, uma palavra nova só entra se alguém a puser na lista.

Texto que **não** é literal (D-059): o do sistema entra por um ponto só. ``strerror``, ``gai_strerror`` (e as variantes ``_r``/``_l``)
só em ``src/transport/sock.hpp`` (``system_error_text`` e ``resolver_error_text``: em inglês com qualquer locale do processo);
``FormatMessage`` só em arquivo que pede ``LANG_ENGLISH``; ``.what()`` só em ``runtime.cpp`` e ``layered.cpp`` (repassam a exceção de uma
tarefa **do chamador**: texto do chamador, não do RODA). Uma ocorrência nova falha e pede decisão.

Limites que ficam: o texto que **entra pela rede** não é lido aqui (é de tempo de execução: ``sanitize_remote_text``, conferido em
``tests/test_transport.cpp``) e o idioma dele não é conferido; os argumentos de um ``std::format`` (``{}``) não são lidos, só o literal;
``log(...)`` fica fora (ainda em português); ``Status`` construído por fábrica de outro projeto não existe aqui.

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


#: Uma construção ``Status(``: o nome sozinho (não ``x.Status(``, não ``std::Status(`` de outro lugar), seguido do parêntese.
CTOR = re.compile(r"(?<![\w:>.])(?:roda::)?Status\s*(?=\()")
#: Primeiro "argumento" que é parâmetro de declaração (``Errc code``, ``Device &``), não valor: não é construção.
DECLARED = re.compile(r"^[\w:<>]+(?:\s*[&*]+\s*|\s+)\w*$")
#: Mensagem que repassa o texto de outro Status: ``x.message()``, ``f(a, b).message()``, e nada mais no argumento.
FORWARD = re.compile(r"^[\w:.>()\[\]\-,\s\"]*?\.message\(\)$")
#: ``strerror``/``gai_strerror`` (e ``_r``, ``_l``) e ``FormatMessage[AW]``: texto do sistema, que o idioma do processo traduz.
SYSTEM_TEXT = re.compile(r"\b(?:std::)?(?:gai_)?strerror(?:_[rl])?\s*\(|\bFormatMessage[AW]?\s*\(")
#: ``.what()``: texto de uma exceção.
WHAT = re.compile(r"\.what\s*\(\s*\)")
#: O único arquivo que chama ``strerror``/``gai_strerror`` (a camada de plataforma; D-059).
SYSTEM_TEXT_HOME = "src/transport/sock.hpp"
#: Os arquivos que repassam ``.what()`` de uma exceção lançada por tarefa **do chamador** (texto do chamador, não do RODA).
WHAT_ALLOWED = {"src/scheduler/runtime.cpp", "src/linalg/layered.cpp"}


def blank_comments(text: str) -> str:
    """O texto com os comentários (``//`` e ``/* */``) trocados por espaços; as quebras de linha ficam (a linha do erro bate) e os literais não mudam."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        two = text[i:i + 2]
        if two == "//":
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif two == "/*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("".join(ch if ch == "\n" else " " for ch in text[i:j]))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def split_call(text: str, open_at: int):
    """Os argumentos de topo da chamada cujo ``(`` está em ``open_at``: ``([arg, ...], posição depois do ')')``. Vírgula dentro de ``()[]{}`` ou de literal não separa."""
    depth, args, cur, j, n = 0, [], [], open_at, len(text)
    while j < n:
        c = text[j]
        if c in "\"'":
            k = j + 1
            while k < n and text[k] != c:
                k += 2 if text[k] == "\\" else 1
            cur.append(text[j:k + 1])
            j = k + 1
            continue
        if c in "([{":
            depth += 1
            if depth > 1:
                cur.append(c)
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                args.append("".join(cur).strip())
                return args, j + 1
            cur.append(c)
        elif c == "," and depth == 1:
            args.append("".join(cur).strip())
            cur = []
        else:
            cur.append(c)
        j += 1
    return args, n


def constructions(text: str):
    """Toda construção ``Status(a, b)``, qualquer que seja a forma de ``a``: ``[(posição, a, b), ...]``. Declarações, tipos e comentários ficam de fora."""
    clean = blank_comments(text)
    found = []
    for m in CTOR.finditer(clean):
        args, _ = split_call(clean, m.end())
        if len(args) != 2 or DECLARED.match(args[0]):
            continue
        found.append((m.start(), args[0], args[1]))
    return found


def message_literals(arg: str):
    """Os literais da mensagem ``arg`` se ela é um literal (ou literais vizinhos) ou ``std::format("literal", ...)``; ``None`` se não é nenhuma das duas."""
    if arg.startswith('"'):
        return LITERAL.findall(arg)
    if re.match(r'std::format\(\s*"', arg):
        inner, _ = split_call(arg, arg.index("("))
        return LITERAL.findall(inner[0])
    return None


def non_literal_messages(text: str):
    """Construções ``Status(a, b)`` em que ``b`` não é literal, nem ``std::format("literal", ...)``, nem repasse de ``.message()``: ``[(posição, trecho), ...]``."""
    bad = []
    for pos, _, b in constructions(text):
        if message_literals(b) is None and not FORWARD.match(b):
            bad.append((pos, " ".join(b[:60].split())))
    return bad


def system_text_uses(text: str, rel: str):
    """Usos de texto do sistema que o D-059 proíbe fora do lugar certo: ``[(posição, motivo), ...]``. ``rel`` é o caminho do arquivo a partir da raiz."""
    clean = blank_comments(text)
    bad = []
    for m in SYSTEM_TEXT.finditer(clean):
        call = m.group(0)
        if call.startswith("FormatMessage"):
            if "LANG_ENGLISH" not in clean:
                bad.append((m.start(), "FormatMessage sem LANG_ENGLISH no arquivo: o idioma do Windows do usuário entraria na mensagem"))
        elif rel != SYSTEM_TEXT_HOME:
            bad.append((m.start(), f"{call.rstrip('( ')} fora de {SYSTEM_TEXT_HOME}: o idioma do processo hospedeiro entraria na mensagem; use system_error_text ou resolver_error_text"))
    if rel not in WHAT_ALLOWED:
        for m in WHAT.finditer(clean):
            bad.append((m.start(), ".what() fora de runtime.cpp e layered.cpp: o texto de uma exceção não é conferido; decida e atualize o guarda"))
    return bad


def construction_words(text: str):
    """As palavras dos literais de toda construção de ``Status``, com a posição: ``[(posição, [palavra, ...]), ...]``."""
    out = []
    for pos, _, b in constructions(text):
        lits = message_literals(b)
        if lits is not None:
            out.append((pos, words_of("".join(lits))))
    return out


def selftest() -> int:
    """A própria extração com C++ montado: o que o guarda aceita, o que recusa, as palavras que ele lê e o texto do sistema."""
    ok_cases = [
        'return Status(Errc::unavailable, "no device");',
        'return Status(Errc::unavailable, std::format("{}: no device", id));',
        'return Status(Errc::unavailable, r.status().message());',
        'return Status(Errc::unavailable, vk_status(r, "vkEnumerate").message());',
        'return Status(st.code(), st.message());',
        'return Status(e, "no device");',                                                    # primeiro argumento variável
        'return Status(a ? Errc::x : Errc::y, std::format("{}: {}", p, q));',               # ternário
        'return Status(Errc::x, "a, b (c)");',                                               # vírgula e parêntese dentro do literal
        'return Status(Errc::x,\n    "um"\n    "dois");',                                      # literais vizinhos em várias linhas
        '// Status(code, mensagem)\nint x;',                                                  # comentário
        '/* Status(e, msg) */ int y;',                                                       # comentário de bloco
        'using F = std::function<Status(Device &, unsigned)>;',                              # tipo, não construção
        'Status(Errc code, std::string message);',                                           # declaração do construtor
        'return Status(Errc::x, "see http://host/x"); // Status(e, msg)',                    # // dentro de literal não apaga o resto; o comentário depois sim
    ]
    bad_cases = [
        'return Status(Errc::unavailable, msg);',
        'return roda::Status(roda::Errc::internal, msg);',
        'return Status(Errc::unavailable, build_text(id));',
        'return Status(Errc::unavailable, std::string("x") + y);',
        'return Status(s.code(), text);',
        'return Status(e, msg);',                                                            # variável nos dois (antes invisível)
        'return Status(a ? Errc::x : Errc::y, text);',                                       # ternário com texto solto (antes invisível)
        'return Status(Errc::internal, std::string(e.what()));',
        'return Status(Errc::x, std::format(fmt, a));',                                      # formato que não é literal
        'return Status(e, std::strerror(errno));',
    ]
    failed = 0

    def fail(msg: str) -> None:
        nonlocal failed
        failed += 1
        print(f"FALHOU: {msg}", file=sys.stderr)

    for c in ok_cases:
        if non_literal_messages(c):
            fail(f"devia aceitar: {c}")
    for c in bad_cases:
        if not non_literal_messages(c):
            fail(f"devia recusar: {c}")
    # As palavras vêm de toda construção, qualquer que seja o primeiro argumento (antes só Errc:: e .code()).
    for c in ('Status(e, "bom dia");', 'Status(a ? Errc::x : Errc::y, std::format("{}: bom dia", p));', 'Status(Errc::x, "bom dia");'):
        got = [w for _, ws in construction_words(c) for w in ws]
        if got != ["bom", "dia"]:
            fail(f"palavras de {c}: esperava ['bom', 'dia'], saiu {got}")
    if construction_words("// Status(e, \"bom dia\")\nint x;"):
        fail("leu palavras de um comentário")
    # Texto do sistema: só no lugar certo.
    sys_bad = [("std::strerror(errno)", "src/x.cpp"), ("strerror(errno)", "backends/v/a.cpp"), ("gai_strerror(e)", "src/transport/wire.cpp"),
               ("strerror_l(err, loc)", "src/x.cpp"), ("strerror_r(e, b, n)", "src/x.cpp"), ("FormatMessageA(0, 0, c, 0, b, 1, 0)", "backends/x/a.hpp"),
               ("catch (const std::exception &e) { f(e.what()); }", "src/cli/main.cpp")]
    for code, rel in sys_bad:
        if not system_text_uses(code, rel):
            fail(f"devia recusar em {rel}: {code}")
    sys_ok = [("std::strerror(errno)", SYSTEM_TEXT_HOME), ("gai_strerror(e)", SYSTEM_TEXT_HOME), ("// usa strerror(errno) aqui\nint x;", "src/x.cpp"),
              ("/* gai_strerror(e) */ int x;", "src/x.cpp"), ("MAKELANGID(LANG_ENGLISH, 1); FormatMessageA(0, 0, c, 0, b, 1, 0);", "backends/x/a.hpp"),
              ("system_error_text(errno)", "src/x.cpp"), ("f(e.what());", "src/scheduler/runtime.cpp"), ("f(e.what());", "src/linalg/layered.cpp")]
    for code, rel in sys_ok:
        if system_text_uses(code, rel):
            fail(f"devia aceitar em {rel}: {code}")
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
            # Toda construção, qualquer que seja o primeiro argumento (o MESSAGE acima só vê Errc::x e .code()).
            for pos, words in construction_words(text):
                line = text.count("\n", 0, pos) + 1
                for w in words:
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
            for pos, why in system_text_uses(text, f.relative_to(root).as_posix()):
                bad += 1
                print(f"FALHOU: {f.relative_to(root)}:{text.count(chr(10), 0, pos) + 1}: {why}", file=sys.stderr)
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
