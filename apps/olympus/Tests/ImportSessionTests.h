// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [117] import_session (P9): a DAWproject file (a zip with project.xml and audio) comes into the open project as one undo step: audio tracks with
// fader, pan and mute, their clips at their places, markers, and the tempo and meter of an empty project; what cannot come over is listed by name;
// a dry run writes nothing; a file that is no DAWproject, a missing audio file and an unusable folder change nothing. The file is built here in the
// format's shape, with what files of another DAW were seen to hold.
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
    std::printf ("[117] import_session: a DAWproject file comes in as one undo step with tracks, faders, clips and markers; what is left out is named; a dry run writes nothing; refusals change nothing\n");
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
        "<Lanes track=\"t2\"><Clips><Clip time=\"0\" duration=\"4\"><Notes>"
        "<Note time=\"0\" duration=\"1\" channel=\"0\" key=\"60\" vel=\"0.5\"/><Note time=\"1\" duration=\"0.5\" channel=\"1\" key=\"64\" vel=\"1.0\"/>"
        "</Notes></Clip></Clips></Lanes>"
        "<Lanes track=\"t1\"><Points unit=\"linear\"><Target parameter=\"volume\"/>"
        "<Point time=\"0\" value=\"1.0\"/><Point time=\"4\" value=\"0.5\"/><Point time=\"8\" value=\"0.25\"/></Points></Lanes>"
        "<Lanes track=\"t3\"><Points unit=\"normalized\"><Target parameter=\"cutoff\"/><Point time=\"0\" value=\"0.5\"/></Points></Lanes>"
        "</Lanes><Markers><Marker time=\"8\" name=\"Chorus\"/></Markers></Arrangement></Project>";
    const auto file = importcheck::makeProject (root.getChildFile ("fix"), xml, tone, "audio/tone.wav");

    const auto path = [] (const juce::File& f) { return f.getFullPathName().replace ("\\", "\\\\"); };

    // 1. a dry run reads and reports, and writes nothing
    {
        Session s;
        olympus::McpServer server (s);
        const auto r = toolJson (toolCall (server, "import_session", "{\"path\":\"" + path (file) + "\",\"dry_run\":true}"));
        test::check ((bool) r["dry_run"] && (int) r["tracks"] == 3 && (int) r["clips"] == 2 && (int) r["markers"] == 1 && s.tracks.empty()
                         && ! root.getChildFile ("fix").getChildFile ("fix.import").exists(),
                     "a dry run counts 3 tracks, 2 clips (the audio clip and the note clip) and 1 marker, and writes and changes nothing");
        bool nameds = false, cutoffNamed = false, keysNamed = false;
        for (const auto& x : *r["skipped"].getArray())
        {
            nameds = nameds || x.toString().contains ("plugins on 'Vocal'");
            cutoffNamed = cutoffNamed || x.toString().contains ("automation of 'cutoff' on 'Drums'");
            keysNamed = keysNamed || x.toString().contains ("'Keys'");
        }
        test::check (nameds && cutoffNamed && ! keysNamed, "it names what it leaves out: the plugins on Vocal and the cutoff automation of Drums, and not the notes of Keys, which come in");
    }

    // 1b. what another DAW writes and Olympus cannot hold is named too: a note clip that loops or starts inside its notes. A tempo and a meter that
    // change come in ([145]), so they are not named, nor is a curve that only repeats the file's own.
    {
        const auto named = [&] (const juce::String& tempo, const juce::String& clip, const juce::String& folder)
        {
            const auto other = xml.replace ("</Lanes><Markers>", "</Lanes>" + tempo + "<Markers>").replace ("<Clip time=\"0\" duration=\"4\">", "<Clip time=\"0\" duration=\"4\"" + clip + ">");
            const auto made = importcheck::makeProject (root.getChildFile (folder), other, tone, "audio/tone.wav");
            Session s;
            olympus::McpServer server (s);
            const auto r = toolJson (toolCall (server, "import_session", "{\"path\":\"" + path (made) + "\",\"dry_run\":true}"));
            juce::StringArray all;
            if (const auto* list = r["skipped"].getArray())
                for (const auto& x : *list) all.add (x.toString());
            return all.joinIntoString ("; ");
        };
        const auto changes = named ("<TempoAutomation unit=\"bpm\"><Target parameter=\"id0\"/><RealPoint time=\"4\" value=\"90\"/><RealPoint time=\"4\" value=\"45\"/></TempoAutomation>"
                                    "<TimeSignatureAutomation><Target parameter=\"id1\"/><TimeSignaturePoint time=\"0\" numerator=\"3\" denominator=\"4\"/><TimeSignaturePoint time=\"6\" numerator=\"4\" denominator=\"4\"/></TimeSignatureAutomation>",
                                    " playStart=\"1\" loopStart=\"0\" loopEnd=\"2\"", "changes");
        test::check (! changes.contains ("tempo change") && ! changes.contains ("meter change"), "a tempo and a meter that change come in, so they are not named in skipped: " + changes);
        test::check (changes.contains ("the loop of the note clip") && changes.contains ("the start inside the note clip"), "... and so are a note clip's loop and its start inside its notes");
        const auto same = named ("<TempoAutomation unit=\"bpm\"><RealPoint time=\"0\" value=\"90\"/></TempoAutomation>"
                                 "<TimeSignatureAutomation><TimeSignaturePoint time=\"0\" numerator=\"3\" denominator=\"4\"/></TimeSignatureAutomation>",
                                 " playStart=\"0\" loopStart=\"0\" loopEnd=\"4\"", "same");
        test::check (same.isNotEmpty() && ! same.contains ("changes") && ! same.contains ("note clip"), "a tempo, a meter and a loop that change nothing are not: " + same);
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
        // the note track: one MIDI clip of the clip's length, its notes at their beats, keys, velocities (vel 0.5 -> 64, 1.0 -> 127) and channels (0-based -> 1-16)
        const auto& keys = s.tracks[1]->midiClips;
        test::check (keys.size() == 1 && std::abs ((double) keys[0].length - s.tempo.beatsToSamples (4.0)) < 2.0 && keys[0].notes.size() == 2,
                     "Keys holds one MIDI clip of 4 beats with its two notes");
        if (keys.size() == 1 && keys[0].notes.size() == 2)
        {
            const auto& a = keys[0].notes[0];
            const auto& b = keys[0].notes[1];
            test::check (std::abs (a.startBeat) < 1.0e-9 && std::abs (a.durationBeats - 1.0) < 1.0e-9 && a.pitch == 60 && a.velocity == 64 && a.channel == 1,
                         "the first note is at beat 0 for 1 beat: C4, velocity 64, channel 1");
            test::check (std::abs (b.startBeat - 1.0) < 1.0e-9 && std::abs (b.durationBeats - 0.5) < 1.0e-9 && b.pitch == 64 && b.velocity == 127 && b.channel == 2,
                         "the second note is at beat 1 for half a beat: E4, velocity 127, channel 2");
        }
        // the volume automation: three points on Vocal's lane, the fader's value of each gain (0.5 is -6.02 dB, 0.25 is -12.04 dB)
        const olympus::AutomationLane* vol = nullptr;
        for (const auto& lane : s.tracks[0]->automation)
            if (lane.targetId == "volume") vol = &lane;
        test::check (vol != nullptr && vol->points.size() == 3, "Vocal's volume lane has three points");
        if (vol != nullptr && vol->points.size() == 3)
        {
            test::check (std::abs ((double) vol->points[1].sample - s.tempo.beatsToSamples (4.0)) < 2.0 && std::abs (vol->points[0].value - 0.892857f) < 1.0e-3f
                             && std::abs (vol->points[1].value - 0.839102f) < 1.0e-3f && std::abs (vol->points[2].value - 0.785347f) < 1.0e-3f,
                         "the points sit at beats 0, 4 and 8 with the values of 0 dB, -6.02 dB and -12.04 dB on the fader's scale");
        }
        bool cutoffNamed = false;
        for (const auto& x : *j["skipped"].getArray()) cutoffNamed = cutoffNamed || x.toString().contains ("automation of 'cutoff' on 'Drums'");
        test::check (cutoffNamed, "an automation lane of another parameter is named in skipped, and not carried over");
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

    // 3b. the offset into the audio uses the tempo the length uses (the session's, not the file's 90 bpm)
    {
        Session s;
        olympus::Editor ed (s);
        juce::String err;
        ed.addTrack (tone, "Own", err);
        const double bpm = s.tempo.points[0].bpm;
        olympus::McpServer server (s);
        toolCall (server, "import_session", "{\"path\":\"" + path (file) + "\",\"audio_folder\":\"" + path (root.getChildFile ("audio-out3")) + "\"}");
        const auto* vocal = s.tracks.size() == 4 ? s.tracks[1].get() : nullptr;
        const double want = 0.25 * 60.0 / bpm * s.sampleRate;
        test::check (vocal != nullptr && vocal->clips.size() == 1 && std::abs ((double) vocal->clips[0].offset - want) < 2.0,
                     "in a session that keeps its own tempo a clip's offset in beats is converted at that tempo, as its length is");
    }

    // 3c. found by the bug hunt: a tempo point past the map's last beat and a wet outside 0..1 are refused, not stored or clamped
    {
        Session s;
        insertcheck::prepare (s);
        olympus::Editor ed (s);
        juce::String err;
        ed.addTrack (tone, "Own", err);
        olympus::McpServer server (s);
        const auto points = s.tempo.points.size();
        const auto far = toolCall (server, "set_tempo", "{\"bpm\":120,\"beat\":1e300}");
        test::check ((bool) far["isError"] && s.tempo.points.size() == points, "set_tempo past the map's last beat is refused and adds no point");
        const auto added = toolCall (server, "add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\"}");
        const auto wet = toolCall (server, "set_plugin_wet", "{\"track\":0,\"slot\":0,\"wet\":5}");
        test::check (! (bool) added["isError"] && (bool) wet["isError"], "set_plugin_wet with 5 is refused, as its text says 0.0 .. 1.0: ");
    }

    // 3d. found by the bug hunt: an undo after Save As to another folder finds the clip's audio where it was written, not a same-named file in the new folder
    {
        Session s;
        olympus::Editor ed (s);
        juce::String err;
        const auto a = root.getChildFile ("saveas-a"), b = root.getChildFile ("saveas-b");
        a.createDirectory();
        b.createDirectory();
        const auto inA = a.getChildFile ("take.wav");
        tone.copyFileTo (inA);
        // a different file of the same name in the other folder (shorter)
        {
            juce::AudioBuffer<float> sb (2, 4800);
            sb.clear();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> st (b.getChildFile ("take.wav").createOutputStream());
            auto w = wav.createWriterFor (st, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
            w->writeFromAudioSampleBuffer (sb, 0, 4800);
        }
        ed.addTrack (inA, "T", err);
        test::check (s.save (a.getChildFile ("song.olympus"), err), "the project is saved in folder A: " + err);
        ed.setTrackPan (0, 0.5f, err);
        ed.removeTrack (0, err);
        test::check (s.save (b.getChildFile ("song.olympus"), err), "Save As in folder B: " + err);
        test::check (ed.undo() && s.tracks.size() == 1 && ! s.tracks[0]->clips.empty() && s.tracks[0]->clips[0].length > 4800,
                     "undoing the removal after Save As brings back the clip with the audio of folder A, not folder B's same-named file");
    }

    // 3e. found by the bug hunt: a beat-locked clip's split and trim keep the audio in place when the start snaps to a tick (120 bpm, 48 kHz: a tick is 12.5 samples)
    {
        Session s;
        olympus::Editor ed (s);
        juce::String err;
        ed.addTrack (tone, "T", err);
        ed.setClipLock (0, 0, true, err);
        ed.moveClip (0, 0, 24000, err);
        const auto clipStart = s.tracks[0]->clips[0].start;
        const auto tooNear = ed.splitClip (0, 0, clipStart + 3, err); // its tick is the clip's own start: nothing to cut
        test::check (tooNear.track < 0 && s.tracks[0]->clips.size() == 1, "a split that snaps onto the clip's own start is refused and changes nothing");
        const auto cut = ed.splitClip (0, 0, clipStart + 20, err); // snaps to the second tick, 25 samples in
        test::check (s.tracks[0]->clips.size() == 2, "a beat-locked clip splits: " + err);
        if (s.tracks[0]->clips.size() == 2)
        {
            const auto& l = s.tracks[0]->clips[0];
            const auto& r = s.tracks[0]->clips[1];
            test::check (r.start == l.end() && r.offset == l.offset + l.length && r.end() == clipStart + 48000,
                         test::fmt ("the halves meet and the right one plays the audio from where the left one stops (left end %lld, right start %lld, offsets %lld + %lld vs %lld)",
                                    (long long) l.end(), (long long) r.start, (long long) l.offset, (long long) l.length, (long long) r.offset));
            s.tracks[0]->clips[1].offset = 20; // a clip whose audio starts 20 samples in: the start may not go before start - 20
            const auto at = s.tracks[0]->clips[1].start;
            ed.trimStart (0, 1, at - 20, err);
            const auto& t = s.tracks[0]->clips[1];
            test::check (t.offset >= 0 && t.start >= at - 20 && t.length >= 1, "trimming a beat-locked clip's start never leaves a negative offset");
        }
        (void) cut;
    }

    // 3f. found by the bug hunt: a paste is refused, with nothing placed, when a clip would land on a track of the other kind
    {
        Session s;
        olympus::Editor ed (s);
        juce::String err;
        ed.addTrack (tone, "A", err);
        ed.addMidiTrack ("M");
        ed.copyClip ({ 0, 0, false }, err);
        const auto refused = ed.pasteClips (1, 0, err);
        test::check (refused.empty() && s.tracks[0]->clips.size() == 1 && s.tracks[1]->midiClips.empty() && s.tracks[1]->clips.empty() && ! err.isEmpty(),
                     "an audio clip pasted on a MIDI track is refused and nothing is placed: " + err);
        test::check (! ed.pasteClips (0, 0, err).empty() && s.tracks[0]->clips.size() == 2, "the same paste on an audio track still works");
    }

    // 3g. found by the bug hunt: edits that change nothing record no undo step, and a frozen track takes no new clip
    {
        Session s;
        olympus::Editor ed (s);
        juce::String err;
        ed.addTrack (tone, "T", err);
        ed.setClipLock (0, 0, true, err);
        ed.moveClip (0, 0, 24000, err);
        const auto depth = ed.undoDepthForTest();
        ed.moveClip (0, 0, 24003, err); // snaps back to the tick it is on
        test::check (s.tracks[0]->clips[0].start == 24000 && ed.undoDepthForTest() == depth, "moving a beat-locked clip within its own tick changes nothing and records no step");
        ed.writeAutomationSegment (0, "volume", 100, 100, 0.5f);
        const auto stepsFirst = ed.undoDepthForTest();
        ed.writeAutomationSegment (0, "volume", 100, 100, 0.5f);
        test::check (ed.undoDepthForTest() == stepsFirst, "writing the same automation point again records no step");
        s.tracks[0]->frozen = true;
        const auto added = ed.addClip (0, tone, 0, 0, 0, err);
        test::check (! added.valid() && s.tracks[0]->clips.size() == 1, "a clip is not added to a frozen track: " + err);
        s.tracks[0]->frozen = false;
    }

    // 3h. found by the bug hunt: set_track with several kinds of change is all or nothing (here the freeze is refused after the output was moved)
    {
        Session s;
        olympus::Editor ed (s);
        juce::String err;
        ed.addTrack (tone, "T", err);
        const int bus = ed.addBusTrack ("Bus", err);
        olympus::McpServer server (s);
        const auto frozen = toolCall (server, "set_track", "{\"track\":0,\"frozen\":true}");
        const auto before = s.toXml (juce::File())->toString();
        const auto r = toolCall (server, "set_track", "{\"track\":0,\"outputTrack\":" + juce::String (bus) + ",\"frozen\":true,\"gain_db\":-3}");
        test::check (! (bool) frozen["isError"] && (bool) r["isError"] && s.tracks[0]->outputTrack == -1 && s.toXml (juce::File())->toString() == before,
                     "set_track whose freeze is refused leaves the output, the gain and the history as they were: " + toolText (r).substring (0, 120));
    }

    // 3i. found by the bug hunt: a plugin's wet, a loaded preset and a set state are undo steps; a surround file's loudness counts its surround channels
    {
        Session s;
        insertcheck::prepare (s);
        olympus::Editor ed (s);
        juce::String err;
        ed.addTrack (tone, "T", err);
        ed.addPlugin (0, "Test Gain", -1, err);
        olympus::McpServer server (s);
        const auto w = toolCall (server, "set_plugin_wet", "{\"track\":0,\"slot\":0,\"wet\":0.5}");
        test::check (! (bool) w["isError"] && std::abs (s.tracks[0]->chain[0]->wet - 0.5f) < 1.0e-6f, "set_plugin_wet sets the wet");
        test::check (! (bool) toolCall (server, "undo", "{}")["isError"] && std::abs (s.tracks[0]->chain[0]->wet - 1.0f) < 1.0e-6f, "and one undo puts it back");
        const auto p = toolCall (server, "load_preset", "{\"track\":0,\"slot\":0,\"preset\":1}");
        const auto u = toolCall (server, "undo", "{}");
        test::check (! (bool) p["isError"] && ! (bool) u["isError"], "load_preset is an undo step: " + toolText (u).substring (0, 80));

        juce::AudioBuffer<float> surround (3, 48000 * 4);
        surround.clear();
        for (int i = 0; i < surround.getNumSamples(); ++i)
            surround.setSample (2, i, 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / 48000.0));
        const auto lp = olympus::analyze::detail::computeLoudnessAndPeaks (surround, 48000.0, false);
        test::check (lp.integratedLufs > -30.0, test::fmt ("a sound on the third channel of three counts in the loudness (%.1f LUFS)", lp.integratedLufs));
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
            const auto dots = olympus::dawproject::AudioArchive (file).extract ("audio/..", root.getChildFile ("dots-out"), why);
            test::check (dots == juce::File() && root.getChildFile ("dots-out").getNumberOfChildFiles (juce::File::findFiles) == 0, "an entry named .. is not extracted");
        }
        test::check (root.getChildFile ("none-out").getNumberOfChildFiles (juce::File::findFiles) == 0, "a missing audio file leaves no file behind");
    }
}
