#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# A map of the code, made from the code, so it cannot go stale: read this before opening files.
#
#   scripts/map.sh                    the whole repository: every module with its size, and every shared header with its purpose
#   scripts/map.sh <module> [text]    one plugin, app or `shared`: each source file with its size and purpose (only paths holding `text`,
#                                     or all of several texts); without a text the tests are only counted: `map.sh <module> tests` lists them
#   scripts/map.sh find <name> [module]   where a function, class, constant or macro whose name holds `name` is declared (path:line)
#
# A file's purpose is the comment above its first code; `scripts/facts.sh repo` fails a source file that has none.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
[ "${1:-}" = -h ] || [ "${1:-}" = --help ] && { sed -n '5,12p' "scripts/map.sh" | sed 's/^# \{0,1\}//'; exit 0; }
exec python3 -I - "$@" <<'PY'
import os, re, signal, subprocess, sys
signal.signal(signal.SIGPIPE, signal.SIG_DFL)   # `| head` ends it quietly
args = sys.argv[1:]
listed = subprocess.run(["git", "ls-files", "--cached", "--others", "--exclude-standard"], capture_output=True, text=True).stdout.split("\n")
files = [f for f in listed if f.endswith((".h", ".cpp")) and f.split("/")[0] in ("plugins", "apps", "shared") and os.path.isfile(f)]
read = lambda f: open(f, encoding="utf-8", errors="replace").read()

is_test = lambda f: "/tests/" in f.lower()

def module(f):
    p = f.split("/")
    return "/".join(p[:2])

END = re.compile(r"""(?<!\be\.g)(?<!\bi\.e)(?<!\bvs)(?<!\bcf)[.!?]["')`]*(?=\s|$)""")   # a full stop, not the one in "e.g." or in "Tests.cpp"

def purpose(text, most=150, least=20):   # `least`: "The display." says too little, so the next sentence comes with it
    said = []   # a comment inside the first class is about a member, so it does not count
    for line in text.split("\n")[2:]:
        s = line.strip()
        if s.startswith("//"):
            if not re.search(r"[A-Za-z]{3}", s) or s.startswith(("// ---", "// ===")): continue
            said.append(s.lstrip("/ ").strip())
            if END.search(" ".join(said), least) or len(" ".join(said)) > most: break
        elif said: break
        elif s and not re.match(r"#|using |namespace\b|\{|template\b|(class|struct) \w+;", s): break
    s = " ".join(said)
    m = END.search(s, least)
    s = s[:m.end()] if m else s
    return s if len(s) <= most else s[:most].rsplit(" ", 1)[0] + " ..."

def definitions(text):
    """(qualified name, line) of what is declared at file, namespace or class level: nothing inside a function's braces."""
    blank = lambda m: re.sub(r"[^\n]", " ", m.group(0))
    for m in re.finditer(r"^[ \t]*#[ \t]*define[ \t]+(\w+)", text, re.M): yield m.group(1), text.count("\n", 0, m.start(1)) + 1
    text = re.sub(r'//[^\n]*|/\*.*?\*/|R"(\w*)\(.*?\)\1"|"(?:\\.|[^"\\\n])*"|(?<!\w)\'(?:\\.|[^\'\\\n])+\'', blank, text, flags=re.S)
    text = re.sub(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", blank, text, flags=re.M)
    scopes, start, parens = [], 0, 0   # a scope is a class or namespace name, or None for code
    for m in re.finditer(r"[{};()]", text):
        c = m.group(0)
        if c in "()": parens += 1 if c == "(" else -1; continue
        if parens > 0 and c != ";": continue   # a `{}` default argument, or a lambda handed to a call
        if c == "}":
            if scopes: scopes.pop()
            if None not in scopes: start = m.end(); parens = 0
            continue
        code = None in scopes or parens > 0
        name, scope = None, None
        if not code:
            said = re.sub(r"\b(?:public|private|protected|signals)\s*:(?!:)", blank, text[start:m.start()])
            at = start + len(said) - len(said.lstrip())
            flat = said
            while True:
                less = re.sub(r"<[^<>;]*>", blank, flat)
                if less == flat: break
                flat = less
            kind = re.match(r"\s*(?:template\b\s*)?(?:inline\s+)?(class|struct|union|enum(?:\s+class)?|namespace|using|extern)\b\s*(?:alignas\s*\([^)]*\)\s*)?((?:\w+::)*\w+)?", flat)
            if kind and not (kind.group(1) in ("struct", "class", "extern") and c == ";"):
                name = kind.group(2) if kind.group(2) != "namespace" else None
                if not kind.group(1).startswith(("enum", "using")): scope = name or ""
            else:
                head = re.split(r"[(=\[]|(?<!:):(?!:)", flat, maxsplit=1)[0]
                called = re.search(r"((?:\w+\s*::\s*)*~?\w+)\s*$", head)
                if called and not re.search(r"\boperator\b|\bfriend\b|\breturn\b", head):
                    name = re.sub(r"\s", "", called.group(1)); at = start + called.start(1)
            if name: yield "::".join([x for x in scopes if x] + [name]), text.count("\n", 0, at) + 1
        if c == "{": scopes.append(scope if not code else None)
        if not code: start = m.end()

def show(fs, base):
    folder = None
    for f in sorted(fs):
        d = os.path.dirname(os.path.relpath(f, base))
        if d != folder: print((d or ".") + "/"); folder = d
        t = read(f)
        print("  %s (%d): %s" % (os.path.basename(f), t.count("\n"), purpose(t) or "NO PURPOSE LINE"))

if args[:1] == ["--no-purpose"]:   # for facts.sh
    sys.stdout.writelines(f + "\n" for f in files if not purpose(read(f)))
elif args[:1] == ["find"] and len(args) > 1:
    word, only = args[1].lower(), args[2].rstrip("/").split("/")[-1] if len(args) > 2 else ""
    if only and only not in {x for f in files for x in module(f).split("/")}: sys.exit("no plugin, app or folder called '%s'" % only)
    n = 0
    for f in sorted(files):
        if only and only not in module(f).split("/"): continue
        text = read(f)
        if word.split("::")[-1] not in text.lower(): continue
        lines = text.split("\n")
        for name, i in sorted(set(definitions(text)), key=lambda d: d[1]):
            low = name.lower()
            if word in (low if "::" in word else low.split("::")[-1]):
                n += 1
                if n <= 60: print("%s:%d: %s" % (f, i, lines[i - 1].strip()[:150]))
    if n > 60: print("... %d more: give a longer name or a module" % (n - 60))
    if n == 0: print("nothing is defined under that name")
elif args:
    name, texts = args[0].rstrip("/").split("/")[-1], [a.lower() for a in args[1:]]
    base = next((b for b in ("plugins/" + name, "apps/" + name, name) if os.path.isdir(b)), None)
    if base is None: sys.exit("no plugin, app or folder called '%s'" % name)
    found = [f for f in files if f.startswith(base + "/") and all(t in f.lower() for t in texts)]
    tests = [] if texts else [f for f in found if is_test(f)]
    show([f for f in found if f not in tests], base)
    if tests: print("tests: %d files, %d lines (`scripts/map.sh %s tests` lists them)" % (len(tests), sum(read(f).count("\n") for f in tests), name))
else:
    print("modules (source lines, test lines; what each is: docs/MODULES.md; `scripts/map.sh <name>` for its files)")
    for m in sorted({module(f) for f in files if not f.startswith("shared/")}):
        src = test = 0
        for f in files:
            if f.startswith(m + "/"):
                n = read(f).count("\n")
                if is_test(f): test += n
                else: src += n
        print("  %s: %d, %d" % (m, src, test))
    show([f for f in files if f.startswith("shared/") and not is_test(f)], ".")
PY
