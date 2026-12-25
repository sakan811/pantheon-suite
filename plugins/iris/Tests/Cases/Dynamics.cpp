// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Dynamic bands: the gain computer, the check that names a band that never moves, and listening to the sidechain.

#include "Support.h"

void testDynamics()
{
    std::printf("\n[5] Dynamic bands\n");
    DynamicsParams d;
    d.thresholdDb = -30.0;
    d.ratio = 4.0;
    d.rangeDb = -12.0;
    check (std::fabs (dynamicOffsetDb (d, -50.0)) < 1.0e-9 && std::fabs (dynamicOffsetDb (d, -26.0) + 3.0) < 1.0e-9 && std::fabs (dynamicOffsetDb (d, -5.0) + 12.0) < 1.0e-9,
           fmt ("gain computer: 0 dB well below, %.2f dB at 4 dB over (4:1), %.1f dB at the range", dynamicOffsetDb (d, -26.0), dynamicOffsetDb (d, -5.0)));
    d.mode = DynMode::below;
    d.rangeDb = 6.0;
    check (std::fabs (dynamicOffsetDb (d, -10.0)) < 1.0e-9 && std::fabs (dynamicOffsetDb (d, -80.0) - 6.0) < 1.0e-9, "gain computer, Below: engages as the level falls under the threshold");

    EngineParams p;
    setBand (p, 0, BandType::bell, 1000.0, 0.0, 1.0);
    p.bands[0].dynamic = true;
    p.bands[0].dyn = d = { DynMode::above, -30.0, 4.0, -12.0, 2.0, 80.0 };

    const double quiet = gainAt (p, 1000.0, std::pow (10.0, -40.0 / 20.0));
    const double mid = gainAt (p, 1000.0, std::pow (10.0, -26.0 / 20.0));
    const double loud = gainAt (p, 1000.0, std::pow (10.0, -10.0 / 20.0));
    check (std::fabs (quiet) < 0.05, fmt ("Above: a signal under the threshold passes at %+.3f dB", quiet));
    check (std::fabs (mid + 3.0) < 0.3, fmt ("Above: 4 dB over the threshold at 4:1 is %+.2f dB (want -3.00)", mid));
    check (std::fabs (loud + 12.0) < 0.3, fmt ("Above: far over the threshold stops at the range, %+.2f dB (want -12.00)", loud));

    check (std::fabs (gainAt (p, 100.0, 0.3)) < 0.05, "a loud signal far from the band does not move it");

    p.bands[0].dyn = { DynMode::below, -30.0, 4.0, 6.0, 2.0, 80.0 };
    const double below = gainAt (p, 1000.0, std::pow (10.0, -60.0 / 20.0)), above = gainAt (p, 1000.0, std::pow (10.0, -10.0 / 20.0));
    check (std::fabs (below - 6.0) < 0.3 && std::fabs (above) < 0.05, fmt ("Below: quiet material gets %+.2f dB, loud material %+.3f dB", below, above));

    // Attack and release: gain follows the level with the times that were asked for.
    p.bands[0].dyn = { DynMode::above, -30.0, 20.0, -12.0, 100.0, 400.0 };
    const int n = oneSecond * 3;
    auto in = sine (1000.0, 0.001, n); // a bed far under the threshold
    const auto loudTone = sine (1000.0, std::pow (10.0, -10.0 / 20.0), n);
    for (int i = oneSecond / 2; i < oneSecond * 3 / 2 + oneSecond / 2; ++i) // loud from 0.5 s to 2.0 s
        in[(size_t) i] = loudTone[(size_t) i];
    const auto out = runSame (p, in);
    const auto windowGain = [&] (double t) { const int a = (int) (t * fs); return toDb (amplitudeAt (out.l, 1000.0, a, 960) / amplitudeAt (in, 1000.0, a, 960)); };
    const double early = windowGain (0.51), later = windowGain (0.95), settled = windowGain (1.9);
    const double wantEarly = -12.0 * (1.0 - std::exp (-0.015 / 0.1)); // the window is centred 15 ms after the start
    check (std::fabs (early - wantEarly) < 0.6 && later < -10.0 && settled < -11.5,
           fmt ("attack 100 ms: %+.1f dB after 15 ms (an exponential gives %+.1f), %+.1f dB at 450 ms, %+.1f dB at 1.4 s", early, wantEarly, later, settled));
    const double afterEarly = windowGain (2.03), afterLate = windowGain (2.9); // the signal stops at 2.0 s
    const double wantLate = -12.0 * std::exp (-0.9 / 0.4);
    check (afterEarly < -6.0 && std::fabs (afterLate - wantLate) < 0.7,
           fmt ("release 400 ms: still %+.1f dB 30 ms after the signal stops, %+.2f dB 900 ms later (an exponential gives %+.2f)", afterEarly, afterLate, wantLate));

    // AUTO: the times come from the band's frequency and from how long the signal stayed.
    {
        const auto fast = AutoTimes::forFrequency (4000.0), middle = AutoTimes::forFrequency (200.0), slow = AutoTimes::forFrequency (40.0);
        check (fast.attackMs < middle.attackMs && middle.attackMs < slow.attackMs && fast.releaseMs < middle.releaseMs && middle.releaseMs < slow.releaseMs,
               fmt ("auto times: %.0f / %.0f ms at 4 kHz, %.0f / %.0f ms at 200 Hz, %.0f / %.0f ms at 40 Hz", fast.attackMs, fast.releaseMs, middle.attackMs, middle.releaseMs, slow.attackMs, slow.releaseMs));

        p.bands[0].dyn = { DynMode::above, -30.0, 20.0, -12.0, 100.0, 400.0 };
        p.bands[0].dyn.autoTimes = true;
        const auto gainAfter = [&] (double loudSeconds, double after, double* engaged)
        {
            auto x = sine (1000.0, 0.001, n);
            const int from = oneSecond / 2, to = from + (int) (loudSeconds * fs);
            for (int i = from; i < to; ++i)
                x[(size_t) i] = loudTone[(size_t) i];
            const auto y = runSame (p, x);
            const auto g = [&] (int a) { return toDb (amplitudeAt (y.l, 1000.0, a, 480) / amplitudeAt (x, 1000.0, a, 480)); };
            if (engaged != nullptr)
                *engaged = g (to - 480);
            return g (to + (int) (after * fs));
        };
        double hitEngaged = 0.0, heldEngaged = 0.0;
        const double afterHit = gainAfter (0.03, 0.2, &hitEngaged), afterHeld = gainAfter (1.5, 0.2, &heldEngaged);
        check (hitEngaged < -9.0 && afterHit > -1.5,
               fmt ("auto, a 30 ms hit: %+.1f dB by its end (the knobs' 100 ms attack is not used), back at %+.2f dB 200 ms later", hitEngaged, afterHit));
        check (heldEngaged < -11.5 && afterHeld < -5.0,
               fmt ("auto, held for 1.5 s: %+.1f dB, and still %+.1f dB 200 ms after it stops (the release is longer after a long passage)", heldEngaged, afterHeld));
        p.bands[0].dyn.autoTimes = false;
    }

    // The editor draws the live gain from these.
    Engine e;
    e.prepare (fs, 512);
    run (e, p, loudTone, loudTone);
    check (e.dynamicDb[0].load() < -5.0 && e.detectedDb[0].load() > -20.0,
           fmt ("the engine reports the dynamic gain (%.1f dB) and the level it hears (%.1f dB)", e.dynamicDb[0].load(), e.detectedDb[0].load()));
}

void testDynamicsUsage()
{
    std::printf ("\n[11] Dynamics usage: a dynamic band that never moves, or never lets go, is named\n");
    const DynamicsParams d; // threshold -24, ratio 4, range -6
    const auto run = [&] (auto levelAt)
    {
        DynamicsUsage u;
        for (int i = 0; i < 30 * 10; ++i) // ten seconds of the editor's 30 Hz timer
        {
            const double level = levelAt (i);
            u.push (level, dynamicOffsetDb (d, level), d.rangeDb, 1.0 / 30.0);
        }
        return u.summary();
    };
    const auto quiet = run ([] (int) { return -40.0; });
    const auto loud = run ([] (int) { return 0.0; });
    const auto bursts = run ([] (int i) { return i % 30 < 5 ? -10.0 : -40.0; });
    const auto silent = run ([] (int) { return -120.0; });
    check (quiet.verdict == DynamicsUsage::Verdict::idle && std::fabs (quiet.maxLevelDb + 40.0) < 1.0e-9,
           fmt ("16 dB under the threshold all the time: idle, loudest %.1f dB", quiet.maxLevelDb));
    check (loud.verdict == DynamicsUsage::Verdict::pinned, "24 dB over the threshold all the time: pinned at its range");
    check (bursts.verdict == DynamicsUsage::Verdict::working, "bursts over the threshold between quiet passages: working");
    check (silent.verdict == DynamicsUsage::Verdict::measuring, "digital silence (a stopped transport) gives no verdict");
}

namespace
{
// Runs an engine over a signal with another track on the sidechain (the same in both of its channels unless `scR` is given).
Stereo runWithSidechain (const EngineParams& p, const std::vector<float>& in, const std::vector<float>& scL, const std::vector<float>* scR = nullptr,
                         int block = 512)
{
    Engine e;
    e.prepare (fs, block, p.phase);
    Stereo out { in, in };
    const int total = (int) in.size();
    juce::AudioBuffer<float> buffer (2, block), side (2, block);
    for (int start = 0; start < total; start += block)
    {
        const int n = std::min (block, total - start);
        buffer.setSize (2, n, false, false, true);
        side.setSize (2, n, false, false, true);
        for (int i = 0; i < n; ++i)
        {
            buffer.setSample (0, i, in[(size_t) (start + i)]);
            buffer.setSample (1, i, in[(size_t) (start + i)]);
            side.setSample (0, i, scL[(size_t) (start + i)]);
            side.setSample (1, i, (scR != nullptr ? *scR : scL)[(size_t) (start + i)]);
        }
        e.process (buffer, p, &side);
        for (int i = 0; i < n; ++i)
        {
            out.l[(size_t) (start + i)] = buffer.getSample (0, i);
            out.r[(size_t) (start + i)] = buffer.getSample (1, i);
        }
    }
    return out;
}
} // namespace

void testSidechain()
{
    std::printf ("\n[16] Dynamic bands listening to the sidechain\n");
    const int n = oneSecond + 12000;
    const auto db = [] (double x) { return std::pow (10.0, x / 20.0); };
    const auto gainOf = [&] (const Stereo& out, const std::vector<float>& in, int latency = 0)
    {
        return toDb (amplitudeAt (out.l, 1000.0, 12000 + latency, oneSecond - latency) / amplitudeAt (in, 1000.0, 12000, oneSecond - latency));
    };

    EngineParams p;
    setBand (p, 0, BandType::bell, 1000.0, 0.0, 1.0);
    p.bands[0].dynamic = true;
    p.bands[0].external = true;
    p.bands[0].dyn = { DynMode::above, -30.0, 4.0, -12.0, 2.0, 80.0 };

    const auto quiet = sine (1000.0, db (-40.0), n), loud = sine (1000.0, db (-10.0), n);
    const std::vector<float> silence ((size_t) n, 0.0f);

    const double ducked = gainOf (runWithSidechain (p, quiet, loud), quiet);
    check (std::fabs (ducked + 12.0) < 0.3, fmt ("a quiet track is cut by the range while the sidechain is loud in the band: %+.2f dB (want -12.00)", ducked));

    const double own = gainOf (runWithSidechain (p, loud, silence), loud);
    check (std::fabs (own) < 0.05, fmt ("the band's own level no longer moves it: a loud track under a silent sidechain passes at %+.3f dB", own));

    const double elsewhere = gainOf (runWithSidechain (p, quiet, sine (100.0, 0.5, n)), quiet);
    check (std::fabs (elsewhere) < 0.05, fmt ("a sidechain that is loud far from the band does not move it (%+.3f dB)", elsewhere));

    // The band's placement is about this track, not the other one: a sidechain on one channel moves a Mid and a Side band alike.
    for (auto place : { Placement::mid, Placement::right })
    {
        auto q = p;
        q.bands[0].place = place;
        const double g = toDb (amplitudeAt (runWithSidechain (q, quiet, silence, &loud).r, 1000.0, 12000, oneSecond) / amplitudeAt (quiet, 1000.0, 12000, oneSecond));
        check (std::fabs (g + 12.0) < 0.3, fmt ("%s band, sidechain on the right channel only: %+.2f dB", place == Placement::mid ? "Mid" : "Right", g));
    }

    // Without a sidechain the band listens to itself, exactly as a band set to Self does.
    auto self = p;
    self.bands[0].external = false;
    check (identical (runSame (p, loud), runSame (self, loud)), "no sidechain connected: the output is bit for bit that of a band listening to itself");

    // The sidechain is measured, never heard.
    EngineParams off;
    const auto noiseIn = noise (5, 0.3, n);
    const auto through = runWithSidechain (off, noiseIn, loud);
    check (through.l == noiseIn && through.r == noiseIn, "with no band listening, a loud sidechain leaves the output bit for bit the input");
    auto staticBand = p;
    staticBand.bands[0].dynamic = false;
    staticBand.bands[0].gainDb = 4.0;
    check (identical (runWithSidechain (staticBand, noiseIn, loud), runSame (staticBand, noiseIn)), "a band that is not dynamic ignores it");

    // Bursts on the sidechain: the same output for any host block.
    auto bursts = loud;
    for (int i = 0; i < n; ++i)
        if ((i / 6000) % 2 == 1)
            bursts[(size_t) i] = 0.0f;
    const auto a = runWithSidechain (p, noiseIn, bursts, nullptr, 512), b = runWithSidechain (p, noiseIn, bursts, nullptr, 37);
    check (identical (a, b), "the output does not depend on the host's block size");

    // A NaN or an inf on the sidechain must not stay in the detector.
    auto bad = silence;
    bad[100] = std::numeric_limits<float>::quiet_NaN();
    bad[200] = std::numeric_limits<float>::infinity();
    const auto afterBad = runWithSidechain (p, quiet, bad);
    check (allFinite (afterBad) && std::fabs (gainOf (afterBad, quiet)) < 0.05, "a NaN and an inf on the sidechain are taken as silence");

    // The linear modes: the same gain, on the delayed sound.
    auto lin = p;
    lin.phase = PhaseMode::linear;
    const int latency = latencyFor (PhaseMode::linear);
    const auto linOut = runWithSidechain (lin, quiet, loud);
    const double linGain = toDb (amplitudeAt (linOut.l, 1000.0, 12000 + latency, oneSecond - latency) / amplitudeAt (quiet, 1000.0, 12000, oneSecond - latency));
    check (std::fabs (linGain + 12.0) < 0.3, fmt ("Linear: %+.2f dB (want -12.00)", linGain));
}
