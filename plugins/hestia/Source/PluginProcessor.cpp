// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The processor's wiring: buses, latency, state and the call into the engine.

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <pantheon/ui/Scaled.h>

HestiaProcessor::HestiaProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                          .withInput  ("Sidechain", juce::AudioChannelSet::stereo(), false)),
      apvts (*this, &undo, "STATE", hestia::createLayout())
{
}

bool HestiaProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& in = layouts.getMainInputChannelSet();
    const auto side = layouts.inputBuses.size() > 1 ? layouts.getChannelSet (true, 1) : juce::AudioChannelSet::disabled();
    const bool sideOk = side.isDisabled() || side == juce::AudioChannelSet::stereo() || side == juce::AudioChannelSet::mono();
    return in == layouts.getMainOutputChannelSet() && (in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono()) && sideOk;
}

void HestiaProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.prepare (sampleRate);
    monoRight.assign ((size_t) std::max (samplesPerBlock, 1), 0.0f);
}

void HestiaProcessor::updateTrackProperties (const TrackProperties& properties)
{
    AudioProcessor::updateTrackProperties (properties);
    engine.setTrackName (properties.name.has_value() ? properties.name->toRawUTF8() : "");

    // AUTO ROLE by itself: once, on the first name the host gives. The rule is hestia::autoRoleOnName (RoleGuess.h); here only the state it reads.
    if (autoRoleDone || ! properties.name.has_value() || properties.name->isEmpty())
        return;
    autoRoleDone = true;
    const auto name = properties.name->toStdString();
    const bool untouched = ! sessionRestored && hestia::readParams (apvts).role == hestia::EngineParams().role; // a fresh instance, still on its default
    const auto role = hestia::autoRoleOnName (name, untouched);
    if (! role)
        return;
    ui::beginUndoStep (apvts, "AUTO ROLE"); // one UNDO step, as the button's
    auto* p = apvts.getParameter (hestia::id::role);
    p->beginChangeGesture();
    p->setValueNotifyingHost (p->convertTo0to1 ((float) (int) *role));
    p->endChangeGesture();
    autoRoleSet = true;
    autoRoleTo = *role;
    // Cut at a character, not in the middle of one (as Bus::setName does): the strip note shows this text.
    std::size_t len = std::min (name.size(), (std::size_t) hestia::kNameChars);
    if (len < name.size())
        while (len > 0 && (static_cast<unsigned char> (name[len]) & 0xC0) == 0x80)
            --len;
    autoRoleFrom = name.substr (0, len);
}

int HestiaProcessor::copyToMix()
{
    const auto params = hestia::readParams (apvts);
    hestia::Shared s;
    s.carveDb = params.carveDb;
    s.reachDb = params.reachDb;
    s.attackMs = params.attackMs;
    s.releaseMs = params.releaseMs;
    engine.copyToMix (params.group, s);
    hestia::Stem scratch[hestia::kMaxStems];
    return engine.slotIndex() >= 0 && params.group > 0 ? engine.busRef().gather (engine.slotIndex(), params.group, (std::uint32_t) juce::Time::getMillisecondCounter(), scratch) : 0;
}

void HestiaProcessor::handleAsyncUpdate()
{
    hestia::Shared s;
    if (! engine.takeBroadcast (s))
        return;
    ui::beginUndoStep (apvts, "COPY TO MIX"); // the four settings are one UNDO step
    for (const auto& [pid, value] : { std::pair<const juce::String&, float> { hestia::id::carve, s.carveDb }, { hestia::id::reach, s.reachDb },
                                      { hestia::id::attack, s.attackMs }, { hestia::id::release, s.releaseMs } })
    {
        auto* param = apvts.getParameter (pid);
        param->beginChangeGesture();
        param->setValueNotifyingHost (param->convertTo0to1 (value));
        param->endChangeGesture();
    }
}

void HestiaProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const auto params = hestia::readParams (apvts);
    const auto now = (std::uint32_t) juce::Time::getMillisecondCounter();

    // The sidechain is only listened to: it is one more stem of the mix, and it is never heard.
    const bool hasSide = getBusCount (true) > 1 && getBus (true, 1)->isEnabled();
    auto side = hasSide ? getBusBuffer (buffer, true, 1) : juce::AudioBuffer<float>();
    sidechainConnected.store (side.getNumChannels() > 0, std::memory_order_relaxed);
    const float* scL = side.getNumChannels() > 0 ? side.getReadPointer (0) : nullptr;
    const float* scR = side.getNumChannels() > 1 ? side.getReadPointer (1) : nullptr;

    auto main = getBusBuffer (buffer, false, 0);
    const int n = main.getNumSamples();
    if (main.getNumChannels() >= 2)
    {
        engine.process (main.getWritePointer (0), main.getWritePointer (1), n, params, now, scL, scR);
    }
    else if (main.getNumChannels() == 1)
    {
        // Mono: both channels of the engine get the signal, in pieces the scratch channel holds (a host may send more than it promised).
        auto* x = main.getWritePointer (0);
        for (int start = 0; start < n;)
        {
            const int m = std::min (n - start, (int) monoRight.size());
            if (m <= 0)
                break; // not prepared: nothing to chunk with, and the loop would never advance
            std::copy (x + start, x + start + m, monoRight.begin());
            engine.process (x + start, monoRight.data(), m, params, now, scL != nullptr ? scL + start : nullptr, scR != nullptr ? scR + start : nullptr);
            start += m;
        }
    }
    if (engine.broadcastPending())
        triggerAsyncUpdate();
}

void HestiaProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState(); // never into the live tree: the host may save on any thread
    programs.saveTo (state);
    ab.saveTo (state);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, dest);
}

void HestiaProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
        {
            sessionRestored = true; // from now on ROLE is the saved one: AUTO ROLE does not set it
            autoRoleSet = false;    // and a note about a choice made before the session was loaded does not apply to it
            auto tree = juce::ValueTree::fromXml (*xml);
            ab.loadFrom (tree); // a session from before A / B has no abSlot: it opens on slot 0
            ui::loadSession (apvts, tree);
            programs.loadFrom (apvts.state);
        }
}

juce::AudioProcessorEditor* HestiaProcessor::createEditor() { return new ui::ScaledEditor<HestiaEditor> (*this, apvts.state, *this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new HestiaProcessor(); }
