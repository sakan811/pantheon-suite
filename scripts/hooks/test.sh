#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Tests guard.py and finish.sh in a throwaway repository. CI runs it (.github/workflows/repo.yml).
set -uo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
git init -q -b main "$tmp"; echo 'build/' > "$tmp/.gitignore"; mkdir -p "$tmp/scripts"
export CLAUDE_PROJECT_DIR="$tmp"
fails=0
expect() # wanted exit code, what it is, the command that ends with it
{
    local want=$1 what=$2 got; shift 2
    "$@" >/dev/null 2>&1; got=$?
    if [ "$got" = "$want" ]; then echo "ok   $what"; else echo "FAIL $what (exit $got, wanted $want)"; fails=$((fails + 1)); fi
}
bash_call() { python3 -I -c 'import json,sys; print(json.dumps({"tool_name": "Bash", "tool_input": {"command": sys.argv[1]}}))' "$1" | python3 -I "$here/guard.py"; }
edit_call() { printf '{"tool_name":"Edit","tool_input":{"file_path":"%s"}}' "$1" | python3 -I "$here/guard.py"; }
stop_call() { printf '{"stop_hook_active": %s}' "$1" | "$here/finish.sh"; }

expect 2 "commit on main"                       bash_call 'git add -A && git commit -m "x"'
expect 0 "commit after switching away"          bash_call 'git switch -c topic && git commit -m x'
expect 0 "a message that only mentions it"      bash_call "echo 'git commit' && git log"
expect 0 "a here-document that mentions it"     bash_call $'cat > notes <<\'E\'\ngit push origin main\nE'
expect 2 "push while on main"                   bash_call 'git push'
expect 2 "push of a branch into main"           bash_call 'git push origin topic:main'
expect 0 "push of a branch"                     bash_call 'git push -u origin topic'
expect 2 "push of HEAD while on main"           bash_call 'git push -u origin HEAD'
expect 2 "push on main with a redirection"      bash_call 'git push origin 2>&1 | tail -1'
expect 2 "a file is not a branch"               bash_call 'git checkout README.md && git commit -m x'
expect 2 "commit in a subshell"                 bash_call '(git commit -m x)'
expect 0 "a commit in another repository (cd)"  bash_call 'cd /tmp && git commit -m x'
expect 0 "a commit in another repository (-C)"  bash_call 'git -C /tmp commit -m x'
expect 2 "a worktree"                           bash_call 'git worktree add ../x'
expect 2 "an edit on main"                      edit_call "$tmp/README.md"
expect 0 "an ignored file on main"              edit_call "$tmp/build/x"
expect 0 "a file outside the repository"        edit_call "/tmp/other.txt"
git -C "$tmp" -c user.name=t -c user.email=t@example.com commit -q --allow-empty -m start
git -C "$tmp" switch -q -c topic
expect 0 "an edit on a branch"                  edit_call "$tmp/README.md"
expect 0 "commit on a branch"                   bash_call 'git commit -m x'
expect 2 "back to main, then commit"            bash_call 'git switch main && git commit -m x'
expect 2 "a generated agent"                    edit_call "$tmp/.claude/agents/m-iris.md"
expect 0 "a hand-written agent"                 edit_call "$tmp/.claude/agents/builder.md"
expect 0 "input that is not JSON"               python3 -I "$here/guard.py" < /dev/null
printf '#!/bin/sh\necho "FAIL x - y"\n' > "$tmp/scripts/facts.sh"; chmod +x "$tmp/scripts/facts.sh"
expect 2 "a stop with a FAIL"                   stop_call false
expect 0 "... asks once only"                   stop_call true
printf '#!/bin/sh\necho "ok x - y"\n' > "$tmp/scripts/facts.sh"
expect 0 "a stop with no FAIL"                  stop_call false
[ "$fails" = 0 ] || exit 1
