// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Parameters.h"
#include "Presets.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <pantheon/ui/AbCompare.h>
#include <themis/Audition.h>
#include <themis/EventLog.h>
#include <themis/Listen.h>
#include <themis/LoudnessMonitor.h>
#include <themis/BandCrestMeter.h>
#include <themis/LowCrestMeter.h>
#include <themis/MasterAdvisor.h>
#include <themis/PhaseCancellation.h>
#include <themis/StereoScope.h>
#include "UsageNotes.h"

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

// Audio passes through untouched (zero latency) and the plugin measures it: the long-term tonal balance against a
// reference curve, translation, phase, clipping, loudness and so on. The one exception is the Solo / Mute audition, which
// only changes the output while a button is pressed (see themis::Audition); the measurements always see the input.
class ThemisProcessor : public juce::AudioProcessor
{
public:
    ThemisProcessor();
    ~ThemisProcessor() override;

    // ---- juce::AudioProcessor ----
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return programs.count(); }
    int getCurrentProgram() override { return programs.current(); }
    void setCurrentProgram (int index) override
    {
        ui::beginUndoStep (apvts, "Preset");
        programs.set (index);
    }
    const juce::String getProgramName (int index) override { return programs.name (index); }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // ---- shared with the editor (message thread unless noted) ----
    void resetAnalyzer()
    {
        analyzer.requestReset(); // also restarts the clip totals and the history graphs
        resetCount.fetch_add (1, std::memory_order_relaxed); // the event log is cleared by the analysis thread once audio has been measured again
        lowCrest.requestReset();
        bandCrest.requestReset();
        scope.requestReset();
        loudness.requestReset();
        monoLoudness.requestReset();
        measureStarted.store (true); // the status window and the checklist: a measurement has been started by Reset (or auto reset)
    }
    bool measurementStarted() const { return measureStarted.load(); }

    // How the plugin is being used, for the status window and the first-run checklist (message thread).
    usage::Input usageState() const;
    bool customWithoutCurve() const; // target "Custom" is selected and no curve was learned or loaded (Flat is shown)

    // Solo / Mute audition: what is played instead of the input (nothing soloed or muted = the input, bit for bit). Not
    // saved with the session; ignored while the host renders offline so an export can never carry it.
    void setAudition (const themis::Switches& s) { audition.setSwitches (s); }
    themis::Switches auditionSwitches() const { return audition.switches(); }
    const themis::LoudnessMonitor& loudnessMonitor() const { return loudness; }
    const themis::LoudnessMonitor& monoLoudnessMonitor() const { return monoLoudness; } // the mono sum (L+R)/2, fed as (m, m)

    // Listening aids, like the audition: not saved, ignored offline, bit-exact while off (see themis::ListenStage).
    // The streaming preview plays the master turned down to the Deliver for target; the reference plays a loaded track at the
    // loudness the master is heard at, on the host's timeline. updateListen() recomputes the gains from the measurements
    // (the editor's timer calls it) and frees a replaced reference once the audio thread has let go of it.
    void setStreamingPreview (bool on) { previewOn.store (on); updateListen(); }
    bool streamingPreview() const { return previewOn.load(); }
    void setReferenceOn (bool on) { listen.setReferenceOn (on && referenceClip != nullptr && !referenceStale.load()); updateListen(); }
    bool referenceOn() const { return listen.isReferenceOn(); }
    bool hasReference() const { return referenceClip != nullptr; }
    juce::String whyReferenceIsOff() const { return referenceProblem; } // it could not be decoded again for the current sample rate; empty otherwise
    juce::String referenceName() const { return referenceFile.getFileNameWithoutExtension(); }
    float referenceLufs() const { return referenceClip != nullptr ? referenceClip->integratedLufs : themis::LoudnessMeter::kSilence; }
    themis::listen::ReferenceGain referenceGain() const { return refGain; }
    juce::String deliveryName() const { return deliveryTarget().shortName; }
    float deliveryLufs() const { return deliveryTarget().lufs; }
    juce::String deliveryChoiceText() const; // the Deliver for choice as the menu shows it: the name and its value
    float previewGainDb() const { return previewDb; }
    void clearReference(); // no reference: it fades out, then updateListen (the editor's timer; with the window closed, the next load) frees it; one still being read is dropped
    bool holdsRetiredReference() const { return leavingClip != nullptr || !retiredClips.empty(); } // for the smoke test
    void loadReference (const juce::File& file, std::function<void (const juce::String& error)> onDone);
    void updateListen();
    static constexpr double kMaxReferenceSeconds = 360.0;

    // The plan as SNAP kept it (message thread). Here, so it outlives the window; not saved with the session.
    themis::PlanSnapshot planSnapshot;

    // Everything the master plan is made of, read from the measurements (message thread).
    themis::MasterInputs masterInputs() const;

    // The event log since the reset (clip, true-peak maximum, loudness excursion), copied under its lock (message thread). It is fed by
    // the analysis thread about every 15 ms, so it is complete while the editor is closed too.
    themis::events::EventLog eventLogCopy() const;

    // Thread-safe read of the long-term spectrum. Returns false until enough audio has been analysed.
    bool readSpectrum (themis::BandArray& out) const;

    // A held copy of the tonal curve, drawn behind the live one as a ghost trace so a change can be judged against what it was (A/B).
    // Message thread. Not saved with the session. Taking one needs a measured curve; Reset leaves it, releasing it ends it.
    bool holdCurve()
    {
        themis::BandArray now {};
        if (!readSpectrum (now))
            return false;
        heldCurve = now;
        curveHeld = true;
        return true;
    }
    void releaseHeldCurve() { curveHeld = false; }
    bool hasHeldCurve() const { return curveHeld; }
    bool readHeldCurve (themis::BandArray& out) const
    {
        if (curveHeld)
            out = heldCurve;
        return curveHeld;
    }

    // Per-band mono fold in dB (<= 0): how much of each band's power survives a sum to mono.
    // Returns false until enough audio has been analysed.
    bool readMonoFold (themis::BandArray& out) const;
    bool hasNoMid() const { return analyzer.hasNoMid(); } // no tonal curve because left and right are out of phase

    // Per-band phase relationship between the channels (see themis::analysePhase). Returns false until enough audio
    // has been analysed.
    bool readPhase (themis::PhaseBands& out) const;

    // Energy per range and bass fundamental of every analysed frame, for the time graphs.
    const themis::FrameHistory& frameHistory() const { return analyzer.history(); }
    const themis::SpectrumHistory& spectrumHistory() const { return analyzer.spectrum(); }

    // The playback device selected for the translation preview, or nullptr when it is "Off".
    const themis::DeviceProfile* activeDevice() const;

    // Low-end (20-250 Hz) crest factor in dB. Returns false until enough audio has been measured.
    bool readLowCrest (float& outDb) const;

    // Crest factor (peak/RMS, dB) of each of the six main bands of music. Returns false until any band has enough audio; a band
    // without a value reads themis::bandcrest::kNothingDb.
    bool readBandCrest (themis::bandcrest::Crests& out) const;

    // Peaks and clipping of everything that has played since the last reset. Returns false until audio has been measured.
    bool readClip (themis::ClipTotals& out) const;

    // Stereo image: raw L/R samples for the vectorscope and the smoothed phase correlation (-1..+1).
    const themis::StereoScope& stereoScope() const { return scope; }

    // Target curves
    themis::TargetCurve activeTarget() const; // honours the "target" parameter
    // `session` (a value of sessionLoads): only while that session is still the loaded one; false when it is not, and nothing changes.
    bool setCustomCurve (const themis::TargetCurve& c, bool selectIt, std::optional<int> session = {}); // one UNDO step: the curve it replaces, and the target that was selected, come back with it
    void selectTarget (int index) // as the Target selector does: the host is notified, and it is one UNDO step
    {
        ui::beginUndoStep (apvts, "Closest");
        setParameterValue (params::target, static_cast<float> (index));
    }
    bool hasCustomCurve() const;
    bool isLearning() const { return learning.load(); }
    int curveChanges() const { return curveCount.load(); } // counts every custom curve set, so the editor sees one that came while it was asking

    // Reads the given audio files in a background thread, averages their tonal balance and installs the
    // result as the "Custom" target. `onDone` is called on the message thread (error empty on success).
    void learnFromFiles (const juce::Array<juce::File>& files, std::function<void (const juce::String& error)> onDone);

    juce::UndoManager undo; // UNDO / REDO of the settings and the custom curve (shared/ui Undo.h); declared before the state that records into it
    juce::AudioProcessorValueTreeState apvts;
    ui::Programs programs { apvts, params::presets(), params::keepsParameter }; // the presets, the user's own among them (shared/ui Presets.h); after apvts
    ui::AbCompare ab { apvts, {}, programs.shown() }; // A / B of the settings (shared/ui AbCompare.h), not of the audio nor of the one custom curve; after apvts
    params::Reader paramReader;

private:
    // Runs the FFT analysis off the audio thread: processBlock() only queues samples, this drains them.
    class AnalysisThread : public juce::Thread
    {
    public:
        AnalysisThread (ThemisProcessor& p, themis::TonalAnalyzer& a, const themis::LoudnessMonitor& m) : juce::Thread ("Themis analysis"), owner (p), analyzer (a), loudness (m) {}
        void run() override
        {
            while (!threadShouldExit())
            {
                analyzer.setShortTermLufs (loudness.shortTermForHistory()); // the frames this pump pushes carry the loudness
                analyzer.pump();
                owner.observeEvents();
                wait (15);
            }
        }

    private:
        ThemisProcessor& owner;
        themis::TonalAnalyzer& analyzer;
        const themis::LoudnessMonitor& loudness;
    };

    void setParameterValue (const juce::String& id, float plainValue);
    struct CurveChange;
    bool putCustomCurve (const themis::TargetCurve& c, bool valid, int session);
    void observeEvents(); // analysis thread, after each pump: reads the meters and feeds eventLog
    int deliveryIndex() const;
    const params::LoudnessTarget& deliveryTarget() const;
    void stopAnalysis();
    void processMonoLoudness (const float* l, const float* r, int n); // audio thread
    void syncReferenceRate();

    themis::TonalAnalyzer analyzer;
    themis::LowCrestMeter lowCrest;
    themis::BandCrestMeter bandCrest;
    themis::StereoScope scope;
    themis::LoudnessMonitor loudness;
    themis::LoudnessMonitor monoLoudness; // the same meter on the mono sum: one more K-weighted pass on the audio thread
    themis::Audition audition;
    themis::ListenStage listen;
    std::atomic<bool> previewOn { false };
    std::unique_ptr<themis::ReferenceClip> referenceClip;
    std::vector<std::unique_ptr<themis::ReferenceClip>> retiredClips; // message thread only; the audio thread reads through `listen`
    juce::File referenceFile;
    std::unique_ptr<themis::ReferenceClip> leavingClip; // removed, and still fading out on the audio thread (updateListen takes it away then)
    int referenceChoice = 0; // message thread only: counts clearReference, so a decode begun before one is not taken
    juce::String referenceProblem; // message thread only, as failedRate
    double failedRate = 0.0;       // the rate the last decode failed for; 0 = none
    themis::BandArray heldCurve {}; // message thread only
    bool curveHeld = false;
    std::atomic<double> referenceRate { 0.0 }; // the rate the loaded reference was decoded for; 0 = none (read by prepareToPlay)
    std::atomic<bool> referenceStale { false }; // decoded for another rate: not playable until the decode for this one lands
    float previewDb = 0.0f;
    themis::listen::ReferenceGain refGain;
    std::atomic<bool> loadingReference { false };
    std::unique_ptr<AnalysisThread> analysisThread; // exists between prepareToPlay and releaseResources
    std::atomic<bool> prepared { false };
    bool wasPlaying = false;       // audio thread: the host was playing at the previous block
    int64_t expectedPosition = -1; // audio thread: where that block ended on the host's timeline (-1: unknown)

    std::atomic<uint32_t> resetCount { 0 }; // bumped by resetAnalyzer() (any thread)
    uint32_t eventsResetCount = 0;          // analysis thread: the reset the event log has been cleared for
    themis::events::EventLog eventLog;      // written by the analysis thread, copied by the editor; both under eventLock
    mutable juce::CriticalSection eventLock;

    mutable juce::CriticalSection curveLock;
    themis::TargetCurve customCurve;
    bool customCurveValid = false;
    std::atomic<int> curveCount { 0 };
    std::atomic<bool> measureStarted { false }; // set by resetAnalyzer(), never saved: a fresh plugin says PRESS RESET TO START

    std::unique_ptr<juce::ThreadPool> pool; // created on first "Learn from tracks", so loading the plugin starts no threads
    std::atomic<bool> learning { false };
    std::atomic<int> sessionLoads { 0 }; // counts setStateInformation (any thread, under curveLock): what was begun for the session before (a LEARN) is not put into the next
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ThemisProcessor)
};
