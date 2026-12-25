// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The editor: its controls and displays.

#include "Advice.h"
#include "PluginProcessor.h"
#include "UI/EqView.h"
#include "UI/IrisUi.h"
#include <pantheon/ui/AbCompare.h>
#include <pantheon/ui/Advice.h>
#include <pantheon/ui/Presets.h>
#include <pantheon/ui/Undo.h>
#include <juce_gui_basics/juce_gui_basics.h>

class IrisEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit IrisEditor (IrisProcessor&);
    ~IrisEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

    void selectBand (int band);
    iris::gui::EqView& display() noexcept { return view; } // for the checks and the snapshot tool
    juce::TextButton& guide() noexcept { return guideButton; }   // for the checks
    ui::UndoButtons& undoControls() noexcept { return undoButtons; } // UNDO / REDO, for the checks
    ui::PresetBox& presetSelector() noexcept { return presetBox; }   // the preset box, for the checks
    ui::AbButtons& abControls() noexcept { return abButtons; }       // A / B, for the checks
    ui::Knob& pasteAmount() noexcept { return pasteAmountKnob; }     // PASTE AMOUNT, for the checks
    std::vector<ui::Note> notes() const { return iris::adviceFor (adviceInput()); } // what the strip under the panels says, for the checks

private:
    enum class Panel { band, dynamics, output, count };

    void refreshBandPanel();
    void layoutBandPanel();
    int bandSignature() const;
    juce::String bandHint() const;
    juce::String dynamicsHint() const;
    iris::AdviceInput adviceInput() const;
    void timerCallback() override;

    IrisProcessor& proc;
    HardwareLookAndFeel look;
    iris::gui::EqView view;
    juce::TooltipWindow tooltips { this, 600 };

    // The selected band's controls. The knobs are re-bound to whichever band is selected; a choice or a switch is bound for
    // good, so each band has its own and only the selected band's is shown.
    ui::Knob freqKnob, gainKnob, qKnob;
    ui::Knob thresholdKnob, ratioKnob, rangeKnob, attackKnob, releaseKnob;
    std::array<std::unique_ptr<ui::Choice>, iris::maxBands> typeBoxes, placeBoxes, slopeBoxes, dynModeBoxes, listenBoxes;
    std::array<std::unique_ptr<ui::Toggle>, iris::maxBands> dynToggles, autoToggles;
    ui::GuideButton guideButton { iris::guideTitle(), iris::guideText() };
    juce::TextButton removeButton { "REMOVE" }, addButton { "ADD BAND" }, pasteButton { "PASTE" }, soloBandButton { "BAND" }, soloCurveButton { "CURVE" };
    juce::TextButton clearAllButton { "CLEAR ALL" };
    std::array<juce::Rectangle<int>, iris::maxBands> chipBounds;
    int shownSignature = -1;

    // Output and saturation.
    ui::Knob driveKnob, outKnob;
    ui::Knob pasteAmountKnob; // how much of a PASTE's gain comes in; in the band panel, under the knobs (see layoutBandPanel)
    ui::Choice styleBox, modeBox, phaseBox;

    ui::PresetBox presetBox;
    ui::UndoButtons undoButtons;
    ui::AbButtons abButtons;
    juce::TextButton deltaButton { "DELTA" }, clearMetersButton { "CLEAR" }, learnRefButton { "LEARN REF" }, matchEqButton { "MATCH EQ" };
    ui::Toggle matchButton;

    float inLevel = 0.0f, outLevel = 0.0f;

    // Whether each dynamic band is doing anything (fed by the timer; started over when its threshold, range or mode changes).
    std::array<iris::DynamicsUsage, iris::maxBands> usage;
    std::array<float, iris::maxBands> usageKey {};
    void trackUsage();
    std::array<juce::Rectangle<int>, (size_t) Panel::count> panelBounds;
    juce::Rectangle<int> nameplate, meterArea, dynReadout, noteStrip;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (IrisEditor)
};
