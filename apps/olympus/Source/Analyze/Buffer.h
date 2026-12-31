// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The analysis of one buffer: peaks, loudness, low end, stereo, spectrum, resonances and harshness, with recommendations.
#include "Loudness.h"
#include "Targets.h"
#include <juce_dsp/juce_dsp.h>
#include <pantheon/dsp/BandPower.h>
#include <pantheon/dsp/Biquad.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

namespace olympus::analyze
{
inline AnalysisResult analyzeBuffer (const juce::AudioBuffer<float>& audio,
                                     double sampleRate,
                                     const juce::String& targetName = "modern_pop",
                                     double targetLufs = -14.0)
{
    if (! std::isfinite (targetLufs))
        targetLufs = -14.0;
    AnalysisResult res;
    const int numChannels = audio.getNumChannels();
    const int numSamples = audio.getNumSamples();
    const TargetProfile profile = getTargetProfile (targetName);

    res.sampleRate = std::isfinite (sampleRate) ? sampleRate : 0.0;
    res.numChannels = numChannels;
    res.numSamples = numSamples;
    res.targetName = profile.name;
    res.targetLufs = targetLufs;
    res.targetDb = profile.targetDb;
    for (int i = 0; i < kNumSpectrumBands; ++i)
        res.bandFreqsHz[static_cast<size_t> (i)] = detail::bandCentreHz (i);
    for (int b = 0; b < pdsp::bands::kCount; ++b)
    {
        res.bands[static_cast<size_t> (b)].name = pdsp::bands::kBands[static_cast<size_t> (b)].name;
        res.bands[static_cast<size_t> (b)].loHz = pdsp::bands::kBands[static_cast<size_t> (b)].loHz;
        res.bands[static_cast<size_t> (b)].hiHz = pdsp::bands::kBands[static_cast<size_t> (b)].hiHz;
    }

    if (! std::isfinite (sampleRate) || sampleRate < 25.0 || numChannels <= 0 || numSamples <= 0)
        return res;

    res.valid = true;
    res.durationSeconds = static_cast<double> (numSamples) / sampleRate;

    // -------------------------------------------------------------------------
    // 1 & 2. Peaks, True Peak, Clipping, DC Offset, RMS & ITU-R BS.1770-4 Loudness
    // -------------------------------------------------------------------------
    {
        const auto lp = detail::computeLoudnessAndPeaks (audio, sampleRate, true);
        res.integratedLufs = lp.integratedLufs;
        res.shortTermMaxLufs = lp.shortTermMaxLufs;
        res.shortTermMinLufs = lp.shortTermMinLufs;
        res.lraLu = lp.lraLu;
        res.truePeakDb = lp.truePeakDb;
        res.samplePeakDb = lp.samplePeakDb;
        res.clippedSamples = lp.clippedSamples;
        res.dcOffsetDb = lp.dcOffsetDb;
        res.rmsDb = lp.rmsDb;
        res.crestFactorDb = lp.crestFactorDb;
        res.plrDb = lp.plrDb;
        res.headroomDb = lp.headroomDb;
    }

    const bool isStereo = (numChannels >= 2);
    const float* ptrL = audio.getReadPointer (0);
    const float* ptrR = isStereo ? audio.getReadPointer (1) : ptrL;

    // -------------------------------------------------------------------------
    // 3. Low-End Crest Factor (20-250 Hz) & Stereo / Phase / Mono Compatibility
    // -------------------------------------------------------------------------
    {
        pdsp::LR4 lowCrestHp, lowCrestLp;
        lowCrestHp.set (sampleRate, 20.0);
        lowCrestLp.set (sampleRate, 250.0);

        pdsp::LR4 lowMonoLpL, lowMonoLpR;
        if (isStereo)
        {
            lowMonoLpL.set (sampleRate, 150.0);
            lowMonoLpR.set (sampleRate, 150.0);
        }

        const int corrWin = std::max (1, static_cast<int> (std::llround (0.1 * sampleRate)));
        const int lowCrestWin = std::max (1, static_cast<int> (std::llround (0.4 * sampleRate)));

        double winLR = 0.0, winL2 = 0.0, winR2 = 0.0;
        int corrCount = 0;
        double corrSum = 0.0;
        double corrMin = 1.0;
        int activeCorrWins = 0;

        double totalL2 = 0.0, totalR2 = 0.0, totalMono2 = 0.0;
        double lowStereoAvgSum = 0.0, lowMono2 = 0.0;

        double lcPeak = 0.0, lcSumSq = 0.0;
        int lcCount = 0;
        std::vector<double> lcCrests;

        for (int i = 0; i < numSamples; ++i)
        {
            const double l = detail::sanitize (ptrL[i]);
            const double r = isStereo ? detail::sanitize (ptrR[i]) : l;
            const double mid = 0.5 * (l + r);

            totalL2 += l * l;
            totalR2 += r * r;
            totalMono2 += mid * mid;

            // Low-end (<150 Hz) mono loss
            if (isStereo)
            {
                double loL = 0.0, loR = 0.0, hiDummy = 0.0;
                lowMonoLpL.split (l, loL, hiDummy);
                lowMonoLpR.split (r, loR, hiDummy);
                const double loMid = 0.5 * (loL + loR);
                lowStereoAvgSum += 0.5 * (loL * loL + loR * loR);
                lowMono2 += loMid * loMid;
            }

            // Low-end crest (20-250 Hz)
            double dummy = 0.0, bp = 0.0;
            lowCrestHp.split (mid, dummy, bp);
            lowCrestLp.split (bp, bp, dummy);
            lcPeak = std::max (lcPeak, std::abs (bp));
            lcSumSq += bp * bp;
            ++lcCount;
            if (lcCount == lowCrestWin || i == numSamples - 1)
            {
                if (lcCount > 1 && (lcCount >= lowCrestWin / 2 || lcCrests.empty()))
                {
                    const double winRms = std::sqrt (lcSumSq / static_cast<double> (lcCount));
                    if (winRms > 1e-3 && lcPeak > 1e-6) // > -60 dBFS
                        lcCrests.push_back (20.0 * std::log10 (lcPeak / winRms));
                }
                lcPeak = 0.0;
                lcSumSq = 0.0;
                lcCount = 0;
            }

            // 100 ms stereo correlation windows
            if (isStereo)
            {
                winLR += l * r;
                winL2 += l * l;
                winR2 += r * r;
                ++corrCount;
                if (corrCount == corrWin || i == numSamples - 1)
                {
                    const double avgPwr = 0.5 * (winL2 + winR2) / static_cast<double> (corrCount);
                    if (avgPwr >= 1e-7) // > -70 dBFS
                    {
                        const double denom = std::sqrt (winL2 * winR2);
                        const double c = denom > 1e-24 ? std::clamp (winLR / denom, -1.0, 1.0) : 0.0;
                        corrSum += c;
                        corrMin = (activeCorrWins == 0) ? c : std::min (corrMin, c);
                        ++activeCorrWins;
                    }
                    winLR = winL2 = winR2 = 0.0;
                    corrCount = 0;
                }
            }
        }

        if (! lcCrests.empty())
        {
            std::sort (lcCrests.begin(), lcCrests.end());
            res.lowEndCrestDb = detail::percentileSorted (lcCrests, 0.5);
        }

        if (isStereo)
        {
            if (activeCorrWins > 0)
            {
                res.stereoCorrelationMean = corrSum / static_cast<double> (activeCorrWins);
                res.stereoCorrelationMin = corrMin;
            }
            if (totalL2 > 1e-12 || totalR2 > 1e-12)
                res.lrBalanceDb = std::clamp (10.0 * std::log10 ((totalL2 + 1e-20) / (totalR2 + 1e-20)), -60.0, 60.0);

            const double stereoAvg = 0.5 * (totalL2 + totalR2);
            if (stereoAvg > 1e-12)
                res.monoLossDb = std::max (0.0, -10.0 * std::log10 (std::max (totalMono2 / stereoAvg, 1e-12)));

            if (lowStereoAvgSum > 1e-12)
                res.lowEndMonoLossDb = std::max (0.0, -10.0 * std::log10 (std::max (lowMono2 / lowStereoAvgSum, 1e-12)));
        }
    }

    // -------------------------------------------------------------------------
    // 4. 1/6-Octave Spectrum (Hann FFT of the suite's length for the rate, hop a quarter of it, gated) & Per-Band Corr
    // -------------------------------------------------------------------------
    bool hasSpectrum = false;
    {
        const int fftOrder = pdsp::BandPower::fftOrder (sampleRate);
        const int fftSize = 1 << fftOrder;
        const int hopSize = fftSize / 4;

        juce::dsp::FFT fft (fftOrder);
        std::vector<float> hann (static_cast<size_t> (fftSize));
        for (int n = 0; n < fftSize; ++n)
            hann[static_cast<size_t> (n)] = 0.5f * (1.0f - std::cos (2.0f * juce::MathConstants<float>::pi * static_cast<float> (n) / static_cast<float> (fftSize - 1)));

        const int numFrames = (numSamples <= fftSize) ? 1 : ((numSamples - fftSize) / hopSize + 1);
        std::vector<double> framePowers (static_cast<size_t> (numFrames), 0.0);

        double activeFrameSum = 0.0;
        int activeFrameCount = 0;

        if (numSamples <= fftSize)
        {
            double pwr = 0.0;
            for (int n = 0; n < numSamples; ++n)
            {
                const double l = detail::sanitize (ptrL[n]);
                const double r = isStereo ? detail::sanitize (ptrR[n]) : l;
                pwr += 0.5 * (l * l + r * r);
            }
            pwr /= static_cast<double> (std::max (1, numSamples));
            framePowers[0] = pwr;
            if (pwr >= 1e-9) // >= -90 dBFS
            {
                activeFrameSum += pwr;
                ++activeFrameCount;
            }
        }
        else
        {
            const int numChunks = numFrames + 3; // fftSize == 4 * hopSize
            std::vector<double> chunkSums (static_cast<size_t> (numChunks), 0.0);
            for (int c = 0; c < numChunks; ++c)
            {
                const int start = c * hopSize;
                double s = 0.0;
                for (int n = 0; n < hopSize; ++n)
                {
                    const double l = detail::sanitize (ptrL[start + n]);
                    const double r = isStereo ? detail::sanitize (ptrR[start + n]) : l;
                    s += 0.5 * (l * l + r * r);
                }
                chunkSums[static_cast<size_t> (c)] = s;
            }

            for (int f = 0; f < numFrames; ++f)
            {
                const size_t fi = static_cast<size_t> (f);
                const double pwr = (chunkSums[fi] + chunkSums[fi + 1] + chunkSums[fi + 2] + chunkSums[fi + 3]) / static_cast<double> (fftSize);
                framePowers[fi] = pwr;
                if (pwr >= 1e-9) // >= -90 dBFS
                {
                    activeFrameSum += pwr;
                    ++activeFrameCount;
                }
            }
        }

        if (activeFrameCount > 0)
        {
            const double meanFramePwr = activeFrameSum / static_cast<double> (activeFrameCount);
            const double relThresh = meanFramePwr * std::pow (10.0, -35.0 / 10.0);

            std::vector<float> fftBufL (static_cast<size_t> (2 * fftSize), 0.0f);
            std::vector<float> fftBufR (static_cast<size_t> (2 * fftSize), 0.0f);

            // The curve is averaged as Themis averages it, so that both judge alike against the shared targets: of the mid signal, and of every
            // frame's shape, not its power, or a loud chorus would outweigh a quiet verse. Only a file without any mid is read by its channels' power.
            // The gate stays the whole file's: Themis' runs with the song, so it counts a very quiet intro, which this leaves out.
            struct ShapeAverage
            {
                std::array<double, kNumSpectrumBands> sum {};
                int frames = 0;

                void add (const std::array<double, kNumSpectrumBands>& bands, double total)
                {
                    if (total <= 0.0)
                        return;
                    for (size_t b = 0; b < sum.size(); ++b)
                        sum[b] += bands[b] / total;
                    ++frames;
                }
            };
            ShapeAverage midShape, channelShape;
            std::array<double, pdsp::bands::kCount> corrCross {}, corrL {}, corrR {};
            int usedFrames = 0;

            const double binHz = sampleRate / static_cast<double> (fftSize);
            const int maxBin = fftSize / 2;

            pdsp::BandPower bandPower;
            bandPower.prepare (sampleRate, fftSize);
            std::vector<float> binPwr (static_cast<size_t> (maxBin + 1), 0.0f), midBinPwr (isStereo ? binPwr.size() : 0, 0.0f);
            std::array<double, kNumSpectrumBands> frameBandPwr {};

            // Precompute bin ranges for the 6 MusicBands
            std::array<int, pdsp::bands::kCount> mbBinLo {}, mbBinHi {};
            mbBinLo.fill (maxBin + 1);
            mbBinHi.fill (0);
            if (isStereo)
            {
                for (int k = 1; k <= maxBin; ++k)
                {
                    const double hz = static_cast<double> (k) * binHz;
                    if (hz < 20.0 || hz > 20000.0)
                        continue;
                    const int mb = pdsp::bands::bandAt (hz);
                    mbBinLo[static_cast<size_t> (mb)] = std::min (mbBinLo[static_cast<size_t> (mb)], k);
                    mbBinHi[static_cast<size_t> (mb)] = std::max (mbBinHi[static_cast<size_t> (mb)], k);
                }
            }

            for (int f = 0; f < numFrames; ++f)
            {
                const double pwr = framePowers[static_cast<size_t> (f)];
                if (pwr < 1e-9 || pwr < relThresh)
                    continue;

                std::fill (fftBufL.begin(), fftBufL.end(), 0.0f);
                if (isStereo)
                    std::fill (fftBufR.begin(), fftBufR.end(), 0.0f);

                const int start = f * hopSize;
                const int len = std::min (fftSize, numSamples - start);
                double midPwr = 0.0;
                for (int n = 0; n < len; ++n)
                {
                    const float w = (len == fftSize)
                        ? hann[static_cast<size_t> (n)]
                        : (len == 1 ? 1.0f : 0.5f * (1.0f - std::cos (2.0f * juce::MathConstants<float>::pi * static_cast<float> (n) / static_cast<float> (len - 1))));
                    const double l = detail::sanitize (ptrL[start + n]), r = isStereo ? detail::sanitize (ptrR[start + n]) : l, mid = 0.5 * (l + r);
                    midPwr += mid * mid;
                    fftBufL[static_cast<size_t> (n)] = static_cast<float> (l) * w;
                    if (isStereo)
                        fftBufR[static_cast<size_t> (n)] = static_cast<float> (r) * w;
                }
                midPwr /= static_cast<double> (len);
                // A mid as far below its frame as the gate cuts (what the rounding of a 16-bit file leaves between two opposite channels, say) is not the sound.
                // Relative only: with a level in it, a gain could change what the file is read by.
                const bool hasMid = midPwr >= pwr * std::pow (10.0, -35.0 / 10.0);

                fft.performRealOnlyForwardTransform (fftBufL.data());
                if (isStereo)
                    fft.performRealOnlyForwardTransform (fftBufR.data());

                const auto bounded = [] (double p) { return static_cast<float> (p < 1.0e30 ? p : 1.0e30); }; // a corrupt float file must not turn the curve into infinity
                for (int k = 0; k <= maxBin; ++k)
                {
                    const double lRe = fftBufL[static_cast<size_t> (2 * k)];
                    const double lIm = fftBufL[static_cast<size_t> (2 * k + 1)];
                    double pw = lRe * lRe + lIm * lIm;
                    if (isStereo)
                    {
                        const double rRe = fftBufR[static_cast<size_t> (2 * k)];
                        const double rIm = fftBufR[static_cast<size_t> (2 * k + 1)];
                        pw = 0.5 * (pw + rRe * rRe + rIm * rIm);
                        const double mRe = 0.5 * (lRe + rRe), mIm = 0.5 * (lIm + rIm);
                        midBinPwr[static_cast<size_t> (k)] = bounded (mRe * mRe + mIm * mIm);
                    }
                    binPwr[static_cast<size_t> (k)] = bounded (pw);
                }
                channelShape.add (frameBandPwr, bandPower.measure (binPwr, frameBandPwr));
                if (isStereo && hasMid)
                    midShape.add (frameBandPwr, bandPower.measure (midBinPwr, frameBandPwr));

                if (isStereo)
                {
                    for (int mb = 0; mb < pdsp::bands::kCount; ++mb)
                    {
                        double cross = 0.0, lSum = 0.0, rSum = 0.0;
                        for (int k = mbBinLo[static_cast<size_t> (mb)]; k <= mbBinHi[static_cast<size_t> (mb)]; ++k)
                        {
                            const double lRe = fftBufL[static_cast<size_t> (2 * k)];
                            const double lIm = fftBufL[static_cast<size_t> (2 * k + 1)];
                            const double rRe = fftBufR[static_cast<size_t> (2 * k)];
                            const double rIm = fftBufR[static_cast<size_t> (2 * k + 1)];
                            cross += (lRe * rRe + lIm * rIm);
                            lSum += (lRe * lRe + lIm * lIm);
                            rSum += (rRe * rRe + rIm * rIm);
                        }
                        corrCross[static_cast<size_t> (mb)] += cross;
                        corrL[static_cast<size_t> (mb)] += lSum;
                        corrR[static_cast<size_t> (mb)] += rSum;
                    }
                }

                ++usedFrames;
            }

            const ShapeAverage& shape = midShape.frames > 0 ? midShape : channelShape; // a mono file is its own mid
            if (usedFrames > 0)
            {
                hasSpectrum = true;
                for (int b = 0; b < kNumSpectrumBands; ++b)
                {
                    const double avgPwr = shape.sum[static_cast<size_t> (b)] / static_cast<double> (std::max (1, shape.frames));
                    res.measuredDb[static_cast<size_t> (b)] = 10.0 * std::log10 (avgPwr + 1e-20);
                    // The 0 dB range reaches 5 kHz, above what an 8 kHz file carries: a band without a level repeats the one below it, or it would move the whole curve
                    if (b > 0 && ! bandPower.carries (static_cast<size_t> (b)))
                        res.measuredDb[static_cast<size_t> (b)] = res.measuredDb[static_cast<size_t> (b - 1)];
                }
                detail::normalizeMidBand (res.measuredDb);

                if (isStereo)
                {
                    for (int mb = 0; mb < pdsp::bands::kCount; ++mb)
                    {
                        const double lE = corrL[static_cast<size_t> (mb)];
                        const double rE = corrR[static_cast<size_t> (mb)];
                        const double denom = std::sqrt (lE * rE);
                        if (denom > 1e-24)
                            res.bandCorrelation[static_cast<size_t> (mb)] = std::clamp (corrCross[static_cast<size_t> (mb)] / denom, -1.0, 1.0);
                        else
                            res.bandCorrelation[static_cast<size_t> (mb)] = (lE > 1e-24 || rE > 1e-24) ? 0.0 : 1.0;
                    }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 5. Tonal Balance, Deviations, Resonance Rings & Harshness
    // -------------------------------------------------------------------------
    if (hasSpectrum)
    {
        const double maxAnalyzedHz = std::min (20000.0, 0.45 * sampleRate);

        double sqDiffSum = 0.0;
        int diffCount = 0;
        for (int i = 0; i < kNumSpectrumBands; ++i)
        {
            if (res.bandFreqsHz[static_cast<size_t> (i)] <= maxAnalyzedHz)
            {
                const double d = res.measuredDb[static_cast<size_t> (i)] - res.targetDb[static_cast<size_t> (i)];
                sqDiffSum += d * d;
                ++diffCount;
            }
        }
        res.rmsDistanceDb = diffCount > 0 ? std::sqrt (sqDiffSum / static_cast<double> (diffCount)) : 0.0;

        const double slopeMaxHz = std::min (16000.0, 0.45 * sampleRate);
        res.tiltDbPerOct = detail::computeSlopeDbPerOct (res.measuredDb, slopeMaxHz);
        res.targetTiltDbPerOct = detail::computeSlopeDbPerOct (res.targetDb, slopeMaxHz);
        res.tiltDiffDbPerOct = res.tiltDbPerOct - res.targetTiltDbPerOct;

        // 6 MusicBands aggregation
        for (int mb = 0; mb < pdsp::bands::kCount; ++mb)
        {
            const auto& info = pdsp::bands::kBands[static_cast<size_t> (mb)];
            double mSum = 0.0, tSum = 0.0, tolSum = 0.0;
            int cnt = 0;
            for (int i = 0; i < kNumSpectrumBands; ++i)
            {
                const double f = res.bandFreqsHz[static_cast<size_t> (i)];
                const bool inBand = (mb == pdsp::bands::kCount - 1) ? (f >= info.loHz && f <= info.hiHz)
                                                                    : (f >= info.loHz && f < info.hiHz);
                if (inBand && f <= maxAnalyzedHz)
                {
                    mSum += res.measuredDb[static_cast<size_t> (i)];
                    tSum += res.targetDb[static_cast<size_t> (i)];
                    tolSum += profile.toleranceDb[static_cast<size_t> (i)];
                    ++cnt;
                }
            }
            auto& out = res.bands[static_cast<size_t> (mb)];
            if (cnt == 0)
                out.status = "not_measured"; // the file's rate does not reach it
            else
            {
                out.measuredDb = mSum / static_cast<double> (cnt);
                out.targetDb = tSum / static_cast<double> (cnt);
                out.deltaDb = out.measuredDb - out.targetDb;
                const double tol = tolSum / static_cast<double> (cnt);
                const double absD = std::abs (out.deltaDb);
                out.status = (absD <= tol) ? "ok" : ((absD <= tol * 1.6) ? "warn" : "bad");
            }
        }

        // Deviations outside tolerance (merge adjacent same-sign deviations)
        bool inDev = false;
        SpectralDeviation curDev;
        for (int i = 0; i < kNumSpectrumBands; ++i)
        {
            const double f = res.bandFreqsHz[static_cast<size_t> (i)];
            if (f > maxAnalyzedHz)
                break;
            const double delta = res.measuredDb[static_cast<size_t> (i)] - res.targetDb[static_cast<size_t> (i)];
            const double tol = profile.toleranceDb[static_cast<size_t> (i)];
            const bool outOfTol = std::abs (delta) > tol;
            const juce::String dir = (delta >= 0.0) ? "excess" : "deficit";

            if (outOfTol)
            {
                if (! inDev || curDev.direction != dir)
                {
                    if (inDev)
                        res.deviations.push_back (curDev);
                    inDev = true;
                    curDev.loHz = f;
                    curDev.hiHz = f;
                    curDev.peakHz = f;
                    curDev.deltaDb = delta;
                    curDev.toleranceDb = tol;
                    curDev.direction = dir;
                }
                else
                {
                    curDev.hiHz = f;
                    if (std::abs (delta) > std::abs (curDev.deltaDb))
                    {
                        curDev.deltaDb = delta;
                        curDev.peakHz = f;
                        curDev.toleranceDb = tol;
                    }
                }
            }
            else if (inDev)
            {
                res.deviations.push_back (curDev);
                inDev = false;
            }
        }
        if (inDev)
            res.deviations.push_back (curDev);

        // Resonance rings (>= 250 Hz, standOutDb >= 4.0 dB, local peak)
        for (int b = 3; b + 3 < kNumSpectrumBands; ++b)
        {
            const double f = res.bandFreqsHz[static_cast<size_t> (b)];
            if (f < 250.0)
                continue;
            if (res.bandFreqsHz[static_cast<size_t> (b + 3)] > maxAnalyzedHz)
                break;
            const double m = res.measuredDb[static_cast<size_t> (b)];
            if (m <= res.measuredDb[static_cast<size_t> (b - 1)] || m < res.measuredDb[static_cast<size_t> (b + 1)])
                continue;
            const double leftMean = 0.5 * (res.measuredDb[static_cast<size_t> (b - 2)] + res.measuredDb[static_cast<size_t> (b - 3)]);
            const double rightMean = 0.5 * (res.measuredDb[static_cast<size_t> (b + 2)] + res.measuredDb[static_cast<size_t> (b + 3)]);
            const double standOut = m - std::max (leftMean, rightMean);
            if (standOut >= 4.0)
                res.resonanceRings.push_back ({ f, standOut, m });
        }
        std::sort (res.resonanceRings.begin(), res.resonanceRings.end(),
                   [] (const ResonanceRing& a, const ResonanceRing& b) { return a.standOutDb > b.standOutDb; });
        if (res.resonanceRings.size() > 5)
            res.resonanceRings.resize (5);

        // Harshness / sibilance (4..10 kHz, >= 6.0 dB): p90 - mean, but no more than the peak stands above the higher of the two sides (half an octave each).
        // Without the sides, a low-pass or a high-pass in this range counts as a jump, and a dull sound is called harsh.
        std::vector<double> harshVals;
        double harshMean = 0.0;
        double worstVal = -1e9;
        double worstHz = 0.0;
        double belowSum = 0.0, aboveSum = 0.0;
        int belowCount = 0, aboveCount = 0;
        for (int b = 0; b < kNumSpectrumBands; ++b)
        {
            const double f = res.bandFreqsHz[static_cast<size_t> (b)];
            if (f >= 4000.0 && f <= 10000.0 && f <= maxAnalyzedHz)
            {
                const double v = res.measuredDb[static_cast<size_t> (b)];
                harshVals.push_back (v);
                harshMean += v;
                if (v > worstVal)
                {
                    worstVal = v;
                    worstHz = f;
                }
            }
            else if (f >= 4000.0 / std::sqrt (2.0) && f < 4000.0)
            {
                belowSum += res.measuredDb[static_cast<size_t> (b)];
                ++belowCount;
            }
            else if (f > 10000.0 && f <= 10000.0 * std::sqrt (2.0) && f <= maxAnalyzedHz)
            {
                aboveSum += res.measuredDb[static_cast<size_t> (b)];
                ++aboveCount;
            }
        }
        if (aboveCount >= 3) // the whole upper side (from some 29 kHz of sample rate): with less of it, a rise towards 10 kHz cannot be told from a spike
        {
            harshMean /= static_cast<double> (harshVals.size());
            std::sort (harshVals.begin(), harshVals.end());
            const double p90 = detail::percentileSorted (harshVals, 0.90);
            const double side = std::max (belowSum / static_cast<double> (belowCount), aboveSum / static_cast<double> (aboveCount));
            const double jump = std::max (0.0, std::min (p90 - harshMean, worstVal - side));
            res.harshness.measured = true;
            res.harshness.worstFreqHz = worstHz;
            res.harshness.jumpDb = jump;
            res.harshness.detected = (jump >= 6.0);
        }
    }

    // -------------------------------------------------------------------------
    // 6. Actionable Recommendations
    // -------------------------------------------------------------------------
    if (res.clippedSamples > 0 || res.truePeakDb > 0.0)
    {
        res.recommendations.push_back ({
            "headroom",
            "bad",
            "Aegis Ceiling",
            "True peak hits " + detail::formatDb (res.truePeakDb) + " dBTP (" + juce::String (res.clippedSamples)
                + " clipped samples). Engage Aegis Ceiling at -1.0 dBTP and reduce input trim by "
                + detail::formatDb (res.truePeakDb + 1.0, false) + " dB."
        });
    }
    else if (res.truePeakDb > -1.0)
    {
        res.recommendations.push_back ({
            "headroom",
            "warn",
            "Aegis Ceiling",
            "True peak is " + detail::formatDb (res.truePeakDb) + " dBTP (under 1.0 dB headroom). Set Aegis Ceiling to -1.0 dBTP to prevent inter-sample codec clipping."
        });
    }

    if (res.integratedLufs > -70.0 && std::abs (res.integratedLufs - targetLufs) > 2.0)
    {
        const double diff = targetLufs - res.integratedLufs;
        res.recommendations.push_back ({
            "loudness",
            "warn",
            diff > 0.0 ? "Aegis Ceiling" : "Hermes Level",
            "Integrated loudness is " + detail::formatDb (res.integratedLufs, false) + " LUFS vs target "
                + detail::formatDb (targetLufs, false) + " LUFS (" + detail::formatDb (diff)
                + " dB). Adjust master gain or limiter drive by " + detail::formatDb (diff) + " dB."
        });
    }

    if (numChannels >= 2 && (res.stereoCorrelationMean < 0.0 || res.stereoCorrelationMin < -0.2 || res.monoLossDb > 6.0))
    {
        const bool severe = (res.stereoCorrelationMean < 0.0 || res.stereoCorrelationMin < -0.5 || res.monoLossDb > 12.0);
        res.recommendations.push_back ({
            "phase",
            severe ? "bad" : "warn",
            "Castor Pair",
            "Phase cancellation detected (mean correlation " + juce::String (res.stereoCorrelationMean, 2)
                + ", min " + juce::String (res.stereoCorrelationMin, 2) + ", mono loss "
                + detail::formatDb (res.monoLossDb, false) + " dB). Narrow stereo width in Castor Pair or check inverted polarity."
        });
    }

    if (numChannels >= 2 && res.lowEndMonoLossDb > 3.0)
    {
        res.recommendations.push_back ({
            "phase",
            "warn",
            "Castor Pair",
            "Low-end (<150 Hz) loses " + detail::formatDb (res.lowEndMonoLossDb, false)
                + " dB in mono. Set Castor Pair Sub/Bass width to 0% below 150 Hz."
        });
    }

    for (size_t i = 0; i < std::min<size_t> (res.resonanceRings.size(), 3); ++i)
    {
        const auto& ring = res.resonanceRings[i];
        const double cutDb = -std::min (8.0, ring.standOutDb * 0.6);
        res.recommendations.push_back ({
            "resonance",
            "warn",
            "Iris Prism",
            "Narrow resonance at " + juce::String (std::llround (ring.freqHz)) + " Hz (+"
                + detail::formatDb (ring.standOutDb, false) + " dB above neighbours). Cut "
                + detail::formatDb (cutDb) + " dB at " + juce::String (std::llround (ring.freqHz)) + " Hz with Q 7.0."
        });
    }

    if (res.harshness.detected)
    {
        res.recommendations.push_back ({
            "harshness",
            "warn",
            "Iris Prism",
            "Upper-mid harshness spike around " + juce::String (std::llround (res.harshness.worstFreqHz))
                + " Hz (+" + detail::formatDb (res.harshness.jumpDb, false) + " dB jump). Apply a dynamic cut of -2.5 dB at "
                + juce::String (std::llround (res.harshness.worstFreqHz)) + " Hz (Q 3.5)."
        });
    }

    if (hasSpectrum)
    {
        for (const auto& b : res.bands)
        {
            if (b.status == "ok" || b.status == "not_measured")
                continue;
            const double moveDb = -b.deltaDb * 0.65;
            const double centerHz = std::sqrt (b.loHz * std::min (b.hiHz, 0.45 * sampleRate)); // of the part that was measured
            // Past a few dB an equaliser is the wrong tool: the band is empty because no part plays there (or only in the side, which the curve leaves out), or full because a part is too loud.
            constexpr double kMostEqDb = 4.0;
            const juce::String found = b.name + " (" + juce::String (static_cast<int> (b.loHz)) + "-" + juce::String (static_cast<int> (b.hiHz))
                                       + " Hz) is " + detail::formatDb (b.deltaDb) + " dB vs " + res.targetName + ". ";
            res.recommendations.push_back ({
                "tonal_balance",
                b.status,
                "Iris Prism",
                std::abs (moveDb) <= kMostEqDb
                    ? found + "Apply " + detail::formatDb (moveDb) + " dB bell around " + juce::String (std::llround (centerHz)) + " Hz (Q 1.0)."
                    : found + "That is more than EQ should mend: " + (moveDb > 0.0 ? "check first that a part or a sound fills this range in the middle of the stereo image, and its level"
                                                                                  : "check first which track is too loud here, and turn it down")
                          + "; then at most " + detail::formatDb (std::copysign (kMostEqDb, moveDb)) + " dB around " + juce::String (std::llround (centerHz)) + " Hz (Q 1.0)."
            });
        }
    }

    if (res.integratedLufs > -70.0 && res.plrDb < 6.0)
    {
        res.recommendations.push_back ({
            "dynamics",
            "warn",
            "Atlas Span",
            "Low peak-to-loudness ratio (" + detail::formatDb (res.plrDb, false)
                + " dB PLR). Relax bus compression ratio or raise threshold in Atlas Span by +2.0 dB."
        });
    }
    else if (res.lraLu > 14.0)
    {
        res.recommendations.push_back ({
            "dynamics",
            "info",
            "Atlas Span",
            "Wide loudness range (" + detail::formatDb (res.lraLu, false)
                + " LU). Consider gentle glue compression in Atlas Span (2:1, threshold -18 dBFS) for streaming consistency."
        });
    }

    res.spectrumMeasured = hasSpectrum;
    if (! hasSpectrum)
        for (auto& b : res.bands)
            b.status = "not_measured"; // silence is not a perfect match to the target: it was never measured

    return res;
}
} // namespace olympus::analyze
