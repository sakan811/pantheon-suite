// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [120] import_session of an .rpp text session (.rpp, plain text): two tracks with volume, pan and mute, an audio item with an offset, the tempo, a
// missing file and an FX chain (named), one undo step, and the refusals (an empty file, no tracks, another extension) change nothing. The .rpp is
// written here by hand from the format's public description; the format has not been checked against a file saved by another program.
namespace reapercheck
{
inline juce::File writeTone (const juce::File& f, int frames)
{
    juce::AudioBuffer<float> b (2, frames);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < frames; ++i) b.setSample (ch, i, 0.3f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 330.0 * i / 48000.0));
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> st (f.createOutputStream());
    auto w = wav.createWriterFor (st, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
    w->writeFromAudioSampleBuffer (b, 0, frames);
    return f;
}
}

inline void reaperImportChecks()
{
    using olympus::Session;
    std::printf ("[120] import_session of an .rpp text session: tracks with volume, pan and mute, the item's place and offset, the tempo, a missing file and an FX chain named, one undo step, refusals change nothing; 108 tools\n");
    const auto root = tempFolder().getChildFile ("reaper-import");
    root.deleteRecursively();
    root.createDirectory();
    reapercheck::writeTone (root.getChildFile ("tone.wav"), 48000);

    // the project: Vocal (volume 0.5, pan -0.5, muted) has its item at 2 s from tone.wav, 0.25 s into it, 0.5 s long, and an FX chain; Drums has an
    // item on missing.wav; the tempo is 100 bpm and 3/4
    const juce::String rpp =
        "<REAPER_PROJECT 0.1 \"6.80/linux\" 1700000000\n"
        "  TEMPO 100 3 4\n"
        "  <TRACK {1A2B}\n"
        "    NAME \"Vocal\"\n"
        "    VOLPAN 0.5 -0.5 -1 -1\n"
        "    MUTESOLO 1 0 0\n"
        "    <ITEM\n"
        "      POSITION 2\n"
        "      LENGTH 0.5\n"
        "      SOFFS 0.25\n"
        "      <SOURCE WAVE\n"
        "        FILE \"tone.wav\"\n"
        "      >\n"
        "    >\n"
        "    <FXCHAIN\n"
        "      WNDRECT 0 0 0 0\n"
        "      <VST \"Test\" plugin.vst3 0 \"\" 0\n"
        "      >\n"
        "    >\n"
        "  >\n"
        "  <TRACK {3C4D}\n"
        "    NAME \"Drums\"\n"
        "    VOLPAN 1 0 -1 -1\n"
        "    <ITEM\n"
        "      POSITION 0\n"
        "      LENGTH 1\n"
        "      <SOURCE WAVE\n"
        "        FILE \"missing.wav\"\n"
        "      >\n"
        "    >\n"
        "  >\n"
        ">\n";
    const auto file = root.getChildFile ("session.rpp");
    file.replaceWithText (rpp);
    const auto path = [] (const juce::File& f) { return f.getFullPathName().replace ("\\", "\\\\"); };

    // 1. a dry run reports the two tracks and the one clip, and changes nothing
    {
        Session s;
        olympus::McpServer server (s);
        const auto r = toolJson (toolCall (server, "import_session", "{\"path\":\"" + path (file) + "\",\"dry_run\":true}"));
        test::check ((bool) r["dry_run"] && (int) r["tracks"] == 2 && (int) r["clips"] == 1 && s.tracks.empty(), "a dry run counts 2 tracks and 1 clip, and changes nothing");
    }

    // 2. the import: tracks, fader, pan and mute; the clip at 2 s with its offset and length; the tempo; the skipped names; one undo step
    {
        Session s;
        olympus::McpServer server (s);
        const auto r = toolCall (server, "import_session", "{\"path\":\"" + path (file) + "\"}");
        const auto j = toolJson (r);
        test::check (! (bool) r["isError"] && s.tracks.size() == 2 && s.tracks[0]->name == "Vocal" && s.tracks[1]->name == "Drums",
                     "the import is accepted and makes Vocal and Drums: " + toolText (r));
        if (s.tracks.size() != 2) return;
        test::check (std::abs (s.tracks[0]->gainDb - (-6.0206f)) < 0.01f && std::abs (s.tracks[0]->pan + 0.5f) < 1.0e-4f && s.tracks[0]->mute && ! s.tracks[1]->mute,
                     "Vocal's fader is -6.02 dB (volume 0.5), its pan -0.5 (left), and it is muted");
        test::check (s.tracks[0]->clips.size() == 1 && s.tracks[1]->clips.empty(), "the item is Vocal's clip; Drums' missing file leaves no clip");
        if (s.tracks[0]->clips.size() == 1)
        {
            const auto& c = s.tracks[0]->clips[0];
            test::check (std::abs ((double) c.start - 2.0 * s.sampleRate) < 2.0 && std::abs ((double) c.offset - 0.25 * s.sampleRate) < 2.0
                             && std::abs ((double) c.length - 0.5 * s.sampleRate) < 2.0,
                         test::fmt ("the clip starts at 2 s, plays from 0.25 s into the file for 0.5 s (start %lld, offset %lld, length %lld)",
                                    (long long) c.start, (long long) c.offset, (long long) c.length));
        }
        test::check (std::abs (s.tempo.bpmAtBeat (0.0) - 100.0) < 1.0e-6 && s.tempo.meters[0].numerator == 3, "the tempo of 100 bpm and the 3/4 meter come in");
        bool missingNamed = false, fxNamed = false;
        for (const auto& x : *j["skipped"].getArray())
        {
            missingNamed = missingNamed || x.toString().contains ("missing.wav");
            fxNamed = fxNamed || x.toString().contains ("FX chain on 'Vocal'");
        }
        test::check (missingNamed && fxNamed, "skipped names the missing file and the FX chain");
        test::check (! (bool) toolCall (server, "undo", "{}")["isError"] && s.tracks.empty(), "one undo takes the whole import out");
        test::check ((bool) toolCall (server, "undo", "{}")["isError"], "and there is nothing else to undo: the import was one step");
    }

    // 3. refusals change nothing: an empty file, a project with no tracks, another extension
    {
        Session s;
        olympus::McpServer server (s);
        const auto refuse = [&] (const juce::String& args, const char* why)
        {
            const auto r = toolCall (server, "import_session", args);
            test::check ((bool) r["isError"] && toolText (r).contains (why) && s.tracks.empty() && s.tempo.points[0].bpm == 120.0,
                         juce::String ("refused: ") + why);
        };
        const auto empty = root.getChildFile ("empty.rpp");
        empty.replaceWithText ("");
        refuse ("{\"path\":\"" + path (empty) + "\"}", "empty");
        const auto none = root.getChildFile ("none.rpp");
        none.replaceWithText ("<REAPER_PROJECT 0.1\n  TEMPO 100 4 4\n>\n");
        refuse ("{\"path\":\"" + path (none) + "\"}", "holds no tracks");
        const auto other = root.getChildFile ("song.txt");
        other.replaceWithText (rpp);
        refuse ("{\"path\":\"" + path (other) + "\"}", "Supported: .dawproject");
    }
}
