// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_core/juce_core.h>

// What Olympus knows about how a kind of third-party plugin must be hosted (sample players, amp and effects modellers). Plain C++ on JUCE strings:
// no plugin is linked, the profile is chosen at run time from the name and maker the scan read. A plugin that matches nothing gets the default
// profile, which is the host's behaviour before profiles existed except for the load order below.
namespace olympus::profiles
{
enum class Kind { generic, sampler, ampModeller, multiFx };

struct Profile
{
    Kind kind = Kind::generic;
    const char* family = "";   // what the user sees ("Kontakt")
    // Prepare the instance (rate, block, stereo main bus) BEFORE its saved state is applied. A sampler loads its libraries from the state, and
    // does it against the rate and block it was prepared with; a state applied to an unprepared instance makes it load for its defaults.
    bool prepareBeforeState = false;
    // The plugin runs on the audio thread only, never on a helper thread (its instances share process-wide state, or it is not thread safe).
    bool serialOnly = false;
    // Milliseconds the message loop is pumped after the state is applied, so a plugin that loads samples or an amp model on its own thread
    // can finish before the first block. 0: none.
    int settleMs = 0;
    const char* note = "";     // one line for list_presets: how to choose a sound in this plugin
};

struct Rule { const char* match; Profile profile; };

// Matched in order, each against "name maker" in any case. The first hit wins.
inline const Rule* rules (int& count)
{
    static const Rule table[] = {
        { "kontakt",     { Kind::sampler,     "Kontakt",             true, true,  1500, "Libraries are chosen inside Kontakt's own window; save the project afterwards, the state keeps the loaded instruments. Load them once before pressing play." } },
        { "sampletank",  { Kind::sampler,     "SampleTank",          true, false, 1000, "Sounds are chosen in SampleTank's own window (its browser); presets of the host list only hold its patch banks." } },
        { "amplitube",   { Kind::ampModeller, "AmpliTube",           true, false,  500, "Presets are listed by list_presets where the plugin offers them; amps, cabs and pedals are chosen in its window." } },
        { "helix native",{ Kind::ampModeller, "Helix Native",        true, false,  500, "Presets are in the plugin's own window (setlists); the host list may be empty. Use get_plugin_state / set_plugin_state to keep a tone." } },
        { "helix",       { Kind::ampModeller, "Helix",               true, false,  500, "Presets are in the plugin's own window." } },
        { "guitar rig",  { Kind::ampModeller, "Guitar Rig",          true, false,  500, "Presets are in the plugin's own window." } },
        { "neural dsp",  { Kind::ampModeller, "Neural DSP",          true, false,  500, "Presets are in the plugin's own window; a licence prompt means it runs silent or in demo." } },
        { "ik multimedia",{ Kind::sampler,    "IK Multimedia",       true, false,  500, "Choose the sound in the plugin's own window." } },
        { "komplete",    { Kind::sampler,     "Native Instruments",  true, false, 1000, "Choose the sound in the plugin's own window." } },
        { "spectrasonics",{ Kind::sampler,    "Spectrasonics",       true, false, 1500, "Choose the patch in the plugin's own window; a library is large and loads on its own thread." } },
        { "omnisphere",  { Kind::sampler,     "Omnisphere",          true, false, 1500, "Choose the patch in the plugin's own window; a library is large and loads on its own thread." } },
        { "keyscape",    { Kind::sampler,     "Keyscape",            true, false, 1500, "Choose the patch in the plugin's own window." } },
        { "trilian",     { Kind::sampler,     "Spectrasonics",       true, false, 1500, "Choose the patch in the plugin's own window." } },
        { "eastwest",    { Kind::sampler,     "EastWest Play",       true, false, 1500, "Choose the library in the plugin's own window." } },
        { "spitfire",    { Kind::sampler,     "Spitfire",            true, false, 1000, "Choose the sound in the plugin's own window." } },
    };
    count = (int) (sizeof (table) / sizeof (table[0]));
    return table;
}

inline Profile profileFor (const juce::String& name, const juce::String& maker = {})
{
    const auto haystack = (name + " " + maker).toLowerCase();
    int count = 0;
    const auto* table = rules (count);
    for (int i = 0; i < count; ++i)
        if (haystack.contains (table[i].match))
            return table[i].profile;
    return {};
}

inline const char* kindName (Kind k)
{
    switch (k)
    {
        case Kind::sampler:     return "sampler";
        case Kind::ampModeller: return "amp_modeller";
        case Kind::multiFx:     return "multi_fx";
        default:                return "generic";
    }
}

// True when `query` (a word or part of a name or maker, or a kind such as "sampler" or "amp") describes this plugin. Empty matches all.
inline bool matches (const juce::String& query, const juce::String& name, const juce::String& maker, const Profile& p)
{
    const auto q = query.trim().toLowerCase();
    if (q.isEmpty())
        return true;
    if ((name + " " + maker).toLowerCase().contains (q))
        return true;
    if (juce::String (p.family).toLowerCase().contains (q))
        return true;
    if (q == "sampler" || q == "sample" || q == "instrument" || q == "library")
        return p.kind == Kind::sampler;
    if (q == "amp" || q == "amps" || q == "guitar" || q == "modeller" || q == "modeler")
        return p.kind == Kind::ampModeller;
    return false;
}
}
