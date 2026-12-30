// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// What the analysis takes and answers: targets, bands, resonances, recommendations and masking conflicts.
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <pantheon/dsp/BandGrid.h>
#include <pantheon/dsp/MusicBands.h>

#include <array>
#include <vector>

namespace olympus::analyze
{
inline constexpr int kNumSpectrumBands = pdsp::BandGrid::kNum;

struct TargetProfile
{
    juce::String name { "modern_pop" };
    std::array<double, kNumSpectrumBands> targetDb {};
    std::array<double, kNumSpectrumBands> toleranceDb {};
};

struct BandBalance
{
    juce::String name;
    double loHz = 0.0;
    double hiHz = 0.0;
    double measuredDb = 0.0;
    double targetDb = 0.0;
    double deltaDb = 0.0;
    juce::String status { "ok" };
};

struct SpectralDeviation
{
    double loHz = 0.0;
    double hiHz = 0.0;
    double peakHz = 0.0;
    double deltaDb = 0.0;
    double toleranceDb = 0.0;
    juce::String direction;
};

struct ResonanceRing
{
    double freqHz = 0.0;
    double standOutDb = 0.0;
    double measuredDb = 0.0;
};

struct HarshnessInfo
{
    bool measured = false; // the file's rate reaches 4 to 10 kHz and half an octave above
    bool detected = false;
    double worstFreqHz = 0.0;
    double jumpDb = 0.0;
};

struct Recommendation
{
    juce::String category;
    juce::String severity;
    juce::String plugin;
    juce::String action;
};

struct AnalysisResult
{
    bool valid = false;
    double sampleRate = 0.0;
    int numChannels = 0;
    int numSamples = 0;
    double durationSeconds = 0.0;
    juce::String targetName { "modern_pop" };
    double targetLufs = -14.0;

    // Loudness & Dynamics (ITU-R BS.1770-4)
    double integratedLufs = -120.0;
    double shortTermMaxLufs = -120.0;
    double shortTermMinLufs = -120.0;
    double lraLu = 0.0;

    // Peaks, Headroom & DC
    double truePeakDb = -120.0;
    double samplePeakDb = -120.0;
    int64_t clippedSamples = 0;
    double dcOffsetDb = -120.0;
    double rmsDb = -120.0;
    double crestFactorDb = 0.0;
    double plrDb = 0.0;
    double headroomDb = 120.0;
    double lowEndCrestDb = 0.0;

    // 1/6-Octave Spectrum & Tonal Balance
    std::array<double, kNumSpectrumBands> bandFreqsHz {};
    std::array<double, kNumSpectrumBands> measuredDb {};
    std::array<double, kNumSpectrumBands> targetDb {};
    double rmsDistanceDb = 0.0;
    double tiltDbPerOct = 0.0;
    double targetTiltDbPerOct = 0.0;
    double tiltDiffDbPerOct = 0.0;
    bool spectrumMeasured = false; // no frame rose above the noise floor: the spectrum numbers are then not measurements, and say so
    std::array<BandBalance, pdsp::bands::kCount> bands {};
    std::vector<SpectralDeviation> deviations;
    std::vector<ResonanceRing> resonanceRings;
    HarshnessInfo harshness;

    // Stereo, Phase & Mono Compatibility
    double stereoCorrelationMean = 1.0;
    double stereoCorrelationMin = 1.0;
    double lrBalanceDb = 0.0;
    double monoLossDb = 0.0;
    double lowEndMonoLossDb = 0.0;
    std::array<double, pdsp::bands::kCount> bandCorrelation { 1.0, 1.0, 1.0, 1.0, 1.0, 1.0 };

    std::vector<Recommendation> recommendations;

    juce::var toVar() const;
    juce::var curveVar() const;   // the whole 1/6-octave spectrum beside its target: [[hz, measured_db, target_db], ...]
};

struct TrackAudio
{
    juce::String name;
    juce::AudioBuffer<float> audio;
};

struct TrackSummary
{
    juce::String name;
    double integratedLufs = -120.0;
    double truePeakDb = -120.0;
    double crestFactorDb = 0.0;
    juce::String dominantBand { "Midrange" };
    double sub80Ratio = 0.0;
};

struct MaskingConflict
{
    juce::String trackA;
    juce::String trackB;
    juce::String band;
    double loHz = 0.0;
    double hiHz = 0.0;
    double overlapDb = 0.0;
    juce::String suggestion;
};

struct MaskingResult
{
    std::vector<TrackSummary> tracks;
    std::vector<MaskingConflict> conflicts;

    juce::var toVar() const;
};
} // namespace olympus::analyze
