// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "InsertPointTests.h"

// [139] Sidechain timing: a slot keyed from another track hears the key in time with its own audio, whichever of the two is later, in a render and live.
namespace sidechaintiming
{
inline constexpr int kStepAt = 4800;

// 0 before kStepAt, 0.5 from it on.
inline juce::File step()
{
    juce::AudioBuffer<float> b (2, 48000);
    b.clear();
    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill (b.getWritePointer (ch, kStepAt), 0.5f, b.getNumSamples() - kStepAt);
    auto file = tempFolder().getChildFile ("sidechain-step.wav");
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
    writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return file;
}

struct Case
{
    const char* what;
    juce::StringArray audio, key;   // the chains of the keyed track (or its bus) and of the key's track
    int slot;                       // the keyed slot
    bool post, bus;                 // the keyed slot is after the fader; it is on a bus the track feeds
    int latency;                    // the session's
};
} // namespace sidechaintiming

inline void sidechainTimingChecks()
{
    using namespace sidechaintiming;
    std::printf ("[139] Sidechain timing: the key arrives with the audio, the later of the two waited for, in a render and live, before and after the fader and on a bus; no latency, no wait\n");
    tempFolder().getChildFile ("insert").createDirectory();
    const Case cases[] = {
        { "the key is later", { "Test Sidechain" }, { "Test Delay" }, 0, false, false, 64 },
        { "the audio is later", { "Test Delay", "Test Sidechain" }, {}, 1, false, false, 64 },
        { "the audio is later than a late key", { "Test Delay", "Test Delay", "Test Sidechain", "Test Delay" }, { "Test Delay" }, 2, false, false, 192 },
        { "the key is later, after the fader", { "Test Gain", "Test Sidechain" }, { "Test Delay" }, 1, true, false, 64 },
        { "the key is later, on a bus", { "Test Sidechain" }, { "Test Delay" }, 0, false, true, 64 },
        { "no latency", { "Test Sidechain" }, {}, 0, false, false, 0 },
    };
    int number = 0;
    for (const auto& c : cases)
    {
        Session s;
        insertcheck::prepare (s);
        juce::String err;
        s.addTrack (insertcheck::dc ("sc-a", 0.25f), "A", err);
        s.addTrack (step(), "Key", err);
        const int on = c.bus ? s.addBusTrack ("Bus", err) : 0;
        if (c.bus) s.setTrackOutput (0, on, err);
        bool built = s.setChain (on, c.audio, err) && (c.key.isEmpty() || s.setChain (1, c.key, err));
        built = built && s.setSlotSidechain (on, c.slot, 1, err) && (! c.post || s.setPluginPoint (on, c.slot, true, err));
        test::check (built && s.maxLatency() == c.latency, test::fmt ("%s: the session is %d late: ", c.what, s.maxLatency()) + err.toStdString());

        const auto r = insertcheck::render (s, "timing-" + juce::String (number++), err);
        const auto& stem = r.stems[(size_t) on];
        int wrong = 0, first = -1;
        for (int i = 0; r.ok && i < stem.getNumSamples(); ++i)
            if (! insertcheck::is (stem.getSample (0, i), i < kStepAt ? 0.25f : 0.25f / 6.0f) && ++wrong == 1) first = i;
        test::check (r.ok && wrong == 0, test::fmt ("%s: the ducking begins on the key's own sample (%d samples off, the first at %d)", c.what, wrong, first));
        if (c.latency > 0) checkRouteParity (s, "sidechain-" + juce::String (number), c.what);
        else test::check (s.tracks[0]->chain[0]->audioDelay.delay() == 0 && s.tracks[0]->chain[0]->keyDelay.delay() == 0, "with no latency neither waits");
    }

    // a wait for a key is in what the track reports; a freeze plays the key, from its start and not from what was played last
    {
        Session z;
        insertcheck::prepare (z);
        juce::String e;
        z.addTrack (insertcheck::dc ("sc-a", 0.25f), "A", e);
        z.addTrack (step(), "Key", e);
        z.setChain (0, { "Test Sidechain" }, e);
        z.setChain (1, { "Test Delay" }, e);
        z.setSlotSidechain (0, 0, 1, e);
        test::check (z.tracks[0]->latency() == 0 && z.tracks[0]->delayWithKeys() == 64 && (int) z.describe()["tracks"][0]["latency_samples"] == 64, "a track that waits 64 samples for its key says so");
        juce::AudioBuffer<float> live (2, 512);
        for (int b = 0; b < 20; ++b) z.processBlock (live, (juce::int64) b * 512);   // ends where the key sounds
        const bool ok = z.freezeTrack (0, tempFolder().getChildFile ("sidechain-frozen.wav"), e);
        const auto ducked = [] (const Session& of, int from)   // the samples that are not 0.25 before `from` and a sixth of it after
        {
            int wrong = 0;
            const auto& a = *of.tracks[0]->frozenAudio;
            for (int i = 0; i < 48000; ++i) wrong += insertcheck::is (a.getSample (0, i), i < from ? 0.25f : 0.25f / 6.0f) ? 0 : 1;
            return wrong;
        };
        test::check (ok && ducked (z, kStepAt) == 0, "a frozen track keeps its ducking, on the key's own sample: " + e.toStdString());

        // the key through a bus and a second key: all that feeds it plays; the solo of the frozen track is not a part of the mix; a muted key is
        const auto again = [&] (const char* what, int from)
        {
            z.unfreezeTrack (0, e);
            const bool froze = z.freezeTrack (0, tempFolder().getChildFile ("sidechain-frozen.wav"), e);
            test::check (froze && ducked (z, from) == 0, std::string (what) + ": " + e.toStdString());
        };
        z.unfreezeTrack (0, e);
        const int bus = z.addBusTrack ("Keys", e);
        z.setTrackOutput (1, bus, e);
        z.setChain (bus, { "Test Delay" }, e);
        z.setSlotSidechain (0, 0, bus, e);
        again ("a key that comes through a bus is in the frozen audio", kStepAt);
        z.tracks[0]->solo = true;
        again ("a track that is soloed while it is frozen keeps its ducking", kStepAt);
        test::check (z.tracks[0]->solo, "and its solo");
        z.tracks[0]->solo = false;
        z.tracks[1]->mute = true;
        again ("a muted source gives no key, as in the mix", 48000);
        z.tracks[1]->mute = false;
        z.setTrackOutput (1, -1, e);
        z.setTrackSend (1, bus, 0.0f, false, false, e);
        again ("a source that reaches the key's bus by a send", kStepAt);

        // the server follows no latency change by itself, so a freeze may be the first to meet it
        z.unfreezeTrack (0, e);
        dynamic_cast<test::GainPlugin*> (z.tracks[(size_t) bus]->chain[0]->instance.get())->changeLatency (200);
        const bool froze = z.freezeTrack (0, tempFolder().getChildFile ("sidechain-frozen.wav"), e);
        test::check (froze && ducked (z, kStepAt) == 0, "a latency that changed just before the freeze moves nothing: " + e.toStdString());
    }

    // moving the keyed plugin before the late one moves the wait with it
    Session s;
    insertcheck::prepare (s);
    juce::String err;
    s.addTrack (insertcheck::dc ("sc-a", 0.25f), "A", err);
    s.addTrack (step(), "Key", err);
    s.setChain (0, { "Test Delay", "Test Sidechain" }, err);
    s.setSlotSidechain (0, 1, 1, err);
    const int before = s.tracks[0]->chain[1]->keyDelay.delay();
    test::check (s.movePlugin (0, 1, 0, err) && before == 64 && s.tracks[0]->chain[0]->keyDelay.delay() == 0, "a keyed plugin moved before the late one waits no more");
    s.movePlugin (0, 0, 1, err);
    s.prepare (false);
    juce::AudioBuffer<float> live (2, 37);
    s.processBlock (live, 0);
    allocationProbe::allocations = 0;
    allocationProbe::counting = true;
    for (int b = 1; b <= 50; ++b) s.processBlock (live, (juce::int64) b * 37);
    allocationProbe::counting = false;
    test::check (allocationProbe::allocations == 0, "a waiting key allocates nothing on the audio thread");
}
