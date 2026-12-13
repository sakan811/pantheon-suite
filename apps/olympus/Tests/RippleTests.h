// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [97] Ripple edits (P4 slice 2): ripple delete and ripple move. The later audio and MIDI clips of the named tracks shift by the same amount;
// a clip that starts inside the edited span stays; the clip's own track takes part only when named or the list is empty. Beat-locked clips keep
// their beat, a dry run changes nothing, one undo step restores every track, and each refusal changes nothing. The MCP arguments are checked too.
namespace ripplecheck
{
inline juce::String startsOf (const olympus::Session& s)
{
    juce::String out;
    for (const auto& tr : s.tracks)
    {
        for (const auto& c : tr->clips)
            out += juce::String (c.start) + ",";
        for (const auto& mc : tr->midiClips)
            out += "m" + juce::String (mc.start) + ",";
        out += "|";
    }
    return out;
}

// Track 0: a clip at 0 (48000 long, from the file), then clips at 48000 (24000 long, deleted by the checks), 60000 (12000) and 96000 (24000).
// Track 1: a clip at 0 and one at 96000. Track 2: a MIDI clip at 100000 (1000 long). Track 3: a clip at 0 and one at 96000 (never named).
inline void buildLayout (olympus::Session& s, olympus::Editor& ed, const juce::File& y, juce::String& err)
{
    s.addTrack (y, "A", err);
    s.addTrack (y, "B", err);
    ed.addMidiTrack ("M");
    s.addTrack (y, "D", err);
    ed.addClip (0, y, 48000, 0, 24000, err);
    ed.addClip (0, y, 60000, 0, 12000, err);
    ed.addClip (0, y, 96000, 0, 24000, err);
    ed.addClip (1, y, 96000, 0, 24000, err);
    ed.addMidiClip (2, 100000, 1000, "m", err);
    ed.addClip (3, y, 96000, 0, 24000, err);
}
} // namespace ripplecheck

inline void rippleChecks()
{
    using namespace ripplecheck;
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[97] Ripple edits: a ripple delete moves the later audio and MIDI clips of the named tracks by the clip's length, keeps an overlapping earlier clip and leaves an unnamed track; a ripple move both ways shifts the clips after the old end and clamps at 0; a beat-locked clip keeps its beat; a dry run changes nothing (no undo step, not dirty); one undo and redo restore every track; each refusal (bad track or clip, duplicate or unknown track, bus, frozen track) changes nothing; the MCP arguments ripple, ripple_tracks and dry_run, with their refusals\n");
    tempFolder().getChildFile ("ripple").createDirectory();
    juce::String err;
    const auto y = makeWav ("ripple/y.wav", 48000.0, 2, 48000, 0.5f, 440.0);

    // 1. a ripple delete with the own track and two more named: 96000 -> 72000 on track 0, track 1 and the MIDI clip; 60000 stays
    {
        Session s;
        Editor ed (s);
        buildLayout (s, ed, y, err);
        std::vector<Editor::RippleMove> moves;
        test::check (ed.rippleDeleteClip (0, 1, { 0, 1, 2 }, false, moves, err) && s.tracks[0]->clips.size() == 3 && s.tracks[0]->clips[1].start == 60000
                         && s.tracks[0]->clips[2].start == 72000 && s.tracks[1]->clips[1].start == 72000 && s.tracks[2]->midiClips[0].start == 76000,
                     "a ripple delete of the 24000-sample clip at 48000 moves the clip at 96000 to 72000 on its own track, the audio clip on track 1 and the MIDI clip (100000 to 76000); the clip at 60000 that overlaps the deleted one stays");
        test::check (s.tracks[0]->clips[0].start == 0 && s.tracks[1]->clips[0].start == 0 && s.tracks[3]->clips[1].start == 96000,
                     "the clip at 0 on each track stays, and the unnamed track 3 does not move");
        test::check (moves.size() == 3 && moves[0].track == 0 && moves[0].kind == "clip" && moves[0].index == 3 && moves[0].from == 96000 && moves[0].to == 72000
                         && moves[1].track == 1 && moves[1].kind == "clip" && moves[1].index == 1 && moves[1].from == 96000 && moves[1].to == 72000
                         && moves[2].track == 2 && moves[2].kind == "midi_clip" && moves[2].index == 0 && moves[2].from == 100000 && moves[2].to == 76000,
                     "the moves list each shifted clip once: track, kind, index before the edit, and its start from and to, in samples");
    }

    // 2. the own track left out of the named list: its clip at 96000 stays, the others still move
    {
        Session s;
        Editor ed (s);
        buildLayout (s, ed, y, err);
        std::vector<Editor::RippleMove> moves;
        test::check (ed.rippleDeleteClip (0, 1, { 1, 2 }, false, moves, err) && s.tracks[0]->clips[2].start == 96000 && s.tracks[1]->clips[1].start == 72000
                         && s.tracks[2]->midiClips[0].start == 76000 && s.tracks[3]->clips[1].start == 96000 && moves.size() == 2,
                     "a ripple delete that names tracks 1 and 2 leaves the clip's own track as it is (its clip at 96000 stays), and moves only the two named tracks");
    }

    // 3. a dry run: the moves are listed, the session, its undo label and its dirty flag are as they were
    {
        Session s;
        Editor ed (s);
        buildLayout (s, ed, y, err);
        const auto before = startsOf (s);
        const auto label = ed.undoLabel();
        s.dirty = false;
        std::vector<Editor::RippleMove> moves;
        test::check (ed.rippleDeleteClip (0, 1, { 0, 1, 2 }, true, moves, err) && moves.size() == 3 && moves[2].to == 76000 && startsOf (s) == before
                         && ed.undoLabel() == label && ! s.dirty,
                     "a dry run lists the three moves and changes no clip, adds no undo step and leaves the session clean");
    }

    // 4. one undo puts back every track the ripple moved, one redo does it again
    {
        Session s;
        Editor ed (s);
        buildLayout (s, ed, y, err);
        const auto before = startsOf (s);
        const auto label = ed.undoLabel();
        std::vector<Editor::RippleMove> moves;
        ed.rippleDeleteClip (0, 1, { 0, 1, 2 }, false, moves, err);
        const auto after = startsOf (s);
        test::check (ed.undoLabel() == "Ripple delete clip" && ed.undo() && startsOf (s) == before && ed.undoLabel() == label,
                     "one undo of a ripple delete restores the deleted clip and every moved clip on every track");
        test::check (ed.redo() && startsOf (s) == after && ed.undoLabel() == "Ripple delete clip", "one redo applies the ripple again");
    }

    // 5. a beat-locked clip on a named track keeps its lock and lands on its beat (120 bpm: one beat is 24000 samples; 96000 is beat 4)
    {
        Session s;
        Editor ed (s);
        s.addTrack (y, "A", err);
        s.addTrack (y, "B", err);
        ed.addClip (0, y, 48000, 0, 24000, err);
        ed.addClip (1, y, 96000, 0, 24000, err);
        test::check (ed.setClipLock (1, 1, true, err) && s.tracks[1]->clips[1].beatLocked && s.tracks[1]->clips[1].start == 96000,
                     "the clip at 96000 on track 1 is beat-locked where it sits");
        std::vector<Editor::RippleMove> moves;
        test::check (ed.rippleDeleteClip (0, 1, { 1 }, false, moves, err) && s.tracks[1]->clips[1].start == 72000 && s.tracks[1]->clips[1].beatLocked,
                     "a ripple delete of one beat moves the locked clip to 72000 (beat 3) and keeps the lock");
    }

    // 6. ripple move both ways: later on, the clips after the old end (48000) move by +100000; back to 0, the ones after 148000 come back
    {
        Session s;
        Editor ed (s);
        s.addTrack (y, "A", err);
        s.addTrack (y, "B", err);
        ed.addClip (0, y, 48000, 0, 24000, err);  // track 0 clip 1: starts at the moved clip's old end
        ed.addClip (0, y, 40000, 0, 4000, err);   // track 0 clip 2: starts inside the moved clip's span, stays
        ed.addClip (1, y, 60000, 0, 1000, err);   // track 1 clip 1
        std::vector<Editor::RippleMove> moves;
        test::check (ed.rippleMoveClip (0, 0, 100000, { 0, 1 }, false, moves, err) && s.tracks[0]->clips[0].start == 100000
                         && s.tracks[0]->clips[1].start == 148000 && s.tracks[0]->clips[2].start == 40000 && s.tracks[1]->clips[1].start == 160000
                         && moves.size() == 2 && moves[0].from == 48000 && moves[0].to == 148000 && moves[1].from == 60000 && moves[1].to == 160000,
                     "a ripple move later by 100000 shifts the clips that start at or after 48000 on the named tracks; the clip at 40000 stays");
        const auto mid = startsOf (s);
        test::check (ed.rippleMoveClip (0, 0, 0, { 0, 1 }, false, moves, err) && s.tracks[0]->clips[0].start == 0 && s.tracks[0]->clips[1].start == 48000
                         && s.tracks[1]->clips[1].start == 60000 && s.tracks[0]->clips[2].start == 40000 && moves.size() == 2 && moves[0].from == 148000
                         && moves[0].to == 48000,
                     "a ripple move back to 0 brings the clips that start at or after the old end (148000) back by 100000");
        test::check (ed.undo() && startsOf (s) == mid, "one undo reverts the second ripple move alone");
    }

    // 7. refusals: each changes nothing and gives its reason
    {
        Session s;
        Editor ed (s);
        buildLayout (s, ed, y, err);
        const int bus = ed.addBusTrack ("Bus", err);
        test::check (ed.freezeTrack (3, tempFolder().getChildFile ("ripple/frozen.wav"), err), "track 3 is frozen for the refusal checks");
        const auto before = startsOf (s);
        const auto label = ed.undoLabel();
        std::vector<Editor::RippleMove> moves;
        const auto refused = [&] (auto call, const char* why) {
            err = {};
            const bool ok = call();
            return ! ok && err.contains (why) && startsOf (s) == before && ed.undoLabel() == label && moves.empty();
        };
        test::check (refused ([&] { return ed.rippleDeleteClip (7, 0, {}, false, moves, err); }, "No track 7"), "a ripple delete from a track that is not there is refused");
        test::check (refused ([&] { return ed.rippleDeleteClip (0, 9, {}, false, moves, err); }, "No clip 9"), "a ripple delete of a clip that is not there is refused");
        test::check (refused ([&] { return ed.rippleDeleteClip (0, 1, { 1, bus }, false, moves, err); }, "bus"), "a bus among the ripple tracks is refused");
        test::check (refused ([&] { return ed.rippleDeleteClip (0, 1, { 1, 1 }, false, moves, err); }, "listed twice"), "a duplicate track in the ripple tracks is refused");
        test::check (refused ([&] { return ed.rippleDeleteClip (0, 1, { 7 }, false, moves, err); }, "No track 7"), "an unknown track in the ripple tracks is refused");
        test::check (refused ([&] { return ed.rippleDeleteClip (0, 1, { 3 }, false, moves, err); }, "frozen"), "a frozen track among the ripple tracks is refused");
        test::check (refused ([&] { return ed.rippleMoveClip (0, 1, 5000, { 1, 1 }, false, moves, err); }, "listed twice"), "a ripple move with a duplicate track is refused");
        test::check (refused ([&] { return ed.rippleMoveClip (0, 9, 5000, {}, false, moves, err); }, "No clip 9"), "a ripple move of a clip that is not there is refused");

        test::check (ed.freezeTrack (0, tempFolder().getChildFile ("ripple/frozen-own.wav"), err), "track 0, the clip's own, is frozen");
        const auto frozenLabel = ed.undoLabel();
        const auto refusedOwn = [&] (auto call) {
            err = {};
            return ! call() && err.contains ("frozen") && startsOf (s) == before && ed.undoLabel() == frozenLabel && moves.empty();
        };
        test::check (refusedOwn ([&] { return ed.rippleDeleteClip (0, 1, {}, false, moves, err); }), "a ripple delete on a frozen own track is refused");
        test::check (refusedOwn ([&] { return ed.rippleDeleteClip (0, 1, { 1 }, false, moves, err); }),
                     "a ripple delete from a frozen track is refused when the list names only other tracks");
        test::check (refusedOwn ([&] { return ed.rippleMoveClip (0, 1, 5000, {}, false, moves, err); }), "a ripple move on a frozen own track is refused");
    }

    // 8. the MCP arguments: a dry run, a real delete, and the refusals of ripple_tracks and dry_run without ripple and of a ripple move to another track
    {
        Session s;
        Editor ed (s);
        buildLayout (s, ed, y, err);
        olympus::McpServer server (s);
        const auto before = startsOf (s);
        const auto dry = toolJson (toolCall (server, "delete_clip", "{\"track\":0,\"clip\":1,\"ripple\":true,\"ripple_tracks\":[0,1,2],\"dry_run\":true}"));
        test::check (! (bool) dry["isError"] && (bool) dry["dry_run"] && dry["moves"].getArray() != nullptr && dry["moves"].getArray()->size() == 3
                         && startsOf (s) == before,
                     "delete_clip with ripple and dry_run lists the three moves, says dry_run, and changes nothing");
        test::check ((bool) toolCall (server, "delete_clip", "{\"track\":0,\"clip\":1,\"ripple_tracks\":[1]}")["isError"]
                         && (bool) toolCall (server, "delete_clip", "{\"track\":0,\"clip\":1,\"dry_run\":true}")["isError"]
                         && (bool) toolCall (server, "delete_clip", "{\"track\":0,\"clip\":1,\"ripple\":\"yes\"}")["isError"] && startsOf (s) == before,
                     "ripple_tracks or dry_run without ripple, and a ripple that is not true or false, are isError and change nothing");
        test::check ((bool) toolCall (server, "move_clip", "{\"track\":0,\"clip\":0,\"ripple\":true,\"to_track\":3,\"start_seconds\":1}")["isError"] && startsOf (s) == before,
                     "a ripple move to another track is isError and changes nothing");
        const auto real = toolJson (toolCall (server, "delete_clip", "{\"track\":0,\"clip\":1,\"ripple\":true,\"ripple_tracks\":[0,1,2]}"));
        test::check (! (bool) real["isError"] && real["moves"].getArray() != nullptr && real["moves"].getArray()->size() == 3 && s.tracks[1]->clips[1].start == 72000
                         && s.tracks[2]->midiClips[0].start == 76000,
                     "delete_clip with ripple applies the moves and returns them with the session");
    }
}
