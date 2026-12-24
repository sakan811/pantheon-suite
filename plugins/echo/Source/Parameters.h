// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "DSP/Engine.h"
#include <juce_audio_processors/juce_audio_processors.h>

// The single source of truth for parameters: ids, ranges, defaults, choice lists, and readParams().
namespace echo
{
namespace id
{
inline const juce::String sync { "sync" }, time { "time" }, division { "division" }, offset { "offset" }, mode { "mode" }, feedback { "feedback" }, lowCut { "lowcut" }, highCut { "highcut" },
    drive { "drive" }, modDepth { "mod" }, modRate { "rate" }, duck { "duck" }, width { "width" }, mix { "mix" };
}

inline const juce::StringArray modeNames { "Stereo", "Ping-pong", "Mono" };
inline const juce::StringArray divisionNames { "1/32", "1/16 T", "1/16", "1/8 T", "1/16 D", "1/8", "1/4 T", "1/8 D", "1/4", "1/2 T", "1/4 D", "1/2", "1/2 D", "1/1" }; // kDivisionBeats, in order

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
    const auto ms = [] (float v, int) { return v < 100.0f ? String (v, 1) + " ms" : (v < 1000.0f ? String (roundToInt (v)) + " ms" : String (v / 1000.0f, 2) + " s"); };
    const auto msValue = [] (const String& s) { const auto t = s.trim(); const float v = t.getFloatValue(); return t.endsWithIgnoreCase ("s") && ! t.endsWithIgnoreCase ("ms") ? v * 1000.0f : v; };

    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { id::sync, 1 }, "Sync", d.sync));
    add (id::time, "Time", skewed ((float) kMinTimeMs, (float) kMaxTimeMs, 0.1f, 300.0f), d.timeMs, ms, msValue);
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { id::division, 1 }, "Note", divisionNames, d.division));
    add (id::offset, "Offset", { -50.0f, 50.0f, 0.1f }, d.offsetMs, [] (float v, int) { return (v > 0.0f ? "+" : "") + String (v, 1) + " ms"; }, number);
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { id::mode, 1 }, "Mode", modeNames, (int) d.mode));
    add (id::feedback, "Feedback", { 0.0f, 1.0f, 0.001f }, d.feedback, percent, percentValue);
    add (id::lowCut, "Low cut", skewed ((float) kLowCutOff, 2000.0f, 1.0f, 200.0f), d.lowCutHz, lowText, lowValue);
    add (id::highCut, "High cut", skewed (500.0f, (float) kHighCutOff, 1.0f, 4000.0f), d.highCutHz, highText, highValue);
    add (id::drive, "Drive", { 0.0f, 1.0f, 0.001f }, d.drive, percent, percentValue);
    add (id::modDepth, "Mod", { 0.0f, 1.0f, 0.001f }, d.modDepth, percent, percentValue);
    add (id::modRate, "Rate", skewed (0.05f, 8.0f, 0.01f, 1.0f), d.modRateHz, [] (float v, int) { return String (v, 2) + " Hz"; }, number);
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
    e.sync = v (id::sync) > 0.5f;
    e.timeMs = v (id::time);
    e.division = std::clamp ((int) v (id::division), 0, kNumDivisions - 1);
    e.offsetMs = v (id::offset);
    e.mode = (Mode) std::clamp ((int) v (id::mode), 0, kNumModes - 1);
    e.feedback = v (id::feedback);
    e.lowCutHz = v (id::lowCut);
    e.highCutHz = v (id::highCut);
    e.drive = v (id::drive);
    e.modDepth = v (id::modDepth);
    e.modRateHz = v (id::modRate);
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
} // namespace echo
