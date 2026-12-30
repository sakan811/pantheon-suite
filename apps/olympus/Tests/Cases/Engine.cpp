// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The audio path: latency, real-time safety, the engine figures and parallel tracks.

#include "../Support.h"

void addClipLockChecks()
{
    std::printf ("[37] Adding a clip: the file is read with the session's lock free (a decode under it would silence the audio callback), and a refusal changes nothing\n");
    juce::String err;
    Session s;
    test::addTestPlugins (s.catalog);
    test::check (s.adoptRate (48000.0, err), "the session is at 48 kHz");
    s.addEmptyTrack ("Lane");
    Editor editor (s);
    const auto big = makeWav ("big-read.wav", 44100.0, 2, 44100 * 20, 0.3f, 330.0); // 20 s at 44.1 kHz: read and resampled to 48 kHz
    std::atomic<bool> reading { false }, done { false };
    std::atomic<int> freeTries { 0 };
    std::thread spy ([&]
    {
        while (! done.load())
            if (reading.load() && s.lock.tryEnter())
            {
                if (reading.load()) ++freeTries;
                s.lock.exit();
            }
    });
    reading = true;
    const auto clip = editor.addClip (0, big, 0, 0, 0, err);
    reading = false;
    done = true;
    spy.join();
    test::check (clip.valid() && s.tracks[0]->clips.size() == 1 && s.tracks[0]->clips[0].audio->getNumSamples() == 960000,
                 test::fmt ("the 20 s file is added, resampled (%d samples)", clip.valid() ? (int) s.tracks[0]->clips[0].audio->getNumSamples() : -1));
    // the spy gets the lock only while the read runs outside it: a read under the lock leaves it one or two tries, in the window before the add takes it
    test::check (freeTries.load() > 1000, test::fmt ("the lock was free %d times while the file was read (a read under it allows one or two)", freeTries.load()));

    s.dirty = false;
    const bool wasUndoable = editor.undo();   // the add is one undo step
    test::check (wasUndoable && s.tracks[0]->clips.empty(), "the add is one undo step");
    s.dirty = false;
    test::check (! editor.addClip (0, big, 0, 999999999, 0, err).valid() && ! err.isEmpty() && s.tracks[0]->clips.empty() && ! s.dirty,
                 "a clip from past the end of the file is refused, and the session is untouched");
    test::check (! editor.addClip (5, big, 0, 0, 0, err).valid() && err.contains ("No track 5") && ! s.dirty, "a track that is not there is refused, and nothing changes");
    test::check (! editor.addClip (0, tempFolder().getChildFile ("bus/none.wav"), 0, 0, 0, err).valid() && err.isNotEmpty() && s.tracks[0]->clips.empty(),
                 "a file that is not there is refused with the reason");
}

// [38] A plugin that changes its latency: after the timer's call the tracks follow it; a missing plugin a scan finds is given its slot; slots
// that listen to a plugin are removed safely by every way out of a session.
void latencyChecks()
{
    std::printf ("[38] Latency changes: a plugin that reports a new latency moves the tracks' delays once the window has followed it; a missing plugin is retried; removals with listeners are safe\n");
    juce::String err;
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addEmptyTrack ("A");
        s.addEmptyTrack ("B");
        test::check (s.setChain (0, { "test gain" }, err) && s.setChain (1, { "test delay" }, err), "track A has no latency, track B a delay of 64");
        test::check (s.tracks[0]->mainDelay.delay() == 64 && s.tracks[1]->mainDelay.delay() == 0, "so A is delayed by 64 to line up with B");
        auto* gain = dynamic_cast<test::GainPlugin*> (s.tracks[0]->chain[0]->instance.get());
        test::check (gain != nullptr, "A's plugin is the test gain");
        gain->changeLatency (100);   // a linear-phase switch: the plugin reports it, and the flag is set (no lock, any thread)
        test::check (s.latencyWatch.changed.load(), "the plugin's report is noticed");
        test::check (s.takeLatencyChange() && ! s.takeLatencyChange(), "takeLatencyChange reads the report once");
        s.updateLatencies();   // what the window's timer does after it
        test::check (s.tracks[0]->mainDelay.delay() == 0 && s.tracks[1]->mainDelay.delay() == 36, "B is now delayed by 36 (100 - 64) and A by 0: the tracks follow the new latency");
        test::check (s.maxLatency() == 100, "and the session's latency is the new one");
    }

    {
        // a project's missing plugin (a track's and a monitor chain's) gets another try when the scan has found it
        Session m;
        test::addTestPlugins (m.catalog);
        m.addEmptyTrack ("M");
        m.tracks[0]->chain.push_back (std::make_unique<Slot>());
        m.tracks[0]->chain.back()->plugin = "Late Plugin";
        m.monitor.push_back (std::make_unique<Slot>());
        m.monitor.back()->plugin = "Late Plugin";
        test::check (m.retryMissing() == 0 && m.tracks[0]->chain.back()->instance == nullptr, "a plugin not found is still missing: nothing changes");
        m.catalog.addInternal (test::GainPlugin::description ("Late Plugin"), [] (double, int) { return std::make_unique<test::GainPlugin> ("Late Plugin", 0); });
        test::check (m.retryMissing() == 2 && m.tracks[0]->chain.back()->instance != nullptr && m.monitor.back()->instance != nullptr,
                     "found by a scan: its track slot and its monitor slot take the plugin");
        test::check (m.retryMissing() == 0, "a plugin that is there is not made again");
    }

    {
        // slots that listen to their plugins are removed on every way out: a plugin removed, a track removed, the session destroyed
        Session r;
        test::addTestPlugins (r.catalog);
        r.addEmptyTrack ("R");
        r.addEmptyTrack ("R2");
        test::check (r.setChain (0, { "test gain", "test delay" }, err) && r.setChain (1, { "test delay" }, err), "two chains to take apart");
        test::check (r.removePlugin (0, 0, err) && r.removeTrack (1, err) && r.tracks.size() == 1, "a plugin and a track are removed");
        test::check (r.addMonitorPlugin ("test gain", -1, err) && r.monitor.size() == 1, "the monitor chain takes a plugin too");
        // the session goes out of scope with its listening plugins: their destructors remove the listener first (no crash, the checks reach the end)
    }
    test::check (true, "a session with listening plugins was destroyed");
}

// [44] R2.7: Session::copyChain holds Session::lock while snapshotting chain/state, releases lock across makeSlot, and deduplicates targets.
void copyChainLockChecks()
{
    std::printf ("[44] Session::copyChain: lock protects getStateInformation vs processBlock without blocking audio during makeSlot\n");
    tempFolder().getChildFile ("copy-lock").createDirectory();
    const auto wav = makeWav ("copy-lock/a.wav", 48000.0, 2, 4800, 0.5f, 440.0);

    // Part A: deterministic barrier proving copyChain waits for Session::lock before calling getStateInformation
    {
        auto spy = std::make_shared<SpyState>();
        Session s;
        s.catalog.addInternal (test::GainPlugin::description ("Spy Plugin"), [spy] (double, int)
                               { return std::make_unique<SpyPlugin> ("Spy Plugin", spy); });
        juce::String err;
        s.addTrack (wav, "T0", err);
        s.addTrack (wav, "T1", err);
        test::check (s.setChain (0, { "Spy Plugin" }, err), "spy plugin loaded on track 0");

        spy->blockInProcess.store (true);
        std::thread audioThread ([&]
        {
            juce::AudioBuffer<float> buf (2, kBlockSize);
            s.processBlock (buf, 0);
        });
        for (int ms = 0; ms < 2000 && ! spy->enteredProcess.load(); ++ms)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        test::check (spy->enteredProcess.load(), "audio thread entered processBlock");

        bool copyOk = false;
        juce::String copyErr;
        std::thread copyThread ([&] { copyOk = s.copyChain (0, { 1 }, copyErr); });
        std::this_thread::sleep_for (std::chrono::milliseconds (15));
        test::check (spy->stateCalls.load() == 0, "copyChain waits for Session::lock before reading getStateInformation");

        spy->blockInProcess.store (false);
        audioThread.join();
        copyThread.join();
        test::check (copyOk && spy->raceDetected.load() == 0 && spy->stateCalls.load() == 1 && s.tracks[1]->chain.size() == 1,
                     "after lock release copyChain completes with zero raceDetected");
    }

    // Part B: slow makeSlot does not hold Session::lock, plus concurrent stress with duplicate targets
    {
        auto spy = std::make_shared<SpyState>();
        auto slowMade = std::make_shared<std::atomic<bool>> (false);
        auto audioRanDuringMakeSlot = std::make_shared<std::atomic<bool>> (false);
        Session s;
        s.catalog.addInternal (test::GainPlugin::description ("Spy Plugin"), [spy] (double, int)
                               { return std::make_unique<SpyPlugin> ("Spy Plugin", spy); });
        s.catalog.addInternal (test::GainPlugin::description ("Slow Spy"), [spy, slowMade, audioRanDuringMakeSlot] (double, int)
                               {
                                   if (slowMade->exchange (true))
                                   {
                                       const int startCalls = spy->processCalls.load();
                                       for (int ms = 0; ms < 500; ++ms)
                                       {
                                           if (spy->processCalls.load() > startCalls)
                                           {
                                               audioRanDuringMakeSlot->store (true);
                                               break;
                                           }
                                           std::this_thread::sleep_for (std::chrono::milliseconds (1));
                                       }
                                   }
                                   return std::make_unique<SpyPlugin> ("Slow Spy", spy);
                               });
        juce::String err;
        s.addTrack (wav, "T0", err);
        s.addTrack (wav, "T1", err);
        s.addTrack (wav, "T2", err);
        test::check (s.setChain (0, { "Slow Spy" }, err), "slow spy loaded on track 0");

        std::atomic<bool> stopAudio { false };
        std::thread audioThread ([&]
        {
            juce::AudioBuffer<float> buf (2, kBlockSize);
            while (! stopAudio.load())
            {
                s.processBlock (buf, 0);
                std::this_thread::sleep_for (std::chrono::microseconds (200));
            }
        });
        for (int ms = 0; ms < 500 && spy->processCalls.load() == 0; ++ms)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));

        test::check (s.copyChain (0, { 1 }, err), "copyChain with Slow Spy succeeds");
        test::check (audioRanDuringMakeSlot->load(), "processBlock continues running while makeSlot runs outside Session::lock");

        test::check (s.setChain (0, { "Spy Plugin" }, err), "switch track 0 to Spy Plugin for stress loop");
        for (int round = 0; round < 20; ++round)
            test::check (s.copyChain (0, { 1, 1, 2 }, err), "concurrent copyChain with duplicate targets succeeds");

        stopAudio.store (true);
        audioThread.join();
        test::check (spy->raceDetected.load() == 0 && s.tracks[1]->chain.size() == 1 && s.tracks[2]->chain.size() == 1,
                     "concurrent processBlock + copyChain finishes with raceDetected == 0 and deduplicated target chains");
    }
    tempFolder().getChildFile ("copy-lock").deleteRecursively();
}

// [45] R2.8: Session::processBlock ignores n <= 0 and chunks n > kBlockSize identically to kBlockSize slices.
void processBlockChunkChecks()
{
    std::printf ("[45] Session::processBlock: n <= 0 is a no-op and n > kBlockSize matches kBlockSize chunking bitwise\n");
    tempFolder().getChildFile ("pb-chunk").createDirectory();
    const auto imp = makeWav ("pb-chunk/imp.wav", 48000.0, 2, 4800, 0.5f, 0.0, 300);

    auto setupSession = [&] (Session& s)
    {
        juce::String err;
        test::addTestPlugins (s.catalog);
        s.addTrack (imp, "Dry", err);
        s.addTrack (imp, "Wet", err);
        s.addTrack (imp, "Muted", err);
        s.setChain (1, { "test gain", "test delay" }, err);
        setGain (s, 1, 0, -3.0);
        s.setChain (2, { "test delay" }, err);
        // Prime Track 2's delayDirty while unmuted, then mute it
        juce::AudioBuffer<float> prime (2, 16);
        s.processBlock (prime, 0);
        s.tracks[0]->peakL = 0.0f; s.tracks[0]->peakR = 0.0f;
        s.tracks[1]->peakL = 0.0f; s.tracks[1]->peakR = 0.0f;
        s.tracks[2]->peakL = 0.0f; s.tracks[2]->peakR = 0.0f;
        s.masterPeakL = 0.0f; s.masterPeakR = 0.0f;
        s.tracks[2]->mute = true;
        s.metronomeOn = true;
        s.masterDb = -3.0f;
        s.loopStart = 0;
        s.loopEnd = 96000;
        s.loopOn = true;
        s.prepare (false);
    };

    // n <= 0 check
    {
        Session s;
        setupSession (s);
        s.head.set (1234, false);
        juce::AudioBuffer<float> empty (2, 0);
        s.processBlock (empty, 0);
        test::check (s.head.getPosition()->getTimeInSamples().orFallback (-1) == 1234
                         && s.tracks[0]->peakL.load() == 0.0f && s.masterPeakL.load() == 0.0f,
                     "processBlock with n == 0 leaves head and peaks untouched");
    }

    // n > kBlockSize bitwise equivalence check
    Session sBig, sChunked;
    setupSession (sBig);
    setupSession (sChunked);

    juce::AudioBuffer<float> big1 (2, 1300), big2 (2, 700);
    sBig.processBlock (big1, 0);
    sBig.processBlock (big2, 1300);

    juce::AudioBuffer<float> chk1 (2, 1300), chk2 (2, 700);
    const auto runChunked = [&] (juce::AudioBuffer<float>& dest, juce::int64 start)
    {
        const int total = dest.getNumSamples();
        for (int off = 0; off < total; off += kBlockSize)
        {
            const int cnt = juce::jmin (kBlockSize, total - off);
            juce::AudioBuffer<float> slice (2, cnt);
            sChunked.processBlock (slice, start + off);
            for (int ch = 0; ch < 2; ++ch)
                dest.copyFrom (ch, off, slice, ch, 0, cnt);
        }
    };
    runChunked (chk1, 0);
    runChunked (chk2, 1300);

    test::check (sameAudio (big1, chk1) && sameAudio (big2, chk2), "oversized processBlock matches kBlockSize slices bitwise");
    test::check (sBig.tracks[0]->peakL.load() == sChunked.tracks[0]->peakL.load()
                     && sBig.tracks[1]->peakL.load() == sChunked.tracks[1]->peakL.load()
                     && sBig.masterPeakL.load() == sChunked.masterPeakL.load()
                     && sBig.masterPeakR.load() == sChunked.masterPeakR.load(),
                 "track and master peaks match chunked runs");
    test::check (sBig.head.getPosition()->getTimeInSamples().orFallback (-1) == sChunked.head.getPosition()->getTimeInSamples().orFallback (-1)
                     && close (sBig.head.getPosition()->getPpqPosition().orFallback (-1.0), sChunked.head.getPosition()->getPpqPosition().orFallback (-2.0)),
                 "final playhead position and ppq match chunked runs");
    test::check (! sBig.tracks[2]->delayDirty && sBig.tracks[2]->mainDelay.position() == 0, "muted track cleared delayDirty on oversized block");
    tempFolder().getChildFile ("pb-chunk").deleteRecursively();
}

void batch1FixesChecks()
{
    std::printf ("[54] Batch 1 fixes: Editor NaN rejection, Gesture clearUndo, addEmptyTrack latency, renderStems head stop, 3/8 metronome\n");
    const auto dir = tempFolder().getChildFile ("batch1");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto wav = makeWav ("batch1/tone.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;

    // 1. Editor NaN/Inf rejection + Gesture clearUndo + canUndo/canRedo during Gesture
    {
        Session s;
        test::check (s.addTrack (wav, "T", err), "added track for NaN checks");
        Editor ed (s);
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        test::check (ed.setTrackGain (0, -3.0f, err) && ed.setTrackPan (0, 0.25f, err) && ed.setClipGain (0, 0, -2.0f, err),
                     "initial finite edits succeed");
        ed.setMasterDb (-4.0f);

        test::check (! ed.setTrackGain (0, nan, err) && ! ed.setTrackGain (0, inf, err) && close (s.tracks[0]->gainDb, -3.0),
                     "NaN/Inf rejected by setTrackGain");
        test::check (! ed.setTrackPan (0, nan, err) && ! ed.setTrackPan (0, -inf, err) && close (s.tracks[0]->pan, 0.25),
                     "NaN/Inf rejected by setTrackPan");
        test::check (! ed.setClipGain (0, 0, nan, err) && ! ed.setClipGain (0, 0, inf, err) && close (s.tracks[0]->clips[0].gainDb, -2.0),
                     "NaN/Inf rejected by setClipGain");
        ed.setMasterDb (nan);
        ed.setMasterDb (inf);
        test::check (close (s.masterDb, -4.0), "NaN/Inf ignored by setMasterDb");

        test::check (ed.canUndo(), "canUndo is true before gesture");
        {
            Gesture g (ed, "Drag");
            test::check (! ed.canUndo() && ! ed.canRedo(), "canUndo and canRedo are false during an active Gesture");
            ed.setTrackGain (0, -6.0f, err);
            ed.clearUndo();
            ed.setTrackGain (0, -8.0f, err);
        }
        test::check (! ed.canUndo() && ! ed.canRedo(), "clearUndo during Gesture prevents stale undo step on exit");
    }

    // 2. addEmptyTrack inherits maxLatency() delay compensation + renderStems stops head on finish & cancel
    {
        Session s;
        test::addTestPlugins (s.catalog);
        test::check (s.addTrack (wav, "Latent", err) && s.setChain (0, { "Test Delay" }, err), "latent track ready");
        const int maxLat = s.tracks[0]->latency();
        const int emptyIdx = s.addEmptyTrack ("Empty");
        test::check (maxLat > 0 && s.tracks[(size_t) emptyIdx]->mainDelay.delay() == maxLat,
                     "addEmptyTrack inherits maxLatency() delay compensation");

        RenderOptions opts;
        opts.folder = dir.getChildFile ("out");
        RenderResult res;
        test::check (s.renderStems (opts, res, err) && ! s.head.playing.load() && ! s.head.getPosition()->getIsPlaying(),
                     "renderStems leaves head.playing false on completion");

        RenderOptions cancelOpts;
        cancelOpts.folder = dir.getChildFile ("cancel");
        RenderResult cancelRes;
        test::check (! s.renderStems (cancelOpts, cancelRes, err, [] (float) { return false; })
                         && cancelRes.stopped && ! s.head.playing.load() && ! s.head.getPosition()->getIsPlaying(),
                     "renderStems leaves head.playing false on cancel");
    }

    // 3. 3/8 metronome downbeat accent accuracy
    {
        Session s;
        s.sampleRate = 48000.0;
        s.tempo.sampleRate = 48000.0;
        s.tempo.setSignature (3, 8);
        s.metronomeOn = true;
        juce::AudioBuffer<float> block (2, 256);
        s.processBlock (block, 0);
        const float p0 = block.getMagnitude (0, 0, 256);
        s.processBlock (block, 24000);
        const float p1 = block.getMagnitude (0, 0, 256);
        s.processBlock (block, 72000);
        const float p3 = block.getMagnitude (0, 0, 256);
        test::check (p0 > 0.30f && p1 > 0.15f && p1 < 0.28f && p3 > 0.30f,
                     test::fmt ("3/8 metronome accents beat 0 (%.3f) and beat 3 (%.3f), not beat 1 (%.3f)", p0, p3, p1));
    }

    dir.deleteRecursively();
}

// [58] The 2026-11-21 hunt, batch 2: the mix is the sum of the written stems through a plugin's NaN and a gain that overflows float (a
// mix-only render writes the same bytes); a resample whose wanted length overflows refuses the rate whole; barBeatAt saturates its bar at
// both ends; a loop that scales to equal ends goes off; processMonitor leaves a non-zero block alone while the lock is busy; the first
// imported file's rate prepares the tracks' plugins, and the first clip's rate follows a rate-dependent latency.
void batch2FixesChecks()
{
    std::printf ("[58] Batch 2 fixes: the mix sums the written stems through a NaN and a gain overflow, a resample overflow refuses the rate, the bar saturates both ends, a collapsed loop goes off, the monitor's busy lock, the first file's rate prepares the tracks and their latencies\n");
    const auto dir = tempFolder().getChildFile ("batch2");
    dir.deleteRecursively();
    dir.createDirectory();
    juce::String err;

    // 1. A plugin's NaN is zeroed once in the gained block both paths read, so the stem and the mix read the same samples
    {
        Session s;
        test::addTestPlugins (s.catalog);
        const auto sine = makeWav ("batch2/nan-sine.wav", 48000.0, 2, 48000, 0.5f, 1000.0);
        const auto tone = makeWav ("batch2/nan-tone.wav", 48000.0, 2, 48000, 0.5f, 440.0);
        test::check (s.addTrack (sine, "NaN", err) && s.addTrack (tone, "Tone", err), "two tracks");
        test::check (s.addPlugin (0, "test gain", -1, err), "a gain on the first");
        auto* g = dynamic_cast<test::GainPlugin*> (s.tracks[0]->chain[0]->instance.get());
        test::check (g != nullptr, "it is the test gain");
        g->emitNan = true;   // one NaN at the start of every block it processes: the stem samples 0, 512, 1024, ...
        RenderOptions o;
        o.folder = dir.getChildFile ("nan");
        RenderResult r;
        test::check (s.renderStems (o, r, err), "render with the NaN plugin: " + err);
        const auto stem0 = readWav (o.folder.getChildFile ("01-NaN.wav"));
        const auto stem1 = readWav (o.folder.getChildFile ("02-Tone.wav"));
        const auto mix = readWav (o.folder.getChildFile ("mix.wav"));
        test::check (stem0.getNumSamples() == 48000 && stem1.getNumSamples() == 48000 && mix.getNumSamples() == 48000,
                     "the stems and the mix are as long as the audio");
        test::check (stem0.getSample (0, 0) == 0.0f && stem0.getSample (0, 512) == 0.0f, "the stem zeroed the NaN at the block starts");
        test::check (std::abs (stem1.getSample (0, 512)) > 0.1f, "the other track is audible at the NaN position");
        bool sums = true;
        for (int ch = 0; ch < 2 && sums; ++ch)
            for (int i = 0; i < 48000; ++i)
                if (std::abs (mix.getSample (ch, i) - (stem0.getSample (ch, i) + stem1.getSample (ch, i))) > 1e-6f) { sums = false; break; }
        test::check (sums, "the mix is the sum of the written stems, sample for sample, the NaN positions included");
    }

    // 2. A resample whose wanted length overflows int refuses the rate whole: nothing changes, and a later sane rate still converts
    {
        Session s;
        test::addTestPlugins (s.catalog);
        const auto tiny = makeWav ("batch2/tiny8k.wav", 8000.0, 2, 100, 0.5f, 440.0);
        test::check (s.addTrack (tiny, "Keep", err) && s.sampleRate == 8000.0, "a 100-sample file at 8 kHz sets the session's rate");
        const auto* before = s.tracks[0]->clips[0].audio.get();
        // wanted = ceil(100 * rate / 8000) > INT_MAX - 16: the resampler cannot make it, so the rate is refused before anything changes
        const double huge = 8000.0 * 2.2e9 / 100.0;
        test::check (! s.adoptRate (huge, err), "the rate is refused");
        test::check (err.contains ("Keep") && err.contains ("tiny8k"), "the error names the track and the clip: " + err);
        test::check (s.sampleRate == 8000.0 && s.tracks[0]->clips[0].audio.get() == before
                     && s.tracks[0]->clips[0].audio->getNumSamples() == 100,
                     "the session is unchanged: the same rate, the same buffer, still 100 samples");
        test::check (s.adoptRate (48000.0, err) && s.tracks[0]->clips[0].audio->getNumSamples() == 600,
                     "a sane rate afterwards resamples the kept buffer once, to 600 samples");
    }

    // 3. barBeatAt saturates the bar instead of casting an out-of-range double to int
    {
        TempoMap m;   // 48 kHz, 120 bpm, 4/4
        const auto far = m.barBeatAt (1e18);
        test::check (far.bar == std::numeric_limits<int>::max(), "a position past every bar saturates at INT_MAX");
        test::check (far.beat >= 1 && far.beat <= 4 && far.fraction >= 0.0 && far.fraction <= 1.0,
                     "the beat and the fraction stay in range there");
        const auto neg = m.barBeatAt (-1e18);
        test::check (neg.bar == std::numeric_limits<int>::min() + 2, "a position before every bar saturates at the low end");
        test::check (neg.beat >= 1 && neg.beat <= 4 && neg.fraction >= 0.0 && neg.fraction <= 1.0,
                     "the beat and the fraction stay in range there too");
        const auto normal = m.barBeatAt (96000.0);
        test::check (normal.bar == 2 && normal.beat == 1, "an ordinary position is unchanged");
    }

    // 4. A loop that scales to equal ends goes off; a wide one stays on
    {
        Session s;
        test::addTestPlugins (s.catalog);
        const auto tiny = makeWav ("batch2/loop8k.wav", 8000.0, 2, 8000, 0.5f, 440.0);
        test::check (s.addTrack (tiny, "Loop", err), "a track at 8 kHz");
        s.loopStart = 100;
        s.loopEnd = 101;   // one sample wide
        s.loopOn = true;
        test::check (s.adoptRate (2000.0, err) && s.loopStart == 25 && s.loopEnd == 25,
                     "the loop scales to equal ends (100 and 101 at a quarter of the rate)");
        test::check (! s.loopOn, "a loop with no width is off, not an enabled zero-width loop");
        s.loopStart = 1000;
        s.loopEnd = 5000;
        s.loopOn = true;
        test::check (s.adoptRate (8000.0, err) && s.loopStart == 4000 && s.loopEnd == 20000 && s.loopOn,
                     "a wide loop stays on through the same kind of change");
    }

    // 5. processMonitor leaves a non-zero block byte-unchanged while the lock is busy (the try-lock missed). The holder is another thread:
    // juce::CriticalSection is recursive, so the test's own thread would always get the try-lock.
    {
        Session s;
        test::addTestPlugins (s.catalog);
        const auto wav = makeWav ("batch2/mon.wav", 48000.0, 2, 4800, 0.5f, 440.0);
        test::check (s.addTrack (wav, "M", err) && s.addMonitorPlugin ("test gain", -1, err), "a monitor gain");
        setMonitorGain (s, 0, 6.0);
        juce::AudioBuffer<float> out (2, 1300), before (2, 1300);
        fillSine (out, 440.0, 0.5f, 48000.0);
        before.makeCopyOf (out);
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
        s.processMonitor (out);
        test::check (sameAudio (out, before), "while the lock is busy every sample of the block is left as it was");
        release = true;
        holder.join();
        s.processMonitor (out);
        test::check (scaledBy (out, before, juce::Decibels::decibelsToGain (6.0f)), "with the lock free the same block goes through the gain");
    }

    // 6. The first imported file's rate re-prepares the tracks' plugins, without a play or a prepare call
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addEmptyTrack ("Early");
        test::check (s.addPlugin (0, "test gain", -1, err) && s.sampleRate == 0.0, "a plugin before any rate is known");
        auto* g = dynamic_cast<test::GainPlugin*> (s.tracks[0]->chain[0]->instance.get());
        test::check (g != nullptr && g->preparedRate == 48000.0, "it is prepared at the 48 kHz fallback");
        const auto wav96 = makeWav ("batch2/first96.wav", 96000.0, 2, 9600, 0.5f, 440.0);
        test::check (s.addTrack (wav96, "Audio", err) && s.sampleRate == 96000.0, "the first file sets the session's rate");
        test::check (g->preparedRate == 96000.0, "the track's plugin is prepared at it, without togglePlay or prepare");
    }

    // 7. A finite sample the gain pushes past float is zeroed in the gained block both paths read: the mix stays the sum of the written
    // stems at the overflow positions, and a mix-only render writes the same mix.wav bytes as a full one
    {
        Session s;
        test::addTestPlugins (s.catalog);
        const auto huge = makeWav ("batch2/huge.wav", 48000.0, 2, 4800, 1e37f, 440.0, 100, 32);
        const auto tone = makeWav ("batch2/ovf-tone.wav", 48000.0, 2, 4800, 0.5f, 440.0);
        test::check (s.addTrack (huge, "Huge", err) && s.addTrack (tone, "Tone", err), "two tracks");
        s.tracks[0]->clips[0].gainDb = 24.0f; // clip +24 dB and fader +12 dB: 1e37 * 15.85 * 3.98 is past FLT_MAX at the sine's peaks
        s.tracks[0]->gainDb = 12.0f;
        err.clear();
        RenderOptions o;
        o.folder = dir.getChildFile ("ovf-full");
        RenderResult r;
        test::check (s.renderStems (o, r, err), "the full render: " + err);
        const auto stem0 = readWav (o.folder.getChildFile ("01-Huge.wav"));
        const auto stem1 = readWav (o.folder.getChildFile ("02-Tone.wav"));
        const auto mix = readWav (o.folder.getChildFile ("mix.wav"));
        test::check (stem0.getSample (0, 27) == 0.0f && std::abs (stem1.getSample (0, 27)) > 0.1f,
                     "the overflowed sample is zero in the stem while the other track is audible there");
        bool sums = true;
        for (int ch = 0; ch < 2 && sums; ++ch)
            for (int i = 0; i < 4800; ++i)
                if (std::abs (mix.getSample (ch, i) - (stem0.getSample (ch, i) + stem1.getSample (ch, i))) > 1e-6f) { sums = false; break; }
        test::check (sums, "the mix is the sum of the written stems at the overflow positions too");
        RenderOptions o2;
        o2.folder = dir.getChildFile ("ovf-mix");
        o2.writeStems = false;
        test::check (s.renderStems (o2, r, err), "the mix-only render: " + err);
        juce::MemoryBlock full, mixOnly;
        test::check (o.folder.getChildFile ("mix.wav").loadFileAsData (full) && o2.folder.getChildFile ("mix.wav").loadFileAsData (mixOnly)
                     && full == mixOnly, "the mix-only render's mix.wav is byte for byte the full render's");
    }

    // 8. The first audio through addClip (not addTrack) prepares the tracks and follows a rate-dependent latency, without a play or prepare
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addEmptyTrack ("Early");
        s.addEmptyTrack ("Late");
        test::check (s.addPlugin (0, "test gain", -1, err) && s.sampleRate == 0.0, "a plugin before any rate is known");
        auto* g = dynamic_cast<test::GainPlugin*> (s.tracks[0]->chain[0]->instance.get());
        test::check (g != nullptr && g->preparedRate == 48000.0, "it is prepared at the 48 kHz fallback");
        g->useRateLatency(); // its latency now follows the prepared rate: 480 at the fallback, 960 at 96 kHz
        test::check (g->getLatencySamples() == 480, "the latency at the fallback rate");
        const auto wav96 = makeWav ("batch2/clip96.wav", 96000.0, 2, 9600, 0.5f, 440.0);
        test::check (s.addClip (0, wav96, 0, err) >= 0 && s.sampleRate == 96000.0, "the first audio is a clip, not a track");
        test::check (g->preparedRate == 96000.0 && g->getLatencySamples() == 960, "the plugin is prepared at the file's rate");
        const int expected = s.maxLatency() - s.tracks[1]->latency();
        test::check (expected == 960 && s.tracks[1]->mainDelay.delay() == expected,
                     "the other track's delay follows the new latency, without togglePlay or prepare");
    }

    dir.deleteRecursively();
}

// [81] Route latency (P2): each route is compensated on its own, so the live output equals renderStems' mix sample for sample with latent
// tracks, a post-fader and a pre-fader send, a bus with a latent plugin, and a bus into a bus (the send into the second bus is 64 samples late).
void routeLatencyChecks()
{
    std::printf ("[81] Route latency: processBlock (37-sample calls) equals renderStems' mix.wav sample for sample, delayed by the longest route, with latent tracks, sends and buses\n");
    const char* names[] = { "a post-fader send to a bus", "a pre-fader send to a bus", "a bus with a latent plugin", "a bus into a bus, and a send into the second" };
    for (int scenario = 0; scenario < 4; ++scenario)
    {
        const auto tag = "route-" + juce::String (scenario);
        Session s;
        buildRouteSession (s, scenario, tag);
        checkRouteParity (s, tag, names[scenario]);
    }
}

// [82] The audio callback allocates nothing once a session is prepared: processBlock with the routes of [81] (after one warm-up block) makes no allocation
// in 50 blocks of 37 samples, on the thread that runs it.
void realtimeAllocationChecks()
{
    std::printf ("[82] Real-time: processBlock makes no allocation after one warm-up block, with latent tracks, sends and buses\n");
    Session s;
    buildRouteSession (s, 3, "route-alloc");
    s.prepare (false);
    juce::AudioBuffer<float> live (2, 37);
    s.processBlock (live, 0);

    allocationProbe::allocations = 0;
    allocationProbe::counting = true;
    for (int b = 1; b <= 50; ++b)
        s.processBlock (live, (juce::int64) b * 37);
    allocationProbe::counting = false;
    const auto made = allocationProbe::allocations;
    test::check (made == 0, test::fmt ("processBlock made %d allocations in 50 blocks of 37 samples (expected none)", (int) made));

    // with parallelTracks on, every thread counts: the workers' blocks make no allocation either (the pool is made before the count)
    Session p;
    buildRouteSession (p, 3, "route-alloc-par");
    p.prepare (false);
    p.setParallelTracks (true);
    test::check (p.trackWorkers() > 0, "the parallel session has workers (" + juce::String (p.trackWorkers()) + ")");
    juce::AudioBuffer<float> pl (2, 37);
    p.processBlock (pl, 0);
    allocationProbe::everyThreadCount = 0;
    allocationProbe::everyThread = true;
    for (int b = 1; b <= 50; ++b)
        p.processBlock (pl, (juce::int64) b * 37);
    allocationProbe::everyThread = false;
    const auto madeParallel = allocationProbe::everyThreadCount.load();
    test::check (madeParallel == 0, test::fmt ("with parallelTracks on, every thread made %d allocations in 50 blocks of 37 samples (expected none)", (int) madeParallel));
}

// [83] A send's compensation line belongs to its route: when a send before it is removed, the send that stays keeps its own line (its own
// audio), not the removed send's. Both buses have the same delay, so only the route tells the two lines apart.
void sendLineIdentityChecks()
{
    std::printf ("[83] Send lines: removing a send keeps the remaining send's line with its own audio, not the removed send's\n");
    Session s;
    s.catalog.addInternal (test::GainPlugin::description ("Test Late"), [] (double, int) { return std::make_unique<test::GainPlugin> ("Test Late", 100); });
    test::addTestPlugins (s.catalog);
    juce::String err;
    const auto sine = makeWav ("sendline-sine.wav", 48000.0, 2, 9600, 0.5f, 1000.0);
    const auto low = makeWav ("sendline-low.wav", 48000.0, 2, 9600, 0.5f, 300.0);
    // two latent tracks, each feeding its own bus, so both buses take in 100 samples and the dry track's two sends get the same delay
    test::check (s.addTrack (sine, "Latent A", err) && s.addPlugin (0, "test late", -1, err), "a latent track A (100 samples)");
    test::check (s.addTrack (sine, "Latent B", err) && s.addPlugin (1, "test late", -1, err), "a latent track B (100 samples)");
    test::check (s.addTrack (low, "Dry", err), "a dry track");
    s.tracks[2]->gainDb = -3.0f;
    const int busA = s.addBusTrack ("Bus A", err);
    const int busB = s.addBusTrack ("Bus B", err);
    test::check (busA == 3 && busB == 4 && s.setTrackOutput (0, busA, err) && s.setTrackOutput (1, busB, err), "bus A is fed by latent A, bus B by latent B");
    test::check (s.setTrackSend (2, busA, -6.0f, true, false, err) && s.setTrackSend (2, busB, -6.0f, false, false, err),
                 "the dry track sends to bus A pre-fader (first) and to bus B post-fader (second), so their lines hold different audio");

    s.prepare (false);
    juce::AudioBuffer<float> live (2, 37);
    for (int b = 0; b < 60; ++b)
        s.processBlock (live, (juce::int64) b * 37);

    test::check (s.tracks[2]->sendDelays.size() == 2 && s.tracks[2]->sendDelays[0].delay() == 100 && s.tracks[2]->sendDelays[1].delay() == 100,
                 "both send lines are 100 samples long");
    const juce::AudioBuffer<float> kept (s.tracks[2]->sendDelays[1].samples());
    test::check (kept.getMagnitude (0, 0, kept.getNumSamples()) > 0.01f, "the bus B line holds audio before the removal");

    test::check (s.removeTrackSend (2, 0, err), "the first send (to bus A) is removed: " + err);

    const auto& lines = s.tracks[2]->sendDelays;
    bool same = lines.size() == 1 && lines[0].delay() == 100;
    for (int ch = 0; same && ch < 2; ++ch)
        for (int i = 0; same && i < kept.getNumSamples(); ++i)
            same = lines[0].samples().getSample (ch, i) == kept.getSample (ch, i);
    test::check (same, "the remaining send (to bus B) keeps its own line with its own audio, not the removed send's line");
}

// [84] The transport's state machine (Transport.h): each of the eight (state, event) pairs is in the table exactly once, with the next state and
// the action the table gives; the declick ramp is 128 samples. The table is read back for every pair, so a missing or doubled row fails.
void transportTableChecks()
{
    std::printf ("[84] Transport table: every (state, event) pair gives its next state and action (Stopped and Rolling x Play, Jump, Stop, Halt); the declick ramp is 128 samples\n");
    using namespace olympus::transport;
    struct Row { State from; Event event; State next; Action action; };
    const Row table[] = {
        { State::Stopped, Event::Play,  State::Rolling, Action::Start },
        { State::Stopped, Event::Jump,  State::Rolling, Action::Start },
        { State::Stopped, Event::Stop,  State::Stopped, Action::Idle },
        { State::Stopped, Event::Halt,  State::Stopped, Action::Idle },
        { State::Rolling, Event::Play,  State::Rolling, Action::Continue },
        { State::Rolling, Event::Jump,  State::Rolling, Action::Locate },
        { State::Rolling, Event::Stop,  State::Stopped, Action::FadeOut },
        { State::Rolling, Event::Halt,  State::Stopped, Action::Cut },
    };
    const State states[] = { State::Stopped, State::Rolling };
    const Event events[] = { Event::Play, Event::Jump, Event::Stop, Event::Halt };
    const char* stateNames[] = { "Stopped", "Rolling" };
    const char* eventNames[] = { "Play", "Jump", "Stop", "Halt" };
    int pairs = 0;
    for (const State from : states)
        for (const Event event : events)
        {
            int rows = 0;
            bool agrees = false;
            for (const auto& row : table)
                if (row.from == from && row.event == event)
                {
                    ++rows;
                    const Step got = step (from, event);
                    agrees = got.next == row.next && got.action == row.action;
                }
            ++pairs;
            test::check (rows == 1 && agrees, test::fmt ("%s + %s: one row, and step() gives its next state and action", stateNames[(int) from], eventNames[(int) event]));
        }
    test::check (pairs == 8 && sizeof table / sizeof table[0] == 8, "the table has exactly the eight pairs, no more");
    test::check (kDeclickSamples == 128, "kDeclickSamples is 128 frames");
}

// [85] Engine stats (P2 slice 4): processBlock times each locked block and each node's share of it (a track's chain, instrument, fader and
// sends; the master chain). A Test Gain that spins 3 ms a block makes its track the slowest, at a load of at least 0.25 of a 512-frame block
// (3 ms of 10.7 ms); the nodes are listed slowest first, the master last with no track index; describe() counts the timed blocks.
void engineStatsChecks()
{
    std::printf ("[85] Engine stats: processBlock times each node (Heavy, 3 ms a block, is first at a load of at least 0.25 of 512 frames), the master last, and describe() counts the blocks\n");
    Session s;
    buildEngineSession (s, "engine-stats", 3.0);
    s.resetEngineStats();
    runEngineBlocks (s, 20, 512);
    std::vector<Session::EngineNodeReport> nodes;
    {
        const juce::ScopedLock sl (s.lock);
        nodes = s.engineNodesLocked();
    }
    test::check (nodes.size() == 3 && nodes[0].name == "Heavy" && nodes[0].track == 1 && nodes[0].kind == "track",
                 "the slowest node is Heavy (track 1), listed first, of three nodes (Light, Heavy, Master)");
    test::check (nodes.back().kind == "master" && nodes.back().track == -1 && nodes.back().name == "Master",
                 "the master node is last and has no track index");
    test::check (nodes[0].blocks == 20 && nodes[0].plugins.size() == 1 && nodes[0].plugins[0] == "Test Gain",
                 "Heavy is timed in all 20 blocks and lists its Test Gain");
    test::check (nodes[0].loadAverage >= 0.25,
                 test::fmt ("Heavy's average load is at least 0.25 of a 512-frame block (3 ms of 10.7 ms; got %.3f)", nodes[0].loadAverage));
    test::check (nodes[0].loadAverage >= nodes[1].loadAverage && nodes[0].loadAverage >= nodes.back().loadAverage,
                 "the list is sorted by average load, slowest first");
    {
        const juce::ScopedLock sl (s.lock);
        test::check (s.engineStats.whole.blocks == 20 && s.engineStats.whole.loadSum / 20.0 >= nodes[0].loadAverage,
                     "the block's load is at least the slowest node's share of it (a node's time is inside the block's)");
    }
    const auto d = s.describe();
    test::check ((juce::int64) d["playback_diagnostics"]["blocks_timed"] == 20 && (juce::int64) d["playback_diagnostics"]["missed_blocks"] == 0
                     && (juce::int64) d["playback_diagnostics"]["over_budget_blocks"] == s.engineStats.overBudget,
                 "describe() playback_diagnostics: 20 blocks timed, no missed block, the over-budget count");
}

// [86] The stats belong to their track: resetEngineStats clears them; removing Light leaves Heavy with its own 10 blocks, unchanged, and a track
// added afterwards starts at 0; a muted track is skipped, so its Test Gain (50 ms a block here) does not run and its peak stays under 2 blocks'
// time, where the running plugin would show at least 4.7 (50 ms of 10.7 ms).
void engineStatsOwnershipChecks()
{
    std::printf ("[86] Engine stats: reset clears them; a removed track takes its own stats, a new track starts at 0; a muted track's plugin does not run\n");
    Session s;
    buildEngineSession (s, "engine-own", 3.0);
    runEngineBlocks (s, 10, 512);
    const auto before = engineNode (s, "Heavy");
    test::check (before.blocks == 10 && before.loadAverage > 0.0, "ten blocks before the reset: Heavy has its own stats");
    s.resetEngineStats();
    {
        const juce::ScopedLock sl (s.lock);
        test::check (s.engineStats.whole.blocks == 0 && s.engineStats.overBudget == 0 && engineNode (s, "Heavy").blocks == 0,
                     "resetEngineStats clears the session's and the nodes' stats");
    }
    runEngineBlocks (s, 10, 512);
    const auto heavyTen = engineNode (s, "Heavy");
    juce::String err;
    Editor ed (s);
    test::check (ed.removeTrack (0, err), "Light is removed: " + err);
    const auto heavyAfter = engineNode (s, "Heavy");
    test::check (heavyAfter.track == 0 && heavyAfter.blocks == heavyTen.blocks && heavyAfter.loadAverage == heavyTen.loadAverage
                     && heavyAfter.loadPeak == heavyTen.loadPeak,
                 "after Light is removed, Heavy keeps its own stats unchanged (its index moved to 0)");
    test::check (engineNode (s, "Light").name.isEmpty(), "Light is no longer a node");
    s.addEmptyTrack ("Late");
    runEngineBlocks (s, 3, 512);
    const auto late = engineNode (s, "Late");
    test::check (late.blocks == 3, "a track added afterwards is timed from its own first block (3 blocks, not 13)");

    // a muted track: its plugin does not run
    Session m;
    buildEngineSession (m, "engine-mute", 50.0);
    int heavyIndex = -1;
    for (int i = 0; i < (int) m.tracks.size(); ++i)
        if (m.tracks[(size_t) i]->name == "Heavy") heavyIndex = i;
    Editor muting (m);
    test::check (heavyIndex == 1 && muting.setTrackMute (heavyIndex, true, err), "Heavy is muted: " + err);
    m.resetEngineStats();
    runEngineBlocks (m, 2, 512);
    const auto muted = engineNode (m, "Heavy");
    test::check (muted.blocks == 2 && muted.loadPeak < 2.0,
                 test::fmt ("muted Heavy is skipped: its peak is under 2 blocks' time (its plugin would take 4.7; got %.2f)", muted.loadPeak));
}

// [142] The figures the window's engine report reads without the lock (engineFigures) against the locked ones: 12 blocks with Heavy at 15 ms in
// 10.7 ms (each over budget), the slowest node by name for a track, the master and a tie. A reset asked for (requestEngineStatsReset) reads as
// zero before the next block, for every reader, and that block is the first counted; a locked reset withdraws the request.
void engineFiguresChecks()
{
    std::printf ("[142] Engine figures without the lock: equal to the locked ones after 12 blocks; a reset asked for reads as zero until the next block, which counts as the first; a locked reset withdraws it\n");
    const auto front = [] (Session& s)
    {
        const juce::ScopedLock sl (s.lock);
        return s.engineNodesLocked().front().name;
    };
    Session s;
    test::check (s.engineFigures().slowestNode == "Master" && front (s) == "Master", "no track: the slowest node is the master, in both");
    buildEngineSession (s, "engine-figures", 15.0);
    s.resetEngineStats();
    test::check (s.engineFigures().slowestNode == "Light" && front (s) == "Light", "nothing timed, so every node is equal: the first track, in both");
    runEngineBlocks (s, 12, 512);
    auto f = s.engineFigures();
    {
        const juce::ScopedLock sl (s.lock);
        const auto& whole = s.engineStats.whole;
        test::check (f.blocks == 12 && whole.blocks == 12, "12 blocks through processBlock: 12 counted");
        test::check (f.loadAverage == whole.loadSum / 12.0 && f.loadPeak == whole.loadPeak && f.loadAverage > 1.4 && f.loadPeak >= f.loadAverage,
                     test::fmt ("the average and the peak are the locked ones, at 15 ms in 10.7 ms (got %.3f and %.3f)", f.loadAverage, f.loadPeak));
        test::check (f.overBudget == 12 && s.engineStats.overBudget == 12, "all 12 blocks are over budget");
    }
    test::check (f.slowestNode == "Heavy" && front (s) == "Heavy", "the slowest node is Heavy, the first of engineNodesLocked()");

    s.requestEngineStatsReset();
    f = s.engineFigures();
    test::check (f.blocks == 0 && f.loadAverage == 0.0 && f.loadPeak == 0.0 && f.overBudget == 0, "a reset asked for: the figures read as zero before any block");
    test::check (f.slowestNode == "Light" && front (s) == "Light" && engineNode (s, "Heavy").blocks == 0
                     && (juce::int64) s.describe()["playback_diagnostics"]["blocks_timed"] == 0,
                 "the locked list and describe() read as zero with them");
    runEngineBlocks (s, 5, 512);
    f = s.engineFigures();
    test::check (f.blocks == 5 && f.overBudget == 5 && engineNode (s, "Heavy").blocks == 5 && f.slowestNode == "Heavy",
                 "5 more blocks: 5 counted, for the session and for its nodes");

    s.requestEngineStatsReset();
    s.resetEngineStats();
    test::check (! s.engineStats.resetPending.load() && s.engineStats.whole.blocks == 0, "a locked reset clears at once and withdraws the request");
    runEngineBlocks (s, 3, 512);
    test::check (s.engineFigures().blocks == 3, "3 blocks after it: 3 counted");

    // the master chain is the slowest when its plugin is
    Session m;
    buildEngineSession (m, "engine-figures-master", 0.0);
    juce::String err;
    test::check (m.addMasterPlugin ("Test Gain", -1, err), "a Test Gain on the master: " + err);
    if (auto* gain = m.masterChain.empty() ? nullptr : dynamic_cast<test::GainPlugin*> (m.masterChain[0]->instance.get()))
        gain->busyMs = 5.0;
    runEngineBlocks (m, 4, 512);
    test::check (m.engineFigures().slowestNode == "Master" && front (m) == "Master", "a slow plugin on the master: the slowest node is the master, in both");
}

// [87] measureEngine (the get_engine_stats run): refused with its reason and the fix when there are no tracks, no sample rate, a render or a
// take running, or a zero length or block; a run changes no project state (the XML, the dirty flag, the revision, the undo steps) and times
// exactly the blocks its range needs (0.5 s from 0.5 s at 512 frames is ceil(24000 / 512) = 47 blocks).
void measureEngineChecks()
{
    std::printf ("[87] measureEngine: refused with why and fix (no tracks, no rate, a render, a take, a bad length or block); a run changes no project state and times ceil(24000 / 512) = 47 blocks\n");
    TempoMap::Refusal r;
    Session none;
    test::check (! none.measureEngine (0.0, 1.0, 512, r) && ! r.why.empty() && ! r.fix.empty() && r.why.find ("tracks") != std::string::npos,
                 "no tracks: refused, and the reason and the fix are given");
    Session rateless;
    rateless.addEmptyTrack ("Bare");
    test::check (! rateless.measureEngine (0.0, 1.0, 512, r) && r.why.find ("sample rate") != std::string::npos && ! r.fix.empty(),
                 "no sample rate: refused, and the reason and the fix are given");

    Session s;
    buildEngineSession (s, "engine-measure", 0.0);
    s.renderBusy.store (true);
    test::check (! s.measureEngine (0.0, 1.0, 512, r) && r.why.find ("render") != std::string::npos && ! r.fix.empty(),
                 "a render running: refused, and the fix says to wait or cancel it");
    s.renderBusy.store (false);
    s.recording.store (true);
    test::check (! s.measureEngine (0.0, 1.0, 512, r) && r.why.find ("recording") != std::string::npos && r.fix.find ("Stop") != std::string::npos,
                 "a take recording: refused, and the fix says to stop it");
    s.recording.store (false);
    test::check (! s.measureEngine (0.0, 0.0, 512, r) && ! r.why.empty() && ! r.fix.empty(), "a zero length is refused with the reason and the fix");
    test::check (! s.measureEngine (0.0, 1.0, 0, r) && ! r.why.empty() && ! r.fix.empty(), "a zero block is refused with the reason and the fix");

    juce::String err;
    Editor ed (s);
    test::check (ed.setTrackGain (0, -3.0f, err), "a fader step before the run: " + err);
    const auto xmlBefore = s.toXml (tempFolder())->toString();
    const auto revisionBefore = s.revision.load();
    const bool dirtyBefore = s.dirty;
    test::check (s.measureEngine (0.5, 0.5, 512, r), "a measure of half a second from 0.5 s runs: " + r.why);
    test::check (s.toXml (tempFolder())->toString() == xmlBefore, "the run leaves the project XML as it was");
    test::check (s.revision.load() == revisionBefore && s.dirty == dirtyBefore, "the run leaves the revision and the dirty flag as they were");
    {
        const juce::ScopedLock sl (s.lock);
        test::check (s.engineStats.whole.blocks == 47, "the run times ceil(24000 / 512) = 47 blocks, and nothing else");
    }
    test::check (ed.canUndo() && ed.undo() && std::abs (s.tracks[0]->gainDb) < 0.01f,
                 "the undo step is still the fader's: the run pushed none, and undo takes the fader back to 0 dB");
}

// [88] MCP get_engine_stats: bad arguments are refused with why and fix and measure nothing; the result holds measured, nodes (slowest first,
// with the track index, the plugins), slowest and advice; a block of 8 ms in 10.7 ms (a peak of 70 % or more) names set_track frozen for the
// heavy track, and freezing it halves its load at least; the window's report is read as "window": none set, missing, corrupt, and a fresh
// one with its project open here or not.
void mcpEngineStatsChecks()
{
    std::printf ("[88] MCP get_engine_stats: refusals with why and fix change nothing; nodes slowest first; a peak of 70 %% names set_track frozen for Heavy; freezing halves its load; the window's report is read\n");
    Session s;
    buildEngineSession (s, "mcp-engine", 8.0);
    McpServer server (s);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
    const auto revision = s.revision.load();
    const bool dirtyBefore = s.dirty;
    const char* bad[] = { "{\"seconds\":0}", "{\"seconds\":61}", "{\"seconds\":\"ten\"}", "{\"from_seconds\":-1}", "{\"block_frames\":15}",
                          "{\"block_frames\":8193}", "{\"block_frames\":512.5}" };
    for (const char* args : bad)
    {
        const auto r = call ("get_engine_stats", args);
        const auto why = r["structuredContent"]["why"].toString();
        const auto fix = r["structuredContent"]["fix"].toString();
        test::check (failed (r) && why.isNotEmpty() && fix.isNotEmpty(), test::fmt ("get_engine_stats %s is refused with why and fix", args));
    }
    test::check (s.revision.load() == revision && s.dirty == dirtyBefore, "the refused calls measure nothing and change nothing");

    const auto ok = call ("get_engine_stats", "{\"seconds\":0.2,\"block_frames\":512}");
    test::check (! failed (ok), "a measure of 0.2 s at 512 frames runs: " + toolText (ok));
    const auto out = toolJson (ok);
    const auto measured = out["measured"];
    test::check ((juce::int64) measured["blocks"] == 19 && (int) measured["block_frames"] == 512 && (double) measured["sample_rate"] == 48000.0,
                 "measured: ceil(9600 / 512) = 19 blocks at 512 frames and 48000 Hz");
    test::check ((double) measured["load_percent_peak"] >= 70.0, "measured: the peak block took at least 70 % of its time (8 ms of 10.7 ms)");
    const auto nodes = out["nodes"];
    test::check (nodes.size() == 3 && nodes[0]["name"].toString() == "Heavy" && (int) nodes[0]["track"] == 1 && nodes[0]["kind"].toString() == "track"
                     && nodes[2]["kind"].toString() == "master" && ! nodes[2].hasProperty ("track"),
                 "nodes: Heavy first with its track index, the master last with no track index");
    test::check (nodes[0]["plugins"][0].toString() == "Test Gain" && ! (bool) nodes[0]["frozen"] && (double) nodes[0]["load_percent_peak"] >= 70.0,
                 "Heavy lists its Test Gain, is not frozen, and its peak is at least 70 %");
    test::check (out["slowest"]["name"].toString() == "Heavy", "slowest is the first node: Heavy");
    bool namesFreeze = false, namesWindow = false;
    for (int i = 0; i < out["advice"].size(); ++i)
    {
        namesFreeze = namesFreeze || out["advice"][i].toString().contains ("set_track {\"track\": 1, \"frozen\": true}");
        namesWindow = namesWindow || out["advice"][i].toString().contains ("window");
    }
    test::check (namesFreeze, "advice names set_track frozen for the heavy track (track 1)");
    test::check (namesWindow, "advice says there is no window report yet, since none is set");
    test::check (out["window"]["note"].toString().isNotEmpty() && ! failed (ok), "window: a note when no report path is set");

    // freezing the heavy track: its plugin no longer runs, so its load falls to under half what it was
    const auto before = (double) nodes[0]["load_percent_average"];
    const auto fr = call ("set_track", "{\"track\":1,\"frozen\":true}");
    test::check (! failed (fr), "set_track frozen: true freezes Heavy: " + toolText (fr));
    const auto after = toolJson (call ("get_engine_stats", "{\"seconds\":0.2,\"block_frames\":512}"));
    double afterHeavy = -1.0;
    for (int i = 0; i < after["nodes"].size(); ++i)
        if (after["nodes"][i]["name"].toString() == "Heavy") afterHeavy = (double) after["nodes"][i]["load_percent_average"];
    test::check (afterHeavy >= 0.0 && afterHeavy * 2.0 < before,
                 test::fmt ("frozen Heavy's average load is under half its unfrozen one (%.2f%% against %.2f%%)", afterHeavy, before));

    // the window's report
    const auto dir = tempFolder().getChildFile ("engine-mcp");
    dir.deleteRecursively();
    dir.createDirectory();
    McpServer missing (s);
    missing.setWindowReport (dir.getChildFile ("engine.json"));
    const auto none = toolJson (toolCall (missing, "get_engine_stats", "{\"seconds\":0.05}"));
    test::check (! (bool) toolCall (missing, "get_engine_stats", "{\"seconds\":0.05}")["isError"]
                     && none["window"]["note"].toString().contains ("no engine report yet"),
                 "a missing window report is a note, not an error");
    dir.getChildFile ("engine.json").replaceWithText ("{\"written_at\": ");
    const auto corrupt = toolCall (missing, "get_engine_stats", "{\"seconds\":0.05}");
    test::check (! (bool) corrupt["isError"] && toolJson (corrupt)["window"]["note"].toString().contains ("unreadable"),
                 "a corrupt window report is a note, not an error");
    gui::EngineReport fresh;
    fresh.writtenAt = juce::Time::currentTimeMillis() - 5000;
    fresh.project = dir.getChildFile ("Song.olympus").getFullPathName();
    fresh.loadPercentAverage = 20.0;
    fresh.loadPercentPeak = 45.0;
    fresh.slowestNode = "Heavy";
    test::check (gui::writeEngineReport (dir.getChildFile ("engine.json"), fresh), "a fresh window report is written");
    {
        const juce::ScopedLock sl (s.lock);
        s.projectFile = dir.getChildFile ("Other.olympus");
    }
    const auto other = toolJson (toolCall (missing, "get_engine_stats", "{\"seconds\":0.05}"));
    bool anotherProject = false, trustsOther = false, numbersOther = false;
    for (int i = 0; i < other["advice"].size(); ++i)
    {
        const auto line = other["advice"][i].toString();
        anotherProject = anotherProject || line.contains ("for another project");
        trustsOther = trustsOther || line.contains ("trust");
        numbersOther = numbersOther || line.contains ("ring fill");
    }
    test::check (anotherProject && ! trustsOther && ! numbersOther,
                 "another project's report is said to be another project's, with no comparison: no trust, no figures in the advice");
    test::check ((double) other["window"]["age_seconds"] >= 4.9 && ! (bool) other["window"]["project_is_open_here"]
                     && (double) other["window"]["load_percent_peak"] == 45.0 && other["window"]["slowest_node"].toString() == "Heavy",
                 "the window's report is read with its age, and it is not this project (project_is_open_here false)");
    {
        const juce::ScopedLock sl (s.lock);
        s.projectFile = dir.getChildFile ("Song.olympus");
    }
    const auto same = toolJson (toolCall (missing, "get_engine_stats", "{\"seconds\":0.05}"));
    test::check ((bool) same["window"]["project_is_open_here"], "the report's project is the one open here: project_is_open_here true");
    bool trustsSame = false;
    for (int i = 0; i < same["advice"].size(); ++i)
        trustsSame = trustsSame || same["advice"][i].toString().contains ("trust them");
    test::check (trustsSame, "the same project's report is compared: its advice says to trust the device's counts");
    dir.deleteRecursively();
}

// [89] The window's engine report (engine.json): the file round-trips every field; a second write replaces the first and leaves no temporary
// file; a missing file, a corrupt one and one without a time are notes, not errors; the writers' fill is taken minus written over the FIFO,
// never below 0; a take's dropped count is the frames its takes lost, and after the stop no FIFO is left.
void engineReportChecks()
{
    std::printf ("[89] Engine report: engine.json round-trips, is replaced whole, and a missing or corrupt file is a note; the writers' fill and the dropped count\n");
    const auto dir = tempFolder().getChildFile ("engine-report");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto file = dir.getChildFile ("engine.json");
    gui::EngineReport r;
    r.writtenAt = 1700000000123;
    r.project = dir.getChildFile ("Song.olympus").getFullPathName();
    r.blocksTimed = 480;
    r.loadPercentAverage = 12.5;
    r.loadPercentPeak = 88.25;
    r.overBudgetBlocks = 3;
    r.missedBlocks = 2;
    r.overruns = 4;
    r.droppedSamples = 1024;
    r.ringFillPercent = 37.5;
    r.slowestNode = "Heavy";
    test::check (gui::writeEngineReport (file, r), "the report is written");
    gui::EngineReport back;
    juce::String note;
    test::check (gui::readEngineReport (file, back, note) && back.writtenAt == r.writtenAt && back.project == r.project && back.blocksTimed == 480
                     && back.loadPercentAverage == 12.5 && back.loadPercentPeak == 88.25 && back.overBudgetBlocks == 3 && back.missedBlocks == 2
                     && back.overruns == 4 && back.droppedSamples == 1024 && back.ringFillPercent == 37.5 && back.slowestNode == "Heavy",
                 "the round trip keeps every field");
    r.blocksTimed = 500;
    test::check (gui::writeEngineReport (file, r) && gui::readEngineReport (file, back, note) && back.blocksTimed == 500
                     && ! dir.getChildFile ("engine.tmp").existsAsFile(),
                 "a second write replaces the first whole and leaves no temporary file");
    test::check (! gui::readEngineReport (dir.getChildFile ("none.json"), back, note) && note.contains ("no engine report yet"),
                 "a missing file is a note: no engine report yet");
    file.replaceWithText ("{\"written_at\": ");
    test::check (! gui::readEngineReport (file, back, note) && note.contains ("unreadable"), "a corrupt file is a note: unreadable");
    file.replaceWithText ("{\"blocks_timed\": 3}");
    test::check (! gui::readEngineReport (file, back, note) && note.contains ("unreadable"), "a file with no time it was written is unreadable");
    file.replaceWithText ("{\"written_at\": \"soon\"}");
    test::check (! gui::readEngineReport (file, back, note), "a time that is not a number is unreadable");

    test::check (Recorder::fillPercent (65536, 0, 65536) == 100.0 && Recorder::fillPercent (1000, 1000, 65536) == 0.0
                     && Recorder::fillPercent (100, 200, 65536) == 0.0 && Recorder::fillPercent (32768, 0, 65536) == 50.0
                     && Recorder::fillPercent (5, 0, 0) == 0.0,
                 "the FIFO fill is taken minus written over the capacity: full is 100, drained is 0, never below 0");

    const auto takeDir = dir.getChildFile ("take");
    takeDir.createDirectory();
    Recorder rec;
    rec.prepare (48000.0, 512);
    Session s;
    s.addEmptyTrack ("Vox");
    juce::String err;
    test::check (s.setTrackArm (0, true, err) && s.setTrackInput (0, 0, 1, err), "a track armed on inputs 1 and 2: " + err);
    test::check (rec.ringFillPercent() == 0.0, "no take runs: the fill is 0");
    test::check (beginRecording (rec, s, takeDir, 48000.0, err), "the take starts: " + err);
    const int frames = 48000;
    const std::vector<std::vector<float>> in (2, std::vector<float> ((size_t) frames, 0.25f));
    feedRecorder (rec, in, frames);
    const double fill = rec.ringFillPercent();
    test::check (fill >= 0.0 && fill <= 100.0, test::fmt ("during a take the fill is a percent of the FIFO (got %.2f)", fill));
    const auto done = rec.stop();
    juce::int64 lost = 0;
    for (const auto& f : done)
        lost += f.lost;
    test::check (done.size() == 1 && done[0].frames + done[0].lost == frames, "the take holds every frame it was given: written or lost");
    test::check (rec.samplesDropped() == lost, "the dropped count is the frames the takes lost");
    test::check (rec.ringFillPercent() == 0.0, "after the stop no FIFO is left, so the fill is 0");
    dir.deleteRecursively();
}

// [90] The engine stats describe the project open now: new_project and open_project reset them (and the missed count), so describe() never
// shows the counts of the project before.
void engineResetChecks()
{
    std::printf ("[90] Engine stats reset on new_project and open_project: describe() shows no count from the project before\n");
    const auto dir = tempFolder().getChildFile ("engine-reset");
    dir.deleteRecursively();
    dir.createDirectory();
    Session s;
    buildEngineSession (s, "engine-reset", 0.0);
    McpServer server (s);
    const auto call = [&server] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
    const auto blocksTimed = [&s] { return (juce::int64) s.describe()["playback_diagnostics"]["blocks_timed"]; };
    const auto missedAndOver = [&s]
    {
        const auto d = s.describe()["playback_diagnostics"];
        return (juce::int64) d["missed_blocks"] + (juce::int64) d["over_budget_blocks"];
    };
    runEngineBlocks (s, 5, 512);
    test::check (blocksTimed() == 5, "five blocks timed in the project");
    const auto path = dir.getChildFile ("Reset.olympus").getFullPathName().replace ("\\", "\\\\");
    test::check (! failed (call ("save_project", "{\"path\":\"" + path + "\"}")), "the project is saved");
    runEngineBlocks (s, 3, 512);
    test::check (blocksTimed() == 8, "three more blocks are timed after the save");
    test::check (! failed (call ("open_project", "{\"path\":\"" + path + "\"}")), "the project is opened again");
    test::check (blocksTimed() == 0 && missedAndOver() == 0, "open_project resets the counts: none of the 8 blocks is left");
    runEngineBlocks (s, 2, 512);
    test::check (blocksTimed() == 2, "the counts after the open are the new project's own blocks");
    test::check (! failed (call ("new_project", "{\"name\":\"Fresh\"}")) && blocksTimed() == 0 && missedAndOver() == 0,
                 "new_project resets the counts");
    dir.deleteRecursively();
}

// [91] Parallel tracks (P2 slice 5): the scheduler's output is the serial loop's bytes. A project of eight tracks with buses, pre- and post-fader
// sends, a sidechain, latent plugins and a plugin that shares state (serial-only) is run in blocks of 37, 512 and 1000 frames, serially and with
// the workers, and the outputs compare bit for bit; the same with the setting switched on and off between blocks, and renderStems' mix.wav.
// The workers really run on more than one thread (the thread probe), a serial-only plugin runs on the caller, and the pool's construction
// and destruction cycles hold. The setting round-trips through settings.xml and get_engine_stats takes and restores it.
void parallelTrackChecks()
{
    std::printf ("[91] Parallel tracks: serial and parallel processBlock and renderStems give the same bytes (many tracks, buses, sends, sidechain, latency, a serial-only plugin); the workers run on more than one thread; the serial-only plugin on the caller; the workers that do not start are dropped; the pool's cycles; the setting and the tool's argument\n");

    // identical bytes: serial against parallel, at three block sizes, and parallel against parallel
    const int sizes[] = { 37, 512, 1000 };
    for (int frames : sizes)
    {
        Session serial;
        buildSchedulerSession (serial, "par-serial-" + juce::String (frames));
        serial.setParallelTracks (false);
        const auto ref = runScheduler (serial, frames, 48000 / frames);
        Session par;
        buildSchedulerSession (par, "par-par-" + juce::String (frames));
        par.setParallelTracks (true);
        test::check (par.trackWorkers() > 0, "the parallel session has workers at " + juce::String (frames) + " frames");
        const auto got = runScheduler (par, frames, 48000 / frames);
        float va = 0.0f, vb = 0.0f;
        const auto where = firstDifference (ref, got, va, vb);
        test::check (! ref.empty() && sameBits (ref, got), test::fmt ("parallel processBlock equals serial bit for bit at %d-frame blocks (first difference at sample %d: serial %.9g, parallel %.9g)",
                                                                       frames, (int) where, (double) va, (double) vb));
        const auto again = runScheduler (par, frames, 48000 / frames);
        test::check (sameBits (got, again), test::fmt ("repeated parallel runs are identical at %d-frame blocks", frames));
    }

    // the setting switched on and off between blocks, in the middle of the playback
    {
        Session serial;
        buildSchedulerSession (serial, "par-switch-ref");
        serial.setParallelTracks (false);
        const auto ref = runScheduler (serial, 512, 60);
        Session sw;
        buildSchedulerSession (sw, "par-switch");
        sw.setParallelTracks (false);
        const auto got = runScheduler (sw, 512, 60, 7);
        test::check (sameBits (ref, got), "switching the setting on and off every 7 blocks does not change a sample");
    }

    // renderStems: the stems and mix.wav bytes, serial against parallel (renderStems stays serial: the check pins that the setting leaves it alone)
    {
        Session serial, par;
        buildSchedulerSession (serial, "par-render-a");
        buildSchedulerSession (par, "par-render-b");
        par.setParallelTracks (true);
        RenderOptions oa, ob;
        oa.folder = tempFolder().getChildFile ("par-render-serial");
        ob.folder = tempFolder().getChildFile ("par-render-parallel");
        RenderResult ra, rb;
        juce::String err;
        test::check (serial.renderStems (oa, ra, err) && par.renderStems (ob, rb, err), "both renders run: " + err);
        const auto mixA = fileBytes (oa.folder.getChildFile ("mix.wav"));
        const auto mixB = fileBytes (ob.folder.getChildFile ("mix.wav"));
        test::check (mixA.getSize() > 0 && mixA.getSize() == mixB.getSize() && std::memcmp (mixA.getData(), mixB.getData(), mixA.getSize()) == 0,
                     "mix.wav is the same bytes with the setting on");
        test::check (ra.stems.size() == rb.stems.size() && ! ra.stems.empty(), test::fmt ("the same stems (%d and %d)", (int) ra.stems.size(), (int) rb.stems.size()));
        bool stemsSame = true;
        for (size_t i = 0; i < ra.stems.size(); ++i)
        {
            const auto a = fileBytes (oa.folder.getChildFile (ra.stems[i].file));
            const auto b = fileBytes (ob.folder.getChildFile (rb.stems[i].file));
            stemsSame = stemsSame && a.getSize() == b.getSize() && a.getSize() > 0 && std::memcmp (a.getData(), b.getData(), a.getSize()) == 0;
        }
        test::check (stemsSame, "every stem is the same bytes with the setting on");
    }

    // the workers really run on more than one thread; the caller takes its share too
    {
        Session s;
        buildSchedulerSession (s, "par-threads");
        s.setParallelTracks (true);
        test::check (s.trackWorkers() > 0, "the probe session has workers");
        test::probeClear();
        juce::AudioBuffer<float> out (2, 512);
        for (int b = 0; b < 200; ++b)
            s.processBlock (out, (juce::int64) b * 512);
        const int threads = test::probeDistinctThreads();
        test::check (threads >= 2, test::fmt ("the thread probes ran on %d threads (expected at least 2: the caller and a worker)", threads));
    }

    // a plugin that shares state runs on the caller thread only
    {
        Session s;
        s.catalog.addInternal (test::ThreadProbePlugin::description ("Hestia Probe"), [] (double, int) { return std::make_unique<test::ThreadProbePlugin> ("Hestia Probe"); });
        juce::String err;
        test::check (s.addTrack (schedulerWav ("par-serial-only.wav", 300.0, 0.3f), "Hestia", err) && s.addPlugin (0, "hestia probe", -1, err), "a serial-only track: " + err);
        test::check (s.addTrack (schedulerWav ("par-serial-only-b.wav", 400.0, 0.3f), "Other", err), "a second track: " + err);
        s.setParallelTracks (true);
        s.prepare (false);
        test::probeClear();
        juce::AudioBuffer<float> out (2, 512);
        for (int b = 0; b < 50; ++b)
            s.processBlock (out, (juce::int64) b * 512);
        const auto caller = test::probeIdOf (std::this_thread::get_id());
        test::check (test::probeBlocks.load() == 50 && test::probeDistinctThreads() == 1 && test::probeThreadIds[0].load() == caller,
                     "a plugin that shares state ran its 50 blocks on the caller's thread only");
    }

    // a worker that does not start is dropped: with every start failing the pool is empty and the caller runs every node (the bytes are the
    // serial ones); with only the real-time start failing, the workers start as plain threads and run
    {
        Session serial;
        buildSchedulerSession (serial, "par-fail-ref");
        serial.setParallelTracks (false);
        const auto ref = runScheduler (serial, 512, 200);

        Session none;
        buildSchedulerSession (none, "par-fail-none");
        Session::workerStartFault.store (2, std::memory_order_relaxed);
        none.setParallelTracks (true);
        const int noneWorkers = none.trackWorkers();
        const auto gotNone = runScheduler (none, 512, 200);
        Session::workerStartFault.store (0, std::memory_order_relaxed);
        test::check (noneWorkers == 0 && none.trackWorkers() == 0 && ! ref.empty() && sameBits (ref, gotNone),
                     test::fmt ("with every worker start failing the pool is empty (%d workers) and the bytes equal serial", noneWorkers));

        Session plain;
        buildSchedulerSession (plain, "par-fail-rt");
        Session::workerStartFault.store (1, std::memory_order_relaxed);
        plain.setParallelTracks (true);
        const int plainWorkers = plain.trackWorkers();
        test::probeClear();
        const auto gotPlain = runScheduler (plain, 512, 200);
        const int threads = test::probeDistinctThreads();
        Session::workerStartFault.store (0, std::memory_order_relaxed);
        test::check (plainWorkers > 0 && ! ref.empty() && sameBits (ref, gotPlain),
                     test::fmt ("with only the real-time start failing the workers start as threads (%d) and the bytes equal serial", plainWorkers));
        test::check (threads >= 2, test::fmt ("the workers started without real-time priority still run (the probes ran on %d threads)", threads));
    }

    // the pool's construction and destruction cycles, and sessions destroyed with a pool
    {
        Session s;
        bool cyclesOk = true;
        for (int i = 0; i < 40; ++i)
        {
            s.setParallelTracks (true);
            cyclesOk = cyclesOk && s.trackWorkers() > 0 && s.parallelTracks();
            s.setParallelTracks (false);
            cyclesOk = cyclesOk && s.trackWorkers() == 0 && ! s.parallelTracks();
        }
        test::check (cyclesOk, "40 construct and destroy cycles of the pool: workers up with the setting on, none with it off");
        for (int i = 0; i < 10; ++i)
        {
            Session t;
            buildSchedulerSession (t, "par-cycle-" + juce::String (i));
            t.setParallelTracks (true);
            juce::AudioBuffer<float> out (2, 512);
            t.processBlock (out, 0);
        }
        test::check (true, "ten sessions with a pool are built, run and destroyed");
    }

    // the setting round-trips through settings.xml (the window and the server read it from there)
    {
        const auto file = tempFolder().getChildFile ("parallel-settings.xml");
        file.deleteFile();
        Settings on;
        on.parallelTracks = true;
        on.save (file);
        test::check (Settings::load (file).parallelTracks, "parallelTracks on is saved and loaded");
        Settings off;
        off.save (file);
        test::check (! Settings::load (file).parallelTracks, "parallelTracks off is saved and loaded");
        const auto missing = tempFolder().getChildFile ("parallel-settings-none.xml");
        missing.deleteFile();
        test::check (! Settings::load (missing).parallelTracks, "a settings file without the attribute is off");
    }

    // get_engine_stats: the argument switches the setting for that measure only; a bad value is refused with why and fix
    {
        Session s;
        buildSchedulerSession (s, "par-tool");
        McpServer server (s);
        const auto revision = s.revision.load();
        const auto bad = toolCall (server, "get_engine_stats", "{\"parallel\":1}");
        test::check ((bool) bad["isError"] && bad["structuredContent"]["why"].toString().isNotEmpty() && bad["structuredContent"]["fix"].toString().isNotEmpty(),
                     "get_engine_stats with a non-boolean parallel is refused with why and fix");
        test::check (s.revision.load() == revision && ! s.parallelTracks(), "the refusal changes nothing");
        const auto on = toolCall (server, "get_engine_stats", "{\"seconds\":0.1,\"parallel\":true}");
        test::check (! (bool) on["isError"], "a measure with parallel true runs: " + toolText (on));
        const auto m = toolJson (on)["measured"];
        test::check (m["parallel"].isBool() && (bool) m["parallel"] && (int) m["workers"] > 0, "measured reports parallel true and the workers used");
        test::check (! s.parallelTracks() && s.trackWorkers() == 0, "the setting is put back after the measure");
        const auto plain = toolCall (server, "get_engine_stats", "{\"seconds\":0.1}");
        test::check (! (bool) plain["isError"] && ! (bool) toolJson (plain)["measured"]["parallel"], "without the argument the setting (off) is used and reported");
        const auto info = s.describe();
        test::check (! (bool) info["playback_diagnostics"]["parallel_tracks"], "describe() says parallel tracks are off");
    }
}
