// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The editor: its layout, and what each control is bound to.

#include "PluginEditor.h"

#include <pantheon/ui/Aspect.h>

using namespace echo;
namespace hw = ui::hw;

namespace
{
constexpr int headerHeight = 84;
constexpr int cellHeight = 108;
constexpr int kTimerHz = 30;
constexpr int kWidth = 968, kHeight = ui::editorHeightFor (kWidth); // 16:10, the kit's shape
constexpr int displayHeight = kHeight - (headerHeight + 10 + 8 + 2 * cellHeight + 8 + ui::kNoteStripHeight + 12); // the display takes what the rest leaves
constexpr auto kBelow = ui::Knob::Layout::below;
}

EchoEditor::EchoEditor (EchoProcessor& p)
    : AudioProcessorEditor (&p),
      time (p.apvts, id::time, "TIME", "The gap between two echoes. Under 40 ms it is a colour or a doubling, 80 to 140 ms a slap, longer an echo. With SYNC on the note sets it instead.", kBelow),
      offset (p.apvts, id::offset, "OFFSET", "The right side's echoes come this much later (or earlier) than the left's: width. MONO has none.", kBelow),
      feedback (p.apvts, id::feedback, "FEEDBACK", "How much of each echo comes back as the next: 50 % halves them (6 dB) every time. 100 % holds and never runs away.", kBelow),
      lowCut (p.apvts, id::lowCut, "LOW CUT", "Takes the bass out of the echo, and a little more out of every repeat (12 dB per octave).", kBelow),
      highCut (p.apvts, id::highCut, "HIGH CUT", "Takes the treble out of the echo, and a little more out of every repeat (12 dB per octave): darker sits further back.", kBelow),
      drive (p.apvts, id::drive, "DRIVE", "Soft saturation inside the loop: loud echoes come back rounder and softer, quiet ones untouched.", kBelow),
      modDepth (p.apvts, id::modDepth, "MOD", "The echoes drift in time, up to 4 ms either way, and with it in pitch. The two sides drift apart.", kBelow),
      modRate (p.apvts, id::modRate, "RATE", "How fast they drift.", kBelow),
      duck (p.apvts, id::duck, "DUCK", "The most the echoes are turned down while the sound itself plays; they come up in its gaps.", kBelow),
      width (p.apvts, id::width, "WIDTH", "The echoes' stereo width: 0 % in the middle, 100 % as they are, 200 % wider.", kBelow),
      mix (p.apvts, id::mix, "MIX", "Up to 50 % the echoes come in under a whole sound; above it the sound leaves. 100 % is only echoes: for a send.", kBelow),
      mode (p.apvts, id::mode, "STEREO: left and right repeat on their own side.\nPING-PONG: the echoes go from side to side, left first.\nMONO: they stay in the middle."),
      division (p.apvts, id::division, "The note between two echoes at the host's tempo, with SYNC on. T is a triplet, D is dotted. A note longer than 4 s is halved until it fits."),
      sync (p.apvts, id::sync, "SYNC", "The gap between echoes is a note at the host's tempo. Off: TIME sets it in milliseconds."),
      presetBox (p, p.programs.user, presets(), "Everything is set by a preset: what it does not list goes back to its default."),
      undoButtons (p.apvts, *this),
      abButtons (p.ab),
      proc (p)
{
    setLookAndFeel (&look);
    for (auto* k : knobs())
        addAndMakeVisible (*k);
    for (auto* c : std::initializer_list<juce::Component*> { &mode, &division, &sync, &presetBox, &guideButton, &undoButtons, &abButtons })
        addAndMakeVisible (*c);
    startTimerHz (kTimerHz);
    setSize (kWidth, kHeight);
}

EchoEditor::~EchoEditor() { setLookAndFeel (nullptr); }

void EchoEditor::resized()
{
    auto bounds = getLocalBounds().reduced (12, 0);
    auto header = bounds.removeFromTop (headerHeight).withTrimmedTop (8).withTrimmedBottom (8);
    nameplate = header.removeFromLeft (250);
    guideButton.setBounds (header.removeFromRight (64).withSizeKeepingCentre (64, 28));
    header.removeFromLeft (20);
    const auto strip = header.withHeight (16).translated (0, -6);
    undoButtons.setBounds (strip.getX(), strip.getY(), ui::UndoButtons::kWidth, strip.getHeight());
    abButtons.setBounds (strip.getX() + ui::UndoButtons::kWidth + 10, strip.getY(), ui::AbButtons::kWidth, strip.getHeight());
    auto row = header.withTrimmedTop (28).withHeight (28);
    presetLabel = { row.getX() + 2, row.getY() - 15, 120, 12 };
    presetBox.setBounds (row.removeFromLeft (160));
    row.removeFromLeft (12);
    modeLabel = { row.getX() + 2, row.getY() - 15, 120, 12 };
    mode.setBounds (row.removeFromLeft (120));
    row.removeFromLeft (12);
    sync.setBounds (row.removeFromLeft (72));
    row.removeFromLeft (6);
    division.setBounds (row.removeFromLeft (90));

    bounds.removeFromTop (10);
    auto display = bounds.removeFromTop (displayHeight);
    pictureArea = display.removeFromLeft (display.getWidth() * 3 / 5);
    display.removeFromLeft (8);
    historyArea = display;
    bounds.removeFromTop (8);
    const auto all = knobs();
    for (int line = 0; line < 2; ++line)
    {
        auto cells = bounds.removeFromTop (cellHeight);
        const int cell = cells.getWidth() / 6;
        for (int i = 0; i < 6; ++i)
            if (const auto k = (size_t) (line * 6 + i); k < all.size())
                all[k]->setBounds (cells.removeFromLeft (cell));
    }
    noteStrip = bounds.withTrimmedTop (8).withHeight (ui::kNoteStripHeight);
}

AdviceInput EchoEditor::adviceInput() const
{
    const double bpm = proc.hostBpm.load (std::memory_order_relaxed);
    return { readParams (proc.apvts), bpm, bpm > 1.0 };
}

// Each echo of a click where it will fall: left up from the middle, right down, in dB.
void EchoEditor::drawRepeats (juce::Graphics& g) const
{
    const auto p = readParams (proc.apvts);
    const double bpm = proc.hostBpm.load (std::memory_order_relaxed), step = repeatMs (p, bpm);
    const auto glass = pictureArea.toFloat();
    hw::drawGlass (g, glass, 4.0f, colours::accent);
    const auto r = glass.reduced (14.0f, 18.0f).withTrimmedLeft (14.0f);
    // the window holds the echoes down to -48 dB, between four and sixteen of them
    const double fb = std::clamp ((double) p.feedback, 0.0, 0.999);
    const int shown = juce::jlimit (4, 16, fb > 0.01 ? (int) std::ceil (std::log (0.004) / std::log (fb)) + 1 : 1);
    const double span = step * (shown + 0.6);
    const float middle = r.getCentreY(), half = 0.5f * r.getHeight();
    const auto xOf = [&] (double ms) { return r.getX() + r.getWidth() * (float) (ms / span); };
    const auto heightOf = [&] (double level) { return half * (float) juce::jlimit (0.0, 1.0, 1.0 + 20.0 * std::log10 (std::max (level, 1.0e-6)) / 48.0); };
    double grid = 1.0;
    for (const double m : { 1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
        if (span / (grid = m) <= 8.0) break;
    g.setFont (ui::lcdFont (9.5f));
    for (double t = 0.0; t < span; t += grid)
    {
        g.setColour (colours::glassGrid);
        g.drawVerticalLine ((int) xOf (t), r.getY(), r.getBottom());
        g.setColour (colours::dim);
        if (t > 0.0)
            g.drawText (grid >= 500.0 ? juce::String (t / 1000.0, 1) + " s" : juce::String ((int) t) + " ms", juce::Rectangle<float> (xOf (t) - 24.0f, r.getBottom() + 2.0f, 48.0f, 11.0f), juce::Justification::centred);
    }
    g.setColour (colours::glassGrid.darker (0.20f));
    g.drawHorizontalLine ((int) middle, r.getX(), r.getRight());
    g.setColour (colours::dim);
    g.drawText ("L", juce::Rectangle<float> (glass.getX() + 6.0f, r.getY(), 14.0f, 14.0f), juce::Justification::centred);
    g.drawText ("R", juce::Rectangle<float> (glass.getX() + 6.0f, r.getBottom() - 14.0f, 14.0f, 14.0f), juce::Justification::centred);

    const auto gains = pdsp::mixGains (p.mix);
    const auto bar = [&] (double ms, double level, bool up, juce::Colour c)
    {
        const float h = heightOf (level);
        if (h > 0.5f && ms <= span)
        {
            g.setColour (c);
            g.fillRect (juce::Rectangle<float> (xOf (ms) - 2.0f, up ? middle - h : middle, 4.0f, h));
        }
    };
    bar (0.0, gains.dry, true, colours::text.withAlpha (0.8f));
    bar (0.0, gains.dry, false, colours::text.withAlpha (0.8f));
    for (int n = 1; n <= shown; ++n)
    {
        const auto e = repeatAt (p, bpm, n);
        bar (e.msLeft, e.left * gains.wet, true, colours::accent);
        bar (e.msRight, e.right * gains.wet, false, colours::accent);
    }
    const auto gap = (step < 100.0 ? juce::String (step, 1) + " ms" : juce::String (juce::roundToInt (step)) + " ms") + (p.sync ? "  " + divisionNames[p.division] + " AT " + juce::String (bpm > 1.0 ? bpm : kDefaultBpm, 1) + " BPM" : juce::String());
    g.setColour (colours::highlight);
    g.setFont (ui::lcdFont (13.0f));
    g.drawText (gap, r.withHeight (16.0f).withTrimmedRight (6.0f), juce::Justification::topRight);
    hw::drawLabel (g, "WHERE THE ECHOES OF A CLICK FALL", { (int) glass.getX() + 28, (int) glass.getY() + 4, 260, 11 }, juce::Justification::left, colours::dim, 8.0f);
    hw::drawGlassOverlay (g, glass, 4.0f, false);
}

void EchoEditor::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    hw::drawHeaderPlate (g, getLocalBounds().removeFromTop (headerHeight).toFloat());
    hw::drawNameplate (g, nameplate, gui::kProjectWord, gui::kPluginWord, "Delay", history.nowDb() > -50.0f, 25.0f);
    hw::drawLabel (g, "Preset", presetLabel, juce::Justification::left, colours::dim, 9.0f);
    hw::drawLabel (g, "Mode", modeLabel, juce::Justification::left, colours::dim, 9.0f);
    ui::drawNoteStrip (g, noteStrip, notes());
    drawRepeats (g);
    const auto ducked = shownDuck > 0.05f ? "   DUCK -" + juce::String (shownDuck, 1) + " dB" : juce::String();
    history.draw (g, historyArea.toFloat(), "THE ECHOES, LAST 8 S" + ducked, colours::highlight);
}

void EchoEditor::timerCallback()
{
    history.push (proc.engine.wetMeter.exchange (0.0f));
    const float duckNow = proc.engine.duckMeter.exchange (0.0f);
    shownDuck = duckNow >= shownDuck ? duckNow : std::max (duckNow, shownDuck - 24.0f / (float) kTimerHz);
    const bool synced = readParams (proc.apvts).sync;
    time.setEnabled (! synced);
    division.setEnabled (synced);
    presetBox.sync();
    repaint();
}
