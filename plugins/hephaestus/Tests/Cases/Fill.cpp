// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The harmonic fill in its Warm character, and what every character shares: weights, tone, span, the adaptive amount, Rebuild and centred bass.

#include "Support.h"

void testExtend()
{
    std::printf ("\n[5] Harmonic Bass (EXTEND): weights relative to the band-passed fundamental, across the range\n");
    const double expected[4] = { -6.0, -9.0, -15.0, -22.0 };
    const auto params = extendParams();

    for (double f0 : { 45.0, 60.0, 90.0 })
        for (double amp : { 0.5, 0.05 })
        {
            const auto in = sines ({ { f0, amp } }, 96000);
            const auto add = runFund (in, params);
            // Harmonics are defined relative to the fundamental *as the range filter passes it*; a
            // fundamental at the very edge of the range is attenuated by that filter by design.
            const double ref = amplitudeAt (in, 48000, 32000, f0) * rangeGain (f0, params);

            double worst = 0;
            std::string line;
            for (int h = 0; h < 4; ++h)
            {
                const double g = db (amplitudeAt (add, 48000, 32000, f0 * (h + 2)) / ref);
                worst = std::max (worst, std::fabs (g - expected[h]));
                line += fmt (" H%d:%+.1f", h + 2, g);
            }
            const double sub = db (amplitudeAt (add, 48000, 32000, f0 / 2) / ref);
            const double fund = db (amplitudeAt (add, 48000, 32000, f0) / ref);
            check (worst < 1.5 && sub < -45.0 && fund < -25.0,
                   fmt ("%3.0f Hz @ %.2f: max deviation %.2f dB |", f0, amp, worst) + line
                       + fmt (" | f/2 %.0f dB, f %.0f dB", sub, fund));
        }
}

void testExtendNoteOff()
{
    std::printf ("\n[5b] Harmonic Bass must not hang after a note ends (envelope release vs. tails)\n");
    auto burst = sines ({ { 60.0, 0.5 } }, 72000);
    std::fill (burst.begin() + 24000, burst.end(), 0.0f); // note ends at 0.5 s
    const auto add = runFund (burst, extendParams());

    const auto rms = [&] (int from, int to)
    {
        double s = 0;
        for (int i = from; i < to; ++i) s += (double) add[(size_t) i] * add[(size_t) i];
        return std::sqrt (s / (to - from));
    };
    const double sustain = rms (12000, 22000);
    for (double afterMs : { 50.0, 100.0 })
    {
        const int from = 24000 + (int) (afterMs * 48.0);
        const double tail = db (rms (from, from + 2400) / sustain);
        check (tail < -30.0, fmt ("harmonic output %3.0f ms after note-off: %.0f dB re sustain", afterMs, tail));
    }
}

void testToneWeights()
{
    std::printf ("\n[5d] Tone: H2..H5 weights always carry unit energy, dark -> bright\n");
    bool unit = true;
    std::string line;
    for (double tone : { 0.0, 0.25, 0.5, 0.75, 1.0 })
    {
        double w[4];
        harmonicsForTone (tone, w);
        unit = unit && std::fabs (w[0] * w[0] + w[1] * w[1] + w[2] * w[2] + w[3] * w[3] - 1.0) < 1.0e-9;
        line += fmt (" %.2f:[%+.1f %+.1f %+.1f %+.1f]", tone, db (w[0]), db (w[1]), db (w[2]), db (w[3]));
    }
    double dark[4], bright[4];
    harmonicsForTone (0.0, dark);
    harmonicsForTone (1.0, bright);
    check (unit && dark[0] > 0.95 && bright[1] > bright[0], "sum of squares = 1; dark is H2, bright is led by H3 |" + line + " dB");
}

void testNyquistGuard()
{
    std::printf ("\n[5e] Harmonics that would land too close to Nyquist are dropped (16 kHz host, 1 - 2 kHz band)\n");
    constexpr double rate = 16000.0; // far below real hosts; the guard exists for ranges a low rate would alias
    std::vector<float> in (32000);
    for (size_t i = 0; i < in.size(); ++i)
        in[i] = (float) (0.5 * std::sin (2.0 * M_PI * 1500.0 * (double) i / rate));

    FundamentalEngine::Params p = extendParams();
    p.lo = 1000.0;
    p.hi = 2000.0;
    p.ceiling = 7000.0;
    FundamentalEngine fe;
    fe.prepare (rate);
    std::vector<float> out (in.size());
    for (size_t pos = 0; pos < in.size(); pos += 480)
    {
        const int n = (int) std::min<size_t> (480, in.size() - pos);
        const float* inp[1] = { in.data() + pos };
        float* outp[1] = { out.data() + pos };
        fe.process (inp, outp, 1, n, p);
    }

    const auto level = [&] (double f)
    {
        double re = 0, im = 0;
        for (size_t i = 16000; i < 32000; ++i)
        {
            re += out[i] * std::cos (2.0 * M_PI * f * (double) i / rate);
            im += out[i] * std::sin (2.0 * M_PI * f * (double) i / rate);
        }
        return db (2.0 * std::sqrt (re * re + im * im) / 16000.0);
    };
    const double h2 = level (3000.0), h3 = level (4500.0), h4 = level (6000.0);
    check (h2 > -20.0 && h3 > -25.0 && h4 < h2 - 40.0,
           fmt ("H2 %.0f dB and H3 %.0f dB are generated; H4 (6 kHz, from a band reaching 2 kHz) %.0f dB is dropped", h2, h3, h4));
}

namespace
{
// Power of the settled tail of `x` (Hann-windowed FFT) inside [lo, hi) Hz, and in total.
struct Power { double inside, total; };
Power powerBetween (const std::vector<float>& x, double lo, double hi)
{
    constexpr int order = 16, size = 1 << order;
    juce::dsp::FFT fft (order);
    std::vector<float> buf ((size_t) size * 2, 0.0f);
    for (int i = 0; i < size; ++i)
        buf[(size_t) i] = x[x.size() - (size_t) size + (size_t) i] * (float) (0.5 - 0.5 * std::cos (2.0 * M_PI * i / (size - 1)));
    fft.performRealOnlyForwardTransform (buf.data());

    Power sum { 0.0, 0.0 };
    for (int k = 1; k < size / 2; ++k)
    {
        const double f = k * fs / size, re = buf[(size_t) (2 * k)], im = buf[(size_t) (2 * k + 1)];
        sum.total += re * re + im * im;
        if (f >= lo && f < hi)
            sum.inside += re * re + im * im;
    }
    return sum;
}

// Noise confined to [lo, hi] by the same kind of filter the bands use.
std::vector<float> bandNoise (int n, double lo, double hi, unsigned seed)
{
    pdsp::Bandpass bp;
    bp.setup (fs, 4, lo, 4, hi);
    auto x = noise (n, seed, 1.0f);
    double peak = 1.0e-9;
    for (auto& v : x)
    {
        v = (float) bp.process (v);
        peak = std::max (peak, (double) std::fabs (v));
    }
    for (auto& v : x)
        v = (float) (v * 0.5 / peak);
    return x;
}
} // namespace

// What the display shades as "harmonics added": it must match where the energy really goes.
void testHarmonicSpan()
{
    std::printf ("\n[5f] Harmonic span: 2nd harmonic of the low edge to the 5th of the high edge, short of Nyquist\n");

    const auto sat = harmonicSpan (BandMode::saturate, 100.0, 300.0, fs);
    const auto fill = harmonicSpan (BandMode::fill, 40.0, 120.0, fs);
    check (std::fabs (sat.lo - 200.0) < 1.0e-9 && std::fabs (sat.hi - 1500.0) < 1.0e-9
               && std::fabs (fill.lo - 80.0) < 1.0e-9 && std::fabs (fill.hi - 600.0) < 1.0e-9,
           fmt ("saturate 100-300 Hz -> %.0f-%.0f Hz, fill 40-120 Hz -> %.0f-%.0f Hz", sat.lo, sat.hi, fill.lo, fill.hi));

    const auto wide = harmonicSpan (BandMode::saturate, 20.0, 20000.0, fs);
    const auto high = harmonicSpan (BandMode::saturate, 12000.0, 20000.0, fs);
    check (std::fabs (wide.hi - 0.48 * fs) < 1.0e-9 && high.hi <= high.lo,
           fmt ("a full-range saturate band stops at 0.48 fs (%.0f Hz); a band above Nyquist/2 has no span", wide.hi));

    const auto capped = harmonicSpan (BandMode::fill, 500.0, 9000.0, fs);
    const auto slow = harmonicSpan (BandMode::fill, 1000.0, 2000.0, 16000.0);
    check (std::fabs (capped.hi - 10000.0) < 1.0e-9 && std::fabs (slow.hi - 3.0 * 2000.0) < 1.0e-9,
           fmt ("fill stops at 2 kHz (span top %.0f Hz) and drops H4/H5 on a 16 kHz host (top %.0f Hz)", capped.hi, slow.hi));

    // Band-limited noise through each mode: what is added must not reach past the span.
    const auto outside = [] (const std::vector<float>& added, Range span)
    {
        const auto p = powerBetween (added, span.lo, span.hi);
        return std::pair<double, double> { 100.0 * (1.0 - p.inside / p.total), 100.0 * powerBetween (added, span.hi, 24000.0).inside / p.total };
    };

    for (double driveDb : { 6.0, 12.0, 24.0 })
    {
        Rig rig;
        rig.p.delta = true;
        rig.p.bias = 0.16;
        rig.p.bands[0] = saturateBand (300.0, 900.0, std::pow (10.0, driveDb / 20.0));
        const auto added = rig.runMono (bandNoise (200000, 300.0, 900.0, 7));
        const auto [notInSpan, above] = outside (added, harmonicSpan (BandMode::saturate, 300.0, 900.0, fs));
        check (above < 1.0, fmt ("saturate 300-900 Hz, drive %2.0f dB: %.2f%% of the added energy lies above the span (%.0f%% below it or in the band)",
                                 driveDb, above, notInSpan));
    }

    FundamentalEngine::Params p;
    p.lo = 100.0; p.hi = 250.0; p.extGain = 1.0;
    harmonicsForTone (0.5, p.harmonic);
    p.ceiling = 10.0 * p.hi;
    const auto span = harmonicSpan (BandMode::fill, p.lo, p.hi, fs);
    const auto added = runFund (bandNoise (200000, p.lo, p.hi, 9), p);
    const auto [notInSpan, above] = outside (added, span);
    check (above < 3.0 && notInSpan < 30.0,
           fmt ("fill 100-250 Hz: %.2f%% above the span, %.0f%% of the added energy inside it", above, 100.0 - notInSpan));
}

namespace
{
// Energy of the engine's added signal over the settled second half of a two-second run.
double addedEnergy (const std::vector<float>& in, const FundamentalEngine::Params& p)
{
    const auto add = runFund (in, p);
    double sum = 0;
    for (size_t i = 48000; i < add.size(); ++i) sum += (double) add[i] * add[i];
    return sum / (double) (add.size() - 48000);
}
} // namespace

void testAdaptiveFill()
{
    std::printf ("\n[5c] Adaptive fill: 60 Hz band (40-120 Hz), Amount -6 dB; energy already above the band decides how much is added\n");
    FundamentalEngine::Params p;
    harmonicsForTone (0.5, p.harmonic);
    p.extGain = std::pow (10.0, -6.0 / 20.0);
    p.target = p.extGain * p.extGain;

    // The 60 Hz tone as the band-pass passes it, and the 2nd-order pair that looks for energy above it.
    const double bandAmp = 0.4 * rangeGain (60.0, p), eBand = bandAmp * bandAmp / 2.0;
    const auto reach = harmonicReach (effectiveRange (BandMode::fill, p.lo, p.hi).hi);
    const auto above = [&] (double f, double amp)
    {
        const double g = amp / std::sqrt (1.0 + std::pow (reach.lo / f, 4.0)) / std::sqrt (1.0 + std::pow (f / reach.hi, 4.0));
        return g * g / 2.0;
    };

    // 200 / 280 Hz are not harmonics of 60 Hz, so they can't be mistaken for generated content.
    const auto hollow = sines ({ { 60.0, 0.4 } }, 96000);
    const auto rich = sines ({ { 60.0, 0.4 }, { 200.0, 0.3 }, { 280.0, 0.3 } }, 96000);
    const auto partial = sines ({ { 60.0, 0.4 }, { 200.0, 0.1 } }, 96000);

    p.adapt = 0.0;
    const double openHollow = addedEnergy (hollow, p), openRich = addedEnergy (rich, p);
    p.adapt = 1.0;
    const double gHollow = addedEnergy (hollow, p), gRich = addedEnergy (rich, p), gPartial = addedEnergy (partial, p);

    check (std::fabs (db (std::sqrt (openHollow / openRich))) < 1.0,
           fmt ("adapt 0%%: open loop adds the same to a hollow and to a full passage (%+.2f dB apart)",
                db (std::sqrt (openHollow / openRich))));
    check (std::fabs (db (std::sqrt (gHollow / eBand)) + 6.0) < 1.5,
           fmt ("adapt 100%%, nothing above the band: added energy %+.1f dB re band (Amount -6.0)", db (std::sqrt (gHollow / eBand))));
    check (db (std::sqrt (gRich / gHollow)) < -20.0,
           fmt ("adapt 100%%, plenty above the band: adds %+.1f dB re the hollow case", db (std::sqrt (gRich / gHollow))));

    // The ABOVE read-out on the band's tab: the energy above the band re the band's own, as the fill measures it.
    const auto reachDb = [&] (const std::vector<float>& x)
    {
        FundamentalEngine e;
        e.prepare (fs);
        std::vector<float> out (x.size());
        for (size_t i = 0; i + 512 <= x.size(); i += 512)
        {
            const float* in[1] = { x.data() + i };
            float* o[1] = { out.data() + i };
            e.process (in, o, 1, 512, p);
        }
        return e.currentReachDb();
    };
    const double wantRich = 10.0 * std::log10 ((above (200.0, 0.3) + above (280.0, 0.3)) / eBand);
    check (std::fabs (reachDb (rich) - wantRich) < 1.0,
           fmt ("ABOVE read-out on the full passage: %+.1f dB (expected %+.1f)", reachDb (rich), wantRich));
    // With nothing above the band, what remains is the band's own tone through the skirt of the region's 2nd-order filters:
    // the read-out shows what the fill compares, leak included.
    const double wantHollow = 10.0 * std::log10 (above (60.0, 0.4) / eBand);
    check (std::fabs (reachDb (hollow) - wantHollow) < 1.0,
           fmt ("ABOVE read-out with nothing above the band: %+.1f dB (the band's own tone through the region filter: %+.1f)", reachDb (hollow), wantHollow));

    const double expected = 1.0 - above (200.0, 0.1) / (eBand * p.target);
    const double measured = gPartial / gHollow;
    check (std::fabs (db (std::sqrt (measured / expected))) < 1.5,
           fmt ("adapt 100%%, a quarter of the target above the band: adds %.2f of the full amount (law says %.2f)", measured, expected));
}

void testRestore()
{
    std::printf ("\n[6] Fundamental Restore: 120 + 180 Hz present, 60 Hz missing\n");
    FundamentalEngine::Params p;
    p.resGain = 1.0;
    p.fill = 0.0;

    const auto harmonics = sines ({ { 120.0, 0.3 }, { 180.0, 0.3 } }, 96000);
    const double restored = amplitudeAt (runFund (harmonics, p), 48000, 32000, 60.0);
    check (restored > 0.15 && restored < 0.6,
           fmt ("restored 60 Hz amplitude %.3f (harmonics are 0.300 each; target ~0.3)", restored));

    // Half the input level -> must scale linearly (not quadratically).
    const auto quiet = sines ({ { 120.0, 0.15 }, { 180.0, 0.15 } }, 96000);
    const double restoredQuiet = amplitudeAt (runFund (quiet, p), 48000, 32000, 60.0);
    check (std::fabs (db (restoredQuiet / restored) + 6.0) < 1.5,
           fmt ("-6 dB input -> %+.1f dB restored (linear tracking = -6.0)", db (restoredQuiet / restored)));

    // With a real fundamental present and fill = 100%, the restored component must back off.
    p.fill = 1.0;
    const auto full = sines ({ { 60.0, 0.4 }, { 120.0, 0.3 }, { 180.0, 0.3 } }, 96000);
    const double withFund = amplitudeAt (runFund (full, p), 48000, 32000, 60.0);
    const double without = amplitudeAt (runFund (harmonics, p), 48000, 32000, 60.0);
    check (withFund < 0.6 * without,
           fmt ("fill=100%%: restored %.3f with fundamental vs %.3f without (ratio %.2f)", withFund, without, withFund / without));
}

void testBassStaysCentred()
{
    std::printf ("\n[7] Mid/Side keeps bass centred: a pure-side 70 Hz tone (L = -R)\n");
    const auto left = sines ({ { 70.0, 0.4 } }, 48000);
    std::vector<float> right (left.size());
    for (size_t i = 0; i < left.size(); ++i) right[i] = -left[i];

    double h2[2];
    for (int ms = 0; ms < 2; ++ms)
    {
        Rig rig;
        rig.p.midSide = ms == 1;
        rig.p.bands[0] = fillBand (extendParams());
        const auto out = rig.run (left, &right).l;
        h2[ms] = db (settledAmplitude (out, 140) / settledAmplitude (out, 70));
    }
    check (h2[0] > -12.0 && h2[1] < -80.0,
           fmt ("2nd harmonic of a side-only tone: L/R mode %+.1f dB, M/S mode %+.1f dB (re fundamental)", h2[0], h2[1]));
}
