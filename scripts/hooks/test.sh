#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Tests guard.py, finish.sh, start.sh and ../merge.sh in a throwaway repository (GitHub is a stand-in `gh`). CI runs it (.github/workflows/repo.yml).
set -uo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
git init -q -b main "$tmp"; echo 'build/' > "$tmp/.gitignore"; mkdir -p "$tmp/scripts"
export CLAUDE_PROJECT_DIR="$tmp"; unset CLAUDE_CODE_SESSION_ID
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
expect 2 "a direct merge"                       bash_call 'gh pr merge 1 --rebase'
expect 2 "an admin merge"                       bash_call 'cd . && gh pr merge 1 --auto --admin'
expect 2 "auto-merge not through merge.sh"      bash_call 'gh pr merge 1 --auto --rebase'
expect 2 "... nor through the API"              bash_call 'gh api -X PUT repos/o/r/pulls/1/ccr/auto_merge -f merge_method=rebase'
expect 0 "auto-merge off"                       bash_call 'gh pr merge 1 --disable-auto; gh api -X DELETE repos/o/r/pulls/1/ccr/auto_merge'
expect 0 "merge.sh"                             bash_call 'scripts/merge.sh 1 rebase'
expect 0 "help on merging"                      bash_call 'gh pr merge --help'
expect 2 "a merge in a loop"                    bash_call 'for n in 1 2; do gh pr merge $n --rebase; done'
expect 2 "a merge in a condition"               bash_call 'if gh pr merge 1 --rebase; then echo; fi'
expect 2 "a merge with -R first"                bash_call 'gh pr -R o/r merge 1 --rebase'
expect 2 "a merge over two lines"               bash_call $'gh api -X PUT \\\n  repos/o/r/pulls/1/merge'
expect 2 "a GraphQL merge"                      bash_call "gh api graphql -f query='mutation { mergePullRequest(input: {}) { x } }'"
expect 0 "a comment that names the path"        bash_call 'gh api repos/o/r/issues/1/comments -f body="/pulls/1/merge"'
expect 0 "main in a shell comment"              bash_call 'git push origin topic # not main'
expect 2 "a merge through the API"              bash_call 'gh api -X PUT repos/{owner}/{repo}/pulls/1/merge'
expect 2 "... with the path quoted"             bash_call 'gh api "repos/{owner}/{repo}/pulls/$n/merge" --method PUT -f sha=x'
expect 2 "main moved through the API"           bash_call 'gh api -XPATCH repos/o/r/git/refs/heads/main -f sha=x'
expect 0 "asking whether it is merged"          bash_call 'gh api repos/o/r/pulls/1/merge'
expect 0 "opening a pull request"               bash_call 'gh api repos/{owner}/{repo}/pulls -f title="gh pr merge 1" -f head=x'
expect 2 "push to a quoted main"                bash_call 'git push origin "main"'
expect 2 "an edit on main"                      edit_call "$tmp/README.md"
expect 0 "an ignored file on main"              edit_call "$tmp/build/x"
expect 0 "a file outside the repository"        edit_call "/tmp/other.txt"
git -C "$tmp" -c user.name=t -c user.email=t@example.com commit -q --allow-empty -m start
git -C "$tmp" switch -q -c topic
expect 0 "an edit on a branch"                  edit_call "$tmp/README.md"
expect 0 "commit on a branch"                   bash_call 'git commit -m x'
expect 2 "back to main, then commit"            bash_call 'git switch main && git commit -m x'
# a switch that may fail: the commit after it is on main then, unless it only runs when the switch worked. `topic` exists, `new` does not
git -C "$tmp" switch -q main
expect 2 "a branch that exists made again, then commit" bash_call 'git switch -c topic; git commit -m x'
expect 2 "... with checkout -b, on two lines"   bash_call $'git checkout -b topic\ngit commit -m x'
expect 2 "... a push instead"                   bash_call 'git switch -c topic; git push'
expect 0 "... which names its branch"           bash_call 'git switch topic; git push -u origin topic'
expect 0 "... or gone to when it exists"        bash_call 'git switch -c topic || git switch topic && git commit -m x'
expect 0 "a branch reset with -C"               bash_call 'git switch -C topic && git commit -m x'
expect 2 "a switch, then a commit in any case"  bash_call 'git switch topic; git commit -m x'
expect 2 "... with a new branch"                bash_call $'git switch -c new\ngit commit -m x'
expect 2 "... after more of the chain"          bash_call 'git switch -c new && git add -A; git commit -m x'
expect 2 "... with its failure swallowed"       bash_call 'git switch -c new || true && git commit -m x'
expect 2 "... or lost in a pipe"                bash_call 'set -e; git switch -c new 2>&1 | tail -1; git commit -m x'
expect 0 "a commit at the end of the chain"     bash_call 'git switch -c new && git add -A && git commit -m x && git push -u origin new'
expect 0 "a switch that ends the command"       bash_call 'git switch -c new || exit 1; git commit -m x'
expect 0 "... after a word about it"            bash_call 'git switch -c new || { echo no; exit 1; }; git commit -m x'
expect 0 "... or under set -e"                  bash_call $'set -euo pipefail\ngit switch -q -c new\ngit add -A; git commit -m x'
expect 2 "... which a chain does not end"       bash_call 'set -e; git switch -c new && git add -A; git commit -m x'
expect 0 "... or under set -o errexit"          bash_call 'set -o errexit; git switch -c new; git commit -m x'
expect 2 "a switch in the background"           bash_call 'git switch -c new & git commit -m x'
expect 0 "a commit where the switch worked"     bash_call 'if git switch -c new; then git add -A; git commit -m x; fi'
expect 2 "... where it did not"                 bash_call 'if git switch -c new; then echo; else git commit -m x; fi'
expect 2 "... and after both"                   bash_call 'if git switch -c new; then echo; fi; git commit -m x'
for how in 'if true; then git' '! git' '/usr/bin/git' 'env git' 'command git' 'git --no-pager'; do
    expect 2 "a commit on main as: $how"        bash_call "$how commit -m x"
done
expect 0 "a program that ends in git"           bash_call 'mygit commit -m x'
expect 0 "a second switch settles the first"    bash_call 'git switch topic; git switch -c new && git commit -m x'
git -C "$tmp" switch -q topic
expect 2 "a generated agent"                    edit_call "$tmp/.claude/agents/module-owner.md"
expect 0 "a hand-written agent"                 edit_call "$tmp/.claude/agents/builder.md"
expect 0 "input that is not JSON"               python3 -I "$here/guard.py" < /dev/null
cp "$here/../todo.py" "$tmp/scripts/"; mkdir -p "$tmp/docs"; echo "# To do" > "$tmp/docs/TODO.md"; git -C "$tmp" add -A
git -C "$tmp" -c user.name=t -c user.email=t@example.com commit -q -m list; git -C "$tmp" branch -q -f main; echo "x=1" > "$tmp/scripts/a.sh"
expect 2 "a commit of code without an item"     bash_call 'git add -A && git commit -m x'
git -C "$tmp" switch -q main
expect 2 "... on a branch made in that command" bash_call 'git switch -c other && git add -A && git commit -m x'
git -C "$tmp" switch -q topic
"$tmp/scripts/todo.py" add repo work "The script a.sh, proved by this test." > /dev/null
expect 0 "... and with one"                     bash_call 'git add -A && git commit -m x'
echo "- [ ] later" > "$tmp/notes.md"
expect 2 "a commit with a list elsewhere"       bash_call 'git add -A && git commit -m x'
rm "$tmp/notes.md" "$tmp/scripts/a.sh"; git -C "$tmp" checkout -q -- docs/TODO.md
# the item in hand: code needs one, and it is what a session is told as it begins
begins() { [ "$("$here/start.sh" < /dev/null | grep -c "$1")" -gt 0 ]; }
silent() { [ -z "$("$here/start.sh" < /dev/null)" ]; }
expect 2 "an edit of code with no item in hand" edit_call "$tmp/scripts/a.sh"
expect 0 "... of a document"                    edit_call "$tmp/docs/x.md"
expect 0 "... of an ignored file"               edit_call "$tmp/build/a.cpp"
id=$("$tmp/scripts/todo.py" add repo work "The script a.sh, proved by this test.")
expect 0 "a session with nothing in hand is told nothing" silent
"$tmp/scripts/todo.py" start "$id" "repo check" > /dev/null
expect 0 "an edit of code with one"             edit_call "$tmp/scripts/a.sh"
expect 0 "a stop with nothing changed"          stop_call false
echo "x=1" > "$tmp/scripts/a.sh"; touch -t 203001010000 "$tmp/scripts/a.sh"
expect 2 "a stop after a change nobody noted"   stop_call false
expect 0 "... asks once only"                   stop_call true
touch -t 202001010000 "$tmp/scripts/a.sh"
"$tmp/scripts/todo.py" note "$id" "a.sh is written; next: its test" > /dev/null
expect 0 "a stop after a note"                  stop_call false
expect 0 "a session is told the item"           begins "The script a.sh"
expect 0 "... and where it stands"              begins "next: its test"
CLAUDE_CODE_SESSION_ID=s1 "$tmp/scripts/todo.py" run > /dev/null
told() { [ "$(printf '{"session_id": "%s"}' "$1" | "$here/start.sh" | grep -c "$2")" -gt 0 ]; }
expect 0 "the session of a run is told to go on" told s1 "A run is on"
expect 0 "... another one to leave it"          told s2 "Another session's run"
"$tmp/scripts/todo.py" run > /dev/null
expect 2 "a stop in a run"                      stop_call true
expect 0 "... when nothing moved since"         stop_call true
"$tmp/scripts/todo.py" run > /dev/null
expect 0 "a stop that waits for an agent"       bash -c 'echo "{\"stop_hook_active\": true, \"background_tasks\": [{\"id\": \"a\"}], \"session_crons\": []}" | "$1"' _ "$here/finish.sh"
expect 2 "... and the run is still on"          stop_call true
"$tmp/scripts/todo.py" run off
rm "$tmp/scripts/a.sh"; git -C "$tmp" checkout -q -- docs/TODO.md
cp "$tmp/scripts/todo.py" "$tmp/kept"; echo "def (" >> "$tmp/scripts/todo.py"
expect 0 "a broken todo.py can be repaired"     edit_call "$tmp/scripts/todo.py"
expect 0 "... and committed"                    bash_call 'git commit -m x'
mv "$tmp/kept" "$tmp/scripts/todo.py"
printf '#!/bin/sh\necho "FAIL x - y"\n' > "$tmp/scripts/facts.sh"; chmod +x "$tmp/scripts/facts.sh"
expect 2 "a stop with a FAIL"                   stop_call false
expect 0 "... asks once only"                   stop_call true
printf '#!/bin/sh\necho "ok x - y"\n' > "$tmp/scripts/facts.sh"
expect 0 "a stop with no FAIL"                  stop_call false

# merge.sh: `gh` answers from these variables and logs each write
cp "$here/../merge.sh" "$here/../facts.sh" "$tmp/scripts/"; mkdir -p "$tmp/bin" "$tmp/.github/workflows"
printf 'on:\n  pull_request:\njobs:\n  changes:\n  build:\n    name: linux\n  facts:\n' > "$tmp/.github/workflows/ci.yml"
printf 'on:\n  push:\njobs:\n  nightly:\n' > "$tmp/.github/workflows/push.yml"
git -C "$tmp" add .github; git -C "$tmp" -c user.name=t -c user.email=t@example.com commit -q -m ci; git init -q --bare "$tmp/origin.git"
git -C "$tmp" remote add origin "$tmp/origin.git"; git -C "$tmp" push -q origin main topic
cat > "$tmp/bin/gh" <<'GH'
#!/usr/bin/env bash
sha=$(git rev-parse topic); armed=none; merged=false
[ -f "$LOG" ] && { grep -qE "PUT.*auto_merge|--auto" "$LOG" && armed=rebase; grep -q '/merge ' "$LOG" && merged=true; }
[ -n "${ARMED:-}" ] && ! grep -qs DELETE "$LOG" && armed=$ARMED
if [ -n "${MOVES:-}" ] && [[ "$*" == *"/pulls/1 --jq"* ]]; then [ -e "$LOG.seen" ] && HEAD_SHA=1111; touch "$LOG.seen"; fi
case "$*" in
    "pr merge"*|*"-X DELETE"*) echo "$*" >> "$LOG" ;;
    *"-X PUT"*auto_merge*) [ -n "${LOCAL:-}" ] && { echo "HTTP 404"; exit 1; }; [ "$STATE" = clean ] && { echo "clean status (HTTP 422)"; exit 1; }; echo "$*" >> "$LOG" ;;
    *"-X PUT"*)             echo "$*" >> "$LOG" ;;
    *check-runs*)           printf "$RUNS" ;;
    *branches/main*)        printf "${REQUIRED-linux\nfacts\n}" ;;
    *"pulls?"*)             echo "$OTHERS" ;;
    *)                      echo "open $merged false main topic ${HEAD_SHA:-$sha} $OWN $STATE $armed ${REBASEABLE:-null}" ;;
esac
GH
chmod +x "$tmp/bin/gh"
merge() # wanted exit code, what it is, the write expected ("" for none), then the variables that differ from a good pull request
{
    local want=$1 what=$2 wrote=$3 log="$tmp/log"; shift 3; rm -f "$log" "$log.seen"
    expect "$want" "$what" env PATH="$tmp/bin:$PATH" LOG="$log" STATE=blocked OWN=true OTHERS= 'RUNS=in_progress\tnone\tlinux\n' "$@" "$tmp/scripts/merge.sh" 1
    if [ -n "$wrote" ]; then grep -q "$wrote" "$log" 2>/dev/null; else [ ! -e "$log" ]; fi || { echo "FAIL $what: wrote $(cat "$log" 2>/dev/null || echo nothing)"; fails=$((fails + 1)); }
}
green='RUNS=completed\tsuccess\tlinux\ncompleted\tskipped\tfacts\n'
merge 0 "checks running: armed"                 auto_merge
merge 0 "all green: merged at that commit"      "/merge .*sha=" STATE=clean "$green"
merge 1 "clean, but a check still runs"         "" STATE=clean
merge 1 "clean, but the required one never ran" "" STATE=clean 'RUNS=completed\tsuccess\tfacts\n'
merge 1 "a check that is not required failed"   "" 'RUNS=completed\tfailure\tfacts\n'
merge 1 "another pull request is armed"         "" OTHERS=7
merge 0 "no cloud route, checks running: armed" "pr merge 1 --auto" LOCAL=1
merge 1 "... an optional check still runs"      "" LOCAL=1 STATE=unstable 'RUNS=completed\tsuccess\tlinux\nin_progress\tnone\tfacts\n'
merge 1 "armed, then a check failed: disarmed"  "DELETE" ARMED=rebase 'RUNS=completed\tfailure\tfacts\n'
merge 1 "armed, but not this clone's: left"     "" ARMED=rebase HEAD_SHA=0000
merge 1 "GitHub cannot rebase it"               "" REBASEABLE=false
merge 1 "a push while arming: disarmed"         "DELETE" MOVES=1
merge 1 "a push while merging: not merged"      "" MOVES=1 STATE=clean "$green"
merge 1 "a CI check main does not require"     "" 'REQUIRED=linux\n'
merge 1 "no protection to read"                 "" REQUIRED=
merge 1 "a fork"                                "" OWN=false
merge 1 "not this clone's commit"               "" HEAD_SHA=0000
git -C "$tmp" -c user.name=t -c user.email=t@example.com commit-tree -p main -m newer "main^{tree}" > "$tmp/newer"
git -C "$tmp" push -q origin "$(cat "$tmp/newer"):refs/heads/main"
merge 1 "main moved on"                         ""

# private details (../private.py, whose own tests are in ../test_private.py): the guard asks it about what leaves this machine
git -C "$tmp" switch -q -C private; cp "$here/../private.py" "$tmp/scripts/"; rm -f "$tmp/scripts/todo.py"
git -C "$tmp" config user.name t; git -C "$tmp" config user.email t@example.com
git -C "$tmp" add -A; git -C "$tmp" commit -q -m private
home="/Us""ers/janedoe7" mail="jane.doe@""mail.test"
tool_call() { python3 -I -c 'import json,sys; print(json.dumps({"tool_name": sys.argv[1], "tool_input": json.loads(sys.argv[2])}))' "$1" "$2" | python3 -I "$here/guard.py"; }
expect 0 "a clean commit"                       bash_call 'git commit -m x'
expect 2 "an address in a commit message"       bash_call "git commit -m 'for $mail'"
expect 2 "... in a here-document"               bash_call $'git commit -F - <<E\nfor '"$mail"$'\nE'
echo "$home" > "$tmp/notes.txt"
expect 2 "a private detail in what is committed" bash_call 'git add -A && git commit -m x'
rm "$tmp/notes.txt"; git -C "$tmp" config user.email "$mail"
expect 2 "a commit under a private address"     bash_call 'git commit -m x'
git -C "$tmp" commit -q --allow-empty -m x
expect 2 "... and the push of one"              bash_call 'git push -u origin private'
expect 2 "... of a branch the command makes"     bash_call 'git switch -c fresh && git push -u origin fresh'
expect 2 "... beside a name git does not know"   bash_call 'git push origin nosuch'
git -C "$tmp" reset -q --hard HEAD~1; git -C "$tmp" config user.email t@example.com
echo "$home" > "$tmp/scratch.txt"
expect 0 "a commit beside a private scratch file" bash_call 'git commit -m x'
expect 0 "... with git add -u"                  bash_call 'git add -u && git commit -m x'
expect 0 "... with another file added"          bash_call 'git add .gitignore && git commit -m x'
expect 2 "... with that file added"             bash_call 'git add scratch.txt && git commit -m x'
rm "$tmp/scratch.txt"
expect 0 "a commit in another repository"       bash_call "git -C /tmp commit -m 'for $mail'"
expect 0 "a text about \$HOME"                  bash_call "git commit -m 'reads \$HOME'"
expect 2 "a private detail in a pull request"   bash_call $'gh pr create --title x --body-file - <<\'E\'\nseen in '"$home"$'/x\nE'
echo "$home/x" > "$tmp/build-notes"; expect 2 "... in the file with its text" bash_call 'gh pr create --title x --body-file build-notes'; rm "$tmp/build-notes"
expect 2 "... asked for by the command"         bash_call 'gh issue comment 1 --body "from $(whoami)"'
expect 2 "... in a web request"                 bash_call "curl -d 'who=$mail' https://example.com"
expect 0 "a pull request from a folder of one's own" bash_call "cd $tmp && gh pr create --title x --body 'All checks pass' > $home/log"
expect 0 "a command that sends nothing"         bash_call "ls $home"
expect 2 "a private detail in a search"         tool_call WebSearch "{\"query\": \"error in $home/x\"}"
expect 0 "a clean search"                       tool_call WebSearch '{"query": "K-weighting high-pass numerator"}'
echo "<p>$mail</p>" > "$tmp/page.html"
expect 2 "... in a page that is published"      tool_call mcp__pages__publish_files "{\"files\": [{\"as\": \"index.html\", \"path\": \"$tmp/page.html\"}]}"
echo "<p>fine</p>" > "$tmp/page.html"
expect 0 "a clean page from a private folder"   tool_call mcp__pages__publish_files "{\"files\": [{\"as\": \"index.html\", \"path\": \"$tmp/page.html\"}]}"

[ "$fails" = 0 ] || exit 1
