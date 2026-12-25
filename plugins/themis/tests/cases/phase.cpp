// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks the phase check: polarity, delay and local cancellation.
#include "../support.h"

TEST_FILE (phase)

// ---- phase cancellation ----------------------------------------------------------------------
struct PhaseResult
{
    PhaseBands bands;
    PhaseReport report;
};

static PhaseResult analysePhaseOf (const std::vector<float>& l, const std::vector<float>& r, double fs = 48000.0)
{
    TonalAnalyzer a;
    analyseWhole (a, l, r, fs);
    PhaseResult out;
    CHECK (a.hasMonoFoldData());
    a.readPhase (out.bands);
    out.report = analysePhase (out.bands);
    return out;
}

static std::vector<float> delayed (const std::vector<float>& x, size_t samples)
{
    std::vector<float> y (x.size(), 0.0f);
    for (size_t i = samples; i < x.size(); ++i)
        y[i] = x[i - samples];
    return y;
}

TEST (phase_bands_follow_the_channel_relationship)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const auto a = pinkNoise (n, 3), b = pinkNoise (n, 4);
    std::vector<float> inverted (n);
    for (size_t i = 0; i < n; ++i)
        inverted[i] = -a[i];
    const auto at = [] (const BandArray& v, double hz) { return v[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))]; };

    const auto mono = analysePhaseOf (a, a), wide = analysePhaseOf (a, b), opposed = analysePhaseOf (a, inverted);
    for (double hz : { 100.0, 1000.0, 8000.0 })
    {
        CHECK_NEAR (at (mono.bands.correlation, hz), 1.0, 0.01);
        CHECK_NEAR (at (mono.bands.coherence, hz), 1.0, 0.01);
        CHECK_NEAR (at (mono.bands.phaseRad, hz), 0.0, 0.05);
        CHECK (std::abs (at (wide.bands.correlation, hz)) < 0.3);
        CHECK (at (wide.bands.coherence, hz) < 0.6); // independent channels: no stable phase
        CHECK_NEAR (at (opposed.bands.correlation, hz), -1.0, 0.01);
        CHECK_NEAR (at (opposed.bands.coherence, hz), 1.0, 0.01);
        CHECK_NEAR (std::abs (at (opposed.bands.phaseRad, hz)), kPi, 0.05);
    }
}

TEST (phase_check_is_quiet_for_mono_and_wide_signals)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 30);
    const auto a = pinkNoise (n, 3), b = pinkNoise (n, 4);
    const auto mono = analysePhaseOf (a, a), wide = analysePhaseOf (a, b);
    CHECK (mono.report.have && mono.report.cause == PhaseCause::none && mono.report.level == Level::good && mono.report.flaggedBands == 0);
    CHECK (wide.report.have && wide.report.cause == PhaseCause::none && wide.report.level == Level::good);
}

TEST (phase_check_finds_a_polarity_flip)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const auto a = pinkNoise (n, 3);
    std::vector<float> inverted (n);
    for (size_t i = 0; i < n; ++i)
        inverted[i] = -a[i];
    const auto r = analysePhaseOf (a, inverted).report;
    CHECK (r.cause == PhaseCause::polarity);
    CHECK (r.level == Level::bad);
    CHECK (r.flaggedBands > 40);
    CHECK (r.fit > 0.95f);
    CHECK (r.delayMs == 0.0f);
    CHECK (r.loHz < 50.0 && r.hiHz > 10000.0);
}

TEST (phase_check_finds_a_channel_delay_and_its_first_notch)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const auto a = pinkNoise (n, 3);
    for (size_t samples : { size_t (24), size_t (60) }) // 0.5 ms and 1.25 ms
    {
        const double ms = 1000.0 * static_cast<double> (samples) / fs;
        const auto r = analysePhaseOf (a, delayed (a, samples)).report; // right channel late
        CHECK (r.cause == PhaseCause::delay);
        CHECK (r.level != Level::good && r.flaggedBands >= 2);
        CHECK_NEAR (r.delayMs, ms, 0.03);
        CHECK (!r.leftLate);
        CHECK_NEAR (r.notchHz, 500.0 / ms, 500.0 / ms * 0.06);
        CHECK (r.fit > 0.9f);
        CHECK (analysePhaseOf (delayed (a, samples), a).report.leftLate);
    }
}

TEST (phase_check_localises_cancellation_that_is_not_a_plain_delay)
{
    // Left and right share pink noise, but a 150 Hz low-pass part is inverted in the right channel. The filter's
    // phase rotation leaves only the lowest octave truly out of phase (correlation < 0 below ~45 Hz).
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const auto a = pinkNoise (n, 3);
    Biquad lp1, lp2;
    lp1.setCoeffs (BiquadCoeffs::lowPass (fs, 150.0, 0.7071));
    lp2.setCoeffs (BiquadCoeffs::lowPass (fs, 150.0, 0.7071));
    std::vector<float> l = a, r = a;
    for (size_t i = 0; i < n; ++i)
    {
        const float low = lp2.process (lp1.process (a[i]));
        r[i] = a[i] - 2.0f * low; // the low part flips sign, the rest is untouched
    }
    const auto res = analysePhaseOf (l, r).report;
    CHECK (res.level != Level::good);
    CHECK (res.cause == PhaseCause::other);
    CHECK (res.loHz < 40.0 && res.hiHz > 40.0 && res.hiHz < 120.0);
    CHECK (BandGrid::centreHz (res.worstBand) < 40.0);
}

TEST (phase_check_does_not_name_one_delay_for_sources_with_different_offsets)
{
    // Equal-level pink-noise sources, each delayed differently in the right channel. The channels are no longer copies of
    // each other, so no single delay explains the cancelling region: it is reported as "other" with its range.
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const size_t offsets[] = { 10, 24, 43, 60, 80, 100 }; // 0.21 ... 2.08 ms
    for (int sources : { 2, 3, 4, 6 })
    {
        std::vector<float> l (n, 0.0f), r (n, 0.0f);
        for (int s = 0; s < sources; ++s)
        {
            const auto x = pinkNoise (n, 100u + static_cast<unsigned> (s));
            const auto xd = delayed (x, offsets[s]);
            for (size_t i = 0; i < n; ++i)
            {
                l[i] += x[i];
                r[i] += xd[i];
            }
        }
        const auto res = analysePhaseOf (l, r).report;
        CHECK (res.level != Level::good);
        CHECK (res.cause == PhaseCause::other);
        CHECK (res.delayMs == 0.0f && res.notchHz == 0.0f);
        CHECK (res.hiHz > res.loHz);
    }

    // A real delay with something else going on is still a delay: 20 dB-down independent noise in the left channel.
    const auto a = pinkNoise (n, 3);
    auto l = a;
    const auto bed = pinkNoise (n, 77, 0.1f);
    for (size_t i = 0; i < n; ++i)
        l[i] += bed[i];
    const auto res = analysePhaseOf (l, delayed (a, 24)).report;
    CHECK (res.cause == PhaseCause::delay);
    CHECK_NEAR (res.delayMs, 0.5, 0.03);
}

TEST (phase_check_ignores_bands_without_energy)
{
    PhaseBands ph;
    ph.levelDb.fill (-60.0f); // below translation::kWorstBandFloorDb everywhere
    ph.correlation.fill (-1.0f);
    ph.coherence.fill (1.0f);
    ph.phaseRad.fill (3.14159f);
    const auto r = analysePhase (ph);
    CHECK (r.have && r.cause == PhaseCause::none && r.flaggedBands == 0);
}
