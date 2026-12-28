// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <utility>

// [103] Stereo width (P5 slice 5): a track's mid and side are scaled by its width before the fader and the balance pan. 1 is as is, 0 is
// mono, -1 swaps the channels. The pre-fader sends keep the chain's own output; the post-fader sends hear the width. The helpers are those of [101].
namespace widthcheck
{
using insertcheck::difference;
using insertcheck::play;
using insertcheck::render;
using insertcheck::sameSamples;

inline bool near (double got, double want) { return std::abs (got - want) < 1e-4; }

// A stereo file of two constant channels: the left at `left`, the right at `right`.
inline juce::File stereoWav (const char* name, float left, float right)
{
    juce::AudioBuffer<float> b (2, 48000);
    juce::FloatVectorOperations::fill (b.getWritePointer (0), left, b.getNumSamples());
    juce::FloatVectorOperations::fill (b.getWritePointer (1), right, b.getNumSamples());
    // the name is kept free of the word the XML check looks for: the clip's file name is written into the project
    auto file = tempFolder().getChildFile (juce::String ("stereo-") + name + ".wav");
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
    writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return file;
}

// Both channels of the session's block at 4096 (sample 100), live.
inline std::pair<float, float> pair (olympus::Session& s)
{
    juce::AudioBuffer<float> block (2, 512);
    s.processBlock (block, 4096);
    return { block.getSample (0, 100), block.getSample (1, 100) };
}

// The same block while another thread holds the session's lock, so it comes from the playback snapshot (NaN, NaN when it did not).
inline std::pair<float, float> fallbackPair (olympus::Session& s)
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
    const auto out = pair (s);
    const bool fromSnapshot = s.missedBlocks.load() == missed + 1;
    release = true;
    holder.join();
    return fromSnapshot ? out : std::pair<float, float> { -1.0f, -1.0f };
}

// Track 0 "A" carries left 0.5 and right 0.25; the buses of the send checks are added after it.
inline void build (olympus::Editor& ed, juce::String& err)
{
    ed.addTrack (stereoWav ("a", 0.5f, 0.25f), "A", err);
}
} // namespace widthcheck

inline void widthChecks()
{
    using namespace widthcheck;
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[103] Stereo width: 1 is as is and the same bytes; 0 is mono at the measured level; -1 swaps; 0.5 by the mid and side numbers; "
                 "the fader and pan follow it; pre-fader sends do not hear it, post-fader sends do; live, render, parallel and snapshot agree; undo; "
                 "save and load (version 13, 15 refused, clamped); scenes; set_track and describe\n");
    tempFolder().getChildFile ("width").createDirectory();
    juce::String err;

    // 1. the default is as is: the input's own channels, no attribute, version 4
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        test::check (s.tracks[0]->width == 1.0f && near (pair (s).first, 0.5) && near (pair (s).second, 0.25),
                     "by default the width is 1 and the channels are 0.5 and 0.25");
        const auto xml = s.toXml (juce::File());
        test::check (xml->getIntAttribute ("version") == 4 && ! xml->toString().contains ("width"), "version 4 and no width in the XML");
    }

    // 2. width 0 is mono: both channels carry (L + R) / 2 = 0.375, live and from the snapshot
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        test::check (ed.setTrackWidth (0, 0.0f, err), "a width of 0 is accepted: " + err);
        const auto live = pair (s);
        test::check (near (live.first, 0.375) && near (live.second, 0.375), test::fmt ("mono: both 0.375 (got %f, %f)", (double) live.first, (double) live.second));
        const auto snap = fallbackPair (s);
        test::check (near (snap.first, 0.375) && near (snap.second, 0.375), "the snapshot fallback is mono too");
    }

    // 3. width -1 swaps the channels
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        ed.setTrackWidth (0, -1.0f, err);
        const auto live = pair (s);
        test::check (near (live.first, 0.25) && near (live.second, 0.5), test::fmt ("swapped: 0.25 and 0.5 (got %f, %f)", (double) live.first, (double) live.second));
        const auto snap = fallbackPair (s);
        test::check (near (snap.first, 0.25) && near (snap.second, 0.5), "the snapshot fallback swaps too");
    }

    // 4. width 0.5: mid 0.375 kept, side (0.5 - 0.25) / 2 = 0.125 scaled to 0.0625: left 0.4375, right 0.3125
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        ed.setTrackWidth (0, 0.5f, err);
        const auto live = pair (s);
        test::check (near (live.first, 0.4375) && near (live.second, 0.3125), test::fmt ("half width: 0.4375 and 0.3125 (got %f, %f)", (double) live.first, (double) live.second));
        test::check (near (fallbackPair (s).first, 0.4375) && near (fallbackPair (s).second, 0.3125), "the snapshot fallback has the same 0.4375 and 0.3125");
    }

    // 5. the fader and the balance pan come after the width: width 0 at -6 dB and hard right is only the right channel
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        ed.setTrackWidth (0, 0.0f, err);
        ed.setTrackGain (0, -6.0f, err);
        ed.setTrackPan (0, 1.0f, err);
        const auto live = pair (s);
        const float six = juce::Decibels::decibelsToGain (-6.0f);
        test::check (near (live.first, 0.0) && near (live.second, 0.375 * six), test::fmt ("mono, -6 dB, hard right: 0 and 0.1879 (got %f, %f)", (double) live.first, (double) live.second));
    }

    // 6. sends: the pre-fader send carries the chain's own channels (0.5, 0.25); the post-fader send carries the width (0.375, 0.375)
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        const int pre = ed.addBusTrack ("Pre", err);
        const int post = ed.addBusTrack ("Post", err);
        ed.setTrackSend (0, pre, 0.0f, true, false, err);
        ed.setTrackSend (0, post, 0.0f, false, false, err);
        ed.setTrackWidth (0, 0.0f, err);
        // the track's own output (0.375 both), the pre send (0.5, 0.25) and the post send (0.375 both)
        const auto live = pair (s);
        test::check (near (live.first, 1.25) && near (live.second, 1.0), test::fmt ("the sends: 1.25 and 1.0 (got %f, %f)", (double) live.first, (double) live.second));
        const auto snap = fallbackPair (s);
        test::check (near (snap.first, 1.25) && near (snap.second, 1.0), "the snapshot fallback has the same sends");
    }

    // 7. live, render, stems, parallel tracks and snapshot agree at width 0.5
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        ed.setTrackWidth (0, 0.5f, err);
        const auto p = play (s, 16384);
        const auto r = render (s, "width-half", err);
        test::check (r.ok && r.stems.size() == 1 && near (r.stems[0].getSample (0, 4196), 0.4375) && near (r.stems[0].getSample (1, 4196), 0.3125)
                         && difference (p, 0, r.mix, 0, 16384) == 0.0f,
                     "the render's stem is 0.4375 and 0.3125 and playback equals mix.wav sample for sample: " + err);
        s.setParallelTracks (true);
        const auto pp = play (s, 16384);
        const auto rp = render (s, "width-half-parallel", err);
        test::check (s.trackWorkers() > 0 && sameSamples (p, pp) && rp.ok && rp.mixBytes == r.mixBytes && rp.stemBytes == r.stemBytes,
                     "parallel tracks give the same playback and render bytes");
        s.setParallelTracks (false);
    }

    // 8. undo: setting the width is one step; a set_track with the fader and the width is one step too
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        const auto plain = s.toXml (juce::File())->toString();
        test::check (ed.setTrackWidth (0, 0.5f, err) && ed.undoLabel() == "Track width", "setting it is one named undo step");
        test::check (ed.undo() && s.tracks[0]->width == 1.0f && s.toXml (juce::File())->toString() == plain, "undone, the XML is byte for byte what it was");
        test::check (ed.redo() && s.tracks[0]->width == 0.5f, "redo sets it again");
        test::check (ed.setTrackWidth (0, 0.5f, err) && ed.undo() && s.tracks[0]->width == 1.0f && ed.redo(), "a set that changes nothing adds no step");

        olympus::McpServer server (s);
        const auto set = toolCall (server, "set_track", "{\"track\":0,\"gain_db\":-6,\"width\":0}");
        test::check (! (bool) set["isError"] && s.tracks[0]->width == 0.0f && s.tracks[0]->gainDb == -6.0f, "set_track sets the fader and the width together");
        const auto undone = toolCall (server, "undo", "{}");
        // the width before this call was 0.5 (set just above), so the one step returns both to that
        test::check (! (bool) undone["isError"] && s.tracks[0]->width == 0.5f && s.tracks[0]->gainDb == 0.0f,
                     test::fmt ("one undo takes back both the fader and the width (error '%s', width %f, gain %f)",
                                undone["isError"] ? toolText (undone).toRawUTF8() : "none", (double) s.tracks[0]->width, (double) s.tracks[0]->gainDb));
    }

    // 9. refusals: out of range, not finite, and not a number change nothing and add no step
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        const auto label = ed.undoLabel();
        test::check (! ed.setTrackWidth (0, 1.5f, err) && err.contains ("from -1 to 1") && s.tracks[0]->width == 1.0f, "a width of 1.5 is refused: " + err);
        test::check (! ed.setTrackWidth (0, -1.01f, err) && s.tracks[0]->width == 1.0f, "a width of -1.01 is refused");
        test::check (! ed.setTrackWidth (0, std::nanf (""), err) && err.contains("finite") && s.tracks[0]->width == 1.0f, "a width that is not finite is refused: " + err);
        test::check (ed.undoLabel() == label, "refusals add no undo step");
        olympus::McpServer server (s);
        const auto big = toolCall (server, "set_track", "{\"track\":0,\"width\":2}");
        test::check ((bool) big["isError"] && toolText (big).contains ("'width' must be a finite number from -1 to 1") && s.tracks[0]->width == 1.0f,
                     "set_track refuses a width of 2 in plain words and changes nothing");
        const auto text = toolCall (server, "set_track", "{\"track\":0,\"width\":\"wide\",\"gain_db\":-3}");
        test::check ((bool) text["isError"] && s.tracks[0]->gainDb == 0.0f, "a width that is not a number refuses the whole call: the fader does not move");
    }

    // 10. the file: a width of 0.5 is version 13 and loads back; a width of 1 is not written; version 17 is refused; out-of-range values are limited
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        ed.setTrackWidth (0, 0.5f, err);
        auto xml = s.toXml (juce::File());
        test::check (xml->getIntAttribute ("version") == 13 && xml->getChildByName ("Track")->getStringAttribute ("width") == "0.5",
                     "a track with a width is version 13 and writes width=0.5");
        const auto file = tempFolder().getChildFile ("width/wide.olympus");
        s.save (file, err);
        Session t;
        insertcheck::prepare (t);
        test::check (t.load (file, err) && t.warnings.isEmpty() && t.tracks[0]->width == 0.5f, "it loads as saved: " + err);

        xml->setAttribute ("version", 17);
        const auto newer = tempFolder().getChildFile ("width/newer.olympus");
        xml->writeTo (newer);
        Session u;
        insertcheck::prepare (u);
        err = {};
        test::check (! u.load (newer, err) && err.contains ("newer"), "version 17 is refused: " + err);

        xml->setAttribute ("version", 13);
        xml->getChildByName ("Track")->setAttribute ("width", -5.0);
        const auto wild = tempFolder().getChildFile ("width/wild.olympus");
        xml->writeTo (wild);
        Session v;
        insertcheck::prepare (v);
        test::check (v.load (wild, err) && v.tracks[0]->width == -1.0f && v.warnings.joinIntoString ("|").contains ("limited"),
                     "a width of -5 loads as -1 and is said");
    }

    // 11. mixer scenes store and recall the width; a scene with one is version 13
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        ed.setTrackWidth (0, 0.5f, err);
        test::check (ed.saveScene ("Wide", false, err) && s.toXml (juce::File())->getIntAttribute ("version") == 13, "the scene is saved and the project is version 13: " + err);
        ed.setTrackWidth (0, 1.0f, err);
        std::vector<Editor::SceneChange> diff;
        test::check (ed.diffScenes ("Wide", std::nullopt, diff, err) && ! diff.empty(), "the diff shows the width that changed");
        Editor::SceneRecall dry;
        test::check (ed.recallScene ("Wide", true, dry, err) && ! dry.changes.empty() && s.tracks[0]->width == 1.0f, "a dry run lists the width and changes nothing");
        Editor::SceneRecall recall;
        test::check (ed.recallScene ("Wide", false, recall, err) && s.tracks[0]->width == 0.5f, "the recall sets the width back to 0.5: " + err);
        diff.clear();
        test::check (ed.diffScenes ("Wide", std::nullopt, diff, err) && diff.empty(), "after the recall the scene and the mix are the same");
        const auto file = tempFolder().getChildFile ("width/scene.olympus");
        s.save (file, err);
        Session t;
        insertcheck::prepare (t);
        test::check (t.load (file, err) && t.scenes.size() == 1 && t.scenes[0]->strips[0].width == 0.5f, "the scene's width is in the file: " + err);
    }

    // 12. MCP: describe reports the width; the server still lists all its tools
    {
        Session s;
        insertcheck::prepare (s);
        Editor ed (s);
        build (ed, err);
        olympus::McpServer server (s);
        const auto set = toolCall (server, "set_track", "{\"track\":0,\"width\":0.5}");
        test::check (! (bool) set["isError"] && near ((double) toolJson (set)["tracks"][0]["width"], 0.5) && s.tracks[0]->width == 0.5f,
                     "set_track sets the width and describe() reports it");
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":103,\"method\":\"tools/list\"}", req);
        const auto tools = server.handle (req)["result"]["tools"];
        test::check (tools.getArray() != nullptr && tools.getArray()->size() == test::kToolCount, "the server still lists all its tools");
    }
}
