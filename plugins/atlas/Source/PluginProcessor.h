// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The plugin's processor: parameters, state, presets and the engine.

#include "Parameters.h"
#include "Presets.h"
#include <pantheon/ui/AbCompare.h>
#include <pantheon/dsp/AnalyzerTap.h>
#include <pantheon/dsp/BypassDelay.h>
#include <juce_audio_processors/juce_audio_processors.h>

class AtlasProcessor : public juce::AudioProcessor, private juce::AsyncUpdater
{
public:
    AtlasProcessor();
    ~AtlasProcessor() override { cancelPendingUpdate(); }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void reset() override { engine.reset(); } // a host locate, loop or stop: nothing of the old position may sound at the new one
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override; // delayed by the reported latency, so a bypassed track stays in time

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return programs.count(); }
    int getCurrentProgram() override { return programs.current(); }
    void setCurrentProgram (int index) override { ui::beginUndoStep (apvts, "Preset"); programs.set (index); } // a preset is one UNDO step, its name included
    const juce::String getProgramName (int index) override { return programs.name (index); }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    atlas::Engine engine;
    juce::UndoManager undo; // UNDO / REDO of the parameters (shared/ui Undo.h); declared before the state that records into it
    juce::AudioProcessorValueTreeState apvts;
    ui::Programs programs { apvts, atlas::presets(), atlas::isGlobalParameter }; // the factory presets and the user's own (shared/ui Presets.h); after apvts
    ui::AbCompare ab { apvts, {}, programs.shown() }; // A / B (shared/ui AbCompare.h): two settings, one live; after apvts
    // A saved session has been loaded (setStateInformation): the beginner's note in the editor does not apply to it (Advice.h freshAndUntouched).
    bool restored = false;
    pdsp::StereoTap tapIn; // the input, for the display's spectrogram
    // Whether the host handed the last block a sidechain: the editor says so next to a band set to listen to it.
    std::atomic<bool> sidechainConnected { false };

private:
    // The latency changes with the phase and oversampling modes; setLatencySamples belongs to the message thread, so the
    // audio thread only asks for it.
    void handleAsyncUpdate() override;
    std::atomic<int> reportedLatency { 0 };
    pdsp::BypassDelay bypassDelay;
    std::vector<float> monoRight; // a mono host: the engine's second channel

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AtlasProcessor)
};
