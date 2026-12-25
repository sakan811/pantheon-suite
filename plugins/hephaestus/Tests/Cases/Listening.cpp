// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// What the user listens and looks with: the solo of a band, the band solo strip and the spectrum analyzer.

#include "Support.h"

void testBandSolo()
{
    std::printf ("\n[12] Band solo: ADDS plays only what a band adds, BAND the band's own region; releasing returns the output bit for bit\n");
    const auto in = noise (48000, 7, 0.3f);
    const auto setup = [] (Rig& rig)
    {
        rig.p.bands[0] = saturateBand (60.0, 300.0, 8.0);
        rig.p.bands[1] = saturateBand (1000.0, 3000.0, 8.0);
        rig.p.bands[2] = fillBand (extendParams());
    };

    // What the bands add together is the delta; the bands' solos are its parts, so they must sum to it.
    Rig delta;
    setup (delta);
    delta.p.delta = true;
    const auto whole = delta.runMono (in);

    std::vector<float> sum (in.size(), 0.0f);
    for (int b = 0; b < 3; ++b)
    {
        Rig rig;
        setup (rig);
        rig.eng.monitor.soloKind = (int) SoloKind::adds;
        rig.eng.monitor.soloBand = b;
        const auto part = rig.runMono (in);
        for (size_t i = 0; i < in.size(); ++i)
            sum[i] += part[i];
    }
    float worst = 0.0f, peak = 0.0f;
    for (size_t i = 24000; i < in.size(); ++i)
    {
        worst = std::max (worst, std::fabs (sum[i] - whole[i]));
        peak = std::max (peak, std::fabs (whole[i]));
    }
    check (peak > 0.01f && worst < 1.0e-4f, fmt ("the three bands' ADDS solos sum to the delta (peak %.3f, max error %.1e)", peak, worst));

    // BAND: a tone inside the band passes, one well outside is gone.
    {
        const auto tones = sines ({ { 1400.0, 0.2 }, { 200.0, 0.2 } }, 48000);
        Rig rig;
        setup (rig);
        rig.eng.monitor.soloKind = (int) SoloKind::band;
        rig.eng.monitor.soloBand = 1;
        const auto out = rig.runMono (tones);
        const double inside = db (settledAmplitude (out, 1400.0) / 0.2), outside = db (settledAmplitude (out, 200.0) / 0.2);
        check (inside > -1.5 && outside < -30.0, fmt ("BAND solo of a 1-3 kHz band: 1.4 kHz %+.1f dB, 200 Hz %+.1f dB", inside, outside));
    }

    // Releasing it: the output is the plain output again, exactly.
    {
        Rig soloed, plain;
        setup (soloed);
        setup (plain);
        soloed.eng.monitor.soloKind = (int) SoloKind::adds;
        soloed.eng.monitor.soloBand = 0;
        const std::vector<float> first (in.begin(), in.begin() + 24000), second (in.begin() + 24000, in.end());
        soloed.runMono (first);
        plain.runMono (first);
        soloed.eng.monitor.soloBand = -1;
        const auto a = soloed.runMono (second), b = plain.runMono (second);
        float mid = 0.0f;
        for (size_t i = 0; i < 400; ++i)
            mid = std::max (mid, std::fabs (a[i] - b[i]));
        float after = 0.0f;
        for (size_t i = 1000; i < a.size(); ++i)
            after = std::max (after, std::fabs (a[i] - b[i]));
        check (mid > 0.001f && after == 0.0f, fmt ("while it fades out the output differs (%.3f), once it has, it equals the plain output (max difference %.1e)", mid, after));
    }
}

void testBandSoloStrip()
{
    std::printf ("\n[12b] Band solo strip: the six main bands of music (pdsp::bands); each passes its own range, all six are flat, releasing is bit-exact\n");
    namespace mb = pdsp::bands;
    // Half a second of a settled tone, the frequencies on even hertz so the window holds whole cycles (no leakage).
    const auto wholeCycles = [] (const std::vector<float>& x, double f) { return amplitudeAt (x, 24000, 24000, f); };
    double worstOwn = 0.0, worstNarrow = 0.0, loudestNeighbour = -200.0, loudestOther = -200.0;
    bool ok = true;
    for (int band = 0; band < mb::kCount; ++band)
        for (int tone = 0; tone < mb::kCount; ++tone)
        {
            const double f = 2.0 * std::round (std::sqrt (mb::kBands[(size_t) tone].loHz * mb::kBands[(size_t) tone].hiHz) / 2.0); // the middle, in octaves (whole cycles in the window)
            Rig rig, plain;
            rig.eng.monitor.regions = 1u << band;
            const auto x = sines ({ { f, 0.2 } }, 48000);
            const double g = db (wholeCycles (rig.runMono (x), f) / wholeCycles (plain.runMono (x), f)); // against the plain output
            if (band == tone)
            {
                const bool narrow = mb::kBands[(size_t) band].hiHz / mb::kBands[(size_t) band].loHz <= 2.01; // Low-Mid: one octave
                (narrow ? worstNarrow : worstOwn) = std::max (narrow ? worstNarrow : worstOwn, std::fabs (g));
                ok = ok && std::fabs (g) < (narrow ? 4.3 : 2.0);
            }
            else if (std::abs (band - tone) == 1)
                loudestNeighbour = std::max (loudestNeighbour, g), ok = ok && g < -13.0;
            else
                loudestOther = std::max (loudestOther, g), ok = ok && g < -35.0;
        }
    check (ok, fmt ("a band passes a tone in its middle within %.2f dB (%.2f dB for the octave-wide low-mid); the next band's tone is %.1f dB down at most, the others %.1f dB",
                    worstOwn, worstNarrow, loudestNeighbour, loudestOther));

    double worst = 0.0;
    for (double f : { 30.0, 60.0, 150.0, 250.0, 500.0, 1000.0, 2000.0, 6000.0, 12000.0 })
    {
        Rig soloed, plain;
        soloed.eng.monitor.regions = mb::kAllBands;
        const auto x = sines ({ { f, 0.2 } }, 48000);
        worst = std::max (worst, std::fabs (db (wholeCycles (soloed.runMono (x), f) / wholeCycles (plain.runMono (x), f))));
    }
    check (worst < 0.05, fmt ("all six together are flat against the plain output (largest deviation %.3f dB over nine tones, the crossovers included)", worst));

    // It works on what is heard, so it combines with a band solo; releasing it returns the plain output exactly.
    {
        const auto in = noise (48000, 11, 0.3f);
        Rig soloed, plain;
        soloed.p.bands[0] = plain.p.bands[0] = saturateBand (60.0, 300.0, 8.0);
        soloed.eng.monitor.regions = 0b000110u;
        const std::vector<float> first (in.begin(), in.begin() + 24000), second (in.begin() + 24000, in.end());
        soloed.runMono (first);
        plain.runMono (first);
        soloed.eng.monitor.regions = 0u;
        const auto a = soloed.runMono (second), b = plain.runMono (second);
        float fading = 0.0f, after = 0.0f;
        for (size_t i = 0; i < 400; ++i)
            fading = std::max (fading, std::fabs (a[i] - b[i]));
        for (size_t i = 1000; i < a.size(); ++i)
            after = std::max (after, std::fabs (a[i] - b[i]));
        check (fading > 0.001f && after == 0.0f, fmt ("while it fades out the output differs (%.3f), once it has, it equals the plain output (max difference %.1e)", fading, after));
    }

    // A mono buffer (one channel) is soloed too, and stays finite.
    {
        Engine e;
        e.prepare (fs, 512);
        e.monitor.regions = 1u << 5;
        juce::AudioBuffer<float> mono (1, 24000);
        const auto x = sines ({ { 100.0, 0.3 }, { 10000.0, 0.3 } }, 24000);
        std::copy (x.begin(), x.end(), mono.getWritePointer (0));
        e.process (mono, cleanParams());
        std::vector<float> out (mono.getReadPointer (0), mono.getReadPointer (0) + 24000);
        const double hi = db (amplitudeAt (out, 12000, 12000, 10000.0) / 0.3), lo = db (amplitudeAt (out, 12000, 12000, 100.0) / 0.3);
        check (hi > -2.0 && lo < -60.0, fmt ("a mono buffer: High solo keeps 10 kHz at %+.1f dB (the crossover's skirt, 0.7 octave above 6 kHz) and takes 100 Hz to %.0f dB", hi, lo));
    }
}

void testSpectrumAnalyzer()
{
    std::printf ("\n[10] Spectrum analyzer calibration (8192-point Hann, dBFS, tilt around 1 kHz)\n");
    const int N = pdsp::SpectrumAnalyzer::fftSize;
    const double binHz = fs / N;

    // Pushes a sine on the given channels, lets the analyzer consume it, and returns the analyzer.
    const auto measure = [&] (double f, float tilt, bool bothChannels, pdsp::SpectrumAnalyzer& an)
    {
        static pdsp::StereoTap tap;
        const auto x = sines ({ { f, 0.5 } }, 3 * N); // 0.5 amplitude = -6.02 dBFS
        const std::vector<float> silence (x.size(), 0.0f);
        const float* ch[2] = { x.data(), bothChannels ? x.data() : silence.data() };
        tap.push (ch, 2, (int) x.size());
        an.setSampleRate (fs);
        an.setTilt (tilt);
        an.update (tap);
    };

    const double f1k = 171 * binHz, f4k = 683 * binHz; // bin-centred
    pdsp::SpectrumAnalyzer flat, tilted, offBin, oneSided;
    measure (f1k, 0.0f, true, flat);
    measure (f4k, 4.5f, true, tilted);
    measure (f1k + 0.5 * binHz, 0.0f, true, offBin);
    measure (f1k, 0.0f, false, oneSided);

    const double sixDb = -6.02;
    check (std::fabs (flat.peakInRange (900, 1100) - sixDb) < 0.15,
           fmt ("bin-centred 1 kHz sine at -6.02 dBFS reads %.2f dB", flat.peakInRange (900, 1100)));
    check (std::fabs (tilted.peakInRange (3900, 4100) - (sixDb + 4.5 * std::log2 (f4k / 1000.0))) < 0.15,
           fmt ("4 kHz with 4.5 dB/oct tilt reads %.2f dB (expected %.2f)", tilted.peakInRange (3900, 4100),
                sixDb + 4.5 * std::log2 (f4k / 1000.0)));
    check (std::fabs (offBin.peakInRange (900, 1100) - sixDb) < 1.5,
           fmt ("worst-case off-bin sine (Hann scalloping) reads %.2f dB, within 1.5 dB", offBin.peakInRange (900, 1100)));
    check (std::fabs (oneSided.peakInRange (900, 1100) - (sixDb - 3.01)) < 0.2,
           fmt ("left-only signal reads %.2f dB: L/R power is averaged, not summed", oneSided.peakInRange (900, 1100)));
    check (std::fabs (tilted.getTilt() - pdsp::SpectrumAnalyzer::defaultTilt) < 1.0e-6f && pdsp::SpectrumAnalyzer::defaultTilt == 4.5f,
           "default tilt is 4.5 dB/oct, as in common EQ analyzers");
}
