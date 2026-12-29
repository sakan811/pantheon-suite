#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Tests todo.py in a throwaway repository: what it adds and closes, and that each kind of scattered to-do is found and nothing else is. CI runs
# it (.github/workflows/repo.yml).
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import todo

fails = 0


def expect(what, good, got=""):
    global fails
    print(("ok   " if good else "FAIL ") + what + ("" if good else ": %s" % (got,)))
    fails += not good


with tempfile.TemporaryDirectory() as root:
    def run(*args): subprocess.run(["git", "-C", root, "-c", "user.name=t", "-c", "user.email=t@example.com", *args], check=True, capture_output=True)

    def put(path, text):
        os.makedirs(os.path.dirname(os.path.join(root, path)) or root, exist_ok=True)
        with open(os.path.join(root, path), "w", encoding="utf-8") as f: f.write(text)

    def refused(what, *args):
        try: todo.main(list(args), root)
        except todo.Bad: return expect(what, True)
        expect(what, False, "it was taken")

    def finds(what, path, text, wanted):
        """The one fault `text` in `path` makes; the file goes again."""
        put(path, text)
        found = todo.check(root)
        os.remove(os.path.join(root, path))
        expect(what, len(found) == (wanted is not None) and all(wanted in f and f.startswith(path + ":") for f in found), found)

    run("init", "-q", "-b", "main")
    for m in ("plugins/echo", "apps/olympus"): put(m + "/CMakeLists.txt", "project (x)\n")
    put(todo.LIST, "# To do\n\nThe list.\n")
    put(".gitignore", "*.log\n")
    run("add", "-A"); run("commit", "-q", "-m", "start"); run("switch", "-q", "-c", "topic")
    expect("an empty list is in order", todo.check(root) == [], todo.check(root))

    a = todo.add(root, "olympus", "fix", "The first thing, proved by a test.")
    b = todo.add(root, "echo", "hand", "Listen to the second thing.")
    c = todo.add(root, "olympus", "work", "The third  thing,\nproved by a test.")
    text = todo.read(root, todo.LIST)
    expect("items stand under their areas, the areas in order", text == "# To do\n\nThe list.\n\n## echo\n\n- [ ] **%s** hand: Listen to the second thing.\n\n## olympus\n\n- [ ] **%s** fix: The first thing, proved by a test.\n- [ ] **%s** work: The third thing, proved by a test.\n" % (b, a, c), text)
    expect("and are in order", todo.check(root) == [], todo.check(root))
    refused("the same item twice", "add", "olympus", "fix", "The first thing, proved by a test.")
    refused("an area that is not there", "add", "zeus", "fix", "Something long enough.")
    refused("a kind that is not there", "add", "echo", "idea", "Something long enough.")
    refused("an item that says nothing", "add", "echo", "fix", "bug")
    refused("done without a proof", "done", a, "yes")
    refused("done with an unknown id", "done", "zzzz", "Tests [1] pass")
    refused("done without its argument", "done", a)
    todo.done(root, b, "listened to by the user")
    expect("done ticks it with its proof", "- [x] **%s** hand: Listen to the second thing. Done: listened to by the user\n" % b in todo.read(root, todo.LIST) and todo.check(root) == [])
    refused("done twice", "done", b, "listened to by the user")
    expect("clear removes the ticked and an area left empty", todo.clear(root) == 1 and "echo" not in todo.read(root, todo.LIST) and todo.check(root) == [], todo.read(root, todo.LIST))

    good = todo.read(root, todo.LIST)
    def broken(what, text, wanted):
        put(todo.LIST, text)
        found = todo.check(root)
        put(todo.LIST, good)
        expect(what, len(found) == 1 and wanted in found[0], found)
    broken("a plain list item", good + "- do this\n", "not an item")
    broken("a box without an id", good + "- [ ] do this\n", "not an item")
    broken("ticked by hand, without a proof", good.replace("[ ]", "[x]", 1), "without its proof")
    broken("an id twice", good.replace(c, a), "is line")
    broken("an unknown area", good + "\n## zeus\n", "no area 'zeus'")
    broken("an unknown kind", good.replace(" fix: ", " idea: "), "no kind 'idea'")

    # the proofs: a pass ticks, nothing else does
    def proves(what, name, body, code, ticks, *wanted):
        put("scripts/proofs/%s.py" % name, body)
        todo.set_proof(root, c, name)
        got = todo.prove(root, list(wanted) or [c])
        text = todo.read(root, todo.LIST)
        expect(what, got == code and ("- [x] **%s**" % c in text) == ticks and todo.check(root) == [], (got, text))
        put(todo.LIST, good)
        os.remove(os.path.join(root, "scripts/proofs/%s.py" % name))
    proves("a proof that passes ticks its item", "good", "print('saw it')\n", 0, True)
    proves("... chosen by its area", "good", "print('saw it')\n", 0, True, "olympus")
    proves("... and not when another area is asked for", "good", "print('saw it')\n", 0, False, "echo")
    proves("one that fails leaves it open and ends with 1", "bad", "print('no'); raise SystemExit(1)\n", 1, False)
    proves("one that crashes too", "bad", "raise ValueError\n", 1, False)
    proves("one that cannot run here leaves it open, and is no failure", "away", "print('no device'); raise SystemExit(77)\n", 0, False)
    refused("prove an item without a proof", "prove", c)
    refused("prove something that is not there", "prove", "zeus")
    refused("prove an item and an area at once", "prove", c, "olympus")
    # a bad proof further down is found before the first one runs
    put("scripts/proofs/good.py", "print('saw it')\n")
    todo.set_proof(root, a, "good")
    put(todo.LIST, todo.read(root, todo.LIST).replace("The third thing, proved by a test.", "The third thing. Proof: `gone`"))
    refused("prove a list with a proof that is not there", "prove")
    expect("... and nothing is ticked", "- [x]" not in todo.read(root, todo.LIST), todo.read(root, todo.LIST))
    put(todo.LIST, good)
    os.remove(os.path.join(root, "scripts/proofs/good.py"))
    for bad in ("nothing-there", "../todo", "olympus ui=1; id", "$(id)", "zeus check", "repo check", "--fast olympus", "", "olympus", "olympus snap", "olympus ui", "olympus OlympusSnapshot", "olympus ui="): refused("the proof '%s'" % bad, "proof", c, bad)
    broken("a proof in the list that is no name", good.replace("The third thing, proved by a test.", "The third thing. Proof: `rm -r x`"), "is not the name of a proof")
    put(todo.LIST, good.replace(" work: The third", " hand: The third"))
    todo.set_proof(root, c, "olympus ui=1")
    todo.set_proof(root, c, "olympus ui=2")
    expect("a proof makes a hand item a check, and a second one replaces the first", "**%s** check: The third thing, proved by a test. Proof: `olympus ui=2`\n" % c in todo.read(root, todo.LIST), todo.read(root, todo.LIST))
    broken("a hand item with a proof", good.replace(" work: The third thing, proved by a test.", " hand: The third thing. Proof: `olympus ui=1`"), "needs no person")
    put(todo.LIST, good)

    finds("a box in another document", "docs/x.md", "text\n\n- [ ] do this\n", "a to-do outside")
    finds("a numbered box", "docs/x.md", "1. [x] did this\n", "a to-do outside")
    finds("a heading that starts a list", "plugins/echo/README.md", "### Next steps\n", "a to-do outside")
    finds("a heading that only has the word", "plugins/echo/README.md", "### What is not done by a limiter\n", None)
    for word in ("TODO", "FIXME", "XXX", "HACK"): finds("a marker in the source: " + word, "plugins/echo/a.cpp", "int a; // %s: later\n" % word, "a to-do outside")
    for path in ("plugins/echo/a.hpp", "x.json", "Makefile", "plugins/echo/caf\u00e9.cpp"): finds("a marker in " + ascii(path), path, "# TODO later\n", "a to-do outside")
    finds("bytes that happen to spell one", "x.bin", "\0 TODO \0", None)
    finds("a pointer to the list", "plugins/echo/a.sh", "# see docs/TODO.md\n", None)
    finds("a list of a module's own", "apps/olympus/docs/NOT_DONE.md", "text\n", "a to-do file of its own")
    finds("a plan of a branch's own", "docs/plan.md", "text\n", "a to-do file of its own")
    finds("a file that is ignored", "x.log", "TODO\n", None)

    # the branch rule
    run("add", "-A"); run("commit", "-q", "-m", "list"); run("switch", "-q", "main"); run("merge", "-q", "topic"); run("switch", "-q", "-c", "next")
    put("README.md", "words\n")
    expect("a branch of documents needs no item", todo.check(root) == [], todo.check(root))
    put("docs/diagram.SVG", "<svg/>\n")
    expect("nor does one of pictures", todo.check(root) == [], todo.check(root))
    put("plugins/echo/a.cpp", "int a;\n")
    found = todo.check(root)
    expect("a branch that changes code does", len(found) == 1 and "changes plugins/echo/a.cpp" in found[0], found)
    run("add", "-A"); run("commit", "-q", "-m", "code")
    expect("... after its commit too", len(todo.check(root)) == 1)
    expect("... and `check` ends with 1", subprocess.run([sys.executable, "-I", "-c", "import sys; sys.path.insert(0, %r); sys.dont_write_bytecode = True; import todo; sys.exit(todo.main(['check'], %r))" % (os.path.dirname(os.path.abspath(__file__)), root)], capture_output=True).returncode == 1)
    todo.done(root, a, "EchoTests [1] passes")
    expect("ticking the item it closes is enough", todo.check(root) == [], todo.check(root))
sys.exit(1 if fails else 0)
