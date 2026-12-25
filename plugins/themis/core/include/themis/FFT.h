// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Common.h"

#include <pantheon/dsp/Fft.h>

#include <cstddef>
#include <vector>

namespace themis
{
using FFT = pdsp::Fft<float>;

// FFT of a real signal of length n (power of two, >= 4) using one complex FFT of length n/2.
// Produces bins 0..n/2. Holds scratch buffers, so one instance must not be used from two threads at once.
class RealFFT
{
public:
    explicit RealFFT (int sizePow2)
        : n (sizePow2), half (sizePow2 / 2), fft (sizePow2 / 2), zRe (static_cast<size_t> (sizePow2 / 2)), zIm (zRe.size()),
          wRe (zRe.size() + 1), wIm (zRe.size() + 1)
    {
        for (int k = 0; k <= half; ++k)
        {
            const double a = -2.0 * kPi * k / n;
            wRe[static_cast<size_t> (k)] = static_cast<float> (std::cos (a));
            wIm[static_cast<size_t> (k)] = static_cast<float> (std::sin (a));
        }
    }

    int size() const { return n; }

    // x: n real samples. outRe/outIm: n/2 + 1 bins each.
    void forward (const float* x, float* outRe, float* outIm)
    {
        run (x, [&] (int k, float re, float im) {
            outRe[k] = re;
            outIm[k] = im;
        });
    }

    // power[k] = scale * |X[k]|^2 for k = 0..n/2.
    void powerSpectrum (const float* x, float* power, float scale)
    {
        run (x, [&] (int k, float re, float im) { power[k] = (re * re + im * im) * scale; });
    }

private:
    template <typename Sink>
    void run (const float* x, Sink&& sink)
    {
        for (int j = 0; j < half; ++j)
        {
            zRe[static_cast<size_t> (j)] = x[2 * j];
            zIm[static_cast<size_t> (j)] = x[2 * j + 1];
        }
        fft.transform (zRe.data(), zIm.data());

        // Split the packed transform Z into the even (Fe) and odd (Fo) sample spectra and recombine.
        for (int k = 0; k <= half; ++k)
        {
            const size_t a = static_cast<size_t> (k == half ? 0 : k);
            const size_t b = static_cast<size_t> (k == 0 ? 0 : half - k);
            const float feRe = 0.5f * (zRe[a] + zRe[b]), feIm = 0.5f * (zIm[a] - zIm[b]);
            const float foRe = 0.5f * (zIm[a] + zIm[b]), foIm = -0.5f * (zRe[a] - zRe[b]);
            const float wr = wRe[static_cast<size_t> (k)], wi = wIm[static_cast<size_t> (k)];
            sink (k, feRe + wr * foRe - wi * foIm, feIm + wr * foIm + wi * foRe);
        }
    }

    int n, half;
    FFT fft;
    std::vector<float> zRe, zIm, wRe, wIm;
};
} // namespace themis
