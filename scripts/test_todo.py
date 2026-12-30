#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Tests todo.py in a throwaway repository: what it adds, works on and closes, how it keeps an agent going, and that each kind of scattered to-do is found and nothing else is. CI runs
# it (.github/workflows/repo.yml).
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import todo
os.environ.pop("CLAUDE_CODE_SESSION_ID", None)   # the session that runs this test is not part of it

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
    for text in ("It shows Waits: 3 when idle.", "It prints Failed: 3 of 9 on a clean run.", "The line Doing: `x` stays after a stop.", "It reads Done: yes too early.", "It has Proof: `good` in its heading."):
        refused("an item that reads like the list's own marks: " + text, "add", "echo", "fix", text)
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
    broken("a fix ticked by hand, with a word for it", good.replace("- [ ] **%s** fix: The first thing, proved by a test." % a, "- [x] **%s** fix: The first thing. Done: looked fine" % a), "ticked by hand")
    broken("... that names its proof", good.replace("- [ ] **%s** fix: The first thing, proved by a test." % a, "- [x] **%s** fix: The first thing. Proof: `olympus check` Done: looked fine" % a), "ticked by hand")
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
    for bad in ("nothing-there", "../todo", "olympus ui=1; id", "$(id)", "zeus check", "repo tests=x", "--fast olympus", "", "olympus", "olympus snap", "olympus ui", "olympus OlympusSnapshot", "olympus ui="): refused("the proof '%s'" % bad, "proof", c, bad)
    broken("a proof in the list that is no name", good.replace("The third thing, proved by a test.", "The third thing. Proof: `rm -r x`"), "is not the name of a proof")
    put(todo.LIST, good.replace(" work: The third", " hand: The third"))
    todo.set_proof(root, c, "olympus ui=1")
    todo.set_proof(root, c, "olympus ui=2")
    expect("a proof makes a hand item a check, and a second one replaces the first", "**%s** check: The third thing, proved by a test. Proof: `olympus ui=2`\n" % c in todo.read(root, todo.LIST), todo.read(root, todo.LIST))
    broken("a hand item with a proof", good.replace(" work: The third thing, proved by a test.", " hand: The third thing. Proof: `olympus ui=1`"), "needs no person")
    put(todo.LIST, good)

    # work in hand
    def item(i): return todo.find(root, i)
    refused("start without a proof", "start", a)
    refused("start with a proof that is none", "start", a, "nothing-there")
    refused("start an item for a person", "start", "echo", "hand", "Listen to something nice.", "olympus check")
    expect("... which adds nothing", todo.read(root, todo.LIST) == good)
    refused("a note on an item that is not in hand", "note", a, "half of it is done, next the rest")
    put("scripts/proofs/good.py", "print('saw it')\n"); put("scripts/proofs/bad.py", "print('no'); raise SystemExit(1)\n")
    expect("next is a fix before work", todo.following(root).id == a)
    expect("... of the kind asked for", todo.following(root, ["work"]).id == c and todo.following(root, ["echo"]) is None)
    todo.main(["start", c, "bad"], root)
    expect("start puts it in hand on this branch", todo.doing(root).id == c and "Proof: `bad` Doing: `topic`\n" in todo.read(root, todo.LIST) and todo.check(root) == [], todo.read(root, todo.LIST))
    expect("... and it comes before all others", todo.following(root).id == c)
    refused("a second one on the branch", "start", a, "good")
    refused("a new one beside it", "start", "olympus", "fix", "Something long enough.", "good")
    todo.main(["note", c, "the reader is written;\n next: its test"], root)
    todo.main(["note", c, "its test is written; next: the text"], root)
    expect("the last note is kept", item(c).note == "its test is written; next: the text" and "reader" not in todo.now(root) and "next: the text" in todo.now(root), todo.now(root))
    refused("done by word of mouth, with a proof", "done", c, "looked at it, all is well")
    refused("... and a fix without one", "done", a, "looked at it, all is well")
    listed = todo.read(root, todo.LIST)
    todo.set_proof(root, b2 := todo.add(root, "echo", "hand", "Listen to a third thing."), "good")
    refused("... and a check that has a proof", "done", b2, "looked at it, all is well")
    put(todo.LIST, listed)
    expect("a proof that fails is counted and leaves it in hand", todo.prove(root, [c]) == 1 and item(c).failed == 1 and todo.doing(root).id == c and todo.check(root) == [], item(c).line())
    expect("the second time it waits for the user, its note kept", todo.prove(root, [c]) == 1 and todo.doing(root) is None and "failed 2 times" in item(c).waits and "next: the text" in item(c).waits and todo.check(root) == [], item(c).line())
    expect("... and is not next", todo.following(root).id == a and todo.following(root, [c]) is None)
    expect("... nor proved with the others", todo.prove(root, ["work"]) == 0 and not item(c).ticked)
    refused("... nor started again by an agent", "start", c)
    refused("... with another proof either", "start", c, "good")
    todo.main(["proof", c, "good"], root)
    expect("... nor does naming another count as a new try", item(c).failed == 2)
    refused("... or by a user who said nothing", "again", c, "")
    waiting = todo.read(root, todo.LIST)
    todo.set_proof(root, a, "good")
    refused("again is for a proof that failed", "again", a, "go on with it, please")
    put(todo.LIST, waiting)
    todo.main(["again", c, "go on, with the other proof"], root)
    expect("the user's word starts it, and it counts from nothing", item(c).failed == 0 and item(c).waits is None and todo.doing(root).id == c and "go on, with the other proof" in item(c).note, item(c).line())
    held = todo.read(root, todo.LIST)
    put(todo.LIST, held.replace("Proof: `good` Doing: `topic`", "Proof: `bad`", 1))
    expect("a proof that fails when all are run does not count against an item nobody has in hand", todo.prove(root, ["olympus"]) == 1 and item(c).failed == 0, item(c).line())
    put(todo.LIST, todo.read(root, todo.LIST).replace(" Proof: `bad`", ""))
    todo.main(["start", c, "good"], root)
    todo.main(["note", c, "next name Proof: `bad` or `ctest -R x` for it"], root)
    expect("a note that looks like a proof is none", item(c).proof == "good" and todo.check(root) == [], todo.check(root))
    expect("a proof that passes ticks it and frees the branch", todo.prove(root, [c]) == 0 and todo.doing(root) is None and "Proof: `good` Done: `good` passes" in todo.read(root, todo.LIST) and "Doing" not in todo.read(root, todo.LIST) and todo.check(root) == [], todo.read(root, todo.LIST))
    todo.main(["start", c], root)
    expect("a ticked one is opened again", not item(c).ticked and todo.doing(root).id == c and " Done: " not in todo.read(root, todo.LIST), todo.read(root, todo.LIST))
    run("switch", "-q", "-c", "other"); put("o.txt", "x\n"); run("add", "o.txt"); run("commit", "-q", "-m", "other"); run("switch", "-q", "topic")
    held = todo.read(root, todo.LIST).replace("Doing: `topic`", "Doing: `other`")
    put(todo.LIST, held)
    expect("another branch's item is not next", todo.following(root, [c]) is None and "other" in todo.now(root))
    refused("... nor to be started", "start", c)
    run("switch", "-q", "-c", "landed"); put("p.txt", "x\n"); run("add", "p.txt"); run("commit", "-q", "-m", "first"); run("cherry-pick", "other"); run("switch", "-q", "topic")
    run("switch", "-q", "landed")
    expect("... until that branch has landed, by a rebase too", todo.following(root, [c]).id == c and "other" not in todo.now(root), todo.now(root))
    run("switch", "-q", "topic"); run("branch", "-D", "landed")
    run("branch", "-D", "other")
    expect("... or is gone", todo.following(root, [c]).id == c)
    put(todo.LIST, todo.read(root, todo.LIST).replace("Doing: `other`", "Doing: `other` half of it is done; next: the rest")); todo.main(["start", c], root)
    expect("an item taken over from a branch that is gone keeps its note", todo.doing(root).id == c and item(c).note == "half of it is done; next: the rest", item(c).line())
    broken("two items in hand on one branch", held.replace("proved by a test.\n", "proved by a test. Proof: `good` Doing: `other`\n", 1), "works on item")
    put(todo.LIST, good)

    # the note the Stop hook asks for, once
    todo.main(["start", a, "good"], root)
    put("scripts/new.sh", "x=1\n"); os.utime(os.path.join(root, "scripts/new.sh"), (2e9, 2e9))
    expect("a change after the last note is asked about", a in todo.gate(root, {}))
    expect("... once", todo.gate(root, {"stop_hook_active": True}) == "")
    os.utime(os.path.join(root, "scripts/new.sh"), (1e9, 1e9))
    expect("... and not when the note is newer", todo.gate(root, {}) == "")
    os.remove(os.path.join(root, "scripts/new.sh"))
    put(todo.LIST, good)

    # the run: what the Stop hook asks for
    ends, waits = {"session_id": "s1", "stop_hook_active": True}, {"session_id": "s1", "background_tasks": [{"id": "x"}]}
    expect("without a run and with nothing in hand a turn may end", todo.gate(root, {"session_id": "s1"}) == "")
    refused("a run with nothing to do", "run", "echo")
    todo.main(["run"], root)
    expect("in a run it may not", a in todo.gate(root, ends))
    expect("... of this session: another one may", todo.gate(root, {"session_id": "s2"}) == "")
    put("scripts/new.sh", "x=1\n")
    expect("... while the work moves", a in todo.gate(root, ends))
    expect("... but may to wait for its agents", todo.gate(root, waits) == "" and todo.run_state(root) is not None)
    expect("nothing moved since: the run ends, no loop", todo.gate(root, ends) == "" and todo.run_state(root) is None)
    todo.main(["run", "olympus"], root)
    todo.main(["park", a, "a decision of the user"], root); todo.main(["park", c, "a decision of the user"], root)
    expect("nothing left that an agent can do: the run ends", todo.gate(root, ends) == "" and todo.run_state(root) is None)
    put(todo.LIST, good)
    todo.main(["run", c, a], root); todo.main(["start", a, "good"], root)
    asked = 0
    while asked < 50 and todo.gate(root, ends):
        asked += 1
        put("scripts/new.sh", "x=%d\n" % asked); os.utime(os.path.join(root, "scripts/new.sh"), (1e9 + asked, 1e9 + asked))
    expect("files that change for ever are no progress: the run ends", asked == todo.MOST_ASKS and todo.run_state(root) is None, asked)
    todo.main(["run"], root)
    asked = 0
    while asked < 50 and todo.gate(root, ends):
        asked += 1
        todo.main(["note", a, "looked at %d of the files; next: the others" % asked], root)
    expect("notes alone keep it on for as long, for work that only reads", asked == todo.MOST_ASKS and todo.run_state(root) is None, asked)
    todo.main(["proof", a, "bad"], root); todo.main(["run"], root)
    first = todo.gate(root, ends); todo.prove(root, [a])
    expect("a proof that failed once does not end the run", first and a in todo.gate(root, ends))
    todo.set_run(root, None); put(todo.LIST, good); todo.main(["start", a, "good"], root)
    # whose run it is
    os.environ["CLAUDE_CODE_SESSION_ID"] = "s1"
    todo.main(["run"], root)
    expect("a run is the session's that began it, whoever stops first", todo.gate(root, {"session_id": "s2", "stop_hook_active": True}) == "" and a in todo.gate(root, ends))
    expect("... which is told to go on", "A run is on" in todo.now(root))
    os.environ["CLAUDE_CODE_SESSION_ID"] = "s2"
    expect("... and another one to leave it", "Another session's run" in todo.now(root) and "A run is on" not in todo.now(root))
    todo.main(["run"], root)
    expect("... or to take it over", a in todo.gate(root, {"session_id": "s2"}))
    os.environ.pop("CLAUDE_CODE_SESSION_ID")
    put(todo.LIST, good); os.remove(os.path.join(root, "scripts/new.sh"))

    # from branch to branch: what one finished and has not landed is not given out on the next
    run("add", "-A"); run("commit", "-q", "-m", "both open"); run("branch", "base")
    d = todo.add(root, "echo", "work", "The fourth thing, proved by a test.")
    todo.main(["start", a, "good"], root); todo.prove(root, [a]); todo.main(["park", d, "a decision of the user"], root)
    run("commit", "-qam", "a is done")
    run("switch", "-q", "-c", "second", "base")
    expect("the item another branch finished is not next here", item(a).ticked is False and todo.following(root).id == c, todo.following(root).id)
    expect("... which a session is told", "%s finished on topic" % a in todo.now(root) and "%s set aside on topic" % d in todo.now(root), todo.now(root))
    refused("... nor started here", "start", a, "good")
    todo.main(["run", a, d], root) if todo.following(root, [a]) else todo.set_run(root, {"scope": [a, d], "session": None, "seen": None})
    expect("a run over items this branch does not know ends, and is no error", todo.gate(root, ends) == "" and todo.run_state(root) is None)
    run("switch", "-q", "topic"); todo.clear(root); run("commit", "-qam", "cleared"); run("switch", "-q", "second")
    expect("... cleared there since, all the same", todo.following(root).id == c and a in todo.now(root), todo.now(root))
    put("q.txt", "x\n"); run("add", "q.txt"); run("commit", "-q", "-m", "main moved"); run("cherry-pick", "base..topic")
    expect("once landed it is this branch's list that counts", "topic" not in todo.now(root), todo.now(root))
    run("switch", "-q", "topic"); run("branch", "-D", "second", "base")
    put(todo.LIST, good)
    for name in ("good", "bad"): os.remove(os.path.join(root, "scripts/proofs/%s.py" % name))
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
    todo.main(["start", a, "olympus check"], root); todo.done(root, a, "`olympus check` passes at 1234567 (test): all pass")
    expect("ticking the item it closes is enough", todo.check(root) == [], todo.check(root))
sys.exit(1 if fails else 0)
