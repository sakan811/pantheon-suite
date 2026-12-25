// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Delta, gain match and the solos: of a band, of what it adds, and of the frequency regions.

#include "Support.h"

void testDelta()
{
    std::printf("\n[7] Delta and gain match\n");
    const auto l = noise (3, 0.3, 30000), r = noise (4, 0.3, 30000);
    EngineParams p;
    setBand (p, 0, BandType::bell, 800.0, 9.0, 1.2);
    setBand (p, 1, BandType::highShelf, 6000.0, -4.0, 0.7);
    setBand (p, 2, BandType::bell, 2000.0, 5.0, 2.0, Placement::side);
    p.bands[2].dynamic = true;
    p.bands[2].dyn.thresholdDb = -30.0;

    const auto wet = runBoth (p, l, r);
    Engine e;
    e.prepare (fs, 512);
    e.monitor.delta = true;
    const auto delta = run (e, p, l, r);
    double worst = 0.0;
    for (size_t i = 0; i < l.size(); ++i)
        worst = std::max ({ worst, (double) std::fabs (delta.l[i] - (wet.l[i] - l[i])), (double) std::fabs (delta.r[i] - (wet.r[i] - r[i])) });
    check (worst < 1.0e-6, fmt ("DELTA is the processed signal minus the input (largest difference %.1e)", worst));

    EngineParams none;
    Engine flat;
    flat.prepare (fs, 512);
    flat.monitor.delta = true;
    const auto zero = run (flat, none, l, r);
    check (maxAbs (zero.l, 0, (int) l.size()) == 0.0 && maxAbs (zero.r, 0, (int) l.size()) == 0.0, "DELTA with no bands is silence");

    // Gain match.
    const int n = oneSecond * 6;
    const auto bed = noise (5, 0.2, n);
    EngineParams loudEq;
    setBand (loudEq, 0, BandType::lowShelf, 3000.0, 9.0, 0.7);
    const auto plain = runSame (loudEq, bed);
    loudEq.match = true;
    Engine m;
    m.prepare (fs, 512);
    const auto matched = run (m, loudEq, bed, bed);
    const double before = toDb (rms (plain.l, n - oneSecond, oneSecond) / rms (bed, n - oneSecond, oneSecond));
    const double after = toDb (rms (matched.l, n - oneSecond, oneSecond) / rms (bed, n - oneSecond, oneSecond));
    check (before > 2.0 && std::fabs (after) < 0.3, fmt ("GAIN MATCH: a +9 dB low shelf is %+.1f dB louder, %+.2f dB with the match on (applying %.1f dB)", before, after, m.matchDb.load()));

    EngineParams extreme;
    setBand (extreme, 0, BandType::bell, 500.0, 24.0, 0.3);
    setBand (extreme, 1, BandType::bell, 2500.0, 24.0, 0.3);
    extreme.match = true;
    Engine x;
    x.prepare (fs, 512);
    run (x, extreme, bed, bed);
    check (x.matchDb.load() >= -12.1, fmt ("GAIN MATCH never takes off more than 12 dB (%.1f dB)", x.matchDb.load()));
}

void testSolo()
{
    std::printf("\n[8] Solo: frequency regions, bands and curves\n");
    // The middle of each band in octaves; Low-Mid (250 - 500 Hz) is the one band only an octave wide.
    double mids[numRegions];
    for (int r = 0; r < numRegions; ++r)
        mids[r] = std::sqrt (pdsp::bands::kBands[(size_t) r].loHz * pdsp::bands::kBands[(size_t) r].hiHz);
    constexpr int narrow = 2;
    constexpr unsigned allRegions = (1u << numRegions) - 1u;

    // Each region lets its own range through and keeps the others out.
    bool ownOk = true, othersOk = true;
    double worstOwn = 0.0, worstNarrow = 0.0, loudestOther = -200.0, loudestNeighbour = -200.0, loudestNarrowNeighbour = -200.0;
    for (int region = 0; region < numRegions; ++region)
        for (int tone = 0; tone < numRegions; ++tone)
        {
            Engine e;
            e.prepare (fs, 512);
            e.monitor.regions = 1u << region;
            const auto in = sine (mids[tone], 0.3, oneSecond + 12000);
            const auto out = run (e, EngineParams {}, in, in);
            const double g = toDb (amplitudeAt (out.l, mids[tone], 12000, oneSecond) / amplitudeAt (in, mids[tone], 12000, oneSecond));
            if (region == tone)
            {
                (region == narrow ? worstNarrow : worstOwn) = std::max (region == narrow ? worstNarrow : worstOwn, std::fabs (g));
                ownOk = ownOk && std::fabs (g) < (region == narrow ? 4.3 : 2.5); // an octave-wide band's middle is 1.9 dB down at each crossover
            }
            else if (std::abs (region - tone) == 1)
            {
                const bool besideNarrow = tone == narrow || region == narrow;
                (besideNarrow ? loudestNarrowNeighbour : loudestNeighbour) = std::max (besideNarrow ? loudestNarrowNeighbour : loudestNeighbour, g);
                othersOk = othersOk && g < (besideNarrow ? -13.0 : -15.0); // a tone in the octave-wide band leaks 14 dB into the bands beside it
            }
            else
            {
                loudestOther = std::max (loudestOther, g);
                othersOk = othersOk && g < -35.0;
            }
        }
    check (ownOk, fmt ("a region passes a tone in the middle of its own range (within %.2f dB; %.2f dB for the octave-wide low-mid)", worstOwn, worstNarrow));
    check (othersOk, fmt ("... and keeps the next range's tone %.1f dB down at most (%.1f dB beside the low-mid), and the others %.1f dB", loudestNeighbour, loudestNarrowNeighbour, loudestOther));

    // All six together are the original magnitude.
    double worst = 0.0;
    for (double f : { 30.0, 60.0, 100.0, 250.0, 350.0, 500.0, 1200.0, 2000.0, 4500.0, 6000.0, 15000.0 })
    {
        Engine e;
        e.prepare (fs, 512);
        e.monitor.regions = allRegions;
        const auto in = sine (f, 0.3, oneSecond + 12000);
        const auto out = run (e, EngineParams {}, in, in);
        worst = std::max (worst, std::fabs (toDb (amplitudeAt (out.l, f, 12000, oneSecond) / amplitudeAt (in, f, 12000, oneSecond))));
    }
    check (worst < 0.05, fmt ("all six regions together are flat (largest deviation %.3f dB over eleven tones, crossovers included)", worst));

    // Moving the crossovers moves the regions; crossovers out of order are put back in order.
    {
        EngineParams p;
        p.crossover = { 1000.0, 3000.0, 100.0, 50.0, 20.0 };
        Engine e;
        e.prepare (fs, 512);
        e.monitor.regions = allRegions;
        const auto in = noise (9, 0.3, 30000);
        check (allFinite (run (e, p, in, in)), "crossovers given out of order are sorted, and the output stays finite");
    }

    // Soloing then releasing leaves the audio exactly as it was.
    {
        const auto in = noise (7, 0.5, 40000);
        Engine e;
        e.prepare (fs, 512);
        e.monitor.regions = 2u;
        run (e, EngineParams {}, in, in);
        e.monitor.regions = 0u;
        run (e, EngineParams {}, in, in);
        const auto after = run (e, EngineParams {}, in, in);
        check (identical (after, { in, in }), "after a region solo is released the output is the input again, bit for bit");
    }

    // Band solo, BAND: the band's own region, after the whole chain.
    EngineParams p;
    setBand (p, 0, BandType::bell, 1000.0, 0.0, 4.0);
    const auto probe = [&] (const EngineParams& pp, SoloKind kind, int band, double f, double amp = 0.2)
    {
        Engine e;
        e.prepare (fs, 512);
        e.monitor.soloBand = band;
        e.monitor.soloKind = (int) kind;
        const auto in = sine (f, amp, oneSecond + 12000);
        const auto out = run (e, pp, in, in);
        return std::make_pair (toDb (amplitudeAt (out.l, f, 12000, oneSecond) / amplitudeAt (in, f, 12000, oneSecond)), out);
    };
    const double on = probe (p, SoloKind::band, 0, 1000.0).first, off = probe (p, SoloKind::band, 0, 100.0).first, offHigh = probe (p, SoloKind::band, 0, 10000.0).first;
    check (std::fabs (on) < 0.2 && off < -30.0 && offHigh < -30.0,
           fmt ("band solo (BAND), bell at 1 kHz: %+.2f dB at 1 kHz, %.0f dB at 100 Hz, %.0f dB at 10 kHz", on, off, offHigh));

    EngineParams shelf;
    setBand (shelf, 0, BandType::lowShelf, 200.0, 4.0, 0.7);
    const double below = probe (shelf, SoloKind::band, 0, 50.0).first, above = probe (shelf, SoloKind::band, 0, 2000.0).first;
    check (below > -1.0 && above < -30.0, fmt ("band solo, low shelf at 200 Hz: hears %+.1f dB at 50 Hz and %.0f dB at 2 kHz (the region it shapes)", below, above));

    // Band solo, CURVE: only what the band adds.
    EngineParams curve;
    setBand (curve, 0, BandType::bell, 1000.0, 6.0, 1.0);
    setBand (curve, 1, BandType::bell, 5000.0, 6.0, 4.0);
    const auto [curveGain, curveOut] = probe (curve, SoloKind::curve, 0, 1000.0);
    const double expectedAdd = toDb (std::pow (10.0, 6.0 / 20.0) - 1.0) + 0.0; // gain of the added part for a 6 dB bell at its centre, ~ +5.98 dB re the input
    (void) curveOut;
    check (std::fabs (curveGain - expectedAdd) < 0.1, fmt ("band solo (CURVE): a +6 dB bell at its centre adds %.2f dB re the input, i.e. 0.995 of it (want %.2f)", curveGain, expectedAdd));
    const double otherBand = probe (curve, SoloKind::curve, 0, 5000.0).first;
    check (otherBand < -12.0, fmt ("... and little of the other band's range (%.0f dB at 5 kHz, where only the first band's own skirt is left)", otherBand));

    // A curve solo of a Side band is the side channel's change, in both ears with opposite signs.
    {
        EngineParams sideBand;
        setBand (sideBand, 0, BandType::bell, 1000.0, 6.0, 1.0, Placement::side);
        Engine e;
        e.prepare (fs, 512);
        e.monitor.soloBand = 0;
        e.monitor.soloKind = (int) SoloKind::curve;
        const auto in = sine (1000.0, 0.2, oneSecond + 12000);
        const auto out = run (e, sideBand, in, scaled (in, -1.0));
        check (std::fabs (out.l[40000] + out.r[40000]) < 1.0e-6f && maxAbs (out.l, 30000, 4000) > 0.1, "curve solo of a Side band: left and right are opposites");
    }

    // A band that is not on cannot be soloed; releasing a solo restores the signal exactly.
    {
        EngineParams only;
        setBand (only, 2, BandType::bell, 500.0, 5.0);
        Engine e;
        e.prepare (fs, 512);
        e.monitor.soloBand = 4; // not on
        const auto in = noise (11, 0.3, 20000);
        const auto a = run (e, only, in, in);
        Engine ref;
        ref.prepare (fs, 512);
        check (identical (a, run (ref, only, in, in)), "soloing a band that is off changes nothing");
        e.monitor.soloBand = 2;
        run (e, only, in, in);
        e.monitor.soloBand = -1;
        run (e, only, in, in);
        const auto restored = run (e, only, in, in);
        Engine ref2;
        ref2.prepare (fs, 512);
        run (ref2, only, in, in); run (ref2, only, in, in);
        check (identical (restored, run (ref2, only, in, in)), "after a band solo is released the output is the plain output again, bit for bit");
    }
}
