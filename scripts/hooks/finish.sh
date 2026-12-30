#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Stop hook (.claude/settings.json). First, with uncommitted changes, the mechanical checks (about three seconds) must have no FAIL: asked
# once, a second stop goes through, so a FAIL that cannot be fixed is reported and never becomes a loop. Then the to-do list
# (scripts/todo.py, gate): it says where the item in hand stands, and during a run the agent goes on with the next item.
set -uo pipefail
call=$(cat)
cd "${CLAUDE_PROJECT_DIR:-$(dirname "${BASH_SOURCE[0]}")/../..}" || exit 0
if ! grep -qE '"stop_hook_active": *true' <<< "$call" && [ -x scripts/facts.sh ] && [ -n "$(git status --porcelain 2>/dev/null)" ]; then
    bad=$({ scripts/facts.sh repo; scripts/facts.sh suite; } 2>/dev/null | grep '^FAIL')
    if [ -n "$bad" ]; then
        printf 'scripts/facts.sh finds faults in the uncommitted changes. Fix them, or say plainly in your answer why one stays:\n%s\n' "$bad" >&2
        exit 2
    fi
fi
[ -f scripts/todo.py ] || exit 0
more=$(python3 -I scripts/todo.py gate <<< "$call" 2>/dev/null) || exit 0
[ -z "$more" ] && exit 0
printf '%s\n' "$more" >&2
exit 2
