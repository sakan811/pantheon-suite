#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# The MCP servers of the plugins and apps: which are built, and how to register them with an agent.
#
#   scripts/mcp.sh                  every server, and whether it is built
#   scripts/mcp.sh <name>...        the command that registers each one (it is printed, not run)
#   scripts/mcp.sh --json <name>... the same as an .mcp.json
#
# Build one first: scripts/build.sh <name> mcp. Register only the ones you need: each brings its tools into every request of the agent.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
case "${1:-}" in -h|--help) sed -n '5,11p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;; esac
json=""; [ "${1:-}" != --json ] || { json=1; shift; }

# The program of a module, the newest one of its build folders. Empty when there is none.
program() {
    local newest="" path
    for path in "$root"/{plugins,apps}/"$1"/build{,-fast}/*Mcp_artefacts/*/*Mcp "$root"/{plugins,apps}/"$1"/build{,-fast}/*Mcp_artefacts/*Mcp; do
        [ -f "$path" ] && [ -x "$path" ] || continue
        if [ -z "$newest" ] || [ "$path" -nt "$newest" ]; then newest="$path"; fi
    done
    echo "$newest"
}
servers() { for d in "$root"/plugins/*/CMakeLists.txt "$root"/apps/*/CMakeLists.txt; do basename "$(dirname "$d")"; done; }

if [ $# -eq 0 ]; then
    [ -z "$json" ] || { echo "--json needs the names of the servers" >&2; exit 2; }
    for name in $(servers); do
        path="$(program "$name")"
        printf '%-12s %s\n' "$name" "${path:-not built: scripts/build.sh $name mcp}"
    done
    exit 0
fi
paths=()
for name in "$@"; do
    servers | grep -xF -- "$name" >/dev/null || { echo "no plugin or app called '$name'" >&2; exit 2; }
    path="$(program "$name")"
    [ -n "$path" ] || { echo "$name is not built: scripts/build.sh $name mcp" >&2; exit 1; }
    paths+=("$path")
done
i=0
[ -z "$json" ] || printf '{\n  "mcpServers": {\n'
for name in "$@"; do
    if [ -n "$json" ]; then
        [ $((i + 1)) -eq $# ] && comma="" || comma=","
        printf '    "%s": { "command": "%s" }%s\n' "$name" "${paths[$i]}" "$comma"
    else
        printf 'claude mcp add %s -- "%s"\n' "$name" "${paths[$i]}"
    fi
    i=$((i + 1))
done
[ -z "$json" ] || printf '  }\n}\n'
