// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Advice.h"
#include "PluginProcessor.h"
#include "UI/HermesUi.h"
#include <array>
#include <pantheon/ui/AbCompare.h>
#include <pantheon/ui/Advice.h>
#include <pantheon/ui/Undo.h>

// The loudness readings and a graph of the last minute on glass, the trim, the listening mode, and the reference (load, A/B, level match, restart).
// Everything drawn is the shared kit's (shared/ui).
class HermesEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit HermesEditor (HermesProcessor&);
    ~HermesEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;

    static constexpr int kHistory = 600; // readings at 10 Hz: a minute

    ui::Knob trim, referenceTrim;
    ui::Choice autoTarget, listen;
    ui::Toggle polarity, reference, levelMatch, autoReset, autoPeak;
    juce::TextButton loadButton { "LOAD" }, restartButton { "RESTART" }, resetButton { "RESET" }, autoTrimButton { "AUTO TRIM" }, trimZeroButton { "TRIM 0" };
    ui::PresetBox presetBox;
    ui::GuideButton guideButton { hermes::guideTitle(), hermes::guideText() };
    juce::TextButton& guide() noexcept { return guideButton; }
    ui::UndoButtons undoButtons; // UNDO / REDO, in the header strip (shared/ui Undo.h)
    ui::AbButtons abButtons;     // A / B, beside them (shared/ui AbCompare.h)
    ui::UndoButtons& undoControls() noexcept { return undoButtons; } // for UiCheck
    ui::AbButtons& abControls() noexcept { return abButtons; }
    std::vector<ui::Note> notes() const { return hermes::adviceFor (adviceInput()); } // what the strip under the controls says, for the checks
    void loadFile (const juce::File&);                                              // what LOAD does with the file that was picked (the checks call it too)
    void chooseFile();                                                              // the file chooser of LOAD
    void removeReference();                                                         // the other entry of LOAD's menu (the checks call it too)
    bool loadOpensMenu() const { return proc.referenceName().isNotEmpty() || proc.whyNoReference().isNotEmpty(); } // there is something to remove
    void seekTo (juce::Point<int>);                                                 // a click on the reference's bar (the checks call it too)
    juce::Point<int> barPoint (float fraction) const { const auto b = referenceBar(); return { (int) (b.getX() + fraction * b.getWidth()), (int) b.getCentreY() }; }
    void tickDisplay() { timerCallback(); }                                         // one reading of the meters (a snapshot calls it as the timer would)
    int sessionSeen = 0;
    juce::String status;                                                            // what the last LOAD said, if it failed

private:
    void timerCallback() override;
    juce::Rectangle<float> referenceBar() const; // the reference's progress bar: a click or a drag on it seeks
    bool seeking = false;
    hermes::AdviceInput adviceInput() const;

    HermesProcessor& proc;
    HardwareLookAndFeel look;
    juce::TooltipWindow tooltips { this, 600 };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> nameplate, presetLabel, readouts, graph, autoLabel, listenLabel, referenceArea, noteStrip;
    bool autoTrimPeakLimited = false; // the last AUTO TRIM stopped at the peak ceiling
    float autoTrimSetTo = 0.0f;       // the TRIM it set: the note goes when TRIM is changed
    std::array<float, kHistory> momentaryHistory, shortTermHistory;
    float momentary = -200.0f, shortTerm = -200.0f, maxMomentary = -200.0f, maxShortTerm = -200.0f, integrated = -200.0f, range = 0.0f, truePeak = -200.0f, samplePeak = -200.0f, position = 0.0f;
    int ticks = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HermesEditor)
};
