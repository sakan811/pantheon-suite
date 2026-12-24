// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Advice.h"
#include "PluginProcessor.h"
#include "UI/AetherUi.h"
#include <pantheon/ui/AbCompare.h>
#include <pantheon/ui/Advice.h>
#include <pantheon/ui/LevelHistory.h>
#include <pantheon/ui/Undo.h>

// The decay of the bass, the middle and the treble drawn as it will be, the level of the last seconds, twelve knobs and the type. Everything drawn is the shared kit's (shared/ui).
class AetherEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit AetherEditor (AetherProcessor&);
    ~AetherEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    ui::Knob preDelay, size, decay, lowRatio, highRatio, early, mod, lowCut, highCut, duck, width, mix;
    ui::Choice type;
    ui::PresetBox presetBox;
    ui::GuideButton guideButton { aether::guideTitle(), aether::guideText() };
    juce::TextButton& guide() noexcept { return guideButton; }
    ui::UndoButtons undoButtons; // UNDO / REDO, in the header's top strip (shared/ui Undo.h)
    ui::UndoButtons& undoControls() noexcept { return undoButtons; } // for UiCheck
    ui::AbButtons abButtons; // A / B, beside them (shared/ui AbCompare.h)
    ui::AbButtons& abControls() noexcept { return abButtons; }
    std::vector<ui::Note> notes() const { return aether::adviceFor (adviceInput()); } // what the strip under the controls says, for the checks
    void tickDisplay() { timerCallback(); } // one reading of the engine, as the timer would
    const ui::LevelHistory& wetHistory() const noexcept { return history; }
    std::array<ui::Knob*, 12> knobs() { return { &preDelay, &size, &decay, &lowRatio, &highRatio, &early, &mod, &lowCut, &highCut, &duck, &width, &mix }; } // in the order they stand

private:
    void timerCallback() override;
    aether::AdviceInput adviceInput() const;
    void drawDecay (juce::Graphics&) const;

    AetherProcessor& proc;
    HardwareLookAndFeel look;
    juce::TooltipWindow tooltips { this, 600 };
    juce::Rectangle<int> nameplate, pictureArea, historyArea, presetLabel, modeLabel, noteStrip;
    ui::LevelHistory history; // the wet sound's
    float shownDuck = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AetherEditor)
};
