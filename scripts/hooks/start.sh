#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# SessionStart hook (.claude/settings.json): a session that begins, resumes or was compacted is told what this branch works on and where it
# stands (scripts/todo.py, now), whether a run is on, and what branches that have not landed hold. It prints nothing when there is none of
# these, and never fails.
cd "${CLAUDE_PROJECT_DIR:-$(dirname "${BASH_SOURCE[0]}")/../..}" || exit 0
id=$(sed -n 's/.*"session_id": *"\([^"]*\)".*/\1/p')
[ -n "$id" ] && export CLAUDE_CODE_SESSION_ID="$id"
[ -f scripts/todo.py ] && python3 -I scripts/todo.py now 2>/dev/null
exit 0
