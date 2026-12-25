// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// Which tracks cover each other, band by band.
#include "Loudness.h"
#include <pantheon/dsp/Biquad.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace olympus::analyze
{
inline void analyzeTrackForMasking (const juce::String& name,
                                    const juce::AudioBuffer<float>& audio,
                                    double sampleRate,
                                    TrackSummary& summary,
                                    std::array<double, pdsp::bands::kCount>& outBandDb,
                                    double& loudestBandDb)
{
    summary = {};
    summary.name = name;
    summary.dominantBand = "None";
    outBandDb.fill (-120.0);

    if (! std::isfinite (sampleRate) || sampleRate < 25.0)
        return;

    const int nCh = audio.getNumChannels();
    const int nSamp = audio.getNumSamples();
    if (nCh <= 0 || nSamp <= 0)
        return;

    const auto lp = detail::computeLoudnessAndPeaks (audio, sampleRate, false);
    summary.integratedLufs = lp.integratedLufs;
    summary.truePeakDb = lp.truePeakDb;
    summary.crestFactorDb = lp.crestFactorDb;

    // Compute per-band absolute RMS dB via BandSplitter so track-to-track levels are directly comparable
    std::array<double, pdsp::bands::kCount> bandSumSq {};
    double sub80SumSq = 0.0;
    double totalSumSq = 0.0;

    pdsp::BandSplitter splitter;
    splitter.prepare (sampleRate);
    pdsp::LR4 sub80Lp;
    sub80Lp.set (sampleRate, 80.0);

    const float* ptrL = audio.getReadPointer (0);
    const float* ptrR = (nCh >= 2) ? audio.getReadPointer (1) : ptrL;

    for (int i = 0; i < nSamp; ++i)
    {
        const double l = detail::sanitize (ptrL[i]);
        const double r = (nCh >= 2) ? detail::sanitize (ptrR[i]) : l;
        const double mono = 0.5 * (l + r);

        // the bands are read from both channels, not the mid only: a hard-panned track carries half its power in one channel
        // and must not read ~6 dB below a centred one (mono material is unchanged: l == r gives the same mean square)
        std::array<double, pdsp::bands::kCount> partsL {}, partsR {};
        splitter.split (0, l, partsL);
        splitter.split (1, r, partsR);
        for (int b = 0; b < pdsp::bands::kCount; ++b)
            bandSumSq[static_cast<size_t> (b)] += 0.5 * (partsL[static_cast<size_t> (b)] * partsL[static_cast<size_t> (b)]
                                                         + partsR[static_cast<size_t> (b)] * partsR[static_cast<size_t> (b)]);

        double lo80 = 0.0, hiDummy = 0.0;
        sub80Lp.split (mono, lo80, hiDummy);
        sub80SumSq += lo80 * lo80;
        totalSumSq += mono * mono;
    }

    summary.sub80Ratio = totalSumSq > 1e-18 ? std::clamp (sub80SumSq / totalSumSq, 0.0, 1.0) : 0.0;

    int domIdx = 0;
    double domDb = -120.0;
    for (int b = 0; b < pdsp::bands::kCount; ++b)
    {
        const double meanSq = bandSumSq[static_cast<size_t> (b)] / static_cast<double> (nSamp);
        const double db = meanSq > 1e-12 ? 10.0 * std::log10 (meanSq) : -120.0;
        outBandDb[static_cast<size_t> (b)] = db;
        if (db > domDb)
        {
            domDb = db;
            domIdx = b;
        }
        if (db > loudestBandDb)
            loudestBandDb = db;
    }
    if (domDb > -120.0)
        summary.dominantBand = pdsp::bands::kBands[static_cast<size_t> (domIdx)].name;
}

inline MaskingResult buildMaskingResult (std::vector<TrackSummary> summaries,
                                         const std::vector<std::array<double, pdsp::bands::kCount>>& trackBands,
                                         double loudestBandDb)
{
    MaskingResult out;
    out.tracks = std::move (summaries);

    // Pairwise masking conflicts
    for (size_t i = 0; i < out.tracks.size(); ++i)
    {
        for (size_t j = i + 1; j < out.tracks.size(); ++j)
        {
            for (int b = 0; b < pdsp::bands::kCount; ++b)
            {
                const double eA = trackBands[i][static_cast<size_t> (b)];
                const double eB = trackBands[j][static_cast<size_t> (b)];
                if (eA <= -90.0 || eB <= -90.0)
                    continue;
                const double diff = std::abs (eA - eB);
                const double peakBand = std::max (eA, eB);
                if (diff <= 6.0 && peakBand >= loudestBandDb - 15.0)
                {
                    const auto& info = pdsp::bands::kBands[static_cast<size_t> (b)];
                    const double centerHz = std::sqrt (info.loHz * info.hiHz);
                    juce::String sug;
                    if (b <= 1)
                        sug = "High-pass the non-bass element above " + juce::String (static_cast<int> (info.hiHz))
                            + " Hz or carve -3.0 dB at " + juce::String (std::llround (centerHz)) + " Hz on " + out.tracks[j].name + ".";
                    else
                        sug = "Cut -2.5 dB at " + juce::String (std::llround (centerHz)) + " Hz (Q 1.5) on " + out.tracks[j].name
                            + " or pan tracks apart for separation.";

                    out.conflicts.push_back ({
                        out.tracks[i].name,
                        out.tracks[j].name,
                        info.name,
                        info.loHz,
                        info.hiHz,
                        diff,
                        sug
                    });
                }
            }
        }
    }

    return out;
}

inline MaskingResult analyzeMasking (const std::vector<TrackAudio>& tracks, double sampleRate)
{
    MaskingResult out;
    if (! std::isfinite (sampleRate) || sampleRate < 25.0 || tracks.empty())
        return out;

    std::vector<TrackSummary> summaries (tracks.size());
    std::vector<std::array<double, pdsp::bands::kCount>> trackBands (tracks.size());
    double loudestBandDb = -120.0;

    for (size_t idx = 0; idx < tracks.size(); ++idx)
        analyzeTrackForMasking (tracks[idx].name, tracks[idx].audio, sampleRate,
                                summaries[idx], trackBands[idx], loudestBandDb);

    return buildMaskingResult (std::move (summaries), trackBands, loudestBandDb);
}
} // namespace olympus::analyze
