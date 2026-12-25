// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// What the display works out from a spectrum: resonances, masking, and the match to a reference.

#include "Support.h"

void testResonances()
{
    std::printf ("\n[12] Resonance finder: narrow peaks that stand out, not broad tilts or silence\n");
    const double binHz = 48000.0 / 8192.0;
    const auto spectrum = [&] (double f0, double peakDb, double q)
    {
        std::vector<float> db (4096);
        for (size_t i = 0; i < db.size(); ++i)
        {
            const double f = std::max (1.0, (double) i * binHz);
            const double x = q * (f / f0 - f0 / f);
            db[i] = (float) (-40.0 - 3.0 * std::log2 (f / 1000.0) + peakDb / (1.0 + x * x)); // a pink-ish tilt plus the peak
        }
        return db;
    };
    const auto run = [&] (const std::vector<float>& db)
    {
        ResonanceFinder r;
        r.reset();
        for (int i = 0; i < 90; ++i)
            r.update (db.data(), (int) db.size(), binHz, 1.0f / 30.0f);
        return r.find();
    };
    const auto ring = run (spectrum (1000.0, 10.0, 8.0));
    check (! ring.empty() && std::fabs (std::log2 (ring[0].freqHz / 1000.0)) < 1.0 / 24.0 && ring[0].prominenceDb > 7.0f && ring[0].q > 4.0 && ring[0].q < 16.0,
           fmt ("a +10 dB, Q 8 peak at 1 kHz: found at %.0f Hz, %.1f dB above its neighbourhood, Q %.1f",
                ring.empty() ? 0.0 : ring[0].freqHz, ring.empty() ? 0.0 : ring[0].prominenceDb, ring.empty() ? 0.0 : ring[0].q));
    check (run (spectrum (1000.0, 6.0, 0.7)).empty(), "a broad +6 dB bump (Q 0.7) is tone, not a resonance");
    check (run (spectrum (1000.0, 0.0, 1.0)).empty(), "a smooth spectrum has none");
    std::vector<float> silent (4096, -140.0f);
    check (run (silent).empty(), "silence (a stopped transport) reports none");
}

void testMasking()
{
    std::printf ("\n[13] Masking: where this track and the sidechain fight for the same frequencies\n");
    const double binHz = 48000.0 / 8192.0;
    // Levels per bin: a floor, plus +20 dB inside [lo, hi].
    const auto shape = [&] (double lo, double hi, float floorDb, float boostDb)
    {
        std::vector<float> db (4096);
        for (size_t i = 0; i < db.size(); ++i)
        {
            const double f = (double) i * binHz;
            db[i] = floorDb + (f >= lo && f <= hi ? boostDb : 0.0f);
        }
        return db;
    };
    const auto run = [&] (const std::vector<float>& own, const std::vector<float>& other)
    {
        MaskingMeter m;
        for (int i = 0; i < 90; ++i)
            m.update (own.data(), other.data(), (int) own.size(), binHz, 1.0f / 30.0f);
        return m.clashes();
    };
    // This track: loud 200 - 500 Hz and 3 - 6 kHz. The other: loud 200 - 500 Hz only, 2 dB louder there.
    auto own = shape (200.0, 500.0, -70.0f, 30.0f);
    const auto top = shape (3000.0, 6000.0, 0.0f, 30.0f);
    for (size_t i = 0; i < own.size(); ++i)
        own[i] = std::max (own[i], top[i] - 70.0f);
    const auto other = shape (200.0, 500.0, -70.0f, 32.0f);
    const auto c = run (own, other);
    check (c.size() == 1 && c[0].loHz > 150.0 && c[0].hiHz < 700.0,
           fmt ("one clash zone, in the shared low mids: %.0f - %.0f Hz (%d zones)", c.empty() ? 0.0 : c[0].loHz, c.empty() ? 0.0 : c[0].hiHz, (int) c.size()));
    if (! c.empty())
        check (std::fabs (c[0].cutDb + 4.0f) < 0.5f, fmt ("the cut puts the other track 6 dB clear: %.1f dB (2 dB louder already, so -4)", c[0].cutDb));
    check (run (own, shape (8000.0, 12000.0, -70.0f, 30.0f)).empty(), "tracks loud in different ranges do not clash");
    std::vector<float> silent (4096, -140.0f);
    check (run (own, silent).empty(), "a silent sidechain reports nothing");

    // The meter says why there is nothing to show, so the display does not have to stay blank.
    const auto feed = [&] (MaskingMeter& m, const std::vector<float>& a, const std::vector<float>& b, int ticks)
    {
        for (int i = 0; i < ticks; ++i)
            m.update (a.data(), b.data(), (int) a.size(), binHz, 1.0f / 30.0f);
    };
    using S = MaskingMeter::Status;
    {
        MaskingMeter m;
        check (m.status() == S::silent && ! m.hearsOwn() && ! m.hearsOther(), "before any audio: silent on both sides");
        feed (m, own, silent, 5);
        check (m.status() == S::otherSilent && m.hearsOwn() && ! m.hearsOther(), "this track playing and no sidechain signal: the sidechain is silent");
        feed (m, silent, own, 1);
        check (m.status() == S::silent, "nothing coming in: silent");
        MaskingMeter w;
        feed (w, own, other, 30);
        check (w.status() == S::measuring && w.hearsOther(), "under 2 s of both: still measuring, and the sidechain is heard at once");
        feed (w, own, other, 60);
        check (w.status() == S::found, "after 2 s of a clash: found");
    }
    {
        MaskingMeter m;
        feed (m, own, shape (8000.0, 12000.0, -70.0f, 30.0f), 90);
        check (m.status() == S::clear && m.overlap().bands == 0, "loud in different ranges: clear, and no shared range");
        MaskingMeter q;
        feed (q, own, shape (200.0, 500.0, -70.0f, 14.0f), 90); // 16 dB quieter than this track in the same range
        const auto o = q.overlap();
        check (q.status() == S::clear && o.bands > 0 && o.gapDb > MaskingMeter::kCloseDb,
               fmt ("a shared range with the sidechain %.0f dB quieter: clear, and the gap is reported (%d bands)", o.gapDb, o.bands));
    }
}

void testReferenceMatch()
{
    std::printf ("\n[14] Reference: the long-term shape of a track, and the bands that make one follow another\n");
    const double fs = 48000.0, binHz = fs / 8192.0;
    // A spectrum in dB per bin: a slope of `slopeDbPerOct` around 1 kHz plus an offset, and whatever `extra` adds at that frequency.
    const auto spectrum = [&] (float slopeDbPerOct, float offsetDb, const std::function<float (double)>& extra = {})
    {
        std::vector<float> db (4096);
        for (size_t i = 1; i < db.size(); ++i)
        {
            const double f = (double) i * binHz;
            db[i] = offsetDb + slopeDbPerOct * (float) std::log2 (f / 1000.0) + (extra ? extra (f) : 0.0f);
        }
        db[0] = db[1];
        return db;
    };
    const auto profileOf = [&] (const std::vector<float>& db, float seconds)
    {
        SpectrumProfile p;
        for (int i = 0; i < (int) (seconds * 30.0f); ++i)
            p.update (db.data(), (int) db.size(), binHz, 1.0f / 30.0f);
        return p;
    };
    const auto shapeOf = [&] (const SpectrumProfile& p, ShapeMask& valid)
    {
        Shape s {};
        check (p.shape (fs * 0.45, s, valid), "a profile with enough audio gives a shape");
        return s;
    };

    // The shape has the level taken out and keeps the slope.
    ShapeMask valid {}, valid2 {};
    const auto quiet = shapeOf (profileOf (spectrum (-3.0f, -60.0f), 5.0f), valid);
    const auto loud = shapeOf (profileOf (spectrum (-3.0f, -40.0f), 5.0f), valid2);
    float worst = 0.0f;
    for (size_t i = 0; i < quiet.size(); ++i)
        if (valid[i] && valid2[i])
            worst = std::max (worst, std::fabs (quiet[i] - loud[i]));
    check (worst < 0.01f, fmt ("the same shape at two levels agrees to %.4f dB", worst));
    double anchor = 0.0;
    int na = 0;
    for (int i = 0; i < ProfileGrid::kBands; ++i)
        if (ProfileGrid::inAnchor (i))
        {
            anchor += quiet[(size_t) i];
            ++na;
        }
    check (std::fabs (anchor / na) < 0.01, fmt ("the mean over 200 Hz - 5 kHz is 0 dB: %.4f", anchor / na));
    const double slope = quiet[(size_t) ProfileGrid::kBands - 10] - quiet[(size_t) ProfileGrid::kBands - 22]; // two octaves apart
    check (std::fabs (slope + 6.0) < 0.7, fmt ("a -3 dB/octave tilt reads -6 dB over two octaves: %.2f dB", slope));
    check (! valid[(size_t) ProfileGrid::kBands - 1] || ProfileGrid::centreHz (ProfileGrid::kBands - 1) <= fs * 0.45, "bands the sample rate cannot carry are not valid");

    // Silence is not averaged, and a short listen is not a profile.
    SpectrumProfile p;
    const std::vector<float> silent (4096, -140.0f);
    for (int i = 0; i < 300; ++i)
        p.update (silent.data(), (int) silent.size(), binHz, 1.0f / 30.0f);
    check (! p.hasData() && p.seconds() < 1.0e-9, "silence adds nothing");
    Shape sh {};
    ShapeMask vm {};
    p = profileOf (spectrum (0.0f, -50.0f), 2.0f);
    check (! p.hasData() && ! p.shape (fs * 0.45, sh, vm), "two seconds is not enough");

    // The reference as text, and a curve from another plugin on another grid.
    Shape round {};
    check (shapeFromText (shapeToText (quiet), round), "the reference survives the session text");
    float roundWorst = 0.0f;
    for (size_t i = 0; i < round.size(); ++i)
        roundWorst = std::max (roundWorst, std::fabs (round[i] - quiet[i]));
    check (roundWorst <= 0.05f, fmt ("... to the one decimal it keeps: %.3f dB", roundWorst));
    check (! shapeFromText ("1,2,3", round) && ! shapeFromText ("", round), "text with the wrong number of points is refused");
    pdsp::LinkCurve curve;
    curve.f0Hz = 25.0;
    curve.perOctave = 3.0;
    curve.name = "Modern Pop";
    for (int i = 0; i < 30; ++i)
        curve.db.push_back (4.0 - 0.5 * i + (i == 15 ? 3.0 : 0.0));
    std::vector<pdsp::LinkBand> bands;
    pdsp::LinkBand b;
    b.kind = pdsp::LinkBand::Kind::bell;
    b.freq = 300.0;
    b.gainDb = -2.0;
    bands.push_back (b);
    const auto text = pdsp::link::encode (bands, &curve);
    std::vector<pdsp::LinkBand> back;
    pdsp::LinkCurve backCurve;
    check (pdsp::link::decode (text, back, &backCurve) && back.size() == 1 && backCurve.valid() && backCurve.name == "Modern Pop"
               && backCurve.db.size() == curve.db.size() && std::fabs (backCurve.f0Hz - 25.0) < 1.0e-9 && std::fabs (backCurve.perOctave - 3.0) < 1.0e-9,
           "a curve line travels with the bands, name and grid included");
    check (pdsp::link::decode (text, back) && back.size() == 1, "a reader that does not know curves reads the bands and skips the line");
    check (pdsp::link::decode (pdsp::link::kHeader + std::string ("\ncurve f0=20 oct=6 db=1,2,x"), back, &backCurve) && ! backCurve.valid(), "a curve with a bad number is dropped");
    // amount (0..1, written only below 1) and the width line (per band of pdsp::bands; clamped to 0..200; read by a width reader, skipped by the rest).
    {
        std::vector<pdsp::LinkBand> one (1);
        one[0].kind = pdsp::LinkBand::Kind::bell;
        one[0].freq = 270.0;
        one[0].gainDb = -2.0;
        check (pdsp::link::encode (one).find ("amount") == std::string::npos, "a band with the default amount writes no amount key");
        one[0].amount = 0.5;
        const auto halfText = pdsp::link::encode (one);
        std::vector<pdsp::LinkBand> halfBack;
        check (halfText.find ("amount=0.50") != std::string::npos && pdsp::link::decode (halfText, halfBack) && halfBack.size() == 1 && std::fabs (halfBack[0].amount - 0.5) < 1.0e-9,
               "amount=0.5 is written on the band and reads back as 0.5");
        std::vector<pdsp::LinkBand> clamped;
        check (pdsp::link::decode (pdsp::link::kHeader + std::string ("\nbell freq=270 gain=-2 amount=7"), clamped) && clamped.size() == 1 && clamped[0].amount == 1.0
                   && pdsp::link::decode (pdsp::link::kHeader + std::string ("\nbell freq=270 gain=-2 amount=-3"), clamped) && clamped.size() == 1 && clamped[0].amount == 0.0,
               "an amount outside 0..1 is clamped into it");
        check (pdsp::link::decode (pdsp::link::kHeader + std::string ("\nbell freq=270 gain=-2 amount=abc"), clamped) && clamped.empty(), "a non-numeric amount drops its band, like any other bad number");
        check (pdsp::link::decode (pdsp::link::kHeader + std::string ("\nbell freq=270 gain=-2 q=0.70 place=mid"), clamped) && clamped.size() == 1 && clamped[0].amount == 1.0,
               "an old-style band line with no amount reads at amount 1");
        pdsp::LinkLimiter lim;
        lim.hasCeiling = true;
        lim.ceilingDb = -1.0;
        lim.hasGainChange = true;
        lim.gainChangeDb = -4.0;
        lim.amount = 0.5;
        const auto limText = pdsp::link::encode ({}, nullptr, &lim);
        pdsp::LinkLimiter limBack;
        check (limText.find ("amount=0.50") != std::string::npos && pdsp::link::decodeLimiter (limText, limBack) && std::fabs (limBack.amount - 0.5) < 1.0e-9
                   && limBack.hasCeiling && limBack.ceilingDb == -1.0 && std::fabs (limBack.gainChangeDb + 4.0) < 1.0e-9,
               "the limiter's amount reads back beside its ceiling and gain change");

        pdsp::LinkWidth width;
        width.percent[1] = 50.0;
        width.percent[2] = 90.0;
        width.percent[3] = 100.0;
        const auto wideText = pdsp::link::encode (one, nullptr, nullptr, &width);
        pdsp::LinkWidth wideBack;
        check (wideText.find ("\nwidth bass=50 lowmid=90 mid=100") != std::string::npos && pdsp::link::decodeWidth (wideText, wideBack) && wideBack.valid()
                   && wideBack.percent[1] == 50.0 && wideBack.percent[2] == 90.0 && wideBack.percent[3] == 100.0 && ! wideBack.percent[0].has_value() && ! wideBack.percent[5].has_value(),
               "a width line reads back key by key, the bands it does not name absent");
        check (pdsp::link::decode (wideText, clamped) && clamped.size() == 1, "a band reader skips the width line and keeps the band");
        check (pdsp::link::decodeWidth (pdsp::link::kHeader + std::string ("\nwidth sub=-5 high=900 bass=1e9 mid=nan uppermid=10 lowmid=abc"), wideBack)
                   && *wideBack.percent[0] == 0.0 && *wideBack.percent[5] == 200.0 && *wideBack.percent[1] == 200.0 && ! wideBack.percent[3].has_value() && *wideBack.percent[4] == 10.0
                   && ! wideBack.percent[2].has_value(),
               "a width value is clamped into 0..200, a value that is not a number is left out");
        check (! pdsp::link::decodeWidth (pdsp::link::kHeader + std::string ("\nbell freq=270 gain=-2"), wideBack) && ! pdsp::link::decodeWidth ("not bands", wideBack),
               "a band list with no width line, and text that is not a band list, read no width");
        check (pdsp::link::encode (one, nullptr, nullptr, nullptr).find ("width") == std::string::npos, "an encode with no width writes no width line (the old form)");
    }
    Shape fromCurve {};
    check (shapeFromCurve (curve, fromCurve), "a curve becomes a shape");
    double ca = 0.0;
    for (int i = 0; i < ProfileGrid::kBands; ++i)
        if (ProfileGrid::inAnchor (i))
            ca += fromCurve[(size_t) i];
    check (std::fabs (ca / na) < 1.0e-4, "... levelled at the anchor");

    // Matching. The reference differs from the track by a bell at 3 kHz and a low shelf; the match finds both.
    const auto live = shapeOf (profileOf (spectrum (-3.0f, -50.0f), 5.0f), valid);
    const auto withBands = [&] (const std::vector<match::Band>& made)
    {
        std::vector<float> db;
        Shape ref = live;
        for (int i = 0; i < ProfileGrid::kBands; ++i)
            for (const auto& m : made)
            {
                BandParams bp;
                bp.type = m.type;
                bp.freq = m.freqHz;
                bp.q = m.q;
                bp.gainDb = m.gainDb;
                ref[(size_t) i] += (float) bandResponseDb (bp, 0.0, fs, ProfileGrid::centreHz (i));
            }
        return ref;
    };
    const auto bellRef = withBands ({ { BandType::bell, 3000.0, 6.0, 1.4 } });
    const auto found = match::matchBands (live, bellRef, valid, fs);
    check (! found.empty() && found[0].type == BandType::bell && std::fabs (std::log2 (found[0].freqHz / 3000.0)) < 0.35 && found[0].gainDb > 4.0 && found[0].gainDb < 7.5,
           fmt ("a +6 dB bell at 3 kHz is found: %s at %.0f Hz, %+.1f dB, Q %.2f", found.empty() ? "nothing" : found[0].type == BandType::bell ? "bell" : "other",
                found.empty() ? 0.0 : found[0].freqHz, found.empty() ? 0.0 : found[0].gainDb, found.empty() ? 0.0 : found[0].q));
    const float before = match::remainingDb (live, bellRef, valid, fs, {}), after = match::remainingDb (live, bellRef, valid, fs, found);
    check (before > 1.5f && after < 0.5f * before, fmt ("it takes the difference from %.2f dB to %.2f dB (RMS over 30 Hz - 18 kHz)", before, after));

    const auto shelfRef = withBands ({ { BandType::lowShelf, 120.0, -5.0, 0.7071 }, { BandType::bell, 800.0, -3.0, 1.0 } });
    const auto two = match::matchBands (live, shelfRef, valid, fs);
    bool shelf = false, dip = false;
    for (const auto& m : two)
    {
        shelf |= m.type == BandType::lowShelf && m.gainDb < -3.0 && m.gainDb > -7.0;
        dip |= m.type == BandType::bell && m.gainDb < -1.5 && std::fabs (std::log2 (m.freqHz / 800.0)) < 0.4;
    }
    const float afterTwo = match::remainingDb (live, shelfRef, valid, fs, two);
    check (shelf && dip, fmt ("a low shelf of -5 dB and a -3 dB dip at 800 Hz are both found (%d bands)", (int) two.size()));
    check (afterTwo < 0.8f, fmt ("... leaving %.2f dB", afterTwo));
    check (std::is_sorted (two.begin(), two.end(), [] (const match::Band& x, const match::Band& y) { return x.freqHz < y.freqHz; }), "bands come back in frequency order");

    // Nothing to match, nothing past the limits.
    check (match::matchBands (live, live, valid, fs).empty(), "the same shape needs no bands");
    Shape wild = live;
    for (int i = 0; i < ProfileGrid::kBands; ++i)
        wild[(size_t) i] += (i % 2 ? 9.0f : -9.0f) * (i % 7 == 0 ? 2.0f : 1.0f);
    const auto many = match::matchBands (live, wild, valid, fs, 4);
    bool inLimits = (int) many.size() <= 4;
    for (const auto& m : many)
        inLimits &= std::fabs (m.gainDb) <= match::kMaxDb + 0.05 && m.freqHz >= match::kLoHz && m.freqHz <= match::kHiHz && m.q >= match::kMinQ && m.q <= match::kMaxQ;
    check (inLimits, fmt ("a ragged reference gives at most the bands asked for (%d), each inside the limits", (int) many.size()));
    ShapeMask none {};
    check (match::matchBands (live, bellRef, none, fs).empty(), "no valid band, no match");
}
