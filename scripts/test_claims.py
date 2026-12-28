#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Tests claims.py: puts one fault at a time into a copy in memory of a real document or source, and expects that fault to be found and no other;
# and expects nothing for the wording that is allowed. Writes nothing. CI runs it (.github/workflows/repo.yml).
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
import claims

base = claims.Repo()
fails = 0


def expect(what, found, *wanted):
    """One finding for each of `wanted`, containing it, and no more."""
    global fails
    good = len(found) == len(wanted) and all(any(w in f for f in found) for w in wanted)
    print(("ok   " if good else "FAIL ") + what + ("" if good else ": " + ("; ".join(found) or "nothing found")))
    fails += not good


def added(path, text): return claims.static(claims.Repo({path: base.read(path) + "\n" + text + "\n"}, base))


def changed(path, old, new):
    if old not in base.read(path): return ["the test is out of date: %s has no %r" % (path, old)]
    return claims.static(claims.Repo({path: base.read(path).replace(old, new, 1)}, base))


tools, presets, plugins = len(claims.tool_names(base, "olympus")), len(claims.preset_names(base, "selene")), sum(d.startswith("plugins/") for d in base.modules.values())
echo = len(claims.preset_names(base, "echo"))
invariants, selene = "apps/olympus/docs/INVARIANTS.md", "plugins/selene/README.md"

expect("the repository as it is", claims.static(base))
expect("a wrong number of tools", added(invariants, "keep the %d tools in step" % (tools - 8)), "says %d tools, the code of olympus has %d" % (tools - 8, tools))
expect("... as '9-tool'", added("README.md", "Olympus has a 9-tool MCP server"), "says 9 tools")
expect("... in code quotes", added(invariants, "has `9` tools"), "says 9 tools")
expect("... of the plugins' servers", added("shared/mcp/CLAUDE.md", "the 9 tools of a server"), "says 9 tools")
expect("the right number", added(invariants, "all %d tools" % tools))
expect("a number of nobody's tools", added("docs/STATUS.md", "It has 9 tools."), "does not say of which module")
expect("a part, as a word", added(invariants, "nine tools do this"))
expect("a limit is no count", added(invariants, "`≤ 64` plugins and 5 plugins/chain"))
expect("a wrong number of presets", added(selene, "%d presets" % (presets + 1)), "says %d presets" % (presets + 1))
expect("a preset taken out of the code", changed("plugins/echo/Source/Presets.h", '        { "Vocal Slap",', '        // { "Vocal Slap",'), "says %d presets, the code of echo has %d" % (echo, echo - 1))
expect("a wrong number of plugins", added("README.md", "%d plugins" % (plugins + 1)), "says %d plugins, the repository has %d" % (plugins + 1, plugins))
expect("a tool no document names", changed("apps/olympus/Source/Mcp/ToolList.cpp", 'tool ("list_plugins"', 'tool ("new_tool"'), "does not name the tools new_tool")
expect("a role that differs", changed("docs/MODULES.md", "| True-peak limiter:", "| A limiter:"), "the role of Aegis Ceiling")
expect("a heading that is not there", added("docs/STATUS.md", "[x](MODULES.md#no-such-heading)"), "no heading #no-such-heading")
expect("a heading that is", added("docs/STATUS.md", "[x](MODULES.md#how-the-modules-connect)"))
expect("a file that is not there", added(invariants, "`NoSuchFile.h`"), "there is no file NoSuchFile.h")
expect("a file in the wrong folder", added(invariants, "`shared/dsp/BandLink.h`"), "there is no file shared/dsp/BandLink.h")
expect("a function that is not there", added(invariants, "`Session::noSuchFunction()`"), "is called Session::noSuchFunction()")
expect("a test group that is not there", added(invariants, "Tests [999]"), "no test group [999]")
expect("a module build.sh does not know", added("docs/STATUS.md", "`scripts/build.sh zeus check`"), "build.sh knows no module zeus")

for text in ("(**99** presets)", "99 Presets", "99  presets", "**99 presets**"): expect("a wrong number written " + text, added(selene, text), "says 99 presets")
for text in ("9 VST3 plugins", "9 audio plugins", "9 effect plugins"): expect("a wrong number of " + text[2:], added("README.md", text), "says 9 plugins")
expect("a number of parameters outside the module", added("README.md", "Selene has 43 parameters."), "only the running plugin knows")
expect("another module, linked", added(invariants, "[Selene](../../../plugins/selene/README.md) has %d presets" % presets))
expect("a module's own number, another linked after it", added(invariants, "All %d tools work with [Aegis](../../../plugins/aegis/README.md)" % tools))
expect("... with a wrong number", added(invariants, "[Selene](../../../plugins/selene/README.md) has 99 presets"), "the code of selene has %d" % presets)
expect("a preset renamed in the code only", changed("plugins/echo/Source/Presets.h", '{ "Dub Feedback",', '{ "Dub Chamber",'), "does not name the presets Dub Chamber")
expect("a wrong group later in a list", added(invariants, "Tests [1] [999], `[998]` and [997]"), "[999]", "[998]", "[997]")
expect("a function with arguments that is not there", added(invariants, "`Session::noSuchFunction (int)`"), "is called Session::noSuchFunction")
expect("build.sh in a sentence", added("docs/STATUS.md", "run scripts/build.sh for every module"))

names = sorted(claims.tool_names(base, "olympus"))
expect("a server as the source says", claims.compare_live(base, "olympus", names))
expect("a server with a tool twice", claims.compare_live(base, "olympus", names[:-1] + names[:1]), "lists a tool twice", "differ in " + names[-1])
own, parameters = sorted(claims.tool_names(base, "selene")), next(n for f, _, _, n, k in claims.numbers(base, ("parameter",)) if f == selene)
said = sum(f.startswith("plugins/selene/") for f, _, _, _, k in claims.numbers(base, ("parameter",)))
expect("a plugin as the source says", claims.compare_live(base, "selene", own, [0] * parameters, claims.preset_names(base, "selene")))
expect("a plugin with one parameter more", claims.compare_live(base, "selene", own, [0] * (parameters + 1), claims.preset_names(base, "selene")), *["the running server has %d" % (parameters + 1)] * said)
sys.exit(1 if fails else 0)
