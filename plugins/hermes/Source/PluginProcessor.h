// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The plugin's processor: parameters, state, presets and the engine.

#include "Parameters.h"
#include "Presets.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <pantheon/ui/AbCompare.h>

class HermesProcessor : public juce::AudioProcessor
{
public:
    HermesProcessor();
    ~HermesProcessor() override = default;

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

    hermes::Engine engine;
    juce::UndoManager undo; // UNDO / REDO of the parameters (shared/ui Undo.h); declared before the state that records into it
    juce::AudioProcessorValueTreeState apvts;
    ui::Programs programs { apvts, hermes::presets(), hermes::keepsParameter }; // after apvts
    ui::AbCompare ab { apvts, hermes::keepsParameter, programs.shown() }; // A / B (shared/ui AbCompare.h): two settings, one live; after apvts

    // On the message thread. Decodes the whole file (at most kMaxReferenceMinutes), brings it to the session's sample rate, measures its loudness and hands it to the engine.
    // Returns an empty string on success, else why not.
    juce::String loadReference (const juce::File& file);
    void clearReference();
    juce::String referenceName() const { const juce::ScopedLock sl (referenceLock); return reference; }
    juce::String whyNoReference() const { const juce::ScopedLock sl (referenceLock); return referenceProblem; } // the session names a reference that could not be loaded; empty otherwise
    int sessionsLoaded() const { return sessionLoads.load(); }                 // the editor drops the message of its last LOAD when this changes
    double referenceLufs() const { return loaded.empty() ? -200.0 : loaded.back()->integratedLufs; }
    static constexpr double kMaxReferenceMinutes = 10.0;

private:
    juce::String makeReference (const juce::File& file, bool forSession, int session);
    void missReference (const juce::String& path, const juce::String& why);
    // A host may call setStateInformation and prepareToPlay on a thread of its own: what the reference is called, and which one is on the engine, change together
    // under this lock. The audio thread never takes it.
    juce::CriticalSection referenceLock;
    std::atomic<double> preparedRate { 0.0 }; // of the last prepareToPlay
    void loadSessionReference (const juce::String& path);
    std::atomic<int> sessionLoads { 0 };
    juce::AudioFormatManager formats;
    bool wasPlaying = false; // the host's transport at the last block, for AUTO RESET
    juce::String referencePath; // kept (and saved) even when the file could not be loaded
    juce::String referenceProblem;
    std::vector<float> monoRight; // a mono host: the engine's second channel
    std::vector<std::unique_ptr<hermes::Reference>> loaded; // the references, newest last: the audio thread may still read the one before the newest for a block, never the one before that
    juce::String reference;                                 // the name of the file on the engine, for the editor
    std::atomic<double> referenceRate { 0.0 };             // the sample rate it was brought to

    JUCE_DECLARE_WEAK_REFERENCEABLE (HermesProcessor)
    juce::WeakReference<HermesProcessor> self { this }; // made here, on one thread: the first reference to an object is not safe to make on two at once
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HermesProcessor)
};
