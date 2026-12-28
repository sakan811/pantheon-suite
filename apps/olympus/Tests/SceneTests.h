// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [99] Mixer scenes (P5 slice 1): a named snapshot of the mix that is saved, recalled, compared and deleted. A recall restores every value
// exactly (the render is byte for byte the render at the save), in one undo step; what no longer fits is left and listed; a removed track
// takes its strip with it; a project with no scene is written as before and one with a scene is version 9.
namespace scenecheck
{
// Every value of a scene as text: floats by juce::String, which tells any two apart.
inline juce::String signature (const olympus::Scene& s)
{
    const auto num = [] (float v) { return juce::String ((double) v); };
    juce::String out = "master " + num (s.masterDb);
    for (const auto& i : s.masterInserts)
        out += " [" + i.plugin + (i.bypass ? " off]" : " on]");
    for (const auto& t : s.strips)
    {
        out += " | " + num (t.gainDb) + " " + num (t.pan) + (t.mute ? " M" : "") + (t.solo ? " S" : "");
        for (const auto& snd : t.sends)
            out += " >" + juce::String (snd.targetTrack) + " " + num (snd.levelDb) + (snd.preFader ? " pre" : " post") + (snd.mute ? " muted" : "");
        for (const auto& i : t.inserts)
            out += " [" + i.plugin + (i.bypass ? " off]" : " on]");
        if (t.instrument)
            out += " {" + t.instrument->plugin + (t.instrument->bypass ? " off}" : " on}");
    }
    for (const auto& v : s.vcas)
        out += " | " + v.group + " " + num (v.vcaDb);
    return out;
}

inline juce::String mixOf (const olympus::Session& s)
{
    const juce::ScopedLock sl (s.lock);
    return signature (s.captureSceneLocked ({}));
}

// Tracks 0 "Vox" (Test Gain) and 1 "Drums" (Test Delay, 64 samples), both in group "G"; bus 2 "Verb"; a Test Gain on the master.
inline void build (olympus::Session& s, olympus::Editor& ed, const juce::File& y, juce::String& err)
{
    test::addTestPlugins (s.catalog);
    s.addTrack (y, "Vox", err);
    s.addTrack (y, "Drums", err);
    ed.addBusTrack ("Verb", err);
    ed.addPlugin (0, "Test Gain", -1, err);
    ed.addPlugin (1, "Test Delay", -1, err);
    ed.addMasterPlugin ("Test Gain", -1, err);
    ed.addGroup ("G", err);
    ed.setTrackGroup (0, 0, err);
    ed.setTrackGroup (1, 0, err);
}

inline void mixOne (olympus::Editor& ed, juce::String& err)
{
    ed.setTrackGain (0, -6.0f, err, true);
    ed.setTrackPan (0, -0.5f, err);
    ed.setTrackGain (1, 3.0f, err, true);
    ed.setTrackPan (1, 0.25f, err);
    ed.setTrackSend (0, 2, -6.0f, false, false, err);
    ed.setTrackSend (1, 2, -12.0f, true, false, err);
    ed.setMasterDb (-3.0f);
    ed.setGroupVca (0, -2.0f, err);
}

inline void mixTwo (olympus::Editor& ed, juce::String& err)
{
    ed.setTrackGain (0, -12.0f, err, true);
    ed.setTrackPan (0, 0.5f, err);
    ed.setTrackMute (1, true, err, true);
    ed.setTrackSolo (0, true, err, true);
    ed.setTrackSends (0, { { 2, -18.0f, true, true } }, err);
    ed.setTrackSends (1, {}, err);
    ed.bypassPlugin (0, 0, true, err);
    ed.bypassPlugin (1, 0, true, err);
    ed.bypassMasterPlugin (0, true, err);
    ed.setMasterDb (-9.0f);
    ed.setGroupVca (0, 4.0f, err);
}

inline juce::MemoryBlock renderMix (olympus::Session& s, const juce::String& folder, juce::String& err)
{
    olympus::RenderOptions o;
    o.folder = tempFolder().getChildFile ("scenes").getChildFile (folder);
    olympus::RenderResult r;
    juce::MemoryBlock bytes;
    if (s.renderStems (o, r, err))
        juce::File (r.mixFile).loadFileAsData (bytes);
    return bytes;
}

inline const olympus::Editor::SceneChange* changeOf (const std::vector<olympus::Editor::SceneChange>& list, int track, const char* field)
{
    for (const auto& c : list)
        if (c.track == track && c.field == field)
            return &c;
    return nullptr;
}

inline bool skippedFor (const olympus::Editor::SceneRecall& r, int track, const char* reason)
{
    for (const auto& s : r.skipped)
        if (s.track == track && s.reason.contains (reason))
            return true;
    return false;
}
} // namespace scenecheck

inline void sceneChecks()
{
    using namespace scenecheck;
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[99] Mixer scenes: a recall restores every fader, pan, mute, solo, send, bypass, master and VCA value and renders the saved bytes, in one undo step; dry run and diff change nothing; a removed track takes its strip and the send targets follow; a slot with another plugin, a frozen chain, a missing group or bus, a feedback send and a MIDI track's instrument with another plugin or none are skipped and listed; the instrument's bypass is restored and written to the file; version 9 only with a scene; every refusal; the MCP tools\n");
    tempFolder().getChildFile ("scenes").createDirectory();
    juce::String err;
    const auto y = makeWav ("scenes/y.wav", 48000.0, 2, 48000, 0.25f, 440.0);

    // 1. round trip and one undo step
    {
        Session s;
        Editor ed (s);
        build (s, ed, y, err);
        mixOne (ed, err);
        const auto one = mixOf (s);
        test::check (ed.saveScene (" Verse ", false, err) && s.scenes.size() == 1 && s.scenes[0]->name == "Verse" && ed.undoLabel() == "Save scene",
                     "save_scene keeps the trimmed name in one undo step");
        const auto atSave = renderMix (s, "at-save", err);
        mixTwo (ed, err);
        const auto two = mixOf (s);
        const auto changed = renderMix (s, "changed", err);
        test::check (one != two && atSave.getSize() > 48000 && changed != atSave, "the second mix differs from the first, in its values and its render");
        const auto label = ed.undoLabel();
        Editor::SceneRecall recall;
        test::check (ed.recallScene ("verse", false, recall, err) && recall.skipped.empty() && mixOf (s) == one && ed.undoLabel() == "Recall scene",
                     "a recall restores every value exactly, skips nothing and is named in the history");
        test::check (s.tracks[0]->gainDb == -6.0f && s.tracks[0]->pan == -0.5f && ! s.tracks[0]->solo && ! s.tracks[1]->mute && s.tracks[0]->sends.size() == 1
                         && s.tracks[0]->sends[0].levelDb == -6.0f && s.tracks[1]->sends.size() == 1 && s.tracks[1]->sends[0].preFader
                         && ! s.tracks[0]->chain[0]->bypass && ! s.tracks[1]->chain[0]->bypass && ! s.masterChain[0]->bypass && s.masterDb == -3.0f
                         && s.groups[0].vcaDb == -2.0f,
                     "Vox -6 dB pan -0.5 and its send at -6, Drums' pre-fader send, no bypass, master -3 dB, VCA -2 dB");
        const auto recalled = renderMix (s, "recalled", err);
        test::check (recalled == atSave, test::fmt ("the render after the recall is byte for byte the render at the save (%d bytes)", (int) recalled.getSize()));
        test::check (ed.undo() && mixOf (s) == two && ed.undoLabel() == label, "one undo of the recall puts the mix before it back");
        test::check (ed.redo() && mixOf (s) == one && ed.undoLabel() == "Recall scene", "one redo recalls it again");
        Editor::SceneRecall again;
        test::check (ed.recallScene ("Verse", false, again, err) && again.changes.empty() && ed.undo() && mixOf (s) == two,
                     "a recall of the mix as it already is adds no undo step");
    }

    // 2. dry run, diff, overwrite, delete
    {
        Session s;
        Editor ed (s);
        build (s, ed, y, err);
        mixOne (ed, err);
        ed.saveScene ("A", false, err);
        std::vector<Editor::SceneChange> diff;
        test::check (ed.diffScenes ("A", std::nullopt, diff, err) && diff.empty(), "a scene against the mix it was saved from has no difference");
        mixTwo (ed, err);
        const auto two = mixOf (s);
        const auto label = ed.undoLabel();
        s.dirty = false;
        Editor::SceneRecall dry;
        test::check (ed.recallScene ("A", true, dry, err) && mixOf (s) == two && ed.undoLabel() == label && ! s.dirty,
                     "a dry run changes no value, adds no undo step and leaves the session clean");
        const auto* fader = changeOf (dry.changes, 0, "gain_db");
        test::check (fader != nullptr && (double) fader->from == -12.0 && (double) fader->to == -6.0 && fader->where == "Vox"
                         && fader->text == "Vox: fader -12.00 dB -> -6.00 dB",
                     "the dry run says Vox's fader goes from -12 to -6 dB");
        test::check (ed.diffScenes ("A", std::nullopt, diff, err) && diff.size() == dry.changes.size() && mixOf (s) == two && ! s.dirty,
                     "a diff with the current mix lists as many differences and changes nothing");
        ed.saveScene ("B", false, err);
        test::check (ed.diffScenes ("A", juce::String ("B"), diff, err), "two scenes are compared");
        const auto* master = changeOf (diff, -1, "master_db");
        const auto* vca = changeOf (diff, -1, "vca_db");
        const auto* send = changeOf (diff, 1, "send");
        const auto* bypass = changeOf (diff, 1, "bypass");
        const auto* mute = changeOf (diff, 1, "mute");
        test::check (master != nullptr && (double) master->from == -3.0 && (double) master->to == -9.0 && vca != nullptr && vca->where == "G"
                         && (double) vca->to == 4.0 && send != nullptr && send->target == 2 && (double) send->from["level_db"] == -12.0 && send->to.isVoid()
                         && bypass != nullptr && bypass->slot == 0 && ! (bool) bypass->from && (bool) bypass->to && mute != nullptr && (bool) mute->to,
                     "the diff has the master -3 to -9 dB, the VCA to 4 dB, Drums' send gone, its bypass and its mute");
        // exactly: master, master bypass, VCA; Vox fader, pan, solo, send, bypass; Drums mute, send, bypass (its fader and pan are the same)
        test::check (diff.size() == 11 && changeOf (diff, 1, "gain_db") == nullptr, test::fmt ("only what differs is listed: 11 entries (got %d)", (int) diff.size()));
        test::check (ed.saveScene ("a", true, err) && s.scenes.size() == 2 && ed.diffScenes ("A", juce::String ("B"), diff, err) && diff.empty(),
                     "overwrite replaces the scene of that name in its place: A now equals B");
        test::check (ed.undo() && ed.diffScenes ("A", juce::String ("B"), diff, err) && diff.size() == 11, "undo of the overwrite brings the old A back");
        test::check (ed.deleteScene ("B", err) && s.scenes.size() == 1 && mixOf (s) == two && ed.undoLabel() == "Delete scene",
                     "delete_scene removes it and leaves the mix");
        test::check (ed.undo() && s.scenes.size() == 2 && ed.redo() && s.scenes.size() == 1, "one undo and one redo of the delete");
    }

    // 3. a removed track takes its strip with it and the send targets follow; a track added later is left alone
    {
        Session s;
        Editor ed (s);
        s.addTrack (y, "A", err);
        s.addTrack (y, "B", err);
        ed.addBusTrack ("Bus", err);
        ed.setTrackSend (0, 2, -6.0f, false, false, err);
        ed.setTrackSend (1, 2, -9.0f, false, false, err);
        ed.setTrackGain (1, -4.0f, err);
        ed.saveScene ("S", false, err);
        test::check (ed.removeTrack (1, err) && s.scenes[0]->strips.size() == 2 && s.scenes[0]->strips[0].sends.size() == 1
                         && s.scenes[0]->strips[0].sends[0].targetTrack == 1,
                     "removing track 1 removes its strip and moves the other's send target from 2 to 1");
        ed.addEmptyTrack ("Later");
        ed.setTrackGain (2, -20.0f, err);
        ed.setTrackSends (0, {}, err);
        Editor::SceneRecall recall;
        test::check (ed.recallScene ("S", false, recall, err) && recall.skipped.empty() && s.tracks[0]->sends.size() == 1 && s.tracks[0]->sends[0].targetTrack == 1
                         && s.tracks[0]->sends[0].levelDb == -6.0f && s.tracks[2]->gainDb == -20.0f,
                     "the recall puts the send back to the bus at its new number; the track added later keeps its -20 dB");
        test::check (ed.removeTrack (1, err) && s.scenes[0]->strips.size() == 1 && s.scenes[0]->strips[0].sends.empty(),
                     "removing the bus drops the send from the scene");
        test::check (ed.undo() && s.scenes[0]->strips.size() == 2 && s.scenes[0]->strips[0].sends.size() == 1, "undo of the removal brings both back");
    }

    // 4. what no longer fits is skipped and listed
    {
        Session s;
        Editor ed (s);
        build (s, ed, y, err);
        mixOne (ed, err);
        ed.bypassPlugin (0, 0, true, err);
        ed.saveScene ("A", false, err);
        ed.setChain (0, { "Test Delay" }, err);
        ed.removePlugin (1, 0, err);
        ed.removeMasterPlugin (0, err);
        ed.removeGroup (0, err);
        ed.setTrackGain (0, -30.0f, err);
        Editor::SceneRecall recall;
        test::check (ed.recallScene ("A", false, recall, err) && skippedFor (recall, 0, "now holds 'Test Delay'") && ! s.tracks[0]->chain[0]->bypass,
                     "a slot with another plugin is left as it is and listed");
        test::check (skippedFor (recall, 1, "there is no slot 0") && skippedFor (recall, -1, "there is no slot 0") && skippedFor (recall, -1, "no group of this name")
                         && recall.skipped.size() == 4 && s.tracks[0]->gainDb == -6.0f,
                     "a missing slot on a track and on the master and a missing group are listed; the fader is still restored");
    }
    {
        Session s;
        Editor ed (s);
        build (s, ed, y, err);
        mixOne (ed, err);
        ed.saveScene ("A", false, err);
        ed.bypassPlugin (1, 0, true, err);
        ed.setTrackGain (1, -30.0f, err, true);
        test::check (ed.freezeTrack (1, tempFolder().getChildFile ("scenes/frozen.wav"), err), "Drums is frozen");
        Editor::SceneRecall recall;
        test::check (ed.recallScene ("A", false, recall, err) && recall.skipped.size() == 1 && skippedFor (recall, 1, "frozen") && s.tracks[1]->chain[0]->bypass
                         && s.tracks[1]->gainDb == 3.0f,
                     "a frozen track keeps its chain's bypass, is listed, and takes its fader");
    }
    {
        Session s;
        Editor ed (s);
        ed.addBusTrack ("X", err);
        ed.addBusTrack ("Y", err);
        ed.setTrackSend (0, 1, -6.0f, false, false, err);
        ed.saveScene ("A", false, err);
        ed.setTrackSends (0, {}, err);
        test::check (ed.setTrackOutput (1, 0, err), "bus Y is routed into bus X");
        const auto label = ed.undoLabel();
        Editor::SceneRecall recall;
        test::check (ed.recallScene ("A", false, recall, err) && skippedFor (recall, 0, "feedback cycle") && s.tracks[0]->sends.empty() && recall.changes.empty()
                         && ed.undoLabel() == label,
                     "a send that would now close a loop is skipped and listed, with no undo step when nothing else differs");
        auto edited = std::make_shared<olympus::Scene> (*s.scenes[0]);
        edited->strips[0].sends = { { 9, -6.0f, false, false } };
        s.scenes[0] = edited;
        test::check (ed.recallScene ("A", false, recall, err) && skippedFor (recall, 0, "there is no track 9") && s.tracks[0]->sends.empty(),
                     "a send to a track that is not there is skipped and listed");
    }
    {
        Session s;
        Editor ed (s);
        build (s, ed, y, err);
        ed.saveScene ("A", false, err);
        Editor::SceneRecall recall;
        test::check (ed.recallScene ("A", true, recall, err) && recall.automation.isEmpty(), "with no automation the recall says nothing about it");
        ed.addAutomationPoint (0, "volume", 0, 0.5f, olympus::AutoCurveType::Linear, err);
        ed.addAutomationPoint (1, "pan", 0, 0.5f, olympus::AutoCurveType::Linear, err);
        ed.addAutomationPoint (0, "plugin:0:0", 0, 0.5f, olympus::AutoCurveType::Linear, err);
        test::check (ed.recallScene ("A", true, recall, err) && recall.automation.size() == 3 && recall.automation.joinIntoString (" ").contains ("volume automation")
                         && recall.automation.joinIntoString (" ").contains ("pan automation")
                         && recall.automation.joinIntoString (" ").contains ("parameter of 'Test Gain'"),
                     "a volume, a pan and a plugin lane are each said");
    }

    // 5. the file: nothing changes without a scene; version 9 with one; round trip; bad values
    {
        Session s;
        Editor ed (s);
        build (s, ed, y, err);
        mixOne (ed, err);
        const auto plain = s.toXml (juce::File())->toString();
        ed.saveScene ("A", false, err);
        const auto withScene = s.toXml (juce::File());
        test::check (withScene->getIntAttribute ("version") == 9 && withScene->getChildByName ("Scenes") != nullptr, "a project with a scene is version 9");
        ed.deleteScene ("A", err);
        test::check (s.toXml (juce::File())->toString() == plain && s.toXml (juce::File())->getIntAttribute ("version") == 4
                         && s.toXml (juce::File())->getChildByName ("Scenes") == nullptr,
                     "with the scene deleted the project is written exactly as before, version 4");
        ed.saveScene ("A", false, err);
        mixTwo (ed, err);
        ed.saveScene ("B", false, err);
        const auto file = tempFolder().getChildFile ("scenes/project.olympus");
        s.save (file, err);
        Session t;
        test::addTestPlugins (t.catalog);
        test::check (t.load (file, err) && t.warnings.isEmpty() && t.scenes.size() == 2 && signature (*t.scenes[0]) == signature (*s.scenes[0])
                         && signature (*t.scenes[1]) == signature (*s.scenes[1]) && t.scenes[0]->name == "A" && t.scenes[1]->name == "B",
                     "both scenes load with every value as saved and no warning");
        t.newProject ("Empty");
        test::check (t.scenes.empty(), "a new project has no scene");

        auto xml = juce::parseXML (file);
        auto* scenes = xml->getChildByName ("Scenes");
        auto* first = scenes->getChildByName ("Scene");
        first->setAttribute ("masterDb", 99);
        first->setAttribute ("unknownThing", 1);
        first->createNewChildElement ("Unknown");
        auto* strip = first->getChildByName ("Strip");
        strip->setAttribute ("gainDb", 40);
        strip->setAttribute ("pan", "nan");
        strip->getChildByName ("Send")->setAttribute ("targetTrack", 17);
        scenes->createNewChildElement ("Scene")->setAttribute ("name", "a");
        scenes->createNewChildElement ("Scene")->setAttribute ("name", "  ");
        const auto bad = tempFolder().getChildFile ("scenes/bad.olympus");
        xml->writeTo (bad);
        Session b;
        test::addTestPlugins (b.catalog);
        const bool loaded = b.load (bad, err);
        const auto said = b.warnings.joinIntoString (" ");
        test::check (loaded && b.scenes.size() == 2 && b.scenes[0]->masterDb == 12.0f && b.scenes[0]->strips[0].gainDb == 12.0f && b.scenes[0]->strips[0].pan == 0.0f
                         && b.scenes[0]->strips[0].sends.empty(),
                     "out-of-range values are clamped, a NaN pan is read as 0, a send to no bus and a repeated or blank name are dropped");
        test::check (said.contains ("masterDb") && said.contains ("gainDb") && said.contains ("pan is not a number") && said.contains ("no usable bus")
                         && said.contains ("another scene has this name") && said.contains ("has no name"),
                     "and each is a warning: " + said);
        xml->setAttribute ("version", 17);
        xml->writeTo (bad);
        Session newer;
        test::check (! newer.load (bad, err) && err.contains ("newer"), "version 17 is refused: " + err);
    }

    // 6. refusals change nothing
    {
        Session s;
        Editor ed (s);
        build (s, ed, y, err);
        ed.saveScene ("A", false, err);
        mixOne (ed, err);
        const auto mix = mixOf (s);
        const auto label = ed.undoLabel();
        std::vector<Editor::SceneChange> diff;
        Editor::SceneRecall recall;
        const auto refused = [&] (bool ok, const char* why) {
            const bool right = ! ok && err.contains (why) && s.scenes.size() == 1 && mixOf (s) == mix && ed.undoLabel() == label;
            err = {};
            return right;
        };
        test::check (refused (ed.saveScene ("   ", false, err), "needs a name"), "a blank name is refused");
        test::check (refused (ed.saveScene ("a", false, err), "overwrite"), "a name that exists, in any case, is refused without overwrite");
        test::check (refused (ed.recallScene ("Z", false, recall, err), "No scene named 'Z'"), "a recall of a scene that is not there is refused");
        test::check (refused (ed.deleteScene ("Z", err), "No scene named 'Z'"), "a delete of a scene that is not there is refused");
        test::check (refused (ed.diffScenes ("Z", std::nullopt, diff, err), "No scene named 'Z'")
                         && refused (ed.diffScenes ("A", juce::String ("Z"), diff, err), "No scene named 'Z'"),
                     "a diff of a scene that is not there is refused, as 'a' and as 'b'");
        s.renderBusy = true;
        test::check (refused (ed.saveScene ("B", false, err), "render") && refused (ed.recallScene ("A", false, recall, err), "render")
                         && refused (ed.recallScene ("A", true, recall, err), "render") && refused (ed.deleteScene ("A", err), "render"),
                     "save, recall (dry run too) and delete are refused while a render runs");
        s.renderBusy = false;
        s.recording = true;
        test::check (refused (ed.saveScene ("B", false, err), "recording") && refused (ed.recallScene ("A", false, recall, err), "recording")
                         && refused (ed.deleteScene ("A", err), "recording"),
                     "and while a take records");
        s.recording = false;
        for (int i = 1; i < 100; ++i)
            ed.saveScene ("S" + juce::String (i), false, err);
        test::check (s.scenes.size() == 100 && ! ed.saveScene ("one too many", false, err) && err.contains ("100") && s.scenes.size() == 100
                         && ed.saveScene ("S99", true, err),
                     "the 101st scene is refused; one of the 100 can still be overwritten");
    }

    // 8. a MIDI track's instrument: its bypass is a setting of the scene, restored for the same plugin, skipped for another, none or a frozen
    // one, and kept in the file
    {
        Session s;
        Editor ed (s);
        build (s, ed, y, err);
        const int keys = ed.addMidiTrack ("Keys");
        test::check (ed.setTrackInstrument (keys, "Test Gain", err) && ed.bypassTrackInstrument (keys, true, err), "Keys gets an instrument, bypassed: " + err);
        test::check (ed.saveScene ("Inst", false, err) && s.scenes[0]->strips[(size_t) keys].instrument.has_value()
                         && s.scenes[0]->strips[(size_t) keys].instrument->plugin == "Test Gain" && s.scenes[0]->strips[(size_t) keys].instrument->bypass,
                     "the scene records the instrument's plugin and its bypass");
        ed.bypassTrackInstrument (keys, false, err);
        Editor::SceneRecall recall;
        test::check (ed.recallScene ("Inst", false, recall, err) && s.tracks[(size_t) keys]->instrument->bypass && recall.skipped.empty()
                         && changeOf (recall.changes, keys, "bypass") != nullptr,
                     "a recall restores the instrument's bypass");
        ed.bypassTrackInstrument (keys, false, err);
        ed.setTrackInstrument (keys, "Test Delay", err);
        test::check (ed.recallScene ("Inst", false, recall, err) && skippedFor (recall, keys, "now holds 'Test Delay'")
                         && ! s.tracks[(size_t) keys]->instrument->bypass && recall.skipped.size() == 1,
                     "an instrument with another plugin is left as it is and listed");
        ed.removeTrackInstrument (keys, err);
        test::check (ed.recallScene ("Inst", false, recall, err) && skippedFor (recall, keys, "has no instrument now") && s.tracks[(size_t) keys]->instrument == nullptr,
                     "a track with no instrument now is listed, and nothing is added to it");
    }
    {
        Session s;
        Editor ed (s);
        build (s, ed, y, err);
        const int keys = ed.addMidiTrack ("Keys");
        ed.addMidiClip (keys, 0, 48000, "Chord", err);
        ed.addMidiNote (keys, 0, 0.0, 1.0, 60, 100, err);
        ed.setTrackInstrument (keys, "Test Gain", err);
        ed.bypassTrackInstrument (keys, true, err);
        ed.saveScene ("A", false, err);
        ed.bypassTrackInstrument (keys, false, err);
        test::check (ed.freezeTrack (keys, tempFolder().getChildFile ("scenes/keys-frozen.wav"), err), "Keys is frozen: " + err);
        Editor::SceneRecall recall;
        test::check (ed.recallScene ("A", false, recall, err) && skippedFor (recall, keys, "frozen") && ! s.tracks[(size_t) keys]->instrument->bypass,
                     "a frozen track's instrument keeps its bypass and is listed");
    }
    {
        Session s;
        Editor ed (s);
        build (s, ed, y, err);
        const int keys = ed.addMidiTrack ("Keys");
        ed.setTrackInstrument (keys, "Test Gain", err);
        ed.bypassTrackInstrument (keys, true, err);
        ed.saveScene ("Inst", false, err);
        const auto file = tempFolder().getChildFile ("scenes/instrument.olympus");
        s.save (file, err);
        Session t;
        test::addTestPlugins (t.catalog);
        test::check (t.load (file, err) && t.scenes.size() == 1 && signature (*t.scenes[0]) == signature (*s.scenes[0])
                         && t.scenes[0]->strips[(size_t) keys].instrument.has_value() && t.scenes[0]->strips[(size_t) keys].instrument->bypass,
                     "the instrument's bypass is written and read back as saved: " + err);
    }

    // 7. the MCP tools and their arguments
    {
        Session s;
        Editor ed (s);
        build (s, ed, y, err);
        olympus::McpServer server (s);
        const auto saved = toolJson (toolCall (server, "save_scene", "{\"name\":\"A\"}"));
        test::check (saved["saved"].toString() == "A" && ! (bool) saved["overwritten"] && (int) saved["scene_count"] == 1, "save_scene saves and counts");
        test::check ((bool) toolJson (toolCall (server, "save_scene", "{\"name\":\"A\",\"overwrite\":true}"))["overwritten"], "save_scene overwrite says it did");
        const auto list = toolJson (toolCall (server, "list_scenes", "{}"));
        test::check (list["scenes"].getArray() != nullptr && list["scenes"].getArray()->size() == 1 && list["scenes"][0]["name"].toString() == "A"
                         && (int) list["scenes"][0]["track_count"] == 3,
                     "list_scenes names the scene and its 3 tracks");
        ed.setTrackGain (0, -12.0f, err, true);
        const auto dry = toolJson (toolCall (server, "recall_scene", "{\"scene\":\"A\",\"dry_run\":true}"));
        test::check ((bool) dry["dry_run"] && ! (bool) dry["applied"] && dry["changes"].getArray() != nullptr && dry["changes"].getArray()->size() == 1
                         && dry["changes"][0]["field"].toString() == "gain_db" && (int) dry["changes"][0]["track"] == 0 && (double) dry["changes"][0]["to"] == 0.0
                         && dry["skipped"].getArray()->isEmpty() && s.tracks[0]->gainDb == -12.0f,
                     "recall_scene with dry_run reports the one change and leaves the fader at -12 dB");
        const auto diff = toolJson (toolCall (server, "diff_scenes", "{\"a\":\"A\"}"));
        test::check (diff["b"].toString() == "current mix" && diff["differences"].getArray()->size() == 1
                         && diff["differences"][0]["text"].toString() == "Vox: fader 0.00 dB -> -12.00 dB",
                     "diff_scenes without b compares with the current mix");
        const auto real = toolJson (toolCall (server, "recall_scene", "{\"scene\":\"A\"}"));
        test::check ((bool) real["applied"] && real["changes"].getArray()->size() == 1 && s.tracks[0]->gainDb == 0.0f, "recall_scene applies it");
        toolCall (server, "save_scene", "{\"name\":\"B\"}");
        test::check (toolJson (toolCall (server, "diff_scenes", "{\"a\":\"A\",\"b\":\"B\"}"))["differences"].getArray()->isEmpty(), "diff_scenes of two equal scenes is empty");
        const auto refused = [&] (const char* tool, const char* args, const char* why) {
            const auto r = toolCall (server, tool, args);
            return (bool) r["isError"] && toolText (r).contains (why) && s.scenes.size() == 2;
        };
        test::check (refused ("save_scene", "{}", "'name'") && refused ("save_scene", "{\"name\":5}", "'name'") && refused ("save_scene", "{\"name\":\"A\"}", "overwrite")
                         && refused ("save_scene", "{\"name\":\"C\",\"overwrite\":\"yes\"}", "'overwrite'"),
                     "save_scene refusals are isError with the reason");
        test::check (refused ("recall_scene", "{}", "'scene'") && refused ("recall_scene", "{\"scene\":\"Z\"}", "No scene")
                         && refused ("recall_scene", "{\"scene\":\"A\",\"dry_run\":\"yes\"}", "'dry_run'") && refused ("delete_scene", "{\"scene\":\"Z\"}", "No scene")
                         && refused ("diff_scenes", "{}", "'a'") && refused ("diff_scenes", "{\"a\":\"A\",\"b\":5}", "'b'"),
                     "recall_scene, delete_scene and diff_scenes refusals are isError with the reason");
        test::check (! (bool) toolCall (server, "delete_scene", "{\"scene\":\"B\"}")["isError"] && s.scenes.size() == 1, "delete_scene deletes");
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":99,\"method\":\"tools/list\"}", req);
        const auto tools = server.handle (req)["result"]["tools"];
        test::check (tools.getArray() != nullptr && tools.getArray()->size() == test::kToolCount, "the server lists all its tools");
    }
}
