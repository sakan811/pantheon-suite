// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "PitchAnalysis.h"
#include "Psola.h"
#include "Segmenter.h"

// A note the detector missed: a quiet or breathy one, which the whole-file search calls silence or breath because calling every
// breath a note would be worse. When the user points at such a gap, the same tracker looks again at that place only, with laxer limits.
//
// What it finds is kept as a span (which frames), never as pitches: measure() reads the pitch of a span from the recording again,
// from the span's own frames and nothing else, so the same span gives the same contour after undo, redo and a reopened project.
namespace orpheus::missed
{
constexpr int kMinFrames = 6;            // SegmenterSettings::minNoteFrames: 30 ms, below it a stretch is not a note
constexpr int kContextFrames = 20;       // the audio around a stretch the tracker may see: 100 ms, more than its window
constexpr double kSearchSeconds = 2.0;   // how far to each side of the pointer a note may reach
constexpr int kNearFrames = 10;          // a click this close (50 ms) to a stretch means that stretch
constexpr float kMinConfidence = 0.35f;  // the mean correlation of a stretch from one period to the next: noise that merely looks periodic is under it

inline AnalysisSettings laxer (AnalysisSettings s)
{
    s.silenceDb = -84.0;
    s.candidateLimit = 0.80f;
    s.unvoicedCost = 0.62f;
    return s;
}

// The laxer search over frames [from, to) of the recording: the frames of `c` it finds a pitch in, all others unvoiced.
inline Contour lookAgain (const float* x, int n, const Contour& c, int from, int to, const AnalysisSettings& settings)
{
    Contour out = c;
    std::fill (out.voiced.begin(), out.voiced.end(), (uint8_t) 0);
    const int first = std::max (0, from - kContextFrames), last = std::min (c.numFrames(), to + kContextFrames);
    const int a = first * c.hop, b = std::min (n, last * c.hop);
    if (b <= a)
        return out;
    const Contour piece = PitchAnalyzer::analyse (x + a, b - a, c.sampleRate, laxer (settings));
    for (int f = std::max (0, from); f < std::min (to, c.numFrames()); ++f)
        if (piece.isVoiced (f - first))
        {
            out.midi[(size_t) f] = piece.midi[(size_t) (f - first)];
            out.confidence[(size_t) f] = piece.confidence[(size_t) (f - first)];
            out.voiced[(size_t) f] = 1;
        }
    return out;
}

inline int reachFrames (const Contour& c) noexcept { return (int) (kSearchSeconds * c.sampleRate / c.hop); }

// The stretch with a pitch at `frame`, inside the gap [gapStart, gapEnd) between two notes; an empty span if there is none.
inline NoteSpan findAt (const float* x, int n, const Contour& c, int gapStart, int gapEnd, int frame, const AnalysisSettings& settings)
{
    const int reach = reachFrames (c);
    const int from = std::max (gapStart, frame - reach), to = std::min (gapEnd, frame + reach);
    const Contour seen = lookAgain (x, n, c, from, to, settings);
    NoteSpan best { 0, 0 };
    int nearest = kNearFrames + 1;
    for (int f = from; f < to; ++f)
    {
        if (! seen.isVoiced (f))
            continue;
        int e = f;
        double confidence = 0.0;
        for (; e < to && seen.isVoiced (e); ++e)
            confidence += seen.confidence[(size_t) e];
        const int distance = frame < f ? f - frame : std::max (0, frame - e + 1);
        if (e - f >= kMinFrames && confidence / (e - f) >= kMinConfidence && distance < nearest)
        {
            nearest = distance;
            best = { f, e };
        }
        f = e;
    }
    return best;
}

// What a second look at a span gives: the pitch of its frames (from span.start on) and the marks in it.
struct Piece
{
    std::vector<float> midi, confidence;
    std::vector<uint8_t> voiced;
    std::vector<double> marks;
};

// `detected` is the contour as the analysis left it: frames that have a pitch there are not in the piece.
inline Piece measure (const float* x, int n, const Contour& detected, const NoteSpan& span, const AnalysisSettings& settings)
{
    Contour seen = lookAgain (x, n, detected, span.start, span.end, settings);
    for (int f = span.start; f < span.end; ++f)
        if (detected.isVoiced (f))
            seen.voiced[(size_t) f] = 0;
    Piece p;
    p.marks = Psola::findMarks (x, n, seen);
    p.midi.assign (seen.midi.begin() + span.start, seen.midi.begin() + span.end);
    p.confidence.assign (seen.confidence.begin() + span.start, seen.confidence.begin() + span.end);
    p.voiced.assign (seen.voiced.begin() + span.start, seen.voiced.begin() + span.end);
    return p;
}

// Puts a piece into the contour and its marks among the marks. The marks of the other notes stay where they were, so a neighbour is
// rebuilt from the same ones as before.
inline void overlay (const Piece& piece, const NoteSpan& span, Contour& c, std::vector<double>& marks)
{
    for (int f = span.start; f < span.end; ++f)
        if (const auto i = (size_t) (f - span.start); piece.voiced[i] != 0)
        {
            c.midi[(size_t) f] = piece.midi[i];
            c.confidence[(size_t) f] = piece.confidence[i];
            c.voiced[(size_t) f] = 1;
        }
    const auto before = marks; // sorted
    for (const double m : piece.marks)
    {
        const double close = 0.5 * c.sampleRate / midiToHz (c.midiAt (m)); // half a period: nearer to an old mark, it is the same pulse
        const auto next = std::lower_bound (before.begin(), before.end(), m);
        if ((next == before.end() || *next - m > close) && (next == before.begin() || m - *(next - 1) > close))
            marks.push_back (m);
    }
    std::sort (marks.begin(), marks.end());
}
} // namespace orpheus::missed
