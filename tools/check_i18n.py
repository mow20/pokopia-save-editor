#!/usr/bin/env python3
"""Check the English translations against the tr()/trf() calls in src/.

Run from the project root (the Makefile and CI use this exact form):
    python -I tools/check_i18n.py [--strict]

The TSV rules match src/i18n.cpp: every romfs/lang/en/*.tsv line is
"<spanish><TAB><english>", '#' starts a comment line, blank lines are ignored
and both columns may use \\n, \\t and \\\\ escapes.

Reported problems:
  * a Spanish key used in the code with no English entry            (error)
  * an English entry the code never uses            (warning; error with --strict)
  * the same Spanish key twice                                    (error if the
    English texts differ, warning when they are identical)
  * the {N} placeholder sets of both columns differ                  (error)
  * tr()/trf() with a non-literal argument (informational: not checkable)

Exit code 1 when there is at least one error.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC_DIR = ROOT / "src"
LANG_DIR = ROOT / "romfs" / "lang" / "en"

CALL_RE = re.compile(r"(?<![A-Za-z0-9_])(tr|trf|TR_NOOP)\s*\(")


def strip_comments(text: str) -> str:
    """Blanks out // and /* */ comments, keeping strings, chars and newlines
    (so line numbers still match the file)."""
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            out.append(" ")
            out.append(" ")
            i += 2
            while i < n and not (text[i] == "*" and i + 1 < n and text[i + 1] == "/"):
                out.append("\n" if text[i] == "\n" else " ")
                i += 1
            if i < n:
                out.append(" ")
                out.append(" ")
                i += 2
            continue
        if c == '"':
            out.append(c)
            i += 1
            while i < n:
                ch = text[i]
                out.append(ch)
                if ch == "\\" and i + 1 < n:
                    out.append(text[i + 1])
                    i += 2
                    continue
                i += 1
                if ch == '"':
                    break
            continue
        if c == "'":
            out.append(c)
            i += 1
            while i < n:
                ch = text[i]
                out.append(ch)
                if ch == "\\" and i + 1 < n:
                    out.append(text[i + 1])
                    i += 2
                    continue
                i += 1
                if ch == "'":
                    break
            continue
        out.append(c)
        i += 1
    return "".join(out)


def decode_escape(text: str, i: int) -> tuple[str, int]:
    """Decodes one C++ escape whose first character is text[i] (after the
    backslash) and returns (text, next index)."""
    if i >= len(text):
        return "", i
    c = text[i]
    simple = {"n": "\n", "t": "\t", "r": "\r", "0": "\0", "\\": "\\", '"': '"', "'": "'"}
    if c in simple:
        return simple[c], i + 1
    if c == "x":
        j = i + 1
        digits = ""
        while j < len(text) and len(digits) < 2 and text[j] in "0123456789abcdefABCDEF":
            digits += text[j]
            j += 1
        if digits:
            return chr(int(digits, 16)), j
        return "x", i + 1
    return c, i + 1


def read_literal(text, pos):
    """Reads one or more adjacent C++ string literals ("a" "b"); returns
    (value, end) or (None, pos) when no literal starts at pos."""
    parts = []
    found = False
    i = pos
    while True:
        while i < len(text) and text[i] in " \t\r\n":
            i += 1
        if i >= len(text) or text[i] != '"':
            break
        found = True
        i += 1
        chunk = []
        while i < len(text):
            ch = text[i]
            if ch == "\\":
                decoded, i = decode_escape(text, i + 1)
                chunk.append(decoded)
                continue
            if ch == '"':
                i += 1
                break
            chunk.append(ch)
            i += 1
        parts.append("".join(chunk))
    if not found:
        return None, pos
    return "".join(parts), i


def tsv_unescape(raw: str) -> str:
    out = []
    i = 0
    while i < len(raw):
        c = raw[i]
        if c == "\\" and i + 1 < len(raw):
            nxt = raw[i + 1]
            if nxt == "n":
                out.append("\n")
                i += 2
                continue
            if nxt == "t":
                out.append("\t")
                i += 2
                continue
            if nxt == "\\":
                out.append("\\")
                i += 2
                continue
        out.append(c)
        i += 1
    return "".join(out)


def placeholders(text: str) -> list[int]:
    """{N} indexes used by a format, ignoring the {{ and }} escapes."""
    found = set()
    i = 0
    while i < len(text):
        if text.startswith("{{", i) or text.startswith("}}", i):
            i += 2
            continue
        if text[i] == "{":
            j = i + 1
            while j < len(text) and text[j].isdigit():
                j += 1
            if j > i + 1 and j < len(text) and text[j] == "}":
                found.add(int(text[i + 1 : j]))
                i = j + 1
                continue
        i += 1
    return sorted(found)


def matching_paren(text: str, open_pos: int) -> int:
    """Index of the ')' that closes the '(' at open_pos, or -1."""
    depth = 0
    i = open_pos
    while i < len(text):
        c = text[i]
        if c == '"':
            i += 1
            while i < len(text):
                if text[i] == "\\":
                    i += 2
                    continue
                if text[i] == '"':
                    break
                i += 1
        elif c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def is_declaration(text: str, close_pos: int) -> bool:
    """A tr()/trf() prototype or definition (`...`) { / ;, never a call."""
    i = close_pos + 1
    while i < len(text) and text[i] in " \t\r\n":
        i += 1
    return i < len(text) and text[i] in "{;"


def load_tsv(path: Path, errors: list[str]) -> list[tuple[str, str, str]]:
    entries = []
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError as error:
        errors.append(f"{path.relative_to(ROOT)}: cannot read: {error}")
        return entries
    for number, line in enumerate(text.split("\n"), 1):
        if line.endswith("\r"):
            line = line[:-1]
        if number == 1 and line.startswith("\ufeff"):
            line = line[1:]
        if not line or line.startswith("#"):
            continue
        where = f"{path.relative_to(ROOT)}:{number}"
        tab = line.find("\t")
        if tab < 0:
            errors.append(f"{where}: missing tab between the Spanish and the English column")
            continue
        es = line[:tab]
        en = line[tab + 1 :]
        if not es or not en:
            errors.append(f"{where}: empty column")
            continue
        entries.append((tsv_unescape(es), tsv_unescape(en), where))
    return entries


def main(argv: list[str]) -> int:
    strict = "--strict" in argv[1:]
    unknown = [arg for arg in argv[1:] if arg != "--strict"]
    if unknown:
        print("usage: python -I tools/check_i18n.py [--strict]", file=sys.stderr)
        return 2

    errors: list[str] = []
    warnings: list[str] = []
    infos: list[str] = []

    sources = (
        sorted(SRC_DIR.glob("*.cpp"))
        + sorted(SRC_DIR.glob("*.hpp"))
        + sorted(SRC_DIR.glob("*.inc"))
    )
    if not sources:
        print(f"check_i18n: no sources under {SRC_DIR}", file=sys.stderr)
        return 2

    used: dict[str, list[tuple[str, int, str]]] = {}
    for path in sources:
        text = strip_comments(path.read_text(encoding="utf-8", errors="replace"))
        rel = str(path.relative_to(ROOT))
        for match in CALL_RE.finditer(text):
            kind = match.group(1)
            line = text.count("\n", 0, match.start()) + 1
            value, _ = read_literal(text, match.end())
            if value is None:
                close = matching_paren(text, match.end() - 1)
                if close >= 0 and is_declaration(text, close):
                    continue  # the prototype/definition of tr()/trf() itself
                infos.append(
                    f"{rel}:{line}: {kind}() with a non-literal argument (not checkable)"
                )
                continue
            used.setdefault(value, []).append((rel, line, kind))

    entries: dict[str, tuple[str, str]] = {}
    for path in sorted(LANG_DIR.glob("*.tsv")):
        for es, en, where in load_tsv(path, errors):
            if es in entries:
                first_en, first_where = entries[es]
                if first_en != en:
                    errors.append(
                        f'{where}: duplicate key "{es}" with a different translation '
                        f"(first at {first_where})"
                    )
                else:
                    warnings.append(f'{where}: duplicate key "{es}" (also at {first_where})')
                continue
            entries[es] = (en, where)

    for key, uses in used.items():
        if key in entries:
            continue
        rel, line, kind = uses[0]
        extra = f" (also {len(uses) - 1} more use(s))" if len(uses) > 1 else ""
        errors.append(f'{rel}:{line}: {kind}() key has no English entry: "{key}"{extra}')

    for key, (en, where) in entries.items():
        if key not in used:
            message = f'{where}: English entry is never used: "{key}"'
            if strict:
                errors.append(message)
            else:
                warnings.append(message)
        es_placeholders = placeholders(key)
        en_placeholders = placeholders(en)
        if es_placeholders != en_placeholders:
            errors.append(
                f"{where}: placeholder mismatch for \"{key}\": Spanish "
                f"{es_placeholders} vs English {en_placeholders}"
            )

    for line in errors:
        print(f"error: {line}")
    for line in warnings:
        print(f"warning: {line}")
    for line in infos:
        print(f"info: {line}")

    translated = len(entries)
    print(
        f"check_i18n: {len(used)} key(s) used, {translated} translated, "
        f"{len(errors)} error(s), {len(warnings)} warning(s), {len(infos)} info"
    )
    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
