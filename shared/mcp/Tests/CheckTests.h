// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <pantheon/mcp/MidiCheck.h>
#include <pantheon/mcp/StemCheck.h>

#include "Check.h"

#include <functional>
#include <limits>

// The anomaly checks against sounds and notes the test made: clean ones, where nothing may be found, and the same ones with a single fault put in,
// where that fault and no other has to be found, at its place. Plain C++: `test::check` comes from the module that runs it.
namespace pmcp::checktests
{
inline constexpr double kTau = 6.283185307179586;
inline constexpr double kRate = 48000.0;

inline std::string kindsOf (const std::vector<Finding>& found)
{
    std::string out;
    for (const auto& f : found) out += (out.empty() ? "" : " ") + f.kind;
    return out;
}
inline const Finding* find (const std::vector<Finding>& found, const char* kind)
{
    for (const auto& f : found)
        if (f.kind == kind) return &f;
    return nullptr;
}

inline Audio make (double seconds, const std::function<double (double)>& left, const std::function<double (double)>& right, double rate = kRate)
{
    Audio a;
    a.rate = rate;
    a.bits = 32;
    a.isFloat = true;
    a.channels.assign (2, std::vector<float> ((size_t) (seconds * rate)));
    for (size_t i = 0; i < a.size(); ++i)
    {
        a.channels[0][i] = (float) left ((double) i / rate);
        a.channels[1][i] = (float) right ((double) i / rate);
    }
    return a;
}
// A plucked line, a note every half second, with silence before and after: what a real stem is like as a file.
inline double pluck (double t, double detune = 0.0, double root = 220.0, double until = 7.25)
{
    static constexpr double steps[] = { 1.0, 1.25, 1.5, 1.333 };
    if (t < 0.25 || t >= until) return 0.0;
    const double at = std::fmod (t - 0.25, 0.5), hz = root * steps[(int) ((t - 0.25) / 0.5) % 4] * (1.0 + detune);
    const double shape = std::min (1.0, at / 0.002) * std::exp (-7.0 * at) * std::min (1.0, (0.5 - at) / 0.01);
    return 0.4 * shape * (std::sin (kTau * hz * at) + 0.5 * std::sin (kTau * 2.0 * hz * at) + 0.2 * std::sin (kTau * 5.0 * hz * at));
}
// Struck noise: the sharpest clean sound there is, so clicks must not be found in it.
inline Audio drums()
{
    unsigned seed = 1;
    Audio a = make (8.0, [] (double) { return 0.0; }, [] (double) { return 0.0; });
    for (size_t i = 0; i < a.size(); ++i)
    {
        const double t = (double) i / kRate - 0.1, at = std::fmod (std::max (0.0, t), 0.25); // the first hit is after 0.1 s
        for (auto& c : a.channels)
        {
            seed = seed * 1664525u + 1013904223u;
            const double noise = (double) seed / 2147483648.0 - 1.0;
            c[i] = (float) (t >= 0.0 && t < 7.4 ? 0.3 * noise * std::exp (-60.0 * at) + 0.5 * std::sin (kTau * 60.0 * at) * std::exp (-15.0 * at) : 0.0);
        }
    }
    return a;
}
inline Audio clean (double root = 220.0) { return make (8.0, [root] (double t) { return pluck (t, 0.0, root); }, [root] (double t) { return pluck (t, 0.002, root); }); }

inline void stems()
{
    const auto alone = [] (const char* what, Audio a, const char* expected, double at = -1.0, int channel = -2)
    {
        const auto found = checkStem (a);
        const auto* f = find (found, expected);
        bool placed = f != nullptr;
        if (placed && at >= 0.0) placed = ! f->places.empty() && std::fabs (f->places[0].seconds - at) < 0.02;
        if (placed && channel > -2) placed = ! f->places.empty() && f->places[0].channel == channel;
        const auto kinds = kindsOf (found);
        test::check (*expected == 0 ? found.empty() : placed && kinds == expected, std::string (what) + ": " + (kinds.empty() ? "nothing found" : kinds));
    };
    const auto at = [] (double seconds) { return (size_t) (seconds * kRate); };
    // The loudness every other check of level rests on: BS.1770 gives a 997 Hz tone at -20 dBFS on both sides as -20.0 LUFS.
    for (const double rate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto tone = [] (double t) { return 0.1 * std::sin (kTau * 997.0 * t); };
        const double lufs = integratedLufs (make (4.0, tone, tone, rate));
        test::check (std::fabs (lufs + 20.0) < 0.02, test::fmt ("the standard's tone reads %.3f LUFS, of -20.0", lufs));
    }
    alone ("a clean plucked stem", clean(), "");
    alone ("a clean drum stem, with an attack every quarter second", drums(), "");
    alone ("a clean low sine at 60 Hz, a bass and no hum", make (8.0, [] (double t) { return 0.3 * std::sin (kTau * 60.0 * t) * std::min (1.0, std::min (t, 8.0 - t) / 0.1); }, [] (double t) { return 0.3 * std::sin (kTau * 60.0 * t + 0.2) * std::min (1.0, std::min (t, 8.0 - t) / 0.1); }), "");

    auto a = clean();
    for (auto& c : a.channels) for (auto& v : c) v *= 0.00001f;
    alone ("one at -100 dB", a, "silent");
    a = clean();
    for (auto& c : a.channels) for (auto& v : c) v *= 0.01f;
    alone ("one 40 dB too low", a, "very_quiet");
    a = clean();
    a.channels[0][at (3.0)] = std::numeric_limits<float>::quiet_NaN();
    alone ("one sample that is not a number", a, "not_a_number", 3.0, 0);
    a = clean();
    for (auto& c : a.channels) for (auto& v : c) v *= 4.0f;
    alone ("a float file over full scale", a, "over_full_scale");
    for (auto& c : a.channels) for (auto& v : c) v = std::clamp (v, -1.0f, 1.0f);
    alone ("the same cut at full scale", a, "clipping");
    a = clean();
    for (auto& c : a.channels) for (auto& v : c) v = std::clamp (v, -0.2f, 0.2f);
    alone ("cut flat, then turned down", a, "clipping");
    {
        const auto found = checkStem (a);
        test::check (! found.empty() && found[0].severity == Severity::warning && found[0].suspected, "which is only suspected, as a clipper may be meant");
    }
    const auto square = [] (double t) { return t < 0.1 || t > 7.897 ? 0.0 : std::fmod (t * 100.0, 1.0) < 0.5 ? 0.3 : -0.3; };
    {
        auto wave = make (8.0, square, square);
        const auto kinds = kindsOf (checkStem (wave));
        test::check (kinds == "flat_waveform dual_mono", "a square wave is not called clipped: " + kinds);
        for (auto& c : wave.channels) for (auto& v : c) v *= 1.0f / 0.3f;
        const auto loud = checkStem (wave);
        test::check (find (loud, "flat_waveform") != nullptr && find (loud, "flat_waveform")->severity == Severity::warning, "at full scale it is a warning: clipped beyond repair looks the same");
    }
    a = clean();
    for (auto& v : a.channels[1]) v += 0.01f;
    alone ("the right side off zero", a, "dc_offset", -1.0, 1);
    a = clean();
    for (auto& c : a.channels) for (size_t i = at (3.3); i < at (3.32); ++i) c[i] = 0.0f;
    alone ("20 ms missing", a, "dropout", 3.3);
    a = clean();
    a.channels[0][at (4.1)] += 0.4f;
    alone ("one click", a, "click", 4.1, 0);
    a = clean();
    for (auto& c : a.channels) c.erase (c.begin(), c.begin() + (std::ptrdiff_t) at (0.3));
    alone ("the start cut off", a, "starts_mid_sound", 0.0);
    a = clean();
    for (auto& c : a.channels) c.resize (at (5.27) + 20);
    alone ("the end cut off", a, "ends_mid_sound");
    a = make (8.0, [] (double t) { return pluck (t, 0.0, 220.0, 4.25); }, [] (double t) { return pluck (t, 0.002, 220.0, 4.25); }); // it stops halfway
    alone ("a stem that stops halfway", a, "");
    for (auto& c : a.channels) for (size_t i = 0; i < c.size(); ++i)
    {
        const double t = (double) i / kRate, soft = std::min (1.0, std::min (t, 8.0 - t) / 0.05);
        c[i] += (float) (soft * (0.004 * std::sin (kTau * 50.0 * t) + 0.003 * std::sin (kTau * 150.0 * t) + 0.002 * std::sin (kTau * 250.0 * t)));
    }
    alone ("50 Hz hum with its harmonics", a, "hum");
    a = clean();
    std::fill (a.channels[1].begin(), a.channels[1].end(), 0.0f);
    alone ("a dead right side", a, "dead_channel", -1.0, 1);
    a = clean();
    a.channels[1] = a.channels[0];
    alone ("both sides the same", a, "dual_mono");
    for (auto& v : a.channels[1]) v = -0.9f * v;
    alone ("one side upside down", a, "inverted_channel");
    alone ("two sides that half cancel", make (8.0, [] (double t) { return pluck (t); }, [] (double t) { return -0.7 * pluck (t) + pluck (t, 0.0, 311.0) * 0.7; }), "out_of_phase");
    a = clean();
    for (auto& v : a.channels[1]) v *= 0.2f;
    alone ("one side 14 dB down", a, "unbalanced");
    alone ("a file without a sample", Audio { { {} }, kRate, 16, false }, "empty");
}

inline void betweenStems()
{
    const auto pair = [] (const char* what, const std::vector<Audio>& all, const char* expected, int first = -1, int second = -1)
    {
        StemSet set;
        for (const auto& a : all) set.add (a);
        const auto found = set.between();
        std::string kinds;
        for (const auto& r : found) kinds += (kinds.empty() ? "" : " ") + r.finding.kind;
        test::check (kinds == expected && (found.empty() || (found[0].first == first && found[0].second == second)), std::string (what) + ": " + (kinds.empty() ? "nothing found" : kinds));
    };
    const auto lead = clean(), bass = clean (55.0), hits = drums();
    pair ("a lead, a bass in the same rhythm, and drums", { lead, bass, hits }, "");
    auto copy = lead;
    for (auto& c : copy.channels) for (auto& v : c) v *= 0.5f;
    pair ("the lead again, 6 dB down", { lead, hits, copy }, "same_sound", 0, 2);
    for (auto& c : copy.channels) for (auto& v : c) v = -v;
    pair ("the lead again, upside down", { lead, hits, copy }, "inverted_copy", 0, 2);
    copy = lead;
    for (auto& c : copy.channels) { c.insert (c.begin(), 480, 0.0f); c.resize (lead.size()); }
    pair ("the lead again, 10 ms late", { lead, hits, copy }, "delayed_copy", 0, 2);
    {
        StemSet set;
        set.add (lead);
        set.add (copy);
        const auto found = set.between();
        test::check (found.size() == 1 && std::fabs (found[0].finding.value - 10.0) < 0.3, "and it says how late: " + test::fmt ("%.1f ms", found.empty() ? 0.0 : found[0].finding.value));
    }
    pair ("one stem at 44.1 kHz", { lead, make (8.0, [] (double t) { return pluck (t, 0.0, 55.0); }, [] (double t) { return pluck (t, 0.0, 55.0); }, 44100.0), hits }, "sample_rate_differs", 1, -1);
    auto shorter = bass;
    for (auto& c : shorter.channels) c.resize ((size_t) (7.4 * kRate));
    pair ("one stem that is shorter", { lead, shorter, hits }, "length_differs", 1, -1);
}

inline MidiNote note (double beat, double beats, int pitch, int velocity, int channel = 1, int track = 0)
{
    return { track, channel, pitch, velocity, beat * 0.5, (beat + beats) * 0.5, beat, beat + beats, true }; // 120 bpm
}
// Eight bars of C major in eighths, played by a hand that is not a machine.
inline MidiPart tune()
{
    static constexpr int line[] = { 60, 64, 67, 72, 69, 65, 62, 59 };
    MidiPart p;
    p.tempos = { { 0.0, 0.0, 120.0 } };
    for (int i = 0; i < 64; ++i)
        p.notes.push_back (note (0.5 * i + 0.01 * ((i * 7) % 3 - 1) + 0.01, 0.45, line[i % 8], 80 + (i * 5) % 17));
    return p;
}

inline void notes()
{
    const auto alone = [] (const char* what, const MidiPart& p, const char* expected, const MidiOptions& o = {}, double beat = -1.0)
    {
        const auto r = checkMidi (p, o);
        const auto kinds = kindsOf (r.findings);
        const auto* f = find (r.findings, expected);
        const bool placed = beat < 0.0 || (f != nullptr && ! f->places.empty() && std::fabs (f->places[0].beat - beat) < 0.05);
        test::check (kinds == expected && placed, std::string (what) + ": " + (kinds.empty() ? "nothing found" : kinds));
    };
    MidiOptions c;
    c.root = 0;
    alone ("a clean tune", tune(), "");
    alone ("a clean tune in the key it was given", tune(), "", c);
    {
        const auto r = checkMidi (tune());
        test::check (r.root == 0 && ! r.minor && std::fabs (r.gridBeats - 0.5) < 1e-9, "its key is guessed as C major and its grid as eighths");
    }
    alone ("no notes at all", MidiPart(), "no_notes");
    auto p = tune();
    p.notes[20].closed = false;
    p.notes[20].end = 40.0;
    p.notes[20].endBeat = 80.0;
    {
        const auto kinds = kindsOf (checkMidi (p).findings);
        test::check (kinds.find ("hung_note") == 0, "a note without a note-off: " + kinds);
    }
    p = tune();
    p.strayOffs = 2;
    alone ("note-offs without a note", p, "stray_note_off");
    p = tune();
    p.notes[10].end = p.notes[10].start;
    p.notes[10].endBeat = p.notes[10].startBeat;
    alone ("a note without a length", p, "zero_length", {}, 5.0);
    p = tune();
    p.notes.push_back (note (6.01, 0.015, 64, 90));
    alone ("a note of 7 ms", p, "very_short", {}, 6.0);
    p = tune();
    p.notes.push_back (note (6.01, 0.06, 64, 9));
    alone ("a brushed key, which is also far softer than the rest", p, "ghost_note velocity_outlier");
    p = tune();
    p.notes.push_back (p.notes[30]);
    alone ("a doubled note", p, "duplicate", {}, 15.0);
    p = tune();
    p.notes[8].end += 2.5; // C4 again at beat 8
    p.notes[8].endBeat += 5.0;
    alone ("a note that runs into the next one of its pitch", p, "overlap", {}, 8.0);
    p = tune();
    p.notes.push_back (note (4.01, 20.0, 48, 84));
    alone ("a note held for twenty beats among eighths", p, "very_long", {}, 4.0);
    p = tune();
    p.notes[33].pitch += 36;
    alone ("one note three octaves up", p, "pitch_outlier", {}, 16.5);
    p = tune();
    p.notes[33].velocity = 5;
    alone ("one note at velocity 5", p, "velocity_outlier", {}, 16.5);
    p = tune();
    for (auto& n : p.notes) n.velocity = 100;
    alone ("all notes at one velocity", p, "flat_velocity");
    p = tune();
    p.notes[40].start += 0.04;
    p.notes[40].startBeat += 0.08;
    alone ("one note 40 ms late", p, "off_grid", {}, 20.1);
    p = tune();
    static constexpr int scale[] = { 60, 62, 64, 65, 67, 69, 71, 72 };
    for (auto& n : p.notes) { n.startBeat = std::round (2.0 * n.startBeat) / 2.0; n.start = 0.5 * n.startBeat; }
    for (int i = 0; i < 8; ++i) p.notes.push_back (note (32.0 + i / 16.0, 0.05, scale[i], 80 + i)); // a run in sixty-fourths,
    for (int i = 0; i < 5; ++i) p.notes.push_back (note (33.0 + i / 5.0, 0.15, scale[i], 80 + i));  // and five in a beat
    for (auto& n : p.notes) { n.start *= 2.0; n.end *= 2.0; }                                       // at 60 bpm, where they are 63 and 200 ms apart
    p.tempos = { { 0.0, 0.0, 60.0 } };
    alone ("notes written in sixty-fourths and in fives at a slow tempo", p, "");
    p = tune();
    for (auto& n : p.notes) { n.startBeat = std::round (2.0 * n.startBeat) / 2.0; n.start = 0.5 * n.startBeat; }
    auto runs = p;
    for (int i = 0; i < 7; ++i) runs.notes.push_back (note (std::round (96.0 * (32.0 + i / 7.0)) / 96.0, 0.1, scale[i], 80 + i)); // seven in a beat, in coarse ticks,
    for (int i = 0; i < 4; ++i) runs.notes.push_back (note (33.0 + i / 12.0, 0.06, scale[i], 80 + i));                             // and triplets of sixteenths
    runs.ticksPerBeat = 96.0;
    alone ("notes written in sevens and in triplets of sixteenths", runs, "");
    p.notes[40].startBeat += 1.0 / 12.0;
    p.notes[40].start += 0.5 / 12.0;
    alone ("one note alone 1/12 beat late: a slip that hits a fine grid", p, "off_grid", {}, 20.083);
    p = tune();
    p.notes[41].pitch = 66;
    alone ("an F sharp in C major", p, "out_of_key", c, 20.5);
    MidiOptions range;
    range.lowest = 60;
    range.highest = 84;
    p = tune();
    for (auto& n : p.notes) if (n.pitch < 60) n.pitch += 12;
    p.notes[5].pitch = 53;
    alone ("a note under the instrument", p, "out_of_range", range, 2.5);
    p = tune();
    for (int i = 0; i < 12; ++i) p.notes.push_back (note (32.0, 0.4, 48 + 2 * i, 80 + i));
    {
        const auto kinds = kindsOf (checkMidi (p).findings);
        test::check (kinds.find ("cluster") != std::string::npos, "twelve notes at once: " + kinds);
    }
    p = tune();
    p.controls = { { 0, 1, false, 127, 1.0, 2.0 }, { 0, 1, true, 9000, 1.0, 2.0 }, { 0, 1, true, 8192, 2.0, 4.0 } };
    alone ("a pedal never let go, a bend that came back", p, "pedal_left_down", {}, 2.0);
    p.controls = { { 0, 1, false, 127, 1.0, 2.0 }, { 0, 1, false, 0, 2.0, 4.0 }, { 0, 1, true, 9000, 1.0, 2.0 } };
    alone ("a bend left over, a pedal that was let go", p, "bend_left_over", {}, 2.0);
    p = tune();
    p.tempos.push_back ({ 16.0, 32.0, 900.0 });
    alone ("a tempo of 900", p, "odd_tempo");
    p = tune();
    for (size_t i = 32; i < 64; ++i) { auto& n = p.notes[i]; n.start += 10.0; n.end += 10.0; n.startBeat += 20.0; n.endBeat += 20.0; }
    alone ("twenty beats without a note", p, "long_gap", {}, 16.0);
    p = tune();
    for (auto& n : p.notes) { n.channel = 10; n.pitch = 36 + n.pitch % 5 * 11; n.end = n.start + 0.004; }
    alone ("drums, with short hits at any pitch", p, "");
}

inline void run()
{
    stems();
    betweenStems();
    notes();
}
} // namespace pmcp::checktests
