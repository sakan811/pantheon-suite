// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors
#pragma once

#include <pantheon/ui/Hardware.h>

#include <array>

namespace olympus::gui
{
// The twelve colours a track or a group can take from the menu. Six are the shared kit's own colours; the rest are this app's, chosen to
// stay apart from one another on the cream chassis. The order is the automatic palette: a track with no colour of its own takes entry
// (its index % 12), so a new track never looks like its neighbour.
struct TrackPaletteEntry
{
    const char* name;
    juce::uint32 argb;
};

inline std::array<TrackPaletteEntry, 12> trackPalette()
{
    return { {
        { "Mauve", colours::accent.getARGB() },
        { "Rose", colours::highlight.getARGB() },
        { "Green", colours::good.getARGB() },
        { "Orange", colours::warn.getARGB() },
        { "Red", colours::bad.getARGB() },
        { "Blue", 0xff3f74c4u },
        { "Violet", 0xff8068d6u },
        { "Pink", 0xffe58ab4u },
        { "Lime", 0xff8e9a2cu },
        { "Sky", 0xff2f95adu },
        { "Tan", colours::brown.getARGB() },
        { "Grey", 0xff8b8680u },
    } };
}

// A project saves a track's colour as its value, not its name. These are the values the menu gave before the light palette, in the menu's
// order: a project saved then shows today's colour of the same entry (and its tick in the menu). The saved value itself is not changed.
inline juce::uint32 currentColour (juce::uint32 argb)
{
    constexpr std::array<juce::uint32, 12> earlier { 0xff37e3c5u, 0xffffb347u, 0xff5fd68cu, 0xfff2a33au, 0xffef4a3du, 0xff6fa8ffu,
                                                     0xffb48cffu, 0xffff7eb6u, 0xffd6e36bu, 0xff5ec8e8u, 0xffc9a27eu, 0xff9f9680u };
    for (size_t i = 0; i < earlier.size(); ++i)
        if (earlier[i] == argb)
            return trackPalette()[i].argb;
    return argb;
}

// The colour a track is painted in: its own colour, or the palette's entry for its index when it is automatic (0).
inline juce::Colour trackColour (juce::uint32 argb, int index)
{
    if (argb != 0)
        return juce::Colour (currentColour (argb));
    const auto palette = trackPalette();
    return juce::Colour (palette[(size_t) juce::jmax (0, index) % palette.size()].argb);
}
} // namespace olympus::gui
