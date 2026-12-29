#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# What a person was asked to try with the suite in a DAW, done by a program that loads each plugin as a DAW does, AU and VST3, and presses the
# controls of its window (apps/olympus/Tests/DawProbe.mm): undo of a preset, an A/B switch and a pasted reference; a session with a reference
# saved, closed and opened; another sample rate, and the reference's file moved away; presets of one's own; a preset whose file is gone. What a
# window says about a missing file is read from its picture. About a minute after the builds.
#
# Run by `scripts/todo.py prove` (its header says what the exit codes mean) or by hand. macOS only. It builds what it uses from the source as
# it is (`scripts/build.sh --fast`), installs nothing, and gives each run a home folder of its own, so the user's presets are not touched.
import concurrent.futures
import glob
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "lib"))
from host import ROOT, built

NOT_HERE = 77
CHECKS = {
    "apollo": ("undo", "reference"),
    "iris": ("undo", "reference"),
    "hermes": ("reference", "rate"),
    "themis": ("rate", "presets"),
    "harmonia": ("presets",),
    "hephaestus": ("gone",),
}
FORMATS = {"AU": "component", "VST3": "vst3"}
# What must be readable in the picture a check leaves, letters and digits only: the reader sees no difference between some signs.
READ = {("hermes", "missing.png"): "filenotfound", ("themis", "missing.png"): "cantplayreference", ("hephaestus", "gone.png"): "filegone"}
LONG_NAME = "apresetnamethatisaslongasitgets"


def run(command, seconds, **env):
    """The exit code and the output; a program that hangs is ended, and that is a failure."""
    try: r = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", timeout=seconds, env=dict(os.environ, **env))
    except subprocess.TimeoutExpired as e: return 1, (e.stdout or b"").decode(errors="replace") + "\nnot done after %d s" % seconds
    return r.returncode, r.stdout


def one(probe, plugin, kind, folder):
    """Every check of one plugin in one format: what is wrong with it, or nothing, and how many checks passed."""
    bundle = glob.glob("%s/plugins/%s/build-fast/*_artefacts/Release/%s/*.%s" % (ROOT, plugin, kind, FORMATS[kind]))
    if len(bundle) != 1: return ["%s: %d built bundles" % (kind, len(bundle))], 0
    work = "%s/%s-%s" % (folder, plugin, kind)
    os.makedirs(work + "/home")
    code, said = run([probe, bundle[0], work, *CHECKS[plugin]], 90, CFFIXED_USER_HOME=work + "/home")
    wrong = [l.strip() for l in said.splitlines() if "[FAIL]" in l]
    if code and not wrong: wrong = [said.strip()[-400:]]
    # every check it was asked for reported something, and it came to its end
    if not wrong and ("DAW PROBE PASSED" not in said or any(not re.search(r": %s\n +\[PASS\]" % c, said) for c in CHECKS[plugin])): wrong = ["it did not run every check: " + said.strip()[-300:]]
    if wrong: return wrong, said.count("[PASS]")
    for (name, picture), wanted in READ.items():
        if name != plugin: continue
        code, words = run([probe, "read", work + "/" + picture], 120)
        seen = re.sub(r"[^a-z0-9]", "", words.lower())
        for w in [wanted] + [LONG_NAME] * (picture == "gone.png"):
            if code or w not in seen: wrong.append("%s does not say '%s', but: %s" % (picture, w, " ".join(words.split())[-300:]))
    return wrong, said.count("[PASS]")


def main(folder):
    if sys.platform != "darwin":
        print("Audio Units and this way of pressing the controls are the Mac's")
        return NOT_HERE
    probe = built("apps/olympus", ["OlympusDawProbe"], "OlympusDawProbe_artefacts/Release/OlympusDawProbe")
    for plugin in CHECKS: built("plugins/" + plugin, ["vst3", "au"], "")
    wrong = passed = 0
    jobs = [(plugin, kind) for plugin in CHECKS for kind in FORMATS]
    with concurrent.futures.ThreadPoolExecutor(max(2, (os.cpu_count() or 4) // 2)) as pool:
        for (plugin, kind), (bad, good) in zip(jobs, pool.map(lambda j: one(probe, *j, folder), jobs)):
            print("%-10s %-4s %s: %s" % (plugin, kind, " ".join(CHECKS[plugin]), "; ".join(bad) or "%d checks passed" % good))
            wrong += len(bad)
            passed += good
    print("%s, each as AU and VST3: %d checks passed, %d wrong" % (", ".join(p.capitalize() for p in CHECKS), passed, wrong))
    return 1 if wrong else 0


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="suite-daw-") as made: sys.exit(main(made))
