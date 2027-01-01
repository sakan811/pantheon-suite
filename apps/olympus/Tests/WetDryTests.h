// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "SidechainTimingTests.h"

// [141] Wet and dry in time: a plugin that is late and mixed below 100 % is blended with the dry signal of the same moment, on every chain, in a render and live.
namespace wetdry
{
// A step through "Test Delay" (64 samples late, else unchanged) at any wet is the step itself: a dry that did not wait would make a stair.
inline std::pair<int, int> offStep (const juce::AudioBuffer<float>& b, int stepAt)
{
    int wrong = 0, first = -1;
    for (int i = 0; i < b.getNumSamples(); ++i)
        if (! insertcheck::is (b.getSample (0, i), i < stepAt ? 0.0f : 0.5f) && ++wrong == 1) first = i;
    return { wrong, first };
}
} // namespace wetdry

inline void wetDryChecks()
{
    using namespace wetdry;
    using sidechaintiming::kStepAt;
    std::printf ("[141] Wet and dry in time: a late plugin below 100 %% wet is blended with the dry signal of the same moment, before and after the fader, on a bus, the master and the monitor chain, in a render and live\n");
    tempFolder().getChildFile ("insert").createDirectory();
    juce::String err;
    const auto good = [] (const char* what, std::pair<int, int> off) { test::check (off.first == 0, test::fmt ("%s: the blend is the step itself (%d samples off, the first at %d)", what, off.first, off.second)); };

    for (const bool post : { false, true })
        for (const bool bus : { false, true })
        {
            Session s;
            insertcheck::prepare (s);
            s.addTrack (sidechaintiming::step(), "A", err);
            const int on = bus ? s.addBusTrack ("Bus", err) : 0;
            if (bus) s.setTrackOutput (0, on, err);
            const auto what = juce::String (post ? "after" : "before") + " the fader, on a " + (bus ? "bus" : "track");
            const bool built = s.setChain (on, { "Test Delay", "Test Delay" }, err) && s.setPluginWet (on, 0, 0.5f, err) && s.setPluginWet (on, 1, 0.25f, err) && (! post || s.setPluginPoint (on, 1, true, err));
            const auto r = insertcheck::render (s, "wet-" + juce::String ((int) post) + juce::String ((int) bus), err);
            test::check (built && r.ok && s.maxLatency() == 128, what + ": built and rendered " + err);
            if (r.ok) good (what.toRawUTF8(), offStep (r.stems[(size_t) on], kStepAt));
            checkRouteParity (s, "wet-" + juce::String ((int) post) + juce::String ((int) bus), what.toStdString());
        }

    // the master and the monitor chain have no track to set their lines
    {
        Session s;
        insertcheck::prepare (s);
        s.addTrack (sidechaintiming::step(), "A", err);
        const bool built = s.setMasterChain ({ "Test Delay" }, err) && s.setPluginWet (-2, 0, 0.5f, err);
        const auto r = insertcheck::render (s, "wet-master", err);
        test::check (built && r.ok, "a master plugin at wet 0.5 renders: " + err);
        if (r.ok) good ("the master chain, rendered", offStep (r.mix, kStepAt));
        s.prepare (false);
        good ("the master chain, live", offStep (insertcheck::play (s, 9600), kStepAt + 64));
        s.bypassMasterPlugin (0, true, err);
        s.updateLatencies();   // as any other edit does while it is bypassed
        s.bypassMasterPlugin (0, false, err);
        test::check (s.masterChain[0]->dryDelay.delay() == 64, "a master plugin switched on again has its dry wait again");
    }
    {
        Session s;
        insertcheck::prepare (s);
        s.addTrack (sidechaintiming::step(), "A", err);
        s.prepare (false);
        s.addMonitorPlugin ("Test Delay", -1, err);
        s.setPluginWet (-1, 0, 0.5f, err);
        const auto monitored = [&]
        {
            auto b = insertcheck::play (s, 9600);
            s.processMonitor (b);
            return b;
        };
        good ("the monitor chain", offStep (monitored(), kStepAt + 64));
        // the chain read from its file
        const auto file = tempFolder().getChildFile ("wet-monitor.xml");
        juce::StringArray problems;
        test::check (s.saveMonitor (file, err) && s.loadMonitor (file, problems), "the monitor chain is saved and read: " + err);
        good ("the monitor chain read again", offStep (monitored(), kStepAt + 64));
        s.setMonitorPluginBypass (0, true, err);
        s.settleMonitor();   // as a start does: switched while stopped, it is there at once (bypassFadeChecks)
        good ("the monitor plugin bypassed", offStep (monitored(), kStepAt));
    }

    // a wet turned down while it plays finds its dry there; a latency that changes is followed; nothing is allocated
    Session s;
    insertcheck::prepare (s);
    s.addTrack (insertcheck::dc ("wet-dc", 0.25f), "A", err);
    s.setChain (0, { "Test Delay" }, err);
    s.prepare (false);
    juce::AudioBuffer<float> live (2, 512);
    s.processBlock (live, 0);
    s.setPluginWet (0, 0, 0.3f, err);
    allocationProbe::allocations = 0;
    allocationProbe::counting = true;
    s.processBlock (live, 512);
    allocationProbe::counting = false;
    test::check (allocationProbe::allocations == 0, "a waiting dry signal allocates nothing on the audio thread");
    test::check (live.getMagnitude (0, 0, 512) < 0.25001f && juce::FloatVectorOperations::findMinimum (live.getReadPointer (0), 512) > 0.24999f, "wet turned down while playing leaves no gap in the dry signal");
    auto* late = dynamic_cast<test::GainPlugin*> (s.tracks[0]->chain[0]->instance.get());
    late->changeLatency (200);
    s.updateLatencies();
    test::check (s.tracks[0]->chain[0]->dryDelay.delay() == 200, "the dry signal follows a latency that changes");
}
