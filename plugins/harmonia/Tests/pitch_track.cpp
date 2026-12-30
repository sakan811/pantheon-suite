// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Writes the pitch of a WAV file as a table: pitch_track in.wav out.csv [minHz maxHz], 75 to 1000 Hz unless asked otherwise.
// One "t,midi" line every 5 ms (midi = 0 when unvoiced). It uses the engine's own detector, so it cannot show a mistake
// of that detector: compare with another tracker for that.

#include "TestSignals.h"
#include "WavIO.h"

#include <cstdlib>

// The whole text has to be a number; anything else is NaN, which prepareForRange() refuses.
static float parseHz (const char* text)
{
    char* end = nullptr;
    const float hz = std::strtof (text, &end);
    return end != text && *end == 0 ? hz : NAN;
}

int main (int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf (stderr, "usage: pitch_track in.wav out.csv [minHz maxHz]\n");
        return 1;
    }
    constexpr float usualMinHz = 75.0f;
    const float minHz = argc > 3 ? parseHz (argv[3]) : usualMinHz;
    const float maxHz = argc > 4 ? parseHz (argv[4]) : 1000.0f;

    wavio::Wav in;
    if (! wavio::read (argv[1], in))
        return 1;

    harmonia::PitchDetector det;
    if (const char* problem = testsig::prepareForRange (det, in.sampleRate, usualMinHz, minHz, maxHz))
    {
        std::fprintf (stderr, "pitch_track: %s (asked for %g to %g Hz)\n", problem, (double) minHz, (double) maxHz);
        return 1;
    }
    FILE* f = std::fopen (argv[2], "w");
    if (f == nullptr)
    {
        std::fprintf (stderr, "pitch_track: cannot write %s\n", argv[2]);
        return 1;
    }
    std::fprintf (f, "t,midi\n");

    const int hop = in.sampleRate / 200;
    float prev = 0.0f;
    bool was = false;
    for (size_t i = 0; i < in.data[0].size(); ++i)
    {
        float m = 0.0f;
        for (const auto& ch : in.data)
            m += ch[i];
        det.push (m / (float) in.data.size());
        if ((i + 1) % (size_t) hop == 0)
        {
            const auto r = det.detect (minHz, maxHz, prev, was);
            was = r.voiced;
            if (r.voiced)
                prev = r.period;
            std::fprintf (f, "%.4f,%.3f\n", (double) (i + 1) / in.sampleRate, r.voiced ? 69.0 + 12.0 * std::log2 (in.sampleRate / r.period / 440.0) : 0.0);
        }
    }
    std::fclose (f);
    return 0;
}
