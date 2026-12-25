// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The mouse, the keys and the menus of the equaliser's display, and what is under a point of it.

#include "EqView.h"

namespace iris::gui
{
void EqView::mouseMove (const juce::MouseEvent& e)
{
    hover = e.position;
    if (stripArea().contains (e.position))
        setMouseCursor (boundaryAt (e.position.x) >= 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor);
    else if (pillArea().contains (e.position) && anySolo())
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    else if (maskingPillArea (maskingStatus()).contains (e.position))
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    else
        setMouseCursor (nodeAt (e.position) >= 0 ? juce::MouseCursor::DraggingHandCursor
                        : resonanceAt (e.position) >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    repaint();
}

void EqView::mouseExit (const juce::MouseEvent&)
{
    hover = { -1.0f, -1.0f };
    repaint();
}

bool EqView::keyPressed (const juce::KeyPress& key)
{
    const int code = key.getKeyCode();
    if (code != juce::KeyPress::deleteKey && code != juce::KeyPress::backspaceKey)
        return false;
    if (dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent()) != nullptr)
        return false;
    if (! isBandOn (apvts, selected))
        return false;

    if (engine.monitor.soloBand.load() == selected)
        engine.monitor.soloBand = -1; // the solo is the engine's monitor, not a parameter: it ends with its band
    removeBand (apvts, selected);
    for (int step = 1; step < maxBands; ++step)
    {
        const int next = (selected + step) % maxBands;
        if (isBandOn (apvts, next))
        {
            setSelectedBand (next);
            break;
        }
    }
    return true;
}

void EqView::mouseDown (const juce::MouseEvent& e)
{
    drag = {};
    grabKeyboardFocus(); // so Delete reaches the view
    ui::beginUndoStep (apvts, "Drag"); // a drag of a node or a crossover is one step

    if (pillArea().contains (e.position) && anySolo())
    {
        clearSolos();
        return;
    }

    if (maskingPillArea (maskingStatus()).contains (e.position))
    {
        showMaskMenu();
        return;
    }

    if (stripArea().contains (e.position))
    {
        if (e.mods.isPopupMenu())
        {
            showStripMenu();
            return;
        }
        const int boundary = boundaryAt (e.position.x);
        if (boundary >= 0)
        {
            drag.kind = Drag::boundary;
            drag.index = boundary;
            drag.param = apvts.getParameter (id::crossover[(size_t) boundary]);
            drag.param->beginChangeGesture();
            return;
        }
        toggleRegion (regionAt (e.position.x), e.mods.isAltDown());
        return;
    }

    const int hit = nodeAt (e.position);
    if (hit >= 0)
        setSelectedBand (hit);

    if (e.mods.isPopupMenu())
    {
        if (hit >= 0) showBandMenu (hit);
        else          showSettingsMenu (e.position);
        return;
    }

    if (hit < 0)
        return;

    const auto& ids = bandIds (hit);
    const auto b = bandParamsOf (apvts, hit);
    drag.kind = Drag::node;
    drag.index = hit;
    drag.freq = apvts.getParameter (ids.freq);
    drag.gain = hasGain (b.type) ? apvts.getParameter (ids.gain) : nullptr;
    drag.startFreq = b.freq;
    drag.startGain = b.gainDb;
    drag.start = e.position;
    drag.freq->beginChangeGesture();
    if (drag.gain != nullptr)
        drag.gain->beginChangeGesture();
}

void EqView::mouseDrag (const juce::MouseEvent& e)
{
    if (drag.kind == Drag::boundary)
    {
        auto xo = crossovers();
        const int k = drag.index;
        const double lo = k == 0 ? minHz : xo[(size_t) k - 1] * 1.25, hi = k == numCrossovers - 1 ? maxHz : xo[(size_t) k + 1] / 1.25;
        const double hz = std::clamp ((double) FreqAxis::toHz (xNormalised (e.position.x)), lo, std::max (lo, hi));
        drag.param->setValueNotifyingHost (drag.param->convertTo0to1 ((float) hz));
        return;
    }

    if (drag.kind != Drag::node)
        return;

    const float fine = e.mods.isShiftDown() ? 0.2f : 1.0f;
    const auto plot = plotArea();
    const float dx = (e.position.x - drag.start.x) * fine / plot.getWidth();
    const double octaves = dx * std::log2 ((double) FreqAxis::maxHz / FreqAxis::minHz);
    const double hz = std::clamp (drag.startFreq * std::pow (2.0, octaves), minHz, maxHz);
    drag.freq->setValueNotifyingHost (drag.freq->convertTo0to1 ((float) hz));

    if (drag.gain != nullptr)
    {
        const double dGain = -(e.position.y - drag.start.y) * fine * 2.0 * gainScale.value() / plot.getHeight();
        const double gain = std::clamp (drag.startGain + dGain, (double) minGainDb, (double) maxGainDb);
        drag.gain->setValueNotifyingHost (drag.gain->convertTo0to1 ((float) gain));
    }
}

void EqView::mouseUp (const juce::MouseEvent&)
{
    if (drag.kind == Drag::boundary)
        drag.param->endChangeGesture();
    else if (drag.kind == Drag::node)
    {
        drag.freq->endChangeGesture();
        if (drag.gain != nullptr)
            drag.gain->endChangeGesture();
    }
    drag = {};
}

void EqView::mouseDoubleClick (const juce::MouseEvent& e)
{
    ui::beginUndoStep (apvts, "Reset");
    if (stripArea().contains (e.position))
    {
        const int boundary = boundaryAt (e.position.x);
        if (boundary >= 0)
            if (auto* p = apvts.getParameter (id::crossover[(size_t) boundary]))
                setParameter (*p, p->getDefaultValue());
        return;
    }
    if (const int hit = nodeAt (e.position); hit >= 0)
    {
        // The node goes back to flat and to Q 1 and stays where it is in frequency (a knob does the same on its own double-click).
        const auto& ids = bandIds (hit);
        if (hasGain (bandParamsOf (apvts, hit).type))
            setParameterValue (apvts, ids.gain, 0.0f);
        setParameterValue (apvts, ids.q, 1.0f);
        return;
    }
    if (const int r = resonanceAt (e.position); r >= 0)
        addResonanceBand (found[(size_t) r]);
    else if (const int c = clashLabelAt (e.position); c >= 0)
        addClashBand (clashes[(size_t) c]);
    else
        addBandAt (BandType::bell, e.position);
}

void EqView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const int band = nodeAt (e.position);
    if (band < 0)
        return;
    setSelectedBand (band);
    if (wheel.deltaY == 0.0f) // a sideways scroll is not a step up or down
        return;
    ui::beginUndoStep (apvts, "Wheel");

    const auto b = bandParamsOf (apvts, band);
    const auto& ids = bandIds (band);
    if (isCut (b.type))
    {
        if (auto* slope = apvts.getParameter (ids.slope))
        {
            const int next = juce::jlimit (0, 3, b.slope + (wheel.deltaY > 0.0f ? 1 : -1));
            setParameter (*slope, slope->convertTo0to1 ((float) next));
        }
        return;
    }
    if (auto* q = apvts.getParameter (ids.q))
        setParameter (*q, q->convertTo0to1 ((float) std::clamp (b.q * std::exp (wheel.deltaY * 2.5), 0.1, 18.0)));
}

int EqView::nodeAt (juce::Point<float> at) const
{
    const auto bands = readParams (apvts).bands;
    int best = -1;
    float bestDistance = nodeRadius + 3.0f;
    for (int i = 0; i < maxBands; ++i)
    {
        if (! bands[(size_t) i].on)
            continue;
        const float d = at.getDistanceFrom (nodePosition (bands[(size_t) i]));
        if (d < bestDistance || (d <= bestDistance && i == selected))
        {
            best = i;
            bestDistance = d;
        }
    }
    return best;
}

int EqView::regionAt (float x) const
{
    const auto xo = crossovers();
    int region = 0;
    for (int k = 0; k < numCrossovers; ++k)
        if (x >= xOf ((float) xo[(size_t) k]))
            region = k + 1;
    return region;
}

int EqView::boundaryAt (float x) const
{
    const auto xo = crossovers();
    int best = -1;
    float distance = 6.0f;
    for (int k = 0; k < numCrossovers; ++k)
    {
        const float d = std::fabs (x - xOf ((float) xo[(size_t) k]));
        if (d <= distance)
        {
            best = k;
            distance = d;
        }
    }
    return best;
}

void EqView::addBandAt (BandType type, juce::Point<float> at)
{
    const auto plot = plotArea();
    const double hz = FreqAxis::toHz (xNormalised (at.x));
    const double gain = hasGain (type) ? -(at.y - plot.getCentreY()) / (plot.getHeight() * 0.5) * gainScale.value() : 0.0;
    const int slot = addBand (apvts, type, hz, type == BandType::bell && std::fabs (gain) < 0.5 ? 0.0 : gain);
    if (slot >= 0)
        setSelectedBand (slot);
}

void EqView::showStripMenu()
{
    juce::PopupMenu menu;
    menu.addItem (1, "Clear region solo", engine.monitor.regions.load() != 0);
    menu.addItem (2, "Reset the crossovers");
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [this] (int result)
    {
        if (result == 1)
            engine.monitor.regions = 0u;
        else if (result == 2)
        {
            ui::beginUndoStep (apvts, "Reset crossovers");
            for (int k = 0; k < numCrossovers; ++k)
                if (auto* p = apvts.getParameter (id::crossover[(size_t) k]))
                    setParameter (*p, p->getDefaultValue());
        }
        repaint();
    });
}

void EqView::showBandMenu (int band)
{
    const auto b = bandParamsOf (apvts, band);
    const auto& ids = bandIds (band);
    juce::PopupMenu types, places;
    for (int t = 0; t < typeNames.size(); ++t)
        types.addItem (100 + t, typeNames[t], true, (int) b.type == t);
    for (int p = 0; p < placeNames.size(); ++p)
        places.addItem (200 + p, placeNames[p], true, (int) b.place == p);

    juce::PopupMenu menu;
    menu.addSubMenu ("Type", types);
    menu.addSubMenu ("Placement", places);
    menu.addItem (300, "Dynamic", hasGain (b.type), b.dynamic);
    menu.addSeparator();
    menu.addItem (400, "Solo band region", true, engine.monitor.soloBand.load() == band && engine.monitor.soloKind.load() == (int) SoloKind::band);
    menu.addItem (401, "Solo band curve", true, engine.monitor.soloBand.load() == band && engine.monitor.soloKind.load() == (int) SoloKind::curve);
    menu.addSeparator();
    menu.addItem (501, "Duplicate band", freeBandSlots (apvts) > 0);
    menu.addItem (500, "Remove band");

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [this, band, ids] (int result)
    {
        if (result >= 100 && result < 400)
            ui::beginUndoStep (apvts, "Band");
        if (result >= 100 && result < 200)
            setParameterValue (apvts, ids.type, (float) (result - 100));
        else if (result >= 200 && result < 300)
            setParameterValue (apvts, ids.place, (float) (result - 200));
        else if (result == 300)
            setParameterValue (apvts, ids.dyn, apvts.getRawParameterValue (ids.dyn)->load() > 0.5f ? 0.0f : 1.0f);
        else if (result == 400)
            toggleBandSolo (band, SoloKind::band);
        else if (result == 401)
            toggleBandSolo (band, SoloKind::curve);
        else if (result == 500)
            removeBand (apvts, band);
        else if (result == 501)
            if (const int copy = duplicateBand (apvts, band); copy >= 0)
                setSelectedBand (copy);
        repaint();
    });
}

void EqView::showSettingsMenu (juce::Point<float> at)
{
    juce::PopupMenu menu;
    int nextId = 1;
    std::vector<std::function<void()>> actions;

    for (int t = 0; t < typeNames.size(); ++t)
    {
        menu.addItem (nextId++, "Add " + typeNames[t] + " here");
        actions.push_back ([this, at, t] { addBandAt ((BandType) t, at); });
    }
    menu.addSeparator();
    juce::PopupMenu places;
    for (int p = 0; p < placeNames.size(); ++p)
    {
        places.addItem (nextId++, placeNames[p]);
        actions.push_back ([this, p] { setAllPlacements (apvts, p); });
    }
    menu.addSubMenu ("All bands to", places);
    menu.addSectionHeader ("Reference");
    menu.addItem (nextId++, learning ? "Keep what was learned" : "Learn a reference from what plays now");
    actions.push_back ([this] { toggleLearning(); });
    menu.addItem (nextId++, "Match to the reference", haveReference);
    actions.push_back ([this] { matchToReference(); });
    menu.addItem (nextId++, "Clear the reference", haveReference || learning);
    actions.push_back ([this] { clearReference(); });
    menu.addItem (nextId++, "Restart this track's average");
    actions.push_back ([this] { restartAverage(); });
    menu.addSectionHeader ("Mask against");
    addMaskSourceItems (menu, nextId, actions);
    menu.addItem (nextId++, "Why is there no masking?");
    actions.push_back ([this]
    {
        const auto text = maskingStatus (true);
        flash (text.isEmpty() ? "MASKING: " + juce::String ((int) clashes.size()) + " ZONE(S) SHOWN, DOUBLE-CLICK A LABEL FOR A BAND" : text);
    });
    for (Setting* setting : { &gainScale, &spectrumRange, &speed, &tilt, &markers, &referenceShown })
    {
        menu.addSeparator();
        menu.addSectionHeader (setting->title);
        for (size_t i = 0; i < setting->options.size(); ++i)
        {
            menu.addItem (nextId++, setting->options[i].label, true, (int) i == setting->selected);
            actions.push_back ([this, setting, i] { setting->selected = (int) i; applyAnalyzerSettings(); });
        }
    }

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [this, actions] (int result)
    {
        if (result > 0)
        {
            actions[(size_t) result - 1]();
            repaint();
        }
    });
}
} // namespace iris::gui
