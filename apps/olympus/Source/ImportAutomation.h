// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Dawproject.h"
#include "Tempo.h"

// Keeps the fader and pan lines of an imported session file even in beats: a lane of Olympus runs evenly in time between its points.
namespace olympus::sessionimport
{
// The most points one import adds for this: they cost time and memory, and a file can ask for millions.
constexpr size_t kMostLineBends = 100000;
// Sorts every lane's points by beat, and gives a line whose times are in beats the points it needs to follow the tempo `map`. A line that needs
// more than an import adds stays even in time, and its lane is named in `skipped`.
void evenInBeats (std::vector<dawproject::Track>& tracks, const TempoMap& map, juce::StringArray& skipped);
} // namespace olympus::sessionimport
