// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The tonal balance each target name stands for.
#include "Helpers.h"

#include <array>

namespace olympus::analyze
{
inline TargetProfile getTargetProfile (const juce::String& targetName)
{
    static constexpr std::array<AnchorPoint, 18> kModernPop { {
        { 20.0, -14.0 }, { 30.0, -7.0 }, { 45.0, -1.5 }, { 60.0, 1.5 }, { 90.0, 2.5 }, { 130.0, 2.0 },
        { 200.0, 1.0 }, { 300.0, 0.3 }, { 500.0, 0.0 }, { 800.0, -0.5 }, { 1200.0, -1.2 }, { 2000.0, -2.2 },
        { 3000.0, -3.0 }, { 5000.0, -4.0 }, { 8000.0, -5.5 }, { 12000.0, -8.5 }, { 16000.0, -12.0 }, { 20000.0, -20.0 }
    } };
    static constexpr std::array<AnchorPoint, 15> kElectronic { {
        { 20.0, -8.0 }, { 30.0, -2.0 }, { 45.0, 2.5 }, { 60.0, 3.5 }, { 90.0, 3.0 }, { 130.0, 2.0 },
        { 200.0, 0.5 }, { 500.0, 0.0 }, { 1200.0, -1.0 }, { 3000.0, -2.5 }, { 5000.0, -3.5 }, { 8000.0, -4.5 },
        { 12000.0, -7.0 }, { 16000.0, -11.0 }, { 20000.0, -18.0 }
    } };
    static constexpr std::array<AnchorPoint, 15> kRock { {
        { 20.0, -18.0 }, { 30.0, -11.0 }, { 45.0, -5.0 }, { 60.0, -1.0 }, { 90.0, 1.5 }, { 130.0, 2.0 },
        { 200.0, 1.5 }, { 500.0, 0.5 }, { 1200.0, 0.0 }, { 2500.0, -1.0 }, { 5000.0, -3.0 }, { 8000.0, -5.5 },
        { 12000.0, -9.0 }, { 16000.0, -14.0 }, { 20000.0, -22.0 }
    } };
    static constexpr std::array<AnchorPoint, 15> kAcoustic { {
        { 20.0, -22.0 }, { 30.0, -15.0 }, { 45.0, -8.0 }, { 60.0, -3.0 }, { 90.0, 0.0 }, { 130.0, 0.5 },
        { 200.0, 0.5 }, { 500.0, 0.0 }, { 1200.0, -0.8 }, { 3000.0, -2.2 }, { 5000.0, -3.5 }, { 8000.0, -5.0 },
        { 12000.0, -8.0 }, { 16000.0, -12.0 }, { 20000.0, -20.0 }
    } };
    static constexpr std::array<AnchorPoint, 14> kTolerances { {
        { 20.0, 4.0 }, { 30.0, 4.0 }, { 45.0, 3.5 }, { 60.0, 3.0 }, { 90.0, 2.5 }, { 200.0, 2.0 },
        { 500.0, 1.6 }, { 1000.0, 1.5 }, { 3000.0, 1.8 }, { 5000.0, 2.2 }, { 8000.0, 2.8 }, { 12000.0, 3.5 },
        { 16000.0, 4.5 }, { 20000.0, 6.0 }
    } };

    const juce::String key = targetName.trim().toLowerCase();
    TargetProfile profile;
    const AnchorPoint* anchors = kModernPop.data();
    size_t anchorCount = kModernPop.size();
    bool isFlat = false;

    if (key == "electronic")
    {
        profile.name = "electronic";
        anchors = kElectronic.data();
        anchorCount = kElectronic.size();
    }
    else if (key == "rock")
    {
        profile.name = "rock";
        anchors = kRock.data();
        anchorCount = kRock.size();
    }
    else if (key == "acoustic")
    {
        profile.name = "acoustic";
        anchors = kAcoustic.data();
        anchorCount = kAcoustic.size();
    }
    else if (key == "flat")
    {
        profile.name = "flat";
        isFlat = true;
    }
    else
    {
        profile.name = "modern_pop";
    }

    for (int i = 0; i < kNumSpectrumBands; ++i)
    {
        const double f = detail::bandCentreHz (i);
        profile.targetDb[static_cast<size_t> (i)] = isFlat ? 0.0 : detail::interpolateAnchors (anchors, anchorCount, f);
        profile.toleranceDb[static_cast<size_t> (i)] = detail::interpolateAnchors (kTolerances.data(), kTolerances.size(), f);
    }

    if (! isFlat)
        detail::normalizeMidBand (profile.targetDb);

    return profile;
}
} // namespace olympus::analyze
