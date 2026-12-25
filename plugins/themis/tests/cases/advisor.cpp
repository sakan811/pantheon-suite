// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks what the master plan advises on clipping, loudness, ceiling and gain.
#include "../support.h"

TEST_FILE (advisor)

// ---- master advisor ----------------------------------------------------------------------------------------------
TEST (advisor_has_nothing_to_say_about_a_clean_master)
{
    const auto a = advise (cleanMaster());
    CHECK (!a.measuring);
    CHECK (a.items.empty() && a.level() == Level::good);
    CHECK (a.checks >= 5 && a.passed == a.checks);
}

TEST (advisor_waits_for_enough_audio_but_still_reports_clipping)
{
    auto in = cleanMaster();
    in.analysedSeconds = 5.0;
    in.clip.clipEvents = 12;
    in.integratedLufs = -6.0f; // would be a loudness item
    in.lowCrestDb = 2.0f;
    const auto a = advise (in);
    CHECK (a.measuring);
    CHECK (a.items.size() == 1 && a.items[0].topic == Topic::clipping && a.items[0].level == Level::bad);
}

TEST (advisor_names_the_ceiling_move_for_clipping_and_hot_peaks)
{
    auto in = cleanMaster();
    in.clip.truePeakDb = 0.4f;
    in.clip.clipEvents = 30;
    auto* clip = pick (in, Topic::clipping);
    CHECK (clip != nullptr && clip->level == Level::bad && clip->headline.find ("lower the ceiling 1.4 dB") != std::string::npos);

    in.clip.clipEvents = 0;
    in.clip.truePeakDb = -0.4f; // 0.6 dB over the -1 dBTP ceiling
    clip = pick (in, Topic::clipping);
    CHECK (clip != nullptr && clip->level == Level::warn && clip->headline.find ("by 0.6 dB") != std::string::npos);

    in.clip.truePeakDb = -1.0f;
    CHECK (pick (in, Topic::clipping) == nullptr);

    in.clip.clipEvents = 5; // flat tops under the ceiling: nothing to lower, the clipper has to ease off
    in.clip.truePeakDb = -1.2f;
    clip = pick (in, Topic::clipping);
    CHECK (clip != nullptr && clip->level == Level::bad && clip->headline.find ("ease the clipper or limiter drive until") != std::string::npos);
}

TEST (advisor_compares_loudness_with_the_delivery_target)
{
    auto in = cleanMaster();
    in.integratedLufs = -8.0f; // 6 LU over a -14 LUFS target
    in.clip.truePeakDb = -1.0f;
    auto* l = pick (in, Topic::loudness);
    CHECK (l != nullptr && l->level == Level::bad);
    CHECK (l != nullptr && l->headline.rfind ("Take about 6.0 dB off", 0) == 0);
    CHECK (l != nullptr && l->why.find ("Streaming services") != std::string::npos);

    in.targetLufs = -9.0f; // a loud release: -8 LUFS is 1 LU over, fine
    in.deliveryName = "Loud";
    CHECK (pick (in, Topic::loudness) == nullptr);

    in.targetLufs = -14.0f;
    in.integratedLufs = -19.0f; // 5 LU under, with 5.5 dB of peak headroom... 4 dB of it is needed
    in.clip.truePeakDb = -7.0f;
    l = pick (in, Topic::loudness);
    CHECK (l != nullptr && l->level == Level::bad && l->headline.rfind ("Raise the level about 5.0 dB", 0) == 0);
    CHECK (l != nullptr && l->why.find ("plain gain") != std::string::npos);

    in.integratedLufs = -15.0f; // within 2 LU
    in.clip.truePeakDb = -1.5f;
    CHECK (pick (in, Topic::loudness) == nullptr);
}

TEST (advisor_hands_the_ceiling_and_the_gain_to_a_limiter)
{
    // Too loud: the gain to take off is the distance to the target, and no ceiling is named (the peaks are fine).
    auto in = cleanMaster();
    in.integratedLufs = -8.0f;
    in.clip.truePeakDb = -1.0f;
    auto* l = pick (in, Topic::loudness);
    CHECK (l != nullptr && l->canCopy() && l->limiter.changesGain && !l->limiter.setsCeiling && l->moves.empty());
    CHECK (l != nullptr && std::abs (l->limiter.gainChangeDb + 6.0f) < 1e-4f);

    // Too quiet: the same amount the headline says, upwards.
    in.integratedLufs = -19.0f;
    in.clip.truePeakDb = -7.0f;
    l = pick (in, Topic::loudness);
    CHECK (l != nullptr && l->limiter.changesGain && std::abs (l->limiter.gainChangeDb - 5.0f) < 1e-4f);

    // A peak over the ceiling, with or without flat tops: the ceiling is -1 dBTP, the limit the headline names, and no gain change.
    in = cleanMaster();
    in.clip.truePeakDb = -0.4f;
    auto* c = pick (in, Topic::clipping);
    CHECK (c != nullptr && c->limiter.setsCeiling && !c->limiter.changesGain && std::abs (c->limiter.ceilingDb - history::clip::kTruePeakWarnDb) < 1e-6f);
    in.clip.clipEvents = 30;
    in.clip.truePeakDb = 0.4f;
    c = pick (in, Topic::clipping);
    CHECK (c != nullptr && c->limiter.setsCeiling && std::abs (c->limiter.ceilingDb - history::clip::kTruePeakWarnDb) < 1e-6f);

    // Flat tops under the ceiling: there is no ceiling to lower, so nothing to copy.
    in.clip.truePeakDb = -1.2f;
    c = pick (in, Topic::clipping);
    CHECK (c != nullptr && !c->canCopy());

    // Items that are neither: nothing to copy to a limiter.
    in = cleanMaster();
    in.lowCrestDb = 2.0f;
    for (const auto& item : advise (in).items)
        CHECK (item.topic == Topic::clipping || item.topic == Topic::loudness || !item.limiter.active());
}

TEST (the_true_peak_ceiling_is_the_users)
{
    // The default is the old -1 dBTP: a peak at -2 is fine, one at -0.4 is a warning.
    auto in = cleanMaster();
    in.clip.truePeakDb = -2.0f;
    CHECK (pick (in, Topic::clipping) == nullptr);

    // A ceiling of -3: the same -2 dBTP is over it, the headline names the new ceiling and the limiter is handed it.
    in.truePeakCeilingDb = -3.0f;
    const auto* c = pick (in, Topic::clipping);
    CHECK (c != nullptr && c->level == Level::warn && c->headline.find ("-3.0 dBTP") != std::string::npos);
    CHECK (c != nullptr && c->limiter.setsCeiling && std::abs (c->limiter.ceilingDb + 3.0f) < 1e-6f);
    CHECK (history::clip::level (-2.0f, 0, 0, -3.0f) == Level::warn && history::clip::level (-2.0f, 0, 0) == Level::good);
    CHECK (history::clip::level (0.5f, 0, 0, -3.0f) == Level::bad); // over 0 dBTP is bad whatever the ceiling
    CHECK (history::clip::level (-0.5f, 0, 0, 0.0f) == Level::good && history::clip::level (0.2f, 0, 0, 0.0f) == Level::bad);

    // The peaks graph's verdict uses it too.
    std::vector<FrameStats> frames (static_cast<size_t> (history::kMinFrames + 2));
    for (auto& f : frames)
        f.truePeakDb = f.samplePeakDb = -2.0f;
    CHECK (history::analysePeaks (frames.data(), static_cast<int> (frames.size())).level == Level::good);
    CHECK (history::analysePeaks (frames.data(), static_cast<int> (frames.size()), -3.0f).level == Level::warn);

    // "Raise the level" counts its room against the user's ceiling.
    in = cleanMaster();
    in.integratedLufs = -19.0f;
    in.clip.truePeakDb = -7.0f;
    in.truePeakCeilingDb = -6.0f;
    const auto* q = pick (in, Topic::loudness);
    CHECK (q != nullptr && q->why.find ("Only 1.0 dB fits under -6.0 dBTP") != std::string::npos);
}

TEST (the_plan_is_copied_as_text)
{
    auto in = cleanMaster();
    in.clip.clipEvents = 30;
    in.clip.truePeakDb = -0.4f;
    in.integratedLufs = -8.0f;
    const auto advice = advise (in);
    const auto text = planAsText (in, advice);
    CHECK (text.rfind ("Themis master plan\n", 0) == 0);
    CHECK (text.find ("true-peak ceiling -1.0 dBTP") != std::string::npos && text.find ("-8.0 LUFS integrated") != std::string::npos);
    CHECK (text.find ("1. [FIX] " + advice.items.front().headline) != std::string::npos);
    CHECK (text.find ("2. [") != std::string::npos);
    CHECK (text.find (advice.items.front().why) != std::string::npos);
    auto quiet = cleanMaster();
    CHECK (planAsText (quiet, advise (quiet)).find ("Status: ready") != std::string::npos);
    quiet.analysedSeconds = 1.0;
    CHECK (planAsText (quiet, advise (quiet)).find ("still measuring") != std::string::npos);
}
