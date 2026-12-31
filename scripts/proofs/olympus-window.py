#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# What the window's checks go round, tried in the real window: a MIDI keyboard (a virtual port) that is connected after the start is switched
# on, heard and recorded, and the "Sounds I have" dialog is whole on the screen, stores on OK and Return, and changes nothing on Cancel and
# Escape (apps/olympus/Tests/WindowProbe.mm). Muted, macOS only, about fifteen seconds after the build; the dialog is seen for a moment.
#
#   scripts/proofs/olympus-window.py [<picture.png>]     also leaves a picture of the dialog there, for a person to look at
#
# Run by `scripts/todo.py prove` (its header says what the exit codes mean) or by hand. The window gets a home folder of its own, so the
# user's settings, log and projects are not touched. Leave the mouse off the dialog while it runs.
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "lib"))
from host import built

NOT_HERE = 77


def main(folder, picture):
    if sys.platform != "darwin":
        print("the virtual MIDI port and this window session are the Mac's")
        return NOT_HERE
    probe = built("apps/olympus", ["OlympusWindowProbe"], "OlympusWindowProbe_artefacts/Release/OlympusWindowProbe")
    try: r = subprocess.run([probe, folder] + picture, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", timeout=60, env=dict(os.environ, CFFIXED_USER_HOME=folder))
    except subprocess.TimeoutExpired as e:
        print((e.stdout or b"").decode(errors="replace")[-1500:] + "\nit froze: not done after 60 s")
        return 1
    print(r.stdout.strip())
    return r.returncode if r.returncode in (0, NOT_HERE) else 1


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="olympus-window-") as made: sys.exit(main(os.path.realpath(made), [os.path.abspath(p) for p in sys.argv[1:2]]))
