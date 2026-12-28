// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [100] Solo-isolate and solo-safe (P5 slice 2): an isolated track is not silenced by another's solo and opens the buses it feeds but never the
// tracks that feed it; a solo-safe track's solo cannot be changed, by a call, a group link or a scene recall. A project with either is
// version 10 and one without is written as before.
namespace solocheck
{
// Three tracks of constant level, so every mix is a sum of known numbers: 0 "A" 0.25, 1 "B" 0.125, 2 "C" 0.0625, all to the master.
inline juce::File dc (const char* name, float level)
{
    juce::AudioBuffer<float> b (2, 48000);
    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill (b.getWritePointer (ch), level, b.getNumSamples());
    auto file = tempFolder().getChildFile (juce::String ("solo-") + name + ".wav");
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
    writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return file;
}

inline void build (olympus::Editor& ed, juce::String& err)
{
    ed.addTrack (dc ("a", 0.25f), "A", err);
    ed.addTrack (dc ("b", 0.125f), "B", err);
    ed.addTrack (dc ("c", 0.0625f), "C", err);
}

// The level of one block of playback, well inside the clips.
inline float level (olympus::Session& s)
{
    juce::AudioBuffer<float> block (2, 512);
    s.processBlock (block, 4096);
    return block.getSample (0, 100);
}

inline bool is (float got, float want) { return std::abs (got - want) < 1e-4f; }

// The same block while another thread holds the session's lock, so it comes from the playback snapshot.
inline float fallbackLevel (olympus::Session& s)
{
    std::atomic<bool> held { false }, release { false };
    std::thread holder ([&s, &held, &release]
    {
        const juce::ScopedLock sl (s.lock);
        held = true;
        while (! release.load())
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
    });
    while (! held.load())
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    const int missed = s.missedBlocks.load();
    const float out = level (s);
    const bool fromSnapshot = s.missedBlocks.load() == missed + 1;
    release = true;
    holder.join();
    return fromSnapshot ? out : -1.0f;
}

struct Rendered
{
    juce::MemoryBlock bytes;
    float level = 0.0f;
    int stems = 0;
};

inline Rendered render (olympus::Session& s, const juce::String& folder, juce::String& err)
{
    olympus::RenderOptions o;
    o.folder = tempFolder().getChildFile ("solo").getChildFile (folder);
    olympus::RenderResult r;
    Rendered out;
    if (! s.renderStems (o, r, err))
        return out;
    out.stems = (int) r.stems.size();
    juce::File (r.mixFile).loadFileAsData (out.bytes);
    out.level = readWav (juce::File (r.mixFile)).getSample (0, 4196);
    return out;
}
} // namespace solocheck

inline void soloChecks()
{
    using namespace solocheck;
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[100] Solo-isolate and solo-safe: an isolated track stays audible under another's solo (playback, render and snapshot alike) and opens its buses but not its feeders; a safe track refuses a solo, is passed over by a group link and a scene recall; one undo step each; version 10 only with either; set_track and describe\n");
    tempFolder().getChildFile ("solo").createDirectory();
    juce::String err;

    // 1. isolate: playback, render, snapshot, mute
    {
        Session s;
        Editor ed (s);
        build (ed, err);
        const auto plain = render (s, "plain", err);
        test::check (ed.setTrackSoloIsolate (1, true, err) && is (level (s), 0.4375f) && render (s, "idle", err).bytes == plain.bytes,
                     "with nothing soloed, isolate changes nothing: 0.4375 and the same bytes");
        ed.setTrackSoloIsolate (1, false, err);
        ed.setTrackSolo (0, true, err);
        test::check (is (level (s), 0.25f) && is (fallbackLevel (s), 0.25f), "A soloed alone plays 0.25");
        test::check (ed.setTrackSoloIsolate (1, true, err) && is (level (s), 0.375f), test::fmt ("B isolated stays audible beside the soloed A: 0.375 (got %f)", (double) level (s)));
        test::check (is (fallbackLevel (s), 0.375f), "the snapshot fallback plays the same 0.375");
        const auto isolated = render (s, "isolated", err);
        test::check (isolated.stems == 2 && is (isolated.level, 0.375f), "renderStems writes two stems and a mix of 0.375");
        // the same two tracks heard by solo are the same bytes
        ed.setTrackSoloIsolate (1, false, err);
        ed.setTrackSolo (1, true, err);
        const auto soloed = render (s, "soloed", err);
        test::check (isolated.bytes.getSize() > 48000 && isolated.bytes == soloed.bytes, "and the render is byte for byte that of A and B both soloed");
        ed.setTrackSolo (1, false, err);
        ed.setTrackSoloIsolate (1, true, err);
        test::check (ed.setTrackMute (1, true, err) && is (level (s), 0.25f) && is (fallbackLevel (s), 0.25f) && render (s, "muted", err).stems == 1,
                     "a muted isolated track is silent in playback, snapshot and render: its own mute still applies");
    }

    // 2. buses: an isolated bus does not open its feeders, an isolated track opens its send's bus
    {
        Session s;
        Editor ed (s);
        build (ed, err);
        const int bus = ed.addBusTrack ("Bus", err);
        ed.setTrackOutput (1, bus, err);
        ed.setTrackSolo (0, true, err);
        test::check (ed.setTrackSoloIsolate (bus, true, err) && is (level (s), 0.25f) && is (fallbackLevel (s), 0.25f),
                     "isolating the bus does not open B, which feeds it: only A's 0.25");
        const auto r = render (s, "bus", err);
        test::check (r.stems == 2 && is (r.level, 0.25f), "the render writes A and the (silent) bus, a mix of 0.25");
        ed.setTrackSolo (bus, true, err);
        test::check (is (level (s), 0.375f), "soloing the bus, unlike isolating it, opens B: 0.375");
    }
    {
        Session s;
        Editor ed (s);
        build (ed, err);
        const int bus = ed.addBusTrack ("Verb", err);
        test::check (ed.setTrackSend (1, bus, 0.0f, false, false, err) && ed.setTrackSend (2, bus, 0.0f, false, false, err), "B and C send to Verb at 0 dB");
        ed.setTrackSolo (0, true, err);
        test::check (is (level (s), 0.25f), "with A soloed, B, C and Verb are silent");
        ed.setTrackSoloIsolate (1, true, err);
        // A 0.25, B dry 0.125, Verb carries B's send 0.125; C stays silent
        test::check (is (level (s), 0.5f) && is (fallbackLevel (s), 0.5f) && is (render (s, "send", err).level, 0.5f),
                     test::fmt ("the isolated B's send bus is audible and C's send is not: 0.5 (got %f)", (double) level (s)));
    }

    // 3. solo-safe: refusals
    {
        Session s;
        Editor ed (s);
        build (ed, err);
        ed.setTrackSolo (1, true, err);
        test::check (ed.setTrackSoloSafe (1, true, err) && s.tracks[1]->solo && ed.undoLabel() == "Solo safe", "setting solo_safe leaves the solo on");
        const auto label = ed.undoLabel();
        err = {};
        test::check (! ed.setTrackSolo (1, false, err) && err.contains ("solo_safe") && s.tracks[1]->solo && ed.undoLabel() == label,
                     "an unsolo of a safe track is refused, naming solo_safe, with no undo step: " + err);
        err = {};
        test::check (ed.setTrackSolo (1, true, err) && err.isEmpty() && ed.undoLabel() == label, "a set that changes nothing is not refused");
        test::check (ed.setTrackSoloSafe (1, false, err) && ed.setTrackSolo (1, false, err) && ! s.tracks[1]->solo, "with solo_safe off it can be unsoloed");
    }

    // 4. a group link passes over the safe members
    {
        Session s;
        Editor ed (s);
        build (ed, err);
        ed.addGroup ("G", err);
        for (int i = 0; i < 3; ++i)
            ed.setTrackGroup (i, 0, err);
        ed.setTrackSoloSafe (1, true, err);
        test::check (ed.setTrackSolo (0, true, err) && s.tracks[0]->solo && ! s.tracks[1]->solo && s.tracks[2]->solo,
                     "a group solo reaches A and C and passes over the safe B");
        test::check (ed.undo() && ! s.tracks[0]->solo && ! s.tracks[2]->solo && s.tracks[1]->soloSafe, "one undo takes the group solo back");
        err = {};
        test::check (! ed.setTrackSolo (1, true, err) && err.contains ("solo_safe") && ! s.tracks[0]->solo && ! s.tracks[2]->solo,
                     "a direct solo of the safe member is refused and moves no other");
    }

    // 5. scene recall
    {
        Session s;
        Editor ed (s);
        build (ed, err);
        ed.setTrackSolo (0, true, err);
        ed.setTrackSolo (1, true, err);
        ed.saveScene ("A", false, err);
        ed.setTrackSolo (0, false, err);
        ed.setTrackSolo (1, false, err);
        ed.setTrackSoloSafe (1, true, err);
        Editor::SceneRecall recall;
        test::check (ed.recallScene ("A", false, recall, err) && s.tracks[0]->solo && ! s.tracks[1]->solo,
                     "a recall restores A's solo and leaves the safe B's");
        test::check (recall.skipped.size() == 1 && recall.skipped[0].track == 1 && recall.skipped[0].reason.contains ("solo_safe")
                         && recall.changes.size() == 1 && recall.changes[0].track == 0,
                     "B's solo is listed as skipped and only A's as a change");
    }

    // 6. undo, one step per set
    {
        Session s;
        Editor ed (s);
        build (ed, err);
        const auto before = ed.undoLabel();
        ed.setTrackSoloIsolate (0, true, err);
        test::check (ed.undoLabel() == "Solo isolate" && ed.undo() && ! s.tracks[0]->soloIsolate && ed.undoLabel() == before && ed.redo() && s.tracks[0]->soloIsolate,
                     "solo_isolate is one undo step, undone and redone");
        ed.setTrackSoloSafe (0, true, err);
        test::check (ed.undo() && ! s.tracks[0]->soloSafe && s.tracks[0]->soloIsolate && ed.redo() && s.tracks[0]->soloSafe, "solo_safe is one undo step too");
    }

    // 7. the file: version 10 only with a flag, written only when true, bytes as before otherwise
    {
        Session s;
        Editor ed (s);
        build (ed, err);
        const auto plain = s.toXml (juce::File())->toString();
        test::check (s.toXml (juce::File())->getIntAttribute ("version") == 4 && ! plain.contains ("soloIsolate") && ! plain.contains ("soloSafe"),
                     "a project with neither is version 4 and has neither attribute");
        ed.setTrackSoloIsolate (0, true, err);
        test::check (s.toXml (juce::File())->getIntAttribute ("version") == 10, "an isolated track makes it version 10");
        ed.setTrackSoloIsolate (0, false, err);
        test::check (s.toXml (juce::File())->toString() == plain, "cleared, the project's XML is byte for byte what it was");
        ed.setTrackSoloSafe (2, true, err);
        test::check (s.toXml (juce::File())->getIntAttribute ("version") == 10, "a safe track alone makes it version 10");
        ed.saveScene ("A", false, err);
        ed.setTrackSoloSafe (2, false, err);
        test::check (s.toXml (juce::File())->getIntAttribute ("version") == 9, "with a scene and neither flag it is version 9, as before");
        ed.setTrackSoloIsolate (0, true, err);
        ed.setTrackSoloSafe (2, true, err);
        const auto file = tempFolder().getChildFile ("solo/project.olympus");
        err = {};
        s.save (file, err);
        Session t;
        test::check (t.load (file, err) && t.warnings.isEmpty() && t.tracks.size() == 3 && t.tracks[0]->soloIsolate && ! t.tracks[0]->soloSafe
                         && ! t.tracks[1]->soloIsolate && ! t.tracks[1]->soloSafe && t.tracks[2]->soloSafe && ! t.tracks[2]->soloIsolate,
                     "both flags load as saved: " + err);
    }

    // 8. MCP
    {
        Session s;
        Editor ed (s);
        build (ed, err);
        olympus::McpServer server (s);
        const auto set = [&] (const char* args) { return toolCall (server, "set_track", args); };
        const auto described = toolJson (set ("{\"track\":0,\"solo_isolate\":true,\"solo_safe\":true}"));
        test::check (s.tracks[0]->soloIsolate && s.tracks[0]->soloSafe && (bool) described["tracks"][0]["solo_isolate"] && (bool) described["tracks"][0]["solo_safe"]
                         && ! (bool) described["tracks"][1]["solo_isolate"] && ! (bool) described["tracks"][1]["solo_safe"],
                     "set_track sets both, and describe() reports them per track");
        const auto refused = [&] (const char* args, const char* why) {
            const auto r = set (args);
            return (bool) r["isError"] && toolText (r).contains (why) && ! s.tracks[0]->solo && s.tracks[0]->soloSafe && s.tracks[0]->gainDb == 0.0f;
        };
        test::check (refused ("{\"track\":0,\"solo\":true,\"gain_db\":-6}", "solo_safe") && refused ("{\"track\":0,\"solo\":true,\"solo_safe\":true}", "solo_safe"),
                     "a solo of a safe track is refused, and nothing else of the call is applied");
        test::check (refused ("{\"track\":0,\"solo_isolate\":\"yes\"}", "'solo_isolate'") && refused ("{\"track\":0,\"solo_safe\":1}", "'solo_safe'"),
                     "a non-boolean solo_isolate or solo_safe is refused");
        test::check (! (bool) set ("{\"track\":0,\"solo_safe\":false,\"solo\":true}")["isError"] && s.tracks[0]->solo && ! s.tracks[0]->soloSafe,
                     "solo_safe false and solo true in one call: the flag is cleared first");
        test::check (! (bool) set ("{\"track\":1,\"solo\":true,\"solo_safe\":true}")["isError"] && s.tracks[1]->solo && s.tracks[1]->soloSafe,
                     "solo true and solo_safe true in one call: the flag is set last");
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":100,\"method\":\"tools/list\"}", req);
        const auto tools = server.handle (req)["result"]["tools"];
        test::check (tools.getArray() != nullptr && tools.getArray()->size() == test::kToolCount, "the server lists all its tools");
    }
    // one set_track call is one undo step, whatever it sets (the server's Editor is its own, so the step is read through undo)
    {
        Session s;
        Editor ed (s);
        build (ed, err);
        olympus::McpServer server (s);
        toolCall (server, "set_track", "{\"track\":2,\"solo_isolate\":true,\"solo_safe\":true,\"gain_db\":-6}");
        test::check (! (bool) toolCall (server, "undo", "{}")["isError"] && ! s.tracks[2]->soloIsolate && ! s.tracks[2]->soloSafe && s.tracks[2]->gainDb == 0.0f
                         && s.tracks.size() == 3,
                     "one undo takes back the whole set_track call: both flags and the fader");
    }
}
