// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Automation curves and modes, the tempo map and beat locks.

#include "../Support.h"

void automationCurvesChecks()
{
    std::printf ("[60] Automation curves\n");
    const auto dir = tempFolder().getChildFile ("automation-60");
    dir.deleteRecursively();
    dir.createDirectory();

    // 1. AutoNorm <-> dB conversion and AutomationLane::evaluateAt (Linear, Step, Smooth)
    test::check (std::abs (autoNormToDb (dbToAutoNorm (-100.0f)) - (-100.0f)) < 1e-4f
                 && std::abs (autoNormToDb (dbToAutoNorm (0.0f)) - 0.0f) < 1e-4f
                 && std::abs (autoNormToDb (dbToAutoNorm (12.0f)) - 12.0f) < 1e-4f,
                 "autoNormToDb / dbToAutoNorm round-trip at -100, 0, +12 dB");

    {
        AutomationLane emptyLane;
        test::check (emptyLane.evaluateAt (0) == 0.0f, "empty lane evaluates to 0");

        AutomationLane single;
        single.points = { { 500, 0.7f, AutoCurveType::Linear } };
        test::check (std::abs (single.evaluateAt (0) - 0.7f) < 1e-6f
                     && std::abs (single.evaluateAt (1000) - 0.7f) < 1e-6f,
                     "single-point lane clamps constant before and after");

        AutomationLane lin;
        lin.points = { { 0, 0.2f, AutoCurveType::Linear }, { 100, 0.8f, AutoCurveType::Linear } };
        test::check (std::abs (lin.evaluateAt (-10) - 0.2f) < 1e-6f
                     && std::abs (lin.evaluateAt (50) - 0.5f) < 1e-6f
                     && std::abs (lin.evaluateAt (200) - 0.8f) < 1e-6f,
                     "Linear curve interpolates linearly and clamps endpoints");

        AutomationLane step;
        step.points = { { 0, 0.2f, AutoCurveType::Step }, { 100, 0.8f, AutoCurveType::Linear } };
        test::check (std::abs (step.evaluateAt (0) - 0.2f) < 1e-6f
                     && std::abs (step.evaluateAt (99) - 0.2f) < 1e-6f
                     && std::abs (step.evaluateAt (100) - 0.8f) < 1e-6f,
                     "Step curve holds p0 value until p1");

        AutomationLane smooth;
        smooth.points = { { 0, 0.0f, AutoCurveType::Smooth }, { 100, 1.0f, AutoCurveType::Linear } };
        test::check (std::abs (smooth.evaluateAt (25) - 0.15625f) < 1e-5f
                     && std::abs (smooth.evaluateAt (50) - 0.5f) < 1e-5f
                     && std::abs (smooth.evaluateAt (75) - 0.84375f) < 1e-5f,
                     "Smooth curve follows hermite t*t*(3-2*t)");
    }

    // 2. Per-sample volume & pan ramping in processBlock + plugin parameter automation in runChain
    {
        auto dcWav = dir.getChildFile ("dc.wav");
        {
            juce::AudioBuffer<float> b (2, 2048);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 2048; ++i)
                    b.setSample (ch, i, 0.5f);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream (dcWav.createOutputStream());
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
            writer->writeFromAudioSampleBuffer (b, 0, 2048);
        }

        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (dcWav, "Auto", err), "add track for automation audio test");

        // Volume ramp from -20 dB at 0 to 0 dB at 511
        test::check (ed.addAutomationPoint (0, "volume", 0, dbToAutoNorm (-20.0f), AutoCurveType::Linear, err) == 0, "add vol start");
        test::check (ed.addAutomationPoint (0, "volume", 511, dbToAutoNorm (0.0f), AutoCurveType::Linear, err) == 1, "add vol end");

        juce::AudioBuffer<float> out (2, 512);
        s.processBlock (out, 0);
        const float s0 = out.getSample (0, 0);
        const float sMid = out.getSample (0, 255);
        const float sEnd = out.getSample (0, 511);
        bool monotonic = true;
        for (int i = 1; i < 512; ++i)
            if (out.getSample (0, i) <= out.getSample (0, i - 1)) { monotonic = false; break; }
        test::check (std::abs (s0 - 0.05f) < 0.002f && std::abs (sEnd - 0.5f) < 0.002f && sMid > s0 && sMid < sEnd && monotonic,
                     "per-sample volume ramping across 512 samples is smooth and monotonic");

        // Pan ramp from hard left (0.0) at 0 to hard right (1.0) at 511
        test::check (ed.addAutomationPoint (0, "pan", 0, 0.0f, AutoCurveType::Linear, err) == 0, "add pan left");
        test::check (ed.addAutomationPoint (0, "pan", 511, 1.0f, AutoCurveType::Linear, err) == 1, "add pan right");
        s.processBlock (out, 0);
        test::check (out.getSample (0, 0) > 0.04f && std::abs (out.getSample (1, 0)) < 1e-6f
                     && std::abs (out.getSample (0, 511)) < 1e-6f && out.getSample (1, 511) > 0.45f,
                     "per-sample pan ramping sweeps hard left to hard right");

        // Plugin parameter automation
        test::check (s.addPlugin (0, "Test Gain", -1, err), "add Test Gain for plugin automation");
        test::check (ed.addAutomationPoint (0, "plugin:0:0", 0, 0.25f, AutoCurveType::Linear, err) == 0, "add plugin start");
        test::check (ed.addAutomationPoint (0, "plugin:0:0", 512, 0.75f, AutoCurveType::Linear, err) == 1, "add plugin end");
        s.processBlock (out, 512);
        const float pVal = s.tracks[0]->chain[0]->instance->getParameters()[0]->getValue();
        test::check (std::abs (pVal - 0.75f) < 1e-4f, "runChain applies plugin parameter automation at block start");
    }

    // 3. Editor CRUD, validation, Gesture undo/redo, XML v3 round-trip, and adoptRate scaling
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        const auto wav = makeWav ("auto-crud.wav", 48000.0, 2, 48000, 0.5f, 440.0);
        test::check (s.addTrack (wav, "Lead", err), "add track");
        test::check (s.addPlugin (0, "Test Gain", -1, err), "add plugin");

        // Validation guards
        test::check (ed.addAutomationPoint (0, "bad_target", 0, 0.5f, AutoCurveType::Linear, err) < 0, "reject invalid targetId");
        test::check (ed.addAutomationPoint (0, "volume", 0, std::numeric_limits<float>::quiet_NaN(), AutoCurveType::Linear, err) < 0, "reject NaN value");
        test::check (! ed.moveAutomationPoint (0, "volume", 0, 100, 0.5f, err), "reject move on missing lane/point");
        test::check (! ed.deleteAutomationPoint (9, "volume", 0, err), "reject invalid track");

        // CRUD + Gesture undo/redo
        test::check (ed.addAutomationPoint (0, "volume", 0, 0.5f, AutoCurveType::Linear, err) == 0, "add point 0");
        test::check (ed.addAutomationPoint (0, "volume", 1000, 0.9f, AutoCurveType::Linear, err) == 1, "add point 1");
        {
            Editor::Gesture g (ed, "Drag point");
            test::check (ed.moveAutomationPoint (0, "volume", 1, 1500, 0.7f, err), "move step 1 in gesture");
            test::check (ed.moveAutomationPoint (0, "volume", 1, 2000, 0.3f, err), "move step 2 in gesture");
        }
        test::check (s.tracks[0]->automation[0].points[1].sample == 2000
                     && std::abs (s.tracks[0]->automation[0].points[1].value - 0.3f) < 1e-5f,
                     "gesture applied final point position");
        test::check (ed.undo() && s.tracks[0]->automation[0].points[1].sample == 1000
                     && std::abs (s.tracks[0]->automation[0].points[1].value - 0.9f) < 1e-5f,
                     "one undo reverts entire gesture");
        test::check (ed.redo() && s.tracks[0]->automation[0].points[1].sample == 2000,
                     "redo restores gesture");

        test::check (ed.setAutomationPointCurve (0, "volume", 0, AutoCurveType::Smooth, err)
                     && s.tracks[0]->automation[0].points[0].curve == AutoCurveType::Smooth,
                     "setAutomationPointCurve updates curve type");
        test::check (ed.setAutomationLaneEnabled (0, "volume", false, err)
                     && ! s.tracks[0]->automation[0].enabled,
                     "setAutomationLaneEnabled toggles lane enabled");
        test::check (ed.setTrackShowAutomation (0, true, err) && s.tracks[0]->showAutomation, "setTrackShowAutomation");
        test::check (ed.setTrackActiveAutoTarget (0, "pan", err) && s.tracks[0]->activeAutoTarget == "pan", "setTrackActiveAutoTarget");
        test::check (ed.addAutomationPoint (0, "plugin:0:0", 24000, 0.6f, AutoCurveType::Step, err) == 0, "add plugin point");

        // XML v3 round-trip
        const auto projFile = dir.getChildFile ("auto.olympus");
        test::check (s.save (projFile, err), "save v3 project with automation");
        Session loaded;
        test::addTestPlugins (loaded.catalog);
        test::check (loaded.load (projFile, err), "load v3 project with automation");
        const auto& lt = *loaded.tracks[0];
        test::check (lt.showAutomation && lt.activeAutoTarget == "pan" && lt.automation.size() == 2,
                     "XML round-trip preserves showAutomation, activeAutoTarget, and lanes");
        test::check (lt.automation[0].targetId == "volume" && ! lt.automation[0].enabled
                     && lt.automation[0].points.size() == 2
                     && lt.automation[0].points[0].curve == AutoCurveType::Smooth
                     && lt.automation[0].points[1].sample == 2000,
                     "XML round-trip preserves volume lane points, curves, and enabled flag");
        test::check (lt.automation[1].targetId == "plugin:0:0" && lt.automation[1].slotIndex == 0
                     && lt.automation[1].paramIndex == 0 && lt.automation[1].points[0].sample == 24000
                     && lt.automation[1].points[0].curve == AutoCurveType::Step,
                     "XML round-trip preserves plugin lane metadata and points");

        // adoptRate scaling
        test::check (loaded.adoptRate (96000.0, err), "adoptRate 48k -> 96k");
        test::check (loaded.tracks[0]->automation[0].points[1].sample == 4000
                     && loaded.tracks[0]->automation[1].points[0].sample == 48000,
                     "adoptRate scales automation point samples proportionally");

        // deleteAutomationPoint
        test::check (ed.deleteAutomationPoint (0, "volume", 1, err) && s.tracks[0]->automation[0].points.size() == 1,
                     "deleteAutomationPoint removes point");
        test::check (ed.undo() && s.tracks[0]->automation[0].points.size() == 2,
                     "undo restores deleted automation point");

        // NaN / Inf safety in autoNormToDb, dbToAutoNorm, and evaluateAt
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        test::check (autoNormToDb (nan) == -100.0f && autoNormToDb (inf) == -100.0f
                     && dbToAutoNorm (nan) == 0.0f && dbToAutoNorm (inf) == 0.0f,
                     "autoNormToDb / dbToAutoNorm guard non-finite inputs");
        AutomationLane nanLane;
        nanLane.points = { { 0, nan, AutoCurveType::Linear }, { 100, 0.5f, AutoCurveType::Linear } };
        test::check (nanLane.evaluateAt (-10) == 0.0f && nanLane.evaluateAt (50) == 0.0f
                     && std::abs (nanLane.evaluateAt (200) - 0.5f) < 1e-6f,
                     "evaluateAt returns 0.0f instead of propagating NaN");

        // moveAutomationPoint outNewIndex tracking across reorder and tie
        test::check (ed.addAutomationPoint (0, "pan", 100, 0.2f, AutoCurveType::Linear, err) == 0, "add pan pt 0");
        test::check (ed.addAutomationPoint (0, "pan", 200, 0.8f, AutoCurveType::Linear, err) == 1, "add pan pt 1");
        int movedIdx = -1;
        test::check (ed.moveAutomationPoint (0, "pan", 0, 300, 0.8f, err, &movedIdx) && movedIdx == 1,
                     "moveAutomationPoint outNewIndex tracks point moved past another");
        test::check (ed.moveAutomationPoint (0, "pan", 1, 200, 0.8f, err, &movedIdx) && movedIdx == 1,
                     "moveAutomationPoint outNewIndex distinguishes tied sample/value points");
    }

    // 4. Chain edits remap/prune plugin:<slot>:<param> lanes & activeAutoTarget
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        const auto wav = makeWav ("auto-chain.wav", 48000.0, 2, 48000, 0.5f, 440.0);
        test::check (s.addTrack (wav, "Ch", err), "add track for chain remap");
        test::check (s.addPlugin (0, "Test Gain", -1, err), "add slot 0");
        test::check (s.addPlugin (0, "Test Delay", -1, err), "add slot 1");
        test::check (s.addPlugin (0, "Test Gain", -1, err), "add slot 2");

        test::check (ed.addAutomationPoint (0, "plugin:0:0", 0, 0.2f, AutoCurveType::Linear, err) == 0, "add lane 0");
        test::check (ed.addAutomationPoint (0, "plugin:1:0", 0, 0.4f, AutoCurveType::Linear, err) == 0, "add lane 1");
        test::check (ed.addAutomationPoint (0, "plugin:2:0", 0, 0.6f, AutoCurveType::Linear, err) == 0, "add lane 2");
        test::check (ed.setTrackActiveAutoTarget (0, "plugin:2:0", err), "set active target plugin:2:0");

        // movePlugin 0 -> 2: [0,1,2] -> [1,2,0], so slot 0->2, 1->0, 2->1
        test::check (s.movePlugin (0, 0, 2, err), "movePlugin 0 -> 2");
        const auto& autos = s.tracks[0]->automation;
        test::check (autos.size() == 3
                     && autos[0].slotIndex == 2 && autos[0].targetId == "plugin:2:0"
                     && autos[1].slotIndex == 0 && autos[1].targetId == "plugin:0:0"
                     && autos[2].slotIndex == 1 && autos[2].targetId == "plugin:1:0"
                     && s.tracks[0]->activeAutoTarget == "plugin:1:0",
                     "movePlugin 0 -> 2 remaps plugin lanes and activeAutoTarget");

        // movePlugin 2 -> 0: restores [0,1,2]
        test::check (s.movePlugin (0, 2, 0, err), "movePlugin 2 -> 0");
        test::check (autos[0].slotIndex == 0 && autos[0].targetId == "plugin:0:0"
                     && autos[1].slotIndex == 1 && autos[1].targetId == "plugin:1:0"
                     && autos[2].slotIndex == 2 && autos[2].targetId == "plugin:2:0"
                     && s.tracks[0]->activeAutoTarget == "plugin:2:0",
                     "movePlugin 2 -> 0 remaps plugin lanes back");

        // removePlugin 1: removes slot 1, shifts slot 2 -> 1 and updates activeAutoTarget
        test::check (s.removePlugin (0, 1, err), "removePlugin slot 1");
        test::check (autos.size() == 2
                     && autos[0].slotIndex == 0 && autos[0].targetId == "plugin:0:0"
                     && autos[1].slotIndex == 1 && autos[1].targetId == "plugin:1:0"
                     && s.tracks[0]->activeAutoTarget == "plugin:1:0",
                     "removePlugin prunes deleted slot and shifts higher slots");

        // removePlugin 1 (activeAutoTarget): resets activeAutoTarget to "volume"
        test::check (s.removePlugin (0, 1, err), "removePlugin active slot 1");
        test::check (autos.size() == 1 && s.tracks[0]->activeAutoTarget == "volume",
                     "removing active plugin slot resets activeAutoTarget to volume");

        // setChain clears remaining plugin lanes and resets activeAutoTarget
        test::check (ed.setTrackActiveAutoTarget (0, "plugin:0:0", err), "set active target plugin:0:0");
        test::check (s.setChain (0, { "Test Gain" }, err), "setChain replaces chain");
        test::check (s.tracks[0]->automation.empty() && s.tracks[0]->activeAutoTarget == "volume",
                     "setChain prunes plugin lanes and resets activeAutoTarget");
    }

    // 5. processBlock volume automation alignment with plugin latency matches renderStems
    {
        auto dcWav = dir.getChildFile ("dc-lat.wav");
        {
            juce::AudioBuffer<float> b (2, 2048);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 2048; ++i)
                    b.setSample (ch, i, 0.5f);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream (dcWav.createOutputStream());
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
            writer->writeFromAudioSampleBuffer (b, 0, 2048);
        }

        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (dcWav, "Lat", err), "add track for latency automation alignment");
        test::check (s.addPlugin (0, "Test Delay", -1, err), "add Test Delay (64 samples latency)");
        test::check (ed.addAutomationPoint (0, "volume", 0, dbToAutoNorm (-20.0f), AutoCurveType::Step, err) == 0, "add step vol 0");
        test::check (ed.addAutomationPoint (0, "volume", 128, dbToAutoNorm (0.0f), AutoCurveType::Step, err) == 1, "add step vol 128");

        juce::AudioBuffer<float> out (2, 512);
        s.processBlock (out, 0);
        // Test Delay delays audio by 64 samples: sample 128 of source exits at index 192
        test::check (std::abs (out.getSample (0, 191) - 0.05f) < 0.002f
                     && std::abs (out.getSample (0, 192) - 0.5f) < 0.002f,
                     "processBlock aligns volume automation with plugin latency (jump at 128 + 64 = 192)");
    }

    dir.deleteRecursively();
}

// [72] Automation modes (F4): Write, Touch, Latch and their passes through AutomationWriter, one undo step per pass, the overriding lanes in
// the three mixing paths, the plugin listener, the XML mode and the MCP tool
void automationModeChecks()
{
    std::printf ("[72] Automation modes (F4): Write, Touch and Latch passes, the thinning and guards, a backwards seek, one undo per pass, Write becomes Touch, overriding lanes in processBlock and the plugin path, the plugin listener, mode in XML, the MCP tool\n");
    const auto dir = tempFolder().getChildFile ("automation-72");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto wav = makeWav ("auto72-a.wav", 48000.0, 2, 48000, 0.5f, 440.0);
    const auto lanePoints = [] (const Session& s, const juce::String& target) -> std::vector<AutoPoint>
    {
        for (const auto& l : s.tracks[0]->automation)
            if (l.targetId == target) return l.points;
        return {};
    };
    const auto valueAt = [] (const Session& s, const juce::String& target, juce::int64 at)
    {
        for (const auto& l : s.tracks[0]->automation)
            if (l.targetId == target) return l.evaluateAt (at);
        return -1.0f;
    };
    const auto hasPoint = [] (const std::vector<AutoPoint>& pts, juce::int64 at)
    {
        for (const auto& p : pts)
            if (p.sample == at) return true;
        return false;
    };
    const auto ramp = [] (juce::int64 p) { return 0.2f + 0.6f * (float) p / 96000.0f; };

    // 0. A tick with nothing to write leaves the lock to the audio callback, which misses its block when it finds it taken
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Idle", err) && ed.addAutomationPoint (0, "volume", 0, 0.1f, AutoCurveType::Linear, err) == 0, "a track with a lane that only plays: " + err);
        AutomationWriter w (s, ed);
        juce::int64 p = 0;
        const auto ticks = [&] { const int before = w.lockedTicks(); for (int i = 0; i < 10; ++i) w.tick (p += 1600, true); return w.lockedTicks() - before; };
        ticks();
        test::check (ticks() == 0, "while a song plays and nothing is written, the ticks take no lock");
        w.begin (0, "volume");
        w.end (0, "volume");
        ticks();
        test::check (ticks() == 0, "... nor after a fader of a Read lane was moved");
        test::check (ed.setAutomationMode (0, "volume", AutoMode::Touch, err), "the lane is set to Touch: " + err);
        test::check (ticks() == 0, "a Touch lane that nobody holds takes none");
        w.begin (0, "volume");
        test::check (ticks() == 10 && s.tracks[0]->automation[0].overriding, "a lane that is written takes it on every tick");
        w.end (0, "volume");
        test::check (ed.setAutomationMode (0, "volume", AutoMode::Read, err), "and back to Read: " + err);
        w.tick (p, false);   // the pass is open until the transport stops
        test::check (ed.setAutomationMode (0, "volume", AutoMode::Latch, err) && ticks() == 0, "nor does a Latch lane before its first touch: " + err);
        test::check (ed.setAutomationMode (0, "volume", AutoMode::Write, err) && ticks() == 10, "a Write lane takes it on every tick: " + err);
        w.tick (p, false);
        test::check (ed.setAutomationMode (0, "volume", AutoMode::Read, err), "and back to Read: " + err);
        ticks();
        test::check (ticks() == 0 && ! s.tracks[0]->automation[0].overriding, "... and after the stop no more, with the lane playing again");
    }

    // 1. Write over a ramp at 48 kHz: ticks every 1600 samples from 0 to 96000, the fader rising from 0.2 to 0.8
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Ramp", err), "add track for the Write ramp: " + err);
        test::check (ed.addAutomationPoint (0, "volume", 0, 0.1f, AutoCurveType::Linear, err) == 0, "a point before the pass at 0");
        test::check (ed.setAutomationMode (0, "volume", AutoMode::Write, err), "set Write: " + err);
        AutomationWriter w (s, ed);
        w.tick (0, false);
        for (juce::int64 p = 0; p <= 96000; p += 1600)
        {
            if (p > 0)
            {
                s.tracks[0]->gainDb = autoNormToDb (ramp (p));
                w.tick (p, true);
            }
            else
            {
                w.tick (p, false); // the transport at 0, not playing yet: the pass starts at the first played tick
            }
        }
        s.tracks[0]->gainDb = autoNormToDb (ramp (96000));
        w.tick (97600, false); // the stop
        const auto pts = lanePoints (s, "volume");
        int inPass = 0;
        for (const auto& p : pts)
            if (p.sample >= 1599 && p.sample <= 98400) ++inPass;
        test::check (inPass <= 4 && inPass >= 2, test::fmt ("Write ramp leaves at most 4 points after thinning: %d", inPass));
        test::check (hasPoint (pts, 0) && std::abs (valueAt (s, "volume", 0) - 0.1f) < 1e-4f, "points before the pass are kept");
        test::check (hasPoint (pts, 1599) && std::abs (valueAt (s, "volume", 1599) - 0.1f) < 1e-3f, "the start guard point is present (one sample before the pass, the old value)");
        test::check (hasPoint (pts, 98400) && std::abs (valueAt (s, "volume", 98400) - 0.1f) < 1e-3f, "the tail guard point is present (50 ms after the last sample, the old value)");
        test::check (std::abs (valueAt (s, "volume", 96000) - 0.8f) < 2e-3f && std::abs (valueAt (s, "volume", 48000) - 0.5f) < 2e-3f,
                     "the written ramp follows the fader");
        test::check (! w.isWriting (0, "volume") && ! s.tracks[0]->automation[0].overriding, "the lane plays again after the stop");
    }

    // 2. Touch writes only between begin and end; the old curve stays elsewhere
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Touch", err), "add track for Touch");
        test::check (ed.addAutomationPoint (0, "volume", 0, 0.5f, AutoCurveType::Linear, err) == 0 && ed.addAutomationPoint (0, "volume", 200000, 0.5f, AutoCurveType::Linear, err) == 1,
                     "the old curve: 0.5 at 0 and 200000");
        ed.setAutomationMode (0, "volume", AutoMode::Touch, err);
        AutomationWriter w (s, ed);
        w.tick (0, true);
        w.tick (1600, true);
        w.tick (3200, true);
        test::check (! w.isWriting (0, "volume") && lanePoints (s, "volume").size() == 2, "a Touch lane that is not held writes nothing");
        w.begin (0, "volume");
        for (juce::int64 p = 4800; p <= 6400; p += 1600)
        {
            s.tracks[0]->gainDb = autoNormToDb (0.8f);
            w.tick (p, true);
        }
        test::check (w.isWriting (0, "volume") && std::abs (valueAt (s, "volume", 4800) - 0.8f) < 2e-3f, "a held Touch lane writes the control's value");
        w.end (0, "volume");
        test::check (! w.isWriting (0, "volume"), "the segment ends at the release");
        s.tracks[0]->gainDb = autoNormToDb (0.2f);
        for (juce::int64 p = 8000; p <= 16000; p += 1600)
            w.tick (p, true);
        test::check (std::abs (valueAt (s, "volume", 12000) - 0.5f) < 2e-3f && std::abs (valueAt (s, "volume", 9600) - 0.5f) < 2e-3f,
                     "after the release the old curve is back and nothing is written");
        test::check (std::abs (valueAt (s, "volume", 5000) - 0.8f) < 2e-3f, "what was written between begin and end is kept");
    }

    // 2b. The first pass on a lane without points: there is no old curve, so outside the pass stays what the control had before it was touched
    for (const auto mode : { AutoMode::Touch, AutoMode::Latch, AutoMode::Write })
        for (const auto* target : { "volume", "pan" })
        {
            Session s;
            test::addTestPlugins (s.catalog);
            Editor ed (s);
            juce::String err;
            test::check (s.addTrack (wav, "First pass", err) && ed.setAutomationMode (0, target, mode, err), "a track with an empty lane: " + err);
            const bool pan = juce::String (target) == "pan";
            const auto set = [&] (float v) { if (pan) s.tracks[0]->pan = v * 2.0f - 1.0f; else s.tracks[0]->gainDb = autoNormToDb (v); };
            set (0.6f);
            AutomationWriter w (s, ed);
            juce::int64 p = 0;
            for (; p <= 4800; p += 1600) w.tick (p, true);
            w.begin (0, target);
            set (0.3f);   // the control moves before the next tick sees it
            for (; p <= 9600; p += 1600) w.tick (p, true);
            w.end (0, target);
            for (; p <= 24000; p += 1600) w.tick (p, true);
            w.tick (p, false);
            const auto at = [&] (juce::int64 x) { return valueAt (s, target, x); };
            test::check (std::abs (at (0) - 0.6f) < 2e-3f && std::abs (at (4800) - 0.6f) < 2e-3f && std::abs (at (8000) - 0.3f) < 2e-3f && std::abs (at (96000) - 0.6f) < 2e-3f,
                         test::fmt ("the first %s pass on an empty %s lane leaves 0.6 around its 0.3: %.3f before, %.3f in it, %.3f after", autoModeName (mode), target, at (0), at (8000), at (96000)));
        }

    // 2c. The same for a plugin's control, which has moved before the writer hears of its gesture: dragged over some ticks, and clicked within one
    for (const bool click : { false, true })
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        const auto target = juce::String ("plugin:0:0");
        test::check (s.addTrack (wav, "First pass", err) && s.addPlugin (0, "Test Gain", -1, err) && ed.setAutomationMode (0, target, AutoMode::Touch, err), "a track with an empty plugin lane: " + err);
        auto* param = s.tracks[0]->chain[0]->instance->getParameters()[0];
        param->setValue (0.6f);
        AutomationWriter w (s, ed);
        juce::int64 p = 0;
        for (; p <= 4800; p += 1600) w.tick (p, true);
        param->beginChangeGesture();
        param->setValueNotifyingHost (0.3f);
        if (click) param->endChangeGesture();
        for (; p <= 9600; p += 1600) w.tick (p, true);
        if (! click) param->endChangeGesture();
        for (; p <= 24000; p += 1600) w.tick (p, true);
        w.tick (p, false);
        test::check (std::abs (valueAt (s, target, 0) - 0.6f) < 2e-3f && std::abs (valueAt (s, target, 6400) - 0.3f) < 2e-3f && std::abs (valueAt (s, target, 96000) - 0.6f) < 2e-3f,
                     test::fmt ("a plugin control's first pass leaves 0.6 around its 0.3 (%s): %.3f before, %.3f in it, %.3f after", click ? "a click" : "a drag", valueAt (s, target, 0), valueAt (s, target, 6400),
                                valueAt (s, target, 96000)));
    }

    // 3. Latch: from the first touch until the stop, holding the last value
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Latch", err), "add track for Latch");
        ed.addAutomationPoint (0, "volume", 0, 0.5f, AutoCurveType::Linear, err);
        ed.addAutomationPoint (0, "volume", 200000, 0.5f, AutoCurveType::Linear, err);
        ed.setAutomationMode (0, "volume", AutoMode::Latch, err);
        AutomationWriter w (s, ed);
        w.tick (0, true);
        test::check (! w.isWriting (0, "volume"), "Latch does not write before the first touch");
        s.tracks[0]->gainDb = autoNormToDb (0.7f);
        w.begin (0, "volume");
        w.tick (1600, true);
        w.tick (3200, true);
        w.end (0, "volume");
        w.tick (4800, true);
        w.tick (6400, true);
        test::check (w.isWriting (0, "volume") && std::abs (valueAt (s, "volume", 6400) - 0.7f) < 2e-3f, "Latch keeps writing after the release, the last value");
        w.tick (8000, false);
        test::check (! w.isWriting (0, "volume") && std::abs (valueAt (s, "volume", 4800) - 0.7f) < 2e-3f, "Latch holds the last value up to the stop");
        test::check (s.tracks[0]->automation[0].mode == AutoMode::Latch, "Latch stays Latch after the stop");
    }

    // 4. A backwards position splits the segment: a guard at the new start and a tail at the old end
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Split", err), "add track for the split");
        ed.addAutomationPoint (0, "volume", 0, 0.5f, AutoCurveType::Linear, err);
        ed.addAutomationPoint (0, "volume", 200000, 0.5f, AutoCurveType::Linear, err);
        ed.setAutomationMode (0, "volume", AutoMode::Write, err);
        AutomationWriter w (s, ed);
        s.tracks[0]->gainDb = autoNormToDb (0.6f);
        w.tick (0, false);
        for (juce::int64 p = 1600; p <= 40000; p += 1600)
            w.tick (p, true);
        w.tick (10000, true); // a seek back: the first segment ends at 40000
        for (juce::int64 p = 11600; p <= 30000; p += 1600)
            w.tick (p, true);
        w.tick (32000, false);
        const auto pts = lanePoints (s, "volume");
        test::check (hasPoint (pts, 42400) && hasPoint (pts, 9999), "a backwards position ends the first segment (tail 42400) and starts a new one (guard 9999)");
        // the second run's last tick is 29200, so its tail guard is 2400 samples later (31600)
        test::check (hasPoint (pts, 31600) && std::abs (valueAt (s, "volume", 20000) - 0.6f) < 2e-3f, "the second segment is written and ends with its own tail");
    }

    // 5. One undo restores the lane exactly; 6. Write becomes Touch after the pass, and a second pass does not overwrite
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Undo", err), "add track for the undo");
        ed.addAutomationPoint (0, "volume", 0, 0.1f, AutoCurveType::Linear, err);
        ed.addAutomationPoint (0, "volume", 200000, 0.1f, AutoCurveType::Linear, err);
        ed.setAutomationMode (0, "volume", AutoMode::Write, err);
        ed.clearUndo();
        const auto before = s.tracks[0]->automation;
        AutomationWriter w (s, ed);
        w.tick (0, false);
        for (juce::int64 p = 1600; p <= 48000; p += 1600)
        {
            s.tracks[0]->gainDb = autoNormToDb (ramp (p));
            w.tick (p, true);
        }
        w.tick (49600, false);
        test::check (s.tracks[0]->automation[0].mode == AutoMode::Touch, "Write becomes Touch after the pass");
        test::check (s.tracks[0]->automation[0].points.size() > before[0].points.size() || s.tracks[0]->automation[0].points.size() >= 3,
                     "the pass wrote points");
        const auto afterPass = s.tracks[0]->automation[0].points;
        for (juce::int64 p = 50000; p <= 60000; p += 1600)
            w.tick (p, true);
        w.tick (61600, false);
        test::check (s.tracks[0]->automation[0].points.size() == afterPass.size(), "a second pass does not overwrite a Touch lane that is not held");
        test::check (ed.undo() && s.tracks[0]->automation.size() == before.size() && s.tracks[0]->automation[0].mode == AutoMode::Write
                     && s.tracks[0]->automation[0].points.size() == before[0].points.size()
                     && ! s.tracks[0]->automation[0].overriding && ! ed.canUndo(),
                     "one undo restores the lane exactly (mode and points), and the pass is one step");
        bool same = true;
        for (size_t i = 0; i < before[0].points.size() && same; ++i)
            same = before[0].points[i].sample == s.tracks[0]->automation[0].points[i].sample
                   && std::abs (before[0].points[i].value - s.tracks[0]->automation[0].points[i].value) < 1e-6f;
        test::check (same, "the restored points are those before the pass");
    }

    // 7. An overriding volume lane plays the fader: a DC of 1.0 at 0 dB through a lane at -12 dB
    {
        const auto dcWav = dir.getChildFile ("dc.wav");
        {
            juce::AudioBuffer<float> b (2, 2048);
            b.clear();
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 2048; ++i)
                    b.setSample (ch, i, 1.0f);
            std::unique_ptr<juce::OutputStream> stream (dcWav.createOutputStream());
            juce::WavAudioFormat wavFormat;
            auto writer = wavFormat.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
            writer->writeFromAudioSampleBuffer (b, 0, 2048);
        }
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (dcWav, "Override", err), "add the DC track");
        ed.addAutomationPoint (0, "volume", 0, dbToAutoNorm (-12.0f), AutoCurveType::Linear, err);
        ed.addAutomationPoint (0, "volume", 511, dbToAutoNorm (-12.0f), AutoCurveType::Linear, err);
        juce::AudioBuffer<float> out (2, 512);
        s.processBlock (out, 0);
        test::check (std::abs (out.getSample (0, 100) - 0.2512f) < 0.002f, "a lane at -12 dB plays -12 dB");
        test::check (ed.setAutomationOverriding (0, "volume", true), "mark the lane overriding");
        s.processBlock (out, 512);
        test::check (std::abs (out.getSample (0, 100) - 1.0f) < 1e-4f && std::abs (out.getSample (1, 100) - 1.0f) < 1e-4f,
                     "an overriding volume lane plays the fader value (1.0 at 0 dB)");
        s.tracks[0]->gainDb = -6.0f;
        s.processBlock (out, 1024);
        test::check (std::abs (out.getSample (0, 100) - 0.5012f) < 0.002f, "the overriding lane follows the fader (-6 dB)");
        test::check (ed.setAutomationOverriding (0, "volume", false) && ! s.tracks[0]->automation[0].overriding, "the mark is cleared");
    }

    // 8. An overriding plugin lane is not applied: the parameter keeps the value set by hand
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Plugin", err), "add track for the plugin lane");
        test::check (s.addPlugin (0, "Test Gain", -1, err), "add Test Gain for the plugin lane");
        ed.addAutomationPoint (0, "plugin:0:0", 0, 0.25f, AutoCurveType::Linear, err);
        ed.addAutomationPoint (0, "plugin:0:0", 511, 0.25f, AutoCurveType::Linear, err);
        juce::AudioBuffer<float> out (2, 512);
        s.processBlock (out, 0);
        auto* param = s.tracks[0]->chain[0]->instance->getParameters()[0];
        test::check (std::abs (param->getValue() - 0.25f) < 1e-4f, "a plugin lane sets its parameter");
        param->setValueNotifyingHost (0.6f);
        test::check (ed.setAutomationOverriding (0, "plugin:0:0", true), "mark the plugin lane overriding");
        s.processBlock (out, 512);
        test::check (std::abs (param->getValue() - 0.6f) < 1e-4f, "an overriding plugin lane is not applied: the hand value stays");
        ed.setAutomationOverriding (0, "plugin:0:0", false);
    }

    // 9. The plugin listener: a gesture of a plugin's control is written by the next tick (begin and end in one tick)
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Listen", err), "add track for the listener");
        test::check (s.addPlugin (0, "Test Gain", -1, err), "add Test Gain for the listener");
        test::check (ed.setAutomationMode (0, "plugin:0:0", AutoMode::Touch, err), "set Touch on the plugin lane");
        AutomationWriter w (s, ed);
        auto* param = s.tracks[0]->chain[0]->instance->getParameters()[0];
        param->beginChangeGesture();
        param->setValueNotifyingHost (0.6f);
        param->endChangeGesture();
        w.tick (4800, true);
        test::check (std::abs (valueAt (s, "plugin:0:0", 4800) - 0.6f) < 2e-3f && ! lanePoints (s, "plugin:0:0").empty(),
                     "a plugin control gesture is written by the tick after it");
        w.tick (6400, true);
        test::check (! w.isWriting (0, "plugin:0:0"), "the plugin's segment ends with the gesture");
        // the listener of a slot added after another: a plugin that is removed takes its listener with it (no dangling pointer)
        test::check (s.removePlugin (0, 0, err) && s.tracks[0]->chain.empty(), "the slot with its listener is removed: " + err);
    }

    // 10. XML keeps the mode; a file without it reads as Read
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Xml", err), "add track for the XML mode");
        ed.addAutomationPoint (0, "volume", 0, 0.5f, AutoCurveType::Linear, err);
        ed.setAutomationMode (0, "volume", AutoMode::Touch, err);
        const auto file = dir.getChildFile ("mode.olympus");
        const auto xml = s.toXml (file);
        auto* track = xml != nullptr ? xml->getChildByName ("Track") : nullptr;
        auto* lane = track != nullptr ? track->getChildByName ("AutomationLane") : nullptr;
        test::check (lane != nullptr && lane->getStringAttribute ("mode") == "touch", "the lane's XML carries mode=\"touch\"");
        test::check (s.save (file, err), "save the project with the mode: " + err);
        {
            Session loaded;
            test::addTestPlugins (loaded.catalog);
            test::check (loaded.load (file, err) && loaded.tracks[0]->automation[0].mode == AutoMode::Touch, "load keeps the mode");
        }
        if (lane != nullptr)
            lane->removeAttribute ("mode");
        const auto bare = dir.getChildFile ("bare.olympus");
        test::check (xml != nullptr && xml->writeTo (bare), "write a file without the mode attribute");
        {
            Session loaded;
            test::addTestPlugins (loaded.catalog);
            test::check (loaded.load (bare, err) && loaded.tracks[0]->automation[0].mode == AutoMode::Read, "a lane without mode reads as Read");
        }
    }

    // 11. The MCP tool: set_automation_mode sets the mode; a bad mode is refused with the reason and changes nothing
    {
        Session s;
        test::addTestPlugins (s.catalog);
        juce::String err;
        test::check (s.addTrack (wav, "Mcp", err), "add track for the MCP tool");
        McpServer server (s);
        const auto ok = toolCall (server, "set_automation_mode", "{\"track\":0,\"target\":\"volume\",\"mode\":\"latch\"}");
        test::check (! (bool) ok["isError"] && s.tracks[0]->automation.size() == 1 && s.tracks[0]->automation[0].mode == AutoMode::Latch,
                     "set_automation_mode sets Latch on the volume lane");
        const auto bad = toolCall (server, "set_automation_mode", "{\"track\":0,\"target\":\"volume\",\"mode\":\"fade\"}");
        test::check ((bool) bad["isError"] && toolText (bad).contains ("read, touch, latch or write") && s.tracks[0]->automation[0].mode == AutoMode::Latch,
                     "a bad mode is refused with the reason and changes nothing");
    }

    // 12. A track removed during a Write pass ends the pass: no lane of the track that now has its index is overriding, and its points stay
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Gone", err) && s.addTrack (wav, "Kept", err), "two tracks for the removal: " + err);
        test::check (ed.addAutomationPoint (1, "volume", 0, 0.5f, AutoCurveType::Linear, err) == 0, "a point on track 1 before the pass");
        test::check (ed.setAutomationMode (1, "volume", AutoMode::Write, err), "set Write on track 1: " + err);
        AutomationWriter w (s, ed);
        w.tick (0, false);
        w.tick (1600, true);
        w.tick (3200, true);
        test::check (w.isWriting (1, "volume") && s.tracks[1]->automation[0].overriding, "the Write pass on track 1 is writing");
        test::check (ed.removeTrack (0, err), "remove track 0 during the pass: " + err);
        const auto before = lanePoints (s, "volume");
        w.tick (4800, true);
        bool anyOverriding = false;
        for (const auto& l : s.tracks[0]->automation)
            anyOverriding = anyOverriding || l.overriding;
        const auto after = lanePoints (s, "volume");
        bool same = before.size() == after.size();
        for (size_t i = 0; same && i < before.size(); ++i)
            same = before[i].sample == after[i].sample && before[i].value == after[i].value;
        test::check (! anyOverriding, "after the removal no lane of track 0 (formerly track 1) is overriding");
        test::check (same, "the points of track 0 are unchanged by the next tick");
    }

    // 13. A Touch lane held while the transport plays is overriding at once, before the next tick; a lane that no segment opened for plays again at the next tick
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Hold", err), "add track for the held lane: " + err);
        test::check (ed.addAutomationPoint (0, "volume", 0, 0.5f, AutoCurveType::Linear, err) == 0, "a point before the hold");
        test::check (ed.setAutomationMode (0, "volume", AutoMode::Touch, err), "set Touch: " + err);
        AutomationWriter w (s, ed);
        w.tick (0, true);
        w.begin (0, "volume");
        test::check (s.tracks[0]->automation[0].overriding, "a held Touch lane is overriding at once, before the next tick");
        w.end (0, "volume");
        w.tick (1600, true);
        test::check (! s.tracks[0]->automation[0].overriding, "a lane no segment opened for plays again at the next tick");
    }

    // 14. While a render runs the writer does nothing: a held Touch lane writes no point and is not overriding
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        juce::String err;
        test::check (s.addTrack (wav, "Busy", err), "add track for the render check: " + err);
        test::check (ed.addAutomationPoint (0, "volume", 0, 0.5f, AutoCurveType::Linear, err) == 0, "a point before the render");
        test::check (ed.setAutomationMode (0, "volume", AutoMode::Touch, err), "set Touch: " + err);
        AutomationWriter w (s, ed);
        w.tick (0, false);
        const auto before = lanePoints (s, "volume");
        s.renderBusy = true;
        w.begin (0, "volume");
        w.tick (1600, true);
        w.tick (3200, true);
        const auto after = lanePoints (s, "volume");
        test::check (after.size() == before.size() && ! s.tracks[0]->automation[0].overriding && ! w.isWriting (0, "volume"),
                     "while a render runs the writer writes nothing and no lane is overriding");
        s.renderBusy = false;
    }
}

// [79] The tempo map tools (P1): get_tempo_map's shape; convert_time's known case (120 bpm 4/4: bar 5 is 8 s, 16 beats, 384000 samples),
// its round trip through bars, beats, ticks, samples and seconds, and a ramp; set_tempo_map applies one undo step and undo restores;
// dry_run changes nothing (the XML, the dirty flag, no undo step); an identical map is no step; every refusal says why and fix and changes nothing
void tempoMapToolChecks()
{
    std::printf ("[79] Tempo map tools (P1): get_tempo_map's shape; convert_time's known case (120 bpm 4/4: bar 5 is 8 s, 16 beats, 384000 samples), its round trip through bars, beats, ticks, samples and seconds, a ramp and a fractional beat; set_tempo_map applies one undo step and undo restores; dry_run leaves the XML and the dirty flag alone with no undo step; an identical map is no step; each refusal has why and fix and changes nothing\n");
    juce::String err;
    Session s;
    s.addEmptyTrack ("M");
    test::check (s.adoptRate (48000.0, err), "the session takes 48 kHz");
    McpServer server (s);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
    const auto xmlNow = [&s] { return s.toXml (s.projectFile)->toString(); };
    const auto near = [] (double a, double b) { return std::abs (a - b) < 1e-6; };

    const auto map = toolJson (call ("get_tempo_map", "{}"));
    test::check (map["points"].size() == 1 && map["meters"].size() == 1 && (int) map["ticks_per_beat"] == 1920 && near ((double) map["sample_rate"], 48000.0)
                     && (int) map["points"][0]["index"] == 0 && near ((double) map["points"][0]["bpm"], 120.0) && (int) map["meters"][0]["numerator"] == 4,
                 "get_tempo_map: one 120 bpm point and one 4/4 meter at 48 kHz, 1920 ticks per beat");

    const auto bar5 = toolJson (call ("convert_time", "{\"bar\":5}"));
    test::check (! failed (call ("convert_time", "{\"bar\":5}")) && (int) bar5["bar"] == 5 && near ((double) bar5["beat"], 1.0) && near ((double) bar5["beats"], 16.0)
                     && (int) bar5["ticks"] == 30720 && (juce::int64) bar5["samples"] == 384000 && near ((double) bar5["seconds"], 8.0),
                 "convert_time: 120 bpm 4/4, bar 5 is 8 s, 16 beats, 30720 ticks, 384000 samples");

    // The same position from each unit, back to the bar, beat, beats, ticks, samples and seconds.
    const auto sameAs = [&] (const juce::var& r) {
        return (int) r["bar"] == 2 && near ((double) r["beat"], 2.5) && near ((double) r["beats"], 5.5) && (int) r["ticks"] == 10560
               && (juce::int64) r["samples"] == 132000 && near ((double) r["seconds"], 2.75);
    };
    test::check (sameAs (toolJson (call ("convert_time", "{\"bar\":2,\"beat\":2.5}")))
                     && sameAs (toolJson (call ("convert_time", "{\"beats\":5.5}")))
                     && sameAs (toolJson (call ("convert_time", "{\"ticks\":10560}")))
                     && sameAs (toolJson (call ("convert_time", "{\"samples\":132000}")))
                     && sameAs (toolJson (call ("convert_time", "{\"seconds\":2.75}"))),
                 "convert_time round trip: bar 2 beat 2.5, 5.5 beats, 10560 ticks, 132000 samples and 2.75 s are one position");

    // A ramp (60 to 120 over 8 beats) is exact in both directions: beats to samples and back.
    {
        Session r;
        McpServer rs (r);
        r.adoptRate (48000.0, err);
        const auto rc = [&rs] (const char* tool, const juce::String& args) { return toolCall (rs, tool, args); };
        test::check (! failed (rc ("set_tempo_map", "{\"points\":[{\"beat\":0,\"bpm\":60,\"ramp\":true},{\"beat\":8,\"bpm\":120}]}")), "set_tempo_map takes a ramp");
        const auto there = toolJson (rc ("convert_time", "{\"beats\":8}"));
        const auto back = toolJson (rc ("convert_time", "{\"samples\":" + juce::String ((juce::int64) (double) there["samples"]) + "}"));
        // The samples are whole, so the seconds are the rounded samples over the rate, within half a sample.
        test::check (std::abs ((double) back["beats"] - 8.0) < 1e-3 && std::abs ((double) there["seconds"] - (double) there["samples"] / 48000.0) < 1e-4,
                     "a ramp round trip: 8 beats of 60 to 120 bpm, back to beat 8 within a millibeat");
    }

    // dry_run: the answer shows before and after, and the project is untouched.
    s.dirty = false;
    const auto xmlBefore = xmlNow();
    const juce::String wanted = "{\"dry_run\":true,\"points\":[{\"beat\":0,\"bpm\":90,\"ramp\":true},{\"beat\":8,\"bpm\":150}],\"meters\":[{\"bar\":1,\"numerator\":3,\"denominator\":4}]}";
    const auto dry = call ("set_tempo_map", wanted);
    test::check (! failed (dry) && ! (bool) toolJson (dry)["applied"] && (bool) toolJson (dry)["changed"]
                     && toolJson (dry)["before"]["points"].size() == 1 && toolJson (dry)["after"]["points"].size() == 2
                     && (int) toolJson (dry)["after"]["meters"][0]["numerator"] == 3,
                 "dry_run reports before and after, changed and not applied");
    test::check (xmlNow() == xmlBefore && ! s.dirty && s.tempo.points.size() == 1 && s.tempo.meters.size() == 1,
                 "dry_run leaves the project XML byte-identical and the dirty flag alone");
    test::check (failed (call ("undo", "{}")), "dry_run is no undo step");

    // Apply, then one undo restores; the points keep their ramp.
    const auto applied = call ("set_tempo_map", "{\"points\":[{\"beat\":0,\"bpm\":90,\"ramp\":true},{\"beat\":8,\"bpm\":150}],\"meters\":[{\"bar\":1,\"numerator\":3,\"denominator\":4}]}");
    test::check (! failed (applied) && (bool) toolJson (applied)["applied"] && s.tempo.points.size() == 2 && s.tempo.points[0].ramp
                     && s.tempo.meters[0].numerator == 3 && s.dirty,
                 "set_tempo_map applies the points and the meters, with the ramp");
    test::check (! failed (call ("undo", "{}")) && s.tempo.points.size() == 1 && near (s.tempo.points[0].bpm, 120.0) && s.tempo.meters[0].numerator == 4,
                 "one undo restores the tempo map and the 4/4 meter");
    test::check (failed (call ("undo", "{}")), "the apply was one undo step: a second undo has nothing to take back");
    test::check (! failed (call ("redo", "{}")) && s.tempo.points.size() == 2 && s.tempo.meters[0].numerator == 3, "redo brings the new map back");
    test::check (! failed (call ("undo", "{}")) && s.tempo.points.size() == 1, "and undo takes it back again");

    // An identical map is no change: applied, not changed, no step.
    const auto same = call ("set_tempo_map", "{\"points\":[{\"beat\":0,\"bpm\":120}],\"meters\":[{\"bar\":1,\"numerator\":4,\"denominator\":4}]}");
    test::check (! failed (same) && ! (bool) toolJson (same)["changed"] && (bool) toolJson (same)["applied"] && failed (call ("undo", "{}")),
                 "an identical map is applied as no change and makes no undo step");

    // Refusals: each names why and fix, and changes nothing.
    const auto refused = [&] (const char* tool, const juce::String& args, const char* words) {
        const auto before = xmlNow();
        const auto r = call (tool, args);
        return failed (r) && toolText (r).contains (words) && ! r["structuredContent"]["why"].toString().isEmpty()
               && ! r["structuredContent"]["fix"].toString().isEmpty() && xmlNow() == before;
    };
    test::check (refused ("set_tempo_map", "{\"points\":[{\"beat\":0,\"bpm\":500}]}", "500 bpm"), "a bpm of 500 is refused with why and fix, not clamped");
    test::check (refused ("set_tempo_map", "{\"points\":[{\"beat\":0,\"bpm\":10}]}", "10 bpm"), "a bpm of 10 is refused");
    test::check (refused ("set_tempo_map", "{\"points\":[{\"beat\":1,\"bpm\":120}]}", "first tempo point is at beat 1"), "a first point not at beat 0 is refused");
    test::check (refused ("set_tempo_map", "{\"points\":[{\"beat\":0,\"bpm\":120},{\"beat\":4,\"bpm\":100},{\"beat\":2,\"bpm\":100}]}", "not after"),
                 "points out of beat order are refused");
    test::check (refused ("set_tempo_map", "{\"points\":[{\"beat\":0,\"bpm\":120},{\"beat\":0,\"bpm\":90}]}", "not after"), "two points at one beat are refused");
    test::check (refused ("set_tempo_map", "{\"points\":[{\"beat\":15000000,\"bpm\":120}]}", "10000000"), "a point past beat 1e7 is refused");
    test::check (refused ("set_tempo_map", "{\"points\":[]}", "has no points"), "an empty tempo list is refused");
    test::check (refused ("set_tempo_map", "{\"points\":5}", "must be a list"), "points that are not a list are refused");
    test::check (refused ("set_tempo_map", "{\"meters\":[{\"bar\":2,\"numerator\":4,\"denominator\":4}]}", "starts at bar 2"), "a first meter not at bar 1 is refused");
    test::check (refused ("set_tempo_map", "{\"meters\":[{\"bar\":1,\"numerator\":3,\"denominator\":3}]}", "denominator 3"), "a denominator of 3 is refused");
    test::check (refused ("set_tempo_map", "{\"meters\":[{\"bar\":1,\"numerator\":33,\"denominator\":4}]}", "numerator 33"), "a numerator of 33 is refused");
    test::check (refused ("set_tempo_map", "{\"meters\":[{\"bar\":1,\"numerator\":4,\"denominator\":4},{\"bar\":1,\"numerator\":3,\"denominator\":4}]}", "not after"),
                 "meters on one bar are refused");
    test::check (refused ("set_tempo_map", "{\"meters\":[{\"bar\":1,\"numerator\":4.5,\"denominator\":4}]}", "whole numbers"), "a fractional numerator is refused");
    test::check (refused ("set_tempo_map", "{\"points\":[{\"beat\":0}]}", "'beat' and a 'bpm'"), "a point without a bpm is refused");
    test::check (refused ("set_tempo_map", "{}", "Nothing to set"), "set_tempo_map with neither list is refused");
    test::check (refused ("set_tempo_map", "{\"dry_run\":\"yes\",\"points\":[{\"beat\":0,\"bpm\":120}]}", "'dry_run' must be"), "a dry_run that is not true or false is refused");
    {
        juce::String many = "[";
        for (int i = 0; i <= 1000; ++i)
            many += (i > 0 ? "," : "") + juce::String ("{\"beat\":") + juce::String (i) + ",\"bpm\":120}";
        many += "]";
        test::check (refused ("set_tempo_map", "{\"points\":" + many + "}", "the most is 1000"), "1001 tempo points are refused: the cap is 1000");
    }
    test::check (refused ("convert_time", "{\"bar\":5,\"beat\":5}", "past the end of bar 5"), "convert_time: beat 5 of a 4/4 bar is past its end");
    test::check (refused ("convert_time", "{\"beat\":2}", "needs 'bar'"), "convert_time: a beat without a bar is refused");
    test::check (refused ("convert_time", "{}", "exactly one position"), "convert_time: no position is refused");
    test::check (refused ("convert_time", "{\"bar\":5,\"seconds\":8}", "exactly one position"), "convert_time: two positions are refused");
    test::check (refused ("convert_time", "{\"bar\":0}", "whole bar number from 1"), "convert_time: bar 0 is refused");
    test::check (refused ("convert_time", "{\"bar\":1.5}", "whole bar number from 1"), "convert_time: a fractional bar is refused");
    test::check (refused ("convert_time", "{\"beats\":-1}", "negative"), "convert_time: negative beats are refused");
    test::check (refused ("convert_time", "{\"seconds\":-0.5}", "negative"), "convert_time: negative seconds are refused");
    test::check (refused ("convert_time", "{\"samples\":\"x\"}", "finite number"), "convert_time: a value that is not a number is refused");
    test::check (refused ("convert_time", "{\"beats\":100000000}", "past beat 10000000"), "convert_time: a position past beat 1e7 is refused");
    test::check (failed (call ("undo", "{}")) && s.tempo.points.size() == 1 && s.tempo.meters.size() == 1 && near (s.tempo.points[0].bpm, 120.0),
                 "after every refusal the map is the 120 bpm 4/4 one and no undo step was made");
}

// [80] Beat locks (P1): a clip, a MIDI clip or a marker is sample-locked by default (a tempo change leaves it where it is) or beat-locked,
// which keeps the beat its start is on in ticks: a tempo edit moves it to that beat in the same undo step, and every edit that moves
// its start (move, trim, split, paste, a marker's move) updates the ticks. The project is version 5 only when something is locked, the
// MCP tools set the lock and list the moves of a tempo change, and a dry run lists them without changing anything
void beatLockChecks()
{
    std::printf ("[80] Beat locks (P1): a sample-locked clip does not move with the tempo; a clip locked at beat 8 moves 192000 -> 384000 at 120 -> 60 bpm, its length unchanged; one undo restores the map and the position; a move, a trim, a split and a paste update the ticks (38400, 40320, 41280, 76800); a marker keeps its beat; adoptRate keeps the beat (176400 samples at 44.1 kHz); version 5 with a lock in the XML and version 4 without, and the lock survives a save and a load; set_clip and add_marker take the lock; set_tempo_map's dry_run lists the moves and changes nothing, and applying lists them and undo restores them; a bad lock is refused; a frozen track's beat-locked clip refuses a tempo edit (set_tempo, and set_tempo_map's dry_run and apply) with why and fix and changes nothing, applies once unfrozen, and a frozen track with only sample locks is not refused\n");
    tempFolder().getChildFile ("beat").createDirectory();
    const auto wav = makeWav ("beat/clip.wav", 48000.0, 2, 48000, 0.5f, 440.0);
    juce::String err;

    // Sample-locked, the default: a tempo change leaves the clip where it is.
    {
        Session plain;
        Editor ep (plain);
        plain.addTrack (wav, "A", err);
        test::check (ep.moveClip (0, 0, 192000, err) && ! plain.tracks[0]->clips[0].beatLocked && plain.tracks[0]->clips[0].start == 192000,
                     "a clip is sample-locked by default, and a move in samples keeps it sample-locked");
        test::check (ep.setTempo (0.0, 60.0, err) && plain.tracks[0]->clips[0].start == 192000,
                     "a sample-locked clip does not move when the tempo changes (120 -> 60 bpm, still 192000 samples)");
        const auto xml = plain.toXml (tempFolder().getChildFile ("beat/plain.olympus"));
        test::check (xml->getIntAttribute ("version") == 4 && ! xml->toString().contains ("beatTicks"),
                     "a project with nothing locked is written as version 4, with no beatTicks attribute");
    }

    // Beat-locked at beat 8: 192000 samples at 120 bpm, 384000 at 60 bpm, 15360 ticks either way.
    Session s;
    Editor ed (s);
    s.addTrack (wav, "B", err);
    test::check (ed.moveClip (0, 0, 192000, err) && ed.setClipLock (0, 0, true, err) && s.tracks[0]->clips[0].beatLocked
                     && s.tracks[0]->clips[0].beatTicks == 15360 && s.tracks[0]->clips[0].start == 192000,
                 "a clip locked at beat 8 stores 15360 ticks and stays at 192000 samples at 120 bpm");
    test::check (ed.setTempo (0.0, 60.0, err) && s.tracks[0]->clips[0].start == 384000 && s.tracks[0]->clips[0].length == 48000,
                 "a beat-locked clip at beat 8 moves 192000 -> 384000 when 120 -> 60 bpm, its length unchanged");
    test::check (ed.undo() && s.tempo.points[0].bpm == 120.0 && s.tracks[0]->clips[0].start == 192000 && s.tracks[0]->clips[0].beatTicks == 15360,
                 "one undo restores the 120 bpm map and the clip's position and ticks");

    test::check (ed.moveClip (0, 0, 480000, err) && s.tracks[0]->clips[0].beatTicks == 38400 && s.tracks[0]->clips[0].start == 480000,
                 "a move of a locked clip to 480000 samples (beat 20 at 120 bpm) sets its ticks to 38400");
    test::check (ed.trimStart (0, 0, 504000, err) && s.tracks[0]->clips[0].beatTicks == 40320 && s.tracks[0]->clips[0].start == 504000
                     && s.tracks[0]->clips[0].length == 24000 && s.tracks[0]->clips[0].offset == 24000,
                 "a left trim to 504000 sets the ticks to 40320 (beat 21); the audio stays put: offset 24000, length 24000");
    const auto right = ed.splitClip (0, 0, 516000, err);
    test::check (right.valid() && s.tracks[0]->clips[1].beatLocked && s.tracks[0]->clips[1].beatTicks == 41280 && s.tracks[0]->clips[1].start == 516000
                     && s.tracks[0]->clips[0].beatTicks == 40320 && s.tracks[0]->clips[0].length == 12000,
                 "a split keeps the lock: the right half is on beat 21.5 (41280 ticks), the left keeps 40320 and is 12000 long");
    test::check (ed.copyClip (ClipRef { 0, 1, false }, err), "the right half is copied to the clipboard");
    const auto pasted = ed.pasteClip (0, 960000, err);
    test::check (pasted.valid() && s.tracks[0]->clips[(size_t) pasted.clip].beatLocked && s.tracks[0]->clips[(size_t) pasted.clip].beatTicks == 76800
                     && s.tracks[0]->clips[(size_t) pasted.clip].start == 960000,
                 "a paste keeps the lock on its new beat: 960000 samples is beat 40, 76800 ticks");

    // Adoptrate keeps the beat, not the scaled sample: 8 beats at 120 bpm is 176400 samples at 44.1 kHz.
    {
        Session r;
        Editor er (r);
        r.addTrack (wav, "R", err);
        er.moveClip (0, 0, 192000, err);
        er.setClipLock (0, 0, true, err);
        test::check (r.adoptRate (44100.0, err) && r.tracks[0]->clips[0].start == 176400 && r.tracks[0]->clips[0].beatTicks == 15360,
                     "adoptRate keeps the beat: 8 beats at 120 bpm is 176400 samples at 44.1 kHz, the ticks unchanged");
    }

    // Markers: a beat-locked marker moves with its beat, a sample marker stays.
    {
        Session mk;
        Editor em (mk);
        mk.addTrack (wav, "M", err);
        test::check (em.addMarker ("sample", 96000) == 0 && em.addMarker ("beat 8", 192000, true) == 1
                         && mk.markers[1].beatLocked && mk.markers[1].beatTicks == 15360 && ! mk.markers[0].beatLocked,
                     "a marker added with the beat lock is locked to beat 8 (15360 ticks); the other is in samples");
        test::check (em.setTempo (0.0, 60.0, err) && mk.markers[1].start == 384000 && mk.markers[0].start == 96000,
                     "the beat-locked marker moves to 384000 with the tempo; the sample marker stays at 96000");

        // The XML: version 5 with the ticks, and a save and a load keep the lock.
        const auto file = tempFolder().getChildFile ("beat/locked.olympus");
        test::check (mk.save (file, err) && mk.toXml (file)->getIntAttribute ("version") == 5 && mk.toXml (file)->toString().contains ("beatTicks"),
                     "a locked marker makes the project version 5, with beatTicks in the file");
        Session re;
        test::check (re.load (file, err) && re.markers.size() == 2 && re.markers[1].beatLocked && re.markers[1].beatTicks == 15360
                         && re.markers[1].start == 384000 && ! re.markers[0].beatLocked,
                     "a load gives the locked marker its ticks back, and the sample marker stays in samples");
    }

    // The clip's lock survives a save and a load.
    {
        const auto file = tempFolder().getChildFile ("beat/clip.olympus");
        test::check (s.save (file, err), "the project with a locked clip saves");
        Session re;
        test::check (re.load (file, err) && re.tracks[0]->clips[0].beatLocked && re.tracks[0]->clips[0].beatTicks == 40320
                         && re.tracks[0]->clips[0].start == 504000 && re.tracks[0]->clips[1].beatLocked && re.tracks[0]->clips[1].beatTicks == 41280,
                     "a load gives the locked clips their ticks back: 40320 (start 504000) and the split's 41280");
    }

    // The tools: set_clip and add_marker take the lock, set_tempo_map lists the moves (dry run and applied).
    Session v;
    Editor ev (v);
    v.addTrack (wav, "V", err);
    ev.moveClip (0, 0, 192000, err);
    McpServer server (v);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
    const auto locked = call ("set_clip", "{\"track\":0,\"clip\":0,\"lock\":\"beats\"}");
    test::check (! failed (locked) && v.tracks[0]->clips[0].beatLocked && toolJson (locked)["tracks"][0]["clips"][0]["lock"].toString() == "beats",
                 "set_clip with lock beats locks the clip, and describe reports lock beats");
    test::check (failed (call ("set_clip", "{\"track\":0,\"clip\":0,\"lock\":\"bars\"}")) && v.tracks[0]->clips[0].beatLocked,
                 "set_clip with a lock that is neither beats nor samples is refused and changes nothing");
    const auto marked = call ("add_marker", "{\"name\":\"m\",\"at_seconds\":4,\"lock\":\"beats\"}");
    test::check (! failed (marked) && toolJson (marked)["markers"][(int) toolJson (marked)["added_index"]]["lock"].toString() == "beats",
                 "add_marker with lock beats: describe reports lock beats on the new marker");

    const auto xmlBefore = v.toXml (tempFolder().getChildFile ("beat/v.olympus"))->toString();
    const auto dry = call ("set_tempo_map", "{\"dry_run\":true,\"points\":[{\"beat\":0,\"bpm\":60}]}");
    const auto moves = toolJson (dry)["moves"];
    test::check (! failed (dry) && moves.size() == 2 && moves[0]["kind"].toString() == "clip" && (int) moves[0]["track"] == 0 && (int) moves[0]["clip"] == 0
                     && moves[0]["from_samples"].toString().getLargeIntValue() == 192000 && moves[0]["to_samples"].toString().getLargeIntValue() == 384000,
                 "a dry run lists the clip's move: clip 0 of track 0, 192000 -> 384000 samples");
    test::check (toolJson (dry)["moves"][1]["kind"].toString() == "marker" && toolJson (dry)["moves"][1]["to_samples"].toString().getLargeIntValue() == 384000,
                 "a dry run lists the locked marker's move, 192000 -> 384000 samples (the marker added at 4 s)");
    test::check (v.toXml (tempFolder().getChildFile ("beat/v.olympus"))->toString() == xmlBefore && v.tracks[0]->clips[0].start == 192000
                     && v.tempo.points[0].bpm == 120.0,
                 "a dry run changes nothing: the XML, the clip and the map are as they were");
    const auto applied = call ("set_tempo_map", "{\"points\":[{\"beat\":0,\"bpm\":60}]}");
    test::check (! failed (applied) && toolJson (applied)["moves"].size() == 2 && v.tracks[0]->clips[0].start == 384000 && v.markers[0].start == 384000,
                 "applying the map moves both locked items and lists the two moves");
    test::check (! failed (call ("undo", "{}")) && v.tracks[0]->clips[0].start == 192000 && v.markers[0].start == 192000 && v.tempo.points[0].bpm == 120.0,
                 "one undo puts the map and both positions back");

    // Audio clips at 48 kHz, 120 bpm: a beat is 24000 samples and 1920 ticks, so 192000 is beat 8 (15360 ticks).
    // A duplicate lands at the clip's end (240000, beat 10, 19200 ticks); a move to 480000 is beat 20 (38400 ticks).
    {
        Session lk;
        Editor el (lk);
        lk.addTrack (wav, "L", err);
        lk.addTrack (wav, "M", err);
        el.moveClip (0, 0, 192000, err);
        el.setClipLock (0, 0, true, err);
        const auto copy = el.duplicateClip (0, 0, err);
        test::check (copy.valid() && lk.tracks[0]->clips[(size_t) copy.clip].beatLocked
                         && lk.tracks[0]->clips[(size_t) copy.clip].start == 240000 && lk.tracks[0]->clips[(size_t) copy.clip].beatTicks == 19200,
                     "a duplicate of a beat-locked clip keeps the lock: its copy is at 240000 (beat 10, 19200 ticks)");
        const auto moved = el.moveClipToTrack (0, 0, 1, 480000, err);
        test::check (moved.valid() && lk.tracks[1]->clips[(size_t) moved.clip].beatLocked && lk.tracks[1]->clips[(size_t) moved.clip].start == 480000
                         && lk.tracks[1]->clips[(size_t) moved.clip].beatTicks == 38400,
                     "a move of a locked clip to track 2 at 480000 keeps the lock: beat 20, 38400 ticks");
    }

    // MIDI clips: the lock is set on the clip, a move keeps it and updates the ticks, and set_clip's lock reaches a MIDI track's clip.
    {
        Session ms;
        Editor em (ms);
        ms.addTrack (wav, "Audio", err); // the file sets the session rate to 48 kHz, as the checks above assume
        ms.addMidiTrack ("Lead");
        test::check (em.addMidiClip (1, 0, 96000, "Melody", err).valid() && ms.tracks[1]->midiClips[0].start == 0, "a MIDI clip at 0 for the lock checks");
        test::check (em.setMidiClipLock (1, 0, true, err) && ms.tracks[1]->midiClips[0].beatLocked && ms.tracks[1]->midiClips[0].beatTicks == 0,
                     "setMidiClipLock beats locks the MIDI clip at beat 0 (0 ticks)");
        test::check (em.moveMidiClip (1, 0, 192000, err) && ms.tracks[1]->midiClips[0].start == 192000 && ms.tracks[1]->midiClips[0].beatTicks == 15360,
                     "MIDI clip move updates ticks: 192000 samples at 120 bpm is beat 8, 15360 ticks, and the lock stays");
        test::check (em.moveMidiClip (1, 0, 480000, err) && ms.tracks[1]->midiClips[0].beatLocked && ms.tracks[1]->midiClips[0].beatTicks == 38400,
                     "a second MIDI move to 480000 (beat 20) sets 38400 ticks and keeps the lock");
        test::check (em.setTempo (0.0, 60.0, err) && ms.tracks[1]->midiClips[0].start == 960000 && ms.tracks[1]->midiClips[0].beatTicks == 38400,
                     "a locked MIDI clip at beat 20 moves 480000 -> 960000 when 120 -> 60 bpm, its ticks unchanged");
        test::check (em.undo() && ms.tempo.points[0].bpm == 120.0 && ms.tracks[1]->midiClips[0].start == 480000,
                     "one undo restores the map and the MIDI clip's place");

        McpServer midiServer (ms);
        const auto callM = [&midiServer] (const char* tool, const juce::String& args) { return toolCall (midiServer, tool, args); };
        const auto failedM = [] (const juce::var& r) { return (bool) r["isError"]; };
        test::check (! failedM (callM ("set_clip", "{\"track\":1,\"clip\":0,\"lock\":\"samples\"}")) && ! ms.tracks[1]->midiClips[0].beatLocked,
                     "set_clip with lock samples on a MIDI track unlocks its MIDI clip");
        const auto locking = callM ("set_clip", "{\"track\":1,\"clip\":0,\"lock\":\"beats\"}");
        test::check (! failedM (locking) && ms.tracks[1]->midiClips[0].beatLocked && ms.tracks[1]->midiClips[0].beatTicks == 38400,
                     "set_clip with lock beats on a MIDI track locks the MIDI clip, 38400 ticks at beat 20");
        const auto refused = callM ("set_clip", "{\"track\":1,\"clip\":0,\"gain_db\":-6,\"lock\":\"samples\"}");
        test::check (failedM (refused) && toolText (refused).contains ("only 'lock'") && ms.tracks[1]->midiClips[0].beatLocked,
                     "set_clip with gain_db on a MIDI clip is refused, saying only 'lock' applies, and the lock is kept");
        test::check (failedM (callM ("set_clip", "{\"track\":1,\"clip\":0,\"gain_db\":-6}")) && failedM (callM ("set_clip", "{\"track\":1,\"clip\":0}")),
                     "set_clip on a MIDI clip without lock is refused with the reason");
        test::check (failedM (callM ("set_clip", "{\"track\":1,\"clip\":0,\"lock\":\"bars\"}")) && ms.tracks[1]->midiClips[0].beatLocked,
                     "set_clip with a lock of bars on a MIDI clip is refused and changes nothing");
    }

    // MIDI clips keep their length in beats in every tempo edit, locked or not, on every playlist, in the same undo step; there and back is exact.
    {
        Session m;
        Editor em (m);
        m.addTrack (wav, "Audio", err);
        m.addMidiTrack ("Keys");
        test::check (em.addMidiClip (1, 0, 96000, "Free", err).valid() && em.addMidiClip (1, 96000, 50001, "Locked", err).valid() && em.setMidiClipLock (1, 1, true, err)
                         && em.addMidiNote (1, 0, 3.5, 0.5, 60, 100, 1, err) >= 0,
                     "a free MIDI clip of 4 beats (96000 samples at 120 bpm) and a locked one of 50001 samples at beat 4");
        Playlist idle;
        idle.name = "Idle";
        idle.midiClips = { m.tracks[1]->midiClips[0] };
        idle.midiClips[0].start = 24000;
        Playlist playing;
        playing.name = "Playing";
        m.tracks[1]->playlists = { playing, idle };
        const auto clip = [&m] (int i) -> const MidiClip& { return m.tracks[1]->midiClips[(size_t) i]; };
        const auto idleClip = [&m]() -> const MidiClip& { return m.tracks[1]->playlists[1].midiClips[0]; };
        const auto state = [&] { return std::array<juce::int64, 6> { clip (0).start, clip (0).length, clip (1).start, clip (1).length, idleClip().start, idleClip().length }; };
        const auto original = state();

        // the dry run says what the edit then does
        McpServer ms (m);
        const juce::String slow = "\"points\":[{\"beat\":0,\"bpm\":60}]}";
        const auto dry = toolJson (toolCall (ms, "set_tempo_map", "{\"dry_run\":true," + slow))["moves"];
        test::check (dry.size() == 3 && dry[0]["kind"].toString() == "midi_clip" && dry[0]["from_samples"].toString() == "0" && dry[0]["to_samples"].toString() == "0"
                         && dry[0]["from_length_samples"].toString() == "96000" && dry[0]["to_length_samples"].toString() == "192000" && dry[1]["to_samples"].toString() == "192000"
                         && dry[1]["to_length_samples"].toString() == "100002" && dry[2]["playlist"].toString() == "Idle" && dry[2]["to_length_samples"].toString() == "192000" && state() == original,
                     "the dry run lists the three clips' new lengths (96000 -> 192000, 50001 -> 100002, the idle one) and changes nothing");
        const auto real = toolJson (toolCall (ms, "set_tempo_map", "{" + slow))["moves"];
        const std::array<juce::int64, 6> at60 { 0, 192000, 192000, 100002, 24000, 192000 };
        test::check (juce::JSON::toString (real) == juce::JSON::toString (dry) && state() == at60, "the real edit lists the same and does it: 120 -> 60 bpm doubles the lengths; the free starts stay, the locked one is on beat 4");
        test::check (m.tracks[0]->clips[0].start == 0 && m.tracks[0]->clips[0].length == 48000, "the audio clip does not change");
        {
            juce::MidiBuffer events;
            Session::collectMidiEvents (m.tracks[1]->midiClips, m.tempo, 168000, 512, events);
            bool sounds = false;
            for (const auto e : events) sounds = sounds || (e.getMessage().isNoteOn() && e.samplePosition == 0);
            test::check (sounds, "the note on beat 3.5 (sample 168000 at 60 bpm, past the old end) sounds");
        }
        toolCall (ms, "undo", "{}");
        test::check (state() == original && m.tempo.points[0].bpm == 120.0, "one undo restores the map, the starts and the lengths");
        toolCall (ms, "redo", "{}");
        test::check (state() == at60 && m.tempo.points[0].bpm == 60.0, "one redo makes them again");
        toolCall (ms, "undo", "{}");

        // no drift: 200 changes through odd tempos and back to 120
        for (int i = 0; i < 200; ++i)
            em.setTempo (0.0, i % 2 == 0 ? 37.3 + i : 211.7 - i * 0.7, err);
        test::check (em.setTempo (0.0, 120.0, err) && state() == original, "200 odd tempos and back to 120 bpm: the starts and the lengths (96000, 50001 and the idle 96000) are exactly as before");

        // a point added inside a clip, ramped and removed
        test::check (em.setTempo (2.0, 60.0, err) && clip (0).length == 144000 && idleClip().length == 168000, "60 bpm from beat 2: a clip of 2 + 2 beats is 144000 samples, the idle one of 1 + 3 beats 168000");
        const double endBeat = m.tempo.samplesToBeats ((double) clip (0).end());
        test::check (em.setTempoRamp (0, true, err) && clip (0).length != 144000 && std::abs (m.tempo.samplesToBeats ((double) clip (0).end()) - endBeat) < 1.0e-4, "with a ramp to it the clip still ends on beat 4");
        test::check (em.setTempoRamp (0, false, err) && em.removeTempo (1, err) && state() == original, "the ramp off and the point removed: as before");

        // a length changed by hand is the one kept from then on
        test::check (em.resizeMidiClip (1, 0, 24000, err) && em.setTempo (0.0, 60.0, err) && clip (0).length == 48000 && em.setTempo (0.0, 120.0, err) && clip (0).length == 24000, "a clip resized to one beat keeps one beat");

        // the tempo a MIDI file brings on import reaches the clips that were there
        const auto fast = tempFolder().getChildFile ("beat/fast.mid");
        {
            Session f;
            Editor ef (f);
            f.addTrack (wav, "A", err);
            f.addMidiTrack ("N");
            ef.setTempo (0.0, 240.0, err);
            ef.addMidiClip (1, 0, 48000, "N", err);
            ef.addMidiNote (1, 0, 0.0, 1.0, 60, 100, 1, err);
            test::check (ef.exportMidi (fast, 1, -1, err), "a MIDI file at 240 bpm is written: " + err);
        }
        test::check (em.importMidiFile (fast, 0, -1, true, err) && std::abs (m.tempo.points[0].bpm - 240.0) < 0.01 && clip (0).length == 12000 && clip (1).start == 48000 && idleClip().length == 48000,
                     "importing it with its tempo keeps the beats: one beat is 12000 samples at 240 bpm, the locked clip on beat 4 is at 48000");
        test::check (em.undo() && clip (0).length == 24000 && clip (1).start == 96000, "one undo puts them back");

        // a frozen track refuses a clip that would move, not one whose length follows
        test::check (em.freezeTrack (1, tempFolder().getChildFile ("beat/frozen-midi.wav"), err) && ! em.setTempo (0.0, 60.0, err) && err.contains ("frozen"),
                     "a frozen track with a locked MIDI clip at beat 4 refuses the change");
        test::check (em.unfreezeTrack (1, err) && em.setMidiClipLock (1, 1, false, err) && em.freezeTrack (1, tempFolder().getChildFile ("beat/frozen-midi2.wav"), err) && em.setTempo (0.0, 60.0, err) && clip (0).length == 48000,
                     "with only sample locks it applies, and the length keeps its beats: " + err);
    }

    // A frozen track plays its baked audio: a tempo edit that would move one of its beat-locked clips is refused (why and fix, nothing
    // changed, no undo step); unfrozen it applies; a frozen track with only sample-locked clips is not refused.
    {
        Session fs;
        Editor ef (fs);
        fs.addTrack (wav, "F", err);
        test::check (ef.moveClip (0, 0, 192000, err) && ef.setClipLock (0, 0, true, err) && fs.tracks[0]->clips[0].beatLocked,
                     "a clip locked at beat 8 on the track to freeze");
        const auto frozenWav = tempFolder().getChildFile ("beat/frozen.wav");
        test::check (ef.freezeTrack (0, frozenWav, err) && fs.tracks[0]->frozen, "the track is frozen");
        const auto frozenXml = fs.toXml (tempFolder().getChildFile ("beat/frozen.olympus"))->toString();

        test::check (! ef.setTempo (0.0, 60.0, err) && err.contains ("Track 'F' is frozen") && err.contains ("unfreeze")
                         && fs.tempo.points[0].bpm == 120.0 && fs.tracks[0]->clips[0].start == 192000,
                     "a frozen track's beat-locked clip refuses set_tempo's change, naming the track, the map and the clip unchanged");
        test::check (fs.toXml (tempFolder().getChildFile ("beat/frozen.olympus"))->toString() == frozenXml,
                     "the refused tempo change leaves the project XML byte-identical");

        McpServer fServer (fs);
        const auto callF = [&fServer] (const char* tool, const juce::String& args) { return toolCall (fServer, tool, args); };
        const auto failedF = [] (const juce::var& r) { return (bool) r["isError"]; };
        const juce::String tempoMapArgs = "\"points\":[{\"beat\":0,\"bpm\":60}]";
        const auto dryF = callF ("set_tempo_map", "{\"dry_run\":true," + tempoMapArgs + "}");
        test::check (failedF (dryF) && toolText (dryF).contains ("frozen") && toolText (dryF).contains ("unfreeze"),
                     "set_tempo_map's dry_run is refused with the frozen track's why and fix");
        const auto applyF = callF ("set_tempo_map", "{" + tempoMapArgs + "}");
        test::check (failedF (applyF) && fs.tempo.points[0].bpm == 120.0 && fs.toXml (tempFolder().getChildFile ("beat/frozen.olympus"))->toString() == frozenXml,
                     "set_tempo_map refuses the apply too, and the project XML is unchanged");

        test::check (ef.unfreezeTrack (0, err) && ef.setTempo (0.0, 60.0, err) && fs.tracks[0]->clips[0].start == 384000,
                     "after unfreeze the same tempo change applies and the beat-locked clip moves to 384000");

        // Only sample-locked clips on a frozen track: nothing is moved, so nothing is refused.
        Session fq;
        Editor eq (fq);
        fq.addTrack (wav, "Q", err);
        test::check (eq.moveClip (0, 0, 192000, err) && ! fq.tracks[0]->clips[0].beatLocked, "a sample-locked clip on the track to freeze");
        test::check (eq.freezeTrack (0, tempFolder().getChildFile ("beat/frozen-q.wav"), err) && fq.tracks[0]->frozen,
                     "the sample-locked track is frozen");
        test::check (eq.setTempo (0.0, 60.0, err) && fq.tempo.points[0].bpm == 60.0 && fq.tracks[0]->clips[0].start == 192000,
                     "a frozen track with only sample-locked clips is not refused: the tempo changes and the clip stays at 192000");
    }
}
