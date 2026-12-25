// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks the averaging parameter, the saved state and a target learned from an audio file.
#include "support.h"

void averaging (Smoke& smoke)
{
    ThemisProcessor& proc = smoke.proc;

    std::printf ("[2] averaging parameter reaches the analyser setting\n");
    {
        auto* p = proc.apvts.getParameter (params::avgTime);
        p->setValueNotifyingHost (p->convertTo0to1 (3.0f));
        CHECK (proc.paramReader.averagingSeconds() == 0.0f);
        p->setValueNotifyingHost (p->convertTo0to1 (0.0f));
        CHECK (proc.paramReader.averagingSeconds() == 10.0f);
    }
}

void stateRoundTrip (Smoke& smoke)
{
    ThemisProcessor& proc = smoke.proc;
    const double fs = smoke.fs;

    std::printf ("[4] state round trip incl. custom curve\n");
    {
        themis::TargetCurve c = themis::TargetCurve::builtIns()[2];
        c.name = "RoundTrip";
        proc.setCustomCurve (c, true);
        proc.apvts.getParameter (params::tolerance)->setValueNotifyingHost (proc.apvts.getParameter (params::tolerance)->convertTo0to1 (1.5f));
        juce::MemoryBlock blob;
        proc.getStateInformation (blob);

        ThemisProcessor other;
        other.setPlayConfigDetails (2, 2, fs, 512);
        other.prepareToPlay (fs, 512);
        other.setStateInformation (blob.getData(), static_cast<int> (blob.getSize()));
        CHECK (std::abs (other.paramReader.value (params::tolerance) - 1.5f) < 0.01f);
        CHECK (other.hasCustomCurve());
        CHECK (other.activeTarget().name == "RoundTrip");
        CHECK (std::abs (other.activeTarget().medianDb[10] - c.medianDb[10]) < 0.01f);
    }
}

void learnTarget (Smoke& smoke)
{
    ThemisProcessor& proc = smoke.proc;

    std::printf ("[5] learn a target from an audio file\n");
    {
        const auto wav = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("themis_smoke_pink.wav");
        wav.deleteFile();
        {
            juce::WavAudioFormat fmt;
            std::unique_ptr<juce::OutputStream> out (wav.createOutputStream());
            const auto options = juce::AudioFormatWriterOptions().withSampleRate (44100.0).withNumChannels (2).withBitsPerSample (16);
            auto w = fmt.createWriterFor (out, options); // takes the stream on success
            if (w != nullptr)
            {
                const auto l = pinkNoise (44100 * 14, 5, 0.5f), r = pinkNoise (44100 * 14, 6, 0.5f);
                const float* chans[] = { l.data(), r.data() };
                w->writeFromFloatArrays (chans, 2, static_cast<int> (l.size()));
            }
        }
        CHECK (wav.existsAsFile());
        bool done = false;
        juce::String error = "not called";
        proc.learnFromFiles ({ wav }, [&] (const juce::String& e) {
            error = e;
            done = true;
        });
        for (int i = 0; i < 400 && !done; ++i)
            pump (50);
        CHECK (done, "callback never fired");
        CHECK (error.isEmpty(), "%s", error.toRawUTF8());
        const auto t = proc.activeTarget();
        std::printf ("    learned \"%s\"; median @1k = %.2f dB, @100 = %.2f dB, @8k = %.2f dB\n", t.name.c_str(),
                     t.medianDb[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (1000)))],
                     t.medianDb[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (100)))],
                     t.medianDb[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (8000)))]);
        CHECK (t.name == "themis_smoke_pink");
        CHECK (std::abs (t.medianDb[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (1000)))]) < 1.5f);
        CHECK (std::abs (t.medianDb[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (8000)))]) < 1.5f);
        wav.deleteFile();

        proc.learnFromFiles ({ juce::File ("/nonexistent/nothing.wav") }, [&] (const juce::String& e) {
            error = e;
            done = true;
        });
        done = false;
        for (int i = 0; i < 100 && !done; ++i)
            pump (50);
        CHECK (done && error.isNotEmpty(), "bad file should report an error");
    }
}
