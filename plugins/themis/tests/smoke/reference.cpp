// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks the reference player: rate changes, decoding, removal and sessions.
#include "support.h"

void referencePlayer (Smoke& smoke)
{
    const double fs = smoke.fs;

    std::printf ("[5b] reference player: a rate change stops it at once and decodes it again; going down is low-passed first\n");
    {
        const auto writeTone = [] (const juce::File& file, double rate, double hz) {
            file.deleteFile();
            juce::WavAudioFormat fmt;
            std::unique_ptr<juce::OutputStream> out (file.createOutputStream());
            const auto options = juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (24);
            if (auto w = fmt.createWriterFor (out, options))
            {
                std::vector<float> v (static_cast<size_t> (rate * 4.0));
                for (size_t i = 0; i < v.size(); ++i)
                    v[i] = static_cast<float> (0.3 * std::sin (2.0 * juce::MathConstants<double>::pi * hz * static_cast<double> (i) / rate));
                const float* chans[] = { v.data(), v.data() };
                w->writeFromFloatArrays (chans, 2, static_cast<int> (v.size()));
            }
        };
        const auto temp = juce::File::getSpecialLocation (juce::File::tempDirectory);
        const auto wav = temp.getChildFile ("themis_smoke_ref96.wav"), ultra = temp.getChildFile ("themis_smoke_ultra96.wav");
        writeTone (wav, 96000.0, 1000.0);
        writeTone (ultra, 96000.0, 30000.0);

        ThemisProcessor refProc;
        refProc.setRateAndBufferSizeDetails (fs, 512); // a host does this before prepareToPlay; getSampleRate() reads it
        refProc.prepareToPlay (fs, 512);
        const auto load = [&] (const juce::File& f) {
            bool done = false;
            juce::String error = "not called";
            refProc.loadReference (f, [&] (const juce::String& e) { error = e; done = true; });
            for (int i = 0; i < 400 && !done; ++i)
                pump (50);
            return error;
        };
        const auto ultraError = load (ultra);
        CHECK (ultraError.isNotEmpty() || refProc.referenceLufs() < -40.0f, "a 30 kHz tone at 96 kHz must not fold back into the band when decoded for 48 kHz (unfiltered it reads about -13 LUFS, read %.1f)",
               static_cast<double> (refProc.referenceLufs()));
        const auto error = load (wav);
        CHECK (error.isEmpty() && refProc.hasReference(), "%s", error.toRawUTF8());
        CHECK (refProc.referenceLufs() > -20.0f && refProc.referenceLufs() < -10.0f, "a 0.3 sine reads about -13 LUFS, read %.1f", static_cast<double>(refProc.referenceLufs()));
        refProc.setReferenceOn (true);
        CHECK (refProc.referenceOn(), "the reference switches on");
        refProc.setRateAndBufferSizeDetails (44100.0, 512);
        refProc.prepareToPlay (44100.0, 512);
        CHECK (!refProc.referenceOn(), "a new sample rate stops the reference at once, with no editor timer to do it");
        refProc.setReferenceOn (true);
        CHECK (!refProc.referenceOn(), "... and it cannot be switched on until it is decoded for the new rate");
        for (int i = 0; i < 400 && !(refProc.setReferenceOn (true), refProc.referenceOn()); ++i)
            pump (50);
        CHECK (refProc.referenceOn(), "... which the processor does by itself");
        refProc.setReferenceOn (false);
        wav.deleteFile();

        // The file has gone when the rate changes: the reference is off and says why, and it plays again at the rate it was decoded for.
        refProc.setRateAndBufferSizeDetails (fs, 512);
        refProc.prepareToPlay (fs, 512);
        for (int i = 0; i < 100 && refProc.whyReferenceIsOff().isEmpty(); ++i)
            pump (50);
        refProc.setReferenceOn (true);
        CHECK (refProc.whyReferenceIsOff().isNotEmpty() && !refProc.referenceOn(), "a reference that cannot be decoded for the new rate says so");
        {
            AuditionPanel panel (refProc);
            CHECK (panel.compareText().contains ("Can't play " + refProc.referenceName()), "the panel names the reference it can't play");
            juce::TextButton* ref = nullptr;
            for (auto* c : panel.getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText() == "REF")
                    ref = b;
            CHECK (ref != nullptr && !ref->isEnabled() && ref->getTooltip().contains (refProc.whyReferenceIsOff().trimCharactersAtEnd (".")), "... and REF is off and says why");
        }
        // Tried once for each rate: with the file back, only another rate tries again.
        writeTone (wav, 96000.0, 1000.0);
        for (int i = 0; i < 10; ++i)
        {
            refProc.updateListen(); // as the editor's timer does
            pump (50);
        }
        CHECK (refProc.whyReferenceIsOff().isNotEmpty(), "a rate that failed is not tried again by the timer");
        refProc.setRateAndBufferSizeDetails (88200.0, 512);
        refProc.prepareToPlay (88200.0, 512);
        for (int i = 0; i < 400 && !(refProc.setReferenceOn (true), refProc.referenceOn()); ++i)
        {
            refProc.updateListen();
            pump (50);
        }
        CHECK (refProc.referenceOn() && refProc.whyReferenceIsOff().isEmpty(), "... and another rate is");
        refProc.setReferenceOn (false);
        refProc.setRateAndBufferSizeDetails (44100.0, 512);
        refProc.prepareToPlay (44100.0, 512);
        for (int i = 0; i < 400 && !(refProc.setReferenceOn (true), refProc.referenceOn()); ++i)
            pump (50);
        wav.deleteFile();
        refProc.setRateAndBufferSizeDetails (fs, 512); // and gone again, for the way back
        refProc.prepareToPlay (fs, 512);
        for (int i = 0; i < 100 && refProc.whyReferenceIsOff().isEmpty(); ++i)
            pump (50);
        refProc.setRateAndBufferSizeDetails (44100.0, 512);
        refProc.prepareToPlay (44100.0, 512);
        pump (100);
        refProc.setReferenceOn (true);
        CHECK (refProc.whyReferenceIsOff().isEmpty() && refProc.referenceOn(), "... and back at the rate it was decoded for it plays again");

        // Removed: off, unnamed, its memory gone once a block has passed, and a decode that was under way does not bring it back.
        {
            AuditionPanel panel (refProc);
            juce::AudioBuffer<float> block (2, 512);
            juce::MidiBuffer none;
            block.clear();
            refProc.processBlock (block, none);
            refProc.updateListen();
            CHECK (!refProc.holdsRetiredReference(), "(no older clip is waiting)");
            panel.removeReference();
            CHECK (!refProc.hasReference() && !refProc.referenceOn() && refProc.referenceName().isEmpty() && refProc.whyReferenceIsOff().isEmpty() && panel.compareText().endsWith ("--"),
                   "the reference is removed, and the panel says so");
            CHECK (refProc.holdsRetiredReference(), "its memory waits for the audio thread");
            for (int i = 0; i < 2; ++i) // the first takes it off the audio thread, after the next it is freed
            {
                refProc.processBlock (block, none);
                refProc.updateListen();
            }
            CHECK (!refProc.holdsRetiredReference(), "... and is freed after the next blocks");
            writeTone (wav, 96000.0, 1000.0);
            bool answered = false;
            refProc.loadReference (wav, [&] (const juce::String&) { answered = true; });
            refProc.clearReference();
            for (int i = 0; i < 400 && !answered; ++i)
                pump (50);
            CHECK (answered && !refProc.hasReference(), "a file that was being read when the reference was removed is not taken");
            CHECK (load (wav).isEmpty() && refProc.hasReference(), "another can be loaded after it");

            // Another session opens in this instance: it does not get the reference, nor a curve that was being learned for the one before.
            juce::MemoryBlock session;
            refProc.getStateInformation (session);
            refProc.setStateInformation (session.getData(), static_cast<int> (session.getSize()));
            CHECK (!refProc.hasReference() && refProc.referenceName().isEmpty() && panel.compareText().endsWith ("--"), "a loaded session does not keep the reference of the one before it");
            answered = false;
            refProc.loadReference (wav, [&] (const juce::String&) { answered = true; });
            refProc.setStateInformation (session.getData(), static_cast<int> (session.getSize()));
            for (int i = 0; i < 400 && !answered; ++i)
                pump (50);
            CHECK (answered && !refProc.hasReference(), "... nor one that was still being read");
            juce::String learned;
            answered = false;
            const int curves = refProc.curveChanges();
            refProc.learnFromFiles ({ wav }, [&] (const juce::String& e) { learned = e; answered = true; });
            refProc.setStateInformation (session.getData(), static_cast<int> (session.getSize()));
            const int loadedCurves = refProc.curveChanges();
            for (int i = 0; i < 400 && !answered; ++i)
                pump (50);
            CHECK (answered && learned.contains ("Another session") && loadedCurves == curves + 1 && refProc.curveChanges() == loadedCurves && !refProc.isLearning(),
                   "a LEARN that ends after a session was loaded leaves that session's curve alone, and says so");
            CHECK (load (wav).isEmpty() && refProc.hasReference(), "(loaded again)");
            const auto loadOffThread = [&] { std::thread ([&] { refProc.setStateInformation (session.getData(), static_cast<int> (session.getSize())); }).join(); pump (50); };
            loadOffThread();
            CHECK (!refProc.hasReference(), "a session the host loads on another thread does not keep it either");
            answered = false;
            refProc.loadReference (wav, [&] (const juce::String&) { answered = true; });
            loadOffThread();
            for (int i = 0; i < 400 && !answered; ++i)
                pump (50);
            CHECK (answered && !refProc.hasReference(), "... nor one that was still being read");
            CHECK (load (wav).isEmpty() && refProc.hasReference(), "(loaded once more)");

            // Removed while it is heard, turned down to a quiet master: it fades out from there, neither cut off nor louder on its way.
            for (int i = 0, at = 0; i < 400; ++i) // past the 3 s the loudness needs
            {
                for (int k = 0; k < 512; ++k, ++at)
                    for (int ch = 0; ch < 2; ++ch)
                        block.setSample (ch, k, 0.03f * static_cast<float> (std::sin (0.14 * at)));
                refProc.processBlock (block, none);
                if (i % 20 == 0)
                    pump (5);
            }
            refProc.updateListen();
            refProc.setReferenceOn (true);
            for (int i = 0; i < 4; ++i)
            {
                block.clear();
                refProc.processBlock (block, none);
            }
            const float playing = block.getRMSLevel (0, 0, 512), loudest = block.getMagnitude (0, 512);
            CHECK (loudest < 0.1f, "(the reference is turned down: 0.3 is heard as %.3f)", static_cast<double> (loudest));
            refProc.clearReference();
            block.clear();
            refProc.processBlock (block, none);
            CHECK (block.getMagnitude (0, 512) <= loudest * 1.02f, "a removed reference never gets louder: %.3f, then %.3f", static_cast<double> (loudest), static_cast<double> (block.getMagnitude (0, 512)));
            CHECK (playing > 0.01f && block.getRMSLevel (0, 0, 100) > 0.5f * playing && block.getSample (0, 511) == 0.0f, "a removed reference fades out: %.3f playing, %.3f at the start of the next block",
                   static_cast<double> (playing), static_cast<double> (block.getRMSLevel (0, 0, 100)));

            // Removed while it is decoded again for a new rate: it stays away, and another can be chosen at once.
            CHECK (load (wav).isEmpty(), "(loaded)");
            refProc.setRateAndBufferSizeDetails (fs, 512);
            refProc.prepareToPlay (fs, 512);
            refProc.updateListen(); // starts the decode
            refProc.clearReference();
            CHECK (load (wav).isEmpty() && refProc.hasReference(), "another file is taken while the old one is still being read");
            refProc.clearReference();
            pump (500);
            CHECK (!refProc.hasReference(), "... and the removed one does not come back");
            wav.deleteFile();
        }
        refProc.setReferenceOn (false);
        ultra.deleteFile();
    }
}
