// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Bands without dynamics: nothing switched on, bells, shelves and cuts against their design, and the placements.

#include "Support.h"

void testTransparent()
{
    std::printf ("\n[1] With nothing switched on, the audio passes bit for bit\n");
    const auto l = noise (1, 0.7, 20000), r = noise (2, 0.7, 20000);

    EngineParams p;
    check (identical (runBoth (p, l, r), { l, r }), "CLEAN, no bands: output is the input");
    p.outGainDb = 1.0e-6; // what a host's 0.0 dB looks like after JUCE's parameter snapping
    check (identical (runBoth (p, l, r), { l, r }), "... also with the output gain at 0.000001 dB");
    p.outGainDb = 0.0;
    p.sat = true;
    p.driveDb = 30.0;
    check (identical (runBoth (p, l, r), { l, r }), "SAT at 30 dB drive, no bands: output is the input");

    p = {};
    setBand (p, 0, BandType::bell, 1000.0, 0.0);
    setBand (p, 1, BandType::highShelf, 5000.0, 0.0);
    setBand (p, 2, BandType::bell, 300.0, 0.0, 1.0, Placement::side);
    check (identical (runBoth (p, l, r), { l, r }), "bands on at 0 dB: output is the input");
}

void testBell()
{
    std::printf("\n[2] Bell, shelves and notch: the measured response is the designed one\n");
    EngineParams p;
    setBand (p, 0, BandType::bell, 1000.0, 6.0, 1.0);
    const double centre = gainAt (p, 1000.0), far = gainAt (p, 100.0);
    check (std::fabs (centre - 6.0) < 0.05, fmt ("bell +6 dB at 1 kHz reads %+.3f dB at 1 kHz", centre));
    check (std::fabs (far) < 0.15, fmt ("... and %+.3f dB a decade below", far));

    double worst = 0.0;
    for (double f : { 200.0, 500.0, 800.0, 1250.0, 2000.0, 5000.0 })
    {
        const double expected = bandResponseDb (p.bands[0], 0.0, fs, f);
        worst = std::max (worst, std::fabs (gainAt (p, f) - expected));
    }
    check (worst < 0.05, fmt ("six more frequencies agree with bandResponseDb to %.3f dB", worst));

    EngineParams q;
    setBand (q, 0, BandType::lowShelf, 200.0, 6.0, 0.7071);
    check (std::fabs (gainAt (q, 20.0) - 6.0) < 0.3 && std::fabs (gainAt (q, 5000.0)) < 0.1,
           fmt ("low shelf +6 dB at 200 Hz: %+.2f dB at 20 Hz, %+.2f dB at 5 kHz", gainAt (q, 20.0), gainAt (q, 5000.0)));
    q = {};
    setBand (q, 0, BandType::highShelf, 4000.0, -6.0, 0.7071);
    check (std::fabs (gainAt (q, 18000.0) + 6.0) < 0.5 && std::fabs (gainAt (q, 200.0)) < 0.1,
           fmt ("high shelf -6 dB at 4 kHz: %+.2f dB at 18 kHz, %+.2f dB at 200 Hz", gainAt (q, 18000.0), gainAt (q, 200.0)));
    q = {};
    setBand (q, 0, BandType::notch, 1000.0, 0.0, 4.0);
    check (gainAt (q, 1000.0, 0.5) < -40.0 && std::fabs (gainAt (q, 4000.0)) < 0.2,
           fmt ("notch at 1 kHz: %.1f dB at the notch, %+.2f dB at 4 kHz", gainAt (q, 1000.0, 0.5), gainAt (q, 4000.0)));
}

void testCuts()
{
    std::printf("\n[3] Low and high cut: Butterworth slopes of 12, 24, 36 and 48 dB per octave\n");
    const double expected[4] = { -12.30, -24.08, -36.12, -48.16 }; // 10 log10 (1 / (1 + 2^2N)) at half the corner
    for (int slope = 0; slope < 4; ++slope)
    {
        EngineParams p;
        setBand (p, 0, BandType::lowCut, 400.0, 0.0, 1.0, Placement::stereo, slope);
        const double half = gainAt (p, 200.0, 0.5), corner = gainAt (p, 400.0, 0.5), pass = gainAt (p, 4000.0, 0.5);
        check (std::fabs (half - expected[slope]) < 0.3 && std::fabs (corner + 3.01) < 0.1 && std::fabs (pass) < 0.01,
               fmt ("low cut %d dB/oct: %.2f dB at half the corner (want %.2f), %.2f at the corner, %+.3f in the pass band",
                    12 * (slope + 1), half, expected[slope], corner, pass));
    }
    EngineParams p;
    setBand (p, 0, BandType::highCut, 8000.0, 0.0, 1.0, Placement::stereo, 1);
    // The digital filter is the analogue one with its frequency axis warped: |H|^2 = 1 / (1 + (tan (pi f / fs) / tan (pi fc / fs))^(2 N)).
    const double warp = std::tan (M_PI * 16000.0 / fs) / std::tan (M_PI * 8000.0 / fs), want = -10.0 * std::log10 (1.0 + std::pow (warp, 8.0));
    const double half = gainAt (p, 16000.0, 0.5);
    check (std::fabs (half - want) < 0.3 && std::fabs (gainAt (p, 800.0, 0.5)) < 0.01,
           fmt ("high cut 24 dB/oct at 8 kHz: %.2f dB at 16 kHz (the warped Butterworth gives %.2f)", half, want));
}

void testPlacement()
{
    std::printf("\n[4] Left, Right, Mid and Side: a band touches only what it is placed on\n");
    const int n = oneSecond + 12000;
    const auto s = sine (1000.0, 0.2, n);
    const auto neg = scaled (s, -1.0);
    const auto other = sine (1700.0, 0.2, n);

    const auto level = [&] (const std::vector<float>& x) { return amplitudeAt (x, 1000.0, 12000, oneSecond); };
    const double ref = level (s);

    EngineParams p;
    setBand (p, 0, BandType::bell, 1000.0, 6.0, 1.0, Placement::mid);
    auto mid = runBoth (p, s, s);
    auto side = runBoth (p, s, neg);
    check (std::fabs (toDb (level (mid.l) / ref) - 6.0) < 0.05 && std::fabs (toDb (level (mid.r) / ref) - 6.0) < 0.05,
           fmt ("Mid +6 dB on a mono signal: %+.2f / %+.2f dB", toDb (level (mid.l) / ref), toDb (level (mid.r) / ref)));
    check (side.l == s && side.r == neg, "Mid band on a pure side signal: untouched, bit for bit");

    p = {};
    setBand (p, 0, BandType::bell, 1000.0, 6.0, 1.0, Placement::side);
    side = runBoth (p, s, neg);
    mid = runBoth (p, s, s);
    check (std::fabs (toDb (level (side.l) / ref) - 6.0) < 0.05 && std::fabs (toDb (level (side.r) / ref) - 6.0) < 0.05,
           fmt ("Side +6 dB on a pure side signal: %+.2f / %+.2f dB", toDb (level (side.l) / ref), toDb (level (side.r) / ref)));
    check (mid.l == s && mid.r == s, "Side band on a mono signal: untouched, bit for bit");

    p = {};
    setBand (p, 0, BandType::bell, 1000.0, 6.0, 1.0, Placement::left);
    auto lr = runBoth (p, s, other);
    check (std::fabs (toDb (level (lr.l) / ref) - 6.0) < 0.05 && lr.r == other, "Left band: left +6 dB, right untouched bit for bit");
    p.bands[0].place = Placement::right;
    lr = runBoth (p, other, s);
    check (std::fabs (toDb (level (lr.r) / ref) - 6.0) < 0.05 && lr.l == other, "Right band: right +6 dB, left untouched bit for bit");

    // A mid and a side band together are two independent equalisers.
    p = {};
    setBand (p, 0, BandType::bell, 1000.0, 6.0, 1.0, Placement::mid);
    setBand (p, 1, BandType::bell, 1000.0, -6.0, 1.0, Placement::side);
    const auto mixed = runBoth (p, s, other); // L = s, R = other (neither pure mid nor pure side)
    check (allFinite (mixed), "a mid band and a side band together stay finite");
}
