// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The master FX chain, the plugin picker with Wet/Dry and the mixer view ([50] to [52] of section 42).

#include "../WindowSupport.h"

// [50] Master bus FX chain UI: layout, button state, add/bypass/move/remove, openEditor(-2, 0), dirty tracking, and closeTrackEditors / NEW
void checkMasterFxChain()
{
    const auto dir50 = tempFolder().getChildFile ("master-fx-ui");
    dir50.deleteRecursively();
    dir50.createDirectory();
    auto w = makeWindow (true, dir50.getChildFile ("settings.xml"));
    layoutCheck (*w, "with masterFxButton");

    test::check (w->masterFxButton.isVisible()
                 && inside (w->masterFxButton, *w)
                 && ! w->masterFxButton.getBounds().intersects (w->masterClipLamp.getBounds())
                 && ! w->masterFxButton.getBounds().intersects (w->deviceLabel.getBounds()),
                 "masterFxButton sits cleanly between masterClipLamp and deviceLabel inside the window");
    test::check (w->masterFxButton.getButtonText() == "FX"
                 && ! w->masterFxButton.getToggleState()
                 && w->masterFxButton.getTooltip() == "Master bus FX chain",
                 "masterFxButton starts unlit as FX when masterChain is empty");

    juce::String err;
    test::check (w->session.addMasterPlugin ("Test Gain", -1, err), "add Test Gain to masterChain");
    w->chooseWet (-2, 0, 0.25f);
    const bool wetSet = w->session.masterChain[0]->wet == 0.25f && w->editor.undoLabel() == "Plugin wet/dry";
    w->editor.undo();
    test::check (wetSet && w->session.masterChain.size() == 1 && w->session.masterChain[0]->wet == 1.0f, "a choice in the Wet / Dry menu is one undo step");
    w->refreshNow();
    test::check (w->masterFxButton.getButtonText() == "FX (1)"
                 && w->masterFxButton.getToggleState()
                 && w->masterFxButton.getTooltip().contains ("Test Gain"),
                 "masterFxButton updates to FX (1), lights up, and lists Test Gain in tooltip");

    test::check (w->session.addMasterPlugin ("Test Delay", -1, err), "add Test Delay to masterChain");
    w->refreshNow();
    test::check (w->masterFxButton.getButtonText() == "FX (2)"
                 && w->masterFxButton.getTooltip().contains ("Test Gain")
                 && w->masterFxButton.getTooltip().contains ("Test Delay"),
                 "masterFxButton updates to FX (2) and lists both plugins in tooltip");

    test::check (w->session.bypassMasterPlugin (0, true, err), "bypass slot 0 on masterChain");
    w->refreshNow();
    test::check (w->session.masterChain[0]->bypass && w->masterFxButton.getTooltip().contains ("(bypassed)"),
                 "bypassed master plugin is reflected in tooltip");
    test::check (w->session.bypassMasterPlugin (0, false, err), "unbypass slot 0 on masterChain");

    test::check (w->session.moveMasterPlugin (0, 1, err)
                 && w->session.masterChain[0]->plugin == "Test Delay"
                 && w->session.masterChain[1]->plugin == "Test Gain",
                 "moveMasterPlugin reorders masterChain slots");

    w->openEditor (-2, 0);
    test::check (w->openEditors() == 1, "openEditor(-2, 0) opens master plugin editor");
    w->openEditor (-2, 0);
    test::check (w->openEditors() == 1, "openEditor(-2, 0) brings existing window to front without duplicating");

    // Parameter edit in open master plugin editor is detected by trackPluginStateHash()
    w->session.dirty = false;
    w->session.masterChain[0]->instance->getParameters()[0]->setValueNotifyingHost (0.75f);
    for (int i = 0; i < 16; ++i)
        w->runTimerForChecks();
    test::check (w->session.dirty, "trackPluginStateHash() detects parameter edit in open master plugin editor");

    w->closeTrackEditors();
    test::check (w->openEditors() == 0, "closeTrackEditors() closes master plugin editor");

    // Closing master plugin editor after an edit also marks session dirty on the next timer tick
    w->openEditor (-2, 1);
    test::check (w->openEditors() == 1 && ! gClosers.empty(), "openEditor(-2, 1) opens second master plugin editor");
    w->session.dirty = false;
    w->session.masterChain[1]->instance->getParameters()[0]->setValueNotifyingHost (0.25f);
    gClosers.back()();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
    test::check (w->openEditors() == 0, "closing master plugin editor via close callback removes window");
    w->runTimerForChecks();
    test::check (w->session.dirty, "dirty-on-editor-close detects master plugin edit made just before close");

    // NEW closes open master plugin editor and resets masterFxButton
    w->openEditor (-2, 0);
    test::check (w->openEditors() == 1, "master plugin editor open before NEW");
    w->newProject();
    test::check (w->openEditors() == 0
                 && w->session.masterChain.empty()
                 && w->masterFxButton.getButtonText() == "FX"
                 && ! w->masterFxButton.getToggleState(),
                 "newProject() closes master editor, clears masterChain, and resets masterFxButton");

    test::check (w->session.addMasterPlugin ("Test Gain", -1, err), "re-add Test Gain to masterChain");
    w->refreshNow();
    test::check (w->masterFxButton.getButtonText() == "FX (1)", "masterFxButton shows FX (1)");
    test::check (w->session.removeMasterPlugin (0, err), "remove Test Gain from masterChain");
    w->refreshNow();
    test::check (w->session.masterChain.empty()
                 && w->masterFxButton.getButtonText() == "FX"
                 && ! w->masterFxButton.getToggleState(),
                 "removing master plugin clears masterChain and resets masterFxButton to FX");
}

// [51] PluginPicker searchable browser and per-slot Wet/Dry UI state (track, master, monitor)
void checkPluginPickerAndWetDry()
{
    std::vector<PluginPicker::Entry> entries {
        { "Apollo Curve", "Pantheon" },
        { "Glue Compressor", "Acme Audio" },
        { "Optical Comp", "Beta DSP" },
        { "Tape Echo", "acme audio" }
    };
    juce::String picked;
    PluginPicker picker (entries, [&] (const juce::String& name) { picked = name; });
    picker.setBounds (0, 0, 340, 380);

    test::check (picker.filteredCount() == 4
                 && picker.filteredNameAt (0) == "Apollo Curve"
                 && picker.filteredNameAt (3) == "Tape Echo",
                 "PluginPicker empty query shows all entries");

    picker.setFilter ("COMP");
    test::check (picker.filteredCount() == 2
                 && picker.filteredNameAt (0) == "Glue Compressor"
                 && picker.filteredNameAt (1) == "Optical Comp",
                 "PluginPicker filters case-insensitively by plugin name substring");

    picker.setFilter ("aCmE");
    test::check (picker.filteredCount() == 2
                 && picker.filteredNameAt (0) == "Glue Compressor"
                 && picker.filteredNameAt (1) == "Tape Echo",
                 "PluginPicker filters case-insensitively by maker substring");

    picker.pickRow (1);
    test::check (picked == "Tape Echo", "PluginPicker pickRow(1) invokes onPick with filtered entry name");

    picker.setFilter ("curve");
    test::check (picker.filteredCount() == 1 && picker.filteredNameAt (0) == "Apollo Curve",
                 "PluginPicker narrows to single matching plugin");
    picker.pickRow (0);
    test::check (picked == "Apollo Curve", "PluginPicker pickRow(0) invokes onPick with filtered plugin name");

    picked.clear();
    picker.setFilter ("no-such-plugin");
    test::check (picker.filteredCount() == 0 && picker.filteredNameAt (0).isEmpty(),
                 "PluginPicker empty filter result reports 0 rows");
    picker.pickRow (0);
    test::check (picked.isEmpty(), "PluginPicker pickRow on empty filter does not invoke onPick");

    picker.setFilter ({});
    test::check (picker.filteredCount() == 4, "PluginPicker clearing filter restores all entries");

    const auto dir51 = tempFolder().getChildFile ("picker-wet-ui");
    dir51.deleteRecursively();
    dir51.createDirectory();
    auto w = makeWindow (true, dir51.getChildFile ("settings.xml"));

    juce::String catalogPicked;
    PluginPicker catPicker (w->session.catalog, [&] (const juce::String& name) { catalogPicked = name; });
    test::check (catPicker.filteredCount() == 2, "PluginPicker from Catalog lists Test Delay and Test Gain");
    catPicker.setFilter ("del");
    test::check (catPicker.filteredCount() == 1 && catPicker.filteredNameAt (0) == "Test Delay",
                 "PluginPicker from Catalog filters Test Delay");
    catPicker.pickRow (0);
    test::check (catalogPicked == "Test Delay", "PluginPicker from Catalog picks filtered plugin");

    // Launch CallOutBox via openPluginPicker and verify clean dismissal when MainComponent exits
    w->openPluginPicker (w->monitorAddButton.getBounds(), [] (const juce::String&) {});
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);

    juce::String err;
    w->session.addEmptyTrack ("Lead");
    test::check (w->session.addPlugin (0, "Test Gain", -1, err),
                 "add track plugin for wet/dry UI check");
    test::check (w->session.addMasterPlugin ("Test Gain", -1, err),
                 "add master plugin for wet/dry UI check");
    test::check (w->addMonitorPlugin ("Test Gain"),
                 "add monitor plugin for wet/dry UI check");

    test::check (std::abs (w->session.tracks[0]->chain[0]->wet - 1.0f) < 1e-4f
                 && std::abs (w->session.masterChain[0]->wet - 1.0f) < 1e-4f
                 && std::abs (w->session.monitor[0]->wet - 1.0f) < 1e-4f,
                 "track, master, and monitor slots default to 100% wet");

    w->session.dirty = false;
    test::check (w->session.setPluginWet (0, 0, 0.5f, err)
                 && std::abs (w->session.tracks[0]->chain[0]->wet - 0.5f) < 1e-4f
                 && w->session.dirty,
                 "setPluginWet updates track slot wet and marks session dirty");

    w->session.dirty = false;
    test::check (w->session.setPluginWet (-2, 0, 0.25f, err)
                 && std::abs (w->session.masterChain[0]->wet - 0.25f) < 1e-4f
                 && w->session.dirty,
                 "setPluginWet updates master slot wet and marks session dirty");
    w->refreshNow();
    test::check (w->masterFxButton.getTooltip().contains ("25% wet"),
                 "masterFxButton tooltip reflects non-100% wet mix");

    w->session.dirty = false;
    test::check (w->session.setPluginWet (-1, 0, 0.75f, err)
                 && std::abs (w->session.monitor[0]->wet - 0.75f) < 1e-4f
                 && ! w->session.dirty,
                 "setPluginWet updates monitor slot wet without dirtying project");
    w->refreshMonitorStrip();
    test::check (w->monitorButtons.size() == 1 && w->monitorButtons[0]->getButtonText() == "Test Gain",
                 "monitor strip button remains intact after monitor wet change");

    w.reset();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
}

// [52] MixerView: toggle button, split layout, track/master strips, undoable Editor edits, meters, non-blocking renderBusy, PianoRoll interaction
void checkMixerView()
{
    const auto dir52 = tempFolder().getChildFile ("mixer-view-ui");
    dir52.deleteRecursively();
    dir52.createDirectory();
    auto w = makeWindow (true, dir52.getChildFile ("settings.xml"));
    layoutCheck (*w, "with mixerButton");

    const int fullArrangeH = w->arrange.getHeight();
    test::check (! w->mixer.isVisible() && ! w->mixerButton.getToggleState(),
                 "MixerView is initially hidden and mixerButton is off");

    press (w->mixerButton);
    test::check (w->mixer.isVisible() && w->mixerButton.getToggleState(),
                 "clicking mixerButton opens MixerView and lights mixerButton");
    test::check (w->arrange.getHeight() < fullArrangeH
                 && w->mixer.getHeight() > 100
                 && w->mixer.getY() > w->arrange.getBottom()
                 && w->mixer.getWidth() == w->arrange.getWidth(),
                 "MixerView splits bodyArea cleanly below ArrangeView");

    // Add tracks (one MIDI, one empty), track plugins, and master plugin
    press (w->addMidiButton);
    w->arrange.openLaneActionForTest (0, 0, 2); // Create MIDI clip on track 0
    w->editor.addEmptyTrack ("Vocals");
    juce::String err;
    test::check (w->editor.addPlugin (0, "Test Gain", -1, err)
                 && w->editor.addPlugin (1, "Test Delay", -1, err)
                 && w->editor.addMasterPlugin ("Test Gain", -1, err),
                 "track and master plugins added for MixerView checks");
    w->refreshNow();

    test::check (w->mixer.trackStripCount() == 2
                 && w->mixer.trackNameText (0) == "MIDI 1"
                 && w->mixer.trackNameText (1) == "Vocals",
                 "MixerView track strips match session.tracks names and count");
    test::check (w->mixer.trackPluginCount (0) == 1
                 && w->mixer.trackPluginButton (0, 0)->getButtonText() == "Test Gain"
                 && w->mixer.trackPluginCount (1) == 1
                 && w->mixer.trackPluginButton (1, 0)->getButtonText() == "Test Delay"
                 && w->mixer.masterPluginCount() == 1
                 && w->mixer.masterPluginButton (0)->getButtonText() == "Test Gain",
                 "MixerView track and master plugin insert buttons reflect chains");

    // Double-click return values on faders/pan
    auto* fader0 = w->mixer.trackFader (0);
    auto* pan0 = w->mixer.trackPan (0);
    auto* masterFader = w->mixer.masterFaderControl();
    test::check (fader0 != nullptr && fader0->isDoubleClickReturnEnabled() && std::abs (fader0->getDoubleClickReturnValue()) < 1e-9
                 && pan0 != nullptr && pan0->isDoubleClickReturnEnabled() && std::abs (pan0->getDoubleClickReturnValue()) < 1e-9
                 && masterFader != nullptr && masterFader->isDoubleClickReturnEnabled() && std::abs (masterFader->getDoubleClickReturnValue()) < 1e-9,
                 "MixerView faders and pan reset to 0 on double-click");

    // Track fader edit via Gesture (undoable)
    fader0->onDragStart();
    fader0->setValue (-6.5, juce::sendNotificationSync);
    fader0->setValue (-9.0, juce::sendNotificationSync);
    fader0->onDragEnd();
    test::check (std::abs (w->session.tracks[0]->gainDb - (-9.0f)) < 0.05f
                 && w->mixer.trackDbText (0) == "-9.0 dB",
                 "MixerView track fader updates session track gainDb and dB readout");
    test::check (w->editor.undo()
                 && std::abs (w->session.tracks[0]->gainDb - 0.0f) < 0.05f,
                 "undo restores track gainDb edited from MixerView");
    w->refreshNow();
    test::check (std::abs (fader0->getValue() - 0.0) < 0.05,
                 "MixerView track fader follows undone gainDb");

    // Track pan edit via Gesture (undoable)
    pan0->onDragStart();
    pan0->setValue (0.5, juce::sendNotificationSync);
    pan0->onDragEnd();
    test::check (std::abs (w->session.tracks[0]->pan - 0.5f) < 0.02f,
                 "MixerView pan slider updates session track pan");
    test::check (w->editor.undo()
                 && std::abs (w->session.tracks[0]->pan - 0.0f) < 0.02f,
                 "undo restores track pan edited from MixerView");

    // Track Mute / Solo / Arm toggles
    auto* mute1 = w->mixer.trackMuteButton (1);
    auto* solo1 = w->mixer.trackSoloButton (1);
    auto* arm1 = w->mixer.trackArmButton (1);
    test::check (mute1 != nullptr && solo1 != nullptr && arm1 != nullptr, "MixerView M/S/R buttons present");
    press (*mute1);
    test::check (w->session.tracks[1]->mute, "MixerView M button mutes track through Editor");
    test::check (w->editor.undo() && ! w->session.tracks[1]->mute, "undo unmutes track muted from MixerView");
    press (*solo1);
    test::check (w->session.tracks[1]->solo, "MixerView S button solos track through Editor");
    test::check (w->editor.undo() && ! w->session.tracks[1]->solo, "undo unsolos track soloed from MixerView");
    press (*arm1);
    test::check (w->session.tracks[1]->armed, "MixerView R button arms track");

    // A solo-safe track: neither solo button appears to change, and the session does not
    test::check (w->editor.setTrackSoloSafe (1, true, err), "Vocals is set solo_safe");
    w->refreshNow();
    press (*solo1);
    test::check (! w->session.tracks[1]->solo && ! solo1->getToggleState(), "MixerView S on a solo_safe track stays unlit and solos nothing");
    auto* headerSolo = w->arrange.soloButton (1);
    test::check (headerSolo != nullptr, "the track header has its S button");
    press (*headerSolo);
    test::check (! w->session.tracks[1]->solo && ! w->arrange.soloButton (1)->getToggleState(), "the header's S on a solo_safe track stays unlit too");
    test::check (w->editor.setTrackSoloSafe (1, false, err), "solo_safe is cleared again");
    w->refreshNow();

    // Master fader edit via Gesture (undoable)
    masterFader->onDragStart();
    masterFader->setValue (-4.0, juce::sendNotificationSync);
    masterFader->onDragEnd();
    test::check (std::abs (w->session.masterDb - (-4.0f)) < 0.05f
                 && std::abs (w->masterFader.getValue() - (-4.0)) < 0.05,
                 "MixerView master fader updates session.masterDb and header masterFader");
    test::check (w->editor.undo() && std::abs (w->session.masterDb - 0.0f) < 0.05f,
                 "undo restores masterDb edited from MixerView");

    // Plugin button click opens editor; Shift+click bypasses
    press (*w->mixer.trackPluginButton (0, 0));
    test::check (w->openEditors() == 1, "clicking MixerView track plugin button opens its editor");
    w->closeTrackEditors();

    // Meter updates and CLIP lamp (driven through timerCallback -> mixer.tickMeters)
    w->session.tracks[0]->peakL = 0.5f;
    w->session.tracks[0]->peakR = 0.25f;
    w->session.masterPeakL = 1.1f;
    w->session.masterPeakR = 0.5f;
    w->runTimerForChecks();
    test::check (w->mixer.trackMeterLevelForTest (0) > -10.0f
                 && w->mixer.masterMeterLevelLForTest() > 0.0f
                 && w->mixer.masterMeterLevelRForTest() > -10.0f
                 && w->mixer.isMasterClipLatched(),
                 "MixerView tickMeters updates track and master meters and latches CLIP");
    press (*w->mixer.masterClipButton());
    test::check (! w->mixer.isMasterClipLatched(), "clicking MixerView CLIP lamp clears latch");

    // Clean painting and non-blocking refresh/tickMeters while renderRunning() is true
    const auto mixerImg = w->mixer.createComponentSnapshot (w->mixer.getLocalBounds());
    test::check (mixerImg.isValid() && mixerImg.getWidth() == w->mixer.getWidth(),
                 "MixerView paints cleanly");
    {
        w->session.renderBusy = true;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        w->mixer.refresh();
        w->mixer.tickMeters();
        const double took = juce::Time::getMillisecondCounterHiRes() - t0;
        w->session.renderBusy = false;
        test::check (took < 200.0, "MixerView refresh and tickMeters are non-blocking when renderRunning() is true");
    }

    // Opening PianoRollView hides MixerView; toggling mixerButton back on hides PianoRollView; toggling off restores full ArrangeView
    const auto mcBounds = w->arrange.midiClipBounds ({ 0, 0 });
    w->arrange.mouseDoubleClick (mouseAt (w->arrange, mcBounds.getCentre()));
    test::check (w->pianoRoll.isVisible() && ! w->mixer.isVisible() && ! w->mixerButton.getToggleState(),
                 "opening PianoRollView hides MixerView and unlights mixerButton");

    press (w->mixerButton);
    test::check (w->mixer.isVisible() && ! w->pianoRoll.isVisible() && w->mixerButton.getToggleState(),
                 "opening MixerView hides PianoRollView");

    press (w->mixerButton);
    test::check (! w->mixer.isVisible() && ! w->mixerButton.getToggleState() && w->arrange.getHeight() == fullArrangeH,
                 "toggling mixerButton off hides MixerView and restores full ArrangeView height");

    // [53] Track Freeze / Unfreeze through Editor updates session.tracks[0]->frozen and latency()
    {
        juce::String freezeErr;
        const auto freezeWav = dir52.getChildFile ("ui-freeze.wav");
        test::check (w->session.tracks[0]->latency() == 0, "UiCheck freeze: initial track 0 latency is 0 (Test Gain)");
        test::check (w->editor.addPlugin (0, "Test Delay", -1, freezeErr) && w->session.tracks[0]->latency() == 64,
                     "UiCheck freeze: adding Test Delay sets track 0 latency to 64");
        test::check (w->editor.freezeTrack (0, freezeWav, freezeErr)
                     && w->session.tracks[0]->frozen
                     && w->session.tracks[0]->latency() == 0,
                     "UiCheck freeze: editor.freezeTrack sets frozen=true and latency()=0");
        w->refreshNow();
        test::check (w->editor.unfreezeTrack (0, freezeErr)
                     && ! w->session.tracks[0]->frozen
                     && w->session.tracks[0]->latency() == 64,
                     "UiCheck freeze: editor.unfreezeTrack clears frozen and restores latency()=64");
        w->refreshNow();
    }

    w.reset();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
}
