// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>
#include <functional>
#include <numeric>
#include <vector>

// The sample-rate conversion of a file that is written for good (Export.h). Session::resampled is quick and has no filter, which is enough to
// play a clip; an export to a lower rate must not fold what is over the new half rate back into what is heard.
namespace olympus::resample
{
inline double besselI0 (double x)
{
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 200; ++k)
    {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < sum * 1.0e-17) break;
    }
    return sum;
}

// A windowed sinc (Kaiser, about 118 dB down) of 96 periods of the lower rate to each side: flat to 0.46 of that rate, shut at 0.5. It is
// centred, so the sound stays where it was. The rates are whole numbers, so output sample n is exactly at n * from / to.
// `goOn` is asked every few thousand samples; false stops the conversion, which then returns an empty buffer.
inline juce::AudioBuffer<float> convert (const juce::AudioBuffer<float>& in, int from, int to, const std::function<bool()>& goOn = {})
{
    constexpr double kPeriods = 96.0, kBeta = 12.27, kCutoff = 0.48;
    const juce::int64 length = in.getNumSamples();
    if (from <= 0 || to <= 0 || length <= 0) return {};
    if (from == to) return juce::AudioBuffer<float> (in);
    const juce::int64 g = std::gcd ((juce::int64) from, (juce::int64) to), up = to / g, down = from / g;
    const juce::int64 outLength = juce::jmax ((juce::int64) 1, (length * to + from / 2) / from);
    const double low = juce::jmin (1.0, (double) to / (double) from);   // the lower rate as a part of the input's
    const int half = (int) std::ceil (kPeriods / low);
    const double top = besselI0 (kBeta), pi = juce::MathConstants<double>::pi;

    // the weights of one place between two input samples: `frac` past the sample at taps[half - 1]
    std::vector<float> taps ((size_t) (2 * half));
    const auto fill = [&] (double frac, float* t)
    {
        double sum = 0.0;
        std::vector<double> w ((size_t) (2 * half));
        for (int k = 0; k < 2 * half; ++k)
        {
            const double x = ((double) (k - half + 1) - frac) * low;     // in periods of the lower rate
            const double edge = x / kPeriods;
            const double window = std::abs (edge) < 1.0 ? besselI0 (kBeta * std::sqrt (1.0 - edge * edge)) / top : 0.0;
            const double a = 2.0 * kCutoff * x;
            const double sinc = std::abs (a) < 1.0e-12 ? 1.0 : std::sin (pi * a) / (pi * a);
            w[(size_t) k] = sinc * window;
            sum += w[(size_t) k];
        }
        for (int k = 0; k < 2 * half; ++k) t[k] = (float) (w[(size_t) k] / sum);   // a steady level stays what it was
    };
    // the usual rates share a few places, worked out once; an odd pair works each out as it comes
    const bool table = up <= 1024;
    std::vector<float> all;
    if (table)
    {
        all.resize ((size_t) up * taps.size());
        for (juce::int64 p = 0; p < up; ++p) fill ((double) p / (double) up, all.data() + (size_t) p * taps.size());
    }

    juce::AudioBuffer<float> out (in.getNumChannels(), (int) outLength);
    for (juce::int64 n = 0; n < outLength; ++n)
    {
        if (goOn && (n & 8191) == 0 && ! goOn()) return {};
        const juce::int64 at = n * down, base = at / up, phase = at % up;
        if (! table) fill ((double) phase / (double) up, taps.data());
        const float* t = table ? all.data() + (size_t) phase * taps.size() : taps.data();
        const juce::int64 first = base - half + 1;
        const int a = (int) juce::jmax ((juce::int64) 0, -first), b = (int) juce::jmin ((juce::int64) (2 * half), length - first);
        for (int ch = 0; ch < in.getNumChannels(); ++ch)
        {
            const float* src = in.getReadPointer (ch);
            double sum = 0.0;
            for (int k = a; k < b; ++k) sum += (double) t[k] * (double) src[first + k];
            out.setSample (ch, (int) n, (float) sum);
        }
    }
    return out;
}
} // namespace olympus::resample
