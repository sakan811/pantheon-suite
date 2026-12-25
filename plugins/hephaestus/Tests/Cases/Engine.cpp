// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The engine as a whole: transparency, latency, sample rates, Mix, Delta and Gain Match, bad input, the level meters and the CPU cost.

#include "Support.h"

void testTransparency()
{
    std::printf ("\n[1] Small-signal transparency (sat on, drive 0 dB, -60 dBFS sines; gain must be flat)\n");
    const char* names[] = { "off", "2x", "4x", "8x" };

    for (int os = 0; os < 4; ++os)
    {
        Rig rig (os);
        double worst = 0;
        std::string line;
        for (double f : { 40.0, 150.0, 1000.0, 3500.0, 8000.0, 15000.0, 20000.0 })
        {
            const auto in = sines ({ { f, 0.001 } }, 48000);
            const double g = db (settledAmplitude (rig.runMono (in), f) / settledAmplitude (in, f));
            worst = std::max (worst, std::fabs (g));
            line += fmt (" %.0fHz:%+.2f", f, g);
        }
        check (worst < 0.2, fmt ("os=%s (latency %d) worst %.3f dB |", names[os], rig.eng.getLatency(), worst) + line);
    }

    // Bands overlap and leave gaps freely; the clean signal never goes through them.
    Rig many;
    many.p.bands = { saturateBand (60, 300, 8.0), saturateBand (200, 5000, 8.0), saturateBand (3000, 12000, 8.0),
                     saturateBand (100, 400, 8.0), saturateBand (20, 20000, 8.0), saturateBand (500, 700, 8.0) };
    double worst = 0;
    for (double f : { 40.0, 150.0, 1000.0, 3500.0, 8000.0, 15000.0 })
    {
        const auto in = sines ({ { f, 0.001 } }, 48000);
        worst = std::max (worst, std::fabs (db (settledAmplitude (many.runMono (in), f) / settledAmplitude (in, f))));
    }
    check (worst < 0.2, fmt ("six overlapping bands at 18 dB drive: worst %.3f dB", worst));
}

// Every sample rate a host might run at: unity at small signal, exact latency compensation, no blow-ups.
void testSampleRates()
{
    std::printf ("\n[1b] Sample rates: small-signal gain, exact latency alignment, stability with all band types\n");

    for (double rate : { 22050.0, 44100.0, 96000.0, 192000.0 })
    {
        const auto sine = [&] (double f, double amp, int n)
        {
            std::vector<float> x ((size_t) n);
            for (int i = 0; i < n; ++i)
                x[(size_t) i] = (float) (amp * std::sin (2.0 * M_PI * f * i / rate));
            return x;
        };
        const auto render = [&] (Engine& eng, const EngineParams& p, const std::vector<float>& in)
        {
            std::vector<float> out (in.size());
            juce::AudioBuffer<float> buf (2, 480);
            for (size_t pos = 0; pos < in.size(); pos += 480)
            {
                const int n = (int) std::min<size_t> (480, in.size() - pos);
                for (int c = 0; c < 2; ++c)
                    std::copy_n (in.begin() + (long) pos, n, buf.getWritePointer (c));
                juce::AudioBuffer<float> view (buf.getArrayOfWritePointers(), 2, n);
                eng.process (view, p);
                std::copy_n (buf.getReadPointer (0), n, out.begin() + (long) pos);
            }
            return out;
        };

        // Small signal through a full-range and a narrow saturate band: the input, delayed.
        Engine eng;
        eng.prepare (rate, 512, 2);
        EngineParams p;
        p.osMode = 2;
        p.bands[0] = saturateBand (20.0, 20000.0, std::pow (10.0, 18.0 / 20.0));
        p.bands[1] = saturateBand (200.0, 2000.0, std::pow (10.0, 18.0 / 20.0));
        const int n = (int) rate;
        auto quiet = sine (1000.0, 0.001, n);
        const auto out = render (eng, p, quiet);
        const int latency = eng.getLatency();
        double worst = 0.0;
        for (int i = n / 2; i < n; ++i)
            worst = std::max (worst, std::fabs ((double) out[(size_t) i] - (double) quiet[(size_t) (i - latency)]));

        // All band types at once, loud, with the bands moving: finite and bounded.
        EngineParams loud = p;
        loud.bands[2] = fillBand ({ 50.0, 150.0, 1.0, { 0.5, 0.35, 0.2, 0.1 }, 1500.0, 0.5, 0.8, 0.5, 1.0 });
        loud.bands[3] = saturateBand (5000.0, 15000.0, std::pow (10.0, 12.0 / 20.0));
        bool finite = true;
        float peak = 0.0f;
        const auto loudIn = sine (80.0, 0.7, n);
        for (int rep = 0; rep < 4; ++rep)
        {
            loud.bands[3].lo = 4000.0 + 500.0 * rep;
            for (float v : render (eng, loud, loudIn))
            {
                finite = finite && std::isfinite (v);
                peak = std::max (peak, std::fabs (v));
            }
        }

        check (worst < 2.0e-6 && finite && peak < 20.0,
               fmt ("%6.0f Hz: latency %d, small-signal error %.1e (-60 dBFS), loud peak %.2f, finite %s",
                    rate, latency, worst, peak, finite ? "yes" : "NO"));
    }

    // The latency is known as soon as the plugin is prepared, not after the first block.
    Engine eng;
    eng.prepare (fs, 512, 3);
    Rig reference (3);
    reference.run (std::vector<float> (960, 0.0f));
    check (eng.getLatency() > 0 && eng.getLatency() == reference.eng.getLatency(),
           fmt ("latency after prepare (8x): %d, same as after the first block: %d", eng.getLatency(), reference.eng.getLatency()));
}

void testLatencyAlignment()
{
    std::printf ("\n[2] Latency alignment: dry impulse must land exactly on the reported latency\n");
    const auto peakAt = [] (const std::vector<float>& v)
    {
        return (int) (std::max_element (v.begin(), v.end(), [] (float a, float b) { return std::fabs (a) < std::fabs (b); }) - v.begin());
    };

    for (int os = 0; os < 4; ++os)
    {
        std::vector<float> imp (4096, 0.0f);
        imp[100] = 0.001f;

        Rig dryRig (os), wetRig (os);
        dryRig.p.mix = 0.0f;
        wetRig.p.mix = 1.0f;
        const int dryAt = peakAt (dryRig.runMono (imp)) - 100, wetAt = peakAt (wetRig.runMono (imp)) - 100;
        const int latency = dryRig.eng.getLatency();
        check (dryAt == latency && std::abs (wetAt - latency) <= 4,
               fmt ("os=%d latency %d, dry peak at +%d, wet peak at +%d", os, latency, dryAt, wetAt));
    }
}

void testMixDeltaMatch()
{
    std::printf ("\n[8] Mix, Delta and Gain Match behave as documented\n");
    const auto in = noise (96000, 11);
    const auto configure = [] (Rig& rig)
    {
        rig.p.bands[0].drive = 4.0;
        rig.p.bias = 0.3;
        rig.p.bands[1] = fillBand (extendParams());
    };

    Rig wetRig, dryRig, deltaRig, halfRig;
    for (auto* r : { &wetRig, &dryRig, &deltaRig, &halfRig }) configure (*r);
    wetRig.p.mix = 1.0f;
    dryRig.p.mix = 0.0f;
    deltaRig.p.delta = true;
    halfRig.p.mix = 0.37f;

    const auto wet = wetRig.runMono (in), dry = dryRig.runMono (in), delta = deltaRig.runMono (in), half = halfRig.runMono (in);
    const int latency = dryRig.eng.getLatency();

    float dryErr = 0, deltaErr = 0, mixErr = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        if ((int) i >= latency) dryErr = std::max (dryErr, std::fabs (dry[i] - in[i - (size_t) latency]));
        deltaErr = std::max (deltaErr, std::fabs (delta[i] - (wet[i] - dry[i])));
        mixErr = std::max (mixErr, std::fabs (half[i] - (dry[i] + 0.37f * (wet[i] - dry[i]))));
    }
    check (dryErr < 1.0e-6f, fmt ("mix = 0 is the input delayed by exactly the reported latency (max error %.1e)", dryErr));
    check (deltaErr < 1.0e-5f, fmt ("delta = wet - dry sample for sample (max error %.1e)", deltaErr));
    check (mixErr < 1.0e-5f, fmt ("mix = 0.37 is the linear blend (max error %.1e)", mixErr));

    // Gain match: heavy saturation lowers the level; matching must restore it.
    const auto tone = sines ({ { 1000.0, 0.5 } }, 48000 * 8);
    const auto rms = [] (const std::vector<float>& x)
    {
        double s = 0; size_t n = 0;
        for (size_t i = x.size() - 48000; i < x.size(); ++i) { s += (double) x[i] * x[i]; ++n; }
        return std::sqrt (s / (double) n);
    };
    double offDb = 0, onDb = 0;
    for (int match = 0; match < 2; ++match)
    {
        Rig rig;
        rig.p.bands[0].drive = 4.0;
        rig.p.match = match == 1;
        (match ? onDb : offDb) = db (rms (rig.runMono (tone)) / rms (tone));
    }
    check (offDb < -3.0 && std::fabs (onDb) < 1.0,
           fmt ("gain match: level change %+.1f dB without, %+.1f dB with", offDb, onDb));
}

void testRobustness()
{
    std::printf ("\n[9] Robustness: random parameters, block sizes, mode switches, mono, mid/side\n");
    std::mt19937 rng (1234);
    std::uniform_real_distribution<float> u (0.0f, 1.0f);

    Engine eng;
    eng.prepare (fs, 512);
    bool finite = true;
    float maxAbs = 0;

    for (int iter = 0; iter < 600; ++iter)
    {
        EngineParams p;
        p.inGainDb = -12.0f + 24.0f * u (rng);
        p.outGainDb = -12.0f + 24.0f * u (rng);
        p.mix = u (rng);
        p.midSide = u (rng) > 0.5f;
        p.delta = u (rng) > 0.8f;
        p.match = u (rng) > 0.5f;
        p.osMode = (int) (u (rng) * 3.99f);
        p.curve = (int) (u (rng) * 2.99f);
        p.bias = 0.8 * u (rng);
        for (auto& band : p.bands)
        {
            band.on = u (rng) > 0.3f;
            band.mode = u (rng) > 0.5f ? BandMode::fill : BandMode::saturate;
            band.lo = 20.0 * std::pow (1000.0, (double) u (rng));
            band.hi = band.lo * (1.0 + 4.0 * u (rng)); // sometimes closer than the minimum ratio
            band.drive = std::pow (10.0, 24.0 * u (rng) / 20.0);
            band.fill = extendParams();
            band.fill.resGain = u (rng) > 0.5f ? 1.0 : 0.0;
            band.fill.extGain = u (rng) > 0.3f ? 2.0 : 0.0;
            band.fill.target = band.fill.extGain * band.fill.extGain;
            band.fill.adapt = u (rng);
            band.fill.character = (Character) (int) (u (rng) * 2.99f);
            band.fill.ceiling = 10.0 * band.hi;
        }

        const int block = 1 + (int) (u (rng) * 1500.0f); // includes > maxBlock and tiny sizes
        juce::AudioBuffer<float> buf (u (rng) > 0.15f ? 2 : 1, block);
        for (int c = 0; c < buf.getNumChannels(); ++c)
            for (int i = 0; i < block; ++i)
                buf.setSample (c, i, 0.9f * (2.0f * u (rng) - 1.0f));

        eng.process (buf, p);
        for (int c = 0; c < buf.getNumChannels(); ++c)
            for (int i = 0; i < block; ++i)
            {
                const float s = buf.getSample (c, i);
                if (! std::isfinite (s)) finite = false;
                maxAbs = std::max (maxAbs, std::fabs (s));
            }
    }
    check (finite && maxAbs < 200.0f, fmt ("600 randomised blocks: all finite, peak %.1f", maxAbs));

    // Mid/side on a mono signal: both channels must remain identical.
    Rig ms;
    ms.p.midSide = true;
    ms.p.bands[0].drive = 4.0;
    ms.p.bias = 0.4;
    ms.p.bands[1] = fillBand (extendParams());
    const auto out = ms.run (sines ({ { 70.0, 0.4 }, { 900.0, 0.2 } }, 24000));
    float maxDiff = 0;
    for (size_t i = 0; i < out.l.size(); ++i) maxDiff = std::max (maxDiff, std::fabs (out.l[i] - out.r[i]));
    check (maxDiff < 1.0e-6f, fmt ("mid/side keeps a mono input mono (max L-R %.1e)", maxDiff));
}

void testMetersRecover()
{
    std::printf ("\n[9b] Level meters: a bad sample must not pin them, and the Clear button zeroes them\n");
    Rig rig;
    auto burst = noise (480, 7);
    burst[100] = std::numeric_limits<float>::infinity();
    burst[200] = std::numeric_limits<float>::quiet_NaN();
    rig.run (burst);
    rig.run (std::vector<float> (48000 * 2, 0.0f)); // two seconds of silence: the ~300 ms fall-back has long finished
    const float in = rig.eng.inPeak.load(), out = rig.eng.outPeak.load();
    check (std::isfinite (in) && in < 0.01f, fmt ("IN meter falls back after an inf / NaN sample (%.4f)", (double) in));
    check (std::isfinite (out) && out < 0.01f, fmt ("OUT meter falls back after an inf / NaN sample (%.4f)", (double) out));

    rig.run (noise (4800, 8, 0.5f));
    check (rig.eng.inPeak.load() > 0.1f, "IN meter reads a normal signal");
    rig.eng.clearMeters();
    check (rig.eng.inPeak.load() <= 0.0f && rig.eng.outPeak.load() <= 0.0f, "clearMeters() zeroes both meters");

    // The sound itself has to come back too: a NaN that reaches a filter, an envelope or the gain match stays there for good.
    // Every kind of band, Gain Match and mid/side, so each piece of state that could keep one is in the path.
    for (const bool midSide : { false, true })
    {
        Rig bad, good;
        for (auto* r : { &bad, &good })
        {
            r->p.midSide = midSide;
            r->p.match = true;
            r->p.bands[0].drive = 6.0;
            r->p.bands[1] = fillBand (extendParams());
            r->p.bands[2] = fillBand (extendParams());
            r->p.bands[2].fill.character = Character::clean;
            r->p.bands[3] = fillBand (extendParams());
            r->p.bands[3].fill.character = Character::octave;
        }
        auto first = sines ({ { 70.0, 0.4 }, { 900.0, 0.2 } }, 4800);
        const auto clean = first;
        first[1000] = std::numeric_limits<float>::quiet_NaN();
        first[2000] = std::numeric_limits<float>::infinity();
        first[3000] = -std::numeric_limits<float>::infinity();
        bad.run (first);
        good.run (clean);
        const auto after = sines ({ { 70.0, 0.4 }, { 900.0, 0.2 } }, 48000 * 3);
        const auto a = bad.run (after), b = good.run (after);
        bool finite = true;
        float worst = 0.0f;
        for (size_t i = 0; i < a.l.size(); ++i)
        {
            finite = finite && std::isfinite (a.l[i]) && std::isfinite (a.r[i]);
            if (i >= a.l.size() - 48000 && finite)
                worst = std::max ({ worst, std::fabs (a.l[i] - b.l[i]), std::fabs (a.r[i] - b.r[i]) });
        }
        check (finite && worst < 1.0e-3f, fmt ("%s: after a NaN and two infs the output is finite and back to what it would have been (max difference %.1e in the third second)",
                                               midSide ? "mid/side" : "stereo", (double) worst));
    }
}

void benchmark()
{
    std::printf ("\n[11] CPU: 10 s of stereo @ 48 kHz, all six bands on (4 saturate, 2 adaptive fill with rebuild)\n");
    const auto in = sines ({ { 55.0, 0.3 }, { 440.0, 0.2 }, { 5000.0, 0.1 } }, 480000);

    for (int os = 0; os < 4; ++os)
    {
        Rig rig (os);
        rig.p.bias = 0.3;
        rig.p.bands = { saturateBand (20, 150, 3.0), saturateBand (150, 3500, 3.0), saturateBand (3500, 20000, 3.0),
                        saturateBand (60, 8000, 2.0), fillBand (extendParams()), fillBand (extendParams()) };
        for (size_t b = 4; b < 6; ++b)
        {
            rig.p.bands[b].fill.resGain = 1.0;
            rig.p.bands[b].fill.adapt = 1.0;
            rig.p.bands[b].fill.target = 0.25;
        }

        const auto t0 = std::chrono::steady_clock::now();
        rig.run (in, nullptr, 512);
        const double sec = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        std::printf ("  os=%d: %.2f s for 10 s of audio  ->  %.1f%% of one core\n", os, sec, sec * 10.0);
    }
}
