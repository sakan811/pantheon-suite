// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Builds the editor on the real processor and checks what a host and a user would meet: the parameters, the name, the controls, the latency
// the host is told, mono, the state, and the notes.

#include "Advice.h"
#include "Check.h"
#include "PluginEditor.h"
#include "../../../shared/ui/Tests/PresetChecks.h"
#include <pantheon/ui/Scaled.h>

using namespace aegis;
using test::check;
using test::fmt;

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    const ui::checks::PresetSandbox presetSandbox; // the user's own presets are never read or written here
    std::printf ("Aegis UI check\n");
    AegisProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);

    check (proc.getName() == juce::String (gui::kProjectWord) + " " + gui::kPluginWord, "the reported name is the nameplate's two words");
    check (proc.getParameters().size() == 8, fmt ("%d parameters: gain, ceiling, release, look-ahead, true peak, auto release, delta and match level", proc.getParameters().size()));
    check (lookaheadNames().size() == kNumLookahead, "the look-ahead choices match the engine's");
    const auto d = readParams (proc.apvts);
    check (std::fabs (d.gainDb) < 1e-4f && std::fabs (d.ceilingDb + 1.0f) < 1e-4f && std::fabs (d.releaseMs - 100.0f) < 0.01f && d.lookahead == kDefaultLookahead && d.truePeak && ! d.autoRelease,
           fmt ("a new instance has GAIN 0, CEILING -1 dBTP, RELEASE 100 ms, 2 ms of look-ahead, TRUE PEAK on and AUTO RELEASE off (%.3f, %.3f, %.3f, %d, %d, %d)", d.gainDb, d.ceilingDb, d.releaseMs, d.lookahead, (int) d.truePeak, (int) d.autoRelease));
    {
        // A session saved before AUTO RELEASE existed has no such parameter: it opens with it off, the old behaviour.
        AegisProcessor old;
        auto state = old.apvts.copyState();
        for (int i = state.getNumChildren() - 1; i >= 0; --i)
            if (state.getChild (i).getProperty ("id").toString() == id::autoRelease)
                state.removeChild (i, nullptr);
        auto xml = state.createXml();
        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary (*xml, block);
        AegisProcessor loaded;
        setValue (loaded.apvts, id::autoRelease, 1.0f);
        loaded.setStateInformation (block.getData(), (int) block.getSize());
        check (! readParams (loaded.apvts).autoRelease, "a session saved without AUTO RELEASE opens with it off");
    }

    // The latency the host is told is the engine's, and follows the look-ahead.
    check (proc.getLatencySamples() == lookaheadSamples (48000.0, kDefaultLookahead) + kDetectorDelay, fmt ("the host is told %d samples of latency", proc.getLatencySamples()));
    {
        setValue (proc.apvts, id::lookahead, 3.0f);
        juce::AudioBuffer<float> buffer (2, 512);
        buffer.clear();
        juce::MidiBuffer midi;
        proc.processBlock (buffer, midi);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        check (proc.getLatencySamples() == lookaheadSamples (48000.0, 3) + kDetectorDelay, fmt ("after LOOK-AHEAD is set to 5 ms the host is told %d samples", proc.getLatencySamples()));
        setValue (proc.apvts, id::lookahead, (float) kDefaultLookahead);
    }

    // Bypassed by the host: the sound comes out as late as the limiter reports, not early.
    {
        AegisProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        const int latency = q.getLatencySamples();
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        std::vector<float> heard;
        for (int block = 0; block < 4; ++block)
        {
            buffer.clear();
            if (block == 0)
                for (int c = 0; c < 2; ++c)
                    buffer.setSample (c, 10, 0.5f);
            q.processBlockBypassed (buffer, midi);
            for (int i = 0; i < 512; ++i)
                heard.push_back (buffer.getSample (1, i));
        }
        int at = -1;
        for (size_t i = 0; i < heard.size(); ++i)
            if (heard[i] != 0.0f)
                at = (int) i;
        check (latency > 0 && at == 10 + latency && heard[(size_t) at] == 0.5f, fmt ("a bypassed block comes out delayed by the reported latency: an impulse at 10 is heard at %d (latency %d)", at, latency));
    }

    // The ceiling holds through the real processor, in stereo and in mono.
    {
        AegisProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        setValue (q.apvts, id::gain, 12.0f);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        float peak = 0.0f;
        for (int block = 0; block < 200; ++block)
        {
            for (int i = 0; i < 512; ++i)
                for (int c = 0; c < 2; ++c)
                    buffer.setSample (c, i, 0.7f * std::sin (0.07f * (float) (block * 512 + i) * (float) (c + 1)));
            q.processBlock (buffer, midi);
            if (block > 20)
                peak = std::max (peak, buffer.getMagnitude (0, 512));
        }
        check (peak <= std::pow (10.0f, -1.0f / 20.0f) + 1e-4f, fmt ("a loud tone through the processor stays under -1 dBFS (%.3f)", 20.0f * std::log10 (peak)));
        check (proc.isBusesLayoutSupported ([&] { auto l = proc.getBusesLayout(); l.getChannelSet (true, 0) = juce::AudioChannelSet::mono(); l.getChannelSet (false, 0) = juce::AudioChannelSet::mono(); return l; }()),
               "a mono layout is supported");
    }

    {
        std::unique_ptr<juce::AudioProcessorEditor> holder (proc.createEditor());
        auto& editor = ui::innerOf<AegisEditor> (*holder);
        check (ui::hasEditorAspect (editor.getWidth(), editor.getHeight()), "the editor is drawn at 16:10, the shape of every plugin");
        editor.setVisible (true);
        check (editor.lookaheadBox.getNumItems() == kNumLookahead, "the look-ahead selector has the parameter's items");
        check (editor.getWidth() > 600 && editor.releaseKnob.getRight() < editor.lookaheadBox.getX() && editor.truePeakButton.getBottom() < editor.getHeight(), "the controls fit the window");
        editor.truePeakButton.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        check (! readParams (proc.apvts).truePeak, "the TRUE PEAK switch sets the parameter");
        check (ui::hasNote (editor.notes(), "TRUE PEAK is off", ui::Severity::warning), "with TRUE PEAK off, a note says the sound between the samples can go over");
        editor.truePeakButton.triggerClick();
    }

    // PASTE: a limiter setting copied from Themis' plan sets the ceiling and moves GAIN, and says what it did.
    {
        AegisProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        setValue (q.apvts, id::gain, 5.0f);
        setValue (q.apvts, id::ceiling, -0.2f);
        setValue (q.apvts, id::truePeak, 0.0f);
        const auto said = pasteLimiter (q.apvts, "pantheon-bands 1\nlimiter ceiling=-1.0 gainchange=-3.2");
        const auto p = readParams (q.apvts);
        check (std::fabs (p.ceilingDb + 1.0f) < 0.01f && std::fabs (p.gainDb - 1.8f) < 0.01f && p.truePeak,
               fmt ("a pasted ceiling of -1 and a gain change of -3.2 dB take CEILING to %.1f and GAIN from 5.0 to %.1f, with TRUE PEAK switched on", p.ceilingDb, p.gainDb));
        check ((int) said.size() <= ui::kMaxNoteChars, fmt ("what it says fits a line of the strip (%d characters): %s", (int) said.size(), said.c_str()));
        pasteLimiter (q.apvts, "pantheon-bands 1\nlimiter gainchange=-6.0");
        check (readParams (q.apvts).gainDb == 0.0f && pasteLimiter (q.apvts, "pantheon-bands 1\nlimiter gainchange=-6.0").find ("end of its range") != std::string::npos,
               "taking off more than GAIN has stops at 0 and says so");
        setValue (q.apvts, id::gain, 22.0f);
        pasteLimiter (q.apvts, "pantheon-bands 1\nlimiter gainchange=5.0");
        check (readParams (q.apvts).gainDb <= kMaxGainDb + 1e-4f, "raising it stops at the top of the range");
        const auto before = readParams (q.apvts);
        check (pasteLimiter (q.apvts, "pantheon-bands 1\nbell freq=270 gain=-2.0 q=0.70 place=mid").empty() && pasteLimiter (q.apvts, "hello").empty()
                   && readParams (q.apvts).gainDb == before.gainDb && readParams (q.apvts).ceilingDb == before.ceilingDb,
               "a band list or any other text pastes nothing and changes nothing");
        // amount=0.5 takes half of the gain change (-4 dB from 5 dB gives 3 dB); the ceiling is absolute and is not scaled.
        setValue (q.apvts, id::gain, 5.0f);
        pasteLimiter (q.apvts, "pantheon-bands 1\nlimiter ceiling=-1.0 gainchange=-4.0 amount=0.5");
        check (std::fabs (readParams (q.apvts).gainDb - 3.0f) < 0.01f && std::fabs (readParams (q.apvts).ceilingDb + 1.0f) < 0.01f,
               "amount=0.5 halves a pasted gain change (5 dB to 3 dB), and the ceiling is still -1 dBTP");
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<AegisEditor> (*holder);
        editor.setVisible (true);
        editor.pasteFromClipboard ("hello");
        check (ui::hasNote (editor.shownNotes(), "Nothing to paste", ui::Severity::info), "PASTE with nothing to paste says what to copy, in the strip");
        bool pasteFits = true;
        for (const auto& n : editor.shownNotes())
            pasteFits = pasteFits && (int) n.text.size() <= ui::kMaxNoteChars;
        check (pasteFits, "the PASTE message and the notes with it fit a line of the strip");
        check (editor.pasteButton.getRight() < editor.guideButton.getX() && editor.presetBox.getRight() < editor.pasteButton.getX(), "the PASTE button fits the header beside GUIDE");
        check (editor.autoReleaseButton.getRight() < editor.getWidth() && editor.autoReleaseButton.getBottom() < editor.getHeight() && ! editor.autoReleaseButton.getBounds().intersects (editor.truePeakButton.getBounds()),
               "AUTO RELEASE fits beside TRUE PEAK");
    }

    // OUT PEAK: what leaves, never over the ceiling, held until CLEAR or until the ceiling changes.
    {
        AegisProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        setValue (q.apvts, id::gain, 12.0f);
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<AegisEditor> (*holder);
        editor.setVisible (true);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        for (int block = 0; block < 60; ++block)
        {
            for (int i = 0; i < 512; ++i)
                for (int c = 0; c < 2; ++c)
                    buffer.setSample (c, i, 0.7f * std::sin (0.07f * (float) (block * 512 + i) * (float) (c + 1)));
            q.processBlock (buffer, midi);
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil (150);
        check (editor.outHoldDb() > -1.5f && editor.outHoldDb() <= -1.0f + 0.1f, fmt ("OUT PEAK reads %.2f dBTP with the ceiling at -1", editor.outHoldDb()));
        check (editor.reductionHoldDb() > 3.0f, fmt ("MAX REDUCTION holds the most the limiter took off: %.1f dB", editor.reductionHoldDb()));
        const auto where = editor.reductionHoldArea().getCentre().toFloat();
        const juce::MouseEvent click (juce::Desktop::getInstance().getMainMouseSource(), where, juce::ModifierKeys(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &editor, &editor, juce::Time::getCurrentTime(), where, juce::Time::getCurrentTime(), 1, false);
        editor.mouseDown (click);
        check (editor.reductionHoldDb() == 0.0f && editor.outHoldDb() > -1.5f, "a click on the MAX REDUCTION number clears that hold alone");
        setValue (q.apvts, id::ceiling, -6.0f);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (150);
        check (editor.outHoldDb() < -30.0f, "changing CEILING clears the hold (the old peak was read against another limit)");
        check (editor.deltaButton.getBounds().getRight() <= editor.getWidth() && ! editor.deltaButton.getBounds().intersects (editor.matchButton.getBounds()) && ! editor.matchButton.getBounds().intersects (editor.truePeakButton.getBounds()) && ! editor.lookaheadBox.getBounds().intersects (editor.deltaButton.getBounds()), "DELTA and MATCH fit beside LOOK-AHEAD");
    }

    // The state survives a round trip.
    {
        setValue (proc.apvts, id::ceiling, -3.5f);
        setValue (proc.apvts, id::release, 250.0f);
        juce::MemoryBlock saved;
        proc.getStateInformation (saved);
        AegisProcessor other;
        other.setStateInformation (saved.getData(), (int) saved.getSize());
        check (std::fabs (readParams (other.apvts).ceilingDb + 3.5f) < 0.01f && std::fabs (readParams (other.apvts).releaseMs - 250.0f) < 1.0f, "the state of a session comes back as it was saved");
    }

    // The notes.
    {
        AdviceInput in;
        check (adviceFor (in).size() == 1 && ui::hasNote (adviceFor (in), "Nothing is being limited", ui::Severity::info), "a default instance with nothing to limit says only that");
        in.params.gainDb = 6.0f;
        in.heldDb = 8.0f;
        check (ui::hasNote (adviceFor (in), "Taking off 8 dB", ui::Severity::warning), "8 dB of reduction is called squashing");
        in.params.ceilingDb = -0.1f;
        check (ui::hasNote (adviceFor (in), "ceiling above -0.3", ui::Severity::warning), "a ceiling above -0.3 dBTP warns about codecs");
        in.params.releaseMs = 20.0f;
        check (ui::hasNote (adviceFor (in), "RELEASE under 40", ui::Severity::info), "a fast release with this much reduction can distort bass");
        in.params.gainDb = 0.0f;
        in.heldDb = 0.0f;
        in.params.releaseMs = 100.0f;
        check (ui::hasNote (adviceFor (in), "Nothing is being limited", ui::Severity::info), "nothing limited: it says to raise GAIN");
        in.latencyMs = 2.7;
        in.params.delta = true;
        check (ui::hasNote (adviceFor (in), "DELTA is on", ui::Severity::warning), "DELTA on warns that this is not the sound");
        in.params.delta = false;
        in.params.matchLevel = true;
        check (ui::hasNote (adviceFor (in), "MATCH is on", ui::Severity::warning), "MATCH on warns that it is for comparing");
        in.params.delta = false;
        in.params.matchLevel = false;
        bool tooLong = false;
        const auto longest = [&] { for (const auto& n : adviceFor (in)) if ((int) n.text.size() > ui::kMaxNoteChars) { tooLong = true; std::printf ("  too long (%d): %s\n", (int) n.text.size(), n.text.c_str()); } };
        longest();
        in.params.truePeak = false;
        in.heldDb = 12.0f;
        in.params.ceilingDb = 0.0f;
        longest();
        in.params.matchLevel = true;
        longest();
        in.params.delta = true;
        longest();
        in.params.releaseMs = 20.0f; // the fast-release note needs reduction and a short RELEASE together
        longest();
        check (! tooLong, "every note fits a line of the strip");
    }

    // Presets: each applies, has a name and a one-line purpose, the chosen one is kept with the session, and the box is in the header.
    {
        AegisProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        bool all = q.getNumPrograms() == (int) presets().size() && q.getNumPrograms() >= 6;
        for (int i = 0; i < q.getNumPrograms(); ++i)
        {
            q.setCurrentProgram (i);
            const auto len = std::strlen (presets()[(size_t) i].purpose);
            all = all && q.getProgramName (i).isNotEmpty() && q.getCurrentProgram() == i && len > 20 && len <= 140;
        }
        check (all, fmt ("all %d presets apply, have a name and a one-line purpose", q.getNumPrograms()));
        const auto indexOf = [&] (const char* name)
        {
            for (int i = 0; i < q.getNumPrograms(); ++i)
                if (q.getProgramName (i) == name)
                    return i;
            check (false, std::string ("a preset called ") + name);
            return 0;
        };
        const auto raw = [&] (const juce::String& pid) { return q.apvts.getRawParameterValue (pid)->load(); };
        q.setCurrentProgram (indexOf ("Streaming Master"));
        check (std::fabs (raw (id::gain) - 3.0f) < 0.01f && std::fabs (raw (id::ceiling) + 1.0f) < 0.01f && (int) raw (id::lookahead) == 2 && raw (id::autoRelease) > 0.5f, "Streaming Master: 3 dB of gain, -1 dBTP, 2 ms of look-ahead, AUTO RELEASE on");
        q.setCurrentProgram (indexOf ("Tracking Safety"));
        check (std::fabs (raw (id::gain)) < 0.01f && std::fabs (raw (id::ceiling) + 3.0f) < 0.01f && (int) raw (id::lookahead) == 0 && raw (id::autoRelease) < 0.5f, "Tracking Safety: -3 dBTP and 0.5 ms, and the gain and AUTO RELEASE back to their defaults (a preset does not inherit the last one)");
        q.setCurrentProgram (0);
        check (std::fabs (raw (id::gain)) < 0.01f && std::fabs (raw (id::ceiling) + 1.0f) < 0.01f && std::fabs (raw (id::release) - 100.0f) < 0.5f && raw (id::truePeak) > 0.5f, "Init is the defaults");
        const int chosen = indexOf ("Loud Master");
        q.setCurrentProgram (chosen);
        check (std::fabs (raw (id::gain) - 6.0f) < 0.01f, "Loud Master: 6 dB of gain");
        juce::MemoryBlock saved;
        q.getStateInformation (saved);
        AegisProcessor other;
        other.setStateInformation (saved.getData(), (int) saved.getSize());
        check (other.getCurrentProgram() == chosen, "the chosen preset is saved with the session");
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<AegisEditor> (*holder);
        editor.setVisible (true);
        check (editor.presetBox.getNumItems() == q.getNumPrograms() + 1 && editor.presetBox.getSelectedId() == chosen + 1, "the editor's preset box lists the presets and shows the current one");
        check (editor.presetBox.getRight() < editor.getWidth() && ! editor.presetBox.getBounds().intersects (editor.guideButton.getBounds()), "the preset box fits the header beside the GUIDE button");
    }

    // The state records a change when its timer next writes it to the tree (in the undo step open then), so a change has settled when the tree holds it.
    // Pumps the message loop in 10 ms steps for at most 2 s; a check after it says what is wrong if the condition never holds.
    const auto pumpUntil = [] (auto&& done) {
        for (int waited = 0; ! done() && waited < 2000; waited += 10)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        return done();
    };
    const auto inTree = [] (juce::AudioProcessorValueTreeState& s, const juce::String& pid, float plain) {
        for (int i = 0; i < s.state.getNumChildren(); ++i)
        {
            const auto child = s.state.getChild (i);
            if (child.getProperty ("id").toString() == pid)
                return std::fabs ((float) child.getProperty ("value") - plain) < 1e-3f;
        }
        return false;
    };

    // UNDO / REDO, A / B and the header strip they sit in.
    {
        AegisProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<AegisEditor> (*holder);
        editor.setVisible (true);

        // Placement: UNDO / REDO and A / B sit side by side in the header strip and overlap none of the header controls.
        const auto undoR = editor.undoControls().getBounds(), abR = editor.abControls().getBounds();
        check (editor.undoControls().isVisible() && editor.abControls().isVisible() && editor.undoControls().undoSwitch().isVisible() && editor.abControls().button (1).isVisible(),
               "UNDO / REDO and A / B are on screen");
        check (editor.getLocalBounds().contains (undoR) && editor.getLocalBounds().contains (abR), "UNDO / REDO and A / B are inside the editor");
        check (! undoR.intersects (abR) && abR.getX() > undoR.getRight(), "UNDO / REDO and A / B sit side by side without overlapping");
        check (undoR.getX() >= 12 + 250 && undoR.getBottom() <= editor.presetBox.getY() - 15, "UNDO / REDO are right of the nameplate and above the preset label");
        const juce::Rectangle<int> others[] { editor.presetBox.getBounds(), editor.lookaheadBox.getBounds(), editor.guideButton.getBounds(), editor.pasteButton.getBounds(), editor.delayTip.getBounds() };
        bool clear = true;
        for (const auto& r : others)
            clear = clear && ! undoR.intersects (r) && ! abR.intersects (r);
        check (clear, "UNDO / REDO and A / B overlap neither the preset box, LOOK-AHEAD, PASTE, the delay nor GUIDE");

        // Each change made with its own step is taken back by one UNDO, and REDO brings it again.
        q.undo.clearUndoHistory();
        ui::beginUndoStep (q.apvts, "Gain");
        setValue (q.apvts, id::gain, 3.0f);
        pumpUntil ([&] { return inTree (q.apvts, id::gain, 3.0f); }); // the tree takes the change in the step open now
        ui::beginUndoStep (q.apvts, "Ceiling");
        setValue (q.apvts, id::ceiling, -2.0f);
        pumpUntil ([&] { return inTree (q.apvts, id::gain, 3.0f) && inTree (q.apvts, id::ceiling, -2.0f); });
        check (editor.undoControls().undoSwitch().isEnabled() && ! editor.undoControls().redoSwitch().isEnabled(), "after two changes UNDO is lit and REDO is not");
        editor.undoControls().undo();
        check (std::fabs (readParams (q.apvts).ceilingDb + 1.0f) < 1e-3f && std::fabs (readParams (q.apvts).gainDb - 3.0f) < 1e-3f, "UNDO takes back the last change only (CEILING back to -1, GAIN stays at 3)");
        editor.undoControls().undo();
        check (std::fabs (readParams (q.apvts).gainDb) < 1e-3f, "a second UNDO takes back the gain too (0 dB)");
        pumpUntil ([&] { return editor.undoControls().redoSwitch().isEnabled(); });
        check (editor.undoControls().redoSwitch().isEnabled(), "REDO is lit after an UNDO");
        editor.undoControls().redo();
        check (std::fabs (readParams (q.apvts).gainDb - 3.0f) < 1e-3f, "REDO brings the gain back (3 dB)");

        // Cmd+Z and Shift+Cmd+Z reach the same buttons from the keyboard: the editor hands them to UndoButtons::handleKey.
        check (editor.undoControls().handleKey (juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)) && std::fabs (readParams (q.apvts).gainDb) < 1e-3f,
               "Cmd+Z undoes the gain step (0 dB)");
        check (editor.undoControls().handleKey (juce::KeyPress ('z', juce::ModifierKeys (juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier), 0))
                   && std::fabs (readParams (q.apvts).gainDb - 3.0f) < 1e-3f,
               "Shift+Cmd+Z redoes it (3 dB)");

        // A preset is one step: one UNDO puts back everything it moved, and the change made before it stays.
        q.undo.clearUndoHistory();
        ui::beginUndoStep (q.apvts, "Ceiling");
        setValue (q.apvts, id::ceiling, -2.0f);
        pumpUntil ([&] { return inTree (q.apvts, id::ceiling, -2.0f); });
        int loud = 0;
        for (int i = 0; i < q.getNumPrograms(); ++i)
            if (q.getProgramName (i) == "Loud Master")
                loud = i;
        q.setCurrentProgram (loud);
        pumpUntil ([&] { return inTree (q.apvts, id::gain, 6.0f) && inTree (q.apvts, id::autoRelease, 1.0f); });
        check (std::fabs (readParams (q.apvts).gainDb - 6.0f) < 1e-3f, "the Loud Master preset is applied (6 dB of gain)");
        editor.undoControls().undo();
        check (std::fabs (readParams (q.apvts).gainDb - 3.0f) < 1e-3f && std::fabs (readParams (q.apvts).ceilingDb + 2.0f) < 1e-3f && ! readParams (q.apvts).autoRelease
                   && readParams (q.apvts).lookahead == kDefaultLookahead,
               "one UNDO takes back the whole preset (GAIN 3, CEILING -2, AUTO RELEASE off, LOOK-AHEAD back); the change before it stays");

        // A / B: each slot keeps its settings, switching restores both, and a listening aid (DELTA) is kept across a switch.
        q.undo.clearUndoHistory();
        setValue (q.apvts, id::gain, 2.0f);
        setValue (q.apvts, id::ceiling, -2.0f);
        pumpUntil ([&] { return inTree (q.apvts, id::gain, 2.0f) && inTree (q.apvts, id::ceiling, -2.0f); });
        editor.abControls().button (1).onClick(); // B starts as a copy of A
        check (q.ab.active() == 1 && editor.abControls().button (1).getToggleState() && ! editor.abControls().button (0).getToggleState(), "B is chosen and lit, A is not");
        check (std::fabs (readParams (q.apvts).gainDb - 2.0f) < 1e-3f, "B starts as a copy of A (GAIN 2 dB)");
        setValue (q.apvts, id::gain, 4.0f);
        setValue (q.apvts, id::delta, 1.0f);
        pumpUntil ([&] { return inTree (q.apvts, id::gain, 4.0f) && inTree (q.apvts, id::delta, 1.0f); });
        editor.abControls().button (0).onClick();
        pumpUntil ([&] { return inTree (q.apvts, id::gain, 2.0f); });
        check (std::fabs (readParams (q.apvts).gainDb - 2.0f) < 1e-3f && readParams (q.apvts).delta, "switching to A brings back A's GAIN (2 dB) and keeps DELTA on");
        editor.abControls().button (1).onClick();
        pumpUntil ([&] { return inTree (q.apvts, id::gain, 4.0f); });
        check (std::fabs (readParams (q.apvts).gainDb - 4.0f) < 1e-3f, "switching back to B brings back B's GAIN (4 dB)");
        editor.undoControls().undo();
        check (std::fabs (readParams (q.apvts).gainDb - 2.0f) < 1e-3f, "UNDO takes back the A / B switch as one step (A again)");

        // A session saved with A / B keeps the active slot; one from before A / B opens on slot A.
        editor.abControls().button (0).onClick();
        juce::MemoryBlock saved;
        q.getStateInformation (saved);
        AegisProcessor reopened;
        reopened.setStateInformation (saved.getData(), (int) saved.getSize());
        check (reopened.ab.active() == 0 && ! reopened.ab.hasSettings (1), "the session keeps which slot is active (A here), not the slots themselves");
        editor.abControls().button (1).onClick();
        q.getStateInformation (saved);
        AegisProcessor onB;
        onB.setStateInformation (saved.getData(), (int) saved.getSize());
        check (onB.ab.active() == 1, "a session saved on B opens on B");
        if (auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize()))
        {
            check (xml->getIntAttribute ("abSlot", -1) == 1, "the B session carries abSlot 1 before it is taken out");
            xml->removeAttribute ("abSlot");
            juce::MemoryBlock legacy;
            juce::AudioProcessor::copyXmlToBinary (*xml, legacy);
            AegisProcessor before;
            before.setStateInformation (legacy.getData(), (int) legacy.getSize());
            check (before.ab.active() == 0, "a session from before A / B (no abSlot) opens on slot A");
        }
        else
            check (false, "the saved session is readable as XML");

        // The tooltips: each painted part of the display has its own text, the areas do not overlap one another, the controls or the MAX number, and
        // the MAX number's area still clears the hold when clicked (its strip hands the click to the editor).
        check (editor.reductionTip.getTooltip().contains ("nine seconds") && editor.maxTip.getTooltip().contains ("Click this number") && editor.outPeakTip.getTooltip().contains ("CEILING")
                   && editor.levelTip.getTooltip().contains ("CEILING") && editor.delayTip.getTooltip().contains ("LOOK-AHEAD"),
               "the display's parts each have a tooltip (trace, MAX, OUT PEAK, IN / OUT, delay)");
        const juce::Rectangle<int> tipAreas[] { editor.reductionTip.getBounds(), editor.maxTip.getBounds(), editor.outPeakTip.getBounds(), editor.levelTip.getBounds(), editor.delayTip.getBounds() };
        bool tipsFit = true;
        for (int i = 0; i < 5; ++i)
            for (int j = i + 1; j < 5; ++j)
                tipsFit = tipsFit && ! tipAreas[i].intersects (tipAreas[j]);
        for (const auto& r : tipAreas)
            tipsFit = tipsFit && editor.getLocalBounds().contains (r) && ! r.intersects (editor.clearOutButton.getBounds()) && ! r.intersects (undoR) && ! r.intersects (abR);
        check (tipsFit, "the tooltip areas lie inside the window, do not overlap each other, the CLEAR button or the UNDO / A / B strip");
        check (editor.maxTip.getBounds() == editor.reductionHoldArea(), "the MAX tooltip area is the MAX number's click area");
        q.undo.clearUndoHistory();
        q.engine.reductionMeter.store (4.0f);
        pumpUntil ([&] { return editor.reductionHoldDb() >= 3.9f; });
        check (editor.reductionHoldDb() >= 3.9f, "the MAX hold has risen to the reduction before the click");
        const auto where = editor.maxTip.getLocalBounds().getCentre().toFloat();
        const juce::MouseEvent tipClick (juce::Desktop::getInstance().getMainMouseSource(), where, juce::ModifierKeys(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &editor.maxTip, &editor.maxTip,
                                         juce::Time::getCurrentTime(), where, juce::Time::getCurrentTime(), 1, false);
        editor.maxTip.mouseDown (tipClick);
        check (editor.reductionHoldDb() == 0.0f, "a click on the MAX tooltip area clears the MAX hold (the strip hands the click to the editor)");
    }

    // PASTE is one UNDO step: the CEILING, TRUE PEAK and GAIN it writes come back together.
    {
        AegisProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<AegisEditor> (*holder);
        editor.setVisible (true);
        setValue (q.apvts, id::gain, 5.0f);
        setValue (q.apvts, id::ceiling, -0.2f);
        setValue (q.apvts, id::truePeak, 0.0f);
        pumpUntil ([&] { return inTree (q.apvts, id::gain, 5.0f) && inTree (q.apvts, id::ceiling, -0.2f) && inTree (q.apvts, id::truePeak, 0.0f); });
        q.undo.clearUndoHistory();
        editor.pasteFromClipboard ("pantheon-bands 1\nlimiter ceiling=-1.0 gainchange=-3.2");
        pumpUntil ([&] { return inTree (q.apvts, id::ceiling, -1.0f) && inTree (q.apvts, id::truePeak, 1.0f); });
        check (std::fabs (readParams (q.apvts).ceilingDb + 1.0f) < 0.01f && std::fabs (readParams (q.apvts).gainDb - 1.8f) < 0.01f, "PASTE sets CEILING -1 and GAIN 1.8 dB");
        editor.undoControls().undo();
        check (std::fabs (readParams (q.apvts).ceilingDb + 0.2f) < 0.01f && std::fabs (readParams (q.apvts).gainDb - 5.0f) < 0.01f && ! readParams (q.apvts).truePeak,
               "one UNDO takes back the whole PASTE (CEILING -0.2, GAIN 5 dB, TRUE PEAK off)");
    }

    // AUTO GAIN: the button is in the editor and clear of the controls; a listen sets GAIN once, as one UNDO step; silence leaves GAIN as it was.
    {
        AegisProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<AegisEditor> (*holder);
        editor.setVisible (true);
        const auto b = editor.autoGainButton.getBounds();
        const juce::Rectangle<int> others[] { editor.autoReleaseButton.getBounds(), editor.truePeakButton.getBounds(), editor.deltaButton.getBounds(), editor.matchButton.getBounds(),
                                              editor.pasteButton.getBounds(), editor.guideButton.getBounds(), editor.presetBox.getBounds(), editor.undoControls().getBounds(),
                                              editor.abControls().getBounds(), editor.gainKnob.getBounds(), editor.ceilingKnob.getBounds(), editor.releaseKnob.getBounds(),
                                              editor.lookaheadBox.getBounds() };
        bool clear = true;
        for (const auto& r : others)
            clear = clear && ! b.intersects (r);
        check (editor.autoGainButton.isVisible() && editor.getLocalBounds().contains (b) && clear && b.getWidth() >= 80,
               fmt ("AUTO GAIN is on screen, inside the editor, %d px wide, and beside none of the controls", b.getWidth()));

        // The loop plays a steady tone of the given peak through the processor, as the host would.
        const auto play = [] (AegisProcessor& pr, double peakDb, int samples, bool silent) {
            const float amp = (float) std::pow (10.0, peakDb / 20.0);
            for (int start = 0; start < samples; start += 512)
            {
                const int n = std::min (512, samples - start);
                juce::AudioBuffer<float> buffer (2, n);
                for (int i = 0; i < n; ++i)
                {
                    const float v = silent ? 0.0f : amp * (float) std::sin (2.0 * M_PI * 1000.0 * (start + i) / 48000.0);
                    buffer.setSample (0, i, v);
                    buffer.setSample (1, i, v);
                }
                juce::MidiBuffer midi;
                pr.processBlock (buffer, midi);
            }
        };

        // A tone at -6 dBFS (its loudest part) with CEILING -1 and GAIN 0: the listen sets GAIN to +8 dB, as one UNDO step.
        setValue (q.apvts, id::gain, 0.0f);
        setValue (q.apvts, id::ceiling, -1.0f);
        ui::beginUndoStep (q.apvts, "Settings");
        pumpUntil ([&] { return inTree (q.apvts, id::gain, 0.0f) && inTree (q.apvts, id::ceiling, -1.0f); });
        q.undo.clearUndoHistory();
        editor.autoGainButton.onClick();
        check (ui::hasNote (editor.shownNotes(), "listening", ui::Severity::info), "a click on AUTO GAIN says in the strip that it is listening");
        play (q, -6.0, 48000, false);
        editor.finishAutoGain();
        pumpUntil ([&] { return inTree (q.apvts, id::gain, 8.0f); });
        check (std::fabs (readParams (q.apvts).gainDb - 8.0f) < 0.1f, fmt ("AUTO GAIN sets GAIN to %.2f dB for a -6 dBFS passage at CEILING -1", readParams (q.apvts).gainDb));
        check (ui::hasNote (editor.shownNotes(), "set GAIN to 8.0 dB", ui::Severity::info), "the strip says what AUTO GAIN set");
        editor.undoControls().undo();
        check (std::fabs (readParams (q.apvts).gainDb) < 1e-4f, "one UNDO takes back the AUTO GAIN change");

        // Silence: nothing is heard, GAIN stays where it is, and the strip says so.
        setValue (q.apvts, id::gain, 5.0f);
        pumpUntil ([&] { return inTree (q.apvts, id::gain, 5.0f); });
        play (q, 0.0, 4096, true); // the readers' last taps of the tone before this carry its peak into the first samples: let them run out before the listen
        editor.autoGainButton.onClick();
        play (q, 0.0, 48000, true);
        editor.finishAutoGain();
        check (std::fabs (readParams (q.apvts).gainDb - 5.0f) < 1e-3f, fmt ("silence leaves GAIN at 5 dB (it is %.4f)", readParams (q.apvts).gainDb));
        check (ui::hasNote (editor.shownNotes(), "heard nothing", ui::Severity::info), "the strip says that AUTO GAIN heard nothing");

        // Other settings chosen while it listens: its answer belongs to the ones that are gone.
        juce::MemoryBlock session;
        q.getStateInformation (session);
        const std::pair<const char*, std::function<void()>> changes[] { { "a preset", [&] { q.setCurrentProgram (2); } }, { "B of A / B", [&] { q.ab.select (1); } }, { "UNDO", [&] { editor.undoControls().undo(); } },
                                                                       { "REDO", [&] { editor.undoControls().redo(); } }, { "a session", [&] { q.setStateInformation (session.getData(), (int) session.getSize()); } } };
        for (const auto& [what, change] : changes)
        {
            editor.autoGainButton.onClick();
            play (q, -6.0, 48000, false);
            change();
            const float chosen = readParams (q.apvts).gainDb;
            pumpUntil ([&] { return ui::hasNote (editor.shownNotes(), "AUTO GAIN stopped: the settings", ui::Severity::info); });
            check (ui::hasNote (editor.shownNotes(), "AUTO GAIN stopped: the settings", ui::Severity::info) && std::fabs (readParams (q.apvts).gainDb - chosen) < 1e-4f,
                   juce::String (what).toStdString() + " chosen while AUTO GAIN listens ends it, and GAIN stays as chosen");
        }
        q.undo.clearUndoHistory();
        editor.autoGainButton.onClick();
        editor.undoControls().undo();
        check (ui::hasNote (editor.shownNotes(), "AUTO GAIN is listening", ui::Severity::info), "UNDO with nothing to take back does not end it");
    }

    // The kit's behaviour that every plugin relies on, checked here on a real processor: what UNDO takes back, a typed value, a preset chosen again, and a session loaded while in use.
    {
        AegisProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<AegisEditor> (*holder);
        editor.setVisible (true);
        const auto gain = [&] { return readParams (q.apvts).gainDb; };
        const auto settle = [&] { juce::ignoreUnused (q.apvts.copyState()); };

        // A / B: UNDO of a switch brings back the slot with its settings, so the next switch keeps them in the right one.
        setValue (q.apvts, id::gain, 2.0f);
        editor.abControls().button (1).onClick();
        setValue (q.apvts, id::gain, 4.0f);
        editor.abControls().button (0).onClick();
        editor.undoControls().undo();
        check (q.ab.active() == 1 && std::fabs (gain() - 4.0f) < 1e-3f, fmt ("UNDO of a switch to A is back on B with B's gain (%.1f dB)", gain()));
        editor.abControls().button (0).onClick();
        check (std::fabs (gain() - 2.0f) < 1e-3f, fmt ("... and A still has its own gain after it (%.1f dB)", gain()));
        editor.undoControls().undo();
        editor.undoControls().redo();
        check (q.ab.active() == 0 && std::fabs (gain() - 2.0f) < 1e-3f, "REDO of the switch is on A again");

        // A knob touched right after a switch is its own step (its gesture begins one in the state), so one UNDO takes back the knob only and the next the whole switch.
        const auto drag = [] (ui::Knob& knob, double v) {
            for (auto* child : knob.getChildren())
                if (auto* slider = dynamic_cast<juce::Slider*> (child))
                {
                    const juce::Slider::ScopedDragNotification gesture (*slider);
                    slider->setValue (v, juce::sendNotificationSync);
                }
        };
        editor.abControls().button (1).onClick();
        drag (editor.ceilingKnob, -3.0);
        drag (editor.gainKnob, 9.0);
        editor.undoControls().undo();
        check (std::fabs (gain() - 4.0f) < 1e-3f && std::fabs (readParams (q.apvts).ceilingDb + 3.0f) < 1e-3f, "two knobs moved at once after each other are two steps");
        editor.undoControls().undo();
        check (q.ab.active() == 1 && std::fabs (gain() - 4.0f) < 1e-3f && std::fabs (readParams (q.apvts).ceilingDb + 1.0f) < 1e-3f, "... and neither is part of the A / B switch just before them");
        editor.undoControls().undo();
        check (q.ab.active() == 0 && std::fabs (gain() - 2.0f) < 1e-3f, "the switch is one step, slot and settings");

        // A change the state has not written down yet (its timer is up to half a second late) belongs to its own step.
        q.undo.clearUndoHistory();
        ui::beginUndoStep (q.apvts, "Gain");
        setValue (q.apvts, id::gain, 3.0f);
        ui::beginUndoStep (q.apvts, "Ceiling");
        setValue (q.apvts, id::ceiling, -2.0f);
        editor.undoControls().undo();
        check (std::fabs (gain() - 3.0f) < 1e-3f && std::fabs (readParams (q.apvts).ceilingDb + 1.0f) < 1e-3f, "two quick changes are two steps, and UNDO at once takes back the second only");

        // A preset: UNDO brings back its name too, and choosing the one shown loads it afresh.
        const int first = q.getCurrentProgram(), other = first == 1 ? 2 : 1;
        editor.presetBox.choose (other + 1);
        check (q.getCurrentProgram() == other, "a preset is chosen in the box");
        editor.undoControls().undo();
        check (q.getCurrentProgram() == first && std::fabs (gain() - 3.0f) < 1e-3f, "UNDO brings back the settings and the preset they belong to");
        editor.presetBox.choose (other + 1);
        const float loaded = gain();
        setValue (q.apvts, id::gain, loaded + 1.5f);
        editor.presetBox.armShownItem(); // what opening the menu does; then the item's own action, which a click on it runs
        bool hasAction = false;
        for (juce::PopupMenu::MenuItemIterator it (*editor.presetBox.getRootMenu(), true); it.next();)
            if (it.getItem().itemID == other + 1 && it.getItem().action != nullptr)
            {
                hasAction = true;
                it.getItem().action();
            }
        check (hasAction && std::fabs (gain() - loaded) < 1e-3f, "choosing the preset already shown loads it afresh");

        // A typed value is one gesture: one undo step of its own.
        settle();
        q.undo.clearUndoHistory();
        ui::beginUndoStep (q.apvts, "Ceiling");
        setValue (q.apvts, id::ceiling, -4.0f);
        editor.gainKnob.beginTyping();
        juce::TextEditor* entry = nullptr;
        for (auto* child : editor.gainKnob.getChildren())
            if (auto* te = dynamic_cast<juce::TextEditor*> (child))
                entry = te;
        check (entry != nullptr, "(the knob has an entry)");
        if (entry != nullptr)
        {
            entry->setText ("7", false);
            entry->onReturnKey();
            check (std::fabs (gain() - 7.0f) < 1e-3f, "a typed value is taken");
            editor.undoControls().undo();
            check (std::fabs (gain() - loaded) < 1e-3f && std::fabs (readParams (q.apvts).ceilingDb + 4.0f) < 1e-3f, "one UNDO takes back the typed value and leaves the change made before it");
        }

        // A session loaded while the window is open: a new window size goes into that session, not into the tree it replaced.
        juce::MemoryBlock saved;
        q.getStateInformation (saved);
        q.setStateInformation (saved.getData(), (int) saved.getSize());
        holder->setSize (holder->getWidth() * 3 / 4, holder->getHeight() * 3 / 4);
        check (std::fabs ((double) q.apvts.state.getProperty ("uiScale") - 0.75) < 0.01, fmt ("the window size set after a session was loaded is kept with it (%.2f)", (double) q.apvts.state.getProperty ("uiScale")));

        // A session with no value for a parameter gives it the default, whatever this instance had.
        auto bare = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
        bare->deleteAllChildElementsWithTagName ("PARAM");
        juce::AudioProcessor::copyXmlToBinary (*bare, saved);
        for (const float extreme : { 0.0f, 1.0f })
        {
            for (auto* param : q.getParameters())
                param->setValueNotifyingHost (extreme);
            settle();
            q.setStateInformation (saved.getData(), (int) saved.getSize());
            bool defaults = true;
            for (auto* param : q.getParameters())
                defaults = defaults && std::fabs (param->getValue() - param->getDefaultValue()) < 1e-3f;
            check (defaults, fmt ("a session with no parameters in it opens with every one at its default (from all at %.0f)", extreme));
        }
    }

    std::printf ("\nThe user's own presets\n");
    {
        const auto say = [] (bool ok, const juce::String& what) { check (ok, what.toStdString()); };
        ui::checks::userPresets<AegisProcessor, AegisEditor> (say, [] (AegisProcessor& p) -> ui::UserPresets& { return p.programs.user; },
            [] (AegisEditor& e) -> ui::PresetBox& { return e.presetBox; }, "gain", ""); // DELTA and MATCH are set by a preset too: it switches them off
    }

    return test::finish ("AegisUiCheck");
}
