#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# A map of the code, made from the code, so it cannot go stale: read this before opening files.
#
#   scripts/map.sh                    the whole repository: every module with its size, and every shared header with its purpose
#   scripts/map.sh <module> [text]    one plugin, app or `shared`: each source file with its size and purpose (only paths holding `text`)
#   scripts/map.sh find <name> [module]   where a function, class or constant whose name holds `name` is defined (path:line)
#
# A file's purpose is its first comment after the licence lines; `scripts/facts.sh repo` fails a source file that has none.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
[ "${1:-}" = -h ] || [ "${1:-}" = --help ] && { sed -n '5,11p' "scripts/map.sh" | sed 's/^# \{0,1\}//'; exit 0; }
exec python3 -I - "$@" <<'PY'
import os, re, subprocess, sys
args = sys.argv[1:]
listed = subprocess.run(["git", "ls-files", "--cached", "--others", "--exclude-standard"], capture_output=True, text=True).stdout.split("\n")
files = [f for f in listed if f.endswith((".h", ".cpp")) and f.split("/")[0] in ("plugins", "apps", "shared") and os.path.isfile(f)]
read = lambda f: open(f, encoding="utf-8", errors="replace").read()

def module(f):
    p = f.split("/")
    return "/".join(p[:2])

def purpose(text, most=150):
    said = []
    for line in text.split("\n")[2:80]:
        s = line.strip()
        if s.startswith("//") and re.search(r"[A-Za-z]{3}", s) and not s.startswith(("// ---", "// ===")):
            said.append(s.lstrip("/ ").strip())
            if re.search(r"[.:](\s|$)", said[-1]) or len(" ".join(said)) > most: break
        elif said: break
    s = " ".join(said)
    m = re.match(r"(.*?[.:])\s", s + " ")
    s = m.group(1) if m and len(m.group(1)) > 20 else s
    return s if len(s) <= most else s[:most].rsplit(" ", 1)[0] + " ..."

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
    word, only = args[1].lower(), args[2] if len(args) > 2 else ""
    shape = re.compile(r"^\s*(?:template\s*<.*>\s*)?(?:(?:class|struct|enum(?: class)?|using|namespace)\s+(\w+)|(?:[\w:<>,*&\[\] ]+?[\s*&])(?:\w+::)*(~?\w+)\s*(?:\(|=|\{))")
    skip = ("return", "else", "if", "for", "while", "case", "throw", "new", "delete", "//", "co_", "goto")
    n = 0
    for f in sorted(files):
        if only and module(f).split("/")[1] != only and f.split("/")[0] != only: continue
        for i, line in enumerate(read(f).split("\n"), 1):
            if word not in line.lower() or line.strip().startswith(skip): continue
            if len(line) - len(line.lstrip()) > 4: continue   # inside a function: a use, not a definition
            m = shape.match(line)
            name = m and (m.group(1) or m.group(2))
            if name and word in name.lower():
                n += 1
                if n <= 60: print("%s:%d: %s" % (f, i, line.strip()[:150]))
    if n > 60: print("... %d more: give a longer name or a module" % (n - 60))
    if n == 0: print("nothing is defined under that name")
elif args:
    name, text = args[0], args[1] if len(args) > 1 else ""
    base = next((b for b in ("plugins/" + name, "apps/" + name, name) if os.path.isdir(b)), None)
    if base is None: sys.exit("no plugin, app or folder called '%s'" % name)
    show([f for f in files if f.startswith(base + "/") and text.lower() in f.lower()], base)
else:
    print("modules (source lines, test lines; what each is: docs/MODULES.md; `scripts/map.sh <name>` for its files)")
    for m in sorted({module(f) for f in files if not f.startswith("shared/")}):
        src = test = 0
        for f in files:
            if f.startswith(m + "/"):
                n = read(f).count("\n")
                if "/Tests/" in f or "/tests/" in f: test += n
                else: src += n
        print("  %s: %d, %d" % (m, src, test))
    show([f for f in files if f.startswith("shared/") and "/Tests/" not in f], ".")
PY
