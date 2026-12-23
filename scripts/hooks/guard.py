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


def is_branch(root, name):
    refs = ["refs/heads/" + name, "refs/remotes/origin/" + name]
    return any(subprocess.run(["git", "-C", root, "show-ref", "--verify", "-q", r]).returncode == 0 for r in refs)


def main():
    call = json.load(sys.stdin)
    root = os.path.realpath(os.environ.get("CLAUDE_PROJECT_DIR") or call.get("cwd") or ".")
    tool, args = call.get("tool_name", ""), call.get("tool_input") or {}
    branch = subprocess.run(["git", "-C", root, "branch", "--show-current"], capture_output=True, text=True).stdout.strip()

    if tool == "Bash":
        # what a quoted message or a here-document says is not a command
        text = re.sub(r"<<-?\s*(['\"]?)(\w+)\1.*?^\s*\2\s*$", "", args.get("command", ""), flags=re.S | re.M)
        text = re.sub(r"'[^']*'|\"(?:\\.|[^\"\\])*\"", "''", text)
        text = re.sub(r"\d*[<>]+&?\s*[^\s;|&]*", " ", text)  # redirections are not arguments
        here = os.path.realpath(call.get("cwd") or root)
        for part in re.split(r"&&|\|\||[;|\n(){}]", text):
            moved = re.match(r"\s*cd\s+(\S+)", part)
            if moved:
                here = os.path.realpath(os.path.join(here, os.path.expanduser(moved.group(1))))
            git = re.match(r"\s*(?:\w+=\S*\s+)*git\s+((?:-[cC]\s+\S+\s+)*)([a-z-]+)(.*)", part)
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
                if to and (new or is_branch(root, to)):
                    branch = to
            if verb == "worktree" and "add" in rest:
                stop("No git worktrees in this repository (CLAUDE.md, Branches): use a plain `git switch -c <topic>`.")
            if verb == "commit" and branch == "main":
                stop("Never commit on main (CLAUDE.md, Branches): `git switch -c <topic>` first, the changes come along.")
            if verb == "push":
                names = [a for a in rest if not a.startswith("-")][1:]
                if any(re.fullmatch(r"\+?(.*:)?(refs/heads/)?main", n) for n in names) or (branch == "main" and (not names or {"HEAD", "@"} & set(names))):
                    stop("Never push to main (CLAUDE.md, Branches): push a branch; main changes only through a merged pull request.")
        return

    path = os.path.realpath(os.path.join(root, args.get("file_path") or args.get("notebook_path") or ""))
    if not path.startswith(root + os.sep):
        return
    rel = os.path.relpath(path, root)
    if rel.startswith(".agents/plugins/pantheon/agents/") or re.match(r"\.claude/agents/(m|repo|suite)-", rel):
        stop(rel + " is generated: edit scripts/agents/ (or, for a worker's mirror, .claude/agents/), then run scripts/agents.sh gen.")
    if branch == "main" and subprocess.run(["git", "-C", root, "check-ignore", "-q", rel]).returncode != 0:
        stop("Never edit on main (CLAUDE.md, Branches): `git switch -c <topic>` from an up-to-date main first.")


try:
    main()
except (ValueError, OSError, AttributeError, TypeError):
    pass  # not the input this expects: let the call through
