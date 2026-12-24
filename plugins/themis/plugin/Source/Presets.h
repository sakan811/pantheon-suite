// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Parameters.h"

#include <pantheon/ui/Presets.h>

// The one factory preset (the plugin as it opens). What Themis judges against is what a preset is for: the target, the tolerance, the ceiling, the averaging, the device and the delivery. The user
// saves their own beside it. Auto reset is kept: it is how a person works, not what the master is for. The custom curve is not a parameter, so a preset holds the choice "Custom" and never the curve.
namespace params
{
inline const std::vector<ui::Preset>& presets()
{
    static const std::vector<ui::Preset> list { { "Default", {}, "The settings Themis opens with." } };
    return list;
}

inline bool keepsParameter (const juce::String& id) { return id == resetOnPlay; }
} // namespace params
