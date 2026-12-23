#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Writes the agent files that are generated, so the hierarchy cannot drift from the repository:
#
#   scripts/agents.sh gen     write .claude/agents/m-<module>.md (one per plugin and app, from scripts/agents/module.tmpl), the repo-* and
#                             suite-* agents (from scripts/agents/src/*.md), and the mirror of every agent in .agents/plugins/pantheon/agents
#   scripts/agents.sh check   write nothing; exit 1 and name the files that gen would change
#
# The shared rules every agent follows are scripts/agents/protocol.md (put in each file where it says @PROTOCOL@). The older worker agents
# (builder, fixer, commit-writer, ...) are edited by hand in .claude/agents; only their mirror is generated.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
mode="${1:-}"; [ "$mode" = gen ] || [ "$mode" = check ] || { sed -n '5,10p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 2; }
out="$root"; [ "$mode" = check ] && out="$(mktemp -d)" && trap 'rm -rf "$out"' EXIT
mkdir -p "$out/.claude/agents" "$out/.agents/plugins/pantheon/agents"
# check compares against a copy of the hand-written files too, since the mirror is made from all of them
[ "$mode" = check ] && cp "$root"/.claude/agents/*.md "$out/.claude/agents/"

ROOT="$root" OUT="$out" python3 -I - <<'PY'
import os, re, glob
root, out = os.environ["ROOT"], os.environ["OUT"]
src = os.path.join(root, "scripts", "agents")
protocol = open(os.path.join(src, "protocol.md")).read().rstrip("\n")
tmpl = open(os.path.join(src, "module.tmpl")).read()

# What is true of one module and cannot be read from its CLAUDE.md at a glance: where an agent should look first. Nothing here is a fact
# about the code that could go stale (those come from scripts/facts.sh); only the reading order and the kind of failure to look for.
hints = {
    "olympus": "Look first at: the audio thread and `Session::lock` (the callback only try-locks), plugins made on the message thread, the project file's version, and the server's tools listed in README against `Source/Mcp.h`.",
    "orpheus": "Look first at: the offline pitch tracker and PSOLA in `Source/Dsp` (whole-file, not real-time), and the project file's version.",
    "themis": "Layout differs: `core/` (JUCE-free engine), `plugin/` and `tests/`, not `Source/` and `Tests/`. Look first at the single-sources-of-truth section of its CLAUDE.md.",
    "harmonia": "Its build copies the plugin on every build (`COPY_PLUGIN_AFTER_BUILD`), so report it, never build it. Pitch tracking is its own code.",
    "hephaestus": "Its build copies the plugin on every build (`COPY_PLUGIN_AFTER_BUILD`), so report it, never build it. Its presets are its own code, not the kit's.",
    "iris": "It has a `HostCheck` target as well as Tests and UiCheck; the resonance finder is its own code.",
    "atlas": "It uses the shared spectrogram and issue finder; check that its pictures and captions list each mode.",
}
# The model each module's owner runs on. Reading code for bugs is judgement, so the default is sonnet; opus is for the modules whose size and
# threading make a wrong answer likely and expensive. Any model may be named here (the policy is in docs/agents.md, "Models").
models = {"olympus": "opus", "themis": "opus"}
default_model = "sonnet"
fmt = {"plugins": "plugin", "apps": "app"}
written = []
def write(rel, text):
    p = os.path.join(out, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, "w").write(text)
    written.append(rel)

for kind_dir in ("plugins", "apps"):
    for d in sorted(glob.glob(os.path.join(root, kind_dir, "*", "CMakeLists.txt"))):
        name = os.path.basename(os.path.dirname(d))
        t = tmpl.replace("@NAME@", name).replace("@KIND@", fmt[kind_dir]).replace("@DIR@", f"{kind_dir}/{name}").replace("@MODEL@", models.get(name, default_model))
        t = t.replace("@HINT@", ("\n" + hints[name] + "\n") if name in hints else "")
        t = t.replace("@PROTOCOL@", "\n" + protocol + "\n")
        write(f".claude/agents/m-{name}.md", t)

for f in sorted(glob.glob(os.path.join(src, "src", "*.md"))):
    t = open(f).read().replace("@PROTOCOL@", protocol)
    write(".claude/agents/" + os.path.basename(f), t)

# the mirror: another tool's frontmatter and tool names, the same body
tools = {"Read": "read_file", "Edit": "edit_file", "Write": "write_file", "Bash": "run_command"}
for f in sorted(glob.glob(os.path.join(out, ".claude", "agents", "*.md"))):
    text = open(f).read()
    m = re.match(r"---\n(.*?)\n---\n(.*)", text, re.S)
    head, body = m.group(1), m.group(2)
    keep = [l for l in head.split("\n") if l.split(":")[0] in ("name", "description")]
    tl = re.search(r"^tools: (.*)$", head, re.M)
    if tl:
        mapped = []
        for n in [t.strip() for t in tl.group(1).split(",")]:
            n = tools.get(n)
            if n and n not in mapped: mapped.append(n)
        mapped.append("manage_task")
    else:   # no tools line: the agent inherits every tool; its mirror keeps the list it already has
        old = os.path.join(root, ".agents", "plugins", "pantheon", "agents", os.path.basename(f))
        prev = re.search(r"^tools: \[(.*)\]$", open(old).read(), re.M) if os.path.exists(old) else None
        mapped = [t.strip() for t in prev.group(1).split(",")] if prev else ["read_file", "run_command", "manage_task"]
    body = body.replace("`Read` with offset/limit", "`read_file` with StartLine/EndLine").replace("offset/limit", "StartLine/EndLine")
    body = re.sub(r"\bGrep\b", "grep", body); body = re.sub(r"\bGlob\b", "glob", body)
    mirror = "---\n" + "\n".join(keep) + "\nsubagent: true\nmainAgent: false\ntools: [" + ", ".join(mapped) + "]\n---\n" + body
    p = os.path.join(out, ".agents", "plugins", "pantheon", "agents", os.path.basename(f))
    open(p, "w").write(mirror)
    written.append(".agents/plugins/pantheon/agents/" + os.path.basename(f))
pass
PY

if [ "$mode" = check ]; then
    rc=0
    for f in $(cd "$out" && ls .claude/agents/*.md .agents/plugins/pantheon/agents/*.md); do
        cmp -s "$out/$f" "$root/$f" || { echo "differs or missing: $f"; rc=1; }
    done
    # an agent file in the repo that gen would not write and that is not a hand-written worker is stale
    exit $rc
fi
echo "agents written: $(ls "$root"/.claude/agents/*.md | wc -l | tr -d ' ') in .claude/agents, mirrored"
