// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Edit.h"
#include "Session.h"

#include <functional>

// The DAWproject import, shared by import_session (the MCP server) and the Lib menu's "Import DAWproject session...". The file's tracks, faders,
// clips, automation, markers and tempo are made in one batch, so the import is one undo step and is all or nothing. `call` runs one tool
// (the server's own tool code), on the editor the caller passes: the server passes its editor, the window the editor it owns, so an import lands
// on the undo history of the window it was asked in. Both answers come from here, so they cannot drift apart.
namespace olympus::sessionimport
{
using Call = std::function<void (const juce::String& tool, const juce::var& args, juce::String& error)>;

// The most the stretches of one import may take in memory, together: each is held whole as 32-bit float from its render to the last clip that plays
// it, and a small file can ask for any number of them. A clip whose stretch would go past it is left out and named; a test passes a lower limit.
constexpr juce::int64 kMaxStretchBytes = 4LL * 1024 * 1024 * 1024;

struct Result
{
    bool ok = false;                    // imported, or (a dry run) checked
    juce::String why, fix;              // refused: what went wrong, and what to do about it
    bool dryRun = false;
    int tracks = 0, clips = 0, markers = 0, audioFiles = 0;
    bool tempoTaken = false;
    double tempoBpm = 0.0;              // a dry run: the tempo the file would set when it takes one, else 0
    juce::StringArray skipped;          // what did not come over, by name (dawproject::namedOnce)
    int skippedCount = 0;               // how many names there are; `skipped` holds the first of them when they are many
    juce::StringArray files;            // the audio written into the folder
    juce::String undoStep;
    bool canUndo = false;
};

// Reads `file` and makes the import, with `call`s for what a tool does; a dry run stops before anything is written. `folder` receives the audio the
// file holds (a clip plays it from there). Message thread. The audio is read and the stretches are rendered before the batch, without
// Session::lock; the window answers meanwhile (Editor::runSlow), so a project that changed in that time is refused.
Result run (Session& session, Editor& editor, const juce::File& file, const juce::File& folder, bool dryRun, const Call& call,
            juce::int64 maxStretchBytes = kMaxStretchBytes);
} // namespace olympus::sessionimport
