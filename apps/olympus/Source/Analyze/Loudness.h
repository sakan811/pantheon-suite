// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// Loudness, true peak and dynamics of a buffer.
#include "Helpers.h"
#include <pantheon/dsp/KWeighting.h>
#include <pantheon/dsp/TruePeak.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace olympus::analyze
{
namespace detail
{
struct LoudnessAndPeaks
{
    double integratedLufs = -120.0;
    double shortTermMaxLufs = -120.0;
    double shortTermMinLufs = -120.0;
    double lraLu = 0.0;
    double truePeakDb = -120.0;
    double samplePeakDb = -120.0;
    int64_t clippedSamples = 0;
    double dcOffsetDb = -120.0;
    double rmsDb = -120.0;
    double crestFactorDb = 0.0;
    double plrDb = 0.0;
    double headroomDb = 120.0;
};

inline LoudnessAndPeaks computeLoudnessAndPeaks (const juce::AudioBuffer<float>& audio,
                                                 double sampleRate,
                                                 bool computeShortTermAndLra)
{
    LoudnessAndPeaks out;
    const int numChannels = audio.getNumChannels();
    const int numSamples = audio.getNumSamples();
    if (! std::isfinite (sampleRate) || sampleRate <= 0.0 || numChannels <= 0 || numSamples <= 0)
        return out;

    // 1. Peaks, True Peak, Clipping, DC Offset, RMS & K-weighted squared sum
    // BS.1770-4 channel weights: 1.0 for the front channels, 1.41 (+1.5 dB) for the surrounds, the LFE of a 5.1 file (the fourth of six) left out.
    // Mono and stereo are weighted 1.0 as before. The order is the usual one (L R C LFE Ls Rs); other counts weight every channel 1.0.
    std::vector<double> kWeight (static_cast<size_t> (numChannels), 1.0);
    if (numChannels == 4) { kWeight[2] = kWeight[3] = 1.41; }
    else if (numChannels == 5) { kWeight[3] = kWeight[4] = 1.41; }
    else if (numChannels == 6) { kWeight[3] = 0.0; kWeight[4] = kWeight[5] = 1.41; }
    std::vector<pdsp::KWeighting> kFilters (static_cast<size_t> (numChannels));
    for (auto& f : kFilters)
        f.prepare (sampleRate);

    std::vector<const float*> chPtrs (static_cast<size_t> (numChannels), nullptr);
    for (int c = 0; c < numChannels; ++c)
        chPtrs[static_cast<size_t> (c)] = audio.getReadPointer (c);

    std::vector<pdsp::TruePeakReader> tpReaders (static_cast<size_t> (numChannels));
    std::vector<double> dcSums (static_cast<size_t> (numChannels), 0.0);
    const int stepSamples = std::max (1, static_cast<int> (std::llround (0.1 * sampleRate)));
    const int numSteps = numSamples / stepSamples;
    std::vector<double> kStepPrefix (static_cast<size_t> (numSteps + 1), 0.0);

    double maxSamplePeak = 0.0;
    double maxTruePeak = 0.0;
    double totalSumSq = 0.0;
    double totalKWeightedPower = 0.0;
    double stepKPower = 0.0;
    int stepPos = 0;
    size_t stepIdx = 0;
    int64_t clipped = 0;

    for (int i = 0; i < numSamples; ++i)
    {
        double kSamplePower = 0.0;
        for (int c = 0; c < numChannels; ++c)
        {
            const double x = sanitize (chPtrs[static_cast<size_t> (c)][i]);
            const double ax = std::abs (x);
            maxSamplePeak = std::max (maxSamplePeak, ax);
            if (ax >= 1.0)
                ++clipped;

            const double tp = tpReaders[static_cast<size_t> (c)].push (x, true);
            maxTruePeak = std::max (maxTruePeak, std::max (tp, ax));

            dcSums[static_cast<size_t> (c)] += x;
            totalSumSq += x * x;

            if (kWeight[static_cast<size_t> (c)] > 0.0)
            {
                const double kx = kFilters[static_cast<size_t> (c)].process (x);
                kSamplePower += kWeight[static_cast<size_t> (c)] * kx * kx;
            }
        }
        totalKWeightedPower += kSamplePower;
        stepKPower += kSamplePower;
        if (++stepPos == stepSamples)
        {
            kStepPrefix[stepIdx + 1] = kStepPrefix[stepIdx] + stepKPower;
            ++stepIdx;
            stepKPower = 0.0;
            stepPos = 0;
        }
    }

    // Flush true-peak interpolator delay tail
    for (int c = 0; c < numChannels; ++c)
        for (int j = 0; j < pdsp::kTruePeakDelay; ++j)
            maxTruePeak = std::max (maxTruePeak, tpReaders[static_cast<size_t> (c)].push (0.0, true));

    double maxDc = 0.0;
    for (int c = 0; c < numChannels; ++c)
        maxDc = std::max (maxDc, std::abs (dcSums[static_cast<size_t> (c)] / static_cast<double> (numSamples)));

    const double rmsLin = std::sqrt (totalSumSq / (static_cast<double> (numSamples) * static_cast<double> (numChannels)));
    out.samplePeakDb = maxSamplePeak > 1e-12 ? 20.0 * std::log10 (maxSamplePeak) : -120.0;
    out.truePeakDb = maxTruePeak > 1e-12 ? 20.0 * std::log10 (maxTruePeak) : -120.0;
    out.clippedSamples = clipped;
    out.dcOffsetDb = maxDc > 1e-12 ? 20.0 * std::log10 (maxDc) : -120.0;
    out.rmsDb = rmsLin > 1e-12 ? 20.0 * std::log10 (rmsLin) : -120.0;
    out.crestFactorDb = (maxSamplePeak > 1e-12 && rmsLin > 1e-12) ? (out.samplePeakDb - out.rmsDb) : 0.0;
    out.headroomDb = -out.truePeakDb;

    // 2. ITU-R BS.1770-4 Integrated Loudness, Short-Term Max/Min, LRA
    const int blockSamples = std::max (1, static_cast<int> (std::llround (0.4 * sampleRate)));
    const int blockSteps = std::max (1, static_cast<int> (std::llround (static_cast<double> (blockSamples) / static_cast<double> (stepSamples))));
    const int actualBlockSamples = blockSteps * stepSamples;

    std::vector<double> blockPowers;
    if (numSamples < blockSamples || numSteps < blockSteps)
    {
        const double z = totalKWeightedPower / static_cast<double> (numSamples);
        if (z > 0.0)
            blockPowers.push_back (z);
    }
    else
    {
        blockPowers.reserve (static_cast<size_t> (numSteps - blockSteps + 1));
        for (int b = 0; b + blockSteps <= numSteps; ++b)
        {
            const double sum = kStepPrefix[static_cast<size_t> (b + blockSteps)] - kStepPrefix[static_cast<size_t> (b)];
            blockPowers.push_back (sum / static_cast<double> (actualBlockSamples));
        }
    }

    double gate1Sum = 0.0;
    int gate1Count = 0;
    for (double z : blockPowers)
    {
        if (z > 1e-12)
        {
            const double l = -0.691 + 10.0 * std::log10 (z);
            if (l > -70.0)
            {
                gate1Sum += z;
                ++gate1Count;
            }
        }
    }

    if (gate1Count > 0)
    {
        const double gammaR = -0.691 + 10.0 * std::log10 (gate1Sum / static_cast<double> (gate1Count)) - 10.0;
        double gate2Sum = 0.0;
        int gate2Count = 0;
        for (double z : blockPowers)
        {
            if (z > 1e-12)
            {
                const double l = -0.691 + 10.0 * std::log10 (z);
                if (l > -70.0 && l >= gammaR)
                {
                    gate2Sum += z;
                    ++gate2Count;
                }
            }
        }
        if (gate2Count > 0)
            out.integratedLufs = -0.691 + 10.0 * std::log10 (gate2Sum / static_cast<double> (gate2Count));
    }

    out.plrDb = (out.integratedLufs > -70.0 && out.truePeakDb > -120.0) ? (out.truePeakDb - out.integratedLufs) : 0.0;

    if (computeShortTermAndLra)
    {
        const int stSamples = std::max (1, static_cast<int> (std::llround (3.0 * sampleRate)));
        const int stSteps = std::max (1, static_cast<int> (std::llround (static_cast<double> (stSamples) / static_cast<double> (stepSamples))));
        const int actualStSamples = stSteps * stepSamples;

        std::vector<double> stLufs;
        if (numSamples < stSamples || numSteps < stSteps)
        {
            const double z = totalKWeightedPower / static_cast<double> (numSamples);
            if (z > 1e-12)
            {
                const double l = -0.691 + 10.0 * std::log10 (z);
                if (l > -70.0)
                    stLufs.push_back (l);
            }
        }
        else
        {
            // BS.1770-4: the 3-second blocks overlap by half their length (a 1.5 s hop), not by one gating step
            for (int b = 0; b + stSteps <= numSteps; b += juce::jmax (1, stSteps / 2))
            {
                const double sum = kStepPrefix[static_cast<size_t> (b + stSteps)] - kStepPrefix[static_cast<size_t> (b)];
                const double z = sum / static_cast<double> (actualStSamples);
                if (z > 1e-12)
                {
                    const double l = -0.691 + 10.0 * std::log10 (z);
                    if (l > -70.0)
                        stLufs.push_back (l);
                }
            }
        }

        if (! stLufs.empty())
        {
            out.shortTermMaxLufs = *std::max_element (stLufs.begin(), stLufs.end());
            out.shortTermMinLufs = *std::min_element (stLufs.begin(), stLufs.end());

            std::vector<double> lraBlocks;
            // BS.1770-4: the relative gate sits 20 LU below the MEAN of the -70-gated blocks, not below the integrated value
            // (which already had its own -10 LU gate applied, so gating by it dropped quiet blocks the standard keeps)
            double stMean = 0.0;
            for (double l : stLufs)
                stMean += l;
            stMean /= static_cast<double> (stLufs.size());
            const double lraThresh = stMean - 20.0;
            for (double l : stLufs)
            {
                if (l >= lraThresh)
                    lraBlocks.push_back (l);
            }
            if (lraBlocks.size() >= 2)
            {
                std::sort (lraBlocks.begin(), lraBlocks.end());
                out.lraLu = percentileSorted (lraBlocks, 0.95) - percentileSorted (lraBlocks, 0.10);
            }
        }
    }

    return out;
}
} // namespace detail
} // namespace olympus::analyze
