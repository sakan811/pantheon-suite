// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Headless tests of everything that decides what Orpheus does to a voice: the pitch tracker, the note segmentation, the plan of an
// edit, and the resynthesis. The singer is synthetic (TestSignals.h), so the true pitch of every sample is known and the output
// can be measured against it, not against another tool's opinion.
//
//   cmake --build build --target OrpheusTests && ./build/OrpheusTests_artefacts/Release/OrpheusTests

#include "Check.h"
#include "Dsp/Edits.h"
#include "Dsp/Missed.h"
#include "Dsp/NoteShape.h"
#include "Dsp/PitchAnalysis.h"
#include "Dsp/Plan.h"
#include "Dsp/Psola.h"
#include "Dsp/Segmenter.h"
#include "TestSignals.h"

#include <chrono>
#include <cstring>
#include <cstdio>
#include <functional>

using namespace orpheus;

namespace
{
constexpr double kRate = 48000.0;

bool sameBits (float a, float b) { return std::memcmp (&a, &b, sizeof a) == 0; }

struct Setup
{
    test::Voice voice;
    Contour contour;
    std::vector<double> marks;
    std::vector<Note> notes;
};

Setup analyse (test::Voice v)
{
    Setup s;
    s.voice = std::move (v);
    s.contour = PitchAnalyzer::analyse (s.voice.audio.data(), (int) s.voice.audio.size(), s.voice.rate);
    s.marks = Psola::findMarks (s.voice.audio.data(), (int) s.voice.audio.size(), s.contour);
    for (const auto& span : Segmenter::segment (s.contour))
        s.notes.push_back (makeNote (s.contour, span.start, span.end));
    return s;
}

// Render the whole file with these notes; returns a copy of the input with the edited stretches replaced.
std::vector<float> renderAll (const Setup& s, const std::vector<Note>& notes, double glideMs = 30.0)
{
    const Plan plan = Plan::build (s.contour, notes, glideMs);
    const std::vector<const float*> src { s.voice.audio.data() };
    const auto r = Psola::render (src, (int) s.voice.audio.size(), s.contour, s.marks, plan, 0, (int) s.voice.audio.size());
    std::vector<float> out = s.voice.audio;
    std::copy (r.data[0].begin(), r.data[0].end(), out.begin() + r.start);
    return out;
}

// The pitch of the median voiced frame inside [from, to) frames of an analysis of `x`.
double medianPitch (const Contour& c, int from, int to)
{
    std::vector<double> v;
    for (int i = from; i < to; ++i)
        if (c.isVoiced (i))
            v.push_back (c.midi[(size_t) i]);
    if (v.empty())
        return -1.0;
    std::nth_element (v.begin(), v.begin() + (long) v.size() / 2, v.end());
    return v[v.size() / 2];
}

Contour measure (const std::vector<float>& x, double rate = kRate)
{
    return PitchAnalyzer::analyse (x.data(), (int) x.size(), rate);
}

// A phrase of five notes: steady, vibrato, a drifting one, a short one, a glide up.
std::vector<test::SungNote> phrase()
{
    return {
        { 0.20, 0.70, 57.0 },                       // A3
        { 0.90, 0.80, 60.0, 5.5, 45.0 },            // C4 with vibrato
        { 1.80, 0.70, 62.0, 0.0, 0.0, 35.0 },       // D4 with drift
        { 2.60, 0.40, 64.0 },                       // E4 short
        { 3.00, 0.80, 67.0, 6.0, 30.0 },            // G4, glide from E4
    };
}
} // namespace

int main()
{
    std::printf ("Orpheus tests\n");

    // ---- [1] the tracker ------------------------------------------------------------------------------------------------
    std::printf ("\n[1] pitch tracking against a known pitch\n");
    {
        double worst = 0.0;
        int wrong = 0, total = 0;
        for (const double rate : { 44100.0, 48000.0, 96000.0 })
            for (const double midi : { 41.0, 48.0, 57.0, 64.0, 72.0, 81.0 })
            {
                const auto v = test::sing ({ { 0.0, 1.0, midi } }, 1.0, rate);
                const auto c = measure (v.audio, rate);
                for (int i = 10; i < c.numFrames() - 10; ++i)
                {
                    ++total;
                    if (! c.voiced[(size_t) i])
                    {
                        ++wrong;
                        continue;
                    }
                    worst = std::max (worst, std::fabs (c.midi[(size_t) i] - midi) * 100.0);
                }
            }
        test::check (wrong == 0, test::fmt ("every frame of 18 steady tones (41 to 81 MIDI, 3 rates) is voiced (%d of %d missed)", wrong, total));
        test::check (worst < 0.5, test::fmt ("worst error on a steady tone %.3f cents (< 0.5)", worst));
    }
    {
        const auto v = test::sing ({ { 0.0, 2.0, 57.0, 5.8, 60.0 } }, 2.0);
        const auto c = measure (v.audio);
        double se = 0.0;
        int k = 0;
        bool octave = false;
        for (int i = 20; i < c.numFrames() - 20; ++i)
            if (c.voiced[(size_t) i])
            {
                const double truth = v.midi[(size_t) i * (size_t) c.hop];
                const double e = (c.midi[(size_t) i] - truth) * 100.0;
                se += e * e;
                ++k;
                octave = octave || std::fabs (e) > 300.0;
            }
        test::check (k > 0 && std::sqrt (se / k) < 4.0, test::fmt ("a 5.8 Hz vibrato of +-60 cents is followed to %.2f cents rms (< 4)", std::sqrt (se / std::max (1, k))));
        test::check (! octave, "no octave error under vibrato");
    }
    {
        std::mt19937 rng (3);
        std::uniform_real_distribution<float> d (-1.0f, 1.0f);
        std::vector<float> noise (96000);
        for (auto& v : noise)
            v = 0.2f * d (rng);
        const auto c = measure (noise);
        int voiced = 0;
        for (const auto v : c.voiced)
            voiced += v;
        const auto z = measure (std::vector<float> (48000, 0.0f));
        int zv = 0;
        for (const auto v : z.voiced)
            zv += v;
        test::check (voiced == 0 && zv == 0, test::fmt ("white noise (%d voiced frames) and silence (%d) are never voiced", voiced, zv));
    }
    {
        // a voice with breath: the harmonic tone plus noise at -12 dB
        auto v = test::sing ({ { 0.0, 1.5, 62.0, 5.0, 25.0 } }, 1.5);
        std::mt19937 rng (4);
        std::uniform_real_distribution<float> d (-1.0f, 1.0f);
        const double target = test::rms (v.audio, 0, (int) v.audio.size()) * 0.25;
        for (auto& s : v.audio)
            s += (float) (target * 1.7 * d (rng));
        const auto c = measure (v.audio);
        double worst = 0.0;
        int voiced = 0, n = 0;
        for (int i = 20; i < c.numFrames() - 20; ++i, ++n)
            if (c.voiced[(size_t) i])
            {
                ++voiced;
                worst = std::max (worst, std::fabs (c.midi[(size_t) i] - v.midi[(size_t) i * (size_t) c.hop]) * 100.0);
            }
        test::check (voiced > n * 95 / 100 && worst < 15.0, test::fmt ("with breath noise at -12 dB: %d%% voiced, worst error %.1f cents", voiced * 100 / n, worst));
    }
    {
        // Slides of up to 100 semitones a second, as an ornamented voice makes them: longer than the tracker's window can follow.
        int missed = 0, total = 0;
        double worst = 0.0, leftBehind = 0.0;
        for (const double centre : { 50.0, 55.0, 62.0, 70.0 })
        {
            const auto v = test::sing ({ { 0.2, 1.6, centre, 4.0, 400.0 } }, 2.0);
            const auto c = measure (v.audio);
            std::vector<Note> notes;
            for (const auto& span : Segmenter::segment (c))
            {
                Note note = makeNote (c, span.start, span.end);
                note.target = note.centre + 5.0;
                notes.push_back (note);
            }
            const auto plan = Plan::build (c, notes);
            for (int i = 50; i < 350; ++i) // 0.25 to 1.75 s
            {
                ++total;
                leftBehind = std::max (leftBehind, std::fabs (plan.shiftCents[(size_t) i] - 500.0)); // 500 where there is no pitch to move
                if (! c.voiced[(size_t) i])
                {
                    ++missed;
                    continue;
                }
                worst = std::max (worst, 100.0 * std::fabs (c.midi[(size_t) i] - v.midi[(size_t) (i * c.hop)]));
            }
        }
        test::check (missed == 0 && worst < 60.0, test::fmt ("slides of 100 semitones a second have a pitch in every frame (%d of %d missed), at most %.0f cents off (limit 60)", missed, total, worst));
        test::check (leftBehind < 1.0, test::fmt ("so moved 5 semitones, they move with their notes (at most %.2f cents behind)", leftBehind));

        // Hiss is no slide, as loud as the notes around it or quiet on top of a constant offset (as an interface adds).
        int hissed = 0;
        for (unsigned seed = 1; seed <= 20; ++seed)
        {
            auto v = test::sing ({ { 0.2, 0.4, 55.0 }, { 0.7, 0.4, 57.0 } }, 1.3);
            std::mt19937 random (seed);
            const bool offset = seed % 2 == 0;
            std::normal_distribution<float> gauss (0.0f, offset ? 0.002f : (float) test::rms (v.audio, 14400, 19200));
            for (int i = 28800; i < 33600; ++i)
                v.audio[(size_t) i] += gauss (random);
            if (offset)
                for (auto& x : v.audio)
                    x += 0.0035f;
            const auto c = measure (v.audio);
            for (int i = 124; i < 136; ++i)
                hissed += c.voiced[(size_t) i];
        }
        test::check (hissed == 0, test::fmt ("a hiss of 100 ms between two notes, 20 times, half of them over a constant offset, stays without a pitch (%d frames have one)", hissed));

        // Mains hum is no slide either: in a window of one period of the voice it is like itself, but far quieter than the voice was.
        int hummed = 0;
        for (const double note : { 40.0, 45.0, 55.0, 69.0 })
            for (const double hertz : { 50.0, 60.0 })
                for (int k = 0; k < 6; ++k)
                {
                    auto v = test::sing ({ { 0.2, 0.4, note }, { 0.7, 0.4, note } }, 1.3);
                    const double loud = test::rms (v.audio, 14400, 19200) * (k < 3 ? 0.251 : 0.126); // 15 and 21 dB under the voice; from 12 dB on the notes themselves are misread
                    for (size_t i = 0; i < v.audio.size(); ++i)
                        v.audio[i] += (float) (loud * std::sin (2.0 * M_PI * (hertz * (double) i / kRate + k / 6.0)));
                    const auto c = measure (v.audio);
                    for (int i = 124; i < 136; ++i)
                        hummed += c.voiced[(size_t) i];
                }
        test::check (hummed == 0, test::fmt ("hum of 50 or 60 Hz under the whole recording has no pitch in a gap of 100 ms, 48 times (%d frames have one)", hummed));
    }

    // ---- [2] notes ------------------------------------------------------------------------------------------------------
    std::printf ("\n[2] segmentation into notes\n");
    const auto singer = phrase();
    const Setup phraseSetup = analyse (test::sing (singer, 4.2));
    {
        const auto& notes = phraseSetup.notes;
        test::check (notes.size() == singer.size(), test::fmt ("the phrase has %zu notes, found %zu", singer.size(), notes.size()));
        if (notes.size() == singer.size())
        {
            double worstCentre = 0.0, worstEdge = 0.0;
            for (size_t i = 0; i < notes.size(); ++i)
            {
                // the sung centre is what the median of the true pitch over the steady part of the note says (a drifting note has no other)
                std::vector<double> truth;
                const int trim = notes[i].length() / 7;
                for (int f = notes[i].start + trim; f < notes[i].end - trim; ++f)
                    truth.push_back (phraseSetup.voice.midi[(size_t) f * (size_t) phraseSetup.contour.hop]);
                std::nth_element (truth.begin(), truth.begin() + (long) truth.size() / 2, truth.end());
                worstCentre = std::max (worstCentre, std::fabs (notes[i].centre - truth[truth.size() / 2]) * 100.0);
                const double startErr = std::fabs (notes[i].start * phraseSetup.contour.hop / kRate - singer[i].start);
                if (i > 0 && singer[i].start - (singer[i - 1].start + singer[i - 1].duration) < 1.0e-6)
                    worstEdge = std::max (worstEdge, startErr); // only the notes that follow another directly have a boundary to find
            }
            test::check (worstCentre < 5.0, test::fmt ("every note centre is within %.2f cents of the sung pitch (< 5)", worstCentre));
            test::check (worstEdge < 0.08, test::fmt ("the boundary of a legato note is within %.0f ms (< 80)", worstEdge * 1000.0));
        }
    }
    {
        // the same note sung twice with a dip between (la la)
        const auto v = test::sing ({ { 0.1, 0.4, 60.0 }, { 0.5, 0.4, 60.0 } }, 1.2);
        // fade is 20 ms, so notes touch with a short dip of loudness at the join
        const Setup s = analyse (v);
        test::check (s.notes.size() == 2, test::fmt ("one pitch sung twice with a loudness dip is %zu notes (2)", s.notes.size()));
        const Setup glide = analyse (test::sing ({ { 0.1, 0.8, 60.0, 5.5, 100.0 } }, 1.2));
        test::check (glide.notes.size() == 1, test::fmt ("one note with a vibrato of +-100 cents stays one note (%zu)", glide.notes.size()));
    }

    // ---- [3] no edit, no change ----------------------------------------------------------------------------------------
    std::printf ("\n[3] untouched audio stays untouched\n");
    {
        const auto out = renderAll (phraseSetup, phraseSetup.notes);
        test::check (out == phraseSetup.voice.audio, "with no edits the render is bit-exact the input");
        auto notes = phraseSetup.notes;
        notes[1].target += 2.0f; // the second note up two semitones
        const auto edited = renderAll (phraseSetup, notes);
        const auto& c = phraseSetup.contour;
        const int untouchedTo = notes[1].start * c.hop - (int) (0.12 * kRate), untouchedFrom = notes[1].end * c.hop + (int) (0.12 * kRate);
        bool same = true;
        for (int i = 0; i < untouchedTo; ++i)
            same = same && sameBits (edited[(size_t) i], phraseSetup.voice.audio[(size_t) i]);
        for (int i = untouchedFrom; i < (int) edited.size(); ++i)
            same = same && sameBits (edited[(size_t) i], phraseSetup.voice.audio[(size_t) i]);
        test::check (same, "the notes far from an edit are bit-exact the input");
        test::check (edited != phraseSetup.voice.audio, "the edited note does change");
    }

    // ---- [4] pitch accuracy of the result ------------------------------------------------------------------------------
    std::printf ("\n[4] the pitch that comes out is the pitch that was asked for\n");
    {
        // every voiced frame of the output against the pitch the plan asked for
        double worstRms = 0.0, worstMax = 0.0;
        for (const float semis : { -7.0f, -2.0f, -0.37f, 0.5f, 1.0f, 3.0f, 7.0f })
        {
            auto notes = phraseSetup.notes;
            for (auto& n : notes)
                n.target += semis;
            const Plan plan = Plan::build (phraseSetup.contour, notes);
            const auto m = measure (renderAll (phraseSetup, notes));
            for (const auto& n : notes)
            {
                double se = 0.0;
                int k = 0;
                for (int i = n.start + 12; i < n.end - 12; ++i)
                    if (m.isVoiced (i))
                    {
                        const double e = (m.midi[(size_t) i] - plan.outMidi[(size_t) i]) * 100.0;
                        se += e * e;
                        ++k;
                        worstMax = std::max (worstMax, std::fabs (e));
                    }
                worstRms = std::max (worstRms, std::sqrt (se / std::max (1, k)));
            }
        }
        test::check (worstRms < 2.0 && worstMax < 8.0, test::fmt ("phrase moved by -7 ... +7 semitones: the output follows the planned pitch frame by frame within %.2f cents rms, %.2f at worst", worstRms, worstMax));
        auto notes = phraseSetup.notes;
        for (auto& n : notes)
            n.target += 1.37f;
        const Plan plan = Plan::build (phraseSetup.contour, notes);
        double worst = 0.0;
        for (const auto& n : notes)
            worst = std::max (worst, std::fabs (steadyCentre (Contour { kRate, phraseSetup.contour.hop, plan.outMidi, phraseSetup.contour.confidence, phraseSetup.contour.levelDb, phraseSetup.contour.voiced }, n.start, n.end) - n.target) * 100.0);
        test::check (worst < 0.01, test::fmt ("the centre of every planned note is its target (%.4f cents off)", worst));
    }
    {
        // correcting out-of-tune singing to C major
        std::vector<test::SungNote> flat { { 0.1, 0.5, 60.0 - 0.38 }, { 0.7, 0.5, 62.0 + 0.30 }, { 1.3, 0.5, 64.0 - 0.22 }, { 1.9, 0.5, 65.0 + 0.41 }, { 2.5, 0.5, 67.0 - 0.15, 5.5, 35.0 } };
        const Setup s = analyse (test::sing (flat, 3.2));
        Key key;
        key.root = 0;
        key.scale = kMajor;
        auto notes = s.notes;
        for (auto& n : notes)
            edit::snap (n, key);
        const auto m = measure (renderAll (s, notes));
        const Plan plan = Plan::build (s.contour, notes);
        double worst = 0.0;
        bool onGrid = true;
        for (const auto& n : notes)
        {
            std::vector<float> got;
            for (int i = n.start + (n.end - n.start) / 5; i < n.end - (n.end - n.start) / 5; ++i)
                if (m.isVoiced (i))
                    got.push_back (m.midi[(size_t) i] - (plan.outMidi[(size_t) i] - n.target)); // take the sung shape out: what is left is the centre
            std::nth_element (got.begin(), got.begin() + (long) got.size() / 2, got.end());
            worst = std::max (worst, std::fabs (got[got.size() / 2] - std::round (n.target)) * 100.0);
            onGrid = onGrid && std::fabs (n.target - std::round (n.target)) < 1e-4;
        }
        test::check (notes.size() == 5 && onGrid && worst < 2.0, test::fmt ("five notes off by up to 41 cents (one with a vibrato), snapped to C major: all within %.2f cents of the note (< 2)", worst));
    }

    {
        // many separate notes, each starting at a different phase of the waveform, each after a gap: every one has to be rendered
        std::vector<test::SungNote> many;
        for (int k = 0; k < 14; ++k)
            many.push_back ({ 0.1 + 0.4 * k + 0.00137 * k * k, 0.25, 52.0 + 0.7 * k });
        const Setup s = analyse (test::sing (many, 6.0));
        auto notes = s.notes;
        for (auto& n : notes)
            n.target += 2.0f;
        const Plan plan = Plan::build (s.contour, notes);
        const auto m = measure (renderAll (s, notes));
        int rendered = 0;
        for (const auto& n : notes)
        {
            double se = 0.0;
            int k = 0;
            for (int i = n.start + 8; i < n.end - 8; ++i)
                if (m.isVoiced (i))
                {
                    const double e = (m.midi[(size_t) i] - plan.outMidi[(size_t) i]) * 100.0;
                    se += e * e;
                    ++k;
                }
            rendered += k > 0 && std::sqrt (se / k) < 3.0;
        }
        test::check (notes.size() == many.size() && rendered == (int) notes.size(), test::fmt ("%zu notes after gaps, at 14 different onset phases: %d of them rendered at the planned pitch", notes.size(), rendered));
    }

    {
        // Down by whole semitones to two octaves. At exactly one and two octaves the grains lie a whole number of sung periods apart, and an average of
        // them is the recording again: the new fundamental has to be in the sound, not only in the plan.
        const Setup s = analyse (test::sing ({ { 0.1, 1.0, 72.0 } }, 1.2));
        const int from = (int) (0.4 * kRate), count = (int) (0.4 * kRate);
        double worst = 0.0, weakest = 0.0;
        int worstAt = 0, weakestAt = 0;
        for (int down = 1; down <= 24; ++down)
        {
            auto notes = s.notes;
            for (auto& n : notes)
                n.target -= (float) down;
            const auto out = renderAll (s, notes);
            const double off = std::fabs (medianPitch (measure (out), notes[0].start + 40, notes[0].end - 40) - (72.0 - down)) * 100.0;
            const auto partial = [&] (int h)
            {
                const double w = 2.0 * M_PI * h * 440.0 * std::exp2 ((72.0 - down - 69.0) / 12.0) / kRate;
                double re = 0.0, im = 0.0;
                for (int i = 0; i < count; ++i)
                {
                    const double x = out[(size_t) (from + i)] * (0.5 - 0.5 * std::cos (2.0 * M_PI * i / count));
                    re += x * std::cos (w * i);
                    im += x * std::sin (w * i);
                }
                return std::hypot (re, im);
            };
            double most = 1.0e-12;
            for (int h = 1; h <= 8; ++h)
                most = std::max (most, partial (h));
            const double level = 20.0 * std::log10 (partial (1) / most + 1.0e-12);
            if (off > worst) { worst = off; worstAt = down; }
            if (level < weakest) { weakest = level; weakestAt = down; }
        }
        test::check (s.notes.size() == 1 && worst < 10.0, test::fmt ("1 to 24 semitones down: within %.1f ct of the plan (< 10), the furthest %d down", worst, worstAt));
        test::check (weakest > -20.0, test::fmt ("and the lowest partial is there: at least %.1f dB beside the strongest (> -20), the weakest %d down", weakest, weakestAt));
    }

    {
        // Two octaves down, up to a cut inside a held low note: the sound just before the cut goes on as it was one period earlier. With gaps as long as
        // these, a recording left standing in the last one would be heard at its own pitch.
        const Setup s = analyse (test::sing ({ { 0.1, 1.0, 50.0 } }, 1.2));
        const int period = (int) std::lround (4.0 * kRate / (440.0 * std::exp2 ((50.0 - 69.0) / 12.0)));
        double alike = 1.0;
        for (int cut = 60; cut < 70 && s.notes.size() == 1; ++cut)
        {
            std::vector<Note> notes { makeNote (s.contour, s.notes[0].start, s.notes[0].start + cut), makeNote (s.contour, s.notes[0].start + cut, s.notes[0].end) };
            notes[0].target -= 24.0f;
            const auto out = renderAll (s, notes, 0.0);
            const int end = notes[0].end * s.contour.hop - s.contour.hop / 2 - (int) (0.004 * kRate) - 1;
            double ab = 0.0, aa = 1.0e-12, bb = 1.0e-12;
            for (int i = end - period; i < end; ++i)
            {
                const double a = out[(size_t) i], b = out[(size_t) (i - period)];
                ab += a * b;
                aa += a * a;
                bb += b * b;
            }
            alike = std::min (alike, ab / std::sqrt (aa * bb));
        }
        test::check (s.notes.size() == 1 && alike > 0.95, test::fmt ("a note two octaves down keeps its shape to its very end: %.3f alike at least (> 0.95)", alike));
    }

    // ---- [5] what the other controls do ---------------------------------------------------------------------------------
    std::printf ("\n[5] vibrato, drift, formant, gain\n");
    {
        auto notes = phraseSetup.notes;
        notes[1].vibrato = 0.0f; // the note with the vibrato of +-45 cents
        const auto out = renderAll (phraseSetup, notes);
        const auto m = measure (out);
        const auto spread = [&] (const Contour& c, const Note& n)
        {
            double lo = 1e9, hi = -1e9;
            for (int i = n.start + (n.end - n.start) / 3; i < n.end - (n.end - n.start) / 5; ++i)
                if (c.isVoiced (i))
                {
                    lo = std::min<double> (lo, c.midi[(size_t) i]);
                    hi = std::max<double> (hi, c.midi[(size_t) i]);
                }
            return (hi - lo) * 100.0;
        };
        const double before = spread (phraseSetup.contour, phraseSetup.notes[1]), after = spread (m, notes[1]);
        test::check (before > 60.0 && after < 25.0, test::fmt ("vibrato 0 %%: pitch range of the note %.0f -> %.0f cents", before, after));
        auto doubled = phraseSetup.notes;
        doubled[1].vibrato = 2.0f;
        const double wide = spread (measure (renderAll (phraseSetup, doubled)), doubled[1]);
        test::check (wide > 1.6 * before && wide < 2.4 * before, test::fmt ("vibrato 200 %%: %.0f -> %.0f cents", before, wide));
    }
    {
        auto notes = phraseSetup.notes;
        notes[2].drift = 1.0f; // the note that wanders by +-70 cents at 0.7 Hz
        const auto m = measure (renderAll (phraseSetup, notes));
        const auto spread = [&] (const Contour& c, const Note& n)
        {
            double lo = 1e9, hi = -1e9;
            for (int i = n.start + (n.end - n.start) / 6; i < n.end - (n.end - n.start) / 6; ++i)
                if (c.isVoiced (i))
                {
                    lo = std::min<double> (lo, c.midi[(size_t) i]);
                    hi = std::max<double> (hi, c.midi[(size_t) i]);
                }
            return (hi - lo) * 100.0;
        };
        const double before = spread (phraseSetup.contour, phraseSetup.notes[2]), after = spread (m, notes[2]);
        test::check (before > 15.0 && after < 0.35 * before, test::fmt ("drift 100 %%: the wander of the note %.0f -> %.0f cents", before, after));
    }
    {
        // formants stay where they are when the pitch moves, and move when they are asked to
        const Setup s = analyse (test::sing ({ { 0.1, 1.2, 45.0 } }, 1.5)); // 110 Hz: the harmonics are close enough to follow the envelope
        const int a = (int) (0.4 * kRate), b = (int) (1.0 * kRate);
        const double base = test::centroid (s.voice.audio, a, b, kRate);
        auto up = s.notes;
        up[0].target += 4.0f;
        const auto shifted = renderAll (s, up);
        const double moved = test::centroid (shifted, a, b, kRate);
        auto formant = s.notes;
        formant[0].formant = 4.0f;
        const auto warped = renderAll (s, formant);
        const double warpedCentroid = test::centroid (warped, a, b, kRate);
        const auto pitchAfterFormant = medianPitch (measure (warped), (int) (0.5 * kRate / s.contour.hop), (int) (0.9 * kRate / s.contour.hop));
        test::check (std::fabs (moved / base - 1.0) < 0.12, test::fmt ("a pitch shift of +4 semitones moves the spectral centroid %.1f %% (a resampling shifter would move it 26 %%)", 100.0 * (moved / base - 1.0)));
        test::check (warpedCentroid / base > 1.10, test::fmt ("formant +4 semitones moves the centroid %.1f %% up", 100.0 * (warpedCentroid / base - 1.0)));
        test::check (std::fabs (pitchAfterFormant - 45.0) * 100.0 < 3.0, test::fmt ("and leaves the pitch alone (%.2f cents off)", (pitchAfterFormant - 45.0) * 100.0));
    }
    {
        auto notes = phraseSetup.notes;
        notes[0].gainDb = 6.0f;
        const auto out = renderAll (phraseSetup, notes);
        const auto& c = phraseSetup.contour;
        const int a = (notes[0].start + (notes[0].end - notes[0].start) / 3) * c.hop, b = (notes[0].end - (notes[0].end - notes[0].start) / 3) * c.hop;
        const double ratio = test::rms (out, a, b) / test::rms (phraseSetup.voice.audio, a, b);
        test::check (std::fabs (20.0 * std::log10 (ratio) - 6.0) < 0.1, test::fmt ("gain +6 dB reads %.2f dB", 20.0 * std::log10 (ratio)));
    }
    {
        double worst = 0.0;
        for (const float semis : { -5.0f, -2.0f, 2.0f, 5.0f })
        {
            auto notes = phraseSetup.notes;
            for (auto& n : notes)
                n.target += semis;
            const auto out = renderAll (phraseSetup, notes);
            for (const auto& n : notes)
            {
                const int a = (n.start + (n.end - n.start) / 3) * phraseSetup.contour.hop, b = (n.end - (n.end - n.start) / 3) * phraseSetup.contour.hop;
                worst = std::max (worst, std::fabs (20.0 * std::log10 (test::rms (out, a, b) / test::rms (phraseSetup.voice.audio, a, b))));
            }
        }
        test::check (worst < 2.0, test::fmt ("a pitch shift of up to 5 semitones changes the level of a note by at most %.2f dB (< 2)", worst));
    }

    // ---- [6] clicks, partial renders, channels -------------------------------------------------------------------------------
    std::printf ("\n[6] smoothness and consistency\n");
    {
        auto notes = phraseSetup.notes;
        notes[0].target += 1.3f;
        notes[1].target -= 2.0f;
        notes[3].target += 0.4f;
        const auto out = renderAll (phraseSetup, notes);
        double maxIn = 0.0, maxOut = 0.0;
        for (size_t i = 1; i < out.size(); ++i)
        {
            maxIn = std::max (maxIn, (double) std::fabs (phraseSetup.voice.audio[i] - phraseSetup.voice.audio[i - 1]));
            maxOut = std::max (maxOut, (double) std::fabs (out[i] - out[i - 1]));
        }
        test::check (maxOut < 1.6 * maxIn, test::fmt ("largest step between samples %.4f against %.4f in the input (no clicks)", maxOut, maxIn));
    }
    {
        auto notes = phraseSetup.notes;
        notes[1].target += 1.0f;
        notes[2].target -= 1.0f;
        const Plan plan = Plan::build (phraseSetup.contour, notes);
        const std::vector<const float*> src { phraseSetup.voice.audio.data() };
        const int n = (int) phraseSetup.voice.audio.size();
        const auto full = Psola::render (src, n, phraseSetup.contour, phraseSetup.marks, plan, 0, n);
        const int hop = phraseSetup.contour.hop;
        const auto part = Psola::render (src, n, phraseSetup.contour, phraseSetup.marks, plan, notes[2].start * hop, notes[2].end * hop);
        bool same = part.start >= full.start && part.end <= full.end && part.end - part.start > 0;
        for (int i = part.start; same && i < part.end; ++i)
            same = sameBits (part.data[0][(size_t) (i - part.start)], full.data[0][(size_t) (i - full.start)]);
        test::check (same, test::fmt ("rendering only the dirty range gives exactly the samples a full render gives (%d..%d)", part.start, part.end));
    }
    {
        std::vector<const float*> src { phraseSetup.voice.audio.data(), phraseSetup.voice.audio.data() };
        auto notes = phraseSetup.notes;
        notes[1].target += 1.0f;
        const Plan plan = Plan::build (phraseSetup.contour, notes);
        const int n = (int) phraseSetup.voice.audio.size();
        const auto r = Psola::render (src, n, phraseSetup.contour, phraseSetup.marks, plan, 0, n);
        test::check (r.data[0] == r.data[1], "two identical channels give two identical results");
    }

    // ---- [7] keys and tuning -----------------------------------------------------------------------------------------------
    std::printf ("\n[7] key, scale and tuning\n");
    {
        Key key;
        key.scale = kMajor;
        key.root = 2;
        test::check (std::fabs (key.snap (61.6) - 62.0) < 1e-9 && std::fabs (key.snap (60.4) - 61.0) < 1e-9, "D major: 61.6 -> D (62), 60.4 -> C# (61)");
        key.a4Hz = 440.0 * std::exp2 (0.3 / 12.0);
        test::check (std::fabs (key.snap (62.25) - 62.3) < 1e-9, "with a reference 30 cents sharp the grid is 30 cents sharp");
        test::check (noteName (60) == "C4" && noteName (69) == "A4" && noteName (48) == "C3", "note names: C4 = 60, A4 = 69");
        std::vector<Note> melody;
        const auto add = [&] (float midi, int frames) { Note n; n.centre = n.target = midi; n.start = 0; n.end = frames; melody.push_back (n); };
        add (62, 80); add (66, 40); add (64, 40); add (62, 60); add (69, 40); add (67, 30); add (66, 30); add (64, 30); add (61, 30); add (62, 100);
        const auto guess = detectKey (melody);
        test::check (guess.root == 2 && ! guess.minor, test::fmt ("a melody in D major is detected as %s %s", kNoteNames[guess.root], guess.minor ? "minor" : "major"));
        std::vector<Note> sharp = melody;
        for (auto& n : sharp)
            n.centre += 0.30f;
        const auto tuning = detectTuning (sharp);
        test::check (std::fabs (tuning.a4Hz - 440.0 * std::exp2 (0.3 / 12.0)) < 0.2, test::fmt ("notes 30 cents sharp: reference found at %.2f Hz (%.2f expected)", tuning.a4Hz, 440.0 * std::exp2 (0.3 / 12.0)));
    }
    {
        std::vector<Note> notes;
        Contour c;
        c.midi.assign (400, 60.0f);
        c.voiced.assign (400, 1);
        c.confidence.assign (400, 1.0f);
        c.levelDb.assign (400, -20.0f);
        notes.push_back (makeNote (c, 0, 200));
        notes[0].target += 1.5f;
        notes[0].vibrato = 0.5f;
        test::check (edit::splitAt (notes, c, 80) == 0 && notes.size() == 2 && notes[0].end == 80 && notes[1].start == 80, "split cuts a note in two at the frame");
        test::check (std::fabs (notes[0].shift() - 1.5f) < 1e-5 && std::fabs (notes[1].shift() - 1.5f) < 1e-5 && std::fabs (notes[1].vibrato - 0.5f) < 1e-6f, "both halves keep the shift and the settings");
        test::check (edit::splitAt (notes, c, 2) == -1, "a note is not cut within 4 frames of its edge");
        test::check (edit::mergeWithNext (notes, c, 0) && notes.size() == 1 && notes[0].start == 0 && notes[0].end == 200 && std::fabs (notes[0].shift() - 1.5f) < 1e-5, "merge puts them back, shift kept");
    }

    // ---- [8] speed ---------------------------------------------------------------------------------------------------------
    std::printf ("\n[8] speed (informational)\n");
    {
        const auto v = test::sing ({ { 0.0, 20.0, 60.0, 5.5, 40.0 } }, 20.0);
        const auto t0 = std::chrono::steady_clock::now();
        const auto c = measure (v.audio);
        const auto t1 = std::chrono::steady_clock::now();
        const auto marks = Psola::findMarks (v.audio.data(), (int) v.audio.size(), c);
        const auto t2 = std::chrono::steady_clock::now();
        auto notes = std::vector<Note> { makeNote (c, 0, c.numFrames()) };
        notes[0].target += 1.0f;
        const Plan plan = Plan::build (c, notes);
        const std::vector<const float*> src { v.audio.data() };
        const auto r = Psola::render (src, (int) v.audio.size(), c, marks, plan, 0, (int) v.audio.size());
        const auto t3 = std::chrono::steady_clock::now();
        const auto ms = [] (auto a, auto b) { return std::chrono::duration<double, std::milli> (b - a).count(); };
        std::printf ("  20 s of audio: tracking %.0f ms, marks %.0f ms, full resynthesis %.0f ms (%zu samples)\n", ms (t0, t1), ms (t1, t2), ms (t2, t3), r.data[0].size());
    }

    // ---- [9] limits ----------------------------------------------------------------------------------------------------
    std::printf ("\n[9] what the engine refuses\n");
    {
        Note n = phraseSetup.notes[1];
        n.target = n.centre + 130.0f;
        n.clampTarget();
        test::check (std::fabs (n.target - (n.centre + kMaxShiftSemitones)) < 1.0e-4f, test::fmt ("a target 130 semitones up is held to +%.0f from the sung pitch", kMaxShiftSemitones));
        n.target = std::nanf ("");
        n.clampTarget();
        test::check (n.target == n.centre, "a NaN target goes back to the sung pitch");
        n.centre = 5.0f;
        n.target = -20.0f;
        n.clampTarget();
        test::check (n.target == kLowestTargetMidi, "and a target is never below MIDI 0");

        // the engine's own limit, for a plan that did not come from the editor: +130 semitones is refused, not rendered
        auto notes = phraseSetup.notes;
        notes[1].target = notes[1].centre + 130.0f;
        const auto t0 = std::chrono::steady_clock::now();
        const auto out = renderAll (phraseSetup, notes);
        const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();
        bool finite = true;
        for (const float v : out)
            finite = finite && std::isfinite (v);
        test::check (finite && ms < 3000.0, test::fmt ("a note planned 130 semitones up renders in %.0f ms, finite (it used to run to the loop guard)", ms));
        test::check (out == phraseSetup.voice.audio, "... and is left as it was sung");
        notes[1].target = notes[1].centre + 12.0f;
        test::check (renderAll (phraseSetup, notes) != phraseSetup.voice.audio, "while an octave up is rendered");

        // the cut into notes stops when asked to
        Contour c;
        c.sampleRate = kRate;
        c.hop = 240;
        const int frames = 6000;
        c.midi.assign ((size_t) frames, 60.0f);
        c.confidence.assign ((size_t) frames, 1.0f);
        c.levelDb.assign ((size_t) frames, -20.0f);
        c.voiced.assign ((size_t) frames, 1);
        for (int i = 0; i < frames; ++i)
            c.midi[(size_t) i] += (float) (i / 500 % 3) + 0.3f * std::sin ((float) i * 0.2f);
        int polls = 0;
        const auto stopped = Segmenter::segment (c, {}, [&polls] { return ++polls >= 3; });
        test::check (polls <= 4 && stopped.empty(), test::fmt ("cancelling the fit of a 30 s voiced stretch stops it after %d polls", polls));
        test::check (Segmenter::segment (c).size() >= 3, "and without a cancel the same stretch is cut into its steps");

        // a note can only be cut where both halves are long enough
        const auto& base = phraseSetup.notes;
        const int mid = (base[0].start + base[0].end) / 2;
        auto copy = base;
        test::check (edit::splitIndex (base, mid) == 0 && edit::splitIndex (base, base[0].start + 1) < 0, "splitIndex says where a note can be cut, without cutting it");
        test::check (edit::splitAt (copy, phraseSetup.contour, mid) == 0 && copy.size() == base.size() + 1, "and splitAt cuts there");
    }

    // ---- [10] transition: the sung pitch at the start of a note ---------------------------------------------------------------
    std::printf ("\n[10] transition: the sung pitch at the start of a note\n");
    {
        // (a) 0 is the plan as before: a note that was never given the field and one whose field is 0 plan the same, bit for bit
        auto zero = phraseSetup.notes;
        for (auto& n : zero)
            n.transition = 0.0f;
        const Plan before = Plan::build (phraseSetup.contour, phraseSetup.notes), at0 = Plan::build (phraseSetup.contour, zero);
        bool same = before.outMidi.size() == at0.outMidi.size() && before.active == at0.active;
        for (size_t i = 0; same && i < before.outMidi.size(); ++i)
            same = sameBits (before.outMidi[i], at0.outMidi[i]) && sameBits (before.shiftCents[i], at0.shiftCents[i])
                   && sameBits (before.formantSt[i], at0.formantSt[i]) && sameBits (before.gainDb[i], at0.gainDb[i]);
        test::check (same && ! phraseSetup.notes.empty() && phraseSetup.notes[0].transition == 0.0f, "(a) TRANSITION 0 (the default) plans the phrase bit for bit as it did before the field existed");

        // (b) a 60 ms slide into note B, from A's pitch to B's, straddling the boundary: the detected line runs 60 -> 62 over frames 52..64, the
        //     note starts at frame 60, so its window (40 ms = 8 frames) holds the end of the slide and the corrected line is exact from frame 68 on.
        Contour slide;
        slide.sampleRate = 48000.0;
        slide.hop = 240;
        const int frames = 160, boundary = 60;
        slide.midi.assign ((size_t) frames, 0.0f);
        slide.confidence.assign ((size_t) frames, 1.0f);
        slide.levelDb.assign ((size_t) frames, -20.0f);
        slide.voiced.assign ((size_t) frames, 1);
        for (int f = 0; f < frames; ++f)
            slide.midi[(size_t) f] = f < 52 ? 60.0f : f <= 64 ? (float) (60.0 + 2.0 * (f - 52) / 12.0) : 62.0f;
        std::vector<Note> two { makeNote (slide, 0, boundary), makeNote (slide, boundary, frames) };
        two[1].target = 62.5f; // B moved half a semitone up, with no drift and no vibrato: its corrected pitch is exactly 62.5
        two[1].drift = 1.0f;
        two[1].vibrato = 0.0f;
        const int window = (int) std::lround (Plan::transitionMs * 0.001 * slide.sampleRate / slide.hop);
        const auto planAt = [&] (float amount)
        {
            auto n = two;
            n[1].transition = amount;
            return Plan::build (slide, n);
        };
        const Plan p0 = planAt (0.0f), p1 = planAt (1.0f);
        const auto detected = [&] (int f) { return (double) slide.midi[(size_t) f]; };

        const double followed = (p1.outMidi[(size_t) boundary] - detected (boundary)) * 100.0;
        test::check (std::fabs (followed) < 1.0, test::fmt ("(b) at TRANSITION 100 %% the planned pitch at the note's start is the detected one (%.4f cents off, < 1)", followed));
        const double notFollowed = (p0.outMidi[(size_t) boundary] - detected (boundary)) * 100.0;
        test::check (std::fabs (notFollowed) > 40.0, test::fmt ("(b) at 0 %% it is not: the glided line is %.1f cents from the detected pitch there", notFollowed));

        // the formula, frame by frame, at 50 % and 100 %: w * detected + (1 - w) * glided inside the window, the plan at 0 from its end on
        double worstBlend = 0.0;
        int changedAfter = 0;
        for (const float amount : { 0.5f, 1.0f })
        {
            const Plan p = planAt (amount);
            for (int f = boundary; f < frames; ++f)
            {
                const int k = f - boundary;
                if (k < window)
                {
                    const double t = (double) k / (window - 1), s = t * t * (3.0 - 2.0 * t), w = amount * (1.0 - s);
                    const double expect = w * detected (f) + (1.0 - w) * p0.outMidi[(size_t) f];
                    worstBlend = std::max (worstBlend, std::fabs (p.outMidi[(size_t) f] - expect) * 100.0);
                }
                else if (! sameBits (p.outMidi[(size_t) f], p0.outMidi[(size_t) f]))
                    ++changedAfter;
            }
        }
        test::check (worstBlend < 0.01, test::fmt ("(b) inside the window the plan is w * detected + (1 - w) * glided, frame by frame (worst %.4f cents, < 0.01)", worstBlend));
        test::check (changedAfter == 0, test::fmt ("(b) from the window's end on it is the plan at 0, bit for bit (%d frames differ)", changedAfter));
        double afterWindow = 0.0;
        for (int f = boundary + window; f < frames; ++f)
            afterWindow = std::max (afterWindow, std::fabs (p1.outMidi[(size_t) f] - 62.5) * 100.0);
        test::check (afterWindow < 0.01, test::fmt ("(b) at TRANSITION 100 %% the planned pitch at frame %d (40 ms) and later is the corrected 62.5 exactly (%.4f cents off)", window, afterWindow));

        // Where the voice does not stop between two notes, the way back to the sung pitch begins before the boundary: a correction that lets go in one
        // frame is a jump of the pitch, and it was heard (two women's voices, every note corrected).
        {
            const auto steepest = [&] (float amount)
            {
                auto n = two;
                n[0].target = 60.5f;
                n[1].transition = amount;
                const Plan p = Plan::build (slide, n);
                double most = 0.0;
                for (int f = 1; f < frames; ++f)
                    most = std::max (most, (double) std::fabs (p.shiftCents[(size_t) f] - p.shiftCents[(size_t) f - 1]));
                return most;
            };
            test::check (steepest (1.0f) < 16.0, test::fmt ("(b) between two joined notes, both moved by half a semitone, the correction never changes by more than %.1f cents in 5 ms (16)", steepest (1.0f)));

            // before the start: the sung pitch comes back over the window and no earlier, and not at all when the voice stops there
            const auto beforeStart = [&] (Contour c)
            {
                auto n = two;
                n[0].target = 60.5f;
                const Plan off = Plan::build (c, n);
                n[1].transition = 1.0f;
                const Plan on = Plan::build (c, n);
                int first = boundary;
                for (int f = boundary - 1; f >= 0; --f)
                    if (c.voiced[(size_t) f] && ! sameBits (on.outMidi[(size_t) f], off.outMidi[(size_t) f]))
                        first = f;
                return boundary - first;
            };
            Contour stops = slide;
            stops.voiced[(size_t) boundary - 1] = stops.voiced[(size_t) boundary] = 0;
            test::check (beforeStart (slide) == window - 1 && beforeStart (stops) == 0,
                         test::fmt ("(b) it begins %d frames before the start of a joined note (%d), and %d where the voice stops (0)", beforeStart (slide), window - 1, beforeStart (stops)));

            // a short note between two others still reaches its target
            double shortBy = 0.0, step = 0.0;
            for (const int length : { 16, 20, 24, 40 })
            {
                Contour flat = slide;
                std::fill (flat.midi.begin(), flat.midi.end(), 60.0f);
                std::vector<Note> three { makeNote (flat, 0, 60), makeNote (flat, 60, 60 + length), makeNote (flat, 60 + length, frames) };
                for (auto& n : three)
                {
                    n.target += 0.5f;
                    n.transition = 1.0f;
                }
                const Plan p = Plan::build (flat, three);
                for (int f = 60 + length - 8; f <= 60 + length; ++f)
                    step = std::max (step, (double) std::fabs (p.shiftCents[(size_t) f] - p.shiftCents[(size_t) f - 1]));
                flat.midi = p.outMidi;
                shortBy = std::max (shortBy, std::fabs (steadyCentre (flat, 60, 60 + length) - 60.5) * 100.0);
            }
            test::check (step < 21.0, test::fmt ("(b) and out of those notes the correction of 50 cents changes by at most %.1f cents in 5 ms (21)", step));
            test::check (shortBy < 1.0, test::fmt ("(b) notes of 80, 100, 120 and 200 ms between joined notes reach their target (%.2f cents short, < 1)", shortBy));
        }

        // (c) the centre of every note is on its target to the cent at every TRANSITION value: the settled part is beyond the window
        double worstCentre = 0.0;
        for (const float amount : { 0.0f, 0.5f, 1.0f })
        {
            auto notes = phraseSetup.notes;
            for (auto& n : notes)
            {
                n.target += 1.37f;
                n.transition = amount;
            }
            const Plan plan = Plan::build (phraseSetup.contour, notes);
            const Contour out { kRate, phraseSetup.contour.hop, plan.outMidi, phraseSetup.contour.confidence, phraseSetup.contour.levelDb, phraseSetup.contour.voiced };
            for (const auto& n : notes)
                worstCentre = std::max (worstCentre, std::fabs (steadyCentre (out, n.start, n.end) - n.target) * 100.0);
            worstCentre = std::max (worstCentre, std::fabs (steadyCentre (Contour { slide.sampleRate, slide.hop, planAt (amount).outMidi, slide.confidence, slide.levelDb, slide.voiced }, boundary, frames) - 62.5) * 100.0);
        }
        test::check (worstCentre < 0.01, test::fmt ("(c) the centre of every note is on its target at TRANSITION 0, 50 and 100 %% (worst %.4f cents off, < 0.01)", worstCentre));

        // (d) the field is part of what undo compares, and reset takes it back
        Note x = makeNote (slide, boundary, frames), y = x;
        y.transition = 0.5f;
        test::check (x.identicalTo (x) && ! x.identicalTo (y) && ! y.identicalTo (x), "(d) identicalTo sees a change of TRANSITION");
        y.reset();
        test::check (y.transition == 0.0f && y.identicalTo (x), "and reset() takes it back to 0");
    }

    // ---- [11] a note the detector missed ---------------------------------------------------------------------------------------
    std::printf ("\n[11] a note the detector missed, looked for again where the user points\n");
    {
        // the middle one of three notes, very quiet or full of breath: the whole-file search leaves it out
        const auto phraseWith = [] (double level, double breathDb)
        {
            auto v = test::sing ({ { 0.2, 0.6, 60.0 }, { 1.2, 0.5, 60.3 }, { 2.2, 0.6, 64.0 } }, 3.0);
            const int a = (int) (1.2 * v.rate), b = (int) (1.7 * v.rate);
            const double breath = test::rms (v.audio, a + 3000, b - 3000) * std::pow (10.0, breathDb / 20.0);
            std::mt19937 random (3);
            std::normal_distribution<float> noise (0.0f, (float) breath);
            for (int i = a; i < b; ++i)
                v.audio[(size_t) i] = (float) level * (v.audio[(size_t) i] + noise (random));
            return v;
        };
        const auto tryIt = [] (const test::Voice& v, const char* what, double movedWithinCents)
        {
            const int n = (int) v.audio.size();
            auto c = PitchAnalyzer::analyse (v.audio.data(), n, v.rate);
            auto marks = Psola::findMarks (v.audio.data(), n, c);
            const auto old = marks;
            const auto notes = Segmenter::segment (c);
            const int from = c.frameAtSample (1.2 * v.rate), to = c.frameAtSample (1.7 * v.rate);
            test::check (notes.size() == 2 && notes[0].end <= from + 2 && notes[1].start >= to - 2, test::fmt ("(the detector misses the %s note: %zu notes)", what, notes.size()));
            if (notes.size() != 2)
                return;
            const auto span = missed::findAt (v.audio.data(), n, c, notes[0].end, notes[1].start, (from + to) / 2, {});
            test::check (std::abs (span.start - from) <= 4 && std::abs (span.end - to) <= 4, test::fmt ("a second look finds the %s one, to within 4 frames at both ends (%d..%d, sung %d..%d)", what, span.start, span.end, from, to));
            missed::overlay (missed::measure (v.audio.data(), n, c, span, {}), span, c, marks);
            const float centre = steadyCentre (c, span.start, span.end);
            test::check (std::fabs (centre - 60.3f) < 0.06f, test::fmt ("and its pitch within 6 cents (%.1f off)", (centre - 60.3) * 100.0));
            test::check (std::includes (marks.begin(), marks.end(), old.begin(), old.end()) && marks.size() > old.size() + 80 && std::is_sorted (marks.begin(), marks.end()), "with marks of its own, and every mark of the other notes where it was");

            // moved like any other note: the pitch that comes out is the pitch asked for, and the rest is the recording
            std::vector<Note> list { makeNote (c, notes[0].start, notes[0].end), makeNote (c, span.start, span.end), makeNote (c, notes[1].start, notes[1].end) };
            list[1].target += 2.0f;
            const auto plan = Plan::build (c, list);
            const auto r = Psola::render ({ v.audio.data() }, n, c, marks, plan, 0, n);
            const auto after = PitchAnalyzer::analyse (r.data[0].data(), n, v.rate, missed::laxer ({}));
            const double off = 100.0 * (steadyCentre (after, span.start, span.end) - 62.3);
            test::check (std::fabs (off) < movedWithinCents, test::fmt ("moved two semitones it sounds two semitones above what was sung (%.1f cents off, < %.0f)", off, movedWithinCents));
            const int before = (from - 12) * c.hop, behind = (to + 12) * c.hop;
            test::check (std::memcmp (r.data[0].data(), v.audio.data(), sizeof (float) * (size_t) before) == 0
                             && std::memcmp (r.data[0].data() + behind, v.audio.data() + behind, sizeof (float) * (size_t) (n - behind)) == 0,
                         "and the audio around it is untouched, bit for bit");
        };
        tryIt (phraseWith (0.002, -200.0), "quiet", 1.0);
        tryIt (phraseWith (1.0, 3.0), "breathy", 20.0); // with more breath than voice the reading itself wanders: up to 17 cents over 36 other takes of noise

        int invented = 0;
        for (unsigned seed = 0; seed < 20; ++seed)
        {
            std::mt19937 random (seed);
            std::normal_distribution<float> noise (0.0f, 0.05f);
            std::vector<float> x (96000);
            float y = 0.0f;
            const float smooth = seed % 2 == 0 ? 1.0f : 0.2f; // white, and a darker hiss
            for (auto& s : x)
                s = y += smooth * (noise (random) - y);
            const auto c = PitchAnalyzer::analyse (x.data(), (int) x.size(), 48000.0);
            const auto span = missed::findAt (x.data(), (int) x.size(), c, 0, c.numFrames(), 200, {});
            invented += span.end > span.start ? 1 : 0;
        }
        test::check (invented == 0, test::fmt ("no note is found in plain noise (%d of 20)", invented));
    }

    std::printf ("\n[12] how a note was sung, as numbers (NoteShape.h)\n");
    {
        // a contour written by hand, so every answer is known: 1.4 s around C4 at 5 ms a frame
        const auto noteOf = [] (const std::function<double (double)>& cents, double level = -20.0)
        {
            Contour c;
            c.midi.assign (280, 60.0f);
            c.confidence.assign (280, 0.9f);
            c.levelDb.assign (280, (float) level);
            c.voiced.assign (280, 1);
            for (int f = 0; f < 280; ++f)
                c.midi[(size_t) f] = (float) (60.0 + 0.01 * cents (f * 0.005));
            return shapeOf (c, makeNote (c, 0, 280));
        };
        const auto still = noteOf ([] (double) { return 0.0; }, -23.0);
        test::check (still.vibratoHz <= 0.0 && std::fabs (still.driftCents) < 0.1 && still.wobbleCents < 0.1 && still.settleMs < 0.1 && std::fabs (still.levelDb + 23.0) < 0.01 && std::fabs (still.confidence - 0.9) < 0.001,
                     "a still note has no vibrato, drift or wobble, and its own level and confidence");
        const auto sung = noteOf ([] (double t) { return 40.0 * std::sin (2.0 * M_PI * 5.6 * t); });
        test::check (std::fabs (sung.vibratoHz - 5.6) < 0.11 && std::fabs (sung.vibratoCents - 40.0) < 1.0 && sung.wobbleCents < 3.0,
                     test::fmt ("a vibrato of 5.6 Hz and 40 cents is read as %.1f Hz and %.1f cents (%.1f left over)", sung.vibratoHz, sung.vibratoCents, sung.wobbleCents));
        const auto slow = noteOf ([] (double t) { return 40.0 * std::sin (2.0 * M_PI * 0.7 * t); });
        const auto line = noteOf ([] (double t) { return 50.0 * (t - 0.7); });
        test::check (slow.vibratoHz <= 0.0 && line.vibratoHz <= 0.0, "a slow wander and a slide are not called vibrato");
        test::check (std::fabs (line.driftCents - 50.0 * (1.395 - 2 * 0.2)) < 1.0, test::fmt ("a slide of 50 cents a second over the 1 s in the middle is a drift of %.1f cents", line.driftCents));
        std::mt19937 random (3);
        std::normal_distribution<double> noise (0.0, 12.0);
        const auto shaky = noteOf ([&] (double) { return noise (random); });
        test::check (shaky.vibratoHz <= 0.0 && std::fabs (shaky.wobbleCents - 12.0) < 1.5, test::fmt ("an irregular shake of 12 cents rms is wobble (%.1f), not vibrato", shaky.wobbleCents));
        const auto scoop = noteOf ([] (double t) { return t < 0.1 ? -150.0 + 1500.0 * t : t > 1.3 ? -1000.0 * (t - 1.3) : 0.0; });
        test::check (scoop.startCents < -120.0 && std::fabs (scoop.settleMs - 80.0) < 6.0 && scoop.endCents < -70.0,
                     test::fmt ("a scoop from 150 cents below that takes 100 ms starts at %.0f and settles after %.0f ms; the fall ends at %.0f", scoop.startCents, scoop.settleMs, scoop.endCents));

        const auto v = test::sing ({ { 0.2, 1.6, 64.0, 5.6, 42.0 } }, 2.0); // and through the tracker, from audio
        const auto c = PitchAnalyzer::analyse (v.audio.data(), (int) v.audio.size(), v.rate);
        const auto spans = Segmenter::segment (c, {});
        const auto heard = spans.empty() ? NoteShape {} : shapeOf (c, makeNote (c, spans[0].start, spans[0].end));
        test::check (spans.size() == 1 && std::fabs (heard.vibratoHz - 5.6) < 0.15 && std::fabs (heard.vibratoCents - 42.0) < 3.0,
                     test::fmt ("a sung vibrato of 5.6 Hz and 42 cents is read from the audio as %.1f Hz and %.1f cents", heard.vibratoHz, heard.vibratoCents));
    }

    return test::finish ("OrpheusTests");
}
