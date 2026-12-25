// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks the clip meter, DC offset and the peaks the history carries.
#include "../support.h"

TEST_FILE (clipping)

// ---- clipping ---------------------------------------------------------------------------------
static ClipWindow clipOf (const std::vector<float>& l, const std::vector<float>& r, int block = 512)
{
    ClipMeter m;
    m.prepare();
    ClipWindow total;
    for (size_t pos = 0; pos < l.size(); pos += static_cast<size_t> (block))
    {
        const int n = static_cast<int> (std::min<size_t> (static_cast<size_t> (block), l.size() - pos));
        m.process (l.data() + pos, r.data() + pos, n);
        const auto w = m.take();
        total.samplePeak = std::max (total.samplePeak, w.samplePeak);
        total.truePeak = std::max (total.truePeak, w.truePeak);
        total.clipEvents += w.clipEvents;
        total.clipSamples += w.clipSamples;
        total.overSamples += w.overSamples;
    }
    return total;
}

TEST (clip_meter_ignores_clean_audio_and_finds_hard_clipping)
{
    const double fs = 48000;
    const auto clean = sine (fs, 997, -3.0, 2.0);
    const auto w0 = clipOf (clean, clean);
    CHECK (w0.clipEvents == 0 && w0.overSamples == 0);
    CHECK_NEAR (linToDb (w0.samplePeak), -3.0, 0.05);

    // The same tone driven 6 dB into a hard clipper at -1 dBFS: flat tops at a ceiling that is not 0 dBFS.
    const float ceiling = dbToLin (-1.0f);
    auto hot = sine (fs, 997, 3.0, 2.0);
    for (auto& x : hot)
        x = std::clamp (x, -ceiling, ceiling);
    const auto w1 = clipOf (hot, hot);
    // 2 s of a 997 Hz tone: 1994 cycles with two flat tops each, in both channels.
    CHECK (w1.clipEvents > 7500 && w1.clipEvents < 8500);
    CHECK (w1.clipSamples >= w1.clipEvents * ClipMeter::kMinRun);
    CHECK (w1.overSamples == 0); // not over 0 dBFS, just clipped
    CHECK_NEAR (linToDb (w1.samplePeak), -1.0, 0.01);

    // Clipping only one channel is found in that channel.
    const auto w2 = clipOf (hot, clean);
    CHECK (w2.clipEvents > 3500 && w2.clipEvents < 4500);
}

TEST (clip_meter_ignores_non_finite_samples)
{
    // A glitched buffer (NaN, +/-inf) is not clipping and must not pin the peak at +inf for the rest of the session.
    const double fs = 48000;
    auto tone = sine (fs, 997, -6.0, 1.0);
    tone[1000] = std::nanf ("");
    tone[2000] = std::numeric_limits<float>::infinity();
    tone[3000] = -std::numeric_limits<float>::infinity();
    const auto w = clipOf (tone, tone);
    CHECK (std::isfinite (w.samplePeak) && std::isfinite (w.truePeak));
    CHECK_NEAR (linToDb (w.samplePeak), -6.0, 0.05);
    CHECK (w.overSamples == 0 && w.clipEvents == 0);
}

TEST (clip_meter_counts_overs_and_inter_sample_peaks)
{
    const double fs = 48000;
    // fs/4 sine at 45 degrees: every sample is +/-0.7071 but the waveform peaks at 1.0.
    const auto s = sine (fs, 12000, 0.0, 0.2, kPi / 4.0);
    const auto w = clipOf (s, s);
    CHECK_NEAR (linToDb (w.samplePeak), -3.0, 0.05);
    CHECK (linToDb (w.truePeak) > -0.5f && linToDb (w.truePeak) < 0.5f);
    CHECK (w.overSamples == 0 && w.clipEvents == 0);

    // A few samples above full scale.
    auto over = sine (fs, 100, -6.0, 0.1);
    over[1000] = 1.2f;
    over[1001] = -1.0f;
    const auto wo = clipOf (over, over);
    CHECK (wo.overSamples == 4); // two samples in each channel
}

TEST (clip_meter_does_not_mistake_a_quantised_bass_sine_for_clipping)
{
    // A loud 35 Hz sine stored with 16 bits has several equal samples at each crest, but reaches them smoothly.
    const double fs = 48000;
    auto bass = sine (fs, 35, -1.0, 2.0);
    for (auto& x : bass)
        x = std::round (x * 32768.0f) / 32768.0f;
    const auto w = clipOf (bass, bass);
    CHECK (w.clipEvents == 0);
}

TEST (clip_meter_finds_a_plateau_that_spans_blocks_and_ignores_quiet_ones)
{
    const double fs = 48000;
    std::vector<float> x (4096, 0.0f);
    for (size_t i = 0; i < 2000; ++i)
        x[i] = 0.3f * static_cast<float> (std::sin (0.05 * static_cast<double> (i)));
    for (size_t i = 2000; i < 2010; ++i) // ten equal samples at 0.9, split by the 2005 block boundary below
        x[i] = 0.9f;
    for (size_t i = 3000; i < 3010; ++i) // a plateau, but only at 0.2: silence-level, not clipping
        x[i] = 0.2f;
    ClipMeter m;
    m.prepare();
    m.process (x.data(), x.data(), 2005);
    m.process (x.data() + 2005, x.data() + 2005, 4096 - 2005);
    const auto w = m.take();
    CHECK (w.clipEvents == 2); // one per channel
    CHECK (w.clipSamples == 20);
    (void) fs;
}

TEST (dc_offset_is_measured_and_advised)
{
    const double fs = 48000;
    const double seconds = history::dc::kMinSeconds;
    // A healthy signal, however low and loud: a full-scale 20 Hz tone cut off at its worst moment (half a cycle left over).
    auto tone = sine (fs, 20.0, seconds + 0.025, 1.0);
    ClipMeter m;
    m.prepare();
    m.process (tone.data(), tone.data(), static_cast<int> (tone.size()));
    CHECK (m.totals().dcOffsetDb() < history::dc::kWarnDb);
    CHECK (history::dc::level (m.totals().dcOffsetDb()) == Level::good);

    // The same with 1 % of full scale added to the left and -0.2 % to the right, in blocks, with a NaN on the way.
    auto left = tone, right = tone;
    for (auto& x : left) x = 0.5f * x + 0.01f;
    for (auto& x : right) x = 0.5f * x - 0.002f;
    right[1000] = std::numeric_limits<float>::quiet_NaN();
    m.requestReset();
    for (size_t i = 0; i < left.size(); i += 480)
        m.process (left.data() + i, right.data() + i, static_cast<int> (std::min<size_t> (480, left.size() - i)));
    const auto t = m.totals();
    CHECK_NEAR (t.dcLeft, 0.01, 0.0005);
    CHECK_NEAR (t.dcRight, -0.002, 0.0005);
    CHECK_NEAR (t.dcOffsetDb(), -40.0, 0.4);

    // The plan: nothing for the healthy tone or before the mean has settled, one item naming the channel and the amount after.
    const auto hasItem = [] (const MasterAdvice& a) {
        return std::any_of (a.items.begin(), a.items.end(), [] (const Advice& i) { return i.topic == Topic::dcOffset; });
    };
    MasterInputs in;
    in.clip = t;
    in.analysedSeconds = seconds - 1.0;
    CHECK (!hasItem (advise (in)));
    in.analysedSeconds = seconds;
    const auto plan = advise (in);
    CHECK (hasItem (plan));
    for (const auto& i : plan.items)
        if (i.topic == Topic::dcOffset)
        {
            CHECK (i.level == Level::bad);
            CHECK (i.headline.find ("left") != std::string::npos && i.headline.find ("1.00 %") != std::string::npos && i.headline.find ("above") != std::string::npos);
        }
    in.clip.dcLeft = 0.0f; // the right channel alone: -54 dBFS, a warning
    const auto rightOnly = advise (in);
    for (const auto& i : rightOnly.items)
        if (i.topic == Topic::dcOffset)
            CHECK (i.level == Level::warn && i.headline.find ("right") != std::string::npos && i.headline.find ("below") != std::string::npos);
    CHECK (hasItem (rightOnly));
    in.clip.dcRight = 0.0005f; // -66 dBFS: not worth an item
    CHECK (!hasItem (advise (in)));
}

TEST (clip_meter_totals_accumulate_and_reset)
{
    const double fs = 48000;
    auto hot = sine (fs, 997, 3.0, 0.5);
    for (auto& x : hot)
        x = std::clamp (x, -0.9f, 0.9f);
    ClipMeter m;
    m.prepare();
    CHECK (!m.totals().have);
    m.process (hot.data(), hot.data(), static_cast<int> (hot.size()));
    auto t = m.totals();
    CHECK (t.have && t.clipEvents > 500 && t.clipSamples > t.clipEvents);
    CHECK_NEAR (t.samplePeakDb, -0.915, 0.02);
    CHECK (history::clip::level (t.truePeakDb, t.clipEvents, t.overSamples) == Level::bad);
    m.take();
    m.requestReset();
    CHECK (!m.totals().have); // a pending reset reads as "no data" even before audio arrives
    m.process (hot.data(), hot.data(), 16);
    CHECK (m.totals().have && m.totals().clipEvents == 0);
}

TEST (clip_meter_reports_each_channels_true_peak_and_reset_clears_them)
{
    const double fs = 48000;
    const int n = 4800;
    std::vector<float> loud (n), quiet (n);
    for (int i = 0; i < n; ++i)
    {
        const double x = std::sin (2.0 * 3.14159265358979 * 997.0 * i / fs);
        loud[static_cast<size_t> (i)] = static_cast<float> (0.5 * x);  // -6 dBFS
        quiet[static_cast<size_t> (i)] = static_cast<float> (0.1 * x); // -20 dBFS
    }
    ClipMeter m;
    m.prepare();
    m.process (loud.data(), quiet.data(), n); // left is the louder channel
    auto t = m.totals();
    CHECK (t.have);
    CHECK_NEAR (t.truePeakLeftDb, -6.0, 0.1);
    CHECK_NEAR (t.truePeakRightDb, -20.0, 0.1);
    CHECK (t.truePeakLeftDb > t.truePeakRightDb);
    CHECK_NEAR (t.truePeakDb, std::max (t.truePeakLeftDb, t.truePeakRightDb), 1e-4);
    m.requestReset();
    m.process (quiet.data(), loud.data(), n); // now the right channel is the louder one
    t = m.totals();
    CHECK (t.truePeakRightDb > t.truePeakLeftDb);
    CHECK_NEAR (t.truePeakDb, t.truePeakRightDb, 1e-4);
    m.requestReset();
    m.process (quiet.data(), quiet.data(), 16);
    t = m.totals();
    CHECK (t.have && t.truePeakLeftDb < -19.0f && t.truePeakRightDb < -19.0f); // the reset cleared the louder channel's peak
    m.requestReset();
    CHECK (!m.totals().have);
}

TEST (clip_verdict_follows_the_true_peak_and_any_clip)
{
    using history::clip::level;
    CHECK (level (-3.0f, 0, 0) == Level::good);
    CHECK (level (-0.5f, 0, 0) == Level::warn);
    CHECK (level (0.4f, 0, 0) == Level::bad);
    CHECK (level (-6.0f, 1, 0) == Level::bad);
    CHECK (level (-6.0f, 0, 1) == Level::bad);
}

TEST (analyzer_history_carries_peaks_and_clips)
{
    const double fs = 48000;
    TonalAnalyzer a;
    a.prepare (fs);
    const auto quiet = sine (fs, 500, -20.0, 3.0);
    auto hot = sine (fs, 500, 6.0, 3.0);
    for (auto& x : hot)
        x = std::clamp (x, -0.95f, 0.95f);
    a.process (quiet.data(), quiet.data(), static_cast<int> (quiet.size()));
    a.process (hot.data(), hot.data(), static_cast<int> (hot.size()));
    std::vector<FrameStats> frames (FrameHistory::kCapacity);
    const int n = a.history().copyRecent (frames.data(), FrameHistory::kCapacity);
    CHECK (n > 60);
    const auto& early = frames[static_cast<size_t> (n / 4)];
    const auto& late = frames[static_cast<size_t> (n - 4)];
    CHECK (!early.clipped() && early.samplePeakDb < -19.0f && early.samplePeakDb > -21.0f);
    CHECK (late.clipped() && late.clipEvents > 10.0f);
    CHECK_NEAR (late.samplePeakDb, -0.446, 0.02);
    CHECK (late.truePeakDb >= late.samplePeakDb);
    const auto report = history::analysePeaks (frames.data(), n);
    CHECK (report.have && report.level == Level::bad && report.clippedFrames > 20 && report.clippedFrames < n / 2 + 8);
    const auto totals = a.clipTotals();
    CHECK (totals.have && totals.clipEvents > 0);
    a.requestReset();
    CHECK (!a.clipTotals().have);

    // Offline analysis (learning from files) skips clip detection.
    TonalAnalyzer offline;
    offline.prepareOffline (fs);
    offline.process (hot.data(), hot.data(), static_cast<int> (hot.size()));
    CHECK (!offline.clipTotals().have);
}
