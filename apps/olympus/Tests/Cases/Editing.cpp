// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The Editor: clips, layers, groups, the clipboard and undo.

#include "../Support.h"

void clipChecks()
{
    std::printf ("[10] Clips: gain, fades, summing, offset and length, the pan law\n");
    Track t;
    Clip c;
    c.audio = constantAudio (1000, 0.5f);
    c.length = 1000;
    c.gainDb = -6.0f;
    c.fadeIn = 100;
    c.fadeOut = 200;
    t.clips.push_back (c);
    juce::AudioBuffer<float> dest (2, 1000);
    Session::mixClips (t, 0, 1000, dest, false, 0);
    const float g = juce::Decibels::decibelsToGain (-6.0f) * 0.5f;
    const auto at = [&dest] (int i) { return dest.getSample (0, i); };
    test::check (at (0) == 0.0f, "a clip starts from silence (its fade in)");
    test::check (close (at (50), 0.5 * g), test::fmt ("halfway through the fade in: %.5f, expected %.5f", at (50), 0.5 * g));
    test::check (close (at (100), g) && close (at (800), g), "full gain between the fades");
    test::check (close (at (900), 0.5 * g), "halfway through the fade out");
    test::check (close (at (999), g / 200.0), "and nearly silent at the last sample");

    Track u;
    Clip a;
    a.audio = constantAudio (100, 0.25f);
    a.length = 100;
    Clip b;
    b.audio = constantAudio (100, 0.5f);
    b.start = 50;
    b.length = 100;
    u.clips = { a, b };
    juce::AudioBuffer<float> sum (2, 200);
    Session::mixClips (u, 0, 200, sum, false, 0);
    test::check (close (sum.getSample (0, 25), 0.25) && close (sum.getSample (0, 75), 0.75) && close (sum.getSample (0, 125), 0.5) && sum.getSample (0, 160) == 0.0f,
                 "two overlapping clips sum, and each stops at its end");

    auto ramp = std::make_shared<juce::AudioBuffer<float>> (2, 1000);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 1000; ++i)
            ramp->setSample (ch, i, (float) i * 0.001f);
    Track v;
    Clip r;
    r.audio = ramp;
    r.start = 100;
    r.offset = 300;
    r.length = 50;
    v.clips.push_back (r);
    juce::AudioBuffer<float> window (2, 80);
    Session::mixClips (v, 90, 80, window, false, 0);
    test::check (window.getSample (0, 9) == 0.0f && close (window.getSample (0, 10), 0.3) && close (window.getSample (0, 59), 0.349) && window.getSample (0, 60) == 0.0f,
                 "a clip plays from its offset, for its own length, at its place on the timeline");

    float left = 0.0f, right = 0.0f;
    Session::panGains (0.0f, left, right);
    test::check (left == 1.0f && right == 1.0f, "centre: both sides unity");
    Session::panGains (-1.0f, left, right);
    test::check (left == 1.0f && right == 0.0f, "hard left: nothing in the right");
    Session::panGains (1.0f, left, right);
    test::check (left == 0.0f && right == 1.0f, "hard right: nothing in the left");
    Session::panGains (-0.5f, left, right);
    test::check (close (left, 1.0) && close (right, 0.5), "half left: the far side at half");

    tempFolder().getChildFile ("pan").createDirectory();
    Session p;
    juce::String err;
    p.addTrack (makeWav ("pan/sine.wav", 48000.0, 2, 48000, 0.5f, 1000.0), "Pan", err);
    p.tracks[0]->pan = -1.0f;
    juce::AudioBuffer<float> out (2, kBlockSize);
    p.processBlock (out, 0);
    test::check (out.getMagnitude (1, 0, kBlockSize) == 0.0f && out.getMagnitude (0, 0, kBlockSize) > 0.1f, "a hard-left track puts nothing in the right channel");
}

void poolChecks()
{
    std::printf ("[11] The audio pool: a file is read once and shared, clips, empty tracks\n");
    tempFolder().getChildFile ("pool").createDirectory();
    const auto wav = makeWav ("pool/shared.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    Session s;
    juce::String err;
    auto first = s.loadPooled (wav, err);
    auto second = s.loadPooled (wav, err);
    test::check (first != nullptr && first.get() == second.get(), "loading the same file twice gives one buffer");
    test::check (s.addTrack (wav, "Shared", err) && s.tracks[0]->clips[0].audio.get() == first.get(), "a track's clip uses the pooled buffer");
    const int index = s.addClip (0, wav, 1000, err);
    test::check (index == 1 && s.tracks[0]->clips[1].audio.get() == first.get() && s.tracks[0]->clips[1].start == 1000, "addClip appends a clip at its start, sharing the buffer");
    test::check (s.addClip (7, wav, 0, err) == -1 && err.isNotEmpty(), "a track that is not there is refused, with the reason");
    test::check (s.addClip (0, tempFolder().getChildFile ("pool/none.wav"), 0, err) == -1 && err.isNotEmpty(), "a file that is not there is refused, with the reason");
    test::check (s.addEmptyTrack ("Empty") == 1 && s.tracks[1]->clips.empty() && s.tracks[1]->length() == 0, "an empty track is valid");
    test::check (s.length() == 5800, "the session is as long as its last clip ends");
    s.prepare (false);
    juce::AudioBuffer<float> out (2, kBlockSize);
    s.processBlock (out, 0);
    test::check (s.endOfAudio() == 5800 && s.tracks[0]->length() == 5800, "endOfAudio is the same as length");
}

void markerChecks()
{
    std::printf ("[12] Markers: kept sorted, moved, removed\n");
    Session s;
    juce::String err;
    s.addMarker ("late", 300);
    s.addMarker ("early", 100);
    s.addMarker ("middle", 200);
    test::check (s.markers.size() == 3 && s.markers[0].name == "early" && s.markers[2].name == "late", "markers are kept sorted");
    test::check (s.moveMarker (0, 250, err) && s.markers[0].name == "middle" && s.markers[1].name == "early" && s.markers[1].start == 250,
                 "a moved marker is put back in order");
    test::check (s.removeMarker (1, err) && s.markers.size() == 2 && ! s.removeMarker (9, err) && err.isNotEmpty(), "a marker is removed; one that is not there is refused");
}

void editChecks()
{
    std::printf ("[19] Undo state: capture and restore, and a track count that changed is ignored\n");
    tempFolder().getChildFile ("edit").createDirectory();
    const auto wav = makeWav ("edit/e.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    Session s;
    juce::String err;
    s.addTrack (wav, "A", err);
    s.addTrack (wav, "B", err);
    const auto before = s.captureEdit();

    s.tracks[0]->clips[0].start = 5000;
    s.tracks[0]->gainDb = -4.0f;
    s.tracks[0]->pan = 0.5f;
    s.tracks[0]->mute = true;
    s.masterDb = -6.0f;
    s.addMarker ("m", 100);
    s.loopOn = true;
    s.loopEnd = 9000;
    s.tempo.setTempo (0.0, 90.0);
    const auto after = s.captureEdit();

    s.restoreEdit (before);
    test::check (s.tracks[0]->clips[0].start == 0 && close (s.tracks[0]->gainDb, 0.0) && close (s.tracks[0]->pan, 0.0) && ! s.tracks[0]->mute, "restore puts the clips and the mix back");
    test::check (close (s.masterDb, 0.0) && s.markers.empty() && ! s.loopOn && close (s.tempo.bpmAtBeat (0.0), 120.0), "and the master, markers, loop and tempo");
    s.restoreEdit (after);
    test::check (s.tracks[0]->clips[0].start == 5000 && s.tracks[0]->mute && s.markers.size() == 1 && s.loopOn && close (s.tempo.bpmAtBeat (0.0), 90.0), "restoring the later state works too");
    s.addEmptyTrack ("C");
    s.restoreEdit (before);
    test::check (s.tracks.size() == 3 && s.tracks[0]->clips[0].start == 5000, "a state from another number of tracks is ignored");
}

void splitChecks()
{
    std::printf ("[22] Editor: a split cuts the clip where asked, and its two pieces play what the clip played\n");
    tempFolder().getChildFile ("ed").createDirectory();
    const auto wav = makeWav ("ed/split.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    s.addTrack (wav, "S", err);
    s.tracks[0]->clips[0].start = 100;
    s.tracks[0]->clips[0].offset = 300;
    s.tracks[0]->clips[0].length = 600;
    const auto before = mixOf (s, 0, 0, 1000);
    Editor ed (s);
    const auto right = ed.splitClip (0, 0, 400, err);
    const auto& clips = s.tracks[0]->clips;
    test::check (right.track == 0 && right.clip == 1 && clips.size() == 2, "a split returns the right piece, placed after the left one");
    test::check (clips[0].start == 100 && clips[0].offset == 300 && clips[0].length == 300, "the left piece keeps the start and the offset");
    test::check (clips[1].start == 400 && clips[1].offset == 600 && clips[1].length == 300, "the right piece starts at the cut, at the place in the file where the cut falls");
    test::check (sameSamples (before, mixOf (s, 0, 0, 1000), 0, 1000), "the two pieces play exactly what the clip played");
    test::check (! ed.splitClip (0, 0, 100, err).valid() && ! ed.splitClip (0, 0, 700, err).valid() && err.isNotEmpty(), "a cut at the start or the end of a clip is refused, with the reason");
    test::check (! ed.splitClip (0, 9, 200, err).valid() && ! ed.splitClip (4, 0, 200, err).valid(), "a clip or a track that is not there is refused");

    Session f;
    f.addTrack (wav, "F", err);
    f.tracks[0]->clips[0].length = 1000;
    f.tracks[0]->clips[0].fadeIn = 100;
    f.tracks[0]->clips[0].fadeOut = 200;
    Editor fe (f);
    fe.splitClip (0, 0, 400, err);
    const auto& fc = f.tracks[0]->clips;
    test::check (fc[0].fadeIn == 100 && fc[0].fadeOut == 0 && fc[1].fadeIn == 0 && fc[1].fadeOut == 200, "the left piece keeps the fade in, the right piece the fade out");
}

void moveChecks()
{
    std::printf ("[23] Editor: moves (clamped at 0, to another track), duplicate and delete\n");
    tempFolder().getChildFile ("ed").createDirectory();
    const auto wav = makeWav ("ed/move.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    s.addTrack (wav, "A", err);
    s.addTrack (wav, "B", err);
    Editor ed (s);
    test::check (ed.moveClip (0, 0, -500, err) && s.tracks[0]->clips[0].start == 0, "a move before 0 is clamped to 0");
    test::check (ed.moveClip (0, 0, 2000, err) && s.tracks[0]->clips[0].start == 2000, "a clip moves along its track");
    test::check (! ed.moveClip (0, 5, 0, err) && err.isNotEmpty(), "a clip that is not there is refused, with the reason");
    const auto moved = ed.moveClipToTrack (0, 0, 1, 700, err);
    test::check (moved.track == 1 && moved.clip == 1 && s.tracks[0]->clips.empty() && s.tracks[1]->clips[1].start == 700, "a clip goes to another track, appended at its end");
    test::check (s.tracks[1]->clips[1].audio == s.tracks[1]->clips[0].audio, "and keeps its audio");
    test::check (! ed.moveClipToTrack (1, 0, 9, 0, err).valid(), "a track that is not there is refused");
    const auto copy = ed.duplicateClip (1, 0, err);
    test::check (copy.valid() && copy.clip == 2 && s.tracks[1]->clips[2].start == 4800 && s.tracks[1]->clips[2].length == 4800, "a duplicate is placed right after the original ends");
    test::check (s.tracks[1]->clips[2].audio == s.tracks[1]->clips[0].audio, "and shares the audio");
    test::check (ed.deleteClip (1, 2, err) && s.tracks[1]->clips.size() == 2 && ! ed.deleteClip (1, 2, err), "delete removes the clip; a second delete is refused");
}

void trimChecks()
{
    std::printf ("[24] Editor: trims keep the audio where it is on the timeline, and stay inside the source\n");
    tempFolder().getChildFile ("ed").createDirectory();
    const auto wav = makeWav ("ed/trim.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    s.addTrack (wav, "T", err);
    Editor ed (s);
    const auto setClip = [&s] (juce::int64 start, juce::int64 offset, juce::int64 length)
    {
        auto& c = s.tracks[0]->clips[0];
        c.start = start;
        c.offset = offset;
        c.length = length;
        c.fadeIn = c.fadeOut = 0;
    };
    const auto clip = [&s]() -> const Clip& { return s.tracks[0]->clips[0]; };

    setClip (1000, 500, 2000);
    const auto before = mixOf (s, 0, 0, 6000);
    test::check (ed.trimStart (0, 0, 1400, err) && clip().start == 1400 && clip().offset == 900 && clip().length == 1600, "trim start: the start moves, and the offset and the length follow");
    const auto after = mixOf (s, 0, 0, 6000);
    test::check (after.getMagnitude (0, 0, 1400) == 0.0f && sameSamples (after, before, 1400, 3000), "the audio stays where it was on the timeline (what is cut is silent)");

    setClip (1000, 500, 2000);
    test::check (ed.trimStart (0, 0, -100, err) && clip().start == 500 && clip().offset == 0 && clip().length == 2500, "trim start before the start of the source is clamped there");
    setClip (1000, 500, 2000);
    test::check (ed.trimStart (0, 0, 99999, err) && clip().start == 2999 && clip().offset == 2499 && clip().length == 1, "trim start past the end is clamped to one sample");
    setClip (1000, 500, 2000);
    s.tracks[0]->clips[0].fadeIn = 500;
    ed.trimStart (0, 0, 2800, err);
    test::check (clip().length == 200 && clip().fadeIn == 200, "a fade in longer than the new length is shortened");

    setClip (1000, 500, 2000);
    const auto endBefore = mixOf (s, 0, 0, 6000);
    test::check (ed.trimEnd (0, 0, 2500, err) && clip().length == 1500, "trim end: the length follows the new end");
    const auto endAfter = mixOf (s, 0, 0, 6000);
    test::check (sameSamples (endAfter, endBefore, 0, 2500) && endAfter.getMagnitude (0, 2500, 3500) == 0.0f, "the audio stays where it was, and the clip stops at the new end");
    setClip (1000, 500, 2000);
    ed.trimEnd (0, 0, 99999, err);
    test::check (clip().length == 4300 && clip().offset == 500, "trim end past the source is clamped to what the file has left");
    ed.trimEnd (0, 0, 0, err);
    test::check (clip().length == 1, "trim end before the start is clamped to one sample");
    setClip (1000, 500, 2000);
    s.tracks[0]->clips[0].fadeOut = 500;
    ed.trimEnd (0, 0, 1100, err);
    test::check (clip().length == 100 && clip().fadeOut == 100, "a fade out longer than the new length is shortened");
}

void mixEditChecks()
{
    std::printf ("[25] Editor: fades, clip and track gains, pans and the master are clamped; the loop and markers are checked\n");
    tempFolder().getChildFile ("ed").createDirectory();
    const auto wav = makeWav ("ed/mix.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    s.addTrack (wav, "M", err);
    Editor ed (s);
    const auto clip = [&s]() -> Clip& { return s.tracks[0]->clips[0]; };

    test::check (ed.setClipFades (0, 0, 10000, 10000, err) && clip().fadeIn == 4800 && clip().fadeOut == 0, "fades are clamped to the length, and the fade out to what the fade in leaves");
    test::check (ed.setClipFades (0, 0, -5, 300, err) && clip().fadeIn == 0 && clip().fadeOut == 300, "a negative fade is 0");
    test::check (ed.setClipFades (0, 0, 500, 900, err) && clip().fadeIn == 500 && clip().fadeOut == 900, "fades inside the length are kept");
    test::check (ed.setClipGain (0, 0, 100.0f, err) && close (clip().gainDb, 24.0), "clip gain is clamped to +24");
    test::check (ed.setClipGain (0, 0, -500.0f, err) && close (clip().gainDb, -100.0), "and to -100");
    test::check (ed.setClipMute (0, 0, true, err) && clip().mute && ed.setClipMute (0, 0, false, err) && ! clip().mute, "a clip is muted and unmuted");
    test::check (! ed.renameClip (0, 0, "  ", err) && err.isNotEmpty() && ed.renameClip (0, 0, " Vox ", err) && clip().name == "Vox", "a clip is renamed (trimmed); an empty name is refused");

    test::check (ed.setTrackGain (0, 50.0f, err) && close (s.tracks[0]->gainDb, 12.0) && ed.setTrackGain (0, -500.0f, err) && close (s.tracks[0]->gainDb, -100.0), "the fader is clamped to -100..+12");
    test::check (ed.setTrackPan (0, 3.0f, err) && close (s.tracks[0]->pan, 1.0) && ed.setTrackPan (0, -3.0f, err) && close (s.tracks[0]->pan, -1.0), "the pan is clamped to -1..1");
    test::check (ed.setTrackMute (0, true, err) && s.tracks[0]->mute && ed.setTrackSolo (0, true, err) && s.tracks[0]->solo, "a track is muted and soloed");
    test::check (! ed.renameTrack (0, "", err) && ed.renameTrack (0, "Lead", err) && s.tracks[0]->name == "Lead", "a track is renamed; an empty name is refused");
    test::check (! ed.setTrackGain (9, 0.0f, err) && err.isNotEmpty(), "a track that is not there is refused");
    ed.setMasterDb (99.0f);
    test::check (close (s.masterDb, 12.0), "the master is clamped to +12");
    ed.setMasterDb (-500.0f);
    test::check (close (s.masterDb, -100.0), "and to -100");

    ed.setLoop (1000, 500, true);
    test::check (s.loopStart == 1000 && s.loopEnd == 500 && ! s.loopOn, "a loop that ends before it starts stays off");
    ed.setLoop (-5, 2000, true);
    test::check (s.loopStart == 0 && s.loopEnd == 2000 && s.loopOn, "a loop start is not before 0");
    ed.setLoop (-5, -1, true);
    test::check (s.loopStart == 0 && s.loopEnd == 0 && ! s.loopOn, "an empty loop is off");

    ed.addMarker ("a", 100);
    const int c = ed.addMarker ("c", 200);
    ed.addMarker ("b", 300);
    test::check (c == 1 && s.markers[0].name == "a" && s.markers[1].name == "c" && s.markers[2].name == "b", "a marker is added in order, and the index is where it went");
    test::check (ed.moveMarker (0, 400, err) && s.markers[2].name == "a" && s.markers[2].start == 400 && s.markers[0].name == "c", "a moved marker keeps its name and the list stays sorted");
    test::check (! ed.moveMarker (9, 0, err) && ! ed.removeMarker (9, err) && ed.renameMarker (2, "A", err) && s.markers[2].name == "A", "a marker that is not there is refused; a marker is renamed");
    test::check (ed.removeMarker (0, err) && s.markers.size() == 2, "a marker is removed");
}

void snapChecks()
{
    std::printf ("[26] Editor: snap to each grid at 120 bpm 4/4 (24000 samples a beat at 48 kHz); halfway goes up; off leaves the sample\n");
    tempFolder().getChildFile ("ed").createDirectory();
    const auto wav = makeWav ("ed/snap.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    s.addTrack (wav, "S", err);
    Editor ed (s);
    ed.setSnap (false);
    test::check (ed.snap (12345) == 12345 && ed.snap (-100) == 0, "snap off: the sample itself, and never before 0");
    ed.setSnap (true);
    const auto at = [&ed] (Grid g, juce::int64 x) { ed.setGrid (g); return ed.snap (x); };
    test::check (at (Grid::Quarter, 12000) == 24000 && at (Grid::Quarter, 11999) == 0 && at (Grid::Quarter, 35999) == 24000, "quarter (24000): halfway goes up");
    test::check (at (Grid::Eighth, 12000) == 12000 && at (Grid::Eighth, 7000) == 12000, "eighth (12000)");
    test::check (at (Grid::Sixteenth, 7000) == 6000 && at (Grid::Sixteenth, 9000) == 12000, "sixteenth (6000)");
    test::check (at (Grid::ThirtySecond, 3000) == 3000 && at (Grid::ThirtySecond, 4600) == 6000, "thirty-second (3000)");
    test::check (at (Grid::Half, 40000) == 48000, "half (48000)");
    test::check (at (Grid::Bar, 50000) == 96000 && at (Grid::Bar, 47000) == 0, "bar (96000 in 4/4)");
}

void undoChecks()
{
    std::printf ("[27] Editor: undo and redo: a split, a move, a gesture of 20 fader changes, the redo cleared, the cap, a track added\n");
    tempFolder().getChildFile ("ed").createDirectory();
    const auto wav = makeWav ("ed/undo.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    s.addTrack (wav, "U", err);
    Editor ed (s);
    test::check (! ed.canUndo() && ! ed.canRedo() && ed.undoLabel().isEmpty() && ! ed.undo() && ! ed.redo(), "nothing to undo or redo at first");
    ed.splitClip (0, 0, 2400, err);
    test::check (ed.canUndo() && ed.undoLabel() == "Split clip", "a split is an undo step, with its label");
    test::check (ed.undo() && s.tracks[0]->clips.size() == 1 && s.tracks[0]->clips[0].length == 4800 && ed.canRedo(), "undo puts the clip back in one piece");
    test::check (ed.redo() && s.tracks[0]->clips.size() == 2 && s.tracks[0]->clips[1].start == 2400, "redo splits it again");
    ed.undo();
    ed.moveClip (0, 0, 5000, err);
    test::check (ed.undoLabel() == "Move clip" && ! ed.canRedo() && ! ed.redo(), "a new edit clears the redo stack, so there is nothing to redo");
    ed.undo();
    test::check (s.tracks[0]->clips[0].start == 0, "undo of a move puts the clip back");

    Session g;
    g.addTrack (wav, "G", err);
    Editor ged (g);
    {
        Gesture drag (ged, "Fader");
        for (int i = 1; i <= 20; ++i)
            ged.setTrackGain (0, -(float) i, err);
    }
    test::check (ged.undoLabel() == "Fader" && close (g.tracks[0]->gainDb, -20.0), "a gesture of 20 fader changes is one undo step");
    ged.undo();
    test::check (close (g.tracks[0]->gainDb, 0.0) && ! ged.canUndo(), "one undo takes the fader back to where the gesture began");
    {
        Gesture nothing (ged, "Nothing");
        ged.setTrackGain (0, 0.0f, err);
    }
    test::check (! ged.canUndo(), "a gesture that changes nothing leaves no step");

    Session c;
    c.addTrack (wav, "C", err);
    Editor ced (c);
    for (int i = 1; i <= 105; ++i)
        ced.moveClip (0, 0, i, err);
    int undone = 0;
    while (ced.undo())
        ++undone;
    test::check (undone == 100 && c.tracks[0]->clips[0].start == 5, test::fmt ("the stack holds 100 steps: %d undone, and the clip is back at 5", undone));

    Session t;
    t.addTrack (wav, "T", err);
    Editor ted (t);
    ted.moveClip (0, 0, 100, err);
    ted.addEmptyTrack ("New");
    test::check (t.tracks.size() == 2 && ted.canUndo() && ted.undo(), "adding a track through Editor is undoable");
    test::check (t.tracks.size() == 1 && ted.canUndo(), "undoing the track restores the previous track count and keeps the prior edit");
    test::check (ted.undo() && t.tracks[0]->clips[0].start == 0, "and undoing again reverts the clip move made before the track was added");
    test::check (ted.redo() && t.tracks[0]->clips[0].start == 100 && ted.redo() && t.tracks.size() == 2,
                 "redo replays both the clip move and adding the track");
}

void fixChecks()
{
    std::printf ("[28] Session: a copy that cannot be made changes no track; a render with no audio, a long tail or a clip past 3 h; a missing clip's length\n");
    tempFolder().getChildFile ("ed").createDirectory();
    const auto wav = makeWav ("ed/fix.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    {
        Session s;
        test::addTestPlugins (s.catalog);
        auto made = std::make_shared<int> (0);
        // a plugin that can be made twice, then not: the second target of a copy cannot get it
        s.catalog.addInternal (test::GainPlugin::description ("Flaky Gain"), [made] (double, int) -> std::unique_ptr<juce::AudioPluginInstance>
                               { return ++*made <= 2 ? std::unique_ptr<juce::AudioPluginInstance> (new test::GainPlugin()) : nullptr; });
        for (int i = 0; i < 3; ++i)
            s.addTrack (wav, "C" + juce::String (i), err);
        test::check (s.setChain (0, { "test gain", "flaky gain" }, err), "a chain with the flaky plugin is set");
        test::check (! s.copyChain (0, { 1, 2 }, err) && err.isNotEmpty(), "a copy to two tracks fails when the second copy cannot be made: " + err);
        test::check (s.tracks[1]->chain.empty() && s.tracks[2]->chain.empty(), "and the first target was not changed either");
    }
    {
        Session s;
        s.addEmptyTrack ("E");
        RenderOptions o;
        o.folder = tempFolder().getChildFile ("norender");
        RenderResult r;
        test::check (! s.renderStems (o, r, err) && err == "Nothing to render: no audio has been added.", "a render with tracks but no audio is refused");
        test::check (! o.folder.exists(), "and writes nothing");
    }
    {
        Session s;
        const auto short8k = makeWav ("ed/tail.wav", 8000.0, 2, 8000, 0.5f, 440.0);
        s.addTrack (short8k, "T", err);
        RenderOptions o;
        o.folder = tempFolder().getChildFile ("tail");
        o.tailSeconds = 1000.0;
        o.bits = 16;
        o.writeMix = false;
        RenderResult r;
        test::check (s.renderStems (o, r, err) && std::abs (r.seconds - 61.0) < 1e-6, test::fmt ("a tail of 1000 s is clamped to a minute: %.3f s rendered", r.seconds));
    }
    {
        Session s;
        s.addTrack (wav, "L", err);
        s.addClip (0, wav, 3LL * 3600 * 48000 + 10, err);
        RenderOptions o;
        o.folder = tempFolder().getChildFile ("long");
        RenderResult r;
        test::check (! s.renderStems (o, r, err) && err.contains ("three hours") && ! o.folder.exists(), "a render longer than three hours is refused before anything is written");
    }
    {
        const auto dir = tempFolder().getChildFile ("clamp");
        dir.deleteRecursively();
        dir.createDirectory();
        dir.getChildFile ("clamp.olympus").replaceWithText ("<OlympusProject version=\"2\" sampleRate=\"48000\">"
                                                            "<Track name=\"Gone\"><Clip name=\"g\" file=\"none/none.wav\" path=\"/none/none.wav\" start=\"0\" offset=\"0\" "
                                                            "length=\"2000000000\" gainDb=\"0\" fadeIn=\"0\" fadeOut=\"0\" mute=\"0\"/></Track></OlympusProject>");
        Session s;
        test::check (s.load (dir.getChildFile ("clamp.olympus"), err) && s.tracks.size() == 1 && s.tracks[0]->clips[0].audio == nullptr
                         && s.tracks[0]->clips[0].length == (juce::int64) (48000.0 * 3600 * 2),
                     "a missing clip keeps its saved length, but no more than two hours at the session rate");
    }
}

// [42] The clipboard (the Editor): a copy pastes an identical clip on the chosen track, at the place asked; a paste and a cut are each one
// undo step; a refusal changes nothing and says why; the clipboard survives an undo and a change of rate refuses a paste.
void clipboardChecks()
{
    std::printf ("[42] Clipboard: a copy pastes an identical clip on the chosen track (one undo step); a cut is one step; refusals change nothing; the clipboard survives undo; a paste at another rate is refused\n");
    tempFolder().getChildFile ("clip42").createDirectory();
    const auto wav = makeWav ("clip42/a.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    s.addTrack (wav, "A", err);
    s.addEmptyTrack ("B");
    s.tracks[0]->clips[0].start = 100;
    s.tracks[0]->clips[0].offset = 300;
    s.tracks[0]->clips[0].length = 600;
    s.tracks[0]->clips[0].gainDb = -3.0f;
    s.tracks[0]->clips[0].fadeIn = 50;
    s.tracks[0]->clips[0].fadeOut = 60;
    s.tracks[0]->clips[0].mute = true;
    const auto src = s.tracks[0]->clips[0];
    Editor ed (s);

    test::check (! ed.hasClipboard() && ! ed.pasteClip (1, 0, err).valid() && err.isNotEmpty(), "a paste with an empty clipboard is refused, with the reason");
    test::check (! ed.copyClip ({ 7, 0 }, err) && ! ed.copyClip ({ 0, 9 }, err) && ! ed.hasClipboard(), "a copy of a clip or a track that is not there is refused");
    test::check (ed.copyClip ({ 0, 0 }, err) && ed.hasClipboard() && ed.clipboardTrack() == 0, "a copy fills the clipboard, and records the track it came from");
    test::check (s.tracks[0]->clips.size() == 1 && s.tracks[0]->clips[0].start == 100 && ! ed.canUndo(), "and a copy changes nothing in the session and makes no undo step");

    const auto pasted = ed.pasteClip (1, 5000, err);
    const auto& dst = s.tracks[1]->clips;
    test::check (pasted.track == 1 && pasted.clip == 0 && dst.size() == 1, "a paste puts the clip on the chosen track and returns it");
    const auto& c = dst[0];
    test::check (c.audio.get() == src.audio.get() && c.start == 5000 && c.offset == 300 && c.length == 600, "the copy shares the audio, and keeps the place in the file and the length");
    test::check (c.gainDb == -3.0f && c.fadeIn == 50 && c.fadeOut == 60 && c.mute && c.name == src.name && c.file == src.file, "and its gain, fades, mute, name and file");
    test::check (sameSamples (mixOf (s, 0, 100, 600), mixOf (s, 1, 5000, 600), 0, 600), "the pasted clip plays exactly what the original plays");
    test::check (ed.undoLabel() == "Paste clip" && ed.undo() && s.tracks[1]->clips.empty(), "the paste is one undo step, and undo removes it");
    test::check (ed.hasClipboard() && ed.redo() && s.tracks[1]->clips.size() == 1, "the clipboard survives the undo, and redo brings the clip back");

    // a cut: copy and delete as one step; undo brings the clip back where it was; a paste then puts it elsewhere
    test::check (ed.cutClip ({ 0, 0 }, err) && s.tracks[0]->clips.empty() && ed.undoLabel() == "Cut clip", "a cut removes the clip, as one undo step labelled so");
    test::check (ed.undo() && s.tracks[0]->clips.size() == 1 && s.tracks[0]->clips[0].start == 100, "undo brings the cut clip back where it was");
    test::check (ed.cutClip ({ 0, 0 }, err) && ed.clipboardTrack() == 0 && ed.pasteClip (1, 0, err).valid() && s.tracks[1]->clips.size() == 2,
                 "a cut, then a paste on the other track, puts the clip there");
    test::check (s.tracks[1]->clips.back().start == 0 && s.tracks[1]->clips.back().audio.get() == src.audio.get(), "the restored clip is at the new place with the same audio");

    // refusals change nothing: a track that is not there, a place before 0, and the undo label
    const auto label = ed.undoLabel();
    const auto before = s.tracks[1]->clips.size();
    test::check (! ed.pasteClip (9, 0, err).valid() && ! ed.pasteClip (1, -5, err).valid() && err.isNotEmpty(), "a track that is not there and a place before 0 are refused, with the reason");
    test::check (s.tracks[1]->clips.size() == before && ed.undoLabel() == label, "and the refused pastes change nothing and make no undo step");

    // a change of rate: the copy is at the old rate, so a paste is refused until the clip is copied again
    test::check (s.adoptRate (96000.0, err) && ! ed.pasteClip (1, 0, err).valid() && err.containsIgnoreCase ("rate"), "a paste after the session changed its rate is refused, with the reason");
    ed.clearClipboard();
    test::check (! ed.hasClipboard() && ed.clipboardTrack() == -1 && ! ed.pasteClip (1, 0, err).valid(), "clearing the clipboard empties it");
}

void structuralUndoChecks()
{
    std::printf ("[61] Structural undo/redo: addTrack, addPlugin, parameter state, removePlugin, removeTrack, chain ops and masterChain\n");
    const auto dir = tempFolder().getChildFile ("struct-undo");
    dir.createDirectory();
    const auto wav = makeWav ("struct-undo/a.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    const auto wavPath = wav.getFullPathName().replace ("\\", "\\\\");
    juce::String err;

    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addMonitorPlugin ("Test Gain", -1, err);
        const auto dummyProj = dir.getChildFile ("proj.olympus");
        s.projectFile = dummyProj;
        Editor ed (s);
        int beforeStructureCalls = 0;
        ed.onBeforeStructureChange = [&beforeStructureCalls] { ++beforeStructureCalls; };

        // addTrack -> addPlugin -> setParameter -> removePlugin -> removeTrack round-trip
        test::check (ed.addTrack (wav, "Lead", err) && s.tracks.size() == 1, "Editor::addTrack adds track");
        test::check (ed.addPlugin (0, "Test Gain", -1, err) && s.tracks[0]->chain.size() == 1, "Editor::addPlugin adds plugin");
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.tracks[0]->chain[0]->instance->getParameters()[0]))
            p->setValueNotifyingHost (p->convertTo0to1 (6.0f));
        test::check (std::abs (gainOf (s, 0, 0) - 6.0) < 0.05, "plugin parameter set to +6 dB");
        test::check (ed.removePlugin (0, 0, err) && s.tracks[0]->chain.empty(), "Editor::removePlugin removes plugin");
        test::check (ed.removeTrack (0, err) && s.tracks.empty(), "Editor::removeTrack removes track");

        // Undo removeTrack -> track 0 and its clip return
        test::check (ed.undo() && s.tracks.size() == 1 && s.tracks[0]->name == "Lead" && s.tracks[0]->clips.size() == 1,
                     "undo removeTrack restores track and its clip");
        // Undo removePlugin -> Test Gain returns WITH its +6 dB parameter state
        test::check (ed.undo() && s.tracks[0]->chain.size() == 1 && std::abs (gainOf (s, 0, 0) - 6.0) < 0.05,
                     "undo removePlugin restores plugin and its +6 dB parameter state");
        // Undo addPlugin -> chain empty
        test::check (ed.undo() && s.tracks[0]->chain.empty(), "undo addPlugin removes plugin");
        // Undo addTrack -> 0 tracks
        test::check (ed.undo() && s.tracks.empty(), "undo addTrack removes track");
        test::check (! ed.canUndo() && s.projectFile == dummyProj && s.monitor.size() == 1,
                     "restoreEditXml preserves projectFile and monitor chain");
        test::check (beforeStructureCalls == 4, "onBeforeStructureChange fired for all 4 structural undos");

        // Redo all the way back to 0 tracks
        test::check (ed.redo() && s.tracks.size() == 1, "redo addTrack restores track");
        test::check (ed.redo() && s.tracks[0]->chain.size() == 1, "redo addPlugin restores plugin");
        test::check (ed.redo() && s.tracks[0]->chain.empty(), "redo removePlugin removes plugin");
        test::check (ed.redo() && s.tracks.empty(), "redo removeTrack removes track");
        test::check (beforeStructureCalls == 8, "onBeforeStructureChange fired for all 4 structural redos");
    }

    {
        Session s;
        test::addTestPlugins (s.catalog);
        McpServer server (s);
        const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
        const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };

        test::check (! failed (call ("add_track", "{\"file\":\"" + wavPath + "\",\"name\":\"One\"}")), "MCP add_track");
        test::check (! failed (call ("add_track", "{\"file\":\"" + wavPath + "\",\"name\":\"Two\"}")), "MCP add_track 2");
        test::check (! failed (call ("set_chain", "{\"track\":0,\"plugins\":[\"Test Gain\",\"Test Delay\"]}")), "MCP set_chain");
        test::check (! failed (call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"text\":\"-6\"}")), "MCP set_parameter");
        test::check (! failed (call ("move_plugin", "{\"track\":0,\"from\":0,\"to\":1}"))
                     && s.tracks[0]->chain[1]->plugin == "Test Gain", "MCP move_plugin");
        test::check (! failed (call ("bypass_plugin", "{\"track\":0,\"slot\":1,\"bypass\":true}"))
                     && s.tracks[0]->chain[1]->bypass, "MCP bypass_plugin");
        test::check (! failed (call ("copy_chain", "{\"from_track\":0,\"to_tracks\":[1]}"))
                     && s.tracks[1]->chain.size() == 2, "MCP copy_chain");

        // Master chain structural undo/redo
        test::check (! failed (call ("add_plugin", "{\"track\":\"master\",\"plugin\":\"Test Gain\"}"))
                     && s.masterChain.size() == 1, "MCP add_plugin on master");
        test::check (! failed (call ("bypass_plugin", "{\"track\":\"master\",\"slot\":0,\"bypass\":true}"))
                     && s.masterChain[0]->bypass, "MCP bypass_plugin on master");
        test::check (! failed (call ("remove_plugin", "{\"track\":\"master\",\"slot\":0}"))
                     && s.masterChain.empty(), "MCP remove_plugin on master");

        test::check (! failed (call ("undo", "{}")) && s.masterChain.size() == 1 && s.masterChain[0]->bypass,
                     "undo master remove_plugin restores bypassed master plugin");
        test::check (! failed (call ("undo", "{}")) && s.masterChain.size() == 1 && ! s.masterChain[0]->bypass,
                     "undo master bypass_plugin clears bypass");
        test::check (! failed (call ("undo", "{}")) && s.masterChain.empty(),
                     "undo master add_plugin removes master plugin");
        test::check (! failed (call ("undo", "{}")) && s.tracks[1]->chain.empty(),
                     "undo copy_chain clears target chain");
        test::check (! failed (call ("undo", "{}")) && ! s.tracks[0]->chain[1]->bypass,
                     "undo bypass_plugin restores enabled state");
        test::check (! failed (call ("undo", "{}")) && s.tracks[0]->chain[0]->plugin == "Test Gain"
                     && std::abs (gainOf (s, 0, 0) + 6.0) < 0.2,
                     "undo move_plugin restores order and -6 dB parameter state");
        test::check (! failed (call ("undo", "{}")) && s.tracks[0]->chain.empty(),
                     "undo set_chain clears track 0 chain");
    }

    dir.deleteRecursively();
}

// [70] Track colour, polarity (Ø), groups (relative gain, mute/solo/arm links, alone), VCA faders: the polarity null in the three paths,
// the VCA level in the three paths and on an automated volume lane, the XML round trip and the out-of-range group, each Editor edit's
// undo and redo, and the MCP tools
void trackColourGroupChecks()
{
    std::printf ("[70] Track colour, polarity, groups (relative gain, links, alone), VCA, XML round trip, undo and redo, MCP colour/polarity/group and group tools\n");
    tempFolder().getChildFile ("colour-group").createDirectory();
    const auto dir = tempFolder().getChildFile ("colour-group");
    juce::String err;
    const auto sine = makeWav ("colour-group/sine.wav", 48000.0, 2, 48000, 0.5f, 440.0);
    const auto dc = makeWav ("colour-group/dc.wav", 48000.0, 2, 1024, 0.5f, 0.0, 0, 32);
    // a constant 0.5 across the file (makeWav's DC is only from impulses): the level reads exactly
    {
        dc.deleteFile();
        juce::AudioBuffer<float> buf (2, 48000);
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill (buf.getWritePointer (ch), 0.5f, 48000);
        std::unique_ptr<juce::OutputStream> os (dc.createOutputStream());
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor (os, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
        writer->writeFromAudioSampleBuffer (buf, 0, 48000);
    }

    // 1. polarity null: a track and its copy with Ø on sum to silence, in the render, processBlock and the snapshot path
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (sine, "A", err) && ed.addTrack (sine, "B", err), "polarity: two copies of one sine");
        test::check (ed.setTrackPolarity (1, true, err) && s.tracks[1]->polarity && ! s.tracks[0]->polarity, "polarity: Ø is set on the copy only");

        RenderOptions o;
        o.folder = dir.getChildFile ("null");
        RenderResult r;
        test::check (s.renderStems (o, r, err), "polarity: render works: " + err);
        test::check (r.mixPeakDb < -120.0, "polarity: the render of a track and its inverted copy is silent (mix peak " + juce::String (r.mixPeakDb) + " dB)");
        const auto a = readWav (o.folder.getChildFile ("01-A.wav"));
        const auto b = readWav (o.folder.getChildFile ("02-B.wav"));
        float worst = 0.0f;
        for (int ch = 0; ch < 2 && a.getNumSamples() == b.getNumSamples(); ++ch)
            for (int i = 0; i < a.getNumSamples(); ++i)
                worst = juce::jmax (worst, std::abs (a.getSample (ch, i) + b.getSample (ch, i)));
        test::check (a.getNumSamples() > 0 && worst < 1e-6f, "polarity: the inverted stem is the negated stem sample by sample");

        test::check (playbackPeak (s) < 1e-6f, "polarity: processBlock sums the pair to silence");
        float snapPeak = 1.0f;
        whileLockHeld (s, [&] { snapPeak = playbackPeak (s); });
        test::check (snapPeak < 1e-6f, "polarity: processBlockFromSnapshot sums the pair to silence");
        test::check (ed.setTrackPolarity (1, false, err) && playbackPeak (s) > 0.1f, "polarity: off again, the copy is heard");
    }

    // 2. relative gain: the members of an active gain link move by the same dB step, the step limited so no member leaves -100..+12
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (sine, "L", err) && ed.addTrack (sine, "R", err), "gain link: two tracks");
        test::check (ed.setTrackGain (0, -6.0f, err) && ed.setTrackGain (1, 0.0f, err), "gain link: members at -6 and 0");
        const int g = ed.addGroup ("Pair", err);
        test::check (g == 0 && ed.setTrackGroup (0, 0, err) && ed.setTrackGroup (1, 0, err), "gain link: a group holds both");
        test::check (ed.setTrackGain (0, -3.0f, err) && std::abs (s.tracks[0]->gainDb + 3.0f) < 1e-4f && std::abs (s.tracks[1]->gainDb - 3.0f) < 1e-4f,
                     "gain link: -6 and 0 moved by +3 end at -3 and +3");
        test::check (ed.setTrackGain (1, 15.0f, err) && std::abs (s.tracks[0]->gainDb - 6.0f) < 1e-4f && std::abs (s.tracks[1]->gainDb - 12.0f) < 1e-4f,
                     "gain link: +15 on the 0 dB member is limited to +12: the members end at +6 and +12");
        test::check (ed.setTrackGain (0, -100.0f, err) && std::abs (s.tracks[0]->gainDb + 100.0f) < 1e-4f && std::abs (s.tracks[1]->gainDb + 94.0f) < 1e-4f,
                     "gain link: a drop of the quieter member to -100 moves the other by -106, to -94");
        test::check (ed.setTrackGain (0, 6.0f, err, true) && std::abs (s.tracks[0]->gainDb - 6.0f) < 1e-4f && std::abs (s.tracks[1]->gainDb + 94.0f) < 1e-4f,
                     "gain link: alone moves one member only");
        // without the link: a plain set
        test::check (ed.setGroup (0, [&] { auto v = s.groups[0]; v.gain = false; return v; }(), err) && ed.setTrackGain (0, -1.0f, err)
                         && std::abs (s.tracks[0]->gainDb + 1.0f) < 1e-4f && std::abs (s.tracks[1]->gainDb + 94.0f) < 1e-4f,
                     "gain link: a group whose gain link is off does not link the faders");
    }

    // 2b. a silent member (-100) does not hold the group's fall: it stays silent, and the others move
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (sine, "Sil", err) && ed.addTrack (sine, "Full", err), "silent link: two tracks");
        test::check (ed.setTrackGain (0, -100.0f, err) && ed.setTrackGain (1, 0.0f, err), "silent link: members at -100 and 0");
        const int g = ed.addGroup ("Pair", err);
        test::check (g == 0 && ed.setTrackGroup (0, 0, err) && ed.setTrackGroup (1, 0, err), "silent link: a group holds both");
        test::check (ed.setTrackGain (1, -6.0f, err) && std::abs (s.tracks[0]->gainDb + 100.0f) < 1e-4f && std::abs (s.tracks[1]->gainDb + 6.0f) < 1e-4f,
                     "silent link: -6 on the 0 dB member leaves the silent one at -100 and the other at -6");
        test::check (ed.setTrackGain (1, -3.0f, err) && std::abs (s.tracks[0]->gainDb + 97.0f) < 1e-4f && std::abs (s.tracks[1]->gainDb + 3.0f) < 1e-4f,
                     "silent link: +3 raises the silent member by 3 (to -97) and the other to -3");
        test::check (ed.setTrackGain (0, -100.0f, err) && ed.setTrackGain (1, -100.0f, err) && ed.setTrackGain (1, -120.0f, err)
                         && std::abs (s.tracks[0]->gainDb + 100.0f) < 1e-4f && std::abs (s.tracks[1]->gainDb + 100.0f) < 1e-4f,
                     "silent link: with both at -100, a fall changes nothing");
    }

    // 3. mute, solo and arm links; an inactive group links nothing; alone moves one member
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (sine, "A", err) && ed.addTrack (sine, "B", err) && ed.addTrack (sine, "C", err), "links: three tracks");
        const int g = ed.addGroup ("Trio", err);
        test::check (g == 0 && ed.setTrackGroup (0, 0, err) && ed.setTrackGroup (1, 0, err), "links: A and B in a group, C in none");
        test::check (ed.setTrackMute (0, true, err) && s.tracks[0]->mute && s.tracks[1]->mute && ! s.tracks[2]->mute, "links: mute reaches every member, not C");
        test::check (ed.setTrackMute (1, false, err, true) && ! s.tracks[1]->mute && s.tracks[0]->mute, "links: alone unmutes one member");
        test::check (ed.setTrackSolo (1, true, err) && s.tracks[0]->solo && s.tracks[1]->solo && ! s.tracks[2]->solo, "links: solo reaches every member");
        test::check (s.setTrackArm (0, true, err) && s.tracks[1]->armed && ! s.tracks[2]->armed, "links: arm reaches every member");
        test::check (s.setTrackArm (1, false, err, true) && s.tracks[0]->armed && ! s.tracks[1]->armed, "links: arm alone disarms one member");
        auto off = s.groups[0];
        off.active = false;
        test::check (ed.setGroup (0, off, err) && ed.setTrackMute (2, true, err) && ed.setTrackMute (0, false, err) && ! s.tracks[0]->mute && s.tracks[2]->mute,
                     "links: an inactive group links nothing");
    }

    // 4. VCA: a group's offset is added to its members' faders and volume lanes, in render, processBlock and the snapshot path
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (dc, "Dc", err), "VCA: a DC track");
        const float expected = 0.5f * 0.5f; // the level of the DC track at -6.0206 dB
        const int g = ed.addGroup ("Bus", err);
        test::check (g == 0 && ed.setTrackGroup (0, 0, err), "VCA: the track is in a group");
        test::check (ed.setGroupVca (0, -6.0206f, err) && std::abs (s.groups[0].vcaDb + 6.0206f) < 1e-4f, "VCA: the group's offset is -6.0206 dB");

        RenderOptions o;
        o.folder = dir.getChildFile ("vca");
        RenderResult r;
        test::check (s.renderStems (o, r, err), "VCA: render works: " + err);
        const auto stem = readWav (o.folder.getChildFile ("01-Dc.wav"));
        test::check (stem.getNumSamples() > 100 && std::abs (stem.getSample (0, 100) - expected) < 1e-4f,
                     "VCA: the render halves the DC level (" + juce::String (stem.getSample (0, 100)) + ")");
        test::check (std::abs (playbackPeak (s, 1) - expected) < 1e-4f, "VCA: processBlock halves the level");
        float snapPeak = 0.0f;
        whileLockHeld (s, [&] { snapPeak = playbackPeak (s, 1); });
        test::check (std::abs (snapPeak - expected) < 1e-4f, "VCA: processBlockFromSnapshot halves the level");

        // a volume lane: the offset is on top of the lane's value, so the lane's level is halved too
        ed.setGroupVca (0, 0.0f, err);
        test::check (ed.addAutomationPoint (0, "volume", 0, dbToAutoNorm (0.0f), AutoCurveType::Linear, err) >= 0
                         && ed.addAutomationPoint (0, "volume", 48000, dbToAutoNorm (0.0f), AutoCurveType::Linear, err) >= 0,
                     "VCA: a volume lane at 0 dB is added");
        const float laneLevel = playbackPeak (s, 1);
        test::check (std::abs (laneLevel - 0.5f) < 1e-4f, "VCA: a volume lane at 0 dB leaves the DC level (" + juce::String (laneLevel) + ")");
        test::check (ed.setGroupVca (0, -6.0206f, err) && std::abs (playbackPeak (s, 1) - 0.25f) < 1e-4f,
                     "VCA: the offset also halves a track with an automated volume lane");
        whileLockHeld (s, [&] { snapPeak = playbackPeak (s, 1); });
        test::check (std::abs (snapPeak - 0.25f) < 1e-4f, "VCA: the automated lane is halved on the snapshot path too");
        test::check (ed.setGroupVca (0, 50.0f, err) && std::abs (s.groups[0].vcaDb - 12.0f) < 1e-6f
                         && ed.setGroupVca (0, -500.0f, err) && std::abs (s.groups[0].vcaDb + 100.0f) < 1e-6f,
                     "VCA: the offset is clamped to -100..+12");
    }

    // 5. XML round trip of colour, polarity, group and the groups; an out-of-range group on load is -1 with a warning
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (sine, "Lead", err) && ed.addTrack (sine, "Pad", err), "xml: two tracks");
        test::check (ed.setTrackColour (0, 0xFFFF8800u, err) && ed.setTrackPolarity (0, true, err), "xml: a colour and Ø on track 0");
        test::check (ed.addGroup ("Drums", err) == 0 && ed.addGroup ("Vox", err) == 1, "xml: two groups");
        test::check (ed.setTrackGroup (0, 1, err) && ed.setGroup (1, [&] { auto v = s.groups[1]; v.colour = 0xFF00AA00u; v.active = false; v.arm = false; return v; }(), err)
                         && ed.setGroupVca (1, -6.0f, err), "xml: track 0 in group 1, which is green, inactive, arm unlinked, at -6 dB");
        const auto projFile = dir.getChildFile ("roundtrip.olympus");
        test::check (s.save (projFile, err), "xml: save works: " + err);

        Session loaded;
        test::check (loaded.load (projFile, err) && loaded.warnings.isEmpty(), "xml: the project loads without warnings");
        test::check (loaded.tracks.size() == 2 && loaded.tracks[0]->colour == 0xFFFF8800u && loaded.tracks[0]->polarity
                         && loaded.tracks[0]->group == 1 && loaded.tracks[1]->colour == 0 && ! loaded.tracks[1]->polarity && loaded.tracks[1]->group == -1,
                     "xml: colour, polarity and group of each track come back (auto is 0)");
        test::check (loaded.groups.size() == 2 && loaded.groups[1].name == "Vox" && loaded.groups[1].colour == 0xFF00AA00u && ! loaded.groups[1].active
                         && ! loaded.groups[1].arm && loaded.groups[1].gain && std::abs (loaded.groups[1].vcaDb + 6.0f) < 1e-4f,
                     "xml: the groups come back with name, colour, links and VCA offset");

        const auto xml = loaded.toXml (projFile);
        test::check (xml != nullptr && xml->getChildByName ("Groups") != nullptr && xml->getChildByName ("Groups")->getNumChildElements() == 2
                         && xml->getChildByName ("Track") != nullptr && xml->getChildByName ("Track")->getStringAttribute ("colour") == "FFFF8800",
                     "xml: <Groups> holds two <Group>, and the colour is hex text");

        // a colour that is not hex and a group index past the end are reported; the group becomes -1
        auto bad = std::make_unique<juce::XmlElement> (*xml);
        bad->getChildByName ("Track")->setAttribute ("group", 7);
        bad->getChildByName ("Track")->setAttribute ("colour", "not-a-colour");
        Session oor;
        test::check (oor.restoreEditXml (*bad) && oor.tracks[0]->group == -1 && oor.tracks[0]->colour == 0,
                     "xml: a group index out of range on load becomes -1 and a bad colour becomes automatic");
        juce::StringArray problems;
        Session oor2;
        test::check (oor2.restoreEditXml (*bad, &problems) && problems.size() >= 2 && problems.joinIntoString ("\n").contains ("group 7")
                         && problems.joinIntoString ("\n").contains ("not hex"),
                     "xml: the out-of-range group and the bad colour are both reported");
    }

    // 6. undo and redo of each Editor edit
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (sine, "U1", err) && ed.addTrack (sine, "U2", err), "undo: two tracks");
        // colour
        test::check (ed.setTrackColour (0, 0xFF112233u, err) && s.tracks[0]->colour == 0xFF112233u, "undo: colour set");
        test::check (ed.undo() && s.tracks[0]->colour == 0 && ed.redo() && s.tracks[0]->colour == 0xFF112233u, "undo: colour undone and redone");
        // polarity
        test::check (ed.setTrackPolarity (0, true, err) && ed.undo() && ! s.tracks[0]->polarity && ed.redo() && s.tracks[0]->polarity,
                     "undo: polarity undone and redone");
        // add group, then its track membership
        test::check (ed.addGroup ("G", err) == 0 && s.groups.size() == 1, "undo: group added");
        test::check (ed.undo() && s.groups.empty() && ed.redo() && s.groups.size() == 1, "undo: add group undone and redone");
        test::check (ed.setTrackGroup (0, 0, err) && ed.undo() && s.tracks[0]->group == -1 && ed.redo() && s.tracks[0]->group == 0,
                     "undo: track group undone and redone");
        // edit group
        auto edited = s.groups[0];
        edited.name = "Renamed";
        test::check (ed.setGroup (0, edited, err) && s.groups[0].name == "Renamed" && ed.undo() && s.groups[0].name == "G" && ed.redo()
                         && s.groups[0].name == "Renamed", "undo: group edit undone and redone");
        // VCA drag: one gesture is one step
        {
            Editor::Gesture drag (ed, "Group VCA");
            test::check (ed.setGroupVca (0, -3.0f, err) && ed.setGroupVca (0, -6.0f, err) && ed.setGroupVca (0, -9.0f, err), "undo: a VCA drag runs");
        }
        test::check (std::abs (s.groups[0].vcaDb + 9.0f) < 1e-4f && ed.undo() && std::abs (s.groups[0].vcaDb) < 1e-4f && ed.redo()
                         && std::abs (s.groups[0].vcaDb + 9.0f) < 1e-4f, "undo: one VCA drag is one undo step");
        // a linked gain change is one step over the members
        test::check (ed.setTrackGroup (1, 0, err) && ed.setTrackGain (0, -4.0f, err) && std::abs (s.tracks[1]->gainDb + 4.0f) < 1e-4f,
                     "undo: a linked gain change moves both members");
        test::check (ed.setTrackGain (1, -10.0f, err) && ed.undo() && std::abs (s.tracks[0]->gainDb + 4.0f) < 1e-4f && std::abs (s.tracks[1]->gainDb + 4.0f) < 1e-4f,
                     "undo: a linked gain change is undone on every member");
        // remove group: members go to none, and undo puts them back
        test::check (ed.setTrackGroup (1, 0, err) && ed.removeGroup (0, err) && s.groups.empty() && s.tracks[0]->group == -1 && s.tracks[1]->group == -1,
                     "undo: remove group leaves its members in no group");
        test::check (ed.undo() && s.groups.size() == 1 && s.tracks[0]->group == 0 && s.tracks[1]->group == 0 && ed.redo() && s.groups.empty(),
                     "undo: remove group undone and redone");
        // one of several goes: the groups after it move up, and their members with them
        test::check (ed.addGroup ("A", err) == 0 && ed.addGroup ("B", err) == 1 && ed.addGroup ("C", err) == 2 && ed.setTrackGroup (0, 1, err) && ed.setTrackGroup (1, 2, err)
                         && ed.setGroupVca (2, -5.0f, err) && ed.removeGroup (1, err),
                     "undo: the middle one of three groups is removed");
        test::check (s.groups.size() == 2 && s.groups[1].name == "C" && s.groups[1].vcaDb == -5.0f && s.tracks[0]->group == -1 && s.tracks[1]->group == 1, "undo: its member is in no group, and the next group keeps its own");
        test::check (ed.undo() && s.groups.size() == 3 && s.tracks[0]->group == 1 && s.tracks[1]->group == 2, "undo: the group comes back in its place, with its member");
        while (! s.groups.empty() && ed.removeGroup (0, err)) {}
        // refusals change nothing
        juce::String e;
        test::check (! ed.setTrackColour (9, 0, e) && ! ed.setTrackGroup (0, 3, e) && ! ed.removeGroup (4, e) && ! ed.setGroupVca (5, 0.0f, e)
                         && ! ed.setGroup (0, TrackGroup {}, e) && ed.addGroup ("  ", e) == -1,
                     "undo: a bad track, group index, or empty name is refused with a reason");
    }

    // 7. the MCP tools: colour, polarity and group of set_track, and the group tools, each with a refusal
    {
        Session s;
        test::addTestPlugins (s.catalog);
        juce::String e;
        s.addTrack (sine, "M", e);
        McpServer server (s);
        const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
        const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };

        test::check (! failed (call ("set_track", "{\"track\":\"0\",\"colour\":\"#FF8800\"}")) && s.tracks[0]->colour == 0xFFFF8800u,
                     "mcp: set_track colour \"#FF8800\" sets the track colour");
        test::check (toolText (call ("project_info", "{}")).contains ("#FF8800"), "mcp: describe lists the colour");
        test::check (! failed (call ("set_track", "{\"track\":\"0\",\"colour\":\"auto\"}")) && s.tracks[0]->colour == 0,
                     "mcp: set_track colour \"auto\" clears it");
        test::check (failed (call ("set_track", "{\"track\":\"0\",\"colour\":\"red\"}")) && s.tracks[0]->colour == 0,
                     "mcp: set_track refuses a colour that is not hex, and changes nothing");
        test::check (! failed (call ("set_track", "{\"track\":\"0\",\"polarity\":true}")) && s.tracks[0]->polarity, "mcp: set_track polarity on");
        test::check (failed (call ("set_track", "{\"track\":\"0\",\"group\":2}")) && s.tracks[0]->group == -1, "mcp: set_track refuses a group index that is not there");
        test::check (failed (call ("set_track", "{\"track\":\"0\",\"colour\":\"#00FF00\",\"group\":99}")) && s.tracks[0]->colour == 0 && s.tracks[0]->group == -1,
                     "mcp: set_track with a valid colour and a group that is not there is refused, and the colour is unchanged");
        test::check (failed (call ("set_track", "{\"track\":\"0\",\"frozen\":true,\"colour\":\"red\"}")) && ! s.tracks[0]->frozen,
                     "mcp: set_track with freeze true and a bad colour is refused, and the track is not frozen");

        test::check (! failed (call ("add_group", "{\"name\":\"Kit\",\"links\":{\"mute\":false}}")) && s.groups.size() == 1
                         && s.groups[0].name == "Kit" && ! s.groups[0].mute && s.groups[0].gain,
                     "mcp: add_group makes a group with the links given");
        test::check (failed (call ("add_group", "{\"name\":\"\"}")) && s.groups.size() == 1, "mcp: add_group refuses an empty name");
        test::check (! failed (call ("set_track", "{\"track\":\"0\",\"group\":0}")) && s.tracks[0]->group == 0, "mcp: set_track group 0 puts the track in it");
        test::check (! failed (call ("set_group", "{\"group\":0,\"vca_db\":-6,\"colour\":\"#00FF00\",\"active\":true}"))
                         && std::abs (s.groups[0].vcaDb + 6.0f) < 1e-4f && s.groups[0].colour == 0xFF00FF00u,
                     "mcp: set_group sets the VCA offset and colour");
        test::check (failed (call ("set_group", "{\"group\":0,\"colour\":\"blue\"}")) && s.groups[0].colour == 0xFF00FF00u,
                     "mcp: set_group refuses a bad colour and changes nothing");
        test::check (failed (call ("set_group", "{\"group\":4,\"name\":\"x\"}")) && s.groups.size() == 1, "mcp: set_group refuses a group that is not there");
        test::check (! failed (call ("remove_group", "{\"group\":0}")) && s.groups.empty() && s.tracks[0]->group == -1,
                     "mcp: remove_group removes it and its member is in no group");
        test::check (failed (call ("remove_group", "{\"group\":0}")), "mcp: remove_group refuses a group that is not there");
    }

    dir.deleteRecursively();
}

// [71] Layered clips (F3): the layer rule and the order of new clips, the cover of an upper clip and its equal-power edges, the crossfade
// length, the clip gain line through a trim and a split, layered off as the plain sum, a version 3 file as layered off and a version 4 file
// round trip, a version 5 file refused, each new edit's undo, the three mix paths agreeing, and the MCP tools set_clip (gain_envelope,
// layer) and set_layering
void layeredClipChecks()
{
    std::printf ("[71] Layered clips (F3): the layer rule and new clips on top, the cover and equal-power edges, the crossfade length, the gain line through trim and split, layered off as the sum, v3 and v4 files, v5 refused, undo of each new edit, the three mix paths agree, MCP set_clip gain_envelope and layer, set_layering\n");
    juce::String err;
    const int crossfade = 480; // 10 ms at 48 kHz

    // 1. layered off is the plain sum: the same samples as the clips mixed one by one and added (the bytes of version 3 and older)
    {
        Clip a = layerClip (constantAudio (100, 0.25f), 0, 100, 0, 10, 0);
        a.gainDb = -6.0f;
        Clip b = layerClip (constantAudio (100, 0.5f), 50, 100, 1, 0, 20);
        const std::vector<Clip> both { a, b };
        const auto whole = layerMix (both, 200, false, 0);
        juce::AudioBuffer<float> parts (2, 200);
        parts.clear();
        for (const auto& c : both)
        {
            juce::AudioBuffer<float> one (2, 200);
            Session::mixClipList (std::vector<Clip> { c }, 0, 200, one, false, 0);
            parts.addFrom (0, 0, one, 0, 0, 200);
            parts.addFrom (1, 0, one, 1, 0, 200);
        }
        test::check (std::memcmp (whole.getReadPointer (0), parts.getReadPointer (0), 200 * sizeof (float)) == 0
                         && std::memcmp (whole.getReadPointer (1), parts.getReadPointer (1), 200 * sizeof (float)) == 0,
                     "layered off: the two overlapping clips are the plain sum, byte for byte");
        // no overlap at all: layered on is the same bytes as layered off
        const std::vector<Clip> apart { layerClip (constantAudio (100, 0.25f), 0, 100, 0, 10, 20), layerClip (constantAudio (100, 0.5f), 150, 100, 1) };
        test::check (std::memcmp (layerMix (apart, 300, true, crossfade).getReadPointer (0), layerMix (apart, 300, false, 0).getReadPointer (0), 300 * sizeof (float)) == 0,
                     "layered on with nothing overlapping: the same bytes as layered off");
    }

    // 2. an upper clip inside a lower one: 1.0 under its middle and outside it; across its edges the lower clip (left channel) and the upper
    //    clip's edge (right channel) keep the power: left^2 + right^2 = 1
    {
        const std::vector<Clip> dc { layerClip (constantAudio (9600, 1.0f), 0, 9600, 0), layerClip (constantAudio (4800, 1.0f), 2400, 4800, 1) };
        const auto mix = layerMix (dc, 9600, true, crossfade);
        test::check (close (mix.getSample (0, 4800), 1.0) && close (mix.getSample (1, 4800), 1.0), "upper inside lower: 1.0 under the upper clip's middle");
        test::check (close (mix.getSample (0, 100), 1.0) && close (mix.getSample (0, 9000), 1.0), "upper inside lower: 1.0 outside the upper clip");
        const std::vector<Clip> split { layerClip (layerSplit (9600, 1.0f, 0.0f), 0, 9600, 0), layerClip (layerSplit (4800, 0.0f, 1.0f), 2400, 4800, 1) };
        const auto edges = layerMix (split, 9600, true, crossfade);
        float worstPower = 0.0f;
        for (const int p : { 0, 60, 120, 240, 360, 479 })
        {
            const double l = edges.getSample (0, 2400 + p), r = edges.getSample (1, 2400 + p);
            worstPower = juce::jmax (worstPower, (float) std::abs (l * l + r * r - 1.0));
        }
        for (const int k : { 1, 60, 120, 240, 360, 479 }) // the end edge, from the upper clip's end (timeline 7200) back
        {
            const double l = edges.getSample (0, 7200 - k), r = edges.getSample (1, 7200 - k);
            worstPower = juce::jmax (worstPower, (float) std::abs (l * l + r * r - 1.0));
        }
        test::check (worstPower < 1e-4f, test::fmt ("the edges of an upper clip cross over at constant power (worst |L^2 + R^2 - 1| = %.6f)", worstPower));
        test::check (close (edges.getSample (1, 4800), 1.0) && close (edges.getSample (0, 4800), 0.0), "the upper clip's middle: the lower clip is silent under it");
    }

    // 3. the crossfade length: an upper clip with a 1 s fade in crosses over over 1 s, not over the 10 ms setting
    {
        const std::vector<Clip> longFade { layerClip (layerSplit (300000, 1.0f, 0.0f), 0, 300000, 0),
                                           layerClip (layerSplit (192000, 0.0f, 1.0f), 96000, 192000, 1, 48000, 0) };
        const auto mix = layerMix (longFade, 300000, true, crossfade);
        test::check (close (mix.getSample (0, 96000 + 24000), std::cos (juce::MathConstants<double>::pi / 4.0)),
                     "a 1 s fade in: the lower clip is cos (pi/4) halfway through the 1 s crossfade");
        test::check (close (mix.getSample (0, 96000 + 12000), std::cos (juce::MathConstants<double>::pi / 8.0)), "and cos (pi/8) a quarter of the way in");
        const std::vector<Clip> shortFade { layerClip (layerSplit (300000, 1.0f, 0.0f), 0, 300000, 0), layerClip (layerSplit (192000, 0.0f, 1.0f), 96000, 192000, 1) };
        test::check (close (layerMix (shortFade, 300000, true, crossfade).getSample (0, 96000 + 24000), 0.0),
                     "with no fade of its own the 10 ms crossfade is all there is: the lower clip is silent halfway in");
    }

    // 4. a muted upper clip and an upper clip whose audio is missing do not cover
    {
        Clip muted = layerClip (layerSplit (4800, 0.0f, 1.0f), 2400, 4800, 1);
        muted.mute = true;
        const std::vector<Clip> withMuted { layerClip (constantAudio (9600, 1.0f), 0, 9600, 0), muted };
        test::check (close (layerMix (withMuted, 9600, true, crossfade).getSample (0, 4800), 1.0), "a muted upper clip does not cover the one under it");
        Clip gone = layerClip (nullptr, 2400, 4800, 1);
        const std::vector<Clip> withGone { layerClip (constantAudio (9600, 1.0f), 0, 9600, 0), gone };
        test::check (close (layerMix (withGone, 9600, true, crossfade).getSample (0, 4800), 1.0), "an upper clip with no audio does not cover");
    }

    // 5. equal layers: the later index is on top
    {
        const std::vector<Clip> tie { layerClip (layerSplit (1000, 1.0f, 0.0f), 0, 1000, 0), layerClip (layerSplit (1000, 0.0f, 1.0f), 0, 1000, 0) };
        const auto mix = layerMix (tie, 1000, true, crossfade);
        test::check (close (mix.getSample (0, 500), 0.0) && close (mix.getSample (1, 500), 1.0), "equal layers: the clip with the later index is on top");
    }

    // 6. the clip gain line: 0 dB at the start and -6.0206 dB at the end give -3.01 dB in the middle; trim and split keep the line on the audio
    Session s;
    test::addTestPlugins (s.catalog);
    Editor ed (s);
    const auto dc = layerWav ("layer-dc.wav", 9600, 1.0f);
    test::check (ed.addTrack (dc, "G", err), "gain line: a track of 9600 samples at 1.0");
    test::check (s.layered && s.crossfadeMs == 10 && s.crossfadeSamples == 480, "a new project is layered, with a 10 ms crossfade of 480 samples at 48 kHz");
    test::check (ed.addClipGainPoint (0, 0, 0, 0.0f, err) == 0 && ed.addClipGainPoint (0, 0, 9600, -6.0206f, err) == 1, "gain line: two points added, in order");
    {
        const auto mid = layerMix (s.tracks[0]->clips, 9600, s.layered, s.crossfadeSamples);
        const double db = juce::Decibels::gainToDecibels ((double) mid.getSample (0, 4800));
        test::check (std::abs (db + 3.01) < 0.05, test::fmt ("gain line: the midpoint is -3.01 dB +- 0.05 (got %.4f dB)", db));
    }
    const auto before = layerMix (s.tracks[0]->clips, 9600, s.layered, s.crossfadeSamples);
    test::check (ed.trimStart (0, 0, 2400, err) && s.tracks[0]->clips[0].start == 2400 && s.tracks[0]->clips[0].offset == 2400,
                 "gain line: the clip is trimmed at its start");
    const auto trimmed = layerMix (s.tracks[0]->clips, 9600, s.layered, s.crossfadeSamples);
    test::check (layerDiff (before, trimmed, 2400, 7200) < 1e-6f, "gain line: after the trim the same audio has the same gain, sample for sample");
    test::check (ed.splitClip (0, 0, 5000, err).valid() && s.tracks[0]->clips.size() == 2, "gain line: the clip is split at 5000");
    test::check (s.tracks[0]->clips[0].gainEnv.size() == 2 && s.tracks[0]->clips[1].gainEnv.size() == 2, "gain line: both halves keep the line");
    const auto split = layerMix (s.tracks[0]->clips, 9600, s.layered, s.crossfadeSamples);
    test::check (layerDiff (trimmed, split, 2400, 7200) < 1e-6f, "gain line: the split halves play what the clip played");

    // 7. the layers of new clips: a clip added to a track goes on top, a split's right half keeps its layer, a duplicate, a paste and a move go on top
    {
        Session t;
        test::addTestPlugins (t.catalog);
        Editor et (t);
        test::check (et.addTrack (dc, "L", err) && t.tracks[0]->clips[0].layer == 0, "layers: the first clip of a track is layer 0");
        test::check (et.addClip (0, dc, 4800, 0, 0, err).valid() && t.tracks[0]->clips[1].layer == 1, "layers: an added clip goes on top (layer 1)");
        test::check (et.splitClip (0, 1, 6000, err).valid() && t.tracks[0]->clips[2].layer == 1, "layers: the right half of a split keeps the layer");
        test::check (et.duplicateClip (0, 0, err).valid() && t.tracks[0]->clips[3].layer == 2, "layers: a duplicate goes on top");
        test::check (et.copyClip (ClipRef { 0, 0 }, err) && et.pasteClip (0, 20000, err).valid() && t.tracks[0]->clips[4].layer == 3, "layers: a paste goes on top");
        test::check (et.addEmptyTrack ("M") == 1 && et.moveClipToTrack (0, 0, 1, 0, err).valid() && t.tracks[1]->clips[0].layer == 0,
                     "layers: a clip moved to an empty track is its layer 0");
        test::check (et.raiseClipToTop (0, 0, err) && t.tracks[0]->clips[0].layer == 4, "layers: raise to top puts the clip above the rest");
        test::check (et.lowerClipToBottom (0, 0, err) && t.tracks[0]->clips[0].layer < t.tracks[0]->clips[1].layer, "layers: lower to bottom puts it under the others");
    }

    // 8. undo and redo of each new edit
    {
        Session u;
        test::addTestPlugins (u.catalog);
        Editor eu (u);
        test::check (eu.addTrack (dc, "U", err) && eu.addClip (0, dc, 4800, 0, 0, err).valid(), "undo: two clips on a track");
        const int layerBefore = u.tracks[0]->clips[0].layer;
        test::check (eu.raiseClipToTop (0, 0, err) && u.tracks[0]->clips[0].layer != layerBefore && eu.undo() && u.tracks[0]->clips[0].layer == layerBefore,
                     "undo: raise to top is undone");
        test::check (eu.lowerClipToBottom (0, 1, err) && eu.undo() && u.tracks[0]->clips[1].layer == 1, "undo: lower to bottom is undone");
        test::check (eu.setLayered (false) && ! u.layered && eu.undo() && u.layered, "undo: layered off is undone (and layered on again)");
        test::check (eu.setCrossfadeMs (50, err) && u.crossfadeSamples == 2400 && eu.undo() && u.crossfadeMs == 10 && u.crossfadeSamples == 480,
                     "undo: the crossfade length is undone");
        test::check (eu.addClipGainPoint (0, 0, 100, -3.0f, err) == 0 && u.tracks[0]->clips[0].gainEnv.size() == 1 && eu.undo()
                         && u.tracks[0]->clips[0].gainEnv.empty(), "undo: a gain point added is taken off");
        eu.addClipGainPoint (0, 0, 100, -3.0f, err);
        eu.addClipGainPoint (0, 0, 400, -9.0f, err);
        test::check (eu.undo() && u.tracks[0]->clips[0].gainEnv.size() == 1, "undo: the second gain point is taken off");
        test::check (eu.moveClipGainPoint (0, 0, 0, 500, -6.0f, err) == 0 && u.tracks[0]->clips[0].gainEnv[0].at == 500 && eu.undo()
                         && u.tracks[0]->clips[0].gainEnv[0].at == 100, "undo: a gain point moved is put back");
        test::check (eu.removeClipGainPoint (0, 0, 0, err) && u.tracks[0]->clips[0].gainEnv.empty() && eu.undo() && u.tracks[0]->clips[0].gainEnv.size() == 1,
                     "undo: a gain point removed is put back");
        test::check (eu.clearClipGain (0, 0, err) && u.tracks[0]->clips[0].gainEnv.empty() && eu.undo() && u.tracks[0]->clips[0].gainEnv.size() == 1,
                     "undo: a cleared gain line is put back");
        test::check (eu.redo() && u.tracks[0]->clips[0].gainEnv.empty(), "redo: a cleared gain line is cleared again");
    }

    // 9. a version 4 project keeps the layers, the layered flag, the crossfade and the gain line; a version 3 file loads layered off; 5 is refused
    {
        Session p;
        test::addTestPlugins (p.catalog);
        Editor ep (p);
        test::check (ep.addTrack (dc, "P", err) && ep.addClip (0, dc, 4800, 0, 0, err).valid(), "project: two clips");
        test::check (ep.setCrossfadeMs (25, err) && ep.addClipGainPoint (0, 1, 100, -4.0f, err) == 0, "project: a crossfade of 25 ms and a gain point");
        test::check (ep.setLayered (false) && ep.setLayered (true), "project: layered switched off and on again");
        tempFolder().getChildFile ("layer-proj").createDirectory();
        const auto v4 = tempFolder().getChildFile ("layer-proj").getChildFile ("v4.olympus");
        test::check (p.save (v4, err), "project: saved as version 4");
        Session r;
        test::check (r.load (v4, err) && r.layered && r.crossfadeMs == 25 && r.crossfadeSamples == 1200, "v4: loads layered, with its 25 ms crossfade: " + err);
        test::check (r.tracks[0]->clips.size() == 2 && r.tracks[0]->clips[1].layer == 1 && r.tracks[0]->clips[1].gainEnv.size() == 1
                         && std::abs (r.tracks[0]->clips[1].gainEnv[0].db + 4.0f) < 1e-4f && r.tracks[0]->clips[1].gainEnv[0].at == 100,
                     "v4: the layers and the gain line are read back");

        // version 3: the same file with the version-4 attributes taken off; the layers fall back to the clip index, layered off
        auto xml = juce::parseXML (v4);
        test::check (xml != nullptr, "v3: the v4 file parses");
        if (xml != nullptr)
        {
            xml->setAttribute ("version", 3);
            xml->removeAttribute ("layered");
            xml->removeAttribute ("crossfadeMs");
            for (auto* track : xml->getChildWithTagNameIterator ("Track"))
                for (auto* clip : track->getChildWithTagNameIterator ("Clip"))
                    clip->removeAttribute ("layer");
            const auto v3 = tempFolder().getChildFile ("layer-proj").getChildFile ("v3.olympus");
            xml->writeTo (v3);
            Session o;
            test::check (o.load (v3, err) && ! o.layered && o.tracks[0]->clips[0].layer == 0 && o.tracks[0]->clips[1].layer == 1,
                         "v3: loads with layered off, each clip on the layer of its index");
            const auto summed = layerMix (o.tracks[0]->clips, 9600, o.layered, o.crossfadeSamples);
            const auto plain = layerMix (o.tracks[0]->clips, 9600, false, 0);
            test::check (layerDiff (summed, plain, 0, 9600) == 0.0f, "v3: the clips are summed, as they were");
            xml->setAttribute ("version", 17); // 16 is a pressure or a program change in a clip, so the first version this reader refuses is 17
            xml->writeTo (v3);
            Session f;
            test::check (! f.load (v3, err) && err.contains ("newer"), "version 17 is refused: " + err);
        }
    }

    // 10. the three mix paths agree within 1e-6 on a layered overlap with a gain line: render, processBlock and the snapshot path
    {
        Session m;
        test::addTestPlugins (m.catalog);
        Editor em (m);
        const auto lower = layerWav ("layer-lower.wav", 20000, 0.5f);
        const auto upper = layerWav ("layer-upper.wav", 6000, 1.0f);
        test::check (em.addTrack (lower, "Lower", err) && em.addClip (0, upper, 4000, 0, 0, err).valid(), "paths: a lower clip and an upper clip over it");
        test::check (em.addClipGainPoint (0, 1, 0, 0.0f, err) == 0 && em.addClipGainPoint (0, 1, 6000, -12.0f, err) == 1, "paths: the upper clip has a gain line");
        RenderOptions o;
        o.folder = tempFolder().getChildFile ("layer-render");
        o.writeStems = false;
        RenderResult r;
        err.clear();
        test::check (m.renderStems (o, r, err), "paths: the render works: " + err);
        const auto rendered = readWav (o.folder.getChildFile ("mix.wav"));
        const int n = juce::jmin (rendered.getNumSamples(), 24000);
        test::check (n > 8000, "paths: the render has the overlap in it");
        juce::AudioBuffer<float> live (2, n);
        for (int b = 0; b * 512 < n; ++b)
        {
            juce::AudioBuffer<float> out (2, 512);
            m.processBlock (out, (juce::int64) b * 512);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512 && b * 512 + i < n; ++i)
                    live.setSample (ch, b * 512 + i, out.getSample (ch, i));
        }
        juce::AudioBuffer<float> snap (2, n);
        whileLockHeld (m, [&]
        {
            for (int b = 0; b * 512 < n; ++b)
            {
                juce::AudioBuffer<float> out (2, 512);
                m.processBlock (out, (juce::int64) b * 512);
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < 512 && b * 512 + i < n; ++i)
                        snap.setSample (ch, b * 512 + i, out.getSample (ch, i));
            }
        });
        const auto renderedHead = [&] { juce::AudioBuffer<float> h (2, n); for (int ch = 0; ch < 2; ++ch) h.copyFrom (ch, 0, rendered, ch, 0, n); return h; }();
        test::check (layerDiff (renderedHead, live, 0, n) < 1e-6f, test::fmt ("paths: render and processBlock agree (worst %.2g)", layerDiff (renderedHead, live, 0, n)));
        test::check (layerDiff (live, snap, 0, n) < 1e-6f, test::fmt ("paths: processBlock and the snapshot path agree (worst %.2g)", layerDiff (live, snap, 0, n)));
        test::check (close (renderedHead.getSample (0, 7000), juce::Decibels::decibelsToGain (-6.0f)),
                     "paths: the upper clip's middle is its own gain line (-6 dB at source 3000), with the lower clip silent under it");
    }

    // 11. MCP: set_clip's gain_envelope and layer (each with a refusal), set_layering (each with a refusal)
    {
        Session c;
        test::addTestPlugins (c.catalog);
        McpServer server (c);
        const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
        const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
        const auto path = dc.getFullPathName().replace ("\\", "\\\\");
        test::check (! failed (call ("add_track", "{\"file\":\"" + path + "\",\"name\":\"M\"}")) && ! failed (call ("add_clip", "{\"track\":0,\"file\":\"" + path + "\",\"start_seconds\":0.1}")),
                     "mcp: a track with two clips, the second at 0.1 s");
        test::check (! failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"gain_envelope\":[[0,0],[0.1,-6.0206]]}")) && c.tracks[0]->clips[0].gainEnv.size() == 2
                         && c.tracks[0]->clips[0].gainEnv[1].at == 4800 && std::abs (c.tracks[0]->clips[0].gainEnv[1].db + 6.0206f) < 1e-3f,
                     "mcp: set_clip gain_envelope sets the line, its seconds read as source samples at 48 kHz");
        test::check (failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"gain_envelope\":[[0,99]]}")) && c.tracks[0]->clips[0].gainEnv.size() == 2,
                     "mcp: a gain_envelope point above +12 dB is refused and the line is kept");
        test::check (failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"gain_envelope\":[[-1,0]]}")), "mcp: a point before the clip's start is refused");
        test::check (failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"gain_envelope\":[[0]]}")), "mcp: a point that is not [seconds, db] is refused");
        test::check (failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"gain_envelope\":\"loud\"}")), "mcp: a gain_envelope that is not an array is refused");
        test::check (failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"gain_envelope\":[[10,0]]}")) && c.tracks[0]->clips[0].gainEnv.size() == 2,
                     "mcp: a point past the clip's end is refused and nothing changes");
        test::check (! failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"gain_envelope\":[]}")) && c.tracks[0]->clips[0].gainEnv.empty(), "mcp: [] clears the gain line");
        test::check (! failed (call ("set_clip", "{\"track\":0,\"clip\":1,\"layer\":\"top\"}")) && c.tracks[0]->clips[1].layer == 1,
                     "mcp: layer top on the clip already on top leaves its layer");
        test::check (! failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"layer\":\"top\"}")) && c.tracks[0]->clips[0].layer == 2, "mcp: layer top raises the clip");
        test::check (! failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"layer\":\"bottom\"}")) && c.tracks[0]->clips[0].layer < c.tracks[0]->clips[1].layer,
                     "mcp: layer bottom lowers it");
        test::check (failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"layer\":\"middle\"}")), "mcp: a layer other than top or bottom is refused");
        test::check (! failed (call ("set_layering", "{\"layered\":false,\"crossfade_ms\":25}")) && ! c.layered && c.crossfadeMs == 25 && c.crossfadeSamples == 1200,
                     "mcp: set_layering turns layered off and sets a 25 ms crossfade");
        test::check (! failed (call ("set_layering", "{\"layered\":true}")) && c.layered && c.crossfadeMs == 25, "mcp: set_layering on again, the crossfade kept");
        test::check (failed (call ("set_layering", "{}")) && failed (call ("set_layering", "{\"crossfade_ms\":5000}")) && failed (call ("set_layering", "{\"layered\":\"yes\"}")),
                     "mcp: set_layering with nothing, a crossfade above 2000 ms or a layered that is not a boolean is refused");
        test::check (c.layered && c.crossfadeMs == 25, "mcp: the refusals changed nothing");
    }

    // 7. a rate change moves the gain line with the audio: its points are source samples (0 dB at 0, -12 dB at the end of one second at 48 kHz)
    {
        Session r;
        test::addTestPlugins (r.catalog);
        Editor re (r);
        const auto w = layerWav ("layer-rate.wav", 48000, 1.0f);
        test::check (re.addTrack (w, "Rate", err) && r.sampleRate == 48000.0, "rate: a track of one second at 48 kHz");
        test::check (re.addClipGainPoint (0, 0, 0, 0.0f, err) == 0 && re.addClipGainPoint (0, 0, 48000, -12.0f, err) == 1,
                     "rate: gain points at source 0 (0 dB) and 48000 (-12 dB)");
        test::check (r.adoptRate (96000.0, err) && r.tracks[0]->clips[0].gainEnv.size() == 2
                         && r.tracks[0]->clips[0].gainEnv[0].at == 0 && r.tracks[0]->clips[0].gainEnv[1].at == 96000,
                     "rate: the gain points follow the audio to 96 kHz (at 0 and 96000)");
        const double mid = Session::gainLineDbAt (r.tracks[0]->clips[0].gainEnv, 48000);
        test::check (std::abs (mid + 6.0) < 0.05, test::fmt ("rate: the midpoint of the audio is -6 dB +- 0.05 (got %.4f dB)", mid));
    }
}

// [124] Edits that used to go through and be lost: automation of a plugin that is not there, clips copied onto a frozen track, a MIDI clip pasted after a
// tempo change, a render over a file that only the clipboard holds, and the scenes of a renamed group.
void smallEditChecks()
{
    std::printf ("[124] Automation targets, frozen tracks, the clipboard after a tempo change, renamed groups in scenes\n");
    juce::String err;
    Session s;
    Editor ed (s);
    const auto wav = makeWav ("small-124-tone.wav", 48000.0, 2, 48000, 0.5f, 440.0);
    test::check (s.addTrack (wav, "Audio", err) && s.addMidiTrack ("Midi") == 1, "an audio track and a MIDI track");

    test::check (ed.addAutomationPoint (0, "plugin:0:0", 0, 0.5f, AutoCurveType::Linear, err) < 0 && err.contains ("No plugin 0"), "an automation point for a plugin that is not there is refused: " + err);
    test::check (! ed.setAutomationLaneEnabled (0, "plugin:3:0", true, err) && ! ed.setAutomationLaneEnabled (0, "plugin:-1:0", true, err) && err.contains ("No instrument") && s.tracks[0]->automation.empty(),
                 "... and so is a lane, for a plugin or an instrument");
    test::check (ed.addAutomationPoint (0, "volume", 0, 0.5f, AutoCurveType::Linear, err) == 0, "the volume can always be automated");

    test::check (ed.copyClip ({ 0, 0 }, err), "an audio clip is copied");
    s.tracks[0]->frozen = true;
    test::check (! ed.pasteClip (0, 0, err).valid() && err.contains ("frozen") && ! ed.duplicateClip (0, 0, err).valid() && err.contains ("frozen") && s.tracks[0]->clips.size() == 1,
                 "a paste or a duplicate on a frozen track is refused: it would never be heard");
    s.tracks[0]->frozen = false;

    test::check (ed.addMidiClip (1, 48000, 96000, "Notes", err).valid() && ed.copyClip ({ 1, 0, true }, err), "a MIDI clip of 4 beats at 120 bpm is copied");
    const auto same = ed.pasteClip (1, 480000, err);
    test::check (same.valid() && s.tracks[1]->midiClips[(size_t) same.clip].length == 96000, "pasted at the same tempo it is as long");
    test::check (ed.setTempo (0.0, 60.0, err) && s.tracks[1]->midiClips[0].length == 192000, "at half the tempo the clip is twice as long");
    const auto later = ed.pasteClip (1, 960000, err);
    test::check (later.valid() && s.tracks[1]->midiClips[(size_t) later.clip].length == 192000, "... and so is one pasted from the copy made before the change");

    {
        Session t;
        Editor et (t);
        test::check (t.adoptRate (48000.0, err) && t.addMidiTrack ("M") == 0 && et.addMidiClip (0, 0, 96000, "a", err).valid() && et.addMidiClip (0, 96000, 96000, "b", err).valid()
                         && et.setMidiClipLock (0, 0, true, err) && et.setMidiClipLock (0, 1, true, err) && et.copyClips ({ ClipRef { 0, 0, true }, ClipRef { 0, 1, true } }, err),
                     "two beat-locked MIDI clips side by side are copied");
        test::check (et.setTempo (0.0, 60.0, err), "the tempo halves");
        const auto two = et.pasteClips (0, 960000, err);
        const auto& m = t.tracks[0]->midiClips;
        test::check (two.size() == 2 && m[2].start == 960000 && m[2].end() == m[3].start && m[3].length == 192000, "pasted, they are still side by side: " + juce::String (m[2].start) + " + " + juce::String (m[2].length) + ", " + juce::String (m[3].start) + " + " + juce::String (m[3].length));
    }
    {
        Session t;
        Editor et (t);
        const auto held = makeWav ("small-124-held.wav", 48000.0, 2, 4800, 0.5f, 440.0);
        juce::String why;
        test::check (t.addTrack (held, "A", err) && et.copyClip ({ 0, 0 }, err), "a clip is copied");
        t.tracks[0]->clips.clear();
        et.clearUndo();
        test::check (! t.canWriteOver ({ held }, why) && why.contains ("clipboard"), "a file only the clipboard holds is not written over: " + why);
        et.clearClipboard();
        test::check (t.canWriteOver ({ held }, why), "... and may be once the clipboard is empty");
    }

    test::check (ed.addGroup ("Drums", err) == 0 && ed.addGroup ("Old", err) == 1 && ed.setGroupVca (0, -6.0f, err) && ed.setGroupVca (1, -20.0f, err) && ed.saveScene ("Quiet", false, err), "a scene with two groups' offsets");
    test::check (ed.removeGroup (1, err) && ed.setGroupVca (0, 0.0f, err), "one group goes, the other's fader moves");
    auto renamed = s.groups[0];
    renamed.name = "Old";
    test::check (ed.setGroup (0, renamed, err), "the one that is left takes the other's name");
    Editor::SceneRecall out;
    test::check (ed.recallScene ("Quiet", false, out, err) && s.groups[0].vcaDb == -6.0f, "its own offset comes back with the scene, not that of the group that had the name");
}
