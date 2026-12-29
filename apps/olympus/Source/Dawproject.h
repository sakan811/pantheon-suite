// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_core/juce_core.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

// Reads a session written in the open DAWproject format (a zip holding project.xml and the audio) into what Olympus can carry over: the tempo and
// the meter, the tracks with their fader, pan and mute, the audio clips and the markers. Everything else (plugins, automation, sends,
// warping, track groups, tempo and meter changes) is listed by name in `skipped`, so an import never loses something without saying so. Written from
// the format's public description, and tried by hand on three songs that another DAW wrote (docs/LIMITS.md says what came of it); the tests read
// files they build.
namespace olympus::dawproject
{
// What an import reads or writes from a zip, by the size the zip's own table declares.
constexpr juce::int64 kMaxProjectXmlBytes = 64LL * 1024 * 1024;
constexpr juce::int64 kMaxAudioBytes = 4LL * 1024 * 1024 * 1024;

struct Clip
{
    double time = 0.0, duration = 0.0, playStart = 0.0; // in `unit`; playStart in seconds, or in beats when `playStartInBeats` (the importer converts it with the tempo it uses for the length)
    bool playStartInBeats = false;
    juce::String entry;                                  // the audio file's path inside the zip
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

// One point of an automation lane: its time in beats and the value as the file gives it (linear gain for volume, normalised for pan).
struct AutoPoint
{
    double beat = 0.0, value = 0.0;
};

// The automation of one track's parameter ("volume" or "pan"), its points sorted by beat.
struct Automation
{
    juce::String parameter, unit;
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

struct Marker { double time = 0.0; juce::String name; };

struct Parsed
{
    double bpm = 0.0;
    int numerator = 0, denominator = 0;
    bool timeInBeats = true; // the arrangement's unit
    std::vector<Track> tracks;
    std::vector<Marker> markers;
    juce::StringArray skipped;
    juce::StringArray entries; // the audio files, once each
};

inline double numberAttr (const juce::XmlElement& e, const char* name, double fallback)
{
    const double v = e.getDoubleAttribute (name, fallback);
    return std::isfinite (v) ? v : fallback;
}

// A DAWproject real parameter: its `value` with the unit the file names (linear gain, decibels or normalised).
inline const juce::XmlElement* child (const juce::XmlElement& e, const char* tag) { return e.getChildByName (tag); }

inline bool parse (const juce::File& file, Parsed& out, juce::String& error)
{
    if (! file.existsAsFile()) { error = "There is no file " + file.getFullPathName() + "."; return false; }
    juce::ZipFile zip (file);
    const auto* entry = zip.getEntry ("project.xml");
    if (zip.getNumEntries() == 0 || entry == nullptr)
    {
        error = file.getFileName() + " is not a DAWproject file (a zip with a project.xml).";
        return false;
    }
    if (entry->uncompressedSize > kMaxProjectXmlBytes)
    {
        error = file.getFileName() + " holds a project.xml of " + juce::String (entry->uncompressedSize / (1024 * 1024)) + " MB, more than the " + juce::String (kMaxProjectXmlBytes / (1024 * 1024)) + " MB an import reads.";
        return false;
    }
    std::unique_ptr<juce::InputStream> in (zip.createStreamForEntry (*entry));
    const auto text = in != nullptr ? in->readEntireStreamAsString() : juce::String();
    const auto xml = juce::XmlDocument::parse (text);
    if (xml == nullptr || ! xml->hasTagName ("Project"))
    {
        error = "The project.xml of " + file.getFileName() + " is not a DAWproject project.";
        return false;
    }

    if (const auto* tr = child (*xml, "Transport"))
    {
        if (const auto* t = child (*tr, "Tempo"))
        {
            const double v = numberAttr (*t, "value", 0.0);
            if (v >= 20.0 && v <= 300.0) out.bpm = v;
            else out.skipped.add ("tempo " + juce::String (v) + " (Olympus holds 20 to 300 bpm)");
        }
        if (const auto* m = child (*tr, "TimeSignature"))
        {
            out.numerator = m->getIntAttribute ("numerator", 0);
            out.denominator = m->getIntAttribute ("denominator", 0);
        }
    }

    // tracks: depth first, a folder (a track holding tracks) is not itself a track
    std::vector<std::pair<juce::String, size_t>> byId; // the track's id -> index in out.tracks
    std::function<void (const juce::XmlElement&)> walk = [&] (const juce::XmlElement& parent)
    {
        for (const auto* t : parent.getChildWithTagNameIterator ("Track"))
        {
            const auto name = t->getStringAttribute ("name", "Track");
            const auto type = t->getStringAttribute ("contentType");
            if (t->getChildByName ("Track") != nullptr)
            {
                out.skipped.add ("track group '" + name + "' (its tracks are imported without the group)");
                walk (*t);
                continue;
            }
            Track tr;
            tr.name = name;
            tr.kind = type.contains ("audio") ? "audio" : type.contains ("notes") ? "notes" : "other";
            if (const auto* ch = child (*t, "Channel"))
            {
                if (const auto* v = child (*ch, "Volume"))
                {
                    const double value = numberAttr (*v, "value", 1.0);
                    const bool db = v->getStringAttribute ("unit") == "decibel";
                    tr.gainDb = db ? value : (value > 0.0 ? 20.0 * std::log10 (value) : -100.0);
                    tr.gainDb = juce::jlimit (-100.0, 12.0, tr.gainDb);
                }
                if (const auto* p = child (*ch, "Pan"))
                {
                    const double mn = numberAttr (*p, "min", 0.0), mx = numberAttr (*p, "max", 1.0);
                    if (mx > mn)
                        tr.pan = juce::jlimit (-1.0, 1.0, (numberAttr (*p, "value", (mn + mx) * 0.5) - mn) / (mx - mn) * 2.0 - 1.0);
                }
                if (const auto* m = child (*ch, "Mute"))
                    tr.mute = m->getBoolAttribute ("value", false);
                if (const auto* d = child (*ch, "Devices"))
                    if (d->getNumChildElements() > 0)
                        out.skipped.add ("plugins on '" + name + "' (" + juce::String (d->getNumChildElements()) + ")");
                if (const auto* s = child (*ch, "Sends"))
                    if (s->getNumChildElements() > 0)
                        out.skipped.add ("sends on '" + name + "' (" + juce::String (s->getNumChildElements()) + ")");
            }
            byId.push_back ({ t->getStringAttribute ("id"), out.tracks.size() });
            out.tracks.push_back (std::move (tr));
        }
    };
    if (const auto* st = child (*xml, "Structure"))
        walk (*st);

    if (const auto* arr = child (*xml, "Arrangement"))
    {
        std::function<void (const juce::XmlElement&, const juce::String&)> lanes = [&] (const juce::XmlElement& l, const juce::String& unit)
        {
            const auto thisUnit = l.getStringAttribute ("timeUnit", unit);
            const auto trackId = l.getStringAttribute ("track");
            // a time of this lane in beats (seconds go by the file's tempo, 120 bpm when it gives none)
            const auto toBeats = [&] (double t) { return thisUnit == "seconds" ? t * (out.bpm > 0.0 ? out.bpm : 120.0) / 60.0 : t; };
            Track* owner = nullptr;
            if (trackId.isNotEmpty())
            {
                for (auto& [id, index] : byId)
                {
                    if (id != trackId) continue;
                    owner = &out.tracks[index];
                    break;
                }
            }
            if (owner != nullptr)
            {
                auto& tr = *owner;
                if (const auto* clips = child (l, "Clips"))
                        for (const auto* c : clips->getChildWithTagNameIterator ("Clip"))
                        {
                            const auto* audio = child (*c, "Audio");
                            const auto* f = audio != nullptr ? child (*audio, "File") : nullptr;
                            if (f == nullptr && tr.kind == "notes" && child (*c, "Notes") != nullptr)
                            {
                                NoteClip nc;
                                nc.name = c->getStringAttribute ("name", tr.name);
                                nc.beat = toBeats (numberAttr (*c, "time", 0.0));
                                nc.durationBeats = toBeats (numberAttr (*c, "duration", 0.0));
                                for (const auto* n : child (*c, "Notes")->getChildWithTagNameIterator ("Note"))
                                {
                                    const int key = n->getIntAttribute ("key", -1);
                                    if (key < 0 || key > 127) { out.skipped.add ("a note on '" + tr.name + "' with no key 0-127 (left out)"); continue; }
                                    Note note;
                                    note.beat = toBeats (numberAttr (*n, "time", 0.0));
                                    note.durationBeats = juce::jmax (1.0 / 64.0, toBeats (numberAttr (*n, "duration", 0.0)));
                                    note.key = key;
                                    note.velocity = juce::jlimit (1, 127, (int) std::lround (juce::jlimit (0.0, 1.0, numberAttr (*n, "vel", 0.8)) * 127.0));
                                    note.channel = juce::jlimit (1, 16, n->getIntAttribute ("channel", 0) + 1);
                                    nc.notes.push_back (note);
                                }
                                const double loop = numberAttr (*c, "loopEnd", 0.0) - numberAttr (*c, "loopStart", 0.0);
                                if (loop > 0.0 && loop < numberAttr (*c, "duration", 0.0) - 1.0e-3) out.skipped.add ("the loop of the note clip '" + nc.name + "' on '" + tr.name + "' (its notes come in once)");
                                if (std::abs (numberAttr (*c, "playStart", 0.0)) > 1.0e-3) out.skipped.add ("the start inside the note clip '" + nc.name + "' on '" + tr.name + "' (it comes in from its first beat)");
                                if (nc.durationBeats <= 0.0) { out.skipped.add ("a note clip on '" + tr.name + "' with no length (left out)"); continue; }
                                tr.noteClips.push_back (nc);
                                continue;
                            }
                            if (f == nullptr)
                            {
                                out.skipped.add ((child (*c, "Notes") != nullptr ? "note clip '" : "clip '") + c->getStringAttribute ("name", tr.name) + "' on '" + tr.name + "' (not an audio file)");
                                continue;
                            }
                            Clip clip;
                            clip.time = numberAttr (*c, "time", 0.0);
                            clip.duration = numberAttr (*c, "duration", 0.0);
                            clip.playStart = numberAttr (*c, "playStart", 0.0);
                            clip.entry = f->getStringAttribute ("path");
                            clip.playStartInBeats = c->getStringAttribute ("contentTimeUnit", thisUnit) == "beats";
                            if (c->getChildByName ("Warps") != nullptr || audio->getChildByName ("Warps") != nullptr)
                                out.skipped.add ("warp markers of the clip on '" + tr.name + "'");
                            if (clip.duration <= 0.0 || clip.entry.isEmpty()) { out.skipped.add ("a clip on '" + tr.name + "' with no length or file"); continue; }
                            out.timeInBeats = thisUnit != "seconds";
                            tr.clips.push_back (clip);
                            out.entries.addIfNotAlreadyThere (clip.entry);
                        }
            }
            // automation: volume and pan of the track the lane names; any other parameter, or points with no track, are named in `skipped`
            for (const auto* pts : l.getChildWithTagNameIterator ("Points"))
            {
                if (owner == nullptr)
                {
                    out.skipped.add ("automation (" + pts->getStringAttribute ("unit", "points") + ")");
                    continue;
                }
                juce::String parameter = pts->getStringAttribute ("target", "");
                if (const auto* target = child (*pts, "Target"))
                    parameter = target->getStringAttribute ("parameter", parameter);
                const auto unitOfPoints = pts->getStringAttribute ("unit", "linear");
                Automation a;
                a.parameter = parameter;
                a.unit = unitOfPoints;
                for (const auto* p : pts->getChildWithTagNameIterator ("Point"))
                    a.points.push_back ({ toBeats (numberAttr (*p, "time", 0.0)), numberAttr (*p, "value", 0.0) });
                if (parameter != "volume" && parameter != "pan")
                    out.skipped.add ("automation of '" + (parameter.isEmpty() ? juce::String ("a parameter") : parameter) + "' on '" + owner->name + "' (only volume and pan are carried over)");
                else if (parameter == "volume" && unitOfPoints != "linear")
                    out.skipped.add ("automation of volume in " + unitOfPoints + " units on '" + owner->name + "' (only linear gain is carried over)");
                else if (a.points.empty())
                    out.skipped.add ("automation of " + parameter + " on '" + owner->name + "' with no points");
                else
                {
                    std::stable_sort (a.points.begin(), a.points.end(), [] (const AutoPoint& x, const AutoPoint& y) { return x.beat < y.beat; });
                    owner->automation.push_back (a);
                }
            }
            for (const auto* sub : l.getChildWithTagNameIterator ("Lanes"))
                lanes (*sub, thisUnit);
        };
        for (const auto* l : arr->getChildWithTagNameIterator ("Lanes"))
            lanes (*l, arr->getStringAttribute ("timeUnit", "beats"));
        if (const auto* markers = child (*arr, "Markers"))
            for (const auto* m : markers->getChildWithTagNameIterator ("Marker"))
                out.markers.push_back ({ numberAttr (*m, "time", 0.0), m->getStringAttribute ("name", "Marker") });
        // the whole song takes one tempo and one meter: a curve is a loss when it leaves them
        if (const auto* curve = child (*arr, "TempoAutomation"))
            for (const auto* p : curve->getChildIterator())
                if (p->hasAttribute ("value") && std::abs (numberAttr (*p, "value", out.bpm) - out.bpm) > 1.0e-3)
                {
                    out.skipped.add (out.bpm > 0.0 ? "tempo changes (only the tempo " + juce::String (out.bpm, 2) + " is carried over)" : juce::String ("tempo changes"));
                    break;
                }
        if (const auto* curve = child (*arr, "TimeSignatureAutomation"))
            for (const auto* p : curve->getChildWithTagNameIterator ("TimeSignaturePoint"))
                if (p->getIntAttribute ("numerator", out.numerator) != out.numerator || p->getIntAttribute ("denominator", out.denominator) != out.denominator)
                {
                    out.skipped.add (out.numerator > 0 ? "meter changes (only " + juce::String (out.numerator) + "/" + juce::String (out.denominator) + " is carried over)" : juce::String ("meter changes"));
                    break;
                }
        if (child (*arr, "Points") != nullptr) out.skipped.add ("automation of the arrangement");
    }
    if (out.tracks.empty())
    {
        error = file.getFileName() + " holds no tracks.";
        return false;
    }
    out.skipped.removeDuplicates (false);
    return true;
}

// Extracts one audio file of the zip into `folder` under its own file name (never a path from inside the zip), keeping an earlier file of another
// source: a name in use gets a number. Returns the file written, or an empty File with `error` set.
inline juce::File extract (const juce::File& zipFile, const juce::String& entryPath, const juce::File& folder, juce::String& error)
{
    juce::ZipFile zip (zipFile);
    const auto* entry = zip.getEntry (entryPath);
    if (entry == nullptr) { error = "The audio file '" + entryPath + "' is not in " + zipFile.getFileName() + "."; return {}; }
    if (entry->uncompressedSize > kMaxAudioBytes) { error = "The audio file '" + entryPath + "' is larger than the " + juce::String (kMaxAudioBytes / (1024 * 1024 * 1024)) + " GB an import extracts."; return {}; }
    const auto leaf = juce::File::createLegalFileName (juce::File (entryPath.replaceCharacter ('\\', '/')).getFileName());
    if (leaf.isEmpty() || leaf == "." || leaf == ".." || leaf.containsOnly (".")) { error = "The audio file name '" + entryPath + "' is not usable."; return {}; }
    if (! folder.isDirectory() && ! folder.createDirectory()) { error = "The folder " + folder.getFullPathName() + " cannot be made."; return {}; }
    auto target = folder.getChildFile (leaf);
    for (int n = 2; target.exists(); ++n)
        target = folder.getChildFile (juce::File (leaf).getFileNameWithoutExtension() + " " + juce::String (n) + juce::File (leaf).getFileExtension());
    std::unique_ptr<juce::InputStream> in (zip.createStreamForEntry (*entry));
    juce::FileOutputStream out (target);
    if (in == nullptr || ! out.openedOk() || out.writeFromInputStream (*in, -1) < 0)
    {
        target.deleteFile();
        error = "The audio file " + leaf + " cannot be written to " + folder.getFullPathName() + ".";
        return {};
    }
    return target;
}
} // namespace olympus::dawproject
