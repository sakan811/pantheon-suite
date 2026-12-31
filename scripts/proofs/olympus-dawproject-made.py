#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# That olympus-dawproject.py can be trusted with someone's songs: with files made here in the format's shape it passes a song with a warped clip,
# fader automation and a tempo change, says what a song leaves out, and finds the song whose mix is silent and the file that is no DAWproject.
# Each of its other checks is seen to fail with an answer of the server changed on the way (LIES), as a wrong import would give it.
#
# Run by `scripts/todo.py prove` (its header says what the exit codes mean) or by hand. It says nothing about what other programs really write.
import contextlib
import importlib.util
import io
import json
import math
import os
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "lib"))
from host import RATE, Server, save

PROOF = os.path.join(os.path.dirname(os.path.abspath(__file__)), "olympus-dawproject.py")
SONG = """<Project version="1.0"><Application name="Other"/><Transport><Tempo unit="bpm" value="120"/><TimeSignature numerator="4" denominator="4"/></Transport>
<Structure><Track contentType="audio" id="t1" name="Loop"><Channel role="regular"><Volume id="v1" unit="linear" value="0.8"/><Devices><Vst3Plugin name="Eq"/></Devices></Channel></Track>
<Track contentType="notes" id="t2" name="Keys"><Channel role="regular"><Volume value="1.0"/></Channel></Track></Structure>
<Arrangement timeUnit="beats"><TempoAutomation unit="bpm"><Point time="0" value="120"/><Point time="8" value="90"/></TempoAutomation><Lanes timeUnit="beats">
<Lanes track="t1"><Clips><Clip time="0" duration="4" contentTimeUnit="beats"><Warps contentTimeUnit="seconds" timeUnit="beats"><Audio duration="2"><File path="audio/a.wav"/></Audio><Warp time="0" contentTime="0"/><Warp time="4" contentTime="1.6"/></Warps></Clip></Clips>
<Points unit="linear"><Target parameter="v1"/><Point time="0" value="0.8"/><Point time="8" value="0.2"/></Points></Lanes>
<Lanes track="t2"><Clips><Clip time="8" duration="4"><Notes><Note time="0" duration="1" channel="0" key="60" vel="0.8"/></Notes></Clip></Clips></Lanes>
</Lanes><Markers><Marker time="8" name="Chorus"/></Markers></Arrangement></Project>"""


def song(path, xml, sound, folder):
    save(folder + "/a.wav", sound)
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("project.xml", xml)
        z.write(folder + "/a.wav", "audio/a.wav")


def proof(*folders):
    r = subprocess.run([sys.executable, "-I", PROOF] + list(folders), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", env={k: v for k, v in os.environ.items() if k != "OLYMPUS_DAWPROJECTS"})
    return r.returncode, r.stdout


def fewer(*reasons):
    """An import that says and holds one clip fewer, and names these reasons."""
    def lie(tool, arguments, data):
        if tool == "import_session" and "dry_run" not in arguments: data.update(clips=data["clips"] - 1, skipped=data["skipped"] + list(reasons))
        if tool == "project_info" and data["tracks"]: data["tracks"][0]["clips"] = []
    return lie


def changed(tool, change, when=lambda arguments, data: True):
    return lambda t, arguments, data: change(data) if t == tool and when(arguments, data) else None


real_import = lambda arguments, data: "dry_run" not in arguments
imported = lambda arguments, data: len(data["tracks"]) > 0
# what the server is made to say, and what the proof must say to it (None: it passes)
LIES = [(changed("import_session", lambda d: d.update(refused="no"), real_import), "its dry run is fine and its import is refused: no"),
        (changed("import_session", lambda d: d.update(clips=3), real_import), "3 clips, and the dry run said 2"),
        (changed("import_session", lambda d: d.pop("tracks"), real_import), "it stopped the check: KeyError"),
        (changed("import_session", lambda d: d.update(tracks=3), real_import), "3 tracks, and the dry run said 2"),
        (changed("import_session", lambda d: d.update(markers=0), real_import), "0 markers, and the dry run said 1"),
        (fewer(), "1 clips, and the dry run said 2, with 0 reasons"),
        (fewer("clip on 'Loop' shortened to the audio's end (1.000 s)"), "1 clips, and the dry run said 2, with 0 reasons"),
        (fewer("clip on 'Loop' starts after the end of its audio and was left out"), None),
        (changed("import_session", lambda d: d["skipped"].append("clip 'a' on 'Loop' (none of its audio is heard, left out)"), real_import), "2 clips, and the dry run said 2, with 1 reasons"),
        (changed("project_info", lambda d: d["markers"].clear(), imported), "the project holds 2 tracks, 2 clips and 0 markers"),
        (changed("project_info", lambda d: d["tempo"][0].update(bpm=100), imported), "it starts at 100 bpm"),
        (changed("project_info", lambda d: d["markers"].append({}), lambda a, d: d["undone"] and not d["tracks"]), "one undo does not take the import back: markers"),
        (changed("project_info", lambda d: [c.update(note_count=0) for t in d["tracks"] for c in t["midi_clips"]], imported), "the file has notes, and none came in"),
        (changed("export_mix", lambda d: d.update(refused="no")), "it does not render: no"),
        (changed("undo", lambda d: sys.exit("the server ended")), "the server ended")]


def lied(folder, own, lie):
    """What the proof says of the folder with the server's answers changed by `lie`."""
    spec = importlib.util.spec_from_file_location("dawproject", PROOF)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)

    class Lying(Server):
        undone = False

        def rpc(self, method, params):
            answer = super().rpc(method, params)
            if method != "tools/call" or answer["result"].get("isError"): return answer
            tool, text = params["name"], answer["result"]["content"][0]
            self.undone = self.undone or tool == "undo"
            try: data = json.loads(text["text"])
            except ValueError: data = {}
            if tool == "project_info": data["undone"] = self.undone
            lie(tool, params["arguments"], data)
            text["text"] = json.dumps(data)
            return {"error": {"message": data["refused"]}} if "refused" in data else answer

    module.Server = Lying
    os.makedirs(own)
    with contextlib.redirect_stdout(io.StringIO()) as said: code = module.main(folder, None, own)
    return code, said.getvalue()


def main(folder):
    good, bad, empty, quiet, mixes = (folder + "/" + n for n in ("good", "bad", "empty", "quiet", "mixes"))
    for f in (good + "/album", bad, empty, quiet, mixes): os.makedirs(f)
    tone = [0.3 * math.sin(2 * math.pi * 220 * i / RATE) for i in range(2 * RATE)]
    note = '<Note time="0" duration="1" channel="0" key="60" vel="0.8"/>'
    song(good + "/album/one song.DAWproject", SONG, tone, folder)
    # a clip as it is, without warps: most clips of a song are so. It is in a linked folder, beside a file that a Mac leaves next to each one
    linked = folder + "/linked"
    os.makedirs(linked)
    i, j = SONG.index("<Warps"), SONG.index("</Warps>") + len("</Warps>")
    song(linked + "/loud.dawproject", SONG[:i] + '<Audio duration="2"><File path="audio/a.wav"/></Audio>' + SONG[j:], tone, folder)
    os.symlink(linked, bad + "/linked")
    os.symlink(bad, linked + "/round")
    os.makedirs(bad + "/.Trashes")
    for hidden in ("/._quiet.dawproject", "/.Trashes/old.dawproject"):
        with open(bad + hidden, "w") as f: f.write("not a song")
    song(bad + "/quiet.dawproject", SONG.replace(note, ""), [0.0] * (2 * RATE), folder)
    with open(bad + "/text.dawproject", "w") as f: f.write("not a zip")
    # songs that are silent because they say so: every track muted, every fader or its curve down, and nothing but a note clip without notes
    song(quiet + "/muted.dawproject", SONG.replace('unit="linear" value="0.8"/>', 'unit="linear" value="0.8"/><Mute value="true"/>').replace('<Volume value="1.0"/>', '<Volume value="1.0"/><Mute value="true"/>'), tone, folder)
    song(quiet + "/down.dawproject", SONG.replace('time="0" value="0.8"', 'time="0" value="0"').replace('time="8" value="0.2"', 'time="8" value="0"').replace('<Volume value="1.0"/>', '<Volume value="0"/>'), tone, folder)
    i, j = SONG.index('<Lanes track="t1">'), SONG.index('<Lanes track="t2">')
    song(quiet + "/noteless.dawproject", (SONG[:i] + SONG[j:]).replace(note, ""), tone, folder)
    with open(mixes + "/01 one song.wav", "w") as f: f.write("mine")
    before = {p: open(p, "rb").read() for p in (good + "/album/one song.DAWproject", linked + "/loud.dawproject", mixes + "/01 one song.wav")}

    wrong = []
    code, said = proof(good, mixes)
    if code or any(s not in said for s in ("2 tracks, 2 clips, 1 markers, 1 audio files", "1 notes, 1 stretched clips, 2 tempo points from 120 bpm, 2 fader and pan points", "left out: plugins on 'Loop'", "1 of them gave a mix")):
        wrong.append("a good song does not pass, or not with what it holds and leaves out: %d, %s" % (code, said[-700:]))
    if sorted(os.listdir(mixes)) != ["01 one song (2).wav", "01 one song.wav"]: wrong.append("the mix is not beside the file that was there: %s" % os.listdir(mixes))
    code, said = proof(bad)
    last = said.rstrip().split("\n")[-1]
    if code != 1 or "2 of 3 songs are wrong" not in last or "quiet: its mix is silent" not in last or "text: not read" not in last or "loud" in last or "1 notes, 0 stretched clips" not in said: wrong.append("a silent song and a file that is no song are not told from a good one: %d, %s" % (code, said[-700:]))
    code, said = proof(quiet)
    if code or said.count("LOOK: not rendered") != 3 or "0 of them gave a mix" not in said: wrong.append("songs that are muted, have their faders down or hold no note are not said to be so: %d, %s" % (code, said[-700:]))
    if proof(good, good + "/mixes")[0] != 1: wrong.append("it takes a folder for the mixes inside the songs' folder")
    if proof(bad, linked + "/mixes")[0] != 1 or os.path.exists(linked + "/mixes"): wrong.append("it takes a folder for the mixes inside a folder that the songs' folder links to")
    for f in ([empty], []):
        if proof(*f)[0] != 77: wrong.append("with nothing to look at it does not say so")
    for n, (lie, expected) in enumerate(LIES):
        code, said = lied(good, "%s/lie%d" % (folder, n), lie)
        if code != (1 if expected else 0) or (expected or "") not in said: wrong.append("a wrong answer of the server is not found (%s): %d, %s" % (expected or "none expected", code, said[-500:]))
    if any(open(p, "rb").read() != b for p, b in before.items()) or os.listdir(good) != ["album"] or os.listdir(good + "/album") != ["one song.DAWproject"]: wrong.append("the songs' folder or a file that was there was changed")
    print("; ".join(wrong) or "olympus-dawproject passes a made song with a warp, a fader curve and a tempo change, names what it leaves out, and finds a silent song, a file that is none and %d wrong answers of the server" % sum(e is not None for _, e in LIES))
    return 1 if wrong else 0


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="olympus-proof-") as made: sys.exit(main(made))
