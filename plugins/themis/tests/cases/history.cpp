// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks the frame and spectrum history, the fundamental and the spectrogram.
#include "../support.h"

TEST_FILE (history)

// ---- energy history + fundamental ------------------------------------------------------------
TEST (frame_history_keeps_the_newest_frames_in_order)
{
    FrameHistory h;
    FrameStats out[8];
    CHECK (h.copyRecent (out, 8) == 0);
    for (int i = 0; i < FrameHistory::kCapacity + 5; ++i)
    {
        FrameStats s;
        s.f0Hz = static_cast<float> (i);
        s.energy (Signal::stereo, 2) = static_cast<float> (-i);
        h.push (s);
    }
    CHECK (h.sequence() == static_cast<uint64_t> (FrameHistory::kCapacity + 5));
    CHECK (h.copyRecent (out, 8) == 8);
    for (int i = 0; i < 8; ++i)
    {
        CHECK_NEAR (out[i].f0Hz, FrameHistory::kCapacity + 5 - 8 + i, 0.0);
        CHECK_NEAR (out[i].energy (Signal::stereo, 2), -(FrameHistory::kCapacity + 5 - 8 + i), 0.0);
    }
    std::vector<FrameStats> all (FrameHistory::kCapacity + 50);
    CHECK (h.copyRecent (all.data(), static_cast<int> (all.size())) == FrameHistory::kCapacity);
    h.clear();
    CHECK (h.copyRecent (out, 8) == 0 && h.sequence() == 0);
}

// Spectrum of a mono signal as the analyzer sees it: Hann window, power normalised, FFT length 16384.
struct Spectrum
{
    std::vector<float> power;
    double binHz;
    double msScale;
};

static Spectrum spectrumOf (const std::vector<float>& x, double fs, size_t offset = 0)
{
    constexpr int n = 16384;
    std::vector<float> frame (n);
    double w2 = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2.0 * kPi * i / n);
        frame[static_cast<size_t> (i)] = x[offset + static_cast<size_t> (i)] * static_cast<float> (w);
        w2 += w * w;
    }
    Spectrum s;
    s.power.resize (n / 2 + 1);
    RealFFT fft (n);
    fft.powerSpectrum (frame.data(), s.power.data(), static_cast<float> (1.0 / w2));
    s.binHz = fs / n;
    s.msScale = 2.0 / n;
    return s;
}

static FundamentalEstimate estimate (const std::vector<float>& x, double fs = 48000.0)
{
    const auto s = spectrumOf (x, fs);
    return estimateFundamental (s.power.data(), static_cast<int> (s.power.size()), s.binHz, s.msScale);
}

static std::vector<float> mixOf (std::initializer_list<std::vector<float>> parts)
{
    std::vector<float> out (parts.begin()->size(), 0.0f);
    for (const auto& p : parts)
        for (size_t i = 0; i < out.size(); ++i)
            out[i] += p[i];
    return out;
}

TEST (fundamental_level_and_pitch_of_a_pure_tone)
{
    const double fs = 48000;
    for (double hz : { 38.0, 55.0, 97.3, 200.0 })
    {
        const auto e = estimate (sine (fs, hz, -12.0, 0.5));
        CHECK (e.found);
        CHECK_NEAR (e.hz, hz, 0.6);
        CHECK_NEAR (e.fundamentalDb, -12.0 - 3.01, 0.3); // mean square of a sine is half its squared amplitude
        CHECK (e.harmonicsDb <= kHistoryFloorDb + 1.0f);
    }
}

TEST (fundamental_is_measured_against_its_harmonics)
{
    const double fs = 48000;
    // Saw-like bass: harmonics 2 and 3 at -6 and -12 dB relative to the fundamental.
    const auto strong = mixOf ({ sine (fs, 55, -10, 0.5), sine (fs, 110, -16, 0.5), sine (fs, 165, -22, 0.5) });
    auto e = estimate (strong);
    CHECK (e.found);
    CHECK_NEAR (e.hz, 55.0, 0.6);
    CHECK_NEAR (e.fundamentalDb - e.harmonicsDb, 10.0 * std::log10 (1.0 / (std::pow (10.0, -0.6) + std::pow (10.0, -1.2))), 0.4);
    CHECK (fundamental::balanceOf (e.fundamentalDb - e.harmonicsDb) == fundamental::Balance::balanced);

    // A bass whose fundamental sits 15 dB under its first harmonic is still tracked from the fundamental, not the harmonic.
    const auto weak = mixOf ({ sine (fs, 60, -33, 0.5), sine (fs, 120, -18, 0.5), sine (fs, 180, -21, 0.5) });
    e = estimate (weak);
    CHECK (e.found);
    CHECK_NEAR (e.hz, 60.0, 0.6);
    CHECK_NEAR (e.fundamentalDb - e.harmonicsDb, -15.0 - 10.0 * std::log10 (1.0 + std::pow (10.0, -0.3)), 0.4);
    CHECK (fundamental::balanceOf (e.fundamentalDb - e.harmonicsDb) == fundamental::Balance::harmonicRich);

    CHECK (fundamental::balanceOf (e.fundamentalDb - (e.fundamentalDb - 20.0f)) == fundamental::Balance::subHeavy);
}

TEST (fundamental_is_not_reported_for_noise_or_silence)
{
    const double fs = 48000;
    for (unsigned seed = 1; seed <= 6; ++seed)
    {
        CHECK (!estimate (whiteNoise (16384, seed, 0.1f)).found);
        CHECK (!estimate (pinkNoise (16384, seed, 0.25f)).found);
    }
    CHECK (!estimate (sine (fs, 55, -95.0, 0.5)).found);          // too quiet
    CHECK (!estimate (sine (fs, 700, -10.0, 0.5)).found);         // outside the bass range
    CHECK (!estimate (std::vector<float> (16384, 0.0f)).found);
}

TEST (analyzer_records_energy_per_range_and_silence)
{
    const double fs = 48000;
    TonalAnalyzer a;
    a.prepare (fs);
    const auto tone = sine (fs, 2000, -20.0, 5.0);
    a.process (tone.data(), tone.data(), static_cast<int> (tone.size()));
    const std::vector<float> silence (static_cast<size_t> (fs * 2), 0.0f);
    a.process (silence.data(), silence.data(), static_cast<int> (silence.size()));

    const auto& h = a.history();
    CHECK_NEAR (h.framePeriodSeconds(), 4096.0 / fs, 1.0e-9);
    std::vector<FrameStats> frames (FrameHistory::kCapacity);
    const int n = h.copyRecent (frames.data(), FrameHistory::kCapacity);
    CHECK (n > 40);
    const auto& mid = frames[static_cast<size_t> (n / 4)]; // well inside the tone
    CHECK_NEAR (mid.energy (Signal::stereo, 2), -20.0 - 3.01, 1.0);        // HIGH-MID holds the tone: mean square of a -20 dB sine
    CHECK (mid.energy (Signal::stereo, 0) < -70.0f && mid.energy (Signal::stereo, 1) < -70.0f && mid.energy (Signal::stereo, 3) < -70.0f);
    CHECK (mid.f0Hz == 0.0f);
    CHECK_NEAR (frames[static_cast<size_t> (n - 1)].energy (Signal::stereo, 2), kHistoryFloorDb, 1.0e-6); // digital silence
    // Level independence of the curve does not touch the absolute energy history: a quieter tone reads lower.
    TonalAnalyzer q;
    q.prepare (fs);
    const auto quiet = sine (fs, 2000, -40.0, 3.0);
    q.process (quiet.data(), quiet.data(), static_cast<int> (quiet.size()));
    std::vector<FrameStats> qf (FrameHistory::kCapacity);
    const int qn = q.history().copyRecent (qf.data(), FrameHistory::kCapacity);
    CHECK (qn > 10);
    CHECK_NEAR (qf[static_cast<size_t> (qn - 1)].energy (Signal::stereo, 2), -43.01, 1.0);

    a.requestReset();
    a.process (silence.data(), silence.data(), 4096);
    CHECK (a.history().sequence() <= 1);
}

TEST (spectrum_history_keeps_the_newest_frames_in_order)
{
    SpectrumHistory h;
    BandLevels out[8];
    CHECK (h.copyRecent (out, 8) == 0);
    for (int i = 0; i < SpectrumHistory::kCapacity + 5; ++i)
    {
        BandLevels b;
        b.fill (static_cast<float> (-i));
        b[7] = static_cast<float> (i);
        h.push (b);
    }
    CHECK (h.sequence() == static_cast<uint64_t> (SpectrumHistory::kCapacity + 5));
    CHECK (h.copyRecent (out, 8) == 8);
    for (int i = 0; i < 8; ++i)
    {
        const int expected = SpectrumHistory::kCapacity + 5 - 8 + i;
        CHECK_NEAR (out[i][0], -expected, 0.0);
        CHECK_NEAR (out[i][7], expected, 0.0);
        CHECK_NEAR (out[i][BandGrid::kNum - 1], -expected, 0.0);
    }
    h.clear();
    CHECK (h.copyRecent (out, 8) == 0 && h.sequence() == 0);
}

TEST (analyzer_publishes_the_level_of_every_band_for_the_spectrogram)
{
    const double fs = 48000;
    TonalAnalyzer a;
    a.prepare (fs);
    const auto tone = sine (fs, 2000, -20.0, 5.0);
    a.process (tone.data(), tone.data(), static_cast<int> (tone.size()));
    const std::vector<float> silence (static_cast<size_t> (fs * 2), 0.0f);
    a.process (silence.data(), silence.data(), static_cast<int> (silence.size()));

    CHECK_NEAR (a.spectrum().framePeriodSeconds(), a.history().framePeriodSeconds(), 1.0e-12);
    CHECK (a.spectrum().sequence() == a.history().sequence()); // one column per history frame
    std::vector<BandLevels> frames (SpectrumHistory::kCapacity);
    const int n = a.spectrum().copyRecent (frames.data(), SpectrumHistory::kCapacity);
    CHECK (n > 40);
    const auto& inTone = frames[static_cast<size_t> (n / 4)];
    const int band = static_cast<int> (std::lround (BandGrid::indexForHz (2000.0)));
    CHECK_NEAR (inTone[static_cast<size_t> (band)], -20.0 - 3.01, 1.0); // the mean-square level of the sine, as the history's range energy reads it
    for (int b = 0; b < BandGrid::kNum; ++b)
        if (std::abs (b - band) >= 3 && BandGrid::centreHz (b) < fs * 0.45)
            CHECK (inTone[static_cast<size_t> (b)] < inTone[static_cast<size_t> (band)] - 30.0f);
    for (const float v : frames[static_cast<size_t> (n - 1)]) // digital silence
        CHECK_NEAR (v, kHistoryFloorDb, 1.0e-6);

    a.requestReset();
    a.process (silence.data(), silence.data(), 4096);
    CHECK (a.spectrum().sequence() <= 1);
}

TEST (spectrogram_finds_the_sharpest_burst_and_ignores_the_noise_floor)
{
    constexpr int n = 100;
    std::vector<BandLevels> frames (n);
    for (auto& f : frames)
        f.fill (-60.0f);
    for (auto& f : frames)
        f[10] = -20.0f; // a loud, steady band
    for (auto& f : frames)
        f[50] = -118.0f; // a band at the noise floor...
    frames[40][50] = -80.0f; // ...with a huge relative jump: not worth reporting
    frames[70][30] = -45.0f; // a 15 dB burst in an ordinary band
    frames[80][20] = -52.0f; // a smaller one
    const auto r = spectro::analyseBursts (frames.data(), n, 20000.0);
    CHECK (r.have && r.band == 30 && r.framesAgo == n - 1 - 70);
    CHECK_NEAR (r.excessDb, 15.0, 1.0e-4);
    CHECK_NEAR (r.usualDb, -60.0, 1.0e-4);
    CHECK_NEAR (r.levelDb, -45.0, 1.0e-4);

    // Bands the sample rate cannot carry are left out; so is a window that is too short, or silent.
    CHECK (spectro::analyseBursts (frames.data(), n, BandGrid::centreHz (29)).band != 30);
    CHECK (!spectro::analyseBursts (frames.data(), spectro::kMinFrames - 1, 20000.0).have);
    for (auto& f : frames)
        f.fill (kHistoryFloorDb);
    CHECK (!spectro::analyseBursts (frames.data(), n, 20000.0).have);
}

TEST (spectrogram_brightness_follows_the_tilted_level)
{
    // The tilt makes the same level brighter higher up, by 4.5 dB per octave around 1 kHz.
    const float a = spectro::brightness (-70.0f, 1000.0), b = spectro::brightness (-70.0f, 2000.0);
    CHECK_NEAR ((b - a) * spectro::kRangeDb, spectro::kTiltDbPerOctave, 1.0e-3);
    CHECK (spectro::brightness (kHistoryFloorDb, 1000.0) == 0.0f);
    CHECK (spectro::brightness (0.0f, 1000.0) == 1.0f && spectro::brightness (-200.0f + 1.0f, 1000.0) == 0.0f);
}

TEST (analyzer_tracks_a_bass_fundamental_over_time)
{
    const double fs = 48000;
    TonalAnalyzer a;
    a.prepare (fs);
    // 3 s of a 50 Hz bass with two harmonics, then 3 s of a 70 Hz one.
    const auto first = mixOf ({ sine (fs, 50, -14, 3.0), sine (fs, 100, -20, 3.0), sine (fs, 150, -26, 3.0) });
    const auto second = mixOf ({ sine (fs, 70, -14, 3.0), sine (fs, 140, -20, 3.0), sine (fs, 210, -26, 3.0) });
    a.process (first.data(), first.data(), static_cast<int> (first.size()));
    a.process (second.data(), second.data(), static_cast<int> (second.size()));
    std::vector<FrameStats> frames (FrameHistory::kCapacity);
    const int n = a.history().copyRecent (frames.data(), FrameHistory::kCapacity);
    CHECK (n > 60);
    const auto& early = frames[static_cast<size_t> (n / 4)];
    const auto& late = frames[static_cast<size_t> (n - 3)];
    CHECK_NEAR (early.f0Hz, 50.0, 0.7);
    CHECK_NEAR (late.f0Hz, 70.0, 0.7);
    CHECK_NEAR (early.fundamentalDb, -14.0 - 3.01, 0.5);
    CHECK_NEAR (early.fundamentalDb - early.harmonicsDb, 10.0 * std::log10 (1.0 / (std::pow (10.0, -0.6) + std::pow (10.0, -1.2))), 0.5);
    CHECK (late.energy (Signal::stereo, 0) > late.energy (Signal::stereo, 3)); // the energy sits in the LOW range
}
