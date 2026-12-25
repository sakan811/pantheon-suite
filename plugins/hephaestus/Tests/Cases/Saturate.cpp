// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The saturate bands: aliasing, even and odd harmonics, acting on their own range only, and switching a band off.

#include "Support.h"

void testAliasing()
{
    std::printf ("\n[3] Aliasing: 5.3 kHz sine, tanh, +18 dB drive. Alias energy relative to the fundamental\n");
    const int N = 1 << 16;
    const double f = 7237.0 * fs / N; // exactly on a bin
    const auto in = sines ({ { f, 0.5 } }, N + 16384);

    const auto aliasLevel = [&] (const std::vector<float>& y)
    {
        std::vector<float> data ((size_t) N * 2, 0.0f);
        for (int i = 0; i < N; ++i)
            data[(size_t) i] = y[(size_t) (16384 + i)] * (float) (0.5 - 0.5 * std::cos (2.0 * M_PI * i / (N - 1)));
        juce::dsp::FFT fft (16);
        fft.performFrequencyOnlyForwardTransform (data.data());

        const double binHz = fs / N;
        double pFund = 0, pAlias = 0;
        for (int k = 20; k < N / 2; ++k)
        {
            const double hz = k * binHz;
            bool harmonic = false;
            for (int h = 1; h * f < fs * 0.5 + 100; h += 2) // odd harmonics expected from a symmetric curve
                if (std::fabs (hz - h * f) < 12 * binHz) harmonic = true;
            const double pw = (double) data[(size_t) k] * data[(size_t) k];
            if (std::fabs (hz - f) < 12 * binHz) pFund += pw;
            else if (! harmonic) pAlias += pw;
        }
        return 10.0 * std::log10 (pAlias / pFund + 1.0e-30);
    };

    // Naive reference: same drive, plain tanh at the base rate, no ADAA, no oversampling.
    std::vector<float> naive (in.size());
    for (size_t i = 0; i < in.size(); ++i)
        naive[i] = (float) (std::tanh (8.0 * in[i]) / 8.0);
    const double naiveDb = aliasLevel (naive);
    std::printf ("  naive tanh, no ADAA, no oversampling : %7.1f dB\n", naiveDb);

    double levels[4];
    for (int os = 0; os < 4; ++os)
    {
        Rig rig (os);
        rig.p.bands[0].drive = 8.0; // +18 dB
        levels[os] = aliasLevel (rig.runMono (in));
        std::printf ("  Hephaestus os=%d                       : %7.1f dB\n", os, levels[os]);
    }

    check (levels[0] < naiveDb - 6.0, "ADAA alone beats the naive shaper by > 6 dB");
    check (levels[2] < levels[0] - 10.0, "4x oversampling is > 10 dB cleaner than ADAA alone");
    check (levels[3] <= levels[2] + 1.0, "8x is no worse than 4x");
}

void testEvenOdd()
{
    std::printf ("\n[4] Even/odd control: 1 kHz sine, tanh, +12 dB drive on a 300 Hz - 4 kHz band\n");
    const auto in = sines ({ { 1000.0, 0.3 } }, 48000);

    for (double bias : { 0.0, 0.5 })
    {
        Rig rig;
        rig.p.bands[0] = saturateBand (300.0, 4000.0, 4.0);
        rig.p.bias = bias;
        const auto out = rig.runMono (in);
        const double a1 = settledAmplitude (out, 1000);
        const double h2 = db (settledAmplitude (out, 2000) / a1), h3 = db (settledAmplitude (out, 3000) / a1);
        const auto detail = fmt ("bias %.1f: H2 %+.1f dB, H3 %+.1f dB (re fundamental)", bias, h2, h3);
        check (bias == 0.0 ? (h2 < -90.0 && h3 > -40.0) : h2 > -40.0, detail);
    }
}

void testBandsActOnTheirRange()
{
    std::printf("\n[4b] Saturate bands act on their own range: 100 Hz sine, +24 dB drive\n");
    const auto in = sines ({ { 100.0, 0.3 } }, 48000);

    double h3[2];
    int i = 0;
    for (auto [lo, hi] : { std::pair<double, double> { 50.0, 200.0 }, { 2000.0, 4000.0 } })
    {
        Rig rig;
        rig.p.bands[0] = saturateBand (lo, hi, 16.0);
        const auto out = rig.runMono (in);
        h3[i++] = db (settledAmplitude (out, 300) / settledAmplitude (out, 100));
    }
    check (h3[0] > -30.0 && h3[1] < -60.0,
           fmt ("3rd harmonic: %+.1f dB with the band on the tone, %+.1f dB with the band at 2-4 kHz", h3[0], h3[1]));
}

void testBandSwitching()
{
    std::printf ("\n[8b] A band that is switched off fades out and leaves the clean signal exactly\n");
    const auto in = noise (96000, 5);
    Rig rig;
    rig.p.bands[0] = saturateBand (20.0, 20000.0, 8.0);
    rig.p.bands[1] = fillBand (extendParams());

    const std::vector<float> first (in.begin(), in.begin() + 48000), second (in.begin() + 48000, in.end());
    const auto outOn = rig.runMono (first);
    float sat = 0;
    for (size_t i = 24000; i < 48000; ++i) sat = std::max (sat, std::fabs (outOn[i] - first[i - (size_t) rig.eng.getLatency()]));

    rig.p.bands[0].on = rig.p.bands[1].on = false;
    const auto outOff = rig.runMono (second);
    const int latency = rig.eng.getLatency();
    float residue = 0;
    for (size_t i = 24000; i < 48000; ++i) residue = std::max (residue, std::fabs (outOff[i] - second[i - (size_t) latency]));

    check (sat > 0.01f && residue < 1.0e-6f,
           fmt ("bands on change the signal by up to %.3f; once off the output is the delayed input (max error %.1e)", sat, residue));
}
