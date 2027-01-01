// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// What the other routes do when one plugin's latency comes or goes while the session plays (DelayLine::setDelay): a track's main output, its
// send, a key's wait and the metronome go on without a gap or a step, and end in time.

#include "InsertPointTests.h"

namespace compensationcheck
{
// "Silent" holds a late plugin and feeds the bus, so "Heard" waits for it on its main output and on its send to the bus.
inline void build (olympus::Session& s, const juce::File& heard, int latency, juce::String& err)
{
    test::addTestPlugins (s.catalog);
    s.addTrack (insertcheck::dc ("comp-silent", 0.0f), "Silent", err);
    s.addTrack (heard, "Heard", err);
    const int bus = s.addBusTrack ("Bus", err);
    test::check (bus == 2 && s.setTrackOutput (0, bus, err) && s.setTrackSend (1, bus, -6.0f, false, false, err) && s.addPlugin (0, "Test Delay", -1, err),
                 "a late track beside one with a send: " + err);
    if (auto* late = dynamic_cast<test::GainPlugin*> (s.tracks[0]->chain[0]->instance.get()))
        late->changeLatency (latency);
    s.updateLatencies();
}

inline std::vector<float> play (olympus::Session& s, const std::vector<std::pair<int, bool>>& switches, int blocks)
{
    std::vector<float> heard;
    juce::String err;
    for (int b = 0; b < blocks; ++b)
    {
        for (const auto& [at, off] : switches)
            if (at == b) s.setBypass (0, 0, off, err);
        juce::AudioBuffer<float> out (2, 300);
        s.processBlock (out, b * 300);
        heard.insert (heard.end(), out.getReadPointer (0), out.getReadPointer (0) + 300);
    }
    return heard;
}

// The smallest and largest value from sample `from` on, and the largest step between two samples.
struct Shape { float low = 1.0e9f, high = -1.0e9f, step = 0.0f; };
inline Shape shapeOf (const std::vector<float>& v, size_t from, size_t to)
{
    Shape r;
    for (size_t i = from; i < to; ++i)
    {
        r.low = juce::jmin (r.low, v[i]);
        r.high = juce::jmax (r.high, v[i]);
        r.step = juce::jmax (r.step, std::abs (v[i] - v[i - 1]));
    }
    return r;
}
}

inline void compensationFadeChecks()
{
    std::printf ("[30c] A late plugin switched off and on while it plays: the other tracks' outputs, sends and sidechain keys and the metronome go on without a gap or a step, and in time\n");
    using namespace compensationcheck;
    juce::String err;
    const auto level = insertcheck::dc ("comp-level", 0.25f);
    const auto sine = makeWav ("comp-sine.wav", 48000.0, 2, 96000, 0.25f, 100.0);
    const float sum = 0.25f * (1.0f + juce::Decibels::decibelsToGain (-6.0f));   // the output and the send

    for (const int latency : { 64, 2000 })
    {
        const juce::String name = juce::String (latency) + " samples late";
        // a constant shows every gap. Off, on, and quickly off, on and off again inside one crossover
        {
            olympus::Session s;
            build (s, level, latency, err);
            const auto v = play (s, { { 20, true }, { 50, false }, { 80, true }, { 81, false }, { 82, true }, { 110, false }, { 111, true }, { 112, false } }, 150);
            const auto shape = shapeOf (v, 3000, v.size());
            test::check (std::abs (shape.low - sum) < 1.0e-4f && std::abs (shape.high - sum) < 1.0e-4f,
                         name + ", a constant stays: " + juce::String (shape.low) + " to " + juce::String (shape.high) + " of " + juce::String (sum));
        }
        // a sine shows every step, and where it lies afterwards
        {
            olympus::Session s, still, without;
            build (s, sine, latency, err);
            build (still, sine, latency, err);
            build (without, sine, latency, err);
            const auto v = play (s, { { 41, true }, { 91, false } }, 140);
            const auto late = play (still, {}, 140);
            const auto now = play (without, { { 0, true } }, 140);
            const auto own = shapeOf (late, 6000, late.size());
            const auto shape = shapeOf (v, 6000, v.size());
            test::check (shape.step < own.step * 1.5f, name + ", no step: " + juce::String (shape.step) + " beside the sine's own " + juce::String (own.step));
            float offBy = 0.0f, onBy = 0.0f;
            for (size_t i = 80 * 300; i < 90 * 300; ++i) offBy = juce::jmax (offBy, std::abs (v[i] - now[i]));
            for (size_t i = 130 * 300; i < v.size(); ++i) onBy = juce::jmax (onBy, std::abs (v[i] - late[i]));
            test::check (offBy == 0.0f && onBy == 0.0f, name + ", then sample for sample as one never switched: " + juce::String (offBy) + ", " + juce::String (onBy));
        }
    }

    // the metronome waits for the longest route: switched on in the middle of a click, the click goes on
    {
        const auto clicks = [&err] (const std::vector<std::pair<int, bool>>& switches)
        {
            olympus::Session s;
            build (s, insertcheck::dc ("comp-silent", 0.0f), 64, err);
            s.metronomeOn = true;
            return play (s, switches, 90);
        };
        const auto off = clicks ({ { 0, true } });
        const auto on = clicks ({ { 0, true }, { 81, false } });   // the beat is at 24000 (120 bpm), the switch 300 samples into its click
        const auto shape = shapeOf (on, 24300, 24364);
        test::check (shape.high - shape.low > 0.02f && std::equal (on.begin(), on.begin() + 24364, off.begin()),
                     "a click goes on where the plugin is switched on: " + juce::String (shape.high - shape.low));
    }

    // a key waits for the late plugin before the keyed one, or the audio for a late key: both go on when the late plugin is switched
    for (const bool lateKey : { false, true })
    {
        const juce::String name = lateKey ? "the audio waiting for a late key" : "a key waiting for late audio";
        olympus::Session s;
        insertcheck::prepare (s);
        s.addTrack (insertcheck::dc ("comp-level", 0.25f), "Audio", err);
        s.addTrack (insertcheck::dc ("comp-key", 0.5f), "Key", err);
        s.addTrack (insertcheck::dc ("comp-silent", 0.0f), "Silent", err);
        const int late = lateKey ? 1 : 0, keyed = lateKey ? 0 : 1;
        const bool built = lateKey ? s.setChain (1, { "Test Delay" }, err) && s.setChain (0, { "Test Sidechain" }, err)
                                   : s.setChain (0, { "Test Delay", "Test Sidechain" }, err);
        test::check (built && s.setSlotSidechain (0, keyed, 1, err), name + ": " + err);
        const auto& slot = *s.tracks[0]->chain[(size_t) keyed];
        test::check ((lateKey ? slot.audioDelay : slot.keyDelay).delay() == 64, name + ", 64 samples");
        juce::int64 pos = 0;
        const auto next = [&s, &pos] (int blocks)
        {
            std::vector<float> v;
            for (int b = 0; b < blocks; ++b, pos += 300)
            {
                juce::AudioBuffer<float> out (2, 300);
                s.processBlock (out, pos);
                v.insert (v.end(), out.getReadPointer (0), out.getReadPointer (0) + 300);
            }
            return v;
        };
        next (10);
        const float usual = next (1).back();
        bool same = true;
        for (const bool off : { true, false })
        {
            s.setBypass (late, 0, off, err);
            for (const float v : next (20)) same = same && std::abs (v - usual) < 1.0e-5f;
        }
        test::check (same, name + ": a ducked constant stays " + juce::String (usual));
        if (lateKey)
            continue;
        // taken away and chosen again, a key brings nothing of what it held before
        s.setSlotSidechain (0, keyed, -1, err);
        next (5);
        const float open = next (1).back();
        s.setSlotSidechain (0, keyed, 2, err);
        bool old = false;
        for (const float v : next (2)) old = old || std::abs (v - open) > 1.0e-5f;
        test::check (std::abs (open - usual) > 0.01f && ! old, "a silent key after another one ducks nothing: " + juce::String (open));
    }

    // a latency that changes while stopped: at the start the dry signal is at it at once, and holds nothing from before the stop
    {
        olympus::Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (level, "Half wet", err);
        test::check (s.setChain (0, { "Test Delay" }, err) && s.setPluginWet (0, 0, 0.5f, err), "a late plugin at wet 0.5: " + err);
        play (s, {}, 10);
        dynamic_cast<test::GainPlugin*> (s.tracks[0]->chain[0]->instance.get())->changeLatency (200);
        s.updateLatencies();
        s.requestDelayClear (true);
        const auto v = play (s, {}, 4);
        int wrong = 0;
        for (size_t i = 0; i < v.size(); ++i) wrong += std::abs (v[i] - (i < 200 ? 0.0f : 0.25f)) > 1.0e-5f ? 1 : 0;
        test::check (wrong == 0, "started again, dry and wet come in together: " + juce::String (wrong) + " samples off");
    }

    // the line by itself: nothing allocated while it crosses over, a change in the middle of a crossover too; cleared, it is at its delay at once
    {
        DelayLine line;
        juce::AudioBuffer<float> in (2, 100), out (2, 100);
        for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill (in.getWritePointer (ch), 1.0f, 100);
        float low = 1.0f, high = 1.0f;
        int made = 0;
        const int delays[] = { 30, 700, 0, 5, 300, 299, 0 };
        for (int b = 0; b < 140; ++b)
        {
            if (b > 0 && b < 120 && b % 3 == 0) line.setDelay (delays[(b / 3) % 7]);
            out.clear();
            allocationProbe::allocations = 0;
            allocationProbe::counting = true;
            line.pushAndAdd (in, 100, out, 0, 2, 1.0f);
            allocationProbe::counting = false;
            made += (int) allocationProbe::allocations;
            const auto range = out.findMinMax (1, 0, 100);
            low = juce::jmin (low, range.getStart());
            high = juce::jmax (high, range.getEnd());
        }
        test::check (made == 0 && std::abs (low - 1.0f) < 1.0e-5f && std::abs (high - 1.0f) < 1.0e-5f,
                     "delays that change every 300 samples: " + juce::String (low) + " to " + juce::String (high) + ", allocations " + juce::String (made));
        line.setDelay (40);
        line.clear();
        out.clear();
        line.pushAndAdd (in, 100, out, 0, 2, 1.0f);
        test::check (out.getSample (0, 39) == 0.0f && out.getSample (0, 40) == 1.0f, "cleared, it starts silent at its new delay");
    }
}

inline void unfreezeFadeChecks()
{
    std::printf ("[30d] A track with a late plugin unfrozen while the session plays: the other track's output and send go on without a gap, and a track without latency goes on itself\n");
    using namespace compensationcheck;
    juce::String err;
    const auto level = insertcheck::dc ("comp-level", 0.25f);
    const float sum = 0.25f * (1.0f + juce::Decibels::decibelsToGain (-6.0f));
    const auto unfrozenAt20 = [&err] (olympus::Session& s, int track)
    {
        std::vector<float> v;
        for (int b = 0; b < 60; ++b)
        {
            if (b == 20) test::check (s.unfreezeTrack (track, err), "unfrozen: " + err);
            juce::AudioBuffer<float> out (2, 300);
            s.processBlock (out, b * 300);
            v.insert (v.end(), out.getReadPointer (0), out.getReadPointer (0) + 300);
        }
        return v;
    };
    for (const int latency : { 64, 2000 })
    {
        olympus::Session s;
        build (s, level, latency, err);
        test::check (s.freezeTrack (0, tempFolder().getChildFile ("comp-frozen-" + juce::String (latency) + ".wav"), err) && s.tracks[1]->mainDelay.delay() == 0, "frozen, the late track is not late: " + err);
        const auto v = unfrozenAt20 (s, 0);
        const auto shape = shapeOf (v, 3000, v.size());
        test::check (s.tracks[1]->mainDelay.delay() == latency && std::abs (shape.low - sum) < 1.0e-4f && std::abs (shape.high - sum) < 1.0e-4f,
                     juce::String (latency) + " samples late, the other track stays: " + juce::String (shape.low) + " to " + juce::String (shape.high) + " of " + juce::String (sum));
    }
    {
        olympus::Session s;
        build (s, level, 64, err);
        test::check (s.addPlugin (1, "Test Gain", -1, err) && s.freezeTrack (1, tempFolder().getChildFile ("comp-frozen-own.wav"), err), "the waiting track itself is frozen: " + err);
        const auto v = unfrozenAt20 (s, 1);
        const auto shape = shapeOf (v, 3000, v.size());
        test::check (std::abs (shape.low - sum) < 1.0e-4f && std::abs (shape.high - sum) < 1.0e-4f, "it goes on: " + juce::String (shape.low) + " to " + juce::String (shape.high));
    }
    // blocks that play while a freeze reads its file back leave audio in the track's plugins: unfrozen, none of it is heard, stopped or rolling,
    // and a latency that changed meanwhile has the dry signal in time at once
    for (const int latency : { 64, 200 })
        for (const bool stopped : { true, false })
        {
            olympus::Session s;
            test::addTestPlugins (s.catalog);
            s.addTrack (level, "Half wet", err);
            test::check (s.setChain (0, { "Test Delay" }, err) && s.setPluginWet (0, 0, 0.5f, err)
                             && s.freezeTrack (0, tempFolder().getChildFile ("comp-frozen-wet.wav"), err), "a late plugin at wet 0.5, frozen: " + err);
            auto& slot = *s.tracks[0]->chain[0];
            juce::AudioBuffer<float> old (2, 300);
            const auto fill = [&old] { for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill (old.getWritePointer (ch), 1.0f, 300); };
            fill();
            slot.dryDelay.delayInPlace (old, 300);
            if (latency != 64)
            {
                dynamic_cast<test::GainPlugin*> (slot.instance.get())->changeLatency (latency);
                s.updateLatencies();
            }
            fill();
            juce::MidiBuffer none;
            slot.instance->processBlock (old, none);
            test::check (s.unfreezeTrack (0, err), "unfrozen: " + err);
            if (stopped) s.requestDelayClear (true);
            const auto v = play (s, {}, 4);
            int wrong = 0;
            for (size_t i = 0; i < v.size(); ++i) wrong += std::abs (v[i] - ((int) i < latency ? 0.0f : 0.25f)) > 1.0e-5f ? 1 : 0;
            test::check (wrong == 0, juce::String (latency) + " samples late, " + (stopped ? "stopped" : "rolling") + ": nothing old is heard (" + juce::String (wrong) + " samples off)");
        }
}
