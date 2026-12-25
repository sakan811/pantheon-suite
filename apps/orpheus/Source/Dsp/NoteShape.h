// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "NoteModel.h"

#include <array>

// How a note was sung, as numbers for somebody who cannot hear it: vibrato, drift, how it was reached and left, how steady and how loud.
// Everything is read from the contour; nothing here changes a note. Plain C++.
namespace orpheus
{
struct NoteShape
{
    double vibratoHz = 0.0, vibratoCents = 0.0; // rate and depth (centre to peak); both 0 when there is no regular vibrato
    double driftCents = 0.0;                    // where a straight line through the steady part ends, against where it starts
    double startCents = 0.0, endCents = 0.0;    // the first and last 20 ms against the centre: a scoop is below 0 at the start, a fall below 0 at the end
    double settleMs = 0.0;                      // until the pitch first stays within 30 cents of the centre
    double wobbleCents = 0.0;                   // rms of what is left when the line and the vibrato are taken away
    double levelDb = -120.0;                    // mean power of its frames, dB below full scale
    double confidence = 0.0;                    // 0..1, how periodic the voice is: low is breathy, rough or two voices
};

namespace shape
{
// The least-squares fit of a + b t + c sin + d cos to y (t in seconds from the middle): the share of the variance about the line that the sine
// explains, its amplitude, and the rms left over. `hz` 0 fits the line alone.
struct Fit { double slope = 0.0, amplitude = 0.0, rms = 0.0; };

inline Fit fit (const std::vector<double>& t, const std::vector<double>& y, double hz)
{
    const int terms = hz > 0.0 ? 4 : 2;
    std::array<std::array<double, 5>, 4> m {};
    const auto basis = [hz] (double at) { return std::array<double, 4> { 1.0, at, std::sin (2.0 * M_PI * hz * at), std::cos (2.0 * M_PI * hz * at) }; };
    for (size_t i = 0; i < t.size(); ++i)
    {
        const auto b = basis (t[i]);
        for (size_t r = 0; r < (size_t) terms; ++r)
        {
            for (size_t c = 0; c < (size_t) terms; ++c)
                m[r][c] += b[r] * b[c];
            m[r][4] += b[r] * y[i];
        }
    }
    std::array<double, 4> x {};
    for (size_t p = 0; p < (size_t) terms; ++p) // Gauss-Jordan: four well-separated terms, and a pivot of 0 leaves its term at 0
    {
        size_t best = p;
        for (size_t r = p + 1; r < (size_t) terms; ++r)
            if (std::fabs (m[r][p]) > std::fabs (m[best][p])) best = r;
        std::swap (m[p], m[best]);
        if (std::fabs (m[p][p]) < 1.0e-9)
            return {};
        for (size_t r = 0; r < (size_t) terms; ++r)
            if (r != p)
            {
                const double k = m[r][p] / m[p][p];
                for (size_t c = p; c < 5; ++c) m[r][c] -= k * m[p][c];
            }
    }
    for (size_t p = 0; p < (size_t) terms; ++p) x[p] = m[p][4] / m[p][p];
    double left = 0.0;
    for (size_t i = 0; i < t.size(); ++i)
    {
        const auto b = basis (t[i]);
        double v = y[i];
        for (size_t r = 0; r < (size_t) terms; ++r) v -= x[r] * b[r];
        left += v * v;
    }
    return { x[1], std::hypot (x[2], x[3]), std::sqrt (left / std::max<size_t> (1, t.size())) };
}

inline double median (std::vector<double> v)
{
    if (v.empty()) return 0.0;
    std::nth_element (v.begin(), v.begin() + (long) v.size() / 2, v.end());
    return v[v.size() / 2];
}
} // namespace shape

inline NoteShape shapeOf (const Contour& c, const Note& n)
{
    NoteShape out;
    std::vector<int> sung;
    double power = 0.0;
    for (int f = std::max (0, n.start); f < std::min (n.end, c.numFrames()); ++f)
    {
        power += std::pow (10.0, c.levelDb[(size_t) f] / 10.0);
        if (c.isVoiced (f))
        {
            sung.push_back (f);
            out.confidence += c.confidence[(size_t) f];
        }
    }
    if (sung.empty())
        return out;
    out.levelDb = 10.0 * std::log10 (std::max (1.0e-12, power / std::max (1, n.length())));
    out.confidence /= (double) sung.size();
    const double frame = c.hop / c.sampleRate;
    const auto cents = [&] (int f) { return 100.0 * (c.midi[(size_t) f] - n.centre); };

    const size_t edge = std::min<size_t> (sung.size(), (size_t) std::max (1L, std::lround (0.02 / frame)));
    std::vector<double> head, tail;
    for (size_t i = 0; i < edge; ++i)
    {
        head.push_back (cents (sung[i]));
        tail.push_back (cents (sung[sung.size() - 1 - i]));
    }
    out.startCents = shape::median (head);
    out.endCents = shape::median (tail);
    out.settleMs = 1000.0 * frame * n.length(); // never settles: the whole note
    for (size_t i = 0; i + edge <= sung.size(); ++i)
    {
        bool stays = true;
        for (size_t k = i; k < i + edge && stays; ++k)
            stays = std::fabs (cents (sung[k])) <= 30.0;
        if (stays)
        {
            out.settleMs = 1000.0 * frame * (sung[i] - n.start);
            break;
        }
    }

    // the steady part, as steadyCentre takes it: the slides at both ends are not drift and not vibrato
    const int trim = n.length() / 7;
    std::vector<double> t, y;
    for (const int f : sung)
        if (f >= n.start + trim && f < n.end - trim)
        {
            t.push_back (f * frame);
            y.push_back (cents (f));
        }
    if (t.size() < 6)
        return out;
    const double middle = 0.5 * (t.front() + t.back());
    for (double& v : t) v -= middle;
    const auto line = shape::fit (t, y, 0.0);
    out.driftCents = line.slope * (t.back() - t.front());
    out.wobbleCents = line.rms;

    // Vibrato: read in pieces of up to a second, because a singer's rate is not constant enough for one sine through a long note.
    const double span = t.back() - t.front();
    const int pieces = std::max (1, (int) std::floor (span));
    std::vector<double> rates;
    double depth = 0.0, left = 0.0;
    for (int p = 0; p < pieces; ++p)
    {
        const double from = t.front() + span * p / pieces, to = t.front() + span * (p + 1) / pieces;
        std::vector<double> pt, py;
        for (size_t i = 0; i < t.size(); ++i)
            if (t[i] >= from && t[i] <= to)
            {
                pt.push_back (t[i] - 0.5 * (from + to));
                py.push_back (y[i]);
            }
        if (pt.size() < 40 || to - from < 0.25) // under 200 ms of pitch a slide looks like half a wave
            continue;
        const auto flat = shape::fit (pt, py, 0.0);
        double bestHz = 0.0;
        shape::Fit best = flat;
        for (double hz = 3.5; hz <= 9.01; hz += 0.1)
            if (const auto f = shape::fit (pt, py, hz); f.rms < best.rms && hz * (to - from) >= 1.3)
            {
                best = f;
                bestHz = hz;
            }
        const bool clear = bestHz > 0.0 && best.amplitude >= 10.0 && best.rms * best.rms < 0.45 * flat.rms * flat.rms;
        left += (clear ? best.rms * best.rms : flat.rms * flat.rms) / pieces;
        if (clear)
        {
            rates.push_back (bestHz);
            depth += best.amplitude;
        }
    }
    if (! rates.empty() && 2 * (int) rates.size() >= pieces)
    {
        out.vibratoHz = shape::median (rates);
        out.vibratoCents = depth / (double) rates.size();
        out.wobbleCents = std::sqrt (left);
    }
    return out;
}
} // namespace orpheus
