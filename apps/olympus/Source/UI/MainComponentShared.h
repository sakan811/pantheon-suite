// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "MainComponent.h"
#include "../Export.h"
#include "../Mcp.h"

// Small helpers and the layout's numbers, shared by the MainComponent*.cpp files.
namespace olympus::gui
{
inline const char* const kAudioWildcard = "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.m4a;*.ogg;*.caf";
inline const char* const kImportWildcard = "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.m4a;*.ogg;*.caf;*.mid;*.midi";

// The master fader's tooltip: its current value, so the fader can be read without the mouse on the scale.
inline juce::String masterTooltip (double db)
{
    const juce::String value = db <= -100.0 ? juce::String ("-inf") : (db >= 0.0 ? "+" : "") + juce::String (db, 1);
    return "Master gain " + value + " dB (double-click for 0 dB)";
}
inline constexpr int kMargin = 16, kHeaderHeight = 116, kRowC = 80; // kRowC: the top bar's third row (the device, the position)
inline constexpr int kMonitorTop = kHeaderHeight + 2, kMonitorHeight = 28; // the MONITOR strip, under the header
inline constexpr int kBodyTop = kMonitorTop + kMonitorHeight + 8;
// the ticks the position text counts in (a display unit, not the tempo map's kTicksPerBeat)
inline constexpr int kDisplayTicksPerBeat = 960;

inline juce::String timeText (juce::int64 sample, double rate)
{
    const double s = rate > 0.0 ? (double) sample / rate : 0.0;
    const int minutes = (int) (s / 60.0);
    return juce::String (minutes).paddedLeft ('0', 2) + ":" + juce::String (std::fmod (s, 60.0), 2).paddedLeft ('0', 5);
}

// A box with many fields lays the last ones behind its buttons: it grows, and its buttons move down, until every field is above them.
// Called last, after the buttons are in and before the box is shown.
inline void keepFieldsAboveButtons (juce::Component& box)
{
    int fields = 0, buttons = box.getHeight();
    for (auto* c : box.getChildren())
        if (dynamic_cast<juce::TextButton*> (c) != nullptr) buttons = juce::jmin (buttons, c->getY());
        else if (c->isVisible() && (dynamic_cast<juce::ComboBox*> (c) != nullptr || dynamic_cast<juce::TextEditor*> (c) != nullptr || dynamic_cast<juce::ToggleButton*> (c) != nullptr))
            fields = juce::jmax (fields, c->getBottom());
    const int grow = fields + 12 - buttons;
    if (grow <= 0)
        return;
    box.setBounds (box.getBounds().withHeight (box.getHeight() + grow).translated (0, -grow / 2));
    for (auto* c : box.getChildren())
        if (dynamic_cast<juce::TextButton*> (c) != nullptr) c->setTopLeftPosition (c->getX(), c->getY() + grow);
}

// True when the device's output array has at least one non-null channel pointer.
inline bool hasValidOutputChannel (float* const* channels, int numChannels)
{
    if (channels == nullptr || numChannels <= 0)
        return false;
    for (int ch = 0; ch < numChannels; ++ch)
        if (channels[ch] != nullptr)
            return true;
    return false;
}

// Safely clears [startOffset, startOffset + numSamples) across all non-null channels of `buffer`.
inline void clearOutputRange (juce::AudioBuffer<float>& buffer, int startOffset, int numSamples)
{
    if (numSamples <= 0)
        return;
    const int numOut = buffer.getNumChannels();
    for (int ch = 0; ch < numOut; ++ch)
        if (auto* dst = buffer.getWritePointer (ch))
            juce::FloatVectorOperations::clear (dst + startOffset, numSamples);
}

// Routes a stereo chunk to an output buffer with arbitrary channel count (mono sum, stereo copy,
// or stereo copy + clear extra channels for 5.1/7.1/HDMI) while tolerating sparse null channel pointers.
inline void copyStereoToOutput (const juce::AudioSourceChannelInfo& info, int destOffset,
                         const juce::AudioBuffer<float>& stereo, int numSamples)
{
    if (info.buffer == nullptr || numSamples <= 0)
        return;
    const int numOut = info.buffer->getNumChannels();
    if (numOut <= 0)
        return;
    const float* srcL = stereo.getReadPointer (0);
    const float* srcR = stereo.getNumChannels() > 1 ? stereo.getReadPointer (1) : srcL;
    if (numOut == 1)
    {
        if (auto* dst = info.buffer->getWritePointer (0))
        {
            float* d = dst + destOffset;
            for (int i = 0; i < numSamples; ++i)
                d[i] = 0.5f * (srcL[i] + srcR[i]);
        }
        return;
    }
    if (auto* dstL = info.buffer->getWritePointer (0))
        juce::FloatVectorOperations::copy (dstL + destOffset, srcL, numSamples);
    if (auto* dstR = info.buffer->getWritePointer (1))
        juce::FloatVectorOperations::copy (dstR + destOffset, srcR, numSamples);
    for (int ch = 2; ch < numOut; ++ch)
        if (auto* dst = info.buffer->getWritePointer (ch))
            juce::FloatVectorOperations::clear (dst + destOffset, numSamples);
}

// "5.2.480  00:09.50": bar, beat and tick of the position (from the tempo map), then the time.
inline juce::String positionText (const Session& s, juce::int64 sample)
{
    const auto bb = s.tempo.barBeatAt ((double) sample);
    const int ticks = juce::jlimit (0, kDisplayTicksPerBeat - 1, (int) std::floor (bb.fraction * kDisplayTicksPerBeat + 1.0e-9));
    return juce::String (bb.bar) + "." + juce::String (bb.beat) + "." + juce::String (ticks).paddedLeft ('0', 3) + "  "
           + timeText (sample, s.sampleRate > 0.0 ? s.sampleRate : 48000.0);
}

// The tempo as the field shows it: a whole number without decimals, else one decimal.
inline juce::String bpmText (double bpm)
{
    if (std::abs (bpm - std::round (bpm)) < 0.05) return juce::String ((int) std::round (bpm));
    return juce::String (bpm, 1);
}

// The strip's read-out (the chain's latency) and the '+' button, from the strip's right end: the CORRECTION switch takes the last 176 px.
inline juce::Rectangle<int> monitorLatencyArea (juce::Rectangle<int> strip) { return { strip.getRight() - 176 - 8 - 120, strip.getY(), 120, strip.getHeight() }; }
inline int monitorPlusX (juce::Rectangle<int> strip) { return monitorLatencyArea (strip).getX() - 8 - 28; }

// Suffix shown on a slot item when its wet/dry blend is not 100% wet.
inline juce::String slotWetSuffix (float wet)
{
    if (wet >= 0.999f)
        return {};
    return "  (" + juce::String (juce::roundToInt (wet * 100.0f)) + "% wet)";
}

inline juce::juce_wchar lowerCase (juce::juce_wchar c) { return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c; }

// The tempo field's look: a glass display, deep pink figures, the bezel's brown round it.
inline void styleField (juce::TextEditor& field)
{
    field.setFont (ui::lcdFont (14.0f));
    field.setJustification (juce::Justification::centred);
    field.setColour (juce::TextEditor::backgroundColourId, colours::glass);
    field.setColour (juce::TextEditor::textColourId, colours::highlight);
    field.setColour (juce::TextEditor::outlineColourId, colours::brown);
    field.setColour (juce::TextEditor::focusedOutlineColourId, colours::highlight);
    field.setColour (juce::TextEditor::highlightColourId, colours::highlight.withAlpha (0.35f));
    field.setColour (juce::TextEditor::highlightedTextColourId, colours::highlight);
    field.setInputRestrictions (6, "0123456789.");
    field.setSelectAllWhenFocused (true);
}

// Audio thread. The gain of a pending fade in at `age` frames from its start: 0 for the `delay` frames a sound takes through the chains, then linear over
// kDeclickSamples (frame k of the ramp has gain k / kDeclickSamples), then 1.
inline float fadeInGain (int age, int delay)
{
    const int k = age - delay;
    if (k < 0)
        return 0.0f;
    if (k >= transport::kDeclickSamples)
        return 1.0f;
    return (float) k / (float) transport::kDeclickSamples;
}
} // namespace olympus::gui
