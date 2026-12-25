// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The limits the server and the render and export paths enforce, in one place, so that `get_capabilities` reports the numbers the code
// uses and a test can check each against its behaviour (the README's `### Limits` says the same things in words).
namespace olympus::limits
{
inline constexpr double kRenderHours = 3.0;       // renderStems: the longest mix or stem
inline constexpr double kExportHours = 2.0;       // export_mix holds the mix as float in memory
inline constexpr double kAudioFileHours = 2.0;    // the longest audio file an import or a listening tool reads
inline constexpr double kTailSeconds = 60.0;      // the most tail a render or an export adds
inline constexpr int kExportRanges = 64;          // ranges in one export_mix call
inline constexpr int kNotesPerCall = 2000;        // describe_midi: most notes per clip per call
inline constexpr int kNotesDefaultPerCall = 500;  // describe_midi: the default
inline constexpr int kChangesListed = 200;        // transform_notes: changed notes listed (all are counted)
inline constexpr int kControllersPerCall = 500;  // add_controllers: controller events one call may add
inline constexpr int kNotesAddedPerCall = 500;    // add_notes and step_sequence: notes one call may add
inline constexpr int kControllersListed = 2000;   // describe_midi: most controller events per clip per call (500 by default)
inline constexpr int kNotesDeletedPerCall = 2000; // delete_notes: indices in one call
inline constexpr int kAutomationPointsSet = 5000; // set_automation: points in one call
inline constexpr int kAutomationPointsListed = 2000; // get_automation: most points per call (500 by default)
inline constexpr int kAutomationLanesListed = 200; // get_automation: lanes per call
inline constexpr int kBatchCalls = 50;            // batch: tool calls in one batch
inline constexpr int kListenBars = 1000;          // describe_arrangement and describe_harmony: the bars described
inline constexpr int kChordsListed = 200;         // describe_harmony: chords listed
inline constexpr int kFindingsListed = 12;        // describe_harmony: notes outside the key, and clashes, listed (all are counted)
inline constexpr double kSoundSeconds = 15.0;     // describe_sound: the longest stretch of a file
inline constexpr double kShortestRange = 0.1;     // analyze_audio and the listening tools: the shortest stretch measured, in seconds
inline constexpr int kTimeRows = 200;             // measure_over_time: rows in one answer (the steps are made wider past it)
} // namespace olympus::limits
