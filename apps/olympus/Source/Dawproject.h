// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Tempo.h"

#include <juce_core/juce_core.h>

#include <map>
#include <optional>
#include <vector>

// What a session file holds that Olympus can carry over, and the reader of the open DAWproject format (a zip holding project.xml and the audio): the
// tempo and the meter with their changes, the tracks with their fader, pan and mute, their volume and pan automation, the audio clips with their warp
// markers, the note clips and the markers. Everything else (plugins, other automation, sends, track groups, fades, loops) is listed by name in
// `skipped`, so an import never loses something without saying so. Written from the format's public description; docs/LIMITS.md says what was tried on
// files of another DAW, the tests read files they build.
namespace olympus::dawproject
{
// What an import reads or writes from a zip, by the size the zip's own table declares.
constexpr juce::int64 kMaxProjectXmlBytes = 64LL * 1024 * 1024;
// A name (and a unit) is cut to the first, and a clip whose audio file has a longer path than the second is left out: every clip and message repeats them.
constexpr int kMostNameLength = 200, kMostPathLength = 1000;
// The most markers of one import: each is a step that answers with the whole session.
constexpr int kMostMarkers = 1000;
constexpr juce::int64 kMaxAudioBytes = 4LL * 1024 * 1024 * 1024;

// One clip of the file, as it stands in the timeline around it (the arrangement, or the clip that holds it). Each number keeps the unit the file
// gave it, beats or seconds: only the importer knows the tempo it will be placed by.
struct ClipLevel
{
    double time = 0.0;                                    // where it starts in the timeline around it
    std::optional<double> duration;                       // in the unit of `time`; none: it ends at `playStop`, or where its content does
    double playStart = 0.0;                               // the place in its own content it starts at
    std::optional<double> playStop, loopStart, loopEnd;   // in the content's unit, as playStart; without a duration the reader makes playStop an end where the file gave a length
    bool timeInBeats = true, contentInBeats = true;
};

// A warp marker: the audio's second `content` plays at `time` of the clip's content.
struct WarpMarker
{
    double time = 0.0, content = 0.0;
};

// An audio clip: the clips it lies in, outermost first, itself last.
struct Clip
{
    juce::String name;
    std::vector<ClipLevel> levels;
    std::vector<WarpMarker> warps;   // strictly increasing in both; empty: the audio plays at its own speed from the content's start
    bool warpsInBeats = true;
    juce::String entry;              // the audio file's path inside the zip
};

// A note of a note clip: its start from the clip's start and its length, in beats, with the key, velocity (1-127) and channel (1-16) Olympus holds.
struct Note
{
    double beat = 0.0, durationBeats = 0.0;
    int key = 60, velocity = 100, channel = 1;
};

// A note clip of a notes track: its place on the arrangement in beats, and its notes (beats from the clip's start).
struct NoteClip
{
    juce::String name;
    double beat = 0.0, durationBeats = 0.0;
    std::vector<Note> notes;
};

// One point of an automation lane: its time in beats, its value (volume in dB, pan from 0, left, to 1), whether it is held until the next point, and
// whether its lane gives its times in beats: only then does the line to the next point run evenly in beats. `closes`: it is where a clip of
// automation ends, and comes before what begins there.
struct AutoPoint
{
    double beat = 0.0, value = 0.0;
    bool hold = false, inBeats = true, closes = false;
};

// The automation of one track's parameter ("volume" or "pan"), its points sorted by beat.
struct Automation
{
    juce::String parameter;
    std::vector<AutoPoint> points;
};

struct Track
{
    juce::String name, kind; // kind: "audio", "notes" or "other"
    double gainDb = 0.0, pan = 0.0;
    bool mute = false;
    std::vector<Clip> clips;
    std::vector<NoteClip> noteClips;
    std::vector<Automation> automation;
};

struct Marker { double time = 0.0; juce::String name; bool inBeats = true; };

struct Parsed
{
    std::vector<TempoPoint> tempo;   // empty: the file gives none
    std::vector<MeterPoint> meters;  // empty: the file gives none
    std::vector<Track> tracks;
    std::vector<Marker> markers;
    juce::StringArray skipped;       // as they were met: a name can be there more than once (namedOnce)
};

// The names for an answer: each once, in the order they were met, at most kMostNames and then a line "and N more". `count`: how many there are.
constexpr int kMostNames = 500;
juce::StringArray namedOnce (const juce::StringArray& names, int& count);

inline double numberAttr (const juce::XmlElement& e, const char* name, double fallback)
{
    const double v = e.getDoubleAttribute (name, fallback);
    return std::isfinite (v) ? v : fallback;
}

// Reads the whole file into `out`. False with `error` when it is no DAWproject or holds no tracks.
bool parse (const juce::File& file, Parsed& out, juce::String& error);

// Reads the file's tempo and meter, with their changes, into `out` (DawprojectTempo.cpp). What Olympus cannot hold is named in `out.skipped`.
void readTempo (const juce::XmlElement* transport, const juce::XmlElement* arrangement, Parsed& out);

// The audio files of a DAWproject. The zip is read once: it can hold 65535 entries, and an import can ask for 2000 of them.
class AudioArchive
{
public:
    explicit AudioArchive (const juce::File& zipFile);

    // Extracts one audio file into `folder` under its own file name (never a path from inside the zip), keeping an earlier file of another
    // source: a name in use gets a number. Returns the file written, or an empty File with `error` set.
    juce::File extract (const juce::String& entryPath, const juce::File& folder, juce::String& error);

private:
    juce::String name;                       // the zip's own
    juce::ZipFile zip;
    std::map<juce::String, int> entries;     // by path: the first entry of it
    std::map<juce::String, int> nextNumber;  // by the file written: the number the next one of that name, in any case, tries first
};
} // namespace olympus::dawproject
