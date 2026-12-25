// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The factory presets, and the values each one sets.

#include <juce_audio_processors/juce_audio_processors.h>
#include <pantheon/ui/Presets.h>

namespace ids
{
inline constexpr const char* key = "key";
inline constexpr const char* scale = "scale";
inline constexpr const char* speed = "speed";
inline constexpr const char* strength = "strength";
inline constexpr const char* natural = "natural";
inline constexpr const char* formant = "formant";
inline constexpr const char* hold = "hold";
inline constexpr const char* tuning = "tuning";
inline constexpr const char* range = "range";
inline constexpr const char* bypass = "bypass";
inline constexpr const char* autoKey = "autokey";
inline constexpr const char* leap = "leap"; // version 2: added after the others, so older sessions open with it Off
inline juce::String note (int pitchClass) { return "note" + juce::String (pitchClass); }
} // namespace ids

// The one factory preset (the plugin as it opens), and what every preset leaves alone, the user's own included: what belongs to the song and not to the singer's sound (the key, the scale, the
// notes, following the key and the song's tuning) and the host's bypass. A vocal's settings can then be used in another song without moving it to the first one's key.
// The three STYLE buttons are not presets: they set SPEED, STRENGTH and NATURAL and leave the rest.
namespace harmonia
{
inline const std::vector<ui::Preset>& presets()
{
    static const std::vector<ui::Preset> list { { "Default", {}, "The settings Harmonia opens with: an audible but gentle correction. Choose a STYLE to move on from it." } };
    return list;
}

inline bool keepsParameter (const juce::String& id)
{
    for (const auto* song : { ids::key, ids::scale, ids::autoKey, ids::tuning, ids::bypass })
        if (id == song)
            return true;
    for (int i = 0; i < 12; ++i)
        if (id == ids::note (i))
            return true;
    return false;
}
} // namespace harmonia
