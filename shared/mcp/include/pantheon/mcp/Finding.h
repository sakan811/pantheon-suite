// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <string>
#include <utility>
#include <vector>

// One anomaly a check found, for a stem or for MIDI: what it is, how sure the check is, how often and where. Plain C++, no JUCE.
namespace pmcp
{
enum class Severity
{
    note,    // worth knowing, often meant
    warning, // probably a fault
    error    // a fault
};

// Where one of them is. What does not apply keeps its default and is not reported.
struct Place
{
    double seconds = -1.0, endSeconds = -1.0, beat = -1.0;
    int channel = -1, pitch = -1, track = -1;
};

struct Finding
{
    std::string kind; // a fixed word an agent can test for ("clipping")
    Severity severity = Severity::note;
    bool suspected = false; // the numbers fit a fault, but a sound made that way on purpose has the same ones
    std::string text;
    int count = 1;             // how many there are; `places` holds the first ones only
    std::vector<Place> places; // at most kPlacesListed
    double value = 0.0;
    std::string unit; // empty: `value` says nothing
};

inline constexpr size_t kPlacesListed = 10;

inline void addPlace (Finding& f, Place p)
{
    if (f.places.size() < kPlacesListed)
        f.places.push_back (p);
}
} // namespace pmcp
