#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Checks what the documents say against the code, so that a number or a name in prose cannot go stale unseen. The code is the one source; a
# document may repeat a fact only where this script compares it. Prints one `path:line: what is wrong` a line, nothing when all agree.
#
#   scripts/claims.py                          from the source alone, about a second (run by `scripts/facts.sh repo`)
#   scripts/claims.py live <module> <server>   asks the built MCP server for its tools, parameters and presets, and compares the documents and the
#                                              source's own lists with its answers (run by `scripts/build.sh` for every server it builds)
#
# The rule for prose: a numeral before tools, presets, parameters, plugins, effects, instruments, apps or modules is the total ("12 tools").
# A part of them is written as a word ("two presets"). What this cannot decide (is a sentence true, is a measured number still right) is left
# to the module's tests and to the reviewers. scripts/test_claims.py puts each kind of fault in and expects it to be found.
import collections
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SELF = ("scripts/claims.py", "scripts/test_claims.py")
CODE = (".h", ".cpp", ".mm", ".py", ".sh", ".txt", ".cmake", ".yml", ".json")
# Names the documents use that are not this repository's: GitHub's own, and an example of a secret.
FOREIGN = {"api_key", "details_url", "pull_request_target", "subscribe_pr_activity"}


class Repo:
    """The tracked and new files. For the tests, `overlay` replaces a file's text in what `base` has read already."""

    def __init__(self, overlay=None, base=None):
        self.overlay = overlay or {}
        listed = subprocess.run(["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"], cwd=ROOT, capture_output=True, text=True, check=True).stdout
        self.files = sorted({f for f in listed.split("\0") if f and not f.startswith("third_party/") and os.path.isfile(os.path.join(ROOT, f))} | set(self.overlay))
        self.cache, self.word_cache = (base.cache, base.word_cache) if base else ({}, {})
        # the generated mirror and agents repeat scripts/agents/, and AGENTS.md is a link: a fault is reported once, where it is edited
        self.docs = [f for f in self.files if f.endswith(".md") and not f.startswith(".agents/plugins/") and not os.path.islink(os.path.join(ROOT, f))]
        self.modules = {f.split("/")[1]: "/".join(f.split("/")[:2]) for f in self.files if re.fullmatch(r"(plugins|apps)/[^/]+/CMakeLists\.txt", f)}

    def read(self, f):
        if f in self.overlay: return self.overlay[f]
        if f not in self.cache:
            with open(os.path.join(ROOT, f), encoding="utf-8", errors="replace") as h: self.cache[f] = h.read()
        return self.cache[f]

    def words(self, f):
        if f in self.overlay: return set(re.findall(r"\w+", self.overlay[f]))
        if f not in self.word_cache: self.word_cache[f] = set(re.findall(r"\w+", self.read(f)))
        return self.word_cache[f]

    def source(self, module):
        return [f for f in self.files if f.startswith(self.modules[module] + "/") and f.endswith((".h", ".cpp")) and not re.search(r"/[Tt]ests/", f)]


def tool_names(repo, module):
    """The names of a server's tools, from the `tool ("name"` that declares each."""
    declared = lambda f: re.findall(r'\btool \("([a-z_]+)"', repo.read(f))
    mcp = "shared/mcp/include/pantheon/mcp/"
    names = set(declared(mcp + "Harness.h"))   # every server has these
    own = "\n".join(repo.read(f) for f in repo.source(module))
    names |= set(re.findall(r'\btool \("([a-z_]+)"', own))
    if repo.modules[module].startswith("plugins/"): names |= set(declared(mcp + "PluginServer.h")) | set(declared(mcp + "FileChecks.h"))
    elif "checkStemsTool" in own: names |= set(declared(mcp + "FileChecks.h"))
    return names


def preset_names(repo, module):
    """The factory presets, in order: the entries of the list in the plugin's Presets.h."""
    f = next((f for f in repo.source(module) if f.endswith("/Presets.h")), None)
    body = re.search(r"\bpresets\(\)\s*\n\{(.*?)^\}", repo.read(f), re.S | re.M) if f else None
    return re.findall(r'(?:^ {8}|list \{ )\{ "([^"]+)",', body.group(1), re.M) if body else []


def owner(repo, path, line, said):
    """The module a sentence is about: the one whose folder it is in, else the only one the line names. A link to one module's folder before the number `said` goes before both."""
    linked = set(re.findall(r"\]\([^)]*(?:plugins|apps)/([a-z]+)/", re.split(r"(?<!\d)%d(?!\d)" % said, line)[0])) & set(repo.modules)
    if len(linked) == 1: return linked.pop()
    parts = path.split("/")
    if parts[0] in ("plugins", "apps") and len(parts) > 2: return parts[1]
    if path == "shared/mcp/CLAUDE.md" or "A plugin's server" in line: return "plugins"
    named = {m for m in repo.modules if re.search(r"\b" + m + r"\b", line, re.I)}
    return named.pop() if len(named) == 1 else None


def numbers(repo, kinds):
    """Every numeral that counts one of `kinds` in the documents: (path, line number, line, number, kind)."""
    pattern = re.compile(r"(?<![\w.,/:+–≤-])(?<!≤ )(?<!≤ [`*])(?<!≤ \*\*)[`*]{0,3}(\d+)[`*]{0,3}(?: +(?:(?:MCP|factory|standalone|VST3|audio|effect) +)?(" + "|".join(kinds) + r")s|-(" + "|".join(kinds) + r"))\b(?!/)", re.I)
    for f in repo.docs:
        for n, line in enumerate(repo.read(f).split("\n"), 1):
            for m in pattern.finditer(line): yield f, n, line, int(m.group(1)), (m.group(2) or m.group(3)).lower()


def check_counts(repo, out, live=None):
    """`live` is (module, {kind: number}) from a running server; without it the numbers come from the source."""
    for f, n, line, said, kind in numbers(repo, ("tool", "preset", "parameter")):
        m = owner(repo, f, line, said)
        if live:
            if m == live[0] or (m == "plugins" and repo.modules[live[0]].startswith("plugins/")):
                if kind in live[1] and live[1][kind] != said: out.append("%s:%d: says %d %ss, the running server has %d" % (f, n, said, kind, live[1][kind]))
            continue
        if m is None:
            out.append("%s:%d: '%d %ss' does not say of which module: name it, or leave the number out" % (f, n, said, kind)); continue
        if m == "plugins": m = min(k for k, d in repo.modules.items() if d.startswith("plugins/"))
        if kind == "parameter":
            # `live` compares it, and CI runs that only for a change in the module's own folder (or in what all of them share)
            if m == "plugins" or not f.startswith(repo.modules[m] + "/"): out.append("%s:%d: '%d parameters': only the running plugin knows, so say it in the module's own documents" % (f, n, said))
            continue
        real = {"tool": len(tool_names(repo, m)), "preset": len(preset_names(repo, m))}.get(kind)
        if real != said: out.append("%s:%d: says %d %ss, the code of %s has %d" % (f, n, said, kind, m, real))


def check_suite_counts(repo, out):
    plugins = [d for d in repo.modules.values() if d.startswith("plugins/")]
    synths = [d for d in plugins if re.search(r"IS_SYNTH +TRUE", repo.read(d + "/CMakeLists.txt"))]
    real = {"plugin": len(plugins), "instrument": len(synths), "effect": len(plugins) - len(synths), "app": len(repo.modules) - len(plugins), "module": len(repo.modules)}
    for f, n, _, said, kind in numbers(repo, tuple(real)):
        if said != real[kind]: out.append("%s:%d: says %d %ss, the repository has %d" % (f, n, said, kind, real[kind]))


def check_tools_described(repo, out):
    """Every tool of an app's server is named in the app's documents: MCP.md where there is one, else the README."""
    for m, d in repo.modules.items():
        if not d.startswith("apps/"): continue
        f = d + "/docs/MCP.md" if d + "/docs/MCP.md" in repo.docs else d + "/README.md"
        missing = [t for t in sorted(tool_names(repo, m)) if not re.search(r"(?<!\w)" + t + r"(?!\w)", repo.read(f))]
        if missing: out.append(f + ":1: does not name the tools " + ", ".join(missing))


def check_presets_listed(repo, out):
    """A README that lists the factory presets (names at least half of them) names every one; the plain starting point may be left out."""
    for m, d in repo.modules.items():
        presets, readme = [p for p in preset_names(repo, m) if p not in ("Init", "Default")], d + "/README.md"
        missing = [p for p in presets if p not in repo.read(readme)]
        if missing and len(missing) * 2 <= len(presets): out.append(readme + ":1: does not name the presets " + ", ".join(missing))


def check_roles(repo, out):
    """docs/MODULES.md repeats the root README's role of each module, word for word."""
    roles = dict(re.findall(r"^\| \[[^\]]+\]\(((?:plugins|apps)/[^)]*)\) \| (.+?)\.? \|", repo.read("README.md"), re.M))
    for n, line in enumerate(repo.read("docs/MODULES.md").split("\n"), 1):
        row = re.match(r"\| \[([^\]]+)\]\(\.\./([^)]*)\) \| \w+ \| \S+ \| \S+ \| (.+?) \|", line)
        if row and roles.get(row.group(2)) != row.group(3): out.append("docs/MODULES.md:%d: the role of %s is not the root README's" % (n, row.group(1)))


def anchors(text):
    seen, result = collections.Counter(), set()
    for h in re.findall(r"^#{1,6} +(.+?)\s*$", re.sub(r"^```.*?^```", "", text, flags=re.S | re.M), re.M):
        h = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", h).lower()
        a = re.sub(r"[^\w\- ]", "", h).strip().replace(" ", "-")
        result.add("%s-%d" % (a, seen[a]) if seen[a] else a); seen[a] += 1
    return result


def check_names(repo, out):
    """What a document points at exists: headings, files, functions and other names in code, numbered test groups, modules given to build.sh."""
    words = set()
    for f in repo.files:
        if f.endswith(CODE) and f not in SELF: words |= repo.words(f)
    paths = ["/" + f for f in repo.files]
    names = {os.path.basename(f) for f in repo.files}
    exists = lambda p: os.path.basename(p) in names and any(q.endswith("/" + p) for q in paths)
    identifier = re.compile(r"(?:\w+::)+\w+(?: ?\(\))?|[A-Za-z]\w* ?\(\)|k[A-Z]\w+|[a-z]+(?:_[a-z0-9]+)+|[A-Z][a-z]+(?:[A-Z][a-z]+)+|[a-z]+(?:[A-Z][a-z0-9]+)+")
    groups = {}
    for f in repo.docs:
        text = repo.read(f)
        lines = text.split("\n")
        module = f.split("/")[1] if f.startswith(("plugins/", "apps/")) and f.count("/") > 1 else None
        if module and module not in groups:
            tests = "\n".join(repo.read(t) for t in repo.files if re.match(re.escape(repo.modules[module]) + r"/[Tt]ests/.*\.(h|cpp)$", t))
            groups[module] = set(re.findall(r"\[(\d{1,3})\]", tests))
        fenced = False
        for n, line in enumerate(lines, 1):
            if line.lstrip().startswith("```"): fenced = not fenced
            where = "%s:%d: " % (f, n)
            for target, anchor in re.findall(r"\]\(([^)\s#]*)#([^)\s]+)\)", line):
                if re.match(r"[a-z]+:", target): continue
                g = os.path.normpath(os.path.join(os.path.dirname(f), target)) if target else f
                if g in repo.docs and anchor not in anchors(repo.read(g)): out.append(where + "no heading #%s in %s" % (anchor, g))
            for quoted in re.findall(r"`([^`]+)`", line):
                for p in re.findall(r"(?<![\w*<>/.{}-])((?:[\w-]+/)*[A-Za-z][\w-]*\.(?:h|cpp|mm|sh|py|cmake|yml))\b", quoted):
                    if not exists(p): out.append(where + "there is no file " + p)
                quoted = re.sub(r"^([\w:]+) ?\([^()]*\)$", r"\1()", quoted)   # a call with arguments: the name is looked up
                if identifier.fullmatch(quoted) and quoted not in FOREIGN and not all(w in words for w in re.findall(r"\w+", quoted)): out.append(where + "nothing in the code is called " + quoted)
            for name in re.findall(r"scripts/build\.sh (?:-v |--fast |--universal )*([a-z]+)\b", line if fenced else " ".join(re.findall(r"`[^`]+`", line))):
                if name not in repo.modules and name != "suite" and module != "harmonia": out.append(where + "build.sh knows no module " + name)
            if module and groups[module]:
                for run in re.findall(r"[Tt]ests?\s((?:`?\[\d{1,3}\]`?(?:,? and |,? to |, | )?)+)", line):
                    for g in re.findall(r"\d+", run):
                        if g not in groups[module]: out.append(where + "there is no test group [%s]" % g)


def static(repo):
    out = []
    for check in (check_counts, check_suite_counts, check_tools_described, check_presets_listed, check_roles, check_names): check(repo, out)
    return out


def ask(server, calls):
    """The answers of a server to `calls` (method, params), over its stdio."""
    messages = [{"jsonrpc": "2.0", "id": 0, "method": "initialize", "params": {"protocolVersion": "2024-11-05", "capabilities": {}, "clientInfo": {"name": "claims", "version": "1"}}},
                {"jsonrpc": "2.0", "method": "notifications/initialized"}]
    messages += [{"jsonrpc": "2.0", "id": i, "method": m, "params": p} for i, (m, p) in enumerate(calls, 1)]
    done = subprocess.run([server], input="".join(json.dumps(m) + "\n" for m in messages), capture_output=True, text=True, timeout=60)
    answers = {}
    for line in done.stdout.splitlines():
        try: answer = json.loads(line)
        except ValueError: continue
        answers[answer.get("id")] = answer.get("result")
    if any(not answers.get(i) for i in range(1, len(calls) + 1)): raise RuntimeError("the server did not answer (exit status %d)" % done.returncode)
    return [answers[i] for i in range(1, len(calls) + 1)]


def compare_live(repo, module, tools, parameters=None, presets=None):
    out, real = [], {"tool": len(tools)}
    where = repo.modules[module] + ":0: "
    if len(set(tools)) != len(tools): out.append(where + "the server lists a tool twice")
    differ = set(tools) ^ tool_names(repo, module)
    if differ: out.append(where + "tool_names() in scripts/claims.py and the running server differ in " + ", ".join(sorted(differ)))
    if parameters is not None: real["parameter"] = len(parameters)
    if presets is not None:
        real["preset"] = len(presets)
        if presets != preset_names(repo, module): out.append(where + "preset_names() in scripts/claims.py and the running server differ")
    check_counts(repo, out, (module, real))
    return out


def live(repo, module, server):
    if repo.modules[module].startswith("apps/"): return compare_live(repo, module, [t["name"] for t in ask(server, [("tools/list", {})])[0]["tools"]])
    call = lambda name: ("tools/call", {"name": name, "arguments": {}})
    tools, parameters, presets = ask(server, [("tools/list", {}), call("list_parameters"), call("list_presets")])
    content = lambda answer, key: json.loads(answer["content"][0]["text"])[key]
    return compare_live(repo, module, [t["name"] for t in tools["tools"]], content(parameters, "parameters"), [p["name"] for p in content(presets, "presets")])


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "live" and sys.argv[2] in Repo().modules:
        found = live(Repo(), sys.argv[2], sys.argv[3])
        print("\n".join(found) if found else "claims: the documents agree with the running server")
        sys.exit(1 if found else 0)
    if len(sys.argv) != 1: sys.exit("usage: scripts/claims.py [live <module> <server>]")
    print("\n".join(static(Repo())), end="")
