#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# The one to-do list, docs/TODO.md: adds, works, proves and lists its items, keeps an agent at them, and finds to-dos written anywhere else.
#
#   scripts/todo.py [list] [area|kind] ...    the open items, narrowed by module, kind or both
#   scripts/todo.py add <area> <kind> "what is to be done, and how it is known to be done"     prints the new item's id
#   scripts/todo.py start <id> ["<proof>"]    this branch works on it now, one item at a time; a ticked one is opened again
#   scripts/todo.py start <area> <kind> "what" "<proof>"      add, proof and start in one
#   scripts/todo.py note <id> "where it stands, and the next step"    replaces the note before; what a later session is told
#   scripts/todo.py park <id> "what it waits for"             sets it aside until `start`; a proof that failed twice does it too, until `again`
#   scripts/todo.py again <id> "what the user decided"        starts one whose proof failed twice; only on the user's word
#   scripts/todo.py now                       what this branch works on and where it stands (told to each session as it begins: hooks/start.sh)
#   scripts/todo.py next [area|kind] ...      the item to do next: the one in hand, else the first an agent can do
#   scripts/todo.py run [id|area|kind] ... | run off          an agent's turn does not end while `next` has an item of these (hooks/finish.sh)
#   scripts/todo.py done <id> "who saw it, and what"          ticks one that only a person can; a `fix` or `work` is ticked by `prove`
#   scripts/todo.py proof <id> "<proof>"      names what proves it, for `prove`; a `hand` item becomes a `check`
#   scripts/todo.py prove [id|area|kind] ...  runs the proofs of the open items that name one, and ticks each that passes
#   scripts/todo.py clear                     removes the ticked items (git keeps them)
#   scripts/todo.py check                     one `path:line: what is wrong` a line, nothing when all is well (run by `scripts/facts.sh repo`)
#
# An area is a plugin or app by its folder's name, `suite` (shared/, or several modules) or `repo`. The kinds are KINDS below.
#
# A proof is a module with `check`, `tests=<group>` or `ui=<group>`, run by `scripts/build.sh --fast` ("olympus ui=42", "suite check"), `repo
# check` (the facts, the documents and the tests of the scripts and hooks: REPO_CHECK), or the
# name of a script in scripts/proofs/ ("olympus-ducking"). A script ends with 0 when it proved the whole item, with NOT_HERE when this machine
# lacks what it needs, and with anything else when the item is not true; its last line says what it saw. Only a pass ticks. An item that only
# ears, a device or a DAW can settle gets no proof.
#
# What `check` holds everyone to: every item has the one form; no to-do list, marker or file outside docs/TODO.md; and a branch that changes
# anything but documents has changed the list too: work begins as an item (`start`) and ends ticked (`prove`). It cannot tell whether an item is
# complete or a proof is true: that is the reviewer's. The list is a file of its branch, so what the other local branches have done to it and not
# yet landed is read from them (`elsewhere`): an item ticked, set aside or in hand there is not given out again here. scripts/test_todo.py puts each kind of fault in and expects it to be found.
import hashlib
import json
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
NOTHING = 3   # `doing`, with nothing in hand: not 1, which is also how python ends when this file is broken (guard.py)
PROOF = re.compile(r" Proof: `([^`]*)`")
MOST_ASKS = 8        # times a run is kept going with no commit, tick or item set aside in between
MOST_FAILURES = 2   # then the user is asked (CLAUDE.md, at most 2 rounds)
FAILED = re.compile(r" Failed: (\d+)")
STATE = re.compile(r" (?:Doing: `([^`]*)`(?: (.*))?|Waits: (.*))$")   # last on the line of an open item, one or the other
MARKS = re.compile(r" (?:Proof: `|Failed: \d|Doing: `|Waits: |Done: )")   # what the line of an item says after its text, so no text may
WORKED = ("fix", "work", "check")   # what an agent can do, in the order `next` gives it
REPO_CHECK = (["scripts/facts.sh", "repo"], ["scripts/facts.sh", "suite"], ["scripts/hooks/test.sh"], [sys.executable, "-I", "scripts/test_todo.py"], [sys.executable, "-I", "scripts/test_claims.py"],
              [sys.executable, "-I", "scripts/test_private.py"])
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
    if m := MARKS.search(what): raise Bad("the list itself writes '%s' on the line of an item: word it otherwise" % m[0].strip())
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


class Item:
    """One item of the list, taken apart; `line` puts it together again."""
    def __init__(self, n, area, ticked, i, kind, what):
        self.n, self.area, self.ticked, self.id, self.kind = n, area, ticked, i, kind
        what, _, self.seen = what.partition(" Done: ") if ticked else (what, "", "")
        state = None if ticked else STATE.search(what)
        self.branch, self.note, self.waits = state.groups() if state else (None, None, None)
        what = what[:state.start()] if state else what
        self.failed = int(m[1]) if (m := FAILED.search(what)) else 0
        self.proof = m[1] if (m := PROOF.search(what)) else ""
        self.what = FAILED.sub("", PROOF.sub("", what))

    def line(self):
        return "- [ ] **%s** %s: %s%s%s%s" % (self.id, self.kind, self.what, " Proof: `%s`" % self.proof if self.proof else "", " Failed: %d" % self.failed if self.failed else "",
            " Doing: `%s`%s" % (self.branch, " " + self.note if self.note else "") if self.branch else " Waits: " + self.waits if self.waits else "")


def every(root):
    return [Item(*i) for i in items(read(root, LIST))]


def find(root, item):
    return next((i for i in every(root) if i.id == item), None) or stop("no item " + item)


def stop(why):
    raise Bad(why)


def save(root, item):
    lines = read(root, LIST).split("\n")
    lines[item.n - 1] = item.line()
    write(root, lines)


def branch_of(root):
    return (git(root, "branch", "--show-current") or "").strip()


def doing(root):
    """The item this branch works on."""
    branch = branch_of(root)
    return next((i for i in every(root) if branch and i.branch == branch), None)


def hands_free(root, item=""):
    """The branch, when it may take `item` up."""
    branch = branch_of(root)
    if branch in ("", "main"): raise Bad("work on a branch of its own: `git switch -c <topic>`")
    if (other := doing(root)) and other.id != item: raise Bad("this branch works on %s: `prove` it, or `park` it with the reason, first" % other.id)
    return branch


def start(root, item, proof=""):
    branch, i = hands_free(root, item), find(root, item)
    if i.branch and i.branch != branch and lives(root, i.branch): raise Bad("the branch %s works on it: go on there. If it has landed already (squashed, say), `park` the item and start it again" % i.branch)
    if not i.ticked and not i.waits and i.branch != branch and item in (other := elsewhere(root)): raise Bad("%s: go on there, or land that branch first" % other[item])
    if i.failed >= MOST_FAILURES: raise Bad("its proof failed %d times, so the user decides: ask, then `again %s \"what they decided\"`" % (i.failed, item))
    if i.kind not in WORKED: raise Bad("a `%s` item (%s) is not an agent's: a proof makes a `hand` item a check (`proof`)" % (i.kind, KINDS.get(i.kind)))
    if proof: i.proof = " ".join(proof.split())
    if not i.proof and i.kind != "check": raise Bad("name what will prove it: `start %s \"<module> tests=<group>\"` (`repo check` for scripts and documents)" % item)
    if i.proof and (why := fault_of_proof(root, i.proof)): raise Bad(why)
    i.branch = branch   # the note of a branch that is gone or has landed stays: it says where the item stands
    i.waits = None
    save(root, i)


def note(root, item, text):
    i, text = find(root, item), " ".join(text.split())
    if i.branch != branch_of(root) or not i.branch: raise Bad("this branch does not work on %s: `start` it" % item)
    if len(text) < 15: raise Bad("say where it stands, and the next step")
    i.note = text
    save(root, i)


def park(root, item, why):
    i, why = find(root, item), " ".join(why.split())
    if i.ticked: raise Bad("item %s is ticked already" % item)
    if len(why) < 8: raise Bad("say what it waits for: a decision, a device, another item")
    if i.note: why += " (it stood at: %s)" % i.note
    i.branch, i.note, i.waits = None, None, why
    save(root, i)


def again(root, item, decided):
    """The user's word on an item that waits for it: the failures count from nothing."""
    i, decided = find(root, item), " ".join(decided.split())
    if i.failed < MOST_FAILURES or i.ticked: raise Bad("item %s does not wait for its proof: `start` it" % item)
    if len(decided) < 8: raise Bad("say what the user decided")
    hands_free(root, item)
    i.failed = 0
    save(root, i)
    start(root, item)
    note(root, item, "the user decided: " + decided)


def ahead(root, ref):
    """Whether `ref` has a change that is not here yet; one that was landed by a rebase has none."""
    return "+ " in (git(root, "cherry", "HEAD", ref) or "")


def lives(root, branch):
    return any(git(root, "rev-parse", "-q", "--verify", ref + branch) and ahead(root, ref + branch) for ref in ("refs/heads/", "refs/remotes/origin/"))


def elsewhere(root):
    """What the other local branches did to items and have not landed: the id, and what in words."""
    out, here = {}, branch_of(root)
    for branch in (git(root, "for-each-ref", "--no-merged", "HEAD", "--format=%(refname:lstrip=2)", "refs/heads") or "").split():
        if branch == here: continue
        gone, now_there = set(), {}
        for line in (git(root, "diff", "--no-ext-diff", "--no-color", "-U0", "HEAD...refs/heads/" + branch, "--", LIST) or "").split("\n"):
            if not (m := ITEM.match(line[1:])): continue
            if line[0] == "-": gone.add(m[2])
            else: now_there[m[2]] = Item(0, "", m[1] == "x", m[2], m[3], m[4])
        did = {i: "finished on " + branch for i in gone - set(now_there)}   # ticked, and cleared since
        for i in now_there.values():
            if i.ticked: did[i.id] = "finished on " + branch
            elif i.waits: did[i.id] = "set aside on %s (%s)" % (branch, i.waits)
            elif i.branch == branch: did[i.id] = "in hand on " + branch
        if did and ahead(root, "refs/heads/" + branch): out.update(did)
    return out


def following(root, wanted=(), strict=True):
    """The item in hand, or the first an agent can do: a `fix`, then `work`, then a `check`. Not one that waits, nor another branch's.
    Not `strict`: an id this branch's list does not have is passed over (a run goes from branch to branch)."""
    here, ids = branch_of(root), {i.id for i in every(root)}
    if strict and (unknown := [w for w in wanted if w not in areas(root) and w not in KINDS and w not in ids]): raise Bad("neither an area, a kind nor an item: " + " ".join(unknown))
    of_area, of_kind = ([w for w in wanted if w in group] for group in (areas(root), KINDS))
    named = [w for w in wanted if w not in of_area and w not in of_kind]
    chosen = [i for i in every(root) if not i.ticked and not i.waits and i.kind in WORKED and (
        i.id in named or not wanted or (of_area or of_kind) and (not of_area or i.area in of_area) and (not of_kind or i.kind in of_kind))]
    in_hand = [i for i in chosen if i.branch and i.branch == here]
    taken = {} if in_hand else elsewhere(root)
    free = sorted((i for i in chosen if i not in in_hand and i.id not in taken and (not i.branch or not lives(root, i.branch))), key=lambda i: WORKED.index(i.kind))
    return (in_hand + free or [None])[0]


def described(i):
    return "%s %s %s: %s%s%s" % (i.id, i.area, i.kind, i.what, "\n  proof: " + i.proof if i.proof else "\n  it has no proof yet: name one as you start it", "\n  it stands at: " + i.note if i.note else "")


# A run is this clone's and one session's, not the project's, so it is kept beside git's own files; what it works through is the list's.
def run_file(root):
    return os.path.join(root, (git(root, "rev-parse", "--git-dir") or ".git").strip(), "todo-run.json")


def run_state(root):
    try:
        with open(run_file(root), encoding="utf-8") as f: state = json.load(f)
        return state if isinstance(state, dict) and isinstance(state.get("scope"), list) else None
    except (OSError, ValueError):
        return None


def session_of():
    """This session's id: the agent's shell has it, and start.sh hands it on. None where it is not told: the first to stop has the run then."""
    return os.environ.get("CLAUDE_CODE_SESSION_ID") or None


def set_run(root, state):
    if state is None:
        if os.path.exists(run_file(root)): os.remove(run_file(root))
        return
    with open(run_file(root), "w", encoding="utf-8") as f: json.dump(state, f)


def dirty(root):
    return [f for f in files(root, "diff", "--name-only", "HEAD") + files(root, "ls-files", "--others", "--exclude-standard") if f != LIST]


def changed_at(root, path):
    try: return os.stat(os.path.join(root, path)).st_mtime_ns
    except OSError: return 0   # deleted


def standing(root):
    """What changes when the work moves: a step (the commit, an item ticked, taken or set aside), then the notes, failed proofs and changed files too."""
    step = [git(root, "rev-parse", "HEAD") or ""] + ["%s %s %s %s" % (i.id, i.ticked, i.branch, i.waits) for i in every(root)]
    files_too = step + ["%s %s" % (i.failed, i.note) for i in every(root)] + ["%s %d" % (f, changed_at(root, f)) for f in sorted(dirty(root))]
    return [hashlib.sha256("\0".join(seen).encode()).hexdigest() for seen in (step, files_too)]


def gate(root, call):
    """What the Stop hook tells an agent that ends its turn too soon; nothing lets it. `call` is the hook's input."""
    if call.get("background_tasks") or call.get("session_crons"): return ""   # it only waits: they wake it
    state, session = run_state(root), call.get("session_id") or session_of()
    if state and state.get("session") in (None, session):
        i = following(root, state["scope"], strict=False)
        step, now = standing(root)
        asked = state.get("asked", 0) + 1 if state.get("step") == step else 1
        if i is None or state.get("seen") == now or asked > MOST_ASKS:   # finished, or nothing moved since it was told, or it goes round in circles
            set_run(root, None)
            return ""
        set_run(root, {**state, "session": session, "seen": now, "step": step, "asked": asked})
        return ("The run goes on (`scripts/todo.py run off` ends it when the user asks). Next:\n%s\n%s\nWhat needs the user is set aside with `scripts/todo.py park %s \"what it waits for\"`, and the run takes the next one."
                % (described(i), "Go on with it." if i.branch else "`scripts/todo.py start %s`, on a branch of its topic." % i.id, i.id))
    i = None if call.get("stop_hook_active") else doing(root)
    if i and any(changed_at(root, f) > changed_at(root, LIST) for f in dirty(root)):
        return ("Files changed since the list last said where %s stands. Before you end: `scripts/todo.py prove %s` if it is finished, else `scripts/todo.py note %s \"where it stands, and the next step\"`." % (i.id, i.id, i.id))
    return ""


def now(root):
    out, i, state = [], doing(root), run_state(root)
    if i: out.append("In hand on this branch, from docs/TODO.md: " + described(i))
    if state:
        scope, mine = " ".join(state["scope"]), state.get("session") in (None, session_of())
        out.append("A run is on (%s): work through the items `scripts/todo.py next` gives until there is none; skill `work-the-list`." % (scope or "the whole list") if mine else
                   "Another session's run is on (%s): leave it alone, unless the user wants it gone on with here: `%s` takes it over." % (scope or "the whole list", ("scripts/todo.py run " + scope).strip()))
    others = {o.id: "in hand on " + o.branch for o in every(root) if o.branch and (not i or o.id != i.id) and lives(root, o.branch)}
    if others := {**others, **{k: v for k, v in elsewhere(root).items() if not i or k != i.id}}: out.append("On branches that have not landed: " + "; ".join("%s %s" % o for o in others.items()))
    return "\n".join(out)


def done(root, item, proof):
    proof = " ".join(proof.split())
    if len(proof) < 8: raise Bad("say which check proved it: a test, a command, or who looked and at what")
    lines = read(root, LIST).split("\n")
    for n, _, ticked, i, kind, what in items("\n".join(lines)):
        if i != item: continue
        if ticked: raise Bad("item %s is ticked already" % item)
        it = Item(n, "", False, i, kind, what)
        it.branch = it.waits = None
        it.failed = 0
        lines[n - 1] = it.line().replace("- [ ]", "- [x]", 1) + " Done: " + proof
        return write(root, lines)
    raise Bad("no item " + item)


def vouch(root, item, proof):
    """`done` from the command line: a word is enough only where nothing can be run."""
    i = find(root, item)
    if not i.ticked and i.proof: raise Bad("its proof is `%s`: `scripts/todo.py prove %s` ticks it" % (i.proof, item))
    if not i.ticked and i.kind in ("fix", "work"): raise Bad("a `%s` is ticked by a proof that ran: `scripts/todo.py proof %s \"<proof>\"`, then `prove %s`" % (i.kind, item, item))
    done(root, item, proof)


def fault_of_proof(root, proof):
    """Why `proof` cannot be run, or nothing. The list is a document that anyone may propose a change to, so it names a check and never holds a command."""
    words = proof.split(" ")
    if not all(re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9=_-]*", w) for w in words): return "`%s` is not the name of a proof" % proof
    if proof == "repo check": return ""
    if len(words) > 1:
        if words[0] not in areas(root) or words[0] == "repo": return "no module '%s' to build" % words[0]
        # these fail when the module has no such check; build.sh's other words may only say so, or write a file
        return "" if all(re.fullmatch(r"check|(?:tests|ui)=.+", w) for w in words[1:]) else "a module's proof is `check`, `tests=<group>` or `ui=<group>`"
    return "" if os.path.isfile(os.path.join(root, "scripts/proofs", proof + ".py")) else "no scripts/proofs/%s.py" % proof


def set_proof(root, item, proof):
    proof = " ".join(proof.split())
    if why := fault_of_proof(root, proof): raise Bad(why)
    i = find(root, item)
    if i.ticked: raise Bad("item %s is ticked already" % item)
    i.kind, i.proof, i.failed = "check" if i.kind == "hand" else i.kind, proof, i.failed   # another proof is no new try
    save(root, i)


def failed(root, item, proof):
    """Counts a proof that ran and failed; at the most, the item waits for the user."""
    i = find(root, item)
    i.failed += 1
    save(root, i)
    if i.failed >= MOST_FAILURES: park(root, item, "`%s` failed %d times: the user decides how to go on" % (proof, i.failed))
    return i.failed


def run_proof(root, proof):
    """Its exit code and what it said."""
    commands = list(REPO_CHECK) if proof == "repo check" else [["scripts/build.sh", "--fast"] + proof.split(" ") if " " in proof else [sys.executable, "-I", "scripts/proofs/%s.py" % proof]]
    said = []
    for command in commands:
        r = subprocess.run(command, cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
        lines = [l for l in r.stdout.split("\n") if l.strip()]
        bad = [l for l in lines if l.startswith("FAIL")]   # facts.sh prints them and ends with 0
        if len(commands) == 1: return r.returncode, lines
        if r.returncode or bad: return r.returncode or 1, bad or lines
        said.append(command[-1] if command[-1].endswith((".py", ".sh")) else " ".join(command))
    return 0, ["no FAIL in " + ", ".join(said)]


def prove(root, wanted):
    """Runs each proof once, however many items name it. 1 when one of them failed."""
    known = list(items(read(root, LIST)))
    ids = {k[3] for k in known if not k[2]}
    if unknown := [w for w in wanted if w not in areas(root) and w not in KINDS and w not in ids]: raise Bad("neither an area, a kind nor an open item: " + " ".join(unknown))
    named, of_area, of_kind = ([w for w in wanted if w in group] for group in (ids, areas(root), KINDS))
    if named and (of_area or of_kind): raise Bad("items by their ids, or an area and a kind, not both")
    apart, here = {i.id: i for i in every(root)}, branch_of(root)
    waiting = {i.id for i in apart.values() if i.waits}
    chosen = [(i, apart[i].proof) for _, area, ticked, i, kind, _ in known if not ticked and (i in named or i not in waiting) and (
        i in named or not wanted or (of_area or of_kind) and (not of_area or area in of_area) and (not of_kind or kind in of_kind))]
    if bare := [i for i, proof in chosen if not proof and i in named]: raise Bad("no proof is named for %s: a person ticks it (`done`)" % " ".join(bare))
    chosen = [c for c in chosen if c[1]]
    if faults := ["%s: %s" % (i, why) for i, proof in chosen if (why := fault_of_proof(root, proof))]: raise Bad("; ".join(faults))
    results, wrong = {}, 0
    for i, proof in chosen:
        if proof not in results:
            print("%s: running `%s`" % (i, proof), flush=True)
            results[proof] = run_proof(root, proof)
        code, said = results[proof]
        last = said[-1].strip() if said else ""
        if code == 0:
            at = (git(root, "rev-parse", "--short", "HEAD") or "").strip()
            changed = " with uncommitted changes" if [f for f in files(root, "diff", "--name-only", "HEAD") + files(root, "ls-files", "--others", "--exclude-standard") if f != LIST] else ""
            done(root, i, "`%s` passes at %s%s (%s): %s" % (proof, at, changed, sys.platform, last))
            print("%s: proved and ticked: %s" % (i, last))
        elif code == NOT_HERE: print("%s: cannot be proved on this machine: %s" % (i, last))
        else:
            wrong = 1
            print("%s: NOT true, `%s` ended with %d:\n  %s" % (i, proof, code, "\n  ".join(said[-15:])))
            if i not in named and apart[i].branch != here: continue   # nobody was trying to finish it
            times = failed(root, i, proof)
            print("%s: failed %d of %d times%s" % (i, times, MOST_FAILURES, ": it waits for the user now, ask" if times >= MOST_FAILURES else ""))
    left = sum(not i.ticked and not i.proof for i in apart.values())
    print("%d ran; %d open items have no proof and wait for a person or an agent (`scripts/todo.py list`)" % (len(results), left))
    return wrong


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
    return ["%s:1: this branch changes %s%s, and no item says why: `scripts/todo.py start <area> <kind> \"what\" \"<proof>\"`, or `start <id>` for the item it is for"
            % (LIST, code[0], " and %d more" % (len(code) - 1) if len(code) > 1 else "")]


def check(root, new_branch=False):
    out = []
    if not os.path.isfile(os.path.join(root, LIST)): return [LIST + ":1: is missing: it is the one to-do list"]
    text = read(root, LIST)
    known, seen, ticked, doers = areas(root), {}, 0, {}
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
            it = Item(n, *good[n])
            if not x and it.branch and it.branch in doers: out.append(at + "the branch %s works on item %s already" % (it.branch, doers[it.branch]))
            if it.branch: doers[it.branch] = i
            if x and " Done: " not in what: out.append(at + "item %s is ticked without its proof (`scripts/todo.py done`)" % i)
            elif x and (it.proof or kind in ("fix", "work")) and not (it.proof and it.seen.startswith("`%s` passes at " % it.proof)):
                out.append(at + "item %s is ticked by hand: `scripts/todo.py start %s`, then `prove %s`" % (i, i, i))
            if not x and it.proof:
                if why := fault_of_proof(root, it.proof): out.append(at + "item %s: %s" % (i, why))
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
    verb, rest = (args[0], args[1:]) if args and args[0] in ("list", "add", "start", "note", "park", "again", "now", "next", "run", "doing", "gate", "done", "proof", "prove", "clear", "check") else ("list", args)
    new_branch = verb == "check" and rest == ["--new-branch"]
    if new_branch: rest = []
    counts = {"add": (3,), "start": (1, 2, 4), "note": (2,), "park": (2,), "again": (2,), "now": (0,), "doing": (0,), "gate": (0,), "done": (2,), "proof": (2,), "clear": (0,), "check": (0,)}
    if len(rest) not in counts.get(verb, (len(rest),)) or "-h" in args or "--help" in args:
        raise Bad("usage: scripts/todo.py [list] [area|kind] ... | add <area> <kind> \"text\" | start <id> [\"<proof>\"] | start <area> <kind> \"text\" \"<proof>\" | note <id> \"where it stands\" | park <id> \"why\" | again <id> \"what the user decided\" | now | next [area|kind] ... | run [id|area|kind] ... | run off | done <id> \"who saw it\" | proof <id> \"<proof>\" | prove [id|area|kind] ... | clear | check")
    if verb == "check":
        found = check(root, new_branch)
        print("\n".join(found), end="\n" if found else "")
        return 1 if found else 0
    if verb == "add": print(add(root, *rest))
    elif verb == "start":
        if len(rest) == 4:
            hands_free(root)   # all is refused before anything is added
            if why := fault_of_proof(root, " ".join(rest[3].split())): raise Bad(why)
            if rest[1] not in WORKED: raise Bad("a `%s` item is not an agent's to start: one of %s" % (rest[1], " ".join(WORKED)))
            rest = [add(root, *rest[:3]), rest[3]]
        start(root, *rest)
        print(described(find(root, rest[0])))
    elif verb == "note": note(root, *rest)
    elif verb == "park": park(root, *rest)
    elif verb == "again": again(root, *rest)
    elif verb == "now": print(now(root), end="\n" if now(root) else "")
    elif verb == "next":
        if (i := following(root, rest)) is None: return 1
        print(described(i))
    elif verb == "run":
        if rest == ["off"]: set_run(root, None)
        elif (i := following(root, rest)) is None: raise Bad("no item of these is an agent's to do now (`list` shows what waits)")
        else:
            set_run(root, {"scope": rest, "session": session_of(), "seen": None})
            print(described(i))
    elif verb == "doing": return 0 if doing(root) else NOTHING
    elif verb == "gate":
        if why := gate(root, json.loads(sys.stdin.read() or "{}")): print(why)
    elif verb == "done": vouch(root, *rest)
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
