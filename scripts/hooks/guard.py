#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# PreToolUse hook (.claude/settings.json): refuses the few actions CLAUDE.md never allows, with what to do instead. It is a seat belt, not a
# wall: a command it cannot parse passes, and the branch protection on GitHub is what holds. Exit 2 blocks; its stderr goes to the agent.
import json, os, re, subprocess, sys


def stop(why):
    print(why, file=sys.stderr)
    sys.exit(2)


def is_branch(root, name, here_only=False):
    refs = ["refs/heads/" + name] + ["refs/remotes/origin/" + name] * (not here_only)
    return any(subprocess.run(["git", "-C", root, "show-ref", "--verify", "-q", r]).returncode == 0 for r in refs)


def main():
    call = json.load(sys.stdin)
    root = os.path.realpath(os.environ.get("CLAUDE_PROJECT_DIR") or call.get("cwd") or ".")
    tool, args = call.get("tool_name", ""), call.get("tool_input") or {}
    branch = subprocess.run(["git", "-C", root, "branch", "--show-current"], capture_output=True, text=True).stdout.strip()

    if tool == "Bash":
        # what a quoted message or a here-document says is not a command
        text = re.sub(r"<<-?\s*(['\"]?)(\w+)\1.*?^\s*\2\s*$", "", args.get("command", ""), flags=re.S | re.M)
        text = re.sub(r"\\\n", " ", text)  # a continued line is one command
        text = re.sub(r"""(['"])([\w./:@+=$?&{}-]+)\1""", r"\2", text)  # one quoted word is an argument like any other
        text = re.sub(r"\{(\w+)\}", r"\1", text)  # gh's {owner}/{repo}
        text = re.sub(r"'[^']*'|\"(?:\\.|[^\"\\])*\"", "''", text)
        text = re.sub(r"(^|\s)#.*", r"\1", text)
        text = re.sub(r"\d*[<>]+&?\s*[^\s;|&]*", " ", text)  # redirections are not arguments
        here = os.path.realpath(call.get("cwd") or root)
        made = False  # the command itself makes the branch it commits on
        # A switch can fail. `held`: the branches it leaves the rest of the command on then; they count (`maybe`) once something runs in
        # spite of the failure. `last`: the switch is the last command so far, whose failure `set -e` ends the command at.
        held, maybe, last, errexit = set(), set(), False, False
        unless = set()   # `held` while a `then` runs, which only runs when the switch worked
        pieces = re.split(r"(&&|\|\||[;|&\n(){}])", text)
        after = ""
        for at in range(0, len(pieces), 2):
            part, sign = pieces[at], pieces[at - 1] if at else ""
            if sign not in ("", "(", ")", "{", "}"): after = sign
            if not part.strip(): continue   # `|| {`, `; }`: the sign before a bracket is the one that counts
            word = re.match(r"\s*(then|else|elif|fi)\b", part)
            if word and word[1] == "then":
                unless, held = unless | held, set()
            elif word:
                if word[1] != "fi": maybe |= unless
                held, unless = held | unless, set()
            elif after == "||" and held:
                block = "".join(pieces[at:]).split("}")[0] if sign == "{" else part
                if re.search(r"(^|[;\n])\s*(exit|return)\b", block): held = set()
                elif not re.match(r"\s*git\s+(switch|checkout)\b", part): maybe, held = maybe | held, set()
            elif after in (";", "\n", "|", "&") and held:
                if not (errexit and last and after in ";\n"): maybe |= held
                held = set()
            after, last = "", False
            if flags := re.match(r"\s*set\s+(?:\S+\s+)*?([-+])(?:[a-df-zA-Z]*e|o\s+errexit)", part): errexit = flags.group(1) == "-"
            moved = re.match(r"\s*cd\s+(\S+)", part)
            if moved:
                here = os.path.realpath(os.path.join(here, os.path.expanduser(moved.group(1))))
            gh = re.match(r"\s*(?:(?:if|then|do|else|while|until|time|!|\w+=\S*)\s+)*(?:\S*/)?gh\s+(?:(pr)\s+(?:-R\s*\S+\s+|--repo[\s=]\S+\s+)?merge|api)\b(.*)", part)
            if gh:
                rest = gh.group(2)
                if gh.group(1):
                    direct = not re.search(r"\s(--disable-auto|--help|-h)\b", rest)
                else:
                    verb = re.search(r"\s(?:-X|--method)[\s=]*([A-Za-z]+)", rest)
                    fields = r"\s(?:-[fF]|--field|--raw-field|--input)[\s=]*\S+"
                    writes = verb.group(1).upper() != "GET" if verb else re.search(fields, rest)
                    path = re.sub(fields, " ", rest)
                    direct = writes and re.search(r"/(pulls/[^/\s]+/merge|merges|git/refs/heads/main)(\s|$)", path)
                    direct = direct or writes and not (verb and verb.group(1).upper() == "DELETE") and re.search(r"/ccr/auto_merge(\s|$)", path)
                    direct = direct or re.search(r"\sgraphql\b", path) and re.search(r"mergePullRequest|enablePullRequestAutoMerge", args.get("command", ""))
                if direct:
                    stop("Never merge directly: an admin's token would land it past the checks. Use `scripts/merge.sh <number> [method]`; a merge before CI is the user's own click on GitHub.")
            git = re.match(r"\s*(?:(?:if|then|do|else|while|until|time|env|command|!|\w+=\S*)\s+)*(?:\S*/)?git\s+((?:-[cC]\s+\S+\s+|--[\w=./-]+\s+)*)([a-z][a-z-]*)(.*)", part)
            if not git:
                continue
            where = re.search(r"-C\s+(\S+)", git.group(1))
            folder = os.path.realpath(os.path.join(here, where.group(1))) if where else here
            if folder != root and not folder.startswith(root + os.sep):
                continue  # another repository
            verb, rest = git.group(2), git.group(3).split()
            if verb in ("switch", "checkout") and "--" not in rest:
                to = next((a for a in rest if not a.startswith("-")), None)
                new = any(a in ("-c", "-C", "-b", "-B", "--create", "--orphan") for a in rest)
                # -c and -b refuse a branch that exists (-C and -B reset it)
                fails = to and any(a in ("-c", "-b", "--create") for a in rest) and is_branch(root, to, True)
                if to and not fails and (new or is_branch(root, to)):
                    held, maybe, last = held | maybe | {branch}, set(), True
                    branch, made = to, made or new
            if verb == "worktree" and "add" in rest:
                stop("No git worktrees in this repository (CLAUDE.md, Branches): use a plain `git switch -c <topic>`.")
            named = [a for a in rest if not a.startswith("-")][1:]   # what a push names after the remote
            here_too = verb == "commit" or verb == "push" and (not named or {"HEAD", "@"} & set(named))   # it acts on the current branch
            if here_too and branch != "main" and "main" in maybe:
                stop("The switch to %s may fail, and this %s then runs on main: join them with `&&`, or start with `set -e`." % (branch, verb))
            if verb == "commit" and branch == "main":
                stop("Never commit on main (CLAUDE.md, Branches): `git switch -c <topic>` first, the changes come along.")
            if verb == "commit" and os.path.isfile(os.path.join(root, "scripts/todo.py")):
                todo = subprocess.run([sys.executable, "-I", os.path.join(root, "scripts/todo.py"), "check"] + ["--new-branch"] * made, capture_output=True, text=True)
                if todo.returncode == 1 and todo.stdout:   # with nothing said, the script itself is broken
                    stop("The to-do list is not in order (CLAUDE.md, One to-do list):\n" + todo.stdout)
            if verb == "push":
                if any(re.fullmatch(r"\+?(.*:)?(refs/heads/)?main", n) for n in named) or (branch == "main" and here_too):
                    stop("Never push to main (CLAUDE.md, Branches): push a branch; main changes only through a merged pull request.")
        return

    path = os.path.realpath(os.path.join(root, args.get("file_path") or args.get("notebook_path") or ""))
    if not path.startswith(root + os.sep):
        return
    rel = os.path.relpath(path, root)
    if rel.startswith(".agents/plugins/pantheon/agents/") or re.match(r"\.claude/agents/(module|repo|suite)-", rel):
        stop(rel + " is generated: edit scripts/agents/ (or, for a worker's mirror, .claude/agents/), then run scripts/agents.sh gen.")
    if branch == "main" and subprocess.run(["git", "-C", root, "check-ignore", "-q", rel]).returncode != 0:
        stop("Never edit on main (CLAUDE.md, Branches): `git switch -c <topic>` from an up-to-date main first.")
    # code is changed for an item of the list; documents and pictures need none, as in todo.py's rule for a branch (no branch: a rebase runs)
    todo = os.path.join(root, "scripts/todo.py")
    if branch not in ("", "main") and not re.search(r"\.(md|png|gif|svg|jpe?g|webp|pdf)$", rel, re.I) and os.path.isfile(todo):
        if subprocess.run([sys.executable, "-I", todo, "doing"], capture_output=True).returncode == 3 and subprocess.run(["git", "-C", root, "check-ignore", "-q", rel]).returncode != 0:
            stop("No item of docs/TODO.md is in hand on this branch (CLAUDE.md, One to-do list). A sub-agent reports this to the session that started it. Else:\n"
                 "  scripts/todo.py start <id> [\"<proof>\"]                      an item of the list, a ticked one too\n"
                 "  scripts/todo.py start <area> <kind> \"what\" \"<proof>\"       a new one; the proof is what will show it done")


try:
    main()
except (ValueError, OSError, AttributeError, TypeError):
    pass  # not the input this expects: let the call through
