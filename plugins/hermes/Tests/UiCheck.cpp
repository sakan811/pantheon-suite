// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Builds the editor on the real processor and checks what a host and a user would meet: the parameters, the name, the controls, loading a reference file
// (and what happens with a bad one), the audio path, the state, and the notes.

#include <atomic>
#include <thread>
#include "Advice.h"
#include "Check.h"
#include "PluginEditor.h"
#include "../../../shared/ui/Tests/PresetChecks.h"
#include <pantheon/ui/Scaled.h>

using namespace hermes;
using test::check;
using test::fmt;

namespace
{
// A reference file in a temporary folder: a sine of the given level, written as a WAV.
juce::File makeReference (const juce::String& name, double rate, int channels, float peakDb, double seconds = 3.0)
{
    const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (name);
    file.deleteFile();
    juce::AudioBuffer<float> buffer (channels, (int) (rate * seconds));
    const float a = std::pow (10.0f, peakDb / 20.0f);
    for (int c = 0; c < channels; ++c)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            buffer.setSample (c, i, a * std::sin (2.0f * 3.14159265f * 1000.0f * (float) i / (float) rate));
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (file), rate, (unsigned) channels, 24, {}, 0));
    if (writer != nullptr)
        writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
    return file;
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    const ui::checks::PresetSandbox presetSandbox; // the user's own presets are never read or written here
    std::printf ("Hermes UI check\n");
    HermesProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);

    check (proc.getName() == juce::String (gui::kProjectWord) + " " + gui::kPluginWord, "the reported name is the nameplate's two words");
    check (proc.getParameters().size() == 9, fmt ("%d parameters: trim, polarity, listen, reference, level match, reference trim, auto reset, auto trim target and peak ceiling", proc.getParameters().size()));
    check (listenNames.size() == kNumListen, "the choice list matches the engine's modes");
    const auto d = readParams (proc.apvts);
    check (std::fabs (d.trimDb) < 1e-4f && ! d.polarity && d.listen == Listen::stereo && ! d.reference && d.levelMatch && ! d.resetOnPlay && proc.getLatencySamples() == 0, "a new instance changes nothing: trim 0, stereo, no reference playing, no latency");

    // Loading a reference.
    const auto wav = makeReference ("hermes_check_reference.wav", 44100.0, 1, -14.0f);
    {
        std::unique_ptr<juce::AudioProcessorEditor> holder (proc.createEditor());
        auto& editor = ui::innerOf<HermesEditor> (*holder);
        check (ui::hasEditorAspect (editor.getWidth(), editor.getHeight()), "the editor is drawn at 16:10, the shape of every plugin");
        editor.setVisible (true);
        check (editor.getWidth() > 800 && editor.levelMatch.getRight() <= editor.getWidth() && editor.levelMatch.getBottom() < editor.getHeight(), "the controls fit the window");
        editor.loadFile (juce::File ("/nonexistent/nothing.wav"));
        check (editor.status.isNotEmpty() && proc.referenceName().isEmpty(), "a file that is not there is refused with a reason, and nothing is loaded");
        editor.loadFile (wav);
        check (editor.status.isEmpty() && proc.referenceName() == wav.getFileName(), "a WAV is loaded");
        check (std::fabs (proc.referenceLufs() + 14.04) < 0.15, fmt ("a mono 44.1 kHz file is brought to the session's 48 kHz, made stereo and measured: %.2f LUFS (a -14 dBFS sine: -14.04)", proc.referenceLufs()));
        check (ui::hasNote (editor.notes(), "LEVEL MATCH brings", ui::Severity::info), "with a reference loaded and LEVEL MATCH on, a note says to let the meter run first");
        editor.seekTo (editor.barPoint (0.5f));
        {
            juce::AudioBuffer<float> b (2, 64);
            juce::MidiBuffer m;
            b.clear();
            proc.processBlock (b, m);
            check (std::fabs (proc.engine.referencePosition.load() - 0.5f) < 0.02f, fmt ("a click in the middle of the reference's bar seeks to it: %.3f", proc.engine.referencePosition.load()));
        }
        editor.reference.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        check (readParams (proc.apvts).reference && ui::hasNote (editor.notes(), "REF is on: you hear the reference", ui::Severity::warning), "REF sets the parameter, and a note says you hear the reference");
        editor.reference.triggerClick();
        editor.listen.setSelectedItemIndex ((int) Listen::mono, juce::sendNotificationSync);
        check (readParams (proc.apvts).listen == Listen::mono && ui::hasNote (editor.notes(), "LISTEN is not Stereo", ui::Severity::warning), "LISTEN sets the parameter, and a note says it is a check");
        editor.listen.setSelectedItemIndex ((int) Listen::stereo, juce::sendNotificationSync);
    }

    // The state keeps the file, and a processor that is given it loads it.
    {
        setValue (proc.apvts, id::trim, -4.5f);
        juce::MemoryBlock saved;
        proc.getStateInformation (saved);
        HermesProcessor other;
        other.setPlayConfigDetails (2, 2, 48000.0, 512);
        other.prepareToPlay (48000.0, 512);
        other.setStateInformation (saved.getData(), (int) saved.getSize());
        juce::MessageManager::getInstance()->runDispatchLoopUntil (800);
        check (std::fabs (readParams (other.apvts).trimDb + 4.5f) < 0.01f && other.referenceName() == wav.getFileName(), "the state of a session comes back as it was saved, and its reference is loaded again from its path");
    }

    // A state with no reference (or whose file is gone) clears the one that is loaded.
    {
        HermesProcessor other;
        other.setPlayConfigDetails (2, 2, 48000.0, 512);
        other.prepareToPlay (48000.0, 512);
        other.loadReference (wav);
        check (other.referenceName().isNotEmpty(), "(a reference is loaded)");
        HermesProcessor bare;
        juce::MemoryBlock none;
        bare.getStateInformation (none);
        other.setStateInformation (none.getData(), (int) none.getSize());
        check (other.referenceName().isEmpty(), "a session saved without a reference opens without one, not with the last session's");
        other.loadReference (wav);
        const auto gone = makeReference ("hermes_check_gone.wav", 48000.0, 2, -20.0, 0.5);
        other.loadReference (gone);
        juce::MemoryBlock withGone;
        other.getStateInformation (withGone);
        gone.deleteFile();
        other.loadReference (wav);
        other.setStateInformation (withGone.getData(), (int) withGone.getSize());
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
        check (other.referenceName().isEmpty(), "a session whose reference file has gone opens without a reference");
        check (other.whyNoReference().startsWith (gone.getFileName()), "... and says which file it misses, its name first");
        juce::MemoryBlock again;
        other.getStateInformation (again);
        const auto savedPath = [] (const juce::MemoryBlock& m) { auto xml = juce::AudioProcessor::getXmlFromBinary (m.getData(), (int) m.getSize()); return xml != nullptr ? xml->getStringAttribute ("refPath") : juce::String(); };
        check (savedPath (again) == gone.getFullPathName(), "saving that session again keeps the path: the file may only be out of reach today");

        // A file that is there but is no audio: not the last session's reference either.
        other.loadReference (wav);
        gone.replaceWithText ("not audio");
        other.setStateInformation (withGone.getData(), (int) withGone.getSize());
        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
        other.getStateInformation (again);
        check (other.referenceName().isEmpty() && other.whyNoReference().isNotEmpty() && savedPath (again) == gone.getFullPathName(),
               "a session whose reference cannot be read opens without one, says so, and keeps the path");
        gone.deleteFile();
        other.loadReference (wav);
        check (other.referenceName() == wav.getFileName() && other.whyNoReference().isEmpty(), "loading another clears the message");

        // A reference whose file goes while it is loaded, and then the sample rate changes: silence and a message, not the old copy at the wrong speed.
        const auto passing = makeReference ("hermes_check_passing.wav", 48000.0, 2, -20.0, 0.5);
        other.loadReference (passing);
        passing.deleteFile();
        other.prepareToPlay (44100.0, 512);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
        other.getStateInformation (again);
        check (other.referenceName().isEmpty() && other.whyNoReference() == passing.getFileName() + ": file not found" && savedPath (again) == passing.getFullPathName(),
               "a reference that cannot be read again at a new sample rate is taken off, says that its file is not there, and keeps its path");
        other.prepareToPlay (48000.0, 512);

        // The message of a failed LOAD belongs to the session it was made in.
        std::unique_ptr<juce::AudioProcessorEditor> holder (other.createEditor());
        auto& editor = ui::innerOf<HermesEditor> (*holder);
        editor.loadFile (juce::File ("/nonexistent/nothing.wav"));
        check (editor.status.isNotEmpty(), "(a LOAD fails)");
        other.setStateInformation (withGone.getData(), (int) withGone.getSize());
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
        check (editor.status.isEmpty() && other.whyNoReference().startsWith (gone.getFileName()), "a session loaded after a failed LOAD shows its own message");

        // Removing the reference: one that is missing, then one that plays.
        const auto pathSaved = [&other] { juce::MemoryBlock m; other.getStateInformation (m); auto xml = juce::AudioProcessor::getXmlFromBinary (m.getData(), (int) m.getSize()); return xml->getStringAttribute ("refPath"); };
        check (editor.loadOpensMenu(), "LOAD offers to remove a reference the session names and cannot find");
        editor.removeReference();
        check (! editor.loadOpensMenu() && other.whyNoReference().isEmpty() && pathSaved().isEmpty(), "removed, the message is gone and the session no longer names it; LOAD is the chooser again");
        editor.loadFile (wav);
        check (editor.loadOpensMenu() && other.referenceName().isNotEmpty() && pathSaved() == wav.getFullPathName(), "(a reference is loaded)");
        setValue (other.apvts, id::reference, 1.0f);
        const auto heard = [&other]
        {
            juce::AudioBuffer<float> silence (2, 512);
            juce::MidiBuffer none;
            float peak = 0.0f;
            for (int block = 0; block < 60; ++block)
            {
                silence.clear();
                other.processBlock (silence, none);
                if (block >= 40)
                    peak = std::max (peak, silence.getMagnitude (0, 512));
            }
            return peak;
        };
        const float with = heard();
        editor.removeReference();
        const float without = heard();
        check (with > 1e-3f && without == 0.0f && other.referenceName().isEmpty() && pathSaved().isEmpty(), fmt ("a reference that plays (%.3f) is silent once it is removed (%.3f), and is not saved", with, without));
    }

    // A host may load sessions on a thread of its own while the window reads the reference's name. The last session wins.
    {
        const auto second = makeReference ("hermes_check_second.wav", 48000.0, 2, -20.0, 0.5);
        const auto gone = makeReference ("hermes_check_gone.wav", 48000.0, 2, -20.0, 0.5);
        const auto sessionWith = [] (const juce::File& f)
        {
            HermesProcessor p;
            p.setPlayConfigDetails (2, 2, 48000.0, 512);
            p.prepareToPlay (48000.0, 512);
            p.loadReference (f);
            juce::MemoryBlock m;
            p.getStateInformation (m);
            return m;
        };
        const auto a = sessionWith (wav), b = sessionWith (second), c = sessionWith (gone);
        gone.deleteFile();
        HermesProcessor busy;
        busy.setPlayConfigDetails (2, 2, 48000.0, 512);
        busy.prepareToPlay (48000.0, 512);
        std::atomic<bool> done { false };
        std::thread host ([&]
        {
            for (int i = 0; i < 300; ++i)
                for (const auto* m : { &a, &c, &b })
                {
                    busy.setStateInformation (m->getData(), (int) m->getSize());
                    juce::MemoryBlock out;
                    busy.getStateInformation (out);
                }
            done = true;
        });
        bool known = true;
        while (! done)
        {
            const auto name = busy.referenceName(), why = busy.whyNoReference();
            known = known && (name.isEmpty() || name == wav.getFileName() || name == second.getFileName()) && (why.isEmpty() || why.startsWith (gone.getFileName()));
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
        }
        host.join();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (800);
        check (known && busy.referenceName() == second.getFileName() && busy.whyNoReference().isEmpty(), "sessions loaded on another thread: the name is always one of theirs, and the last session's reference is the one that stays");
        second.deleteFile();
    }

    // AUTO TRIM sets TRIM from the integrated loudness; AUTO RESET clears the meters when the transport starts.
    {
        HermesProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<HermesEditor> (*holder);
        editor.setVisible (true);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        struct Head : juce::AudioPlayHead
        {
            bool playing = false;
            juce::Optional<PositionInfo> getPosition() const override { PositionInfo i; i.setIsPlaying (playing); return i; }
        } head;
        q.setPlayHead (&head);
        const auto play = [&] (int blocks)
        {
            for (int b = 0; b < blocks; ++b)
            {
                for (int i = 0; i < 512; ++i)
                    for (int c = 0; c < 2; ++c)
                        buffer.setSample (c, i, 0.05f * std::sin (2.0f * 3.14159265f * 500.0f * (float) (b * 512 + i) / 48000.0f));
                q.processBlock (buffer, midi);
            }
        };
        play (200);
        const float measured = q.engine.integrated.load();
        editor.autoTrimButton.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        check (std::fabs (readParams (q.apvts).trimDb - (-14.0f - measured)) < 0.06f, fmt ("AUTO TRIM sets TRIM to %.1f dB (-14 target, %.1f LUFS read)", readParams (q.apvts).trimDb, measured));
        {
            const float trimmed = readParams (q.apvts).trimDb;
            // The state records a parameter change into the undo manager on its own message-thread timer, not at once: the raw value is set at the click, so wait for the step itself
            // (waiting only for the value let UNDO run before the step existed on a slow machine).
            for (int waited = 0; (std::fabs (q.apvts.getRawParameterValue (id::trim)->load() - trimmed) > 1e-3f || ! q.undo.canUndo()) && waited < 2000; waited += 10)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            editor.undoControls().undo();
            check (std::fabs (readParams (q.apvts).trimDb) < 1e-3f, "UNDO takes back AUTO TRIM (TRIM back to 0 dB)");
            editor.undoControls().redo();
            check (std::fabs (readParams (q.apvts).trimDb - trimmed) < 1e-3f, "REDO brings AUTO TRIM back");
        }
        check (editor.autoTrimButton.getRight() <= editor.getWidth() && editor.autoReset.getBottom() <= editor.getHeight() && ! editor.autoTrimButton.getBounds().intersects (editor.autoReset.getBounds()) && ! editor.autoTrimButton.getBounds().intersects (editor.resetButton.getBounds()), "AUTO TRIM and AUTO RESET fit and overlap nothing");

        play (5);
        head.playing = false;
        play (1);
        head.playing = true;
        play (1);
        check (q.engine.integrated.load() > -150.0f, "with AUTO RESET off, the transport starting leaves the meters alone");
        setValue (q.apvts, id::resetOnPlay, 1.0f);
        head.playing = false;
        play (1);
        head.playing = true;
        play (1);
        const float after = q.engine.integrated.load();
        play (200);
        check (after < -150.0f, fmt ("with AUTO RESET on, the transport starting clears the integrated loudness (%.1f LUFS right after)", after));
        q.setPlayHead (nullptr);
    }

    // UNDO / REDO, A / B and the header strip they sit in.
    {
        HermesProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<HermesEditor> (*holder);
        editor.setVisible (true);
        // The state records a change when its timer next writes it to the tree (in the step open then), so a change has settled when the tree holds it.
        // Pumps the message loop in 10 ms steps for at most 2 s; a check after it says what is wrong if the condition never holds.
        const auto pumpUntil = [] (auto&& done) {
            for (int waited = 0; ! done() && waited < 2000; waited += 10)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            return done();
        };
        const auto inTree = [&q] (const juce::String& pid, float plain) {
            for (int i = 0; i < q.apvts.state.getNumChildren(); ++i)
            {
                const auto child = q.apvts.state.getChild (i);
                if (child.getProperty ("id").toString() == pid)
                    return std::fabs ((float) child.getProperty ("value") - plain) < 1e-3f;
            }
            return false;
        };
        const auto raw = [&q] (const juce::String& pid) { return q.apvts.getRawParameterValue (pid)->load(); };

        const auto undoR = editor.undoControls().getBounds(), abR = editor.abControls().getBounds();
        check (editor.undoControls().isVisible() && editor.abControls().isVisible() && editor.undoControls().undoSwitch().isVisible() && editor.abControls().button (1).isVisible(),
               "UNDO / REDO and A / B are on screen");
        check (editor.getLocalBounds().contains (undoR) && editor.getLocalBounds().contains (abR), "UNDO / REDO and A / B are inside the editor");
        check (! undoR.intersects (abR) && abR.getX() > undoR.getRight(), "UNDO / REDO and A / B sit side by side without overlapping");
        check (undoR.getX() >= 12 + 250 && undoR.getBottom() <= editor.presetBox.getY() - 15, "UNDO / REDO are right of the nameplate and above the preset label");
        check (! undoR.intersects (editor.presetBox.getBounds()) && ! undoR.intersects (editor.guideButton.getBounds())
                   && ! abR.intersects (editor.presetBox.getBounds()) && ! abR.intersects (editor.guideButton.getBounds()),
               "UNDO / REDO and A / B overlap neither the preset box nor GUIDE");

        // Each change made with its own step is taken back by one UNDO, and REDO brings it again.
        q.undo.clearUndoHistory();
        ui::beginUndoStep (q.apvts, "Trim");
        setValue (q.apvts, id::trim, -6.0f);
        pumpUntil ([&] { return inTree (id::trim, -6.0f); });
        ui::beginUndoStep (q.apvts, "REF TRIM");
        setValue (q.apvts, id::referenceTrim, 3.0f);
        pumpUntil ([&] { return inTree (id::referenceTrim, 3.0f); });
        check (editor.undoControls().undoSwitch().isEnabled() && ! editor.undoControls().redoSwitch().isEnabled(), "after two changes UNDO is lit and REDO is not");
        editor.undoControls().undo();
        check (std::fabs (raw (id::referenceTrim)) < 1e-3f && std::fabs (raw (id::trim) + 6.0f) < 1e-3f, "UNDO takes back the last change only (REF TRIM back to 0 dB)");
        editor.undoControls().undo();
        check (std::fabs (raw (id::trim)) < 1e-3f, "a second UNDO takes back the trim too (0 dB)");
        pumpUntil ([&] { return editor.undoControls().redoSwitch().isEnabled(); });
        check (editor.undoControls().redoSwitch().isEnabled(), "REDO is lit after an UNDO");
        editor.undoControls().redo();
        check (std::fabs (raw (id::trim) + 6.0f) < 1e-3f, "REDO brings the trim back (-6 dB)");

        // Cmd+Z and Shift+Cmd+Z reach the same buttons from the keyboard: the editor hands them to UndoButtons::handleKey.
        check (editor.undoControls().handleKey (juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)) && std::fabs (raw (id::trim)) < 1e-3f,
               "Cmd+Z takes back the trim (0 dB)");
        check (editor.undoControls().handleKey (juce::KeyPress ('z', juce::ModifierKeys (juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier), 0))
                   && std::fabs (raw (id::trim) + 6.0f) < 1e-3f,
               "Shift+Cmd+Z brings it back (-6 dB)");

        // A preset is one step: one UNDO puts back what it moved, and the trim (kept by presets) stays.
        ui::beginUndoStep (q.apvts, "Trim");
        setValue (q.apvts, id::trim, 3.0f);
        pumpUntil ([&] { return inTree (id::trim, 3.0f); });
        int sideOnly = 0;
        for (int i = 0; i < q.getNumPrograms(); ++i)
            if (q.getProgramName (i) == "Side Only") sideOnly = i;
        q.setCurrentProgram (sideOnly);
        pumpUntil ([&] { return inTree (id::listen, 4.0f); });
        check ((int) raw (id::listen) == 4 && std::fabs (raw (id::trim) - 3.0f) < 1e-3f, "the preset moved LISTEN and kept the trim");
        editor.undoControls().undo();
        check ((int) raw (id::listen) == 0 && std::fabs (raw (id::trim) - 3.0f) < 1e-3f, "one UNDO takes back the whole preset, and the trim change made before it stays");

        // A / B: each slot keeps its LISTEN and LEVEL MATCH, the trim is kept across a switch, and a switch is one step.
        q.undo.clearUndoHistory();
        setValue (q.apvts, id::trim, -6.0f);
        pumpUntil ([&] { return inTree (id::trim, -6.0f); });
        editor.abControls().button (1).onClick(); // B starts as a copy of A
        check (q.ab.active() == 1 && editor.abControls().button (1).getToggleState() && ! editor.abControls().button (0).getToggleState(), "B is chosen and lit, A is not");
        setValue (q.apvts, id::listen, 1.0f);
        setValue (q.apvts, id::levelMatch, 0.0f);
        pumpUntil ([&] { return inTree (id::listen, 1.0f) && inTree (id::levelMatch, 0.0f); });
        editor.abControls().button (0).onClick();
        pumpUntil ([&] { return inTree (id::listen, 0.0f) && inTree (id::levelMatch, 1.0f); });
        check ((int) raw (id::listen) == 0 && raw (id::levelMatch) > 0.5f && std::fabs (raw (id::trim) + 6.0f) < 1e-3f, "switching to A brings back A's LISTEN and LEVEL MATCH, and the trim is kept");
        editor.abControls().button (1).onClick();
        pumpUntil ([&] { return inTree (id::listen, 1.0f) && inTree (id::levelMatch, 0.0f); }); // also lets the switch be recorded as its own step
        check ((int) raw (id::listen) == 1 && raw (id::levelMatch) < 0.5f, "switching back to B brings back B's LISTEN and LEVEL MATCH");
        editor.undoControls().undo();
        check ((int) raw (id::listen) == 0 && raw (id::levelMatch) > 0.5f, "UNDO takes back the A / B switch as one step (A again)");

        // A session saved with A / B keeps the active slot; one from before A / B opens on slot A.
        editor.abControls().button (0).onClick();
        juce::MemoryBlock saved;
        q.getStateInformation (saved);
        HermesProcessor reopened;
        reopened.setStateInformation (saved.getData(), (int) saved.getSize());
        check (reopened.ab.active() == 0 && ! reopened.ab.hasSettings (1), "the session keeps which slot is active (A here), not the slots themselves");
        editor.abControls().button (1).onClick();
        q.getStateInformation (saved);
        HermesProcessor onB;
        onB.setStateInformation (saved.getData(), (int) saved.getSize());
        check (onB.ab.active() == 1, "a session saved on B opens on B");

        // A session from before A / B has no abSlot: take the B session saved above, remove the property from its XML, and open it through the processor.
        if (auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize()))
        {
            check (xml->getIntAttribute ("abSlot", -1) == 1, "the B session carries abSlot 1 before it is taken out");
            xml->removeAttribute ("abSlot");
            juce::MemoryBlock legacy;
            juce::AudioProcessor::copyXmlToBinary (*xml, legacy);
            HermesProcessor before;
            before.setStateInformation (legacy.getData(), (int) legacy.getSize());
            check (before.ab.active() == 0, "a session from before A / B (no abSlot) opens on slot A");
        }
        else
            check (false, "the saved session is readable as XML");
    }

    // The audio path through the real processor: the trim, and the reference at the loudness of the sound.
    {
        HermesProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        q.loadReference (wav);
        setValue (q.apvts, id::trim, 6.0f);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        float peak = 0.0f;
        for (int block = 0; block < 600; ++block)
        {
            if (block == 300)
                setValue (q.apvts, id::reference, 1.0f);
            for (int i = 0; i < 512; ++i)
                for (int c = 0; c < 2; ++c)
                    buffer.setSample (c, i, 0.05f * std::sin (2.0f * 3.14159265f * 500.0f * (float) (block * 512 + i) / 48000.0f));
            q.processBlock (buffer, midi);
            if (block == 250)
                peak = buffer.getMagnitude (0, 512);
        }
        check (std::fabs (20.0f * std::log10 (peak / 0.05f) - 6.0f) < 0.05f, fmt ("TRIM +6 dB through the processor: %.2f dB", 20.0f * std::log10 (peak / 0.05f)));
        check (q.engine.integrated.load() > -40.0f && q.engine.integrated.load() < -20.0f && std::fabs (q.engine.referenceMatchDb.load()) > 1.0f,
               fmt ("the meters read the sound (%.1f LUFS integrated) and the reference is matched to it (%+.1f dB)", q.engine.integrated.load(), q.engine.referenceMatchDb.load()));
    }

    // AUTO TRIM's target and its peak ceiling: the note appears when the ceiling is what stopped it, and goes when TRIM is changed; the target sets the loudness aimed at.
    {
        HermesProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<HermesEditor> (*holder);
        editor.setVisible (true);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        long long n = 0;
        // A click of 0.5 every 100 ms: quiet on average, with peaks at -6 dBFS, so the ceiling is what stops AUTO TRIM at -14.
        for (int b = 0; b < 200; ++b)
        {
            for (int i = 0; i < 512; ++i, ++n)
                for (int c = 0; c < 2; ++c)
                    buffer.setSample (c, i, n % 4800 == 0 ? 0.5f : 0.0f);
            q.processBlock (buffer, midi);
        }
        const float measured = q.engine.integrated.load();
        const float peak = q.engine.truePeakDb.load();
        check (! editor.autoTarget.getBounds().isEmpty() && ! editor.autoPeak.getBounds().isEmpty() && editor.autoPeak.getRight() <= editor.getWidth()
                   && ! editor.autoPeak.getBounds().intersects (editor.autoTrimButton.getBounds()) && ! editor.autoTarget.getBounds().intersects (editor.autoTrimButton.getBounds())
                   && ! editor.autoPeak.getBounds().intersects (editor.reference.getBounds()) && ! editor.autoTarget.getBounds().intersects (editor.listen.getBounds()),
               "the AUTO TRIM target and the peak ceiling fit and overlap nothing");

        setValue (q.apvts, id::autoPeak, 1.0f);
        editor.autoTrimButton.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        check (std::fabs (readParams (q.apvts).trimDb - (-1.0f - peak)) < 0.06f && ui::hasNote (editor.notes(), "AUTO TRIM stopped at the -1 dBTP", ui::Severity::info),
               fmt ("with the peak ceiling, AUTO TRIM stops at -1 dBTP (TRIM %.2f, peak %.2f, loudness %.1f): a note says it stopped short", readParams (q.apvts).trimDb, peak, measured));

        setValue (q.apvts, id::trim, 0.0f);
        check (! ui::hasNote (editor.notes(), "AUTO TRIM stopped at the -1 dBTP", ui::Severity::info), "the note goes when TRIM is changed");

        setValue (q.apvts, id::autoPeak, 0.0f);
        editor.autoTrimButton.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        check (std::fabs (readParams (q.apvts).trimDb - (-14.0f - measured)) < 0.06f && ! ui::hasNote (editor.notes(), "AUTO TRIM stopped", ui::Severity::info),
               fmt ("without the peak ceiling AUTO TRIM aims at -14 LUFS (TRIM %.2f) and no note", readParams (q.apvts).trimDb));

        setValue (q.apvts, id::autoTarget, 3.0f);
        setValue (q.apvts, id::trim, 0.0f);
        editor.autoTrimButton.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        check (std::fabs (readParams (q.apvts).trimDb - (-23.0f - measured)) < 0.06f, fmt ("the -23 broadcast target: AUTO TRIM sets TRIM to %.2f", readParams (q.apvts).trimDb));
    }

    // The notes.
    {
        AdviceInput in;
        check (adviceFor (in).empty(), "a default instance has nothing to warn about");
        in.truePeakDb = 0.4;
        in.integratedLufs = -7.5;
        in.rangeLu = 2.0;
        in.params.polarity = true;
        check (ui::hasNote (adviceFor (in), "over -1 dBTP", ui::Severity::warning) && ui::hasNote (adviceFor (in), "Louder than -9 LUFS", ui::Severity::warning) && ui::hasNote (adviceFor (in), "under 3 LU", ui::Severity::info) &&
                   ui::hasNote (adviceFor (in), "POLARITY inverts", ui::Severity::info),
               "a true peak over -1 dBTP, a master over -9 LUFS, a flat range and an inverted polarity are flagged");
        in.integratedLufs = -30.0;
        in.params.reference = true;
        check (ui::hasNote (adviceFor (in), "no reference is loaded", ui::Severity::warning) && ui::hasNote (adviceFor (in), "Under -24 LUFS", ui::Severity::info), "REF with nothing loaded, and a quiet master, are flagged");
        bool tooLong = false;
        in.referenceLoaded = true;
        in.params.listen = Listen::side;
        for (const auto& n : adviceFor (in))
            if ((int) n.text.size() > ui::kMaxNoteChars)
            {
                tooLong = true;
                std::printf ("  too long (%d): %s\n", (int) n.text.size(), n.text.c_str());
            }
        in.integratedLufs = -7.5;
        in.params.levelMatch = true;
        for (const auto& n : adviceFor (in))
            if ((int) n.text.size() > ui::kMaxNoteChars)
            {
                tooLong = true;
                std::printf ("  too long (%d): %s\n", (int) n.text.size(), n.text.c_str());
            }
        check (! tooLong, "every note fits a line of the strip");
    }
    wav.deleteFile();

    // Presets: each applies, has a name and a one-line purpose, the chosen one is kept with the session, and the box is in the header.
    {
        HermesProcessor q;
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
        setValue (q.apvts, id::trim, 3.0f);
        q.setCurrentProgram (indexOf ("Mono Check"));
        check ((int) raw (id::listen) == 1 && std::fabs (raw (id::trim) - 3.0f) < 0.01f, "Mono Check listens to the mono sum, and TRIM is kept");
        q.setCurrentProgram (indexOf ("Reference A/B"));
        check ((int) raw (id::listen) == 0 && raw (id::reference) > 0.5f && raw (id::levelMatch) > 0.5f, "Reference A/B: the reference on and level matched, and LISTEN back on Stereo");
        q.setCurrentProgram (0);
        check ((int) raw (id::listen) == 0 && raw (id::reference) < 0.5f && raw (id::levelMatch) > 0.5f && std::fabs (raw (id::trim) - 3.0f) < 0.01f, "Normal: Stereo, the reference off, LEVEL MATCH back on (its default), TRIM kept");
        q.setCurrentProgram (indexOf ("Reference As Is"));
        check (raw (id::reference) > 0.5f && raw (id::levelMatch) < 0.5f, "Reference As Is: the reference at its own level (LEVEL MATCH off)");
        const int chosen = indexOf ("Side Only");
        q.setCurrentProgram (chosen);
        check ((int) raw (id::listen) == 4, "Side Only listens to the sides");
        juce::MemoryBlock saved;
        q.getStateInformation (saved);
        HermesProcessor other;
        other.setStateInformation (saved.getData(), (int) saved.getSize());
        check (other.getCurrentProgram() == chosen, "the chosen preset is saved with the session");
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<HermesEditor> (*holder);
        editor.setVisible (true);
        check (editor.presetBox.getNumItems() == q.getNumPrograms() + 1 && editor.presetBox.getSelectedId() == chosen + 1, "the editor's preset box lists the presets and shows the current one");
        check (editor.presetBox.getRight() < editor.getWidth() && ! editor.presetBox.getBounds().intersects (editor.guideButton.getBounds()), "the preset box fits the header beside the GUIDE button");
    }

    std::printf ("\nThe user's own presets\n");
    {
        const auto say = [] (bool ok, const juce::String& what) { check (ok, what.toStdString()); };
        ui::checks::userPresets<HermesProcessor, HermesEditor> (say, [] (HermesProcessor& p) -> ui::UserPresets& { return p.programs.user; },
            [] (HermesEditor& e) -> ui::PresetBox& { return e.presetBox; }, "listen", "trim");
    }

    return test::finish ("HermesUiCheck");
}
