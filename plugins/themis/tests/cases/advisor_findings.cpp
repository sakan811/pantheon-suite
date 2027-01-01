// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks the stereo, low-end and tonal items of the master plan, and the bands it hands over.
#include "../support.h"

TEST_FILE (advisorFindings)

TEST (advisor_speaks_for_each_stereo_problem)
{
    auto in = cleanMaster();
    in.translation.lowMonoLossDb = 2.0f;
    in.translation.lowMonoLevel = Level::bad;
    in.translation.monoLossDb = 3.0f;
    in.translation.monoLevel = Level::warn;
    in.translation.worstBand = 30;
    in.translation.worstBandLossDb = 8.0f;
    in.havePhase = true;
    in.phase.have = true;
    in.phase.level = Level::bad;
    in.phase.cause = PhaseCause::delay;
    in.phase.delayMs = 0.5f;
    in.phase.notchHz = 1000.0f;
    in.phase.worstLossDb = 19.0f;
    in.phase.loHz = 500.0;
    in.phase.hiHz = 1500.0;
    const auto a = advise (in);
    const auto* phase = find (a, Topic::phase);
    const auto* low = find (a, Topic::lowEndMono);
    const auto* fold = find (a, Topic::monoFold);
    CHECK (phase != nullptr && phase->headline.find ("0.50 ms") != std::string::npos && phase->why.find ("1.0 kHz") != std::string::npos);
    CHECK (low != nullptr && low->hear.solo == master::soloSideLow().solo);
    CHECK (fold != nullptr && fold->level == Level::warn && fold->hear.solo == Switches::bit (Source::side));
    // Worst first: both bad items come before the warning.
    CHECK (a.items.size() >= 3 && a.items[0].level == Level::bad && a.items[1].level == Level::bad && a.items[2].level == Level::warn);
    CHECK (a.items[0].topic == Topic::phase); // phase is ahead of the low end in priority

    in.phase.cause = PhaseCause::polarity;
    CHECK (pick (in, Topic::phase)->headline.rfind ("Flip the polarity", 0) == 0);
}

TEST (advisor_reads_the_low_end_dynamics_and_the_history)
{
    auto in = cleanMaster();
    in.lowCrestDb = 4.0f; // 2 dB under the typical zone
    auto* crest = pick (in, Topic::lowCrest);
    CHECK (crest != nullptr && crest->headline.rfind ("Open up the low end", 0) == 0);
    in.lowCrestDb = 12.9f; // as high as a sound recording was measured
    CHECK (pick (in, Topic::lowCrest) == nullptr);
    in.lowCrestDb = 14.0f;
    crest = pick (in, Topic::lowCrest);
    CHECK (crest != nullptr && crest->headline.rfind ("Tame the low-end peaks", 0) == 0 && crest->hear.solo == master::soloLow().solo);

    in = cleanMaster();
    std::vector<FrameStats> frames (8 * history::kSectionFrames);
    for (size_t i = 0; i < frames.size(); ++i)
        for (int s = 0; s < kNumSignals; ++s)
            for (int c = 0; c < kNumEnergyColumns; ++c)
                frames[i].energy (static_cast<Signal> (s), c) = -30.0f;
    for (auto& f : frames)
        f.energy (Signal::left, kAllRanges) = -28.0f; // left 2 dB louder than right
    in.frames = frames;
    auto a = advise (in);
    const auto* bal = find (a, Topic::balance);
    CHECK (bal != nullptr && bal->level == Level::bad && bal->headline.find ("left channel down about 2.0 dB") != std::string::npos);
    CHECK (find (a, Topic::swing) == nullptr && find (a, Topic::bass) == nullptr); // flat levels, no bass tracked

    for (size_t i = 0; i < frames.size(); ++i)
        frames[i].energy (Signal::stereo, 0) = i % 2 ? -20.0f : -40.0f; // notes with gaps between them: no section differs
    in.frames = frames;
    CHECK (pick (in, Topic::swing) == nullptr);
    for (size_t i = 0; i < frames.size(); ++i)
        frames[i].energy (Signal::stereo, 0) = i / (2 * history::kSectionFrames) % 2 ? -26.0f : -34.0f; // every other two sections 8 dB up
    in.frames = frames;
    a = advise (in);
    const auto* swing = find (a, Topic::swing);
    CHECK (swing != nullptr && swing->level == Level::warn); // a hint, never an alarm
    CHECK (swing != nullptr && swing->headline.find ("it moves 8 dB") != std::string::npos);
    {
        auto thin = in; // the same under a sound that is 10 dB louder than its lows: no real bass to hold steady
        for (auto& f : thin.frames)
            f.energy (Signal::stereo, kAllRanges) = -18.0f;
        CHECK (pick (thin, Topic::swing) == nullptr);
        auto early = in; // five sections are too few
        early.frames.resize (static_cast<size_t> (history::kMinSections * history::kSectionFrames - 1));
        CHECK (pick (early, Topic::swing) == nullptr);
        auto ramp = in; // steady lows that fade out by 60 dB over the last four of twelve stretches
        ramp.frames.resize (12 * static_cast<size_t> (history::kSectionFrames), ramp.frames.front());
        for (size_t i = 0; i < ramp.frames.size(); ++i)
        {
            const float into = static_cast<float> (i) / static_cast<float> (history::kSectionFrames) - 8.0f;
            ramp.frames[i].energy (Signal::stereo, 0) = -32.0f - 15.0f * std::max (0.0f, into);
            ramp.frames[i].energy (Signal::stereo, kAllRanges) = -30.0f - 15.0f * std::max (0.0f, into);
        }
        CHECK (pick (ramp, Topic::swing) == nullptr && history::analyseLowSections (ramp.frames.data(), static_cast<int> (ramp.frames.size())).have);
        auto faded = in; // steady lows, and a fade to near nothing that is no section
        for (size_t i = 0; i < faded.frames.size(); ++i)
        {
            const float fade = i < 6 * static_cast<size_t> (history::kSectionFrames) ? 0.0f : -60.0f;
            faded.frames[i].energy (Signal::stereo, 0) = -32.0f + fade;
            faded.frames[i].energy (Signal::stereo, kAllRanges) = -30.0f + fade;
        }
        CHECK (pick (faded, Topic::swing) == nullptr && history::analyseLowSections (faded.frames.data(), static_cast<int> (faded.frames.size())).have);
    }

    for (auto& f : frames)
    {
        f.f0Hz = 35.0f; // a bass that lives under 40 Hz
        f.fundamentalDb = -30.0f;
        f.harmonicsDb = -32.0f;
    }
    in.frames = frames;
    a = advise (in);
    const auto* bass = find (a, Topic::bass);
    CHECK (bass != nullptr && bass->headline.find ("under 40 Hz") != std::string::npos && bass->hear.solo == master::soloLow().solo);
}

TEST (advisor_names_the_range_whose_side_signal_a_mono_sum_loses)
{
    auto in = cleanMaster();
    std::vector<FrameStats> frames (100);
    for (auto& f : frames)
        for (int s = 0; s < kNumSignals; ++s)
            for (int c = 0; c < kNumEnergyColumns; ++c)
                f.energy (static_cast<Signal> (s), c) = -30.0f;
    for (auto& f : frames)
        f.energy (Signal::side, 2) = -24.0f; // HIGH-MID: side 6 dB over mid, a mono sum loses 10 log10 (1 + 3.98) = 7 dB
    in.frames = frames;
    const auto a = advise (in);
    const auto* w = find (a, Topic::width);
    CHECK (w != nullptr && w->level == Level::bad);
    CHECK (w != nullptr && w->headline.find ("HIGH-MID") != std::string::npos);
    CHECK (w != nullptr && w->hear.solo == (Switches::bit (Source::side) | Switches::bit (Source::midrange) | Switches::bit (Source::upperMid))); // 1 - 6 kHz
    CHECK (std::count_if (a.items.begin(), a.items.end(), [] (const Advice& i) { return i.topic == Topic::width; }) == 1); // the other ranges are not wide

    // The asked-for cut is enough: taking it off the side puts the loss at the warning limit or under, and half a dB less would not.
    const auto report = history::analyseWidth (frames.data(), 100, 2);
    const float cut = history::sideCutToMonoOkDb (report, 2);
    CHECK (cut > 0.0f);
    const auto after = [&] (float db) {
        auto g = frames;
        for (auto& f : g)
            f.energy (Signal::side, 2) -= db;
        return history::analyseWidth (g.data(), 100, 2);
    };
    CHECK (after (cut).level == Level::good && after (cut - 0.5f).level != Level::good);
    CHECK_NEAR (after (cut).monoLossDb, translation::kBandMonoWarnDb, 0.01);

    // The band to hand to Iris: a side bell across the range, cutting by that amount rounded up to the half dB.
    CHECK (w != nullptr && w->moves.size() == 1);
    if (w != nullptr && w->moves.size() == 1)
    {
        const auto& m = w->moves[0];
        CHECK (m.kind == EqMove::Kind::bell && m.place == EqMove::Place::side);
        CHECK_NEAR (m.freqHz, std::sqrt (1000.0 * 6000.0), 1.0);
        CHECK (m.gainDb < 0.0f && -m.gainDb >= cut - 1.0e-4f && -m.gainDb < cut + 0.51f);
    }

    // The top range gets a shelf; the low end has its own item, so it is not named here; a window that is not wide has no item.
    for (auto& f : frames)
    {
        f.energy (Signal::side, 2) = -30.0f;
        f.energy (Signal::side, 3) = -24.0f;
        f.energy (Signal::side, 0) = -20.0f;
    }
    in.frames = frames;
    w = pick (in, Topic::width);
    CHECK (w != nullptr && w->moves.size() == 1 && w->moves[0].kind == EqMove::Kind::highShelf && w->moves[0].freqHz == 6000.0f);
    CHECK (w != nullptr && w->headline.find ("LOW") == std::string::npos);
    for (auto& f : frames)
        f.energy (Signal::side, 3) = -30.0f;
    in.frames = frames;
    CHECK (pick (in, Topic::width) == nullptr);
}

TEST (advisor_lists_faults_not_differences_from_the_reference_curve)
{
    // The device preview is measured against the reference curve, so even a bad DEVICE LOSS is not a to-do; the same goes
    // for the tonal curve (there are no inputs for it any more). The mono fold is a fault and is still listed.
    auto in = cleanMaster();
    in.translation.haveDevice = true;
    in.translation.extraLossDb = 6.0f;
    in.translation.deviceLevel = Level::bad;
    const auto a = advise (in);
    CHECK (a.items.empty() && a.level() == Level::good);

    in.translation.monoLevel = Level::bad;
    in.translation.monoLossDb = 5.0f;
    CHECK (pick (in, Topic::monoFold) != nullptr);
}

TEST (plan_snapshot_counts_what_a_change_fixed_and_broke)
{
    auto before = cleanMaster();
    before.integratedLufs = -8.0f;      // too loud: a loudness item
    before.clip.clipEvents = 12;        // clipping: a bad item
    auto after = cleanMaster();
    after.integratedLufs = -9.0f;       // still too loud, one LU less
    after.clip.truePeakDb = -0.5f;      // no clips now, but the true peak is over -1 dBTP
    const auto a = snapshotOf (before, advise (before)), b = snapshotOf (after, advise (after));
    CHECK (a.have && b.have);
    const auto c = compare (a, b);
    CHECK (c.haveLoudness && std::abs (c.loudnessDelta + 1.0f) < 1.0e-6f);
    CHECK (c.havePeak && std::abs (c.truePeakDelta - 1.0f) < 1.0e-6f);
    CHECK (c.better == 1);              // clipping: bad -> warn (the true-peak warning)
    CHECK (c.fixed == 0 && c.added == 0 && c.worse == 0);
    CHECK (describe (c) == "1 better, -1.0 LU, TP +1.0 dB");

    const auto clean = snapshotOf (cleanMaster(), advise (cleanMaster()));
    const auto fixedAll = compare (a, clean);
    CHECK (fixedAll.fixed == static_cast<int> (a.items.size()) && fixedAll.added == 0);
    CHECK (compare (clean, a).added == static_cast<int> (a.items.size()));

    // Two items on one topic (bass: under 40 Hz and the balance) are paired one to one: one gone is one fixed, not "same".
    PlanSnapshot two, one;
    two.have = one.have = true;
    two.items = { { Topic::bass, Level::warn }, { Topic::bass, Level::warn } };
    one.items = { { Topic::bass, Level::warn } };
    const auto gone = compare (two, one);
    CHECK (gone.fixed == 1 && gone.better == 0 && gone.worse == 0 && gone.added == 0);
    CHECK (compare (one, two).added == 1 && compare (one, two).fixed == 0);
    // Same topic, levels moved: an exact pair is kept, the other is compared with what is left.
    PlanSnapshot mixedBefore = one, mixedAfter = one;
    mixedBefore.items = { { Topic::clipping, Level::bad }, { Topic::clipping, Level::warn } };
    mixedAfter.items = { { Topic::clipping, Level::warn } };
    const auto m = compare (mixedBefore, mixedAfter);
    CHECK (m.fixed == 1 && m.better == 0 && m.worse == 0 && m.added == 0);
}

TEST (advisor_hands_over_the_bands_that_make_its_changes)
{
    // Low-end mono: a side low cut at the low-end edge.
    auto in = cleanMaster();
    in.translation.lowMonoLevel = Level::bad;
    in.translation.lowMonoLossDb = -4.0f;
    const auto* item = pick (in, Topic::lowEndMono);
    CHECK (item != nullptr && item->moves.size() == 1);
    if (item != nullptr && item->moves.size() == 1)
    {
        CHECK (item->moves[0].kind == EqMove::Kind::lowCut && item->moves[0].place == EqMove::Place::side);
        CHECK_NEAR (item->moves[0].freqHz, translation::kLowEndHz, 1e-6);
    }
    // Items that are not an EQ move (clipping, loudness) carry none.
    auto loud = cleanMaster();
    loud.integratedLufs = -8.0f;
    const auto* l = pick (loud, Topic::loudness);
    CHECK (l != nullptr && l->moves.empty());

    // Fill band around a bass note, kept inside the range the tracker looks at and wide enough for a fill band.
    const auto fill = master::fillAround (40.0f); // 40 / 1.5 is under the tracker's floor: clamped
    CHECK (fill.kind == EqMove::Kind::harmonicFill && fill.place == EqMove::Place::mid);
    CHECK_NEAR (fill.loHz, fundamental::kMinHz, 1e-6);
    CHECK_NEAR (fill.hiHz, 60.0, 1e-4);

    // A thin fundamental: a mid bell lifted by how far the median sits under the balanced zone.
    const auto bassFrames = [] (std::initializer_list<std::pair<int, float>> runs) {
        std::vector<FrameStats> frames;
        for (const auto& [count, tiltDb] : runs)
            for (int i = 0; i < count; ++i)
            {
                FrameStats f;
                for (int s = 0; s < kNumSignals; ++s)
                    for (int c = 0; c < kNumEnergyColumns; ++c)
                        f.energy (static_cast<Signal> (s), c) = -30.0f;
                f.f0Hz = 60.0f;
                f.harmonicsDb = -30.0f;
                f.fundamentalDb = -30.0f + tiltDb;
                frames.push_back (f);
            }
        return frames;
    };
    auto thin = cleanMaster();
    thin.frames = bassFrames ({ { 100, -10.0f } });
    const auto* t = pick (thin, Topic::bass);
    CHECK (t != nullptr && t->moves.size() == 1);
    if (t != nullptr && t->moves.size() == 1)
    {
        CHECK (t->moves[0].kind == EqMove::Kind::bell && t->moves[0].place == EqMove::Place::mid);
        CHECK_NEAR (t->moves[0].gainDb, fundamental::kHarmonicRichDb + 10.0f, 1e-4);
    }
    // Harmonic-rich most of the time, but the median sits in the balanced zone: no lift was measured, so no bell (never a cut).
    thin.frames = bassFrames ({ { 40, -10.0f }, { 30, 0.0f }, { 30, 20.0f } });
    t = pick (thin, Topic::bass);
    CHECK (t != nullptr && t->headline.rfind ("Strengthen", 0) == 0 && t->moves.empty());
}

TEST (tonal_moves_turn_the_curve_difference_into_bands)
{
    TargetCurve flat;
    BandArray measured {};
    for (int i = 0; i < BandGrid::kNum; ++i)
        measured[static_cast<size_t> (i)] = BandGrid::centreHz (i) < 60.0 ? 4.0f : 0.0f; // 4 dB too much sub
    const auto moves = tonalMoves (measured, flat, 48000.0);
    CHECK (!moves.empty());
    if (!moves.empty())
    {
        CHECK (moves[0].kind == EqMove::Kind::lowShelf && moves[0].gainDb < -1.0f);
    }
    CHECK (tonalMoves (BandArray {}, flat, 48000.0).empty()); // on target: nothing to do
}

TEST (a_short_low_end_adds_a_fill_band_after_the_equaliser_bands)
{
    TargetCurve flat;
    BandArray measured {};
    for (int i = 0; i < BandGrid::kNum; ++i)
        measured[static_cast<size_t> (i)] = BandGrid::centreHz (i) >= 40.0 && BandGrid::centreHz (i) <= 120.0 ? -6.0f : 0.0f; // 6 dB short from 40 to 120 Hz
    const auto moves = tonalMoves (measured, flat, 48000.0);
    const EqMove* fill = nullptr;
    for (const auto& m : moves)
        if (m.kind == EqMove::Kind::harmonicFill)
            fill = &m;
    CHECK (fill != nullptr && &moves.back() == fill); // the equaliser bands come first
    if (fill != nullptr)
    {
        CHECK (fill->loHz >= 30.0f && fill->loHz <= 40.0f && fill->hiHz >= 110.0f && fill->hiHz <= 135.0f);
        CHECK (fill->hiHz >= fill->loHz * 1.5f && fill->place == EqMove::Place::mid);
    }
    // A dip too narrow to be a shortfall of the whole bass, a shortfall under the limit, and a low end that is too loud: no fill.
    BandArray dip {}, mild {}, loud {};
    for (int i = 0; i < BandGrid::kNum; ++i)
    {
        const double f = BandGrid::centreHz (i);
        dip[static_cast<size_t> (i)] = f >= 60.0 && f <= 80.0 ? -8.0f : 0.0f;
        mild[static_cast<size_t> (i)] = f >= 40.0 && f <= 120.0 ? -2.0f : 0.0f;
        loud[static_cast<size_t> (i)] = f < 120.0 ? 6.0f : 0.0f;
    }
    for (const auto* curve : { &dip, &mild, &loud })
        CHECK (lowEndFill (*curve, flat).empty());
    // The tolerance counts: a curve inside the target's band is not short.
    TargetCurve wide;
    wide.halfWidthDb.fill (5.0f);
    CHECK (lowEndFill (measured, wide).empty());
}

TEST (mono_fold_report_needs_no_target_or_device)
{
    BandArray measured {}, fold {};
    for (int i = 0; i < BandGrid::kNum; ++i)
    {
        measured[static_cast<size_t> (i)] = -20.0f;
        fold[static_cast<size_t> (i)] = BandGrid::centreHz (i) < 100.0 ? -6.0f : 0.0f; // the low end cancels in mono
    }
    TranslationReport alone;
    addMonoFold (alone, measured, fold);
    const auto full = analyseTranslation (measured, &fold, TargetCurve::builtIns().front(), nullptr);
    CHECK (alone.haveFold && !alone.haveDevice);
    CHECK (alone.lowMonoLossDb > 3.0f && alone.lowMonoLevel != Level::good);
    CHECK (alone.monoLossDb == full.monoLossDb && alone.lowMonoLossDb == full.lowMonoLossDb && alone.worstBand == full.worstBand);
}

TEST (mono_fold_without_a_mid_is_weighed_by_the_stereo_level)
{
    BandArray level {}, fold {};
    for (int i = 0; i < BandGrid::kNum; ++i)
    {
        level[static_cast<size_t> (i)] = BandGrid::centreHz (i) < 1000.0 ? 0.0f : -100.0f; // hardly anything above 1 kHz
        fold[static_cast<size_t> (i)] = BandGrid::centreHz (i) < 1000.0 ? -40.0f : 0.0f;   // and what is there survives
    }
    TranslationReport r;
    addMonoFoldWithoutMid (r, level, fold);
    CHECK (r.haveFold && r.noMid && r.worstBand >= 0 && BandGrid::centreHz (r.worstBand) < 1000.0);
    CHECK_NEAR (r.monoLossDb, 40.0, 0.01);
    CHECK_NEAR (r.lowMonoLossDb, 40.0, 0.01);

    fold.fill (-120.0f); // nothing at all is left: a number, not "no loss"
    TranslationReport gone;
    addMonoFoldWithoutMid (gone, level, fold);
    CHECK_NEAR (gone.monoLossDb, 100.0, 0.01);
    CHECK (gone.monoLevel == Level::bad && gone.lowMonoLevel == Level::bad);

    // A low end far below the rest cancels all the same: 60 dB down, with nothing of it left, is not "no loss".
    for (int i = 0; i < BandGrid::kNum; ++i)
        level[static_cast<size_t> (i)] = BandGrid::centreHz (i) < 200.0 ? -60.0f : 0.0f;
    TranslationReport thin;
    addMonoFoldWithoutMid (thin, level, fold);
    CHECK_NEAR (thin.lowMonoLossDb, 100.0, 0.01);

    // The plan leaves the cuts to the side out, which would silence such a sound, as long as the phase item says what to do.
    MasterInputs in = cleanMaster();
    in.translation = r;
    in.havePhase = true;
    in.phase.have = true;
    in.phase.level = Level::bad;
    in.phase.cause = PhaseCause::polarity;
    CHECK (pick (in, Topic::phase) != nullptr);
    CHECK (pick (in, Topic::monoFold) == nullptr && pick (in, Topic::lowEndMono) == nullptr);
    in.phase.level = Level::good; // outside the range the phase check reads
    CHECK (pick (in, Topic::monoFold) != nullptr && pick (in, Topic::lowEndMono) != nullptr);
    in.phase.level = Level::bad;
    in.translation.noMid = false; // with a mid the items stand beside each other as before
    CHECK (pick (in, Topic::monoFold) != nullptr && pick (in, Topic::lowEndMono) != nullptr);
}
