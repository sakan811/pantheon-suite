#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# The one to-do list, docs/TODO.md: adds, closes and lists its items, and finds to-dos written anywhere else.
#
#   scripts/todo.py [list] [area|kind] ...    the open items, narrowed by module, kind or both
#   scripts/todo.py add <area> <kind> "what is to be done, and how it is known to be done"     prints the new item's id
#   scripts/todo.py done <id> "the check that proved it"      ticks it
#   scripts/todo.py proof <id> "<proof>"      names what proves it, for `prove`; a `hand` item becomes a `check`
#   scripts/todo.py prove [id|area|kind] ...  runs the proofs of the open items that name one, and ticks each that passes
#   scripts/todo.py clear                     removes the ticked items (git keeps them)
#   scripts/todo.py check                     one `path:line: what is wrong` a line, nothing when all is well (run by `scripts/facts.sh repo`)
#
# An area is a plugin or app by its folder's name, `suite` (shared/, or several modules) or `repo`. The kinds are KINDS below.
#
# A proof is a module with `check`, `tests=<group>` or `ui=<group>`, run by `scripts/build.sh --fast` ("olympus ui=42", "suite check"), or the
# name of a script in scripts/proofs/ ("olympus-ducking"). A script ends with 0 when it proved the whole item, with NOT_HERE when this machine
# lacks what it needs, and with anything else when the item is not true; its last line says what it saw. Only a pass ticks. An item that only
# ears, a device or a DAW can settle gets no proof.
#
# What `check` holds everyone to: every item has the one form; no to-do list, marker or file outside docs/TODO.md; and a branch that changes
# anything but documents has changed the list too: work begins as an item (`add`) and ends ticked (`done`). It cannot tell whether an item is
# complete or a proof is true: that is the reviewer's. scripts/test_todo.py puts each kind of fault in and expects it to be found.
import os
import re
import secrets
import subprocess
import sys

LIST = "docs/TODO.md"
KINDS = {
    "fix": "wrong today",
    "work": "agreed, being built or next",
    "check": "an agent or a script can find out",
    "hand": "needs a person: ears, a device, a DAW, a decision",
    "later": "waits for the event it names",
}
MOST_TICKED = 20
NOT_HERE = 77
PROOF = re.compile(r" Proof: `([^`]*)`")
ITEM = re.compile(r"- \[( |x)\] \*\*([0-9a-f]{4})\*\* (\w+): (\S.*)$")
BOX = re.compile(r"\s*(?:[-*+]|\d+[.)]) \[[ xX]\]")
HEADING = re.compile(r"#+ +(?:to[ -]?dos?|to (?:fix|check)|next steps|what is left|still to do|not done(?: yet)?|backlog|roadmap|future work|open (?:points|items|tasks))\W*$", re.I)
MARKER = re.compile(r"\b(?:TODO|FIXME|XXX|HACK)\b(?!\.md)")
NAME = re.compile(r"(?:to-?do|not[_-]done|backlog|roadmap|tasks|plan)s?\.(?:md|txt)$", re.I)
PICTURES = (".png", ".gif", ".svg", ".jpg", ".jpeg", ".webp", ".pdf")
SELF = ("scripts/todo.py", "scripts/test_todo.py")


class Bad(Exception):
    pass


def git(root, *args):
    r = subprocess.run(["git", "-C", root, *args], capture_output=True, text=True)
    return r.stdout if r.returncode == 0 else None


def files(root, *args):
    """The paths a git command lists, as they are: without -z it quotes a name that is not ASCII."""
    return [f for f in (git(root, *args, "-z") or "").split("\0") if f]


def areas(root):
    found = [n for top in ("plugins", "apps") for n in sorted(os.listdir(os.path.join(root, top)) if os.path.isdir(os.path.join(root, top)) else [])
             if os.path.isfile(os.path.join(root, top, n, "CMakeLists.txt"))]
    return found + ["suite", "repo"]


def read(root, path):
    with open(os.path.join(root, path), encoding="utf-8", errors="replace") as f:
        return f.read()


def write(root, lines):
    with open(os.path.join(root, LIST), "w", encoding="utf-8") as f:
        f.write("\n".join(lines).rstrip("\n") + "\n")


def items(text):
    """(line number, area, ticked, id, kind, what) of every well-formed item."""
    area = ""
    for n, line in enumerate(text.split("\n"), 1):
        if line.startswith("## "):
            area = line[3:].strip()
        elif m := ITEM.match(line):
            yield n, area, m[1] == "x", m[2], m[3], m[4]


def add(root, area, kind, what):
    what = " ".join(what.split())
    if area not in areas(root): raise Bad("no area '%s': one of %s" % (area, " ".join(areas(root))))
    if kind not in KINDS: raise Bad("no kind '%s': one of %s" % (kind, ", ".join("%s (%s)" % k for k in KINDS.items())))
    if len(what) < 15: raise Bad("say what is to be done, and how it is known to be done")
    text = read(root, LIST)
    known = list(items(text))
    if same := [i for _, a, ticked, i, _, w in known if a == area and w == what and not ticked]: raise Bad("that is item %s already" % same[0])
    # random, not the next number: two branches that each add one do not take the same
    new = next(i for i in iter(lambda: secrets.token_hex(2), "") if i not in {k[3] for k in known})
    lines = text.rstrip("\n").split("\n")
    head = "## " + area
    if head not in lines:
        order = areas(root)
        after = [n for n, l in enumerate(lines) if l.startswith("## ") and l[3:] in order and order.index(l[3:]) > order.index(area)]
        at = after[0] if after else len(lines)
        lines[at:at] = [head, ""] if after else ["", head]
    at = lines.index(head) + 1
    end = next((n for n in range(at, len(lines)) if lines[n].startswith("## ")), len(lines))
    while end > at and not lines[end - 1].strip(): end -= 1
    line = "- [ ] **%s** %s: %s" % (new, kind, what)
    lines[end:end] = ["", line] if end == at else [line]
    write(root, lines)
    return new


def done(root, item, proof):
    proof = " ".join(proof.split())
    if len(proof) < 8: raise Bad("say which check proved it: a test, a command, or who looked and at what")
    lines = read(root, LIST).split("\n")
    for n, _, ticked, i, kind, what in items("\n".join(lines)):
        if i != item: continue
        if ticked: raise Bad("item %s is ticked already" % item)
        lines[n - 1] = "- [x] **%s** %s: %s Done: %s" % (i, kind, what, proof)
        return write(root, lines)
    raise Bad("no item " + item)


def fault_of_proof(root, proof):
    """Why `proof` cannot be run, or nothing. The list is a document that anyone may propose a change to, so it names a check and never holds a command."""
    words = proof.split(" ")
    if not all(re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9=_-]*", w) for w in words): return "`%s` is not the name of a proof" % proof
    if len(words) > 1:
        if words[0] not in areas(root) or words[0] == "repo": return "no module '%s' to build" % words[0]
        # these fail when the module has no such check; build.sh's other words may only say so, or write a file
        return "" if all(re.fullmatch(r"check|(?:tests|ui)=.+", w) for w in words[1:]) else "a module's proof is `check`, `tests=<group>` or `ui=<group>`"
    return "" if os.path.isfile(os.path.join(root, "scripts/proofs", proof + ".py")) else "no scripts/proofs/%s.py" % proof


def set_proof(root, item, proof):
    proof = " ".join(proof.split())
    if why := fault_of_proof(root, proof): raise Bad(why)
    lines = read(root, LIST).split("\n")
    for n, _, ticked, i, kind, what in items("\n".join(lines)):
        if i != item: continue
        if ticked: raise Bad("item %s is ticked already" % item)
        lines[n - 1] = "- [ ] **%s** %s: %s Proof: `%s`" % (i, "check" if kind == "hand" else kind, PROOF.sub("", what), proof)
        return write(root, lines)
    raise Bad("no item " + item)


def prove(root, wanted):
    """Runs each proof once, however many items name it. 1 when one of them failed."""
    known = list(items(read(root, LIST)))
    ids = {k[3] for k in known if not k[2]}
    if unknown := [w for w in wanted if w not in areas(root) and w not in KINDS and w not in ids]: raise Bad("neither an area, a kind nor an open item: " + " ".join(unknown))
    named, of_area, of_kind = ([w for w in wanted if w in group] for group in (ids, areas(root), KINDS))
    if named and (of_area or of_kind): raise Bad("items by their ids, or an area and a kind, not both")
    chosen = [(i, m[1] if (m := PROOF.search(what)) else "") for _, area, ticked, i, kind, what in known if not ticked and (
        i in named or not wanted or (of_area or of_kind) and (not of_area or area in of_area) and (not of_kind or kind in of_kind))]
    if bare := [i for i, proof in chosen if not proof and i in named]: raise Bad("no proof is named for %s: a person ticks it (`done`)" % " ".join(bare))
    chosen = [c for c in chosen if c[1]]
    if faults := ["%s: %s" % (i, why) for i, proof in chosen if (why := fault_of_proof(root, proof))]: raise Bad("; ".join(faults))
    results, failed = {}, 0
    for i, proof in chosen:
        if proof not in results:
            print("%s: running `%s`" % (i, proof), flush=True)
            command = ["scripts/build.sh", "--fast"] + proof.split(" ") if " " in proof else [sys.executable, "-I", "scripts/proofs/%s.py" % proof]
            r = subprocess.run(command, cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
            results[proof] = r.returncode, [l for l in r.stdout.split("\n") if l.strip()]
        code, said = results[proof]
        last = said[-1].strip() if said else ""
        if code == 0:
            at = (git(root, "rev-parse", "--short", "HEAD") or "").strip()
            changed = " with uncommitted changes" if [f for f in files(root, "diff", "--name-only", "HEAD") + files(root, "ls-files", "--others", "--exclude-standard") if f != LIST] else ""
            done(root, i, "`%s` passes at %s%s (%s): %s" % (proof, at, changed, sys.platform, last))
            print("%s: proved and ticked: %s" % (i, last))
        elif code == NOT_HERE: print("%s: cannot be proved on this machine: %s" % (i, last))
        else:
            failed = 1
            print("%s: NOT true, `%s` ended with %d:\n  %s" % (i, proof, code, "\n  ".join(said[-15:])))
    left = sum(not k[2] and not PROOF.search(k[5]) for k in known)
    print("%d ran; %d open items have no proof and wait for a person or an agent (`scripts/todo.py list`)" % (len(results), left))
    return failed


def clear(root):
    text = read(root, LIST)
    ticked = {n for n, _, x, *_ in items(text) if x}
    lines = [l for n, l in enumerate(text.split("\n"), 1) if n not in ticked]
    kept = "\n".join(lines) + "\n"
    kept = re.sub(r"(?m)^## [^\n]+\n\s*(?=^## |\Z)", "", kept)   # an area with nothing left
    write(root, kept.split("\n"))
    return len(ticked)


def branch_faults(root, new_branch=False):
    """A branch that changes code, and not the list. Silent where there is no main to compare with (CI's shallow clone).
    `new_branch`: the command that is about to run leaves main for a new branch first (guard.py)."""
    base = next((b for b in ("refs/remotes/origin/main", "refs/heads/main") if git(root, "rev-parse", "-q", "--verify", b)), None)
    base = base and (git(root, "merge-base", "HEAD", base) or "").strip()
    if not base or not new_branch and (git(root, "branch", "--show-current") or "").strip() == "main": return []
    changed = files(root, "diff", "--name-only", base) + files(root, "ls-files", "--others", "--exclude-standard")
    code = [f for f in changed if not f.lower().endswith((".md",) + PICTURES)]
    if not code or LIST in changed: return []
    return ["%s:1: this branch changes %s%s, and no item says why: `scripts/todo.py add <area> <kind> \"...\"`, or `done <id> \"proof\"` for the item it closes"
            % (LIST, code[0], " and %d more" % (len(code) - 1) if len(code) > 1 else "")]


def check(root, new_branch=False):
    out = []
    if not os.path.isfile(os.path.join(root, LIST)): return [LIST + ":1: is missing: it is the one to-do list"]
    text = read(root, LIST)
    known, seen, ticked = areas(root), {}, 0
    good = {n: rest for n, *rest in items(text)}
    for n, line in enumerate(text.split("\n"), 1):
        at = "%s:%d: " % (LIST, n)
        if line.startswith("## ") and line[3:].strip() not in known: out.append(at + "no area '%s'" % line[3:].strip())
        if n in good:
            area, x, i, kind, what = good[n]
            ticked += x
            if not area: out.append(at + "item %s stands under no area" % i)
            if kind not in KINDS: out.append(at + "no kind '%s'" % kind)
            if i in seen: out.append(at + "id %s is line %d's too" % (i, seen[i]))
            if x and " Done: " not in what: out.append(at + "item %s is ticked without its proof (`scripts/todo.py done`)" % i)
            if not x and (m := PROOF.search(what)):
                if why := fault_of_proof(root, m[1]): out.append(at + "item %s: %s" % (i, why))
                if kind == "hand": out.append(at + "item %s has a proof, so it needs no person: `scripts/todo.py proof` makes it a check" % i)
            seen.setdefault(i, n)
        elif re.match(r"\s*(?:[-*+]|\d+[.)]) ", line): out.append(at + "not an item (add it with `scripts/todo.py add`)")
    if ticked > MOST_TICKED: out.append("%s:1: %d ticked items: `scripts/todo.py clear`" % (LIST, ticked))

    for f in files(root, "ls-files", "--cached", "--others", "--exclude-standard"):
        if f == LIST or f in SELF or f.startswith("third_party/") or not os.path.isfile(os.path.join(root, f)): continue
        if NAME.fullmatch(os.path.basename(f)): out.append(f + ":1: a to-do file of its own: its items belong in " + LIST)
        md = f.endswith(".md")
        if f.lower().endswith(PICTURES) or "\0" in (text := read(root, f)): continue
        for n, line in enumerate(text.split("\n"), 1):
            if md and (BOX.match(line) or HEADING.match(line)) or MARKER.search(line):
                out.append("%s:%d: a to-do outside %s (`scripts/todo.py add`): %s" % (f, n, LIST, line.strip()[:80]))
    return out + branch_faults(root, new_branch)


def show(root, wanted):
    known = areas(root)
    if unknown := [w for w in wanted if w not in known and w not in KINDS]: raise Bad("neither an area nor a kind: " + " ".join(unknown))
    of_area, of_kind = [w for w in wanted if w in known], [w for w in wanted if w in KINDS]
    for _, area, ticked, i, kind, what in items(read(root, LIST)):
        if not ticked and (not of_area or area in of_area) and (not of_kind or kind in of_kind): print("%s %s %s: %s" % (i, area, kind, what))


def main(args, root):
    verb, rest = (args[0], args[1:]) if args and args[0] in ("list", "add", "done", "proof", "prove", "clear", "check") else ("list", args)
    new_branch = verb == "check" and rest == ["--new-branch"]
    if new_branch: rest = []
    if {"add": 3, "done": 2, "proof": 2, "clear": 0, "check": 0}.get(verb, len(rest)) != len(rest) or "-h" in args or "--help" in args:
        raise Bad("usage: scripts/todo.py [list] [area|kind] ... | add <area> <kind> \"text\" | done <id> \"proof\" | proof <id> \"<proof>\" | prove [id|area|kind] ... | clear | check")
    if verb == "check":
        found = check(root, new_branch)
        print("\n".join(found), end="\n" if found else "")
        return 1 if found else 0
    if verb == "add": print(add(root, *rest))
    elif verb == "done": done(root, *rest)
    elif verb == "proof": set_proof(root, *rest)
    elif verb == "prove": return prove(root, rest)
    elif verb == "clear": print("removed %d ticked" % clear(root))
    else: show(root, rest)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:], os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
    except (Bad, OSError) as e:
        print("todo.py: %s" % e, file=sys.stderr)
        sys.exit(2)
