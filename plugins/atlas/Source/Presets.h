// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Parameters.h"
#include <pantheon/ui/Presets.h>

namespace atlas
{
// A preset is the bands' settings; everything not listed goes back to its default, the session-wide controls (phase, oversampling,
// look-ahead, output, mix) are kept. The thresholds are starting points for a master around -14 LUFS: the band's level decides, so set THRESH
// where the meter first moves.
using PresetValues = std::vector<std::pair<juce::String, float>>;

inline PresetValues bandValues (int band, double thresholdDb, double ratio, double attackMs, double releaseMs,
                                Channels channels = Channels::stereo, bool match = false, bool sidechain = false, bool upward = false)
{
    const auto& ids = bandIds (band);
    return { { ids.on, 1.0f }, { ids.threshold, (float) thresholdDb }, { ids.ratio, (float) ratio }, { ids.attack, (float) attackMs },
             { ids.release, (float) releaseMs }, { ids.channels, (float) (int) channels }, { ids.match, match ? 1.0f : 0.0f }, { ids.listen, sidechain ? 1.0f : 0.0f },
             { ids.direction, upward ? 1.0f : 0.0f } };
}

inline PresetValues bandsOff (std::initializer_list<int> bands)
{
    PresetValues v;
    for (int b : bands)
        v.push_back ({ bandIds (b).on, 0.0f });
    return v;
}

inline PresetValues join (std::initializer_list<PresetValues> parts)
{
    PresetValues all;
    for (auto& part : parts)
        all.insert (all.end(), part.begin(), part.end());
    return all;
}

inline const std::vector<ui::Preset>& presets()
{
    static constexpr double glue[kBands] = { -24.0, -20.0, -24.0, -26.0, -32.0, -38.0 };
    static const std::vector<ui::Preset> list
    {
        { "Init", {}, "The starting point: six bands with their thresholds at the top, so nothing compresses until you lower THRESH." },
        { "Mastering Glue", join ({ bandValues (0, glue[0], 1.5, 30, 200, Channels::stereo, true), bandValues (1, glue[1], 1.5, 30, 200, Channels::stereo, true),
                                    bandValues (2, glue[2], 1.5, 30, 200, Channels::stereo, true), bandValues (3, glue[3], 1.5, 30, 200, Channels::stereo, true),
                                    bandValues (4, glue[4], 1.5, 30, 200, Channels::stereo, true), bandValues (5, glue[5], 1.5, 30, 200, Channels::stereo, true) }),
          "A light, slow squeeze on every band, gain-matched. Evens a master out; it is not a limiter and will not make it louder." },
        { "Tame the Low End", join ({ bandValues (0, -22, 3, 20, 150), bandValues (1, -18, 3, 20, 150), bandsOff ({ 2, 3, 4, 5 }) }),
          "A boomy or uneven sub and bass: turns them down only when they swell. It does not cut what is always too loud: use an equaliser." },
        { "Steady Low-Mids", join ({ bandValues (2, -26, 2.5, 30, 250), bandsOff ({ 0, 1, 3, 4, 5 }) }),
          "Mud that comes and goes in the low-mids. It follows the swells; a constant excess is an equaliser's job." },
        { "De-Harsh Upper-Mid", join ({ bandValues (4, -30, 3, 5, 80), bandsOff ({ 0, 1, 2, 3, 5 }) }),
          "Harshness that spikes at 2 - 6 kHz (a loud voice or cymbal). Turns the band down only while it spikes." },
        { "De-Ess", join ({ bandValues (5, -36, 4, 1, 40), bandsOff ({ 0, 1, 2, 3, 4 }) }),
          "Sibilance in the top band. Set LOOK-AHEAD to 1 - 2 ms so the first 's' is caught; it works on one band, so it is a broad de-esser." },
        { "Mid/Side Control", join ({ bandValues (0, glue[0], 2, 20, 150, Channels::midSide), bandValues (1, glue[1], 2, 20, 150, Channels::midSide),
                                      bandValues (2, glue[2], 2, 20, 150, Channels::midSide), bandValues (3, glue[3], 2, 20, 150, Channels::midSide),
                                      bandValues (4, glue[4], 2, 20, 150, Channels::midSide), bandValues (5, glue[5], 2, 20, 150, Channels::midSide) }),
          "Each band's centre and sides get their own gain, so a loud centre does not pull the width down. Check mono with DELTA." },
        { "Lift the Low-Mids", join ({ bandValues (2, -24, 2, 20, 300, Channels::stereo, false, false, true), bandsOff ({ 0, 1, 3, 4, 5 }) }),
          "Low-mids that go empty between sections: lifts the band while it is quiet, up to 12 dB. A constant gap is an equaliser's job." },
        { "Lift the Air", join ({ bandValues (5, -34, 2, 20, 300, Channels::stereo, false, false, true), bandsOff ({ 0, 1, 2, 3, 4 }) }),
          "A top that dips in the quiet parts: lifts it while it is quiet, hiss included, so listen for noise." },
        { "Kick Ducks Bass", join ({ bandValues (0, -30, 4, 5, 120, Channels::stereo, false, true), bandValues (1, -30, 4, 5, 120, Channels::stereo, false, true),
                                     bandsOff ({ 2, 3, 4, 5 }) }),
          "Put the kick on the SIDECHAIN input: the sub and bass duck when it hits. Needs a sidechain routed in your host." },
    };
    return list;
}
} // namespace atlas
