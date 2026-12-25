// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The plugin's processor: parameters, state, presets and the engine.

#include "Parameters.h"
#include "Presets.h"
#include <atomic>
#include <juce_audio_processors/juce_audio_processors.h>
#include <pantheon/ui/AbCompare.h>
#include <pantheon/ui/Undo.h>

class EchoProcessor : public juce::AudioProcessor
{
public:
    EchoProcessor();

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override; // stereo, mono, or mono in and stereo out
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void reset() override { engine.reset(); } // a host locate, loop or stop: nothing of the old position may sound at the new one

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override;

    int getNumPrograms() override { return programs.count(); }
    int getCurrentProgram() override { return programs.current(); }
    void setCurrentProgram (int index) override { ui::beginUndoStep (apvts, "Preset"); programs.set (index); } // a preset is one UNDO step
    const juce::String getProgramName (int index) override { return programs.name (index); }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    echo::Engine engine;
    juce::UndoManager undo; // shared/ui Undo.h; declared before the state that records into it
    mutable juce::AudioProcessorValueTreeState apvts; // mutable: getTailLengthSeconds() const reads the settings
    ui::Programs programs { apvts, echo::presets() }; // after apvts
    ui::AbCompare ab { apvts, {}, programs.shown() }; // A / B (shared/ui AbCompare.h): two settings, one live; after apvts

    // The host's tempo as the last block heard it (0: it said none), for the display and the notes.
    std::atomic<double> hostBpm { 0.0 };

private:
    std::vector<float> monoRight; // a mono host: the engine's second channel

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EchoProcessor)
};
