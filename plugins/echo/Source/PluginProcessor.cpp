// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The processor's wiring: buses, latency, state and the call into the engine.

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <pantheon/ui/Scaled.h>

EchoProcessor::EchoProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, &undo, "STATE", echo::createLayout())
{
}

bool EchoProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    const auto mono = juce::AudioChannelSet::mono(), stereo = juce::AudioChannelSet::stereo();
    return (out == stereo && (in == stereo || in == mono)) || (out == mono && in == mono);
}

void EchoProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.prepare (sampleRate);
    monoRight.assign ((size_t) std::max (samplesPerBlock, 1), 0.0f);
}

double EchoProcessor::getTailLengthSeconds() const { return echo::tailSeconds (echo::readParams (apvts), hostBpm.load (std::memory_order_relaxed)); }

void EchoProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const auto params = echo::readParams (apvts);
    double bpm = 0.0;
    if (auto* head = getPlayHead())
        if (const auto position = head->getPosition())
            bpm = position->getBpm().orFallback (0.0);
    hostBpm.store (bpm, std::memory_order_relaxed);
    const int n = buffer.getNumSamples();
    if (getMainBusNumOutputChannels() >= 2 && buffer.getNumChannels() >= 2)
    {
        if (getMainBusNumInputChannels() == 1)
            buffer.copyFrom (1, 0, buffer, 0, 0, n); // one channel in: the same sound on both sides
        engine.process (buffer.getWritePointer (0), buffer.getWritePointer (1), n, params, bpm);
    }
    else if (buffer.getNumChannels() >= 1)
    {
        // Mono: both channels of the engine get the signal and what comes out of both is heard, in pieces the scratch channel holds (a host may send
        // more than it promised). The dry sound is the same on both, so the half of the sum is the dry sound itself.
        auto* x = buffer.getWritePointer (0);
        for (int start = 0; start < n;)
        {
            const int m = std::min (n - start, (int) monoRight.size());
            if (m <= 0)
                break; // not prepared: nothing to chunk with, and the loop would never advance
            std::copy (x + start, x + start + m, monoRight.begin());
            engine.process (x + start, monoRight.data(), m, params, bpm);
            for (int i = 0; i < m; ++i)
                x[start + i] = 0.5f * (x[start + i] + monoRight[(size_t) i]);
            start += m;
        }
    }
}

void EchoProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    // No latency to keep: the sound passes as it is, on both sides when one channel becomes two.
    if (getMainBusNumInputChannels() == 1 && buffer.getNumChannels() >= 2)
        buffer.copyFrom (1, 0, buffer, 0, 0, buffer.getNumSamples());
}

void EchoProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState(); // never into the live tree: the host may save on any thread
    programs.saveTo (state);
    ab.saveTo (state);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, dest);
}

void EchoProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
        {
            ui::loadSession (apvts, juce::ValueTree::fromXml (*xml));
            ab.loadFrom (apvts.state);
            programs.loadFrom (apvts.state);
        }
}

juce::AudioProcessorEditor* EchoProcessor::createEditor() { return new ui::ScaledEditor<EchoEditor> (*this, apvts.state, *this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new EchoProcessor(); }
