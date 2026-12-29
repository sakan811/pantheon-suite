#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Parallel tracks on the machine's real output devices: ten tracks of low sines, each through two plugins of the suite, play while "Run tracks
# in parallel" is switched on and off and the device is changed. Nothing may break, freeze or be missed after a switch, and the last line says
# whether parallel is faster. It is muted and takes about half a minute (apps/olympus/Tests/DeviceProbe.cpp).
#
# Run by `scripts/todo.py prove` (its header says what the exit codes mean) or by hand. Do not use the machine for audio meanwhile.
import math
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "lib"))
from host import RATE, Server, built, save

TRACKS, SECONDS = 10, 60


def main(folder):
    targets = ["OlympusMcp", "OlympusDeviceProbe"]
    server, probe = [built("apps/olympus", targets, "%s_artefacts/Release/%s" % (t, t)) for t in targets]
    names = ("Hephaestus Forge", "Apollo Curve")   # not Iris or Hestia: their instances share state, so Olympus runs them one after another
    plugins = [os.path.dirname(built("plugins/" + n.split()[0].lower(), ["vst3"], "%s_artefacts/Release/VST3/%s.vst3" % (n.split()[0], n))) for n in names]
    second = [0.0] * RATE
    with Server(server, folder, plugins) as olympus:
        olympus.call("new_project", name="Device", discard=True)
        for t in range(TRACKS):
            for i in range(RATE): second[i] = 0.03 * math.sin(2 * math.pi * (60 + 10 * t) * i / RATE)   # whole periods in a second: it repeats without a step
            save(folder + "/%d.wav" % t, second * SECONDS)
            olympus.call("add_track", name="Tone %d" % t, kind="audio", empty=True)
            olympus.call("add_clip", track="Tone %d" % t, file=folder + "/%d.wav" % t, start_seconds=0)
            for n in names: olympus.call("add_plugin", track="Tone %d" % t, plugin=n)
        olympus.call("save_project", path=folder + "/device.olympus")
    try: r = subprocess.run([probe, folder + "/device.olympus", ";".join(plugins)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", timeout=150)
    except subprocess.TimeoutExpired as e:
        print((e.stdout or b"").decode(errors="replace")[-1500:] + "\nit froze: not done after 150 s")
        return 1
    print(r.stdout.strip())
    if r.returncode: return r.returncode
    faster = re.search(r"\(([\d.]+) times as fast\)\s*$", r.stdout)
    return 0 if faster and float(faster[1]) > 1 else 1


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="olympus-proof-") as made: sys.exit(main(made))
