// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The factory presets, and the values each one sets.

#include "Parameters.h"
#include <pantheon/ui/Presets.h>

namespace iris
{
using PresetValues = std::vector<std::pair<juce::String, float>>;

inline PresetValues bandValues (int band, BandType type, float freqHz, float gainDb, float q, Placement place = Placement::stereo, int slope = 1)
{
    const auto& ids = bandIds (band);
    return { { ids.on, 1 }, { ids.type, (float) (int) type }, { ids.place, (float) (int) place }, { ids.freq, freqHz },
             { ids.gain, gainDb }, { ids.q, q }, { ids.slope, (float) slope } };
}

// Makes a band dynamic: it engages while its own level is above (or below) `thresholdDb`.
inline PresetValues dynamicValues (int band, DynMode mode, float thresholdDb, float ratio, float rangeDb, float attackMs, float releaseMs)
{
    const auto& ids = bandIds (band);
    return { { ids.dyn, 1 }, { ids.dynMode, (float) (int) mode }, { ids.threshold, thresholdDb }, { ids.ratio, ratio },
             { ids.range, rangeDb }, { ids.attack, attackMs }, { ids.release, releaseMs } };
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
    using namespace id;
    using T = BandType;
    using P = Placement;
    static const std::vector<ui::Preset> list
    {
        { "Init", {},
          "The starting point: no band on, the clean mode, nothing changed." },
        { "Master Air",       join ({ bandValues (0, T::lowCut, 28, 0, 1, P::stereo, 1), bandValues (1, T::highShelf, 11000, 1.8f, 0.7f),
                                      bandValues (2, T::bell, 300, -0.8f, 0.9f) }),
          "A finished mix that is a little dull: rumble out, a slight dip in the low-mids and a soft lift on top. Not for a mix that is already bright." },
        { "Mono Bass, Wide Air", join ({ bandValues (0, T::lowCut, 160, 0, 1, P::side, 1), bandValues (1, T::highShelf, 7000, 2.5f, 0.7f, P::side),
                                         bandValues (2, T::bell, 2800, -1.0f, 1.2f, P::mid) }),
          "Works on the centre and the sides apart: the sides lose their lows and gain air. Check the mix in mono afterwards." },
        { "Mud Duck",         join ({ bandValues (0, T::bell, 260, 0, 1.2f),
                                      dynamicValues (0, DynMode::above, -24, 3, -4, 15, 180) }),
          "Low-mids that build up now and then: the band turns down only while they do. A constant excess is better cut with a still band." },
        { "De-Esser",         join ({ bandValues (0, T::bell, 7200, 0, 3.0f),
                                      dynamicValues (0, DynMode::above, -30, 5, -7, 1, 70) }),
          "Sharp S sounds on a voice: a narrow band turns down when they come. Move it to the voice's own S; it does not help a dull one." },
        { "Open the Top",     join ({ bandValues (0, T::highShelf, 6000, 0, 0.7f),
                                      dynamicValues (0, DynMode::below, -36, 3, 4, 10, 200) }),
          "A top that closes when the music is quiet: it is lifted only then. It lifts hiss too, so listen to the quiet parts." },
        { "Tilt",             join ({ bandValues (0, T::lowShelf, 200, 1.2f, 0.6f), bandValues (1, T::highShelf, 3000, -1.2f, 0.6f) }),
          "The whole balance a little warmer: lows up, highs down. Turn both gains over for the other way; it fixes no single tone." },
        { "Warm Tube Lift",   join ({ { { mode, 1 }, { style, 1 }, { drive, 10 } },
                                      bandValues (0, T::lowShelf, 90, 3.0f, 0.7f), bandValues (1, T::bell, 2500, 2.0f, 0.8f) }),
          "Weight and body with tube colour: it adds harmonics on purpose. Not for a mix that must stay clean." },
        { "Console Presence", join ({ { { mode, 1 }, { style, 2 }, { drive, 14 } },
                                      bandValues (0, T::bell, 3200, 3.5f, 0.7f), bandValues (1, T::highShelf, 10000, 2.0f, 0.7f) }),
          "A voice or a bus brought forward, with console colour. It adds harmonics and edge: ease DRIVE if it turns hard." },
    };
    return list;
}
} // namespace iris
