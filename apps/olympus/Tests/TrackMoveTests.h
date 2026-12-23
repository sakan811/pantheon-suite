// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>
#include <map>

// [126] A track moved in the list: every stored track index still names the same track, the sound is the same bytes, and the move is one
// undo step. The helpers are those of [101].
namespace trackmovecheck
{
using insertcheck::play;
using insertcheck::prepare;
using insertcheck::Rendered;
using insertcheck::render;
using insertcheck::sameSamples;
using olympus::Editor;
using olympus::Session;

// Noise, 0.1 s: sums of it round differently in another order, so a changed summing order cannot pass as the same sound.
inline juce::File noise (const char* name, int seed)
{
    juce::AudioBuffer<float> b (2, 4800);
    juce::Random random (seed);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (ch, i, 0.2f * (random.nextFloat() * 2.0f - 1.0f));
    auto file = tempFolder().getChildFile ("move").getChildFile (juce::String (name) + ".wav");
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
    writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return file;
}

// 0 Vox (into Sub, sends to Verb), 1 Drums (64 samples of latency, a pre-fader send to Verb), 2 Verb (bus), 3 Bass (keyed from Drums),
// 4 Sub (bus), 5 Pad, 6 Keys: Drums, Pad and Keys feed the master and are fed by nothing, so their places in the list could change its sum.
inline void build (Session& s, Editor& ed, juce::String& err)
{
    prepare (s);
    ed.addTrack (noise ("vox", 1), "Vox", err);
    ed.addTrack (noise ("drums", 2), "Drums", err);
    ed.addBusTrack ("Verb", err);
    ed.addTrack (noise ("bass", 3), "Bass", err);
    ed.addBusTrack ("Sub", err);
    ed.addTrack (noise ("pad", 4), "Pad", err);
    ed.addTrack (noise ("keys", 9), "Keys", err);
    ed.addPlugin (1, "Test Delay", -1, err);
    ed.setTrackOutput (0, 4, err);
    ed.setTrackSend (0, 2, -6.0f, false, false, err);
    ed.setTrackSend (1, 2, -9.0f, true, false, err);
    ed.addPlugin (3, "Test Sidechain", -1, err, false, 1);
    for (int t = 0; t < 7; ++t)
        ed.setTrackGain (t, -1.0f - (float) t, err);
}

inline juce::String names (const Session& s)
{
    juce::StringArray list;
    for (const auto& t : s.tracks) list.add (t->name);
    return list.joinIntoString (" ");
}

// The routing by name, whatever the order of the list.
inline juce::String routes (const Session& s)
{
    const auto at = [&s] (int i) { return juce::isPositiveAndBelow (i, (int) s.tracks.size()) ? s.tracks[(size_t) i]->name : juce::String (i); };
    juce::StringArray lines;
    for (const auto& t : s.tracks)
    {
        auto line = t->name + ">" + at (t->outputTrack);
        for (const auto& snd : t->sends) line << " send " << at (snd.targetTrack) << " " << juce::String (snd.levelDb, 2) << (snd.preFader ? " pre" : "");
        for (const auto& slot : t->chain) line << " [" << slot->plugin << " key " << at (slot->sidechainTrack) << "]";
        lines.add (line);
    }
    lines.sort (false);
    return lines.joinIntoString ("; ");
}

// A scene's strips by the name of the track they are for.
inline juce::String sceneByName (const Session& s, int index)
{
    const auto& scene = *s.scenes[(size_t) index];
    juce::StringArray lines;
    for (int i = 0; i < (int) scene.strips.size(); ++i)
    {
        if (! scene.records (i)) continue;
        const auto& strip = scene.strips[(size_t) i];
        auto line = s.tracks[(size_t) i]->name + " " + juce::String (strip.gainDb, 2);
        for (const auto& snd : strip.sends) line << " send " << s.tracks[(size_t) snd.targetTrack]->name << " " << juce::String (snd.levelDb, 2);
        lines.add (line);
    }
    lines.sort (false);
    return lines.joinIntoString ("; ");
}

inline std::map<juce::String, juce::MemoryBlock> stemsByName (const Session& s, const Rendered& r)
{
    std::map<juce::String, juce::MemoryBlock> out;
    for (size_t i = 0; i < r.stemBytes.size() && i < s.tracks.size(); ++i)
        out[s.tracks[i]->name] = r.stemBytes[i];
    return out;
}

inline juce::String xmlOf (const Session& s) { return s.toXml (juce::File())->toString(); }
} // namespace trackmovecheck

inline void trackMoveChecks()
{
    using namespace trackmovecheck;
    std::printf ("[126] Moving a track: outputs, sends, sidechains and scenes name the same tracks, the render and the playback are the same bytes, "
                 "one undo step, frozen tracks, a scene with fewer strips than tracks, save and open, move_track\n");
    tempFolder().getChildFile ("move").createDirectory();
    juce::String err;

    // 1. every move of every track: the routing by name, and the bytes of the mix and of each stem
    {
        Session s;
        Editor ed (s);
        build (s, ed, err);
        ed.saveScene ("Mix", false, err);
        const auto routing = routes (s), scene = sceneByName (s, 0), xml = xmlOf (s);
        test::check (routing == "Bass>-1 [Test Sidechain key Drums]; Drums>-1 send Verb -9.00 pre [Test Delay key -1]; Keys>-1; Pad>-1; Sub>-1; Verb>-1; Vox>Sub send Verb -6.00",
                     "seven tracks with an output, two sends and a sidechain: " + routing);
        const auto first = render (s, "move-first", err);
        const auto stems = stemsByName (s, first);
        const auto played = play (s, 9600);
        int moves = 0, sameRouting = 0, sameScene = 0, sameMix = 0, sameStems = 0, samePlay = 0, back = 0;
        for (int from = 0; from < 7; ++from)
            for (int to = 0; to < 7; ++to)
            {
                if (from == to) continue;
                ++moves;
                const auto name = s.tracks[(size_t) from]->name;
                if (! s.moveTrack (from, to, err) || s.tracks[(size_t) to]->name != name) continue;
                sameRouting += routes (s) == routing ? 1 : 0;
                sameScene += sceneByName (s, 0) == scene ? 1 : 0;
                const auto r = render (s, "move-again", err);
                sameMix += r.ok && r.mixBytes == first.mixBytes ? 1 : 0;
                sameStems += stemsByName (s, r) == stems ? 1 : 0;
                samePlay += sameSamples (play (s, 9600), played) ? 1 : 0;
                back += s.moveTrack (to, from, err) && xmlOf (s) == xml ? 1 : 0;
            }
        test::check (moves == 42 && sameRouting == 42, test::fmt ("42 moves: outputs, sends and sidechains name the same tracks in %d", sameRouting));
        test::check (sameScene == 42, test::fmt ("... and so do the scene's strips and sends in %d", sameScene));
        test::check (first.ok && stems.size() == 7 && sameMix == 42 && sameStems == 42, test::fmt ("... mix.wav is the same bytes in %d, the seven stems in %d", sameMix, sameStems));
        test::check (samePlay == 42, test::fmt ("... and 9600 samples of playback are the same in %d", samePlay));
        test::check (back == 42, test::fmt ("... and moved back, the project's XML is what it was in %d", back));

        // the check above can fail: summed in the list's order, these tracks give other bytes
        s.moveTrack (6, 0, err);
        for (auto& t : s.tracks) t->mixOrder = olympus::Track::kNoMixOrder;
        s.routingChangedLocked();
        test::check (render (s, "move-listed", err).mixBytes != first.mixBytes, "without the kept summing order the mix is not the same bytes");
    }

    // 2. the Editor: one step, redo, a move to its own place, an index that is no track, a frozen track, the clipboard
    {
        Session s;
        Editor ed (s);
        build (s, ed, err);
        const auto before = xmlOf (s);
        const auto label = ed.undoLabel();
        s.dirty = false;
        test::check (ed.moveTrack (2, 2, err) && ed.undoLabel() == label && ! s.dirty && xmlOf (s) == before, "a move to its own place is no step");
        for (const auto bad : { std::pair<int, int> { -1, 0 }, { 0, -1 }, { 7, 0 }, { 0, 7 }, { 7, 7 } })
        {
            err = {};
            test::check (! ed.moveTrack (bad.first, bad.second, err) && err == "No track " + juce::String (juce::isPositiveAndBelow (bad.first, 7) ? bad.second : bad.first)
                             && ed.undoLabel() == label && ! s.dirty && xmlOf (s) == before,
                         test::fmt ("%d to %d is refused and changes nothing: ", bad.first, bad.second) + err.toStdString());
        }
        ed.copyClip ({ 3, 0 }, err);
        test::check (ed.hasClipboard() && ed.moveTrack (0, 3, err) && names (s) == "Drums Verb Bass Vox Sub Pad Keys" && s.dirty && ed.undoLabel() == "Move track",
                     "Vox to place 3: " + names (s));
        test::check (! ed.hasClipboard(), "the clipboard, which remembers a track by number, is cleared");
        const auto after = xmlOf (s);
        ed.copyClip ({ 0, 0 }, err);
        test::check (ed.undoReorders() && ed.undo() && xmlOf (s) == before && ed.undoLabel() == label && ! ed.hasClipboard(),
                     "one undo puts everything back, and clears the clipboard");
        test::check (ed.redoReorders() && ed.redo() && xmlOf (s) == after && ed.undo() && names (s) == "Vox Drums Verb Bass Sub Pad Keys", "redo moves it again, undo puts it back");

        test::check (ed.freezeTrack (1, tempFolder().getChildFile ("move/drums-frozen.wav"), err), "Drums is frozen: " + err);
        const auto frozen = render (s, "move-frozen", err);
        test::check (ed.moveTrack (1, 5, err) && s.tracks[5]->name == "Drums" && s.tracks[5]->frozen && render (s, "move-frozen-after", err).mixBytes == frozen.mixBytes && frozen.ok,
                     "a frozen track moves and sounds the same: " + err);

        bool changed = false;
        const auto batched = [&ed] (juce::String& e) { return ed.moveTrack (0, 1, e) && ed.renameTrack (0, "Low", e); };
        test::check (ed.runBatch ("Batch", batched, false, changed, err) && changed && ed.undoReorders() && ed.undo() && s.tracks[0]->name == "Vox",
                     "a batch with a move says that its undo reorders the tracks");
        test::check (ed.renameTrack (0, "Lead", err) && ! ed.undoReorders(), "another edit does not");
    }

    // 3. a scene saved with fewer strips than there are tracks: a track added after it, moved among its tracks, stays one it does not record
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (noise ("a", 5), "A", err);
        ed.addTrack (noise ("b", 6), "B", err);
        ed.addBusTrack ("Bus", err);
        ed.setTrackGain (0, -3.0f, err);
        ed.setTrackGain (1, -4.0f, err);
        ed.setTrackSend (1, 2, -5.0f, false, false, err);
        ed.saveScene ("Old", false, err);
        ed.addTrack (noise ("d", 7), "D", err);
        ed.setTrackSend (3, 2, -7.0f, false, false, err);
        const auto xml = xmlOf (s);
        test::check (s.toXml (juce::File())->getIntAttribute ("version") == 9, "a scene and a track added after it: version 9");
        test::check (ed.moveTrack (3, 0, err) && names (s) == "D A B Bus" && s.scenes[0]->strips.size() == 4 && ! s.scenes[0]->records (0) && s.scenes[0]->recordedCount() == 3
                         && sceneByName (s, 0) == "A -3.00; B -4.00 send Bus -5.00; Bus 0.00",
                     "D first: the scene's strips are still A, B and Bus: " + sceneByName (s, 0));
        test::check (s.toXml (juce::File())->getIntAttribute ("version") == 15, "a strip that records nothing makes it version 15");

        const auto file = tempFolder().getChildFile ("move/scene.olympus");
        const auto named = s.name;
        Session t;
        prepare (t);
        test::check (s.save (file, err) && t.load (file, err) && t.warnings.isEmpty() && t.scenes[0]->strips.size() == 4 && ! t.scenes[0]->records (0)
                         && sceneByName (t, 0) == "A -3.00; B -4.00 send Bus -5.00; Bus 0.00",
                     "saved and opened, the scene is the same: " + err);
        s.name = named;   // a save names the session after its file, which the comparison below is not about

        ed.setTrackGain (0, -20.0f, err);
        ed.setTrackGain (1, 0.0f, err);
        ed.setTrackSends (2, {}, err);
        Editor::SceneRecall recall;
        test::check (ed.recallScene ("Old", false, recall, err) && s.tracks[0]->gainDb == -20.0f && s.tracks[0]->sends.size() == 1 && s.tracks[0]->sends[0].targetTrack == 3
                         && s.tracks[1]->gainDb == -3.0f && s.tracks[2]->sends.size() == 1 && s.tracks[2]->sends[0].targetTrack == 3 && recall.skipped.empty(),
                     "a recall leaves D's fader and send alone and sets A and B: " + err);
        ed.undo(); ed.undo(); ed.undo(); ed.undo();
        test::check (ed.moveTrack (0, 3, err) && xmlOf (s) == xml, "D moved back to the end: the scene has its three strips and the file is version 9 again");
        ed.moveTrack (3, 1, err);
        test::check (ed.removeTrack (1, err) && s.scenes[0]->strips.size() == 3 && s.scenes[0]->recordedCount() == 3, "removing D from between them takes its place away");
        ed.undo();
        test::check (ed.removeTrack (3, err) && ed.removeTrack (2, err) && names (s) == "A D" && s.scenes[0]->strips.size() == 1, "a place at the end is not kept");
    }

    // 4. saved and opened: the order, the routing and the bytes of the mix
    {
        Session s;
        Editor ed (s);
        build (s, ed, err);
        const auto first = render (s, "move-saved", err);
        ed.moveTrack (6, 0, err);
        ed.moveTrack (6, 0, err);
        ed.moveTrack (2, 4, err);
        const auto routing = routes (s);
        const auto file = tempFolder().getChildFile ("move/moved.olympus");
        Session t;
        prepare (t);
        test::check (s.save (file, err) && t.load (file, err) && t.warnings.isEmpty() && names (t) == "Pad Keys Drums Verb Vox Bass Sub" && names (t) == names (s) && routes (t) == routing,
                     "saved and opened: " + names (t) + " " + err);
        const auto again = render (t, "move-opened", err);
        test::check (first.ok && again.ok && again.mixBytes == first.mixBytes, "the opened project renders the bytes it had before the moves");
        Editor et (t);
        et.addTrack (noise ("late", 8), "Late", err);
        test::check (t.mixOrderLocked().back() == 7, "a track added later is summed last");
    }

    // 5. an automation pass in progress: it ends at the move, and the next one writes the lane of the track that was held, not of its old place
    {
        Session s;
        Editor ed (s);
        build (s, ed, err);
        for (int t : { 0, 1 })
            ed.setAutomationMode (t, "volume", olympus::AutoMode::Latch, err);
        olympus::AutomationWriter writer (s, ed);
        const auto points = [&s] (const char* name)
        {
            for (const auto& t : s.tracks)
                if (t->name == name)
                    for (const auto& lane : t->automation)
                        if (lane.targetId == "volume") return (int) lane.points.size();
            return -1;
        };
        writer.tick (0, true);
        writer.begin (0, "volume");
        writer.tick (1000, true);
        writer.tick (2000, true);
        const int drums = points ("Drums");
        writer.forgetTracks();
        const int vox = points ("Vox");
        test::check (vox > 0 && ed.undoLabel() == "Automation pass" && ed.moveTrack (0, 1, err) && ed.undoLabel() == "Move track", "the pass on Vox is a step of its own before the move");
        writer.tick (3000, true);
        writer.tick (4000, true);
        test::check (points ("Drums") == drums && points ("Vox") == vox, "after it neither Drums, now at Vox's place, nor Vox is written");
    }

    // 6. blocks the engine misses play each track's own held notes across a move
    {
        Session s;
        Editor ed (s);
        prepare (s);
        ed.addMidiTrack ("Holds");
        ed.addMidiTrack ("Quiet");
        const auto ref = ed.addMidiClip (0, 0, 48000, "held", err);
        olympus::MidiNote note;
        note.pitch = 60;
        note.durationBeats = 2.0;
        int firstNote = 0;
        ed.addMidiNotes (ref.track, ref.clip, { note }, firstNote, err);
        ed.setTrackGain (1, -100.0f, err);
        const auto missed = [&s] (juce::int64 at)
        {
            std::atomic<bool> held { false }, release { false };
            std::thread holder ([&]
            {
                const juce::ScopedLock sl (s.lock);
                held = true;
                while (! release.load()) std::this_thread::sleep_for (std::chrono::milliseconds (1));
            });
            while (! held.load()) std::this_thread::sleep_for (std::chrono::milliseconds (1));
            juce::AudioBuffer<float> block (2, 512);
            const int count = s.missedBlocks.load();
            s.processBlock (block, at);
            const bool fromSnapshot = s.missedBlocks.load() == count + 1;
            release = true;
            holder.join();
            return fromSnapshot ? block.getRMSLevel (0, 0, 512) : -1.0f;
        };
        const float first = missed (4096), second = missed (4608);
        const bool moved = ed.moveTrack (0, 1, err);
        const float after = missed (5120);
        test::check (moved && first > 0.001f && second > 0.001f && after > 0.001f, "a held note goes on in the missed block after its track has moved: " + juce::String (first, 4) + ", " + juce::String (second, 4) + ", " + juce::String (after, 4));
    }

    // 7. the server's move_track
    {
        Session s;
        Editor ed (s);
        build (s, ed, err);
        olympus::McpServer server (s);
        const auto before = xmlOf (s);
        const auto moved = toolCall (server, "move_track", "{\"track\":\"Pad\",\"to\":1}");
        const auto answer = toolJson (moved);
        juce::String order;
        if (const auto* list = answer["tracks"].getArray())
            for (const auto& t : *list) order << (int) t["index"] << t["name"].toString() << " ";
        test::check (! (bool) moved["isError"] && (bool) answer["moved"] && order == "0Vox 1Pad 2Drums 3Verb 4Bass 5Sub 6Keys " && names (s) == "Vox Pad Drums Verb Bass Sub Keys",
                     "move_track Pad to 1 answers the new order: " + order);
        test::check (! (bool) toolCall (server, "undo", "{}")["isError"] && xmlOf (s) == before, "the server's undo puts it back");
        test::check (! (bool) toolCall (server, "move_track", "{\"track\":0,\"to\":\"Bass\"}")["isError"] && names (s) == "Drums Verb Bass Vox Sub Pad Keys", "'to' may be a track's name");
        toolCall (server, "undo", "{}");
        const auto still = toolJson (toolCall (server, "move_track", "{\"track\":2,\"to\":2}"));
        test::check (still.hasProperty ("moved") && ! (bool) still["moved"] && xmlOf (s) == before, "a move to its own place says moved false");
        for (const char* bad : { "{\"to\":1}", "{\"track\":0}", "{\"track\":0,\"to\":\"\"}", "{\"track\":0,\"to\":null}", "{\"track\":0,\"to\":7}", "{\"track\":0,\"to\":-1}",
                                 "{\"track\":0,\"to\":0.5}", "{\"track\":0,\"to\":true}", "{\"track\":0,\"to\":4294967296}", "{\"track\":7,\"to\":0}", "{\"track\":true,\"to\":0}" })
            test::check ((bool) toolCall (server, "move_track", bad)["isError"] && xmlOf (s) == before, juce::String ("move_track refuses ") + bad);
        const auto dry = toolCall (server, "move_track", "{\"track\":0,\"to\":5,\"dry_run\":true}");
        test::check (! (bool) dry["isError"] && xmlOf (s) == before, "a dry run changes nothing");
    }
}
