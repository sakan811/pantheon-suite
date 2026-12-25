// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks the audio path: bit-exact pass-through, Solo and Mute, the streaming preview and the band hand-off.
#include "support.h"

void passThrough (Smoke& smoke)
{
    ThemisProcessor& proc = smoke.proc;
    const double fs = smoke.fs;

    std::printf ("[1] audio passes through untouched, zero latency, curve builds up\n");
    CHECK (proc.getLatencySamples() == 0, "latency=%d", proc.getLatencySamples());
    CHECK (proc.getName() == juce::String (gui::kProjectWord) + " " + gui::kPluginWord, "name %s", proc.getName().toRawUTF8());
    {
        const size_t n = 512;
        const auto l = pinkNoise (n, 1, 0.5f), r = pinkNoise (n, 2, 0.5f);
        juce::AudioBuffer<float> buf (2, static_cast<int> (n));
        juce::MidiBuffer midi;
        buf.copyFrom (0, 0, l.data(), static_cast<int> (n));
        buf.copyFrom (1, 0, r.data(), static_cast<int> (n));
        proc.processBlock (buf, midi);
        bool identical = true;
        for (size_t i = 0; i < n; ++i)
            identical = identical && buf.getSample (0, static_cast<int> (i)) == l[i] && buf.getSample (1, static_cast<int> (i)) == r[i];
        CHECK (identical, "processBlock must not alter the audio");
    }
    {
        themis::BandArray m {};
        runAudio (proc, 14.0, fs, 512, 0.5f, 1);
        settle();
        CHECK (proc.readSpectrum (m), "analyser should have data after 14 s");
        const auto one = static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (1000)));
        const auto eight = static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (8000)));
        std::printf ("    pink noise: %.2f dB @1k, %.2f dB @8k (relative to anchor mean)\n", m[one], m[eight]);
        CHECK (std::abs (m[one]) < 1.5f && std::abs (m[eight]) < 1.5f);
        float crest = 0.0f;
        CHECK (proc.readLowCrest (crest), "low-end crest meter should have data after 14 s");
        std::printf ("    low-end crest of pink noise: %.2f dB\n", crest);
        CHECK (crest > 6.0f && crest < 16.0f, "noise crest factor should be a plausible 8-14 dB");
        themis::bandcrest::Crests bands {};
        CHECK (proc.readBandCrest (bands), "per-band crest should have data after 14 s");
        for (size_t b = 0; b < bands.size(); ++b)
            CHECK (bands[b] > 0.0 && bands[b] < 20.0, "every band of pink noise should have a crest factor");
        std::printf ("    per-band crest of pink noise: %.1f %.1f %.1f %.1f %.1f %.1f dB\n", bands[0], bands[1], bands[2], bands[3], bands[4], bands[5]);
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
        CHECK (!proc.readSpectrum (m), "reset should clear the curve");
        CHECK (!proc.readLowCrest (crest), "reset should clear the low-end crest");
        CHECK (!proc.readBandCrest (bands), "reset should clear the per-band crest");
    }
}

void audition (Smoke& smoke)
{
    ThemisProcessor& proc = smoke.proc;
    const double fs = smoke.fs;

    std::printf ("[1a] audition: Solo / Mute change the output only while engaged; the measurements keep seeing the input\n");
    {
        const size_t n = 4800;
        const auto tone = [&] (double hz) {
            std::vector<float> v (n);
            for (size_t i = 0; i < n; ++i)
                v[i] = static_cast<float> (0.25 * std::sin (2.0 * juce::MathConstants<double>::pi * hz * static_cast<double> (i) / fs));
            return v;
        };
        const auto l = tone (300.0); // a mono signal: soloing the side leaves nothing
        juce::MidiBuffer midi;
        const auto run = [&] (int blocks) {
            juce::AudioBuffer<float> buf (2, static_cast<int> (n));
            for (int b = 0; b < blocks; ++b)
            {
                buf.copyFrom (0, 0, l.data(), static_cast<int> (n));
                buf.copyFrom (1, 0, l.data(), static_cast<int> (n));
                proc.processBlock (buf, midi);
            }
            return buf;
        };
        const auto peak = [&] (const juce::AudioBuffer<float>& b) { return b.getMagnitude (0, 0, static_cast<int> (n)); };

        proc.resetAnalyzer();
        run (1); // applies the reset
        themis::Switches side;
        side.solo = themis::Switches::bit (themis::Source::side);
        proc.setAudition (side);
        CHECK (proc.auditionSwitches() == side);
        const auto soloed = run (3);
        CHECK (peak (soloed) < 1.0e-6f, "soloing the side of a mono signal should be silent, peak %.6f", static_cast<double> (peak (soloed)));
        CHECK (proc.getLatencySamples() == 0);

        proc.setNonRealtime (true); // a render is never altered
        const auto rendered = run (3);
        CHECK (peak (rendered) > 0.24f, "an offline render must ignore the audition, peak %.4f", static_cast<double> (peak (rendered)));
        proc.setNonRealtime (false);

        proc.setAudition ({});
        const auto released = run (3);
        bool identical = true;
        for (size_t i = 0; i < n; ++i)
            identical = identical && released.getSample (0, static_cast<int> (i)) == l[i] && released.getSample (1, static_cast<int> (i)) == l[i];
        CHECK (identical, "releasing every button must restore the input bit for bit");
        proc.resetAnalyzer();
        run (1);
    }
}

void previewAndHandOff (Smoke& smoke)
{
    ThemisProcessor& proc = smoke.proc;
    const double fs = smoke.fs;

    std::printf ("[1a'] streaming preview and the band hand-off: a loud master is turned down only while the preview is on\n");
    {
        const int n = 4800;
        std::vector<float> loud (static_cast<size_t> (n));
        for (int i = 0; i < n; ++i)
            loud[static_cast<size_t> (i)] = static_cast<float> (0.9 * std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / fs));
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> buf (2, n);
        const auto run = [&] (int blocks) {
            for (int b = 0; b < blocks; ++b)
            {
                buf.copyFrom (0, 0, loud.data(), n);
                buf.copyFrom (1, 0, loud.data(), n);
                proc.processBlock (buf, midi);
            }
            return buf.getMagnitude (0, 0, n);
        };
        proc.resetAnalyzer();
        run (60); // 6 s: past the loudness monitor's minimum
        proc.setStreamingPreview (true);
        const float expected = juce::Decibels::decibelsToGain (proc.previewGainDb()) * 0.9f;
        const float previewed = run (3);
        CHECK (proc.previewGainDb() < -5.0f && std::abs (previewed - expected) < 0.01f,
               "the preview turns a -1 dBFS sine down to the target: gain %.1f dB, peak %.3f (expected %.3f)",
               static_cast<double> (proc.previewGainDb()), static_cast<double> (previewed), static_cast<double> (expected));
        proc.setNonRealtime (true);
        CHECK (run (1) > 0.89f, "an offline render ignores the preview");
        proc.setNonRealtime (false);
        proc.setStreamingPreview (false);
        run (1);
        bool identical = true;
        run (1);
        for (int i = 0; i < n; ++i)
            identical = identical && buf.getSample (0, i) == loud[static_cast<size_t> (i)];
        CHECK (identical, "switching the preview off restores the input bit for bit");
        proc.resetAnalyzer();
        run (1);

        themis::EqMove cut;
        cut.kind = themis::EqMove::Kind::lowCut;
        cut.place = themis::EqMove::Place::side;
        cut.freqHz = 150.0f;
        std::vector<pdsp::LinkBand> back;
        pdsp::LinkCurve curve0;
        pdsp::LinkLimiter got0;
        CHECK (pdsp::link::decode (gui::linkText ({ cut }).toStdString(), back) && back.size() == 1 && back[0].kind == pdsp::LinkBand::Kind::lowCut
                   && back[0].place == pdsp::LinkBand::Place::side && std::abs (back[0].freq - 150.0) < 0.5,
               "a copied side low cut reads back as one");
        // A narrow ring's cut (the bell the plan hands over for a ring) reads back as one narrow bell at the ring.
        themis::EqMove ring;
        ring.kind = themis::EqMove::Kind::bell;
        ring.freqHz = 3226.0f;
        ring.gainDb = -4.0f;
        ring.q = static_cast<float> (themis::resonance::kCutQ);
        CHECK (pdsp::link::decode (gui::linkText ({ ring }).toStdString(), back) && back.size() == 1 && back[0].kind == pdsp::LinkBand::Kind::bell
                   && back[0].place == pdsp::LinkBand::Place::stereo && std::abs (back[0].freq - 3226.0) < 0.5 && std::abs (back[0].gainDb + 4.0) < 0.05
                   && std::abs (back[0].q - themis::resonance::kCutQ) < 0.05,
               "a copied narrow ring cut reads back as one bell");
        // A key from a newer writer is ignored whatever its value, so the band still arrives (the format's promise).
        CHECK (pdsp::link::decode ("pantheon-bands 1\nbell freq=270 gain=-2.0 q=0.70 place=mid shape=tilt\nbell freq=500 gain=1 q=1", back)
                   && back.size() == 2 && std::abs (back[0].freq - 270.0) < 0.5 && back[0].place == pdsp::LinkBand::Place::mid,
               "an unknown key with a non-numeric value does not drop the band");
        CHECK (pdsp::link::decode ("pantheon-bands 1\nbell freq=abc gain=1 q=1", back) && back.empty(),
               "a known key with a bad number still drops the band");
        // Text around the data: a byte order mark, leading spaces and a trailing tab do not reject the paste.
        CHECK (pdsp::link::decode ("\xEF\xBB\xBF  pantheon-bands 1\t\r\n  bell freq=270 gain=-2.0 q=0.70 place=mid\t\n\t\n", back) && back.size() == 1 && std::abs (back[0].freq - 270.0) < 0.5,
               "a leading BOM and space, a trailing tab and a blank line are ignored");
        CHECK (pdsp::link::decode ("pantheon-bands 1\nbell freq=1e9 gain=1e9 q=1e-300", back) && back.size() == 1 && back[0].freq == pdsp::limits::kMaxFreqHz
                   && back[0].gainDb == pdsp::limits::kMaxGainDb && back[0].q == pdsp::limits::kMinQ,
               "a frequency, gain and q outside the ranges are clamped into them");
        CHECK (pdsp::link::decode ("pantheon-bands 1\nfill lo=1 hi=1e9\nhighcut freq=5 slope=1e6", back) && back.size() == 2 && back[0].loHz == pdsp::limits::kMinFreqHz
                   && back[0].hiHz == pdsp::limits::kMaxFreqHz && back[1].freq == pdsp::limits::kMinFreqHz && back[1].slopeDbPerOct == pdsp::limits::kMaxSlopeDbPerOct,
               "a fill band's edges and a cut's corner and slope are clamped too");
        CHECK (pdsp::link::decode ("pantheon-bands 1\ncurve f0=20 oct=1e-300 db=0,1,2", back, &curve0) && !curve0.valid(), "a curve with an absurd grid is dropped");
        CHECK (pdsp::link::decodeLimiter ("  pantheon-bands 1 \n limiter ceiling=-1.0\t", got0) && got0.hasCeiling, "the limiter reader trims white space too");
        // Copy EQ hands the target curve over with its bands (Iris and Apollo draw it as their reference); a reader without curves still gets the bands.
        const auto target = proc.activeTarget();
        pdsp::LinkCurve curve;
        CHECK (pdsp::link::decode (gui::linkText ({ cut }, &target).toStdString(), back, &curve) && back.size() == 1 && curve.valid()
                   && curve.db.size() == static_cast<size_t> (themis::BandGrid::kNum) && curve.name == target.name,
               "a copied target curve travels with the bands");
        bool curveOk = true;
        for (size_t i = 0; i < curve.db.size(); ++i)
            curveOk = curveOk && std::abs (curve.db[i] - static_cast<double> (target.medianDb[i])) < 0.06;
        CHECK (curveOk && std::abs (curve.frequency (10) - themis::BandGrid::centreHz (10)) < 1.0e-6, "... point for point, on the analysis grid");
        CHECK (pdsp::link::decode (gui::linkText ({ cut }, &target).toStdString(), back) && back.size() == 1, "... and a reader without curves skips it");
        // A limiter setting (the ceiling to set, the gain to move) travels as its own line: a limiter reads it, an equaliser's reader skips it.
        themis::LimiterMove move;
        move.setsCeiling = true;
        move.ceilingDb = -1.0f;
        move.changesGain = true;
        move.gainChangeDb = -3.2f;
        pdsp::LinkLimiter got;
        const auto text = gui::linkText ({}, nullptr, move).toStdString();
        CHECK (pdsp::link::decodeLimiter (text, got) && got.hasCeiling && std::abs (got.ceilingDb + 1.0) < 0.01 && got.hasGainChange && std::abs (got.gainChangeDb + 3.2) < 0.01,
               "a copied limiter setting reads back: the ceiling and the gain change");
        CHECK (pdsp::link::decode (text, back) && back.empty() && gui::linkDestination ({}, move) == "Aegis", "... an equaliser's reader sees no band in it, and the destination is Aegis");
        CHECK (! pdsp::link::decodeLimiter (gui::linkText ({ cut }).toStdString(), got), "a band list holds no limiter setting");
        // A width line (the side width per band, from a width item) travels with the bands: a width reader gets it, `decode` skips it.
        // The mild and the strong table, set only for the bands the range covers: LOW-MID (120 Hz to 1 kHz) covers bass, low-mid and mid.
        const auto strong = themis::master::widthOver (1, 9.0, 3.0), mild = themis::master::widthOver (3, 6.0, 6.0);
        CHECK (strong.active() && ! strong.percent[0].has_value() && *strong.percent[1] == 0.0 && *strong.percent[2] == 60.0 && *strong.percent[3] == 80.0
                   && ! strong.percent[4].has_value() && ! strong.percent[5].has_value(),
               "a width item over LOW-MID with a strong mono loss sets bass 0, low-mid 60 and mid 80 %, and nothing it does not cover");
        CHECK (mild.active() && *mild.percent[5] == 100.0 && ! mild.percent[4].has_value() && ! mild.percent[1].has_value(),
               "a width item over HIGH (6 kHz up) with a mild loss sets only the high band, at its mild value");
        CHECK (*themis::master::widthOver (1, 3.5, 3.0).percent[2] == 90.0, "a loss only a little over its limit takes the mild table (low-mid 90 %)");
        CHECK (! themis::WidthMove {}.active(), "an empty width move is not active");
        const auto withWidth = gui::linkText ({ cut }, nullptr, {}, strong).toStdString();
        pdsp::LinkWidth wideBack;
        CHECK (pdsp::link::decodeWidth (withWidth, wideBack) && wideBack.percent[1].has_value() && *wideBack.percent[1] == 0.0 && *wideBack.percent[2] == 60.0
                   && ! wideBack.percent[0].has_value(),
               "the width line reads back, key by key, with the bands it does not name left absent");
        CHECK (pdsp::link::decode (withWidth, back) && back.size() == 1 && back[0].kind == pdsp::LinkBand::Kind::lowCut,
               "a band reader skips the width line and keeps the band");
        CHECK (! pdsp::link::decodeWidth (gui::linkText ({ cut }).toStdString(), wideBack) && ! pdsp::link::decodeWidth (text, wideBack),
               "a copy with no width item carries no width line (the old form)");
        CHECK (gui::linkText ({ cut }).toStdString().find("amount") == std::string::npos, "Themis writes no amount key: amount=1 is the default and is not written");
        CHECK (gui::linkDestination ({ cut }) == "Iris or Apollo", "equaliser bands go to Iris or Apollo (both read them, and Copy EQ's curve)");
        CHECK (gui::linkDestination ({}, {}, strong) == "Castor" && gui::linkDestination ({ cut }, {}, strong) == "Iris or Apollo and Castor (width)",
               "a width line is pasted in Castor, and the destination names it after the bands it comes with");
    }
}
