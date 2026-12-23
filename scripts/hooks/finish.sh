#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Stop hook (.claude/settings.json): with uncommitted changes, the mechanical checks (about three seconds) must have no FAIL before the
# agent ends its turn. It asks once: a second stop goes through, so a FAIL that cannot be fixed is reported and never becomes a loop.
set -uo pipefail
grep -qE '"stop_hook_active": *true' && exit 0
cd "${CLAUDE_PROJECT_DIR:-$(dirname "${BASH_SOURCE[0]}")/../..}" || exit 0
[ -x scripts/facts.sh ] || exit 0
[ -n "$(git status --porcelain 2>/dev/null)" ] || exit 0
bad=$({ scripts/facts.sh repo; scripts/facts.sh suite; } 2>/dev/null | grep '^FAIL')
[ -z "$bad" ] && exit 0
printf 'scripts/facts.sh finds faults in the uncommitted changes. Fix them, or say plainly in your answer why one stays:\n%s\n' "$bad" >&2
exit 2
