// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks target curves, the equaliser fit and the mastering engine.
#include "../support.h"

TEST_FILE (targetEngine)

TEST (band_grid_is_the_suites)
{
    // pdsp::BandGrid is also Iris' and Olympus', and saved curves (.themiscurve, Iris' reference) hold one number per band of it.
    using Grid = pdsp::BandGrid;
    CHECK (Grid::kNum == 61);
    CHECK_NEAR (Grid::centreHz (0), 20.0, 1e-9);
    CHECK_NEAR (Grid::centreHz (6), 40.0, 1e-9); // six bands to an octave
    CHECK_NEAR (Grid::centreHz (60), 20480.0, 1e-6);
    for (int i = 0; i < Grid::kNum; ++i)
    {
        CHECK_NEAR (Grid::highEdgeHz (i), Grid::lowEdgeHz (i + 1), 1e-6); // no gap and no overlap
        CHECK_NEAR (Grid::lowEdgeHz (i) * Grid::highEdgeHz (i), Grid::centreHz (i) * Grid::centreHz (i), 1e-3);
        CHECK (Grid::inAnchor (i) == (i >= 20 && i <= 47)); // the bands centred in 200 Hz to 5 kHz
    }
    // Themis' own struct adds to the grid and hides nothing of it.
    CHECK (BandGrid::kNum == Grid::kNum && &BandGrid::centreHz == &Grid::centreHz && &BandGrid::lowEdgeHz == &Grid::lowEdgeHz && &BandGrid::highEdgeHz == &Grid::highEdgeHz);
    CHECK (&BandGrid::kPerOctave == &Grid::kPerOctave && &BandGrid::kF0 == &Grid::kF0 && &BandGrid::kAnchorLoHz == &Grid::kAnchorLoHz && &BandGrid::kAnchorHiHz == &Grid::kAnchorHiHz);
}

TEST (built_in_curves_are_the_suites_in_their_saved_order)
{
    // pdsp::tonalTargets is also what Olympus judges by. A saved session holds a curve's index, and Custom's is the number of curves.
    struct Known
    {
        const char* name;
        double at[4]; // the median at 20 Hz, 63 Hz, 640 Hz and 20 kHz
        double medianSum, widthSum; // over all bands: any anchor that moves shows here
    };
    const Known known[] = {
        { "Flat (pink)", { 0.000, 0.000, 0.000, 0.000 }, 0.000, 183.000 },
        { "Modern Pop / Streaming", { -12.873, 2.766, 0.864, -18.873 }, -117.980, 156.162 },
        { "Hip-Hop / Trap", { -8.491, 6.799, 0.641, -17.491 }, -41.303, 156.162 },
        { "EDM / Club", { -10.970, 5.391, 0.125, -16.970 }, -52.011, 156.162 },
        { "Rock", { -15.731, 0.479, 0.412, -19.731 }, -159.196, 156.162 },
        { "Acoustic / Jazz", { -19.290, -2.371, 0.947, -21.290 }, -229.753, 156.162 },
        { "Orchestral", { -16.698, -0.349, 1.134, -24.698 }, -208.469, 156.162 },
    };
    const auto& own = TargetCurve::builtIns();
    const auto& suite = pdsp::tonalTargets();
    CHECK (own.size() == std::size (known) && suite.size() == std::size (known));
    for (size_t k = 0; k < std::min (own.size(), std::size (known)); ++k)
    {
        CHECK (own[k].name == known[k].name && own[k].medianDb == suite[k].medianDb && own[k].halfWidthDb == suite[k].halfWidthDb);
        const size_t bands[] = { 0, 10, 30, 60 };
        for (size_t b = 0; b < std::size (bands); ++b)
            CHECK_NEAR (own[k].medianDb[bands[b]], known[k].at[b], 0.002);
        double median = 0.0, width = 0.0;
        for (size_t b = 0; b < own[k].medianDb.size(); ++b)
        {
            median += own[k].medianDb[b];
            width += own[k].halfWidthDb[b];
        }
        CHECK_NEAR (median, known[k].medianSum, 0.01);
        CHECK_NEAR (width, known[k].widthSum, 0.01);
    }
}

TEST (closest_built_in_is_the_one_whose_shape_the_curve_has)
{
    // Each built-in plus a level offset (either sign) is nearest to itself at distance ~0: the mean offset is removed.
    const auto& built = TargetCurve::builtIns();
    for (size_t k = 0; k < built.size(); ++k)
        for (float offset : { -7.5f, 0.0f, 4.0f })
        {
            BandArray measured {};
            for (int i = 0; i < BandGrid::kNum; ++i)
                measured[static_cast<size_t> (i)] = built[k].medianDb[static_cast<size_t> (i)] + offset;
            float distance = -1.0f;
            const size_t picked = TargetCurve::nearestBuiltIn (measured, 48000.0, &distance);
            CHECK (picked == k && distance < 1.0e-3f);
        }

    // A curve between two built-ins picks the nearer one (a tilt towards Hip-Hop, away from Acoustic).
    BandArray between {};
    for (int i = 0; i < BandGrid::kNum; ++i)
        between[static_cast<size_t> (i)] = built[2].medianDb[static_cast<size_t> (i)] * 0.9f + built[6].medianDb[static_cast<size_t> (i)] * 0.1f;
    CHECK (TargetCurve::nearestBuiltIn (between, 48000.0) == 2);

    // Ties are deterministic: the first curve in the list wins, whatever the others are.
    const auto flat = TargetCurve::fromAnchors ("Flat", { { 20, 0 }, { 20000, 0 } }, { { 20, 3 }, { 20000, 3 } });
    auto shifted = flat;
    for (auto& v : shifted.medianDb)
        v += 2.0f; // the same shape at another level: an exact tie
    BandArray flatMeasured {};
    for (auto& v : flatMeasured)
        v = 1.0f;
    const std::vector<TargetCurve> tied = { shifted, flat, flat };
    float tieDistance = -1.0f;
    CHECK (TargetCurve::nearest (flatMeasured, tied, 48000.0, &tieDistance) == 0 && tieDistance < 1.0e-3f);
    CHECK (TargetCurve::nearest (flatMeasured, { flat, shifted }, 48000.0) == 0);

    // Only the bands the sample rate carries count: at 22.05 kHz the bands above ~10 kHz are not measured, so a
    // difference there must not move the answer.
    BandArray lowRate = built[1].medianDb;
    for (int i = 0; i < BandGrid::kNum; ++i)
        if (BandGrid::centreHz (i) > BandGrid::usableMaxHz (22050.0))
            lowRate[static_cast<size_t> (i)] += 30.0f;
    CHECK (TargetCurve::distanceDb (lowRate, built[1], 22050.0) < 1.0e-3f);
    CHECK (TargetCurve::distanceDb (lowRate, built[1], 48000.0) > 3.0f);
}

TEST (target_curve_json_roundtrip_and_tracks)
{
    const auto& built = TargetCurve::builtIns();
    CHECK (built.size() >= 6);
    for (const auto& c : built)
    {
        // normalised to 0 dB mean over the anchor region
        double s = 0;
        int cnt = 0;
        for (int i = 0; i < BandGrid::kNum; ++i)
            if (BandGrid::centreHz (i) >= 200 && BandGrid::centreHz (i) <= 5000)
            {
                s += c.medianDb[static_cast<size_t> (i)];
                ++cnt;
            }
        CHECK_NEAR (s / cnt, 0.0, 0.3);
        TargetCurve back;
        CHECK (TargetCurve::fromJson (c.toJson(), back));
        CHECK (back.name == c.name);
        for (size_t i = 0; i < c.medianDb.size(); ++i)
        {
            CHECK_NEAR (back.medianDb[i], c.medianDb[i], 0.001);
            CHECK_NEAR (back.halfWidthDb[i], c.halfWidthDb[i], 0.001);
        }
    }
    {
        // A host may run with a comma-decimal global locale: what is saved there reads back the same.
        struct Comma : std::numpunct<char>
        {
            char do_decimal_point() const override { return ','; }
        };
        const std::string plain = built[1].toJson();
        const auto before = std::locale::global (std::locale (std::locale::classic(), new Comma));
        const std::string there = built[1].toJson();
        TargetCurve back;
        const bool read = TargetCurve::fromJson (there, back);
        std::locale::global (before);
        CHECK (there == plain);
        CHECK (read);
    }
    for (const float width : { 0.0f, 0.0004f, -2.0f, 1.0e6f })
    {
        TargetCurve odd = built[1], back;
        odd.halfWidthDb[7] = width;
        CHECK (! TargetCurve::fromJson (odd.toJson(), back));
    }
    {
        TargetCurve odd = built[1], back;
        odd.medianDb[7] = -1.0e6f;
        CHECK (! TargetCurve::fromJson (odd.toJson(), back));
    }
    TargetCurve junk;
    CHECK (!TargetCurve::fromJson ("{\"hello\":1}", junk));
    CHECK (!TargetCurve::fromJson ("{\"themisCurve\":1,\"median\":[1,2,3],\"width\":[1]}", junk));

    BandArray a {}, b {};
    for (size_t i = 0; i < a.size(); ++i)
    {
        a[i] = 1.0f;
        b[i] = -1.0f;
    }
    const auto avg = TargetCurve::fromTracks ("two", { a, b });
    CHECK_NEAR (avg.medianDb[30], 0.0, 0.01);
    CHECK (avg.halfWidthDb[30] >= 1.5f);

    // A low-sample-rate reference has no data above its Nyquist: that must not leak into the curve.
    BandArray lowRate {};
    for (size_t i = 0; i < lowRate.size(); ++i)
        lowRate[i] = i < 56 ? 3.0f : -195.0f;
    const auto lr = TargetCurve::fromTracks ("lowrate", { lowRate });
    for (size_t i = 0; i < lr.medianDb.size(); ++i)
        CHECK_NEAR (lr.medianDb[i], 0.0, 0.01); // flat input, extended flat, normalised to 0
    // Mixed with a full-bandwidth track, the empty bands take their statistics from that track alone.
    BandArray full {};
    full.fill (3.0f);
    full[58] = 9.0f;
    const auto mixed = TargetCurve::fromTracks ("mixed", { lowRate, full }, 1.5f, 2.0f);
    for (size_t i = 0; i < mixed.medianDb.size(); ++i)
        CHECK (mixed.medianDb[i] > -10.0f);
    CHECK (mixed.medianDb[59] > mixed.medianDb[40]);
}

TEST (eq_fit_reduces_error)
{
    const double fs = 48000;
    const auto target = TargetCurve::builtIns()[1];

    // Pretend the mix is the target "broken" by a known EQ: +4 dB bump at 2.5 kHz, -3 dB low shelf, -2 dB air.
    std::array<EqBandParams, MasteringEq::kNumBands> broken {};
    for (auto& b : broken)
        b.enabled = false;
    broken[1] = { true, 90.0f, -3.0f, 0.7071f, EqTarget::Stereo };
    broken[3] = { true, 2500.0f, 4.0f, 1.0f, EqTarget::Stereo };
    broken[5] = { true, 9000.0f, -2.0f, 0.7071f, EqTarget::Stereo };
    BandArray measured {};
    for (int i = 0; i < BandGrid::kNum; ++i)
        measured[static_cast<size_t> (i)] = target.medianDb[static_cast<size_t> (i)]
                                            + static_cast<float> (MasteringEq::responseDb (broken, fs, BandGrid::centreHz (i)));
    normaliseAnchor (measured);

    const auto fit = fitEqToTarget (measured, target, fs, 1.0f, 8.0f);
    std::printf ("  residual rms %.2f dB -> %.2f dB\n", fit.residualRmsBefore, fit.residualRmsAfter);
    CHECK (fit.residualRmsAfter < fit.residualRmsBefore * 0.45);

    // Applying the fit to the measured curve lands closer to the target than before.
    BandArray corrected = measured;
    for (int i = 0; i < BandGrid::kNum; ++i)
        corrected[static_cast<size_t> (i)] += static_cast<float> (MasteringEq::responseDb (fit.bands, fs, BandGrid::centreHz (i)));
    normaliseAnchor (corrected);
    double before = 0, after = 0;
    for (size_t i = 0; i < measured.size(); ++i)
    {
        before += std::pow (measured[i] - target.medianDb[i], 2);
        after += std::pow (corrected[i] - target.medianDb[i], 2);
    }
    std::printf ("  squared error vs target: %.1f -> %.1f\n", before, after);
    CHECK (after < before * 0.35);
}

TEST (engine_latency_bypass_ceiling_and_ab)
{
    const double fs = 48000;
    const int block = 256;

    EngineParams neutral;
    neutral.limOn = false;
    neutral.eqOn = false;
    for (auto& b : neutral.eq)
        b.enabled = false;

    auto runEngine = [&] (const EngineParams& p, const std::vector<float>& in, std::vector<float>& outL, Engine& e) {
        e.setParams (p);
        outL = in;
        std::vector<float> r = in;
        for (size_t pos = 0; pos < in.size(); pos += block)
        {
            const int n = static_cast<int> (std::min<size_t> (block, in.size() - pos));
            e.process (outL.data() + pos, r.data() + pos, n);
        }
    };

    // 1) neutral settings are a pure delay of latencySamples()
    {
        Engine e;
        e.prepare (fs, block);
        e.setParams (neutral);
        e.reset();
        auto in = whiteNoise (48000, 21, 0.3f);
        std::vector<float> out;
        runEngine (neutral, in, out, e);
        const size_t D = static_cast<size_t> (e.latencySamples());
        double err = 0;
        for (size_t i = D; i < in.size(); ++i)
            err = std::max (err, static_cast<double> (std::abs (out[i] - in[i - D])));
        CHECK (err < 1e-6);
    }

    // 2) full chain keeps true peak under the ceiling on a hot, EQ-boosted signal
    {
        Engine e;
        EngineParams p = neutral;
        p.eqOn = true;
        p.eq[2] = { true, 120.0f, 5.0f, 0.8f, EqTarget::Stereo };
        p.limOn = true;
        p.lim.driveDb = 9.0f;
        p.lim.ceilingDb = -1.0f;
        e.prepare (fs, block);
        e.setParams (p);
        e.reset();
        auto in = pinkNoise (48000 * 6, 4, 0.5f);
        std::vector<float> out;
        runEngine (p, in, out, e);
        CHECK (e.meters().truePeakDb < -1.0f + 0.4f);
        CHECK (e.meters().limiterGrDb < -0.5f);
        CHECK (e.meters().momentaryLufs > -30.0f);
    }

    // 3) hearOriginal returns the (delayed) input, level-matched to the processed loudness
    {
        Engine e;
        EngineParams p = neutral;
        p.outGainDb = 6.0f; // processed is 6 dB louder than the original
        e.prepare (fs, block);
        e.setParams (p);
        e.reset();
        auto in = pinkNoise (48000 * 20, 9, 0.2f);
        std::vector<float> out;
        runEngine (p, in, out, e); // lets the match gain converge
        CHECK_NEAR (e.meters().abMatchDb, 6.0, 0.4);

        EngineParams ab = p;
        ab.hearOriginal = true;
        auto tail = pinkNoise (48000 * 3, 10, 0.2f);
        std::vector<float> out2;
        runEngine (ab, tail, out2, e);
        const double outDb = rmsDb (out2, 96000, out2.size()), inDb = rmsDb (tail, 96000, tail.size());
        CHECK_NEAR (outDb - inDb, e.meters().abMatchDb, 0.3);
    }
}
