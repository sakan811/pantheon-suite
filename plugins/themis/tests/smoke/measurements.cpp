// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks what the processor measures: the stereo scope, the mono fold, the phase check, the history and the clip meter.
#include "support.h"

void stereoScope (Smoke& smoke)
{
    ThemisProcessor& proc = smoke.proc;
    const double fs = smoke.fs;

    std::printf ("[1b] stereo scope: correlation follows the channel coherence, level does not matter\n");
    {
        const auto& scope = proc.stereoScope();
        runAudio (proc, 3.0, fs, 512, 0.5f, 1, 0.0f);
        CHECK (scope.hasData());
        std::printf("    independent channels: correlation %.2f\n", scope.correlation());
        CHECK (std::abs (scope.correlation()) < 0.25f);
        runAudio (proc, 3.0, fs, 512, 0.5f, 1, 1.0f);
        CHECK (scope.correlation() > 0.99f);
        runAudio (proc, 3.0, fs, 512, 0.0005f, 1, 1.0f); // 60 dB quieter
        CHECK (scope.correlation() > 0.99f);
        float l[64], r[64];
        CHECK (scope.copyRecent (l, r, 64) == 64);
        CHECK (std::abs (l[63] - r[63]) < 1.0e-6f);
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
    }
}

void monoFold (Smoke& smoke)
{
    ThemisProcessor& proc = smoke.proc;
    const double fs = smoke.fs;

    std::printf ("[1c] mono fold + device preview: reads the analysis, nothing touches the audio\n");
    {
        themis::BandArray fold {};
        const auto at = [&] (double hz) { return fold[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (hz)))]; };
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
        CHECK (!proc.readMonoFold (fold), "reset should clear the mono fold");

        runAudio (proc, 8.0, fs, 512, 0.5f, 1, 0.0f);
        settle();
        CHECK (proc.readMonoFold (fold));
        std::printf ("    independent channels: mono fold %.2f dB @100, %.2f dB @4k\n", at (100), at (4000));
        CHECK (std::abs (at (100) + 3.0f) < 1.5f && std::abs (at (4000) + 3.0f) < 1.5f);

        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle(); // the reset is applied by the worker; audio pushed before that would be discarded
        runAudio (proc, 8.0, fs, 512, 0.5f, 1, 1.0f);
        settle();
        CHECK (proc.readMonoFold (fold));
        CHECK (std::abs (at (100)) < 0.5f && std::abs (at (4000)) < 0.5f);

        auto* dev = proc.apvts.getParameter (params::device);
        CHECK (proc.activeDevice() == nullptr, "Translate to starts at Off"); // the default
        dev->setValueNotifyingHost (dev->convertTo0to1 (1.0f));
        CHECK (proc.activeDevice() != nullptr && proc.activeDevice()->name == "Phone speaker");
        dev->setValueNotifyingHost (dev->convertTo0to1 (0.0f));
        CHECK (proc.activeDevice() == nullptr);
        dev->setValueNotifyingHost (dev->convertTo0to1 (static_cast<float> (params::deviceNames().size() - 1)));
        CHECK (proc.activeDevice() == &themis::DeviceProfile::builtIns().back());
        dev->setValueNotifyingHost (dev->convertTo0to1 (1.0f));
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
    }
}

void phaseAndHistory (Smoke& smoke)
{
    ThemisProcessor& proc = smoke.proc;
    const double fs = smoke.fs;

    std::printf ("[1d] phase check + history: a polarity flip is caught without any mid signal, and the graphs get frames\n");
    {
        themis::PhaseBands ph {};
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
        CHECK (!proc.readPhase (ph), "reset should clear the phase data");
        CHECK (proc.frameHistory().sequence() <= 2, "reset should clear the history");

        const auto l = pinkNoise (static_cast<size_t> (10.0 * fs), 1, 0.5f);
        auto inverted = l;
        for (auto& x : inverted)
            x = -x;
        runBlocks (proc, l.data(), inverted.data(), l.size(), 512);
        settle();
        CHECK (proc.readPhase (ph));
        const auto report = themis::analysePhase (ph);
        std::printf ("    inverted pink noise: cause %d, level %d, %d bands flagged\n", static_cast<int> (report.cause),
                     static_cast<int> (report.level), report.flaggedBands);
        CHECK (report.cause == themis::PhaseCause::polarity && report.level == themis::Level::bad);

        themis::FrameStats frames[16];
        const int n = proc.frameHistory().copyRecent (frames, 16);
        CHECK (n == 16, "history should hold the analysed frames, got %d", n);
        CHECK (n > 0 && frames[n - 1].energy (themis::Signal::stereo, 1) > -40.0f && frames[n - 1].energy (themis::Signal::stereo, 1) < 0.0f, "low-mid energy %.1f dB", n > 0 ? frames[n - 1].energy (themis::Signal::stereo, 1) : 0.0f);
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
    }
}

void clipping (Smoke& smoke)
{
    ThemisProcessor& proc = smoke.proc;
    const double fs = smoke.fs;

    std::printf ("[1e] clipping: clean audio reads clean, a hard clipper is found, reset clears it\n");
    {
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
        themis::ClipTotals totals;
        runAudio (proc, 3.0, fs, 512, 0.2f, 1);
        settle();
        CHECK (proc.readClip (totals), "the clip meter should have data after audio");
        std::printf ("    clean pink noise: sample peak %.1f dBFS, true peak %.1f dBTP, %llu clips, %llu overs\n", totals.samplePeakDb, totals.truePeakDb,
                     static_cast<unsigned long long> (totals.clipEvents), static_cast<unsigned long long> (totals.overSamples));
        CHECK (totals.clipEvents == 0 && totals.overSamples == 0 && totals.truePeakDb >= totals.samplePeakDb);
        CHECK (themis::history::clip::level (totals.truePeakDb, totals.clipEvents, totals.overSamples) != themis::Level::bad);

        std::vector<float> hot (static_cast<size_t> (3.0 * fs));
        for (size_t i = 0; i < hot.size(); ++i)
            hot[i] = std::clamp (1.6f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * static_cast<double> (i) / fs)), -0.95f, 0.95f);
        runBlocks (proc, hot.data(), hot.data(), hot.size(), 512);
        settle();
        CHECK (proc.readClip (totals));
        std::printf ("    clipped 220 Hz tone: sample peak %.2f dBFS, %llu clips\n", totals.samplePeakDb, static_cast<unsigned long long> (totals.clipEvents));
        CHECK (totals.clipEvents > 500 && std::abs (totals.samplePeakDb + 0.45f) < 0.05f);
        CHECK (themis::history::clip::level (totals.truePeakDb, totals.clipEvents, totals.overSamples) == themis::Level::bad);
        const auto frames = recentFrames (proc);
        CHECK (std::any_of (frames.begin(), frames.end(), [] (const themis::FrameStats& f) { return f.clipped(); }), "the history should flag the clipped frames");

        proc.resetAnalyzer();
        CHECK (!proc.readClip (totals), "reset should clear the clip totals");
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
    }
}
