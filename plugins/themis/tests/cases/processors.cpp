// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks true peak, and the limiter, compressor, equaliser and stereo tools of the mastering chain the plugin does not use.
#include "../support.h"

TEST_FILE (processors)

TEST (true_peak_finds_intersample_peaks)
{
    // fs/4 sine at 45 degrees: every sample is +/-0.7071 but the waveform peaks at 1.0.
    auto s = sine (48000, 12000, 0.0, 0.1, kPi / 4.0);
    float samplePeak = 0, tp = 0;
    pdsp::TruePeakReader d;
    for (float x : s)
    {
        samplePeak = std::max (samplePeak, std::abs (x));
        tp = std::max (tp, static_cast<float> (d.push (x)));
    }
    CHECK_NEAR (samplePeak, 0.7071, 0.001);
    CHECK_NEAR (tp, 1.0, 0.03);
}

TEST (true_peak_reader_reads_pure_tones_within_0_15_db)
{
    // A pure tone's true peak is its amplitude. The reader samples the waveform on an 8x grid, so the worst phase
    // of a tone can read low by up to half a grid step of the tone (measured: 0.11 dB, at 0.4 fs). Sweep the phase
    // and the frequency from a quarter of the sample rate up to 0.49 fs, where a 4x reader reads 0.69 dB low.
    double worst = 0.0;
    for (double f : { 0.25, 0.333, 0.40, 0.45, 0.49 })
        for (int ph = 0; ph < 16; ++ph)
        {
            const double phase = kPi * ph / 8.0;
            pdsp::TruePeakReader d;
            double tp = 0;
            for (int i = 0; i < 1200; ++i)
            {
                const double x = std::sin (2.0 * kPi * f * i + phase);
                const double v = d.push (x);
                if (i >= 256) // the reader starts from silence: its first samples are a start-up transient, not the tone
                    tp = std::max (tp, v);
            }
            worst = std::max (worst, -20.0 * std::log10 (tp));
        }
    std::printf ("  true-peak reader, worst low reading over 80 tone phases: %.3f dB\n", worst);
    CHECK (worst < 0.15);
}

TEST (limiter_respects_ceiling_and_is_transparent_below_it)
{
    const double fs = 48000;
    const size_t n = 96000;

    // Hot programme: noise band-limited to 16 kHz (like real music) plus a tone, ~10 dB over the ceiling.
    auto bandLimit = [] (std::vector<float> x, double fc) {
        const int L = 255;
        std::vector<double> h (L);
        for (int k = 0; k < L; ++k)
        {
            const double t = k - (L - 1) / 2.0, f = fc / 24000.0;
            const double s = std::abs (t) < 1e-9 ? f : std::sin (kPi * f * t) / (kPi * t);
            h[static_cast<size_t> (k)] = s * (0.42 - 0.5 * std::cos (2 * kPi * k / (L - 1)) + 0.08 * std::cos (4 * kPi * k / (L - 1)));
        }
        std::vector<float> y (x.size(), 0.0f);
        for (size_t i = L; i < x.size(); ++i)
        {
            double a = 0;
            for (int k = 0; k < L; ++k)
                a += h[static_cast<size_t> (k)] * x[i - static_cast<size_t> (k)];
            y[i] = static_cast<float> (a);
        }
        return y;
    };
    auto tone = sine (fs, 3100, -2.0, 2.0);
    auto nl = bandLimit (whiteNoise (n, 7, 1.0f), 16000), nr = bandLimit (whiteNoise (n, 8, 1.0f), 16000);
    std::vector<float> l (n), r (n);
    for (size_t i = 0; i < n; ++i)
    {
        l[i] = nl[i] * 4.0f + tone[i];
        r[i] = nr[i] * 4.0f + tone[i];
    }
    Limiter lim;
    lim.prepare (fs);
    LimiterParams p;
    p.ceilingDb = -1.0f;
    p.releaseMs = 80.0f;
    lim.process (l.data(), r.data(), static_cast<int> (n), p, true);

    float sp = 0;
    for (size_t i = 0; i < n; ++i)
        sp = std::max ({ sp, std::abs (l[i]), std::abs (r[i]) });
    CHECK (sp <= dbToLin (-1.0f) * 1.001f);
    const float tpDb = linToDb (std::max (referenceTruePeak (l), referenceTruePeak (r)));
    std::printf ("  band-limited program: sample peak %.2f dB, true peak %.2f dB (ceiling -1.0)\n", linToDb (sp), tpDb);
    CHECK (tpDb <= -1.0f + 0.1f);
    CHECK (lim.gainReductionDb() < -3.0f);

    // Worst case: full-band white noise. The true-peak reader under-reads near Nyquist; stay within 1.5 dB.
    {
        auto wl = whiteNoise (n, 17, 1.0f), wr = whiteNoise (n, 18, 1.0f);
        for (size_t i = 0; i < n; ++i)
        {
            wl[i] *= 3.0f;
            wr[i] *= 3.0f;
        }
        Limiter lw;
        lw.prepare (fs);
        lw.process (wl.data(), wr.data(), static_cast<int> (n), p, true);
        const float wtp = linToDb (std::max (referenceTruePeak (wl), referenceTruePeak (wr)));
        std::printf ("  full-band noise: true peak %.2f dB (ceiling -1.0)\n", wtp);
        CHECK (wtp <= -1.0f + 1.5f);
    }

    // Below the ceiling the limiter is a pure delay.
    auto quiet = sine (fs, 440, -12, 1.0);
    std::vector<float> ql = quiet, qr = quiet;
    Limiter lim2;
    lim2.prepare (fs);
    lim2.process (ql.data(), qr.data(), static_cast<int> (quiet.size()), p, true);
    const int D = lim2.latencySamples();
    double maxErr = 0;
    for (size_t i = static_cast<size_t> (D); i < quiet.size(); ++i)
        maxErr = std::max (maxErr, static_cast<double> (std::abs (ql[i] - quiet[i - static_cast<size_t> (D)])));
    CHECK (maxErr < 1e-6);
}

TEST (compressor_static_curve)
{
    const double fs = 48000;
    Compressor c;
    c.prepare (fs);
    CompParams p;
    p.thresholdDb = -20;
    p.ratio = 4;
    p.attackMs = 1;
    p.releaseMs = 50;
    p.sidechainHpHz = 20;
    auto s = sine (fs, 1000, -10, 2.0);
    auto copy = s;
    c.process (s.data(), copy.data(), static_cast<int> (s.size()), p);
    // 10 dB over threshold at 4:1 => 7.5 dB reduction
    CHECK_NEAR (rmsDb (s, 72000, 96000) - rmsDb (sine (fs, 1000, -10, 2.0), 72000, 96000), -7.5, 0.4);
    CHECK_NEAR (c.gainReductionDb(), -7.5, 0.6);

    // Dry/wet mix = 0 is transparent
    p.mix = 0.0f;
    auto t = sine (fs, 1000, -10, 0.5), t2 = t;
    c.process (t.data(), t2.data(), static_cast<int> (t.size()), p);
    CHECK_NEAR (rmsDb (t, 0, t.size()), rmsDb (sine (fs, 1000, -10, 0.5), 0, t.size()), 0.001);
}

TEST (eq_mid_side_targeting)
{
    const double fs = 48000;
    auto run = [&] (EqTarget target, bool monoInput) {
        MasteringEq eq;
        eq.prepare (fs);
        std::array<EqBandParams, MasteringEq::kNumBands> b {};
        for (auto& x : b)
            x.enabled = false;
        b[3].enabled = true;
        b[3].freq = 1000;
        b[3].gainDb = 6;
        b[3].q = 1;
        b[3].target = target;
        eq.setBands (b);
        eq.reset();
        auto tone = sine (fs, 1000, -20, 1.0);
        std::vector<float> l = tone, r;
        if (monoInput)
            r = tone;
        else
        {
            r = tone;
            for (auto& x : r)
                x = -x; // pure side
        }
        eq.process (l.data(), r.data(), static_cast<int> (l.size()));
        return rmsDb (l, 24000, 48000) - rmsDb (tone, 24000, 48000);
    };
    CHECK_NEAR (run (EqTarget::Stereo, true), 6.0, 0.1);
    CHECK_NEAR (run (EqTarget::Mid, true), 6.0, 0.1);   // mono content is all mid
    CHECK_NEAR (run (EqTarget::Side, true), 0.0, 0.01); // ...and untouched by a side band
    CHECK_NEAR (run (EqTarget::Side, false), 6.0, 0.1);
    CHECK_NEAR (run (EqTarget::Mid, false), 0.0, 0.01);
}

TEST (stereo_tools)
{
    const double fs = 48000;
    StereoTools st;
    st.prepare (fs);
    auto tone = sine (fs, 5000, -12, 0.5);
    std::vector<float> l = tone, r = tone;
    for (auto& x : r)
        x *= -0.5f;
    auto l0 = l, r0 = r;

    st.process (l.data(), r.data(), static_cast<int> (l.size()), 100.0f, 0.0f);
    CHECK (l == l0 && r == r0); // unity width, no mono-below: untouched

    st.process (l.data(), r.data(), static_cast<int> (l.size()), 0.0f, 0.0f);
    double diff = 0;
    for (size_t i = 0; i < l.size(); ++i)
        diff = std::max (diff, static_cast<double> (std::abs (l[i] - r[i])));
    CHECK (diff < 1e-6); // width 0 => mono

    // Mono-below: a 50 Hz side signal is crushed, a 5 kHz one passes.
    for (double hz : { 50.0, 5000.0 })
    {
        StereoTools s2;
        s2.prepare (fs);
        auto t = sine (fs, hz, -12, 1.0);
        std::vector<float> a = t, b = t;
        for (auto& x : b)
            x = -x;
        s2.process (a.data(), b.data(), static_cast<int> (a.size()), 100.0f, 150.0f);
        const double outDb = rmsDb (a, 24000, 48000), inDb = rmsDb (t, 24000, 48000);
        if (hz < 100)
            CHECK (outDb - inDb < -20.0);
        else
            CHECK_NEAR (outDb - inDb, 0.0, 0.2);
    }
}
