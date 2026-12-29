// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Finding.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <tuple>

// Finds what is wrong with a set of MIDI notes and controllers: hung notes, doubles, overlaps, ghost notes, notes far from the rest in pitch, time or
// velocity, notes outside the key or the instrument, and controllers left on. Plain C++, no JUCE.
namespace pmcp
{
struct MidiNote
{
    int track = 0, channel = 1, pitch = 60, velocity = 100; // channel 1-16; 10 is drums, where pitch means nothing
    double start = 0.0, end = 0.0;                          // seconds
    double startBeat = 0.0, endBeat = 0.0;
    bool closed = true; // false: no note-off was found
};
struct MidiControl
{
    int track = 0, channel = 1;
    bool bend = false; // else the sustain pedal
    int value = 0;     // pedal 0-127, bend 0-16383
    double seconds = 0.0, beat = 0.0;
};
struct MidiTempo { double seconds = 0.0, beat = 0.0, bpm = 120.0; };
struct MidiPart
{
    std::vector<MidiNote> notes;
    std::vector<MidiControl> controls;
    std::vector<MidiTempo> tempos;
    double ticksPerBeat = 0.0; // of the file; 0: not from one
    int strayOffs = 0;      // note-offs that ended nothing
    bool beatsKnown = true; // false: a file timed in SMPTE frames has no beats, so no grid
};
struct MidiOptions
{
    int lowest = 0, highest = 127; // what the instrument can play
    int root = -1;                 // of the key, 0 is C; -1: guessed from the notes
    bool minor = false;
    bool timing = true;            // false: played freely, no grid is looked for
};

struct MidiReport
{
    std::vector<Finding> findings;
    int root = -1; // the key the notes were held against; -1: none fits well enough
    bool minor = false;
    double inKey = 0.0;  // the share of the notes' time inside it
    double gridBeats = 0.0; // the grid most notes sit on; 0: none
};

namespace midi
{
inline constexpr int kDrums = 10;
inline constexpr double kShortNote = 0.010, kGhostNote = 0.050, kSameTime = 0.005; // seconds
inline constexpr int kGhostVelocity = 20, kFewNotes = 12, kCluster = 11;
inline constexpr double kGridTolerance = 0.020, kOffGrid = 0.035, kOnTheTick = 0.0012; // seconds
inline constexpr double kKeyFit = 0.92;

inline Place placeOf (const MidiNote& n) { return { n.start, n.end, n.startBeat, n.channel, n.pitch, n.track }; }

inline double percentile (std::vector<double> v, double p)
{
    if (v.empty())
        return 0.0;
    std::sort (v.begin(), v.end());
    return v[(size_t) std::llround (p * (double) (v.size() - 1))];
}

// Collects the notes one check picks out into a finding, when there are any.
class Collect
{
public:
    Collect (const char* kind, Severity s, bool suspected, std::string text)
    {
        f.kind = kind;
        f.severity = s;
        f.suspected = suspected;
        f.text = std::move (text);
        f.count = 0;
    }
    void add (Place p) { ++f.count; addPlace (f, p); }
    void worst (double value, const char* unit)
    {
        if (f.unit.empty() || std::fabs (value) > std::fabs (f.value))
            f.value = std::round (10.0 * value) / 10.0;
        f.unit = unit;
    }
    void into (std::vector<Finding>& out) { if (f.count > 0) out.push_back (f); }
    int count() const { return f.count; }

private:
    Finding f;
};

inline bool inScale (int pitch, int root, bool minor)
{
    static constexpr std::array<bool, 12> major { true, false, true, false, true, true, false, true, false, true, false, true };
    // the natural minor and the raised seventh: the leading note of a minor key is no fault
    static constexpr std::array<bool, 12> minorScale { true, false, true, true, false, true, false, true, true, false, true, true };
    const auto step = (size_t) (((pitch - root) % 12 + 12) % 12);
    return minor ? minorScale[step] : major[step];
}

using Part = std::vector<const MidiNote*>;

inline void checkTiming (const std::map<std::pair<int, int>, Part>& parts, const MidiPart& m, MidiReport& r)
{
    const auto secondsPerBeat = [&m] (double beat)
    {
        double bpm = 120.0;
        for (const auto& t : m.tempos)
            if (t.beat <= beat + 1e-9 && t.bpm > 0.0) bpm = t.bpm;
        return 60.0 / bpm;
    };
    const auto off = [&] (const MidiNote& n, double grid) { return (n.startBeat - grid * std::round (n.startBeat / grid)) * secondsPerBeat (n.startBeat); };
    std::vector<const MidiNote*> all;
    for (const auto& [id, part] : parts)
        all.insert (all.end(), part.begin(), part.end());
    if ((int) all.size() < kFewNotes)
        return;
    for (const double grid : { 1.0, 0.5, 0.25, 1.0 / 3.0, 0.125 })
    {
        // a grid finer than five tolerances catches notes by chance
        size_t on = 0, fair = 0;
        for (const auto* n : all)
        {
            fair += grid * secondsPerBeat (n->startBeat) >= 5.0 * kGridTolerance ? 1u : 0u;
            on += std::fabs (off (*n, grid)) <= kGridTolerance ? 1u : 0u;
        }
        if (fair != all.size() || (double) on < 0.8 * (double) all.size())
            continue;
        r.gridBeats = grid;
        // Written there, on a grid so fine that a slip falls near it too: one note alone is no proof, a run or a tuplet is. So another note of the
        // part has to be on the same fine grid beside it, and off the main one.
        const auto exactly = [&] (const MidiNote& n, double fine)
        {
            const double halfTick = m.ticksPerBeat > 0.0 ? 0.55 * secondsPerBeat (n.startBeat) / m.ticksPerBeat : 0.0; // what writing it in ticks moves it
            return std::fabs (off (n, fine)) <= std::max (kOnTheTick, halfTick);
        };
        const auto inARun = [&] (const MidiNote& n)
        {
            const auto& part = parts.at ({ n.track, n.channel });
            for (const double fine : { 1.0 / 16.0, 1.0 / 12.0, 1.0 / 5.0, 1.0 / 7.0 })
                if (exactly (n, fine))
                    for (auto it = std::lower_bound (part.begin(), part.end(), n.startBeat - 2.1 * fine, [] (const MidiNote* a, double beat) { return a->startBeat < beat; });
                         it != part.end() && (*it)->startBeat <= n.startBeat + 2.1 * fine; ++it)
                        if (std::fabs ((*it)->startBeat - n.startBeat) > 0.5 * fine && exactly (**it, fine) && std::fabs (off (**it, grid)) > kGridTolerance)
                            return true;
            return false;
        };
        Collect c ("off_grid", Severity::warning, true, "Most notes sit on one grid and these do not: a slip, or a push or a triplet that is meant.");
        for (const auto* n : all)
        {
            const double late = off (*n, grid);
            const bool finer = std::fabs (off (*n, 0.125)) <= 0.008 || std::fabs (off (*n, 1.0 / 6.0)) <= 0.008 || inARun (*n);
            if (std::fabs (late) > kOffGrid && ! finer)
            {
                c.add (placeOf (*n));
                c.worst (1000.0 * late, "ms late, the furthest (below 0: early)");
            }
        }
        c.into (r.findings);
        return;
    }
}

inline void checkKey (const std::map<std::pair<int, int>, Part>& parts, const MidiOptions& o, MidiReport& r)
{
    std::array<double, 12> weight {};
    double total = 0.0;
    int notes = 0;
    for (const auto& [id, part] : parts)
        if (id.second != kDrums)
            for (const auto* n : part)
            {
                const double w = std::clamp (n->end - n->start, 0.0, 4.0);
                weight[(size_t) (n->pitch % 12)] += w;
                total += w;
                ++notes;
            }
    if (total <= 0.0)
        return;
    const auto fit = [&] (int root, bool minor) { double in = 0.0; for (int p = 0; p < 12; ++p) in += inScale (p, root, minor) ? weight[(size_t) p] : 0.0; return in / total; };
    r.root = o.root;
    r.minor = o.minor;
    if (o.root < 0)
    {
        if (notes < 16)
            return;
        double best = 0.0;
        for (int minor = 0; minor < 2; ++minor)
            for (int root = 0; root < 12; ++root)
            {
                // a relative pair shares its notes: the one whose chord sounds longer wins
                const double chord = (weight[(size_t) root] + weight[(size_t) ((root + (minor != 0 ? 3 : 4)) % 12)] + weight[(size_t) ((root + 7) % 12)]) / total, score = fit (root, minor != 0) + 0.1 * chord;
                if (score > best) { best = score; r.root = root; r.minor = minor != 0; }
            }
        if (fit (r.root, r.minor) < kKeyFit) { r.root = -1; return; }
    }
    r.inKey = fit (r.root, r.minor);
    Collect c ("out_of_key", o.root >= 0 ? Severity::warning : Severity::note, true, "Notes outside the key: a wrong note, or a borrowed chord or passing note that is meant.");
    for (const auto& [id, part] : parts)
        if (id.second != kDrums)
            for (const auto* n : part)
                if (! inScale (n->pitch, r.root, r.minor))
                    c.add (placeOf (*n));
    c.into (r.findings);
}

inline void checkPart (const Part& part, int channel, const MidiPart& m, const MidiOptions& o, std::vector<Finding>& out)
{
    const bool drums = channel == kDrums;
    Collect zero ("zero_length", Severity::error, false, "Notes with no length: most instruments never play them.");
    Collect brief ("very_short", Severity::warning, true, "Notes under 10 ms: too short to be heard as a note, often left by an edit or a transcription.");
    Collect ghost ("ghost_note", Severity::warning, true, "Notes that are both very short (under 50 ms) and very soft (velocity 20 or less): typical slips of a transcription or a brushed key.");
    Collect range ("out_of_range", Severity::error, false, "Notes the instrument cannot play (outside the range you gave).");
    Collect twice ("duplicate", Severity::warning, false, "The same note twice at the same time: it plays louder and hollow, and uses two voices.");
    Collect overlap ("overlap", Severity::warning, false, "A note starts while the same pitch still sounds: the first note-off may cut the second one short.");
    Collect stuck ("very_long", Severity::warning, true, "Notes many times longer than the rest of the part: a note-off that came far too late, or a held note that is meant.");
    Collect cluster ("cluster", Severity::warning, true, "More than ten notes at one moment in one part: pasted twice, a transcription's guess, or a sweep.");

    std::vector<double> lengths, pitches, velocities;
    for (const auto* n : part)
    {
        if (n->closed) lengths.push_back (n->end - n->start);
        pitches.push_back (n->pitch);
        velocities.push_back (n->velocity);
    }
    const double usual = percentile (lengths, 0.5);
    std::map<int, const MidiNote*> last; // the note of each pitch that sounds longest
    for (size_t i = 0; i < part.size(); ++i)
    {
        const auto& n = *part[i];
        const double length = n.end - n.start;
        if (! drums && n.closed)
        {
            if (length <= 0.0) zero.add (placeOf (n));
            else if (n.velocity <= kGhostVelocity && length < kGhostNote) ghost.add (placeOf (n));
            else if (length < kShortNote) brief.add (placeOf (n));
        }
        if (! drums && (n.pitch < o.lowest || n.pitch > o.highest)) range.add (placeOf (n));
        if (! drums && n.closed && (int) lengths.size() >= kFewNotes && length > 8.0 * usual && (m.beatsKnown ? n.endBeat - n.startBeat > 16.0 : length > 10.0))
        {
            stuck.add (placeOf (n));
            stuck.worst (length, "seconds, the longest");
        }
        if (const auto before = last.find (n.pitch); before != last.end())
        {
            if (n.start - before->second->start <= kSameTime) twice.add (placeOf (n));
            else if (! drums && before->second->closed && n.start < before->second->end - 0.001) overlap.add (placeOf (n));
        }
        if (auto& l = last[n.pitch]; l == nullptr || n.end >= l->end || n.start > l->end) l = &n;
        if (! drums && (i == 0 || n.start - part[i - 1]->start > kSameTime))
        {
            size_t together = i;
            while (together < part.size() && part[together]->start - n.start <= kSameTime) ++together;
            if ((int) (together - i) >= kCluster) { cluster.add (placeOf (n)); cluster.worst ((double) (together - i), "notes at once, the most"); }
        }
    }
    for (auto* c : { &zero, &brief, &ghost, &range, &twice, &overlap, &stuck, &cluster })
        c->into (out);
    if (drums || (int) part.size() < kFewNotes)
        return;

    const double low = percentile (pitches, 0.05), high = percentile (pitches, 0.95);
    Collect far ("pitch_outlier", Severity::warning, true, "Notes more than an octave and a half away from nearly all others of the part: an octave slip, or a keyswitch or accent that is meant.");
    for (const auto* n : part)
        if (n->pitch < low - 18.0 || n->pitch > high + 18.0)
            far.add (placeOf (*n));
    far.into (out);

    const double middle = percentile (velocities, 0.5);
    std::vector<double> spread;
    for (const double v : velocities) spread.push_back (std::fabs (v - middle));
    const double limit = std::max (35.0, 9.0 * percentile (spread, 0.5));
    Collect loud ("velocity_outlier", Severity::note, true, "Notes far louder or softer than the rest of the part: an accident, or an accent that is meant.");
    for (const auto* n : part)
        if (std::fabs (n->velocity - middle) > limit) { loud.add (placeOf (*n)); loud.worst (n->velocity - middle, "velocity from the middle one, the furthest"); }
    if (loud.count() * 20 <= (int) part.size())
        loud.into (out);
    if (part.size() >= 16 && percentile (velocities, 0.0) >= percentile (velocities, 1.0))
    {
        Collect flat ("flat_velocity", Severity::note, true, "Every note of the part has the same velocity: drawn or stepped in, and it may sound like a machine.");
        flat.add ({ -1.0, -1.0, -1.0, channel, -1, part.front()->track });
        flat.worst (middle, "velocity");
        flat.into (out);
    }
}
} // namespace midi

inline MidiReport checkMidi (const MidiPart& m, const MidiOptions& o = {})
{
    using namespace midi;
    MidiReport r;
    std::map<std::pair<int, int>, Part> parts; // by track and channel
    for (const auto& n : m.notes)
        parts[{ n.track, n.channel }].push_back (&n);
    for (auto& [id, part] : parts)
        std::stable_sort (part.begin(), part.end(), [] (const MidiNote* a, const MidiNote* b) { return a->start < b->start; });
    if (m.notes.empty())
    {
        Finding f;
        f.kind = "no_notes";
        f.severity = Severity::error;
        f.text = "There is not one note in it.";
        r.findings.push_back (f);
        return r;
    }

    Collect hung ("hung_note", Severity::error, false, "Notes that are never ended: they sound for ever on an instrument that holds. They were read as lasting to the end.");
    for (const auto& n : m.notes)
        if (! n.closed) hung.add (placeOf (n));
    hung.into (r.findings);
    if (m.strayOffs > 0)
    {
        Finding f;
        f.kind = "stray_note_off";
        f.count = m.strayOffs;
        f.text = "Note-offs that end no note: harmless, but a sign of notes lost in an edit.";
        r.findings.push_back (f);
    }
    for (const auto& [id, part] : parts)
        checkPart (part, id.second, m, o, r.findings);
    if (o.timing && m.beatsKnown)
        checkTiming (parts, m, r);
    checkKey (parts, o, r);

    std::map<std::tuple<int, int, bool>, const MidiControl*> last;
    for (const auto& c : m.controls)
        if (auto& l = last[{ c.track, c.channel, c.bend }]; l == nullptr || c.seconds >= l->seconds) l = &c;
    for (const auto& [id, c] : last)
    {
        const Place where { c->seconds, -1.0, c->beat, c->channel, -1, c->track };
        if (! c->bend && c->value >= 64)
        {
            Collect f ("pedal_left_down", Severity::warning, false, "The sustain pedal is pressed and never let go: everything after it rings on.");
            f.add (where);
            f.into (r.findings);
        }
        if (c->bend && c->value != 8192)
        {
            Collect f ("bend_left_over", Severity::warning, false, "The pitch bend does not return to the middle: what plays next on this channel is out of tune.");
            f.add (where);
            f.worst (c->value - 8192, "from the middle, of 8192");
            f.into (r.findings);
        }
    }
    Collect odd ("odd_tempo", Severity::warning, true, "A tempo under 20 or over 400 bpm: likely a broken tempo map.");
    for (const auto& t : m.tempos)
        if (t.bpm < 20.0 || t.bpm > 400.0) { odd.add ({ t.seconds, -1.0, t.beat }); odd.worst (t.bpm, "bpm"); }
    odd.into (r.findings);

    std::vector<const MidiNote*> all;
    for (const auto& n : m.notes) all.push_back (&n);
    std::sort (all.begin(), all.end(), [] (const auto* a, const auto* b) { return a->start < b->start; });
    Collect gap ("long_gap", Severity::note, true, "More than 16 beats without a note, with notes before and after: a rest, or a part that was lost.");
    const MidiNote* longest = all.front();
    for (const auto* n : all)
    {
        if (m.beatsKnown && n->startBeat - longest->endBeat > 16.0) gap.add ({ longest->end, n->start, longest->endBeat });
        if (n->end > longest->end) longest = n;
    }
    gap.into (r.findings);
    return r;
}

inline std::vector<std::string> midiChecks()
{
    return { "hung notes and stray note-offs", "notes with no length, under 10 ms, or short and very soft", "doubles and overlaps of one pitch", "notes outside the range given", "notes more than 18 semitones from the rest of a part (12 notes or more)",
             "velocity far from the rest, or all the same", "notes over 35 ms off the grid that at least 80% of the notes sit on (not those on a grid of thirty-seconds or triplets, nor runs in sixty-fourths, fives or sevens)", "notes outside the key (given, or guessed when one fits 92% of the notes' time)", "notes far longer than the rest", "more than ten notes at once",
             "a sustain pedal or pitch bend left on", "tempos under 20 or over 400 bpm", "gaps of more than 16 beats" };
}
inline const char* midiNotChecked()
{
    return "Not looked for: harmony, voice leading, clashes between parts, whether it can be played by hand, what the notes sound like. On channel 10 (drums) pitch, length and velocity are not judged.";
}
} // namespace pmcp
