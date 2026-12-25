// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks a restart by the host, auto reset, the held curve and the added targets.
#include "support.h"

void hostRestart (Smoke& smoke)
{
    const double fs = smoke.fs;

    std::printf ("[5b2] a restart by the host starts the event log over, with the meters\n");
    {
        ThemisProcessor p;
        p.setRateAndBufferSizeDetails (fs, 512);
        p.prepareToPlay (fs, 512);
        const auto l = pinkNoise (static_cast<size_t> (fs * 4.0), 41, 8.0f); // far over full scale
        juce::AudioBuffer<float> buf (2, 512);
        juce::MidiBuffer midi;
        for (size_t at = 0; at + 512 <= l.size() && p.eventLogCopy().entries().empty(); at += 512)
        {
            buf.copyFrom (0, 0, l.data() + at, 512);
            buf.copyFrom (1, 0, l.data() + at, 512);
            p.processBlock (buf, midi);
            juce::Thread::sleep (2);
        }
        CHECK (!p.eventLogCopy().entries().empty(), "(something is logged)");
        p.releaseResources();
        p.prepareToPlay (fs, 512);
        CHECK (p.eventLogCopy().entries().empty(), "after a restart the log is empty");
    }
}

void autoReset (Smoke& smoke)
{
    const double fs = smoke.fs;

    std::printf ("[5c] auto reset: a start from the beginning of the timeline restarts the measurement (when it is on)\n");
    {
        struct TestPlayHead : juce::AudioPlayHead
        {
            bool playing = false;
            juce::int64 samples = 0;
            juce::Optional<PositionInfo> getPosition() const override
            {
                PositionInfo info;
                info.setIsPlaying (playing);
                info.setTimeInSamples (samples);
                return info;
            }
        };
        ThemisProcessor p2;
        p2.setRateAndBufferSizeDetails (fs, 512);
        p2.prepareToPlay (fs, 512);
        TestPlayHead head;
        p2.setPlayHead (&head);
        const auto l = pinkNoise (static_cast<size_t> (fs * 25.0), 31, 0.2f), r = pinkNoise (static_cast<size_t> (fs * 25.0), 32, 0.2f);
        juce::AudioBuffer<float> buf (2, 512);
        juce::MidiBuffer midi;
        // Plays `seconds` from the head's position, the way a host would: block after block, the position advancing.
        const auto play = [&] (double seconds) {
            const int blocks = static_cast<int> (seconds * fs / 512.0);
            for (int b = 0; b < blocks; ++b)
            {
                const auto at = static_cast<size_t> (head.samples) % (l.size() - 512);
                buf.copyFrom (0, 0, l.data() + at, 512);
                buf.copyFrom (1, 0, r.data() + at, 512);
                head.playing = true;
                p2.processBlock (buf, midi);
                head.samples += 512;
            }
            head.playing = false; // the host stops
            p2.processBlock (buf, midi);
        };
        const auto measured = [&] { return p2.loudnessMonitor().seconds(); };

        CHECK (p2.paramReader.resetsOnPlay(), "on by default");
        play (22.0);
        CHECK (measured() > 20.0, "22 s played, read %.1f", measured());
        head.samples = 0;
        play (0.1); // starts from the beginning again: measured afresh
        CHECK (measured() < 1.0, "on by default: starting from the beginning measures afresh, read %.1f", measured());

        if (auto* parameter = p2.apvts.getParameter (params::resetOnPlay))
            parameter->setValueNotifyingHost (0.0f);
        CHECK (!p2.paramReader.resetsOnPlay());
        play (22.0);
        head.samples = 0;
        play (0.1); // the setting is off: the measurement keeps running
        CHECK (measured() > 20.0, "off: starting from the beginning keeps the measurement, read %.1f", measured());
        if (auto* parameter = p2.apvts.getParameter (params::resetOnPlay))
            parameter->setValueNotifyingHost (1.0f);
        CHECK (p2.paramReader.resetsOnPlay());
        head.samples = 4 * 512 * 100; // part-way into the song
        play (0.1);
        CHECK (measured() > 20.0, "on: starting part-way in does not reset, read %.1f", measured());
        head.samples = 0;
        play (3.0);
        CHECK (measured() > 2.5 && measured() < 4.0, "on: a start from the beginning measured afresh (3 s played), read %.1f", measured());
        p2.setPlayHead (nullptr);

        // A session saved before the setting existed has no stored value for it: it opens with the old default (off).
        {
            auto state = p2.apvts.copyState();
            for (int i = state.getNumChildren() - 1; i >= 0; --i)
                if (state.getChild (i).getProperty ("id").toString() == params::resetOnPlay)
                    state.removeChild (i, nullptr);
            juce::MemoryBlock block;
            juce::AudioProcessor::copyXmlToBinary (*state.createXml(), block);
            ThemisProcessor older;
            older.setStateInformation (block.getData(), static_cast<int> (block.getSize()));
            CHECK (!older.paramReader.resetsOnPlay(), "a session without the setting opens with auto reset off");
            CHECK (older.apvts.getParameter (params::resetOnPlay) != nullptr);
        }
    }
}

void heldCurveAndTargets (Smoke& smoke)
{
    const double fs = smoke.fs;

    std::printf ("[5d] held curve, true-peak ceiling and the added loudness targets\n");
    {
        ThemisProcessor p3;
        p3.setRateAndBufferSizeDetails (fs, 512);
        p3.prepareToPlay (fs, 512);
        CHECK (!p3.holdCurve() && !p3.hasHeldCurve(), "nothing to hold before anything is measured");
        runAudio (p3, 8.0, fs, 512, 0.2f, 41);
        settle();
        themis::BandArray live {}, held {};
        CHECK (p3.readSpectrum (live) && p3.holdCurve() && p3.hasHeldCurve() && p3.readHeldCurve (held) && held == live, "the held curve is the live one at that moment");
        runAudio (p3, 8.0, fs, 512, 0.2f, 42, 0.9f); // a different image: the live curve moves, the held one does not
        settle();
        themis::BandArray after {}, heldAfter {};
        CHECK (p3.readSpectrum (after) && p3.readHeldCurve (heldAfter) && heldAfter == held, "the held curve does not follow the live one");
        p3.releaseHeldCurve();
        CHECK (!p3.hasHeldCurve());

        CHECK (std::abs (p3.paramReader.truePeakCeilingDb() + 1.0f) < 1.0e-6f, "the ceiling defaults to the old -1 dBTP");
        if (auto* parameter = p3.apvts.getParameter (params::truePeakCeiling))
            parameter->setValueNotifyingHost (parameter->convertTo0to1 (-3.0f));
        CHECK (std::abs (p3.masterInputs().truePeakCeilingDb + 3.0f) < 1.0e-4f, "the plan reads the ceiling the user set");
        CHECK (params::kNumLoudnessTargets == 5 && params::loudnessTargets[3].lufs == -16.0f && params::loudnessTargets[4].lufs == -23.0f, "-16 and -23 LUFS are appended");
        if (auto* parameter = p3.apvts.getParameter (params::loudnessTarget))
        {
            parameter->setValueNotifyingHost (parameter->convertTo0to1 (4.0f));
            CHECK (std::abs (p3.masterInputs().targetLufs + 23.0f) < 1.0e-4f && p3.masterInputs().deliveryName == "broadcast", "the broadcast target reaches the plan");
        }
        p3.releaseResources();
    }
}
