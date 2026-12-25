// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Block sizes, sample rates, bad input and load, and settings that change while the engine runs.

#include "Support.h"

void testRobust()
{
    std::printf("\n[9] Robustness\n");
    const auto l = noise (21, 0.9, 40000), r = noise (22, 0.9, 40000);

    // Block-size independence.
    {
        EngineParams p;
        setBand (p, 0, BandType::lowCut, 40.0, 0.0, 1.0, Placement::stereo, 3);
        setBand (p, 1, BandType::bell, 300.0, 7.0, 2.0, Placement::mid);
        setBand (p, 2, BandType::highShelf, 6000.0, 4.0, 0.7, Placement::side);
        setBand (p, 3, BandType::bell, 2500.0, 0.0, 3.0);
        p.bands[3].dynamic = true;
        p.bands[3].dyn = { DynMode::above, -34.0, 6.0, -9.0, 3.0, 90.0 };
        p.sat = true;
        p.match = true;
        p.outGainDb = -2.0;
        Engine a, b, c;
        a.prepare (fs, 4096); b.prepare (fs, 64); c.prepare (fs, 1);
        a.monitor.delta = b.monitor.delta = c.monitor.delta = false;
        const auto big = run (a, p, l, r, 4096), small = run (b, p, l, r, 37), single = run (c, p, l, r, 1);
        double d1 = 0.0, d2 = 0.0;
        size_t first = 0;
        for (size_t i = 0; i < big.l.size(); ++i)
        {
            const double a1 = std::fabs (big.l[i] - small.l[i]), a2 = std::fabs (big.l[i] - single.l[i]);
            if (a1 > 0.0 && d1 == 0.0) first = i;
            d1 = std::max (d1, a1);
            d2 = std::max (d2, a2);
        }
        check (identical (big, small) && identical (big, single), fmt ("the output is the same whether the host sends blocks of 4096, 37 or 1 samples (largest difference %.1e / %.1e, first at %zu)", d1, d2, first));
    }

    // Extremes at every sample rate.
    for (double rate : { 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        EngineParams p;
        setBand (p, 0, BandType::lowCut, 20.0, 0.0, 1.0, Placement::stereo, 3);
        setBand (p, 1, BandType::bell, 20.0, 24.0, 18.0);
        setBand (p, 2, BandType::highShelf, 20000.0, 24.0, 0.1);
        setBand (p, 3, BandType::highCut, 20000.0, 0.0, 1.0, Placement::mid, 3);
        setBand (p, 4, BandType::bell, 19000.0, -24.0, 18.0, Placement::side);
        setBand (p, 5, BandType::lowShelf, 20.0, 24.0, 18.0);
        setBand (p, 6, BandType::notch, 20000.0, 0.0, 18.0);
        setBand (p, 7, BandType::bell, 50.0, 12.0, 0.1);
        for (int i : { 1, 2, 5, 7 })
        {
            p.bands[(size_t) i].dynamic = true;
            p.bands[(size_t) i].dyn = { DynMode::above, -60.0, 20.0, -24.0, 0.1, 5.0 };
        }
        p.sat = true;
        p.driveDb = 30.0;
        p.match = true;
        p.outGainDb = 24.0;
        p.crossover = { 20.0, 21.0, 22.0, 20000.0, 20000.0 };
        Engine e;
        e.prepare (rate, 256);
        e.monitor.regions = 0b10101;
        const int n = (int) rate;
        std::vector<float> in = noise (23, 0.9, n);
        const auto out = run (e, p, in, in, 256);
        check (allFinite (out, 100000.0), fmt ("%.0f Hz: every band at its extreme with SAT, dynamics and a region solo stays finite", rate));
    }

    // A bad sample must not poison the filters for good.
    {
        EngineParams p;
        setBand (p, 0, BandType::bell, 300.0, 6.0);
        setBand (p, 1, BandType::lowCut, 30.0);
        p.bands[0].dynamic = true;
        auto in = noise (24, 0.3, 30000);
        in[5000] = std::nanf ("");
        in[5001] = INFINITY;
        const auto out = runSame (p, in);
        check (std::isfinite (out.l.back()) && std::isfinite (out.r.back()) && maxAbs (out.l, 20000, 10000) < 2.0, "a NaN and an inf in the input do not leave the output broken");
    }

    // Moving settings and switching bands does not click.
    {
        EngineParams p;
        setBand (p, 0, BandType::bell, 100.0, 0.0, 1.0);
        Engine e;
        e.prepare (fs, 512);
        const auto in = sine (100.0, 0.2, oneSecond * 2);
        double widest = 0.0;
        const auto step = [&] (int from, int to)
        {
            const auto chunk = std::vector<float> (in.begin() + from, in.begin() + to);
            const auto out = run (e, p, chunk, chunk);
            for (size_t i = 1; i < out.l.size(); ++i)
                widest = std::max (widest, (double) std::fabs (out.l[i] - out.l[i - 1]));
        };
        step (0, 24000);
        p.bands[0].gainDb = 12.0;       // jumps from 0 to +12 dB
        step (24000, 48000);
        p.bands[0].on = false;          // switched off while boosting
        step (48000, 72000);
        p.bands[0].on = true;           // and on again
        p.bands[0].freq = 4000.0;
        step (72000, 96000);
        check (widest < 0.02, fmt ("a 12 dB jump, an off/on and a frequency jump never step by more than %.4f (a click would be over 0.05)", widest));
    }

    // Mono.
    {
        EngineParams p;
        setBand (p, 0, BandType::bell, 1000.0, 6.0, 1.0, Placement::mid);
        setBand (p, 1, BandType::bell, 1000.0, 6.0, 1.0, Placement::side);
        Engine e;
        e.prepare (fs, 512);
        const auto in = sine (1000.0, 0.1, oneSecond + 12000);
        const auto out = runMono (e, p, in);
        check (std::fabs (toDb (amplitudeAt (out.l, 1000.0, 12000, oneSecond) / amplitudeAt (in, 1000.0, 12000, oneSecond)) - 6.0) < 0.05, "a one-channel buffer is treated as mid: the Mid band applies, the Side band does nothing");
    }

    // Cost.
    {
        EngineParams p;
        for (int i = 0; i < maxBands; ++i)
        {
            setBand (p, i, i % 2 ? BandType::bell : BandType::highShelf, 200.0 * (i + 1), 3.0, 1.5, (Placement) (i % 5));
            p.bands[(size_t) i].dynamic = true;
        }
        p.sat = true;
        Engine e;
        e.prepare (fs, 512);
        const auto in = noise (25, 0.3, oneSecond * 10);
        const auto t0 = std::chrono::steady_clock::now();
        run (e, p, in, in);
        const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        std::printf ("  8 dynamic bands, SAT, all placements: %.2f s for 10 s of audio -> %.1f %% of one core\n", secs, secs * 10.0);
        check (secs < 3.0, "the worst case runs in real time with a wide margin");
    }
}

// Settings that change while the engine runs must end up exactly where a fresh start with them would.
void testLiveChanges()
{
    std::printf("\n[10] Settings changed while running behave as if they had been there from the start\n");

    const auto slice = [] (const std::vector<float>& x, int from, int to) { return std::vector<float> (x.begin() + from, x.begin() + to); };
    const auto sum = [] (std::vector<float> a, const std::vector<float>& b)
    {
        for (size_t i = 0; i < a.size(); ++i)
            a[i] += b[i];
        return a;
    };
    // Runs `first` for samples [0, split) and `second` from there on, on one engine.
    const auto runChanged = [&] (const EngineParams& first, const EngineParams& second, int split, const std::vector<float>& l, const std::vector<float>& r)
    {
        Engine e;
        e.prepare (fs, 512);
        const int n = (int) l.size();
        auto a = run (e, first, slice (l, 0, split), slice (r, 0, split));
        const auto b = run (e, second, slice (l, split, n), slice (r, split, n));
        a.l.insert (a.l.end(), b.l.begin(), b.l.end());
        a.r.insert (a.r.end(), b.r.begin(), b.r.end());
        return a;
    };

    // A cut's slope changed on a running band.
    {
        EngineParams p;
        setBand (p, 0, BandType::lowCut, 400.0, 0.0, 1.0, Placement::stereo, 0);
        Engine e;
        e.prepare (fs, 512);
        const auto tone = sine (200.0, 0.5, oneSecond + 12000);
        run (e, p, tone, tone);
        p.bands[0].slope = 3;
        const auto out = run (e, p, tone, tone);
        const double g = toDb (amplitudeAt (out.l, 200.0, 12000, oneSecond) / amplitudeAt (tone, 200.0, 12000, oneSecond));
        check (std::fabs (g + 48.18) < 0.5, fmt ("a low cut moved from 12 to 48 dB/oct while running: %.2f dB at half the corner (want -48.18)", g));
    }

    // Dynamic switched on while the band runs: its detector must listen to the band's own region, not to everything.
    {
        const int n = oneSecond * 2;
        const auto loudBass = sine (100.0, 0.3, n), quietMid = sine (1000.0, 0.003, n);
        const auto in = sum (loudBass, quietMid);
        EngineParams p;
        setBand (p, 0, BandType::bell, 1000.0, 0.0, 1.0);
        const DynamicsParams below { DynMode::below, -30.0, 20.0, 6.0, 5.0, 50.0 };

        auto measure = [&] (const Stereo& out)
        {
            return toDb (amplitudeAt (out.l, 1000.0, n - oneSecond, oneSecond) / amplitudeAt (in, 1000.0, n - oneSecond, oneSecond));
        };
        EngineParams dynamicFromStart = p;
        dynamicFromStart.bands[0].dynamic = true;
        dynamicFromStart.bands[0].dyn = below;
        const double reference = measure (runSame (dynamicFromStart, in));

        EngineParams later = p;
        later.bands[0].dynamic = true;
        later.bands[0].dyn = below;
        const double switchedOn = measure (runChanged (p, later, oneSecond / 2, in, in));
        check (std::fabs (reference - 6.0) < 0.3 && std::fabs (switchedOn - reference) < 0.3,
               fmt ("Below, loud bass and a quiet 1 kHz tone: %+.2f dB when dynamic from the start, %+.2f dB when switched on while running", reference, switchedOn));

        // Above: nothing in the band's own region is over the threshold, so the gain must not move at all, not even for the first few ms.
        EngineParams above = p;
        above.bands[0].dynamic = true;
        above.bands[0].dyn = { DynMode::above, -30.0, 20.0, -12.0, 5.0, 50.0 };
        Engine e;
        e.prepare (fs, 512);
        run (e, p, slice (in, 0, oneSecond / 2), slice (in, 0, oneSecond / 2));
        double deepest = 0.0;
        for (int start = oneSecond / 2; start < oneSecond / 2 + 4800; start += 32)
        {
            run (e, above, slice (in, start, start + 32), slice (in, start, start + 32), 32);
            deepest = std::min (deepest, (double) e.dynamicDb[0].load());
        }
        check (deepest > -0.05, fmt ("a band made dynamic while running listens to its own region from the first tick (gain moved by at most %.2f dB)", std::fabs (deepest)));
    }

    // Changing the sample rate: prepare() must leave nothing of the old rate behind (the region crossovers are set only when they change).
    {
        EngineParams p;
        setBand (p, 0, BandType::bell, 500.0, 6.0, 1.0);
        const auto in = sine (200.0, 0.3, 96000);
        Engine fresh;
        fresh.prepare (96000.0, 512);
        fresh.monitor.regions = 1u;
        const auto want = run (fresh, p, in, in);

        Engine moved;
        moved.prepare (44100.0, 512);
        moved.monitor.regions = 1u;
        run (moved, p, in, in);
        moved.prepare (96000.0, 512);
        check (identical (run (moved, p, in, in), want), "a region solo after prepare() at a new sample rate is the same as on a fresh engine");
    }

    // A change that reaches the engine in the middle of a tick waits for the next tick, like everything else that varies.
    {
        const auto l = noise (41, 0.5, 20000), r = noise (42, 0.5, 20000);
        EngineParams a;
        setBand (a, 0, BandType::bell, 1000.0, 6.0, 1.0);
        EngineParams b = a;
        b.bands[0].place = Placement::mid;
        check (identical (runChanged (a, b, 6416, l, r), runChanged (a, b, 6432, l, r)),
               "a placement change arriving 16 samples into a tick takes effect at the tick, not before");

        EngineParams c = a;
        c.sat = true;
        c.driveDb = 24.0;
        c.style = SatStyle::tape;
        EngineParams d = c;
        d.style = SatStyle::tube;
        check (identical (runChanged (c, d, 6416, l, r), runChanged (c, d, 6432, l, r)),
               "... and so does a change of saturation style");
    }

    // Gain Match works both ways: a band that takes most of the level away is made up, but never by more than 12 dB.
    {
        EngineParams p;
        setBand (p, 0, BandType::highCut, 200.0, 0.0, 1.0, Placement::stereo, 3);
        p.match = true;
        Engine e;
        e.prepare (fs, 512);
        const auto bed = noise (43, 0.2, oneSecond * 6);
        run (e, p, bed, bed);
        check (e.matchDb.load() > 11.8 && e.matchDb.load() < 12.1, fmt ("GAIN MATCH makes up at most 12 dB (%.2f dB)", e.matchDb.load()));
    }

    // What a dynamic band hears is the level of its own channel, as the peak of a sine, whatever it is placed on.
    {
        const int n = oneSecond;
        const auto tone = sine (1000.0, std::pow (10.0, -20.0 / 20.0), n), silence = std::vector<float> ((size_t) n, 0.0f);
        const struct { Placement place; const std::vector<float>* l; const std::vector<float>* r; const char* name; } cases[] =
        {
            { Placement::stereo, &tone, &tone, "Stereo" }, { Placement::left, &tone, &silence, "Left" }, { Placement::right, &silence, &tone, "Right" },
            { Placement::mid, &tone, &tone, "Mid" }, { Placement::side, &tone, nullptr, "Side" },
        };
        std::string line;
        bool ok = true;
        for (const auto& c : cases)
        {
            EngineParams p;
            setBand (p, 0, BandType::bell, 1000.0, 0.0, 1.0, c.place);
            p.bands[0].dynamic = true;
            p.bands[0].dyn.thresholdDb = -60.0;
            Engine e;
            e.prepare (fs, 512);
            const auto negated = scaled (tone, -1.0);
            run (e, p, *c.l, c.r != nullptr ? *c.r : negated);
            const double level = e.detectedDb[0].load();
            ok = ok && std::fabs (level + 20.0) < 0.3;
            line += fmt (" %s %.2f;", c.name, level);
        }
        check (ok, "a dynamic band reads a -20 dB sine as -20 dB on every placement:" + line);
    }
}
