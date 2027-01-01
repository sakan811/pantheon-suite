// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Tracks, chains, buses, sends, freezing and rendering.

#include "../Support.h"

void trackChecks()
{
    std::printf ("[3] Tracks: mono and other rates become stereo at the session's rate\n");
    Session s;
    juce::String err;
    test::check (s.addTrack (makeWav ("a.wav", 44100.0, 1, 44100, 0.5f, 440.0), "A", err), "a mono 44.1 kHz file is added");
    test::check (std::abs (s.sampleRate - 44100.0) < 1e-9, "the first track sets the session's rate");
    const auto& first = *s.tracks[0]->clips[0].audio;
    test::check (first.getNumChannels() == 2 && juce::approximatelyEqual (first.getSample (1, 1000), first.getSample (0, 1000)), "mono is copied to both channels");
    test::check (s.addTrack (makeWav ("b.wav", 48000.0, 2, 48000, 0.5f, 440.0), "B", err), "a 48 kHz file is added");
    test::check (std::abs (s.tracks[1]->length() - 44100) <= 2, test::fmt ("and resampled: %d samples (one second at 44.1 kHz)", (int) s.tracks[1]->length()));
    test::check (! s.addTrack (tempFolder().getChildFile ("missing.wav"), "", err) && err.isNotEmpty(), "a file that is not there is refused with a reason");
    test::check (s.findTrack ("b", err) == 1 && s.findTrack (0, err) == 0 && s.findTrack (5, err) < 0, "tracks are found by name and by number");
}

void renderChecks()
{
    std::printf ("[4] Stems: chain, fader, alignment, mute, tail\n");
    Session s;
    test::addTestPlugins (s.catalog);
    juce::String err;
    s.addTrack (makeWav ("sine.wav", 48000.0, 2, 48000, 0.5f, 1000.0), "Sine", err);
    s.addTrack (makeWav ("click.wav", 48000.0, 2, 48000, 0.5f, 0.0, 1000), "Click", err);
    test::check (s.addPlugin (0, "test gain", -1, err), "a plugin goes on a track");
    setGain (s, 0, 0, -6.0);
    s.tracks[0]->gainDb = -2.0f;

    RenderOptions o;
    o.folder = tempFolder().getChildFile ("stems1");
    RenderResult r;
    test::check (s.renderStems (o, r, err), "render works: " + err);
    test::check (r.stems.size() == 2 && r.mixFile.isNotEmpty(), "one stem per track and a mix");
    const auto stem = readWav (o.folder.getChildFile ("01-Sine.wav"));
    test::check (stem.getNumSamples() == 48000, "a stem is as long as the audio");
    const float expected = 0.5f * juce::Decibels::decibelsToGain (-8.0f);
    test::check (std::abs (stem.getMagnitude (0, 0, 48000) - expected) < 0.002f, test::fmt ("the chain (-6 dB) and the fader (-2 dB) are in the stem: peak %.4f, expected %.4f", stem.getMagnitude (0, 0, 48000), expected));
    const auto click = readWav (o.folder.getChildFile ("02-Click.wav"));
    test::check (peakIndex (click) == 1000, "a track with no plugin is passed through, in place");
    const auto mix = readWav (o.folder.getChildFile ("mix.wav"));
    test::check (std::abs (mix.getSample (0, 5000) - (stem.getSample (0, 5000) + click.getSample (0, 5000))) < 1e-5f && std::abs (mix.getSample (0, 1000) - (stem.getSample (0, 1000) + click.getSample (0, 1000))) < 1e-5f, "the mix is the sum of the stems");

    // a latency is taken off
    test::check (s.addPlugin (1, "test delay", -1, err), "a plugin that reports latency");
    test::check (s.tracks[1]->latency() == 64, "its latency is the chain's");
    RenderOptions o2;
    o2.folder = tempFolder().getChildFile ("stems2");
    RenderResult r2;
    test::check (s.renderStems (o2, r2, err), "render with a latency: " + err);
    const auto aligned = readWav (o2.folder.getChildFile ("02-Click.wav"));
    test::check (aligned.getNumSamples() == 48000 && peakIndex (aligned) == 1000, test::fmt ("the stem is aligned with the audio (impulse at %d, was at 1000)", peakIndex (aligned)));
    const auto sineAgain = readWav (o2.folder.getChildFile ("01-Sine.wav"));
    test::check (std::abs (sineAgain.getSample (0, 20000) - stem.getSample (0, 20000)) < 1e-6f, "a stem does not change because another track has latency");

    // a float stem can go over full scale
    setGain (s, 0, 0, 24.0);
    RenderOptions o3;
    o3.folder = tempFolder().getChildFile ("stems3");
    o3.tailSeconds = 0.5;
    o3.writeMix = false;
    RenderResult r3;
    test::check (s.renderStems (o3, r3, err), "render with a tail: " + err);
    test::check (r3.stems[0].peakDb > 0.0, test::fmt ("a 32-bit float stem keeps a peak over full scale (%.1f dBFS)", r3.stems[0].peakDb));
    test::check (readWav (o3.folder.getChildFile ("01-Sine.wav")).getNumSamples() == 48000 + 24000 && ! o3.folder.getChildFile ("mix.wav").exists(), "the tail is added, and no mix if not asked");

    // mute and solo
    s.tracks[0]->mute = true;
    RenderOptions o4;
    o4.folder = tempFolder().getChildFile ("stems4");
    RenderResult r4;
    test::check (s.renderStems (o4, r4, err) && r4.stems.size() == 1 && ! o4.folder.getChildFile ("01-Sine.wav").exists(), "a muted track writes no stem");
    s.tracks[0]->mute = false;
    s.tracks[0]->solo = true;
    RenderOptions o5;
    o5.folder = tempFolder().getChildFile ("stems5");
    RenderResult r5;
    test::check (s.renderStems (o5, r5, err) && r5.stems.size() == 1 && r5.stems[0].track == "Sine", "with a solo, only the soloed track is written");
}

void realtimeChecks()
{
    std::printf ("[5] Real time: tracks stay aligned when plugins have latency\n");
    Session s;
    test::addTestPlugins (s.catalog);
    juce::String err;
    s.addTrack (makeWav ("c1.wav", 48000.0, 2, 4096, 0.5f, 0.0, 300), "Dry", err);
    s.addTrack (makeWav ("c2.wav", 48000.0, 2, 4096, 0.5f, 0.0, 300), "Late", err);
    s.addPlugin (1, "test delay", -1, err);
    s.prepare (false);
    juce::AudioBuffer<float> all (2, 4096), block (2, kBlockSize);
    for (int start = 0; start < 4096; start += kBlockSize)
    {
        block.setSize (2, kBlockSize, false, false, true);
        s.processBlock (block, start);
        for (int ch = 0; ch < 2; ++ch) all.copyFrom (ch, start, block, ch, 0, kBlockSize);
    }
    int count = 0, first = -1;
    for (int i = 0; i < 4096; ++i)
        if (std::abs (all.getSample (0, i)) > 0.01f) { ++count; if (first < 0) first = i; }
    test::check (count == 1 && first == 300 + 64, test::fmt ("both clicks arrive together, %d samples late (that is the longest latency); %d event(s) at %d", 64, count, first));
}

void chainChecks()
{
    std::printf ("[7] Chain editing\n");
    Session s;
    test::addTestPlugins (s.catalog);
    juce::String err;
    for (auto n : { "a", "b", "c" })
        s.addTrack (makeWav (juce::String (n) + ".wav", 48000.0, 2, 4800, 0.5f, 100.0), n, err);
    test::check (s.setChain (0, { "test gain", "test delay" }, err) && s.tracks[0]->chain.size() == 2, "set_chain replaces a chain");
    test::check (! s.setChain (1, { "test gain", "nope" }, err) && s.tracks[1]->chain.empty(), "a wrong name changes nothing");
    setGain (s, 0, 0, -4.0);
    test::check (s.copyChain (0, { 1, 2 }, err) && s.tracks[2]->chain.size() == 2 && std::abs (gainOf (s, 2, 0) + 4.0) < 0.01, "copy_chain copies plugins and their settings");
    s.movePlugin (0, 0, 1, err);
    test::check (s.tracks[0]->chain[0]->plugin == "Test Delay", "a plugin moves");
    s.removePlugin (0, 0, err);
    test::check (s.tracks[0]->chain.size() == 1 && ! s.removePlugin (0, 9, err), "a plugin is removed; a place that is not there is refused");
    s.setBypass (1, 1, true, err);
    test::check (s.tracks[1]->latency() == 0, "a bypassed plugin adds no latency");
}

void metronomeChecks()
{
    std::printf ("[17] The metronome: a click on every beat, a higher one on the bar, not after its beat\n");
    Session s;
    s.sampleRate = 48000.0;
    s.tempo.sampleRate = 48000.0;
    s.metronomeOn = true;
    juce::AudioBuffer<float> block (2, kBlockSize);
    const auto peak = [&block] (int from, int to) { return block.getMagnitude (0, from, to - from); };

    s.processBlock (block, 0);
    test::check (peak (0, 960) > 0.1f, test::fmt ("a block that starts on a beat has its click in the first 20 ms (%.3f)", peak (0, 960)));
    s.processBlock (block, 24000);
    test::check (peak (0, 960) > 0.1f, "every beat clicks (beat 2 at 120 bpm is sample 24000)");
    s.processBlock (block, 24000 - 100);
    test::check (peak (0, 100) == 0.0f && peak (100, kBlockSize) > 0.1f, "a block that starts before a beat gets the click where it falls");
    s.processBlock (block, 96000);
    test::check (peak (0, 960) > 0.1f, "the bar clicks too");
    s.processBlock (block, 5000);
    test::check (peak (0, kBlockSize) == 0.0f, "between beats, with no click reaching into the block, it is silent");
    s.metronomeOn = false;
    s.processBlock (block, 0);
    test::check (peak (0, kBlockSize) == 0.0f, "off, there is no click");
}

void headChecks()
{
    std::printf ("[18] The playhead the plugins read: tempo, time signature, position in beats, loop\n");
    Session s;
    s.sampleRate = 48000.0;
    s.tempo.sampleRate = 48000.0;
    s.tempo.setSignature (3, 4);
    juce::AudioBuffer<float> block (2, kBlockSize);
    s.processBlock (block, 24000);
    const auto info = s.head.getPosition().orFallback (juce::AudioPlayHead::PositionInfo());
    test::check (close (info.getBpm().orFallback (-1.0), 120.0), "the playhead reports the tempo");
    test::check (close (info.getPpqPosition().orFallback (-1.0), 1.0) && info.getTimeInSamples().orFallback (-1) == 24000, "and its position in beats (1 at sample 24000)");
    test::check (info.getTimeSignature().hasValue() && info.getTimeSignature()->numerator == 3, "and the time signature");
    test::check (! info.getIsLooping(), "not looping when the loop is off");
    s.loopOn = true;
    s.loopStart = 0;
    s.loopEnd = 96000;
    s.processBlock (block, 24000);
    const auto looped = s.head.getPosition().orFallback (juce::AudioPlayHead::PositionInfo());
    test::check (looped.getIsLooping() && close (looped.getLoopPoints()->ppqEnd, 4.0), "with the loop on, the loop points are in beats");
    s.tempo.setTempo (4.0, 60.0);
    s.processBlock (block, 96000);
    test::check (close (s.head.getPosition()->getBpm().orFallback (-1.0), 60.0), "a tempo change is reported from its beat on");
}

void masterChecks()
{
    std::printf ("[20] The master gain is in mix.wav, not in the stems\n");
    tempFolder().getChildFile ("master").createDirectory();
    Session s;
    test::addTestPlugins (s.catalog);
    juce::String err;
    s.addTrack (makeWav ("master/m.wav", 48000.0, 2, 48000, 0.5f, 440.0), "M", err);
    s.masterDb = -6.0f;
    RenderOptions o;
    o.folder = tempFolder().getChildFile ("stems-master");
    RenderResult r;
    test::check (s.renderStems (o, r, err), "render with a master gain: " + err);
    const auto stem = readWav (o.folder.getChildFile ("01-M.wav"));
    const auto mix = readWav (o.folder.getChildFile ("mix.wav"));
    const float g = juce::Decibels::decibelsToGain (-6.0f);
    test::check (std::abs (stem.getMagnitude (0, 0, 48000) - 0.5f) < 0.002f, "the stem has no master gain");
    test::check (std::abs (mix.getMagnitude (0, 0, 48000) - 0.5f * g) < 0.002f, test::fmt ("the mix has it (%.4f, expected %.4f)", mix.getMagnitude (0, 0, 48000), 0.5f * g));
}

void describeChecks()
{
    std::printf ("[21] describe(): what the server reports about clips, the timeline and the loop\n");
    tempFolder().getChildFile ("desc").createDirectory();
    Session s;
    juce::String err;
    s.addTrack (makeWav ("desc/d.wav", 48000.0, 2, 4800, 0.5f, 440.0), "D", err);
    s.addMarker ("m", 2400);
    s.loopOn = true;
    s.loopEnd = 9600;
    const auto d = s.describe();
    const auto track = d["tracks"][0];
    test::check (track["clips"].size() == 1 && close ((double) track["clips"][0]["length_seconds"], 0.1) && ! track.hasProperty ("file"), "a track lists its clips, and has no file of its own");
    test::check ((bool) track["audio_found"] && close ((double) track["pan"], 0.0), "audio_found and pan");
    test::check (d["time_signature"].toString() == "4/4" && d["tempo"].size() == 1 && d["markers"].size() == 1 && d["markers"][0]["sample"].toString() == "2400",
                 "the root has the tempo, the time signature and the markers");
    test::check (close ((double) d["loop"]["end_seconds"], 0.2) && (bool) d["loop"]["on"] && d.hasProperty ("grid") && d.hasProperty ("master_db"),
                 "the loop, the grid and the master");
}

void busChecks()
{
    std::printf ("[36] Bus layouts: an optional stereo sidechain is kept enabled and the plugin runs stereo; a mono plugin is refused with the reason; a project with one keeps it unusable; no plugin is handed more channels than it has\n");
    juce::String err;
    const auto wav = makeWav ("bus-src.wav", 48000.0, 2, 48000, 0.3f, 300.0);
    Session s;
    test::addTestPlugins (s.catalog);
    test::addBusPlugins (s.catalog);
    test::check (s.addTrack (wav, "Bus", err), "a track with audio");
    test::check (s.addPlugin (0, "test aux", -1, err) && s.tracks[0]->chain.size() == 1 && s.tracks[0]->chain[0]->instance != nullptr, "a plugin with a sidechain is added");
    auto* aux = dynamic_cast<test::PassPlugin*> (s.tracks[0]->chain[0]->instance.get());
    test::check (aux != nullptr && aux->getTotalNumInputChannels() == 4 && aux->getChannelCountOfBus (true, 1) == 2, "its optional stereo sidechain is kept enabled, and its main pair is stereo");
    test::check (aux != nullptr && std::abs (aux->preparedRate - 48000.0) < 0.5, "it is set up at the session's rate");

    juce::AudioBuffer<float> out (2, kBlockSize);
    for (int i = 0; i < 200; ++i)
    {
        s.processBlock (out, (juce::int64) i * kBlockSize);
        if (i % 3 == 0) { juce::AudioBuffer<float> mono (1, kBlockSize); mono.clear(); s.processMonitor (mono); }
    }
    test::check (aux != nullptr && aux->blocks >= 200 && aux->shortBlocks == 0 && aux->lastChannels >= 2, "playing 200 blocks: every block had the plugin's two channels");

    test::check (s.addMonitorPlugin ("test aux", -1, err) && s.monitor.size() == 1, "the same plugin in the monitor chain");
    auto* monAux = dynamic_cast<test::PassPlugin*> (s.monitor[0]->instance.get());
    juce::AudioBuffer<float> device (1, kBlockSize);  // a mono device: the plugin still gets its two channels
    for (int i = 0; i < 50; ++i)
    {
        device.clear();
        s.processMonitor (device);
        out.clear();
        s.processMonitor (out);
    }
    test::check (monAux != nullptr && monAux->shortBlocks == 0 && monAux->lastChannels == 2, "the monitor chain is run on two channels, for a mono device too");

    const bool monoAdded = s.addPlugin (0, "test mono", -1, err);
    test::check (! monoAdded && err.contains ("cannot run on a stereo track") && err.contains ("1 in, 1 out"), "a mono plugin is refused on a track, with the reason: " + err);
    test::check (s.tracks[0]->chain.size() == 1, "and nothing is added");
    test::check (! s.addMonitorPlugin ("test mono", -1, err) && s.monitor.size() == 1, "and refused on the monitor chain");

    // a project that holds a mono plugin (made by hand: the chain was stereo when it was saved) keeps the slot, unusable, with its state
    Session p;
    test::addTestPlugins (p.catalog);
    test::addBusPlugins (p.catalog);
    test::check (p.addTrack (wav, "Mono", err) && p.addPlugin (0, "test gain", -1, err), "a project with a plugin on a track");
    tempFolder().getChildFile ("bus").createDirectory();
    const auto file = tempFolder().getChildFile ("bus/mono.olympus");
    test::check (p.save (file, err), "saved");
    auto xml = juce::parseXML (file);
    if (xml != nullptr && xml->getChildByName ("Track") != nullptr && xml->getChildByName ("Track")->getChildByName ("Slot") != nullptr)
        xml->getChildByName ("Track")->getChildByName ("Slot")->setAttribute ("plugin", "Test Mono");
    test::check (xml != nullptr && xml->writeTo (file), "the saved plugin is renamed to the mono one");
    Session q;
    test::addTestPlugins (q.catalog);
    test::addBusPlugins (q.catalog);
    const bool loaded = q.load (file, err);
    test::check (loaded && q.tracks.size() == 1 && q.tracks[0]->chain.size() == 1, "the project loads");
    if (loaded && q.tracks.size() == 1 && q.tracks[0]->chain.size() == 1)
    {
        test::check (q.tracks[0]->chain[0]->instance == nullptr && q.tracks[0]->chain[0]->plugin == "Test Mono" && q.tracks[0]->chain[0]->savedState.getSize() > 0,
                     "the mono slot is kept unusable, with its saved state");
        test::check (q.warnings.size() == 1 && q.warnings[0].contains ("cannot run on a stereo track"), "a warning says why");
        const auto again = tempFolder().getChildFile ("bus/mono-again.olympus");
        test::check (q.save (again, err), "saved again");
        auto back = juce::parseXML (again);
        test::check (back != nullptr && back->getChildByName ("Track") != nullptr && back->getChildByName ("Track")->getChildByName ("Slot") != nullptr
                         && back->getChildByName ("Track")->getChildByName ("Slot")->getStringAttribute ("plugin") == "Test Mono"
                         && back->getChildByName ("Track")->getChildByName ("Slot")->getStringAttribute ("state").isNotEmpty(),
                     "and it is still in the project with its state");
    }
}

void offlineScopePrePreparedChecks()
{
    std::printf ("[61] OfflineScope respects pre-prepared offline state (message-thread prep)\n");
    const auto dir = tempFolder().getChildFile ("offline_scope");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto wav = dir.getChildFile ("tone.wav");
    {
        juce::AudioBuffer<float> b (2, 4800);
        b.clear();
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 4800; ++i)
                b.setSample (ch, i, 0.25f);
        juce::WavAudioFormat wavFmt;
        std::unique_ptr<juce::OutputStream> stream (wav.createOutputStream());
        auto writer = wavFmt.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
        writer->writeFromAudioSampleBuffer (b, 0, 4800);
    }

    Session s;
    test::addTestPlugins (s.catalog);
    juce::String err;
    test::check (s.addTrack (wav, "T1", err), "add track");
    test::check (s.addPlugin (0, "Test Gain", -1, err), "add plugin");
    test::check (! s.isOffline(), "session starts non-offline");

    s.prepare (true);
    test::check (s.isOffline(), "prepare(true) sets offline=true");

    RenderOptions opts;
    opts.folder = dir.getChildFile ("out");
    opts.writeStems = true;
    opts.writeMix = true;
    RenderResult res;
    test::check (s.renderStems (opts, res, err), "renderStems succeeds when pre-prepared");
    test::check (s.isOffline(), "OfflineScope preserves pre-prepared offline=true after renderStems");

    s.prepare (false);
    test::check (! s.isOffline(), "prepare(false) restores offline=false");

    dir.deleteRecursively();
}

void masterBusFxChainChecks()
{
    std::printf ("[62] Master Bus FX Chain\n");
    const auto dir = tempFolder().getChildFile ("master_fx");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto impWav = makeWav ("master_fx/imp.wav", 48000.0, 2, 4800, 0.25f, 0.0, 100, 32);

    // 1. CRUD + latency + bypass + move
    {
        Session s;
        test::addTestPlugins (s.catalog);
        juce::String err;
        test::check (s.addMasterPlugin ("Test Gain", -1, err), "addMasterPlugin Test Gain: " + err);
        test::check (s.addMasterPlugin ("Test Delay", 0, err), "addMasterPlugin Test Delay at 0: " + err);
        test::check (s.masterChain.size() == 2 && s.masterSlot (0)->plugin == "Test Delay" && s.masterSlot (1)->plugin == "Test Gain",
                     "masterChain insertion order respected");
        test::check (s.masterLatency() == 64 && s.masterSlot (2) == nullptr, "masterLatency is 64 and out-of-range masterSlot is null");
        test::check (s.moveMasterPlugin (0, 1, err) && s.masterSlot (0)->plugin == "Test Gain" && s.masterSlot (1)->plugin == "Test Delay",
                     "moveMasterPlugin swaps order");
        test::check (s.bypassMasterPlugin (1, true, err) && s.masterLatency() == 0, "bypassMasterPlugin clears latency");
        test::check (s.bypassMasterPlugin (1, false, err) && s.masterLatency() == 64, "unbypass restores latency");
        test::check (s.removeMasterPlugin (1, err) && s.masterChain.size() == 1 && s.masterLatency() == 0, "removeMasterPlugin removes slot");
        test::check (! s.removeMasterPlugin (5, err), "removeMasterPlugin rejects invalid index");
    }

    // 2. processBlock applies masterChain before masterDb
    {
        Session s;
        test::addTestPlugins (s.catalog);
        juce::String err;
        test::check (s.addTrack (impWav, "Imp", err), "addTrack for processBlock");
        test::check (s.addMasterPlugin ("Test Gain", -1, err), "addMasterPlugin Test Gain");
        auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.masterSlot (0)->instance->getParameters()[0]);
        p->setValue (p->convertTo0to1 (6.0f));
        juce::AudioBuffer<float> buf (2, 1024);
        s.processBlock (buf, 0);
        const float expected = 0.25f * juce::Decibels::decibelsToGain (6.0f);
        test::check (std::abs (buf.getSample (0, 100) - expected) < 1e-4f,
                     test::fmt ("processBlock applies masterChain gain (got %.5f, expected %.5f)", buf.getSample (0, 100), expected));
        test::check (s.bypassMasterPlugin (0, true, err), "bypass master Test Gain");
        s.requestDelayClear (false);   // as a start does: switched while stopped, it is there at once (bypassFadeChecks)
        s.processBlock (buf, 0);
        test::check (std::abs (buf.getSample (0, 100) - 0.25f) < 1e-4f, "bypassed masterChain passes unity");
    }

    // 3. renderStems applies masterChain (Gain + 64-sample Delay) to mix.wav aligned at sample 0, while 01-Imp.wav is unaffected
    {
        Session s;
        test::addTestPlugins (s.catalog);
        juce::String err;
        test::check (s.addTrack (impWav, "Imp", err), "addTrack for renderStems");
        test::check (s.addMasterPlugin ("Test Gain", -1, err), "addMasterPlugin Test Gain");
        test::check (s.addMasterPlugin ("Test Delay", -1, err), "addMasterPlugin Test Delay");
        auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.masterSlot (0)->instance->getParameters()[0]);
        p->setValue (p->convertTo0to1 (6.0f));

        RenderOptions opts;
        opts.folder = dir.getChildFile ("out");
        opts.writeStems = true;
        opts.writeMix = true;
        opts.bits = 32;
        RenderResult res;
        test::check (s.renderStems (opts, res, err), "renderStems with masterChain: " + err);

        const auto stem = readWav (opts.folder.getChildFile ("01-Imp.wav"));
        const auto mix = readWav (opts.folder.getChildFile ("mix.wav"));
        test::check (stem.getNumSamples() == 4800 && peakIndex (stem) == 100 && std::abs (stem.getSample (0, 100) - 0.25f) < 1e-4f,
                     "01-Imp.wav is unaffected by masterChain");
        const float expectedMix = 0.25f * juce::Decibels::decibelsToGain (6.0f);
        test::check (mix.getNumSamples() == 4800 && peakIndex (mix) == 100 && std::abs (mix.getSample (0, 100) - expectedMix) < 1e-4f,
                     test::fmt ("mix.wav has exact stemLength (%d), aligned impulse at %d (val %.5f vs %.5f)",
                                mix.getNumSamples(), peakIndex (mix), mix.getSample (0, 100), expectedMix));
    }

    // 4. Project XML round-trip preserves masterChain & plugin state, missing plugin warns, newProject clears
    {
        const auto projFile = dir.getChildFile ("master.olympus");
        {
            Session s;
            test::addTestPlugins (s.catalog);
            juce::String err;
            test::check (s.addTrack (impWav, "Imp", err), "addTrack for XML");
            test::check (s.addMasterPlugin ("Test Gain", -1, err), "addMasterPlugin Gain");
            test::check (s.addMasterPlugin ("Test Delay", -1, err), "addMasterPlugin Delay");
            auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.masterSlot (0)->instance->getParameters()[0]);
            p->setValue (p->convertTo0to1 (6.0f));
            test::check (s.bypassMasterPlugin (1, true, err), "bypass Delay before save");
            const auto xml = s.toXml (projFile);
            auto* mc = xml != nullptr ? xml->getChildByName ("MasterChain") : nullptr;
            test::check (mc != nullptr && mc->getNumChildElements() == 2 && mc->getChildElement (0)->hasTagName ("Plugin"),
                         "toXml writes <MasterChain> with <Plugin> children");
            test::check (s.save (projFile, err), "save project with masterChain: " + err);
        }
        {
            Session loaded;
            test::addTestPlugins (loaded.catalog);
            juce::String err;
            test::check (loaded.load (projFile, err), "load project with masterChain: " + err);
            test::check (loaded.masterChain.size() == 2 && loaded.masterSlot (0)->plugin == "Test Gain"
                         && ! loaded.masterSlot (0)->bypass && loaded.masterSlot (1)->plugin == "Test Delay" && loaded.masterSlot (1)->bypass,
                         "loaded masterChain preserves slots and bypass flags");
            auto* p = dynamic_cast<juce::RangedAudioParameter*> (loaded.masterSlot (0)->instance->getParameters()[0]);
            const float loadedDb = p->convertFrom0to1 (p->getValue());
            test::check (std::abs (loadedDb - 6.0f) < 1e-3f, test::fmt ("loaded master plugin state preserves +6 dB (got %.3f)", loadedDb));
            loaded.newProject ("Fresh");
            test::check (loaded.masterChain.empty(), "newProject clears masterChain");
        }
        {
            Session missing;
            juce::String err;
            test::check (missing.load (projFile, err), "load project with missing master plugin succeeds with warnings");
            test::check (missing.masterChain.size() == 2 && missing.masterSlot (0)->instance == nullptr
                         && missing.masterSlot (0)->savedState.getSize() > 0 && ! missing.warnings.isEmpty(),
                         "missing master plugin stays as unusable slot with savedState and warning");
        }
    }

    // 5. MCP tools with "track": "master" (case-insensitive) + describe() "masterChain"
    {
        Session s;
        test::addTestPlugins (s.catalog);
        McpServer server (s);
        const auto parsed = [] (const juce::var& r) { juce::var v; juce::JSON::parse (r["content"][0]["text"].toString(), v); return v; };

        const auto rAdd = toolCall (server, "add_plugin", "{\"track\":\"master\",\"plugin\":\"Test Gain\"}");
        test::check (! (bool) rAdd["isError"], "MCP add_plugin on master succeeds");
        const auto d1 = parsed (rAdd);
        test::check (d1["masterChain"].size() == 1 && (int) d1["masterChain"][0]["index"] == 0
                     && d1["masterChain"][0]["name"].toString() == "Test Gain"
                     && (bool) d1["masterChain"][0]["loaded"] && ! (bool) d1["masterChain"][0]["bypass"]
                     && (int) d1["masterChain"][0]["latencySamples"] == 0 && d1["masterChain"][0].hasProperty ("maker"),
                     "describe() masterChain object has expected fields");

        const auto rSet = toolCall (server, "set_parameter", "{\"track\":\"MASTER\",\"slot\":0,\"parameter\":\"gain\",\"text\":\"-6\"}");
        test::check (! (bool) rSet["isError"], "MCP set_parameter on MASTER succeeds");
        auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.masterSlot (0)->instance->getParameters()[0]);
        test::check (std::abs (p->convertFrom0to1 (p->getValue()) + 6.0f) < 0.2f, "MCP set_parameter updated master plugin gain");

        const auto rByp = toolCall (server, "bypass_plugin", "{\"track\":\"Master\",\"slot\":0,\"bypass\":true}");
        test::check (! (bool) rByp["isError"] && (bool) parsed (rByp)["masterChain"][0]["bypass"], "MCP bypass_plugin on Master works");

        const auto rChain = toolCall (server, "set_chain", "{\"track\":\"master\",\"plugins\":[\"Test Gain\",\"Test Delay\"]}");
        test::check (! (bool) rChain["isError"] && parsed (rChain)["masterChain"].size() == 2 && s.masterLatency() == 64,
                     "MCP set_chain on master replaces chain");
        const auto rMove = toolCall (server, "move_plugin", "{\"track\":\"master\",\"from\":0,\"to\":1}");
        test::check (! (bool) rMove["isError"] && parsed (rMove)["masterChain"][0]["name"].toString() == "Test Delay",
                     "MCP move_plugin on master works");
        const auto rRem = toolCall (server, "remove_plugin", "{\"track\":\"master\",\"slot\":0}");
        test::check (! (bool) rRem["isError"] && parsed (rRem)["masterChain"].size() == 1 && s.masterLatency() == 0,
                     "MCP remove_plugin on master works");
    }

    dir.deleteRecursively();
}

void perSlotWetDryChecks()
{
    std::printf ("[63] Per-slot Wet/Dry\n");
    const auto dir = tempFolder().getChildFile ("wet_dry");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto impWav = makeWav ("wet_dry/imp.wav", 48000.0, 2, 4800, 0.25f, 0.0, 100, 32);
    const float gain6Db = juce::Decibels::decibelsToGain (6.0f);

    // 1. Track chain wet = 0.0, 0.5, 1.0 + setPluginWet validation + clamp
    {
        Session s;
        test::addTestPlugins (s.catalog);
        juce::String err;
        test::check (s.addTrack (impWav, "Imp", err), "addTrack for wet/dry: " + err);
        test::check (s.addPlugin (0, "Test Gain", -1, err), "addPlugin Test Gain: " + err);
        auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.tracks[0]->chain[0]->instance->getParameters()[0]);
        p->setValue (p->convertTo0to1 (6.0f));

        juce::AudioBuffer<float> buf (2, 1024);

        test::check (s.setPluginWet (0, 0, 0.0f, err), "setPluginWet 0.0 on track: " + err);
        s.processBlock (buf, 0);
        test::check (std::abs (buf.getSample (0, 100) - 0.25f) < 1e-4f,
                     test::fmt ("wet=0.0 passes dry signal (got %.5f, expected 0.25)", buf.getSample (0, 100)));

        test::check (s.setPluginWet (0, 0, 0.5f, err), "setPluginWet 0.5 on track: " + err);
        s.processBlock (buf, 0);
        const float expectedHalf = 0.25f * 0.5f + (0.25f * gain6Db) * 0.5f;
        test::check (std::abs (buf.getSample (0, 100) - expectedHalf) < 1e-4f,
                     test::fmt ("wet=0.5 blends 50/50 (got %.5f, expected %.5f)", buf.getSample (0, 100), expectedHalf));

        test::check (s.setPluginWet (0, 0, 1.0f, err), "setPluginWet 1.0 on track: " + err);
        s.processBlock (buf, 0);
        const float expectedWet = 0.25f * gain6Db;
        test::check (std::abs (buf.getSample (0, 100) - expectedWet) < 1e-4f,
                     test::fmt ("wet=1.0 passes full wet (got %.5f, expected %.5f)", buf.getSample (0, 100), expectedWet));

        // Clamping and validation
        test::check (s.setPluginWet (0, 0, -0.5f, err) && s.tracks[0]->chain[0]->wet == 0.0f, "setPluginWet clamps <0 to 0");
        test::check (s.setPluginWet (0, 0, 2.5f, err) && s.tracks[0]->chain[0]->wet == 1.0f, "setPluginWet clamps >1 to 1");
        test::check (! s.setPluginWet (0, 0, std::numeric_limits<float>::quiet_NaN(), err), "setPluginWet rejects NaN");
        test::check (! s.setPluginWet (0, 0, std::numeric_limits<float>::infinity(), err), "setPluginWet rejects +Inf");
        test::check (! s.setPluginWet (0, 0, -std::numeric_limits<float>::infinity(), err), "setPluginWet rejects -Inf");
        test::check (! s.setPluginWet (0, 5, 0.5f, err), "setPluginWet rejects invalid track slot");
        test::check (! s.setPluginWet (5, 0, 0.5f, err), "setPluginWet rejects invalid track index");
        test::check (! s.setPluginWet (-3, 0, 0.5f, err), "setPluginWet rejects track < -2");
    }

    // 2. Monitor (-1) and Master (-2) + processMonitor + masterChain processBlock & renderStems
    {
        Session s;
        test::addTestPlugins (s.catalog);
        juce::String err;
        test::check (s.addTrack (impWav, "Imp", err), "addTrack for monitor/master wet: " + err);
        test::check (s.addMasterPlugin ("Test Gain", -1, err), "addMasterPlugin Test Gain");
        auto* mp = dynamic_cast<juce::RangedAudioParameter*> (s.masterSlot (0)->instance->getParameters()[0]);
        mp->setValue (mp->convertTo0to1 (6.0f));
        s.dirty = false;
        test::check (s.setPluginWet (-2, 0, 0.5f, err) && s.dirty && std::abs (s.masterSlot (0)->wet - 0.5f) < 1e-6f,
                     "setPluginWet(-2, ...) updates master slot and marks dirty");
        test::check (! s.setPluginWet (-2, 5, 0.5f, err), "setPluginWet(-2, invalid) fails");

        juce::AudioBuffer<float> buf (2, 1024);
        s.processBlock (buf, 0);
        const float expectedMasterHalf = 0.25f * 0.5f + (0.25f * gain6Db) * 0.5f;
        test::check (std::abs (buf.getSample (0, 100) - expectedMasterHalf) < 1e-4f,
                     test::fmt ("masterChain processBlock applies wet=0.5 (got %.5f, expected %.5f)", buf.getSample (0, 100), expectedMasterHalf));

        // renderStems applies master wet=0.5 to mix.wav while stem remains unaffected
        RenderOptions opts;
        opts.folder = dir.getChildFile ("out");
        opts.writeStems = true;
        opts.writeMix = true;
        opts.bits = 32;
        RenderResult res;
        test::check (s.renderStems (opts, res, err), "renderStems with master wet=0.5: " + err);
        const auto mix = readWav (opts.folder.getChildFile ("mix.wav"));
        test::check (std::abs (mix.getSample (0, 100) - expectedMasterHalf) < 1e-4f,
                     test::fmt ("mix.wav applies master wet=0.5 (got %.5f, expected %.5f)", mix.getSample (0, 100), expectedMasterHalf));

        // Monitor chain wet (-1) does not mark dirty and blends in processMonitor
        test::check (s.addMonitorPlugin ("Test Gain", -1, err), "addMonitorPlugin Test Gain");
        auto* monp = dynamic_cast<juce::RangedAudioParameter*> (s.monitorSlotAt (0, err)->instance->getParameters()[0]);
        monp->setValue (monp->convertTo0to1 (6.0f));
        s.dirty = false;
        test::check (s.setPluginWet (-1, 0, 0.5f, err) && ! s.dirty && std::abs (s.monitorSlotAt (0, err)->wet - 0.5f) < 1e-6f,
                     "setPluginWet(-1, ...) updates monitor slot without dirtying project");
        test::check (! s.setPluginWet (-1, 5, 0.5f, err), "setPluginWet(-1, invalid) fails");

        juce::AudioBuffer<float> monBuf (2, 128);
        monBuf.clear();
        monBuf.setSample (0, 10, 0.25f);
        monBuf.setSample (1, 10, 0.25f);
        s.processMonitor (monBuf);
        test::check (std::abs (monBuf.getSample (0, 10) - expectedMasterHalf) < 1e-4f,
                     test::fmt ("processMonitor applies wet=0.5 (got %.5f, expected %.5f)", monBuf.getSample (0, 10), expectedMasterHalf));
    }

    // 3. XML toXml/fromXml and saveMonitor/loadMonitor preserve wet
    {
        const auto projFile = dir.getChildFile ("wet.olympus");
        const auto monFile = dir.getChildFile ("monitor.xml");
        {
            Session s;
            test::addTestPlugins (s.catalog);
            juce::String err;
            test::check (s.addTrack (impWav, "Imp", err), "addTrack for XML wet");
            test::check (s.addPlugin (0, "Test Gain", -1, err), "addPlugin track 0");
            test::check (s.addPlugin (0, "Test Delay", -1, err), "addPlugin track 1");
            test::check (s.addMasterPlugin ("Test Gain", -1, err), "addMasterPlugin");
            test::check (s.addMonitorPlugin ("Test Gain", -1, err), "addMonitorPlugin");
            test::check (s.setPluginWet (0, 0, 0.25f, err), "set track slot 0 wet");
            test::check (s.setPluginWet (-2, 0, 0.6f, err), "set master slot 0 wet");
            test::check (s.setPluginWet (-1, 0, 0.4f, err), "set monitor slot 0 wet");

            const auto xml = s.toXml (projFile);
            auto* trkXml = xml != nullptr ? xml->getChildByName ("Track") : nullptr;
            auto* slot0Xml = trkXml != nullptr ? trkXml->getChildByName ("Slot") : nullptr;
            auto* slot1Xml = slot0Xml != nullptr ? slot0Xml->getNextElementWithTagName ("Slot") : nullptr;
            test::check (slot0Xml != nullptr && slot0Xml->hasAttribute ("wet")
                         && slot1Xml != nullptr && ! slot1Xml->hasAttribute ("wet"),
                         "toXml writes wet attribute only when < 0.9999f");
            test::check (s.save (projFile, err), "save project with wet: " + err);
            test::check (s.saveMonitor (monFile, err), "saveMonitor with wet: " + err);
        }
        {
            Session loaded;
            test::addTestPlugins (loaded.catalog);
            juce::String err;
            test::check (loaded.load (projFile, err), "load project with wet: " + err);
            test::check (std::abs (loaded.tracks[0]->chain[0]->wet - 0.25f) < 1e-4f
                         && std::abs (loaded.tracks[0]->chain[1]->wet - 1.0f) < 1e-4f
                         && std::abs (loaded.masterSlot (0)->wet - 0.6f) < 1e-4f,
                         "fromXml/load restores track and master wet");
            juce::StringArray probs;
            test::check (loaded.loadMonitor (monFile, probs) && probs.isEmpty(), "loadMonitor with wet");
            test::check (std::abs (loaded.monitorSlotAt (0, err)->wet - 0.4f) < 1e-4f, "loadMonitor restores monitor wet");
        }
    }

    // 4. MCP set_plugin_wet on track & master + describe() includes "wet"
    {
        Session s;
        test::addTestPlugins (s.catalog);
        juce::String err;
        test::check (s.addTrack (impWav, "Imp", err), "addTrack for MCP wet");
        test::check (s.addPlugin (0, "Test Gain", -1, err), "addPlugin for MCP wet");
        test::check (s.addMasterPlugin ("Test Gain", -1, err), "addMasterPlugin for MCP wet");
        test::check (s.addMonitorPlugin ("Test Gain", -1, err), "addMonitorPlugin for MCP wet");

        McpServer server (s);
        const auto parsed = [] (const juce::var& r) { juce::var v; juce::JSON::parse (r["content"][0]["text"].toString(), v); return v; };

        const auto d0 = s.describe();
        test::check (d0["tracks"][0]["chain"][0].hasProperty ("wet")
                     && std::abs ((double) d0["tracks"][0]["chain"][0]["wet"] - 1.0) < 1e-6
                     && d0["masterChain"][0].hasProperty ("wet")
                     && std::abs ((double) d0["masterChain"][0]["wet"] - 1.0) < 1e-6
                     && d0["monitor"][0].hasProperty ("wet")
                     && std::abs ((double) d0["monitor"][0]["wet"] - 1.0) < 1e-6,
                     "describe() includes wet on track, master, and monitor slots");

        const auto rTrk = toolCall (server, "set_plugin_wet", "{\"track\":0,\"slot\":0,\"wet\":0.3}");
        test::check (! (bool) rTrk["isError"]
                     && std::abs ((double) parsed (rTrk)["tracks"][0]["chain"][0]["wet"] - 0.3) < 1e-4,
                     "MCP set_plugin_wet on track updates wet");

        const auto rMaster = toolCall (server, "set_plugin_wet", "{\"track\":\"master\",\"slot\":0,\"wet\":0.75}");
        test::check (! (bool) rMaster["isError"]
                     && std::abs ((double) parsed (rMaster)["masterChain"][0]["wet"] - 0.75) < 1e-4,
                     "MCP set_plugin_wet on master updates wet");

        const auto rBad = toolCall (server, "set_plugin_wet", "{\"track\":0,\"slot\":0,\"wet\":\"bad\"}");
        test::check ((bool) rBad["isError"], "MCP set_plugin_wet rejects non-number wet");
    }

    dir.deleteRecursively();
}

void trackFreezeChecks()
{
    std::printf ("[64] Track Freeze / Bounce-in-Place\n");
    const auto dir = tempFolder().getChildFile ("freeze");
    dir.createDirectory();
    const auto impWav = makeWav ("freeze/imp.wav", 48000.0, 2, 4800, 0.25f, 0.0, 100, 32);
    juce::String err;

    // 1. freezeTrack bakes Test Gain (+6 dB) and compensates Test Delay (64 samples) -> latency becomes 0
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (impWav, "Lead", err), "freeze: addTrack");
        test::check (ed.addPlugin (0, "Test Gain", -1, err), "freeze: add Test Gain");
        test::check (ed.addPlugin (0, "Test Delay", -1, err), "freeze: add Test Delay");
        setGain (s, 0, 0, 6.0);
        test::check (s.tracks[0]->latency() == 64, "freeze: initial latency is 64");

        const auto frozenWav = dir.getChildFile ("lead-frozen.wav");
        test::check (ed.freezeTrack (0, frozenWav, err) && err.isEmpty(), "freeze: freezeTrack succeeds");
        test::check (s.tracks[0]->frozen && s.tracks[0]->frozenFile == frozenWav && s.tracks[0]->frozenAudio != nullptr,
                     "freeze: track marked frozen with pooled audio");
        test::check (s.tracks[0]->latency() == 0, "freeze: frozen track latency() becomes 0");
        test::check (frozenWav.existsAsFile(), "freeze: frozen WAV exists on disk");

        // Refuses already frozen, recording, and plugin edits while frozen
        juce::String e2;
        test::check (! s.freezeTrack (0, dir.getChildFile ("again.wav"), e2) && e2.isNotEmpty(),
                     "freeze: already frozen track is refused");
        test::check (! ed.addPlugin (0, "Test Gain", -1, e2) && e2.isNotEmpty(),
                     "freeze: editing plugins on frozen track is refused");

        // 2. processBlock and renderStems produce identical audio while frozen (+6 dB at sample 100)
        juce::AudioBuffer<float> live (2, 4800);
        s.processBlock (live, 0);
        const float expectedAmp = 0.25f * juce::Decibels::decibelsToGain (6.0f);
        test::check (peakIndex (live, 0) == 100
                     && std::abs (live.getSample (0, 100) - expectedAmp) < 1e-4f,
                     "freeze: processBlock plays baked +6 dB impulse aligned at sample 100 (delay compensated)");

        RenderOptions opts;
        opts.folder = dir.getChildFile ("stems");
        opts.writeMix = true;
        opts.writeStems = true;
        opts.bits = 32;
        RenderResult res;
        test::check (s.renderStems (opts, res, err) && res.stems.size() == 1, "freeze: renderStems succeeds while frozen");
        const auto stemBuf = readWav (opts.folder.getChildFile (res.stems[0].file));
        test::check (stemBuf.getNumSamples() == 4800, "freeze: rendered stem has expected length");
        float maxDiff = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 4800; ++i)
                maxDiff = juce::jmax (maxDiff, std::abs (live.getSample (ch, i) - stemBuf.getSample (ch, i)));
        test::check (maxDiff < 1e-6f, "freeze: processBlock and renderStems produce identical audio while frozen");

        // 3. toXml / fromXml (save / load) round-trip preserves frozen state
        const auto projFile = dir.getChildFile ("proj.olympus");
        test::check (s.save (projFile, err), "freeze: save project");
        Session sLoaded;
        test::addTestPlugins (sLoaded.catalog);
        test::check (sLoaded.load (projFile, err) && sLoaded.warnings.isEmpty(), "freeze: load project with no warnings");
        test::check (sLoaded.tracks.size() == 1 && sLoaded.tracks[0]->frozen
                     && sLoaded.tracks[0]->frozenAudio != nullptr && sLoaded.tracks[0]->latency() == 0,
                     "freeze: save/load round-trip preserves frozen state and 0 latency");

        // Missing frozenFile falls back to frozen = false with warning
        frozenWav.deleteFile();
        Session sMissing;
        test::addTestPlugins (sMissing.catalog);
        test::check (sMissing.load (projFile, err) && ! sMissing.warnings.isEmpty(),
                     "freeze: missing frozen WAV produces warning on load");
        test::check (sMissing.tracks.size() == 1 && ! sMissing.tracks[0]->frozen
                     && sMissing.tracks[0]->frozenAudio == nullptr && sMissing.tracks[0]->latency() == 64,
                     "freeze: missing frozen WAV falls back to unfrozen with 64-sample latency");

        // 4. unfreezeTrack restores original clips, chain, and latency
        test::check (ed.unfreezeTrack (0, err) && ! s.tracks[0]->frozen
                     && s.tracks[0]->frozenAudio == nullptr && s.tracks[0]->frozenFile == juce::File(),
                     "freeze: unfreezeTrack clears frozen state");
        test::check (s.tracks[0]->clips.size() == 1 && s.tracks[0]->chain.size() == 2 && s.tracks[0]->latency() == 64,
                     "freeze: unfreezeTrack keeps original clips, chain, and restores 64-sample latency");

        // 5. Editor undo/redo of freeze and unfreeze works
        // Undo unfreeze -> frozen again
        test::check (ed.undo() && s.tracks[0]->frozen && s.tracks[0]->frozenAudio != nullptr && s.tracks[0]->latency() == 0,
                     "freeze: undo unfreeze restores frozen state");
        // Undo freeze -> unfrozen with 64-sample latency
        test::check (ed.undo() && ! s.tracks[0]->frozen && s.tracks[0]->latency() == 64,
                     "freeze: undo freeze restores unfrozen state");
        // Redo freeze -> frozen again
        test::check (ed.redo() && s.tracks[0]->frozen && s.tracks[0]->frozenAudio != nullptr && s.tracks[0]->latency() == 0,
                     "freeze: redo freeze restores frozen state");
        // Redo unfreeze -> unfrozen again
        test::check (ed.redo() && ! s.tracks[0]->frozen && s.tracks[0]->latency() == 64,
                     "freeze: redo unfreeze restores unfrozen state");

        // Refusing freeze while recording
        s.recording = true;
        juce::String recErr;
        test::check (! s.freezeTrack (0, dir.getChildFile ("rec-freeze.wav"), recErr) && recErr.isNotEmpty(),
                     "freeze: freezeTrack refused while recording");
        s.recording = false;
    }

    // 6. describe() and MCP set_track frozen
    {
        Session s;
        test::addTestPlugins (s.catalog);
        McpServer server (s);
        const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
        const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
        const auto wavPath = impWav.getFullPathName().replace ("\\", "\\\\");

        test::check (! failed (call ("add_track", "{\"file\":\"" + wavPath + "\",\"name\":\"Synth\"}")), "freeze MCP: add_track");
        test::check (! failed (call ("add_plugin", "{\"track\":0,\"plugin\":\"Test Delay\"}")), "freeze MCP: add Test Delay");
        const auto d0 = s.describe();
        test::check (d0["tracks"][0].hasProperty ("frozen") && ! (bool) d0["tracks"][0]["frozen"],
                     "freeze: describe() includes frozen: false");
        const auto rFreeze = call ("set_track", "{\"track\":0,\"frozen\":true}");
        const auto jFreeze = toolJson (rFreeze);
        test::check (! failed (rFreeze) && (bool) jFreeze["tracks"][0]["frozen"] && (int) jFreeze["tracks"][0]["latency_samples"] == 0,
                     "freeze MCP: set_track frozen: true freezes track and sets latency_samples to 0");
        const auto frozenDiskFile = s.tracks[0]->frozenFile;
        const auto rUnfreeze = call ("set_track", "{\"track\":0,\"frozen\":false}");
        const auto jUnfreeze = toolJson (rUnfreeze);
        test::check (! failed (rUnfreeze) && ! (bool) jUnfreeze["tracks"][0]["frozen"] && (int) jUnfreeze["tracks"][0]["latency_samples"] == 64,
                     "freeze MCP: set_track frozen: false unfreezes track and restores latency_samples");
        frozenDiskFile.deleteFile();
    }

    dir.deleteRecursively();
}

void busSendSidechainChecks()
{
    std::printf ("[65] Group / Submix Buses, Aux Sends & Sidechain\n");
    const auto dir = tempFolder().getChildFile ("routing");
    dir.createDirectory();
    const auto dcA = makeWav ("routing/dcA.wav", 48000.0, 2, 1024, 0.4f, 0.0, 0, 32);
    const auto dcB = makeWav ("routing/dcB.wav", 48000.0, 2, 1024, 0.5f, 0.0, 0, 32);
    // Make dcA and dcB constant DC buffers across all 1024 samples
    {
        auto writeDc = [] (const juce::File& f, float amp)
        {
            f.deleteFile();
            juce::AudioBuffer<float> buf (2, 1024);
            for (int ch = 0; ch < 2; ++ch)
                juce::FloatVectorOperations::fill (buf.getWritePointer (ch), amp, 1024);
            std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
            juce::WavAudioFormat wav;
            auto writer = wav.createWriterFor (os, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
            writer->writeFromAudioSampleBuffer (buf, 0, 1024);
        };
        writeDc (dcA, 0.4f);
        writeDc (dcB, 0.5f);
    }
    juce::String err;

    // 1. addBusTrack, setTrackOutput, cycle / invalid target rejection
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (dcA, "Lead", err), "routing: add Audio track");
        const int bus1 = ed.addBusTrack ("Submix", err);
        const int bus2 = ed.addBusTrack ("MasterBus", err);
        test::check (bus1 == 1 && s.tracks[1]->isBus() && s.tracks[1]->kind == TrackKind::Bus && ! s.tracks[1]->isMidi,
                     "addBusTrack creates TrackKind::Bus");
        test::check (bus2 == 2 && s.tracks[2]->isBus(), "second bus created");

        // Invalid targets refused
        juce::String e;
        test::check (! ed.setTrackOutput (0, 0, e) && e.isNotEmpty(), "setTrackOutput rejects self-route");
        e.clear();
        test::check (! ed.setTrackOutput (1, 0, e) && e.isNotEmpty(), "setTrackOutput rejects non-Bus target");
        e.clear();
        test::check (! ed.setTrackOutput (0, 99, e) && e.isNotEmpty(), "setTrackOutput rejects out-of-range target");
        e.clear();
        test::check (! ed.setTrackSend (0, 0, 0.0f, false, false, e) && e.isNotEmpty(), "setTrackSend rejects self-send");
        e.clear();
        test::check (! ed.setTrackSend (1, 0, 0.0f, false, false, e) && e.isNotEmpty(), "setTrackSend rejects non-Bus target");

        // Valid Bus -> Bus and cycle rejection
        test::check (ed.setTrackOutput (bus1, bus2, err), "Bus 1 -> Bus 2 succeeds");
        e.clear();
        test::check (! ed.setTrackOutput (bus2, bus1, e) && e.containsIgnoreCase ("cycle"), "Bus 2 -> Bus 1 cycle rejected");
        e.clear();
        test::check (! ed.setTrackSend (bus2, bus1, 0.0f, false, false, e) && e.containsIgnoreCase ("cycle"), "Bus 2 send -> Bus 1 cycle rejected");
    }

    // 2. Audio track routed to Bus (no double-routing to Master; Bus chain + fader applied; Solo propagation)
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (dcA, "TrackA", err), "bus mix: add TrackA");
        const int bus = ed.addBusTrack ("Group", err);
        test::check (ed.addTrack (dcB, "TrackB", err), "bus mix: add TrackB");
        test::check (ed.addPlugin (bus, "Test Gain", -1, err), "bus mix: add Test Gain on Bus");
        setGain (s, bus, 0, -6.0);
        test::check (ed.setTrackGain (bus, -6.0f, err), "bus mix: set Bus fader -6 dB");
        test::check (ed.setTrackOutput (0, bus, err), "bus mix: route TrackA -> Group");

        // Mute TrackB so we isolate TrackA -> Group -> Master
        test::check (ed.setTrackMute (2, true, err), "bus mix: mute TrackB");
        juce::AudioBuffer<float> block (2, 512);
        s.processBlock (block, 0);
        const float expected = 0.4f * juce::Decibels::decibelsToGain (-6.0f) * juce::Decibels::decibelsToGain (-6.0f);
        test::check (std::abs (block.getSample (0, 100) - expected) < 1e-4f
                         && std::abs (block.getSample (1, 100) - expected) < 1e-4f,
                     "Track routed to Bus: Bus chain + fader applied, NO double-routing to Master");

        // Solo TrackA (Bus not soloed) -> TrackA still heard through Bus, TrackB (unmuted) silenced
        test::check (ed.setTrackMute (2, false, err), "unmute TrackB");
        test::check (ed.setTrackSolo (0, true, err), "solo TrackA");
        s.processBlock (block, 0);
        test::check (std::abs (block.getSample (0, 100) - expected) < 1e-4f,
                     "Soloing TrackA keeps downstream Group Bus audible and silences TrackB");

        // Solo Group Bus (TrackA not soloed) -> TrackA heard through Group Bus, TrackB silenced
        test::check (ed.setTrackSolo (0, false, err), "unsolo TrackA");
        test::check (ed.setTrackSolo (bus, true, err), "solo Group Bus");
        s.processBlock (block, 0);
        test::check (std::abs (block.getSample (0, 100) - expected) < 1e-4f,
                     "Soloing Group Bus keeps upstream TrackA audible and silences TrackB");
    }

    // 3. Pre-fader vs Post-fader Aux Sends (levelDb scaling & mute)
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (dcA, "Dry", err), "sends: add Dry");
        const int aux = ed.addBusTrack ("Aux", err);
        test::check (ed.setTrackGain (0, -100.0f, err), "sends: Dry fader at -100 dB (silent post-fader)");
        test::check (ed.setTrackSend (0, aux, -6.0f, true, false, err), "sends: add pre-fader send at -6 dB");

        juce::AudioBuffer<float> block (2, 512);
        s.processBlock (block, 0);
        const float expectedPre = 0.4f * juce::Decibels::decibelsToGain (-6.0f);
        test::check (std::abs (block.getSample (0, 100) - expectedPre) < 1e-4f,
                     "Pre-fader send ignores track fader (-100 dB) and scales by send levelDb (-6 dB)");

        // Switch to post-fader while Dry fader is -100 dB -> silence
        test::check (ed.setTrackSend (0, aux, -6.0f, false, false, err), "sends: switch to post-fader");
        s.processBlock (block, 0);
        test::check (block.getMagnitude (0, 0, 512) < 1e-6f,
                     "Post-fader send is silent when track fader is -100 dB");

        // Raise Dry fader to -6 dB -> Master gets Dry (-6 dB) + Aux (-6 dB * -6 dB)
        test::check (ed.setTrackGain (0, -6.0f, err), "sends: Dry fader to -6 dB");
        s.processBlock (block, 0);
        const float dryOut = 0.4f * juce::Decibels::decibelsToGain (-6.0f);
        const float auxOut = dryOut * juce::Decibels::decibelsToGain (-6.0f);
        test::check (std::abs (block.getSample (0, 100) - (dryOut + auxOut)) < 1e-4f,
                     "Post-fader send scales by both track fader and send levelDb");

        // Muted send produces no aux signal
        test::check (ed.setTrackSend (0, aux, -6.0f, false, true, err), "sends: mute send");
        s.processBlock (block, 0);
        test::check (std::abs (block.getSample (0, 100) - dryOut) < 1e-4f,
                     "Muted send contributes 0 to aux bus");
    }

    // 4. Sidechain routing (setSlotSidechain) + renderStems + XML round-trip
    {
        Session s;
        test::addTestPlugins (s.catalog);
        test::addSidechainPlugin (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (dcA, "Pad", err), "sc: add Pad (0.4)");
        test::check (ed.addTrack (dcB, "Kick", err), "sc: add Kick (0.5)");
        const int muteBus = ed.addBusTrack ("DummyBus", err);
        test::check (ed.addPlugin (0, "Test Sidechain", -1, err), "sc: add Test Sidechain on Pad");
        auto* scInst = s.tracks[0]->chain[0]->instance.get();
        test::check (scInst != nullptr && scInst->getTotalNumInputChannels() == 4 && scInst->getChannelCountOfBus (true, 1) == 2,
                     "Test Sidechain keeps 4 inputs (stereo main + stereo sidechain)");

        test::check (ed.setSlotSidechain (0, 0, 1, err), "sc: Pad slot 0 sidechains from Kick");
        juce::String e;
        test::check (! ed.setSlotSidechain (1, 0, 0, e) && e.isNotEmpty(), "sc: invalid slot / cycle refused");
        test::check (ed.setTrackOutput (1, muteBus, err), "sc: route Kick to DummyBus");
        test::check (ed.setTrackMute (muteBus, true, err), "sc: mute DummyBus so Master only hears ducked Pad");

        const float expectedDucked = 0.4f / (1.0f + 0.5f * 10.0f);
        juce::AudioBuffer<float> block (2, 512);
        s.processBlock (block, 0);
        test::check (std::abs (block.getSample (0, 100) - expectedDucked) < 1e-4f,
                     "processBlock: Pad is ducked by Kick sidechain (0.4 -> 0.4/6)");

        // renderStems: verify Pad stem is ducked, DummyBus muted (no stem), mix matches ducked Pad
        RenderOptions opts;
        opts.folder = dir.getChildFile ("stems");
        opts.writeMix = true;
        opts.writeStems = true;
        opts.bits = 32;
        RenderResult res;
        test::check (s.renderStems (opts, res, err), "renderStems with sidechain & bus succeeds");
        const auto padStem = readWav (opts.folder.getChildFile ("01-Pad.wav"));
        const auto mixWav = readWav (juce::File (res.mixFile));
        test::check (padStem.getNumSamples() == 1024 && std::abs (padStem.getSample (0, 100) - expectedDucked) < 1e-4f,
                     "renderStems: Pad stem has ducked sidechain output");
        test::check (mixWav.getNumSamples() == 1024 && std::abs (mixWav.getSample (0, 100) - expectedDucked) < 1e-4f,
                     "renderStems: mix.wav has ducked Pad without muted DummyBus or double-routed Kick");

        // Unmute DummyBus and add a pre-fader send from Pad to DummyBus, then save & reload XML
        test::check (ed.setTrackMute (muteBus, false, err), "unmute DummyBus");
        test::check (ed.setTrackSend (0, muteBus, -6.0f, true, false, err), "add pre-fader send Pad -> DummyBus");
        const auto projFile = dir.getChildFile ("routing.olympus");
        test::check (s.save (projFile, err), "save routing project XML");

        Session loaded;
        test::addTestPlugins (loaded.catalog);
        test::addSidechainPlugin (loaded.catalog);
        test::check (loaded.load (projFile, err) && loaded.warnings.isEmpty(), "load routing project XML without warnings");
        test::check (loaded.tracks.size() == 3
                         && loaded.tracks[0]->kind == TrackKind::Audio && loaded.tracks[0]->outputTrack == -1
                         && loaded.tracks[0]->sends.size() == 1 && loaded.tracks[0]->sends[0].targetTrack == 2
                         && loaded.tracks[0]->sends[0].preFader && std::abs (loaded.tracks[0]->sends[0].levelDb + 6.0f) < 1e-4f
                         && loaded.tracks[0]->chain[0]->sidechainTrack == 1
                         && loaded.tracks[1]->outputTrack == 2
                         && loaded.tracks[2]->isBus(),
                     "XML round-trip preserves kind, outputTrack, sends, and sidechainTrack");

        juce::AudioBuffer<float> liveA (2, 512), liveB (2, 512);
        s.processBlock (liveA, 0);
        loaded.processBlock (liveB, 0);
        float maxDiff = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i)
                maxDiff = juce::jmax (maxDiff, std::abs (liveA.getSample (ch, i) - liveB.getSample (ch, i)));
        test::check (maxDiff < 1e-5f, "XML round-trip produces identical processBlock audio");

        // Clearing sidechain restores unducked Pad amplitude
        test::check (ed.setSlotSidechain (0, 0, -1, err), "clear sidechain");
        test::check (ed.setTrackMute (muteBus, true, err), "mute DummyBus again");
        s.processBlock (block, 0);
        test::check (std::abs (block.getSample (0, 100) - 0.4f) < 1e-4f,
                     "clearing sidechain restores unducked Pad output (0.4)");

        // Undo / Redo via Editor
        test::check (ed.undo() && ! s.tracks[muteBus]->mute, "undo mute");
        test::check (ed.undo() && s.tracks[0]->chain[0]->sidechainTrack == 1, "undo clear sidechain restores sidechainTrack == 1");
        test::check (ed.redo() && s.tracks[0]->chain[0]->sidechainTrack == -1, "redo clear sidechain");
    }

    // 5. removeTrack index remapping + Editor undo/redo of routing & bus creation
    {
        Session s;
        test::addTestPlugins (s.catalog);
        test::addSidechainPlugin (s.catalog);
        Editor ed (s);
        test::check (ed.addTrack (dcA, "A", err), "remap: add A");       // 0
        test::check (ed.addTrack (dcB, "B", err), "remap: add B");       // 1
        const int b1 = ed.addBusTrack ("Bus1", err);                      // 2
        const int b2 = ed.addBusTrack ("Bus2", err);                      // 3
        test::check (ed.addPlugin (0, "Test Sidechain", -1, err), "remap: add Test Sidechain on A");
        test::check (ed.setSlotSidechain (0, 0, 1, err), "remap: A sidechains from B (1)");
        test::check (ed.setTrackOutput (0, b2, err), "remap: A -> Bus2 (3)");
        test::check (ed.setTrackSend (0, b1, -3.0f, false, false, err), "remap: A sends to Bus1 (2)");
        test::check (ed.setTrackOutput (b1, b2, err), "remap: Bus1 (2) -> Bus2 (3)");

        // Remove track 1 (B): indices > 1 shift down by 1; sidechain referencing 1 clears to -1
        test::check (ed.removeTrack (1, err), "remap: remove B (1)");
        test::check (s.tracks.size() == 3
                         && s.tracks[0]->chain[0]->sidechainTrack == -1
                         && s.tracks[0]->outputTrack == 2
                         && s.tracks[0]->sends.size() == 1 && s.tracks[0]->sends[0].targetTrack == 1
                         && s.tracks[1]->outputTrack == 2,
                     "removeTrack clears removed sidechain and shifts outputTrack/sends indices > removed down by 1");

        // Undo removeTrack restores B and original indices
        test::check (ed.undo() && s.tracks.size() == 4
                         && s.tracks[0]->chain[0]->sidechainTrack == 1
                         && s.tracks[0]->outputTrack == 3
                         && s.tracks[0]->sends[0].targetTrack == 2,
                     "Editor undo removeTrack restores original track & routing indices");
        test::check (ed.redo() && s.tracks.size() == 3 && s.tracks[0]->outputTrack == 2,
                     "Editor redo removeTrack reapplies index remapping");

        // Remove Bus1 (now index 1): A's send to Bus1 is removed, A's outputTrack shifts from 2 -> 1
        test::check (ed.removeTrack (1, err), "remap: remove Bus1 (1)");
        test::check (s.tracks.size() == 2 && s.tracks[0]->sends.empty() && s.tracks[0]->outputTrack == 1,
                     "removeTrack removes sends targeting deleted bus and shifts outputTrack down");
    }

    // 6. MCP add_track(kind="bus"), set_track(outputTrack, sends), add_plugin / set_plugin_wet(sidechainTrack), describe()
    {
        Session s;
        test::addTestPlugins (s.catalog);
        test::addSidechainPlugin (s.catalog);
        McpServer server (s);
        const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
        const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
        const auto wavPathA = dcA.getFullPathName().replace ("\\", "\\\\");
        const auto wavPathB = dcB.getFullPathName().replace ("\\", "\\\\");

        juce::var listReq;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}", listReq);
        const auto tools = server.handle (listReq)["result"]["tools"];
        test::check (tools.size() == test::kToolCount, test::fmt ("MCP tool count is %d (got %d)", test::kToolCount, (int) tools.size()));

        test::check (! failed (call ("add_track", "{\"file\":\"" + wavPathA + "\",\"name\":\"Pad\"}")), "MCP add_track audio");
        test::check (! failed (call ("add_track", "{\"file\":\"" + wavPathB + "\",\"name\":\"Kick\"}")), "MCP add_track kick");
        const auto rBus = call ("add_track", "{\"kind\":\"bus\",\"name\":\"ReverbBus\"}");
        const auto jBus = toolJson (rBus);
        test::check (! failed (rBus)
                         && jBus["tracks"].size() == 3
                         && jBus["tracks"][2]["kind"].toString() == "bus"
                         && (int) jBus["tracks"][0]["outputTrack"] == -1,
                     "MCP add_track(kind='bus') creates bus and describe() includes kind & outputTrack");

        const auto rSet = call ("set_track", "{\"track\":0,\"outputTrack\":2,\"sends\":[{\"targetTrack\":2,\"levelDb\":-6.0,\"preFader\":true,\"mute\":false}]}");
        const auto jSet = toolJson (rSet);
        test::check (! failed (rSet)
                         && (int) jSet["tracks"][0]["outputTrack"] == 2
                         && jSet["tracks"][0]["sends"].size() == 1
                         && (int) jSet["tracks"][0]["sends"][0]["targetTrack"] == 2
                         && (bool) jSet["tracks"][0]["sends"][0]["preFader"]
                         && std::abs ((double) jSet["tracks"][0]["sends"][0]["levelDb"] + 6.0) < 1e-4,
                     "MCP set_track sets outputTrack and sends, reflected in describe()");

        const auto rPlg = call ("add_plugin", "{\"track\":0,\"plugin\":\"Test Sidechain\",\"sidechainTrack\":1}");
        const auto jPlg = toolJson (rPlg);
        test::check (! failed (rPlg) && (int) jPlg["tracks"][0]["chain"][0]["sidechainTrack"] == 1,
                     "MCP add_plugin sets sidechainTrack");

        const auto rWet = call ("set_plugin_wet", "{\"track\":0,\"slot\":0,\"sidechainTrack\":-1}");
        const auto jWet = toolJson (rWet);
        test::check (! failed (rWet) && (int) jWet["tracks"][0]["chain"][0]["sidechainTrack"] == -1,
                     "MCP set_plugin_wet clears sidechainTrack");

        // Invalid outputTrack rejected atomically
        test::check (failed (call ("set_track", "{\"track\":0,\"outputTrack\":1}")),
                     "MCP set_track rejects routing to non-bus track");
    }

    dir.deleteRecursively();
}

void trackInstrumentSlotChecks()
{
    std::printf ("[66] Track instrument slot\n");
    const auto dir = tempFolder().getChildFile ("track-instrument");
    dir.createDirectory();
    juce::String err;

    // Tiny test synth that outputs a constant 0.25f on both channels while a note is active,
    // so tests can distinguish it from BasicSynth and verify it runs before the FX chain.
    struct TinySynthPlugin : public juce::AudioPluginInstance
    {
        TinySynthPlugin()
        {
            setPlayConfigDetails (2, 2, 48000.0, 512);
        }
        const juce::String getName() const override { return "Test Synth"; }
        void fillInPluginDescription (juce::PluginDescription& d) const override { d = test::GainPlugin::description ("Test Synth"); }
        void prepareToPlay (double, int) override {}
        void releaseResources() override {}
        void reset() override { gate = false; }
        void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer& midi) override
        {
            for (const auto meta : midi)
            {
                const auto msg = meta.getMessage();
                if (msg.isNoteOn()) gate = true;
                else if (msg.isNoteOff()) gate = false;
            }
            const float val = gate ? 0.25f : 0.0f;
            for (int ch = 0; ch < juce::jmin (2, b.getNumChannels()); ++ch)
            {
                auto* dst = b.getWritePointer (ch);
                for (int i = 0; i < b.getNumSamples(); ++i)
                    dst[i] = val;
            }
        }
        using juce::AudioProcessor::processBlock;
        juce::AudioProcessorEditor* createEditor() override { return nullptr; }
        bool hasEditor() const override { return false; }
        bool acceptsMidi() const override { return true; }
        bool producesMidi() const override { return false; }
        double getTailLengthSeconds() const override { return 0.0; }
        int getNumPrograms() override { return 1; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram (int) override {}
        const juce::String getProgramName (int) override { return "Default"; }
        void changeProgramName (int, const juce::String&) override {}
        void getStateInformation (juce::MemoryBlock& m) override { m.setSize (0); }
        void setStateInformation (const void*, int) override {}
        bool gate = false;
    };

    auto registerSynth = [] (Catalog& cat)
    {
        cat.addInternal (test::GainPlugin::description ("Test Synth"),
                         [] (double, int) { return std::make_unique<TinySynthPlugin>(); });
    };

    // 1. setTrackInstrument, bypassTrackInstrument, removeTrackInstrument, latency & refusal checks
    {
        Session s;
        test::addTestPlugins (s.catalog);
        registerSynth (s.catalog);
        Editor ed (s);
        int structureNotifications = 0;
        ed.onBeforeStructureChange = [&structureNotifications] { ++structureNotifications; };

        const int midiIdx = ed.addMidiTrack ("Lead");
        const int busIdx = ed.addBusTrack ("Bus", err);
        test::check (midiIdx == 0 && busIdx == 1, "created MIDI and Bus tracks");

        {
            const juce::ScopedLock sl (s.lock);
            juce::String slotErr;
            test::check (s.instrumentSlot (midiIdx, slotErr) == nullptr && slotErr.isNotEmpty(),
                         "instrumentSlot returns nullptr with error when no instrument is set");
        }

        // Refusal on Bus track
        juce::String busErr;
        test::check (! ed.setTrackInstrument (busIdx, "Test Gain", busErr) && busErr.isNotEmpty(),
                     "setTrackInstrument refuses Bus track");

        // Set instrument + latency with chain
        test::check (ed.setTrackInstrument (midiIdx, "Test Delay", err)
                         && s.tracks[0]->instrument != nullptr
                         && s.tracks[0]->instrument->plugin == "Test Delay",
                     "setTrackInstrument sets Test Delay as track instrument");
        test::check (structureNotifications == 1, "onBeforeStructureChange fired on setTrackInstrument");

        {
            const juce::ScopedLock sl (s.lock);
            juce::String slotErr;
            test::check (s.instrumentSlot (midiIdx, slotErr) == s.tracks[0]->instrument.get() && slotErr.isEmpty(),
                         "instrumentSlot returns active instrument slot");
        }

        // Failed setTrackInstrument leaves existing instrument untouched and does not fire onBeforeStructureChange
        juce::String missErr;
        test::check (! ed.setTrackInstrument (midiIdx, "No Such Synth", missErr)
                         && missErr.isNotEmpty()
                         && s.tracks[0]->instrument != nullptr
                         && s.tracks[0]->instrument->plugin == "Test Delay"
                         && structureNotifications == 1,
                     "failed setTrackInstrument leaves existing instrument untouched");

        test::check (ed.addPlugin (midiIdx, "Test Delay", -1, err), "add Test Delay to FX chain");
        test::check (s.tracks[0]->latency() == 128,
                     test::fmt ("Track::latency() sums instrument (64) + chain (64) = 128 (got %d)", s.tracks[0]->latency()));

        test::check (ed.bypassTrackInstrument (midiIdx, true, err)
                         && s.tracks[0]->instrument->bypass
                         && s.tracks[0]->latency() == 64,
                     "bypassTrackInstrument updates bypass and removes instrument latency");
        test::check (ed.bypassTrackInstrument (midiIdx, false, err)
                         && ! s.tracks[0]->instrument->bypass
                         && s.tracks[0]->latency() == 128,
                     "unbypassing instrument restores combined latency");

        // Frozen track refusals
        test::check (ed.addMidiClip (midiIdx, 0, 44100, "Clip", err).valid(), "add MIDI clip for freeze");
        test::check (ed.addMidiNote (midiIdx, 0, 0.0, 1.0, 60, 100, err) >= 0, "add MIDI note for freeze");
        const auto freezeWav = dir.getChildFile ("frozen.wav");
        test::check (ed.freezeTrack (midiIdx, freezeWav, err) && s.tracks[0]->frozen, "freeze MIDI track");
        test::check (s.tracks[0]->latency() == 0, "frozen track latency is 0");
        juce::String frozenErr;
        test::check (! ed.setTrackInstrument (midiIdx, "Test Gain", frozenErr) && frozenErr.isNotEmpty(),
                     "setTrackInstrument refuses frozen track");
        frozenErr.clear();
        test::check (! ed.bypassTrackInstrument (midiIdx, true, frozenErr) && frozenErr.isNotEmpty(),
                     "bypassTrackInstrument refuses frozen track");
        frozenErr.clear();
        test::check (! ed.removeTrackInstrument (midiIdx, frozenErr) && frozenErr.isNotEmpty(),
                     "removeTrackInstrument refuses frozen track");
        test::check (ed.unfreezeTrack (midiIdx, err), "unfreeze MIDI track");

        // Remove instrument
        test::check (ed.removeTrackInstrument (midiIdx, err) && s.tracks[0]->instrument == nullptr,
                     "removeTrackInstrument clears instrument");
        test::check (structureNotifications == 2, "onBeforeStructureChange fired on removeTrackInstrument");
        juce::String rmErr;
        test::check (! ed.removeTrackInstrument (midiIdx, rmErr) && rmErr.isNotEmpty(),
                     "removeTrackInstrument refuses when no instrument is present");
    }

    // 2. Audio routing: instrument runs before FX chain, suppresses BasicSynth, updates PlaybackSnapshot
    {
        Session s;
        test::addTestPlugins (s.catalog);
        registerSynth (s.catalog);
        Editor ed (s);
        const int t = ed.addMidiTrack ("Synth");
        test::check (ed.addMidiClip (t, 0, 44100, "Notes", err).valid(), "audio test: add MIDI clip");
        test::check (ed.addMidiNote (t, 0, 0.0, 2.0, 60, 100, err) >= 0, "audio test: add note");
        test::check (ed.addPlugin (t, "Test Gain", -1, err), "audio test: add Test Gain to FX chain");
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.tracks[0]->chain[0]->instance->getParameters()[0]))
            p->setValueNotifyingHost (p->convertTo0to1 (6.0f));

        // Without instrument: BasicSynth runs
        {
            const auto& snap = s.snapshots[(size_t) s.activeSnapshot.load()];
            test::check (! snap.tracks[0].hasMidiPlugin, "snapshot hasMidiPlugin is false without instrument");
        }
        juce::AudioBuffer<float> blk (2, 512);
        s.processBlock (blk, 0);
        test::check (s.tracks[0]->synth->activeVoiceCount() == 1 && blk.getMagnitude (0, 0, 512) > 0.01f,
                     "BasicSynth triggers when no instrument is set");

        // With instrument: Test Synth outputs 0.25f -> Test Gain (+6 dB) -> ~0.5f, BasicSynth stays silent
        test::check (ed.setTrackInstrument (t, "Test Synth", err), "set Test Synth instrument");
        {
            const auto& snap = s.snapshots[(size_t) s.activeSnapshot.load()];
            test::check (snap.tracks[0].hasMidiPlugin, "snapshot hasMidiPlugin is true with active instrument");
        }
        s.processBlock (blk, 0);
        const float expected = 0.25f * juce::Decibels::decibelsToGain (6.0f);
        test::check (s.tracks[0]->synth->activeVoiceCount() == 0
                         && std::abs (blk.getSample (0, 100) - expected) < 1e-3f,
                     "instrument runs before FX chain and suppresses BasicSynth");

        // Bypass instrument: BasicSynth runs again and snapshot hasMidiPlugin becomes false
        test::check (ed.bypassTrackInstrument (t, true, err), "bypass Test Synth");
        {
            const auto& snap = s.snapshots[(size_t) s.activeSnapshot.load()];
            test::check (! snap.tracks[0].hasMidiPlugin, "snapshot hasMidiPlugin is false when instrument is bypassed");
        }
        s.processBlock (blk, 0);
        test::check (s.tracks[0]->synth->activeVoiceCount() == 1,
                     "bypassing instrument falls back to BasicSynth");
    }

    // 3. Undo and redo for set / bypass / remove (with parameter state)
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        const int t = ed.addMidiTrack ("Keys");

        test::check (ed.setTrackInstrument (t, "Test Gain", err) && s.tracks[0]->instrument != nullptr,
                     "undo test: set Test Gain instrument");
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.tracks[0]->instrument->instance->getParameters()[0]))
            p->setValueNotifyingHost (p->convertTo0to1 (6.0f));
        test::check (ed.bypassTrackInstrument (t, true, err) && s.tracks[0]->instrument->bypass,
                     "undo test: bypass instrument");
        test::check (ed.undoLabel() == "Bypass instrument", "bypass records 'Bypass instrument' undo step");
        test::check (ed.removeTrackInstrument (t, err) && s.tracks[0]->instrument == nullptr,
                     "undo test: remove instrument");
        test::check (ed.undoLabel() == "Remove instrument", "remove records 'Remove instrument' undo step");

        // Undo remove -> instrument returns bypassed with +6 dB state
        test::check (ed.undo() && s.tracks[0]->instrument != nullptr
                         && s.tracks[0]->instrument->plugin == "Test Gain"
                         && s.tracks[0]->instrument->bypass,
                     "undo removeTrackInstrument restores instrument and bypass flag");
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.tracks[0]->instrument->instance->getParameters()[0]))
            test::check (std::abs (p->convertFrom0to1 (p->getValue()) - 6.0f) < 0.05f,
                         "undo removeTrackInstrument restores instrument parameter state");

        // Undo bypass -> instrument enabled
        test::check (ed.undo() && s.tracks[0]->instrument != nullptr && ! s.tracks[0]->instrument->bypass,
                     "undo bypassTrackInstrument restores unbypassed state");
        test::check (ed.undoLabel() == "Set instrument", "previous step is 'Set instrument'");

        // Undo set -> instrument gone
        test::check (ed.undo() && s.tracks[0]->instrument == nullptr,
                     "undo setTrackInstrument removes instrument");

        // Redo set -> bypass -> remove
        test::check (ed.redo() && s.tracks[0]->instrument != nullptr && ! s.tracks[0]->instrument->bypass,
                     "redo setTrackInstrument restores instrument");
        test::check (ed.redo() && s.tracks[0]->instrument != nullptr && s.tracks[0]->instrument->bypass,
                     "redo bypassTrackInstrument reapplies bypass");
        test::check (ed.redo() && s.tracks[0]->instrument == nullptr,
                     "redo removeTrackInstrument removes instrument again");
    }

    // 4. XML toXml/fromXml round-trip, describe(), and retryMissing()
    {
        Session s;
        test::addTestPlugins (s.catalog);
        Editor ed (s);
        const int t = ed.addMidiTrack ("Pad");
        test::check (ed.setTrackInstrument (t, "Test Gain", err), "xml test: set Test Gain");
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.tracks[0]->instrument->instance->getParameters()[0]))
            p->setValueNotifyingHost (p->convertTo0to1 (-6.0f));
        test::check (ed.bypassTrackInstrument (t, true, err), "xml test: bypass instrument");

        const auto desc = s.describe();
        const auto instDesc = desc["tracks"][0]["instrument"];
        test::check (instDesc.isObject()
                         && instDesc["plugin"].toString() == "Test Gain"
                         && (bool) instDesc["bypass"]
                         && ! (bool) instDesc["missing"]
                         && (int) instDesc["latencySamples"] == 0
                         && instDesc.hasProperty ("maker"),
                     "describe() includes instrument object with expected fields");

        const auto xml = s.toXml (juce::File());
        test::check (xml != nullptr && xml->getChildByName ("Track")->getChildByName ("Instrument") != nullptr,
                     "toXml writes <Instrument> child on <Track>");

        const auto projFile = dir.getChildFile ("inst.olympus");
        test::check (s.save (projFile, err), "save project with instrument");

        // Round-trip with plugin available
        Session loaded;
        test::addTestPlugins (loaded.catalog);
        test::check (loaded.load (projFile, err) && loaded.warnings.isEmpty(), "load project with instrument");
        test::check (loaded.tracks.size() == 1
                         && loaded.tracks[0]->instrument != nullptr
                         && loaded.tracks[0]->instrument->plugin == "Test Gain"
                         && loaded.tracks[0]->instrument->bypass
                         && loaded.tracks[0]->instrument->instance != nullptr,
                     "fromXml restores instrument slot, plugin, and bypass");
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (loaded.tracks[0]->instrument->instance->getParameters()[0]))
            test::check (std::abs (p->convertFrom0to1 (p->getValue()) + 6.0f) < 0.05f,
                         "fromXml restores instrument parameter state");

        // Missing plugin keeps savedState, reports missing in describe(), and recovers on retryMissing()
        Session missingSession;
        test::check (missingSession.load (projFile, err) && ! missingSession.warnings.isEmpty(),
                     "load with missing instrument records warning");
        test::check (missingSession.tracks[0]->instrument != nullptr
                         && missingSession.tracks[0]->instrument->instance == nullptr
                         && missingSession.tracks[0]->instrument->bypass
                         && missingSession.tracks[0]->instrument->savedState.getSize() > 0,
                     "missing instrument preserves Slot, bypass, and savedState");
        test::check ((bool) missingSession.describe()["tracks"][0]["instrument"]["missing"],
                     "describe() marks missing instrument as missing: true");

        test::addTestPlugins (missingSession.catalog);
        test::check (missingSession.retryMissing() == 1
                         && missingSession.tracks[0]->instrument->instance != nullptr,
                     "retryMissing() reloads missing track instrument with savedState");
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (missingSession.tracks[0]->instrument->instance->getParameters()[0]))
            test::check (std::abs (p->convertFrom0to1 (p->getValue()) + 6.0f) < 0.05f,
                         "retryMissing() restores saved instrument parameter state");
    }

    // 2. A block the lock missed plays no plugin: the notes that sound across it start again in the next block, and a slot's parameter
    // names are read once, when it is made (the arrangement's snapshot, built under the lock, reads that list and asks no plugin)
    {
        Session s;
        test::addTestPlugins (s.catalog);
        registerSynth (s.catalog);
        Editor ed (s);
        const int mi = ed.addMidiTrack ("Pad");
        test::check (ed.setTrackInstrument (mi, "Test Synth", err), "resume: Test Synth is the instrument");
        ed.addMidiClip (mi, 0, 480000, "Pad", err);
        ed.addMidiNote (mi, 0, 0.0, 8.0, 60, 100, err);

        juce::AudioBuffer<float> b (2, 512);
        s.processBlock (b, 0);
        test::check (b.getMagnitude (0, 0, 512) > 0.2f, "resume: the held note sounds in the first block");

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
        juce::AudioBuffer<float> missed (2, 512);
        s.processBlock (missed, 512);
        release = true;
        holder.join();

        juce::AudioBuffer<float> after (2, 512), later (2, 512);
        s.processBlock (after, 1024);
        s.processBlock (later, 1536);
        test::check (after.getMagnitude (0, 0, 512) > 0.2f && later.getMagnitude (0, 0, 512) > 0.2f,
                     "resume: the note that spans the missed block sounds again in the next block and goes on");

        test::check (ed.setTrackInstrument (mi, "Test Gain", err) && s.tracks[0]->instrument != nullptr, "names: Test Gain is the instrument");
        const auto& slot = *s.tracks[0]->instrument;
        test::check (! slot.paramNames.empty() && (int) slot.paramNames.size() == slot.instance->getParameters().size(),
                     "names: the slot holds one name per parameter, read when it was made");
    }

    dir.deleteRecursively();
}
