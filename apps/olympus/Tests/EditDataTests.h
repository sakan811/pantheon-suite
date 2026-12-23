// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [123] Edits that used to give the wrong sound or the wrong data: automation follows its plugin and leaves with its instrument, a snapshot is
// converted to the session's rate, a MIDI clip's controllers move with its left edge, copy_chain keeps the sidechains, trim_clip checks both
// edges, a gain point never eats another, a comp of a muted take sounds, a marker is followed by its place, and two programs share one
// settings file.
inline void editDataChecks()
{
    using olympus::AutoCurveType;
    using olympus::AutoMode;
    using olympus::Editor;
    using olympus::MidiController;
    using olympus::Session;
    using olympus::Settings;
    std::printf ("[123] edits keep sound and data: slot automation, instrument automation, snapshot rate, controllers at a trimmed edge, copied sidechains, "
                 "trim_clip's edges, gain points, a muted take's comp, markers, shared settings, automation modes\n");
    juce::String err;
    const auto folder = tempFolder().getChildFile ("edit-data");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto gainParam = [] (olympus::Slot& slot) { return slot.instance->getParameters()[0]->getValue(); };

    // 1. a plugin put in before an automated one: the lane, the lane shown and what is driven stay with the automated plugin
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (insertcheck::dc ("data-a", 0.25f), "A", err);
        ed.addPlugin (0, "Test Clip", -1, err);
        ed.addPlugin (0, "Test Gain", -1, err);
        ed.addAutomationPoint (0, "plugin:0:0", 0, 0.25f, AutoCurveType::Linear, err);
        ed.addAutomationPoint (0, "plugin:1:0", 0, 0.75f, AutoCurveType::Linear, err);
        ed.addAutomationPoint (0, "volume", 0, 0.5f, AutoCurveType::Linear, err);
        s.tracks[0]->activeAutoTarget = "plugin:1:0";
        auto& t = *s.tracks[0];
        const bool added = ed.addPlugin (0, "Test Delay", 1, err);
        test::check (added && t.automation.size() == 3 && t.automation[0].targetId == "plugin:0:0" && t.automation[1].targetId == "plugin:2:0" && t.automation[1].slotIndex == 2
                         && t.automation[2].targetId == "volume" && t.automation[2].slotIndex == -1 && t.activeAutoTarget == "plugin:2:0",
                     "a plugin added at slot 1 moves the lane of slot 1 to slot 2; slot 0, the volume and the lane shown stay right: " + err);
        insertcheck::level (s);
        test::check (std::abs (gainParam (*t.chain[2]) - 0.75f) < 1e-4f && std::abs (gainParam (*t.chain[1]) - 0.5f) < 1e-4f && std::abs (gainParam (*t.chain[0]) - 0.25f) < 1e-4f,
                     test::fmt ("in playback the lane drives the plugin it was written for (slot 2 at %.2f), not the new one", (double) gainParam (*t.chain[2])));
        const bool undone = ed.undo();
        test::check (undone && s.tracks[0]->chain.size() == 2 && s.tracks[0]->automation[1].targetId == "plugin:1:0", "one undo takes the plugin out and the lane back to slot 1");
        ed.addPlugin (0, "Test Delay", -1, err);
        test::check (s.tracks[0]->automation[1].targetId == "plugin:1:0", "a plugin added at the end moves no lane");
    }

    // 2. the instrument's automation goes with the instrument, in its undo step
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        const int k = ed.addMidiTrack ("Keys");
        ed.addPlugin (k, "Test Gain", -1, err);
        ed.setTrackInstrument (k, "Test Note", err);
        const auto write = [&]
        {
            ed.addAutomationPoint (k, "plugin:-1:0", 0, 0.9f, AutoCurveType::Linear, err);
            ed.addAutomationPoint (k, "plugin:-1:1", 0, 0.9f, AutoCurveType::Linear, err);
            ed.addAutomationPoint (k, "plugin:0:0", 0, 0.5f, AutoCurveType::Linear, err);
            ed.addAutomationPoint (k, "pan", 0, 0.5f, AutoCurveType::Linear, err);
        };
        write();
        s.tracks[0]->activeAutoTarget = "plugin:-1:0";
        int lanes = -1;
        const bool changed = ed.setTrackInstrument (k, "Test Gain", err, &lanes);
        insertcheck::level (s);
        auto& t = *s.tracks[0];
        test::check (changed && lanes == 2 && t.automation.size() == 2 && t.automation[0].targetId == "plugin:0:0" && t.automation[1].targetId == "pan" && t.activeAutoTarget == "volume",
                     test::fmt ("another instrument: %d instrument lanes go, the chain's and the pan's stay", lanes));
        test::check (std::abs (gainParam (*t.instrument) - 0.5f) < 1e-4f, test::fmt ("the new instrument keeps its own setting (%.2f, the old lane said 0.90)", (double) gainParam (*t.instrument)));
        const bool undone = ed.undo();
        test::check (undone && s.tracks[0]->instrument != nullptr && s.tracks[0]->instrument->plugin == "Test Note" && s.tracks[0]->automation.size() == 4, "one undo brings the instrument and its lanes back");
        olympus::McpServer server (s);
        const auto r = toolCall (server, "remove_plugin", "{\"track\":0,\"slot\":-1}");
        test::check (! (bool) r["isError"] && (int) toolJson (r)["automation_lanes_removed"] == 2 && s.tracks[0]->instrument == nullptr && s.tracks[0]->automation.size() == 2,
                     "remove_plugin of the instrument says 2 lanes went with it");
        toolCall (server, "undo", "{}");
        test::check (s.tracks[0]->instrument != nullptr && s.tracks[0]->automation.size() == 4, "and the server's undo brings both back");
    }

    // 3. a snapshot taken at 48 kHz and restored at 96 kHz: every position is the same time
    {
        Session s;
        insertcheck::prepare (s);
        olympus::McpServer server (s);
        Editor ed (s);
        const auto file = insertcheck::dc ("data-rate", 0.25f);
        ed.addTrack (file, "A", err);
        ed.moveClip (0, 0, 48000, err);
        ed.setClipFades (0, 0, 480, 960, err);
        ed.addClipGainPoint (0, 0, 12000, -6.0f, err);
        ed.addMarker ("Half", 24000);
        ed.addMarker ("Beat", 96000, true);
        ed.setLoop (24000, 72000, true);
        ed.addAutomationPoint (0, "volume", 36000, 0.5f, AutoCurveType::Linear, err);
        const int keys = ed.addMidiTrack ("Keys");
        ed.addMidiClip (keys, 24000, 48000, "M", err);
        ed.addPlugin (0, "Test Gain", -1, err);
        const auto saved = toolCall (server, "save_snapshot", "{\"name\":\"at 48\"}");
        const bool adopted = s.adoptRate (96000.0, err);
        toolCall (server, "set_master", "{\"master_db\":-9}");
        const auto atHigh = s.toXml (juce::File())->toString();
        const auto r = toolCall (server, "restore_snapshot", "{\"name\":\"at 48\"}");
        test::check (! (bool) saved["isError"] && adopted && ! (bool) r["isError"] && s.sampleRate == 96000.0 && s.tempo.sampleRate == 96000.0 && s.masterDb == 0.0f, "the snapshot is restored, the session stays at 96 kHz");
        const auto& c = s.tracks[0]->clips[0];
        test::check (c.start == 96000 && c.length == 96000 && c.fadeIn == 960 && c.fadeOut == 1920 && c.gainEnv.size() == 1 && c.gainEnv[0].at == 24000 && c.audio != nullptr && c.audio->getNumSamples() == 96000,
                     "the clip is still at 1 s for 1 s, its fades, gain point and audio at the new rate (start " + juce::String (c.start) + ")");
        test::check (s.markers.size() == 2 && s.markers[0].start == 48000 && s.markers[1].start == 192000 && s.loopStart == 48000 && s.loopEnd == 144000 && s.loopOn
                         && s.tracks[0]->automation[0].points[0].sample == 72000,
                     "markers (the locked one too), the loop and the automation are at their times");
        test::check (s.tracks[1]->midiClips[0].start == 48000 && s.tracks[1]->midiClips[0].length == 96000, "the MIDI clip is at 0.5 s for 1 s");
        auto* gain = dynamic_cast<test::GainPlugin*> (s.tracks[0]->chain[0]->instance.get());
        test::check (gain != nullptr && gain->preparedRate == 96000.0, "the plugin runs at 96 kHz");
        ed.addClip (0, file, 0, 0, 0, err);
        test::check (s.tracks[0]->clips.back().length == 96000, "a file added afterwards is read at 96 kHz too, not taken from the snapshot's rate");
        toolCall (server, "undo", "{}");
        test::check (s.toXml (juce::File())->toString() == atHigh, "one undo brings back the 96 kHz project as it was");
    }

    // 3b. the same with audio that only a 96 kHz session can hold: the undo brings the file back, not a copy that went through 48 kHz
    {
        Session s;
        insertcheck::prepare (s);
        olympus::McpServer server (s);
        Editor ed (s);
        const auto file = folder.getChildFile ("tone96.wav");
        {
            juce::AudioBuffer<float> tone (2, 96000);
            for (int i = 0; i < tone.getNumSamples(); ++i)
                for (int ch = 0; ch < 2; ++ch)
                    tone.setSample (ch, i, 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 30000.0 * i / 96000.0));
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (file), 96000.0, 2, 24, {}, 0));
            test::check (writer != nullptr && writer->writeFromAudioSampleBuffer (tone, 0, tone.getNumSamples()), "(a 30 kHz tone at 96 kHz)");
        }
        ed.addTrack (insertcheck::dc ("data-rate-tone", 0.25f), "48 kHz", err);   // the first file sets the session's rate
        ed.addTrack (file, "Tone", err);
        const bool at48 = s.sampleRate == 48000.0;
        const bool saved = ! (bool) toolCall (server, "save_snapshot", "{\"name\":\"tone 48\"}")["isError"];
        ed.removeTrack (1, err);
        s.adoptRate (96000.0, err);
        ed.addTrack (file, "Tone", err);
        const auto before = s.tracks[1]->clips[0].audio;
        const bool restored = ! (bool) toolCall (server, "restore_snapshot", "{\"name\":\"tone 48\"}")["isError"] && s.tracks[1]->clips[0].audio != before;
        toolCall (server, "undo", "{}");
        const auto after = s.tracks[1]->clips[0].audio;
        float off = 9.0f;
        if (before != nullptr && before->getNumSamples() == 96000)
        {
            off = 0.0f;
            for (int i = 0; i < 96000; ++i)
                off = std::max (off, std::abs (before->getSample (0, i) - 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 30000.0 * i / 96000.0)));
        }
        test::check (off < 1.0e-4f, test::fmt ("(the clip holds the file as it is: off by %.6f at most)", off));
        float worst = before != nullptr && after != nullptr && before->getNumSamples() == after->getNumSamples() ? 0.0f : 9.0f;
        for (int i = 0; worst < 9.0f && i < before->getNumSamples(); ++i)
            worst = std::max (worst, std::abs (before->getSample (0, i) - after->getSample (0, i)));
        test::check (at48 && saved && restored && s.sampleRate == 96000.0 && worst < 1.0e-6f, test::fmt ("undo after the restore plays the file itself (the samples differ by %.6f at most)", worst));
    }

    // 4. the left edge of a MIDI clip: controllers move with the notes and what is held at the new start is set there
    {
        Session s;
        Editor ed (s);
        const auto event = [] (double beat, int value, int number, MidiController::Kind kind = MidiController::Kind::Cc)
        {
            MidiController c;
            c.beat = beat;
            c.kind = kind;
            c.number = number;
            c.value = value;
            return c;
        };
        const int t = s.addMidiTrack ("Keys");
        ed.addMidiClip (t, 0, 192000, "A", err);   // 8 beats at 120 bpm and 48 kHz
        s.adoptRate (48000.0, err);
        ed.addMidiNote (t, 0, 3.0, 1.0, 60, 100, 1, err);
        int added = 0;
        ed.addMidiControllers (t, 0, { event (0.0, 127, 64), event (1.0, 900, 0, MidiController::Kind::Bend), event (1.5, 20, 1), event (2.0, 90, 1), event (3.0, 0, 64), event (5.0, 0, 0, MidiController::Kind::Bend) }, false, added, err);
        const auto base = s.tracks[0]->midiClips[0];
        const auto now = [&]() -> const std::vector<MidiController>& { return s.tracks[0]->midiClips[0].controllers; };
        const auto has = [&] (double beat, int value, int number, MidiController::Kind kind = MidiController::Kind::Cc)
        {
            return std::count_if (now().begin(), now().end(), [&] (const MidiController& c) { return std::abs (c.beat - beat) < 1e-6 && c.value == value && c.number == number && c.kind == kind; }) == 1;
        };
        const bool trimmed = ed.resizeMidiClipStart (t, 0, 48000, err);   // 2 beats later
        test::check (added == 6 && trimmed && std::abs (s.tracks[0]->midiClips[0].notes[0].startBeat - 1.0) < 1e-6 && has (1.0, 0, 64) && has (3.0, 0, 0, MidiController::Kind::Bend),
                     "2 beats cut off the left: the note, the pedal up and the bend's end are 2 beats earlier in the clip, so at the same time");
        test::check (now().size() == 5 && has (0.0, 127, 64) && has (0.0, 900, 0, MidiController::Kind::Bend) && has (0.0, 90, 1),
                     "the pedal and the bend held over the cut are set at the new start; the controller set on it keeps its own value (90, not 20) once");
        ed.undo();
        test::check (now().size() == 6 && has (3.0, 0, 64), "one undo brings them back");
        // a drag goes from the clip as it was grabbed: in too far and back out loses nothing
        ed.resizeMidiClipStart (t, 0, 120000, err, &base);
        ed.resizeMidiClipStart (t, 0, 24000, err, &base);
        test::check (now().size() == 6 && has (0.0, 900, 0, MidiController::Kind::Bend) && has (0.5, 20, 1) && has (2.0, 0, 64) && has (0.0, 127, 64), "a drag 5 beats in and back to 1 beat has every controller after that beat");
    }

    // 5. copy_chain keeps the sidechain sources that can be kept and names the others
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        olympus::McpServer server (s);
        for (const char* n : { "A", "B", "C", "D" }) ed.addTrack (insertcheck::dc ("data-sc", 0.125f), n, err);
        const int bus = ed.addBusTrack ("Bus", err);
        ed.setTrackOutput (3, bus, err);
        for (int i = 0; i < 2; ++i) ed.addPlugin (0, "Test Sidechain", -1, err);
        ed.setSlotSidechain (0, 0, 1, err);
        ed.setSlotSidechain (0, 1, bus, err);
        const auto r = toolCall (server, "copy_chain", "{\"from_track\":0,\"to_tracks\":[1,2,3]}");
        const auto answer = toolJson (r);
        juce::StringArray dropped;   // an index past its end is an empty text, so a missing line fails its check
        if (const auto* lines = answer["sidechains_dropped"].getArray())
            for (const auto& line : *lines) dropped.add (line.toString());
        const auto source = [&] (int track, int slot) { return s.tracks[(size_t) track]->chain[(size_t) slot]->sidechainTrack; };
        test::check (! (bool) r["isError"] && source (2, 0) == 1 && source (2, 1) == bus, "a target that can be keyed from both sources keeps both");
        test::check (source (1, 0) == -1 && source (1, 1) == bus && source (3, 0) == -1 && source (3, 1) == -1,
                     "left off: B keyed from itself, D keyed from the bus it plays into, and D keyed from B, which that bus now keys");
        test::check (dropped.size() == 3 && dropped[0].contains ("Track 'B', slot 0 (Test Sidechain)") && dropped[0].contains ("itself")
                         && dropped[1].contains ("Track 'D', slot 0") && dropped[1].contains ("feedback cycle")
                         && dropped[2].contains ("Track 'D', slot 1") && dropped[2].contains ("feedback cycle"),
                     "and each is named: " + dropped[0] + " / " + dropped[1] + " / " + dropped[2]);
    }

    // 6. trim_clip moves both edges to the right place, or refuses
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        olympus::McpServer server (s);
        ed.addTrack (insertcheck::dc ("data-trim", 0.25f), "A", err);   // 1 s
        ed.trimEnd (0, 0, 12000, err);
        const auto clip = [&]() -> const olympus::Clip& { return s.tracks[0]->clips[0]; };
        const auto xml = s.toXml (juce::File())->toString();
        const auto alone = toolCall (server, "trim_clip", "{\"track\":0,\"clip\":0,\"start_seconds\":0.5}");
        test::check ((bool) alone["isError"] && toolText (alone).contains ("before the clip's end (0.250 s)") && s.toXml (juce::File())->toString() == xml, "a start at 0.5 s in a clip that ends at 0.25 s is refused: " + toolText (alone));
        const auto crossed = toolCall (server, "trim_clip", "{\"track\":0,\"clip\":0,\"start_seconds\":0.2,\"end_seconds\":0.1}");
        test::check ((bool) crossed["isError"] && s.toXml (juce::File())->toString() == xml, "a start after the new end is refused and moves neither edge");
        const auto beyond = toolCall (server, "trim_clip", "{\"track\":0,\"clip\":0,\"start_seconds\":1.5,\"end_seconds\":2}");
        test::check ((bool) beyond["isError"] && toolText (beyond).contains ("audio ends there") && s.toXml (juce::File())->toString() == xml, "a range past the clip's audio is refused with the reason");
        const auto both = toolCall (server, "trim_clip", "{\"track\":0,\"clip\":0,\"start_seconds\":0.5,\"end_seconds\":0.75}");
        test::check (! (bool) both["isError"] && clip().start == 24000 && clip().offset == 24000 && clip().length == 12000, "with an end given too, 0.5 to 0.75 s is where the clip plays (start " + juce::String (clip().start) + ")");
        const auto back = toolCall (server, "trim_clip", "{\"track\":0,\"clip\":0,\"start_seconds\":0.1,\"end_seconds\":0.3}");
        test::check (! (bool) back["isError"] && clip().start == 4800 && clip().offset == 4800 && clip().length == 9600, "and both edges back to 0.1 to 0.3 s, before the old start");
    }

    // 7. a gain point dragged over another, sample by sample and onto it
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (insertcheck::dc ("data-gain", 0.25f), "A", err);
        for (const auto& p : { std::pair<int, float> { 1000, -3.0f }, { 2000, -6.0f }, { 3000, -9.0f } }) ed.addClipGainPoint (0, 0, p.first, p.second, err);
        const auto points = [&]() -> const std::vector<olympus::ClipGainPoint>& { return s.tracks[0]->clips[0].gainEnv; };
        int held = 0;
        {
            Editor::Gesture g (ed, "Move gain point");
            for (int at : { 1500, 2000, 2500 }) held = ed.moveClipGainPoint (0, 0, held, at, -3.0f, err);
        }
        test::check (points().size() == 3 && held == 1 && points()[0].at == 2000 && points()[0].db == -6.0f && points()[1].at == 2500 && points()[1].db == -3.0f, "a drag of the first point over the second keeps both, each with its gain");
        ed.undo();
        const int onto = ed.moveClipGainPoint (0, 0, 0, 2000, -1.0f, err);
        test::check (onto == 0 && points().size() == 3 && points()[0].at == 1999 && points()[0].db == -1.0f && points()[1].at == 2000 && points()[1].db == -6.0f, "let go on the second from the left, it stops one sample before it");
        const int right = ed.moveClipGainPoint (0, 0, 2, 1999, -9.0f, err);
        test::check (right == 2 && points().size() == 3 && points()[2].at == 2001 && points()[1].at == 2000, "from the right it stops after the last one there");
    }

    // 8. a comp of a muted take sounds
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (insertcheck::dc ("data-comp", 0.25f), "A", err);
        ed.setTakeOf ({ 0, 0 }, 0, 0, err);
        ed.setClipMute (0, 0, true, err);
        const float silent = insertcheck::level (s);
        const auto comp = ed.compTake (0, 0, 2400, 24000, err);
        test::check (comp.valid() && silent == 0.0f && s.tracks[0]->clips[0].mute && ! s.tracks[0]->clips[1].mute && insertcheck::is (insertcheck::level (s), 0.25f),
                     test::fmt ("the muted take is silent and the comp from it plays at 0.25 (got %f)", (double) insertcheck::level (s)));
    }

    // 9. moving a beat-locked marker past others answers with its own place
    {
        Session s;
        s.adoptRate (48000.0, err);
        Editor ed (s);
        ed.addMarker ("Same", 24000, true);
        ed.addMarker ("Same", 48000, true);
        ed.addMarker ("Same", 72000, true);
        int at = 0;
        const bool moved = ed.moveMarker (0, 60000, err, &at) && ed.moveMarker (at, 96000, err, &at);
        test::check (moved && at == 2 && s.markers[0].start == 48000 && s.markers[1].start == 72000 && s.markers[2].start == 96000, "three markers of one name: the first moved to the end, the others where they were");
    }

    // 10. two programs, one settings file: neither undoes what the other wrote. One after the other in this process, so it is the merge that is
    // tested; the lock between two running programs is not.
    {
        const auto file = folder.getChildFile ("settings.xml");
        const auto path = [&] (const char* n) { return folder.getChildFile (n).getFullPathName(); };
        Settings start;
        start.countInBars = 2;
        start.recentProjects.add (path ("old.olympus"));
        start.save (file);
        Session s;
        olympus::McpServer server (s);
        server.setSettingsFile (file);
        Settings window = Settings::load (file);   // the window, started beside the server
        toolCall (server, "save_project", "{\"path\":\"" + path ("server.olympus") + "\"}");
        window.renderBits = 24;
        window.saveShared (file, [&] (Settings& st) { st.addRecent (path ("window.olympus")); });
        auto disk = Settings::load (file);
        test::check (disk.recentProjects == juce::StringArray (path ("window.olympus"), path ("server.olympus"), path ("old.olympus")) && disk.renderBits == 24, "the window's project joins the one the server saved since the window read the file");
        const auto listed = toolJson (toolCall (server, "list_recent", "{}"));
        test::check ((int) listed["count"] == 3 && listed["recent"][0]["path"].toString() == path ("window.olympus"), "list_recent shows the window's project at once");
        window.saveShared (file, [&] (Settings& st) { st.templateFolder = folder.getFullPathName(); });
        toolCall (server, "save_project", "{\"path\":\"" + path ("second.olympus") + "\"}");
        disk = Settings::load (file);
        test::check (disk.templateFolder == folder.getFullPathName() && disk.recentProjects.size() == 4 && disk.recentProjects[0] == path ("second.olympus") && disk.countInBars == 2 && disk.renderBits == 24,
                     "the server's next save keeps the window's template folder and its other settings");
        test::check ((int) toolJson (toolCall (server, "list_templates", "{}"))["count"] == 2, "and list_templates uses that folder");
        toolCall (server, "set_template_folder", "{}");
        window.countInBars = 1;
        window.saveShared (file);
        disk = Settings::load (file);
        test::check (disk.templateFolder.isEmpty() && disk.recentProjects.size() == 4 && disk.countInBars == 1, "a window save for another setting brings back neither the template folder the server cleared nor an old list");
    }

    // 11. an automation mode only for a plugin that is there
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (insertcheck::dc ("data-mode", 0.25f), "A", err);
        ed.addPlugin (0, "Test Gain", -1, err);
        olympus::McpServer server (s);
        const auto label = ed.undoLabel();
        const auto slot = toolCall (server, "set_automation_mode", "{\"track\":0,\"target\":\"plugin:1:0\",\"mode\":\"touch\"}");
        const auto inst = toolCall (server, "set_automation_mode", "{\"track\":0,\"target\":\"plugin:-1:0\",\"mode\":\"touch\"}");
        test::check ((bool) slot["isError"] && toolText (slot).contains ("No plugin 1 on track 0") && (bool) inst["isError"] && toolText (inst).contains ("No instrument") && s.tracks[0]->automation.empty() && ed.undoLabel() == label,
                     "a slot past the chain's end and a missing instrument are refused, and no lane is made: " + toolText (slot));
        const bool ok = ed.setAutomationMode (0, "plugin:0:0", AutoMode::Touch, err);
        test::check (ok && s.tracks[0]->automation.size() == 1, "the slot that is there takes the mode");
    }
}
