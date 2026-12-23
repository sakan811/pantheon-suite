// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Advice.h"
#include "PluginProcessor.h"
#include "UI/AtlasUi.h"
#include "UI/BandView.h"
#include <pantheon/ui/Advice.h>
#include <pantheon/ui/AbCompare.h>
#include <pantheon/ui/Presets.h>
#include <pantheon/ui/Undo.h>

// The display (the spectrogram the bands are made on) and a strip for each band, with its compressor, its solo and its delta; the split's phase mode, the oversampling
// and the output gain in the header. Everything drawn is the shared kit's (shared/ui).
class AtlasEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit AtlasEditor (AtlasProcessor&);
    ~AtlasEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // The place of a band's histogram: the editor paints it, this takes the click that starts it again.
    struct HistogramArea : juce::Component, juce::SettableTooltipClient
    {
        std::function<void()> onClick;
        void mouseUp (const juce::MouseEvent& e) override { if (e.mouseWasClicked() && onClick) onClick(); }
    };

    // One band's controls. Solo and delta are monitoring (Engine::monitor), not parameters: plain buttons, lit from the timer.
    struct Strip
    {
        Strip (AtlasProcessor&, int band);
        ui::Toggle on, match, autoThr, autoRel; // AUTO T: THRESH is the distance under the band's own slow level; AUTO R: the release adapts to the programme
        juce::TextButton solo { "SOLO" }, delta { "DELTA" };
        juce::TextButton learn { "LEARN" }, toAll { "TO ALL" }; // set THRESH, RATIO, ATTACK and RELEASE from four seconds of the band; copy THRESH, RATIO, ATTACK, RELEASE to every band
        ui::Choice channels, listen, direction; // what the compressor works on; what it listens to (its own band or the sidechain's); whether it turns down or lifts
        ui::Knob threshold, ratio, attack, release, makeup, knee; // KNEE: the width of the soft knee around THRESH
        std::unique_ptr<ui::Knob> crossover; // the edge to the next band; the top band has none
        std::vector<juce::Component*> components()
        {
            std::vector<juce::Component*> all { &on, &match, &solo, &delta, &learn, &toAll, &autoThr, &autoRel, &channels, &listen, &direction, &threshold, &ratio, &attack, &release, &makeup, &knee, &histogramArea };
            if (crossover != nullptr)
                all.push_back (crossover.get());
            return all;
        }
        HistogramArea histogramArea;
        juce::Rectangle<int> bounds, meter, histogram;
        float shownReduction = 0.0f;
        std::array<float, atlas::Engine::kHistogramBins> shownLevels {}; // how often the band's level was in each dB lately (drawn under the meter)
    };
    std::array<std::unique_ptr<Strip>, atlas::kBands> strips;
    juce::TextButton clearButton { "ALL BANDS" };
    juce::TextButton learnAllButton { "LEARN ALL" }, targetButton { "TARGET" };
    bool learnedAll = false; // LEARN ALL was pressed: the strip says how to back it off (kept until the next press)
    // TARGET with the text of the clipboard (a curve another plugin of the repository copied): false, and a message on the display, when it holds none.
    bool useTarget (const juce::String& clipboardText);
    ui::GuideButton guideButton { atlas::guideTitle(), atlas::guideText() };
    atlas::gui::BandView view;
    juce::TextButton& guide() noexcept { return guideButton; }                    // for the checks
    ui::UndoButtons& undoControls() noexcept { return undoButtons; }
    ui::AbButtons& abControls() noexcept { return abButtons; }
    ui::PresetBox& presetSelector() noexcept { return presetBox; }
    std::vector<ui::Note> notes() const { return atlas::adviceFor (adviceInput()); } // what the strip under the bands says, for the checks

private:
    void timerCallback() override;
    void layoutStrips();
    int layoutSignature() const;
    atlas::AdviceInput adviceInput() const;

    AtlasProcessor& proc;
    HardwareLookAndFeel look;
    juce::TooltipWindow tooltips { this, 600 };
    ui::Choice phaseBox, oversamplingBox, lookaheadBox;
    ui::PresetBox presetBox;
    ui::UndoButtons undoButtons; // UNDO / REDO, in the header strip (shared/ui Undo.h)
    ui::AbButtons abButtons;     // A / B, beside them (shared/ui AbCompare.h)
    ui::Knob outKnob, mixKnob;
    juce::Rectangle<int> nameplate, phaseLabel, oversamplingLabel, lookaheadLabel, presetLabel, latencyLabel;
    float inLevel = 0.0f;
    juce::Rectangle<int> stripArea, noteStrip, toolbar;
    int shownLayout = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AtlasEditor)
};
