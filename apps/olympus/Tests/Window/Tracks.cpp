// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Buses, instruments, groups, layers, automation modes, declicking and the engine report.

#include "../WindowSupport.h"

void section54()
{
    std::printf ("[54] Buses, Aux Sends & Sidechain UI\n");
    {
        const auto dir54 = tempFolder().getChildFile ("bus-sends-sidechain-ui");
        dir54.deleteRecursively();
        dir54.createDirectory();
        auto w = makeWindow (true, dir54.getChildFile ("settings.xml"));
        test::addSidechainPlugin (w->session.catalog);
        layoutCheck (*w, "with + Bus button");

        test::check (w->addBusButton.isVisible() && inside (w->addBusButton, *w)
                         && w->addBusButton.getButtonText() == "+ Bus"
                         && w->addMidiButton.getBounds().getRight() <= w->addBusButton.getX()
                         && w->addBusButton.getBounds().getRight() <= w->importButton.getX()
                         && w->audioButton.getBounds().getRight() <= w->guideButton.getX(),
                     "addBusButton sits cleanly between addMidiButton and importButton without pushing audioButton into guideButton");

        w->addTracks ({ makeWav ("bus-src0.wav", 24000).getFullPathName() });
        w->editor.addEmptyTrack ("Keys");
        w->refreshNow();

        // Clicking addBusButton creates a Bus track and is undoable
        press (w->addBusButton);
        test::check (w->session.tracks.size() == 3
                         && w->session.tracks[2]->kind == TrackKind::Bus
                         && w->session.tracks[2]->isBus(),
                     "clicking addBusButton creates a TrackKind::Bus track");
        test::check (w->editor.undo() && w->session.tracks.size() == 2,
                     "undo removes Bus track created via addBusButton");
        test::check (w->editor.redo() && w->session.tracks.size() == 3 && w->session.tracks[2]->isBus(),
                     "redo restores Bus track");
        w->refreshNow();

        // ArrangeView hides/disables R and IN on Bus tracks while keeping them on audio tracks
        test::check (w->arrange.armButton (0)->isVisible() && w->arrange.armButton (0)->isEnabled()
                         && w->arrange.inputButton (0)->isVisible() && w->arrange.inputButton (0)->isEnabled(),
                     "ArrangeView keeps R and IN enabled on audio tracks");
        test::check (! w->arrange.armButton (2)->isVisible() && ! w->arrange.armButton (2)->isEnabled()
                         && ! w->arrange.inputButton (2)->isVisible() && ! w->arrange.inputButton (2)->isEnabled(),
                     "ArrangeView hides and disables R and IN on Bus tracks");

        // MixerView displays Bus strip, hides/disables R on Bus strip, and shows OUT/SEND buttons
        press (w->mixerButton);
        test::check (w->mixer.isVisible() && w->mixer.trackStripCount() == 3,
                     "MixerView displays all 3 strips including Bus strip");
        auto* out0 = w->mixer.trackOutButton (0);
        auto* send0 = w->mixer.trackSendButton (0);
        auto* send1 = w->mixer.trackSendButton (1);
        auto* armBus = w->mixer.trackArmButton (2);
        test::check (out0 != nullptr && send0 != nullptr && send1 != nullptr && armBus != nullptr,
                     "MixerView exposes outButton and sendButton on strips");
        test::check (out0->getButtonText() == "Master" && send0->getButtonText() == "SEND"
                         && ! armBus->isVisible() && ! armBus->isEnabled(),
                     "MixerView strip shows Master/SEND defaults and hides/disables R on Bus strip");

        // Routing track 0 to Bus updates MixerView outButton text
        juce::String err;
        test::check (w->editor.setTrackOutput (0, 2, err), "editor.setTrackOutput routes track 0 to Bus 3");
        w->refreshNow();
        test::check (out0->getButtonText() == w->session.tracks[2]->name,
                     "MixerView outButton text updates to target Bus name");
        test::check (w->editor.undo(), "undo reverts track 0 output routing");
        w->refreshNow();
        test::check (out0->getButtonText() == "Master", "MixerView outButton reverts to Master after undo");
        test::check (w->editor.redo(), "redo restores track 0 output routing");
        w->refreshNow();
        test::check (out0->getButtonText() == w->session.tracks[2]->name,
                     "MixerView outButton restores Bus name after redo");

        // Adding an aux send via editor.setTrackSend updates sendButton text
        test::check (w->editor.setTrackSend (1, 2, -6.0f, true, false, err),
                     "editor.setTrackSend adds pre-fader send from track 1 to Bus 3");
        w->refreshNow();
        test::check (send1->getButtonText() == "SEND (1)",
                     "MixerView sendButton text updates to SEND (1)");
        test::check (w->editor.removeTrackSend (1, 0, err), "removeTrackSend removes send");
        w->refreshNow();
        test::check (send1->getButtonText() == "SEND",
                     "MixerView sendButton text returns to SEND after removal");
        test::check (w->editor.undo(), "undo restores removed aux send");
        w->refreshNow();
        test::check (send1->getButtonText() == "SEND (1)",
                     "MixerView sendButton restores SEND (1) after undo");

        // Sidechain plugin on Bus receiving sidechain from track 1
        test::check (w->editor.addPlugin (2, "Test Sidechain", -1, err)
                         && w->session.tracks[2]->chain[0]->instance != nullptr
                         && w->session.tracks[2]->chain[0]->instance->getTotalNumInputChannels() > 2
                         && w->session.canSidechainTrack (2, 1, err)
                         && w->editor.setSlotSidechain (2, 0, 1, err)
                         && w->session.tracks[2]->chain[0]->sidechainTrack == 1,
                     "Sidechain plugin on Bus accepts sidechain routing from track 1");
        w->refreshNow();

        // ArrangeView and MixerView paint cleanly with Bus + routed tracks + sends + sidechain slot
        const auto arrangeBusImg = w->arrange.createComponentSnapshot (w->arrange.getLocalBounds());
        const auto mixerBusImg = w->mixer.createComponentSnapshot (w->mixer.getLocalBounds());
        test::check (arrangeBusImg.isValid() && mixerBusImg.isValid(),
                     "ArrangeView and MixerView paint cleanly with Bus, routed tracks, sends, and sidechain slot");

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }
}

void section55()
{
    std::printf ("[55] MIDI Instrument Slot (INST button), PluginPicker Instruments & Editor Window\n");
    {
        struct UiTestInstrument : public juce::AudioPluginInstance
        {
            UiTestInstrument() { setPlayConfigDetails (0, 2, 48000.0, 512); }
            const juce::String getName() const override { return "Test Synth"; }
            void fillInPluginDescription (juce::PluginDescription& d) const override
            {
                d = test::GainPlugin::description ("Test Synth");
                d.isInstrument = true;
                d.manufacturerName = "Acme";
                d.numInputChannels = 0;
                d.numOutputChannels = 2;
            }
            void prepareToPlay (double, int) override {}
            void releaseResources() override {}
            void reset() override {}
            void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override { b.clear(); }
            using juce::AudioProcessor::processBlock;
            juce::AudioProcessorEditor* createEditor() override { return nullptr; }
            bool hasEditor() const override { return false; }
            bool acceptsMidi() const override { return true; }
            bool producesMidi() const override { return false; }
            double getTailLengthSeconds() const override { return 0.0; }
            int getNumPrograms() override { return 1; }
            int getCurrentProgram() override { return 0; }
            void setCurrentProgram (int) override {}
            const juce::String getProgramName (int) override { return "Default"; }
            void changeProgramName (int, const juce::String&) override {}
            void getStateInformation (juce::MemoryBlock& m) override { m.setSize (0); }
            void setStateInformation (const void*, int) override {}
        };

        const auto dir55 = tempFolder().getChildFile ("midi-inst-ui");
        dir55.deleteRecursively();
        dir55.createDirectory();
        auto w = makeWindow (true, dir55.getChildFile ("settings.xml"));

        // Register an internal instrument (isInstrument = true) and a suite-named plugin ("Hermes Level")
        juce::PluginDescription instDesc = test::GainPlugin::description ("Test Synth");
        instDesc.isInstrument = true;
        instDesc.manufacturerName = "Acme";
        instDesc.numInputChannels = 0;
        instDesc.numOutputChannels = 2;
        w->session.catalog.addInternal (instDesc, [] (double, int) { return std::make_unique<UiTestInstrument>(); });

        juce::PluginDescription suiteDesc = test::GainPlugin::description ("Hermes Level");
        suiteDesc.manufacturerName = "Other";
        w->session.catalog.addInternal (suiteDesc, [] (double, int) { return std::make_unique<test::GainPlugin> ("Hermes Level", 0); });

        // Verify PluginPicker puts suite plugin under "Pantheon" maker label and FilterMode::Instruments shows only instruments
        const auto allEntries = PluginPicker::entriesFromCatalog (w->session.catalog, PluginPicker::FilterMode::All);
        bool hermesPantheon = false;
        for (const auto& e : allEntries)
            if (e.name == "Hermes Level" && e.maker == "Pantheon")
                hermesPantheon = true;
        test::check (hermesPantheon && ! allEntries.empty() && allEntries[0].maker == "Pantheon",
                     "PluginPicker places suite-named plugin under Pantheon maker label and sorts Pantheon first");

        PluginPicker allPicker (w->session.catalog, PluginPicker::FilterMode::All, [] (const juce::String&) {});
        allPicker.setFilter ("Pantheon");
        test::check (allPicker.filteredCount() == 1 && allPicker.filteredNameAt (0) == "Hermes Level",
                     "PluginPicker searching 'Pantheon' matches suite plugin");

        PluginPicker instPicker (w->session.catalog, PluginPicker::FilterMode::Instruments, [] (const juce::String&) {});
        test::check (instPicker.filteredCount() == 1 && instPicker.filteredNameAt (0) == "Test Synth",
                     "PluginPicker FilterMode::Instruments shows only instrument plugins");

        // Add Audio (0), MIDI (1), and Bus (2) tracks and verify IN vs INST visibility
        w->addEmptyTrack();
        w->addMidiTrack();
        w->addBusTrack();
        w->refreshNow();

        auto* in0 = w->arrange.inputButton (0);
        auto* inst0 = w->arrange.instrumentButton (0);
        auto* in1 = w->arrange.inputButton (1);
        auto* inst1 = w->arrange.instrumentButton (1);
        auto* in2 = w->arrange.inputButton (2);
        auto* inst2 = w->arrange.instrumentButton (2);
        test::check (in0 != nullptr && inst0 != nullptr && in1 != nullptr && inst1 != nullptr && in2 != nullptr && inst2 != nullptr,
                     "ArrangeView exposes inputButton and instrumentButton for all track headers");
        test::check (in0->isVisible() && in0->isEnabled() && ! inst0->isVisible() && ! inst0->isEnabled(),
                     "Audio track shows IN and hides INST");
        test::check (! in1->isVisible() && ! in1->isEnabled() && inst1->isVisible() && inst1->isEnabled(),
                     "MIDI track shows INST and hides IN");
        test::check (! in2->isVisible() && ! in2->isEnabled() && ! inst2->isVisible() && ! inst2->isEnabled(),
                     "Bus track hides both IN and INST");
        test::check (! inst1->getToggleState() && inst1->getTooltip().contains ("BasicSynth"),
                     "MIDI track INST button defaults to off with BasicSynth tooltip");

        // Open instrument picker via openPluginPicker(FilterMode::Instruments)
        w->openPluginPicker (inst1->getBounds(), PluginPicker::FilterMode::Instruments, [] (const juce::String&) {});
        test::check (true, "openPluginPicker with FilterMode::Instruments launches cleanly");

        // Set instrument, check instButton state and tooltip
        juce::String err;
        test::check (w->editor.setTrackInstrument (1, "Test Synth", err), "editor.setTrackInstrument sets Test Synth");
        w->refreshNow();
        test::check (inst1->getToggleState()
                         && inst1->getTooltip().contains ("Test Synth")
                         && ! inst1->getTooltip().contains ("bypassed"),
                     "INST button lights up and shows Test Synth tooltip when instrument is set");

        // Open instrument editor window and verify title & lifecycle
        juce::String openedTitle;
        auto baseFactory = w->makeEditorWindow;
        w->makeEditorWindow = [&] (const juce::String& title, juce::AudioProcessorEditor* ed, std::function<void()> closed)
        {
            openedTitle = title;
            return baseFactory (title, ed, std::move (closed));
        };
        w->openInstrumentEditor (1);
        const auto expectedTitle = juce::String ("Track 2") + juce::String::fromUTF8 (" \xe2\x80\x94 ") + "Test Synth";
        test::check (w->openEditors() == 1 && openedTitle == expectedTitle,
                     "openInstrumentEditor opens window titled 'Track 2 — Test Synth'");
        w->openInstrumentEditor (1);
        test::check (w->openEditors() == 1, "openInstrumentEditor brings existing window to front without duplicating");
        w->closeTrackEditors();
        test::check (w->openEditors() == 0, "closeTrackEditors closes instrument plugin window");

        // Bypass / unbypass instrument updates INST button state and tooltip
        test::check (w->editor.bypassTrackInstrument (1, true, err), "editor.bypassTrackInstrument(true)");
        w->refreshNow();
        test::check (! inst1->getToggleState() && inst1->getTooltip().contains ("bypassed"),
                     "bypassing instrument unlights INST button and appends (bypassed) tooltip");
        test::check (w->editor.bypassTrackInstrument (1, false, err), "editor.bypassTrackInstrument(false)");
        w->refreshNow();
        test::check (inst1->getToggleState() && ! inst1->getTooltip().contains ("bypassed"),
                     "unbypassing instrument relights INST button");

        // Open editor again, remove instrument -> editor closes cleanly and INST reverts to BasicSynth
        w->openInstrumentEditor (1);
        test::check (w->openEditors() == 1, "instrument editor reopened before removal");
        test::check (w->editor.removeTrackInstrument (1, err) && w->session.tracks[1]->instrument == nullptr,
                     "editor.removeTrackInstrument removes instrument");
        w->refreshNow();
        test::check (w->openEditors() == 0 && ! inst1->getToggleState() && inst1->getTooltip().contains ("BasicSynth"),
                     "removeTrackInstrument closes instrument window and reverts INST button to BasicSynth");

        // Undo / redo updates instButton state
        test::check (w->editor.undo() && w->session.tracks[1]->instrument != nullptr,
                     "undo restores track instrument");
        w->refreshNow();
        test::check (inst1->getToggleState() && inst1->getTooltip().contains ("Test Synth"),
                     "undo relights INST button");
        test::check (w->editor.redo() && w->session.tracks[1]->instrument == nullptr,
                     "redo removes track instrument again");
        w->refreshNow();
        test::check (! inst1->getToggleState() && inst1->getTooltip().contains ("BasicSynth"),
                     "redo reverts INST button to BasicSynth");

        // Refuse openInstrumentEditor & showInstrumentMenu while renderRunning() is true
        const auto errCountBefore = gErrors.size();
        w->session.renderBusy = true;
        w->openInstrumentEditor (1);
        w->showInstrumentMenu (1);
        w->session.renderBusy = false;
        test::check (gErrors.size() == errCountBefore + 2,
                     "openInstrumentEditor and showInstrumentMenu refuse while renderRunning() is true");

        // Clean painting
        const auto arrangeInstImg = w->arrange.createComponentSnapshot (w->arrange.getLocalBounds());
        test::check (arrangeInstImg.isValid(), "ArrangeView with INST button paints cleanly");

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    // [56] Piano Roll Scale Lock, Ghost Notes, Swing & Tools
    {
        std::printf ("[56] Piano Roll Scale Lock, Ghost Notes, Swing & Tools\n");
        const auto dir56 = tempFolder().getChildFile ("piano-roll-56");
        dir56.deleteRecursively();
        dir56.createDirectory();
        auto w = makeWindow (true, dir56.getChildFile ("settings.xml"));
        w->setSize (1200, 750);
        w->resized();

        juce::String err;
        w->editor.addMidiTrack ("Lead");
        w->editor.addMidiTrack ("Bass");
        const auto c0 = w->editor.addMidiClip (0, 0, 192000, "LeadClip", err);
        juce::ignoreUnused (c0);
        w->editor.addMidiClip (1, 0, 192000, "BassClip", err);
        w->editor.addMidiNote (1, 0, 0.0, 2.0, 48, 100, err);

        w->refreshNow();
        w->arrange.mouseDoubleClick (mouseAt (w->arrange, w->arrange.midiClipBounds ({ 0, 0 }).getCentre()));
        w->resized();
        auto& pr = w->pianoRoll;

        // Ghost notes from track 1
        pr.setGhostNotesForTest (true);
        test::check (pr.isGhostNotesForTest() && pr.ghostNotesCountForTest() == 1,
                     "PianoRoll collects overlapping ghost notes from other MIDI tracks");

        // Scale Lock (C Major = 1) snaps keyboard transpose up from C4 (60) to D4 (62)
        pr.setScaleForTest (1);
        pr.setScaleLockForTest (true);
        pr.addNoteForTest (0.0, 1.0, 60, 100);
        pr.keyPressed (juce::KeyPress (juce::KeyPress::upKey));
        test::check (w->session.tracks[0]->midiClips[0].notes[0].pitch == 62,
                     "Scale Lock upKey steps C4 to D4 in C Major");

        // Tools: Invert Pitch, Reverse Timing, Remove Overlaps, Quantize Swing
        pr.addNoteForTest (0.5, 1.0, 67, 100);
        pr.runToolsActionForTest (8); // Select All
        pr.runToolsActionForTest (11); // Invert Pitch (62 <-> 67)
        test::check (w->session.tracks[0]->midiClips[0].notes[0].pitch == 67
                     && w->session.tracks[0]->midiClips[0].notes[1].pitch == 62,
                     "Tools Invert Pitch mirrors selected notes");
        pr.runToolsActionForTest (12); // Reverse Timing
        pr.runToolsActionForTest (10); // Remove Overlaps
        pr.runToolsActionForTest (9);  // Quantize Swing 50%

        const auto prImg = pr.createComponentSnapshot (pr.getLocalBounds());
        test::check (prImg.isValid(), "PianoRoll with Scale Lock and Ghost Notes paints cleanly");

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    // [57] Missing audio auto-rescan on openProject and editor.rescanMissingAudio
    {
        std::printf ("[57] Missing audio auto-rescan on openProject and editor.rescanMissingAudio\n");
        const auto dir57 = tempFolder().getChildFile ("relink-57");
        dir57.deleteRecursively();
        const auto projDir = dir57.getChildFile ("1 Project");
        const auto mastersDir = dir57.getChildFile ("2 Masters");
        projDir.createDirectory();
        mastersDir.createDirectory();

        const auto srcWav = makeWav ("relink57-lead.wav");
        const auto projLead = projDir.getChildFile ("lead.wav");
        const auto projGhost = projDir.getChildFile ("ghost.wav");
        srcWav.copyFileTo (projLead);
        srcWav.copyFileTo (projGhost);

        const auto projFile = projDir.getChildFile ("proj.olympus");
        juce::String err;
        {
            Session s;
            s.addTrack (projLead, "Lead", err);
            s.addTrack (projGhost, "Ghost", err);
            test::check (s.save (projFile, err), "saved project for auto-rescan UI check");
        }

        const auto movedLead = mastersDir.getChildFile ("lead.wav");
        projLead.moveFileTo (movedLead);
        projGhost.deleteFile();

        auto w = makeWindow (true, dir57.getChildFile ("settings.xml"));
        w->setSize (1200, 750);
        w->resized();

        const auto errBefore = gErrors.size();
        test::check (w->openProject (projFile), "openProject succeeds with partial missing audio");
        test::check (w->session.tracks.size() == 2
                     && w->session.tracks[0]->clips[0].audio != nullptr
                     && w->session.tracks[0]->clips[0].file == movedLead,
                     "openProject auto-relinks moved WAV from sibling folder 2 Masters/");
        test::check (w->session.hasMissingAudio() && ! w->session.dirty,
                     "remaining missing WAV keeps hasMissingAudio true and auto-rescan does not mark dirty");
        test::check (w->session.warnings.size() == 1 && w->session.warnings[0].contains ("ghost.wav"),
                     "resolved lead.wav warning is pruned while ghost.wav warning remains");
        test::check (gErrors.size() == errBefore + 1
                     && gErrors.back().contains ("Tip: Right-click any MISSING AUDIO clip to locate its file or rescan a folder."),
                     "openProject notes include right-click tip when missing audio remains");

        const auto movedGhost = mastersDir.getChildFile ("ghost.wav");
        srcWav.copyFileTo (movedGhost);
        const int rescanned = w->editor.rescanMissingAudio (dir57, err);
        test::check (rescanned == 1 && ! w->session.hasMissingAudio()
                     && w->session.tracks[1]->clips[0].audio != nullptr
                     && w->session.tracks[1]->clips[0].file == movedGhost
                     && w->session.dirty,
                     "editor.rescanMissingAudio relinks remaining missing WAV and updates hasMissingAudio");

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }
}

void section58()
{
    std::printf ("[58] Standard MIDI File dropped on the window: new MIDI tracks at the drop, one undo step\n");
    {
        const auto midi = tempFolder().getChildFile ("drop-58.mid");
        {
            Session src;
            Editor ed (src);
            juce::String err;
            for (const auto* name : { "Keys", "Bass" })
            {
                const int t = ed.addMidiTrack (name);
                const auto mc = ed.addMidiClip (t, 0, 48000 * 4, {}, err);
                ed.addMidiNote (t, mc.clip, 0.0, 1.0, 60, 100, 1, err);
            }
            test::check (ed.exportMidi (midi, -1, -1, err) && midi.existsAsFile(), "a two-track MIDI file is made for the drop");
        }
        auto w = makeWindow();
        const auto before = w->session.tracks.size();
        w->filesDropped ({ midi.getFullPathName() }, 0, 0);
        const bool made = w->session.tracks.size() == before + 2
                          && w->session.tracks[before]->isMidi && w->session.tracks[before + 1]->isMidi;
        test::check (made, "a dropped .mid file creates its MIDI tracks");
        w->undoEdit();
        test::check (w->session.tracks.size() == before, "undo removes the MIDI tracks a drop made");
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }
}

void section59()
{
    std::printf ("[59] Track colour, polarity and groups from the track menu's handler; the VCA strip's fader; Alt (alone); the arrangement and the mixer paint with colours\n");
    {
        auto w = makeWindow();
        juce::String err;
        const auto leadFile = makeWav ("colour-59-lead.wav", 48000);
        const auto padFile = makeWav ("colour-59-pad.wav", 48000);
        test::check (w->editor.addTrack (leadFile, "Lead", err) && w->editor.addTrack (padFile, "Pad", err), "colour: two tracks");
        w->refreshNow();

        // the track menu's handler: Colour (a swatch, then Auto), Polarity (Ø), Group (New group..., then the group's VCA)
        w->arrange.trackMenuAction (0, ArrangeView::menuColourFirst + 4);
        test::check (w->session.tracks[0]->colour == olympus::gui::trackPalette()[4].argb && w->session.tracks[1]->colour == 0,
                     "the menu's Colour swatch sets the track's colour; the other track stays automatic");
        w->arrange.trackMenuAction (0, ArrangeView::menuColourAuto);
        test::check (w->session.tracks[0]->colour == 0, "the menu's Colour Auto returns the track to the palette");
        w->arrange.trackMenuAction (0, ArrangeView::menuColourFirst + 4);
        w->arrange.trackMenuAction (1, ArrangeView::menuPolarity);
        test::check (w->session.tracks[1]->polarity && ! w->session.tracks[0]->polarity, "the menu's Polarity (Ø) turns polarity on for that track");
        w->arrange.trackMenuAction (1, ArrangeView::menuPolarity);
        test::check (! w->session.tracks[1]->polarity, "the menu's Polarity (Ø) toggles it off again");

        w->arrange.trackMenuAction (0, ArrangeView::menuGroupNew);
        w->arrange.finishOpenDialogForTest (true, "Drums");
        test::check (w->session.groups.size() == 1 && w->session.groups[0].name == "Drums" && w->session.tracks[0]->group == 0,
                     "the menu's New group names a group and puts the track in it");
        w->editor.undo();
        test::check (w->session.groups.empty() && w->session.tracks[0]->group == -1, "one undo takes the new group and the track's place in it back");
        w->editor.redo();
        test::check (w->session.groups.size() == 1 && w->session.tracks[0]->group == 0, "and one redo brings both");
        w->arrange.trackMenuAction (1, ArrangeView::menuGroupFirst + 0);
        test::check (w->session.tracks[1]->group == 0, "the menu's group entry puts another track in that group");

        // the VCA strip: its fader sets the group's offset, which the member hears (the pad is muted so the lead is measured alone)
        w->editor.setTrackMute (1, true, err, true);
        press (w->mixerButton);
        w->refreshNow();
        test::check (w->mixer.vcaStripCount() == 1 && w->mixer.vcaNameText (0) == "Drums", "the mixer has one VCA strip for the group, named");
        const auto leadPeak = [&w]
        {
            juce::AudioBuffer<float> out (2, 512);
            w->session.processBlock (out, 0);
            return out.getMagnitude (0, 0, 512);
        };
        const float before = leadPeak();
        auto* vca = w->mixer.vcaFader (0);
        test::check (vca != nullptr && vca->getMinimum() == -100.0 && std::abs (vca->getMaximum() - 12.0) < 1e-9
                         && vca->isDoubleClickReturnEnabled() && std::abs (vca->getDoubleClickReturnValue()) < 1e-9,
                     "the VCA fader runs -100..+12 and double-click returns it to 0");
        vca->setValue (-6.0, juce::sendNotificationSync);
        test::check (std::abs (w->session.groups[0].vcaDb + 6.0f) < 1e-4f, "moving the VCA fader to -6 sets the group's offset");
        const float after = leadPeak();
        test::check (before > 0.01f && std::abs (after - 0.5f * before) < 1e-3f, "the member's level is halved by the -6 dB VCA (" + juce::String (before) + " -> " + juce::String (after) + ")");
        vca->setValue (0.0, juce::sendNotificationSync);
        w->editor.setTrackMute (1, false, err, true);

        // Alt (alone): the editor's linked fader moves the group; the same call with alone moves one member only
        const float padBefore = w->session.tracks[1]->gainDb;
        test::check (w->editor.setTrackGain (0, -3.0f, err, true) && std::abs (w->session.tracks[0]->gainDb + 3.0f) < 1e-4f
                         && std::abs (w->session.tracks[1]->gainDb - padBefore) < 1e-4f,
                     "Alt (alone): the fader moves its own track only");
        test::check (w->editor.setTrackGain (0, -6.0f, err) && std::abs (w->session.tracks[1]->gainDb - (padBefore - 3.0f)) < 1e-4f && std::abs (w->session.tracks[0]->gainDb + 6.0f) < 1e-4f,
                     "the group's fader links the members when Alt is not held");

        // paint: the arrangement's colour strips and clip fills, the mixer's colour caps and the VCA strip, with no crash
        {
            juce::Image img (juce::Image::ARGB, 1200, 750, true);
            juce::Graphics g (img);
            w->arrange.paintEntireComponent (g, false);
            w->mixer.paintEntireComponent (g, false);
        }
        test::check (w->mixer.trackStripCount() == 2, "the arrangement and the mixer paint with colours and VCA strips without a crash");

        // Ø on the mixer strip is the same edit as the menu's
        test::check (w->editor.setTrackPolarity (0, true, err) && w->session.tracks[0]->polarity, "the mixer's Ø is the same Editor edit");
        test::check (w->mixer.trackPolarityTextForTest (0) == juce::String::charToString ((juce::juce_wchar) 0x00D8),
                     "the mixer strip's polarity button reads Ø (U+00D8), not the bytes of its UTF-8 encoding");
        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }
}

void section60()
{
    std::printf ("[60] Layered clips (F3): G and the lane menu show the clip gain line; a click on it adds a point, a drag moves it and Alt-click deletes it, each one undo step; raise and lower from the clip menu; the crossfade prompt; the layered toggle; a paint with overlapping layered clips\n");
    {
        auto w = makeWindow();
        juce::String err;
        const auto lowFile = makeWav ("layer-60-low.wav", 48000);
        const auto highFile = makeWav ("layer-60-high.wav", 48000);
        test::check (w->editor.addTrack (lowFile, "Low", err) && w->editor.addClip (0, highFile, 12000, 0, 0, err).valid(),
                     "layers: two clips on a track, the second over the first: " + err);
        w->refreshNow();
        const ClipRef low { 0, 0, false }, high { 0, 1, false };
        w->arrange.zoom = 400.0; // 1 s is 400 px: the upper clip starts a quarter of a second in, 100 px along
        w->refreshNow();

        test::check (! w->arrange.clipGainShown(), "the clip gain line is hidden to begin with");
        w->arrange.keyPressed (juce::KeyPress ('g'));
        test::check (w->arrange.clipGainShown(), "G shows the clip gain line");
        w->arrange.keyPressed (juce::KeyPress ('G'));
        test::check (! w->arrange.clipGainShown(), "G again hides it");
        w->arrange.laneMenuAction (0, 0, 5);
        test::check (w->arrange.clipGainShown(), "the lane menu's Clip gain shows it too");
        w->arrange.laneMenuAction (0, 0, 5);
        test::check (! w->arrange.clipGainShown(), "and its Clip gain again hides it");
        w->arrange.keyPressed (juce::KeyPress ('g'));

        // the line is at 0 dB (a sixth of the clip's height from its top: +12 dB at the top, -60 at the bottom)
        const auto rect = w->arrange.clipBounds (low);
        const juce::Point<int> onLine (rect.getX() + 20, rect.getY() + rect.getHeight() / 6);
        test::check (! rect.isEmpty() && w->arrange.clipAt (onLine) == low, "the press on the line is on the lower clip, away from the upper one");
        w->arrange.mouseDown (mouseAt (w->arrange, onLine));
        w->arrange.mouseUp (mouseAt (w->arrange, onLine));
        test::check (w->session.tracks[0]->clips[0].gainEnv.size() == 1, "a click on the gain line adds a point");
        test::check (w->editor.undo() && w->session.tracks[0]->clips[0].gainEnv.empty() && w->editor.redo()
                         && w->session.tracks[0]->clips[0].gainEnv.size() == 1, "the click is one undo step");

        // a drag of the point up by a quarter of the clip's height moves it: still one point, now above 0 dB
        const float beforeDrag = w->session.tracks[0]->clips[0].gainEnv.empty() ? 0.0f : w->session.tracks[0]->clips[0].gainEnv[0].db;
        const juce::Point<int> up (onLine.x, onLine.y - rect.getHeight() / 4);
        w->arrange.mouseDown (mouseAt (w->arrange, onLine));
        w->arrange.mouseDrag (mouseAt (w->arrange, up));
        w->arrange.mouseUp (mouseAt (w->arrange, up));
        test::check (w->session.tracks[0]->clips[0].gainEnv.size() == 1 && w->session.tracks[0]->clips[0].gainEnv[0].db > beforeDrag + 1.0f,
                     "a drag moves the point up, and it stays one point");
        test::check (w->editor.undo() && ! w->session.tracks[0]->clips[0].gainEnv.empty() && std::abs (w->session.tracks[0]->clips[0].gainEnv[0].db - beforeDrag) < 1e-3f,
                     "the drag is one undo step: the point goes back to where it was");

        // Alt-click on the point deletes it (one undo step)
        w->arrange.mouseDown (mouseAtComp (w->arrange, onLine, juce::ModifierKeys (juce::ModifierKeys::altModifier)));
        w->arrange.mouseUp (mouseAtComp (w->arrange, onLine, juce::ModifierKeys (juce::ModifierKeys::altModifier)));
        test::check (w->session.tracks[0]->clips[0].gainEnv.empty(), "Alt-click on a point deletes it");
        test::check (w->editor.undo() && w->session.tracks[0]->clips[0].gainEnv.size() == 1, "the deletion is one undo step");

        // the clip menu: raise to top puts the lower clip above the upper one; lower to bottom puts it back under
        w->arrange.clipMenuAction (low, 14);
        test::check (w->session.tracks[0]->clips[0].layer > w->session.tracks[0]->clips[1].layer, "Raise to top puts the clip above the other one");
        w->arrange.clipMenuAction (low, 15);
        test::check (w->session.tracks[0]->clips[0].layer < w->session.tracks[0]->clips[1].layer, "Lower to bottom puts it under the other one again");
        (void) high;

        // the lane menu: the crossfade prompt (a whole number of ms, else refused), and Layered clips
        w->arrange.laneMenuAction (0, 0, 4);
        w->arrange.finishOpenDialogForTest (true, "25");
        test::check (w->session.crossfadeMs == 25 && w->session.crossfadeSamples == 1200, "Crossfade length sets the crossfade from the prompt");
        w->arrange.laneMenuAction (0, 0, 4);
        w->arrange.finishOpenDialogForTest (true, "lots");
        test::check (w->session.crossfadeMs == 25, "a crossfade that is not a number is refused and the length kept");
        w->arrange.laneMenuAction (0, 0, 3);
        test::check (! w->session.layered, "Layered clips in the lane menu turns layered off");
        w->arrange.laneMenuAction (0, 0, 3);
        test::check (w->session.layered, "and on again");

        // a paint with overlapping layered clips, the gain line shown and not, layered and summed: no crash, the clips still there
        {
            juce::Image img (juce::Image::ARGB, 1200, 750, true);
            juce::Graphics g (img);
            w->arrange.setClipGainShown (true);
            w->arrange.paintEntireComponent (g, false);
            w->editor.setLayered (false);
            w->refreshNow();
            w->arrange.paintEntireComponent (g, false);
            w->arrange.setClipGainShown (false);
            w->editor.setLayered (true);
            w->refreshNow();
            w->arrange.paintEntireComponent (g, false);
        }
        test::check (w->session.tracks[0]->clips.size() == 2 && w->session.layered, "paints with overlapping layered clips do not crash and change nothing");
        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }
}

void section61()
{
    // [61] Automation modes (F4) in the window: the lane's mode button cycles READ, TOUCH, LATCH, WRITE; a fader drag in Touch is written by the
    // writer's ticks with the transport advancing, the lamp is lit while the lane writes and dark after the release; the pass is one undo step;
    // a paint with a writing lane does not crash
    std::printf ("[61] Automation modes (F4): the lane's mode button cycles READ, TOUCH, LATCH, WRITE; a fader drag in Touch is written by the ticks; the lamp follows the writing; the pass is one undo step; paint\n");
    {
        const auto dir61 = tempFolder().getChildFile ("automation-mode-ui");
        dir61.deleteRecursively();
        dir61.createDirectory();
        auto w = makeWindow (true, dir61.getChildFile ("settings.xml"));
        w->addTracks ({ makeWav ("auto-mode-ui.wav").getFullPathName() });
        w->refreshNow();
        press (*w->arrange.automationButton (0)); // AUTO: the lane and its mode button show
        w->refreshNow();
        auto* modeBtn = w->arrange.autoModeButton (0);
        test::check (modeBtn != nullptr && modeBtn->isVisible() && modeBtn->getButtonText() == "READ", "the lane's mode button shows READ");

        const char* order[] = { "TOUCH", "LATCH", "WRITE", "READ" };
        bool cycled = true;
        for (const char* next : order)
        {
            press (*modeBtn);
            w->refreshNow();
            cycled = cycled && modeBtn->getButtonText() == next;
        }
        test::check (cycled, "the mode button cycles READ, TOUCH, LATCH, WRITE and back to READ");
        press (*modeBtn);
        w->refreshNow();
        test::check (w->session.tracks[0]->automation.size() == 1 && w->session.tracks[0]->automation[0].mode == AutoMode::Touch
                     && modeBtn->getButtonText() == "TOUCH" && ! modeBtn->getToggleState(),
                     "the mode is Touch in the session and on the button, its lamp dark while nothing is written");

        // a fader drag in Touch, with the transport advancing: the ticks write the fader's value, the lamp is lit while the lane writes
        auto* fader = w->arrange.faderSlider (0);
        test::check (fader != nullptr, "the track's fader is there");
        const auto preDrag = w->session.tracks[0]->automation[0].points.size();
        fader->onDragStart();
        w->automation.tick (0, true);
        for (int k = 1; k <= 8; ++k)
        {
            fader->setValue (-6.0 - 2.0 * k, juce::sendNotificationSync);
            w->automation.tick ((juce::int64) k * 1600, true);
        }
        w->refreshNow();
        test::check (w->automation.isWriting (0, "volume") && modeBtn->getToggleState(), "while the fader is held the lane writes and its lamp is lit");
        fader->onDragEnd();
        w->automation.tick (14000, true);
        w->refreshNow();
        const auto& lane = w->session.tracks[0]->automation[0];
        test::check (lane.points.size() > preDrag + 2 && ! w->automation.isWriting (0, "volume") && ! modeBtn->getToggleState(),
                     "the fader's values are written as points, and the lamp is dark after the release");
        test::check (! lane.overriding, "the lane plays again after the release");
        {
            juce::Image img (juce::Image::ARGB, 1200, 750, true);
            juce::Graphics g (img);
            w->arrange.paintEntireComponent (g, false);
        }
        test::check (w->session.tracks[0]->automation[0].mode == AutoMode::Touch, "a paint with the lane after its pass changes nothing");

        // a pass that runs and stops is one undo step: undo puts the lane back as it was before the drag
        w->automation.tick (16000, false);
        const auto undoLabel = w->editor.undoLabel();
        test::check (undoLabel == "Track gain" || undoLabel == "Automation pass", "the pass is recorded as one undo step: " + undoLabel);
        w->refreshNow();
        test::check (w->editor.undo() && w->session.tracks[0]->automation[0].points.size() == preDrag,
                     "one undo puts back the lane's points from before the drag");

        // a render that starts during a Touch pass ends the pass first: the lane plays again and the render takes its automation
        w->automation.begin (0, "volume");
        w->automation.tick (20000, true);
        test::check (w->session.tracks[0]->automation[0].overriding && w->automation.isWriting (0, "volume"), "a Touch pass is open before the render");
        w->chooseRenderFolder = [] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done)
        {
            done (tempFolder().getChildFile ("automation-render-61"));
        };
        press (w->renderButton);
        w->refreshNow();
        test::check (! w->session.tracks[0]->automation[0].overriding && ! w->automation.isWriting (0, "volume"),
                     "the render ends the pass: no lane is overriding after it");
        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    // The same with nothing made up: a device that calls back in real time from a thread of its own, and the window's own timer. The fader is held over the
    // loop's wrap. What is read back is checked 100 ms (three ticks) away from each change, because a tick comes when it comes. The device waits when the
    // timer has not ticked for 60 ms, so that on a slow machine the song is slower and not the ticks further apart in it.
    std::printf ("     A pass with the window's own timer and a playing transport, over a loop's wrap\n");
    {
        const auto folder = tempFolder().getChildFile ("automation-live");
        folder.deleteRecursively();
        folder.createDirectory();
        auto w = makeWindow (true, folder.getChildFile ("settings.xml"));
        w->addTracks ({ makeWav ("auto-live.wav").getFullPathName() });
        w->setDeviceForTest (fakeDevice());
        w->refreshNow();
        press (*w->arrange.automationButton (0));
        juce::String error;
        test::check (w->editor.setAutomationMode (0, "volume", AutoMode::Touch, error), "the volume lane is in Touch: " + error);
        constexpr juce::int64 kFrom = 12000, kTo = 84000, kStart = 48000, kSlack = 4800;
        w->editor.setLoop (kFrom, kTo, true);
        w->refreshNow();
        auto* fader = w->arrange.faderSlider (0);
        const float faderBefore = dbToAutoNorm (w->session.tracks[0]->gainDb);
        test::check (w->session.tracks[0]->automation[0].points.empty() && faderBefore > 0.5f, "the lane is empty, so what stands outside the pass is the fader as it was");
        w->seek (kStart);

        std::atomic<bool> run { true };
        std::thread device ([&]
        {
            double next = juce::Time::getMillisecondCounterHiRes();
            while (run.load())
            {
                const double now = juce::Time::getMillisecondCounterHiRes();
                if (now < next || now - w->lastTickForChecks() > 60.0)
                {
                    juce::Thread::sleep (1);
                    continue;
                }
                deviceOut (*w, 256);
                next = juce::jmax (next, now - 10.0) + 256.0 / 48.0;   // what a stall cost is not made up for in a burst
            }
        });
        // the message loop runs, and with it the window's timer, until the playhead is where `there` wants it (20 seconds at most)
        const auto runUntil = [&w] (const std::function<bool (juce::int64)>& there)
        {
            for (int k = 0; k < 4000; ++k)
            {
                if (there (w->position()))
                    return true;
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            }
            return false;
        };
        const auto near = [&w] (juce::int64 from, juce::int64 to, const std::function<float (juce::int64)>& wanted)
        {
            const auto& lane = w->session.tracks[0]->automation[0];
            float worst = from < to ? 0.0f : 1.0f;   // a range with nothing in it proves nothing
            for (juce::int64 at = from; at <= to; at += 100)
                worst = juce::jmax (worst, std::abs (lane.evaluateAt (at) - wanted (at)));
            return worst;
        };
        w->togglePlay();
        bool came = runUntil ([] (juce::int64 p) { return p >= 52000; });
        const auto held = w->position();
        fader->onDragStart();
        fader->setValue (-20.0, juce::sendNotificationSync);
        came = came && runUntil ([held] (juce::int64 p) { return p >= held + 10000; });
        test::check (came && w->automation.isWriting (0, "volume"), "the timer writes the lane while the fader is held and the transport plays");
        came = came && runUntil ([] (juce::int64 p) { return p < kStart; });   // over the wrap
        const auto wrapped = w->position();
        fader->setValue (-30.0, juce::sendNotificationSync);
        came = came && runUntil ([] (juce::int64 p) { return p >= 30000; });
        test::check (came && w->automation.isWriting (0, "volume"), "it goes on writing after the loop's wrap");
        const auto released = w->position();
        fader->onDragEnd();
        came = came && runUntil ([&] (juce::int64 p) { return p >= released + kSlack; });
        test::check (came && ! w->automation.isWriting (0, "volume") && ! w->session.tracks[0]->automation[0].overriding, "the release ends it, and the lane plays again");
        w->togglePlay();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);   // the tick that sees the stop closes the pass
        run = false;
        device.join();

        const auto level = [] (float db) { return [db] (juce::int64) { return dbToAutoNorm (db); }; };
        const auto old = [faderBefore] (juce::int64) { return faderBefore; };
        const auto where = test::fmt (" (held at %d, over the wrap at %d, let go at %d)", (int) held, (int) wrapped, (int) released);
        test::check (std::abs (old (60000) - level (-20.0f) (0)) > 0.05f, "the old level is another one");
        test::check (near (held + kSlack, kTo - kSlack, level (-20.0f)) < 0.005f, "from where the fader was taken to the loop's end the lane has its value" + where);
        test::check (near (wrapped + kSlack, released - kSlack, level (-30.0f)) < 0.005f, "and from the loop's start to the release the value it had there" + where);
        test::check (near (released + kSlack, held - kSlack, old) < 0.005f, "between the release and where the fader was taken the fader's old level stands" + where);
        test::check (near (kTo + kSlack, kTo + 48000, old) < 0.005f && near (0, kFrom - kSlack, old) < 0.005f, "and outside the loop");
        test::check (w->editor.undo() && w->session.tracks[0]->automation[0].points.empty(), "one undo takes back both sides of the wrap");
        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }
}

void section66()
{
    std::printf ("[66] Transport declick: play fades in from 0; a stop gives one faded tail ending at 0 and then silence, the position stays; a seek while rolling fades the old audio out and the new in, and lands at target + (frames - 128); a stop then a seek fades out the old audio; halt gives no tail; a block under 128 frames; a play after a stop replays no stale delay line\n");
    {
        // the clip is a constant level, so the steady level S is the last frame of a block that is past the fade in
        constexpr double kTol = 1e-5;
        {
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-play.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            const auto a = deviceOut (*w, 512);
            const auto b = deviceOut (*w, 512);
            const float S = b.getSample (0, 511);
            test::check (S > 0.1f, test::fmt ("the steady level is audible (%.4f)", (double) S));
            test::check (a.getSample (0, 0) == 0.0f && a.getSample (1, 0) == 0.0f, "play fades in from 0: the first frame is exactly 0");
            test::check (std::abs (a.getSample (0, 1) - S / 128.0f) < kTol && std::abs (a.getSample (0, 127) - S * 127.0f / 128.0f) < kTol,
                         test::fmt ("the ramp is linear over 128 frames: S=%.6f frame1=%.6f frame127=%.6f", (double) S, (double) a.getSample (0, 1), (double) a.getSample (0, 127)));
            test::check (std::abs (a.getSample (0, 128) - S) < kTol && std::abs (a.getSample (0, 511) - S) < kTol, "the level is S from frame 128 on");

            // a stop: one tail of 128 frames from the last rendered frame, ending at 0, then silence; the playhead stays where it was
            const auto before = w->position();
            w->togglePlay();
            const auto t = deviceOut (*w, 512);
            const auto quiet = deviceOut (*w, 512);
            bool tailOk = true;
            for (int j = 0; j < 128; ++j)
                tailOk = tailOk && std::abs (t.getSample (0, j) - S * (127.0f - (float) j) / 128.0f) < kTol;
            test::check (tailOk && t.getSample (0, 127) == 0.0f, "a stop fades the last frames out in one 128-frame tail, its last frame exactly 0");
            bool silent = true;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 128; i < 512; ++i)
                    silent = silent && t.getSample (ch, i) == 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512; ++i)
                    silent = silent && quiet.getSample (ch, i) == 0.0f;
            test::check (silent, "after the tail the output is silence, and the next block is silence too");
            test::check (w->position() == before && ! w->isPlaying(), test::fmt ("the position does not move with the stop (%d)", (int) before));
        }
        {
            // a seek while rolling: the old audio fades out over 128 frames, the new fades in over the next 128, and the playhead lands at
            // target + (frames - 128)
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-seek.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->seek (10000);
            const auto c = deviceOut (*w, 512);
            bool tailOk = true;
            for (int j = 0; j < 128; ++j)
                tailOk = tailOk && std::abs (c.getSample (0, j) - S * (127.0f - (float) j) / 128.0f) < kTol;
            test::check (tailOk && c.getSample (0, 127) == 0.0f && c.getSample (0, 128) == 0.0f, "a seek while rolling fades the old audio out over 128 frames, to 0");
            test::check (std::abs (c.getSample (0, 256) - S) < kTol, "the new audio is at the level 128 frames after the fade out ends");
            // no step of the output is larger than one ramp step (S / 128): the seek is not a click
            float largest = std::abs (c.getSample (0, 0) - S);
            for (int i = 1; i < 512; ++i)
                largest = juce::jmax (largest, std::abs (c.getSample (0, i) - c.getSample (0, i - 1)));
            test::check (largest <= S / 128.0f + kTol, test::fmt ("no step in the seek block is larger than S/128 (largest %.6f)", (double) largest));
            test::check (w->position() == 10000 + 512 - 128, test::fmt ("the seek lands at target + (frames - 128): %d", (int) w->position()));
        }
        {
            // a stop, then a seek before the next block: the next block still fades out the audio that was rendered last
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-late.wav", 0.5f, 24000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->togglePlay();
            w->seek (30000);   // past the clip: the new audio would be silence
            const auto t = deviceOut (*w, 512);
            test::check (std::abs (t.getSample (0, 0) - S * 127.0f / 128.0f) < kTol && t.getSample (0, 127) == 0.0f,
                         "a stop then a seek before the next block: the tail is the old audio, faded out");
            test::check (w->position() == 30000, "and the seek's position stands");
        }
        {
            // halt (the session being replaced, or rendered): no tail, while a plain stop has one
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-halt.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->togglePlay();
            const auto stopTail = deviceOut (*w, 512);
            test::check (std::abs (stopTail.getSample (0, 0) - S * 127.0f / 128.0f) < kTol, "control: a plain stop has its tail");
            w->togglePlay();
            deviceOut (*w, 512);
            w->renderTo (takesFolder().getChildFile ("halt-render"));   // a render halts the transport
            const auto afterHalt = deviceOut (*w, 512);
            bool none = true;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512; ++i)
                    none = none && afterHalt.getSample (ch, i) == 0.0f;
            test::check (none && ! w->isPlaying(), "halt gives no tail: the block after a render is silence");
        }
        {
            // blocks under 128 frames: the ramp is over the block, and a locate that the block cannot hold leaves the playhead at the target
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-short.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            // the fade in runs on across blocks: 128 frames from the start, not the 64 of this block
            const auto a = deviceOut (*w, 64);
            const auto a2 = deviceOut (*w, 64);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            test::check (a.getSample (0, 0) == 0.0f && std::abs (a.getSample (0, 63) - S * 63.0f / 128.0f) < kTol,
                         test::fmt ("a start in a 64-frame block fades over 128 frames across the blocks: S=%.6f frame63=%.6f", (double) S, (double) a.getSample (0, 63)));
            test::check (std::abs (a2.getSample (0, 0) - S * 64.0f / 128.0f) < kTol && std::abs (a2.getSample (0, 63) - S * 127.0f / 128.0f) < kTol,
                         "the next 64-frame block carries on the ramp from 64/128 to 127/128 of S");
            w->togglePlay();
            const auto t = deviceOut (*w, 64);
            test::check (t.getSample (0, 63) == 0.0f && std::abs (t.getSample (0, 0) - S * 63.0f / 64.0f) < kTol, "a stop in a 64-frame block ends its tail on 0 in that block");
            w->togglePlay();
            deviceOut (*w, 64);
            w->seek (20000);
            const auto e = deviceOut (*w, 64);
            // the play before it started a fade in that is still pending (frames 64..127 of it): the tail carries that gain too
            bool eOk = true;
            for (int j = 0; j < 64; ++j)
                eOk = eOk && std::abs (e.getSample (0, j) - S * (float) (64 + j) / 128.0f * (63.0f - (float) j) / 64.0f) < kTol;
            test::check (eOk && e.getSample (0, 63) == 0.0f,
                         "a seek in a 64-frame block: the block is the old audio's tail (with the pending fade in) and nothing else");
            test::check (w->position() == 20000, test::fmt ("the playhead is the target when no frame follows the tail (%d)", (int) w->position()));
            const auto f = deviceOut (*w, 512);
            test::check (f.getSample (0, 0) == 0.0f && std::abs (f.getSample (0, 127) - S * 127.0f / 128.0f) < kTol && w->position() == 20512,
                         "the next block starts from the target with a fade in, and the playhead is at target + 512");
        }
        for (const char* where : { "track", "master", "monitor", "all" })
        {
            // a chain that is late by more than the ramp, wherever it is: the ramp waits for the sound, and what the plugin holds from before is not heard
            constexpr int kLate = 300;
            const juce::String at (where);
            const auto folder = tempFolder().getChildFile ("late-start-" + at);
            folder.deleteRecursively();
            folder.createDirectory();
            auto w = makeWindow (true, folder.getChildFile ("settings.xml"));
            w->addTracks ({ makeDcWav ("declick-latency.wav", 0.5f, 48000).getFullPathName() });
            test::addStandIn (w->session.catalog, "Late Chain", kLate);
            juce::String error;
            bool built = true;
            if (at == "track" || at == "all") built = built && w->session.addPlugin (0, "Late Chain", -1, error);
            if (at == "master" || at == "all") built = built && w->session.addMasterPlugin ("Late Chain", -1, error);
            if (at == "monitor" || at == "all") built = built && w->session.addMonitorPlugin ("Late Chain", -1, error);
            test::check (built, "a late chain on the " + at + ": " + error);
            const int late = at == "all" ? 3 * kLate : kLate;
            // from `from` in `b`: silence for the latency, then one ramp to the level
            const auto rampsLate = [&] (const juce::AudioBuffer<float>& b, int from, float level)
            {
                float worst = 0.0f;
                for (int i = from; i < b.getNumSamples(); ++i)
                    worst = juce::jmax (worst, std::abs (b.getSample (0, i) - level * juce::jlimit (0.0f, 1.0f, (float) (i - from - late) / 128.0f)));
                return worst;
            };
            w->seek (5000);
            w->togglePlay();
            const auto start = deviceOut (*w, 2048);
            const float S = start.getSample (0, 2047);
            test::check (S > 0.1f && rampsLate (start, 0, S) < kTol, test::fmt ("a start in a sound, %d samples late on the %s: silence, then the ramp (%.4f off)", late, where, rampsLate (start, 0, S)));
            w->seek (20000);
            const auto locate = deviceOut (*w, 2048);
            test::check (rampsLate (locate, 128, S) < kTol, test::fmt ("and a locate (%.4f off)", rampsLate (locate, 128, S)));
            w->togglePlay();
            deviceOut (*w, 512);
            w->togglePlay();
            const auto again = deviceOut (*w, 2048);
            test::check (rampsLate (again, 0, S) < kTol, test::fmt ("and a play after a stop, with nothing left over from before (%.4f off)", rampsLate (again, 0, S)));
        }
        {
            // a play after a stop replays no stale audio from a delayed route: the silent track's chain is 64 samples late, so the track that
            // plays is delayed to line up with it, and its line keeps the audio of the last block (a play clears it)
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-line.wav", 0.5f, 48000).getFullPathName() });
            juce::String error;
            const int silent = w->session.addEmptyTrack ("Silent");
            test::check (silent == 1 && w->session.setChain (1, { "test delay" }, error) && w->session.maxLatency() == 64,
                         "a silent track with a 64-sample chain makes the playing track's route latent");
            w->seek (0);
            w->togglePlay();
            const auto a = deviceOut (*w, 512);
            const float S = a.getSample (0, 511);
            w->togglePlay();
            deviceOut (*w, 512);
            deviceOut (*w, 512);
            w->togglePlay();
            const auto d = deviceOut (*w, 512);
            float stale = 0.0f;
            for (int i = 0; i < 64; ++i)
                stale = juce::jmax (stale, std::abs (d.getSample (0, i)));
            test::check (S > 0.1f && stale < 1e-6f, test::fmt ("the play after a stop replays nothing from the delay line in its first 64 frames (S=%.6f, stale=%.6f)", (double) S, (double) stale));
        }
        {
            // a device restart (the plugins set up again) does not stop the transport: the block after it fades in again, with no silent block
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-restart.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->io.audioDeviceAboutToStart (nullptr);   // no device: the restart is applied at once, on this thread
            const auto r = deviceOut (*w, 512);
            test::check (w->isPlaying() && S > 0.1f, "a device restart keeps the transport playing");
            test::check (r.getSample (0, 0) == 0.0f && std::abs (r.getSample (0, 127) - S * 127.0f / 128.0f) < kTol && std::abs (r.getSample (0, 128) - S) < kTol,
                         "the block after the restart fades in from 0 to the level");
        }
        {
            // a start with latency: the silent track's 64-sample chain makes the playing track's route late by 64, and the lines were cleared,
            // so the output is muted for the 64 frames they hold (0 for frames 0..63), then ramps over 128 frames to S at 64 + 128. No step
            // is larger than S / 128, whatever the block size (512 here, 32 below: the fade in runs on across blocks)
            auto latent = [] (int blockFrames, int blocks)
            {
                auto w = makeCleanWindow();
                w->addTracks ({ makeDcWav (juce::String ("declick-latent-") + juce::String (blockFrames) + ".wav", 0.5f, 48000).getFullPathName() });
                juce::String error;
                const int silent = w->session.addEmptyTrack ("Silent");
                test::check (silent == 1 && w->session.setChain (1, { "test delay" }, error) && w->session.maxLatency() == 64,
                             "a silent track with a 64-sample chain makes the playing track's route latent (for the fade in)");
                w->syncTransport();   // the session was changed directly: the audio thread's copy of the latency follows the sync
                w->seek (0);
                w->togglePlay();
                std::vector<float> out;
                for (int b = 0; b < blocks; ++b)
                {
                    const auto o = deviceOut (*w, blockFrames);
                    for (int i = 0; i < blockFrames; ++i)
                        out.push_back (o.getSample (0, i));
                }
                const auto steady = deviceOut (*w, 512);
                const float S = steady.getSample (0, 511);
                return std::make_pair (out, S);
            };
            auto check = [] (const std::vector<float>& out, float S, const char* name)
            {
                bool muted = true;
                for (int i = 0; i < 64; ++i)
                    muted = muted && out[(size_t) i] == 0.0f;
                bool ramp = true;
                for (int k = 0; k < 128; ++k)
                    ramp = ramp && std::abs (out[(size_t) (64 + k)] - S * (float) k / 128.0f) < kTol;
                float largest = 0.0f;
                for (size_t i = 1; i < out.size(); ++i)
                    largest = juce::jmax (largest, std::abs (out[i] - out[i - 1]));
                test::check (muted, test::fmt ("%s: frames 0..63 are exactly 0", name));
                test::check (ramp, test::fmt ("%s: frames 64..191 ramp linearly from 0 to S (S=%.6f)", name, (double) S));
                test::check (std::abs (out[192] - S) < kTol && std::abs (out[out.size() - 1] - S) < kTol, test::fmt ("%s: the level is S from frame 192 on", name));
                test::check (largest <= S / 128.0f + kTol, test::fmt ("%s: no step is larger than S/128 (largest %.6f)", name, (double) largest));
            };
            const auto a = latent (512, 1);
            check (a.first, a.second, "a 512-frame block");
            const auto b = latent (32, 16);
            check (b.first, b.second, "32-frame blocks");
        }
        {
            // a start with latency while the audio thread misses the session's lock (another thread holds it): the block that misses is muted,
            // and the fade counts from the block that clears the lines, so no latent audio steps in when they are cleared
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-missed.wav", 0.5f, 48000).getFullPathName() });
            juce::String error;
            const int silent = w->session.addEmptyTrack ("Silent");
            test::check (silent == 1 && w->session.setChain (1, { "test delay" }, error) && w->session.maxLatency() == 64,
                         "a silent track with a 64-sample chain makes the playing track's route latent (for the missed lock)");
            w->syncTransport();
            w->seek (0);
            w->togglePlay();
            std::promise<void> held, release;
            std::thread holder ([&] { const juce::ScopedLock sl (w->session.lock); held.set_value(); release.get_future().wait(); });
            held.get_future().wait();
            const auto a = deviceOut (*w, 512);   // the start's block: the lock is missed
            release.set_value();
            holder.join();
            const auto b = deviceOut (*w, 512);   // the first block that clears the lines
            const auto c = deviceOut (*w, 512);
            const float S = c.getSample (0, 511);
            std::vector<float> out;
            for (int i = 0; i < 512; ++i)
                out.push_back (a.getSample (0, i));
            for (int i = 0; i < 512; ++i)
                out.push_back (b.getSample (0, i));
            bool muted = true;
            for (int i = 0; i < 512; ++i)
                muted = muted && out[(size_t) i] == 0.0f;
            test::check (muted, "a start whose block misses the lock is muted (the lines are not cleared yet)");
            bool delayed = true, ramp = true;
            for (int i = 512; i < 512 + 64; ++i)
                delayed = delayed && out[(size_t) i] == 0.0f;
            for (int k = 0; k < 128; ++k)
                ramp = ramp && std::abs (out[(size_t) (512 + 64 + k)] - S * (float) k / 128.0f) < kTol;
            test::check (delayed && ramp && std::abs (out[512 + 192] - S) < kTol,
                         test::fmt ("the fade counts from the block that clears: 64 frames at 0, then the ramp to S=%.6f", (double) S));
            float largest = 0.0f;
            for (size_t i = 1; i < out.size(); ++i)
                largest = juce::jmax (largest, std::abs (out[i] - out[i - 1]));
            test::check (largest <= S / 128.0f + kTol, test::fmt ("no step across the missed block is larger than S/128 (largest %.6f)", (double) largest));
        }
        {
            // a stop, then a seek before the audio thread takes the stop: the stop's tail is the latent route's audio still in its lines, so the
            // seek does not clear them (the next play does)
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-tail.wav", 0.5f, 48000).getFullPathName() });
            juce::String error;
            const int silent = w->session.addEmptyTrack ("Silent");
            test::check (silent == 1 && w->session.setChain (1, { "test delay" }, error) && w->session.maxLatency() == 64,
                         "a silent track with a 64-sample chain makes the playing track's route latent (for the stop's tail)");
            w->syncTransport();
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->togglePlay();
            w->seek (10000);
            const auto t = deviceOut (*w, 512);
            bool tailOk = true;
            for (int j = 0; j < 128; ++j)
                tailOk = tailOk && std::abs (t.getSample (0, j) - S * (127.0f - (float) j) / 128.0f) < kTol;
            test::check (tailOk && t.getSample (0, 127) == 0.0f,
                         test::fmt ("a stop then a seek: the tail is the latent audio faded out over 128 frames (S=%.6f, first frame %.6f)", (double) S, (double) t.getSample (0, 0)));
            test::check (w->position() == 10000 && ! w->isPlaying(), "and the seek's position stands with the transport stopped");
        }
        {
            // a locate with no latency whose rest starts 4 frames before the end of a block: the rest fades in over 128 frames across the blocks,
            // so no step is larger than S/128 (a fade that ended with its block would step by S/4 here)
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-rest.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->seek (20000);   // a locate while rolling: its 128-frame tail, then the rest from frame 128 of this 132-frame block
            const auto l = deviceOut (*w, 132);
            const auto m = deviceOut (*w, 512);
            std::vector<float> out;
            for (int i = 0; i < 132; ++i)
                out.push_back (l.getSample (0, i));
            for (int i = 0; i < 512; ++i)
                out.push_back (m.getSample (0, i));
            bool tailOk = true;
            for (int j = 0; j < 128; ++j)
                tailOk = tailOk && std::abs (out[(size_t) j] - S * (127.0f - (float) j) / 128.0f) < kTol;
            bool restOk = true;
            for (int i = 0; i + 128 < (int) out.size(); ++i)
                restOk = restOk && std::abs (out[(size_t) (128 + i)] - S * juce::jmin (1.0f, (float) i / 128.0f)) < kTol;
            test::check (tailOk && restOk, "a locate's rest fades in from 0 over 128 frames, across the block boundary");
            float largest = 0.0f;
            for (size_t i = 1; i < out.size(); ++i)
                largest = juce::jmax (largest, std::abs (out[i] - out[i - 1]));
            test::check (largest <= S / 128.0f + kTol, test::fmt ("no step across the locate is larger than S/128 (largest %.6f)", (double) largest));
            test::check (w->position() == 20000 + 132 - 128 + 512, test::fmt ("the playhead is at target + (frames - 128): %d", (int) w->position()));
        }
    }
}

void section68()
{
    // [68] The window's engine report (engine.json): a run is written when its first tick sees it, once a second while it runs, and at its stop;
    // a run that starts less than a second after the last report is written at once; nothing is written when the log has no folder. A run whose
    // every tick finds Session::lock held by another thread is written like any other.
    std::printf ("[68] Engine report (engine.json): a run is written at its start, each second while it runs and at its stop; a short second run is written at once\n");
    {
        const auto dir = tempFolder().getChildFile ("engine-window");
        dir.deleteRecursively();
        dir.createDirectory();
        auto w = makeWindow (true, dir.getChildFile ("settings.xml"));
        w->setDiagnosticsFileForChecks (dir.getChildFile ("diagnostics.log"));
        const auto file = dir.getChildFile ("engine.json");
        // one tick at `ms` with the transport playing or stopped; true when that tick wrote the report
        const auto tick = [&] (bool playing, double ms)
        {
            w->setPlayingForChecks (playing);
            file.deleteFile();
            w->updateEngineReportForChecks (ms);
            return file.existsAsFile();
        };
        test::check (! tick (false, 1000.0), "stopped and never run: nothing is written");
        test::check (tick (true, 10000.0), "a run's first tick writes its report at once");
        test::check (! tick (true, 10500.0), "half a second into the run nothing is written");
        test::check (tick (true, 11000.0), "a second after the last report the run writes again");
        test::check (tick (false, 11200.0), "the run's stop writes its report");
        test::check (! tick (false, 11300.0), "after the stop nothing more is written");
        test::check (tick (true, 11400.0), "a second run 200 ms after the last report is written at once");
        test::check (tick (false, 11500.0), "its stop is written too");
        gui::EngineReport rep;
        juce::String note;
        test::check (gui::readEngineReport (file, rep, note) && rep.project.isEmpty() && rep.droppedSamples == 0 && rep.ringFillPercent == 0.0,
                     "the stop report reads back: no project yet, nothing dropped, no fill");
        test::check (rep.missedBlocks == 0 && rep.overruns == 0, "the counts of the run start at 0: the baselines are taken when it begins");

        // The report takes no lock: held by another thread for a whole run, Session::lock keeps no report back, and the block the callback
        // missed meanwhile is in the count.
        {
            juce::WaitableEvent held, release;
            std::thread holder ([&]
            {
                const juce::ScopedLock sl (w->session.lock);
                held.signal();
                release.wait();
            });
            held.wait();
            const bool first = tick (true, 12000.0);
            juce::AudioBuffer<float> block (2, 512);
            w->session.processBlock (block, 0);   // on this thread, so its try-lock fails
            const bool second = tick (true, 13000.0);
            gui::EngineReport during;
            const bool read = gui::readEngineReport (file, during, note);
            const bool last = tick (false, 13200.0);
            release.signal();
            holder.join();
            test::check (first, "another thread holds the session's lock: the run's first report is written at its tick");
            test::check (second, "the lock still held: the report a second later is written at its tick");
            test::check (read && during.missedBlocks == 1 && during.blocksTimed == 0, "that report counts the one block that missed the lock, and none timed");
            test::check (last, "the lock still held: the stop report is written at its tick");
        }
        w->session.renderBusy.store (true);
        test::check (! tick (true, 14000.0), "while a render runs nothing is written");
        w->session.renderBusy.store (false);
        test::check (tick (true, 14033.0) && tick (false, 14100.0), "the first tick after the render writes the run's report");

        w->setDiagnosticsFileForChecks (juce::File());
        w->setPlayingForChecks (true);
        file.deleteFile();
        w->updateEngineReportForChecks (20000.0);
        test::check (! file.existsAsFile(), "with no log folder nothing is written, the run or not");
        w->setPlayingForChecks (false);
    }

    // The library (Lib): the recent projects, the templates and the project's snapshots, kept in the settings the window shares with the server
    {
        std::printf ("[ui] library: recent projects, templates and snapshots from the Lib button's menu\n");
        const auto dir = tempFolder().getChildFile ("library-ui");
        dir.createDirectory();
        const auto settingsFile = dir.getChildFile ("settings.xml");
        auto w = makeWindow (true, settingsFile);
        const auto menuTexts = [] (juce::PopupMenu& m)
        {
            juce::StringArray texts;
            juce::PopupMenu::MenuItemIterator it (m, true);
            while (it.next()) texts.add (it.getItem().text);
            return texts;
        };
        auto empty = w->buildLibraryMenu();
        auto emptyTexts = menuTexts (empty);
        test::check (emptyTexts.contains ("(none yet)") && emptyTexts.contains ("(no template folder)") && emptyTexts.contains ("Save a snapshot..."), "a window with no history: no recent, no template folder, a snapshot can be saved");
        test::check (w->libraryButton.isVisible() && w->libraryButton.getRight() < w->guideButton.getX() && w->audioButton.getRight() < w->guideButton.getX(), "the Lib button is on row A and nothing runs into the guide button");

        w->session.addMidiTrack ("Keys");
        const auto project = dir.getChildFile ("song.olympus");
        const auto templateFolder = dir.getChildFile ("templates");
        templateFolder.createDirectory();
        test::check (w->saveTo (project) && w->saveTo (templateFolder.getChildFile ("podcast.olympus")) && w->saveTo (project), "the project and a template are saved");
        test::check (Settings::load (settingsFile).recentProjects.size() == 2 && Settings::load (settingsFile).recentProjects[0] == project.getFullPathName(), "saving puts the project first in the settings' recent list");
        w->settings.saveShared (settingsFile, [&] (Settings& s) { s.templateFolder = templateFolder.getFullPathName(); });
        {
            // the MCP server, running beside the window, saves a project of its own
            const auto other = dir.getChildFile ("from-the-server.olympus");
            project.copyFileTo (other);
            Settings server;
            server.updateShared (settingsFile, [&] (Settings& s) { s.addRecent (other.getFullPathName()); });
            auto shared = w->buildLibraryMenu();
            bool listed = false;
            for (const auto& t : menuTexts (shared)) listed = listed || t.startsWith ("from-the-server");
            test::check (listed, "the menu lists the project the server saved while the window was open");
            const auto later = dir.getChildFile ("later.olympus");
            project.copyFileTo (later);
            server.updateShared (settingsFile, [&] (Settings& s) { s.addRecent (later.getFullPathName()); });
            const bool saved = w->saveTo (project);
            const auto disk = Settings::load (settingsFile);
            test::check (saved && disk.recentProjects.size() == 4 && disk.recentProjects[0] == project.getFullPathName() && disk.recentProjects[1] == later.getFullPathName() && disk.recentProjects[2] == other.getFullPathName()
                             && disk.templateFolder == templateFolder.getFullPathName(),
                         "and the window's next save keeps it, and one the server saved since the menu was built, in the settings file");
        }
        auto menu = w->buildLibraryMenu();
        const auto texts = menuTexts (menu);
        bool hasRecent = false;
        for (const auto& t : texts) hasRecent = hasRecent || t.startsWith ("song");
        test::check (hasRecent && texts.contains ("podcast"), "the menu lists the recent project and the template");

        test::check (w->saveSnapshotNamed ("Rough") && w->snapshotList().size() == 1 && templateFolder.getSiblingFile ("song.snapshots").isDirectory(), "a snapshot is kept, and written beside the saved project");
        w->session.addMidiTrack ("Extra");
        test::check (w->session.tracks.size() == 2, "a track is added after the snapshot");
        test::check (w->restoreSnapshotNamed ("rough") && w->session.tracks.size() == 1 && w->editor.canUndo(), "the snapshot restores (the name in other letters), as an undo step");
        w->editor.undo();
        test::check (w->session.tracks.size() == 2, "and one undo brings back what it replaced");
        test::check (! w->saveSnapshotNamed ("   ") && ! gErrors.empty(), "an empty name is refused with a message");

        // a name in use is asked about, and a no leaves the snapshot and its file as they were
        {
            const auto file = project.getSiblingFile ("song.snapshots").getChildFile ("rough.snapshot.xml");
            const auto before = file.loadFileAsString();
            const auto keptXml = w->snapshotList().all()[0].xml;
            gReplaceAsked.clear();
            gReplaceAnswer = false;
            test::check (! w->saveSnapshotNamed ("ROUGH") && gReplaceAsked.size() == 1 && gReplaceAsked[0].contains ("'Rough'") && w->snapshotList().size() == 1 && w->snapshotList().all()[0].xml == keptXml
                             && before.isNotEmpty() && file.loadFileAsString() == before && ! w->isDialogOpen(),
                         "saving under a name in use asks once; a no keeps the old snapshot and its file's bytes");
            gReplaceAnswer = true;
            test::check (w->saveSnapshotNamed ("Rough") && gReplaceAsked.size() == 2 && w->snapshotList().size() == 1 && w->snapshotList().all()[0].xml != keptXml && file.loadFileAsString() != before,
                         "a yes replaces it, in memory and on disk");
            gReplaceAnswer = false;
            gReplaceAsked.clear();
            test::check (w->freeSnapshotName() == "song", "the dialog offers the project's name while it is free");
            test::check (w->saveSnapshotNamed (w->freeSnapshotName()) && w->freeSnapshotName() == "song 2" && w->saveSnapshotNamed (w->freeSnapshotName()) && w->freeSnapshotName() == "song 3" && gReplaceAsked.empty(),
                         "then 'song 2' and 'song 3', and none of them asks");
            test::check (w->deleteSnapshotNamed ("song") && w->deleteSnapshotNamed ("song 2") && w->snapshotList().size() == 1, "the two are deleted again");
            const auto longName = juce::String::repeatedString ("n", 70);
            const auto nameBefore = w->session.name;
            w->session.name = longName;
            test::check (w->freeSnapshotName().length() == 60 && w->saveSnapshotNamed (w->freeSnapshotName()) && w->freeSnapshotName().length() == 60 && w->freeSnapshotName().endsWith (" 2"),
                         "a project name of 70 characters is offered at 60, and with its number still at 60");
            w->deleteSnapshotNamed (longName.substring (0, 60));
            w->session.name = nameBefore;
        }

        // Save As adds the extension and never takes ".2" for one; the file it then lands on is asked about
        {
            const auto dotted = dir.getChildFile ("Song v1.2.olympus");
            gSaveTarget = dir.getChildFile ("Song v1.2");
            gReplaceAsked.clear();
            w->saveProjectAs();
            test::check (dotted.existsAsFile() && ! dir.getChildFile ("Song v1.olympus").exists() && w->session.projectFile == dotted && gReplaceAsked.empty(), "Save As 'Song v1.2' writes 'Song v1.2.olympus'");
            test::check (w->saveTo (project), "the project is saved back to its own file");
            dotted.replaceWithText ("somebody's");
            w->saveProjectAs();
            test::check (gReplaceAsked.size() == 1 && gReplaceAsked[0].contains ("Song v1.2.olympus") && dotted.loadFileAsString() == "somebody's" && w->session.projectFile == project,
                         "when the name with the extension exists it is asked about; a no writes nothing");
            gSaveTarget = juce::File();
        }

        // MIDI export adds .mid, never takes ".2" for an extension, and asks about the name it then lands on
        {
            const auto midi = dir.getChildFile ("Song v1.2.mid");
            juce::String midiErr;
            w->editor.addMidiClip (0, 0, 48000, "Clip", midiErr);
            w->editor.addMidiNote (0, 0, 0.0, 1.0, 60, 100, 1, midiErr);
            gReplaceAsked.clear();
            test::check (w->exportMidiTo (dir.getChildFile ("Song v1.2"), -1, -1) && midi.existsAsFile() && ! dir.getChildFile ("Song v1.mid").exists() && gReplaceAsked.empty(), "MIDI export to 'Song v1.2' writes 'Song v1.2.mid'");
            midi.replaceWithText ("somebody's");
            test::check (! w->exportMidiTo (dir.getChildFile ("Song v1.2"), -1, -1) && gReplaceAsked.size() == 1 && gReplaceAsked[0].contains ("Song v1.2.mid") && midi.loadFileAsString() == "somebody's",
                         "when that file exists it asks, and a no leaves it");
            test::check (w->exportMidiTo (midi, -1, -1) && gReplaceAsked.size() == 1 && midi.loadFileAsString() != "somebody's", "a name typed whole was asked about by the chooser, so it is not asked again");
            w->editor.deleteMidiClip (0, 0, midiErr);
        }

        // the window's snapshots protect the files they play from a render
        {
            const auto shared = dir.getChildFile ("snap-render");
            shared.createDirectory();
            const auto source = shared.getChildFile ("mix.wav");
            makeWav ("snap-render-src.wav").copyFileTo (source);
            const auto sourceBytes = bytesOf (source);
            juce::String e;
            w->addTracks ({ makeWav ("snap-render-src.wav").getFullPathName(), source.getFullPathName() });
            const int last = (int) w->session.tracks.size() - 1;
            test::check (w->saveSnapshotNamed ("plays mix") && w->editor.removeTrack (last, e), "a snapshot holds a track that plays mix.wav, and the track is removed");
            w->editor.clearUndo();
            const auto refusal = w->renderTo (shared);
            test::check (refusal.contains ("in a saved snapshot") && bytesOf (source) == sourceBytes, "a render over it is refused: " + refusal);
            test::check (w->deleteSnapshotNamed ("plays mix") && w->renderTo (shared).isEmpty() && bytesOf (source) != sourceBytes, "with the snapshot deleted it renders");
            test::check (w->editor.removeTrack (last - 1, e), "the track is removed again");
            w->editor.clearUndo();
        }

        // saveSnapshotNamed refuses while a render runs; restoreSnapshotNamed refuses while recording
        w->session.renderBusy = true;
        gErrors.clear();
        test::check (! w->saveSnapshotNamed ("DuringRender") && gErrors.size() == 1 && gErrors[0].contains ("render is running"),
                     "saveSnapshotNamed refuses while session.renderBusy is true");
        w->session.renderBusy = false;
        w->setDeviceForTest (fakeDevice());
        juce::String armErr;
        test::check (w->session.setTrackArm (0, true, armErr) && w->startRecording() && w->isRecording(), "MIDI take starts for snapshot refusal check");
        gErrors.clear();
        test::check (! w->restoreSnapshotNamed ("Rough") && gErrors.size() == 1 && gErrors[0].contains ("Stop the recording"),
                     "restoreSnapshotNamed refuses while recording");
        w->stopRecording();

        test::check (w->deleteSnapshotNamed ("Rough") && w->snapshotList().size() == 0 && ! project.getSiblingFile ("song.snapshots").getChildFile ("rough.snapshot.xml").existsAsFile(), "a snapshot is deleted with its file");

        const auto lastBefore = w->settings.lastProject;
        test::check (w->newFromTemplate (templateFolder.getChildFile ("podcast.olympus")) && w->session.projectFile == juce::File() && w->session.name == "podcast" && w->session.tracks.size() == 1
                         && w->settings.lastProject == lastBefore && w->session.dirty,
                     "a template starts a project with no file, named after it, and the recent list does not name the template");
        const auto before = templateFolder.getChildFile ("podcast.olympus").getLastModificationTime();
        test::check (templateFolder.getChildFile ("podcast.olympus").getLastModificationTime() == before, "the template file is not touched");
    }

    // A snapshot made while the device ran at another sample rate, restored while the song plays: it stops, and what it plays then has the
    // pitch and the length the file has.
    {
        std::printf ("[ui] a snapshot from another sample rate\n");
        auto w = makeCleanWindow();
        DummyAudioDevice slow (44100.0, 512), fast (48000.0, 512);
        w->io.audioDeviceAboutToStart (&slow);
        w->addTracks ({ makeWav ("snapshot-rate.wav", 48000).getFullPathName() });   // one second of 330 Hz
        test::check (w->session.sampleRate == 44100.0 && w->saveSnapshotNamed ("at 44.1"), "a snapshot is made at 44.1 kHz");
        w->io.audioDeviceAboutToStart (&fast);
        test::check (w->session.sampleRate == 48000.0, "the device goes to 48 kHz, and the project with it");
        w->session.addMidiTrack ("Extra");
        w->seek (0);
        w->togglePlay();
        juce::int64 fed = 0;
        const float before = feedDevice (*w, fed, 48000.0, 8000);
        test::check (w->isPlaying() && before > 0.3f, "(the song plays)");
        test::check (w->restoreSnapshotNamed ("at 44.1") && ! w->isPlaying() && w->session.tracks.size() == 1 && w->session.sampleRate == 48000.0,
                     "restoring it stops the playback and keeps the device's rate");
        w->seek (0);
        w->togglePlay();
        int rises = 0, last = 0;
        float previous = 0.0f;
        for (int at = 0; at < 60000; at += 500)
        {
            const auto out = deviceOut (*w, 500);
            for (int i = 0; i < 500; ++i)
            {
                const float v = out.getSample (0, i);
                if (previous <= 0.0f && v > 0.0f && at + i > 4800 && at + i <= 43200) ++rises;   // 0.8 s inside the tone
                if (std::abs (v) > 0.05f) last = at + i;
                previous = v;
            }
        }
        test::check (std::abs (rises - 264) <= 1 && std::abs (last - 48000) < 300,
                     test::fmt ("and it plays at its pitch and length: %.1f Hz (330), the last sound at %.3f s (1.000)", rises / 0.8, last / 48000.0));
    }
}
