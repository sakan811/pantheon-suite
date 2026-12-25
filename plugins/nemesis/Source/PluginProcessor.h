// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The plugin's processor: parameters, state, presets and the engine.

#include "Parameters.h"
#include "Presets.h"
#include <pantheon/ui/AbCompare.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <pantheon/dsp/BypassDelay.h>
#include <pantheon/ui/Undo.h>

class NemesisProcessor : public juce::AudioProcessor, private juce::AsyncUpdater
{
public:
    NemesisProcessor();
    ~NemesisProcessor() override { cancelPendingUpdate(); }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override; // delayed by the look-ahead, so the track does not jump when the host bypasses
    void reset() override { engine.reset(); bypassDelay.reset(); } // a host locate, loop or stop: nothing of the old position may sound at the new one

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return programs.count(); }
    int getCurrentProgram() override { return programs.current(); }
    void setCurrentProgram (int index) override { ui::beginUndoStep (apvts, "Preset"); programs.set (index); } // a preset is one UNDO step
    const juce::String getProgramName (int index) override { return programs.name (index); }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    nemesis::Engine engine;
    juce::UndoManager undo; // one step per change a button makes (SET THRESH, a preset): shared/ui Undo.h; declared before the state that records into it
    juce::AudioProcessorValueTreeState apvts;
    ui::Programs programs { apvts, nemesis::presets() }; // after apvts
    ui::AbCompare ab { apvts, nemesis::forListening, programs.shown() }; // A / B (shared/ui AbCompare.h): two settings, one live; after apvts

private:
    // The latency moves with LOOK-AHEAD; setLatencySamples belongs to the message thread, so the audio thread only asks for it.
    void handleAsyncUpdate() override;
    std::atomic<int> reportedLatency { 0 };
    pdsp::BypassDelay bypassDelay;
    std::vector<float> monoRight; // a mono host: the engine's second channel

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NemesisProcessor)
};
