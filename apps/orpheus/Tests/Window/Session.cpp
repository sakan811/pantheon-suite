// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The window's shape, the session (undo, partial rebuilding, project XML, WAV export) and the player.

#include "Support.h"

void section0()
{
    test::check (ui::hasEditorAspect (MainComponent::kDesignWidth, MainComponent::kDesignHeight), "the window is drawn at 16:10, the shape of every plugin");
}

void section1()
{
    std::printf ("\n[1] session\n");
    auto w = makeWindow();
    auto& s = w->session;
    test::check (s.notes.size() == 9, test::fmt ("the nine sung notes are found (%zu)", s.notes.size()));
    const auto detected = detectKey (s.notes);
    test::check (detected.root == 0 && ! detected.minor, test::fmt ("the key of the phrase is found: %s %s", kNoteNames[detected.root], detected.minor ? "minor" : "major"));
    test::check (sameAudio (s.output, s.source), "before any edit the output is the source, bit for bit");

    s.correct (1.0f);
    bool onGrid = true;
    for (const auto& n : s.notes)
        onGrid = onGrid && std::fabs (n.target - std::round (n.target)) < 1e-4f && s.key.allows ((int) std::lround (n.target));
    test::check (onGrid, "Correct all puts every note on a note of C major");
    test::check (! sameAudio (s.output, s.source), "and the audio changes");
    juce::AudioBuffer<float> corrected;
    corrected.makeCopyOf (s.output);

    s.notes[3].target += 0.35f;
    s.changed (s.notes[3].start, s.notes[3].end);
    juce::AudioBuffer<float> partial;
    partial.makeCopyOf (s.output);
    s.changedAll();
    test::check (sameAudio (partial, s.output), "after moving one note, rebuilding only that note gives the same audio as rebuilding everything");

    s.notes[3].target -= 0.35f;
    s.changed (s.notes[3].start, s.notes[3].end);
    test::check (sameAudio (corrected, s.output), "moving it back gives the corrected audio again");

    test::check (s.undo(), "undo works");
    bool untouched = true;
    for (const auto& n : s.notes)
        untouched = untouched && ! n.edited();
    test::check (untouched && sameAudio (s.output, s.source), "undoing Correct all gives the original audio again, bit for bit");
    test::check (s.redo() && sameAudio (s.output, corrected), "redo brings the correction back");
    s.undo();
    test::check (! s.canUndo() && s.canRedo(), "undo and redo know where they are");

    // a project file
    s.correct (0.6f);
    s.notes[2].vibrato = 0.4f;
    s.notes[2].formant = 1.5f;
    s.notes[4].gainDb = -3.0f;
    s.changedAll();
    s.key.root = 7;
    s.key.scale = 8; // Mixolydian
    s.key.a4Hz = 432.0;
    const auto xml = s.toXml();
    auto w2 = makeWindow();
    const bool applied = w2->session.applyXml (*xml);
    bool same = applied && w2->session.notes.size() == s.notes.size();
    for (size_t i = 0; same && i < s.notes.size(); ++i)
        same = std::fabs (w2->session.notes[i].target - s.notes[i].target) < 1e-5f && std::fabs (w2->session.notes[i].vibrato - s.notes[i].vibrato) < 1e-6f
               && std::fabs (w2->session.notes[i].formant - s.notes[i].formant) < 1e-6f && std::fabs (w2->session.notes[i].gainDb - s.notes[i].gainDb) < 1e-6f;
    test::check (same && w2->session.key.root == 7 && w2->session.key.a4Hz == 432.0 && sameAudio (w2->session.output, s.output), "a saved project, applied to the same recording, gives the same notes, key and audio");
    juce::XmlElement wrong ("Orpheus");
    wrong.setAttribute ("frames", 5);
    test::check (! w2->session.applyXml (wrong), "a project for another recording is refused");

    // the file
    const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("orpheus-check.wav");
    juce::String error;
    test::check (s.exportWav (tmp, error), test::fmt ("export writes a WAV %s", error.toRawUTF8()));
    Session read;
    const bool loaded = read.load (tmp, error);
    double worst = 0.0;
    for (int i = 0; loaded && i < s.output.getNumSamples(); ++i)
        worst = std::max (worst, (double) std::fabs (read.source.getSample (0, i) - s.output.getSample (0, i)));
    test::check (loaded && read.numSamples() == s.numSamples() && worst < 1.0e-6, test::fmt ("read back, it is the corrected audio to 24-bit accuracy (%.2e)", worst));
    tmp.deleteFile();
}

void section2()
{
    std::printf ("\n[2] player\n");
    auto w = makeWindow();
    auto& s = w->session;
    s.correct (1.0f);
    auto& p = w->playback;
    juce::AudioBuffer<float> block (2, 512);
    juce::AudioSourceChannelInfo info (&block, 0, 512);
    p.setNextReadPosition (20000);
    p.getNextAudioBlock (info);
    bool matches = true;
    for (int i = 0; i < 512; ++i)
        matches = matches && block.getSample (0, i) == s.output.getSample (0, 20000 + i) && block.getSample (1, i) == block.getSample (0, i);
    test::check (matches && p.position() == 20512, "plays the corrected audio (a mono recording on both channels)");
    p.corrected.store (false);
    p.setNextReadPosition (20000);
    p.getNextAudioBlock (info);
    matches = true;
    for (int i = 0; i < 512; ++i)
        matches = matches && block.getSample (0, i) == s.source.getSample (0, 20000 + i);
    test::check (matches, "ORIGINAL plays the recording as it was, at the same position");
    p.corrected.store (true);
    p.loopStart.store (1000);
    p.loopEnd.store (1300);
    p.looping.store (true);
    p.setNextReadPosition (1200);
    p.getNextAudioBlock (info);
    test::check (block.getSample (0, 100) == s.output.getSample (0, 1000) && p.position() >= 1000 && p.position() < 1300, "a loop wraps at its end");
    p.looping.store (false);
    p.setNextReadPosition (s.numSamples() - 100);
    p.getNextAudioBlock (info);
    test::check (block.getSample (0, 200) == 0.0f, "at the end of the recording it plays silence");
    p.playTone (69.0);
    p.getNextAudioBlock (info);
    test::check (block.getMagnitude (0, 512) > 0.01f, "the reference tone sounds");
}
