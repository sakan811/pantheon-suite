#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# A preset of one's own, saved in the window of an AU of the suite, loaded by the server's `load_preset` into the AU: it must set
# every setting that the preset holds to what choosing it in the window sets. An AU numbers its parameters in its own way, so a VST3 proves nothing about it.
#
# Run by `scripts/todo.py prove` (its header says what the exit codes mean) or by hand. macOS only, about half a minute. The preset is saved in
# the AU built from the source as it is, by apps/olympus/Tests/DawProbe.mm; the server can only load an AU the system knows, so it loads the
# installed one, which may be older. Both have a home folder of their own: the user's presets and settings are neither read nor written.
import concurrent.futures
import glob
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "lib"))
from host import ROOT, Server, built

NOT_HERE = 77
PLUGINS = ("Apollo Curve", "Harmonia Pitch", "Hephaestus Forge", "Themis Verdict")


def one(server, probe, name, folder):
    """What is wrong with it, or None, and what was seen."""
    module, home = name.split()[0].lower(), folder + "/home"
    os.makedirs(home)
    au = glob.glob("%s/plugins/%s/build-fast/*_artefacts/Release/AU/*.component" % (ROOT, module))
    r = subprocess.run([probe, au[0], folder, "keep"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", timeout=90, env=dict(os.environ, CFFIXED_USER_HOME=home))
    if r.returncode: return "%s: the preset is not saved: %s" % (name, r.stdout[-400:]), ""
    with open(folder + "/kept.txt") as f: wanted = [(n, float(v), t) for n, v, t in (l.split("\t") for l in f.read().split("\n"))]
    with Server(server, folder, [], CFFIXED_USER_HOME=home) as olympus:
        olympus.call("new_project", name="Presets", discard=True)
        olympus.call("add_track", name="T", kind="audio", empty=True)
        olympus.call("add_plugin", track="T", plugin=name)
        where = dict(track="T", slot="0")
        if "Kept" not in olympus.call("list_presets", **where)["user_presets"]: return "%s: the server does not list the preset" % name, ""
        def settings(): return [(p["name"], p["value"], p["text"], p["steps"]) for p in olympus.call("list_parameters", **where)["parameters"]]
        fresh = settings()
        answer = olympus.call("load_preset", preset="Kept", user=True, **where)
        loaded = settings()
    # which kind the server found: the list of its scan, beside its settings
    kinds = set()
    for cache in glob.glob(folder + "/*.xml"):
        with open(cache) as f: kinds |= {m[1] for m in re.finditer(r'<PLUGIN\b[^>]*?format="([^"]*)"', f.read())}
    if kinds != {"AudioUnit"}: return "%s: the server did not load the AU: it found %s" % (name, sorted(kinds)), ""
    if [l[0] for l in loaded] != [w[0] for w in wanted]: return "%s: the installed AU has other parameters than the source: install it again" % name, ""
    # A choice or a switch is compared by what it says: it may hold a number between two choices, as a DAW wrote it, and be the same choice.
    other = ["%s is %s (%.4f), not %s (%.4f)" % (n, t, v, tw, w) for (n, v, t, steps), (_, w, tw) in zip(loaded, wanted)
             if n not in answer["not_in_preset"] and (t != tw if steps < 100 else abs(v - w) > 1e-4)]
    if len(answer["not_in_preset"]) * 4 > 3 * len(loaded): return "%s: the server found only %d of %d settings in the preset" % (name, len(loaded) - len(answer["not_in_preset"]), len(loaded)), ""
    moved = sum(abs(a[1] - b[1]) > 1e-4 for a, b in zip(fresh, loaded))
    if other or not moved: return "%s: %s" % (name, ", ".join(other[:8]) or "the preset moves nothing"), ""
    return None, "%s %d of %d" % (name, moved, len(loaded))


def main(folder):
    if sys.platform != "darwin":
        print("Audio Units are the Mac's")
        return NOT_HERE
    installed = [n for n in PLUGINS if any(os.path.isdir("%s/Library/Audio/Plug-Ins/Components/%s.component" % (h, n)) for h in ("", os.path.expanduser("~")))]
    if not installed:
        print("no AU of the suite is installed, and the server can load no other")
        return NOT_HERE
    targets = ["OlympusMcp", "OlympusDawProbe"]
    server, probe = [built("apps/olympus", targets, "%s_artefacts/Release/%s" % (t, t)) for t in targets]
    for n in installed: built("plugins/" + n.split()[0].lower(), ["au"], "")
    folders = {n: "%s/%s" % (folder, n.split()[0]) for n in installed}
    with concurrent.futures.ThreadPoolExecutor(4) as pool: results = list(pool.map(lambda n: one(server, probe, n, folders[n]), installed))
    bad = [b for b, _ in results if b]
    print("; ".join(bad or ["a preset saved in the AU's window and loaded by the server into the AU sets what choosing it in the window sets; settings moved: " + ", ".join(s for _, s in results)]))
    return 1 if bad else 0


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="olympus-proof-") as made: sys.exit(main(made))
