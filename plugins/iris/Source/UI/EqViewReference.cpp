// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The reference curve of the equaliser's display: learned, pasted, matched to, kept in the session and drawn.

#include "EqView.h"

namespace iris::gui
{
void EqView::toggleLearning()
{
    if (! learning)
    {
        learnProfile.reset();
        learning = true;
        flash ("LEARNING: play the reference track, then press again");
        return;
    }
    learning = false;
    Shape s {};
    ShapeMask valid {};
    if (learnProfile.shape (usableMaxHz(), s, valid))
    {
        setReference (s, "learned");
        flash ("REFERENCE KEPT: " + juce::String (learnProfile.seconds(), 0) + " s heard");
    }
    else
        flash ("NOT ENOUGH AUDIO: play the reference for at least " + juce::String ((int) SpectrumProfile::kMinSeconds) + " s");
}

void EqView::clearReference()
{
    ui::beginUndoStep (apvts, "Clear the reference");
    learning = false;
    haveReference = false;
    referenceName.clear();
    apvts.state.removeProperty ("referenceCurve", apvts.undoManager);
    apvts.state.removeProperty ("referenceName", apvts.undoManager);
    referenceText = referenceInState();
    flash ("REFERENCE CLEARED");
    repaint();
}

bool EqView::pasteReference (const juce::String& text, bool ownStep)
{
    Shape s {};
    std::string name;
    if (! iris::pasteReference (text, s, name))
        return false;
    setReference (s, name.empty() ? "pasted" : name, ownStep);
    flash ("REFERENCE PASTED" + (name.empty() ? juce::String() : ": " + juce::String (name)));
    return true;
}

std::vector<int> EqView::matchToReference()
{
    if (! haveReference)
    {
        flash ("NO REFERENCE: LEARN REF while the reference plays, or PASTE one from Themis");
        return {};
    }
    Shape live {};
    ShapeMask valid {};
    if (! liveProfile.shape (usableMaxHz(), live, valid))
    {
        flash ("PLAY THE TRACK: MATCH needs " + juce::String ((int) SpectrumProfile::kMinSeconds) + " s of it");
        return {};
    }
    if (freeBandSlots (apvts) == 0)
    {
        flash ("NO FREE BAND SLOT");
        return {};
    }
    addExistingCurve (apvts, sampleRate, live);
    const auto bands = match::matchBands (live, reference, valid, sampleRate, std::min (match::kMaxBands, freeBandSlots (apvts)));
    if (bands.empty())
    {
        flash ("ALREADY WITHIN " + juce::String (match::kMinDb, 0) + " dB OF THE REFERENCE");
        return {};
    }
    const float before = match::remainingDb (live, reference, valid, sampleRate, {}), after = match::remainingDb (live, reference, valid, sampleRate, bands);
    const auto slots = addMatchedBands (apvts, bands);
    if (! slots.empty())
        setSelectedBand (slots.front());
    flash ("MATCH: " + juce::String ((int) slots.size()) + " BAND(S), OFF BY " + juce::String (before, 1) + " DB -> " + juce::String (after, 1) + " DB");
    return slots;
}

void EqView::setReference (const Shape& s, const juce::String& name, bool ownStep)
{
    if (ownStep)
        ui::beginUndoStep (apvts, "Reference");
    reference = s;
    haveReference = true;
    referenceName = name.toStdString();
    apvts.state.setProperty ("referenceCurve", juce::String (shapeToText (s)), apvts.undoManager);
    apvts.state.setProperty ("referenceName", name, apvts.undoManager);
    referenceText = referenceInState();
    repaint();
}

void EqView::loadReference()
{
    referenceText = referenceInState();
    haveReference = false;
    referenceName.clear();
    Shape s {};
    if (shapeFromText (apvts.state.getProperty ("referenceCurve").toString().toStdString(), s))
    {
        reference = s;
        haveReference = true;
        referenceName = apvts.state.getProperty ("referenceName").toString().toStdString();
    }
}

void EqView::drawReference (juce::Graphics& g, juce::Rectangle<float> plot) const
{
    (void) plot;
    if (! haveReference || referenceShown.value() < 0.5f || ! liveProfile.hasData())
        return;
    const float anchor = liveProfile.anchorLevelDb();
    const auto path = [&] (const std::function<float (int)>& levelOf)
    {
        juce::Path p;
        bool pen = false;
        for (int i = 0; i < ProfileGrid::kBands; ++i)
        {
            const float level = levelOf (i);
            if (level < -150.0f)
            {
                pen = false;
                continue;
            }
            const double hz = ProfileGrid::centreHz (i);
            const float x = xOf ((float) hz), y = spectrumY (level + inTrace.getTilt() * (float) std::log2 (hz / 1000.0));
            pen ? p.lineTo (x, y) : p.startNewSubPath (x, y);
            pen = true;
        }
        return p;
    };
    g.setColour (colours::text.withAlpha (0.45f));
    g.strokePath (path ([&] (int i) { return liveProfile.levelDb (i); }), juce::PathStrokeType (1.0f, juce::PathStrokeType::curved));
    const auto line = path ([&] (int i) { return match::hasLevel (reference[(size_t) i]) ? reference[(size_t) i] + anchor : -200.0f; });
    juce::Path dashed;
    const float dashes[] = { 6.0f, 4.0f };
    juce::PathStrokeType (1.8f).createDashedStroke (dashed, line, dashes, 2);
    g.setColour (colours::accent.withAlpha (0.9f));
    g.fillPath (dashed);
}

void EqView::drawReferencePill (juce::Graphics& g, juce::Rectangle<float> plot) const
{
    juce::String text;
    bool lit = false;
    if (note.isNotEmpty())
        text = note, lit = true;
    else if (learning)
        text = "LEARNING  " + juce::String (learnProfile.seconds(), 0) + " s", lit = true;
    else if (haveReference && referenceShown.value() > 0.5f)
        text = "REF  " + juce::String (referenceName).toUpperCase() + (liveProfile.hasData() ? juce::String() : "  (WAITS FOR AUDIO)");
    if (text.isEmpty())
        return;
    drawStatusPill (g, plot, text, lit, true, plot.getY() + 5.0f);
}
} // namespace iris::gui
