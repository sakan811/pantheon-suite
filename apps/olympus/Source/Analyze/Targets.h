// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The tonal balance each target name stands for: the suite's curves, the ones Themis shows.
#include "Helpers.h"

#include <pantheon/dsp/TonalTargets.h>

#include <algorithm>

namespace olympus::analyze
{
// A name that is none of these is modern_pop, the default.
inline TargetProfile getTargetProfile (const juce::String& targetName)
{
    struct Named
    {
        const char* key;
        const char* curve;
    };
    static constexpr Named kNamed[] = { { "modern_pop", "Modern Pop / Streaming" },
                                        { "electronic", "EDM / Club" },
                                        { "rock", "Rock" },
                                        { "acoustic", "Acoustic / Jazz" },
                                        { "flat", "Flat (pink)" } };

    const juce::String key = targetName.trim().toLowerCase();
    const Named* named = &kNamed[0];
    for (const auto& n : kNamed)
        if (key == n.key)
            named = &n;

    TargetProfile profile;
    profile.name = named->key;
    for (const auto& t : pdsp::tonalTargets())
        if (t.name == named->curve)
        {
            std::copy (t.medianDb.begin(), t.medianDb.end(), profile.targetDb.begin());
            std::copy (t.halfWidthDb.begin(), t.halfWidthDb.end(), profile.toleranceDb.begin());
        }
    return profile;
}
} // namespace olympus::analyze
