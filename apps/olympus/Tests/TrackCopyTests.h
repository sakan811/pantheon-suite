// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"
#include "TrackMoveTests.h"

#include <cstdio>
#include <functional>

// [130] A track duplicated: the copy holds everything the project saves of a track, sounds the same, and every number that named a track before still names it.
inline void trackCopyChecks()
{
    using namespace trackmovecheck;
    std::printf ("[130] Duplicating a track: all that is saved of it, the same stem, the others' routing, scenes and sums, identities and take groups of its own, "
                 "frozen, a bus, a plugin that is not installed, one undo step, refusals, duplicate_track\n");
    tempFolder().getChildFile ("move").createDirectory();
    juce::String err;

    // What the project writes of a track, without what the copy has of its own.
    const auto saved = [] (const Session& s, int index)
    {
        const auto xml = s.toXml (juce::File());
        int i = 0;
        for (auto* e : xml->getChildWithTagNameIterator ("Track"))
            if (i++ == index)
            {
                for (const char* own : { "name", "armed", "mixOrder" }) e->removeAttribute (own);
                const std::function<void (juce::XmlElement&)> strip = [&strip] (juce::XmlElement& parent)   // the clips of the playlists too
                {
                    for (auto* c : parent.getChildIterator()) { c->removeAttribute ("takeGroup"); strip (*c); }
                };
                strip (*e);
                return e->toString();
            }
        return juce::String();
    };

    // 1. a track with something in every field, between others
    {
        Session s;
        Editor ed (s);
        build (s, ed, err);
        ed.addGroup ("Band", err);
        ed.setTrackGroup (0, 0, err);
        ed.setTrackColour (0, 0xFF336699, err);
        ed.setTrackPolarity (0, true, err);
        ed.setTrackPan (0, -0.25f, err);
        ed.setTrackWidth (0, 0.5f, err);
        ed.setTrackMutePreSends (0, false, err);
        ed.setTrackSoloIsolate (0, true, err);
        ed.setTrackMonitor (0, olympus::MonitorMode::Auto, err);
        ed.addPlugin (0, "Test Sidechain", -1, err, false, 1);
        ed.addPlugin (0, "Test Gain", -1, err, true);
        ed.setPluginWet (0, 1, 0.5f, err);
        s.tracks[0]->chain[1]->instance->setCurrentProgram (1);
        s.setTrackArm (0, true, err, true);
        s.setTrackInput (0, 3, -1, err);
        s.tracks[0]->clips[0].takeGroup = 0;
        ed.addAutomationPoint (0, "volume", 100, 0.5f, olympus::AutoCurveType::Linear, err);
        ed.addAutomationPoint (0, "plugin:1:0", 200, 0.75f, olympus::AutoCurveType::Linear, err);
        ed.newPlaylist (0, "Alt", true, err);
        ed.setTrackMute (0, false, err);
        ed.saveScene ("Mix", false, err);
        const auto routing = routes (s), scene = sceneByName (s, 0);
        const auto first = render (s, "copy-first", err);
        const auto before = xmlOf (s);   // after a render: the automation has moved the plugin's parameter
        const auto stems = stemsByName (s, first);
        const auto depth = ed.undoDepthForTest();

        juce::StringArray problems;
        const int copy = ed.duplicateTrack (0, {}, err, &problems);
        test::check (copy == 1 && names (s) == "Vox Vox copy Drums Verb Bass Sub Pad Keys" && problems.isEmpty(), "the copy is after its track, with a name of its own: " + names (s).toStdString() + " " + err.toStdString());
        if (copy != 1) return;
        const auto original = saved (s, 0), copied = saved (s, 1);
        test::check (original.isNotEmpty() && original == copied, "the project writes the same of both");
        if (original != copied) std::printf ("%s\n%s\n", original.toRawUTF8(), copied.toRawUTF8());
        test::check (copied.contains ("GainPoint") == original.contains ("GainPoint") && copied.contains ("AutomationLane") && copied.contains ("sidechainTrack=\"2\"") && copied.contains ("<Playlist"),
                     "with its automation, its sidechain from Drums (now 2) and its playlists");
        test::check (s.tracks[0]->armed && ! s.tracks[1]->armed && s.tracks[1]->inputLeft == 3 && s.tracks[1]->inputRight == -1, "the copy is not armed, and keeps the input");
        test::check (s.tracks[1]->chain[1]->instance != s.tracks[0]->chain[1]->instance && s.tracks[1]->chain[1]->instance->getCurrentProgram() == 1, "its plugins are its own, with the settings");
        test::check (ed.undoDepthForTest() == depth + 1 && ed.undoLabel() == "Duplicate track", "one undo step");

        // the others: the same routing and scene by name, and the same sums while the copy is silent
        auto others = juce::StringArray::fromTokens (routes (s), ";", {});
        for (int i = others.size(); --i >= 0;)
            if (others[i].trim().startsWith ("Vox copy")) others.remove (i);
        for (auto& line : others) line = line.trim();
        test::check (others.joinIntoString ("; ") == routing, "every other route names the same tracks: " + others.joinIntoString ("; ").toStdString());
        test::check (sceneByName (s, 0) == scene && ! s.scenes[0]->records (1), "the scene's strips too, and it knows nothing of the copy");
        const auto doubled = render (s, "copy-doubled", err);
        const auto after = stemsByName (s, doubled);
        test::check (after.at ("Vox copy") == stems.at ("Vox") && after.at ("Vox") == stems.at ("Vox") && after.at ("Drums") == stems.at ("Drums"), "the copy's stem is the track's, byte for byte");
        test::check (doubled.mixBytes != first.mixBytes, "and it is heard in the mix");
        ed.setTrackOutput (1, -1, err);
        ed.setTrackSends (1, {}, err);
        ed.setTrackMute (1, true, err, true);   // alone: the copy is in its track's group
        test::check (render (s, "copy-muted", err).mixBytes == first.mixBytes, "with the copy muted the mix is the same bytes as before");
        for (int i = 0; i < 3; ++i) ed.undo();
        ed.undo();
        test::check (xmlOf (s) == before && ed.redo() && names (s) == "Vox Vox copy Drums Verb Bass Sub Pad Keys" && saved (s, 1) == copied, "undo takes the copy away, redo brings it back");

        test::check (ed.duplicateTrack (0, {}, err) == 1 && s.tracks[1]->name == "Vox copy 2" && ed.duplicateTrack (8, " Last ", err) == 9 && s.tracks[9]->name == "Last", "a second copy has another name, and the last track is copied to the end");
    }

    // 2. what is a clip's or a take's own; the audio is shared and its file is not read again
    {
        Session s;
        Editor ed (s);
        prepare (s);
        const auto file = noise ("takes", 5);
        ed.addTrack (file, "Takes", err);
        s.addClip (0, file, 6000, err);
        s.tracks[0]->clips[0].takeGroup = 0;
        s.tracks[0]->clips[1].takeGroup = 2;
        s.tracks[0]->clips[1].takeIndex = 1;
        const int keys = ed.addMidiTrack ("Keys");
        ed.addMidiClip (keys, 0, 48000, "Riff", err);
        file.deleteFile();
        test::check (ed.duplicateTrack (0, {}, err) == 1 && s.tracks[1]->clips.size() == 2 && s.tracks[1]->clips[1].audio == s.tracks[0]->clips[1].audio && s.tracks[1]->clips[1].audio != nullptr,
                     "the copy shares the audio, also when its file has gone");
        const auto& c = s.tracks[1]->clips;
        test::check (c[0].takeGroup == 3 && c[1].takeGroup == 4 && c[1].takeIndex == 1, test::fmt ("its takes are in groups of their own (%d, %d)", c[0].takeGroup, c[1].takeGroup));
        test::check (ed.duplicateTrack (2, {}, err) == 3 && s.tracks[3]->isMidi && s.tracks[3]->synth != nullptr && s.tracks[3]->midiClips.size() == 1
                         && ! (s.tracks[3]->midiClips[0].identity == s.tracks[2]->midiClips[0].identity),
                     "a MIDI clip of the copy is another clip, and it has a synth of its own");

        test::check (ed.setTrackInstrument (2, "Test Note", err), "(an instrument: " + err.toStdString() + ")");
        s.tracks[2]->instrument->instance->setCurrentProgram (1);
        const bool lane = ed.addAutomationPoint (2, "plugin:-1:0", 300, 0.25f, olympus::AutoCurveType::Linear, err) >= 0;
        const int played = ed.duplicateTrack (2, "Played", err);
        test::check (lane && played == 3 && s.tracks[3]->instrument != nullptr && s.tracks[3]->instrument->plugin == "Test Note" && s.tracks[3]->instrument->instance != nullptr
                         && s.tracks[3]->instrument->instance != s.tracks[2]->instrument->instance && saved (s, 2).contains ("plugin:-1:0") && saved (s, 2) == saved (s, 3),
                     "a hosted instrument is copied with its settings and its automation, as a plugin of its own " + err.toStdString());
    }

    // 3. a bus, a frozen track, a plugin that is not installed
    {
        Session s;
        Editor ed (s);
        build (s, ed, err);
        test::check (ed.duplicateTrack (4, {}, err) == 5 && s.tracks[5]->isBus() && s.tracks[0]->outputTrack == 4, "a copied bus is a bus, and Vox still goes to the first one");
        test::check (ed.freezeTrack (1, tempFolder().getChildFile ("move").getChildFile ("copy-frozen.wav"), err) && ed.duplicateTrack (1, {}, err) == 2 && s.tracks[2]->frozen
                         && s.tracks[2]->frozenAudio == s.tracks[1]->frozenAudio && s.tracks[2]->frozenAudio != nullptr,
                     "the copy of a frozen track is frozen, on the same audio");
        test::check (ed.unfreezeTrack (1, err) && ! s.tracks[1]->frozen && s.tracks[2]->frozen && s.tracks[2]->frozenFile.existsAsFile(), "unfreezing one leaves the other");

        auto& slot = *s.tracks[1]->chain[0];
        slot.instance.reset();
        slot.plugin = "Not Installed";
        slot.savedState = juce::MemoryBlock ("abc", 3);
        juce::StringArray problems;
        const int copy = ed.duplicateTrack (1, "Missing", err, &problems);
        test::check (copy == 2 && s.tracks[2]->chain.size() == 1 && s.tracks[2]->chain[0]->plugin == "Not Installed" && s.tracks[2]->chain[0]->savedState == juce::MemoryBlock ("abc", 3) && problems.size() == 1,
                     "a plugin that is not installed keeps its place and its settings, and is named: " + problems.joinIntoString ("; ").toStdString());
    }

    // 4. the refusals, and the server's tool
    {
        Session s;
        Editor ed (s);
        build (s, ed, err);
        const auto before = xmlOf (s);
        const int depth = ed.undoDepthForTest();
        test::check (ed.duplicateTrack (7, {}, err) == -1 && err == "No track 7" && ed.duplicateTrack (-1, {}, err) == -1 && xmlOf (s) == before && ed.undoDepthForTest() == depth, "a track that is not there is refused");

        McpServer server (s, ed);
        const auto made = toolCall (server, "duplicate_track", "{\"track\":\"Bass\",\"name\":\"Bass 2\"}");
        const auto answer = toolJson (made);
        test::check (! (bool) made["isError"] && (int) answer["track"] == 4 && (int) answer["copied_from"] == 3 && answer["tracks"].size() == 8 && answer["tracks"][4]["name"].toString() == "Bass 2"
                         && s.tracks[4]->chain[0]->sidechainTrack == 1,
                     "duplicate_track answers the copy's number and the order");
        ed.undo();
        for (const char* bad : { "{}", "{\"track\":99}", "{\"track\":0,\"name\":\"  \"}", "{\"track\":0,\"name\":4}" })
            test::check ((bool) toolCall (server, "duplicate_track", bad)["isError"] && xmlOf (s) == before, juce::String ("duplicate_track refuses ").toStdString() + bad);
        const auto dry = toolCall (server, "duplicate_track", "{\"track\":0,\"dry_run\":true}");
        test::check (! (bool) dry["isError"] && xmlOf (s) == before, "a dry run changes nothing");
    }
}
