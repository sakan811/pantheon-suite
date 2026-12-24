// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "DSP/Engine.h"
#include <juce_audio_processors/juce_audio_processors.h>

// The single source of truth for parameters: ids, ranges, defaults, choice lists, and readParams().
namespace aether
{
namespace id
{
inline const juce::String type { "type" }, preDelay { "predelay" }, size { "size" }, decay { "decay" }, lowRatio { "lowdecay" }, highRatio { "highdecay" }, early { "early" }, mod { "mod" },
    lowCut { "lowcut" }, highCut { "highcut" }, duck { "duck" }, width { "width" }, mix { "mix" };
}

inline const juce::StringArray typeNames { "Room", "Chamber", "Hall", "Plate" }; // kTypes, in order

inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    using namespace juce;
    using Attr = AudioParameterFloatAttributes;
    std::vector<std::unique_ptr<RangedAudioParameter>> p;
    const EngineParams d;

    const auto number = [] (const String& s) { const float v = s.trim().getFloatValue(); return s.containsIgnoreCase ("k") ? v * 1000.0f : v; };
    const auto percent = [] (float v, int) { return String (roundToInt (v * 100.0f)) + " %"; };
    const auto percentValue = [] (const String& s) { return s.trim().getFloatValue() / 100.0f; };
    const auto skewed = [] (float lo, float hi, float step, float centre) { NormalisableRange<float> r (lo, hi, step); r.setSkewForCentre (centre); return r; };
    // a cut at the end of its knob is out of the sound, and says so
    const auto lowText = [] (float v, int) { return v <= (float) kLowCutOff + 0.5f ? String ("Off") : (v < 1000.0f ? String (roundToInt (v)) + " Hz" : String (v / 1000.0f, 2) + " kHz"); };
    const auto lowValue = [number] (const String& s) { return s.containsIgnoreCase ("off") ? (float) kLowCutOff : number (s); };
    const auto highText = [] (float v, int) { return v >= (float) kHighCutOff - 1.0f ? String ("Off") : (v < 1000.0f ? String (roundToInt (v)) + " Hz" : String (v / 1000.0f, 1) + " kHz"); };
    const auto highValue = [number] (const String& s) { return s.containsIgnoreCase ("off") ? (float) kHighCutOff : number (s); };
    const auto decibels = [] (float v, int) { return String (v, 1) + " dB"; };
    const auto add = [&p] (const String& pid, const char* name, NormalisableRange<float> range, float def, auto text, auto value)
    { p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { pid, 1 }, name, range, def, Attr().withStringFromValueFunction (text).withValueFromStringFunction (value))); };
    const auto times = [] (float v, int) { return "x" + String (v, 2); };
    const auto timesValue = [] (const String& s) { return s.trim().trimCharactersAtStart ("xX").getFloatValue(); };

    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { id::type, 1 }, "Type", typeNames, (int) d.type));
    add (id::preDelay, "Pre-delay", skewed (0.0f, (float) kMaxPreDelayMs, 0.1f, 40.0f), d.preDelayMs, [] (float v, int) { return (v < 100.0f ? String (v, 1) : String (roundToInt (v))) + " ms"; }, number);
    add (id::size, "Size", { 0.0f, 1.0f, 0.001f }, d.size, percent, percentValue);
    add (id::decay, "Decay", skewed ((float) kMinDecayS, (float) kMaxDecayS, 0.01f, 2.0f), d.decayS, [] (float v, int) { return String (v, v < 10.0f ? 2 : 1) + " s"; },
         [] (const String& s) { const float v = s.trim().getFloatValue(); return s.containsIgnoreCase ("ms") ? v / 1000.0f : v; });
    add (id::lowRatio, "Low decay", skewed (0.25f, 2.0f, 0.01f, 1.0f), d.lowRatio, times, timesValue);
    add (id::highRatio, "High decay", { 0.1f, 1.0f, 0.01f }, d.highRatio, times, timesValue);
    add (id::early, "Early", { 0.0f, 1.0f, 0.001f }, d.early, percent, percentValue);
    add (id::mod, "Mod", { 0.0f, 1.0f, 0.001f }, d.mod, percent, percentValue);
    add (id::lowCut, "Low cut", skewed ((float) kLowCutOff, 1000.0f, 1.0f, 150.0f), d.lowCutHz, lowText, lowValue);
    add (id::highCut, "High cut", skewed (1000.0f, (float) kHighCutOff, 1.0f, 6000.0f), d.highCutHz, highText, highValue);
    add (id::duck, "Duck", { 0.0f, 24.0f, 0.1f }, d.duckDb, decibels, number);
    add (id::width, "Width", { 0.0f, 2.0f, 0.001f }, d.width, percent, percentValue);
    add (id::mix, "Mix", { 0.0f, 1.0f, 0.001f }, d.mix, percent, percentValue);
    return { p.begin(), p.end() };
}

// Reads the current values into the plain struct the engine consumes. Called per block on the audio thread.
inline EngineParams readParams (juce::AudioProcessorValueTreeState& s)
{
    const auto v = [&] (juce::StringRef pid) { return s.getRawParameterValue (pid)->load(); };
    EngineParams e;
    e.type = (Type) std::clamp ((int) v (id::type), 0, kNumTypes - 1);
    e.preDelayMs = v (id::preDelay);
    e.size = v (id::size);
    e.decayS = v (id::decay);
    e.lowRatio = v (id::lowRatio);
    e.highRatio = v (id::highRatio);
    e.early = v (id::early);
    e.mod = v (id::mod);
    e.lowCutHz = v (id::lowCut);
    e.highCutHz = v (id::highCut);
    e.duckDb = v (id::duck);
    e.width = v (id::width);
    e.mix = v (id::mix);
    return e;
}

// For the editor and the checks: set a parameter from its real value.
inline void setValue (juce::AudioProcessorValueTreeState& s, const juce::String& pid, float value)
{
    auto* p = s.getParameter (pid);
    p->setValueNotifyingHost (p->convertTo0to1 (value));
}
} // namespace aether
