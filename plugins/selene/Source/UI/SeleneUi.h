// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <pantheon/ui/Controls.h>
#include <pantheon/ui/Hardware.h>
#include <pantheon/ui/HardwareLookAndFeel.h>

// What the shared hardware kit (shared/ui) cannot know about Selene Poly: its nameplate words and display scales/colours.
namespace selene::gui
{
inline constexpr const char* kProjectWord = "Selene";
inline constexpr const char* kPluginWord = "Poly";

inline constexpr float kFilterMinHz = 20.0f;
inline constexpr float kFilterMaxHz = 20000.0f;
inline constexpr float kFilterFloorDb = -36.0f;
inline constexpr float kFilterCeilDb = 18.0f;

inline const juce::Colour kFilterCurve { colours::accent };    // the filter curve: the kit's data colour
inline const juce::Colour kScopeTrace { colours::highlight };  // the scope trace: the kit's read-out colour
inline const juce::Colour kChorusGlow { 0xff6a54b0 };         // twilight City Pop violet accent
} // namespace selene::gui
