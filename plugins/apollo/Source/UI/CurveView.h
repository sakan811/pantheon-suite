// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "../Parameters.h"
#include "ApolloUi.h"
#include <pantheon/dsp/BandGrid.h>
#include <pantheon/dsp/SpectrumAnalyzer.h>
#include <pantheon/ui/FreqAxis.h>

namespace apollo::gui
{
// The curve of the bands on glass, and a node for each: drag it sideways for the frequency and up and down for the gain, turn the wheel over it for the width,
// double-click it to switch the band on or off, double-click empty glass to add a band there, right-click a node to duplicate it. LISTEN in the corner plays the selected band's region alone (a band-pass at its frequency and width). The curve is `responseDb` of the settings, so it is the filter that runs (minimum phase and linear phase have
// the same magnitude). Behind the curve, an analyser draws the sound before the bands (pale) and after them (dark), on its own scale (kAnalyzerTopDb down
// kAnalyzerRangeDb) with the tilt every analyser of the repository has; the ANALYZER switch in the corner turns it off, and it is kept with the session.
class CurveView : public juce::Component, public juce::SettableTooltipClient
{
public:
    CurveView (juce::AudioProcessorValueTreeState& state, std::function<double()> sampleRateOf, pdsp::StereoTap& before, pdsp::StereoTap& after)
        : apvts (state), sampleRate (std::move (sampleRateOf)), tapBefore (before), tapAfter (after)
    {
        setWantsKeyboardFocus (true); // so Delete reaches the display
        setTooltip ("Delete or Backspace switches the selected band off.");
        loadReference();
    }

    static constexpr float kAnalyzerTopDb = -10.0f, kAnalyzerRangeDb = 90.0f;
    pdsp::SpectrumAnalyzer inTrace, outTrace;

    bool analyzerOn() const { return (bool) apvts.state.getProperty (analyzerProperty, true); }
    void setAnalyzer (bool on) { apvts.state.setProperty (analyzerProperty, on, nullptr); repaint(); }
    juce::Rectangle<float> analyzerButton() const { return getLocalBounds().toFloat().removeFromTop (22.0f).removeFromRight (84.0f).reduced (4.0f, 3.0f); }
    juce::Rectangle<float> listenButton() const { return analyzerButton().translated (-84.0f, 0.0f); }

    // LISTEN: monitoring, not a setting (the editor passes it to the engine and ends it with the window). It follows the selected band.
    std::function<void (int)> onListen; // the band to hear alone, or -1
    int listening = -1;
    void setListen (bool on)
    {
        listening = on ? selected : -1;
        if (onListen)
            onListen (listening);
        repaint();
    }

    // The editor's timer calls this: it takes what the audio thread has sent and updates the two traces. Off, nothing is read (and nothing is computed).
    void tick()
    {
        if (apvts.state != loadedState) // a session was loaded into the open window: another tree, and its own reference
            loadReference();
        else if (apvts.state.getProperty (referenceProperty).toString() != referenceText) // UNDO or REDO of a reference
            loadReference();
        endListenWithBand();
        if (! analyzerOn())
            return;
        const double fs = std::max (sampleRate(), 8000.0);
        if (fs != analyzerRate)
        {
            analyzerRate = fs;
            inTrace.setSampleRate (fs);
            outTrace.setSampleRate (fs);
        }
        inTrace.update (tapBefore);
        outTrace.update (tapAfter);
        followAnchor();
    }

    // ---- the reference: a target curve handed over by Themis' Copy EQ (PASTE), drawn dashed behind the analyser ----------------------------------------------------
    // Its shape is relative (0 dB is its own mean from kAnchorLoHz to kAnchorHiHz), so it is drawn at the level this track has there: that is what the ear
    // compares, the shape of the spectrum, not its loudness. It is kept with the session and cleared from the display's right-click menu.
    static constexpr double kAnchorLoHz = pdsp::BandGrid::kAnchorLoHz, kAnchorHiHz = pdsp::BandGrid::kAnchorHiHz;

    bool hasReference() const noexcept { return reference.valid(); }
    juce::String referenceLabel() const { return referenceName; }
    bool referenceAnchored() const noexcept { return anchorValid; }

    // An undo step of its own, unless it belongs to the one that is open (PASTE, which sets bands too).
    void setReference (const pdsp::LinkCurve& curve, bool ownStep = true)
    {
        if (! curve.valid())
            return;
        if (ownStep)
            ui::beginUndoStep (apvts, "Reference");
        reference = curve;
        referenceName = curve.name.empty() ? juce::String ("pasted") : juce::String (curve.name);
        referenceText = juce::String (pdsp::link::encode ({}, &curve));
        apvts.state.setProperty (referenceProperty, referenceText, apvts.undoManager);
        repaint();
    }

    void clearReference()
    {
        ui::beginUndoStep (apvts, "Clear the reference");
        reference = {};
        referenceName.clear();
        referenceText.clear();
        apvts.state.removeProperty (referenceProperty, apvts.undoManager);
        repaint();
    }

    // Where the reference sits at a frequency in the display's own dB (its anchor, and the analyser's tilt), for drawing and for the checks.
    float referenceDisplayDb (double hz) const
    {
        return (float) (reference.at (hz) - referenceMean + anchorDb) + inTrace.getTilt() * (float) std::log2 (hz / pdsp::SpectrumAnalyzer::tiltPivotHz);
    }

    std::function<void (int)> onSelect;
    int selected = 0;
    void select (int band)
    {
        selected = band;
        if (listening >= 0 && listening != band)
        {
            listening = band;
            if (onListen)
                onListen (listening);
        }
        if (onSelect)
            onSelect (band);
        repaint();
    }

    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().reduced (34.0f, 12.0f).withTrimmedBottom (10.0f); }
    float xOf (double hz) const { const auto r = plot(); return r.getX() + r.getWidth() * ui::FreqAxis::toNormalised ((float) hz); }
    float yOf (double db) const { const auto r = plot(); return r.getCentreY() - r.getHeight() * 0.5f * (float) (db / kCurveRangeDb); }
    double hzAt (float x) const { const auto r = plot(); return ui::FreqAxis::toHz (juce::jlimit (0.0f, 1.0f, (x - r.getX()) / r.getWidth())); }
    double dbAt (float y) const { const auto r = plot(); return juce::jlimit (-kCurveRangeDb, kCurveRangeDb, (r.getCentreY() - y) / (r.getHeight() * 0.5f) * kCurveRangeDb); }

    // Where a band's node is: on its gain, or on the 0 dB line for a band that has none.
    juce::Point<float> nodeOf (int band) const
    {
        const auto b = readParams (apvts).bands[(size_t) band];
        return { xOf (b.freqHz), yOf (hasGain (b.type) ? b.gainDb : 0.0) };
    }

    // The band whose node is nearest to a point, within the reach of a mouse; -1 if none. Of nodes on the same spot (a fresh duplicate and its original) the selected one.
    int nodeNear (juce::Point<float> p) const
    {
        int best = -1;
        float bestDistance = 16.0f;
        for (int i = 0; i < kBands; ++i)
        {
            const float d = nodeOf (i).getDistanceFrom (p) - (i == selected ? 0.5f : 0.0f);
            if (d < bestDistance)
            {
                best = i;
                bestDistance = d;
            }
        }
        return best;
    }

    // What dragging a node to a point does (the mouse calls it; the checks call it too).
    void dragTo (int band, juce::Point<float> p)
    {
        const auto& ids = bandIds (band);
        const auto type = readParams (apvts).bands[(size_t) band].type;
        set (ids.freq, (float) juce::jlimit (kMinHz, kMaxHz, hzAt (p.x)));
        if (hasGain (type))
            set (ids.gain, (float) dbAt (p.y));
    }

    // What double-clicking empty glass does: the first free band (the same order a PASTE uses for a bell) becomes a bell there, on. A click on the 0 dB line would add a band that does
    // nothing, so its gain is at least 1 dB either way. Returns the band, or -1 when all eight are in use.
    int addBandAt (juce::Point<float> p)
    {
        const auto now = readParams (apvts);
        std::array<bool, kBands> used {};
        for (const int slot : slotOrder (pdsp::LinkBand::Kind::bell))
        {
            if (! isFree (now, slot, used))
                continue;
            const auto& ids = bandIds (slot);
            const double gain = dbAt (p.y);
            ui::beginUndoStep (apvts, "Add band"); // the band's settings are one step
            setWithGesture (ids.type, (float) (int) Type::bell);
            setWithGesture (ids.freq, (float) juce::jlimit (kMinHz, kMaxHz, hzAt (p.x)));
            setWithGesture (ids.gain, (float) (std::fabs (gain) < 1.0 ? (gain < 0.0 ? -1.0 : 1.0) : gain));
            setWithGesture (ids.q, 1.0f);
            setWithGesture (ids.target, (float) (int) Target::stereo);
            setWithGesture (ids.on, 1.0f);
            select (slot);
            return slot;
        }
        return -1;
    }

    // Duplicate band (the node's right-click menu): the copy is selected, on top of the original, so a drag moves it away. Returns it, or -1 when no band is free.
    int duplicate (int band)
    {
        const int copy = duplicateBand (apvts, band);
        if (copy >= 0)
            select (copy);
        return copy;
    }

    // Delete / Backspace switches the selected band off: its settings stay, as its ON switch keeps them. The selection moves to the next band that is on
    // (wrapping round); with none on it stays here, and LISTEN, which follows it, ends. A text field that has the focus keeps the keys.
    bool keyPressed (const juce::KeyPress& key) override
    {
        const int code = key.getKeyCode();
        if (code != juce::KeyPress::deleteKey && code != juce::KeyPress::backspaceKey)
            return false;
        if (dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent()) != nullptr)
            return false;
        if (! readParams (apvts).bands[(size_t) selected].on)
            return false;

        ui::beginUndoStep (apvts, "Remove band");
        setWithGesture (bandIds (selected).on, 0.0f);
        for (int step = 1; step < kBands; ++step)
        {
            const int next = (selected + step) % kBands;
            if (readParams (apvts).bands[(size_t) next].on)
            {
                select (next);
                return true;
            }
        }
        if (listening >= 0)
            setListen (false);
        return true;
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus(); // so Delete reaches the display
        if (e.mods.isPopupMenu())
        {
            juce::PopupMenu menu;
            const int band = nodeNear (e.position);
            if (band >= 0)
            {
                const auto now = readParams (apvts);
                std::array<bool, kBands> used {};
                used[(size_t) band] = true;
                bool room = false;
                for (int i = 0; i < kBands; ++i)
                    room = room || isFree (now, i, used);
                menu.addItem (2, "Duplicate band", now.bands[(size_t) band].on && room);
                menu.addSeparator();
            }
            menu.addItem (1, hasReference() ? "Clear the reference (" + referenceName + ")" : juce::String ("No reference: PASTE Copy EQ from Themis"), hasReference());
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [this, band] (int chosen)
                                {
                                    if (chosen == 1)
                                        clearReference();
                                    else if (chosen == 2)
                                        duplicate (band);
                                });
            return;
        }
        if (analyzerButton().contains (e.position))
        {
            setAnalyzer (! analyzerOn());
            return;
        }
        if (listenButton().contains (e.position))
        {
            setListen (listening < 0);
            return;
        }
        dragged = nodeNear (e.position);
        if (dragged < 0)
            return;
        select (dragged);
        ui::beginUndoStep (apvts, "Band"); // a drag of a node, or the double-click that follows it, is one step
        for (auto* name : { &bandIds (dragged).freq, &bandIds (dragged).gain })
            apvts.getParameter (*name)->beginChangeGesture();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragged >= 0)
            dragTo (dragged, e.position);
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragged < 0)
            return;
        for (auto* name : { &bandIds (dragged).freq, &bandIds (dragged).gain })
            apvts.getParameter (*name)->endChangeGesture();
        dragged = -1;
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (analyzerButton().contains (e.position) || listenButton().contains (e.position))
            return;
        if (const int band = nodeNear (e.position); band >= 0)
        {
            const bool wasOn = apvts.getParameter (bandIds (band).on)->getValue() > 0.5f;
            setWithGesture (bandIds (band).on, wasOn ? 0.0f : 1.0f);
            select (band);
            if (wasOn && listening >= 0)
                setListen (false); // the band heard alone is off now
        }
        else if (plot().contains (e.position))
            addBandAt (e.position);
    }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (const int band = nodeNear (e.position); band >= 0)
        {
            const float q = readParams (apvts).bands[(size_t) band].q;
            ui::beginUndoStep (apvts, "Q"); // each wheel step is one undo step
            setWithGesture (bandIds (band).q, juce::jlimit (0.1f, 10.0f, q * std::pow (1.25f, w.deltaY > 0.0f ? 1.0f : -1.0f)));
            select (band);
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto glass = getLocalBounds().toFloat();
        ui::hw::drawGlass (g, glass, 4.0f, colours::accent);
        const auto r = plot();
        const auto params = readParams (apvts);
        const double fs = std::max (sampleRate(), 8000.0);

        g.setFont (ui::lcdFont (9.5f));
        for (int d = (int) -kCurveRangeDb; d <= (int) kCurveRangeDb; d += 6)
        {
            g.setColour (d == 0 ? colours::glassGrid.darker (0.25f) : colours::glassGrid);
            g.drawHorizontalLine ((int) yOf (d), r.getX(), r.getRight());
            g.setColour (colours::dim);
            g.drawText ((d > 0 ? "+" : "") + juce::String (d), juce::Rectangle<float> (glass.getX() + 4.0f, yOf (d) - 7.0f, 26.0f, 14.0f), juce::Justification::centredRight);
        }
        for (const double hz : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
        {
            g.setColour (colours::glassGrid);
            g.drawVerticalLine ((int) xOf (hz), r.getY(), r.getBottom());
            g.setColour (colours::dim);
            g.drawText (hz < 1000.0 ? juce::String ((int) hz) : juce::String ((int) (hz / 1000.0)) + "k", juce::Rectangle<float> (xOf (hz) - 16.0f, r.getBottom() + 1.0f, 32.0f, 11.0f), juce::Justification::centred);
        }

        if (analyzerOn())
        {
            drawTrace (g, inTrace, colours::dim.withAlpha (0.7f), colours::dim.withAlpha (0.12f));
            drawTrace (g, outTrace, colours::text.withAlpha (0.85f), colours::text.withAlpha (0.10f));
        }

        drawReference (g);

        const auto curve = [&] (const std::array<BandParams, kBands>& bands, Target path)
        {
            juce::Path p;
            const int steps = (int) r.getWidth();
            for (int i = 0; i <= steps; ++i)
            {
                const double hz = ui::FreqAxis::toHz ((float) i / (float) steps);
                const float y = juce::jlimit (r.getY(), r.getBottom(), yOf (responseDb (bands, fs, hz, path)));
                i == 0 ? p.startNewSubPath (r.getX(), y) : p.lineTo (r.getX() + (float) i, y);
            }
            return p;
        };
        bool split = false;
        for (int i = 0; i < kBands; ++i)
        {
            const auto& b = params.bands[(size_t) i];
            if (isIdentity (b))
                continue;
            split = split || b.target != Target::stereo;
            std::array<BandParams, kBands> alone {};
            for (auto& a : alone)
                a.on = false;
            alone[0] = b;
            alone[0].target = Target::mid;
            g.setColour (bandColour (i).withAlpha (i == selected ? 0.55f : 0.25f));
            g.strokePath (curve (alone, Target::mid), juce::PathStrokeType (1.0f));
        }
        if (split)
        {
            g.setColour (colours::accent.withAlpha (0.8f));
            g.strokePath (curve (params.bands, Target::side), juce::PathStrokeType (1.2f));
        }
        g.setColour (colours::highlight);
        g.strokePath (curve (params.bands, Target::mid), juce::PathStrokeType (1.8f));

        for (int i = 0; i < kBands; ++i)
        {
            const auto b = params.bands[(size_t) i];
            const auto c = nodeOf (i);
            const bool live = ! isIdentity (b) || b.on;
            g.setColour (colours::lit (bandColour (i)).withAlpha (live ? 1.0f : 0.35f));
            g.fillEllipse (c.x - 8.0f, c.y - 8.0f, 16.0f, 16.0f);
            g.setColour (bandColour (i).withAlpha (live ? 1.0f : 0.35f));
            g.drawEllipse (c.x - 8.0f, c.y - 8.0f, 16.0f, 16.0f, 1.5f);
            if (i == selected)
            {
                g.setColour (colours::text);
                g.drawEllipse (c.x - 11.0f, c.y - 11.0f, 22.0f, 22.0f, 1.5f);
            }
            g.setColour (colours::lampInk);
            g.setFont (ui::lcdFont (10.0f, juce::Font::bold));
            g.drawText (juce::String (i + 1), juce::Rectangle<float> (c.x - 8.0f, c.y - 8.0f, 16.0f, 16.0f), juce::Justification::centred);
        }
        const auto button = analyzerButton();
        ui::hw::drawPushButton (g, button, analyzerOn(), colours::accent);
        g.setColour (analyzerOn() ? colours::lampInk : colours::dim);
        g.setFont (ui::lcdFont (9.0f, juce::Font::bold));
        g.drawText ("ANALYZER", button, juce::Justification::centred);
        const auto listen = listenButton();
        ui::hw::drawPushButton (g, listen, listening >= 0, colours::highlight);
        g.setColour (listening >= 0 ? colours::lampInk : colours::dim);
        g.drawText ("LISTEN", listen, juce::Justification::centred);
        ui::hw::drawGlassOverlay (g, glass, 4.0f, false);
    }

private:
    // The band heard alone was switched off somewhere else (its strip, a preset, undo, the host): LISTEN ends with it. A band that was off when it was chosen stays.
    void endListenWithBand()
    {
        const bool on = listening >= 0 && apvts.getParameter (bandIds (listening).on)->getValue() > 0.5f;
        if (listening >= 0 && listening == heardBand && heardOn && ! on)
            setListen (false);
        heardBand = listening;
        heardOn = on;
    }

    void loadReference()
    {
        loadedState = apvts.state;
        referenceText = apvts.state.getProperty (referenceProperty).toString();
        reference = {};
        referenceName.clear();
        std::vector<pdsp::LinkBand> ignored;
        pdsp::LinkCurve c;
        if (pdsp::link::decode (apvts.state.getProperty (referenceProperty).toString().toStdString(), ignored, &c) && c.valid())
        {
            reference = c;
            referenceName = c.name.empty() ? juce::String ("pasted") : juce::String (c.name);
        }
    }

    // The mean level of what goes in over the anchor region, without the analyser's tilt, followed slowly (the analyser is already smoothed).
    void followAnchor()
    {
        if (! hasReference())
            return;
        double sum = 0.0, curveSum = 0.0;
        int n = 0;
        for (double hz = kAnchorLoHz; hz <= kAnchorHiHz; hz *= 1.122462048309373) // 1/6 octave
        {
            sum += inTrace.levelAtFrequency (hz) - inTrace.getTilt() * std::log2 (hz / pdsp::SpectrumAnalyzer::tiltPivotHz);
            curveSum += reference.at (hz);
            ++n;
        }
        referenceMean = curveSum / n;
        const double mean = sum / n;
        if (mean > pdsp::SpectrumAnalyzer::floorDb + 25.0f) // there is sound; in silence the last anchor stays
        {
            anchorDb = anchorValid ? anchorDb + 0.2 * (mean - anchorDb) : mean;
            anchorValid = true;
        }
    }

    void drawReference (juce::Graphics& g) const
    {
        if (! hasReference())
            return;
        const auto r = plot();
        juce::String text = "REFERENCE  " + referenceName.toUpperCase();
        if (analyzerOn() && anchorValid)
        {
            juce::Path line;
            const int width = (int) r.getWidth();
            for (int px = 0; px <= width; ++px)
            {
                const double hz = ui::FreqAxis::toHz ((float) px / (float) width);
                const float x = r.getX() + (float) px, y = analyzerY (referenceDisplayDb (hz));
                px == 0 ? line.startNewSubPath (x, y) : line.lineTo (x, y);
            }
            juce::Path dashed;
            const float dashes[] = { 6.0f, 4.0f };
            juce::PathStrokeType (1.8f).createDashedStroke (dashed, line, dashes, 2);
            g.setColour (colours::accent.withAlpha (0.9f));
            g.fillPath (dashed);
        }
        else
            text += analyzerOn() ? "  (WAITS FOR AUDIO)" : "  (NEEDS THE ANALYZER)";
        const auto font = ui::labelFont (10.0f);
        const float width = juce::GlyphArrangement::getStringWidth (font, text) + 30.0f;
        const juce::Rectangle<float> pill (r.getX() + 6.0f, r.getY() + 4.0f, width, 18.0f);
        g.setColour (colours::glass.withAlpha (0.9f));
        g.fillRoundedRectangle (pill, 9.0f);
        g.setColour (colours::accent.withAlpha (0.7f));
        g.drawRoundedRectangle (pill, 9.0f, 1.0f);
        ui::hw::drawLamp (g, { pill.getX() + 11.0f, pill.getCentreY() }, 3.5f, colours::accent, true);
        g.setFont (font);
        g.setColour (colours::accent);
        g.drawText (text, pill.withTrimmedLeft (22.0f).toNearestInt(), juce::Justification::centredLeft, false);
    }

    float analyzerY (float db) const
    {
        const auto r = plot();
        return r.getY() + (1.0f - (juce::jlimit (kAnalyzerTopDb - kAnalyzerRangeDb, kAnalyzerTopDb, db) - (kAnalyzerTopDb - kAnalyzerRangeDb)) / kAnalyzerRangeDb) * r.getHeight();
    }

    // A pixel narrower than a bin: interpolate; wider: the strongest bin it covers.
    void drawTrace (juce::Graphics& g, const pdsp::SpectrumAnalyzer& analyzer, juce::Colour line, juce::Colour fill) const
    {
        const auto r = plot();
        const int width = (int) r.getWidth();
        const float binHz = (float) analyzer.binFrequency (1);
        juce::Path path;
        for (int px = 0; px <= width; ++px)
        {
            const float f0 = ui::FreqAxis::toHz ((float) px / (float) width), f1 = ui::FreqAxis::toHz ((float) (px + 1) / (float) width);
            const float db = (f1 - f0) < binHz ? analyzer.levelAtFrequency (0.5 * (f0 + f1)) : analyzer.peakInRange (f0, f1);
            const float x = r.getX() + (float) px, y = analyzerY (db);
            px == 0 ? path.startNewSubPath (x, y) : path.lineTo (x, y);
        }
        juce::Path filled (path);
        filled.lineTo (r.getRight(), r.getBottom());
        filled.lineTo (r.getX(), r.getBottom());
        filled.closeSubPath();
        g.setColour (fill);
        g.fillPath (filled);
        g.setColour (line);
        g.strokePath (path, juce::PathStrokeType (1.2f));
    }

    // A change that is not a drag (a click, the wheel): the host sees it as one gesture, so it is one step in its automation recording and undo.
    void setWithGesture (const juce::String& pid, float value)
    {
        auto* p = apvts.getParameter (pid);
        p->beginChangeGesture();
        set (pid, value);
        p->endChangeGesture();
    }

    void set (const juce::String& pid, float value)
    {
        auto* p = apvts.getParameter (pid);
        p->setValueNotifyingHost (p->convertTo0to1 (value));
    }

    juce::AudioProcessorValueTreeState& apvts;
    std::function<double()> sampleRate;
    pdsp::StereoTap& tapBefore;
    pdsp::StereoTap& tapAfter;
    double analyzerRate = 0.0;
    inline static const juce::Identifier analyzerProperty { "analyzer" }, referenceProperty { "referenceCurve" };
    pdsp::LinkCurve reference;
    int heardBand = -1; // what LISTEN played at the last tick, and whether that band was on
    bool heardOn = false;
    juce::ValueTree loadedState; // the session the reference was read from, and its text there
    juce::String referenceText;
    juce::String referenceName;
    double anchorDb = 0.0, referenceMean = 0.0;
    bool anchorValid = false;
    int dragged = -1;
};
} // namespace apollo::gui
