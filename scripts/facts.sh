#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# The facts an agent would otherwise guess or grep for, computed by the shell in one call. Agents run this first and quote it: a count, a
# name or a list in a report comes from here, never from memory. It reads the working tree only (no network, no build, no writes).
#
#   scripts/facts.sh repo             counts, layout, licence headers, CI rules, links, agent files: lines `ok|FAIL <check> - <detail>`
#   scripts/facts.sh suite            dependency direction, who uses each shared/ header, what every module has: lines as above
#   scripts/facts.sh module <name>    one plugin or app: targets, test groups, files, outline of its CLAUDE.md and README (line numbers)
#   scripts/facts.sh checks [commit]  the check every pull request gets from each CI job, by name: what GitHub must require on main
#   scripts/facts.sh route [base]     the agents that own the changed files (default base: origin/main, or main without one), one `agent: files` line each
#
# A FAIL line is a mechanical fact (a file is missing, a header absent): it needs no judgement and no second look. What it cannot decide
# (does a caption match its picture, is a design right) is left to the agents, which say so.
set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

modules() { for d in plugins/* apps/*; do [ -f "$d/CMakeLists.txt" ] && echo "$d"; done; }
say() { printf '%s %s - %s\n' "$1" "$2" "$3"; }          # status check detail
src_files() { git ls-files -- '*.h' '*.cpp' '*.mm' '*.sh' '*.py' '*.cmake' '*.yml' 2>/dev/null | grep -vE '^(third_party/|\.github/dependabot\.yml)'; }

# One line per job of each workflow that runs on pull requests (its `name:`, else its id). `changes` only decides whether the others run.
cmd_checks()
{
    local commit="${1:-}" f
    { if [ -n "$commit" ]; then git ls-tree --name-only "$commit" .github/workflows/; else ls .github/workflows/*; fi; } | grep -E '\.ya?ml$' | while read -r f; do
        { if [ -n "$commit" ]; then git show "$commit:$f"; else cat "$f"; fi; } | awk '
            function out() { if (pr && id != "" && id != "changes") print (name != "" ? name : id); id = name = "" }
            /^  pull_request:|^on:.*pull_request/ { pr = 1 }
            /^jobs:/ { jobs = 1; next }
            jobs && /^  [A-Za-z0-9_-]+:/ { out(); id = $1; sub(/:.*/, "", id) }
            jobs && /^    name: / { name = $0; sub(/^    name: */, "", name); sub(/ +#.*/, "", name); gsub(/^["\x27]|["\x27]$/, "", name) }
            END { out() }'
    done
}

cmd_repo()
{
    local np na
    np=$(ls -d plugins/*/ 2>/dev/null | wc -l | tr -d ' '); na=$(ls -d apps/*/ 2>/dev/null | wc -l | tr -d ' ')
    say ok counts "$np plugins, $na apps, $(ls .claude/agents/*.md 2>/dev/null | wc -l | tr -d ' ') agents, $(ls -d .claude/skills/*/ 2>/dev/null | wc -l | tr -d ' ') skills, $(ls .github/workflows/*.yml | wc -l | tr -d ' ') workflows"
    if [ -L AGENTS.md ] && [ "$(readlink AGENTS.md)" = "CLAUDE.md" ]; then say ok agents-link "AGENTS.md -> CLAUDE.md"; else say FAIL agents-link "AGENTS.md is not a link to CLAUDE.md"; fi

    local m missing
    for m in $(modules); do
        missing=""
        for f in README.md CLAUDE.md CMakeLists.txt Source Tests docs; do
            # Themis alone splits core/ + plugin/ and tests/ (root CLAUDE.md, Layout)
            [ "$m" = "plugins/themis" ] && case "$f" in Source) f=core;; Tests) f=tests;; esac
            [ -e "$m/$f" ] || missing="$missing $f"
        done
        [ -z "$missing" ] || say FAIL module-files "$m lacks:$missing"
    done

    local bad
    bad=$(src_files | while read -r f; do
              [ -f "$f" ] || continue
              head -4 "$f" | grep -q 'SPDX-License-Identifier: AGPL-3.0-or-later' || echo "$f"
          done)
    if [ -z "$bad" ]; then say ok spdx "every tracked source file starts with the licence line"
    else say FAIL spdx "no SPDX line in: $(echo "$bad" | head -8 | tr '\n' ' ')($(echo "$bad" | wc -l | tr -d ' ') files)"; fi
    bad=$(src_files | while read -r f; do [ -f "$f" ] && ! head -5 "$f" | grep -q 'Copyright (C) 2026 The Pantheon authors' && echo "$f"; done)
    if [ -z "$bad" ]; then say ok copyright "every tracked source file has the copyright line"
    else say FAIL copyright "no copyright line in: $(echo "$bad" | head -8 | tr '\n' ' ')($(echo "$bad" | wc -l | tr -d ' ') files)"; fi

    bad=$(grep -nE '^\s+paths(-ignore)?:' .github/workflows/*.yml | head -5)
    if [ -z "$bad" ]; then say ok ci-paths "no workflow filters its triggers by paths:"; else say FAIL ci-paths "paths: filter at $(echo "$bad" | tr '\n' ' ')"; fi
    bad=$(grep -nE '^\s*-?\s*uses:\s' .github/workflows/*.yml .github/actions/*/action.yml | grep -vE 'uses:\s+[^ @]+@[0-9a-f]{40}\b|uses:\s+\./' | head -5)
    if [ -z "$bad" ]; then say ok ci-pins "every action is pinned to a commit SHA"; else say FAIL ci-pins "not SHA-pinned: $(echo "$bad" | tr '\n' ' ')"; fi
    bad=$(cmd_checks | sort | uniq -d | tr '\n' ';')
    if [ -z "$bad" ]; then say ok ci-check-names "every CI check has a name of its own"; else say FAIL ci-check-names "used by more than one job, so GitHub cannot require each: $bad"; fi
    bad=$(grep -LE '^permissions:' .github/workflows/*.yml | tr '\n' ' ')
    if [ -z "$bad" ]; then say ok ci-permissions "every workflow sets permissions:"; else say FAIL ci-permissions "no top-level permissions: in $bad"; fi
    bad=$(grep -nE 'actions/(upload|download)-artifact|softprops/action-gh-release|gh release' .github/workflows/*.yml .github/actions/*/action.yml | head -3)
    if [ -z "$bad" ]; then say ok ci-no-release "no artifact upload or release step"; else say FAIL ci-no-release "$(echo "$bad" | tr '\n' ' ')"; fi

    bad=$(git ls-files -- '*.md' | grep -v '^third_party/' | xargs grep -nE 'JUCE[ -]v?[0-9]+(\.[0-9]+)*' 2>/dev/null | head -5)
    if [ -z "$bad" ]; then say ok juce-version "no document names a JUCE version"; else say FAIL juce-version "$(echo "$bad" | tr '\n' ' ')"; fi
    bad=$(git ls-files third_party)
    if [ -z "$bad" ] && git check-ignore -q third_party/x; then say ok third-party-untracked "third_party/ is ignored and nothing in it is tracked"; else say FAIL third-party-untracked "$(echo "$bad" | head -5 | tr '\n' ' ')"; fi

    # relative links and images of every tracked markdown file
    bad=$(git ls-files -- '*.md' | python3 -I -c '
import sys, re, os
for md in sys.stdin.read().split():
    if not os.path.isfile(md): continue
    text = open(md, encoding="utf-8", errors="replace").read()
    text = re.sub(r"```.*?```", "", text, flags=re.S)
    for m in re.finditer(r"\]\(([^)\s]+)\)", text):
        t = m.group(1).split("#")[0]
        if not t or re.match(r"^[a-z]+:", t): continue
        if not os.path.exists(os.path.normpath(os.path.join(os.path.dirname(md), t))): print(md + " -> " + m.group(1))
' | head -8)
    if [ -z "$bad" ]; then say ok md-links "every relative link and image resolves"; else say FAIL md-links "$(echo "$bad" | tr '\n' ';')"; fi

    bad=$(for m in $(modules); do n=$(basename "$m"); [ "$n" = themis ] && n=build; [ -f ".github/workflows/$n.yml" ] || echo "$m"; done | tr '\n' ' ')
    if [ -z "$bad" ]; then say ok ci-modules "every plugin and app has a workflow (Themis' is build.yml)"; else say FAIL ci-modules "no workflow for $bad"; fi
    bad=$(scripts/map.sh --no-purpose | tr '\n' ' ')
    if [ -z "$bad" ]; then say ok map "every source file says what it is for (scripts/map.sh)"; else say FAIL map "no first comment saying what the file is for: $bad"; fi

    bad=$(git ls-files --cached --others --exclude-standard -- plugins apps shared | grep -E '\.(h|cpp)$' | while read -r f; do
              [ -f "$f" ] || continue
              n=$(wc -l < "$f" | tr -d ' '); [ "$n" -le 1500 ] || echo "$f ($n)"
          done | tr '\n' ' ')
    if [ -z "$bad" ]; then say ok file-size "no source file is over 1500 lines"; else say FAIL file-size "over 1500 lines, split by topic: $bad"; fi

    # agents: frontmatter name = file name, the mirror has the same set
    bad=""
    for f in .claude/agents/*.md; do
        n=$(sed -n 's/^name: //p' "$f" | head -1)
        [ "$n" = "$(basename "$f" .md)" ] || bad="$bad $f(name=$n)"
        grep -q '^description: ' "$f" || bad="$bad $f(no description)"
        grep -q '^model: ' "$f" || bad="$bad $f(no model)"
    done
    if [ -z "$bad" ]; then say ok agents-frontmatter "every agent file has name, description and model"; else say FAIL agents-frontmatter "$bad"; fi
    bad=$(diff <(ls .claude/agents | sort) <(ls .agents/plugins/pantheon/agents 2>/dev/null | sort) | grep '^[<>]' | tr '\n' ' ')
    if [ -z "$bad" ]; then say ok agents-mirror ".agents mirrors the same agent files"; else say FAIL agents-mirror "$bad"; fi
    if [ -x scripts/agents.sh ]; then
        if scripts/agents.sh check >/dev/null 2>&1; then say ok agents-generated "generated agent files match their source"; else say FAIL agents-generated "run scripts/agents.sh gen (scripts/agents.sh check says what differs)"; fi
    fi
    # the module map and the split CLAUDE.md files: every module is listed, and a CLAUDE.md that moved detail out links it
    bad=$(for m in $(modules); do n=$(basename "$m"); grep -q "($m/\|(\.\./$m/\|\.\./$m/" docs/MODULES.md 2>/dev/null || grep -q "$m/README.md" docs/MODULES.md 2>/dev/null || echo "$n"; done | tr '\n' ' ')
    if [ -z "$bad" ]; then say ok module-map "docs/MODULES.md lists every plugin and app"; else say FAIL module-map "not in docs/MODULES.md: $bad"; fi
    bad=$(for m in $(modules); do for f in "$m"/docs/*.md; do [ -f "$f" ] || continue; b=$(basename "$f"); grep -q "docs/$b" "$m/CLAUDE.md" || echo "$m:$b"; done; done | tr '\n' ' ')
    if [ -z "$bad" ]; then say ok module-detail "every module docs/*.md is linked from its CLAUDE.md"; else say FAIL module-detail "not linked: $bad"; fi
    bad=$(grep -oE '\.claude/skills/[a-z-]+' CLAUDE.md | sort -u | while read -r p; do [ -d "$p" ] || echo "$p"; done | tr '\n' ' ')
    if [ -z "$bad" ]; then say ok skills-exist "every skill the root CLAUDE.md names exists"; else say FAIL skills-exist "$bad"; fi

    # Antigravity skill pointer and CLAUDE.md context budget
    if [ -f .agents/skills.json ]; then
        bad=$(python3 -I -c '
import json, os, sys
data = json.load(open(".agents/skills.json"))
missing = [e["path"] for e in data.get("entries", []) if not os.path.isdir(e.get("path", ""))]
if missing: print(" ".join(missing))
')
        if [ -z "$bad" ]; then say ok agents-skills-json ".agents/skills.json resolves for Antigravity"; else say FAIL agents-skills-json "missing skill path: $bad"; fi
    else
        say FAIL agents-skills-json ".agents/skills.json is missing"
    fi
    local claude_bytes
    claude_bytes=$(wc -c < CLAUDE.md | tr -d ' ')
    if [ "$claude_bytes" -le 8000 ]; then say ok claude-md-size "CLAUDE.md is $claude_bytes bytes (<= 8000)"; else say FAIL claude-md-size "CLAUDE.md is $claude_bytes bytes (> 8000): every session loads it, so move detail to docs/"; fi

    # the two chains: README.md owns the order; what an agent reads must say the same, and no plugin may be without a place
    bad=$(python3 -I scripts/chains.py 2>&1)
    if [ -z "$bad" ]; then say ok chains "every plugin has its place, the same in README.md, docs/MODULES.md, the skill and Olympus' prompts"; else say FAIL chains "$bad"; fi

    # the trademark notice: text only, no logo (docs/conventions.md, Licence and CI in detail)
    bad=$(git ls-files --cached --others --exclude-standard -- NOTICE.md README.md 'plugins/*/README.md' 'apps/*/README.md' | python3 -I -c '
import os, re, sys
sentence = "VST is a registered trademark of Steinberg Media Technologies GmbH."
if not os.path.isfile("NOTICE.md") or sentence not in open("NOTICE.md", encoding="utf-8").read(): print("NOTICE.md: lacks the sentence the owner of VST asks for")
for f in sys.stdin.read().split():
    if not os.path.isfile(f): continue
    text = open(f, encoding="utf-8").read()
    first = re.search(r"\bVST(.?)", text)
    if not first: continue
    if first.group(1) != "\u00ae": print("%s:%d: the first VST has no (R) sign" % (f, text.count("\n", 0, first.start()) + 1))
    if f != "NOTICE.md" and "NOTICE.md#trademarks)" not in text: print(f + ": no link to NOTICE.md#trademarks")
' 2>&1)
    if [ -z "$bad" ]; then say ok vst-notice "every README that names VST marks it and links the trademark notice"; else say FAIL vst-notice "$(echo "$bad" | head -12 | tr '\n' ';')"; fi

    # numbers and names in prose against the code
    bad=$(python3 -I scripts/claims.py 2>&1)
    if [ -z "$bad" ]; then say ok claims "the counts, roles, names, files and headings the documents give are the code's"; else say FAIL claims "$(echo "$bad" | head -12 | tr '\n' ';')"; fi

    # nothing that gives away a person or a machine
    bad=$(python3 -I scripts/private.py tree 2>&1); r=$?
    if [ "$r" = 0 ]; then say ok private "no file gives away a person or a machine (scripts/private.py)"; else say FAIL private "$(echo "$bad" | head -12 | tr '\n' ';')"; fi

    # one to-do list, and nothing to do written elsewhere
    bad=$(python3 -I scripts/todo.py check 2>&1)
    if [ -z "$bad" ]; then say ok todo "what is left to do is in docs/TODO.md alone, and this branch's work has its item"; else say FAIL todo "$(echo "$bad" | head -12 | tr '\n' ';')"; fi

    # every agent `route` can name is one that exists
    bad=$(sed -n '/^cmd_route/,/^}/p' scripts/facts.sh | grep -oE '"(repo|suite)-[a-z]+"' | tr -d '"' | sort -u | while read -r a; do [ -f ".claude/agents/$a.md" ] || echo "$a"; done | tr '\n' ' ')
    if [ -z "$bad" ]; then say ok route-agents "route names agents that exist"; else say FAIL route-agents "no such agent: $bad"; fi
}

# What a module lacks of the harness, one `module:part` a line. A function, since the bash of macOS cannot read a `case` inside $( ).
harness_gaps()
{
    local m n N t
    for m in $(modules); do
        n=$(basename "$m"); N="$(printf '%s' "$n" | cut -c1 | tr '[:lower:]' '[:upper:]')$(printf '%s' "$n" | cut -c2-)"
        grep -qE "(juce_add_console_app|add_executable) *\\((${N}Tests|${n}_tests)[ )]" "$m/CMakeLists.txt" || echo "$n:tests"
        grep -qE "juce_add_console_app *\\(${N}(UiCheck|DevTool|Smoke)[ )]" "$m/CMakeLists.txt" || echo "$n:ui"
        case "$m" in
            plugins/*)
                grep -qE "pantheon_add_host_check *\\(${N}[ )]|juce_add_console_app *\\(${N}HostCheck[ )]" "$m/CMakeLists.txt" || echo "$n:host"
                if [ "$n" = themis ]; then   # its workflow builds by itself, so it names each program
                    for t in ThemisSmoke Themis_VST3 ThemisHostCheck ThemisMcp; do grep -q "$t" .github/workflows/build.yml || echo "$n:ci-$t"; done
                elif grep -qE '^ +what:' ".github/workflows/$n.yml"; then
                    echo "$n:ci-what"        # a list of its own leaves out what is added to the default later
                fi ;;
            *)  grep -qE "juce_add_console_app *\\(${N}Mcp[ )]" "$m/CMakeLists.txt" || echo "$n:mcp" ;;
        esac
    done
}

cmd_suite()
{
    local m f bad
    # shared/ knows nothing of a plugin; a plugin or app never reaches into another one
    bad=$(grep -rnE '#include\s+["<][^">]*(plugins|apps)/' shared 2>/dev/null | head -5)
    if [ -z "$bad" ]; then say ok shared-independent "shared/ includes nothing from plugins/ or apps/"; else say FAIL shared-independent "$bad"; fi
    for m in $(modules); do
        bad=$(grep -rnE '#include\s+"[^"]*\.\./(\.\./)*(plugins|apps)/' "$m/Source" "$m/Tests" "$m/core" "$m/plugin" "$m/tests" 2>/dev/null | grep -v "$m" | head -3)
        [ -z "$bad" ] || say FAIL cross-module "$m: $(echo "$bad" | tr '\n' ' ')"
        bad=$(grep -rnE 'add_subdirectory\s*\([^)]*(plugins|apps)/' "$m/CMakeLists.txt" | head -2)
        [ -z "$bad" ] || say FAIL cross-module-cmake "$m: $bad"
    done
    bad=$(for m in plugins/*/; do grep -q 'pantheon_add_plugin_mcp(' "$m/CMakeLists.txt" || echo "$m"; done | tr '\n' ' ')
    if [ -z "$bad" ]; then say ok plugin-mcp "every plugin has its MCP server"; else say FAIL plugin-mcp "no pantheon_add_plugin_mcp in: $bad"; fi
    # what holds a module up: DSP tests, an editor check, the built plugin in a host, its server; and CI that runs them all
    bad=$(harness_gaps | tr '\n' ' ')
    grep -q 'default: check vst3 host mcp' .github/actions/checks/action.yml || bad="$bad checks/action.yml:default"
    if [ -z "$bad" ]; then say ok harness "every module has tests, an editor check, a host check (plugins) and an MCP server, and CI runs them"; else say FAIL harness "missing: $bad"; fi
    say ok dependency "checked: shared/ -> plugins|apps includes, module -> module includes and add_subdirectory"

    # who uses each shared header (by file name, itself or through another shared header, in its Source and Tests; Themis' are core, plugin and tests)
    echo "-- shared users (header: modules)"
    for f in $(git ls-files shared | grep -E '\.h$'); do
        local h users=""
        h=$(basename "$f")
        # and the shared headers that include it, and theirs: a plugin that includes PluginMain.h uses StemCheck.h too
        local names="$h" more
        while more=$(printf '%s\n%s\n' "$names" "$(git ls-files shared | grep '\.h$' | xargs grep -lE "#include.*[\"/]($(echo "$names" | paste -sd'|' - | sed 's/\./\\./g'))[\">]" 2>/dev/null | xargs -r -n1 basename)" | sed '/^$/d' | sort -u); [ "$more" != "$names" ]; do names="$more"; done
        for m in $(modules); do grep -rqF "$names" "$m/Source" "$m/Tests" "$m/core" "$m/plugin" "$m/tests" 2>/dev/null && users="$users $(basename "$m")"; done
        echo "${f#shared/}:${users:- (none)}"
    done

    echo "-- module conformity"
    for m in $(modules); do
        local pics embedded=0 total=0 cmake_name tests
        pics=$(ls "$m"/docs/*.png "$m"/docs/*.gif 2>/dev/null)
        for f in $pics; do total=$((total + 1)); grep -q "docs/$(basename "$f")" "$m/README.md" && embedded=$((embedded + 1)); done
        grep -q 'showcase.gif' "$m/README.md" || say FAIL readme-showcase "$m/README.md does not embed docs/showcase.gif"
        [ "$embedded" = "$total" ] || say FAIL docs-images "$m: $embedded of $total images embedded in README"
        grep -q '^## Build & develop' "$m/README.md" || say FAIL readme-build "$m/README.md has no '## Build & develop'"
        tests=$(git ls-files "$m/Tests/*.cpp" "$m/tests/*.cpp" 2>/dev/null | wc -l | tr -d ' ')
        echo "$(basename "$m"): $tests test files, $total images, CLAUDE.md $(wc -l < "$m/CLAUDE.md" | tr -d ' ') lines"
    done
}

cmd_module()
{
    local name="${1:-}" m=""
    [ -n "$name" ] || { echo "usage: scripts/facts.sh module <name>" >&2; exit 2; }
    for b in plugins apps; do [ -f "$b/$name/CMakeLists.txt" ] && m="$b/$name"; done
    [ -n "$m" ] || { echo "no plugin or app called '$name'" >&2; exit 2; }
    echo "module: $m ($(echo "$m" | cut -d/ -f1 | sed 's/s$//'))"
    echo "build: scripts/build.sh $name [check|tests|ui|tests=<group>|ui=<group>|snap|app|vst3|au|mcp|all]"
    echo "targets: $(grep -hoE '(add_executable|juce_add_[a-z_]+)\s*\(\s*[A-Za-z0-9_]+' "$m/CMakeLists.txt" | sed -E 's/.*\(\s*//' | sort -u | tr '\n' ' ')"
    local srcd="$m/Source" testd="$m/Tests"
    [ "$m" = "plugins/themis" ] && { srcd="$m/core $m/plugin"; testd="$m/tests"; }
    echo "source: $(git ls-files --cached --others --exclude-standard $srcd | wc -l | tr -d ' ') files, $(git ls-files --cached --others --exclude-standard $srcd | xargs cat 2>/dev/null | wc -l | tr -d ' ') lines; tests: $(git ls-files --cached --others --exclude-standard $testd | wc -l | tr -d ' ') files"
    local last
    last=$(grep -hoE '(// \[[0-9]{1,3}\]|"(\\n)?\[[0-9]{1,3}\])' $(git ls-files --cached --others --exclude-standard "$testd" | grep -E '\.(h|cpp)$') 2>/dev/null | grep -oE '[0-9]+' | sort -n | tail -1)
    echo "highest test group number: ${last:-none found}"
    echo "docs: $(ls "$m"/docs 2>/dev/null | tr '\n' ' ')"
    echo "shared used:$(for h in $(git ls-files shared | grep -E '\.h$'); do grep -rqF "${h#shared/*/include/}" $srcd 2>/dev/null && printf ' %s' "${h#shared/}"; done)"
    echo "recent: $(git log -3 --format='%h %s' -- "$m" | tr '\n' '|')"
    echo "-- $m/CLAUDE.md outline (line: heading) - read only the range you need"
    grep -nE '^#{1,3} ' "$m/CLAUDE.md" | head -30
    echo "-- $m/README.md outline"
    grep -nE '^#{1,3} ' "$m/README.md" | head -30
}

cmd_route()
{
    local base="${1:-}" files
    # the local main is often behind: comparing with it would name the owners of work that is already merged
    [ -n "$base" ] || { base=main; git rev-parse -q --verify refs/remotes/origin/main >/dev/null && base=origin/main; }
    files=$( { git diff --name-only "$base"... 2>/dev/null; git diff --name-only; git diff --name-only --cached; git ls-files --others --exclude-standard; } | sort -u | grep -v '^$')
    [ -n "$files" ] || { echo "no changed files against $base"; return 0; }
    echo "$files" | python3 -I -c '
import sys, collections
owners = collections.OrderedDict()
def add(a, f): owners.setdefault(a, []).append(f)
for f in sys.stdin.read().split("\n"):
    if not f: continue
    p = f.split("/")
    if p[0] in ("plugins", "apps") and len(p) > 2: add("module-owner " + p[1], f)
    elif p[0] == "shared": add("suite-shared", f)
    elif p[0] == ".github": add("repo-ci", f)
    elif p[0] in (".claude", ".agents") or f == "scripts/agents.sh" or f.startswith("scripts/agents/"): add("repo-agents", f)
    elif f in ("LICENSE", "NOTICE.md", "SECURITY.md", "CONTRIBUTING.md"): add("repo-license", f)
    elif p[0] in ("cmake", "scripts"): add("repo-structure", f)
    else: add("repo-docs", f)
for a, fs in owners.items(): print(a + ": " + " ".join(fs[:6]) + (" (+%d)" % (len(fs) - 6) if len(fs) > 6 else ""))
if any(a.startswith("module-owner ") for a in owners) and len([a for a in owners if a.startswith("module-owner ")]) > 1: print("also: suite-consistency (more than one module changed)")
'
}

case "${1:-}" in
    repo)   cmd_repo ;;
    suite)  cmd_suite ;;
    module) shift; cmd_module "${1:-}" ;;
    checks) shift; cmd_checks "${1:-}" ;;
    route)  shift; cmd_route "${1:-}" ;;
    *) sed -n '5,11p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 2 ;;
esac
