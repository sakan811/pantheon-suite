// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Dsp/NoteShape.h"
#include "Session.h"

// A vocal in words and numbers, for an agent that cannot hear: what was sung note by note, what the edits plan, and what the corrected audio
// really is when it is tracked again. Reads a Session and changes nothing in it.
namespace orpheus::listen
{
using Pair = std::pair<const char*, juce::var>;
inline juce::var object (std::initializer_list<Pair> items)
{
    auto* o = new juce::DynamicObject();
    for (const auto& [k, v] : items) o->setProperty (k, v);
    return juce::var (o);
}

inline double r0 (double v) { return std::round (v) + 0.0; }
inline double r1 (double v) { return std::round (v * 10.0) / 10.0 + 0.0; }
inline double r2 (double v) { return std::round (v * 100.0) / 100.0 + 0.0; }
inline double r3 (double v) { return std::round (v * 1000.0) / 1000.0 + 0.0; }

// "A3 -34 ct": a pitch as the nearest note of the song's grid and the distance from it.
inline juce::String pitchText (double midi, const Key& key)
{
    const int note = key.nearestGridNote (midi);
    const int cents = juce::roundToInt ((midi - key.gridOffset() - note) * 100.0);
    return juce::String (noteName (note)) + (cents == 0 ? juce::String() : (cents > 0 ? " +" : " -") + juce::String (std::abs (cents)) + " ct");
}
inline juce::String keyText (const Key& k) { return juce::String (kNoteNames[k.root]) + " " + kScales[k.scale].name; }

// How far a pitch is from the note of the scale it is nearest to, in cents: below 0 is flat.
inline double offBy (double midi, const Key& key) { return 100.0 * (midi - key.snap (midi)); }

struct Beat { double bpm = 0.0, firstBeat = 0.0; }; // the song's tempo, when the caller knows it, and where beat 0 is in the file (seconds)

inline double levelIn (const Contour& c, int from, int to)
{
    double p = 0.0;
    for (int f = std::max (0, from); f < std::min (to, c.numFrames()); ++f) p += std::pow (10.0, c.levelDb[(size_t) f] / 10.0);
    return 10.0 * std::log10 (std::max (1.0e-12, p / std::max (1, to - from)));
}

// ---- one note ------------------------------------------------------------------------------------------------------------------------
inline juce::var noteVar (const Session& s, size_t i, const Beat& beat = {})
{
    const auto& n = s.notes[i];
    const auto shape = shapeOf (s.contour, n);
    const double start = s.contour.frameSeconds (n.start), length = s.contour.frameSeconds (n.end) - start;
    auto v = object ({ { "note", (int) i }, { "start_seconds", r3 (start) }, { "length_seconds", r3 (length) }, { "sung", pitchText (n.centre, s.key) }, { "sung_midi", r2 (n.centre) },
                       { "off_scale_cents", r0 (offBy (n.centre, s.key)) } });
    auto* o = v.getDynamicObject();
    if (n.edited() || n.transition > 0.0f)
    {
        auto edit = object ({ { "plays", pitchText (n.target, s.key) }, { "plays_midi", r2 (n.target) }, { "shift_cents", r1 (100.0 * n.shift()) }, { "off_scale_cents", r0 (offBy (n.target, s.key)) } });
        auto* e = edit.getDynamicObject();
        if (n.drift > 0.0f) e->setProperty ("drift_removed", r2 (n.drift));
        if (std::fabs (n.vibrato - 1.0f) > 1.0e-4f) e->setProperty ("vibrato", r2 (n.vibrato));
        if (std::fabs (n.formant) > 0.0f) e->setProperty ("formant", r2 (n.formant));
        if (std::fabs (n.gainDb) > 0.0f) e->setProperty ("gain_db", r1 (n.gainDb));
        if (n.transition > 0.0f) e->setProperty ("transition", r2 (n.transition));
        o->setProperty ("edit", edit);
    }
    o->setProperty ("level_db", r1 (shape.levelDb));
    if (shape.vibratoHz > 0.0)
        o->setProperty ("vibrato", object ({ { "hz", r1 (shape.vibratoHz) }, { "cents", r0 (shape.vibratoCents) } }));
    o->setProperty ("drift_cents", r0 (shape.driftCents));
    o->setProperty ("wobble_cents", r1 (shape.wobbleCents));
    o->setProperty ("starts_cents", r0 (shape.startCents));
    o->setProperty ("settles_ms", r0 (shape.settleMs));
    o->setProperty ("ends_cents", r0 (shape.endCents));
    o->setProperty ("confidence", r2 (shape.confidence));
    o->setProperty ("joined_to_previous", i > 0 && s.notes[i - 1].end == n.start);
    if (s.isAddedNote (i)) o->setProperty ("added_by_hand", true);
    if (beat.bpm > 0.0)
    {
        // as Olympus' add_notes takes them, so a sung line can become a MIDI part; and how far the start is from the nearest sixteenth
        const double at = (start - beat.firstBeat) * beat.bpm / 60.0, grid = std::round (at * 4.0) / 4.0;
        o->setProperty ("start_beats", r3 (at));
        o->setProperty ("duration_beats", r3 (length * beat.bpm / 60.0));
        o->setProperty ("pitch", juce::jlimit (0, 127, s.key.nearestGridNote (n.target)));
        o->setProperty ("late_ms", r0 ((at - grid) * 60000.0 / beat.bpm));
    }
    return v;
}

// ---- the whole take -------------------------------------------------------------------------------------------------------------------
struct Phrase { size_t first, last; }; // notes [first, last]

// A phrase ends where nothing is sung for 200 ms: a breath, not a consonant.
inline std::vector<Phrase> phrasesOf (const Session& s)
{
    std::vector<Phrase> out;
    for (size_t i = 0; i < s.notes.size(); ++i)
        if (out.empty() || s.contour.frameSeconds (s.notes[i].start) - s.contour.frameSeconds (s.notes[i - 1].end) >= 0.2) out.push_back ({ i, i });
        else out.back().last = i;
    return out;
}

inline juce::var describe (const Session& s)
{
    const auto& c = s.contour;
    const auto tuning = detectTuning (s.notes);
    const auto guess = detectKeyAuto (s.notes);
    juce::StringArray words, check;
    auto out = object ({ { "in_words", "" }, { "seconds", r2 (s.seconds()) }, { "sample_rate", s.sampleRate }, { "channels", s.source.getNumChannels() }, { "voice_range", kVoiceRangeNames[s.analysedRange] },
                         { "key", keyText (s.key) }, { "a4_hz", r1 (s.key.a4Hz) }, { "glide_ms", r0 (s.glideMs) }, { "notes", (int) s.notes.size() } });
    auto* o = out.getDynamicObject();
    if (s.notes.empty())
    {
        o->setProperty ("in_words", "No sung note was found. It may be silent, spoken, noise or several voices at once; a quiet voice can be read with add_missed_note at a time.");
        return out;
    }

    std::vector<double> off, now, levels, rates, depths;
    double low = 200.0, high = 0.0, sungTime = 0.0;
    size_t lowest = 0, highest = 0;
    int flat = 0, sharp = 0, good = 0, near = 0, bad = 0, edited = 0, scoops = 0, falls = 0;
    std::vector<std::pair<double, size_t>> worst;
    for (size_t i = 0; i < s.notes.size(); ++i)
    {
        const auto& n = s.notes[i];
        const auto shape = shapeOf (c, n);
        const double d = offBy (n.centre, s.key), length = c.frameSeconds (n.end) - c.frameSeconds (n.start);
        off.push_back (d);
        now.push_back (std::fabs (offBy (n.target, s.key)));
        levels.push_back (shape.levelDb);
        sungTime += length;
        if (n.centre < low) { low = n.centre; lowest = i; }
        if (n.centre > high) { high = n.centre; highest = i; }
        (std::fabs (d) < 8.0 ? good : std::fabs (d) < 25.0 ? near : bad)++; // the limits of the window's colours (verdictColour)
        flat += d <= -8.0 ? 1 : 0;
        sharp += d >= 8.0 ? 1 : 0;
        edited += n.edited() ? 1 : 0;
        worst.push_back ({ std::fabs (offBy (n.target, s.key)), i });
        if (shape.vibratoHz > 0.0) { rates.push_back (shape.vibratoHz); depths.push_back (shape.vibratoCents); }
        const bool free = i == 0 || s.notes[i - 1].end != n.start; // a note joined to the one before starts there by nature: no scoop
        scoops += free && shape.startCents < -50.0 && shape.settleMs > 40.0 ? 1 : 0;
        falls += (i + 1 == s.notes.size() || s.notes[i + 1].start != n.end) && shape.endCents < -50.0 ? 1 : 0;
        const auto at = juce::String ("note ") + juce::String ((int) i) + " (" + juce::String (c.frameSeconds (n.start), 2) + " s)";
        if (length < 0.1) check.add (at + " is only " + juce::String (juce::roundToInt (length * 1000.0)) + " ms: it may be a wrong cut (merge_notes) or an ornament.");
        if (shape.confidence < 0.6) check.add (at + " has an unclear pitch (confidence " + juce::String (shape.confidence, 2) + "): breath, rough voice or a second sound.");
        if (i > 0 && s.notes[i - 1].end == n.start && std::fabs (std::fabs (n.centre - s.notes[i - 1].centre) - 12.0) < 0.6)
            check.add (at + " leaps an octave without a break: the tracker may have mistaken it. A narrower 'voice' in open_audio settles it.");
        if (std::fabs (n.shift()) > 5.0f) check.add (at + " is moved more than 5 semitones: the voice changes character.");
        if (shape.vibratoHz <= 0.0 && std::fabs (shape.driftCents) > 60.0) check.add (at + " slides " + juce::String (juce::roundToInt (shape.driftCents)) + " ct while it is held: it may be two notes (split_note) or a slide that is meant.");
    }
    // sound that no note covers: a breath, a consonant, or a note that was missed
    juce::Array<juce::var> gaps;
    const double typical = shape::median (levels);
    for (int f = 0, note = 0; f < c.numFrames();)
    {
        while (note < (int) s.notes.size() && s.notes[(size_t) note].end <= f) ++note;
        if (note < (int) s.notes.size() && f >= s.notes[(size_t) note].start) { f = s.notes[(size_t) note].end; continue; }
        const int stop = note < (int) s.notes.size() ? s.notes[(size_t) note].start : c.numFrames();
        int from = f;
        while (from < stop && c.levelDb[(size_t) from] < typical - 30.0) ++from;
        int to = from;
        while (to < stop && c.levelDb[(size_t) to] >= typical - 30.0) ++to;
        if (c.frameSeconds (to) - c.frameSeconds (from) >= 0.12 && gaps.size() < 50)
            gaps.add (object ({ { "start_seconds", r2 (c.frameSeconds (from)) }, { "length_seconds", r2 (c.frameSeconds (to) - c.frameSeconds (from)) }, { "level_db", r1 (levelIn (c, from, to)) } }));
        f = std::max (to, from + 1);
    }

    std::sort (worst.begin(), worst.end(), [] (const auto& a, const auto& b) { return a.first > b.first; });
    juce::Array<juce::var> worstList;
    for (size_t i = 0; i < std::min<size_t> (8, worst.size()) && worst[i].first >= 8.0; ++i)
    {
        const auto& n = s.notes[worst[i].second];
        worstList.add (object ({ { "note", (int) worst[i].second }, { "start_seconds", r2 (c.frameSeconds (n.start)) }, { "plays", pitchText (n.target, s.key) }, { "off_scale_cents", r0 (offBy (n.target, s.key)) } }));
    }
    juce::Array<juce::var> phrases;
    double loudest = -200.0, quietest = 200.0;
    const auto phraseList = phrasesOf (s);
    for (const auto& p : phraseList)
    {
        const auto& a = s.notes[p.first];
        const auto& b = s.notes[p.last];
        const double level = levelIn (c, a.start, b.end);
        loudest = std::max (loudest, level);
        quietest = std::min (quietest, level);
        if (phrases.size() >= 200) continue;
        juce::StringArray line;
        double sum = 0.0;
        for (size_t i = p.first; i <= p.last; ++i)
        {
            if (line.size() < 40) line.add (juce::String (noteName (s.key.nearestGridNote (s.notes[i].target))));
            sum += offBy (s.notes[i].centre, s.key);
        }
        phrases.add (object ({ { "notes", juce::String ((int) p.first) + "-" + juce::String ((int) p.last) }, { "start_seconds", r2 (c.frameSeconds (a.start)) }, { "end_seconds", r2 (c.frameSeconds (b.end)) },
                               { "line", line.joinIntoString (" ") }, { "level_db", r1 (level) }, { "sung_off_scale_cents", r0 (sum / (double) (p.last - p.first + 1)) } }));
    }

    const double middle = shape::median (off);
    double spread = 0.0, left = 0.0;
    for (const double d : off) spread += std::fabs (d) / (double) off.size();
    for (const double d : now) left += d / (double) now.size();
    words.add (juce::String ((int) s.notes.size()) + " notes in " + juce::String (phrases.size()) + (phrases.size() == 1 ? " phrase, " : " phrases, ") + pitchText (low, s.key) + " to " + pitchText (high, s.key) + ".");
    words.add ("Against " + keyText (s.key) + ": " + juce::String (good) + " in tune (under 8 ct), " + juce::String (near) + " slightly off, " + juce::String (bad) + " clearly off (25 ct or more); "
               + juce::String (flat) + " flat, " + juce::String (sharp) + " sharp, " + juce::String (juce::roundToInt (spread)) + " ct off on average.");
    if (edited > 0) words.add (juce::String (edited) + " notes are edited; what plays now is planned " + juce::String (left, 1) + " ct off the scale on average.");
    if (tuning.strength >= kTuningStrengthNeeded && std::fabs (tuning.a4Hz - s.key.a4Hz) > 1.0)
        words.add ("All of it sits on its own grid at A4 = " + juce::String (tuning.a4Hz, 1) + " Hz: the song is tuned there, or the singer is " + (tuning.a4Hz < s.key.a4Hz ? "flat" : "sharp") + " all the way through. Compare with the instruments before choosing.");
    if (! rates.empty()) words.add (juce::String ((int) rates.size()) + " notes have vibrato, about " + juce::String (shape::median (rates), 1) + " Hz and " + juce::String (juce::roundToInt (shape::median (depths))) + " ct each way.");
    if (scoops > 0) words.add (juce::String (scoops) + " notes are scooped into from below.");
    if (falls > 0) words.add (juce::String (falls) + " notes fall off at the end.");
    if (phraseList.size() > 1 && loudest - quietest >= 6.0) words.add ("The loudest phrase is " + juce::String (loudest - quietest, 1) + " dB above the quietest.");
    if (s.outputPeak() > 1.0f) check.add ("the corrected audio peaks above full scale: turn gain_db down before export_wav.");

    o->setProperty ("in_words", words.joinIntoString (" "));
    o->setProperty ("lowest", object ({ { "note", (int) lowest }, { "pitch", pitchText (low, s.key) } }));
    o->setProperty ("highest", object ({ { "note", (int) highest }, { "pitch", pitchText (high, s.key) } }));
    o->setProperty ("sung_seconds", r1 (sungTime));
    o->setProperty ("sung_off_scale_cents", object ({ { "median", r1 (middle) }, { "mean_absolute", r1 (spread) } }));
    o->setProperty ("planned_off_scale_cents", r1 (left));
    o->setProperty ("key_guess", object ({ { "key", juce::String (kNoteNames[guess.root]) + (guess.minor ? " Minor" : " Major") }, { "match", r2 (guess.score) } }));
    o->setProperty ("tuning_guess", object ({ { "a4_hz", r1 (tuning.a4Hz) }, { "strength", r2 (tuning.strength) }, { "believed", tuning.strength >= kTuningStrengthNeeded } }));
    o->setProperty ("level_db", object ({ { "median_note", r1 (typical) }, { "loudest_note", r1 (*std::max_element (levels.begin(), levels.end())) }, { "quietest_note", r1 (*std::min_element (levels.begin(), levels.end())) } }));
    o->setProperty ("output_peak_db", r1 (juce::Decibels::gainToDecibels ((double) s.outputPeak(), -120.0)));
    o->setProperty ("furthest_off", worstList);
    o->setProperty ("phrases", phrases);
    o->setProperty ("sound_without_a_note", gaps);
    juce::Array<juce::var> checks;
    for (int i = 0; i < std::min (30, check.size()); ++i) checks.add (check[i]);
    if (check.size() > 30) checks.add ("... and " + juce::String (check.size() - 30) + " more like these.");
    o->setProperty ("check", checks);
    return out;
}

// ---- the pitch itself ----------------------------------------------------------------------------------------------------------------
constexpr int kCurveRows = 400;

inline juce::var curve (const Session& s, double from, double length)
{
    const auto& c = s.contour;
    const int a = c.frameAtSample (from * s.sampleRate), b = std::min (c.numFrames(), c.frameAtSample ((from + length) * s.sampleRate) + 1);
    const int step = std::max (1, (b - a + kCurveRows - 1) / kCurveRows);
    juce::Array<juce::var> rows;
    for (int f = a; f < b; f += step)
    {
        const bool v = c.isVoiced (f);
        juce::Array<juce::var> row;
        row.add (r3 (c.frameSeconds (f)));
        row.add (v ? juce::var (r2 (c.midi[(size_t) f])) : juce::var());
        row.add (v ? juce::var (r2 (s.plan.numFrames() > f ? s.plan.outMidi[(size_t) f] : c.midi[(size_t) f])) : juce::var());
        row.add (r1 (c.levelDb[(size_t) f]));
        rows.add (row);
    }
    juce::Array<juce::var> columns { "seconds", "sung_midi", "planned_midi", "level_db" };
    return object ({ { "columns", columns }, { "step_ms", r1 (1000.0 * step * c.hop / c.sampleRate) }, { "rows", rows } });
}

// ---- the result, tracked again -------------------------------------------------------------------------------------------------------
// The corrected audio is analysed like a recording of its own and compared with what the notes asked for, so an edit is checked by what sounds
// and not by what was typed.
inline juce::var measureOutput (const Session& s)
{
    int range = s.analysedRange;
    const auto settings = analysisSettingsFor (range);
    for (const auto& n : s.notes)
        if (midiToHz (n.target) < settings.minHz * 1.1 || midiToHz (n.target) > settings.maxHz * 0.9) range = 0; // moved out of the range it was tracked in
    const auto again = PitchAnalyzer::analyse (Session::mixDown (s.output).data(), s.numSamples(), s.sampleRate, analysisSettingsFor (range));
    Contour planned = s.contour;
    planned.midi = s.plan.outMidi;
    juce::Array<juce::var> notes;
    double worst = 0.0, sum = 0.0, offBefore = 0.0, offAfter = 0.0;
    int measured = 0, lost = 0, missed = 0;
    for (size_t i = 0; i < s.notes.size(); ++i)
    {
        const auto& n = s.notes[i];
        int voiced = 0;
        for (int f = n.start; f < n.end; ++f) voiced += again.isVoiced (f) ? 1 : 0;
        auto v = object ({ { "note", (int) i }, { "start_seconds", r2 (s.contour.frameSeconds (n.start)) }, { "edited", n.edited() } });
        auto* o = v.getDynamicObject();
        if (voiced * 2 < n.length())
        {
            ++lost;
            o->setProperty ("measured", "no clear pitch");
            notes.add (v);
            continue;
        }
        const double wanted = steadyCentre (planned, n.start, n.end), got = steadyCentre (again, n.start, n.end), error = 100.0 * (got - wanted);
        ++measured;
        sum += std::fabs (error);
        worst = std::max (worst, std::fabs (error));
        missed += std::fabs (error) > 10.0 ? 1 : 0;
        offBefore += std::fabs (offBy (n.centre, s.key));
        offAfter += std::fabs (offBy (got, s.key));
        o->setProperty ("planned", pitchText (wanted, s.key));
        o->setProperty ("measured", pitchText (got, s.key));
        o->setProperty ("error_cents", r1 (error));
        o->setProperty ("off_scale_cents", r1 (offBy (got, s.key)));
        o->setProperty ("level_change_db", r1 (levelIn (again, n.start, n.end) - levelIn (s.contour, n.start, n.end)));
        const auto shape = shapeOf (again, [&] { auto m = n; m.centre = (float) got; return m; }());
        if (shape.vibratoHz > 0.0) o->setProperty ("vibrato", object ({ { "hz", r1 (shape.vibratoHz) }, { "cents", r0 (shape.vibratoCents) } }));
        notes.add (v);
    }
    const double peak = juce::Decibels::gainToDecibels ((double) s.outputPeak(), -120.0);
    const double m = std::max (1, measured);
    juce::String words = "No note could be measured in the corrected audio.";
    if (measured > 0)
        words = juce::String (measured) + " notes measured in the corrected audio: " + juce::String (sum / m, 1) + " ct from the plan on average, " + juce::String (worst, 1) + " ct at worst. Against "
                             + keyText (s.key) + " they are " + juce::String (offAfter / m, 1) + " ct off on average, before the edits " + juce::String (offBefore / m, 1) + " ct.";
    if (missed > 0) words << " " << missed << " notes are more than 10 ct from what was planned: look at them with view_pitch.";
    if (lost > 0) words << " " << lost << " notes have no clear pitch in the result.";
    if (peak > 0.0) words << " It peaks at +" << juce::String (peak, 1) << " dB and would clip in the WAV.";
    auto out = object ({ { "in_words", words }, { "output_peak_db", r1 (peak) }, { "notes", notes } });
    if (measured > 0) // left out rather than 0, which would read as perfect
    {
        out.getDynamicObject()->setProperty ("error_cents", object ({ { "mean", r1 (sum / m) }, { "worst", r1 (worst) } }));
        out.getDynamicObject()->setProperty ("off_scale_cents", object ({ { "before", r1 (offBefore / m) }, { "after", r1 (offAfter / m) } }));
    }
    return out;
}

// ---- a picture -----------------------------------------------------------------------------------------------------------------------
// The piano roll without the window: scale rows, notes as sung (outline) and as they play (filled), the sung pitch (thin) and the planned one (thick).
inline juce::Image picture (const Session& s, double from, double length)
{
    constexpr int w = 1200, h = 640, left = 56, bottom = 28;
    juce::Image image (juce::Image::RGB, w, h, true, juce::SoftwareImageType());
    juce::Graphics g (image);
    g.fillAll (juce::Colours::white);
    const auto& c = s.contour;
    double lo = 200.0, hi = -1.0;
    for (const auto& n : s.notes)
        if (c.frameSeconds (n.end) > from && c.frameSeconds (n.start) < from + length)
        {
            lo = std::min<double> ({ lo, n.centre, n.target });
            hi = std::max<double> ({ hi, n.centre, n.target });
        }
    if (hi < lo) { lo = 57.0; hi = 69.0; }
    lo = std::floor (lo) - 2.0;
    hi = std::ceil (hi) + 2.0;
    const auto x = [&] (double t) { return (float) (left + (t - from) / length * (w - left)); };
    const auto y = [&] (double m) { return (float) ((hi - m) / (hi - lo) * (h - bottom)); };
    const double grid = s.key.gridOffset();
    g.setFont (juce::FontOptions (13.0f));
    for (int k = (int) lo; k <= (int) hi; ++k)
    {
        const float row = y (k + grid), tall = (float) (h - bottom) / (float) (hi - lo);
        if (s.key.allows (k))
        {
            g.setColour (juce::Colour (0xfff1ecf4));
            g.fillRect ((float) left, row - tall * 0.5f, (float) (w - left), tall);
            g.setColour (juce::Colours::black);
            g.drawText (juce::String (noteName (k)), 4, (int) row - 9, left - 8, 18, juce::Justification::centredRight);
        }
        g.setColour (juce::Colour (0xffc8c0cc));
        g.drawHorizontalLine ((int) row, (float) left, (float) w);
    }
    double step = 0.1;
    for (const double wider : { 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0, 60.0 })
        if (length / step > 14.0) step = wider;
    for (double t = std::ceil (from / step) * step; t < from + length; t += step)
    {
        g.setColour (juce::Colour (0xffdddddd));
        g.drawVerticalLine ((int) x (t), 0.0f, (float) (h - bottom));
        g.setColour (juce::Colours::black);
        g.drawText (juce::String (t, step < 1.0 ? 1 : 0) + " s", (int) x (t) - 30, h - bottom + 4, 60, 18, juce::Justification::centred);
    }
    g.reduceClipRegion (left, 0, w - left, h - bottom);
    for (size_t i = 0; i < s.notes.size(); ++i)
    {
        const auto& n = s.notes[i];
        const float a = x (c.frameSeconds (n.start)), b = x (c.frameSeconds (n.end)), tall = 0.7f * (float) (h - bottom) / (float) (hi - lo);
        const double off = std::fabs (offBy (n.target, s.key));
        g.setColour (juce::Colour (off < 8.0 ? 0xff3b7546u : off < 25.0 ? 0xffa3540cu : 0xffbb2a25u).withAlpha (0.45f)); // the window's verdict colours
        g.fillRect (a, y (n.target) - tall * 0.5f, b - a, tall);
        g.setColour (juce::Colours::grey);
        g.drawRect (a, y (n.centre) - tall * 0.5f, b - a, tall, 1.0f);
        g.setColour (juce::Colours::black);
        g.drawText (juce::String ((int) i), (int) a + 2, (int) (y (n.target) - tall * 0.5f) - 16, 40, 16, juce::Justification::centredLeft);
    }
    for (const bool plan : { false, true })
    {
        juce::Path line;
        bool pen = false;
        for (int f = c.frameAtSample (from * s.sampleRate); f < c.numFrames() && c.frameSeconds (f) <= from + length; ++f)
        {
            if (! c.isVoiced (f)) { pen = false; continue; }
            const float px = x (c.frameSeconds (f)), py = y (plan ? s.plan.outMidi[(size_t) f] : c.midi[(size_t) f]);
            if (pen) line.lineTo (px, py); else line.startNewSubPath (px, py);
            pen = true;
        }
        g.setColour (plan ? juce::Colour (0xff4a2a55) : juce::Colour (0xffd0508c));
        g.strokePath (line, juce::PathStrokeType (plan ? 2.4f : 1.4f));
    }
    return image;
}
} // namespace orpheus::listen
