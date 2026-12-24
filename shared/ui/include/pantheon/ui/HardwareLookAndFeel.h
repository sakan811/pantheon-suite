// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Hardware.h"

// How every standard component looks: push switches with lamps, knurled knobs, recessed glass selectors.
class HardwareLookAndFeel : public juce::LookAndFeel_V4
{
public:
    // What the kit does not draw itself (linear sliders, text fields, scroll bars, message boxes) takes the palette from here.
    static ColourScheme colourScheme()
    {
        return { colours::background, colours::glass, colours::glass, colours::brown, colours::text, colours::mauve, colours::lampInk, colours::pink, colours::text };
    }

    HardwareLookAndFeel() : juce::LookAndFeel_V4 (colourScheme())
    {
        // A message box (GUIDE, a preset's name, a question) belongs to no editor and uses JUCE's default look: recolour that object rather than
        // replace it, so nothing is left pointing at this one when the editor closes.
        if (auto* standard = dynamic_cast<juce::LookAndFeel_V4*> (&juce::LookAndFeel::getDefaultLookAndFeel()))
            standard->setColourScheme (colourScheme());
        setColour (juce::ResizableWindow::backgroundColourId, colours::background);
        setColour (juce::Slider::backgroundColourId, colours::panelEdge);
        setColour (juce::Slider::trackColourId, colours::mauve);
        setColour (juce::Slider::thumbColourId, colours::brown);
        setColour (juce::Slider::textBoxTextColourId, colours::highlight);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Label::textColourId, colours::text);
        setColour (juce::ComboBox::backgroundColourId, colours::glass);
        setColour (juce::ComboBox::textColourId, colours::highlight);
        setColour (juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
        setColour (juce::ComboBox::arrowColourId, colours::dim);
        setColour (juce::PopupMenu::backgroundColourId, colours::glass);
        setColour (juce::PopupMenu::textColourId, colours::highlight);
        setColour (juce::PopupMenu::headerTextColourId, colours::dim);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, colours::pink);
        setColour (juce::PopupMenu::highlightedTextColourId, colours::text);
        setColour (juce::TextButton::buttonColourId, colours::panelEdge);
        setColour (juce::TextButton::buttonOnColourId, colours::highlight);
        setColour (juce::TextButton::textColourOffId, colours::text);
        setColour (juce::TextButton::textColourOnId, colours::lampInk);
        setColour (juce::TooltipWindow::backgroundColourId, colours::glass);
        setColour (juce::TooltipWindow::textColourId, colours::text);
        setColour (juce::TooltipWindow::outlineColourId, colours::highlight.withAlpha (0.45f));
    }

    // ---- push switches --------------------------------------------------------------------------
    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool highlighted, bool down) override
    {
        ui::hw::drawPushButton (g, b.getLocalBounds().toFloat(), b.getToggleState(), findColour (juce::TextButton::buttonOnColourId), down, highlighted, b.isEnabled());
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool down) override
    {
        const auto lit = b.getToggleState();
        g.setFont (getTextButtonFont (b, b.getHeight()));
        g.setColour ((lit ? findColour (juce::TextButton::textColourOnId) : findColour (juce::TextButton::textColourOffId)).withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.45f));
        g.drawText (b.getButtonText().toUpperCase(), b.getLocalBounds().translated (0, down ? 1 : 0), juce::Justification::centred);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override
    {
        return ui::labelFont (juce::jmin (10.5f, static_cast<float> (buttonHeight) * 0.5f));
    }

    // ---- knobs ----------------------------------------------------------------------------------
    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float position, float startAngle, float endAngle, juce::Slider& s) override
    {
        const double steps = s.getInterval() > 0.0 ? (s.getMaximum() - s.getMinimum()) / s.getInterval() : 0.0;
        const int ticks = steps >= 1.0 && steps <= 11.0 ? static_cast<int> (std::lround (steps)) + 1 : 11; // a detent switch shows its positions
        ui::hw::drawKnob (g, juce::Rectangle<int> (x, y, width, height).toFloat(), position, startAngle, endAngle, ticks, s.isMouseOverOrDragging());
    }

    // ---- selectors: a window of glass with the choice written in it ------------------------------
    void drawComboBox (juce::Graphics& g, int width, int height, bool down, int, int, int, int, juce::ComboBox& box) override
    {
        const auto area = juce::Rectangle<float> (0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height)).reduced (1.0f);
        ui::hw::drawGlass (g, area, 3.0f, colours::highlight);
        const auto c = juce::Point<float> (area.getRight() - 12.0f, area.getCentreY());
        juce::Path arrows;
        arrows.addTriangle (c.x - 3.5f, c.y - 1.5f, c.x + 3.5f, c.y - 1.5f, c.x, c.y - 5.0f);
        arrows.addTriangle (c.x - 3.5f, c.y + 1.5f, c.x + 3.5f, c.y + 1.5f, c.x, c.y + 5.0f);
        g.setColour (box.isMouseOver() || down ? colours::highlight : colours::dim);
        g.fillPath (arrows);
        ui::hw::drawGlassOverlay (g, area, 3.0f, false);
    }

    juce::Font getComboBoxFont (juce::ComboBox&) override { return ui::lcdFont (12.0f); }
    juce::Font getPopupMenuFont() override { return ui::lcdFont (12.0f); }

    void positionComboBoxText (juce::ComboBox& box, juce::Label& label) override
    {
        label.setBounds (6, 1, box.getWidth() - 26, box.getHeight() - 2);
        label.setFont (getComboBoxFont (box));
    }
};
