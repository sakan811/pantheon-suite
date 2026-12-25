// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_core/juce_core.h>

#include <cmath>
#include <vector>

namespace olympus
{
// The rates an export can be written at; 0 is the session's own.
inline constexpr int kExportRates[] = { 44100, 48000, 88200, 96000, 176400, 192000 };
inline bool isExportRate (int rate)
{
    for (const int r : kExportRates)
        if (r == rate) return true;
    return rate == 0;
}

// An export profile the user saved: every choice of an export but the folder and the ranges. They are in settings.xml, which the window and the
// server share (Settings::saveShared).
struct SavedExportProfile
{
    juce::String name;
    int bits = 24;
    bool dither = false;
    int normalise = 0;            // 0 none, 1 to `target` LUFS, 2 to `target` dBTP (exportmix::Normalise)
    double target = 0.0, ceilingDb = -1.0;
    juce::String format = "wav";  // wav, flac or aiff
    bool mono = false;
    int sampleRate = 0;           // 0: the session's
    bool stems = false;

    void write (juce::XmlElement& parent) const
    {
        auto* e = parent.createNewChildElement ("ExportProfile");
        e->setAttribute ("name", name);
        e->setAttribute ("bits", bits);
        e->setAttribute ("dither", dither ? 1 : 0);
        e->setAttribute ("normalise", normalise);
        e->setAttribute ("target", target);
        e->setAttribute ("ceiling", ceilingDb);
        e->setAttribute ("format", format);
        e->setAttribute ("mono", mono ? 1 : 0);
        e->setAttribute ("sampleRate", sampleRate);
        e->setAttribute ("stems", stems ? 1 : 0);
    }

    // False for one that no export could use (a file edited by hand): it is left out.
    bool read (const juce::XmlElement& e)
    {
        name = e.getStringAttribute ("name").trim();
        bits = e.getIntAttribute ("bits", 24);
        dither = e.getBoolAttribute ("dither", false);
        normalise = e.getIntAttribute ("normalise", 0);
        target = e.getDoubleAttribute ("target", 0.0);
        ceilingDb = e.getDoubleAttribute ("ceiling", -1.0);
        format = e.getStringAttribute ("format", "wav");
        mono = e.getBoolAttribute ("mono", false);
        sampleRate = e.getIntAttribute ("sampleRate", 0);
        stems = e.getBoolAttribute ("stems", false);
        const auto level = [] (double v) { return std::isfinite (v) && v >= -60.0 && v <= 0.0; };
        return name.isNotEmpty() && (bits == 16 || bits == 24 || bits == 32) && normalise >= 0 && normalise <= 2 && level (target) && level (ceilingDb)
               && (format == "wav" || ((format == "flac" || format == "aiff") && bits != 32)) && ! (dither && bits == 32) && isExportRate (sampleRate);
    }
};

inline constexpr int kMaxExportProfiles = 50, kMaxExportProfileName = 60;

inline const SavedExportProfile* findSaved (const std::vector<SavedExportProfile>& list, const juce::String& name)
{
    for (const auto& p : list)
        if (p.name.equalsIgnoreCase (name.trim())) return &p;
    return nullptr;
}
} // namespace olympus
