// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Advice.h"
#include "PluginProcessor.h"
#include "UI/DionysusUi.h"
#include <pantheon/ui/Advice.h>

// The curve and the harmonics it makes on glass, six knobs, the curve and oversampling selectors, AUTO GAIN and ADAA. Everything drawn is the shared kit's (shared/ui).
class DionysusEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit DionysusEditor (DionysusProcessor&);
    ~DionysusEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    ui::Knob drive, bias, tone, lowCut, mix, out;
    ui::Choice shape, oversampling;
    ui::Toggle autoGain, adaa;
    juce::TextButton deltaButton { "DELTA" };
    juce::TextButton setDriveButton { "SET DRIVE" }; // one second of programme, then DRIVE is set from it (one parameter change)
    ui::PresetBox presetBox;
    ui::UndoButtons undoButtons; // UNDO / REDO, in the header strip (shared/ui Undo.h)
    ui::UndoButtons& undoControls() noexcept { return undoButtons; } // for UiCheck
    ui::AbButtons abButtons; // A / B, beside them (shared/ui AbCompare.h)
    ui::AbButtons& abControls() noexcept { return abButtons; }
    ui::GuideButton guideButton { dionysus::guideTitle(), dionysus::guideText() };
    juce::TextButton& guide() noexcept { return guideButton; }
    std::vector<ui::Note> notes() const { return dionysus::adviceFor (adviceInput()); } // what the strip under the controls says, for the checks

private:
    void timerCallback() override;
    void finishSetDrive();
    dionysus::AdviceInput adviceInput() const;

    DionysusProcessor& proc;
    HardwareLookAndFeel look;
    juce::TooltipWindow tooltips { this, 600 };
    juce::Rectangle<int> nameplate, presetLabel, curveArea, harmonicArea, meterArea, shapeLabel, oversamplingLabel, latencyLabel, noteStrip;
    float level = 0.0f;           // the output's peak since the last tick
    float drivenDb = -60.0f;      // the level that reached the curve, dB re the curve's turning point, falling slowly
    int clipTicks = 0;            // timer ticks left to hold the CLIP lamp
    int measureTicks = 0;         // SET DRIVE: timer ticks left in its one-second measurement (0 = not measuring)
    int statusTicks = 0;          // SET DRIVE: ticks left before its button text goes back to "SET DRIVE"
    float measuredPeak = 0.0f;    // SET DRIVE: the largest level before DRIVE (linear, 1.0 = the curves' turning point) in the measurement

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DionysusEditor)
};
