// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Reads a DAWproject file: its tracks, clips, notes, automation and markers (the tempo is read in DawprojectTempo.cpp), and extracts its audio.

#include "Dawproject.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>

namespace olympus::dawproject
{
namespace
{
const juce::XmlElement* child (const juce::XmlElement& e, const char* tag) { return e.getChildByName (tag); }

juce::String nameAttr (const juce::XmlElement& e, const juce::String& fallback) { return e.getStringAttribute ("name", fallback).substring (0, kMostNameLength); }

// The unit of an element: its own attribute, else the one it inherits.
bool inBeats (const juce::XmlElement& e, const char* attribute, bool inherited)
{
    const auto unit = e.getStringAttribute (attribute);
    return unit == "seconds" ? false : unit == "beats" ? true : inherited;
}

std::optional<double> optionalAttr (const juce::XmlElement& e, const char* name)
{
    if (! e.hasAttribute (name)) return {};
    const double v = e.getDoubleAttribute (name);
    return std::isfinite (v) ? std::optional<double> (v) : std::nullopt;
}

// A volume in decibels, from -100: `value` is a gain or (`decibel`) already in decibels. A fader at the bottom may be written as minus infinity.
double volumeDb (double value, bool decibel)
{
    if (std::isnan (value)) return -100.0;
    if (! decibel) return juce::Decibels::gainToDecibels (juce::jlimit (0.0, 1.0e6, value), -100.0);
    return juce::jlimit (-100.0, 100.0, value);
}

// A parameter of the file that automation can point at by its id.
struct Parameter
{
    enum class Kind { volume, pan, other };
    Kind kind = Kind::other;
    juce::String name, track;     // for the names in `skipped`: the file's ids mean nothing to a reader
    int owner = -1;               // the track in Parsed::tracks; -1: the master or a track group
    juce::String notCarried;      // why it stays out
    juce::String unit;
    double min = 0.0, max = 1.0;
};

// Some programs write a clip without a duration and put its length, not its end, in playStop. Such a file shows itself by a clip whose playStop is
// not after its playStart: before it no end can be, and at it the clip would be empty, which is hardly ever written (one split in the middle is).
// Then none of its playStops without a duration is read as an end.
bool playStopsAreLengths (const juce::XmlElement& arrangement)
{
    std::vector<const juce::XmlElement*> open { &arrangement };
    while (! open.empty())
    {
        const auto* e = open.back();
        open.pop_back();
        for (const auto* c : e->getChildIterator())
        {
            if (c->hasTagName ("Clip") && ! c->hasAttribute ("duration"))
                if (const auto stop = optionalAttr (*c, "playStop"); stop && *stop > 0.0 && *stop <= numberAttr (*c, "playStart", 0.0)) return true;
            if (c->hasTagName ("Lanes") || c->hasTagName ("Clips") || c->hasTagName ("Clip")) open.push_back (c);
        }
    }
    return false;
}

class Reader
{
public:
    explicit Reader (Parsed& p) : out (p) {}

    void read (const juce::XmlElement& project)
    {
        const auto* arrangement = child (project, "Arrangement");
        // the tempo first: a lane in seconds is placed by it
        readTempo (child (project, "Transport"), arrangement, out);
        TempoMap own;
        own.sampleRate = 1.0;   // a sample is a second here
        if (! out.tempo.empty()) own.points = out.tempo;
        tempo = TempoLookup (own);
        if (const auto* st = child (project, "Structure")) readTracks (*st);
        if (arrangement == nullptr) return;
        lengthStops = playStopsAreLengths (*arrangement);

        const bool beats = inBeats (*arrangement, "timeUnit", true);
        for (const auto* l : arrangement->getChildWithTagNameIterator ("Lanes")) readLanes (*l, beats, {});
        for (auto& t : out.tracks)
            for (auto& a : t.automation)
                std::stable_sort (a.points.begin(), a.points.end(), [] (const AutoPoint& x, const AutoPoint& y) { return x.beat < y.beat || (juce::exactlyEqual (x.beat, y.beat) && x.closes && ! y.closes); });
        if (const auto* markers = child (*arrangement, "Markers"))
        {
            const bool markerBeats = inBeats (*markers, "timeUnit", beats);
            int past = 0;
            for (const auto* m : markers->getChildWithTagNameIterator ("Marker"))
                if ((int) out.markers.size() >= kMostMarkers) ++past;
                else out.markers.push_back ({ numberAttr (*m, "time", 0.0), nameAttr (*m, "Marker"), markerBeats });
            if (past > 0) out.skipped.add (juce::String (past) + " markers after the first " + juce::String (kMostMarkers));
        }
        if (child (*arrangement, "Points") != nullptr) out.skipped.add ("automation of the arrangement");
    }

private:
    // Whose lane is being read: a track of the import, or only a name (the master, a track group), or nothing yet.
    struct Owner { int track = -1; juce::String name; };

    // ---- tracks ----------------------------------------------------------------------------------------------------------------

    // Where a clip without a duration ends, in its content's unit; none when the file says nothing.
    std::optional<double> stopOf (const juce::XmlElement& c) const
    {
        const auto stop = optionalAttr (c, "playStop");
        if (stop && lengthStops) return numberAttr (c, "playStart", 0.0) + *stop;
        return stop;
    }

    // Depth first; a track group (a track holding tracks) and the master are not themselves tracks of the import.
    void readTracks (const juce::XmlElement& parent)
    {
        for (const auto* t : parent.getChildWithTagNameIterator ("Track"))
        {
            const auto name = nameAttr (*t, "Track");
            const auto id = t->getStringAttribute ("id");
            const auto* ch = child (*t, "Channel");
            if (t->getChildByName ("Track") != nullptr)
            {
                out.skipped.add ("track group '" + name + "' (its tracks are imported without the group)");
                owners[id] = { -1, name };
                if (ch != nullptr) registerParameters (*ch, {}, name, -1, "a track group is not carried over");
                readTracks (*t);
                continue;
            }
            Track tr;
            tr.name = name;
            if (ch != nullptr) readChannel (*ch, tr);
            if (ch != nullptr && ch->getStringAttribute ("role") == "master")
            {
                if (std::abs (tr.gainDb) > 0.005) out.skipped.add ("the fader of the master '" + name + "' (" + juce::String (tr.gainDb, 1) + " dB)");
                if (std::abs (tr.pan) > 0.005) out.skipped.add ("the pan of the master '" + name + "'");
                if (tr.mute) out.skipped.add ("the mute of the master '" + name + "'");
                owners[id] = { -1, name };
                registerParameters (*ch, {}, name, -1, "the master's automation is not carried over");
                continue;
            }
            const auto type = t->getStringAttribute ("contentType");
            tr.kind = type.contains ("audio") ? "audio" : type.contains ("notes") ? "notes" : "other";
            const int index = (int) out.tracks.size();
            owners[id] = { index, name };
            if (ch != nullptr) registerParameters (*ch, {}, name, index, "only volume and pan are carried over");
            out.tracks.push_back (std::move (tr));
        }
    }

    // The fader, pan and mute; the channel's plugins and sends are named.
    void readChannel (const juce::XmlElement& ch, Track& tr)
    {
        if (const auto* v = child (ch, "Volume"))
        {
            const bool db = v->getStringAttribute ("unit") == "decibel";
            tr.gainDb = juce::jmin (12.0, volumeDb (v->getDoubleAttribute ("value", db ? 0.0 : 1.0), db));
        }
        if (const auto* p = child (ch, "Pan"))
        {
            const double mn = numberAttr (*p, "min", 0.0), mx = numberAttr (*p, "max", 1.0);
            if (mx > mn)
                tr.pan = juce::jlimit (-1.0, 1.0, (numberAttr (*p, "value", (mn + mx) * 0.5) - mn) / (mx - mn) * 2.0 - 1.0);
        }
        if (const auto* m = child (ch, "Mute"))
            tr.mute = m->getBoolAttribute ("value", false);
        if (const auto* d = child (ch, "Devices"))
            if (d->getNumChildElements() > 0)
                out.skipped.add ("plugins on '" + tr.name + "' (" + juce::String (d->getNumChildElements()) + ")");
        if (const auto* s = child (ch, "Sends"))
            if (s->getNumChildElements() > 0)
                out.skipped.add ("sends on '" + tr.name + "' (" + juce::String (s->getNumChildElements()) + ")");
    }

    // Everything of a channel that has an id. `holder` is the plugin or the send it belongs to, "" for the channel's own.
    void registerParameters (const juce::XmlElement& parent, const juce::String& holder, const juce::String& track, int owner, const char* notCarried)
    {
        for (const auto* e : parent.getChildIterator())
        {
            const auto tag = e->getTagName();
            Parameter p;
            const bool own = parent.hasTagName ("Channel");
            p.kind = own && tag == "Volume" ? Parameter::Kind::volume : own && tag == "Pan" ? Parameter::Kind::pan : Parameter::Kind::other;
            p.name = "'" + nameAttr (*e, tag) + "'" + holder;
            p.track = track;
            p.owner = owner;
            p.notCarried = notCarried;
            p.unit = e->getStringAttribute ("unit").substring (0, kMostNameLength);
            p.min = numberAttr (*e, "min", 0.0);
            p.max = numberAttr (*e, "max", 1.0);
            if (const auto id = e->getStringAttribute ("id"); id.isNotEmpty()) parameters[id] = p;
            auto within = holder;
            if (parent.hasTagName ("Devices")) within = " of '" + e->getStringAttribute ("deviceName", nameAttr (*e, tag)).substring (0, kMostNameLength) + "'";
            else if (tag == "Send") within = " of a send";
            registerParameters (*e, within, track, owner, notCarried);
        }
    }

    // ---- lanes -----------------------------------------------------------------------------------------------------------------

    // A length in beats from the arrangement's beat `from`, of `x` in beats or in seconds (by the file's own tempo).
    double beatsOf (double from, double x, bool beats) const { return beats ? x : tempo.samplesToBeats (tempo.beatsToSamples (from) + x) - from; }

    void readLanes (const juce::XmlElement& l, bool inherited, Owner owner)
    {
        const bool beats = inBeats (l, "timeUnit", inherited);
        if (const auto id = l.getStringAttribute ("track"); id.isNotEmpty())
        {
            const auto found = owners.find (id);
            owner = found != owners.end() ? found->second : Owner {};
        }
        for (const auto* clips : l.getChildWithTagNameIterator ("Clips"))
            for (const auto* c : clips->getChildWithTagNameIterator ("Clip"))
            {
                if (readPointsClip (*c, inBeats (*clips, "timeUnit", beats), owner)) continue;
                if (owner.track < 0)
                {
                    out.skipped.add ("clips on " + (owner.name.isNotEmpty() ? "'" + owner.name + "'" : juce::String ("a lane")) + " (no track of the import)");
                    break;
                }
                readClip (*c, inBeats (*clips, "timeUnit", beats), out.tracks[(size_t) owner.track], {}, {});
            }
        for (const auto* pts : l.getChildWithTagNameIterator ("Points")) readPoints (*pts, inBeats (*pts, "timeUnit", beats), owner);
        for (const auto* sub : l.getChildWithTagNameIterator ("Lanes")) readLanes (*sub, beats, owner);
    }

    // A clip of the arrangement, or one inside the clips `around` it: down to the audio file it plays.
    void readClip (const juce::XmlElement& c, bool beats, Track& tr, std::vector<ClipLevel> around, const juce::String& nameAround, bool alone = false)
    {
        const auto name = nameAttr (c, nameAround.isNotEmpty() ? nameAround : tr.name);
        const auto label = "'" + name + "' on '" + tr.name + "'";
        if (! c.getBoolAttribute ("enable", true)) { out.skipped.add ("clip " + label + " (switched off in the file, left out)"); return; }

        const auto* notes = child (c, "Notes");
        if (notes != nullptr && around.empty() && tr.kind == "notes") { readNoteClip (c, *notes, beats, tr); return; }

        ClipLevel level;
        level.timeInBeats = beats;
        level.contentInBeats = inBeats (c, "contentTimeUnit", beats);
        level.time = numberAttr (c, "time", 0.0);
        level.duration = optionalAttr (c, "duration");
        level.playStart = numberAttr (c, "playStart", 0.0);
        level.playStop = level.duration ? optionalAttr (c, "playStop") : stopOf (c);
        level.loopStart = optionalAttr (c, "loopStart");
        level.loopEnd = optionalAttr (c, "loopEnd");

        const auto* inner = child (c, "Clips");
        const auto* warps = child (c, "Warps");
        const auto* audio = warps != nullptr && child (*warps, "Audio") != nullptr ? child (*warps, "Audio") : child (c, "Audio");
        const auto* file = audio != nullptr ? child (*audio, "File") : nullptr;
        if (file == nullptr && inner == nullptr)
        {
            out.skipped.add ((notes != nullptr ? "note clip " : "clip ") + label + " (not an audio file)");
            return;
        }
        const bool endless = ! level.duration && ! level.playStop;
        if ((level.duration && *level.duration <= 0.0) || (around.empty() && endless) || (file != nullptr && file->getStringAttribute ("path").isEmpty()))
        {
            out.skipped.add ("a clip on '" + tr.name + "' with no length or file");
            return;
        }
        if (! level.duration && level.playStop && *level.playStop <= level.playStart) { out.skipped.add ("clip " + label + " (it has no length, left out)"); return; }
        if (around.size() >= 16) { out.skipped.add ("clip " + label + " (too many clips inside each other)"); return; }
        // a crossfade is a fade of a negative time
        if (numberAttr (c, "fadeInTime", 0.0) != 0.0 || numberAttr (c, "fadeOutTime", 0.0) != 0.0) out.skipped.add ("the fades of the clip " + label);
        if (alone && file != nullptr && contradictsItsLength (level, around.back()))
        {
            out.skipped.add ("the length of the clip " + label + " (the file gives " + juce::String (*level.duration, 3) + (beats ? " beats" : " s") + " beside an end at " + juce::String (*level.playStop, 1)
                             + (level.contentInBeats ? " beats" : " s") + " of its recording: it comes in up to that end)");
            level.duration.reset();
        }
        around.push_back (level);
        if (file == nullptr)
        {
            for (const auto* i : inner->getChildWithTagNameIterator ("Clip")) readClip (*i, inBeats (*inner, "timeUnit", level.contentInBeats), tr, around, name, inner->getNumChildElements() == 1);
            return;
        }

        Clip clip;
        clip.name = name;
        clip.entry = file->getStringAttribute ("path");
        if (clip.entry.length() > kMostPathLength)
        {
            out.skipped.add ("clip " + label + " (its audio file has a path of more than " + juce::String (kMostPathLength) + " characters, left out)");
            return;
        }
        if (file->getBoolAttribute ("external", false))
        {
            out.skipped.add ("the audio file '" + clip.entry + "' outside the project file (its clips on '" + tr.name + "' are left out)");
            return;
        }
        if (warps != nullptr && child (*warps, "Audio") == audio)
        {
            if (! readWarps (*warps, level.contentInBeats, label, clip)) return;
        }
        else if (warps != nullptr || audio->getChildByName ("Warps") != nullptr)
            out.skipped.add ("warp markers of the clip on '" + tr.name + "'");
        clip.levels = std::move (around);
        tr.clips.push_back (std::move (clip));
    }

    // One program wrote its only recording, over a clip of 764 beats, with a duration of 0.435 beats beside a playStop of 260.7 s: read as written,
    // a whole song is a click. So where a clip lies alone in another and both its own end and the clip around it are a hundred times its duration, the
    // duration is what is wrong. A slice among others, and one that is repeated, are short on purpose.
    bool contradictsItsLength (const ClipLevel& level, const ClipLevel& outer) const
    {
        constexpr double kTimes = 100.0;
        if (! level.duration || ! level.playStop || level.loopEnd || outer.loopEnd || ! outer.duration) return false;
        const double length = beatsOf (0.0, *level.duration, level.timeInBeats) * kTimes;
        return beatsOf (0.0, *level.playStop - level.playStart, level.contentInBeats) > length && beatsOf (0.0, *outer.duration, outer.timeInBeats) > length;
    }

    // The warp markers of a clip. False, with the clip named, when they give no way through the audio.
    bool readWarps (const juce::XmlElement& w, bool inherited, const juce::String& label, Clip& clip)
    {
        clip.warpsInBeats = inBeats (w, "timeUnit", inherited);
        for (const auto* p : w.getChildWithTagNameIterator ("Warp"))
            clip.warps.push_back ({ numberAttr (*p, "time", 0.0), numberAttr (*p, "contentTime", 0.0) });
        if (! clip.warps.empty() && inBeats (w, "contentTimeUnit", false))
        {
            out.skipped.add ("clip " + label + " (its warp markers give the audio's time in beats, left out)");
            return false;
        }
        std::stable_sort (clip.warps.begin(), clip.warps.end(), [] (const WarpMarker& a, const WarpMarker& b) { return a.time < b.time; });
        const auto together = [] (const WarpMarker& a, const WarpMarker& b) { return b.time - a.time < 1.0e-9 && std::abs (b.content - a.content) < 1.0e-9; };
        clip.warps.erase (std::unique (clip.warps.begin(), clip.warps.end(), together), clip.warps.end());
        for (size_t i = 1; i < clip.warps.size(); ++i)
            if (clip.warps[i].time <= clip.warps[i - 1].time || clip.warps[i].content <= clip.warps[i - 1].content)
            {
                out.skipped.add ("clip " + label + " (its warp markers do not run forwards, left out)");
                return false;
            }
        return true;
    }

    void readNoteClip (const juce::XmlElement& c, const juce::XmlElement& notes, bool beats, Track& tr)
    {
        const bool contentBeats = inBeats (c, "contentTimeUnit", beats), noteBeats = inBeats (notes, "timeUnit", contentBeats);
        NoteClip nc;
        nc.name = nameAttr (c, tr.name);
        nc.beat = beatsOf (0.0, numberAttr (c, "time", 0.0), beats);
        const double playStart = numberAttr (c, "playStart", 0.0);
        if (c.hasAttribute ("duration")) nc.durationBeats = beatsOf (nc.beat, numberAttr (c, "duration", 0.0), beats);
        else nc.durationBeats = beatsOf (nc.beat, stopOf (c).value_or (playStart) - playStart, contentBeats);
        for (const auto* n : notes.getChildWithTagNameIterator ("Note"))
        {
            const int key = n->getIntAttribute ("key", -1);
            if (key < 0 || key > 127) { out.skipped.add ("a note on '" + tr.name + "' with no key 0-127 (left out)"); continue; }
            Note note;
            note.beat = beatsOf (nc.beat, numberAttr (*n, "time", 0.0), noteBeats);
            note.durationBeats = juce::jmax (1.0 / 64.0, beatsOf (nc.beat + note.beat, numberAttr (*n, "duration", 0.0), noteBeats));
            note.key = key;
            note.velocity = juce::jlimit (1, 127, (int) std::lround (juce::jlimit (0.0, 1.0, numberAttr (*n, "vel", 0.8)) * 127.0));
            note.channel = juce::jlimit (1, 16, n->getIntAttribute ("channel", 0) + 1);
            nc.notes.push_back (note);
        }
        const double loop = beatsOf (nc.beat, numberAttr (c, "loopEnd", 0.0) - numberAttr (c, "loopStart", 0.0), contentBeats);
        if (loop > 0.0 && loop < nc.durationBeats - 1.0e-3) out.skipped.add ("the loop of the note clip '" + nc.name + "' on '" + tr.name + "' (its notes come in once)");
        if (std::abs (playStart) > 1.0e-3) out.skipped.add ("the start inside the note clip '" + nc.name + "' on '" + tr.name + "' (it comes in from its first beat)");
        if (nc.durationBeats <= 0.0) { out.skipped.add ("a note clip on '" + tr.name + "' with no length (left out)"); return; }
        tr.noteClips.push_back (std::move (nc));
    }

    // ---- automation ------------------------------------------------------------------------------------------------------------

    // Where a clip of automation lies, in beats, and how its content's times become beats of the arrangement.
    struct PointsWindow { double from = 0.0, to = 0.0, zero = 0.0; };   // zero: where the content's own time begins

    double beatIn (const PointsWindow& w, double time, bool beats) const
    {
        return juce::jlimit (-TempoMap::kMaxBeat, TempoMap::kMaxBeat, w.zero + beatsOf (w.zero, time, beats));
    }

    // A clip that holds automation, not sound or notes. False when it is another kind of clip.
    bool readPointsClip (const juce::XmlElement& c, bool beats, const Owner& owner)
    {
        if (child (c, "Points") == nullptr || child (c, "Notes") != nullptr || child (c, "Audio") != nullptr || child (c, "Warps") != nullptr || child (c, "Clips") != nullptr) return false;
        const auto label = "the automation clip '" + nameAttr (c, owner.name) + "' on " + (owner.name.isNotEmpty() ? "'" + owner.name + "'" : juce::String ("a lane"));
        if (! c.getBoolAttribute ("enable", true)) { out.skipped.add (label + " (switched off in the file, left out)"); return true; }
        // to a millionth of a beat, so that a clip begins exactly where the one before it ends
        const auto placed = [] (double beat) { return std::round (juce::jlimit (-TempoMap::kMaxBeat, TempoMap::kMaxBeat, beat) * 1.0e6) / 1.0e6; };
        const bool contentBeats = inBeats (c, "contentTimeUnit", beats);
        const double playStart = numberAttr (c, "playStart", 0.0);
        PointsWindow w;
        w.from = beatsOf (0.0, numberAttr (c, "time", 0.0), beats);
        if (const auto duration = optionalAttr (c, "duration")) w.to = w.from + beatsOf (w.from, *duration, beats);
        else w.to = w.from + beatsOf (w.from, stopOf (c).value_or (playStart) - playStart, contentBeats);
        w.from = placed (w.from);
        w.to = placed (w.to);
        w.zero = juce::jlimit (-TempoMap::kMaxBeat, TempoMap::kMaxBeat, w.from + beatsOf (w.from, -playStart, contentBeats));
        if (! (w.to > w.from)) { out.skipped.add (label + " (it has no length, left out)"); return true; }
        const double loop = beatsOf (w.from, numberAttr (c, "loopEnd", 0.0) - numberAttr (c, "loopStart", 0.0), contentBeats);
        if (loop > 0.0 && loop < w.to - w.from - 1.0e-3) out.skipped.add ("the loop of " + label + " (its points come in once)");
        for (const auto* pts : c.getChildWithTagNameIterator ("Points")) readPoints (*pts, inBeats (*pts, "timeUnit", contentBeats), owner, &w);
        return true;
    }

    // What is heard of the points of a clip: from its start, where its first value or its line already stands, to its end, where its last value stays.
    std::vector<AutoPoint> within (std::vector<AutoPoint> all, const PointsWindow& w) const
    {
        std::stable_sort (all.begin(), all.end(), [] (const AutoPoint& x, const AutoPoint& y) { return x.beat < y.beat; });
        const auto on = [this, &all] (size_t next, double beat)   // the line from the point before `next` to it, at `beat`: even in the unit of its lane
        {
            auto p = all[next - 1];
            const auto time = [this, &p] (double b) { return p.inBeats ? b : tempo.beatsToSamples (b); };
            if (! p.hold && next < all.size())
                if (const double from = time (p.beat), whole = time (all[next].beat) - from; whole > 0.0) p.value += (all[next].value - p.value) * (time (beat) - from) / whole;
            p.beat = beat;
            return p;
        };
        std::vector<AutoPoint> heard;
        size_t i = 0;
        while (i < all.size() && all[i].beat <= w.from) ++i;
        if (i > 0) heard.push_back (on (i, w.from));
        else if (! all.empty()) { heard.push_back (all.front()); heard.back().beat = w.from; heard.back().hold = true; }
        for (; i < all.size() && all[i].beat < w.to; ++i) heard.push_back (all[i]);
        if (i > 0 && i < all.size() && ! heard.back().hold) { heard.push_back (on (i, w.to)); heard.back().closes = true; }
        if (! heard.empty()) heard.back().hold = true;
        return heard;
    }

    // A curve goes to the track whose fader or pan its id names, wherever the lane stands; one that says "volume" or "pan" to its lane's track.
    void readPoints (const juce::XmlElement& pts, bool beats, const Owner& owner, const PointsWindow* clip = nullptr)
    {
        const auto* target = child (pts, "Target");
        const auto id = target != nullptr ? target->getStringAttribute ("parameter", pts.getStringAttribute ("target")) : pts.getStringAttribute ("target");
        const auto found = parameters.find (id);
        const bool byId = id.isNotEmpty() && found != parameters.end();
        int track = owner.track;
        bool volume = id == "volume";
        Parameter p;
        if (byId)
        {
            p = found->second;
            if (p.kind == Parameter::Kind::other || p.owner < 0)
            {
                out.skipped.add ("automation of " + p.name + " on '" + p.track + "' (" + p.notCarried + ")");
                return;
            }
            track = p.owner;
            volume = p.kind == Parameter::Kind::volume;
        }
        else if (owner.track < 0 && owner.name.isEmpty())
        {
            out.skipped.add ("automation (" + pts.getStringAttribute ("unit", "points") + ")");
            return;
        }
        else if (owner.track < 0 || (id != "volume" && id != "pan"))
        {
            const auto what = id.isNotEmpty() ? id.substring (0, kMostNameLength) : target != nullptr ? target->getStringAttribute ("expression", "a parameter") : juce::String ("a parameter");
            out.skipped.add ("automation of '" + what + "' on '" + owner.name + "' (only volume and pan are carried over)");
            return;
        }

        auto& tr = out.tracks[(size_t) track];
        const auto unit = pts.getStringAttribute ("unit", p.unit.isNotEmpty() ? p.unit : "linear").substring (0, kMostNameLength);
        const bool decibel = byId && unit == "decibel";
        if (volume && unit != "linear" && ! decibel)
        {
            out.skipped.add ("automation of volume in " + unit + " units on '" + tr.name + "' (only " + (byId ? "linear gain and decibels are" : "linear gain is") + " carried over)");
            return;
        }
        std::vector<AutoPoint> points;
        for (const auto* e : pts.getChildIterator())
        {
            if (! e->hasTagName ("Point") && ! e->hasTagName ("RealPoint")) continue;
            const double value = e->getDoubleAttribute ("value", 0.0);
            AutoPoint a;
            a.beat = clip != nullptr ? beatIn (*clip, numberAttr (*e, "time", 0.0), beats) : beatsOf (0.0, numberAttr (*e, "time", 0.0), beats);
            if (volume) a.value = volumeDb (value, decibel);
            else if (! byId) a.value = unit == "normalized" ? juce::jlimit (0.0, 1.0, value) : (juce::jlimit (-1.0, 1.0, value) + 1.0) * 0.5;
            else if (unit == "normalized" && p.unit != "normalized") a.value = juce::jlimit (0.0, 1.0, value);
            else a.value = p.max > p.min ? juce::jlimit (0.0, 1.0, (value - p.min) / (p.max - p.min)) : 0.5;
            if (! std::isfinite (a.value)) a.value = 0.5;
            const auto between = e->getStringAttribute ("interpolation");
            a.hold = between == "hold" || (between.isEmpty() && e->hasTagName ("RealPoint"));   // the format's rule for a point that does not say
            a.inBeats = beats;
            points.push_back (a);
        }
        if (clip != nullptr) points = within (std::move (points), *clip);
        const juce::String parameter = volume ? "volume" : "pan";
        if (points.empty()) { out.skipped.add ("automation of " + parameter + " on '" + tr.name + "' with no points"); return; }
        for (auto& a : tr.automation)
            if (a.parameter == parameter)
            {
                a.points.insert (a.points.end(), points.begin(), points.end());
                return;
            }
        tr.automation.push_back ({ parameter, std::move (points) });
    }

    Parsed& out;
    TempoLookup tempo { TempoMap {} };           // the file's own, 120 bpm when it gives none
    bool lengthStops = false;                    // playStopsAreLengths
    std::map<juce::String, Owner> owners;        // by the track's id
    std::map<juce::String, Parameter> parameters;
};
} // namespace

bool parse (const juce::File& file, Parsed& out, juce::String& error)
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

    Reader (out).read (*xml);
    if (out.tracks.empty())
    {
        error = file.getFileName() + " holds no tracks.";
        return false;
    }
    return true;
}

juce::StringArray namedOnce (const juce::StringArray& names, int& count)
{
    std::set<juce::String> met;
    juce::StringArray first;
    for (const auto& n : names)
        if (met.insert (n).second && first.size() < kMostNames) first.add (n);
    count = (int) met.size();
    if (count > kMostNames) first.add ("and " + juce::String (count - kMostNames) + " more");
    return first;
}

AudioArchive::AudioArchive (const juce::File& zipFile) : name (zipFile.getFileName()), zip (zipFile)
{
    for (int i = 0; i < zip.getNumEntries(); ++i) entries.emplace (zip.getEntry (i)->filename, i);
}

juce::File AudioArchive::extract (const juce::String& entryPath, const juce::File& folder, juce::String& error)
{
    const auto found = entries.find (entryPath);
    const auto* entry = found != entries.end() ? zip.getEntry (found->second) : nullptr;
    if (entry == nullptr) { error = "The audio file '" + entryPath + "' is not in " + name + "."; return {}; }
    if (entry->uncompressedSize > kMaxAudioBytes) { error = "The audio file '" + entryPath + "' is larger than the " + juce::String (kMaxAudioBytes / (1024 * 1024 * 1024)) + " GB an import extracts."; return {}; }
    const auto leaf = juce::File::createLegalFileName (juce::File (entryPath.replaceCharacter ('\\', '/')).getFileName());
    if (leaf.isEmpty() || leaf == "." || leaf == ".." || leaf.containsOnly (".")) { error = "The audio file name '" + entryPath + "' is not usable."; return {}; }
    if (! folder.isDirectory() && ! folder.createDirectory()) { error = "The folder " + folder.getFullPathName() + " cannot be made."; return {}; }
    auto target = folder.getChildFile (leaf);
    auto& n = nextNumber.emplace (target.getFullPathName().toLowerCase(), 2).first->second;
    for (; target.exists(); ++n)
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
