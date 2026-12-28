// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [102] Mute points (P5 slice 4): with mute_pre_sends off, a track muted by its own mute still feeds its pre-fader sends and gives nothing to
// its output or post-fader sends. A track silenced by another's solo stays silent. The helpers are those of [100] and [101].
namespace mutecheck
{
using insertcheck::is;
using solocheck::fallbackLevel;
using solocheck::level;

// Track 0 "A" (0.25) sends at 0 dB before the fader to bus "Pre" and after it to bus "Post", and feeds Master: 0.75 unmuted.
struct Buses { int pre = -1, post = -1; };

inline Buses build (olympus::Editor& ed, juce::String& err)
{
    ed.addTrack (insertcheck::dc ("mute-a", 0.25f), "A", err);
    Buses b;
    b.pre = ed.addBusTrack ("Pre", err);
    b.post = ed.addBusTrack ("Post", err);
    ed.setTrackSend (0, b.pre, 0.0f, true, false, err);
    ed.setTrackSend (0, b.post, 0.0f, false, false, err);
    return b;
}
} // namespace mutecheck

inline void mutePointChecks()
{
    using namespace mutecheck;
    using insertcheck::difference;
    using insertcheck::play;
    using insertcheck::render;
    using insertcheck::sameSamples;
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[102] Mute points: a muted track with mute_pre_sends off feeds only its pre-fader sends; output, post sends, meter and sidechain are silent; "
                 "send mute, solo, buses, MIDI, latency, render, parallel tracks and snapshot agree; undo; version 12; MCP\n");
    tempFolder().getChildFile ("insert").createDirectory();
    juce::String err;
    const float plus6 = juce::Decibels::decibelsToGain (6.0f);

    // 1. the default: a mute silences everything, and the project is written as before
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        test::check (s.tracks[0]->mutePreSends && is (level (s), 0.75f), "by default mutePreSends is on, and unmuted the three routes sum to 0.75");
        ed.setTrackMute (0, true, err);
        test::check (is (level (s), 0.0f) && is (fallbackLevel (s), 0.0f), "muted, the pre send is silent too, live and from the snapshot");
        const auto xml = s.toXml (juce::File());
        test::check (xml->getIntAttribute ("version") == 4 && ! xml->toString().contains ("mutePreSends"), "version 4 and no mutePreSends in the XML");
    }

    // 2. the pre send keeps sounding: playback, snapshot, render and parallel tracks
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        const auto b = build (ed, err);
        ed.addPlugin (0, "Test Gain", -1, err);
        insertcheck::boost (s, 0, 0);
        const float before = level (s);
        test::check (ed.setTrackMutePreSends (0, false, err) && is (before, 0.75f * plus6) && is (level (s), before), "unmuted, the flag changes nothing");
        ed.setTrackMute (0, true, err);
        s.tracks[0]->peakL = 0.0f;
        s.tracks[(size_t) b.pre]->peakL = 0.0f;
        test::check (is (level (s), 0.25f * plus6), test::fmt ("muted, only the pre send sounds, through the pre-fader chain: 0.25 x +6 dB (got %f)", (double) level (s)));
        test::check (s.tracks[0]->peakL.load() == 0.0f && is (s.tracks[(size_t) b.pre]->peakL.load(), 0.25f * plus6), "the muted track's meter is silent, the bus's is not");
        test::check (is (fallbackLevel (s), 0.25f), "the snapshot (no plugins) sends the bare 0.25 and nothing else");
        const auto r = render (s, "mute-pre", err);
        test::check (r.ok && r.stems.size() == 2 && is (r.stems[0].getSample (0, 4196), 0.25f * plus6) && r.stems[1].getMagnitude (0, 48000) == 0.0f,
                     "the muted track writes no stem; the Pre bus has its signal and the Post bus is silent: " + err);
        const auto p = play (s, 16384);
        test::check (r.ok && difference (p, 0, r.mix, 0, 16384) == 0.0f, "playback equals mix.wav, sample for sample");
        s.setParallelTracks (true);
        const auto pp = play (s, 16384);
        const auto rp = render (s, "mute-pre-parallel", err);
        test::check (s.trackWorkers() > 0 && sameSamples (p, pp) && rp.ok && rp.mixBytes == r.mixBytes && rp.stemBytes == r.stemBytes,
                     "parallel tracks give the same playback and render bytes");
        s.setParallelTracks (false);
    }

    // 3. the output to a bus and a sidechain hear nothing; a post-fader slot's output goes nowhere
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        const auto b = build (ed, err);
        const int out = ed.addBusTrack ("Out", err);
        ed.addTrack (insertcheck::dc ("mute-k", 0.125f), "K", err);
        const int k = (int) s.tracks.size() - 1;
        ed.addPlugin (k, "Test Sidechain", -1, err);
        ed.setSlotSidechain (k, 0, 0, err);
        ed.setTrackOutput (0, out, err);
        ed.addPlugin (0, "Test Gain", -1, err);
        ed.setPluginPoint (0, 0, true, err);
        ed.setTrackMutePreSends (0, false, err);
        ed.setTrackMute (0, true, err);
        const auto r = render (s, "mute-output", err);
        test::check (r.ok && is (level (s), 0.25f + 0.125f), test::fmt ("the pre send and an unducked sidechain track: 0.25 + 0.125 (got %f)", (double) level (s)));
        test::check (r.ok && r.stems.size() == 4 && r.stems[(size_t) b.post - 1].getMagnitude (0, 48000) == 0.0f && r.stems[(size_t) out - 1].getMagnitude (0, 48000) == 0.0f
                         && is (r.mix.getSample (0, 4196), 0.375f), "the Post and output buses are silent in the render: " + err);
    }

    // 4. the send's own mute applies, and without a sounding pre send a mute is as before
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        const auto b = build (ed, err);
        ed.setTrackMute (0, true, err);
        const auto plain = render (s, "mute-none-on", err);
        ed.setTrackSend (0, b.pre, 0.0f, true, true, err);
        ed.setTrackMutePreSends (0, false, err);
        test::check (is (level (s), 0.0f) && is (fallbackLevel (s), 0.0f), "a muted pre send stays silent");
        const auto off = render (s, "mute-none-off", err);
        ed.setTrackSends (0, {}, err);
        const auto none = render (s, "mute-no-send", err);
        test::check (plain.ok && off.ok && none.ok && off.mix.getMagnitude (0, 48000) == 0.0f && off.stems.size() == 2 && none.mixBytes == plain.mixBytes,
                     "no stem for the muted track and a silent mix: " + err);
    }

    // 5. solo
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        const auto b = build (ed, err);
        ed.addTrack (insertcheck::dc ("mute-b", 0.125f), "B", err);
        const int other = (int) s.tracks.size() - 1;
        ed.setTrackMutePreSends (0, false, err);
        ed.setTrackMute (0, true, err);
        const auto both = [&] (float want) { return is (level (s), want) && is (fallbackLevel (s), want); };
        const auto renders = [&] (const char* folder, float want) { const auto r = render (s, folder, err); return r.ok && is (r.mix.getSample (0, 4196), want); };
        test::check (both (0.375f), "nothing soloed: the pre send 0.25 and B 0.125");
        ed.setTrackSolo (other, true, err);
        test::check (both (0.125f) && renders ("mute-solo-other", 0.125f), "another track's solo silences the muted track's pre send too");
        ed.setTrackSoloIsolate (0, true, err);
        test::check (both (0.375f) && renders ("mute-isolated", 0.375f), "solo-isolated, its pre send sounds beside the soloed track");
        ed.setTrackSoloIsolate (0, false, err);
        ed.setTrackSolo (0, true, err);
        test::check (both (0.375f), "soloed itself, its pre send sounds beside the other soloed track");
        ed.setTrackSolo (other, false, err);
        test::check (both (0.25f) && renders ("mute-soloed", 0.25f), "soloed alone: only its pre send");
        ed.setTrackSolo (0, false, err);
        ed.setTrackSolo (b.pre, true, err);
        test::check (both (0.25f) && renders ("mute-solo-pre", 0.25f), "the bus it feeds by a pre send is soloed: it feeds it");
        ed.setTrackSolo (b.pre, false, err);
        ed.setTrackSolo (b.post, true, err);
        test::check (both (0.0f), "the bus it feeds by a post send is soloed: nothing");
    }

    // 6. muted buses: fed by a soloed track, and feeding a soloed bus
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (insertcheck::dc ("mute-a", 0.25f), "A", err);
        const int group = ed.addBusTrack ("Group", err), fx = ed.addBusTrack ("FX", err);
        ed.addTrack (insertcheck::dc ("mute-b", 0.125f), "B", err);
        ed.setTrackOutput (0, group, err);
        ed.setTrackSend (group, fx, 0.0f, true, false, err);
        ed.setTrackMute (group, true, err);
        test::check (is (level (s), 0.125f), "a muted bus with mute_pre_sends on passes nothing");
        ed.setTrackMutePreSends (group, false, err);
        test::check (is (level (s), 0.375f) && is (fallbackLevel (s), 0.375f), "off, the muted bus feeds its pre send from its input");
        ed.setTrackSolo (0, true, err);
        test::check (is (level (s), 0.25f) && is (fallbackLevel (s), 0.25f), "a soloed track is heard through the muted bus's pre send");
        ed.setTrackSolo (0, false, err);
        ed.setTrackSolo (fx, true, err);
        const auto r = render (s, "mute-bus", err);
        test::check (is (level (s), 0.25f) && is (fallbackLevel (s), 0.25f) && r.ok && is (r.mix.getSample (0, 4196), 0.25f) && r.stems.size() == 2,
                     "a soloed bus fed by the muted bus's pre send opens the track that feeds it: " + err);
    }

    // 7. MIDI: the notes go on into the pre send, and a full mute still sends their note-offs
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        const int keys = ed.addMidiTrack ("Keys");
        const auto clip = ed.addMidiClip (keys, 0, 48000, "Notes", err);
        ed.addMidiNote (keys, clip.clip, 0.0, 2.0, 60, 100, err);
        ed.addPlugin (keys, "Test Note", -1, err);
        const int bus = ed.addBusTrack ("Pre", err);
        ed.setTrackSend (keys, bus, 0.0f, true, false, err);
        ed.setTrackMutePreSends (keys, false, err);
        s.prepare (false);
        auto* plugin = static_cast<insertcheck::NotePlugin*> (s.tracks[(size_t) keys]->chain[0]->instance.get());
        juce::AudioBuffer<float> block (2, 512);
        s.processBlock (block, 0);
        ed.setTrackMute (keys, true, err);
        s.processBlock (block, 512);
        test::check (plugin->held == 1 && is (block.getSample (0, 100), 0.1f), "muted with pre sends on, the note sounds on in the bus");
        ed.setTrackMutePreSends (keys, true, err);
        s.processBlock (block, 1024);
        test::check (plugin->held == 0 && is (block.getSample (0, 100), 0.0f), "a full mute sends the note-off");
    }

    // 8. latency: a post-fader slot's latency does not move the pre send of a muted track
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        ed.addTrack (makeWav ("mute-impulse.wav", 48000.0, 2, 48000, 0.5f, 0.0, 1000, 32), "A", err);
        const int bus = ed.addBusTrack ("Pre", err);
        ed.addPlugin (0, "Test Delay", -1, err);
        ed.setPluginPoint (0, 0, true, err);
        ed.setTrackSend (0, bus, 0.0f, true, false, err);
        ed.setTrackMutePreSends (0, false, err);
        ed.setTrackMute (0, true, err);
        const auto r = render (s, "mute-latency", err);
        const auto p = play (s, 4096);
        test::check (r.ok && is (r.mix.getSample (0, 1000), 0.5f) && is (p.getSample (0, 1064), 0.5f) && difference (p, 64, r.mix, 0, 4000) == 0.0f,
                     "the render has it at 1000, playback 64 samples later: " + err);
    }

    // 9. undo, scenes, the file
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        const auto plain = s.toXml (juce::File())->toString();
        test::check (ed.setTrackMutePreSends (0, false, err) && ed.undoLabel() == "Mute pre sends", "setting it is one named undo step");
        test::check (s.toXml (juce::File())->getIntAttribute ("version") == 12 && s.toXml (juce::File())->toString().contains ("mutePreSends"), "the project is version 12");
        test::check (ed.undo() && s.tracks[0]->mutePreSends && s.toXml (juce::File())->toString() == plain, "undone, the XML is byte for byte what it was");
        test::check (ed.redo() && ! s.tracks[0]->mutePreSends, "redo sets it again");
        test::check (ed.setTrackMutePreSends (0, false, err) && ed.undo() && s.tracks[0]->mutePreSends && ed.redo(), "a set that changes nothing adds no step");
        const auto file = tempFolder().getChildFile ("insert/mute.olympus");
        err = {};
        s.save (file, err);
        Session t;
        insertcheck::prepare (t);
        test::check (t.load (file, err) && t.warnings.isEmpty() && ! t.tracks[0]->mutePreSends && t.tracks[1]->mutePreSends, "it loads as saved: " + err);
        auto xml = s.toXml (juce::File());
        xml->setAttribute ("version", 17);
        const auto newer = tempFolder().getChildFile ("insert/mute-newer.olympus");
        xml->writeTo (newer);
        err = {};
        test::check (! t.load (newer, err) && err.contains ("newer"), "version 17 is refused: " + err);
    }

    // 10. MCP
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        olympus::McpServer server (s);
        const auto set = toolCall (server, "set_track", "{\"track\":0,\"mute\":true,\"mute_pre_sends\":false}");
        test::check (! (bool) set["isError"] && s.tracks[0]->mute && ! s.tracks[0]->mutePreSends && ! (bool) toolJson (set)["tracks"][0]["mute_pre_sends"]
                         && (bool) toolJson (set)["tracks"][1]["mute_pre_sends"], "set_track sets it and describe() reports it");
        test::check (! (bool) toolCall (server, "undo", "{}")["isError"] && ! s.tracks[0]->mute && s.tracks[0]->mutePreSends, "one undo takes back both");
        const auto bad = toolCall (server, "set_track", "{\"track\":0,\"mute\":true,\"mute_pre_sends\":1}");
        test::check ((bool) bad["isError"] && toolText (bad).contains ("'mute_pre_sends'") && ! s.tracks[0]->mute, "a non-boolean is refused and nothing changes");
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":102,\"method\":\"tools/list\"}", req);
        const auto tools = server.handle (req)["result"]["tools"];
        test::check (tools.getArray() != nullptr && tools.getArray()->size() == test::kToolCount, "the server still lists all its tools");
    }
}
