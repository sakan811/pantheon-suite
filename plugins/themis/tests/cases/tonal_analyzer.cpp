// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks the tonal analyser, the stereo scope and the shared transform.
#include "../support.h"

TEST_FILE (tonalAnalyzer)

TEST (tonal_analyzer_pink_is_flat_white_tilts_3db_per_octave)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    BandArray out {};
    auto at = [] (const BandArray& a, double hz) { return a[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))]; };

    {
        auto pink = pinkNoise (n, 3);
        CHECK (TonalAnalyzer::analyseOffline (pink.data(), pink.data(), n, fs, out));
        for (double hz : { 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 12000.0 })
            CHECK_NEAR (at (out, hz), 0.0, 1.2);
    }
    {
        auto white = whiteNoise (n, 5);
        CHECK (TonalAnalyzer::analyseOffline (white.data(), white.data(), n, fs, out));
        CHECK_NEAR (at (out, 8000) - at (out, 1000), 9.0, 1.0);   // +3 dB/oct in constant-Q energy
        CHECK_NEAR (at (out, 1000) - at (out, 125), 9.0, 1.0);
    }
    {
        auto tone = sine (fs, 1000, -20, 10.0);
        auto bg = whiteNoise (tone.size(), 1, 0.001f);
        for (size_t i = 0; i < tone.size(); ++i)
            tone[i] += bg[i];
        CHECK (TonalAnalyzer::analyseOffline (tone.data(), tone.data(), n / 2, fs, out));
        int peak = 0;
        for (int i = 1; i < BandGrid::kNum; ++i)
            if (out[static_cast<size_t> (i)] > out[static_cast<size_t> (peak)])
                peak = i;
        CHECK (std::abs (BandGrid::centreHz (peak) - 1000.0) < 1000.0 * 0.12);
    }
}

static BandArray analyse (const std::vector<float>& x, double fs)
{
    BandArray out {};
    CHECK (TonalAnalyzer::analyseOffline (x.data(), x.data(), x.size(), fs, out));
    return out;
}

static std::vector<float> scaledToRmsDb (std::vector<float> x, double targetDb)
{
    const float g = static_cast<float> (std::pow (10.0, (targetDb - rmsDb (x, 0, x.size())) / 20.0));
    for (auto& v : x)
        v *= g;
    return x;
}

TEST (tonal_analyzer_is_independent_of_level)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    // Coloured material (white noise: +3 dB/oct on this grid) so the check is not satisfied by a flat curve.
    const auto white = whiteNoise (n, 17);
    const auto ref = analyse (white, fs);
    for (double db : { -6.0, -30.0, -60.0, -80.0 })
    {
        const auto got = analyse (scaledToRmsDb (white, db), fs);
        for (int i = 0; i <= BandGrid::indexForHz (16000.0); ++i)
            CHECK_NEAR (got[static_cast<size_t> (i)], ref[static_cast<size_t> (i)], 0.01);
    }
}

TEST (tonal_analyzer_weights_loud_and_quiet_passages_equally)
{
    const double fs = 48000;
    const size_t half = static_cast<size_t> (fs * 12);
    const auto loud = scaledToRmsDb (pinkNoise (half, 3), -18.0);
    const auto white = whiteNoise (half, 5);

    // pink then white, the white part 20 dB or 10 dB below the pink: the result is the same either way
    auto programme = [&] (double whiteDb) {
        auto x = loud;
        const auto w = scaledToRmsDb (white, whiteDb);
        x.insert (x.end(), w.begin(), w.end());
        return analyse (x, fs);
    };
    const auto a = programme (-38.0), b = programme (-28.0);
    for (int i = 4; i <= BandGrid::indexForHz (16000.0); ++i)
        CHECK_NEAR (a[static_cast<size_t> (i)], b[static_cast<size_t> (i)], 0.3);

    // and the quiet half really does count: halfway between the pink (flat) and white (+9 dB over 1k..8k) shapes
    auto at = [] (const BandArray& x, double hz) { return x[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))]; };
    CHECK_NEAR (at (a, 8000) - at (a, 1000), 4.5, 1.5);
}

TEST (tonal_analyzer_gates_far_quieter_frames_relative_to_the_programme)
{
    const double fs = 48000;
    const size_t half = static_cast<size_t> (fs * 12);
    auto x = scaledToRmsDb (pinkNoise (half, 3), -20.0);
    const auto hiss = scaledToRmsDb (whiteNoise (half, 5), -75.0); // 55 dB below the programme, still above digital silence
    x.insert (x.end(), hiss.begin(), hiss.end());
    const auto got = analyse (x, fs);
    auto at = [&] (double hz) { return got[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))]; };
    CHECK_NEAR (at (8000) - at (1000), 0.0, 1.0); // would be ~4.5 dB if the hiss counted

    // the same programme 40 dB lower is gated identically (a fixed dBFS gate would let the hiss in)
    auto y = scaledToRmsDb (pinkNoise (half, 3), -60.0);
    const auto hiss2 = scaledToRmsDb (whiteNoise (half, 5), -115.0);
    y.insert (y.end(), hiss2.begin(), hiss2.end());
    const auto got2 = analyse (y, fs);
    for (int i = 0; i <= BandGrid::indexForHz (16000.0); ++i)
        CHECK_NEAR (got2[static_cast<size_t> (i)], got[static_cast<size_t> (i)], 0.05);
}

TEST (tonal_analyzer_low_bands_are_accurate)
{
    // Pink noise is flat on this grid; the lowest bands span only a few FFT bins, so this catches bin-count jitter.
    const double fs = 48000;
    const auto out = analyse (pinkNoise (static_cast<size_t> (fs * 60), 31), fs);
    for (int i = 0; i <= BandGrid::indexForHz (250.0); ++i)
        CHECK_NEAR (out[static_cast<size_t> (i)], 0.0, 1.0);
}

TEST (band_power_is_the_suites_measure)
{
    // pdsp::BandPower is also how Olympus' analyze_audio reads the bands.
    using Power = pdsp::BandPower;
    for (double fs : { 8000.0, 44100.0, 48000.0, 50000.0 })
        CHECK (Power::fftOrder (fs) == 14);
    for (double fs : { 50001.0, 88200.0, 96000.0, 100000.0 })
        CHECK (Power::fftOrder (fs) == 15);
    for (double fs : { 100001.0, 176400.0, 192000.0 })
        CHECK (Power::fftOrder (fs) == 16);

    // A power that rises by 1 a bin, on the suite's length and on one so short (47 Hz bins) that the low bands hold no bin at all: a band's mean is its
    // centre in bins, to the half bin that whole bins can be off, and its energy that mean times its true width.
    for (const auto& [fs, fftSize] : { std::pair<double, int> { 44100.0, 16384 }, { 48000.0, 16384 }, { 96000.0, 32768 }, { 192000.0, 65536 }, { 48000.0, 1024 } })
    {
        std::vector<float> flat (static_cast<size_t> (fftSize / 2 + 1), 1.0f), ramp (flat.size());
        for (size_t k = 0; k < ramp.size(); ++k)
            ramp[k] = static_cast<float> (k);
        Power power;
        power.prepare (fs, fftSize);
        std::array<double, BandGrid::kNum> ofFlat {}, ofRamp {};
        const double total = power.measure (flat, ofFlat);
        power.measure (ramp, ofRamp);
        const double binHz = fs / fftSize;
        double sum = 0.0;
        for (int b = 0; b < BandGrid::kNum; ++b)
        {
            const auto i = static_cast<size_t> (b);
            const double lo = BandGrid::lowEdgeHz (b) / binHz, hi = BandGrid::highEdgeHz (b) / binHz, centre = BandGrid::centreHz (b) / binHz;
            CHECK (power.carries (i));
            CHECK_NEAR (ofFlat[i] / (hi - lo), 1.0, 1e-6);
            const double mean = ofRamp[i] / (hi - lo);
            if (std::ceil (hi) - 1.0 < std::ceil (lo)) // no bin in the band: read between two, exact on a ramp
                CHECK_NEAR (mean, centre, 1e-4);
            else
                CHECK_NEAR (mean, 0.5 * (lo + hi), 0.5 + 1e-3);
            sum += ofFlat[i];
        }
        CHECK_NEAR (total / sum, 1.0, 1e-12);
    }

    // A band above the Nyquist frequency has the floor and no part in the total.
    std::vector<float> flat (8193, 1.0f);
    Power power;
    power.prepare (16000.0, 16384);
    std::array<double, BandGrid::kNum> e {};
    const double total = power.measure (flat, e);
    CHECK (power.carries (52) && ! power.carries (53)); // from 7.7 kHz, and from 8.6 kHz
    CHECK (e[53] == kPowerFloor && e[60] == kPowerFloor && Power::kNotCarried == kPowerFloor);
    CHECK_NEAR (total * 16000.0 / 16384.0, BandGrid::highEdgeHz (52) - BandGrid::lowEdgeHz (0), 0.01);
}

TEST (tonal_average_is_the_suites)
{
    // pdsp::TonalGate and pdsp::TonalAverage are also how Olympus' analyze_audio averages a song.
    using Gate = pdsp::TonalGate;
    CHECK (Gate::isSilent (dbToPower (-90.1)) && !Gate::isSilent (dbToPower (-89.9)) && Gate::isSilent (0.0));
    CHECK (Gate::hasMid (dbToPower (-54.9), dbToPower (-20.0)) && !Gate::hasMid (dbToPower (-55.1), dbToPower (-20.0)) && !Gate::hasMid (0.0, dbToPower (-20.0)));

    // A quiet intro counts: nothing louder came before it. The same level after the loud part does not.
    Gate gate;
    for (double db : { -60.0, -60.0, -60.0, -10.0, -10.0 })
        CHECK (gate.accepts (dbToPower (db), 0.0));
    CHECK (!gate.accepts (dbToPower (-60.0), 0.0));

    // A frame is judged by the mean from before it (its own weight would halve the mean and let the first of these in), and a
    // frame that does not count still feeds the mean: 36 dB down is under the gate once, and 33 dB below the mean of the two.
    gate.reset();
    CHECK (gate.accepts (1.0, 0.0));
    CHECK (!gate.accepts (dbToPower (-36.0), 0.0));
    CHECK (gate.accepts (dbToPower (-36.0), 0.0));

    // Each frame has the same weight whatever its power, until the smoothing weight is the larger one.
    pdsp::BandPower bands;
    bands.prepare (16000.0, 16384); // carries the bands 0 to 52
    std::array<double, BandGrid::kNum> low {}, high {};
    low[10] = 3.0;
    low[20] = 1.0;
    high[20] = 0.001;
    pdsp::TonalAverage all, recent;
    for (auto* a : { &all, &recent })
    {
        const double smoothing = a == &all ? 0.0 : 0.5;
        a->add (bands, low, 4.0, smoothing);
        a->add (bands, high, 0.001, smoothing);
        a->add (bands, high, 0.0, smoothing); // no power, no shape
        a->add (bands, high, 0.001, smoothing);
        CHECK (a->frames() == 3);
        CHECK (a->shares()[60] == pdsp::BandPower::kNotCarried);
    }
    CHECK_NEAR (all.shares()[10], 0.25, 1e-12); // (0.75 + 0 + 0) / 3
    CHECK_NEAR (all.shares()[20], 0.75, 1e-12); // (0.25 + 1 + 1) / 3
    CHECK_NEAR (recent.shares()[10], 0.1875, 1e-12); // halved twice
    all.reset();
    CHECK (all.frames() == 0 && all.shares()[10] == 0.0);
}

TEST (tonal_analyzer_takes_no_curve_from_the_rounding_of_an_out_of_phase_file)
{
    const double fs = 48000;
    const auto pink = pinkNoise (static_cast<size_t> (fs * 6), 3);
    std::vector<float> l (pink.size()), r (pink.size());
    for (size_t i = 0; i < pink.size(); ++i) // both channels rounded down to 16 bits: half a step is left in the middle
    {
        l[i] = std::floor (pink[i] * 32768.0f) / 32768.0f;
        r[i] = std::floor (-pink[i] * 32768.0f) / 32768.0f;
    }
    TonalAnalyzer a;
    analyseWhole (a, l, r, fs);
    CHECK (!a.hasData());
    CHECK (a.hasMonoFoldData()); // what the mono sum loses is still measured
    BandArray fold {};
    a.readMonoFoldDb (fold);
    CHECK (fold[static_cast<size_t> (std::lround (BandGrid::indexForHz (1000.0)))] < -35.0f);

    // a mid 30 dB below the frame is one: 20 log10 (0.0316)
    for (size_t i = 0; i < pink.size(); ++i)
    {
        l[i] = pink[i] * 1.0316f;
        r[i] = -pink[i] * 0.9684f;
    }
    analyseWhole (a, l, r, fs);
    CHECK (a.hasData());
}

TEST (tonal_analyzer_says_no_mid_only_when_none_is_coming)
{
    // A song that opens out of phase for `seconds` and then has a mid: is it ever called one without a mid?
    const double fs = 48000;
    const auto everNoMid = [&] (double seconds) {
        const auto pink = pinkNoise (static_cast<size_t> (fs * 4), 3);
        std::vector<float> r (pink);
        for (size_t i = 0; i < static_cast<size_t> (seconds * fs); ++i)
            r[i] = -r[i];
        TonalAnalyzer a;
        a.prepare (fs);
        a.setAveragingSeconds (0.0f);
        bool said = false;
        for (size_t pos = 0; pos + 2048 <= pink.size(); pos += 2048)
        {
            a.process (pink.data() + pos, r.data() + pos, 2048);
            said = said || a.hasNoMid();
        }
        a.requestReset();
        a.pump();
        CHECK (!a.hasNoMid());
        return said;
    };
    CHECK (!everNoMid (0.0));
    CHECK (!everNoMid (0.5));
    CHECK (everNoMid (4.0));
}

TEST (stereo_scope_correlation_and_samples)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 3);
    const auto a = whiteNoise (n, 1), b = whiteNoise (n, 2);
    auto feed = [&] (StereoScope& s, const std::vector<float>& l, const std::vector<float>& r) {
        for (size_t pos = 0; pos < n; pos += 480)
            s.push (l.data() + pos, r.data() + pos, static_cast<int>(std::min<size_t> (480, n - pos)));
    };
    std::vector<float> neg (n);
    for (size_t i = 0; i < n; ++i)
        neg[i] = -a[i];

    StereoScope s;
    s.prepare (fs);
    CHECK (!s.hasData());
    feed (s, a, a);
    CHECK (s.hasData());
    CHECK_NEAR (s.correlation(), 1.0, 5e-3);
    feed (s, a, neg);
    CHECK_NEAR (s.correlation(), -1.0, 5e-3);
    feed (s, a, b);
    CHECK_NEAR (s.correlation(), 0.0, 0.15);

    // silence keeps the last value instead of dividing by zero
    const std::vector<float> zero (n, 0.0f);
    const float before = s.correlation();
    feed (s, zero, zero);
    CHECK_NEAR (s.correlation(), before, 1e-3);

    s.requestReset();
    float l1[4] = { 1, 2, 3, 4 }, r1[4] = { -1, -2, -3, -4 };
    s.push (l1, r1, 4);
    CHECK (!s.hasData() || s.correlation() < -0.9f); // reset applied, only the new block counts

    // newest samples, oldest first, and only as many as exist since prepare
    StereoScope t;
    t.prepare (fs);
    float lo[8] = {}, ro[8] = {};
    CHECK (t.copyRecent (lo, ro, 8) == 0);
    t.push (l1, r1, 4);
    CHECK (t.copyRecent (lo, ro, 8) == 4);
    CHECK (lo[0] == 1.0f && lo[3] == 4.0f && ro[3] == -4.0f);
    CHECK (t.copyRecent (lo, ro, 2) == 2);
    CHECK (lo[0] == 3.0f && lo[1] == 4.0f);

    float x = 0, y = 0;
    StereoScope::toXY (1.0f, 1.0f, x, y); // mono: vertical
    CHECK_NEAR (x, 0.0, 1e-6);
    CHECK (y > 1.4f);
    StereoScope::toXY (1.0f, 0.0f, x, y); // left only: up-left
    CHECK (x < 0.0f && y > 0.0f);
    StereoScope::toXY (0.0f, 1.0f, x, y);
    CHECK (x > 0.0f && y > 0.0f);
}

TEST (tonal_analyzer_cost_per_frame)
{
    TonalAnalyzer a;
    a.prepare (48000);
    auto noise = whiteNoise (48000 * 3, 11);
    // The processor time of the quickest of five runs: what else the machine is doing makes a run slower, never quicker.
    double ms = 1.0e9;
    for (int run = 0; run < 5; ++run)
    {
        const auto t0 = std::clock();
        for (size_t pos = 0; pos < noise.size(); pos += 128)
            a.process (noise.data() + pos, noise.data() + pos, 128);
        ms = std::min (ms, 1000.0 * static_cast<double> (std::clock() - t0) / CLOCKS_PER_SEC);
    }
    std::printf ("  (3 s of audio analysed in %.1f ms; ~%.2f ms per 4096-sample frame)\n", ms, ms / (3.0 * 48000 / 4096));
    CHECK (ms < 3000.0 * 0.05); // < 5% realtime
}

// The shared transform (pdsp::Fft) has two forms, and scales neither: Apollo, Hephaestus and the stretcher use the double and the complex one.
TEST (fft_complex_form_agrees_and_inverts_unscaled)
{
    std::mt19937 rng (22);
    std::uniform_real_distribution<double> d (-1.0, 1.0);
    for (int n : { 1, 2, 8, 1024 })
    {
        const size_t size = static_cast<size_t> (n);
        std::vector<std::complex<double>> x (size);
        std::vector<double> re (size), im (size);
        for (size_t i = 0; i < size; ++i)
        {
            x[i] = { d (rng), d (rng) };
            re[i] = x[i].real();
            im[i] = x[i].imag();
        }
        const auto original = x;
        const pdsp::Fft<double> fft (n);
        fft.transform (re.data(), im.data());
        fft.transform (x.data(), false);
        double apart = 0.0, back = 0.0;
        for (size_t i = 0; i < size; ++i)
            apart = std::max (apart, std::abs (x[i] - std::complex<double> (re[i], im[i])));
        fft.transform (x.data(), true);
        for (size_t i = 0; i < size; ++i)
            back = std::max (back, std::abs (x[i] / static_cast<double> (n) - original[i]));
        CHECK (apart < 1.0e-10);
        CHECK (back < 1.0e-12);
    }
}

TEST (hann_window_is_periodic_and_sums_to_a_constant)
{
    const int n = 64, hop = n / 4;
    const auto w = pdsp::hannWindow<double> (n);
    CHECK (w[0] == 0.0 && std::fabs (w[static_cast<size_t> (n / 2)] - 1.0) < 1.0e-12);
    for (int i = 0; i < hop; ++i)
    {
        double sum = 0.0;
        for (int k = 0; k < 4; ++k)
            sum += w[static_cast<size_t> (i + k * hop)];
        CHECK (std::fabs (sum - 2.0) < 1.0e-12); // the symmetric window does not
    }
}

TEST (fft_real_and_complex_match_naive_dft)
{
    std::mt19937 rng (21);
    std::uniform_real_distribution<float> d (-1.0f, 1.0f);
    for (int n : { 8, 64, 1024 })
    {
        std::vector<float> x (static_cast<size_t> (n)), im (static_cast<size_t> (n));
        for (auto& v : x)
            v = d (rng);
        for (auto& v : im)
            v = d (rng);

        // complex transform
        std::vector<float> cr = x, ci = im;
        FFT (n).transform (cr.data(), ci.data());
        // real transform
        std::vector<float> rr (static_cast<size_t> (n / 2 + 1)), ri (rr.size()), pw (rr.size());
        RealFFT rf (n);
        rf.forward (x.data(), rr.data(), ri.data());
        rf.powerSpectrum (x.data(), pw.data(), 2.0f);

        double worstC = 0.0, worstR = 0.0, worstP = 0.0;
        for (int k = 0; k <= n / 2; ++k)
        {
            double xr = 0, xi = 0, yr = 0, yi = 0;
            for (int t = 0; t < n; ++t)
            {
                const double a = -2.0 * kPi * k * t / n, c = std::cos (a), sn = std::sin (a);
                xr += x[static_cast<size_t> (t)] * c;
                xi += x[static_cast<size_t> (t)] * sn;
                yr += x[static_cast<size_t> (t)] * c - im[static_cast<size_t> (t)] * sn;
                yi += x[static_cast<size_t> (t)] * sn + im[static_cast<size_t> (t)] * c;
            }
            worstC = std::max (worstC, std::abs (yr - cr[static_cast<size_t> (k)]) + std::abs (yi - ci[static_cast<size_t> (k)]));
            worstR = std::max (worstR, std::abs (xr - rr[static_cast<size_t> (k)]) + std::abs (xi - ri[static_cast<size_t> (k)]));
            worstP = std::max (worstP, std::abs (2.0 * (xr * xr + xi * xi) - pw[static_cast<size_t> (k)]));
        }
        const double tol = 1.0e-5 * n;
        CHECK (worstC < tol);
        CHECK (worstR < tol);
        CHECK (worstP < tol * n);
    }
}

TEST (tonal_analyzer_threaded_api_matches_process_and_survives_backlog)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 12);
    const auto pink = pinkNoise (n, 9);
    BandArray ref {}, got {};

    TonalAnalyzer a;
    a.prepare (fs);
    a.setAveragingSeconds (0.0f);
    for (size_t pos = 0; pos < n; pos += 128)
        a.process (pink.data() + pos, pink.data() + pos, static_cast<int> (std::min<size_t> (128, n - pos)));
    CHECK (a.hasData());
    a.readNormalisedDb (ref);

    // push() in odd-sized blocks, pump() only now and then (wraps the ring several times, never overflows it)
    TonalAnalyzer b;
    b.prepare (fs);
    b.setAveragingSeconds (0.0f);
    int blocks = 0;
    for (size_t pos = 0; pos < n; pos += 1531, ++blocks)
    {
        const int c = static_cast<int> (std::min<size_t> (1531, n - pos));
        b.push (pink.data() + pos, pink.data() + pos, c);
        if (blocks % 20 == 0)
            b.pump();
    }
    b.pump();
    CHECK (b.hasData());
    b.readNormalisedDb (got);
    for (size_t i = 0; i < ref.size(); ++i)
        CHECK_NEAR (got[i], ref[i], 1.0e-3);

    // a worker that never keeps up skips frames but must still produce a sensible curve
    TonalAnalyzer c;
    c.prepare (fs);
    c.setAveragingSeconds (0.0f);
    for (size_t pos = 0; pos < n; pos += 512)
        c.push (pink.data() + pos, pink.data() + pos, static_cast<int> (std::min<size_t> (512, n - pos)));
    c.pump();
    CHECK (c.hasData());
    c.readNormalisedDb (got);
    for (double hz : { 125.0, 1000.0, 8000.0 })
        CHECK_NEAR (got[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))], 0.0, 1.5);

    // reset discards earlier audio and is applied by pump()
    c.requestReset();
    c.pump();
    CHECK (!c.hasData());
    c.push (pink.data(), pink.data(), 8192);
    c.pump();
    CHECK (!c.hasData()); // less than one frame since the reset
}
