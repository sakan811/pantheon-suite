#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# The animation in Hermes' README keeps the red of the true-peak alarm that its caption names: a GIF has 256 colours, and a palette chosen badly turns it mauve.
#
# Run by `scripts/todo.py prove` (its header says what the exit codes mean) or by hand, after `scripts/showcase.sh hermes`. It needs ffmpeg and takes a
# second. The last frame of docs/showcase.gif and docs/screenshot.png show the same window in the same state, so they must hold as much red
# (to a tenth, for the dither). One frame is enough: the whole animation has one palette.
import os
import shutil
import subprocess
import sys

NOT_HERE = 77
DOCS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "plugins", "hermes", "docs")


def red(name):
    """How many pixels of the picture's last frame are red: not the mauve of the readings, which has much blue in it."""
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", os.path.join(DOCS, name), "-vf", "scale=840:-1:flags=lanczos", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
                         stdout=subprocess.PIPE, check=True).stdout
    size = 840 * 525 * 3
    if not raw or len(raw) % size: sys.exit("%s is not of the shape this proof knows (840 x 525 when scaled)" % name)
    last = raw[-size:]
    return sum(1 for i in range(0, size, 3) if last[i] > 150 and last[i + 1] < 90 and last[i + 2] < 90)


if not shutil.which("ffmpeg"):
    print("ffmpeg is not installed")
    sys.exit(NOT_HERE)
still, moving = red("screenshot.png"), red("showcase.gif")
print("red pixels: %d in the last frame of showcase.gif, %d in screenshot.png" % (moving, still))
sys.exit(0 if still > 50 and moving >= 0.9 * still else 1)
