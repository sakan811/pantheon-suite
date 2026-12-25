// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks the mono fold, the device profiles, the translation report and the shared averaging helpers.
#include "../support.h"

TEST_FILE (translation)

// ---- mono fold + device translation --------------------------------------------------------------
static BandArray analyseFold (const std::vector<float>& l, const std::vector<float>& r, double fs)
{
    TonalAnalyzer a;
    analyseWhole (a, l, r, fs);
    CHECK (a.hasMonoFoldData());
    BandArray fold {};
    a.readMonoFoldDb (fold);
    return fold;
}

static double foldAt (const BandArray& f, double hz) { return f[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))]; }

TEST (mono_fold_follows_channel_relationship)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const auto a = pinkNoise (n, 3), b = pinkNoise (n, 4);
    std::vector<float> inverted (n), silent (n, 0.0f);
    for (size_t i = 0; i < n; ++i)
        inverted[i] = -a[i];

    const auto mono = analyseFold (a, a, fs), wide = analyseFold (a, b, fs), oneSided = analyseFold (a, silent, fs),
               opposed = analyseFold (a, inverted, fs);
    for (double hz : { 63.0, 250.0, 1000.0, 4000.0, 12000.0 })
    {
        CHECK_NEAR (foldAt (mono, hz), 0.0, 0.05);       // nothing lost
        CHECK_NEAR (foldAt (wide, hz), -3.0, 1.0);       // uncorrelated: half the power survives
        CHECK_NEAR (foldAt (oneSided, hz), -3.0, 0.05);  // one channel only: the same
        CHECK (foldAt (opposed, hz) < -30.0);            // cancels
    }
}

TEST (mono_fold_is_level_independent_and_resolves_frequency)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 12);
    // Pink noise common to both channels, a 100 Hz tone in phase, a 4 kHz tone in opposite phase.
    auto l = pinkNoise (n, 5, 0.05f);
    auto r = l;
    const auto low = sine (fs, 100, -10, 12.0), high = sine (fs, 4000, -10, 12.0);
    for (size_t i = 0; i < n; ++i)
    {
        l[i] += low[i] + high[i];
        r[i] += low[i] - high[i];
    }
    const auto fold = analyseFold (l, r, fs);
    CHECK_NEAR (foldAt (fold, 100), 0.0, 0.5);
    CHECK (foldAt (fold, 4000) < -10.0);

    auto quiet = [&] (std::vector<float> v) {
        for (auto& x : v)
            x *= 0.001f;
        return v;
    };
    const auto fold2 = analyseFold (quiet (l), quiet (r), fs);
    for (int i = 0; i <= BandGrid::indexForHz (16000.0); ++i)
        CHECK_NEAR (fold2[static_cast<size_t> (i)], fold[static_cast<size_t> (i)], 0.05);
}

TEST (mono_fold_resets_and_is_zero_without_data)
{
    const double fs = 48000;
    const auto a = pinkNoise (static_cast<size_t> (fs * 6), 3), b = pinkNoise (a.size(), 4);
    TonalAnalyzer t;
    t.prepare (fs);
    CHECK (!t.hasMonoFoldData());
    t.process (a.data(), b.data(), static_cast<int> (a.size()));
    CHECK (t.hasMonoFoldData());
    t.requestReset();
    t.process (a.data(), b.data(), 1024);
    CHECK (!t.hasMonoFoldData());
    BandArray fold {};
    t.readMonoFoldDb (fold);
    for (float v : fold)
        CHECK (v == 0.0f);
}

TEST (device_profiles_have_plausible_responses)
{
    const auto& devices = DeviceProfile::builtIns();
    CHECK (devices.size() >= 5);
    for (const auto& d : devices)
    {
        // roll-off below the bass limit, nearly passband in the mids
        CHECK (d.responseDbAt (20.0) < d.responseDbAt (1000.0) - 6.0);
        CHECK (std::abs (d.responseDbAt (1000.0)) < 6.0);
        double lo = 0, hi = 0;
        d.usableRangeHz (translation::kRangeFloorDb, lo, hi);
        CHECK (lo >= 20.0 && lo < 1000.0 && hi > 5000.0);
    }
    const DeviceProfile& phone = devices[0];
    CHECK (phone.name == "Phone speaker");
    CHECK (phone.responseDbAt (100.0) < -20.0);
    CHECK_NEAR (phone.responseDbAt (450.0), -3.0 + phone.bumps[0].gainDb * std::exp (-0.5 * std::pow (std::log2 (450.0 / 2500.0) / 0.8, 2.0)), 0.1);
    // a bigger speaker reaches lower than a phone
    double phoneLo = 0, phoneHi = 0, monLo = 0, monHi = 0;
    phone.usableRangeHz (translation::kRangeFloorDb, phoneLo, phoneHi);
    DeviceProfile::builtIns().back().usableRangeHz (translation::kRangeFloorDb, monLo, monHi);
    CHECK (monLo < phoneLo);
    // the car profile has a bass lift
    const DeviceProfile* car = nullptr;
    for (const auto& d : devices)
        if (d.name == "Car")
            car = &d;
    CHECK (car != nullptr && car->responseDbAt (60.0) > 2.0);
}

TEST (translation_report_flags_bass_heavy_and_wide_low_end)
{
    const auto target = TargetCurve::builtIns().front();
    const DeviceProfile& phone = DeviceProfile::builtIns().front();

    // the track equals the target: no extra loss
    auto same = analyseTranslation (target.medianDb, nullptr, target, &phone);
    CHECK (same.haveDevice && !same.haveFold);
    CHECK_NEAR (same.extraLossDb, 0.0, 1.0e-4);
    CHECK (same.deviceChangeDb < -1.0); // a phone drops the energy below ~450 Hz
    CHECK (same.deviceLevel == Level::good);

    // +8 dB below 150 Hz: a phone loses much more of this one
    BandArray heavy = target.medianDb;
    for (int i = 0; i < BandGrid::kNum; ++i)
        if (BandGrid::centreHz (i) < 150.0)
            heavy[static_cast<size_t> (i)] += 8.0f;
    const auto bass = analyseTranslation (heavy, nullptr, target, &phone);
    CHECK (bass.extraLossDb > translation::kDeviceBadDb);
    CHECK (bass.deviceLevel == Level::bad);
    // ... a monitor that reaches down to 55 Hz copes much better, and earbuds with a bass lift are unaffected
    const auto onMonitors = analyseTranslation (heavy, nullptr, target, &DeviceProfile::builtIns().back());
    CHECK (onMonitors.extraLossDb < bass.extraLossDb * 0.5f);
    const auto onEarbuds = analyseTranslation (heavy, nullptr, target, &DeviceProfile::builtIns()[2]);
    CHECK (std::abs (onEarbuds.extraLossDb) < 0.5f);

    // overall mono loss of a uniform -3 dB fold, and a low end that cancels while the rest is mono
    BandArray fold {};
    fold.fill (-3.0f);
    auto wide = analyseTranslation (target.medianDb, &fold, target, nullptr);
    CHECK (wide.haveFold && !wide.haveDevice);
    CHECK_NEAR (wide.monoLossDb, 3.0, 0.01);
    CHECK_NEAR (wide.lowMonoLossDb, 3.0, 0.01);
    CHECK (wide.monoLevel == Level::warn && wide.lowMonoLevel == Level::bad);

    fold.fill (0.0f);
    for (int i = 0; i < BandGrid::kNum; ++i)
        if (BandGrid::centreHz (i) < 100.0)
            fold[static_cast<size_t> (i)] = -10.0f;
    fold[static_cast<size_t> (std::lround (BandGrid::indexForHz (60.0)))] = -20.0f;
    const auto cancel = analyseTranslation (target.medianDb, &fold, target, nullptr);
    CHECK (cancel.lowMonoLossDb > translation::kLowMonoBadDb);
    CHECK (cancel.lowMonoLevel == Level::bad);
    CHECK (cancel.monoLossDb < cancel.lowMonoLossDb);
    CHECK (cancel.worstBand == static_cast<int> (std::lround (BandGrid::indexForHz (60.0))));
    CHECK_NEAR (cancel.worstBandLossDb, 20.0, 1.0e-4);

    // a band that cancels completely has almost no mid left, and is still the worst one: the floor is on mid + side
    {
        BandArray mid = target.medianDb, cancelFold {};
        cancelFold.fill (-3.0f);
        const auto b = static_cast<size_t> (std::lround (BandGrid::indexForHz (1000.0)));
        mid[b] = -45.0f;         // the mid of that band, 45 dB under its neighbours' ...
        cancelFold[b] = -45.0f;  // ... because nearly all of its power is side
        const auto gone = analyseTranslation (mid, &cancelFold, target, nullptr);
        CHECK (gone.worstBand == static_cast<int> (b));
        CHECK_NEAR (gone.worstBandLossDb, 45.0, 1.0e-4);
        // a band that is simply quiet (mid + side under the floor) is still ignored
        BandArray quiet = target.medianDb, quietFold {};
        quietFold.fill (-3.0f);
        quiet[b] = -45.0f;
        quietFold[b] = -10.0f; // -45 + 10 = -35 dB: under the floor, though its loss (10 dB) is the largest
        CHECK (analyseTranslation (quiet, &quietFold, target, nullptr).worstBand != static_cast<int> (b));
    }

    // single-band verdicts: bass is held to a tighter limit than the highs
    CHECK (translation::bandMonoLevel (0, 2.0f) == Level::warn);
    CHECK (translation::bandMonoLevel (40, 2.0f) == Level::good);
    CHECK (translation::bandMonoLevel (40, 7.0f) == Level::bad);

    // bands the signal does not contain (above Nyquist) are ignored
    BandArray lowRate = target.medianDb;
    for (int i = 50; i < BandGrid::kNum; ++i)
        lowRate[static_cast<size_t> (i)] = -200.0f;
    fold.fill (0.0f);
    const auto clean = analyseTranslation (lowRate, &fold, target, nullptr);
    CHECK_NEAR (clean.monoLossDb, 0.0, 1.0e-4);
    CHECK (clean.worstBand == -1);
}

// ---- shared helpers (Common.h / TonalAnalyzer.h / Translation.h) -------------------------------------
TEST (shared_averaging_and_db_helpers)
{
    // dB <-> power round trip; the floor only matters near silence
    CHECK_NEAR (dbToPower (-10.0), 0.1, 1.0e-12);
    CHECK_NEAR (powerToDb (dbToPower (-37.5), 0.0), -37.5, 1.0e-9);
    CHECK (powerToDb (0.0) < -190.0);

    // mid/side split reconstructs L and R
    CHECK_NEAR (midOf (0.5f, -0.25f) + sideOf (0.5f, -0.25f), 0.5, 1.0e-7);
    CHECK_NEAR (midOf (0.5f, -0.25f) - sideOf (0.5f, -0.25f), -0.25, 1.0e-7);

    // EMA weight: tau <= 0 is the cumulative mean; otherwise 1 - e^(-step/tau)
    CHECK_NEAR (emaWeight (0.1, 0.0), 0.0, 0.0);
    CHECK_NEAR (emaWeight (1.0, 1.0), 1.0 - std::exp (-1.0), 1.0e-12);
    // a running mean starts as a plain mean and settles on the EMA weight
    CHECK_NEAR (runningMeanWeight (0.0, 1), 1.0, 0.0);
    CHECK_NEAR (runningMeanWeight (0.0, 4), 0.25, 0.0);
    CHECK_NEAR (runningMeanWeight (0.1, 100), 0.1, 0.0);

    // the stereo scope's correlation window uses the same formula
    StereoScope sc;
    sc.prepare (48000.0);
    const float l[1] = { 1.0f };
    sc.push (l, l, 1);
    CHECK (sc.hasData());
}

TEST (smooth_bands_averages_neighbours_and_shrinks_at_the_edges)
{
    BandArray v {};
    v[10] = 6.0f;
    smoothBands (v, 1);
    CHECK_NEAR (v[9], 2.0, 1.0e-6);
    CHECK_NEAR (v[10], 2.0, 1.0e-6);
    CHECK_NEAR (v[11], 2.0, 1.0e-6);
    CHECK_NEAR (v[8], 0.0, 1.0e-6);

    BandArray edge {};
    edge[0] = 4.0f;
    smoothBands (edge, 1); // only two neighbours at the edge
    CHECK_NEAR (edge[0], 2.0, 1.0e-6);
    CHECK_NEAR (edge[1], 4.0 / 3.0, 1.0e-6);
}

TEST (tolerance_levels_use_one_scale)
{
    using translation::toleranceLevel;
    CHECK (toleranceLevel (-1.5f, 2.0f) == Level::good);
    CHECK (toleranceLevel (2.0f, 2.0f) == Level::good);
    CHECK (toleranceLevel (-3.0f, 2.0f) == Level::warn);
    CHECK (toleranceLevel (4.0f, 2.0f) == Level::warn);
    CHECK (toleranceLevel (4.1f, 2.0f) == Level::bad);
}
