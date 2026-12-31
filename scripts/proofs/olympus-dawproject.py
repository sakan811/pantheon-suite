#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# The songs of a folder that another program wrote as .dawproject, each imported into an empty project: the import must bring what its dry run says
# (tracks, clips, markers, the first tempo), name a reason when it drops clips after all, render to sound, and go away with one undo. What was left
# out is listed, and so are the notes, stretched clips, tempo points and fader and pan points that came in: no dry run counts those, so compare them
# with the other program.
#
#   OLYMPUS_DAWPROJECTS=<folder> scripts/todo.py prove <id>     or: scripts/proofs/olympus-dawproject.py <folder> [<folder for the mixes>]
#
# Folders below it are looked into as well. The songs are only read: the audio goes into a temporary folder, and so do the mixes when no folder is
# given for them. A mix never replaces a file. It cannot tell whether a clip is at the right place or sounds right: listen to the mixes beside the
# other program's own.
import json
import os
import shutil
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "lib"))
from host import Server, built

NOT_HERE = 77
SILENT = -90        # dB, the loudest sample of a mix
FADER_DOWN = -60    # dB: a track that never gets above this need not be heard


def refusal(answer):
    """What a tool said when it refused, or None."""
    if "error" in answer: return answer["error"].get("message", "refused")
    return answer["result"]["content"][0].get("text", "refused") if answer["result"].get("isError") else None


def lanes(olympus, track):
    """The track's automation with all of its points: one call gives only so many."""
    found = olympus.call("get_automation", track=track["index"])["lanes"]
    for l in found:
        while len(l["points"]) < l["point_count"]:
            l["points"] += olympus.call("get_automation", track=track["index"], target=l["target"], offset=len(l["points"]))["lanes"][0]["points"]
    return found


def meant_to_sound(track, its_lanes):
    """Whether the song itself lets the track be heard: not muted, with audio or a note in it, and its fader (or the curve that moves it) not down
    all the time."""
    if track["mute"] or not (track["clips"] or any(c["note_count"] for c in track["midi_clips"])): return False
    curve = [p[5] for l in its_lanes if l["target"] == "volume" and l["enabled"] for p in l["points"]]   # the sixth column is the point in dB
    return max(curve or [track["gain_db"]]) > FADER_DOWN


def notes_written(song):
    """Whether the song's timeline has a note; its scenes, which are not imported, do not count."""
    with zipfile.ZipFile(song) as z: return b"<Note " in z.read("project.xml").split(b"<Scenes")[0]


def free(path):
    """The path, or with a number when a file is there already."""
    stem, end = os.path.splitext(path)
    n = 2
    while os.path.lexists(path): path, n = "%s (%d)%s" % (stem, n, end), n + 1
    return path


def one(olympus, song, folder, mixes, name):
    """What is wrong with the song, what to print about it, and whether a mix with sound was made."""
    olympus.call("new_project", name="Import", discard=True)
    before = olympus.call("project_info")
    answer = olympus.rpc("tools/call", {"name": "import_session", "arguments": {"path": song, "dry_run": True}})
    if why := refusal(answer): return ["not read: " + why], [], False
    said = json.loads(answer["result"]["content"][0]["text"])
    answer = olympus.rpc("tools/call", {"name": "import_session", "arguments": {"path": song, "audio_folder": folder + "/audio"}})
    if why := refusal(answer): return ["its dry run is fine and its import is refused: " + why], [], False
    made = json.loads(answer["result"]["content"][0]["text"])
    wrong = ["%d %s, and the dry run said %d" % (made[k], k, said[k]) for k in ("tracks", "markers") if made[k] != said[k]]

    # only an import reads the audio, so it may drop a clip that the dry run counted, but it names each reason. One line can stand for several clips
    # of the same name, so more clips gone than lines is not wrong by itself: it is said, for a person to look at
    more = [s for s in made["skipped"] if s not in said["skipped"]]
    drops = [s for s in more if "left out" in s or s.startswith("and ")]
    gone = said["clips"] - made["clips"]
    if gone < 0 or (gone > 0 and not drops) or gone < len([s for s in drops if "left out" in s]): wrong.append("%d clips, and the dry run said %d, with %d reasons named" % (made["clips"], said["clips"], len(drops)))
    lines = ["LOOK: %d clips fewer than the dry run said, for the %d reasons below" % (gone, len(drops))] if drops and gone > len(drops) else []

    project = olympus.call("project_info")
    tracks = project["tracks"]
    held = sum(len(t["clips"]) + len(t["midi_clips"]) for t in tracks)
    if (len(tracks), held, len(project["markers"])) != (made["tracks"], made["clips"], made["markers"]):
        wrong.append("the project holds %d tracks, %d clips and %d markers, and the import said %d, %d and %d" % (len(tracks), held, len(project["markers"]), made["tracks"], made["clips"], made["markers"]))
    bpm = project["tempo"][0]["bpm"]
    if said["tempo_bpm"] and (not made["tempo_taken"] or abs(bpm - said["tempo_bpm"]) > 0.01): wrong.append("it starts at %g bpm, and the dry run said %g" % (bpm, said["tempo_bpm"]))
    # an empty note clip is a song's own silence, unless the notes were lost on the way
    note_clips = [c for t in tracks for c in t["midi_clips"]]
    if note_clips and not any(c["note_count"] for c in note_clips) and notes_written(song) and not any("note" in s for s in made["skipped"]): wrong.append("the file has notes, and none came in")
    curves = [lanes(olympus, t) for t in tracks]
    lines += ["%d tracks, %d clips, %d markers, %d audio files" % (made["tracks"], made["clips"], made["markers"], len(made["audio_files"])),
              "%d notes, %d stretched clips, %d tempo points from %g bpm, %d fader and pan points" % (sum(c["note_count"] for t in tracks for c in t["midi_clips"]),
              sum(c.get("stretch", 1) != 1 or c.get("warp_points", 0) > 0 for t in tracks for c in t["clips"]), len(project["tempo"]), bpm, sum(l["point_count"] for c in curves for l in c))]

    sounds = False
    if any(meant_to_sound(t, c) for t, c in zip(tracks, curves)):
        answer = olympus.rpc("tools/call", {"name": "export_mix", "arguments": {"folder": folder + "/mix", "profile": "float"}})
        if why := refusal(answer): wrong.append("it does not render: " + why)
        else:
            mix = json.loads(answer["result"]["content"][0]["text"])
            shutil.move(mix["files"][0]["file"], free("%s/%s.wav" % (mixes, name)))
            measured = mix["files"][0]["analysis"]
            sounds = measured["sample_peak_db"] >= SILENT
            if sounds: lines.append("%.1f s, %.1f LUFS, true peak %.1f dBTP" % (mix["seconds"], measured["integrated_lufs"], measured["true_peak_dbtp"]))
            else: wrong.append("its mix is silent")
    else: lines.append("LOOK: not rendered: no audio and no note came in, or each track with some is muted or has its fader down")
    lines += ["left out: " + s for s in said["skipped"]] + ["left out, known only after reading the audio: " + s for s in more]

    olympus.call("undo")
    after = olympus.call("project_info")
    if left := [k for k in ("tracks", "markers", "tempo", "meters") if after[k] != before[k]]: wrong.append("one undo does not take the import back: " + ", ".join(left))
    return wrong, lines, sounds


def songs_in(folder):
    """The .dawproject files, linked folders too, and the real path of each folder looked into (once each). A name with a dot first is hidden, a
    folder's too: a Mac leaves "._Song.dawproject" beside a song."""
    found, met = [], set()
    for at, below, files in os.walk(folder, followlinks=True):
        if (real := os.path.realpath(at)) in met:
            below.clear()
            continue
        met.add(real)
        below[:] = [b for b in below if not b.startswith(".")]
        found += [os.path.join(at, f) for f in files if f.lower().endswith(".dawproject") and not f.startswith(".")]
    return sorted(found), met


def main(songs_folder, mixes, folder):
    if not songs_folder or not os.path.isdir(songs_folder):
        print("no folder of songs: name it in OLYMPUS_DAWPROJECTS")
        return NOT_HERE
    songs_folder = os.path.abspath(songs_folder)
    songs, looked_into = songs_in(songs_folder)
    if not songs:
        print("no .dawproject in the folder")
        return NOT_HERE
    if mixes:
        if any(os.path.commonpath([f, os.path.realpath(mixes)]) == f for f in looked_into):
            print("the folder for the mixes is inside the songs' folder, which is only read: name another")
            return 1
        os.makedirs(mixes, exist_ok=True)
    program = built("apps/olympus", ["OlympusMcp"], "OlympusMcp_artefacts/Release/OlympusMcp")
    bad, heard = [], 0
    for n, song in enumerate(songs, 1):
        name = "%02d %s" % (n, os.path.splitext(os.path.basename(song))[0])
        own = "%s/%d" % (folder, n)
        os.makedirs(own)
        # a server for each song: one that ends, or a call that is refused, is that song's fault and not the next one's
        try:
            with Server(program, own, []) as olympus: wrong, lines, sounds = one(olympus, song, own, mixes or own, name)
        except (SystemExit, Exception) as e: wrong, lines, sounds = ["it stopped the check: %s: %s" % (type(e).__name__, e)], [], False
        heard += sounds
        print("\n".join(["%s: %s" % (name, "; ".join(wrong) or "as its dry run says")] + ["    " + l for l in lines]))
        if wrong: bad.append("%s: %s" % (name, "; ".join(wrong)))
    print("%d of %d songs are wrong: %s" % (len(bad), len(songs), " | ".join(bad)) if bad else "%d songs come in as their dry run says and go with one undo, and %d of them gave a mix with sound; what each left out is listed above" % (len(songs), heard))
    return 1 if bad else 0


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="olympus-proof-") as made:
        sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else os.environ.get("OLYMPUS_DAWPROJECTS"), os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else None, made))
