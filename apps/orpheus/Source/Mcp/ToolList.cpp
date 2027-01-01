// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// What the MCP server tells an agent: how to work here, and each tool with its arguments.

#include "../Mcp.h"

#include <pantheon/mcp/FileChecks.h>

namespace orpheus
{
using listen::object;
using listen::Pair;

namespace
{
juce::var prop (const char* type, const char* about) { return object ({ { "type", type }, { "description", about } }); }
juce::var tool (const char* name, const char* about, std::initializer_list<Pair> properties = {}, std::initializer_list<const char*> required = {})
{
    juce::Array<juce::var> needs;
    for (const auto* r : required) needs.add (r);
    return object ({ { "name", name }, { "description", about },
                     { "inputSchema", object ({ { "type", "object" }, { "properties", object (properties) }, { "required", needs }, { "additionalProperties", false } }) } });
}
} // namespace

juce::String McpServer::instructions()
{
    return "Orpheus tunes one solo vocal (or any line of one note at a time), offline, note by note. You do not need to hear: describe_vocal says in words and numbers what was sung, list_notes gives every note "
           "(pitch, cents off the scale, vibrato, drift, how it starts and ends, level), get_pitch_curve and view_pitch show the line itself. "
           "Work like this: open_audio; describe_vocal; set_key from the song (ask, or compare with the instruments: a key guessed from one voice can be wrong); correct_notes for the notes that are clearly off, "
           "often with an amount below 1 so it stays a singer; set_notes for single notes; then measure_output, which tracks the corrected audio again and says how far each note really is from the plan. "
           "Leave notes alone that are in tune, slides and blue notes that are meant, and vibrato. Notes are numbered from 0 in time order, and the numbers move when a note is split, merged, added or removed. "
           "Every edit is one step for undo, a note that is not edited stays the recording bit for bit, and the recording's file is never written. "
           "check_stems finds what is wrong with a file as audio (clipping, clicks, dropouts, hum): run it on a take before tuning. "
           "Numbers do not tell whether a tuned voice still sounds natural: say what you changed and ask the user to listen.";
}

juce::var McpServer::tools()
{
    const auto which = object ({ { "type", "array" }, { "items", object ({ { "type", "integer" } }) }, { "description", "The notes, by number" } });
    const auto from = prop ("number", "Only from here, in seconds (default 0)"), length = prop ("number", "How many seconds (default to the end)");
    const auto discard = prop ("boolean", "true: open it although the open session has edits that are not saved, and lose them");
    juce::Array<juce::var> list;
    list.add (tool ("open_audio", "Opens a recording of one voice, finds its notes and guesses the key. Answers with describe_vocal. Takes about a second per minute of audio.",
                    { { "file", prop ("string", "Path of the audio file") }, { "voice", prop ("string", "Where to look for the pitch: wide (default, 65-1100 Hz), low (65-400), mid (100-700), high (200-1100). A narrow one stops octave mistakes") }, { "discard", discard } }, { "file" }));
    list.add (tool ("open_project", "Opens a saved .orpheus project with its recording. Refused when the recording is not the one the project was made for.",
                    { { "file", prop ("string", "Path of the .orpheus file") }, { "audio", prop ("string", "Where the recording is now, if it has moved") }, { "discard", discard } }, { "file" }));
    list.add (tool ("save_project", "Saves the edit as a .orpheus project, which the Orpheus window opens too. The audio itself is not in it.",
                    { { "file", prop ("string", "Where to (default: the project that is open)") }, { "overwrite", prop ("boolean", "true: replace another file that is there") } }));
    list.add (tool ("export_wav", "Writes the corrected audio as a 24-bit WAV at the recording's rate. Never over the recording itself.",
                    { { "file", prop ("string", "Where to") }, { "overwrite", prop ("boolean", "true: replace a file that is there") } }, { "file" }));
    list.add (tool ("describe_vocal", "The take in words with the numbers behind them: range, how many notes are in tune, slightly and clearly off, flat or sharp all the way, vibrato, scoops, phrases with their line of notes and level, the notes furthest off, "
                                      "sound that no note covers (a breath, or a missed note), the key and tuning the notes point to, and what deserves a second look."));
    list.add (tool ("list_notes", "Every note: when, which pitch was sung and what plays now, cents off the scale (below 0 is flat), level, vibrato (rate, depth), drift, wobble, how far from its centre it starts and ends and how soon it settles, confidence. "
                                  "With 'bpm' also start_beats, duration_beats and pitch, as Olympus' add_notes takes them, and late_ms against the nearest sixteenth.",
                    { { "start_seconds", from }, { "length_seconds", length }, { "off_by_cents", prop ("number", "Only notes whose pitch now is at least this far off the scale") },
                      { "bpm", prop ("number", "The song's tempo, 20-400") }, { "first_beat_seconds", prop ("number", "Where beat 0 is in the recording (default 0)") } }));
    list.add (tool ("get_pitch_curve", "The pitch line itself as rows of seconds, sung MIDI pitch, planned MIDI pitch and level, at most 400 rows (5 ms apart when they fit). No pitch is null. For a slide, a scoop or a wrong cut.",
                    { { "start_seconds", from }, { "length_seconds", length } }));
    list.add (tool ("view_pitch", "The piano roll as a picture: notes as they play (filled; green in tune, orange, red), as sung (outline), the sung pitch (thin pink) and the planned one (dark). A few seconds at a time read best.",
                    { { "start_seconds", from }, { "length_seconds", length } }));
    list.add (tool ("set_key", "The scale notes are measured against and corrected to, the song's tuning, and the slide between notes. Moves no note by itself.",
                    { { "root", prop ("string", "C, C#, D ... B (Db and the like are read too)") }, { "scale", prop ("string", "Chromatic, Major, Minor, Harmonic Minor, Melodic Minor, Dorian, Phrygian, Lydian, Mixolydian, Major Pentatonic, Minor Pentatonic, Blues") },
                      { "a4_hz", prop ("number", "The song's reference pitch, 415-466 (default 440)") }, { "glide_ms", prop ("number", "How long notes moved by different amounts take to join, 0-200 (default 30)") } }));
    list.add (tool ("correct_notes", "Pulls notes to the nearest note of the scale, from where they were sung. Without 'notes' and 'off_by_cents', all of them.",
                    { { "amount", prop ("number", "0-1, how much of the way (default 1). 0.6-0.8 keeps more of the singer") }, { "notes", which }, { "off_by_cents", prop ("number", "Only notes sung at least this far off, so the good ones stay the recording") } }));
    list.add (tool ("set_notes", "Edits notes by number: any of the settings below, the others stay as they are. One undo step.",
                    { { "notes", which }, { "pitch", prop ("string", "The pitch to play: a note (A3, C#4, Bb3) on the song's tuning, or a MIDI number (57.2)") }, { "shift_cents", prop ("number", "Or: this far from where it was sung, -2400 to 2400") },
                      { "drift", prop ("number", "0-1: how much of the slow wander is taken out (0 as sung)") }, { "vibrato", prop ("number", "0-2: times the sung vibrato (1 as sung, 0 flat)") },
                      { "formant", prop ("number", "-12 to 12 semitones: vowel colour, the pitch stays") }, { "gain_db", prop ("number", "-12 to 12") },
                      { "transition", prop ("number", "0-1: how much of the sung slide into the note comes back, 40 ms each side of its start") } }, { "notes" }));
    list.add (tool ("reset_notes", "Puts notes back to how they were sung; without 'notes', all of them.", { { "notes", which } }));
    list.add (tool ("split_note", "Cuts the note at a time in two (20 ms at least on both sides). For two sung notes read as one.", { { "at_seconds", prop ("number", "Where to cut") } }, { "at_seconds" }));
    list.add (tool ("merge_notes", "Joins a note with the one after it. For one sung note read as two.", { { "note", prop ("integer", "The first of the two") } }, { "note" }));
    list.add (tool ("add_missed_note", "Looks again, with laxer limits, for a quiet or breathy note where none was found. Refused when there is no pitch there.", { { "at_seconds", prop ("number", "A time inside the note") } }, { "at_seconds" }));
    list.add (tool ("remove_added_notes", "Takes away notes that add_missed_note added.", { { "notes", which } }, { "notes" }));
    list.add (tool ("undo", "Takes the last edit back."));
    list.add (tool ("redo", "Does the undone edit again."));
    list.add (tool ("measure_output", "Tracks the corrected audio again, as if it were a new recording, and compares every note with its plan: error in cents, how far off the scale it is now, level change, vibrato that is left, and the peak. Do this before exporting."));
    list.add (pmcp::tool ("check_stems", juce::String (pmcp::checkStemsAbout()) + " Without 'files' the corrected audio of the open recording is checked, as export_wav would write it. Check the recording itself (its file) before you tune it.",
                          { { "files", pmcp::listOf ("string", "Paths of audio files, 1 to 64, mono or stereo, up to 30 minutes each") } }));
    return list;
}
} // namespace orpheus
