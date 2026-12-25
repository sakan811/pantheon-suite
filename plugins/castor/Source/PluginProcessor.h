// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The imager as a plugin: parameters, undo, A/B, presets and the display taps around the engine.
#include "Parameters.h"
#include "Presets.h"
#include <pantheon/dsp/AnalyzerTap.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <pantheon/ui/AbCompare.h>

class CastorProcessor : public juce::AudioProcessor
{
public:
    CastorProcessor();
    ~CastorProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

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

    castor::Engine engine;
    juce::UndoManager undo; // UNDO / REDO of the parameters (shared/ui Undo.h); declared before the state that records into it
    juce::AudioProcessorValueTreeState apvts;
    ui::Programs programs { apvts, castor::presets(), castor::keepsParameter }; // after apvts
    ui::AbCompare ab { apvts, [] (const juce::String& pid) { return castor::keepsParameter (pid) || pid == castor::id::listen; }, programs.shown() }; // A / B (shared/ui AbCompare.h): two settings, one live; after apvts
    pdsp::StereoTap tapOut; // the output, for the goniometer

private:
    std::vector<float> monoRight; // a mono host: the engine's second channel

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CastorProcessor)
};
