// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [117] import_session (P9): a DAWproject file (a zip with project.xml and audio) comes into the open project as one undo step: audio tracks with
// fader, pan and mute, their clips at their places, markers, and the tempo and meter of an empty project; what cannot come over is listed by name;
// a dry run writes nothing; a file that is no DAWproject, a missing audio file and an unusable folder change nothing. The file is built here in the
// format's shape: the format has not been checked against a file from another program.
namespace importcheck
{
inline juce::File makeProject (const juce::File& dir, const juce::String& xml, const juce::File& audio, const juce::String& entry)
{
    dir.createDirectory();
    const auto xmlFile = dir.getChildFile ("project.xml");
    xmlFile.replaceWithText (xml);
    juce::ZipFile::Builder b;
    b.addFile (xmlFile, 0, "project.xml");
    if (audio != juce::File()) b.addFile (audio, 0, entry);
    const auto out = dir.getChildFile (xmlFile.getParentDirectory().getFileName() + ".dawproject");
    out.deleteFile();
    juce::FileOutputStream stream (out);
    b.writeToStream (stream, nullptr);
    return out;
}
} // namespace importcheck

inline void importSessionChecks()
{
    using olympus::Session;
    std::printf ("[117] import_session: a DAWproject file comes in as one undo step with tracks, faders, clips and markers; what is left out is named; a dry run writes nothing; refusals change nothing; 89 tools\n");
    const auto root = tempFolder().getChildFile ("import-session");
    root.deleteRecursively();
    root.createDirectory();
    const auto tone = [&]
    {
        juce::AudioBuffer<float> b (2, 48000);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 48000; ++i) b.setSample (ch, i, 0.3f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * i / 48000.0));
        const auto f = root.getChildFile ("tone.wav");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> st (f.createOutputStream());
        auto w = wav.createWriterFor (st, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
        w->writeFromAudioSampleBuffer (b, 0, 48000);
        return f;
    }();

    const juce::String xml =
        "<Project version=\"1.0\"><Application name=\"Other\"/>"
        "<Transport><Tempo unit=\"bpm\" value=\"90\"/><TimeSignature numerator=\"3\" denominator=\"4\"/></Transport>"
        "<Structure>"
        "<Track contentType=\"audio\" id=\"t1\" name=\"Vocal\"><Channel role=\"regular\"><Volume unit=\"linear\" value=\"0.5\"/><Pan unit=\"normalized\" min=\"0\" max=\"1\" value=\"0.75\"/><Mute value=\"true\"/>"
        "<Devices><Vst3Plugin name=\"Eq\"/></Devices></Channel></Track>"
        "<Track contentType=\"notes\" id=\"t2\" name=\"Keys\"><Channel role=\"regular\"><Volume value=\"1.0\"/></Channel></Track>"
        "<Track contentType=\"audio\" id=\"t3\" name=\"Drums\"><Channel role=\"regular\"/></Track>"
        "</Structure>"
        "<Arrangement timeUnit=\"beats\"><Lanes timeUnit=\"beats\">"
        "<Lanes track=\"t1\"><Clips><Clip time=\"4\" duration=\"2\" playStart=\"0.25\"><Audio><File path=\"audio/tone.wav\"/></Audio></Clip></Clips></Lanes>"
        "<Lanes track=\"t2\"><Clips><Clip time=\"0\" duration=\"4\"><Notes/></Clip></Clips></Lanes>"
        "<Lanes track=\"t3\"><Points unit=\"normalized\"/></Lanes>"
        "</Lanes><Markers><Marker time=\"8\" name=\"Chorus\"/></Markers></Arrangement></Project>";
    const auto file = importcheck::makeProject (root.getChildFile ("fix"), xml, tone, "audio/tone.wav");

    const auto path = [] (const juce::File& f) { return f.getFullPathName().replace ("\\", "\\\\"); };

    // 1. a dry run reads and reports, and writes nothing
    {
        Session s;
        olympus::McpServer server (s);
        const auto r = toolJson (toolCall (server, "import_session", "{\"path\":\"" + path (file) + "\",\"dry_run\":true}"));
        test::check ((bool) r["dry_run"] && (int) r["tracks"] == 3 && (int) r["clips"] == 1 && (int) r["markers"] == 1 && s.tracks.empty()
                         && ! root.getChildFile ("fix").getChildFile ("fix.import").exists(),
                     "a dry run counts 3 tracks, 1 clip and 1 marker, and writes and changes nothing");
        bool nameds = false;
        for (const auto& x : *r["skipped"].getArray()) nameds = nameds || x.toString().contains ("plugins on 'Vocal'");
        test::check (nameds && r["skipped"].getArray()->size() >= 3, "it names what it leaves out: the plugins on Vocal, the notes of Keys, the automation");
    }

    // 2. the import: tracks, faders, clips, markers, tempo, one undo step
    {
        Session s;
        olympus::McpServer server (s);
        const auto folder = root.getChildFile ("audio-out");
        const auto r = toolCall (server, "import_session", "{\"path\":\"" + path (file) + "\",\"audio_folder\":\"" + path (folder) + "\"}");
        const auto j = toolJson (r);
        test::check (! (bool) r["isError"] && s.tracks.size() == 3, "the import is accepted and makes three tracks: " + toolText (r));
        if (s.tracks.size() != 3) return;
        test::check (! (bool) r["isError"] && s.tracks.size() == 3 && s.tracks[0]->name == "Vocal" && s.tracks[1]->isMidi && s.tracks[2]->name == "Drums",
                     "the three tracks come in, the notes track as a MIDI track");
        test::check (std::abs (s.tracks[0]->gainDb - (-6.0206f)) < 0.01f && std::abs (s.tracks[0]->pan - 0.5f) < 1.0e-4f && s.tracks[0]->mute && ! s.tracks[2]->mute,
                     "Vocal's fader is -6.02 dB (linear 0.5), its pan 0.5 right, and it is muted");
        test::check (s.tracks[0]->clips.size() == 1 && folder.getChildFile ("tone.wav").existsAsFile() && s.tracks[0]->clips[0].length > 0,
                     "the clip is on Vocal and its audio is written into the folder");
        const double rate = s.sampleRate;
        test::check (std::abs ((double) s.tracks[0]->clips[0].start - s.tempo.beatsToSamples (4.0)) < 2.0 && std::abs ((double) s.tracks[0]->clips[0].length - (1.0 - 0.25 * 60.0 / 90.0) * rate) < 2.0
                         && std::abs ((double) s.tracks[0]->clips[0].offset - 0.25 * 60.0 / 90.0 * rate) < 2.0,
                     test::fmt ("it starts at beat 4, plays from 0.25 beats (0.167 s) into the file and is cut to the audio that is left (start %lld vs %.0f, length %lld, offset %lld)", (long long) s.tracks[0]->clips[0].start, s.tempo.beatsToSamples (4.0), (long long) s.tracks[0]->clips[0].length, (long long) s.tracks[0]->clips[0].offset));
        bool shortened = false;
        for (const auto& x : *j["skipped"].getArray()) shortened = shortened || x.toString().contains ("shortened to the audio");
        test::check (shortened, "the cut is named in the answer");
        test::check (s.markers.size() == 1 && s.markers[0].name == "Chorus" && std::abs (s.tempo.points[0].bpm - 90.0) < 1.0e-6 && s.tempo.meters[0].numerator == 3,
                     "the marker, the 90 bpm tempo and the 3/4 meter of an empty project come in");
        test::check (! (bool) toolCall (server, "undo", "{}")["isError"] && s.tracks.empty() && s.markers.empty(), "one undo takes the whole import out");
    }

    // 3. a project that has tracks keeps its tempo
    {
        Session s;
        olympus::Editor ed (s);
        juce::String err;
        ed.addTrack (tone, "Own", err);
        const double before = s.tempo.points[0].bpm;
        olympus::McpServer server (s);
        const auto r = toolJson (toolCall (server, "import_session", "{\"path\":\"" + path (file) + "\",\"audio_folder\":\"" + path (root.getChildFile ("audio-out2")) + "\"}"));
        bool said = false;
        for (const auto& x : *r["skipped"].getArray()) said = said || x.toString().contains ("tempo and meter");
        test::check (s.tracks.size() == 4 && s.tempo.points[0].bpm == before && said && ! (bool) r["tempo_taken"], "with tracks already there the tempo stays and the skip is named");
    }

    // 4. refusals change nothing
    {
        Session s;
        olympus::McpServer server (s);
        const auto refuse = [&] (const juce::String& args, const char* why)
        {
            const auto r = toolCall (server, "import_session", args);
            test::check ((bool) r["isError"] && toolText (r).contains (why) && s.tracks.empty(), juce::String ("refused: ") + why);
        };
        const auto notZip = root.getChildFile ("plain.dawproject");
        notZip.replaceWithText ("not a zip");
        refuse ("{\"path\":\"" + path (notZip) + "\"}", "not a DAWproject");
        refuse ("{\"path\":\"" + path (root.getChildFile ("none.dawproject")) + "\"}", "no file");
        refuse ("{}", "'path'");
        const auto bad = importcheck::makeProject (root.getChildFile ("badxml"), "<Other/>", juce::File(), "");
        refuse ("{\"path\":\"" + path (bad) + "\"}", "not a DAWproject project");
        const auto missing = importcheck::makeProject (root.getChildFile ("noaudio"), xml, juce::File(), "");
        refuse ("{\"path\":\"" + path (missing) + "\",\"audio_folder\":\"" + path (root.getChildFile ("none-out")) + "\"}", "is not in");
        {
            // an audio entry whose name is a dot path is refused and writes nothing
            juce::String why;
            const auto dots = olympus::dawproject::extract (file, "audio/..", root.getChildFile ("dots-out"), why);
            test::check (dots == juce::File() && root.getChildFile ("dots-out").getNumberOfChildFiles (juce::File::findFiles) == 0, "an entry named .. is not extracted");
        }
        test::check (root.getChildFile ("none-out").getNumberOfChildFiles (juce::File::findFiles) == 0, "a missing audio file leaves no file behind");
    }
}
