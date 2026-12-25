// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The display's timer, which reads the spectra and what is averaged from them, its settings, and the resonance markers.

#include "EqView.h"

namespace iris::gui
{
void EqView::applyAnalyzerSettings()
{
    for (auto* a : { &inTrace, &outTrace })
    {
        a->setTilt (tilt.value());
        a->setReleaseSeconds (speed.value());
    }
    for (Setting* setting : { &spectrumRange, &speed, &tilt, &gainScale, &markers, &referenceShown })
        apvts.state.setProperty (setting->property, setting->value(), nullptr);
}

void EqView::timerCallback()
{
    if (apvts.state != loadedState) // a session was loaded into the open window: another tree, with its own display settings and reference
    {
        learning = false; // it was listening to the session before
        loadFromState();
    }
    else if (referenceInState() != referenceText) // UNDO or REDO of a reference
        loadReference();

    // A band that is removed (or a preset that frees its slot) takes its solo with it; otherwise the pill would say SOLO while the
    // engine plays everything, and the solo would come back the moment a band was put in that slot again.
    if (const int soloed = engine.monitor.soloBand.load(); soloed >= 0 && ! isBandOn (apvts, soloed))
        engine.monitor.soloBand = -1;

    for (auto* a : { &inTrace, &outTrace })
        a->setSampleRate (sampleRate);

    inTrace.update (engine.tapIn);
    outTrace.update (engine.tapOut);

    // Twice a second is plenty for what is averaged over seconds.
    const bool refresh = ++findTicks >= 15;
    if (refresh)
        findTicks = 0;

    // What goes in, without the display's tilt: the resonances, the masking and the reference are all read from it.
    for (int i = 0; i < pdsp::SpectrumAnalyzer::numBins; ++i)
        untilted[(size_t) i] = untilt (inTrace, i);
    liveProfile.update (untilted.data(), pdsp::SpectrumAnalyzer::numBins, inTrace.binFrequency (1), 1.0f / 30.0f);
    if (learning)
        learnProfile.update (untilted.data(), pdsp::SpectrumAnalyzer::numBins, inTrace.binFrequency (1), 1.0f / 30.0f);
    if (noteTicks > 0 && --noteTicks == 0)
        note.clear();

    // Resonances are looked for in what goes in (what the bands are there to fix), without the display's tilt.
    if (markers.value() > 0.5f)
    {
        resonances.update (untilted.data(), pdsp::SpectrumAnalyzer::numBins, inTrace.binFrequency (1), 1.0f / 30.0f);
        if (refresh)
            found = resonances.find();
    }
    else
        found.clear();

    // Masking: this track against whatever arrives at the sidechain input, or against another Iris instance, both without the display's tilt.
    syncMaskSource();
    const bool peerMode = listener != nullptr && listener->selected().length() > 0;
    if (refresh)
        others = selfPeer != nullptr ? iris::PeerRegistry::get().others (selfPeer) : std::vector<iris::PeerInfo>();
    if (sidechain != nullptr || peerMode)
    {
        sideTrace.setSampleRate (sampleRate);
        sideTrace.setTilt (tilt.value());
        sideTrace.setReleaseSeconds (speed.value());
        bool playing = true;
        if (peerMode)
        {
            peerFound = false;
            for (bool found = false;;)
            {
                const int n = listener->pull (peerBlock[0].data(), peerBlock[1].data(), (int) peerBlock[0].size(), found, playing);
                peerFound = found;
                if (n <= 0)
                    break;
                const float* both[2] = { peerBlock[0].data(), peerBlock[1].data() };
                peerTap->push (both, 2, n);
            }
            sideTrace.update (*peerTap);
        }
        else if (sidechain != nullptr)
            sideTrace.update (*sidechain);
        for (int i = 0; i < pdsp::SpectrumAnalyzer::numBins; ++i)
            sideUntilted[(size_t) i] = peerMode && ! playing ? -200.0f : untilt (sideTrace, i); // a peer that stopped sends nothing, which would leave its last spectrum
        masking.update (untilted.data(), sideUntilted.data(), pdsp::SpectrumAnalyzer::numBins, inTrace.binFrequency (1), 1.0f / 30.0f);
        if (refresh)
            clashes = masking.clashes();
    }
    repaint();
}

void EqView::loadFromState()
{
    loadedState = apvts.state;
    for (Setting* setting : { &spectrumRange, &speed, &tilt, &gainScale, &markers, &referenceShown })
        setting->load (apvts.state);
    applyAnalyzerSettings();
    loadReference();
}

void EqView::drawResonances (juce::Graphics& g) const
{
    g.setFont (ui::lcdFont (10.0f));
    for (const auto& r : found)
    {
        const auto p = resonancePoint (r);
        juce::Path tri;
        tri.addTriangle (p.x - 5.0f, p.y - 14.0f, p.x + 5.0f, p.y - 14.0f, p.x, p.y - 5.0f);
        g.setColour (colours::warn.withAlpha (0.9f));
        g.fillPath (tri);
        g.drawText ("+" + juce::String (juce::roundToInt (r.prominenceDb)), juce::Rectangle<float> (p.x - 20.0f, p.y - 28.0f, 40.0f, 13.0f), juce::Justification::centred, false);
    }
}

juce::Point<float> EqView::resonancePoint (const ResonanceFinder::Resonance& r) const
{
    const float tiltDb = inTrace.getTilt() * (float) std::log2 (r.freqHz / 1000.0);
    return { xOf ((float) r.freqHz), spectrumY (r.levelDb + tiltDb) };
}

int EqView::resonanceAt (juce::Point<float> at) const
{
    for (size_t i = 0; i < found.size(); ++i)
        if (at.getDistanceFrom (resonancePoint (found[i]).translated (0.0f, -12.0f)) < 11.0f)
            return (int) i;
    return -1;
}

void EqView::addResonanceBand (const ResonanceFinder::Resonance& r)
{
    const int slot = addBand (apvts, BandType::bell, r.freqHz, 0.0);
    if (slot < 0)
        return;
    const auto& ids = bandIds (slot);
    setParameterValue (apvts, ids.q, (float) r.q);
    setParameterValue (apvts, ids.dyn, 1.0f);
    setParameterValue (apvts, ids.dynMode, (float) (int) DynMode::above);
    setParameterValue (apvts, ids.threshold, juce::jlimit (-60.0f, 0.0f, r.levelDb - 3.0f));
    setParameterValue (apvts, ids.ratio, 4.0f);
    setParameterValue (apvts, ids.range, -juce::jlimit (1.0f, 24.0f, r.prominenceDb));
    setSelectedBand (slot);
}

std::string EqView::resonanceTooltip (int i) const
{
    const auto& r = found[(size_t) i];
    return juce::String ("Resonance at " + juce::String (juce::roundToInt (r.freqHz)) + " Hz: " + juce::String (r.prominenceDb, 1)
                         + " dB above its neighbourhood for the last few seconds (Q about " + juce::String (r.q, 1)
                         + "). Double-click for a narrow dynamic bell that cuts it only while it rings. Turn the markers off in the right-click menu.").toStdString();
}
} // namespace iris::gui
