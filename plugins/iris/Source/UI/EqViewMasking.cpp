// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The masking view of the equaliser's display: what to mask against, its status in words, and the clash zones.

#include "EqView.h"

namespace iris::gui
{
void EqView::setMaskSource (const juce::String& label)
{
    apvts.state.setProperty (maskSourceKey, label, nullptr);
    syncMaskSource();
    flash (label.isEmpty() ? "MASKING AGAINST THE SIDECHAIN INPUT" : "MASKING AGAINST " + label.toUpperCase());
}

juce::String EqView::maskingStatus (bool help) const
{
    const bool peerMode = listener != nullptr && maskSource().isNotEmpty();
    const bool connected = peerMode ? peerFound
                                    : ((sidechainConnected != nullptr && sidechainConnected->load (std::memory_order_relaxed)) || masking.hearsOther());
    if (! connected)
    {
        if (peerMode)
            return "MASKING: '" + maskSource().toUpperCase() + "' IS NOT LOADED, WAITING FOR IT";
        if (! others.empty())
            return juce::String ((int) others.size()) + " OTHER IRIS FOUND: CLICK HERE TO MASK AGAINST ONE";
        if (sidechain == nullptr || ! help)
            return {};
        return "MASKING NEEDS ANOTHER TRACK: LOAD IRIS ON IT TOO, OR SEND IT TO THE SIDECHAIN INPUT";
    }
    const juce::String other = peerMode ? maskSource().toUpperCase() : juce::String ("THE SIDECHAIN");
    switch (masking.status())
    {
        case MaskingMeter::Status::silent:
            return "MASKING: PLAY THIS TRACK (NOTHING IS COMING IN)";
        case MaskingMeter::Status::otherSilent:
            return "MASKING: " + other + " IS SILENT, PLAY THE OTHER TRACK";
        case MaskingMeter::Status::measuring:
            return "MASKING: MEASURING " + juce::String (masking.measuredSeconds(), 1) + " / " + juce::String (MaskingMeter::kMinSeconds, 0) + " s";
        case MaskingMeter::Status::clear:
        {
            const auto o = masking.overlap();
            if (o.bands == 0)
                return "NO MASKING: THE TWO TRACKS ARE LOUD IN DIFFERENT RANGES";
            if (std::fabs (o.gapDb) > MaskingMeter::kCloseDb)
                return "NO MASKING: " + other + " IS " + juce::String (std::fabs (o.gapDb), 0) + " dB " + (o.gapDb > 0.0f ? "QUIETER" : "LOUDER")
                       + " WHERE BOTH ARE LOUD, SO ONE STANDS CLEAR";
            return "NO MASKING: ONE OF THE TWO STANDS CLEAR IN EVERY SHARED RANGE";
        }
        case MaskingMeter::Status::found:
            return peerMode ? "MASKING AGAINST " + other + ": " + juce::String ((int) clashes.size()) + " ZONE(S)" : juce::String();
    }
    return {};
}

void EqView::syncMaskSource()
{
    if (listener == nullptr)
        return;
    const auto want = maskSource().toStdString();
    if (want == listener->selected())
        return;
    listener->select (want);
    masking.reset();
    clashes.clear();
    peerFound = false;
    float l[256], r[256];
    for (bool f, p; listener->pull (l, r, 256, f, p) > 0;) {} // what the last source left behind
    for (auto& ch : peerBlock)
        ch.fill (0.0f);
    while (peerTap->channel[0].pull (peerBlock[0].data(), (int) peerBlock[0].size()) > 0 || peerTap->channel[1].pull (peerBlock[1].data(), (int) peerBlock[1].size()) > 0) {}
}

juce::Rectangle<float> EqView::maskingPillArea (const juce::String& text) const
{
    return text.isEmpty() ? juce::Rectangle<float>() : statusPillRect (plotArea(), text, false, plotArea().getBottom() - 38.0f);
}

void EqView::drawMaskingPill (juce::Graphics& g, juce::Rectangle<float> plot) const
{
    const auto text = maskingStatus();
    if (text.isNotEmpty())
        drawStatusPill (g, plot, text, masking.status() == MaskingMeter::Status::measuring, false, plot.getBottom() - 38.0f);
}

void EqView::addMaskSourceItems (juce::PopupMenu& menu, int& nextId, std::vector<std::function<void()>>& actions)
{
    if (selfPeer != nullptr)
        others = iris::PeerRegistry::get().others (selfPeer);
    const auto current = maskSource();
    menu.addItem (nextId++, "Sidechain input", true, current.isEmpty());
    actions.push_back ([this] { setMaskSource ({}); });
    bool listed = current.isEmpty();
    for (const auto& peerInfo : others)
    {
        const juce::String label (peerInfo.label);
        listed = listed || label == current;
        menu.addItem (nextId++, label + (peerInfo.playing ? "" : "  (silent)"), true, label == current);
        actions.push_back ([this, label] { setMaskSource (label); });
    }
    if (! listed)
    {
        menu.addItem (nextId++, current + "  (not loaded)", true, true);
        actions.push_back ([] {});
    }
    if (others.empty())
    {
        menu.addItem (nextId++, "No other Iris found: load one on another track", false);
        actions.push_back ([] {});
    }
}

void EqView::showMaskMenu()
{
    juce::PopupMenu menu;
    int nextId = 1;
    std::vector<std::function<void()>> actions;
    menu.addSectionHeader ("Mask against");
    addMaskSourceItems (menu, nextId, actions);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [this, actions] (int result)
    {
        if (result > 0)
        {
            actions[(size_t) result - 1]();
            repaint();
        }
    });
}

juce::Rectangle<float> EqView::clashLabel (const MaskingMeter::Clash& c) const
{
    const auto plot = plotArea();
    return { xOf ((float) c.centreHz) - 34.0f, plot.getY() + 26.0f, 68.0f, 15.0f };
}

void EqView::drawClashes (juce::Graphics& g, juce::Rectangle<float> plot) const
{
    for (const auto& c : clashes)
    {
        const float x0 = xOf ((float) c.loHz), x1 = xOf ((float) c.hiHz);
        g.setColour (colours::accent.withAlpha (0.10f));
        g.fillRect (x0, plot.getY(), x1 - x0, plot.getHeight());
        const auto label = clashLabel (c);
        g.setColour (colours::accent.withAlpha (0.85f));
        g.drawRoundedRectangle (label, 3.0f, 1.0f);
        g.setFont (ui::lcdFont (10.0f));
        g.drawText ("MASK " + juce::String (c.cutDb, 1), label, juce::Justification::centred, false);
    }
}

int EqView::clashLabelAt (juce::Point<float> at) const
{
    for (size_t i = 0; i < clashes.size(); ++i)
        if (clashLabel (clashes[i]).expanded (2.0f).contains (at))
            return (int) i;
    return -1;
}

void EqView::addClashBand (const MaskingMeter::Clash& c)
{
    const int slot = addBand (apvts, BandType::bell, c.centreHz, c.cutDb);
    if (slot < 0)
        return;
    setParameterValue (apvts, bandIds (slot).q, (float) c.q);
    setSelectedBand (slot);
}

juce::String EqView::clashTooltip (int i) const
{
    const auto& c = clashes[(size_t) i];
    return "This track and the sidechain are both loud from " + juce::String (juce::roundToInt (c.loHz)) + " to " + juce::String (juce::roundToInt (c.hiHz))
           + " Hz and within " + juce::String (MaskingMeter::kCloseDb, 0) + " dB of each other (here " + juce::String (c.ownDb, 1) + " against "
           + juce::String (c.otherDb, 1) + " dB), so they mask each other. Double-click to cut this track by " + juce::String (-c.cutDb, 1)
           + " dB there, which leaves the other one " + juce::String (MaskingMeter::kClearDb, 0) + " dB clear. Or cut the other track instead.";
}
} // namespace iris::gui
