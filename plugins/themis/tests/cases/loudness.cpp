// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks K-weighting, integrated loudness and loudness range, and the listening aids that follow them.
#include "../support.h"

TEST_FILE (loudness)

TEST (biquad_responses)
{
    const double fs = 48000;
    CHECK_NEAR (BiquadCoeffs::peak (fs, 1000, 6.0, 1.0).magnitudeDb (fs, 1000), 6.0, 0.01);
    CHECK_NEAR (BiquadCoeffs::peak (fs, 1000, -4.0, 2.0).magnitudeDb (fs, 20), 0.0, 0.05);
    CHECK_NEAR (BiquadCoeffs::lowShelf (fs, 200, 5.0, 0.707).magnitudeDb (fs, 20), 5.0, 0.15);
    CHECK_NEAR (BiquadCoeffs::highShelf (fs, 8000, -3.0, 0.707).magnitudeDb (fs, 20000), -3.0, 0.3);
    CHECK_NEAR (BiquadCoeffs::highPass (fs, 100, 0.7071).magnitudeDb (fs, 100), -3.01, 0.05);

    // Measured steady-state gain through the actual filter matches the analytic response.
    Biquad f;
    f.setCoeffs (BiquadCoeffs::peak (fs, 1000, 6.0, 1.0));
    auto s = sine (fs, 1000, -20, 1.0);
    for (auto& x : s)
        x = f.process (x);
    CHECK_NEAR (rmsDb (s, 24000, 48000) - rmsDb (sine (fs, 1000, -20, 1.0), 24000, 48000), 6.0, 0.05);
}

TEST (k_weighting_matches_itu_table_at_48k)
{
    pdsp::KWeighting kw;
    kw.prepare (48000.0);
    CHECK_NEAR (kw.shelf.b0, 1.53512485958697, 1e-6);
    CHECK_NEAR (kw.shelf.b1, -2.69169618940638, 1e-6);
    CHECK_NEAR (kw.shelf.b2, 1.19839281085285, 1e-6);
    CHECK_NEAR (kw.shelf.a1, -1.69065929318241, 1e-6);
    CHECK_NEAR (kw.shelf.a2, 0.73248077421585, 1e-6);
    CHECK_NEAR (kw.highpass.b0, 1.0, 1e-12);
    CHECK_NEAR (kw.highpass.b1, -2.0, 1e-12);
    CHECK_NEAR (kw.highpass.b2, 1.0, 1e-12);
    CHECK_NEAR (kw.highpass.a1, -1.99004745483398, 1e-6);
    CHECK_NEAR (kw.highpass.a2, 0.99007225036621, 1e-6);
}

TEST (loudness_of_reference_sine)
{
    // BS.1770: a stereo 997 Hz sine at -20 dBFS peak in both channels reads -20.0 LUFS.
    for (double fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        LoudnessMeter lm;
        lm.prepare (fs);
        auto s = sine (fs, 997, -20, 10.0);
        lm.process (s.data(), s.data(), static_cast<int> (s.size()));
        CHECK_NEAR (lm.momentary(), -20.0, 0.01);
        CHECK_NEAR (lm.shortTerm(), -20.0, 0.01);
        CHECK_NEAR (lm.integrated(), -20.0, 0.01);
    }
}

TEST (loudness_gating_ignores_quiet_passages)
{
    const double fs = 48000;
    LoudnessMeter lm;
    lm.prepare (fs);
    auto loud = sine (fs, 997, -20, 6.0);
    auto quiet = sine (fs, 997, -60, 6.0); // > -70 abs gate, but 40 LU under: removed by relative gate
    lm.process (loud.data(), loud.data(), static_cast<int> (loud.size()));
    lm.process (quiet.data(), quiet.data(), static_cast<int> (quiet.size()));
    CHECK_NEAR (lm.integrated(), -20.0, 0.15);
    CHECK_NEAR (lm.momentary(), -60.0, 0.2);
}

TEST (loudness_range_follows_ebu_tech_3342)
{
    // Tech 3342's first two test signals: 20 s of a stereo sine at -20 dBFS then 20 s at -30 (LRA 10 +/- 1 LU), and at
    // -20 then -15 (5 +/- 1 LU). A steady tone has no range, and a passage far under the rest is gated out.
    const double fs = 48000;
    const auto lra = [&] (std::initializer_list<std::pair<double, double>> parts) {
        LoudnessMeter lm;
        lm.prepare (fs);
        for (const auto& [db, secs] : parts)
        {
            auto x = sine (fs, 1000, db, secs);
            lm.process (x.data(), x.data(), static_cast<int> (x.size()));
        }
        return lm.loudnessRange();
    };
    CHECK_NEAR (lra ({ { -20.0, 20.0 }, { -30.0, 20.0 } }), 10.0, 1.0);
    CHECK_NEAR (lra ({ { -20.0, 20.0 }, { -15.0, 20.0 } }), 5.0, 1.0);
    CHECK_NEAR (lra ({ { -20.0, 30.0 } }), 0.0, 0.2);
    CHECK_NEAR (lra ({ { -20.0, 30.0 }, { -50.0, 30.0 } }), 0.0, 0.5); // 30 LU under the mean: under the -20 LU gate

    LoudnessMonitor m;
    m.prepare (fs);
    auto x = sine (fs, 1000, -20.0, 5.0);
    m.process (x.data(), x.data(), static_cast<int> (x.size()));
    CHECK (m.momentary() > -20.0f && m.momentary() < -16.0f); // a stereo sine at -20 dBFS reads about -17.7 LUFS
    m.requestReset();
    CHECK (m.momentary() <= LoudnessMeter::kSilence && m.loudnessRange() == 0.0f);

    // The history's short-term value: the floor until a full 3 s window, a level after it, and the floor again after a reset.
    LoudnessMonitor h;
    h.prepare (fs);
    auto y = sine (fs, 1000, -20.0, 5.0);
    h.process (y.data(), y.data(), static_cast<int> (static_cast<double> (fs) * 2.0));
    CHECK (h.shortTermForHistory() == kHistoryFloorDb); // 2 s: a partial window plots nothing
    h.process (y.data() + static_cast<size_t> (fs * 2.0), y.data() + static_cast<size_t> (fs * 2.0), static_cast<int> (static_cast<double> (fs) * 2.0));
    CHECK (h.shortTermForHistory() > -20.0f && h.shortTermForHistory() < -14.0f); // 4 s: about -17.7 LUFS for this sine
    h.requestReset();
    CHECK (h.shortTermForHistory() == kHistoryFloorDb);
}

// ---- listening aids: streaming preview and reference player --------------------------------------------------------
TEST (listen_gains_follow_the_measurements)
{
    CHECK_NEAR (listen::previewGainDb (-9.0f, -14.0f), -5.0, 1e-6);   // louder than the target: turned down
    CHECK_NEAR (listen::previewGainDb (-18.0f, -14.0f), 0.0, 1e-6);   // quieter: left alone
    CHECK_NEAR (listen::previewGainDb (LoudnessMeter::kSilence, -14.0f), 0.0, 1e-6);

    ReferenceClip clip;
    clip.integratedLufs = -10.0f;
    clip.samplePeakDb = -0.5f;
    auto g = listen::referenceGainDb (clip, -14.0f);
    CHECK_NEAR (g.db, -4.0, 1e-6);
    CHECK (!g.capped);
    clip.integratedLufs = -16.0f;  // 2 dB quieter than the master, 0.5 dB of peak room: raised 0.5 dB and flagged
    g = listen::referenceGainDb (clip, -14.0f);
    CHECK_NEAR (g.db, 0.5, 1e-6);
    CHECK (g.capped);
}

TEST (reference_clip_measures_its_loudness)
{
    const double fs = 48000;
    ReferenceClip clip;
    clip.left = sine (fs, 997, -20, 6.0);
    clip.right = clip.left;
    clip.measure (fs);
    CHECK_NEAR (clip.integratedLufs, -20.0, 0.15); // the same reading as loudness_gating_ignores_quiet_passages
    CHECK_NEAR (clip.samplePeakDb, -20.0, 0.05);
}

TEST (listen_stage_is_bit_exact_when_idle_and_switches_cleanly)
{
    const double fs = 48000;
    ListenStage stage;
    stage.prepare (fs);
    auto l = sine (fs, 440, -6, 0.1), r = sine (fs, 660, -6, 0.1);
    auto l2 = l, r2 = r;
    stage.process (l2.data(), r2.data(), static_cast<int> (l2.size()), 0);
    CHECK (l2 == l && r2 == r);
    CHECK (stage.idle());

    // Preview: -6 dB once the 10 ms ramp is done.
    stage.setMasterGainDb (-6.0f);
    l2 = l; r2 = r;
    stage.process (l2.data(), r2.data(), static_cast<int> (l2.size()), 0);
    const size_t late = l.size() - 1;
    CHECK_NEAR (l2[late], l[late] * std::pow (10.0f, -6.0f / 20.0f), 1e-6);

    // The reference replaces the master at its own position on the host's timeline (modulo its length).
    ReferenceClip clip;
    clip.left.assign (1000, 0.25f);
    clip.right.assign (1000, -0.25f);
    for (size_t i = 0; i < clip.left.size(); ++i)
        clip.left[i] = static_cast<float> (i) / 1000.0f;
    stage.setClip (&clip);
    stage.setReferenceOn (true);
    stage.setReferenceGainDb (0.0f);
    std::vector<float> a (4800, 1.0f), b (4800, 1.0f);
    stage.process (a.data(), b.data(), 4800, 2000); // ramps in over 480 samples
    CHECK (stage.retiredClipSafe());
    a.assign (4800, 1.0f); b.assign (4800, 1.0f);
    stage.process (a.data(), b.data(), 4800, 2000 + 4800);
    CHECK_NEAR (a[10], clip.left[(2000 + 4800 + 10) % 1000], 1e-6);
    CHECK_NEAR (b[10], -0.25, 1e-6);

    // Back to the master with no preview: the ramps land on unity and the stage is bit-exact again.
    stage.setReferenceOn (false);
    stage.setMasterGainDb (0.0f);
    std::vector<float> x (4800, 0.3f), y (4800, 0.3f);
    stage.process (x.data(), y.data(), 4800, -1);
    float maxStep = 0.0f;
    for (size_t i = 1; i < x.size(); ++i)
        maxStep = std::max (maxStep, std::abs (y[i] - y[i - 1])); // right: the reference is a constant -0.25, the master 0.3
    CHECK (maxStep < 0.01f); // no click: the fade moves at most 1/480 of full scale per sample
    l2 = l; r2 = r;
    stage.process (l2.data(), r2.data(), static_cast<int> (l2.size()), -1);
    CHECK (l2 == l && r2 == r);
}
