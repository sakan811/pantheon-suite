// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Builds the editor on the real processor and checks what a host and a user would meet: the parameters, the name, MIDI -> audio,
// the controls layout, presets, A/B compare, undo/redo, audition keyboard, state round-trip, and advice notes.

#include "Advice.h"
#include "Check.h"
#include "PluginEditor.h"
#include "../../../shared/ui/Tests/PresetChecks.h"
#include <cmath>
#include <cstring>
#include <pantheon/ui/Scaled.h>
#include <vector>

using namespace selene;
using test::check;
using test::fmt;

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    const ui::checks::PresetSandbox presetSandbox; // the user's own presets are never read or written here
    std::printf ("Selene Poly UI check\n");

    SeleneProcessor proc;
    proc.setPlayConfigDetails (0, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);

    check (proc.getName() == juce::String (gui::kProjectWord) + " " + gui::kPluginWord,
           "the reported name is Selene Poly");
    check (proc.acceptsMidi() && ! proc.producesMidi() && ! proc.isMidiEffect(),
           "processor accepts MIDI and is a stereo synth (not MIDI effect)");
    check (proc.getParameters().size() == 44,
           fmt ("%d parameters (expected 44)", proc.getParameters().size()));
    check (voiceModeNames.size() == kNumVoiceModes && oscWaveNames.size() == kNumOscWaves
               && filterModeNames.size() == kNumFilterModes && lfoWaveNames.size() == kNumLfoWaves
               && chorusModeNames.size() == kNumChorusModes && stringTypeNames.size() == kNumStringTypes && stringPlayNames.size() == (int) StringPlay::keys + 1,
           "choice lists match engine enums");

    // Audio output on MIDI NoteOn and silence after NoteOff
    {
        SeleneProcessor q;
        q.setPlayConfigDetails (0, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        setValue (q.apvts, id::ampAttack, 1.0f);
        setValue (q.apvts, id::ampRelease, 20.0f);
        setValue (q.apvts, id::echoMix, 0.0f);

        juce::AudioBuffer<float> buf (2, 512);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.9f), 0);

        float onPeak = 0.0f;
        for (int b = 0; b < 20; ++b)
        {
            q.processBlock (buf, midi);
            midi.clear();
            onPeak = std::max (onPeak, buf.getMagnitude (0, 512));
        }

        midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
        for (int b = 0; b < 120; ++b)
        {
            q.processBlock (buf, midi);
            midi.clear();
        }
        const float tailPeak = buf.getMagnitude (0, 512);
        check (onPeak > 0.05f && tailPeak < 1e-4f && q.engine.activeVoices.load() == 0,
               fmt ("MIDI NoteOn produces audio (peak %.3f) and NoteOff decays to silence (tail %.2e)", onPeak, tailPeak));
    }

    // Editor aspect ratio, visibility, bounds containment, and non-overlap
    {
        std::unique_ptr<juce::AudioProcessorEditor> holder (proc.createEditor());
        auto& editor = ui::innerOf<SeleneEditor> (*holder);
        editor.setVisible (true);

        check (ui::hasEditorAspect (editor.getWidth(), editor.getHeight()) && editor.getWidth() == 1280 && editor.getHeight() == 800,
               fmt ("editor is 16:10 at %dx%d", editor.getWidth(), editor.getHeight()));

        const auto checkNonOverlapping = [&] (const char* groupName, std::initializer_list<juce::Component*> items)
        {
            std::vector<juce::Rectangle<int>> rects;
            bool ok = true;
            for (auto* c : items)
            {
                const auto r = c->getBounds();
                ok = ok && c->isVisible() && ! r.isEmpty() && editor.getLocalBounds().contains (r);
                for (const auto& prev : rects)
                    if (prev.intersects (r))
                        ok = false;
                rects.push_back (r);
            }
            check (ok, fmt ("%s: all controls visible, inside bounds, and non-overlapping", groupName));
        };

        checkNonOverlapping ("Header",
                             { &editor.undoButtons, &editor.abButtons, &editor.presetBox, &editor.prevPresetButton, &editor.nextPresetButton,
                               &editor.voiceMode, &editor.guideButton });
        checkNonOverlapping ("Row 1 (OSC 1, OSC 2, FILTER)",
                             { &editor.osc1Wave, &editor.osc1Pwm, &editor.subLevel,
                               &editor.osc2Wave, &editor.osc2Semi, &editor.osc2Detune, &editor.osc2Fm, &editor.oscMix, &editor.noiseLevel,
                               &editor.filterMode, &editor.cutoff, &editor.resonance, &editor.filterEnv, &editor.keytrack, &editor.drive });
        checkNonOverlapping ("Row 2 (AMP ENV, FILTER ENV, LFO)",
                             { &editor.ampA, &editor.ampD, &editor.ampS, &editor.ampR, &editor.velAmp,
                               &editor.fltA, &editor.fltD, &editor.fltS, &editor.fltR, &editor.velFlt,
                               &editor.lfoWave, &editor.lfoRate, &editor.lfoPitch, &editor.lfoFilter, &editor.lfoPwm });
        checkNonOverlapping ("Row 3 (ANALOG, STRING, CHORUS & ECHO, AUDITION)",
                             { &editor.glide, &editor.drift, &editor.masterGain,
                               &editor.stringType, &editor.stringPlay, &editor.stringPos, &editor.stringTouch, &editor.stringRing, &editor.stringBody,
                               &editor.chorusMode, &editor.echoTime, &editor.echoFeedback, &editor.echoMix,
                               &editor.auditionKeyboard });
        check (editor.stringPlay.getBottom() <= editor.auditionKeyboard.getBottom(), "PLAY stays inside its panel");
    }

    // The low keys reach the engine through the processor, and an old session opens on Long
    {
        SeleneProcessor q;
        q.setPlayConfigDetails (0, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        check (readParams (q.apvts).string.play == StringPlay::longNote, "PLAY is Long until it is changed");
        const auto set = [&q] (const juce::String& pid, float index) { auto* c = q.apvts.getParameter (pid); c->setValueNotifyingHost (c->convertTo0to1 (index)); };
        set (id::stringType, (float) StringType::cello);
        set (id::stringPlay, (float) StringPlay::keys);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, kFirstPlayKey + 2, 0.8f), 0);
        q.processBlock (buffer, midi);
        check (q.engine.shownPlay.load() == (int) StringPlay::tremolo && buffer.getMagnitude (0, 512) < 1.0e-5f, "D0 chooses tremolo, silently, and the editor can show it");

        // a guitar's list has its two hands, a cello's a long and a plucked note
        SeleneEditor editor (q);
        editor.tickDisplay();
        check (editor.stringPlay.getItemText (0) == "Long" && editor.stringPlay.getItemText (3) == "Plucked", "PLAY of a cello: Long and Plucked");
        set (id::stringType, (float) StringType::steel);
        set (id::stringPlay, 0.0f);
        editor.tickDisplay();
        check (editor.stringPlay.getItemText (0) == "Picked" && editor.stringPlay.getItemText (3) == "Fingered" && editor.stringPlay.getText() == "Picked",
               "PLAY of a guitar: Picked and Fingered, and no Long");
    }

    // Presets: City Pop presets load and reset unspecified parameters
    {
        SeleneProcessor q;
        q.setPlayConfigDetails (0, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<SeleneEditor> (*holder);
        editor.setVisible (true);

        check (editor.presetBox.getNumItems() == (int) presets().size() + 1 && presets().size() == 38 && q.getNumPrograms() == 38,
               fmt ("presetBox lists all %d presets", q.getNumPrograms()));

        const auto findPreset = [&] (const juce::String& name)
        {
            for (int i = 0; i < q.getNumPrograms(); ++i)
                if (q.getProgramName (i) == name)
                    return i;
            return -1;
        };

        const int padIdx = findPreset ("Tokyo Night Pad");
        const int brassIdx = findPreset ("Sunset Brass");
        const int bassIdx = findPreset ("Slap Synth Bass");
        check (padIdx >= 0 && brassIdx >= 0 && bassIdx >= 0, "City Pop presets present");

        q.setCurrentProgram (padIdx);
        editor.tickDisplay();
        const auto pad = readParams (q.apvts);
        check (pad.osc1Wave == OscWave::pulse && pad.chorusMode == ChorusMode::both && editor.presetBox.getSelectedId() == padIdx + 1,
               "Tokyo Night Pad loads Pulse + Chorus I+II and syncs presetBox");

        q.setCurrentProgram (brassIdx);
        editor.tickDisplay();
        const auto brass = readParams (q.apvts);
        check (brass.osc1Wave == OscWave::saw && brass.chorusMode == ChorusMode::mode1 && std::fabs (brass.filterEnvAmt - 0.62f) < 0.01f,
               "Sunset Brass loads Saw + Mode I + 62% filter env");

        q.setCurrentProgram (bassIdx);
        editor.tickDisplay();
        const auto bass = readParams (q.apvts);
        check (bass.voiceMode == VoiceMode::mono && bass.chorusMode == ChorusMode::off && bass.subLevel > 0.65f,
               "Slap Synth Bass loads Mono + Chorus Off + high Sub");

        // Every string preset is the string alone, and each sounds.
        int strings = 0, silent = 0;
        for (int i = 0; i < q.getNumPrograms(); ++i)
        {
            q.setCurrentProgram (i);
            const auto s = readParams (q.apvts);
            if (s.string.type == StringType::off)
                continue;
            ++strings;
            SeleneProcessor one;
            one.setPlayConfigDetails (0, 2, 48000.0, 512);
            one.prepareToPlay (48000.0, 512);
            one.setCurrentProgram (i);
            juce::AudioBuffer<float> buf (2, 512);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 57, 0.8f), 0);
            float peak = 0.0f;
            for (int b = 0; b < 40; ++b)
            {
                one.processBlock (buf, midi);
                midi.clear();
                peak = std::max (peak, buf.getMagnitude (0, 512));
            }
            std::printf ("    %-20s peak %.3f\n", q.getProgramName (i).toRawUTF8(), peak);
            silent += peak < 0.08f || peak > 0.7f || s.oscMix > 0.0f || s.subLevel > 0.0f ? 1 : 0;
        }
        // The clean electric is dry: heard with chorus and echo on, it sounded as if it stood in a room all the time.
        for (int i = 0; i < q.getNumPrograms(); ++i)
            if (q.getProgramName (i) == "Clean Electric")
            {
                SeleneProcessor one;
                one.setPlayConfigDetails (0, 2, 48000.0, 512);
                one.prepareToPlay (48000.0, 512);
                one.setCurrentProgram (i);
                juce::AudioBuffer<float> buf (2, 512);
                float note = 1.0e-9f, after = 1.0e-9f, wide = 0.0f;
                for (int b = 0; b < 100; ++b) // the key is up after 0.2 s; the string is damped by 0.4 s
                {
                    juce::MidiBuffer midi;
                    if (b == 0)
                        midi.addEvent (juce::MidiMessage::noteOn (1, 57, 0.8f), 0);
                    if (b == 19)
                        midi.addEvent (juce::MidiMessage::noteOff (1, 57), 0);
                    one.processBlock (buf, midi);
                    float& loudest = b < 19 ? note : after;
                    if (b < 19 || b >= 38)
                        loudest = std::max (loudest, buf.getMagnitude (0, 512));
                    for (int n = 0; n < 512; ++n)
                        wide = std::max (wide, std::abs (buf.getSample (0, n) - buf.getSample (1, n)));
                }
                const float tail = 20.0f * std::log10 (after / note), sides = 20.0f * std::log10 (std::max (1.0e-9f, wide) / note);
                check (tail < -50.0f && sides < -50.0f, fmt ("Clean Electric is dry: %.0f dB left 0.2 s after the key, %.0f dB between the sides (under -50)", tail, sides));
            }

        // The two acoustic guitars' presets, fingered or picked, are told apart by the top that rings on after the pluck.
        for (const int play : { -1, 0 })
        {
            double top[2] = {};
            for (int g = 0; g < 2; ++g)
                for (int i = 0; i < q.getNumPrograms(); ++i)
                    if (q.getProgramName (i) == (g == 0 ? "Nylon Guitar" : "Steel Guitar"))
                        for (const int note : { 45, 57, 69 })
                        {
                            SeleneProcessor one;
                            one.setPlayConfigDetails (0, 2, 48000.0, 512);
                            one.prepareToPlay (48000.0, 512);
                            one.setCurrentProgram (i);
                            if (play >= 0)
                                one.apvts.getParameter (id::stringPlay)->setValueNotifyingHost (0.0f);
                            juce::AudioBuffer<float> buf (2, 512);
                            juce::MidiBuffer midi;
                            midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.8f), 0);
                            juce::IIRFilter high[5]; // steep, or the partials under 5 kHz count too
                            for (auto& f : high)
                                f.setCoefficients (juce::IIRCoefficients::makeHighPass (48000.0, 5000.0));
                            double all = 1.0e-20, above = 1.0e-20;
                            for (int b = 0; b < 48; ++b)
                            {
                                one.processBlock (buf, midi);
                                midi.clear();
                                for (int n = 0; n < 512; ++n)
                                {
                                    const float x = buf.getSample (0, n);
                                    float y = x;
                                    for (auto& f : high)
                                        y = f.processSingleSampleRaw (y);
                                    if (b >= 30)
                                    {
                                        all += x * x;
                                        above += y * y;
                                    }
                                }
                            }
                            top[g] += 10.0 * std::log10 (above / all) / 3.0;
                        }
            check (top[1] > top[0] + 12.0, fmt ("presets, %s: a third of a second on, steel has %.0f dB of its tone above 5 kHz, nylon %.0f (12 apart)", play < 0 ? "as loaded" : "picked", top[1], top[0]));
        }
        check (strings == 14 && silent == 0, fmt ("%d string presets: the string alone, each at a playable level", strings));

        // Preset step buttons (< / >) advance and wrap cleanly
        q.setCurrentProgram (0);
        editor.tickDisplay();
        editor.prevPresetButton.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        const int wrappedBack = q.getCurrentProgram();
        const int syncedBackId = editor.presetBox.getSelectedId();
        editor.nextPresetButton.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        const int wrappedForward = q.getCurrentProgram();
        const int syncedFwdId = editor.presetBox.getSelectedId();
        editor.nextPresetButton.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        const int steppedOne = q.getCurrentProgram();
        const int syncedOneId = editor.presetBox.getSelectedId();
        check (wrappedBack == 37 && syncedBackId == 38 && wrappedForward == 0 && syncedFwdId == 1 && steppedOne == 1 && syncedOneId == 2,
               fmt ("prev/next preset buttons wrap and step cleanly (0 -> %d -> %d -> %d)", wrappedBack, wrappedForward, steppedOne));
    }

    // A/B compare & Undo/Redo
    {
        SeleneProcessor q;
        q.setPlayConfigDetails (0, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<SeleneEditor> (*holder);
        editor.setVisible (true);

        const auto pumpUntil = [] (auto&& done)
        {
            for (int waited = 0; ! done() && waited < 2000; waited += 10)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            return done();
        };
        const auto inTree = [&q] (const juce::String& pid, float plain)
        {
            for (int i = 0; i < q.apvts.state.getNumChildren(); ++i)
            {
                const auto child = q.apvts.state.getChild (i);
                if (child.getProperty ("id").toString() == pid)
                    return std::fabs ((float) child.getProperty ("value") - plain) < 1e-2f;
            }
            return false;
        };

        // A/B switching
        setValue (q.apvts, id::cutoff, 1200.0f);
        editor.abControls().button (1).triggerClick();
        pumpUntil ([&] { return q.ab.active() == 1; });
        setValue (q.apvts, id::cutoff, 8400.0f);
        editor.abControls().button (0).triggerClick();
        pumpUntil ([&] { return q.ab.active() == 0; });
        const float cutoffA = readParams (q.apvts).cutoffHz;
        editor.abControls().button (1).triggerClick();
        pumpUntil ([&] { return q.ab.active() == 1; });
        const float cutoffB = readParams (q.apvts).cutoffHz;
        check (std::fabs (cutoffA - 1200.0f) < 5.0f && std::fabs (cutoffB - 8400.0f) < 10.0f,
               fmt ("A/B compare keeps independent settings (A=%.0f Hz, B=%.0f Hz)", cutoffA, cutoffB));

        // Undo / Redo
        const float beforeCutoff = readParams (q.apvts).cutoffHz;
        pumpUntil ([&] { return inTree (id::cutoff, beforeCutoff); });
        q.undo.clearUndoHistory();
        ui::beginUndoStep (q.apvts, "Cutoff");
        setValue (q.apvts, id::cutoff, 420.0f);
        pumpUntil ([&] { return inTree (id::cutoff, 420.0f); });
        check (editor.undoControls().undoSwitch().isEnabled(), "UNDO enabled after parameter edit");
        editor.undoControls().undo();
        pumpUntil ([&] { return inTree (id::cutoff, beforeCutoff); });
        check (std::fabs (readParams (q.apvts).cutoffHz - beforeCutoff) < 10.0f, "UNDO restores cutoff");
        pumpUntil ([&] { return editor.undoControls().redoSwitch().isEnabled(); });
        editor.undoControls().redo();
        pumpUntil ([&] { return inTree (id::cutoff, 420.0f); });
        check (std::fabs (readParams (q.apvts).cutoffHz - 420.0f) < 5.0f, "REDO restores edited cutoff");
    }

    // Audition keyboard triggers audio via keyboardState
    {
        SeleneProcessor q;
        q.setPlayConfigDetails (0, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        q.keyboardState.noteOn (1, 60, 0.85f);
        juce::AudioBuffer<float> buf (2, 512);
        juce::MidiBuffer midi;
        float peak = 0.0f;
        for (int b = 0; b < 8; ++b)
        {
            q.processBlock (buf, midi);
            midi.clear();
            peak = std::max (peak, buf.getMagnitude (0, 512));
        }
        check (peak > 0.02f && q.engine.activeVoices.load() >= 1,
               fmt ("audition keyboardState triggers sound (peak %.3f, voices=%d)", peak, q.engine.activeVoices.load()));
    }

    // Advice notes length
    {
        AdviceInput in;
        in.params.masterGainDb = 8.0f;
        in.params.resonance = 0.95f;
        in.params.cutoffHz = 80.0f;
        in.params.filterEnvAmt = 0.0f;
        in.params.keytrack = 0.0f;
        in.params.voiceMode = VoiceMode::unison;
        in.params.chorusMode = ChorusMode::both;
        in.params.string.type = StringType::violin;
        const auto list = adviceFor (in);
        bool fits = ! list.empty();
        for (const auto& n : list)
            fits = fits && (int) n.text.size() <= ui::kMaxNoteChars;
        check (fits, fmt ("adviceFor produces %d notes, all <= %d chars", (int) list.size(), ui::kMaxNoteChars));
    }

    // State save/restore round-trip
    {
        SeleneProcessor a;
        a.setCurrentProgram (2);
        setValue (a.apvts, id::cutoff, 2750.0f);
        setValue (a.apvts, id::echoMix, 0.44f);
        a.ab.select (1);

        juce::MemoryBlock saved;
        a.getStateInformation (saved);

        SeleneProcessor b;
        b.setStateInformation (saved.getData(), (int) saved.getSize());
        const auto bp = readParams (b.apvts);
        check (b.getCurrentProgram() == 2 && b.ab.active() == 1
                   && std::fabs (bp.cutoffHz - 2750.0f) < 5.0f && std::fabs (bp.echoMix - 0.44f) < 0.01f,
               "state save/restore preserves preset index, A/B slot, and parameters");
    }

    std::printf ("\nThe user's own presets\n");
    {
        const auto say = [] (bool ok, const juce::String& what) { check (ok, what.toStdString()); };
        ui::checks::userPresets<SeleneProcessor, SeleneEditor> (say, [] (SeleneProcessor& p) -> ui::UserPresets& { return p.programs.user; },
            [] (SeleneEditor& e) -> ui::PresetBox& { return e.presetBox; }, "drift", "");

        // < and > go through the user's own presets too, which follow the factory ones.
        SeleneProcessor q;
        SeleneEditor editor (q);
        check (q.programs.user.save ("Zed") && q.programs.user.save ("Mine"), "(two presets of the user's)");
        q.setCurrentProgram (0);
        const auto press = [&] (juce::TextButton& b) { b.onClick(); return editor.presetBox.getText(); };
        const auto last = press (editor.prevPresetButton), before = press (editor.prevPresetButton), factory = press (editor.prevPresetButton);
        const auto back = press (editor.nextPresetButton);
        press (editor.nextPresetButton);
        const auto first = press (editor.nextPresetButton);
        check (last == "Zed" && before == "Mine" && factory == q.getProgramName (q.getNumPrograms() - 1) && back == "Mine" && first == q.getProgramName (0),
               fmt ("< and > step through the user's presets, round both ends (%s, %s, %s)", last.toRawUTF8(), before.toRawUTF8(), factory.toRawUTF8()));
    }

    return test::finish ("SeleneUiCheck");
}
