// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Takes, punch, loop recording and monitoring.

#include "../Support.h"

void monitorChecks()
{
    std::printf ("[30] Monitor chain: a gain changes the playback block, bypass restores it, switching it does not click, a delay is in time across blocks, a busy lock or an empty chain leaves the block alone\n");
    tempFolder().getChildFile ("mon").createDirectory();
    const auto wav = makeWav ("mon/m.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    test::addTestPlugins (s.catalog);
    s.addTrack (wav, "M", err);
    test::check (s.addMonitorPlugin ("test gain", -1, err) && s.monitor.size() == 1 && s.monitor[0]->instance != nullptr, "a plugin goes in the monitor chain");
    test::check (! s.addMonitorPlugin ("nope", -1, err) && err.isNotEmpty() && s.monitor.size() == 1, "an unknown plugin is refused and nothing is added");

    juce::AudioBuffer<float> in (2, 1300), out (2, 1300);
    fillSine (in, 440.0, 0.5f, 48000.0);
    setMonitorGain (s, 0, 6.0);
    const float six = juce::Decibels::decibelsToGain (6.0f);
    out.makeCopyOf (in);
    s.processMonitor (out);
    test::check (scaledBy (out, in, six), "the playback block goes through the monitor gain (+6 dB, 1300 samples in one call)");
    // CORRECTION switched while it plays: a constant shows every step. Blocks of 300: the switch runs over the ends of several
    const auto switched = [&s] (bool bypass, std::vector<float>& heard)
    {
        s.setMonitorBypass (bypass);
        heard.clear();
        for (int block = 0; block < 40; ++block)
        {
            juce::AudioBuffer<float> level (2, 300);
            for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::fill (level.getWritePointer (ch), 0.25f, 300);
            s.processMonitor (level);
            for (int i = 0; i < 300; ++i) heard.push_back (level.getSample (1, i));
        }
    };
    const auto largestStep = [] (const std::vector<float>& heard, float before)
    {
        float largest = 0.0f;
        for (const float v : heard) { largest = juce::jmax (largest, std::abs (v - before)); before = v; }
        return largest;
    };
    std::vector<float> heard;
    switched (true, heard);
    test::check (largestStep (heard, 0.25f * six) < 0.002f && heard.back() == 0.25f, "CORRECTION off crosses over to the mix without a step: " + juce::String (largestStep (heard, 0.25f * six)));
    out.makeCopyOf (in);
    s.processMonitor (out);
    test::check (sameAudio (out, in), "the chain's bypass leaves the block as it was");
    switched (false, heard);
    test::check (largestStep (heard, 0.25f) < 0.002f && std::abs (heard.back() - 0.25f * six) < 1e-6f, "CORRECTION on crosses over to the chain without a step: " + juce::String (largestStep (heard, 0.25f)));
    test::check (s.setMonitorPluginBypass (0, true, err), "a plugin of the chain can be bypassed");
    s.settleMonitor();   // as a start does: switched while stopped, it is there at once (bypassFadeChecks)
    out.makeCopyOf (in);
    s.processMonitor (out);
    test::check (sameAudio (out, in) && s.monitorLatency() == 0, "a bypassed plugin does nothing");
    test::check (s.setMonitorPluginBypass (0, false, err), "and it is put back");
    s.settleMonitor();
    out.makeCopyOf (in);
    s.processMonitor (out);
    test::check (scaledBy (out, in, six), "with the bypass off the gain is back");

    Session d;
    test::addTestPlugins (d.catalog);
    d.addTrack (wav, "D", err);
    test::check (d.addMonitorPlugin ("test delay", -1, err) && d.monitorLatency() == 64, "a delay in the monitor chain reports its latency");
    juce::AudioBuffer<float> impulse (2, 1300);
    impulse.clear();
    impulse.setSample (0, 0, 0.5f);
    impulse.setSample (1, 0, 0.5f);
    d.processMonitor (impulse);
    bool inTime = true;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 1300; ++i)
            if (std::abs (impulse.getSample (ch, i) - (i == 64 ? 0.5f : 0.0f)) > 1e-6f)
                inTime = false;
    test::check (inTime, "the delay plays the impulse 64 samples later, across the block boundaries at 512 and 1024");
    {
        // off for a while, then on again
        juce::AudioBuffer<float> quiet (2, 300);
        impulse.clear();
        d.processMonitor (impulse);
        d.setMonitorBypass (true);
        for (int i = 0; i < 20; ++i) { quiet.clear(); d.processMonitor (quiet); }
        d.setMonitorBypass (false);
        quiet.clear();
        quiet.setSample (0, 250, 0.5f);      // goes in while the chain is not heard yet
        d.processMonitor (quiet);
        test::check (quiet.getSample (0, 250) == 0.5f, "just switched on, the mix itself is heard until the chain has run in");
        float later = 0.0f;
        for (int i = 0; i < 20; ++i) { quiet.clear(); d.processMonitor (quiet); later = juce::jmax (later, quiet.getMagnitude (0, 300)); }
        test::check (later == 0.0f, "and what went through the chain unheard does not come after it");
    }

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
        out.makeCopyOf (in);
        s.processMonitor (out);
        test::check (sameAudio (out, in), "while the lock is busy the block is left as it is");
        release = true;
        holder.join();
    }
    {
        // a chain that is loaded switched off, over an empty one that was on
        const auto file = tempFolder().getChildFile ("mon/off.xml");
        juce::StringArray problems;
        s.setMonitorBypass (true);
        Session fresh;
        test::addTestPlugins (fresh.catalog);
        fresh.addTrack (wav, "F", err);
        out.makeCopyOf (in);
        fresh.processMonitor (out);
        test::check (s.saveMonitor (file, err) && fresh.loadMonitor (file, problems) && fresh.monitorBypass && fresh.monitor.size() == 1, "a switched-off chain is saved and loaded: " + err);
        out.makeCopyOf (in);
        fresh.processMonitor (out);
        test::check (sameAudio (out, in), "loaded switched off, nothing of it is heard");
        s.setMonitorBypass (false);
    }
    test::check (s.removeMonitorPlugin (0, err) && ! s.removeMonitorPlugin (0, err), "a plugin leaves the chain; a place that is not there is refused");
    out.makeCopyOf (in);
    s.processMonitor (out);
    test::check (sameAudio (out, in), "an empty chain leaves the block as it was");
}

// Takes the notes of its track (so the track's own synth is quiet) and gives silence, as an instrument with no sound chosen does.
struct KeysPlugin : test::GainPlugin
{
    KeysPlugin() : GainPlugin ("Test Keys", 0) {}
    bool acceptsMidi() const override { return true; }
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override { b.clear(); }
};

void bypassFadeChecks()
{
    std::printf ("[30b] One plugin's bypass crosses over while it plays (an insert before and after the fader, the master, an instrument, MONITOR); switched while stopped it is there at once\n");
    tempFolder().getChildFile ("fade").createDirectory();
    const auto wav = makeWav ("fade/low.wav", 48000.0, 2, 96000, 0.25f, 100.0);   // a slow sine: its own steps are below 0.007 with the gain
    juce::String err;
    Session s;
    test::addTestPlugins (s.catalog);
    s.addTrack (wav, "L", err);
    test::check (s.addPlugin (0, "Test Gain", -1, err) && s.addPlugin (0, "Test Gain", -1, err) && s.setPluginPoint (0, 1, true, err)
                     && s.addMasterPlugin ("Test Gain", -1, err) && s.addMonitorPlugin ("Test Gain", -1, err), "a plugin in every place: " + err);
    const auto six = [] (Slot& slot)
    {
        auto* p = dynamic_cast<juce::RangedAudioParameter*> (slot.instance->getParameters()[0]);
        p->setValue (p->convertTo0to1 (6.0f));
    };
    juce::int64 pos = 0;
    float before = 0.0f;
    // plays 30 blocks of 300 on, and gives the largest step between two samples and the peak of the last ten blocks
    const auto play = [&] (float& peak)
    {
        float step = 0.0f;
        peak = 0.0f;
        for (int b = 0; b < 30; ++b)
        {
            juce::AudioBuffer<float> out (2, 300);
            s.processBlock (out, pos);
            s.processMonitor (out);
            pos += 300;
            for (int i = 0; i < 300; ++i)
            {
                const float v = out.getSample (0, i);
                step = juce::jmax (step, std::abs (v - before));
                before = v;
                if (b >= 20) peak = juce::jmax (peak, std::abs (v));
            }
        }
        return step;
    };
    struct Place { const char* name; Slot* slot; std::function<bool (bool)> bypass; };
    const Place places[] = {
        { "before the fader", s.tracks[0]->chain[0].get(), [&] (bool b) { return s.setBypass (0, 0, b, err); } },
        { "after the fader", s.tracks[0]->chain[1].get(), [&] (bool b) { return s.setBypass (0, 1, b, err); } },
        { "on the master", s.masterChain[0].get(), [&] (bool b) { return s.bypassMasterPlugin (0, b, err); } },
        { "in MONITOR", s.monitor[0].get(), [&] (bool b) { return s.setMonitorPluginBypass (0, b, err); } },
    };
    for (const auto& place : places)
    {
        auto* p = dynamic_cast<juce::RangedAudioParameter*> (place.slot->instance->getParameters()[0]);
        six (*place.slot);
        pos = 0;
        s.requestDelayClear (true);
        s.settleMonitor();
        float peak = 0.0f;
        play (peak);
        // a quarter into the sine's period (480 samples), so a cut would be at its largest
        const auto toThePeak = [&]
        {
            juce::AudioBuffer<float> out (2, 120);
            s.processBlock (out, pos);
            s.processMonitor (out);
            pos += 120;
            before = out.getSample (0, 119);
        };
        pos = 9600;
        toThePeak();
        test::check (std::abs (before) > 0.4f && place.bypass (true), juce::String (place.name) + ": it plays with its gain: " + juce::String (before));
        const float off = play (peak);
        test::check (off < 0.01f && std::abs (peak - 0.25f) < 0.001f, juce::String (place.name) + ", off without a step: " + juce::String (off) + ", then " + juce::String (peak));
        pos = 9600;
        toThePeak();
        place.bypass (false);
        const float on = play (peak);
        test::check (on < 0.01f && std::abs (peak - 0.4988f) < 0.001f, juce::String (place.name) + ", on without a step: " + juce::String (on) + ", then " + juce::String (peak));

        // stopped (the transport asks for a clear at its next start): there at once
        place.bypass (true);
        pos = 9600;
        s.requestDelayClear (true);
        s.settleMonitor();
        toThePeak();
        test::check (std::abs (before - 0.25f) < 0.001f, juce::String (place.name) + ", switched off while stopped, the first block is without it: " + juce::String (before));
        place.bypass (false);
        pos = 9600;
        s.requestDelayClear (true);
        s.settleMonitor();
        toThePeak();
        test::check (std::abs (before - 0.4988f) < 0.001f, juce::String (place.name) + ", switched on while stopped, the first block has it: " + juce::String (before));
        p->setValue (p->convertTo0to1 (0.0f));
    }

    // an export does not hear the crossover: switched off while it plays, and exported at once, is exported without it from the first sample
    {
        six (*s.tracks[0]->chain[0]);
        float peak = 0.0f;
        pos = 0;
        play (peak);
        test::check (s.setBypass (0, 0, true, err), "off just before an export");
        RenderOptions opts;
        opts.folder = tempFolder().getChildFile ("fade/out");
        opts.bits = 32;
        RenderResult res;
        test::check (s.renderStems (opts, res, err), "exported: " + err);
        const auto mix = readWav (opts.folder.getChildFile ("mix.wav"));
        test::check (std::abs (mix.getMagnitude (0, 0, 480) - 0.25f) < 0.001f, "the export's first 10 ms are without the plugin: " + juce::String (mix.getMagnitude (0, 0, 480)));
        test::check (s.setBypass (0, 0, false, err) && s.renderStems (opts, res, err), "and with it again: " + err);
        const auto with = readWav (opts.folder.getChildFile ("mix.wav"));
        test::check (std::abs (with.getMagnitude (0, 0, 480) - 0.4988f) < 0.001f, "the next export has it from the start: " + juce::String (with.getMagnitude (0, 0, 480)));
    }

    // a MIDI track's instrument: the track's own synth holds a note and crosses over to it (silent here: it gets silence and passes it on)
    {
        Session m;
        test::addTestPlugins (m.catalog);
        const int track = m.addMidiTrack ("M");
        MidiClip clip;
        clip.length = 441000;
        clip.notes.push_back ({ 0.0, 16.0, 45, 100, 1 });
        m.tracks[0]->midiClips.push_back (clip);
        test::check (track == 0 && m.setTrackInstrument (0, "Test Gain", err) && m.bypassTrackInstrument (0, true, err), "a note and a bypassed instrument: " + err);
        float last = 0.0f, step = 0.0f, usual = 0.0f, loud = 0.0f;
        for (int b = 0; b < 80; ++b)
        {
            if (b == 40) test::check (m.bypassTrackInstrument (0, false, err), "the instrument goes on");
            juce::AudioBuffer<float> out (2, 300);
            m.processBlock (out, b * 300);
            for (int i = 0; i < 300; ++i)
            {
                const float v = out.getSample (0, i);
                auto& largest = b < 40 ? usual : step;
                largest = juce::jmax (largest, std::abs (v - last));
                last = v;
                if (b < 40) loud = juce::jmax (loud, std::abs (v));
            }
        }
        test::check (loud > 0.01f && step <= usual * 1.1f && std::abs (last) < 1e-6f,
                     "the synth fades out under the instrument: step " + juce::String (step) + " beside its own " + juce::String (usual) + ", then " + juce::String (last));

        // a MIDI plugin in the chain takes the synth's place too; off again, the synth comes back for the next note
        Session k;
        test::addTestPlugins (k.catalog);
        k.catalog.addInternal (test::GainPlugin::description ("Test Keys"), [] (double, int) { return std::make_unique<KeysPlugin>(); });
        k.addMidiTrack ("K");
        k.tracks[0]->midiClips.push_back (clip);
        test::check (k.addPlugin (0, "Test Keys", -1, err) && k.setBypass (0, 0, true, err), "a note and a bypassed MIDI plugin: " + err);
        last = step = usual = loud = 0.0f;
        for (int b = 0; b < 80; ++b)
        {
            if (b == 40) test::check (k.setBypass (0, 0, false, err), "the MIDI plugin goes on");
            juce::AudioBuffer<float> out (2, 300);
            k.processBlock (out, b * 300);
            for (int i = 0; i < 300; ++i)
            {
                const float v = out.getSample (0, i);
                auto& largest = b < 40 ? usual : step;
                largest = juce::jmax (largest, std::abs (v - last));
                last = v;
                if (b < 40) loud = juce::jmax (loud, std::abs (v));
            }
        }
        test::check (loud > 0.01f && step <= usual * 1.1f && std::abs (last) < 1e-6f,
                     "the synth fades out under the MIDI plugin: step " + juce::String (step) + " beside its own " + juce::String (usual) + ", then " + juce::String (last));
    }

    // late and half wet: the plugin's own dry signal waits for it, also while it fades out and in
    {
        Session d;
        test::addTestPlugins (d.catalog);
        d.addTrack (wav, "D", err);
        test::check (d.addPlugin (0, "Test Delay", -1, err) && d.setPluginWet (0, 0, 0.5f, err), "a late plugin at wet 0.5: " + err);
        float last = 0.0f, step = 0.0f;
        for (int b = 0; b < 120; ++b)
        {
            if (b == 40 || b == 80) d.setBypass (0, 0, b == 40, err);
            juce::AudioBuffer<float> out (2, 300);
            d.processBlock (out, b * 300);
            for (int i = 0; i < 300; ++i)
            {
                if (b >= 39) step = juce::jmax (step, std::abs (out.getSample (0, i) - last));
                last = out.getSample (0, i);
            }
        }
        test::check (step < 0.005f, "off and on without a step: " + juce::String (step));
    }
}

void monitorStateChecks()
{
    std::printf ("[31] Monitor chain: processBlock and the renders are the same with it; it is not in the project; saved apart, a missing plugin keeps its settings; described\n");
    const auto dir = tempFolder().getChildFile ("monst");
    dir.createDirectory();
    const auto wav = makeWav ("monst/a.wav", 48000.0, 2, 9600, 0.4f, 300.0);
    juce::String err;
    Session s;
    test::addTestPlugins (s.catalog);
    s.addTrack (wav, "R", err);
    test::check (s.setChain (0, { "test gain" }, err), "a track with a plugin");
    setGain (s, 0, 0, -4.0);

    const auto play = [&s]
    {
        juce::AudioBuffer<float> all (2, 9600);
        for (juce::int64 start = 0; start < 9600; start += kBlockSize)
        {
            const int n = (int) juce::jmin ((juce::int64) kBlockSize, 9600 - start);
            juce::AudioBuffer<float> block (2, n);
            s.processBlock (block, start);
            for (int ch = 0; ch < 2; ++ch)
                all.copyFrom (ch, (int) start, block, ch, 0, n);
        }
        return all;
    };
    const auto before = play();
    test::check (s.addMonitorPlugin ("test delay", -1, err), "a delay goes in the monitor chain");
    test::check (sameAudio (before, play()), "processBlock plays the same with the monitor chain in place");

    RenderOptions o;
    RenderResult without, with;
    s.removeMonitorPlugin (0, err);
    o.folder = dir.getChildFile ("without");
    test::check (s.renderStems (o, without, err), "a render with no monitor chain: " + err);
    s.addMonitorPlugin ("test delay", -1, err);
    o.folder = dir.getChildFile ("with");
    test::check (s.renderStems (o, with, err), "a render with the monitor chain: " + err);
    test::check (with.stems.size() == 1 && without.stems.size() == 1
                     && sameAudio (readWav (juce::File (with.stems[0].file)), readWav (juce::File (without.stems[0].file)))
                     && sameAudio (readWav (juce::File (with.mixFile)), readWav (juce::File (without.mixFile))),
                 "the stem and the mix are the same sample for sample with the monitor chain");

    const auto project = dir.getChildFile ("p.olympus");
    test::check (s.save (project, err) && ! project.loadFileAsString().contains ("Test Delay"), "the project file does not hold the monitor chain");

    const auto settings = dir.getChildFile ("settings.xml");
    const auto file = Settings::monitorFile (settings);
    test::check (file.getFileName() == "monitor.xml" && file.getParentDirectory() == settings.getParentDirectory(), "the monitor chain is kept beside the settings, as monitor.xml");
    s.addMonitorPlugin ("test gain", -1, err);
    setMonitorGain (s, 1, -3.0);
    s.setMonitorPluginBypass (0, true, err);
    test::check (s.saveMonitor (file, err), "the chain is saved: " + err);

    Session t;
    test::addTestPlugins (t.catalog);
    juce::StringArray warnings;
    test::check (t.loadMonitor (file, warnings) && warnings.isEmpty() && t.monitor.size() == 2 && t.monitor[0]->bypass && ! t.monitor[1]->bypass
                     && std::abs (monitorGainOf (t, 1) + 3.0) < 1e-3,
                 "the chain comes back: its plugins, their bypass and their settings");

    juce::MemoryBlock kept;
    kept.append ("abc", 3);
    dir.getChildFile ("gone.xml").replaceWithText ("<OlympusMonitor version=\"1\" bypass=\"0\"><Plugin plugin=\"Gone Plugin\" bypass=\"1\" state=\""
                                                   + kept.toBase64Encoding() + "\"/></OlympusMonitor>");
    Session u;
    test::addTestPlugins (u.catalog);
    juce::StringArray gone;
    test::check (u.loadMonitor (dir.getChildFile ("gone.xml"), gone) && u.monitor.size() == 1 && u.monitor[0]->instance == nullptr && gone.size() == 1
                     && u.monitor[0]->savedState.matches ("abc", 3),
                 "a missing plugin is a warning, stays in the chain and keeps its settings");
    const auto again = dir.getChildFile ("again.xml");
    test::check (u.saveMonitor (again, err), "saved again");
    Session v;
    test::addTestPlugins (v.catalog);
    juce::StringArray twice;
    test::check (v.loadMonitor (again, twice) && v.monitor.size() == 1 && v.monitor[0]->savedState.matches ("abc", 3) && v.monitor[0]->bypass,
                 "and loaded again its settings and bypass are still there");

    dir.getChildFile ("project.xml").replaceWithText ("<OlympusProject version=\"2\"/>");
    juce::StringArray bad;
    test::check (! v.loadMonitor (dir.getChildFile ("project.xml"), bad) && bad.size() == 1 && v.monitor.size() == 1, "a file that is not a monitor chain is refused, and the chain stays");

    const auto d = v.describe();
    test::check (d["monitor"].size() == 1 && d["monitor"][0]["plugin"].toString() == "Gone Plugin" && ! (bool) d["monitor"][0]["installed"] && (bool) d["monitor"][0]["bypass"],
                 "describe() lists the monitor chain with its plugins, bypass and installed flags");
}

void recorderChecks()
{
    std::printf ("[32] Recorder: two inputs in odd blocks, a mono take, two armed tracks, a second take never overwrites, no armed track is refused\n");
    const auto dir = tempFolder().getChildFile ("rec");
    dir.deleteRecursively();
    const double rate = 48000.0;
    const int frames = 24000; // half a second
    std::vector<std::vector<float>> in (2, std::vector<float> ((size_t) frames));
    for (int i = 0; i < frames; ++i)
    {
        in[0][(size_t) i] = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / rate);
        in[1][(size_t) i] = 0.25f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 2000.0 * i / rate);
    }

    Recorder rec;
    rec.prepare (rate, 512);
    juce::String err;
    Session s;
    s.addEmptyTrack ("Vox");
    s.addEmptyTrack ("Gtr");
    test::check (! beginRecording (rec, s, dir, rate, err) && err.contains ("armed") && ! rec.isRecording(), "no armed track: the start is refused, and the reason says why");
    test::check (s.setTrackArm (0, true, err) && s.setTrackArm (1, true, err) && s.setTrackInput (0, 0, 1, err) && s.setTrackInput (1, 1, -1, err),
                 "two tracks are armed, on different inputs");
    test::check (! s.setTrackInput (0, -1, 0, err) && ! s.setTrackArm (9, true, err) && s.tracks[0]->inputLeft == 0, "a bad input or track is refused and changes nothing");
    err.clear();
    test::check (beginRecording (rec, s, dir, rate, err) && rec.isRecording(), "the armed tracks start recording: " + err);

    feedRecorder (rec, in, frames);
    test::check (rec.framesRecorded() == frames, "every frame pushed is counted");
    test::check (std::abs (rec.inputPeak (0) - 0.5f) < 0.01f && rec.inputPeak (0) == 0.0f, "the meter reads the peak of input 0, and reading it resets it");

    const auto first = rec.stop();
    test::check (! rec.isRecording() && first.size() == 2 && rec.samplesDropped() == 0, "stop ends both takes, and nothing was dropped");
    test::check (first.size() == 2 && first[0].file.getFileName() == "Vox-take-1.wav" && first[1].file.getFileName() == "Gtr-take-1.wav"
                     && first[0].track == 0 && first[1].track == 1 && first[0].frames == frames && first[1].frames == frames,
                 "one file per take, named after its track, with every frame in it");
    if (first.size() == 2)
    {
        double fileRate = 0.0;
        const auto vox = readWav (first[0].file, &fileRate);
        const auto gtr = readWav (first[1].file);
        test::check (vox.getNumSamples() == frames && fileRate == rate && isFloatFile (first[0].file), "the file has the length, the rate and float samples");
        test::check (maxError (vox, 0, in[0]) < 1e-6 && maxError (vox, 1, in[1]) < 1e-6, "Vox holds input 0 on the left and input 1 on the right, within 1e-6");
        test::check (maxError (gtr, 0, in[1]) < 1e-6 && maxError (gtr, 1, in[1]) < 1e-6, "a mono take (input 1) is copied to both channels");
    }

    std::vector<std::vector<float>> quieter = in;
    for (auto& ch : quieter)
        for (auto& x : ch)
            x *= 0.1f;
    Recorder again;
    again.prepare (rate, 512);
    err.clear();
    test::check (beginRecording (again, s, dir, rate, err), "a second start in the same folder: " + err);
    feedRecorder (again, quieter, frames);
    const auto second = again.stop();
    test::check (second.size() == 2 && second[0].file.getFileName() == "Vox-take-2.wav" && second[1].file.getFileName() == "Gtr-take-2.wav",
                 "the second take gets the next number");
    test::check (first.size() == 2 && readWav (first[0].file).getNumSamples() == frames && maxError (readWav (first[0].file), 0, in[0]) < 1e-6,
                 "and the first take is not overwritten");

    // the meters with only some inputs switched on: they read the active ones by their absolute number, and an input that is off stays
    // silent. No take runs: the meters are kept anyway (push runs on every block the opening and start guards pass).
    {
        Recorder subset;
        juce::BigInteger on;
        on.setBit (1);
        on.setBit (3);
        subset.prepare (rate, 512, on);
        std::vector<float> a (256, 0.5f), b (256, 0.25f);
        const float* ptrs[2] = { a.data(), b.data() };
        subset.push (ptrs, 2, 256);
        test::check (std::abs (subset.inputPeak (1) - 0.5f) < 1e-6f && std::abs (subset.inputPeak (3) - 0.25f) < 1e-6f
                         && subset.inputPeak (0) == 0.0f && subset.inputPeak (2) == 0.0f,
                     "the meters read the active inputs by their absolute number; an input that is off stays silent");
    }
}

void finishChecks()
{
    std::printf ("[33] Finish: a take lands on its track minus the latency (never before 0); a session without a rate takes the take's; one undo removes all takes\n");
    const auto dir = tempFolder().getChildFile ("fin");
    dir.createDirectory();
    const auto file44 = makeWav ("fin/t.wav", 44100.0, 2, 44100, 0.5f, 440.0);
    const auto file44b = makeWav ("fin/u.wav", 44100.0, 2, 22050, 0.5f, 440.0);
    juce::String err;
    Session s;
    s.addEmptyTrack ("A");
    s.addEmptyTrack ("B");
    test::check (s.sampleRate == 0.0, "a new session has no rate");
    Editor ed (s);
    const std::vector<Recorder::Finished> takes { { 0, file44, 44100 }, { 1, file44b, 22050 } };
    test::check (finishRecording (takes, 10000, 2000, ed, err) && s.sampleRate == 44100.0, "both takes are added, and the session takes the recording's rate: " + err);
    test::check (s.tracks[0]->clips.size() == 1 && s.tracks[0]->clips[0].start == 8000 && s.tracks[0]->clips[0].length == 44100,
                 "track A: the take starts 2000 samples before where recording began");
    test::check (s.tracks[1]->clips.size() == 1 && s.tracks[1]->clips[0].start == 8000 && s.tracks[1]->clips[0].length == 22050, "track B: the same place, its own length");
    test::check (ed.undoLabel() == "Record" && ed.undo() && s.tracks[0]->clips.empty() && s.tracks[1]->clips.empty(), "one undo step removes both takes");
    test::check (ed.redo() && s.tracks[0]->clips.size() == 1 && s.tracks[1]->clips.size() == 1, "and redo puts them back");

    Session c;
    c.addEmptyTrack ("C");
    Editor ec (c);
    const std::vector<Recorder::Finished> early { { 0, file44, 44100 }, { 0, file44b, 0 } };
    test::check (finishRecording (early, 500, 2000, ec, err) && c.tracks[0]->clips.size() == 1 && c.tracks[0]->clips[0].start == 0 && c.sampleRate == 44100.0,
                 "a take that would start before 0 starts at 0; an empty take adds nothing");
    test::check (c.tracks[0]->clips[0].offset == 1500 && c.tracks[0]->clips[0].length == 44100 - 1500,
                 "and its head that falls before 0 is skipped: the offset is the part before 0 (1500), so the rest plays on time");

    // a take starting at 100 with 441 samples of latency: placed at 0, its first 341 samples skipped
    Session h;
    h.addEmptyTrack ("H");
    Editor eh (h);
    test::check (finishRecording ({ { 0, file44, 44100 } }, 100, 441, eh, err) && h.tracks[0]->clips.size() == 1 && h.tracks[0]->clips[0].start == 0
                     && h.tracks[0]->clips[0].offset == 341 && h.tracks[0]->clips[0].length == 44100 - 341,
                 "start 100, latency 441: the clip starts at 0 from sample 341 of the file");
    Session z;
    z.addEmptyTrack ("Z");
    Editor ez (z);
    test::check (finishRecording ({ { 0, file44, 44100 } }, 100, 0, ez, err) && z.tracks[0]->clips[0].start == 100 && z.tracks[0]->clips[0].offset == 0
                     && z.tracks[0]->clips[0].length == 44100, "latency 0: the take is placed where recording began, unchanged");
    Session t;
    t.addEmptyTrack ("T");
    Editor et (t);
    err.clear();
    test::check (! finishRecording ({ { 0, file44, 300 } }, 100, 441, et, err) && t.tracks[0]->clips.empty() && err.contains ("was not placed"),
                 "a take shorter than its latency is not placed, and the reason says so");
}

void deviceRateChecks()
{
    std::printf ("[35] The session follows the device's rate: an empty session takes it, its monitor chain is set up again, a session with clips is converted once\n");
    juce::String err;
    Session s;
    test::addTestPlugins (s.catalog);
    test::check (s.addMonitorPlugin ("test gain", -1, err) && s.monitor.size() == 1 && s.monitor[0]->instance != nullptr, "a monitor plugin is added before any rate is known");
    auto* mon = dynamic_cast<test::GainPlugin*> (s.monitor[0]->instance.get());
    test::check (mon != nullptr && mon->preparedRate == 48000.0, "it is set up at 48 kHz, the default, while the session has no rate");
    test::check (s.adoptRate (44100.0, err) && s.sampleRate == 44100.0 && s.tempo.sampleRate == 44100.0, "an empty session takes the device's 44.1 kHz");
    test::check (mon != nullptr && mon->preparedRate == 44100.0, "and the monitor chain is set up again at it");
    s.addEmptyTrack ("Empty");
    test::check (s.addPlugin (0, "test gain", -1, err), "a plugin on the empty track");
    auto* g = dynamic_cast<test::GainPlugin*> (s.tracks[0]->chain[0]->instance.get());
    test::check (g != nullptr && g->preparedRate == 44100.0, "the track's plugin is set up at 44.1 kHz");
    test::check (s.adoptRate (96000.0, err) && g->preparedRate == 96000.0 && mon->preparedRate == 96000.0, "96 kHz: the track's plugin and the monitor chain are set up again");
    test::check (s.adoptRate (96000.0, err) && s.sampleRate == 96000.0, "the same rate changes nothing");
    test::check (! s.adoptRate (0.0, err) && err.isNotEmpty() && s.sampleRate == 96000.0, "a rate of zero is refused, with the reason");

    Session c;
    test::addTestPlugins (c.catalog);
    auto src = makeWav ("rate-src.wav", 48000.0, 2, 48000, 0.5f, 440.0);
    test::check (c.addTrack (src, "Shared", err) && c.addClip (0, src, 24000, err) == 1, "a track with two clips of one file, the second at 0.5 s");
    c.tracks[0]->clips[0].fadeIn = 480;
    test::check (c.addMarker ("Mid", 24000) == 0, "a marker at 0.5 s");
    c.loopStart = 12000;
    c.loopEnd = 36000;
    c.loopOn = true;
    test::check (c.length() == 72000, "the session is 1.5 s long at 48 kHz");
    test::check (c.adoptRate (44100.0, err) && c.sampleRate == 44100.0, "the session is converted to 44.1 kHz");
    auto& a = c.tracks[0]->clips[0];
    auto& b = c.tracks[0]->clips[1];
    test::check (a.audio != nullptr && a.audio.get() == b.audio.get() && std::abs (a.audio->getNumSamples() - 44100) <= 1, "the one buffer is still shared by both clips, now 44100 samples");
    test::check (std::abs (a.length - 44100) <= 1 && std::abs (b.start - 22050) <= 1 && std::abs (b.length - 44100) <= 1,
                 test::fmt ("the clips keep their seconds: 1 s, the second at 0.5 s (%d, %d, %d samples)", (int) a.length, (int) b.start, (int) b.length));
    test::check (std::abs (c.markers[0].start - 22050) <= 1 && std::abs (c.loopStart - 11025) <= 1 && std::abs (c.loopEnd - 33075) <= 1 && std::abs (a.fadeIn - 441) <= 1,
                 "the marker, the loop and the fade are scaled by the same ratio");
    test::check (std::abs (c.tempo.sampleRate - 44100.0) < 0.5 && c.length() == b.end() && std::abs (c.length() - 66150) <= 1, "the tempo's rate follows, and the session's length is 1.5 s");

    RenderOptions o;
    o.folder = tempFolder().getChildFile ("converted");
    RenderResult r;
    test::check (c.renderStems (o, r, err) && r.stems.size() == 1, "a render after the conversion writes its stem");
    double renderedRate = 0.0;
    const auto rendered = readWav (juce::File (r.stems[0].file), &renderedRate);
    test::check (std::abs (renderedRate - 44100.0) < 0.5 && std::abs (rendered.getNumSamples() - (int) c.length()) <= 1,
                 test::fmt ("the stem is 44.1 kHz and as long as the session (%d samples)", rendered.getNumSamples()));

    const auto file = tempFolder().getChildFile ("converted.olympus");
    test::check (c.save (file, err), "saved after the conversion");
    Session d;
    test::addTestPlugins (d.catalog);
    test::check (d.load (file, err) && std::abs (d.sampleRate - 44100.0) < 0.5 && d.tracks[0]->clips.size() == 2 && d.tracks[0]->clips[0].audio != nullptr
                     && std::abs (d.tracks[0]->length() - 66150) <= 1, "the project reloads at 44.1 kHz with its clips and length");
    test::check (c.adoptRate (48000.0, err) && std::abs (c.tracks[0]->length() - 72000) <= 2, "back to 48 kHz: the length is 72000 samples again");
    test::check (c.adoptRate (44100.0, err) && c.tracks[0]->clips[0].audio.get() == c.tracks[0]->clips[1].audio.get(), "and to 44.1 kHz again, the buffer still shared");
}

// [46] R3.12: Recorder::push latches recording and holds busy across the entire multi-chunk call.
void recorderChunkAtomicityChecks()
{
    std::printf ("[46] Recorder::push: busy and latched recording keep frames a multiple of block and align sample 0 to first true\n");
    const auto dir = tempFolder().getChildFile ("rec-atom");
    dir.deleteRecursively();
    dir.createDirectory();

    for (int cycle = 0; cycle < 10; ++cycle)
    {
        Recorder rec;
        rec.prepare (48000.0, 64); // 256 = 4 * blockMax
        Session s;
        s.addEmptyTrack ("T");
        s.tracks[0]->armed = true;

        std::atomic<bool> stopWorker { false };
        std::atomic<int> blocksPushed { 0 };
        std::atomic<int> firstTrueBlock { -1 };

        std::thread audioThread ([&]
        {
            std::vector<float> l (256), r (256);
            int idx = 0;
            while (! stopWorker.load())
            {
                const float tag = (float) (idx + 1);
                std::fill (l.begin(), l.end(), tag);
                std::fill (r.begin(), r.end(), tag);
                const float* ptrs[2] = { l.data(), r.data() };
                if (rec.push (ptrs, 2, 256))
                {
                    int expected = -1;
                    firstTrueBlock.compare_exchange_strong (expected, idx);
                }
                ++idx;
                blocksPushed.fetch_add (1);
                std::this_thread::sleep_for (std::chrono::microseconds (150));
            }
        });

        while (blocksPushed.load() < 5)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));

        juce::String err;
        test::check (beginRecording (rec, s, dir, 48000.0, err), "beginRecording succeeds on cycle " + juce::String (cycle));
        const int atStart = blocksPushed.load();
        while (blocksPushed.load() < atStart + 10)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));

        const auto done = rec.stop();
        stopWorker.store (true);
        audioThread.join();

        const int firstIdx = firstTrueBlock.load();
        test::check (firstIdx >= 0, "push returned true for the first recorded block");
        test::check (done.size() == 1 && done[0].frames == rec.framesRecorded(), "finished lane frames match framesRecorded()");
        test::check (done[0].frames > 0 && done[0].frames % 256 == 0,
                     test::fmt ("recorded frames (%lld) is a positive multiple of 256 (no mid-block tearing)", (long long) done[0].frames));

        const auto wav = readWav (done[0].file);
        test::check (wav.getNumSamples() == (int) done[0].frames, "WAV sample count matches finished frames");
        bool aligned = true;
        const int numBlocks = wav.getNumSamples() / 256;
        for (int k = 0; k < numBlocks && aligned; ++k)
        {
            const float expectedVal = (float) (firstIdx + k + 1);
            for (int i = 0; i < 256; ++i)
            {
                if (std::abs (wav.getSample (0, k * 256 + i) - expectedVal) > 1e-5f)
                {
                    aligned = false;
                    break;
                }
            }
        }
        test::check (aligned, "WAV sample 0 aligns identically with firstTrueBlock and every 256-sample chunk is intact");
    }
    dir.deleteRecursively();
}

// [56] The take's start is decided inside its first write: Recorder::push latches it under the busy flag stop() waits for, so a stop at the
// first block cannot consume -1; an input past the recorder's own limit says so; finishRecording gives back the clips it placed.
void takeStartAndLimitChecks()
{
    std::printf ("[56] Recorder: push latches the take's start with its first write (a stop in flight still gets it), the 64-input limit has its own reason, finishRecording returns the clips it placed, the opening guard is raised after the counters are cleared\n");
    const auto dir = tempFolder().getChildFile ("take-start");
    dir.deleteRecursively();
    dir.createDirectory();
    juce::String err;
    std::vector<std::vector<float>> in (2, std::vector<float> (256, 0.25f));
    const float* ptrs[2] = { in[0].data(), in[1].data() };

    {
        Recorder rec;
        rec.prepare (48000.0, 256);
        test::check (! rec.push (ptrs, 2, 256, 4800) && rec.takeStartSample() == -1, "with no take running nothing is written and no start is latched");
        Session s;
        s.addEmptyTrack ("Vox");
        test::check (s.setTrackArm (0, true, err) && s.setTrackInput (0, 0, 1, err), "a track is armed");
        test::check (beginRecording (rec, s, dir, 48000.0, err) && rec.takeStartSample() == -1, "the take starts with no block written yet: " + err);
        test::check (rec.push (ptrs, 2, 256, 4800) && rec.takeStartSample() == 4800, "the first block written latches the take's start");
        test::check (rec.push (ptrs, 2, 256, 5056) && rec.takeStartSample() == 4800, "a later block does not move it");
        test::check (rec.push (ptrs, 2, 256) && rec.takeStartSample() == 4800, "a block given without a playhead changes nothing");
        const auto done = rec.stop();
        test::check (done.size() == 1 && done[0].frames == 768 && rec.takeStartSample() == 4800, "stop returns with the start it waited for");
    }

    {
        // A stop that comes while the first push is still writing waits for it, so the start it latched is there when stop() returns (the
        // old shape stored it in the caller, after the busy scope, where a stop could come between the write and its start).
        Recorder rec;
        rec.prepare (48000.0, 4096);
        Session s;
        s.addEmptyTrack ("Vox");
        test::check (s.setTrackArm (0, true, err) && s.setTrackInput (0, 0, 1, err) && beginRecording (rec, s, dir, 48000.0, err),
                     "a second take starts: " + err);
        std::vector<float> big (1 << 19, 0.25f);
        const float* one[1] = { big.data() };
        std::thread audio ([&] { rec.push (one, 1, (int) big.size (), 9000); });
        for (int waited = 0; rec.framesRecorded() == 0 && waited < 5000; ++waited)   // until the long block is being written: the take is stopped while it is
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        const auto done = rec.stop();
        audio.join();
        test::check (rec.takeStartSample() == 9000, "the stop that came mid-write still gets the first block's start, not -1");
        test::check (done.size() == 1 && done[0].frames > 0 && done[0].frames % 4096 == 0 && done[0].frames <= rec.framesRecorded(),
                     test::fmt ("and the file holds whole blocks of what the write accepted (%lld of %lld pushed)",
                                (long long) (done.empty() ? -1 : (long long) done[0].frames), (long long) rec.framesRecorded()));
    }

    {
        // the input the recorder cannot record at all says so by itself, and the counters of a take begin with it
        Recorder rec;
        rec.prepare (48000.0, 256);
        const std::vector<Recorder::Take> past { { 0, Recorder::kMaxInputs, -1, "Many" } };
        test::check (! rec.start (past, dir, 48000.0, err) && err.contains ("past the recorder's 64-input limit")
                         && ! err.contains ("not switched on"),
                     "an input past the recorder's limit is refused with its own reason: " + err);
        Session s;
        s.addEmptyTrack ("Vox");
        test::check (s.setTrackArm (0, true, err) && s.setTrackInput (0, 0, 1, err) && beginRecording (rec, s, dir, 48000.0, err),
                     "a take on a real input starts: " + err);
        test::check (rec.samplesSkippedWhileOpening() == 0 && rec.takeStartSample() == -1, "a new take begins with nothing skipped and no start");
        rec.countSkippedWhileOpening (480);
        rec.countSkippedWhileOpening (0);
        test::check (rec.samplesSkippedWhileOpening() == 480, "the frames that arrived while the files opened are counted");
        const auto done = rec.stop();
        test::check (done.empty() || done[0].frames == 0, "and none of them was written");
        test::check (beginRecording (rec, s, dir, 48000.0, err) && rec.samplesSkippedWhileOpening() == 0 && rec.takeStartSample() == -1,
                     "the next take begins with nothing skipped and no start");
    }

    {
        // The guard and the counters are one decision (review finding 3): Recorder::start clears the take's counters and only then raises
        // the caller's "the files are still opening" flag, so the caller cannot raise it over the counters of the take before it (which is
        // how a counted block got erased), and a block counted while the guard was up is there when the take stops.
        std::atomic<bool> opening { false };
        err.clear();
        Recorder rec;
        rec.prepare (48000.0, 256);
        Session s;
        s.addEmptyTrack ("Vox");
        test::check (s.setTrackArm (0, true, err) && s.setTrackInput (0, 0, 1, err)
                         && beginRecording (rec, s, dir, 48000.0, err, &opening) && err.isEmpty(),
                     "a take starts with the caller's guard given to start: " + err);
        test::check (opening.load() && rec.samplesSkippedWhileOpening() == 0 && rec.takeStartSample() == -1,
                     "start raised the guard itself, over this take's own fresh counters");
        rec.countSkippedWhileOpening (256);   // what the callback does with a block that arrived while the guard was up
        const auto done = rec.stop();
        test::check (rec.samplesSkippedWhileOpening() == 256 && (done.empty() || done[0].frames == 0),
                     "the counted head survives the take: " + juce::String (rec.samplesSkippedWhileOpening()) + " samples skipped, none written");
        test::check (beginRecording (rec, s, dir, 48000.0, err, &opening) && opening.load() && rec.samplesSkippedWhileOpening() == 0,
                     "and the next take clears the count and raises the guard again: " + err);
        rec.stop();
    }

    {
        // finishRecording gives back the clips it placed: the window selects those, not any clip that starts at the same sample
        const auto wav = makeWav ("take-start/placed.wav", 48000.0, 2, 4800, 0.5f, 440.0);
        Session s;
        s.addEmptyTrack ("A");
        s.addEmptyTrack ("B");
        Editor ed (s);
        std::vector<ClipRef> placed;
        const std::vector<Recorder::Finished> takes { { 1, wav, 4800 }, { 0, wav, 0 } };
        test::check (finishRecording (takes, 10000, 2000, ed, err, &placed) && placed.size() == 1
                         && placed[0].track == 1 && placed[0].clip == 0 && s.tracks[1]->clips.size() == 1,
                     "the clip a take became is returned, and the take with no frames gives nothing");
        const std::vector<Recorder::Finished> again { { 0, wav, 4800 } };
        std::vector<ClipRef> second;
        test::check (finishRecording (again, 10000, 0, ed, err, &second) && second.size() == 1 && second[0].track == 0 && second[0].clip == 0,
                     "and the next take's clip too, on its own track");
        test::check (finishRecording (again, 10000, 0, ed, err), "a caller that does not want the clips still gets its answer");
    }

    dir.deleteRecursively();
}

// [73] Punch (F5): Editor::setPunch's refusals and undo, the XML round trip and the rate scale, a take trimmed to the punch range at the stop
// (the spec's numbers, and the takes that end before the punch-in or start after the punch-out), and MCP set_punch with its refusals
void punchChecks()
{
    std::printf ("[73] Punch (F5): setPunch refuses end <= start, a negative start and layered off (the reason); one undo; the XML round trip; the rate scale; a take trimmed to the punch at the stop; a take before or after the punch is not placed and named; MCP set_punch and its refusal\n");
    const juce::String needLayers (juce::CharPointer_UTF8 ("Punch needs layered clips (Project \xE2\x96\xB8 Layered clips): a punched take must replace what lies under it."));
    juce::String err;
    {
        Session s;
        s.addEmptyTrack ("P");
        Editor ed (s);
        test::check (! ed.setPunch (true, 48000, 48000, err) && err == "Punch end must be after punch start.", "setPunch: an end equal to the start is refused, with the reason: " + err);
        test::check (! ed.setPunch (true, 96000, 48000, err) && ! s.punchOn, "setPunch: an end before the start is refused and nothing changes");
        test::check (! ed.setPunch (true, -1, 48000, err) && err == "Punch start cannot be negative.", "setPunch: a negative start is refused, with the reason");
        test::check (ed.setLayered (false) && ! s.layered, "the session is not layered for the next check");
        const bool refusedLayers = ! ed.setPunch (true, 48000, 96000, err);
        test::check (refusedLayers && err == needLayers && ! s.punchOn, "setPunch on a session that is not layered is refused with the exact reason");
        test::check (ed.setPunch (false, 48000, 96000, err) && ! s.punchOn && s.punchStart == 48000 && s.punchEnd == 96000, "turning the punch off is allowed without layers and keeps the range");
        test::check (ed.setLayered (true) && ed.setPunch (true, 48000, 96000, err) && s.punchOn && s.punchStart == 48000 && s.punchEnd == 96000,
                     "with layers on the punch is set");
        test::check (ed.undoLabel() == "Punch" && ed.undo() && ! s.punchOn && s.punchStart == 48000 && s.punchEnd == 96000,
                     "one undo step takes the punch on again off, and gives back the range the step before had");
        test::check (ed.redo() && s.punchOn && s.punchEnd == 96000, "redo brings it back");
        test::check (ed.setLayered (false) && ! s.punchOn, "switching layers off takes the punch off in the same step");
    }
    {
        // the XML round trip: the attributes next to the loop's, and a file that is not layered loads with the punch off
        const auto file = tempFolder().getChildFile ("punch73/song.olympus");
        file.getParentDirectory().createDirectory();
        {
            Session s;
            s.addEmptyTrack ("P");
            s.punchOn = true;
            s.punchStart = 48000;
            s.punchEnd = 96000;
            test::check (s.save (file, err), "a project with a punch is saved");
        }
        Session t;
        test::check (t.load (file, err) && t.punchOn && t.punchStart == 48000 && t.punchEnd == 96000, "the punch is back after a load");
        const auto xml = t.toXml (file.getParentDirectory());
        test::check (xml != nullptr && xml->getBoolAttribute ("punchOn") && xml->getStringAttribute ("punchStart") == "48000" && xml->getStringAttribute ("punchEnd") == "96000",
                     "the punch is written as project attributes");
        Session u;
        u.addEmptyTrack ("P");
        u.layered = false;
        u.punchOn = true;
        u.punchStart = 48000;
        u.punchEnd = 96000;
        test::check (u.save (file, err) && u.load (file, err) && ! u.punchOn && u.punchStart == 48000, "a file that is not layered loads with the punch off");
    }
    {
        // the rate scale: the punch points move with the loop when the session's rate changes
        Session s;
        test::check (s.adoptRate (48000.0, err), "the session takes 48 kHz");
        s.addEmptyTrack ("R");
        s.punchOn = true;
        s.punchStart = 48000;
        s.punchEnd = 96000;
        test::check (s.adoptRate (96000.0, err) && s.punchStart == 96000 && s.punchEnd == 192000, "adoptRate 48000 to 96000 doubles the punch points");
    }
    {
        // the spec's numbers: a 4 s take at 48 kHz recorded from 0 with 100 samples of latency, punch 1 s to 2 s
        Session s;
        s.addEmptyTrack ("P");
        Editor ed (s);
        const auto take = makeWav ("punch73/four-seconds.wav", 48000.0, 2, 192000, 0.5f, 440.0);
        const std::pair<juce::int64, juce::int64> punch { 48000, 96000 };
        std::vector<ClipRef> placed;
        test::check (finishRecording ({ { 0, take, 192000 } }, 0, 100, ed, err, &placed, &punch) && s.tracks[0]->clips.size() == 1,
                     "the take is placed with the punch");
        const auto& c = s.tracks[0]->clips[0];
        test::check (c.start == 48000 && c.length == 48000 && c.offset == 48100, "the clip starts at 48000, is 48000 long, and its offset is 48100");
        test::check (ed.undoLabel() == "Record" && ed.undo() && s.tracks[0]->clips.empty(), "the punched take is one undo step");
    }
    {
        // a take that ends before the punch-in is not placed and is named; a take that starts after the punch-out likewise; the rest are placed
        Session s;
        s.addEmptyTrack ("Early");
        s.addEmptyTrack ("Live");
        s.addEmptyTrack ("Late");
        Editor ed (s);
        const auto early = makeWav ("punch73/early.wav", 48000.0, 2, 48000, 0.5f, 440.0);
        const auto live = makeWav ("punch73/live.wav", 48000.0, 2, 192000, 0.5f, 440.0);
        const auto late = makeWav ("punch73/late.wav", 48000.0, 2, 48000, 0.5f, 440.0);
        const std::pair<juce::int64, juce::int64> punch { 96000, 144000 };
        const std::vector<Recorder::Finished> takes { { 0, early, 48000 }, { 1, live, 192000 }, { 2, late, 48000 } };
        test::check (! finishRecording (takes, 0, 0, ed, err, nullptr, &punch), "not every take is placed");
        test::check (err.contains ("ended before the punch-in") && err.contains ("early.wav"), "the take that ends before the punch-in is named: " + err);
        test::check (s.tracks[0]->clips.empty() && s.tracks[2]->clips.empty() && s.tracks[1]->clips.size() == 1
                     && s.tracks[1]->clips[0].start == 96000 && s.tracks[1]->clips[0].length == 48000 && s.tracks[1]->clips[0].offset == 96000,
                     "the take that spans the punch is trimmed to it; the other two are not placed");
        const std::vector<Recorder::Finished> after { { 2, late, 48000 } };
        s.tracks[1]->clips.clear();
        test::check (! finishRecording (after, 200000, 0, ed, err, nullptr, &punch) && err.contains ("started after the punch-out") && s.tracks[2]->clips.empty(),
                     "a take that starts after the punch-out is not placed and is named: " + err);
    }
    {
        // MCP set_punch: validated before any change; its refusals are error results with the reason
        Session s;
        s.addEmptyTrack ("M");
        McpServer server (s);
        const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
        const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
        test::check (s.adoptRate (48000.0, err), "the MCP session takes 48 kHz, so seconds can be placed");
        const auto first = call ("set_punch", "{\"start_seconds\":1,\"end_seconds\":2}");
        test::check (! failed (first) && s.punchOn && s.punchStart == 48000 && s.punchEnd == 96000,
                     "set_punch: one to two seconds, on by default");
        const auto bad = call ("set_punch", "{\"start_seconds\":2,\"end_seconds\":1}");
        test::check (failed (bad) && toolText (bad).contains ("must be after") && s.punchStart == 48000 && s.punchEnd == 96000,
                     "set_punch: an end before the start is an error result and changes nothing");
        test::check (failed (call ("set_punch", "{\"start_seconds\":1,\"end_beats\":2,\"start_beats\":1}")), "set_punch: two positions for one edge is an error");
        s.layered = false;
        const auto refused = call ("set_punch", "{\"start_beats\":0,\"end_beats\":4}");
        test::check (failed (refused) && toolText (refused).contains ("layered clips") && s.punchStart == 48000,
                     "set_punch on a session that is not layered is an error result with the reason, and nothing changes");
        test::check (! failed (call ("set_punch", "{\"on\":false,\"start_seconds\":0.5,\"end_seconds\":1.5}")) && ! s.punchOn && s.punchStart == 24000,
                     "set_punch with on false sets the range without layers");
    }
}

// [74] Software input monitoring (F6): Editor::setTrackMonitor refuses a bus and a MIDI track, is one undo step, and drives the flag that the
// callback reads; the XML attribute (absent is off); describe(); MCP set_track's monitor with a refusal that changes nothing; and a render writes
// a monitoring track's clips, never its input
void monitoringChecks()
{
    std::printf ("[74] Software input monitoring (F6): setTrackMonitor refuses a bus and a MIDI track, is one undo step, keeps anyMonitoring, the XML attribute (absent is off), describe(), MCP set_track monitor with its refusal, and a render writes the clips of a monitoring track\n");
    juce::String err;
    {
        // the Editor setter: refusals, one undo step, and the flag the audio callback reads
        Session s;
        s.addEmptyTrack ("Mic");
        const int bus = s.addBusTrack ("Bus", err);
        const int midi = s.addMidiTrack ("Keys");
        s.setTrackArm (0, true, err);
        Editor ed (s);
        test::check (! ed.setTrackMonitor (bus, MonitorMode::In, err) && err.contains ("no input to monitor"), "a bus track has no input to monitor: refused with the reason");
        test::check (! ed.setTrackMonitor (midi, MonitorMode::Auto, err) && err.contains ("no input to monitor"), "a MIDI track is refused too");
        test::check (! ed.setTrackMonitor (7, MonitorMode::In, err) && err == "No track 7", "a track that does not exist is refused");
        test::check (! s.anyMonitoring.load(), "a refused setter changes no flag");
        test::check (ed.setTrackMonitor (0, MonitorMode::Auto, err) && s.tracks[0]->monitor == MonitorMode::Auto, "an armed audio track takes Auto");
        test::check (s.anyMonitoring.load(), "anyMonitoring is on while an armed track monitors");
        test::check (ed.setTrackMonitor (0, MonitorMode::In, err) && s.tracks[0]->monitor == MonitorMode::In, "and In");
        test::check (ed.undoLabel() == "Input monitoring" && ed.undo() && s.tracks[0]->monitor == MonitorMode::Auto,
                     "one undo step gives back the mode before it");
        test::check (ed.undo() && s.tracks[0]->monitor == MonitorMode::Off && ! s.anyMonitoring.load(), "undo again gives back Off, and the flag goes off");
        test::check (ed.redo() && ed.redo() && s.tracks[0]->monitor == MonitorMode::In && s.anyMonitoring.load(), "redo brings In back and the flag with it");
        test::check (s.setTrackArm (0, false, err) && ! s.anyMonitoring.load(), "disarming the track turns the flag off, so the callback hands over no inputs");
    }
    {
        // the XML attribute: written as off, auto or in; an absent one loads as off (a project from before F6)
        const auto dir = tempFolder().getChildFile ("monitor74");
        dir.deleteRecursively();
        dir.createDirectory();
        const auto file = dir.getChildFile ("song.olympus");
        {
            Session s;
            s.addEmptyTrack ("Mic");
            s.setTrackArm (0, true, err);
            Editor ed (s);
            test::check (ed.setTrackMonitor (0, MonitorMode::In, err), "the mode is set before the save");
            test::check (s.save (file, err), "a project with a monitoring track is saved");
        }
        Session t;
        test::check (t.load (file, err) && t.tracks[0]->monitor == MonitorMode::In && t.anyMonitoring.load(), "the mode is back after a load, and the flag with it");
        const auto xml = t.toXml (dir);
        test::check (xml != nullptr && xml->getChildByName ("Track") != nullptr && xml->getChildByName ("Track")->getStringAttribute ("monitor") == "in",
                     "the track carries monitor=\"in\"");
        auto old = t.toXml (dir);
        for (auto* e : old->getChildWithTagNameIterator ("Track"))
            e->removeAttribute ("monitor");
        Session u;
        test::check (u.restoreEditXml (*old) && u.tracks[0]->monitor == MonitorMode::Off && ! u.anyMonitoring.load(),
                     "a track with no monitor attribute loads as off");
        const auto desc = t.describe();
        test::check (desc["tracks"][0]["monitor"].toString() == "in", "describe() shows the mode as off, auto or in");
    }
    {
        // MCP set_track: the value is validated before anything changes; a bus or a MIDI track is refused
        Session s;
        s.addEmptyTrack ("Mic");
        s.addBusTrack ("Bus", err);
        McpServer server (s);
        const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
        test::check (! failed (toolCall (server, "set_track", "{\"track\":0,\"monitor\":\"auto\"}")) && s.tracks[0]->monitor == MonitorMode::Auto,
                     "set_track monitor auto is set");
        const auto loud = toolCall (server, "set_track", "{\"track\":0,\"monitor\":\"loud\"}");
        test::check (failed (loud) && toolText (loud).contains ("'monitor' must be") && s.tracks[0]->monitor == MonitorMode::Auto,
                     "set_track monitor \"loud\" is refused with the reason, and the mode stays");
        const auto mixed = toolCall (server, "set_track", "{\"track\":0,\"gain_db\":-3,\"monitor\":\"loud\"}");
        test::check (failed (mixed) && s.tracks[0]->gainDb == 0.0f, "a refused monitor refuses the whole call: the fader does not move");
        test::check (failed (toolCall (server, "set_track", "{\"track\":1,\"monitor\":\"in\"}")), "a bus track is refused for monitor, with the reason");
        const auto good = toolCall (server, "set_track", "{\"track\":0,\"monitor\":\"in\"}");
        test::check (! failed (good) && s.tracks[0]->monitor == MonitorMode::In && toolJson (good)["tracks"][0]["monitor"].toString() == "in",
                     "set_track monitor in is set and describe() shows it");
    }
    {
        // a render never monitors: a monitoring track writes its clips, at their level
        Session s;
        tempFolder().getChildFile ("mon74").createDirectory();
        test::check (s.addTrack (makeWav ("mon74/tone.wav", 48000.0, 2, 48000, 0.3f, 440.0), "Mic", err), "a track with a 0.3 tone is added");
        s.setTrackArm (0, true, err);
        Editor ed (s);
        test::check (ed.setTrackMonitor (0, MonitorMode::In, err), "the track monitors In");
        RenderOptions o;
        o.folder = tempFolder().getChildFile ("mon74-render");
        RenderResult r;
        test::check (s.renderStems (o, r, err) && r.stems.size() == 1, "the render runs: " + err);
        test::check (r.stems.size() == 1 && r.stems[0].peakDb > -90.0, "the monitoring track's stem is the clips, not silence");
        test::check (r.stems.size() == 1 && std::abs (r.stems[0].peakDb - (-10.46)) < 0.5, test::fmt ("and at the clip's level, 0.3 (-10.5 dB): got %.2f dB", r.stems.size() == 1 ? r.stems[0].peakDb : 0.0));
    }
    {
        // a frozen track never monitors: its live input is silence in the stopped pass, and its frozen audio is not played then either
        tempFolder().getChildFile ("mon74f").createDirectory();
        Session s;
        test::check (s.addTrack (makeWav ("mon74f/imp.wav", 48000.0, 2, 4800, 0.25f, 0.0, 100, 32), "Mic", err), "a frozen-check track with an impulse is added");
        s.setTrackArm (0, true, err);
        Editor ed (s);
        test::check (ed.setTrackMonitor (0, MonitorMode::In, err), "the track monitors In");
        std::vector<float> live (256, 0.5f);
        const float* byInput[Recorder::kMaxInputs] {};
        byInput[0] = live.data();
        s.setLiveInputs (byInput, Recorder::kMaxInputs, 256);
        juce::AudioBuffer<float> before (2, 256);
        s.processMonitoringOnly (before, 0);
        test::check (before.getMagnitude (0, 0, 256) > 0.1f, "control: the armed track monitors the 0.5 DC input in the stopped pass");
        test::check (ed.freezeTrack (0, tempFolder().getChildFile ("mon74f-frozen.wav"), err) && s.tracks[0]->frozen, "the track is frozen");
        juce::AudioBuffer<float> after (2, 256);
        after.clear();
        s.processMonitoringOnly (after, 0);
        test::check (after.getMagnitude (0, 0, 256) == 0.0f && after.getMagnitude (1, 0, 256) == 0.0f,
                     "a frozen track never monitors: silence in the stopped pass, its frozen audio included");
        s.setLiveInputs (nullptr, 0, 0);
    }
}

// [76] Loop recording (F8): loopPasses gives the spec's passes (and with a latency, the shifted ones), a short pass is dropped; finishRecording
// puts each pass as a layered clip of one take group (the last pass on top), and each pass reads the file where the formula says; the top pass
// plays; compTake comps a range of a take and promoteTake puts a take on top, both one undo step each; the XML round trip of the take fields and
// the TAKES flag; a MIDI loop take's notes in arrival order, one held across the wrap; MCP comp_take and promote_take with their refusals
void loopRecordingChecks()
{
    std::printf ("[76] Loop recording (F8): loopPasses gives the passes of the spec (and the latency's shift), a short pass is dropped; finishRecording makes one clip per pass in one take group, the last pass on top, each pass reading the file where it should; the top pass plays; compTake and promoteTake with their undo; the XML round trip of takeGroup, takeIndex, comp and showTakes; a MIDI loop take in arrival order, a note held across the wrap; MCP comp_take and promote_take with their refusals\n");
    juce::String err;
    const juce::int64 kLoopEnd = 48000;   // a loop of 0.0 to 1.0 s at 48 kHz

    // 1. the passes: 3.25 s recorded from 0.25 s, no latency: pass 0 is 0.75 s at 0.25 s, then whole loops, the last one cut to what was recorded
    {
        const auto p = loopPasses (156000, 12000, 0, 0, kLoopEnd, 4800);
        test::check (p.size() == 4 && p[0].fileOffset == 0 && p[0].length == 36000 && p[0].timelineStart == 12000,
                     test::fmt ("loopPasses: pass 0 is at 0.25 s for 0.75 s (%d passes)", (int) p.size()));
        test::check (p.size() == 4 && p[1].fileOffset == 36000 && p[2].fileOffset == 84000 && p[3].fileOffset == 132000,
                     "loopPasses: the passes 1 to 3 start at file offsets 36000, 84000 and 132000");
        test::check (p.size() == 4 && p[1].length == 48000 && p[2].length == 48000 && p[3].length == 24000 && p[1].timelineStart == 0 && p[3].timelineStart == 0,
                     "loopPasses: the passes 1 and 2 are a whole loop each at 0; the last is cut to the 0.5 s recorded (not 1 s)");
        // with a latency of 100 samples every file offset moves by 100 and pass 0 starts 100 samples earlier
        const auto q = loopPasses (156000, 12000, 100, 0, kLoopEnd, 4800);
        test::check (q.size() == 4 && q[0].timelineStart == 11900 && q[0].length == 36100 && q[1].fileOffset == 36100 && q[2].fileOffset == 84100
                         && q[3].fileOffset == 132100,
                     "with a latency of 100 the offsets shift by 100 and pass 0 starts at 0.25 s minus 100 samples");
        // a pass shorter than the minimum is dropped: 85000 frames leave 1000 samples for pass 2
        const auto r = loopPasses (85000, 12000, 0, 0, kLoopEnd, 4800);
        test::check (r.size() == 2 && r[1].fileOffset == 36000, "a pass under the minimum length is dropped (2 passes for 85000 frames)");
    }

    // 2. finishRecording with a loop on a ramp file: one clip per pass, layers rising, one take group, and each pass plays its file samples
    Session s;
    s.addEmptyTrack ("Gtr");
    Editor ed (s);
    const auto ramp = makeRamp76 ("loop76-ramp.wav", 156000);
    const std::pair<juce::int64, juce::int64> loop { 0, kLoopEnd };
    std::vector<ClipRef> placed;
    const std::vector<Recorder::Finished> takes { { 0, ramp, 156000 } };
    test::check (finishRecording (takes, 12000, 0, ed, err, &placed, nullptr, &loop, 4800) && placed.size() == 4,
                 "a loop take on a ramp is placed as 4 passes: " + err);
    const auto& clips = s.tracks[0]->clips;
    test::check (clips.size() == 4 && clips[0].start == 12000 && clips[0].offset == 0 && clips[0].length == 36000,
                 "pass 0: at 0.25 s, from the file's start, for 0.75 s");
    test::check (clips.size() == 4 && clips[1].start == 0 && clips[1].offset == 36000 && clips[1].length == 48000
                     && clips[2].offset == 84000 && clips[3].offset == 132000 && clips[3].length == 24000,
                 "passes 1 to 3: at 0, from 36000, 84000 and 132000 in the file");
    bool layersRise = clips.size() == 4;
    for (size_t i = 1; layersRise && i < clips.size(); ++i)
        layersRise = clips[i].layer > clips[i - 1].layer;
    test::check (layersRise, "the layers rise with the pass: the last pass is on top");
    bool groupOk = clips.size() == 4;
    for (size_t i = 0; groupOk && i < clips.size(); ++i)
        groupOk = clips[i].takeGroup == 0 && clips[i].takeIndex == (int) i && ! clips[i].comp;
    test::check (groupOk, "the four passes share one take group, numbered 0 to 3, none of them a comp");
    // each pass reads its own file samples: the value at the middle of a pass is the file's ramp at that sample
    bool ramps = clips.size() == 4;
    for (size_t i = 0; ramps && i < clips.size(); ++i)
    {
        const juce::int64 mid = clips[i].start + clips[i].length / 2;
        const double expected = (double) (clips[i].offset + clips[i].length / 2) / 1.0e6;
        ramps = std::abs (valueOf76 ({ clips[i] }, mid, 0) - (float) expected) < 2.0e-6f;
    }
    test::check (ramps, "each pass reads the file samples the formula gives (its value at its middle)");
    test::check (std::abs (valueOf76 (clips, 24000, s.crossfadeSamples) - 0.108f) < 2.0e-6f,
                 "the top pass plays: at 0.5 s the last pass that covers it gives its ramp (file sample 108000)");

    // 2b. one undo after the loop take removes all four passes, and redo brings them back
    {
        Session u;
        u.addEmptyTrack ("Gtr");
        Editor ue (u);
        std::vector<ClipRef> placedU;
        const std::vector<Recorder::Finished> loopTake { { 0, ramp, 156000 } };
        test::check (finishRecording (loopTake, 12000, 0, ue, err, &placedU, nullptr, &loop, 4800) && u.tracks[0]->clips.size() == 4,
                     "the loop take is four passes before the undo");
        test::check (ue.undo() && u.tracks[0]->clips.empty(), "one undo removes all four pass clips");
        test::check (ue.redo() && u.tracks[0]->clips.size() == 4, "redo brings the four pass clips back");
    }

    // 2c. promoteTake refuses a plain imported clip (not a take): the reason is given and nothing changes
    {
        Session p;
        p.addEmptyTrack ("Gtr");
        Editor pe (p);
        const auto plain = makeRamp76 ("loop76-plain.wav", 48000);
        test::check (pe.addClip (0, plain, 0, 0, 48000, err).valid(), "a plain clip is imported: " + err);
        const auto layerBefore = p.tracks[0]->clips[0].layer;
        const auto undoBefore = pe.undoLabel();
        test::check (! pe.promoteTake (0, 0, err) && err.contains ("is not a take: only a recorded take can be promoted") && p.tracks[0]->clips.size() == 1
                         && p.tracks[0]->clips[0].layer == layerBefore && pe.undoLabel() == undoBefore,
                     "promoteTake of a plain clip is refused with the reason and changes nothing (" + err + ")");
    }

    // 3. compTake: 0.2 to 0.4 s of pass 1 plays pass 1 there, with the last pass still playing at 0.6 s
    const auto comp = ed.compTake (0, 1, 9600, 19200, err);
    test::check (comp.valid() && s.tracks[0]->clips.size() == 5 && s.tracks[0]->clips[4].comp && s.tracks[0]->clips[4].takeGroup == 0
                     && s.tracks[0]->clips[4].takeIndex == 1 && s.tracks[0]->clips[4].start == 9600 && s.tracks[0]->clips[4].length == 9600
                     && s.tracks[0]->clips[4].offset == 36000 + (9600 - 0) && s.tracks[0]->clips[4].fadeIn == 0 && s.tracks[0]->clips[4].fadeOut == 0,
                 "compTake: a comp of 0.2 to 0.4 s from pass 1 is a clip of its own, from the take's file (" + err + ")");
    const auto& all = s.tracks[0]->clips;
    test::check (std::abs (valueOf76 (all, 14400, s.crossfadeSamples) - 0.0504f) < 2.0e-6f, "the comp plays pass 1 at 0.3 s");
    test::check (std::abs (valueOf76 (all, 28800, s.crossfadeSamples) - 0.1128f) < 2.0e-6f, "the last pass is still the one at 0.6 s");
    test::check (ed.undoLabel() == "Comp take" && ed.undo() && s.tracks[0]->clips.size() == 4, "one undo step takes the comp out");
    test::check (ed.redo() && s.tracks[0]->clips.size() == 5, "redo brings it back");
    test::check (! ed.compTake (0, 1, 40000, 60000, err).valid() && err.contains ("inside") && s.tracks[0]->clips.size() == 5,
                 "a comp that runs past its take (pass 1 ends at 1.0 s) is refused, with the reason, and nothing is added");
    test::check (! ed.compTake (0, 1, 9600, 9600 + 10, err).valid() && err.contains ("1 ms") && s.tracks[0]->clips.size() == 5, "a comp under 1 ms is refused");

    // 4. promoteTake: pass 0 goes above the comp and gives its own value at 0.3 s and at 0.5 s
    test::check (ed.promoteTake (0, 0, err) && s.tracks[0]->clips[0].layer > s.tracks[0]->clips[4].layer,
                 "promoteTake: pass 0 is above the comp");
    test::check (std::abs (valueOf76 (s.tracks[0]->clips, 24000, s.crossfadeSamples) - 0.012f) < 2.0e-6f,
                 "pass 0 on top gives its own value at 0.5 s (file sample 12000)");
    test::check (std::abs (valueOf76 (s.tracks[0]->clips, 14400, s.crossfadeSamples) - 0.0024f) < 2.0e-6f,
                 "and at 0.3 s it is above the comp (file sample 2400)");
    test::check (ed.undoLabel() == "Promote take" && ed.undo() && s.tracks[0]->clips[0].layer < s.tracks[0]->clips[4].layer,
                 "promoteTake is one undo step");
    test::check (ed.redo(), "and redo makes it again");
    test::check (! ed.promoteTake (0, 4, err) && err.contains ("comp"), "a comp cannot be promoted: refused, with the reason");

    // 5. the XML round trip: the take fields and the TAKES flag come back
    test::check (ed.setTrackShowTakes (0, true, err) && s.tracks[0]->showTakes, "TAKES is set on the track");
    {
        const auto file = tempFolder().getChildFile ("loop76/takes.olympus");
        file.getParentDirectory().createDirectory();
        test::check (s.save (file, err), "the project with the takes is saved");
        Session t;
        test::check (t.load (file, err) && t.tracks[0]->clips.size() == 5 && t.tracks[0]->showTakes,
                     "and loads back with its five clips and the TAKES flag");
        const auto& a = s.tracks[0]->clips;
        const auto& b = t.tracks[0]->clips;
        bool same = b.size() == a.size();
        for (size_t i = 0; same && i < a.size(); ++i)
            same = b[i].takeGroup == a[i].takeGroup && b[i].takeIndex == a[i].takeIndex && b[i].comp == a[i].comp;
        test::check (same && b[4].comp && b[4].takeIndex == 1, "takeGroup, takeIndex and comp are the same after the round trip");
        const auto xml = s.toXml (file.getParentDirectory());
        const auto* firstTrack = xml != nullptr ? xml->getChildByName ("Track") : nullptr;
        test::check (firstTrack != nullptr && firstTrack->getBoolAttribute ("showTakes"), "showTakes is an attribute of the track in the project");
    }

    // 6. a MIDI loop take: the notes are paired in arrival order; a note on at 0.9 s and off at 0.1 s is held across the wrap (it ends at 1.0 s)
    {
        Session m;
        m.adoptRate (48000.0, err);
        const std::vector<MidiRecorder::Event> arrival { midiEvent76 (24000, 0x90, 60, 100), midiEvent76 (28800, 0x80, 60, 0),
                                                         midiEvent76 (12000, 0x90, 62, 100), midiEvent76 (14400, 0x80, 62, 0) };
        const auto notes = buildRecordedMidi (arrival, 24000, 0, m.tempo, nullptr, kLoopEnd);
        test::check (notes.notes.size() == 2 && notes.notes[0].pitch == 60 && notes.notes[1].pitch == 62,
                     test::fmt ("the wrapped take keeps both notes (%d)", (int) notes.notes.size()));
        const std::vector<MidiRecorder::Event> held { midiEvent76 (43200, 0x90, 64, 100), midiEvent76 (4800, 0x80, 64, 0) };
        const auto wrapped = buildRecordedMidi (held, 4800, 0, m.tempo, nullptr, kLoopEnd);
        test::check (wrapped.notes.size() == 1 && std::abs (wrapped.notes[0].durationBeats - 0.2) < 1e-4,
                     test::fmt ("a note held across the wrap ends at the loop's end: 0.1 s, 0.2 beats (got %.4f)",
                                wrapped.notes.empty() ? -1.0 : wrapped.notes[0].durationBeats));
        Session mt;
        mt.adoptRate (48000.0, err);
        Editor med (mt);
        const int track = med.addMidiTrack ("Keys");
        std::vector<MidiClipRef> placedMidi;
        const std::vector<MidiRecorder::Event> both { midiEvent76 (24000, 0x90, 60, 100), midiEvent76 (28800, 0x80, 60, 0),
                                                      midiEvent76 (12000, 0x90, 62, 100), midiEvent76 (14400, 0x80, 62, 0),
                                                      midiEvent76 (43200, 0x90, 64, 100), midiEvent76 (4800, 0x80, 64, 0) };
        test::check (finishMidiRecording (both, 4800, 0, { track }, mt.tempo, med, err, &placedMidi, nullptr, kLoopEnd) && placedMidi.size() == 1
                         && mt.tracks[(size_t) track]->midiClips.size() == 1 && mt.tracks[(size_t) track]->midiClips[0].notes.size() == 3,
                     "a loop take's MIDI is one clip with all its notes");
    }

    // 7. MCP comp_take and promote_take: each argument checked, a range outside the take refused, a comp not promoted
    {
        Session ms;
        ms.addEmptyTrack ("Gtr");
        Editor med (ms);
        const auto wav = makeWav ("loop76-mcp.wav", 44100.0, 2, 48000, 0.5f, 220.0);
        const auto first = med.addClip (0, wav, 0, 0, 0, err);
        const auto second = med.addClip (0, wav, 0, 0, 0, err);
        test::check (first.valid() && second.valid() && med.setTakeOf (first, med.newTakeGroup(), 0, err) && med.setTakeOf (second, 0, 1, err),
                     "two takes of one group for the MCP checks: " + err);
        McpServer server (ms);
        const auto outside = toolCall (server, "comp_take", "{\"track\":0,\"clip\":0,\"start_seconds\":0.5,\"end_seconds\":1.5}");
        test::check ((bool) outside["isError"] && toolText (outside).contains ("inside") && ms.tracks[0]->clips.size() == 2,
                     "comp_take outside the take is refused with the reason, and nothing changes");
        const auto bad = toolCall (server, "comp_take", "{\"track\":0,\"clip\":0,\"start_seconds\":0.4,\"end_seconds\":0.2}");
        test::check ((bool) bad["isError"] && ms.tracks[0]->clips.size() == 2, "comp_take with an end before the start is refused");
        const auto comped = toolCall (server, "comp_take", "{\"track\":0,\"clip\":1,\"start_seconds\":0.2,\"end_seconds\":0.4}");
        test::check (! (bool) comped["isError"] && ms.tracks[0]->clips.size() == 3 && ms.tracks[0]->clips[2].comp,
                     "comp_take of 0.2 to 0.4 s from take 2 adds a comp: " + toolText (comped).substring (0, 80));
        const auto promotedComp = toolCall (server, "promote_take", "{\"track\":0,\"clip\":2}");
        test::check ((bool) promotedComp["isError"] && toolText (promotedComp).contains ("comp"), "promote_take of a comp is refused with the reason");
        const auto promoted = toolCall (server, "promote_take", "{\"track\":0,\"clip\":0}");
        test::check (! (bool) promoted["isError"] && ms.tracks[0]->clips[0].layer > ms.tracks[0]->clips[2].layer, "promote_take of a take puts it on top");
    }
}
