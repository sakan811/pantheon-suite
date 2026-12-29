#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Ducking with the suite's real plugins, measured: a chord under a compressor that a kick on another track keys, with a 192 ms late equaliser
# first on the chord and then on the kick. It must duck within a few milliseconds of the kick, the same with either one late, and the same in a
# render, frozen, and as the device gets it in real time.
#
# Run by `scripts/todo.py prove` (its header says what the exit codes mean) or by hand. It first builds what it uses from the source as it is
# (`scripts/build.sh --fast`): the server, the playback probe, Iris and Hera. It works in a temporary folder with settings of its own and opens
# no audio device. Where the suite is installed too, the server may load that copy of a plugin. No numpy: only what Python has.
import array
import json
import math
import os
import re
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LATE = 9216                                 # samples: the equaliser in linear phase at 48 kHz
RATE, SECONDS, HALF = 48000, 4, 2 * 48000   # two seconds with the chord late, then two with the key late
MOST_ONSET = 3                              # ms after the kick begins
KICKS = (0.5, 1.0, 1.5)                     # in each half


def built(folder, targets, path):
    """The program or plugin at `path` in the module's build folder, brought up to date."""
    r = subprocess.run([ROOT + "/scripts/build.sh", "--fast", os.path.basename(folder)] + targets, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    if r.returncode: raise SystemExit(r.stdout[-1500:] + "\n%s does not build" % folder)
    return os.path.join(ROOT, folder, "build-fast", path)


def save(path, x):
    data = array.array("f", (v for s in x for v in (s, s))).tobytes()
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 3, 2, RATE, RATE * 8, 8, 32) + b"data" + struct.pack("<I", len(data)) + data)


def load(path):
    """The left channel of a 32-bit float stereo file."""
    with open(path, "rb") as f: b = f.read()
    at = 12
    while b[at:at + 4] != b"data": at += 8 + (lambda n: n + n % 2)(struct.unpack("<I", b[at + 4:at + 8])[0])
    size = struct.unpack("<I", b[at + 4:at + 8])[0]
    return array.array("f", b[at + 8:at + 8 + size // 8 * 8])[::2]


def level(x, a, b): return 10 * math.log10(sum(v * v for v in x[int(a * RATE):int(b * RATE)]) / ((b - a) * RATE) + 1e-20)


def below(x, reference, start=0):
    """How far the difference of the two is under the reference, in dB."""
    n = min(len(x), len(reference))
    power = sum(v * v for v in reference[start:n])
    return 10 * math.log10((power + 1e-20) / (sum((a - b) ** 2 for a, b in zip(x[start:n], reference[start:n])) + 1e-20))


def main(folder):
    targets = ["OlympusMcp", "OlympusPlaybackProbe"]
    server, probe = [built("apps/olympus", targets, "%s_artefacts/Release/%s" % (t, t)) for t in targets]
    plugins = [os.path.dirname(built("plugins/" + n.split()[0].lower(), ["vst3"], "%s_artefacts/Release/VST3/%s.vst3" % (n.split()[0], n))) for n in ("Iris Prism", "Hera Bond")]
    chord = [0.05 * sum(math.sin(2 * math.pi * f * i / RATE) for f in (220, 277.18, 329.63)) * min(1, i / 480, (HALF - i) / 480) for i in range(HALF)]
    kick = [0.0] * HALF
    for at in KICKS:
        for i in range(int(0.15 * RATE)): kick[int(at * RATE) + i] = 0.8 * math.sin(2 * math.pi * 60 * i / RATE) * math.exp(-i / RATE * 20)
    save(folder + "/chord.wav", chord)
    save(folder + "/kick.wav", kick)

    with open(folder + "/log.txt", "wb") as log:
        p = subprocess.Popen([server], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, env=dict(os.environ, OLYMPUS_SETTINGS=folder + "/settings.xml", OLYMPUS_PLUGIN_PATH=";".join(plugins)))

        def rpc(method, params):
            p.stdin.write((json.dumps({"jsonrpc": "2.0", "id": 1, "method": method, "params": params}) + "\n").encode())
            p.stdin.flush()
            for line in p.stdout:
                if (m := json.loads(line)).get("id") == 1: return m
            raise SystemExit("the server ended at %s" % method)

        def call(tool, **arguments):
            m = rpc("tools/call", {"name": tool, "arguments": arguments})
            if "error" in m or m["result"].get("isError"): raise SystemExit("%s: %s" % (tool, json.dumps(m)[:500]))

        try:
            rpc("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "proof", "version": "1"}})
            call("new_project", name="Ducking", discard=True)

            def track(name, file, at, late):
                call("add_track", name=name, kind="audio", empty=True)
                call("add_clip", track=name, file=folder + "/" + file, start_seconds=at)
                if late:
                    call("add_plugin", track=name, plugin="Iris Prism")
                    call("set_parameter", track=name, slot="0", parameter="Phase", value=1.0)
            for part, at, late_chord in (("A", 0, True), ("B", 2, False)):
                track("Kick " + part, "kick.wav", at, not late_chord)
                track("Chord " + part, "chord.wav", at, late_chord)
                slot = "1" if late_chord else "0"
                call("add_plugin", track="Chord " + part, plugin="Hera Bond")
                call("load_preset", track="Chord " + part, slot=slot, preset="Sidechain Duck")
                call("route_sidechain", track="Chord " + part, slot=slot, source="Kick " + part)
            call("save_project", path=folder + "/ducking.olympus")
            call("render_stems", folder=folder + "/live", bits=32)
            for part in "AB": call("set_track", track="Chord " + part, frozen=True)
            call("render_stems", folder=folder + "/frozen", bits=32)
        finally:
            p.stdin.close()
            try: p.wait(20)
            except subprocess.TimeoutExpired: p.kill()

    def stem(where, name): return load(next(os.path.join(where, f) for f in sorted(os.listdir(where)) if name in f))
    bad, said, chords, onsets = [], [], [], []
    for part, at, what in (("A", 0, "the chord late"), ("B", 2, "the key late")):
        live, frozen = stem(folder + "/live", "Chord " + part), stem(folder + "/frozen", "Chord " + part)
        chords.append(live[at * RATE:(at + 2) * RATE])
        for k in KICKS:
            before, after = level(live, at + k - 0.02, at + k - 0.002), level(live, at + k + 0.03, at + k + 0.06)
            open_ = level(live, at + 0.3, at + 0.4)
            if before < open_ - 3: bad.append("%s: it ducks before the kick at %.1f s (%.1f dB)" % (what, at + k, before - open_))
            if after > before - 6: bad.append("%s: it does not duck at the kick at %.1f s (%.1f dB)" % (what, at + k, after - before))
            # the first moment the chord is 3 dB under what it was, by its ratio to the file it plays
            def gain(ms): return level(chords[-1], k + (ms - 0.5) / 1000, k + (ms + 0.5) / 1000) - level(chord, k + (ms - 0.5) / 1000, k + (ms + 0.5) / 1000)
            onset = next((ms for ms in range(-40, 60) if gain(ms) < gain(-60) - 3), 99)
            onsets.append(onset)
            if not 0 <= onset <= MOST_ONSET: bad.append("%s: the ducking begins %d ms from the kick at %.1f s" % (what, onset, at + k))
        same = below(frozen, live)
        said.append("%s: %.0f dB down at the kick, frozen equal to %.0f dB" % (what, before - after, same))
        if same < 80: bad.append("%s: frozen and rendered differ (%.0f dB below)" % (what, same))

    alike = below(chords[1], chords[0])
    said.append("begins %d to %d ms after the kick, and alike with either one late to %.0f dB" % (min(onsets), max(onsets), alike))
    if alike < 80: bad.append("the ducking differs with what is late (%.0f dB below)" % alike)

    # as the device gets it. The machine may miss a block when it is busy: that says nothing about the ducking, so it is tried again.
    mix = load(folder + "/live/mix.wav")
    for _ in range(3):
        r = subprocess.run([probe, folder + "/ducking.olympus", ";".join(plugins), str(SECONDS + 1), "512", str(RATE), "0", "-1", folder + "/device.wav"], capture_output=True, text=True, errors="replace")
        missed = re.search(r"lock missed: (\d+)", r.stdout)
        if r.returncode or not missed: raise SystemExit("the playback did not run:\n" + r.stdout[-800:] + r.stderr[-400:])
        if missed[1] == "0": break
    else:
        print("the machine is too busy to play without a missed block: run it again later")
        sys.exit(77)
    latency = {name: int(n) for name, n in re.findall(r"^after playing: (.*) latency=(\d+)$", r.stdout, re.M)}
    if latency != {"Kick A": 0, "Chord A": LATE, "Kick B": LATE, "Chord B": 0}: bad.append("not late where it should be: %s" % latency)
    device = load(folder + "/device.wav")
    middle = mix[RATE // 2:RATE // 2 + 2400]                 # where the first kick falls: finds how late the device is
    def error(late): return sum((device[RATE // 2 + late + i] - middle[i]) ** 2 for i in range(2400))
    late = min(range(LATE, LATE + 1025), key=error)   # everything waits for the latest track, and the start takes a block or two
    # after the fade of the start
    heard = below(device[late:], mix, RATE // 10)
    said.append("in real time %.1f ms late and equal to the render to %.0f dB" % (1000 * late / RATE, heard))
    if heard < 60: bad.append("real time and render differ (%.0f dB below)" % heard)
    print("; ".join(bad or said))
    return 1 if bad else 0


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="olympus-proof-") as made: sys.exit(main(made))
