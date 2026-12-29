// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <functional>
#include <vector>

// Looks for the sounds a plugin really has on this machine, for the few plugins where that can be seen: by asking a fresh copy of the plugin for each sound, or by
// reading which libraries its maker's installer registered. What it finds is a finding, not the user's word (SoundLibrary.h): it is never kept without them.
namespace olympus::detect
{
// One way to look. Either `property` and `sounds` are set (the plugin's state names the sound it plays), or `folder` is (files that register libraries).
struct Way
{
    juce::String plugin;       // the plugin's name, or its first words
    juce::String property;     // the state's text value that holds the sound
    juce::StringArray sounds;  // every sound this way knows, in the plugin's own spelling
    juce::File folder;         // where the registrations are
    juce::String prefix;       // each is <prefix><library>.plist
    juce::StringArray marks;   // keys only a library's registration has, not a program's. Only looked for, never read: they can be licence data
    bool byFiles() const { return property.isEmpty(); }
};
// The ways this build knows.
std::vector<Way> knownWays();
// The way that fits a plugin's name; null: there is none.
const Way* wayFor (const std::vector<Way>& ways, const juce::String& plugin);

struct Found
{
    juce::StringArray have, missing; // missing: the plugin refused it. A library that is not registered is not in here: nothing says it was looked for
    juce::StringArray unsure;        // the plugin gave no clear answer (still loading, say)
    juce::StringArray notOnDisk;     // registered, but its folder is not there (a drive that is not connected, say)
    juce::String problem;            // why nothing can be said; the lists are then empty
    juce::String caution;            // what makes the finding weaker than it looks
};

// Asks `plugin` for each sound by putting its name into the plugin's own state, and reads back which one it kept: a plugin refuses a sound the user has no licence
// for by going back to another. A made-up name is asked for first and last, so a plugin that keeps anything is found out, and a refusal counts only when it is seen to go back (with no other sound taken that cannot be seen, and `caution` says so). `settle` runs after each state. Give it a copy.
Found askPlugin (juce::AudioProcessor& plugin, const Way& way, const std::function<void()>& settle);
// Reads the registrations in the way's folder (macOS; elsewhere `problem` says so).
Found readRegistrations (const Way& way);

// The text value `property` of a plugin's state, and the state with another text in its place. Empty when the state has none, or is not laid out as this code knows.
juce::String textInState (const juce::MemoryBlock& state, const juce::String& property);
juce::MemoryBlock withTextInState (const juce::MemoryBlock& state, const juce::String& property, const juce::String& text);
// A folder as an installer writes it ("Disk:Folder:Library:") as a path.
juce::String folderPath (const juce::String& written);
} // namespace olympus::detect
