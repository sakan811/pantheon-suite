// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <cmath>
#include <complex>
#include <cstddef>
#include <utility>
#include <vector>

#if defined(_MSC_VER) || defined(__GNUC__) || defined(__clang__)
 #define PDSP_RESTRICT __restrict
#else
 #define PDSP_RESTRICT
#endif

// The suite's own Fourier transform, for plain C++ code (a plugin's JUCE code may use juce::dsp::FFT, which is faster on macOS).
namespace pdsp
{
// Radix-2, in place, for a power of two (1 is allowed and does nothing). The constructor and prepare() allocate; transform() does not, and
// changes nothing in the object, so any thread may call it. Nothing is scaled: forward then inverse gives n times the input.
template <class T>
class Fft
{
public:
    Fft() = default;
    explicit Fft (int powerOfTwo) { prepare (powerOfTwo); }

    void prepare (int powerOfTwo)
    {
        n = powerOfTwo;
        // Stored per stage, so each pass reads them in a row: the stage with half-length h owns entries [h - 1, 2h - 1), w_k = exp (-i pi k / h).
        twRe.assign (static_cast<std::size_t> (n > 1 ? n - 1 : 0), T (0));
        twIm = twRe;
        for (int h = 1; h < n; h <<= 1)
            for (int k = 0; k < h; ++k)
            {
                const double a = -3.14159265358979323846 * k / h;
                twRe[static_cast<std::size_t> (h - 1 + k)] = static_cast<T> (std::cos (a));
                twIm[static_cast<std::size_t> (h - 1 + k)] = static_cast<T> (std::sin (a));
            }
        int bits = 0;
        while ((1 << bits) < n)
            ++bits;
        rev.assign (static_cast<std::size_t> (n), 0);
        for (int i = 0; i < n; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                if (i & (1 << b))
                    r |= 1 << (bits - 1 - b);
            rev[static_cast<std::size_t> (i)] = r;
        }
    }

    int size() const noexcept { return n; }

    // Forward (e^-i), real and imaginary parts apart, n of each. The inverse is transform (im, re).
    void transform (T* re, T* im) const noexcept
    {
        for (int i = 0; i < n; ++i)
            if (const int j = rev[static_cast<std::size_t> (i)]; j > i)
            {
                std::swap (re[i], re[j]);
                std::swap (im[i], im[j]);
            }
        // the first stage: w = 1, no multiplies
        for (int i = 0; i + 1 < n; i += 2)
        {
            const T tr = re[i + 1], ti = im[i + 1];
            re[i + 1] = re[i] - tr;
            im[i + 1] = im[i] - ti;
            re[i] += tr;
            im[i] += ti;
        }
        for (int h = 2; h < n; h <<= 1)
        {
            const T* wr = twRe.data() + (h - 1);
            const T* wi = twIm.data() + (h - 1);
            for (int i = 0; i < n; i += 2 * h)
            {
                T* PDSP_RESTRICT ar = re + i;
                T* PDSP_RESTRICT br = re + i + h;
                T* PDSP_RESTRICT ai = im + i;
                T* PDSP_RESTRICT bi = im + i + h;
                for (int k = 0; k < h; ++k)
                {
                    const T tr = br[k] * wr[k] - bi[k] * wi[k];
                    const T ti = br[k] * wi[k] + bi[k] * wr[k];
                    br[k] = ar[k] - tr;
                    bi[k] = ai[k] - ti;
                    ar[k] += tr;
                    ai[k] += ti;
                }
            }
        }
    }

    // The same on n complex numbers.
    void transform (std::complex<T>* x, bool inverse) const noexcept
    {
        for (int i = 0; i < n; ++i)
            if (const int j = rev[static_cast<std::size_t> (i)]; j > i)
                std::swap (x[i], x[j]);
        for (int h = 1; h < n; h <<= 1)
            for (int i = 0; i < n; i += 2 * h)
                for (int k = 0; k < h; ++k)
                {
                    const T wr = twRe[static_cast<std::size_t> (h - 1 + k)];
                    const T wi = inverse ? -twIm[static_cast<std::size_t> (h - 1 + k)] : twIm[static_cast<std::size_t> (h - 1 + k)];
                    const std::complex<T> a = x[i + k], b = x[i + k + h];
                    const std::complex<T> t (b.real() * wr - b.imag() * wi, b.real() * wi + b.imag() * wr); // written out: operator* also handles infinities
                    x[i + k] = a + t;
                    x[i + k + h] = a - t;
                }
    }

private:
    int n = 0;
    std::vector<T> twRe, twIm;
    std::vector<int> rev;
};

// The periodic Hann window: frames at a quarter of its length sum to a constant.
template <class T>
std::vector<T> hannWindow (int size)
{
    std::vector<T> w (static_cast<std::size_t> (size));
    for (int i = 0; i < size; ++i)
        w[static_cast<std::size_t> (i)] = static_cast<T> (0.5 - 0.5 * std::cos (2.0 * 3.14159265358979323846 * i / size));
    return w;
}
} // namespace pdsp
