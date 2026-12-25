// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// What the PianoRoll*.cpp files share: the clip copied out under the lock, the scales, and the controllers a lane can show.
#include "PianoRoll.h"

#include <cmath>

namespace olympus::gui
{
// In a namespace of its own: ArrangeShared.h has short names too, and a file may include both.
namespace roll
{
inline constexpr double kFallbackRate = 48000.0;

struct ScalePreset
{
    const char* name;
    int root;
    unsigned mask;
};

inline constexpr unsigned makeScaleMask (int root, int a, int b, int c, int d, int e, int f = -1, int g = -1)
{
    unsigned m = 0u;
    const int steps[7] = { a, b, c, d, e, f, g };
    for (int s : steps)
        if (s >= 0)
            m |= (1u << ((root + s) % 12));
    return m;
}

inline constexpr ScalePreset kScales[] = {
    { "Off",          -1, 0u },
    { "C Major",       0, makeScaleMask (0, 0, 2, 4, 5, 7, 9, 11) },
    { "A Minor",       9, makeScaleMask (9, 0, 2, 3, 5, 7, 8, 10) },
    { "D Dorian",      2, makeScaleMask (2, 0, 2, 3, 5, 7, 9, 10) },
    { "G Major",       7, makeScaleMask (7, 0, 2, 4, 5, 7, 9, 11) },
    { "E Minor",       4, makeScaleMask (4, 0, 2, 3, 5, 7, 8, 10) },
    { "F Major",       5, makeScaleMask (5, 0, 2, 4, 5, 7, 9, 11) },
    { "C Pentatonic",  0, makeScaleMask (0, 0, 2, 4, 7, 9) }
};
inline constexpr int kNumScales = (int) (sizeof (kScales) / sizeof (kScales[0]));

// The controllers the box always lists; the other control changes a clip holds, or a lane shows, follow by number.
struct ControllerChoice
{
    const char* label;
    const char* tag;      // the gutter's word
    PianoRollView::LaneControl control;
};
using Kind = MidiController::Kind;
inline constexpr ControllerChoice kControllerChoices[] = {
    { "Sustain (64)",     "SUS",  { Kind::Cc, 64 } },
    { "Mod wheel (1)",    "MOD",  { Kind::Cc, 1 } },
    { "Volume (7)",       "VOL",  { Kind::Cc, 7 } },
    { "Expression (11)",  "EXP",  { Kind::Cc, 11 } },
    { "Pitch bend",       "BEND", { Kind::Bend, 0 } },
    { "Channel pressure", "PRES", { Kind::Pressure, 0 } },
    { "Key pressure",     "KEY",  { Kind::KeyPressure, 0 } },
    { "Program change",   "PROG", { Kind::Program, 0 } } };

inline const ControllerChoice* usualChoice (const PianoRollView::LaneControl& control)
{
    for (const auto& c : kControllerChoices)
        if (c.control == control) return &c;
    return nullptr;
}

// A whole number typed in a dialog field, or -1 when it is not one (the step checks refuse -1 with their own reason).
inline int typedWhole (const juce::String& text)
{
    const auto t = text.trim();
    return (t.isNotEmpty() && t.length() <= 6 && t.containsOnly ("0123456789")) ? t.getIntValue() : -1;
}

inline bool samePoint (const MidiController& a, const MidiController& b)
{
    return std::abs (a.beat - b.beat) < 1.0e-9 && a.kind == b.kind && a.number == b.number && a.value == b.value && a.channel == b.channel;
}
} // namespace roll

struct PianoRollSnapshot
{
    bool valid = false;
    bool missing = false;
    bool isMidiTrack = false;
    bool trackArmed = false;
    juce::String trackName;
    MidiClip clip;
    std::vector<MidiNote> ghostNotes;
    double rate = roll::kFallbackRate;
    TempoMap tempo;
    Grid grid = Grid::Quarter;
    bool snapOn = true;
};
} // namespace olympus::gui
