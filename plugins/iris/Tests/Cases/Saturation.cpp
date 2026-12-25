// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The Sat mode: its curves, its aliasing, and what it leaves alone.

#include "Support.h"

void testSaturation()
{
    std::printf("\n[6] CLEAN and SAT\n");
    const auto harmonic = [&] (const Stereo& o, int k) { return toDb (amplitudeAt (o.l, 1000.0 * k, 12000, oneSecond) / amplitudeAt (o.l, 1000.0, 12000, oneSecond)); };

    EngineParams clean;
    setBand (clean, 0, BandType::bell, 1000.0, 12.0, 1.0);
    const auto loud = sine (1000.0, 0.3, oneSecond + 12000);
    const auto cleanOut = runSame (clean, loud);
    check (harmonic (cleanOut, 3) < -110.0 && harmonic (cleanOut, 2) < -110.0,
           fmt ("CLEAN adds no harmonics: 2nd %.0f dB, 3rd %.0f dB", harmonic (cleanOut, 2), harmonic (cleanOut, 3)));

    EngineParams tape = clean;
    tape.sat = true;
    tape.style = SatStyle::tape;
    const auto tapeOut = runSame (tape, loud);
    check (harmonic (tapeOut, 3) > -45.0 && harmonic (tapeOut, 3) < -10.0 && harmonic (tapeOut, 2) < -80.0,
           fmt ("SAT, Tape: odd harmonics (3rd %.1f dB, 5th %.1f dB), no even ones (2nd %.0f dB)", harmonic (tapeOut, 3), harmonic (tapeOut, 5), harmonic (tapeOut, 2)));

    EngineParams tube = tape;
    tube.style = SatStyle::tube;
    const auto tubeOut = runSame (tube, loud);
    check (harmonic (tubeOut, 2) > -50.0 && harmonic (tubeOut, 2) < -10.0,
           fmt ("SAT, Tube: even harmonics appear (2nd %.1f dB, 3rd %.1f dB)", harmonic (tubeOut, 2), harmonic (tubeOut, 3)));

    EngineParams console = tape;
    console.style = SatStyle::console;
    const auto consoleOut = runSame (console, loud);
    check (harmonic (consoleOut, 3) > -60.0 && harmonic (consoleOut, 3) < harmonic (tapeOut, 3) + 0.01,
           fmt ("SAT, Console: gentler than Tape (3rd %.1f dB against %.1f dB)", harmonic (consoleOut, 3), harmonic (tapeOut, 3)));

    // Small signals stay linear: SAT only shows when the boost gets loud.
    const auto small = sine (1000.0, 0.003, oneSecond + 12000);
    const double smallClean = toDb (amplitudeAt (runSame (clean, small).l, 1000.0, 12000, oneSecond)), smallSat = toDb (amplitudeAt (runSame (tape, small).l, 1000.0, 12000, oneSecond));
    check (std::fabs (smallClean - smallSat) < 0.01, fmt ("a -50 dBFS signal: CLEAN and SAT differ by %.4f dB", smallSat - smallClean));

    // Drive moves the knee: with a moderate boost, more drive means more harmonics.
    {
        EngineParams gentle;
        setBand (gentle, 0, BandType::bell, 1000.0, 6.0, 1.0);
        gentle.sat = true;
        const auto tone = sine (1000.0, 0.2, oneSecond + 12000);
        double last = -300.0;
        bool rising = true;
        std::string line;
        for (double drive : { 0.0, 6.0, 12.0 })
        {
            gentle.driveDb = drive;
            const double h3 = harmonic (runSame (gentle, tone), 3);
            rising = rising && h3 > last + 3.0;
            last = h3;
            line += fmt (" %.0f dB: %.1f dB;", drive, h3);
        }
        check (rising, "a +6 dB boost: the 3rd harmonic rises with Drive (" + line.substr (1) + ")");
    }

    // Only boosts saturate: cuts and cut filters are the same in both modes, bit for bit.
    EngineParams cuts;
    setBand (cuts, 0, BandType::bell, 1000.0, -12.0, 1.0);
    setBand (cuts, 1, BandType::lowCut, 80.0, 0.0);
    setBand (cuts, 2, BandType::highCut, 14000.0, 0.0);
    setBand (cuts, 3, BandType::notch, 3000.0, 0.0, 3.0);
    const auto bell = sine (1000.0, 0.8, 20000);
    EngineParams cutsSat = cuts;
    cutsSat.sat = true;
    check (identical (runSame (cuts, bell), runSame (cutsSat, bell)), "cuts, cut filters and notches do not saturate: same output in both modes");

    // Why the shaper is anti-aliased: a 3rd harmonic of 9.7 kHz is at 29.1 kHz, which folds down to 18.9 kHz.
    {
        const int n = 48000;
        const auto x = sine (9700.0, 0.5, n);
        Shaper adaa;
        adaa.reset (SatStyle::tape);
        adaa.setSampleRate (fs);
        std::vector<float> a ((size_t) n), naive ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            a[(size_t) i] = (float) (x[(size_t) i] + adaa.residual (SatStyle::tape, x[(size_t) i], 4.0));
            naive[(size_t) i] = (float) (std::tanh (4.0 * x[(size_t) i]) / 4.0);
        }
        const double aliasA = toDb (amplitudeAt (a, 18900.0, 0, n)), aliasNaive = toDb (amplitudeAt (naive, 18900.0, 0, n));
        check (aliasA < aliasNaive - 8.0, fmt ("anti-aliasing: the folded 3rd harmonic is %.1f dB with ADAA, %.1f dB without", aliasA, aliasNaive));
    }
}
