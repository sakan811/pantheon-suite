#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Checks that the mixing and the mastering chain are the same wherever they are written, and that no plugin is without a place. README.md owns
# them (its diagram, then its tables); docs/MODULES.md, the olympus-mix-master skill and the prompts of Olympus' MCP server follow. Run by
# `scripts/facts.sh repo` from the root of the repository; prints what differs, nothing when all agree.
import glob
import re

read = lambda f: open(f, encoding="utf-8").read()
names = re.findall(r'"([^"]+)"', re.search(r"suiteNames\(\).*?\};", read("apps/olympus/Source/Catalog.h"), re.S).group(0))
readme = read("README.md")
nodes = re.findall(r'\["([^"·]+) · ([^<"]+)<br/>', readme)
master = [n for k, n in nodes if k.isdigit()]
mix = [n for k, n in nodes if re.fullmatch(r"M\d+", k)]
around = {n: k.lower() for k, n in nodes if k in ("Send", "Source")}
checks = [n for k, n in nodes if k == "Check"]
out = []
if [k for k, _ in nodes if k.isdigit()] != [str(i + 1) for i in range(len(master))] or [k for k, _ in nodes if k[0] == "M"] != ["M%d" % (i + 1) for i in range(len(mix))]:
    out.append("README.md: the stages are not numbered in order")
for n in names:
    if n not in master + mix + checks + list(around): out.append(n + " is in no chain of README.md")
for n in master + mix + checks + list(around):
    if n not in names: out.append("README.md names " + n + ", which suiteNames() lacks")
def section(title, level="###"):
    part = re.search("^" + level + " " + re.escape(title) + r"\n(.*?)(?=^##|\Z)", readme, re.S | re.M)
    return part.group(1) if part else ""
steps = lambda title: [(k, n) for k, n in re.findall(r"^\| ([^|]+?) \| ([^|]+?) \|", section(title), re.M) if k not in ("Step",) and k[0] != "-"]
if sorted(steps("Mixing chain")) != sorted(x for x in nodes if x[0][0] == "M" or x[0] in ("Send", "Source")) or [n for k, n in steps("Mixing chain") if k[0] == "M"] != mix: out.append("README.md: the table and the diagram of the mixing chain differ")
if steps("Mastering chain") != [(str(i + 1), n) for i, n in enumerate(master)] + [("Check", n) for n in checks]: out.append("README.md: the table and the diagram of the mastering chain differ")
synth = {m for f in glob.glob("plugins/*/CMakeLists.txt") if re.search(r"IS_SYNTH +TRUE", read(f)) for m in [f.split("/")[1]]}
for title, want in (("Effects", False), ("Instruments", True)):
    listed = re.findall(r"^\| \[[^\]]+\]\(plugins/([a-z]+)/", section(title), re.M)
    if sorted(listed) != sorted(p for p in (f.split("/")[1] for f in glob.glob("plugins/*/CMakeLists.txt")) if (p in synth) == want): out.append("README.md: " + title + " does not list each of its plugins once")
skill = read(".claude/skills/olympus-mix-master/SKILL.md")
for title, want in (("Pantheon Mixing Chain", mix), ("Pantheon Mastering Chain", master)):
    part = re.search(r"^## " + re.escape(title) + r"\n(.*?)(?=^## |\Z)", skill, re.S | re.M)
    if not part or re.findall(r"^\d+\. `([^`]+)`", part.group(1), re.M) != want: out.append("the olympus-mix-master skill differs in: " + title)
    if title == "Pantheon Mixing Chain" and part and {n: k.lower() for k, n in re.findall(r"^- (Send|Source): `([^`]+)`", part.group(1), re.M)} != around: out.append("the skill's sends and sources differ")
    if title == "Pantheon Mastering Chain" and part and re.findall(r"^- Check: `([^`]+)`", part.group(1), re.M) != checks: out.append("the skill's checks differ")
rows = {n: (a, b) for n, a, b in re.findall(r"^\| \[([^\]]+)\]\([^)]*\) \| plugin \| (\S+) \| (\S+) \|", read("docs/MODULES.md"), re.M)}
for n in names:
    want = (str(mix.index(n) + 1) if n in mix else around.get(n, "-"), str(master.index(n) + 1) if n in master else "check" if n in checks else "-")
    if rows.get(n) != want: out.append("docs/MODULES.md: %s is %s, not %s" % (n, rows.get(n), want))
server = read("apps/olympus/Source/Mcp/Server.cpp")
for prompt, want in (("mix_stems", mix + [n for n, k in around.items() if k == "send"]), ("master_mix", master + checks)):
    text = re.search(r'\{ "' + prompt + r'",(.*?)\" \},', server, re.S)
    text = text.group(1) if text else ""
    if sorted((n for n in names if n in text), key=text.index) != want: out.append("Olympus' prompt " + prompt + " differs")
if out:
    print("; ".join(out))
