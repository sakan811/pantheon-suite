// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The processor's wiring: buses, latency, state and the call into the engine.

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <pantheon/ui/Scaled.h>

CastorProcessor::CastorProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, &undo, "STATE", castor::createLayout())
{
    programs.user.listening = [] (const juce::String& pid) { return pid == castor::id::listen; };
}

bool CastorProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& in = layouts.getMainInputChannelSet();
    return in == layouts.getMainOutputChannelSet() && (in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono());
}

void CastorProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.prepare (sampleRate);
    monoRight.assign ((size_t) std::max (samplesPerBlock, 1), 0.0f);
    setLatencySamples (0);
}

void CastorProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    auto params = castor::readParams (apvts);
    auto main = getBusBuffer (buffer, false, 0);
    const int n = main.getNumSamples();
    if (main.getNumChannels() >= 2)
        engine.process (main.getWritePointer (0), main.getWritePointer (1), n, params);
    else if (main.getNumChannels() == 1)
    {
        // Mono bus: the engine's left channel is the output, and BALANCE would only turn it down (there is no other channel to hear it against): it is ignored.
        params.balance = 0.0f;
        // Mono: both channels of the engine get the signal, in pieces the scratch channel holds (a host may send more than it promised).
        auto* x = main.getWritePointer (0);
        for (int start = 0; start < n;)
        {
            const int m = std::min (n - start, (int) monoRight.size());
            if (m <= 0)
                break; // not prepared: nothing to chunk with, and the loop would never advance
            std::copy (x + start, x + start + m, monoRight.begin());
            engine.process (x + start, monoRight.data(), m, params);
            start += m;
        }
    }
    if (main.getNumChannels() > 0)
        tapOut.push (main.getArrayOfReadPointers(), main.getNumChannels(), n);
    if (main.getNumChannels() >= 2) // after the goniometer's tap: the check changes what is heard, not what is drawn
        castor::applyListen (main.getWritePointer (0), main.getWritePointer (1), n, params.listen);
}

void CastorProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState(); // never into the live tree: the host may save on any thread
    programs.saveTo (state);
    ab.saveTo (state);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, dest);
}

void CastorProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
        {
            ui::loadSession (apvts, juce::ValueTree::fromXml (*xml));
            ab.loadFrom (apvts.state); // a session from before A / B has no abSlot: it opens on slot 0
            programs.loadFrom (apvts.state);
        }
}

juce::AudioProcessorEditor* CastorProcessor::createEditor() { return new ui::ScaledEditor<CastorEditor> (*this, apvts.state, *this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new CastorProcessor(); }
