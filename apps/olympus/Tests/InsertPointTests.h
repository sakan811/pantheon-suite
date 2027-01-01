// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>
#include <cstring>

// [101] Insert points (P5 slice 3): a track's or bus's plugin runs before the fader (the default) or after it. Order is made observable with a
// plugin that clips at 0.1: a fader before or after the clip gives two different numbers.
namespace insertcheck
{
// Hard-clips at +/-0.1: not linear, so where the fader sits shows in the level.
class ClipPlugin : public test::GainPlugin
{
public:
    ClipPlugin() : test::GainPlugin ("Test Clip", 0) {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        for (int ch = 0; ch < juce::jmin (2, b.getNumChannels()); ++ch)
            juce::FloatVectorOperations::clip (b.getWritePointer (ch), b.getReadPointer (ch), -0.1f, 0.1f, b.getNumSamples());
    }
    using juce::AudioProcessor::processBlock;
};

// Adds 0.1 to its input while a note is held, so MIDI that reaches it is heard.
class NotePlugin : public test::GainPlugin
{
public:
    NotePlugin() : test::GainPlugin ("Test Note", 0) {}
    bool acceptsMidi() const override { return true; }
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer& m) override
    {
        for (const auto e : m)
        {
            const auto msg = e.getMessage();
            if (msg.isNoteOn()) { ++held; ++started; }
            else if (msg.isController() && msg.getControllerNumber() == 64) pedal = msg.getControllerValue();
            else if (msg.isPitchWheel()) bend = msg.getPitchWheelValue() - 8192;
            else if (msg.isNoteOff()) held = juce::jmax (0, held - 1);
        }
        if (held > 0)
            for (int ch = 0; ch < juce::jmin (2, b.getNumChannels()); ++ch)
                juce::FloatVectorOperations::add (b.getWritePointer (ch), 0.1f, b.getNumSamples());
    }
    using juce::AudioProcessor::processBlock;
    int held = 0, started = 0, pedal = 0, bend = 0;
};

inline void prepare (olympus::Session& s)
{
    test::addTestPlugins (s.catalog);
    test::addSidechainPlugin (s.catalog);
    s.catalog.addInternal (test::GainPlugin::description ("Test Clip"), [] (double, int) { return std::make_unique<ClipPlugin>(); });
    s.catalog.addInternal (test::GainPlugin::description ("Test Note"), [] (double, int) { return std::make_unique<NotePlugin>(); });
}

inline juce::File dc (const char* name, float level)
{
    juce::AudioBuffer<float> b (2, 48000);
    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill (b.getWritePointer (ch), level, b.getNumSamples());
    auto file = tempFolder().getChildFile (juce::String ("insert-") + name + ".wav");
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
    writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return file;
}

inline void boost (olympus::Session& s, int track, int slot) { s.tracks[(size_t) track]->chain[(size_t) slot]->instance->setCurrentProgram (1); }   // +6 dB

inline float level (olympus::Session& s)
{
    juce::AudioBuffer<float> block (2, 512);
    s.processBlock (block, 4096);
    return block.getSample (0, 100);
}

inline bool is (float got, float want) { return std::abs (got - want) < 1e-5f; }

struct Rendered
{
    bool ok = false;
    juce::AudioBuffer<float> mix;
    std::vector<juce::AudioBuffer<float>> stems;
    juce::MemoryBlock mixBytes;
    std::vector<juce::MemoryBlock> stemBytes;
};

inline Rendered render (olympus::Session& s, const juce::String& folder, juce::String& err)
{
    olympus::RenderOptions o;
    o.folder = tempFolder().getChildFile ("insert").getChildFile (folder);
    olympus::RenderResult r;
    Rendered out;
    if (! s.renderStems (o, r, err))
        return out;
    out.ok = true;
    out.mix = readWav (juce::File (r.mixFile));
    juce::File (r.mixFile).loadFileAsData (out.mixBytes);
    for (const auto& stem : r.stems)
    {
        out.stems.push_back (readWav (juce::File (stem.file)));
        juce::MemoryBlock bytes;
        juce::File (stem.file).loadFileAsData (bytes);
        out.stemBytes.push_back (std::move (bytes));
    }
    return out;
}

// `length` samples of playback from 0, in blocks of 512.
inline juce::AudioBuffer<float> play (olympus::Session& s, int length)
{
    juce::AudioBuffer<float> all (2, length);
    juce::AudioBuffer<float> block (2, 512);
    s.requestDelayClear (true);
    for (int at = 0; at < length; at += 512)
    {
        const int n = juce::jmin (512, length - at);
        block.setSize (2, n, false, false, true);
        s.processBlock (block, at);
        for (int ch = 0; ch < 2; ++ch)
            all.copyFrom (ch, at, block, ch, 0, n);
    }
    return all;
}

inline float difference (const juce::AudioBuffer<float>& a, int aFrom, const juce::AudioBuffer<float>& b, int bFrom, int n)
{
    float most = 0.0f;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < n; ++i)
            most = juce::jmax (most, std::abs (a.getSample (ch, aFrom + i) - b.getSample (ch, bFrom + i)));
    return most;
}

inline bool sameSamples (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    return a.getNumSamples() == b.getNumSamples()
           && std::memcmp (a.getReadPointer (0), b.getReadPointer (0), sizeof (float) * (size_t) a.getNumSamples()) == 0
           && std::memcmp (a.getReadPointer (1), b.getReadPointer (1), sizeof (float) * (size_t) a.getNumSamples()) == 0;
}
} // namespace insertcheck

inline void insertPointChecks()
{
    using namespace insertcheck;
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[101] Insert points: a post-fader slot runs after the fader in chain order; pre sends tap before it, post sends, output, meter and sidechain after it; "
                 "latency, automation, bypass and wet, MIDI and monitoring work; render equals playback, parallel equals serial; freeze and master refuse; undo; version 11; MCP\n");
    tempFolder().getChildFile ("insert").createDirectory();
    juce::String err;
    const float fader = juce::Decibels::decibelsToGain (-12.0f);
    const float plus6 = juce::Decibels::decibelsToGain (6.0f);

    // 1. the fader sits between the pre and the post slots, whatever the chain order
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (dc ("a", 0.25f), "A", err);
        ed.addPlugin (0, "Test Clip", -1, err);
        ed.setTrackGain (0, -12.0f, err);
        test::check (is (level (s), 0.1f * fader), test::fmt ("a pre-fader clip then the fader: 0.1 x -12 dB (got %f)", (double) level (s)));
        test::check (ed.setPluginPoint (0, 0, true, err) && is (level (s), 0.25f * fader), test::fmt ("post-fader, the clip sees 0.25 x -12 dB and lets it through (got %f)", (double) level (s)));
        ed.addPlugin (0, "Test Gain", -1, err);
        boost (s, 0, 1);
        test::check (is (level (s), 0.1f), test::fmt ("slot 1 (pre, +6 dB) runs before the fader and slot 0 (post clip) after it: 0.1 (got %f)", (double) level (s)));
        s.tracks[0]->peakL = 0.0f;
        level (s);
        test::check (is (s.tracks[0]->peakL.load(), 0.1f), "the track's meter reads the signal after the post slot: 0.1");
        test::check (s.tracks[0]->chain[0]->plugin == "Test Clip" && s.tracks[0]->chain[1]->plugin == "Test Gain", "the slot numbers do not change");
        const auto r = render (s, "order", err);
        test::check (r.ok && is (r.stems[0].getSample (0, 4196), 0.1f) && is (r.mix.getSample (0, 4196), 0.1f), "the render plays the same 0.1: " + err);
    }

    // 2. sends: pre-fader taps before the post slot, post-fader and the output after it
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (dc ("a", 0.25f), "A", err);
        const int pre = ed.addBusTrack ("Pre", err), post = ed.addBusTrack ("Post", err);
        ed.addPlugin (0, "Test Gain", -1, err);
        boost (s, 0, 0);
        ed.setTrackGain (0, -12.0f, err);
        ed.setTrackSend (0, pre, 0.0f, true, false, err);
        ed.setTrackSend (0, post, 0.0f, false, false, err);
        auto r = render (s, "sends-pre", err);
        test::check (r.ok && is (r.stems[1].getSample (0, 4196), 0.25f * plus6) && is (r.stems[2].getSample (0, 4196), 0.25f * plus6 * fader),
                     "with the slot pre, the pre send carries its +6 dB: " + err);
        ed.setPluginPoint (0, 0, true, err);
        r = render (s, "sends-post", err);
        test::check (r.ok && is (r.stems[1].getSample (0, 4196), 0.25f), "with the slot post, the pre send is the bare 0.25");
        test::check (r.ok && is (r.stems[2].getSample (0, 4196), 0.25f * fader * plus6) && is (r.stems[0].getSample (0, 4196), 0.25f * fader * plus6),
                     "the post send and the output carry the fader and then the slot");
        test::check (is (level (s), 0.25f + 2.0f * 0.25f * fader * plus6), "playback sums the same three");
    }

    // 3. bypass and wet on a post slot
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (dc ("a", 0.25f), "A", err);
        ed.addPlugin (0, "Test Gain", -1, err);
        boost (s, 0, 0);
        ed.setPluginPoint (0, 0, true, err);
        ed.setTrackGain (0, -12.0f, err);
        test::check (s.setPluginWet (0, 0, 0.5f, err) && is (level (s), 0.25f * fader * (0.5f + 0.5f * plus6)), "a post slot at wet 0.5 is half dry, half +6 dB");
        const bool off = ed.bypassPlugin (0, 0, true, err);
        s.requestDelayClear (false);   // as a start does: switched while stopped, it is there at once (bypassFadeChecks)
        test::check (off && is (level (s), 0.25f * fader), "bypassed, it leaves the fader's signal");
        test::check (render (s, "bypassed", err).ok && is (render (s, "bypassed", err).mix.getSample (0, 4196), 0.25f * fader), "in the render too");
    }

    // 4. latency: the pre send stays aligned, the render equals playback, and parallel tracks give the serial bytes
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (makeWav ("insert-impulse.wav", 48000.0, 2, 48000, 0.5f, 0.0, 1000, 32), "A", err);
        const int bus = ed.addBusTrack ("Pre", err);
        ed.addPlugin (0, "Test Delay", -1, err);
        ed.setPluginPoint (0, 0, true, err);
        ed.setTrackGain (0, -12.0f, err);
        ed.setTrackSend (0, bus, 0.0f, true, false, err);
        test::check (s.tracks[0]->latency() == 64 && s.maxLatency() == 64, "the post slot's latency counts as before: 64");
        const auto r = render (s, "aligned", err);
        const float want = 0.5f + 0.5f * fader;
        test::check (r.ok && is (r.mix.getSample (0, 1000), want) && is (r.mix.getSample (0, 936), 0.0f) && is (r.mix.getSample (0, 1064), 0.0f),
                     test::fmt ("render: the pre send and the delayed output land together at sample 1000 (got %f)", r.ok ? (double) r.mix.getSample (0, 1000) : -1.0));
        const auto p = play (s, 4096);
        test::check (is (p.getSample (0, 1064), want) && is (p.getSample (0, 1000), 0.0f), "playback: both land together at 1000 + 64");
        test::check (difference (p, 64, r.mix, 0, 4000) < 1e-6f, "playback equals the render, 64 samples later");
    }
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (makeWav ("insert-sine.wav", 48000.0, 2, 48000, 0.25f, 440.0), "A", err);
        ed.addTrack (makeWav ("insert-sine2.wav", 48000.0, 2, 48000, 0.2f, 1000.0), "B", err);
        const int bus = ed.addBusTrack ("Pre", err);
        ed.addPlugin (0, "Test Delay", -1, err);
        ed.addPlugin (0, "Test Gain", -1, err);
        ed.addPlugin (1, "Test Clip", -1, err);
        ed.addPlugin (bus, "Test Gain", -1, err);
        boost (s, 0, 1);
        boost (s, bus, 0);
        ed.setPluginPoint (0, 0, true, err);
        ed.setPluginPoint (1, 0, true, err);
        ed.setPluginPoint (bus, 0, true, err);
        ed.setTrackGain (0, -12.0f, err);
        ed.setTrackPan (1, 0.5f, err);
        ed.setTrackSend (0, bus, -6.0f, true, false, err);
        ed.setTrackSend (1, bus, -6.0f, false, false, err);
        const auto serial = play (s, 16384);
        const auto rSerial = render (s, "serial", err);
        test::check (rSerial.ok && difference (serial, 64, rSerial.mix, 0, 16000) < 1e-6f, "two tracks and a bus with post slots: playback equals the render: " + err);
        s.setParallelTracks (true);
        const auto parallel = play (s, 16384);
        const auto rParallel = render (s, "parallel", err);
        test::check (s.trackWorkers() > 0 && sameSamples (serial, parallel), "parallel tracks give the serial playback, sample for sample");
        test::check (rParallel.ok && rParallel.mixBytes == rSerial.mixBytes && rParallel.stemBytes == rSerial.stemBytes, "and the same render bytes");
        s.setParallelTracks (false);
    }

    // 5. volume and plugin automation: the fader's signal is timed before the post latency
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (dc ("a", 0.25f), "A", err);
        ed.addPlugin (0, "Test Delay", -1, err);
        ed.addAutomationPoint (0, "volume", 0, olympus::dbToAutoNorm (0.0f), olympus::AutoCurveType::Step, err);
        ed.addAutomationPoint (0, "volume", 24000, olympus::dbToAutoNorm (-100.0f), olympus::AutoCurveType::Step, err);
        const auto before = render (s, "auto-pre", err);
        ed.setPluginPoint (0, 0, true, err);
        const auto after = render (s, "auto-post", err);
        test::check (after.ok && is (after.stems[0].getSample (0, 23999), 0.25f) && is (after.stems[0].getSample (0, 24000), 0.0f),
                     "a volume step at 24000 lands at sample 24000 with a 64-sample post slot");
        test::check (before.ok && before.stemBytes == after.stemBytes, "the same bytes as with the slot pre-fader");
        const auto p = play (s, 25600);
        test::check (is (p.getSample (0, 24063), 0.25f) && is (p.getSample (0, 24064), 0.0f), "playback steps at 24000 + 64");
    }
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (dc ("a", 0.25f), "A", err);
        ed.addPlugin (0, "Test Gain", -1, err);
        ed.setPluginPoint (0, 0, true, err);
        ed.addAutomationPoint (0, "plugin:0:0", 0, 0.625f, olympus::AutoCurveType::Step, err);
        test::check (is (level (s), 0.25f * plus6), "a plugin lane drives a post slot: 0.625 is +6 dB");
    }

    // 6. sidechains: the source is heard after its post slot, and a post slot takes a sidechain
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (dc ("a", 0.25f), "A", err);
        ed.addTrack (dc ("b", 0.125f), "B", err);
        ed.addPlugin (0, "Test Sidechain", -1, err);
        ed.addPlugin (1, "Test Gain", -1, err);
        boost (s, 1, 0);
        ed.setPluginPoint (1, 0, true, err);
        ed.setTrackGain (1, -12.0f, err);
        ed.setSlotSidechain (0, 0, 1, err);
        const float sc = 0.125f * fader * plus6;
        auto r = render (s, "sc-source", err);
        test::check (r.ok && is (r.stems[0].getSample (0, 4196), 0.25f / (1.0f + 10.0f * sc)), "a sidechain reads its source after the fader and the post slot: " + err);
        ed.setPluginPoint (1, 0, false, err);
        ed.setTrackGain (1, 0.0f, err);
        s.tracks[1]->chain[0]->instance->setCurrentProgram (0);
        ed.setPluginPoint (0, 0, true, err);
        ed.setTrackGain (0, -12.0f, err);
        r = render (s, "sc-post", err);
        const float ducked = 0.25f * fader / (1.0f + 10.0f * 0.125f);
        test::check (r.ok && is (r.stems[0].getSample (0, 4196), ducked), "a post slot takes its sidechain: 0.25 x -12 dB ducked by 0.125: " + err);
        test::check (is (level (s), ducked + 0.125f), "and plays it the same");
    }

    // 7. MIDI reaches a post slot, and monitoring runs it in the stopped pass
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (dc ("a", 0.25f), "A", err);
        const int keys = ed.addMidiTrack ("Keys");
        const auto clip = ed.addMidiClip (keys, 0, 48000, "Notes", err);
        ed.addMidiNote (keys, clip.clip, 0.0, 2.0, 60, 100, err);
        ed.addPlugin (keys, "Test Note", -1, err);
        ed.setPluginPoint (keys, 0, true, err);
        ed.setTrackGain (keys, -12.0f, err);
        const auto r = render (s, "midi", err);
        test::check (r.ok && is (r.stems[(size_t) keys].getSample (0, 4196), 0.1f), "the post slot gets the clip's notes and its 0.1 is not faded: " + err);
    }
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (dc ("a", 0.25f), "A", err);
        ed.addPlugin (0, "Test Clip", -1, err);
        ed.setPluginPoint (0, 0, true, err);
        ed.setTrackGain (0, -12.0f, err);
        s.setTrackInput (0, 0, -1, err);
        s.setTrackArm (0, true, err);
        ed.setTrackMonitor (0, olympus::MonitorMode::In, err);
        std::vector<float> live (256, 0.25f);
        const float* byInput[olympus::Recorder::kMaxInputs] {};
        byInput[0] = live.data();
        s.setLiveInputs (byInput, olympus::Recorder::kMaxInputs, 256);
        juce::AudioBuffer<float> block (2, 256);
        s.processMonitoringOnly (block, 0);
        test::check (is (block.getSample (0, 100), 0.25f * fader), test::fmt ("the monitored input goes fader then post clip: 0.25 x -12 dB (got %f)", (double) block.getSample (0, 100)));
    }

    // 8. refusals
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (dc ("a", 0.25f), "A", err);
        ed.addPlugin (0, "Test Gain", -1, err);
        ed.setPluginPoint (0, 0, true, err);
        const auto label = ed.undoLabel();
        err = {};
        test::check (! ed.freezeTrack (0, tempFolder().getChildFile ("insert/frozen.wav"), err) && err.contains ("post-fader") && ! s.tracks[0]->frozen && ed.undoLabel() == label,
                     "freeze of a track with a post-fader slot is refused with the reason: " + err);
        ed.setPluginPoint (0, 0, false, err);
        err = {};
        test::check (ed.freezeTrack (0, tempFolder().getChildFile ("insert/frozen.wav"), err), "pre-fader it freezes: " + err);
        err = {};
        test::check (! ed.setPluginPoint (0, 0, true, err) && err.contains ("frozen") && ! s.tracks[0]->chain[0]->postFader, "a frozen track's slot cannot go post-fader: " + err);
        err = {};
        test::check (! ed.setPluginPoint (0, 3, true, err) && err.contains ("No plugin"), "a slot that is not there is refused");
    }

    // 9. undo, copy, move, the file
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (dc ("a", 0.25f), "A", err);
        ed.addTrack (dc ("b", 0.125f), "B", err);
        ed.addPlugin (0, "Test Gain", -1, err);
        const auto plain = s.toXml (juce::File())->toString();
        test::check (s.toXml (juce::File())->getIntAttribute ("version") == 4 && ! plain.contains ("postFader"), "a project with no post slot is version 4 and has no postFader");
        test::check (ed.setPluginPoint (0, 0, true, err) && ed.undoLabel() == "Plugin post-fader", "setting a point is one named undo step");
        test::check (s.toXml (juce::File())->getIntAttribute ("version") == 11 && s.toXml (juce::File())->toString().contains ("postFader"), "a post slot makes it version 11");
        test::check (ed.undo() && ! s.tracks[0]->chain[0]->postFader && s.toXml (juce::File())->toString() == plain, "undone, the XML is byte for byte what it was");
        test::check (ed.redo() && s.tracks[0]->chain[0]->postFader, "redo sets it again");
        test::check (ed.setPluginPoint (0, 0, true, err) && ed.undo() && ! s.tracks[0]->chain[0]->postFader && ed.redo(), "a set that changes nothing adds no step");
        test::check (ed.copyChain (0, { 1 }, err) && s.tracks[1]->chain[0]->postFader, "copy_chain keeps the point");
        ed.addPlugin (0, "Test Clip", 0, err);
        test::check (! s.tracks[0]->chain[0]->postFader && s.tracks[0]->chain[1]->postFader && ed.movePlugin (0, 1, 0, err) && s.tracks[0]->chain[0]->postFader,
                     "a new plugin is pre, and a moved one keeps its point");
        const auto file = tempFolder().getChildFile ("insert/project.olympus");
        err = {};
        s.save (file, err);
        Session t;
        prepare (t);
        test::check (t.load (file, err) && t.warnings.isEmpty() && t.tracks[0]->chain[0]->postFader && ! t.tracks[0]->chain[1]->postFader && t.tracks[1]->chain[0]->postFader,
                     "the points load as saved: " + err);
    }

    // 10. MCP
    {
        Session s;
        prepare (s);
        Editor ed (s);
        ed.addTrack (dc ("a", 0.25f), "A", err);
        olympus::McpServer server (s);
        const auto call = [&] (const char* tool, const char* args) { return toolCall (server, tool, args); };
        const auto refused = [&] (const char* tool, const char* args, const char* why) {
            const auto r = call (tool, args);
            return (bool) r["isError"] && toolText (r).contains (why);
        };
        const auto added = call ("add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\",\"point\":\"post\"}");
        test::check (! (bool) added["isError"] && s.tracks[0]->chain[0]->postFader && toolJson (added)["tracks"][0]["chain"][0]["point"].toString() == "post",
                     "add_plugin takes a point, and describe() reports it");
        test::check (! (bool) call ("undo", "{}")["isError"] && s.tracks[0]->chain.empty(), "one undo takes back the added post plugin");
        const auto plain = call ("add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\"}");
        test::check (toolJson (plain)["tracks"][0]["chain"][0]["point"].toString() == "pre", "without a point a plugin is pre");
        const auto set = call ("set_plugin_point", "{\"track\":0,\"slot\":0,\"point\":\"post\"}");
        test::check (! (bool) set["isError"] && s.tracks[0]->chain[0]->postFader, "set_plugin_point sets post");
        test::check (! (bool) call ("undo", "{}")["isError"] && ! s.tracks[0]->chain[0]->postFader && ! (bool) call ("redo", "{}")["isError"] && s.tracks[0]->chain[0]->postFader,
                     "as one undo step");
        test::check (refused ("set_track", "{\"track\":0,\"frozen\":true,\"outputTrack\":-1}", "post-fader") && ! s.tracks[0]->frozen, "set_track frozen is refused with a post slot");
        test::check (refused ("set_plugin_point", "{\"track\":\"master\",\"slot\":0,\"point\":\"post\"}", "master")
                         && refused ("add_plugin", "{\"track\":\"master\",\"plugin\":\"Test Gain\",\"point\":\"post\"}", "master") && s.masterChain.empty(),
                     "the master chain is refused, by set_plugin_point and add_plugin");
        test::check (refused ("set_plugin_point", "{\"track\":0,\"slot\":0,\"point\":\"mid\"}", "'point'") && refused ("set_plugin_point", "{\"track\":0,\"slot\":0}", "'point'")
                         && refused ("add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\",\"point\":1}", "'point'") && s.tracks[0]->chain.size() == 1,
                     "a point other than pre or post is refused and nothing is added");
        test::check (refused ("set_plugin_point", "{\"track\":0,\"slot\":\"instrument\",\"point\":\"post\"}", "instrument"), "an instrument is always pre-fader");
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":101,\"method\":\"tools/list\"}", req);
        const auto tools = server.handle (req)["result"]["tools"];
        test::check (tools.getArray() != nullptr && tools.getArray()->size() == test::kToolCount, "the server lists all its tools");
    }
}
