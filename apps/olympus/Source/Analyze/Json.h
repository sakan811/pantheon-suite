// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The analysis results as JSON, for the server.
#include "Types.h"

#include <cmath>

namespace olympus::analyze
{
inline juce::var AnalysisResult::toVar() const
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("valid", valid);
    root->setProperty ("sample_rate", sampleRate);
    root->setProperty ("num_channels", numChannels);
    root->setProperty ("num_samples", numSamples);
    root->setProperty ("duration_seconds", durationSeconds);
    root->setProperty ("target_name", targetName);
    root->setProperty ("target_lufs", targetLufs);

    {
        auto* loud = new juce::DynamicObject();
        loud->setProperty ("integrated_lufs", integratedLufs);
        loud->setProperty ("short_term_max_lufs", shortTermMaxLufs);
        loud->setProperty ("short_term_min_lufs", shortTermMinLufs);
        loud->setProperty ("lra_lu", lraLu);
        root->setProperty ("loudness", juce::var (loud));
    }

    {
        auto* pk = new juce::DynamicObject();
        pk->setProperty ("true_peak_db", truePeakDb);
        pk->setProperty ("sample_peak_db", samplePeakDb);
        pk->setProperty ("clipped_samples", static_cast<juce::int64> (clippedSamples));
        pk->setProperty ("dc_offset_db", dcOffsetDb);
        pk->setProperty ("rms_db", rmsDb);
        pk->setProperty ("crest_factor_db", crestFactorDb);
        pk->setProperty ("plr_db", plrDb);
        pk->setProperty ("headroom_db", headroomDb);
        pk->setProperty ("low_end_crest_db", lowEndCrestDb);
        root->setProperty ("peaks", juce::var (pk));
    }

    {
        auto* spec = new juce::DynamicObject();
        spec->setProperty ("status", spectrumMeasured ? "ok" : "not_measured");
        spec->setProperty ("rms_distance_db", spectrumMeasured ? juce::var (rmsDistanceDb) : juce::var());
        spec->setProperty ("tilt_db_per_oct", spectrumMeasured ? juce::var (tiltDbPerOct) : juce::var());
        spec->setProperty ("target_tilt_db_per_oct", spectrumMeasured ? juce::var (targetTiltDbPerOct) : juce::var());
        spec->setProperty ("tilt_diff_db_per_oct", spectrumMeasured ? juce::var (tiltDiffDbPerOct) : juce::var());

        juce::Array<juce::var> bandArr;
        for (const auto& b : bands)
        {
            auto* bo = new juce::DynamicObject();
            bo->setProperty ("name", b.name);
            bo->setProperty ("lo_hz", b.loHz);
            bo->setProperty ("hi_hz", b.hiHz);
            bo->setProperty ("measured_db", b.status != "not_measured" ? juce::var (b.measuredDb) : juce::var());
            bo->setProperty ("target_db", b.status != "not_measured" ? juce::var (b.targetDb) : juce::var());
            bo->setProperty ("delta_db", b.status != "not_measured" ? juce::var (b.deltaDb) : juce::var());
            bo->setProperty ("status", b.status);
            bandArr.add (juce::var (bo));
        }
        spec->setProperty ("bands", bandArr);

        juce::Array<juce::var> devArr;
        for (const auto& d : deviations)
        {
            auto* dobj = new juce::DynamicObject();
            dobj->setProperty ("lo_hz", d.loHz);
            dobj->setProperty ("hi_hz", d.hiHz);
            dobj->setProperty ("peak_hz", d.peakHz);
            dobj->setProperty ("delta_db", d.deltaDb);
            dobj->setProperty ("tolerance_db", d.toleranceDb);
            dobj->setProperty ("direction", d.direction);
            devArr.add (juce::var (dobj));
        }
        spec->setProperty ("deviations", devArr);

        juce::Array<juce::var> ringArr;
        for (const auto& r : resonanceRings)
        {
            auto* ro = new juce::DynamicObject();
            ro->setProperty ("freq_hz", r.freqHz);
            ro->setProperty ("stand_out_db", r.standOutDb);
            ro->setProperty ("measured_db", r.measuredDb);
            ringArr.add (juce::var (ro));
        }
        spec->setProperty ("resonance_rings", ringArr);

        auto* ho = new juce::DynamicObject();
        ho->setProperty ("detected", harshness.measured ? juce::var (harshness.detected) : juce::var());
        ho->setProperty ("worst_freq_hz", harshness.measured ? juce::var (harshness.worstFreqHz) : juce::var());
        ho->setProperty ("jump_db", harshness.measured ? juce::var (harshness.jumpDb) : juce::var());
        spec->setProperty ("harshness", juce::var (ho));

        root->setProperty ("spectrum", juce::var (spec));
    }

    {
        auto* st = new juce::DynamicObject();
        st->setProperty ("correlation_mean", stereoCorrelationMean);
        st->setProperty ("correlation_min", stereoCorrelationMin);
        st->setProperty ("lr_balance_db", lrBalanceDb);
        st->setProperty ("mono_loss_db", monoLossDb);
        st->setProperty ("low_end_mono_loss_db", lowEndMonoLossDb);

        auto* bc = new juce::DynamicObject();
        for (int b = 0; b < pdsp::bands::kCount; ++b)
            bc->setProperty (pdsp::bands::kBands[static_cast<size_t> (b)].name,
                             bands[static_cast<size_t> (b)].status != "not_measured" ? juce::var (bandCorrelation[static_cast<size_t> (b)]) : juce::var());
        st->setProperty ("band_correlation", juce::var (bc));
        root->setProperty ("stereo", juce::var (st));
    }

    {
        juce::Array<juce::var> recArr;
        for (const auto& r : recommendations)
        {
            auto* ro = new juce::DynamicObject();
            ro->setProperty ("category", r.category);
            ro->setProperty ("severity", r.severity);
            ro->setProperty ("plugin", r.plugin);
            ro->setProperty ("action", r.action);
            recArr.add (juce::var (ro));
        }
        root->setProperty ("recommendations", recArr);
    }

    return juce::var (root);
}

inline juce::var AnalysisResult::curveVar() const
{
    juce::Array<juce::var> rows;
    const auto oneDecimal = [] (double v) { return std::round (v * 10.0) / 10.0; };
    if (spectrumMeasured)
        for (size_t i = 0; i < bandFreqsHz.size() && bandFreqsHz[i] <= std::min (20000.0, 0.45 * sampleRate); ++i) // above it nothing was measured (Buffer.h)
            rows.add (juce::Array<juce::var> { std::round (bandFreqsHz[i]), oneDecimal (measuredDb[i]), oneDecimal (targetDb[i]) });
    return rows;
}

inline juce::var MaskingResult::toVar() const
{
    auto* root = new juce::DynamicObject();

    juce::Array<juce::var> trackArr;
    for (const auto& t : tracks)
    {
        auto* to = new juce::DynamicObject();
        to->setProperty ("name", t.name);
        to->setProperty ("integrated_lufs", t.integratedLufs);
        to->setProperty ("true_peak_db", t.truePeakDb);
        to->setProperty ("crest_factor_db", t.crestFactorDb);
        to->setProperty ("dominant_band", t.dominantBand);
        to->setProperty ("sub80_ratio", t.sub80Ratio);
        trackArr.add (juce::var (to));
    }
    root->setProperty ("tracks", trackArr);

    juce::Array<juce::var> confArr;
    for (const auto& c : conflicts)
    {
        auto* co = new juce::DynamicObject();
        co->setProperty ("track_a", c.trackA);
        co->setProperty ("track_b", c.trackB);
        co->setProperty ("band", c.band);
        juce::Array<juce::var> rangeArr;
        rangeArr.add (c.loHz);
        rangeArr.add (c.hiHz);
        co->setProperty ("freq_range_hz", rangeArr);
        co->setProperty ("overlap_db", c.overlapDb);
        co->setProperty ("suggestion", c.suggestion);
        confArr.add (juce::var (co));
    }
    root->setProperty ("conflicts", confArr);

    return juce::var (root);
}
} // namespace olympus::analyze
