// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The window: its making, its painting, the timer, the keys and the layout.

#include "MainComponentShared.h"

namespace olympus::gui
{
// ---- the window --------------------------------------------------------------------------------------------------------------
MainComponent::MainComponent() : MainComponent (Options {}) {}

MainComponent::MainComponent (Options options) : opts (options)
{
    setLookAndFeel (&look);
    setWantsKeyboardFocus (true);
    session.addFileKeeper ({ this, "in a saved snapshot", [this] (std::set<juce::String>& paths) { snapshotStore.collectFiles (session.projectFile, paths); } });
    settings = Settings::load (opts.settingsFile);
    session.setParallelTracks (settings.parallelTracks);   // the scheduler's workers (Session::setParallelTracks), off unless the file says so
    lastAutosaveMs = juce::Time::getMillisecondCounterHiRes();
    // a pedal the last start left: it died loading the monitor chain or the last project, which are skipped this time (Settings.h)
    monitorSkipped = Settings::takePedal (Settings::monitorPedalFile (opts.settingsFile));
    projectSkipped = Settings::takePedal (Settings::projectPedalFile (opts.settingsFile));

    // The questions. Save / Don't save / Cancel: showYesNoCancelBox returns 1 for the first button, 2 for the second, 0 for the third.
    askUnsaved = [] (const juce::String& message) -> Unsaved
    {
        const int answer = juce::AlertWindow::showYesNoCancelBox (juce::MessageBoxIconType::QuestionIcon, "Olympus", message, "Save", "Don't save", "Cancel");
        return answer == 1 ? Unsaved::save : answer == 2 ? Unsaved::discard : Unsaved::cancel;
    };
    chooseSaveFile = [this] (const juce::String& title, const juce::File& start, std::function<void (const juce::File&)> done)
    {
        if (dialogOpen) return;   // one dialog at a time: a second chooser would destroy the one that is open
        dialogOpen = true;
        chooser = std::make_unique<juce::FileChooser> (title, start, "*.olympus");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe = juce::Component::SafePointer<MainComponent> (this), done] (const juce::FileChooser& fc)
                              {
                                  if (safe == nullptr) return;
                                  safe->dialogOpen = false;
                                  done (fc.getResult());
                              });
    };
    askRecover = [] (const juce::String& message)
    {
        return juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Olympus", message, "Open it", "Ignore");
    };
    askReload = [] (const juce::String& message)
    {
        return juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Olympus", message, "Reload", "Keep mine");
    };
    askReplace = [] (const juce::String& message)
    {
        return juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Olympus", message, "Replace", "Cancel");
    };
    notify = [] (const juce::String& message) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Olympus", message); };
    reveal = [] (const juce::File& folder) { folder.revealToUser(); };
    reportError = [] (const juce::String& message) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Olympus", message); };
    makeEditorWindow = [this] (const juce::String& title, juce::AudioProcessorEditor* pluginEditor, std::function<void()> closed) -> std::unique_ptr<juce::Component>
    {
        return std::make_unique<PluginWindow> (title, pluginEditor, std::move (closed), true, this);
    };

    // the arrangement reports what the user did; the window owns the transport, the files, the menus and the plugin windows
    arrange.dialogOpen = &dialogOpen;
    arrange.editsHeld = pianoRoll.editsHeld = [this] { return loadingProject || closingTake; };
    editor.runSlow = [this] (const std::function<void()>& job) { runBehindOverlay (job, "Rendering the clip"); };
    editor.onBeforeStructureChange = [this] { closeTrackEditors(); arrange.clearSelection(); };
    arrange.onSeek = [this] (juce::int64 s) { seek (s); };
    arrange.automation = &automation;   // the fader and pan drags tell the writer when the control is held
    mixer.automation = &automation;
    arrange.onStructure = [this] { syncTransport(); updateTitle(); updateTransport(); if (pianoRoll.isVisible()) pianoRoll.refresh(); if (mixer.isVisible()) mixer.refresh(); repaint (noteStrip); };
    arrange.onTrackMenu = [this] (int track) { showTrackMenu (track); };
    arrange.onRemoveTrack = [this] (int track) { removeTrack (track); };
    arrange.onMoveTrack = [this] (int from, int to) { moveTrack (from, to); };
    arrange.onCopyChain = [this] (int from, int to) { copyChain (from, to); };
    arrange.onAddClipEffect = [this] (ClipRef ref)
    {
        const auto pos = getMouseXYRelative();
        const auto anchor = getLocalBounds().contains (pos) ? juce::Rectangle<int> (pos.x, pos.y, 1, 1) : juce::Rectangle<int> (arrange.getX() + 120, arrange.getY() + 40, 1, 1);
        const auto openedAt = session.revision.load (std::memory_order_acquire);
        openPluginPicker (anchor, [safe = juce::Component::SafePointer<MainComponent> (this), ref, openedAt] (const juce::String& plugin)
        {
            if (safe == nullptr) return;
            if (safe->session.revision.load (std::memory_order_acquire) != openedAt) { safe->showError ("The project changed while the list was open: choose the clip again."); return; }
            safe->arrange.addClipEffect (ref, plugin);
        });
    };
    arrange.onDuplicateTrack = [this] (int track) { duplicateTrack (track); };
    arrange.onFilesDropped = [this] (const juce::StringArray& files, int track, juce::int64 at)
    {
        if (! refuseWhileBusy()) importFiles (files, track, at);
    };
    arrange.onProjectDropped = [this] (const juce::File& file) { openProjectRequested (file); };
    arrange.reportError = [this] (const juce::String& message) { showError (message); };
    arrange.onInputMenu = [this] (int track) { showInputMenu (track); };
    arrange.onInstrumentMenu = [this] (int track) { showInstrumentMenu (track); };
    arrange.onLocateMissingAudio = [this] (ClipRef ref) { locateMissingAudio (ref); };
    arrange.onExportMidiClip = [this] (MidiClipRef ref) { if (! refuseWhileBusy()) chooseAndExportMidi (ref.track, ref.clip); };
    arrange.onRescanMissingAudio = [this] { rescanMissingAudio(); };
    arrange.onOpenMidiClip = [this] (MidiClipRef ref)
    {
        if (mixer.isVisible())
        {
            mixer.setVisible (false);
            mixerButton.setToggleState (false, juce::dontSendNotification);
        }
        pianoRoll.setTarget (ref);
        pianoRoll.setVisible (true);
        resized();
        pianoRoll.grabKeyboardFocus();
    };
    // an armed track's meter shows its input: the larger of its one or two device inputs, since the last read
    arrange.inputLevel = [this] (int track)
    {
        // without the session's lock: the recorder's meters are atomics, and only this thread changes the tracks and their inputs
        if (session.renderRunning()) return 0.0f;
        if (! juce::isPositiveAndBelow (track, (int) session.tracks.size())) return 0.0f;
        const auto& t = *session.tracks[(size_t) track];
        float peak = recorder.inputPeak (t.inputLeft);
        if (t.inputRight >= 0) peak = juce::jmax (peak, recorder.inputPeak (t.inputRight));
        return peak;
    };
    addAndMakeVisible (arrange);

    pianoRoll.onClose = [this]
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
        resized();
    };
    pianoRoll.onStructure = [this]
    {
        syncTransport();
        updateTitle();
        updateTransport();
        arrange.refresh();
        if (mixer.isVisible()) mixer.refresh();
        repaint (noteStrip);
    };
    pianoRoll.reportError = [this] (const juce::String& message) { showError (message); };
    addChildComponent (pianoRoll);

    mixer.onOpenPlugin = [this] (int track, int slot) { openEditor (track, slot); };
    mixer.onAddPlugin = [this] (int track, juce::Rectangle<int> anchor)
    {
        if (session.renderRunning())
        {
            showError ("A render is running: wait for it or cancel it first.");
            return;
        }
        if (session.catalog.names().isEmpty())
        {
            juce::PopupMenu menu;
            menu.addItem ("No plugin found: use PLUGINS", false, false, nullptr);
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (mixer.localAreaToGlobal (anchor)));
            return;
        }
        const auto safe = juce::Component::SafePointer<MainComponent> (this);
        openPluginPicker (getLocalArea (&mixer, anchor), [safe, track] (const juce::String& n)
        {
            if (safe == nullptr) return;
            if (safe->session.renderRunning())
            {
                safe->showError ("A render is running: wait for it or cancel it first.");
                return;
            }
            juce::String error;
            bool ok = false;
            if (track == -2)
                ok = safe->editor.addMasterPlugin (n, -1, error);
            else if (juce::isPositiveAndBelow (track, (int) safe->session.tracks.size()))
                ok = safe->editor.addPlugin (track, n, -1, error);
            if (! ok && error.isNotEmpty())
                safe->showError (error);
            safe->requestRefresh();
        });
    };
    mixer.onPluginMenu = [this] (int track, int slot, juce::Rectangle<int> anchor) { showMixerSlotMenu (track, slot, anchor); };
    mixer.onStructure = [this]
    {
        syncTransport();
        updateTitle();
        updateTransport();
        updateMasterFader();
        refreshMasterFxButton();
        arrange.refresh();
        if (pianoRoll.isVisible()) pianoRoll.refresh();
        repaint (noteStrip);
    };
    mixer.reportError = [this] (const juce::String& message) { showError (message); };
    addChildComponent (mixer);

    splitterBar.onDragStart = [this] { dragStartSplitRatio = bodySplitRatio; };
    splitterBar.onDrag = [this] (int deltaY)
    {
        const int avail = juce::jmax (1, bodyArea.getHeight() - 6);
        bodySplitRatio = juce::jlimit (0.20, 0.80, dragStartSplitRatio + (double) deltaY / (double) avail);
        resized();
    };
    addChildComponent (splitterBar);
    addChildComponent (loadingOverlay);

    for (auto* b : { &newButton, &openButton, &libraryButton, &saveButton, &saveAsButton, &addTrackButton, &addMidiButton, &addBusButton, &importButton, &pluginsButton, &renderButton, &exportButton, &audioButton,
                     &rewindButton, &undoButton, &redoButton, &zoomOutButton, &zoomInButton, &zoomFitButton })
        addAndMakeVisible (*b);
    for (auto* b : { &playButton, &recordButton, &loopButton, &metronomeButton, &snapButton, &mixerButton, &punchButton })
    {
        b->setClickingTogglesState (false);   // the session says what state they are in: see updateTransport
        addAndMakeVisible (*b);
    }
    recordButton.lamp = colours::bad;
    punchButton.lamp = colours::bad;      // a punch is a red lamp, as the record is
    addAndMakeVisible (countInButton);
    addAndMakeVisible (guideButton);
    addAndMakeVisible (bpmField);
    addAndMakeVisible (signatureBox);
    addAndMakeVisible (gridBox);
    addAndMakeVisible (deviceLabel);
    deviceLabel.setFont (ui::font (10.5f));
    deviceLabel.setColour (juce::Label::textColourId, colours::dim);
    // the master section: the fader (a drag is one undo step: its Gesture lives from the drag's start to its end), the peak read-out and CLIP
    addAndMakeVisible (masterFader);
    masterFader.setSliderStyle (juce::Slider::LinearHorizontal);
    masterFader.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    masterFader.setRange (-100.0, 12.0, 0.01);     // -100 is silence (-inf); the Editor clamps the same range
    masterFader.setDoubleClickReturnValue (true, 0.0);
    masterFader.setWantsKeyboardFocus (false);
    masterFader.setTooltip (masterTooltip (0.0));
    masterFader.onDragStart = [this] { masterGesture = std::make_unique<Editor::Gesture> (editor, "Master gain"); };
    masterFader.onDragEnd = [this] { masterGesture.reset(); };
    masterFader.onValueChange = [this]
    {
        editor.setMasterDb ((float) masterFader.getValue());
        masterFader.setTooltip (masterTooltip (masterFader.getValue()));
    };
    addAndMakeVisible (masterPeakLabel);
    masterPeakLabel.setFont (ui::font (10.5f));
    masterPeakLabel.setColour (juce::Label::textColourId, colours::dim);
    masterPeakLabel.setJustificationType (juce::Justification::centred);
    masterPeakLabel.setTooltip ("The master's peak over the last 2 seconds, dBFS, read before the output ceiling of the device.");
    addAndMakeVisible (liveLoudnessLabel);
    liveLoudnessLabel.setFont (ui::font (10.5f));
    liveLoudnessLabel.setColour (juce::Label::textColourId, colours::dim);
    liveLoudnessLabel.setJustificationType (juce::Justification::centred);
    liveLoudnessLabel.setTooltip ("Live loudness of the master: momentary (400 ms), short-term (3 s) and integrated since play started (BS.1770, gated)");
    liveLoudnessLabel.setText ("M -inf  S -inf  I -inf LUFS", juce::dontSendNotification);
    addAndMakeVisible (loudnessButton);
    loudnessButton.setClickingTogglesState (false);
    loudnessButton.setWantsKeyboardFocus (false);
    loudnessButton.setTooltip ("Measure the integrated loudness and true peak of the whole mix (renders it offline; nothing is written to your project)");
    loudnessButton.onClick = [this] { measureLoudness(); };
    addAndMakeVisible (masterClipLamp);
    masterClipLamp.setTooltip ("CLIP: lit once the master reaches 0 dBFS (the device's output is held at full scale). Click to clear it.");
    masterClipLamp.onClick = [this] { clearMasterClip(); };
    addAndMakeVisible (masterFxButton);
    masterFxButton.setClickingTogglesState (false);
    masterFxButton.lamp = colours::highlight;
    masterFxButton.setWantsKeyboardFocus (false);
    masterFxButton.setTooltip ("Master bus FX chain");
    masterFxButton.onClick = [this] { showMasterMenu(); };
    // a focused button would take Space and Return for itself: the keys stay with the window
    for (auto* c : std::initializer_list<juce::Component*> { &newButton, &openButton, &libraryButton, &saveButton, &saveAsButton, &addTrackButton, &addMidiButton, &addBusButton, &importButton, &pluginsButton,
                                                             &renderButton, &exportButton, &audioButton, &rewindButton, &undoButton, &redoButton, &zoomOutButton, &zoomInButton,
                                                             &zoomFitButton, &playButton, &recordButton, &loopButton, &metronomeButton, &snapButton, &mixerButton, &guideButton,
                                                             &signatureBox, &gridBox, &punchButton, &countInButton, &loudnessButton })
        c->setWantsKeyboardFocus (false);

    newButton.onClick = [this] { askToDiscard ("Start a new project and lose them?", [this] { newProject(); }); };
    openButton.onClick = [this] { askToDiscard ("Open another project and lose them?", [this] { chooseAndOpen(); }); };
    libraryButton.onClick = [this] { showLibraryMenu(); };
    saveButton.onClick = [this] { saveProject(); };
    saveAsButton.onClick = [this] { saveProjectAs(); };
    addTrackButton.onClick = [this] { addEmptyTrack(); };
    addMidiButton.onClick = [this] { addMidiTrack(); };
    addBusButton.onClick = [this] { addBusTrack(); };
    importButton.onClick = [this] { chooseAndImport(); };
    pluginsButton.onClick = [this] { showPluginsMenu(); };
    renderButton.onClick = [this] { chooseAndRender(); };
    exportButton.onClick = [this] { chooseAndExport(); };
    audioButton.onClick = [this] { showAudioSettings(); };
    rewindButton.onClick = [this] { rewind(); updateTransport(); };
    playButton.onClick = [this] { togglePlay(); updateTransport(); };
    recordButton.onClick = [this] { toggleRecord(); };
    loopButton.onClick = [this] { toggleLoop(); };
    metronomeButton.onClick = [this] { toggleMetronome(); };
    punchButton.onClick = [this] { togglePunch(); };
    countInButton.onClick = [this] { cycleCountIn(); };
    snapButton.onClick = [this] { if (refusedByRender()) return; editor.setSnap (! session.snapOn); updateTransport(); if (pianoRoll.isVisible()) pianoRoll.refresh(); };
    undoButton.onClick = [this] { undoEdit(); };
    redoButton.onClick = [this] { redoEdit(); };
    zoomOutButton.onClick = [this] { zoomBy (1.0 / 1.5); };
    zoomInButton.onClick = [this] { zoomBy (1.5); };
    zoomFitButton.onClick = [this] { arrange.zoomToFit(); arrange.repaint(); };
    mixerButton.onClick = [this] { toggleMixer(); };

    newButton.setTooltip ("Empty the session.");
    openButton.setTooltip ("Open a saved project (.olympus).");
    libraryButton.setTooltip ("Library: the projects you opened last, templates to start a new project from, and snapshots of this project to come back to.");
    saveButton.setTooltip ("Save the project: the tracks, clips, chains, tempo, markers and loop, and every plugin's settings. Cmd+S.");
    addTrackButton.setTooltip ("Add an empty track.");
    addMidiButton.setTooltip ("Add a MIDI track with the built-in synth.");
    addBusButton.setTooltip ("Add a submix / aux bus track.");
    importButton.setTooltip ("Audio files: each one becomes a track with its clip at the playhead. You can also drop them on the window or a lane.");
    pluginsButton.setTooltip ("Where plugins (VST3, and Audio Units on macOS) are looked for, which were found, and a rescan.");
    renderButton.setTooltip ("Write one WAV per audible track, after its clips, chain, fader and pan, and the mix.");
    exportButton.setTooltip ("Export the final mix (mix.wav) without stems or the monitor chain");
    audioButton.setTooltip ("The audio input and output devices, the sample rate and the buffer size.");
    playButton.setTooltip ("Play from the playhead, or stop (Space). While a take runs, this stops it.");
    recordButton.setTooltip ("Record every armed track from the playhead, with playback. Again stops, and the takes go on their tracks (R).");
    rewindButton.setTooltip ("Back to the loop's start when the loop is on, else to the start (Return).");
    loopButton.setTooltip ("Loop the region between the loop markers (L). A loop with no range yet covers the first four bars.");
    metronomeButton.setTooltip ("A click on every beat, a higher one on the bar. Not in the stems. (Undoable.)");
    punchButton.setTooltip ("Punch: a take is recorded from the punch-in to the punch-out and trimmed to that range at the stop (I sets the punch-in, O the punch-out). Needs layered clips. (Undoable.)");
    countInButton.setTooltip ("Clicks before a take: 0, 1 or 2 bars at the tempo of the record point, the click only; the take starts when they end. Saved with the settings.");
    snapButton.setTooltip ("Snap moves and edges to the grid.");
    undoButton.setTooltip ("Undo the last edit (Cmd+Z).");
    redoButton.setTooltip ("Redo (Shift+Cmd+Z).");
    zoomOutButton.setTooltip ("Zoom out (-).");
    zoomInButton.setTooltip ("Zoom in (+).");
    zoomFitButton.setTooltip ("Zoom so the whole session fits.");
    mixerButton.setTooltip ("Show or hide the console Mixer view.");
    bpmField.setTooltip ("The tempo in beats per minute (20 to 300). Type a number and press Return. Right-click the ruler to change the tempo further on; with tempo changes in the project, this field shows the tempo at the playhead.");
    signatureBox.setTooltip ("The time signature of the project. Right-click the ruler to change it from a later bar on.");
    gridBox.setTooltip ("The grid that snap and the lines of the ruler follow.");

    styleField (bpmField);
    bpmField.onReturnKey = [this] { applyBpm(); grabKeyboardFocus(); };
    bpmField.onFocusLost = [this] { applyBpm(); };

    for (int i = 0; i < signatures.size(); ++i)
        signatureBox.addItem (signatures[i], i + 1);
    signatureBox.setColour (juce::ComboBox::textColourId, colours::highlight);
    signatureBox.onChange = [this]
    {
        const int index = signatureBox.getSelectedItemIndex();
        if (! juce::isPositiveAndBelow (index, signatures.size())) return;
        if (session.renderRunning())
        {
            updateTransport();   // the box shows the project's again
            refusedByRender();
            return;
        }
        const auto parts = juce::StringArray::fromTokens (signatures[index], "/", "");
        editor.setSignature (parts[0].getIntValue(), parts[1].getIntValue());
        updateTransport();
        arrange.repaint();
    };
    for (int g = 0; g <= (int) Grid::ThirtySecond; ++g)
        gridBox.addItem (gridName ((Grid) g), g + 1);
    gridBox.onChange = [this]
    {
        const int index = gridBox.getSelectedItemIndex();
        if (session.renderRunning())
        {
            updateTransport();   // the box shows the project's again
            refusedByRender();
            return;
        }
        if (index >= 0) editor.setGrid ((Grid) index);
        updateTransport();
        arrange.repaint();
        if (pianoRoll.isVisible()) pianoRoll.refresh();
    };

    if (opts.audioDevice)
    {
        // the device the user chose last time, else default output-only (0 inputs, 2 outputs) so macOS does not
        // unconditionally open an input/Bluetooth HFP mic or CoreAudio aggregate device until the user selects inputs in Audio Settings.
        diag.file = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Logs/Olympus/diagnostics.log");
        diag.write ("opening the audio device");   // before the open: a start that hangs in CoreAudio still leaves this line
        auto saved = juce::parseXML (settings.audioDeviceState);
        // A saved setup that pairs an input device with a different output device makes CoreAudio combine two devices at start, and that
        // start can wait on the system's audio server for ever (the window never appears, nothing plays, the Audio test is silent: seen with
        // a USB microphone beside a USB speaker). The output opens alone; the input is chosen again in Audio Settings when a take needs it.
        if (saved != nullptr && saved->getStringAttribute ("audioInputDeviceName").isNotEmpty()
            && saved->getStringAttribute ("audioInputDeviceName") != saved->getStringAttribute ("audioOutputDeviceName"))
        {
            diag.write ("device: saved input '" + saved->getStringAttribute ("audioInputDeviceName") + "' differs from output '"
                        + saved->getStringAttribute ("audioOutputDeviceName") + "': opening the output alone");
            saved->setAttribute ("audioInputDeviceName", "");
        }
        const auto error = deviceManager.initialise (0, 2, saved.get(), true);
        // an input device saved without its channels was chosen before choosing one switched them on: they are switched on now; saved channels, none included, stay
        if (saved != nullptr && saved->hasAttribute ("audioDeviceInChans")) lastInputDevice = deviceManager.getAudioDeviceSetup().inputDeviceName;
        switchOnInputs();
        deviceManager.addAudioCallback (&io);
        deviceManager.addChangeListener (this);
        enableMidiInputs();
        deviceManager.addMidiInputDeviceCallback ({}, this);   // the hardware keyboards (handleIncomingMidiMessage)
        if (error.isNotEmpty())
        {
            diag.write ("device error: " + error);
            showError ("The audio device could not be opened: " + error);
        }
        readDevice();
    }
    if (opts.scanPlugins)
    {
        // the last scan is loaded; the folders are read again only when there is none, or when the user asks (PLUGINS > Rescan plugins)
        session.catalog.setUnlicensed (settings.unlicensedPlugins);
        session.catalog.setLibraries (settings.libraries);
        session.catalog.setSuiteOnly (settings.scanSuiteOnly);
        const bool cached = session.catalog.loadCache (Settings::pluginCacheFile (opts.settingsFile));
        if (! cached)
        {
            scanQueued = true;   // the note of an empty scan waits for this scan (notes())
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (this)] { if (safe != nullptr) safe->scanPlugins (false, true); });
        }
    }
    // the checks fill the catalog here, before the monitor chain is read (the app's scan does it above, or after the first scan)
    if (opts.fillCatalog)
        opts.fillCatalog (session.catalog);
    if (! scanQueued)
        loadMonitorChain();
    adoptDeviceRate(); // a session without a rate takes the device's; one with a project at another rate is converted

    addAndMakeVisible (monitorAddButton);
    addAndMakeVisible (monitorBypassButton);
    monitorAddButton.setWantsKeyboardFocus (false);
    monitorBypassButton.setWantsKeyboardFocus (false);
    monitorAddButton.setTooltip ("Add a plugin to the monitor chain, after the others: the headphones hear it. Playback only; not in a render.");
    monitorAddButton.onClick = [this] { showAddMonitorMenu(); };
    monitorBypassButton.setClickingTogglesState (false);
    monitorBypassButton.lamp = colours::good;
    monitorBypassButton.setTooltip ("CORRECTION: the monitor chain is heard. BYPASS: the headphones hear the uncorrected mix. Not saved in the project.");
    monitorBypassButton.onClick = [this] { setMonitorBypassed (! session.monitorBypass); };

    syncTransport();
    updateTransport();
    if (opts.audioDevice)
    {
        diag.file = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Logs/Olympus/diagnostics.log");
        diag.write ("started");
#if JUCE_MAC
        watchdog = std::make_unique<FreezeWatchdog> (diag);
        watchdog->startThread();
#endif
    }
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    stopTimer();
#if JUCE_MAC
    watchdog.reset();
#endif
    cancelPendingUpdate();
    saveMonitorChain();   // the state of a monitor plugin whose window is still open is kept
    // a take still running keeps its files (Record.h: the takes are never deleted); the project is going away with the window
    if (recorder.isRecording())
        recorder.stop();
    session.midiRecorder.stop();
    session.recording = false;
    if (opts.audioDevice)
    {
        deviceManager.removeMidiInputDeviceCallback ({}, this);
        deviceManager.removeChangeListener (this);
        deviceManager.removeAudioCallback (&io);
    }
    if (pickerBox != nullptr)
    {
        pickerBox->exitModalState (0);
        removeChildComponent (pickerBox);
        pickerBox = nullptr;
    }
    audioDialog.reset();
    closeEditors();
    setLookAndFeel (nullptr);
}

void MainComponent::scanPlugins (bool rescan, bool suiteOnlyScan)
{
    if (scanning) return;
    scanQueued = false;
    scanning = true;
    session.catalog.setSuiteOnly (settings.scanSuiteOnly);
    ScanOptions options;
    options.includeSystem = opts.includeSystemPlugins;
    options.rescan = rescan;
    options.suiteOnly = settings.scanSuiteOnly || suiteOnlyScan;
    options.cacheFile = Settings::pluginCacheFile (opts.settingsFile);
    options.deadMansPedal = Settings::scanPedalFile (opts.settingsFile);
    session.catalog.scan (settings.searchPath(), options);
    session.catalog.saveCache (options.cacheFile);
    scanning = false;
    loadMonitorChain();   // the first scan fills the catalog the chain's plugins are made from
    // a project opened before the scan finished, or a chain read before it: their missing plugins get another try now. Adding one is not an
    // undo step (Editor::clearUndo), and the notes and the strip are read again by refreshNow.
    if (session.retryMissing() > 0)
        editor.clearUndo();
    refreshNow();
}

void MainComponent::updateTitle()
{
    const auto title = windowTitle();
    if (title != shownTitle) { shownTitle = title; if (onTitleChanged) onTitleChanged(); }
}

juce::String MainComponent::windowTitle() const { return "Olympus - " + session.name + (session.dirty ? " *" : ""); }

void MainComponent::showError (const juce::String& message) { if (reportError) reportError (message); }

std::vector<ui::Note> MainComponent::notes() const
{
    AdviceDevice advice;
    advice.running = device.running;
    advice.rate = device.running ? device.rate : 0.0;
    advice.inputs = device.inputs;
    advice.roundTripMs = roundTripMs();
    advice.monitorProblem = monitorProblem;
    advice.monitorSkipped = monitorSkipped && ! monitorLoaded;
    advice.projectSkipped = projectSkipped;
    advice.scanning = scanning || scanQueued;
    monitorLatencyMs();   // refreshes the cache with a try-lock (never waits: notes() runs in paint)
    advice.monitorLatencySamples = monitorLatencyCacheSamples;
    const auto rev = session.revision.load (std::memory_order_acquire);
    const bool suiteOnly = session.catalog.suiteOnly();
    const int catalogCount = session.catalog.names().size();
    const bool cacheValid = cachedNotesRevision != 0
        && rev == cachedNotesRevision
        && advice.running == cachedNotesAdvice.running
        && juce::exactlyEqual (advice.rate, cachedNotesAdvice.rate)
        && advice.inputs == cachedNotesAdvice.inputs
        && juce::exactlyEqual (advice.roundTripMs, cachedNotesAdvice.roundTripMs)
        && advice.monitorProblem == cachedNotesAdvice.monitorProblem
        && advice.monitorSkipped == cachedNotesAdvice.monitorSkipped
        && advice.projectSkipped == cachedNotesAdvice.projectSkipped
        && advice.scanning == cachedNotesAdvice.scanning
        && advice.monitorLatencySamples == cachedNotesAdvice.monitorLatencySamples
        && suiteOnly == cachedNotesSuiteOnly
        && catalogCount == cachedNotesCatalogCount;
    if (isPlaying() && cacheValid && ! notesCache.empty())
        return notesCache;
    const juce::ScopedTryLock sl (session.lock);
    if (sl.isLocked() && ! session.renderRunning())
    {
        notesCache = adviceFor (session, advice);
        cachedNotesRevision = rev;
        cachedNotesAdvice = advice;
        cachedNotesSuiteOnly = suiteOnly;
        cachedNotesCatalogCount = catalogCount;
        return notesCache;
    }
    // The lock is busy or a render runs: what was read with the lock last time, even when that is nothing. adviceFor reads the tracks, the
    // clips and the latencies, so it is never called here without the lock (the same rule as monitorLatencyMs above).
    return notesCache;
}

void MainComponent::askToDiscard (const juce::String& action, std::function<void()> proceed)
{
    // NEW, OPEN and Quit wait while a render runs or another dialog is open (the message thread stays free, and no second chooser replaces one)
    if (refuseWhileBusy()) return;
    // a take that runs is placed first: its clips are what would be lost, and the question then sees them as changes
    if (recorder.isRecording())
        stopRecording();
    if (! session.dirty) { proceed(); return; }
    auto answer = Unsaved::discard;
    {
        const DialogBusy busy (dialogOpen);
        answer = askUnsaved ? askUnsaved ("The project has changes that are not saved. " + action) : Unsaved::discard;
    }
    if (answer == Unsaved::cancel) return;
    // the discarded work's autosave is deleted by the action itself, once that action has gone through (NEW, OPEN, Quit)
    if (answer == Unsaved::discard) { proceed(); return; }
    // Save: a project with a file is written here; one without gets the Save As chooser, and goes on only once its file is written
    if (session.projectFile != juce::File())
    {
        if (saveTo (session.projectFile))
            proceed();
        return;
    }
    // the chooser that asked is still inside its callback: the action (it may open another chooser) runs on the next message
    saveProjectAs ([safe = juce::Component::SafePointer<MainComponent> (this), proceed = std::move (proceed)] (bool saved)
    {
        if (safe == nullptr || ! saved) return;
        juce::MessageManager::callAsync ([safe, proceed]
        {
            // not over a take that is still being written: the action would replace the session the take is placed on
            if (safe != nullptr && ! safe->closingTake) proceed();
        });
    });
}

// ---- timer, keys, layout -----------------------------------------------------------------------------------------------------
void MainComponent::timerCallback()
{
    diag.heartbeatMs.store (juce::Time::getMillisecondCounterHiRes());
    if (loadingProject || closingTake)
        return;   // the open's or the take's pump runs this timer too; nothing of the session is read while it is built or closed
    if (++diagTick >= 30)
    {
        diagTick = 0;
        diag.flush ("lockMissed=" + juce::String (session.missedBlocks.load()) + " playing=" + juce::String (isPlaying() ? 1 : 0) + " pos="
                    + juce::String ((double) position() / juce::jmax (1.0, session.sampleRate), 2) + "s " + deviceSummary());
    }
    // A render holds the session's lock for its whole run and writes the plugins: while it runs the timer never waits for the lock (the
    // arrangement tries it) and reads no plugin. The latency flag stays set until the render is over.
    const bool rendering = session.renderRunning();
    // a device start that found a render holding the session's lock: tried again here, where waiting for that lock is allowed again
    if (! rendering && pendingDeviceStart.has_value())
    {
        // a copy: applying it may stop a take, whose pump can put a newer start in pendingDeviceStart
        const auto pending = *pendingDeviceStart;
        applyDeviceStart (pending);
    }
    // The audio copy of the transport is not taken here: every change that moves it calls syncTransport (refreshNow, the loop, the arrangement's
    // edits). A timer that took the session's lock would make the audio callback's try-lock miss a block now and then.
    syncPlayhead();
    arrange.showInputLevels = ! isPlaying() || recorder.isRecording();
    updateRecording();
    automation.tick (position(), isPlaying()); // the automation writer: a no-op while a render runs
    if (mixer.isVisible())
        mixer.tickMeters();
    updateMaster (juce::Time::getMillisecondCounterHiRes());   // the master's meter, peak read-out and CLIP: the only reader of the master's peaks
    updateEngineReport (juce::Time::getMillisecondCounterHiRes());   // the engine report for the server (engine.json), while it plays or records
    // a plugin reported a new latency (its listener only sets a flag): the tracks' delays follow it, and the read-outs below show it
    if (! rendering && session.takeLatencyChange())
    {
        session.updateLatencies();
        syncTransport(); // the end of the audio includes the longest chain's latency: the callback's copy follows it
        repaint (noteStrip);
    }
    arrange.refresh();
    if (rendering)
        return;
    if (pianoRoll.isVisible())
        pianoRoll.refresh();
    if (mixer.isVisible())
        mixer.refresh();
    updateTransport();
    monitorLatencyMs();   // refreshes the cache with a try-lock
    source.monitorDelay = monitorLatencyCacheSamples;
    session.dropRetired();
    // the autosave: every kAutosaveInterval seconds, the project is written beside its file if it has changes (autosaveNow); deferred
    // during playback or recording so disk IO and Session::lock never contend with the audio callback.
    if (! isPlaying() && ! recorder.isRecording()
        && juce::Time::getMillisecondCounterHiRes() - lastAutosaveMs >= kAutosaveInterval * 1000.0)
    {
        lastAutosaveMs = juce::Time::getMillisecondCounterHiRes();
        autosaveNow();
    }
    // A plugin edited in its own window changes the project: notice it by what the plugins would save. Read every 15 ticks while a track
    // plugin window is open, and once more when the last one closes (so an edit made just before the close is not lost). Skipped while
    // playing or recording so getStateInformation and Session::lock do not disturb real-time audio.
    if (! isPlaying() && ! recorder.isRecording())
    {
        const bool closing = ! hasOpenTrackEditor();
        if (! (closing ? lastEditorHash == 0 : (++tick % 15 != 0)))
        {
            const juce::ScopedTryLock sl (session.lock);
            if (sl.isLocked())
            {
                const auto hash = trackPluginStateHash();
                if (lastEditorHash != 0 && hash != lastEditorHash) session.dirty = true;
                lastEditorHash = closing ? 0 : hash;
            }
        }
    }
    if (++externalCheckTick >= 15)
    {
        externalCheckTick = 0;
        checkExternalProjectChange();
    }
}

// The keys. The window owns the transport and the clip keys; the arrangement takes only its selection and nudges (arrows, Escape).
// Keys typed into a text editor never get here (or are ignored by the window).
bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    if (loadingProject || closingTake)
        return true;
    const auto code = key.getKeyCode();
    const auto text = lowerCase (key.getTextCharacter());
    const auto mods = key.getModifiers();
    const bool cmd = mods.isCommandDown(), shift = mods.isShiftDown();
    const auto is = [text, code] (juce::juce_wchar c) { return text == c || lowerCase ((juce::juce_wchar) code) == c; };
    // a text editor (the tempo field, track rename, knob entry) keeps its own keys
    const bool typing = bpmField.hasKeyboardFocus (true)
                        || dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent()) != nullptr;

    if (cmd)
    {
        if (is ('z')) { if (shift) redoEdit(); else undoEdit(); return true; }
        if (is ('s')) { if (shift) saveProjectAs(); else saveProject(); return true; }
        if (is ('o')) { openButton.triggerClick(); return true; }
        if (is ('n')) { newButton.triggerClick(); return true; }
        if (typing) return false;
        if (is ('d')) { arrange.duplicateSelected(); return true; }
        if (is ('c')) { arrange.copySelected(); return true; }
        if (is ('x')) { arrange.cutSelected(); return true; }
        if (is ('v')) { syncPlayhead(); arrange.pasteAtPlayhead(); return true; }
        if (is ('a'))
        {
            if (! pianoRoll.isVisible() || arrange.hasKeyboardFocus (true))
            {
                arrange.selectAll();
                return true;
            }
            return false;
        }
        return false;
    }
    if (typing)
        return false;
    if (code == juce::KeyPress::spaceKey) { togglePlay(); updateTransport(); return true; }
    if (code == juce::KeyPress::returnKey) { rewind(); updateTransport(); return true; }
    if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) { arrange.deleteSelected(); return true; }
    if (code == juce::KeyPress::homeKey) { seek (0); syncPlayhead(); updateTransport(); return true; }
    if (code == juce::KeyPress::endKey) { seek (session.length()); syncPlayhead(); updateTransport(); return true; }
    if (is (',') || is ('.')) { jumpToMarker (is ('.')); syncPlayhead(); updateTransport(); return true; }
    if (is ('r')) { toggleRecord(); return true; }
    if (is ('s')) { syncPlayhead(); arrange.splitAtPlayhead(); return true; }
    if (is ('m')) { syncPlayhead(); arrange.addMarkerAtPlayhead(); return true; }
    if (is ('l')) { toggleLoop(); return true; }
    if (is ('i')) { setPunchEdge (false); return true; }
    if (is ('o')) { setPunchEdge (true); return true; }
    if (is ('+') || is ('=')) { zoomBy (1.5); return true; }
    if (is ('-')) { zoomBy (1.0 / 1.5); return true; }
    return false;
}

void MainComponent::resized()
{
    loadingOverlay.setBounds (getLocalBounds());
    auto r = getLocalBounds();
    const int w = r.getWidth();
    const int rowA = 12, rowB = 46, h = 26, hb = 30, hc = 28;

    // row A: the project and the tracks, the audio devices
    int x = 290;
    for (auto* b : { &newButton, &openButton, &libraryButton, &saveButton, &saveAsButton })
    {
        const int bw = b == &saveAsButton ? 60 : b == &libraryButton ? 40 : 54;
        b->setBounds (x, rowA, bw, h);
        x += bw + 4;
    }
    x += 6;
    addTrackButton.setBounds (x, rowA, 74, h);
    x += 78;
    addMidiButton.setBounds (x, rowA, 62, h);
    x += 66;
    addBusButton.setBounds (x, rowA, 58, h);
    x += 62;
    importButton.setBounds (x, rowA, 82, h);
    x += 86;
    pluginsButton.setBounds (x, rowA, 66, h);
    x += 70;
    renderButton.setBounds (x, rowA, 88, h);
    x += 92;
    exportButton.setBounds (x, rowA, 68, h);
    x += 72;
    audioButton.setBounds (x, rowA, 68, h);
    guideButton.setBounds (w - kMargin - 70, rowA, 70, h);

    // row B: the transport, then the zoom. It ends at 1258 px, inside the 1280 px design width (the nameplate ends at 266).
    x = 280;
    rewindButton.setBounds (x, rowB, 34, hb);       x += 40;
    playButton.setBounds (x, rowB, 66, hb);         x += 70;
    recordButton.setBounds (x, rowB, 60, hb);       x += 64;
    loopButton.setBounds (x, rowB, 60, hb);         x += 64;
    metronomeButton.setBounds (x, rowB, 56, hb);    x += 58;
    countInButton.setBounds (x, rowB, 72, hb);      x += 76;
    punchButton.setBounds (x, rowB, 60, hb);        x += 64;
    bpmField.setBounds (x, rowB, 60, hb);           x += 66;
    signatureBox.setBounds (x, rowB, 62, hb);       x += 66;
    snapButton.setBounds (x, rowB, 52, hb);         x += 56;
    gridBox.setBounds (x, rowB, 76, hb);            x += 82;
    undoButton.setBounds (x, rowB, 50, hb);         x += 54;
    redoButton.setBounds (x, rowB, 50, hb);         x += 54;
    zoomOutButton.setBounds (x, rowB, 28, hb);      x += 32;
    zoomInButton.setBounds (x, rowB, 28, hb);       x += 32;
    zoomFitButton.setBounds (x, rowB, 40, hb);      x += 44;
    mixerButton.setBounds (x, rowB, 56, hb);

    // row C: the device's summary, the take's time or the track count, and the position
    positionBox = { w - kMargin - 184, kRowC, 184, hc };
    // the live loudness read-out follows the master section; the device line starts after it
    liveLoudnessLabel.setBounds (380, kRowC, 232, hc);
    deviceLabel.setBounds (618, kRowC, juce::jmax (120, positionBox.getX() - 154 - 618), hc);
    // the master section, in row C left of the device line (x 16 to 372): MASTER (painted), the fader, the stereo meter's two bars, the peak
    // read-out, the LUFS button, the CLIP lamp and the FX button
    masterFader.setBounds (68, kRowC + 6, 80, 16);
    masterBarLeft = { 152.0f, (float) kRowC + 4.0f, 36.0f, 9.0f };
    masterBarRight = { 152.0f, (float) kRowC + 15.0f, 36.0f, 9.0f };
    masterPeakLabel.setBounds (192, kRowC, 46, hc);
    loudnessButton.setBounds (242, kRowC + 2, 36, hc - 4);
    masterClipLamp.setBounds (282, kRowC, 42, hc);
    masterFxButton.setBounds (326, kRowC + 2, 46, hc - 4);

    noteStrip = { kMargin, r.getHeight() - kMargin - ui::kNoteStripHeight, w - 2 * kMargin, ui::kNoteStripHeight };
    bodyArea = { kMargin, kBodyTop, w - 2 * kMargin, noteStrip.getY() - 10 - kBodyTop };
    if (pianoRoll.isVisible() || mixer.isVisible())
    {
        const int gap = 6;
        const int avail = juce::jmax (0, bodyArea.getHeight() - gap);
        const int arrangeH = juce::roundToInt (avail * bodySplitRatio);
        arrange.setBounds (bodyArea.withHeight (arrangeH));
        splitterBar.setBounds (bodyArea.getX(), arrange.getBottom(), bodyArea.getWidth(), gap);
        splitterBar.setVisible (true);
        const auto bottomBounds = juce::Rectangle<int> (bodyArea.getX(), arrange.getBottom() + gap,
                                                        bodyArea.getWidth(), juce::jmax (0, bodyArea.getBottom() - (arrange.getBottom() + gap)));
        if (pianoRoll.isVisible())
            pianoRoll.setBounds (bottomBounds);
        else
            mixer.setBounds (bottomBounds);
    }
    else
    {
        splitterBar.setVisible (false);
        arrange.setBounds (bodyArea);
    }

    // the MONITOR strip: the label on the left, the chain's plugins, '+', the chain's latency and the CORRECTION switch on the right
    monitorStrip = { kMargin, kMonitorTop, w - 2 * kMargin, kMonitorHeight };
    monitorBypassButton.setBounds (monitorStrip.getRight() - 176, monitorStrip.getY(), 176, kMonitorHeight);
    monitorAddButton.setBounds (monitorPlusX (monitorStrip), monitorStrip.getY(), 28, kMonitorHeight);
    const int first = monitorStrip.getX() + 96, last = monitorPlusX (monitorStrip) - 8;
    const int n = monitorButtons.size(), gap = 6;
    const int each = n > 0 ? juce::jlimit (64, 160, (last - first - gap * (n - 1)) / n) : 0;
    for (int i = 0; i < n; ++i)
        monitorButtons[i]->setBounds (first + i * (each + gap), monitorStrip.getY(), each, kMonitorHeight);
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    const auto clip = g.getClipBounds();
    if (clip.intersects (juce::Rectangle<int> (0, 0, getWidth(), kHeaderHeight)))
        ui::hw::drawHeaderPlate (g, juce::Rectangle<float> (0.0f, 0.0f, (float) getWidth(), (float) kHeaderHeight - 6.0f));
    if (clip.intersects (juce::Rectangle<int> (kMargin, 8, 250, 66)))
        ui::hw::drawNameplate (g, { kMargin, 8, 250, 66 }, "Olympus", "Studio", "Pantheon plugins", ! session.tracks.empty(), 24.0f);

    // the position read-out, on glass
    if (clip.intersects (positionBox))
    {
        ui::hw::drawGlass (g, positionBox.toFloat(), 3.0f, colours::highlight);
        g.setColour (colours::highlight);
        g.setFont (ui::lcdFont (14.0f));
        g.drawText (positionText (session, position()), positionBox.reduced (8, 0), juce::Justification::centredRight);
        ui::hw::drawGlassOverlay (g, positionBox.toFloat(), 3.0f, false);
    }

    // beside the position: the time of the take in progress in red, else the track count and the sample rate
    const juce::Rectangle<int> readoutArea { positionBox.getX() - 148, kRowC, 140, 28 };
    if (clip.intersects (readoutArea))
    {
        juce::String readout;
        juce::Colour colour = colours::dim;
        if (recorder.isRecording())
        {
            readout = "REC  " + timeText ((juce::int64) recorder.framesRecorded(), device.rate);
            colour = colours::bad;
        }
        else
        {
            readout = juce::String ((int) session.tracks.size()) + (session.tracks.size() == 1 ? " track" : " tracks")
                      + (session.sampleRate > 0.0 ? "  " + juce::String (session.sampleRate / 1000.0, 1) + " kHz" : juce::String());
        }
        ui::hw::drawLabel (g, readout, readoutArea, juce::Justification::centredRight, colour, 10.5f);
    }
    // the MONITOR strip: its label, a hint while the chain is empty, and the chain's latency beside the CORRECTION switch
    if (clip.intersects (monitorStrip))
    {
        ui::hw::drawLabel (g, "MONITOR", { monitorStrip.getX(), monitorStrip.getY(), 90, monitorStrip.getHeight() }, juce::Justification::centredLeft, colours::dim, 10.5f);
        if (monitorButtons.isEmpty())
            ui::hw::drawLabel (g, "no plugin: the headphones hear the mix as it is", { monitorStrip.getX() + 96, monitorStrip.getY(), 400, monitorStrip.getHeight() },
                               juce::Justification::centredLeft, colours::dim, 10.0f);
        ui::hw::drawLabel (g, "latency " + juce::String (monitorLatencyMs(), 1) + " ms", monitorLatencyArea (monitorStrip), juce::Justification::centredRight,
                           colours::dim, 10.0f);
    }
    // the master section: its label, and the stereo meter's bars (the track meter's ballistics and colours, on the kit's slot)
    const juce::Rectangle<int> masterLabelArea { kMargin, kRowC, 50, 28 };
    if (clip.intersects (masterLabelArea))
        ui::hw::drawLabel (g, "MASTER", masterLabelArea, juce::Justification::centredLeft, colours::dim, 10.5f);
    if (clip.intersects (masterBarLeft.getUnion (masterBarRight).expanded (2.0f, 2.0f).toNearestInt()))
    {
        for (const auto* bar : { &masterBarLeft, &masterBarRight })
        {
            g.setColour (colours::panelEdge);
            g.fillRoundedRectangle (bar->expanded (0.0f, 1.0f), 2.0f);
        }
        paintLevelBar (g, masterBarLeft, masterLeft);
        paintLevelBar (g, masterBarRight, masterRight);
    }
    if (clip.intersects (noteStrip))
        ui::drawNoteStrip (g, noteStrip, notes());
}
} // namespace olympus::gui
