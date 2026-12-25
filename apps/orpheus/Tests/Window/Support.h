// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// What the checks of the window share: synthetic mouse and keys, a window with the synthetic phrase open, and what it told or asked the user.

#pragma once

#include "Check.h"
#include "TestSignals.h"
#include "UI/MainComponent.h"

using namespace orpheus;
using namespace orpheus::gui;

inline juce::MouseEvent mouse (juce::Component& c, juce::Point<float> at, juce::Point<float> downAt, bool dragged, juce::ModifierKeys mods = {}, int clicks = 1)
{
    return { juce::Desktop::getInstance().getMainMouseSource(), at, mods,
             juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
             juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
             juce::MouseInputSource::defaultTiltY, &c, &c, juce::Time::getCurrentTime(),
             downAt, juce::Time::getCurrentTime(), clicks, dragged };
}

inline void dragFrom (juce::Component& view, juce::Point<float> from, juce::Point<float> to, juce::ModifierKeys mods = {})
{
    view.mouseDown (mouse (view, from, from, false, mods));
    for (int step = 1; step <= 8; ++step)
        view.mouseDrag (mouse (view, from + (to - from) * ((float) step / 8.0f), from, true, mods));
    view.mouseUp (mouse (view, to, from, true, mods));
}

inline void click (juce::Component& view, juce::Point<float> at, juce::ModifierKeys mods = {})
{
    view.mouseDown (mouse (view, at, at, false, mods));
    view.mouseUp (mouse (view, at, at, false, mods));
}

inline void doubleClick (juce::Component& view, juce::Point<float> at)
{
    view.mouseDown (mouse (view, at, at, false, {}, 2));
    view.mouseDoubleClick (mouse (view, at, at, false, {}, 2));
    view.mouseUp (mouse (view, at, at, false, {}, 2));
}

// What the window told the user instead of opening a dialog, and what it asked (the answer is gAnswer).
inline std::vector<juce::String> gErrors, gAsked;
inline bool gAnswer = false;

inline std::unique_ptr<MainComponent> makeBare()
{
    auto w = std::make_unique<MainComponent> (false);
    w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
    w->reportError = [] (const juce::String& m) { gErrors.push_back (m); };
    w->ask = [] (const juce::String& message, const juce::String&, std::function<void()> onOk)
    {
        gAsked.push_back (message);
        if (gAnswer)
            onOk();
    };
    return w;
}

// Lets the message loop run until the analysis the window started has been adopted.
inline void waitIdle (MainComponent& w)
{
    for (int waited = 0; w.isBusy() && waited < 120000; waited += 20)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
}

inline std::unique_ptr<MainComponent> makeWindow (bool chromatic = false, double detune = 0.0)
{
    auto w = makeBare();
    auto notes = test::outOfTunePhrase();
    if (detune != 0.0) // every note on the same off-grid: the singer is flat or sharp all the way through
        for (auto& n : notes)
        {
            n.midi = std::round (n.midi) + detune;
            n.vibratoCents = n.driftCents = 0.0; // a note that wanders has no single pitch to be off by
        }
    const auto voice = test::sing (notes, 7.0);
    juce::AudioBuffer<float> audio (1, (int) voice.audio.size());
    std::copy (voice.audio.begin(), voice.audio.end(), audio.getWritePointer (0));
    w->session.adoptAudio (std::move (audio), voice.rate, juce::File ("phrase.wav"));
    w->analyseNow();
    w->session.key.root = 0;
    w->session.key.scale = chromatic ? kChromatic : kMajor;
    return w;
}

inline bool sameAudio (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
        return false;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        if (std::memcmp (a.getReadPointer (ch), b.getReadPointer (ch), sizeof (float) * (size_t) a.getNumSamples()) != 0)
            return false;
    return true;
}

inline juce::Point<float> centreOf (MainComponent& w, size_t note) { return w.roll.noteRect (w.session.notes[note]).getCentre(); }
inline juce::KeyPress key (int code, juce::ModifierKeys mods = {}) { return { code, mods, 0 }; }
inline juce::KeyPress character (juce::juce_wchar c, juce::ModifierKeys mods = {}) { return { (int) c, mods, c }; }
