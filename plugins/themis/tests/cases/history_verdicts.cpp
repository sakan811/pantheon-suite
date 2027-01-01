// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks the mid, side, left and right energy and the verdicts read from the history.
#include "../support.h"

TEST_FILE (historyVerdicts)

// ---- mid / side / left / right energy ----------------------------------------------------------
TEST (analyzer_records_mid_side_left_right_energy)
{
    const double fs = 48000;
    const auto tone = sine (fs, 2000, -20.0, 4.0);
    const std::vector<float> silence (tone.size(), 0.0f);
    std::vector<FrameStats> frames (FrameHistory::kCapacity);
    const auto last = [&] (const std::vector<float>& l, const std::vector<float>& r) {
        TonalAnalyzer a;
        a.prepare (fs);
        a.process (l.data(), r.data(), static_cast<int> (l.size()));
        const int n = a.history().copyRecent (frames.data(), FrameHistory::kCapacity);
        return frames[static_cast<size_t> (n - 3)];
    };
    constexpr int kHighMid = 2; // 1-6 kHz, where the tone sits
    const auto centred = last (tone, tone);
    CHECK_NEAR (centred.energy (Signal::left, kHighMid), -23.01, 0.7);
    CHECK_NEAR (centred.energy (Signal::right, kHighMid), -23.01, 0.7);
    CHECK_NEAR (centred.energy (Signal::mid, kHighMid), -23.01, 0.7);
    CHECK (centred.energy (Signal::side, kHighMid) < -60.0f);
    CHECK_NEAR (centred.energy (Signal::stereo, kHighMid), -23.01, 0.7);
    CHECK_NEAR (centred.energy (Signal::left, kAllRanges), centred.energy (Signal::left, kHighMid), 0.3); // all of it is in that range

    const auto leftOnly = last (tone, silence);
    CHECK_NEAR (leftOnly.energy (Signal::left, kHighMid), -23.01, 0.7);
    CHECK (leftOnly.energy (Signal::right, kHighMid) < -60.0f);
    CHECK_NEAR (leftOnly.energy (Signal::mid, kHighMid), -23.01 - 6.02, 0.7);
    CHECK_NEAR (leftOnly.energy (Signal::side, kHighMid), -23.01 - 6.02, 0.7);
    CHECK_NEAR (leftOnly.energy (Signal::stereo, kHighMid), -23.01 - 3.01, 0.7); // mean power of the two channels

    std::vector<float> inverted (tone.size());
    for (size_t i = 0; i < tone.size(); ++i)
        inverted[i] = -tone[i];
    const auto outOfPhase = last (tone, inverted);
    CHECK (outOfPhase.energy (Signal::mid, kHighMid) < -60.0f);
    CHECK_NEAR (outOfPhase.energy (Signal::side, kHighMid), -23.01, 0.7);
    CHECK_NEAR (outOfPhase.energy (Signal::left, kHighMid), -23.01, 0.7);
}

// ---- verdicts on the history ---------------------------------------------------------------------
static std::vector<FrameStats> framesWith (int n, const std::function<void (int, FrameStats&)>& fill)
{
    std::vector<FrameStats> v (static_cast<size_t> (n));
    for (int i = 0; i < n; ++i)
        fill (i, v[static_cast<size_t> (i)]);
    return v;
}

TEST (history_swing_names_the_range_that_moves_most_between_sections)
{
    constexpr int n = 12 * history::kSectionFrames;
    const auto section = [] (int i) { return i / (2 * history::kSectionFrames) % 2; };
    const auto make = [&] (float low, float lowStep, float lowMidStep, float highStep) {
        return framesWith (n, [&] (int i, FrameStats& f) {
            for (auto& signal : f.energyDb)
                signal.fill (-60.0f);
            const float note = i % 2 ? 2.0f : -8.0f; // from frame to frame everything moves by 10 dB, and that is no section
            f.energy (Signal::stereo, 0) = low + note + lowStep * static_cast<float> (section (i));
            f.energy (Signal::stereo, 1) = -30.0f + note + lowMidStep * static_cast<float> (section (i));
            f.energy (Signal::stereo, 3) = -50.0f + note + highStep * static_cast<float> (section (i)); // no real part of the sound
            f.energy (Signal::stereo, kAllRanges) = -26.0f + note;
        });
    };
    auto frames = make (-30.0f, 1.0f, 7.0f, 15.0f);
    auto r = history::analyseSwing (frames.data(), n);
    CHECK (r.have && r.widest == 1 && r.steadiest == 0 && r.haveLow);
    CHECK_NEAR (r.swingDb, 7.0, 0.2); // a stretch is an odd number of frames, so the notes do not average out exactly
    CHECK_NEAR (r.lowDb, 1.0, 0.2);
    CHECK (r.level == Level::good); // the arrangement moves it: shown, not judged
    CHECK (history::swingText (r).rfind ("LOW-MID moves most: 7.", 0) == 0 && history::swingText (r).find ("; LOW is steadiest at 1.") != std::string::npos);
    r = history::analyseSwing (frames.data(), history::kMinSections * history::kSectionFrames - 1); // too little to compare
    CHECK (!r.have && !r.haveLow && history::swingText (r).find ("25 s") != std::string::npos);

    frames = make (-30.0f, -6.0f, 0.0f, 0.0f);
    r = history::analyseSwing (frames.data(), n);
    CHECK (r.haveLow && r.widest == 0 && r.level == Level::warn);
    CHECK (history::swingText (r).rfind ("LOW moves ", 0) == 0 && history::swingText (r).find ("match the bass level") != std::string::npos);

    frames = make (-45.0f, -6.0f, 0.0f, 0.0f); // the same step in a low range that is hardly there
    r = history::analyseSwing (frames.data(), n);
    CHECK (r.have && !r.haveLow && r.widest == 1 && r.steadiest == 1 && r.level == Level::good);
    CHECK (history::swingText (r).rfind ("LOW-MID moves ", 0) == 0 && history::swingText (r).find ("steadiest") == std::string::npos);

    for (int i = 4 * history::kSectionFrames; i < n; ++i) // a short loud part and a long one 12 dB under it: enough sound, too little to compare
        for (int c = 0; c < kNumEnergyColumns; ++c)
            frames[static_cast<size_t> (i)].energy (Signal::stereo, c) -= 12.0f;
    r = history::analyseSwing (frames.data(), n);
    CHECK (!r.have && r.heardEnough && history::swingText (r).find ("Too few stretches") == 0);
}

TEST (history_width_uses_the_mono_fold_limits)
{
    const auto make = [] (float sideMinusMid) {
        return framesWith (100, [sideMinusMid] (int, FrameStats& f) {
            for (auto& signal : f.energyDb)
                signal.fill (kHistoryFloorDb);
            for (int c = 0; c < kNumEnergyColumns; ++c)
            {
                f.energy (Signal::mid, c) = -20.0f;
                f.energy (Signal::side, c) = -20.0f + sideMinusMid;
            }
        });
    };
    const auto narrow = make (-14.0f);
    const auto r = history::analyseWidth (narrow.data(), 100, 0);
    CHECK (r.have);
    CHECK_NEAR (r.sideMinusMidDb, -14.0, 0.01);
    CHECK_NEAR (r.monoLossDb, 10.0 * std::log10 (1.0 + std::pow (10.0, -1.4)), 0.01); // ~0.17 dB
    CHECK (r.level == Level::good);

    const auto wide = make (-3.0f); // 1.76 dB of mono loss: fine for a whole programme, too much for the bass
    CHECK (history::analyseWidth (wide.data(), 100, kAllRanges).level == Level::good);
    CHECK (history::analyseWidth (wide.data(), 100, 0).level == Level::warn);
    CHECK (history::analyseWidth (wide.data(), 100, 2).level == Level::good);
    const auto uncorrelated = make (0.0f); // 3 dB lost
    CHECK (history::analyseWidth (uncorrelated.data(), 100, kAllRanges).level == Level::warn);
    CHECK (history::analyseWidth (uncorrelated.data(), 100, 0).level == Level::bad);

    const auto silent = framesWith (100, [] (int, FrameStats& f) {
        for (auto& signal : f.energyDb)
            signal.fill (kHistoryFloorDb);
    });
    CHECK (!history::analyseWidth (silent.data(), 100, 0).have);
}

TEST (history_balance_reports_the_louder_channel)
{
    const auto frames = framesWith (100, [] (int, FrameStats& f) {
        for (auto& signal : f.energyDb)
            signal.fill (-25.0f);
        f.energy (Signal::left, kAllRanges) = -24.0f;
    });
    const auto r = history::analyseBalance (frames.data(), 100, kAllRanges);
    CHECK (r.have);
    CHECK_NEAR (r.leftMinusRightDb, 1.0, 0.01);
    CHECK (r.level == Level::warn);
    CHECK (history::analyseBalance (frames.data(), 100, 0).level == Level::good); // the LOW column is balanced
}

TEST (history_bass_report_counts_balance_and_sub_floor_time)
{
    const auto frames = framesWith (100, [] (int i, FrameStats& f) {
        if (i % 10 == 9) // no tonal bass in one frame out of ten
            return;
        const bool low = i < 40;
        f.f0Hz = low ? 36.0f : 55.0f;
        f.fundamentalDb = -20.0f;
        f.harmonicsDb = low ? -40.0f : -22.0f; // 20 dB above the harmonics (sub-heavy) at first, then 2 dB (balanced)
    });
    const auto r = history::analyseBass (frames.data(), 100);
    CHECK (r.have && r.tracked == 90);
    CHECK_NEAR (r.lowHz, 36.0, 0.01);
    CHECK_NEAR (r.highHz, 55.0, 0.01);
    CHECK_NEAR (r.medianHz, 55.0, 0.01);
    CHECK_NEAR (r.belowFloorShare, 36.0 / 90.0, 0.01);
    CHECK (r.dominant == fundamental::Balance::balanced);
    CHECK_NEAR (r.share[static_cast<size_t> (fundamental::Balance::subHeavy)], 36.0 / 90.0, 0.01);
    CHECK (r.floorLevel == Level::warn && r.balanceLevel == Level::good);

    CHECK_NEAR (fundamental::tiltDb ([] { FrameStats f; f.f0Hz = 50; f.fundamentalDb = -20; return f; }()), fundamental::kMaxTiltDb, 0.0); // no harmonics
    CHECK (fundamental::tiltDb (FrameStats {}) <= kHistoryFloorDb);
    std::vector<FrameStats> none (50);
    CHECK (!history::analyseBass (none.data(), 50).have);
}

TEST (history_crest_over_time_reads_sine_square_and_silence)
{
    // A sine of unit peak has a mean square of 1/2, an RMS of -3.01 dB: a crest of 3.01 dB.
    const auto sine = framesWith (100, [] (int, FrameStats& f) {
        f.samplePeakDb = 0.0f;
        f.peakWindowRmsDb = -3.0103f;
    });
    CHECK_NEAR (history::crestDb (sine[0]), 3.01, 0.01);
    const auto sineReport = history::analyseCrest (sine.data(), 100);
    CHECK (sineReport.have && sineReport.crest == history::Crest::low); // 3 dB is squashed by the rule of thumb
    CHECK_NEAR (sineReport.medianDb, 3.01, 0.01);

    // A square wave at full scale: its RMS is its peak, so no crest at all.
    const auto square = framesWith (100, [] (int, FrameStats& f) {
        f.samplePeakDb = 0.0f;
        f.peakWindowRmsDb = 0.0f;
    });
    CHECK_NEAR (history::crestDb (square[0]), 0.0, 0.01);
    CHECK (history::analyseCrest (square.data(), 100).crest == history::Crest::low);

    // Silence has no crest to plot, and silent frames are skipped rather than read as 0 dB.
    const auto silent = framesWith (100, [] (int, FrameStats& f) {
        for (auto& signal : f.energyDb)
            signal.fill (kHistoryFloorDb);
        f.samplePeakDb = kHistoryFloorDb;
    });
    CHECK (!hasLevel (history::crestDb (silent[0])));
    CHECK (!history::analyseCrest (silent.data(), 100).have);
    auto mixed = framesWith (100, [] (int i, FrameStats& f) {
        if (i < 50) // a silent half must not drag the median down to 0 dB
        {
            for (auto& signal : f.energyDb)
                signal.fill (kHistoryFloorDb);
            f.samplePeakDb = kHistoryFloorDb;
            return;
        }
        f.samplePeakDb = -4.0f;
        f.peakWindowRmsDb = -14.0f; // 10 dB
    });
    const auto mixedReport = history::analyseCrest (mixed.data(), 100);
    CHECK (mixedReport.have && mixedReport.crest == history::Crest::typical);
    CHECK_NEAR (mixedReport.medianDb, 10.0, 0.01);
    CHECK (!history::analyseCrest (mixed.data(), 5).have); // too little to judge

    // The three verdicts, and the limits they are cut at.
    const auto at = [] (float crestDb) {
        return framesWith (100, [crestDb] (int, FrameStats& f) {
            f.samplePeakDb = 0.0f;
            f.peakWindowRmsDb = -crestDb;
        });
    };
    const auto squashed = at (history::kCrestLowDb - 2.0f);
    CHECK (history::analyseCrest (squashed.data(), 100).crest == history::Crest::low && history::analyseCrest (squashed.data(), 100).level == Level::warn);
    const auto typical = at ((history::kCrestLowDb + history::kCrestHighDb) * 0.5f);
    CHECK (history::analyseCrest (typical.data(), 100).crest == history::Crest::typical && history::analyseCrest (typical.data(), 100).level == Level::good);
    const auto dynamic = at (history::kCrestHighDb + 2.0f);
    CHECK (history::analyseCrest (dynamic.data(), 100).crest == history::Crest::high && history::analyseCrest (dynamic.data(), 100).level == Level::good);
}

TEST (history_loudness_shares_split_the_zone_and_skip_gaps)
{
    const float target = -14.0f;
    const auto at = [] (float lufs) {
        return framesWith (100, [lufs] (int, FrameStats& f) { f.shortTermLufs = lufs; });
    };

    const auto inside = history::analyseLoudness (at (target - 0.4f).data(), 100, target);
    CHECK (inside.have && inside.withinShare == 1.0f && inside.aboveShare == 0.0f && inside.belowShare == 0.0f && inside.level == Level::good);
    CHECK (history::analyseLoudness (at (target + history::kLoudnessZoneLu).data(), 100, target).withinShare == 1.0f); // the zone's edge is inside it
    const auto above = history::analyseLoudness (at (target + 2.0f).data(), 100, target);
    CHECK (above.have && above.aboveShare == 1.0f && above.level == Level::warn);
    const auto below = history::analyseLoudness (at (target - 2.0f).data(), 100, target);
    CHECK (below.have && below.belowShare == 1.0f && below.level == Level::warn);

    // Thirds: within, above and below, with the quarter that is silence left out of the shares (and out of the count).
    const auto mixed = framesWith (100, [target] (int i, FrameStats& f) {
        f.shortTermLufs = i % 4 == 0 ? target : i % 4 == 1 ? target + 4.0f : i % 4 == 2 ? target - 6.0f : kHistoryFloorDb;
    });
    const auto m = history::analyseLoudness (mixed.data(), 100, target);
    CHECK (m.have);
    CHECK_NEAR (m.withinShare, 1.0 / 3.0, 1e-6);
    CHECK_NEAR (m.aboveShare, 1.0 / 3.0, 1e-6);
    CHECK_NEAR (m.belowShare, 1.0 / 3.0, 1e-6);
    CHECK_NEAR (m.withinShare + m.aboveShare + m.belowShare, 1.0, 1e-6);
    CHECK (m.level == Level::warn); // two thirds of the measured time are outside the zone

    // A gap at the start (the first 3 s read as the floor) is not counted as time below the zone.
    const auto gap = framesWith (100, [target] (int i, FrameStats& f) { f.shortTermLufs = i < 30 ? kHistoryFloorDb : target; });
    CHECK_NEAR (history::analyseLoudness (gap.data(), 100, target).withinShare, 1.0, 1e-6);
    CHECK_NEAR (history::analyseLoudness (gap.data(), 100, target).belowShare, 0.0, 1e-6);

    // Digital silence and too little audio give no verdict at all.
    CHECK (!history::analyseLoudness (at (kHistoryFloorDb).data(), 100, target).have);
    CHECK (!history::analyseLoudness (at (target).data(), history::kMinFrames - 1, target).have);

    // Half the time 7 LU above the target: exactly half outside is not more than half, so the lamp turns on the spread alone.
    const auto spread = framesWith (100, [target] (int i, FrameStats& f) { f.shortTermLufs = i % 2 == 0 ? target : target + 7.0f; });
    const auto s = history::analyseLoudness (spread.data(), 100, target);
    CHECK (s.have && s.aboveShare == 0.5f && s.spreadLu > history::kLoudnessSpreadWarnLu && s.level == Level::warn);
}
