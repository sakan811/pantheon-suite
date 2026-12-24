// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "DSP/Engine.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <pantheon/dsp/BandLink.h>
#include <pantheon/ui/Undo.h>

// The single source of truth for parameters: ids, ranges, defaults, choice lists, and readParams().
namespace apollo
{
namespace id
{
inline const juce::String phase { "phase" }, out { "out" }, match { "match" }, pasteAmount { "pasteAmount" };
}

struct BandIds
{
    juce::String on, type, freq, gain, q, slope, target;
};

// b1_on ... b8_target. Stored in sessions and automation: never rename or remove one.
inline const BandIds& bandIds (int band)
{
    static const auto all = [] {
        std::array<BandIds, kBands> a;
        for (int i = 0; i < kBands; ++i)
        {
            const auto p = "b" + juce::String (i + 1) + "_";
            a[(size_t) i] = { p + "on", p + "type", p + "freq", p + "gain", p + "q", p + "slope", p + "target" };
        }
        return a;
    }();
    return all[(size_t) band];
}

inline const juce::StringArray typeNames { "Bell", "Low shelf", "High shelf", "High-pass", "Low-pass", "Notch" };
inline const juce::StringArray targetNames { "Stereo", "Mid", "Side" };
inline const juce::StringArray slopeNames { "12 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct" };
inline const juce::StringArray phaseNames { "Minimum", "Linear" };

// What each band is when a new instance opens: a high-pass and a low-pass at the ends (off), shelves, and four bells, all at 0 dB, so dragging a node does something at once.
inline BandParams defaultBand (int band)
{
    static const BandParams defaults[kBands] = {
        { false, Type::highPass, 30.0, 0.0, 0.707, 1, Target::stereo },    { true, Type::lowShelf, 100.0, 0.0, 0.707, 0, Target::stereo },
        { true, Type::bell, 250.0, 0.0, 1.0, 0, Target::stereo },          { true, Type::bell, 1000.0, 0.0, 1.0, 0, Target::stereo },
        { true, Type::bell, 3000.0, 0.0, 1.0, 0, Target::stereo },         { true, Type::bell, 6000.0, 0.0, 1.0, 0, Target::stereo },
        { true, Type::highShelf, 10000.0, 0.0, 0.707, 0, Target::stereo }, { false, Type::lowPass, 18000.0, 0.0, 0.707, 1, Target::stereo } };
    return defaults[band];
}

inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    using namespace juce;
    using Attr = AudioParameterFloatAttributes;
    std::vector<std::unique_ptr<RangedAudioParameter>> p;

    const auto db = [] (float v, int) { return (v > 0.04f ? "+" : "") + String (v, 1) + " dB"; };
    const auto hz = [] (float v, int) { return v < 1000.0f ? String (roundToInt (v)) + " Hz" : String (v / 1000.0f, v < 10000.0f ? 2 : 1) + " kHz"; };
    const auto hzValue = [] (const String& s)
    {
        const auto t = s.trim();
        const float v = t.getFloatValue();
        return t.containsIgnoreCase ("k") ? v * 1000.0f : v;
    };
    NormalisableRange<float> freqRange (20.0f, 20000.0f, 0.1f), qRange (0.1f, 10.0f, 0.01f);
    freqRange.setSkewForCentre (1000.0f);
    qRange.setSkewForCentre (1.0f);

    for (int i = 0; i < kBands; ++i)
    {
        const auto& ids = bandIds (i);
        const auto d = defaultBand (i);
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids.on, 1 }, "Band " + String (i + 1) + " On", d.on));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids.type, 1 }, "Band " + String (i + 1) + " Type", typeNames, (int) d.type));
        p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ids.freq, 1 }, "Band " + String (i + 1) + " Frequency", freqRange, (float) d.freqHz,
                                                             Attr().withStringFromValueFunction (hz).withValueFromStringFunction (hzValue)));
        p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ids.gain, 1 }, "Band " + String (i + 1) + " Gain", NormalisableRange<float> ((float) -kMaxGainDb, (float) kMaxGainDb, 0.1f),
                                                             (float) d.gainDb, Attr().withStringFromValueFunction (db)));
        p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ids.q, 1 }, "Band " + String (i + 1) + " Q", qRange, (float) d.q,
                                                             Attr().withStringFromValueFunction ([] (float v, int) { return String (v, 2); })));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids.slope, 1 }, "Band " + String (i + 1) + " Slope", slopeNames, d.slope));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids.target, 1 }, "Band " + String (i + 1) + " Channels", targetNames, (int) d.target));
    }
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { id::phase, 1 }, "Phase", phaseNames, 0));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id::out, 1 }, "Output", NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f, Attr().withStringFromValueFunction (db)));
    // Version 2: a session saved before it opens with GAIN MATCH off, which is how it always sounded.
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { id::match, 2 }, "Gain Match", false));
    // Version 2: a session saved before it opens at 100 %, which is how PASTE always took the gain. Not automatable: it only matters when PASTE is clicked.
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id::pasteAmount, 2 }, "Paste Amount", NormalisableRange<float> (0.0f, 100.0f, 1.0f), 100.0f,
                                                         Attr().withLabel ("%").withAutomatable (false)));
    return { p.begin(), p.end() };
}

// Reads the current values into the plain struct the engine consumes. Called per block on the audio thread.
inline EngineParams readParams (juce::AudioProcessorValueTreeState& s)
{
    const auto v = [&] (const juce::String& pid) { return s.getRawParameterValue (pid)->load(); };
    EngineParams e;
    for (int i = 0; i < kBands; ++i)
    {
        const auto& ids = bandIds (i);
        auto& b = e.bands[(size_t) i];
        b.on = v (ids.on) > 0.5f;
        b.type = (Type) std::clamp ((int) v (ids.type), 0, kNumTypes - 1);
        b.freqHz = v (ids.freq);
        b.gainDb = v (ids.gain);
        b.q = v (ids.q);
        b.slope = std::clamp ((int) v (ids.slope), 0, kNumSlopes - 1);
        b.target = (Target) std::clamp ((int) v (ids.target), 0, kNumTargets - 1);
    }
    e.phase = (Phase) std::clamp ((int) v (id::phase), 0, kNumPhases - 1);
    e.outDb = v (id::out);
    e.match = v (id::match) > 0.5f;
    return e;
}

// For the editor and the checks: set a parameter from its real value.
inline void setValue (juce::AudioProcessorValueTreeState& s, const juce::String& pid, float value)
{
    auto* p = s.getParameter (pid);
    p->setValueNotifyingHost (p->convertTo0to1 (value));
}

// Switches every band that is on off, as one undo step ("Clear bands"). Returns how many were on; with none on nothing is changed and no step is opened.
// LISTEN is not a parameter: the editor ends it when it clears (CLEAR ALL in PluginEditor.cpp).
inline int clearBands (juce::AudioProcessorValueTreeState& s)
{
    const auto now = readParams (s);
    int count = 0;
    for (const auto& b : now.bands)
        count += b.on ? 1 : 0;
    if (count == 0)
        return 0;

    ui::beginUndoStep (s, "Clear bands");
    for (int i = 0; i < kBands; ++i)
        if (now.bands[(size_t) i].on)
            setValue (s, bandIds (i).on, 0.0f);
    return count;
}

// ---- PASTE: the bands another plugin of the repository copied (pdsp::link: Themis' COPY on a plan item, and its Copy EQ) ------------------------------

// What a paste did, for the line the editor says.
struct PasteResult
{
    std::vector<int> slots; // the bands that were set, in the order they came
    int skipped = 0;        // a harmonic fill (Hephaestus'), a band on one channel (Apollo has Stereo, Mid and Side), or no free band left
    bool curve = false;     // the text carried a target curve (it becomes the display's reference: see CurveView)
    std::string curveName;
    int percent = 100;      // PASTE AMOUNT when it was clicked: the share of each bell's or shelf's gain that came in
};

// A band is free for a paste when it does nothing now (off, or a bell or shelf at 0 dB): the default high-pass and low-pass, the shelves and the bells all are.
inline bool isFree (const EngineParams& now, int band, const std::array<bool, kBands>& used)
{
    return ! used[(size_t) band] && isIdentity (now.bands[(size_t) band]);
}

// Which band a kind of band goes in first, so a paste lands where the defaults are: the cuts at the ends, the shelves beside them, bells in the middle.
inline std::array<int, kBands> slotOrder (pdsp::LinkBand::Kind k)
{
    using K = pdsp::LinkBand::Kind;
    switch (k)
    {
        case K::lowCut:    return { 0, 1, 2, 3, 4, 5, 6, 7 };
        case K::highCut:   return { 7, 6, 5, 4, 3, 2, 1, 0 };
        case K::lowShelf:  return { 1, 2, 3, 4, 5, 6, 0, 7 };
        case K::highShelf: return { 6, 5, 4, 3, 2, 1, 7, 0 };
        default:           return { 2, 3, 4, 5, 1, 6, 0, 7 };
    }
}

// Copies band `band` (type, frequency, gain, Q, slope and channels) into the first free band, the order a PASTE uses, as one undo step. Returns the new band, or -1 when the band is
// off or none is free. The copy sits exactly on the original: the user then moves it.
inline int duplicateBand (juce::AudioProcessorValueTreeState& s, int band)
{
    using K = pdsp::LinkBand::Kind;
    const auto now = readParams (s);
    const auto& from = now.bands[(size_t) band];
    if (! from.on)
        return -1;
    std::array<bool, kBands> used {};
    used[(size_t) band] = true; // a bell at 0 dB counts as free, the one being copied does not
    const auto kind = from.type == Type::highPass ? K::lowCut : from.type == Type::lowPass ? K::highCut : from.type == Type::lowShelf ? K::lowShelf : from.type == Type::highShelf ? K::highShelf : K::bell;
    for (const int slot : slotOrder (kind))
    {
        const auto& there = now.bands[(size_t) slot];
        if (! isFree (now, slot, used) || (there.on && there.type == from.type && std::fabs (there.freqHz - from.freqHz) < 0.1)) // the second: an earlier copy, still at 0 dB
            continue;
        ui::beginUndoStep (s, "Duplicate band");
        const auto &a = bandIds (band), &b = bandIds (slot);
        setValue (s, b.on, 0.0f); // off until it is whole, so the audio thread never plays it half made
        const std::pair<const juce::String*, const juce::String*> pairs[] = { { &a.type, &b.type }, { &a.freq, &b.freq }, { &a.gain, &b.gain }, { &a.q, &b.q }, { &a.slope, &b.slope }, { &a.target, &b.target } };
        for (const auto& [src, dst] : pairs)
            setValue (s, *dst, s.getRawParameterValue (*src)->load());
        setValue (s, b.on, 1.0f);
        return slot;
    }
    return -1;
}

inline PasteResult pasteBands (juce::AudioProcessorValueTreeState& s, const juce::String& text)
{
    PasteResult result;
    std::vector<pdsp::LinkBand> bands;
    pdsp::LinkCurve curve;
    if (! pdsp::link::decode (text.toStdString(), bands, &curve))
        return result; // unusable text: no undo step
    ui::beginUndoStep (s, "Paste bands");
    result.curve = curve.valid();
    result.curveName = curve.name;
    const float amount = s.getRawParameterValue (id::pasteAmount)->load();
    result.percent = (int) std::lround (amount);
    const double strength = amount / 100.0; // 1.0 at the default: the gain is then what the link says, bit for bit
    std::array<bool, kBands> used {};
    using K = pdsp::LinkBand::Kind;
    using P = pdsp::LinkBand::Place;
    for (const auto& b : bands)
    {
        if (b.kind == K::fill || b.place == P::left || b.place == P::right)
        {
            ++result.skipped;
            continue;
        }
        const auto now = readParams (s);
        int slot = -1;
        for (const int candidate : slotOrder (b.kind))
            if (slot < 0 && isFree (now, candidate, used))
                slot = candidate;
        if (slot < 0)
        {
            ++result.skipped;
            continue;
        }
        const auto type = b.kind == K::lowShelf ? Type::lowShelf : b.kind == K::highShelf ? Type::highShelf
                        : b.kind == K::lowCut ? Type::highPass : b.kind == K::highCut ? Type::lowPass : Type::bell; // the link's "low cut" is a high-pass
        const auto& ids = bandIds (slot);
        setValue (s, ids.type, (float) (int) type);
        setValue (s, ids.freq, (float) std::clamp (b.freq, kMinHz, kMaxHz));
        setValue (s, ids.gain, hasGain (type) ? (float) std::clamp (b.gainDb * b.amount * strength, -kMaxGainDb, kMaxGainDb) : 0.0f); // amount: how much of the gain to take; PASTE AMOUNT scales it again
        setValue (s, ids.q, (float) std::clamp (hasSlope (type) ? 0.7071 : b.q, 0.1, 10.0));
        setValue (s, ids.slope, (float) std::clamp ((int) std::lround (b.slopeDbPerOct / 12.0) - 1, 0, kNumSlopes - 1));
        setValue (s, ids.target, (float) (b.place == P::mid ? (int) Target::mid : b.place == P::side ? (int) Target::side : (int) Target::stereo));
        setValue (s, ids.on, 1.0f);
        used[(size_t) slot] = true;
        result.slots.push_back (slot);
    }
    return result;
}

// The line the editor says about a paste.
inline std::string pasteSaid (const PasteResult& r)
{
    if (r.slots.empty() && ! r.curve && r.skipped == 0)
        return "Nothing to paste: copy bands in Themis first (COPY on a plan item, or Copy EQ).";
    std::string said = "Pasted " + std::to_string (r.slots.size()) + (r.slots.size() == 1 ? " band" : " bands");
    if (! r.slots.empty())
    {
        said += " (";
        for (size_t i = 0; i < r.slots.size(); ++i)
            said += (i ? ", " : "") + std::to_string (r.slots[i] + 1);
        said += ")";
        if (r.percent < 100)
            said += " at " + std::to_string (r.percent) + "% gain";
    }
    if (r.curve)
        said += " and the target curve" + (r.curveName.empty() ? std::string() : ": " + r.curveName);
    said += r.skipped > 0 ? "; " + std::to_string (r.skipped) + " left out (a fill band is Hephaestus', a left or right band is for Iris, or no band was free)." : ".";
    return said;
}
} // namespace apollo
