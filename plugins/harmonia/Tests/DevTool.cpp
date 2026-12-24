// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Developer tool (not part of the shipped plug-in):
//   HarmoniaDevTool selftest              drive the real HarmoniaProcessor with a synthetic vocal
//   HarmoniaDevTool snapshot out.png [seconds [in.wav start]]
//                                         render the editor (after feeding it a phrase, or `seconds` of a WAV from `start`) to a PNG
//   HarmoniaDevTool process in.wav out.wav [key 0-11] [scale index] [speed ms] [natural %] [strength %]
//                                         run a WAV file through the real HarmoniaProcessor (delay-compensated)

#include "../Source/Advice.h"
#include "../Source/PluginEditor.h"
#include "../Source/PluginProcessor.h"
#include "TestSignals.h"
#include "WavIO.h"

#include "../../../shared/ui/Tests/PresetChecks.h"

#include <cstdio>
#include <cstdlib>

static void setParam (HarmoniaProcessor& p, const juce::String& id, float plain)
{
    auto* param = p.apvts.getParameter (id);
    param->setValueNotifyingHost (param->convertTo0to1 (plain));
}

static std::vector<float> run (HarmoniaProcessor& p, const std::vector<float>& in, int block = 512)
{
    std::vector<float> out (in.size());
    juce::AudioBuffer<float> buf (2, block);
    juce::MidiBuffer midi;
    for (size_t pos = 0; pos < in.size(); pos += (size_t) block)
    {
        const int n = (int) std::min<size_t> ((size_t) block, in.size() - pos);
        buf.setSize (2, n, false, false, true);
        for (int i = 0; i < n; ++i)
        {
            buf.setSample (0, i, in[pos + (size_t) i]);
            buf.setSample (1, i, in[pos + (size_t) i]);
        }
        p.processBlock (buf, midi);
        for (int i = 0; i < n; ++i)
            out[pos + (size_t) i] = buf.getSample (0, i);
    }
    return out;
}

static int selftest()
{
    constexpr double fs = 48000.0;
    using testsig::check;
    using testsig::failures;

    HarmoniaProcessor proc;
    proc.setPlayConfigDetails (2, 2, fs, 512);
    proc.prepareToPlay (fs, 512);

    // A major, sing C#4 (61) 30 cents flat, then E4 (64) 25 cents sharp... but E is in A major, C# too.
    // Use A major (key = 9, scale = Major) and sing D#4 (63), which is NOT in the scale: it must land on D4 or E4.
    setParam (proc, ids::key, 9);
    setParam (proc, ids::scale, (float) harmonia::kMajorScale);
    setParam (proc, ids::speed, 0.0f);
    setParam (proc, ids::natural, 0.0f);

    std::printf ("Processor + parameters\n");
    check (proc.getName() == juce::String (words::kProjectWord) + " " + words::kPluginWord, "the reported name is the nameplate's two words", 0.0);
    check (proc.currentNoteMask() == harmonia::scaleMask (9, harmonia::kMajorScale), "A major mask from parameters", proc.currentNoteMask());
    {
        // LEAP HOLD is an opt-in parameter of version 2: off by default (the corrector as it was), and its value reaches the corrector.
        check (proc.paramValue (ids::leap) < 0.5f, "LEAP HOLD is off by default", proc.paramValue (ids::leap));
        check (proc.apvts.getParameter (ids::leap) != nullptr && proc.apvts.getParameter (ids::leap)->getName (64) == "Leap Hold", "LEAP HOLD is declared as 'Leap Hold'", 0.0);
        setParam (proc, ids::leap, 1.0f);
        check (proc.paramValue (ids::leap) >= 0.5f, "LEAP HOLD on reads back on", proc.paramValue (ids::leap));
        setParam (proc, ids::leap, 0.0f);
    }

    auto voice = [&] (double midi) {
        return testsig::makeVoice (fs, 2.5, [midi] (double) { return testsig::midiToHz (midi); });
    };
    auto measure = [&] (const std::vector<float>& x, double expected) {
        return testsig::stats (testsig::centsVs (testsig::measurePitch (x, fs), 1.2 + proc.getLatencySamples() / fs, 2.3, expected));
    };

    {
        auto out = run (proc, voice (69.0 - 0.33)); // A4, 33 cents flat, in key
        auto s = measure (out, 69.0);
        check (std::fabs (s.mean) < 2.0 && s.stddev < 2.0, "A4 33c flat -> A4 (in key)", s.mean);
    }
    {
        proc.prepareToPlay (fs, 512);
        auto out = run (proc, voice (63.45)); // D#4 + 45c: nearest in-key note is E4 (64)
        auto s = measure (out, 64.0);
        check (std::fabs (s.mean) < 2.0 && s.stddev < 2.0, "out-of-key D#4 +45c -> E4", s.mean);
    }
    {
        // Custom scale: only allow C and G.
        proc.prepareToPlay (fs, 512);
        setParam (proc, ids::scale, (float) harmonia::kCustomScale);
        for (int i = 0; i < 12; ++i)
            setParam (proc, ids::note (i), (i == 0 || i == 7) ? 1.0f : 0.0f);
        check (proc.currentNoteMask() == ((1u << 0) | (1u << 7)), "custom mask = C + G", proc.currentNoteMask());
        auto out = run (proc, voice (65.2)); // F4 + 20c -> between C and G; nearest allowed is G4 (67)? F4=65: C5(72) 7 away, G4(67) 2 away
        auto s = measure (out, 67.0);
        check (std::fabs (s.mean) < 2.0 && s.stddev < 2.0, "custom scale {C,G}: F4 -> G4", s.mean);
    }
    {
        // Bypass: output equals the delayed input.
        proc.prepareToPlay (fs, 512);
        setParam (proc, ids::bypass, 1.0f);
        auto in = voice (63.45);
        auto out = run (proc, in);
        const int lat = proc.getLatencySamples();
        double maxDiff = 0;
        for (size_t i = (size_t) (fs * 1.0); i < in.size(); ++i)
            maxDiff = std::max (maxDiff, (double) std::fabs (in[i - (size_t) lat] - out[i]));
        check (maxDiff < 1e-4, "bypass = input delayed by reported latency", maxDiff);
        setParam (proc, ids::bypass, 0.0f);
    }
    {
        // Mono-sized blocks / tiny blocks must not crash.
        proc.prepareToPlay (fs, 64);
        auto out = run (proc, voice (60.0), 7);
        bool finite = true;
        for (float s : out)
            finite = finite && std::isfinite (s);
        check (finite, "tiny odd block sizes stay finite", finite ? 1 : 0);
    }
    {
        // State round trip.
        setParam (proc, ids::speed, 123.0f);
        juce::MemoryBlock mb;
        proc.getStateInformation (mb);
        setParam (proc, ids::speed, 5.0f);
        proc.setStateInformation (mb.getData(), (int) mb.getSize());
        check (std::fabs (proc.apvts.getRawParameterValue (ids::speed)->load() - 123.0f) < 0.5f, "state save/restore", proc.apvts.getRawParameterValue (ids::speed)->load());

        // The key, the scale and the notes of the keyboard, in an instance of their own.
        HarmoniaProcessor sung, opened;
        setParam (sung, ids::key, 9.0f);
        setParam (sung, ids::scale, (float) harmonia::kMinorScale);
        const auto minorMask = sung.currentNoteMask();
        sung.getStateInformation (mb);
        opened.setStateInformation (mb.getData(), (int) mb.getSize());
        check (minorMask != 0 && opened.paramValue (ids::key) == 9.0f && opened.currentNoteMask() == minorMask, "the key and the scale come back with the session", opened.currentNoteMask());
        setParam (sung, ids::scale, (float) harmonia::kCustomScale);
        for (int i = 0; i < 12; ++i)
            setParam (sung, ids::note (i), i % 5 == 0 ? 1.0f : 0.0f);
        sung.getStateInformation (mb);
        opened.setStateInformation (mb.getData(), (int) mb.getSize());
        check (sung.currentNoteMask() == 0x421 && opened.currentNoteMask() == 0x421, "... and so do the notes of a scale of one's own", opened.currentNoteMask());
    }
    {
        // Key detection: sing a C major arpeggio-ish melody and ask for the key.
        proc.prepareToPlay (fs, 512);
        setParam (proc, ids::bypass, 0.0f);
        const double notes[] = { 60, 64, 67, 64, 62, 65, 69, 65, 60, 67, 64, 60 };
        auto in = testsig::makeVoice (fs, 8.0, [&] (double t) {
            const int k = (int) (t / 0.6);
            return k >= 12 ? 0.0 : testsig::midiToHz (notes[k] + 0.12);
        });
        proc.startKeyLearn();
        auto chunk = run (proc, std::vector<float> (in.begin(), in.begin() + 1024)); // let the command be picked up
        (void) chunk;
        run (proc, std::vector<float> (in.begin() + 1024, in.end()));
        proc.finishKeyLearn();
        run (proc, std::vector<float> (4096, 0.0f));
        HarmoniaProcessor::KeyResult r;
        const bool got = proc.takeKeyResult (r);
        check (got && r.root == 0 && ! r.minor, "key detection finds C major", got ? r.root + (r.minor ? 100 : 0) : -1);
    }

    {
        // The key-learn handshake loses nothing: a start, a stop and a start again between two blocks end up listening (the last wish wins),
        // and a stop with nothing started does not publish a result.
        proc.prepareToPlay (fs, 512);
        proc.finishKeyLearn();
        run (proc, std::vector<float> (512, 0.0f));
        proc.startKeyLearn();
        proc.finishKeyLearn();
        proc.startKeyLearn();
        run (proc, std::vector<float> (512, 0.0f));
        check (proc.learnState() == HarmoniaProcessor::LearnState::listening, "start, stop, start between two blocks: listening", 0);
        proc.finishKeyLearn();
        run (proc, std::vector<float> (512, 0.0f));
        HarmoniaProcessor::KeyResult none;
        check (proc.learnState() == HarmoniaProcessor::LearnState::idle && ! proc.takeKeyResult (none), "stop after silence: idle, no result", 0);
        proc.finishKeyLearn();
        run (proc, std::vector<float> (512, 0.0f));
        check (! proc.takeKeyResult (none), "a stop with nothing started gives no result", 0);
    }
    {
        // The host does not run audio: Detect must say so instead of "Listening starts now." for ever, and withdraw its request.
        HarmoniaProcessor idleHost;
        idleHost.setPlayConfigDetails (2, 2, fs, 512);
        idleHost.prepareToPlay (fs, 512);
        HarmoniaEditor editor (idleHost);
        editor.detect().onClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
        check (editor.status().contains ("Listening starts now"), "Detect with no audio running: 'Listening starts now' at first", 0);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (1200);
        check (editor.status().contains ("not running audio"), "still idle a second later: the editor says the host is not running audio", 0);
        const auto before = idleHost.blocksRun();
        run (idleHost, std::vector<float> (1024, 0.0f));
        check (idleHost.blocksRun() > before && idleHost.learnState() == HarmoniaProcessor::LearnState::idle,
               "the withdrawn request does not start listening when the host does run", 0);
    }

    {
        // Auto key through the processor: the chosen key (F# minor) is overruled by what is sung (C major),
        // and the editor-facing mask follows. Turning it off hands control back.
        proc.prepareToPlay (fs, 512);
        setParam (proc, ids::key, 6);
        setParam (proc, ids::scale, (float) harmonia::kMinorScale);
        setParam (proc, ids::autoKey, 1.0f);
        const int tune[] = { 0, 2, 4, 2, 4, 5, 7, 5, 4, 2, 0, 2, 4, 7, 4, 2, 0, -1, 0, 2, 4, 5, 4, 2, 0 };
        auto in = testsig::makeVoice (fs, 22.0, [&] (double t) { return testsig::midiToHz (60.0 + tune[(int) (t / 0.35) % 25]); });
        run (proc, in);
        int root = -1;
        bool minor = true;
        const bool following = proc.followedKey (root, minor);
        check (following && proc.currentNoteMask() == harmonia::scaleMask (0, harmonia::kMajorScale), "auto key follows what is sung", proc.currentNoteMask());
        setParam (proc, ids::autoKey, 0.0f);
        check (! proc.followedKey (root, minor) && proc.currentNoteMask() == harmonia::scaleMask (6, harmonia::kMinorScale), "auto key off: the chosen key is back", proc.currentNoteMask());
    }

    {
        // MIDI: held notes are the allowed notes; releasing them brings the keyboard's mask back.
        proc.prepareToPlay (fs, 512);
        setParam (proc, ids::key, 9);
        setParam (proc, ids::scale, (float) harmonia::kMajorScale);
        const auto keys = proc.currentNoteMask();
        juce::AudioBuffer<float> buf (2, 512);
        juce::MidiBuffer midi;
        const auto block = [&] { proc.processBlock (buf, midi); midi.clear(); };
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        midi.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 10);
        midi.addEvent (juce::MidiMessage::noteOn (2, 79, (juce::uint8) 100), 20); // G in another octave and channel
        block();
        check (proc.currentNoteMask() == ((1u << 0) | (1u << 4) | (1u << 7)), "held MIDI notes C4, E4, G5 are the allowed notes C, E, G", proc.currentNoteMask());
        check (proc.keyboardNoteMask() == keys, "the keyboard's own mask is untouched meanwhile", proc.keyboardNoteMask());
        midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
        block();
        check (proc.currentNoteMask() == ((1u << 4) | (1u << 7)), "a released note leaves the mask", proc.currentNoteMask());
        midi.addEvent (juce::MidiMessage::allNotesOff (1), 0);
        block();
        check (proc.currentNoteMask() == keys, "all notes off: the keyboard's mask is back", proc.currentNoteMask());
        midi.addEvent (juce::MidiMessage::noteOn (1, 62, (juce::uint8) 90), 0);
        block();
        proc.reset();
        block();
        check (proc.currentNoteMask() == keys, "a host reset drops held notes (a stopped host may never send the note-offs)", proc.currentNoteMask());
        check (proc.acceptsMidi(), "the plug-in accepts MIDI", 0);
    }
    {
        // The buttons under the piano keys.
        HarmoniaProcessor p2;
        p2.setPlayConfigDetails (2, 2, fs, 512);
        p2.prepareToPlay (fs, 512);
        setParam (p2, ids::key, 2);
        setParam (p2, ids::scale, (float) harmonia::kMajorScale);
        HarmoniaEditor e (p2);
        const auto d = harmonia::scaleMask (2, harmonia::kMajorScale);
        using A = HarmoniaEditor::NoteAction;
        e.noteAction (A::none);
        check (p2.currentNoteMask() == 0 && p2.scaleIndex() == harmonia::kCustomScale, "NONE blocks every note (Custom)", p2.currentNoteMask());
        e.noteAction (A::all);
        check (p2.currentNoteMask() == harmonia::kAllNotes, "ALL allows every note", p2.currentNoteMask());
        e.noteAction (A::none);
        e.noteAction (A::invert);
        check (p2.currentNoteMask() == harmonia::kAllNotes, "INVERT of none is all", p2.currentNoteMask());
        setParam (p2, ids::scale, (float) harmonia::kMajorScale);
        e.noteAction (A::invert);
        check (p2.currentNoteMask() == (uint16_t) (~d & harmonia::kAllNotes), "INVERT of D major is the five notes it lacks", p2.currentNoteMask());
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100); // the editor's timer notes the scale it was on
        setParam (p2, ids::scale, (float) harmonia::kMajorScale);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        e.noteAction (A::invert); // now Custom
        e.noteAction (A::scale);
        check (p2.scaleIndex() == harmonia::kMajorScale && p2.currentNoteMask() == d, "SCALE goes back to the scale of the key", p2.currentNoteMask());
    }
    {
        // The window size is kept with the session.
        HarmoniaProcessor p2;
        p2.apvts.state.setProperty ("uiScale", 1.5, nullptr);
        HarmoniaEditor e (p2);
        check (std::abs (e.getWidth() - (int) std::lround (1.5 * HarmoniaEditor::kDesignW)) <= 1, "the editor opens at the saved size", e.getWidth());
        check (ui::hasEditorAspect (HarmoniaEditor::kDesignW, HarmoniaEditor::kDesignH) && std::abs (e.getConstrainer()->getFixedAspectRatio() - ui::kEditorAspect) < 1e-9,
               "the editor is drawn at 16:10, the shape of every plugin, and the window keeps it", (double) HarmoniaEditor::kDesignW / (double) HarmoniaEditor::kDesignH);
        {
            int corners = 0;
            for (auto* child : e.getChildren())
                if (dynamic_cast<ui::ResizeGrips*> (child) != nullptr)
                    ++corners;
            check (corners == 1, "the window has the kit's four corner handles", corners);
        }
        e.setSize (HarmoniaEditor::kDesignW * 3 / 4, HarmoniaEditor::kDesignH * 3 / 4);
        check (std::fabs ((double) p2.apvts.state.getProperty ("uiScale") - 0.75) < 0.01, "resizing it is written to the state", (double) p2.apvts.state.getProperty ("uiScale"));
        juce::MemoryBlock mb;
        p2.getStateInformation (mb);
        HarmoniaProcessor p3;
        p3.setStateInformation (mb.getData(), (int) mb.getSize());
        HarmoniaEditor e3 (p3);
        check (std::abs (e3.getWidth() - HarmoniaEditor::kDesignW * 3 / 4) <= 1, "...and comes back with the session", e3.getWidth());
    }

    {
        // UNDO / REDO and A/B compare.
        HarmoniaProcessor p2;
        p2.setPlayConfigDetails (2, 2, fs, 512);
        p2.prepareToPlay (fs, 512);
        HarmoniaEditor e (p2);
        const auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (150); };
        const auto get = [&] (const char* id) { return p2.apvts.getRawParameterValue (id)->load(); };
        setParam (p2, ids::speed, 100.0f);
        settle();
        e.noteAction (HarmoniaEditor::NoteAction::none); // one step: Custom scale and twelve switches
        settle();
        check (p2.currentNoteMask() == 0, "(setup) NONE blocks every note", p2.currentNoteMask());
        e.undoControls().undo();
        check (p2.currentNoteMask() == harmonia::kAllNotes && p2.scaleIndex() == harmonia::kChromaticScale, "one UNDO puts back the scale and all twelve notes", p2.scaleIndex());
        e.undoControls().redo();
        check (p2.currentNoteMask() == 0, "REDO blocks them again", p2.currentNoteMask());

        setParam (p2, ids::speed, 20.0f);
        setParam (p2, ids::bypass, 1.0f);
        e.abControls().button (1).onClick();
        setParam (p2, ids::speed, 200.0f);
        setParam (p2, ids::bypass, 0.0f); // the host's bypass is not part of a setting
        e.abControls().button (0).onClick();
        check (std::fabs (get (ids::speed) - 20.0f) < 0.5f, "A/B: A has its own speed back", get (ids::speed));
        check (get (ids::bypass) < 0.5f, "A/B: the bypass is left alone", get (ids::bypass));
        e.abControls().button (1).onClick();
        check (std::fabs (get (ids::speed) - 200.0f) < 0.5f, "A/B: B kept what was set in it", get (ids::speed));
        juce::MemoryBlock mb;
        p2.getStateInformation (mb);
        HarmoniaProcessor p3;
        p3.setStateInformation (mb.getData(), (int) mb.getSize());
        check (p3.ab.active() == 1, "the active slot is kept with the session", p3.ab.active());
    }

    std::printf ("\nPresets: Default and the user's own\n");
    {
        const auto own = [&] (bool ok, const juce::String& what) { check (ok, what.toRawUTF8(), 0); };
        ui::checks::userPresets<HarmoniaProcessor, HarmoniaEditor> (own, [] (HarmoniaProcessor& p) -> ui::UserPresets& { return p.programs.user; },
                                                                     [] (HarmoniaEditor& e) -> ui::PresetBox& { return e.presetControl(); }, ids::speed, ids::key);

        // What belongs to the song stays; the singer's sound goes back.
        HarmoniaProcessor p2;
        for (auto* param : p2.getParameters())
            param->setValueNotifyingHost (param->getDefaultValue() < 0.5f ? 1.0f : 0.0f);
        p2.setCurrentProgram (0);
        int kept = 0, reset = 0;
        for (auto* param : p2.getParameters())
            ++(std::fabs (param->getValue() - param->getDefaultValue()) < 1.0e-4f ? reset : kept);
        check (p2.getProgramName (0) == "Default" && kept == 17 && reset == 7, "Default leaves the key, the scale, the 12 notes, AUTO KEY, TUNING and the bypass, and resets the rest", kept);

        juce::MemoryBlock mb;
        p2.getStateInformation (mb);
        auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        xml->removeAttribute ("program"); // a session from before the presets
        xml->removeAttribute ("userPreset");
        juce::AudioProcessor::copyXmlToBinary (*xml, mb);
        HarmoniaProcessor p3;
        p3.setStateInformation (mb.getData(), (int) mb.getSize());
        check (ui::checks::same (ui::checks::settingsOf (p3), ui::checks::settingsOf (p2)) && p3.getCurrentProgram() == 0, "a session from before the presets opens with its own settings", 0);

        HarmoniaEditor e (p2);
        auto* content = e.presetControl().getParentComponent();
        bool clear = content->getLocalBounds().contains (e.presetControl().getBounds());
        for (auto* c : content->getChildren())
            clear = clear && (c == &e.presetControl() || ! c->getBounds().intersects (e.presetControl().getBounds()));
        check (clear, "the preset box is in the window and overlaps nothing", 0);
    }

    std::printf ("\nAdvice: the notes that keep a pitch corrector from being used for the wrong job\n");
    {
        using ui::Severity;
        const auto has = [] (const std::vector<ui::Note>& n, const char* w, Severity s) { return ui::hasNote (n, w, s); };
        harmonia::AdviceInput fine;
        fine.speedMs = 40.0;
        check (harmonia::adviceFor (fine).empty(), "a normal setting: nothing to say", 0);
        auto in = fine; in.bypass = true;
        check (has (harmonia::adviceFor (in), "BYPASS", Severity::warning), "BYPASS on: a warning", 0);
        in = fine; in.allowedNotes = 0;
        check (has (harmonia::adviceFor (in), "No note is allowed", Severity::warning), "no note allowed: nothing can be corrected", 0);
        in = fine; in.allowedNotes = 3;
        check (has (harmonia::adviceFor (in), "Only 3 notes", Severity::warning), "three notes allowed: a warning", 0);
        in = fine; in.tuningHz = 432.0;
        check (has (harmonia::adviceFor (in), "432 Hz", Severity::warning), "TUNING away from 440: a warning", 0);
        in = fine; in.speedMs = 0.0;
        check (has (harmonia::adviceFor (in), "robotic", Severity::info), "SPEED at 0: the robotic effect", 0);
        in = fine; in.holdMs = 0.0;
        check (has (harmonia::adviceFor (in), "NOTE HOLD is 0", Severity::info), "NOTE HOLD 0: it can flicker", 0);
        in = fine; in.autoKey = true; in.formantSemitones = 2.0; in.voiceRangeFixed = true;
        check (has (harmonia::adviceFor (in), "AUTO KEY", Severity::info) && has (harmonia::adviceFor (in), "FORMANT", Severity::info)
                   && has (harmonia::adviceFor (in), "VOICE", Severity::info), "AUTO KEY, FORMANT and VOICE: each named", 0);

        size_t longest = 0;
        for (int mask = 0; mask < 256; ++mask)
        {
            harmonia::AdviceInput all;
            all.bypass = mask & 1; all.autoKey = mask & 2; all.speedMs = (mask & 4) ? 0.0 : 40.0; all.formantSemitones = (mask & 8) ? 3.0 : 0.0;
            all.tuningHz = (mask & 16) ? 466.0 : 440.0; all.holdMs = (mask & 32) ? 0.0 : 70.0; all.allowedNotes = (mask & 64) ? 3 : 12; all.voiceRangeFixed = mask & 128;
            for (auto& n : harmonia::adviceFor (all))
                longest = std::max (longest, n.text.size());
        }
        check ((int) longest <= ui::kMaxNoteChars, "the longest note fits a line", (double) longest);

        HarmoniaEditor editor (proc);
        setParam (proc, ids::bypass, 1.0f);
        check (has (editor.notes(), "BYPASS", Severity::warning), "BYPASS in the plugin reaches the editor's notes", 0);
        setParam (proc, ids::bypass, 0.0f);
        check (editor.guide().isVisible() && std::strlen (harmonia::guideText()) > 400 && std::string (harmonia::guideText()).find ("NOT FOR") != std::string::npos,
               "the GUIDE button is there and its text says what the plugin is not for", 0);
    }

    std::printf ("\n%s\n", failures == 0 ? "PROCESSOR TESTS PASSED" : "PROCESSOR TESTS FAILED");
    return failures == 0 ? 0 : 1;
}

static int snapshot (const char* path, double feedSeconds, const char* wavPath = nullptr, double wavStart = 0.0)
{
    constexpr double fs = 48000.0;
    HarmoniaProcessor proc;
    proc.setPlayConfigDetails (2, 2, fs, 512);
    proc.prepareToPlay (fs, 512);

    setParam (proc, ids::key, 0);
    setParam (proc, ids::scale, (float) harmonia::kMajorScale);
    setParam (proc, ids::speed, 40.0f);
    setParam (proc, ids::natural, 70.0f);

    // a few seconds of an off-key, vibrato-laden phrase
    const double notes[] = { 60.0 - 0.35, 62.0 + 0.30, 64.0 - 0.20, 65.0 + 0.40, 67.0 - 0.30, 64.0 + 0.2 };
    auto in = testsig::makeVoice (fs, 4.2, [&] (double t) {
        const int k = (int) (t / 0.68);
        if (k >= 6 || std::fmod (t, 0.68) > 0.62)
            return 0.0;
        return testsig::midiToHz (notes[k] + 0.22 * std::sin (2.0 * testsig::kPi * 5.6 * t));
    });
    if (std::getenv ("HARMONIA_AUTOKEY")) // demo: wrong key chosen, Auto key on, enough singing for it to settle
    {
        setParam (proc, ids::key, 6);
        setParam (proc, ids::scale, (float) harmonia::kMinorScale);
        setParam (proc, ids::autoKey, 1.0f);
        const auto phrase = in;
        in.clear();
        for (int i = 0; i < 8; ++i)
            in.insert (in.end(), phrase.begin(), phrase.end());
        feedSeconds = (double) in.size() / fs;
    }
    in.resize ((size_t) (feedSeconds * fs));
    if (wavPath)
    {
        wavio::Wav w;
        if (! wavio::read (wavPath, w) || w.sampleRate != (int) fs)
        {
            std::fprintf (stderr, "need a %d Hz WAV: %s\n", (int) fs, wavPath);
            return 1;
        }
        const size_t from = (size_t) (wavStart * fs);
        for (size_t i = 0; i < in.size() && from + i < w.data[0].size(); ++i)
            in[i] = w.data[0][from + i];
    }
    run (proc, in);

    auto* editor = new HarmoniaEditor (proc);
    editor->setSize (2 * HarmoniaEditor::kDesignW, 2 * HarmoniaEditor::kDesignH);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (400);
    auto img = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
    juce::File f (path);
    f.deleteFile();
    juce::FileOutputStream out (f);
    juce::PNGImageFormat().writeImageToStream (img, out);
    delete editor;
    std::printf ("wrote %s (%d x %d)\n", path, img.getWidth(), img.getHeight());
    return 0;
}

static int snapshotFrames (const char* outDir)
{
    constexpr double fs = 48000.0;
    constexpr int kNumFrames = 30;
    HarmoniaProcessor proc;
    proc.setPlayConfigDetails (2, 2, fs, 512);
    proc.prepareToPlay (fs, 512);

    setParam (proc, ids::key, 0);
    setParam (proc, ids::scale, (float) harmonia::kMajorScale);
    setParam (proc, ids::speed, 120.0f);
    setParam (proc, ids::natural, 70.0f);

    const double notes[] = { 60.0 - 0.35, 62.0 + 0.30, 64.0 - 0.20, 65.0 + 0.40, 67.0 - 0.30, 64.0 + 0.2 };
    auto phrase = testsig::makeVoice (fs, 4.2, [&] (double t) {
        const int k = (int) (t / 0.68);
        if (k >= 6 || std::fmod (t, 0.68) > 0.62)
            return 0.0;
        return testsig::midiToHz (notes[k] + 0.22 * std::sin (2.0 * testsig::kPi * 5.6 * t));
    });
    std::vector<float> audio;
    audio.reserve (phrase.size() * 2);
    audio.insert (audio.end(), phrase.begin(), phrase.end());
    audio.insert (audio.end(), phrase.begin(), phrase.end());

    auto* editor = new HarmoniaEditor (proc);
    editor->setSize (2 * HarmoniaEditor::kDesignW, 2 * HarmoniaEditor::kDesignH);

    const juce::String dirArg (outDir);
    const juce::File dir = juce::File::isAbsolutePath (dirArg)
                             ? juce::File (dirArg)
                             : juce::File::getCurrentWorkingDirectory().getChildFile (dirArg);
    dir.createDirectory();
    const size_t step = (size_t) (0.2 * fs);
    size_t pos = 0;
    bool ok = true;
    for (int i = 0; i < kNumFrames; ++i)
    {
        const float t = (float) i / (float) (kNumFrames - 1);
        setParam (proc, ids::speed, 120.0f - 115.0f * t);
        setParam (proc, ids::strength, 40.0f + 60.0f * t);
        const size_t end = std::min (pos + step, audio.size());
        if (end > pos)
            run (proc, std::vector<float> (audio.begin() + (ptrdiff_t) pos, audio.begin() + (ptrdiff_t) end));
        pos = end >= audio.size() ? 0 : end;
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);

        auto img = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        auto f = dir.getChildFile (juce::String::formatted ("frame_%03d.png", i));
        f.deleteFile();
        juce::FileOutputStream out (f);
        ok = out.openedOk() && juce::PNGImageFormat().writeImageToStream (img, out) && ok;
    }
    delete editor;
    std::printf ("wrote %d frames to %s\n", kNumFrames, outDir);
    return ok ? 0 : 1;
}

// Streams a WAV file through the processor in host-sized blocks, the way a DAW would, and writes the
// result shifted back by the reported latency so that it lines up with the input.
static int processFile (int argc, char** argv)
{
    wavio::Wav in;
    if (! wavio::read (argv[2], in))
    {
        std::fprintf (stderr, "cannot read %s\n", argv[2]);
        return 1;
    }
    const int nch = std::min (in.channels, 2);
    const size_t frames = in.data[0].size();

    HarmoniaProcessor proc;
    proc.setPlayConfigDetails (nch, nch, (double) in.sampleRate, 512);
    proc.prepareToPlay ((double) in.sampleRate, 512);
    setParam (proc, ids::bypass, 0.0f);
    setParam (proc, ids::key, argc > 4 ? (float) std::atof (argv[4]) : 0.0f);
    setParam (proc, ids::scale, argc > 5 ? (float) std::atof (argv[5]) : (float) harmonia::kChromaticScale);
    if (argc > 6)
        setParam (proc, ids::speed, (float) std::atof (argv[6]));
    if (argc > 7)
        setParam (proc, ids::natural, (float) std::atof (argv[7]));
    if (argc > 8)
        setParam (proc, ids::strength, (float) std::atof (argv[8]));

    const int latency = proc.getLatencySamples();
    const size_t total = frames + (size_t) latency;
    wavio::Wav out;
    out.sampleRate = in.sampleRate;
    out.channels = nch;
    out.data.assign ((size_t) nch, std::vector<float> (frames));

    juce::AudioBuffer<float> buf (nch, 512);
    juce::MidiBuffer midi;
    for (size_t pos = 0; pos < total; pos += 512)
    {
        const int n = (int) std::min<size_t> (512, total - pos);
        buf.setSize (nch, n, false, false, true);
        for (int c = 0; c < nch; ++c)
            for (int i = 0; i < n; ++i)
                buf.setSample (c, i, pos + (size_t) i < frames ? in.data[(size_t) c][pos + (size_t) i] : 0.0f);
        proc.processBlock (buf, midi);
        for (int c = 0; c < nch; ++c)
            for (int i = 0; i < n; ++i)
            {
                const size_t at = pos + (size_t) i;
                if (at >= (size_t) latency)
                    out.data[(size_t) c][at - (size_t) latency] = buf.getSample (c, i);
            }
    }
    if (! wavio::write (argv[3], out))
        return 1;
    std::printf ("processed %zu frames @ %d Hz through HarmoniaProcessor (latency %d samples)\n", frames, in.sampleRate, latency);
    return 0;
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    const ui::checks::PresetSandbox sandbox; // no check and no picture reads or writes the user's own presets
    if (argc >= 2 && std::string (argv[1]) == "selftest")
        return selftest();
    if (argc >= 3 && std::string (argv[1]) == "snapshot" && std::string (argv[2]) == "--frames")
    {
        if (argc < 4)
        {
            std::printf ("usage: HarmoniaDevTool selftest | snapshot out.png | snapshot --frames <dir> | process in.wav out.wav [key scale speed natural strength]\n");
            return 2;
        }
        return snapshotFrames (argv[3]);
    }
    if (argc >= 3 && std::string (argv[1]) == "snapshot")
        return snapshot (argv[2], argc >= 4 ? std::atof (argv[3]) : 4.2, argc >= 6 ? argv[4] : nullptr, argc >= 6 ? std::atof (argv[5]) : 0.0);
    if (argc >= 4 && std::string (argv[1]) == "process")
        return processFile (argc, argv);
    std::printf ("usage: HarmoniaDevTool selftest | snapshot out.png | process in.wav out.wav [key scale speed natural strength]\n");
    return 1;
}
