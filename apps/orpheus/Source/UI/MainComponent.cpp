// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The window: files, panels, keys and the analysis thread.

#include "MainComponent.h"

namespace orpheus::gui
{
// ---- background analysis -------------------------------------------------------------------------------------------------
struct MainComponent::Job : public juce::Thread
{
    Job (MainComponent& o, std::vector<float> samples, double rate, int id, int voiceRange)
        : juce::Thread ("Orpheus analysis"), owner (o), mono (std::move (samples)), sampleRate (rate), serial (id), range (voiceRange) {}
    ~Job() override { stopThread (20000); }

    void run() override
    {
        auto result = std::make_shared<Session::Analysis> (Session::analyse (mono, sampleRate, [this] (float p)
                                                                              {
                                                                                  progress.store (p);
                                                                                  return ! threadShouldExit();
                                                                              }, range));
        if (threadShouldExit())
            return;
        // identified by a number, not by address: a newer job can be allocated where this one was
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (&owner), result, id = serial]
                                         {
                                             if (safe != nullptr && safe->job != nullptr && safe->job->serial == id)
                                                 safe->analysisDone (std::move (*result));
                                         });
    }

    MainComponent& owner;
    std::vector<float> mono;
    double sampleRate;
    int serial, range;
    std::atomic<float> progress { 0.0f };
};

namespace
{
const juce::String kAudioOnly { "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.m4a;*.ogg;*.caf" };
const juce::String kAudioWildcard = kAudioOnly + ";*.orpheus";

void styleToggle (juce::TextButton& b)
{
    b.setClickingTogglesState (true);
}
} // namespace

MainComponent::MainComponent (bool withAudioDevice)
{
    locateAudio = [this] (const juce::File& missing, std::function<void (const juce::File&)> found) { chooseAudioOf (missing, std::move (found)); };
    askWhere = [this] (const juce::String& title, const juce::File& start, const juce::String& wildcard, std::function<void (const juce::File&)> done)
    {
        chooser = std::make_unique<juce::FileChooser> (title, start, wildcard);
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                              [done = std::move (done)] (const juce::FileChooser& fc) { done (fc.getResult()); });
    };
    setLookAndFeel (&look);
    setWantsKeyboardFocus (true);

    addAndMakeVisible (roll);
    addAndMakeVisible (navigator);
    for (auto* b : { &zoomOutButton, &zoomInButton, &fitButton, &zoomSelButton })
        addAndMakeVisible (*b);
    roll.onSelectionChanged = [this] { refreshInspector(); updateLoop(); };
    roll.onEdited = [this] { refreshInspector(); };
    roll.onSeek = [this] (juce::int64 s) { seek (s); };
    roll.onKeptDetected = [this] { say ("Only notes you added yourself are removed. Backspace resets a note."); };
    roll.onNothingToAdd = [this] { say ("No pitch can be found here: nothing was added."); };

    for (auto* b : { &openButton, &saveButton, &saveAsButton, &exportButton, &undoButton, &redoButton, &playButton, &rewindButton, &loopButton, &originalButton, &snapButton, &correctAllButton,
                     &detectKeyButton, &detectTuneButton, &resetAllButton, &snapNoteButton, &straightenButton, &splitButton, &mergeButton, &resetNoteButton,
                     &reanalyseButton, &copyButton, &pasteButton, &selectOffButton })
        addAndMakeVisible (*b);
    addAndMakeVisible (offBox);
    addAndMakeVisible (rangeBox);
    addAndMakeVisible (guideButton);

    styleToggle (loopButton);
    styleToggle (originalButton);
    styleToggle (snapButton);
    snapButton.setToggleState (true, juce::dontSendNotification);

    openButton.setTooltip ("Open an audio file, or a saved project (Cmd/Ctrl+O), or one of the last ones. You can also drop a file on the window.");
    saveButton.setTooltip ("Save the edit to its project (Cmd/Ctrl+S); the first time it asks where. The audio itself is not copied.");
    saveAsButton.setTooltip ("Save the edit as a new project file (Shift+Cmd/Ctrl+S).");
    exportButton.setTooltip ("Write the corrected audio as a 24-bit WAV (Cmd/Ctrl+E).");
    undoButton.setTooltip ("Undo (Cmd/Ctrl+Z)");
    redoButton.setTooltip ("Redo (Shift+Cmd/Ctrl+Z)");
    playButton.setTooltip ("Play / stop (Space)");
    rewindButton.setTooltip ("Back to the start (Home)");
    loopButton.setTooltip ("Loop the selected notes, or the whole recording if none are selected (L)");
    originalButton.setTooltip ("Hear the recording as it was sung, at the same place (Tab). Lit = original.");
    snapButton.setTooltip ("Dragging a note moves it from note to note of the scale. Off: free. (Hold Alt while dragging for the opposite; Shift for fine steps.)");

    zoomOutButton.setTooltip ("Zoom out in time (-). Drag the edges of the window in the bar on the left to zoom as well.");
    zoomInButton.setTooltip ("Zoom in in time (+)");
    fitButton.setTooltip ("Show the first part of the recording at a readable size (F)");
    zoomSelButton.setTooltip ("Zoom to the selected notes, in time and in pitch (Z)");
    zoomOutButton.onClick = [this] { roll.zoomTime (1.0 / 1.5, roll.getWidth() * 0.5); };
    zoomInButton.onClick = [this] { roll.zoomTime (1.5, roll.getWidth() * 0.5); };
    fitButton.onClick = [this] { roll.fitToSession(); };
    zoomSelButton.onClick = [this] { roll.zoomToSelection(); };
    openButton.onClick = [this] { showOpenMenu(); };
    saveButton.onClick = [this] { save(); };
    saveAsButton.onClick = [this] { saveAs(); };
    exportButton.onClick = [this] { chooseAndExport(); };
    undoButton.onClick = [this] { undo(); };
    redoButton.onClick = [this] { redo(); };
    playButton.onClick = [this] { togglePlay(); };
    rewindButton.onClick = [this] { seek (0); };
    loopButton.onClick = [this] { updateLoop(); };
    originalButton.onClick = [this] { playback.corrected.store (! originalButton.getToggleState()); };
    snapButton.onClick = [this] { roll.snapToScale = snapButton.getToggleState(); };

    // ---- scale panel --------------------------------------------------------------------------------------------------
    for (int i = 0; i < 12; ++i)
        keyBox.addItem (kNoteNames[i], i + 1);
    for (int i = 0; i < kNumScales; ++i)
        scaleBox.addItem (kScales[i].name, i + 1);
    addAndMakeVisible (keyBox);
    addAndMakeVisible (scaleBox);
    keyBox.setTooltip ("The key: the root note of the scale the notes are pulled to.");
    scaleBox.setTooltip ("The scale. Chromatic lets every semitone through: it tunes each note to the nearest one.");
    keyBox.onChange = [this]
    {
        session.pushUndo();
        session.key.root = keyBox.getSelectedId() - 1;
        ++session.version;
        roll.repaint();
    };
    scaleBox.onChange = [this]
    {
        session.pushUndo();
        session.key.scale = scaleBox.getSelectedId() - 1;
        keyBox.setEnabled (session.key.scale != kChromatic);
        ++session.version;
        roll.repaint();
    };

    for (int i = 0; i < kNumVoiceRanges; ++i)
        rangeBox.addItem (juce::String ("Voice: ") + kVoiceRangeNames[i], i + 1);
    rangeBox.setTooltip ("Which voices the pitch tracker looks for. Wide 65-1100 Hz; Low 65-400 (bass, baritone); Mid 100-700 (most singers); High 200-1100 (soprano). "
                         "A narrower range cannot jump an octave to a pitch outside it. It is used the next time the notes are found: RE-ANALYSE.");
    rangeBox.onChange = [this]
    {
        session.voiceRange = rangeBox.getSelectedId() - 1;
        if (session.isAnalysed() && session.voiceRange != session.analysedRange)
            say ("Press RE-ANALYSE to find the notes again with this range");
    };
    reanalyseButton.setTooltip ("Find the notes again with the chosen voice range. Every edit is taken back.");
    reanalyseButton.onClick = [this] { reanalyse(); };

    for (auto* k : { &tuningKnob, &glideKnob, &amountKnob, &correctKnob, &shiftKnob, &driftKnob, &vibratoKnob, &formantKnob, &gainKnob, &transitionKnob })
        addAndMakeVisible (*k);

    setupKnob (tuningKnob, "Tuning A4", kMinA4Hz, kMaxA4Hz, 0.1, 440.0, " Hz", 1, "The reference pitch of the song. Detect A4 reads it from the notes (a song recorded at 432 Hz, or a singer who is flat all the way through).");
    tuningKnob.onGestureStart = [this] { endKnobMove(); };
    tuningKnob.onGestureEnd = [this] { endKnobMove(); };
    tuningKnob.onChange = [this] (double v) { session.holdUndo(); session.key.a4Hz = v; ++session.version; roll.repaint(); };

    setupKnob (glideKnob, "Glide", 0.0, 120.0, 1.0, 30.0, " ms", 0, "How long two neighbouring notes take to slide into each other when they are moved by different amounts. 0 = a step.");
    glideKnob.onGestureStart = [this] { endKnobMove(); glidePending = false; };
    glideKnob.onChange = [this] (double v) { session.holdUndo(); session.glideMs = v; glidePending = true; };
    glideKnob.onGestureEnd = [this]
    {
        if (glidePending)
            session.changedAll();
        glidePending = false;
        endKnobMove();
        roll.repaint();
    };

    setupKnob (amountKnob, "Amount", 0.0, 100.0, 1.0, 100.0, " %", 0,
               "How far Correct all pulls every note towards the scale. 100 = onto the note, 50 = halfway. Right after Correct all, moving it applies "
               "Correct all again at the new amount (one undo step per move) until a note is edited by hand.");
    // While the last Correct all is live, AMOUNT re-applies it from the notes before it. The state before a drag is taken on its first change, so the
    // whole drag is one undo step (a typed value is a gesture too, from ValueKnob).
    amountKnob.onGestureStart = [this] { endKnobMove(); };
    amountKnob.onChange = [this] (double v)
    {
        correctAmount = v;
        if (! session.correctLive())
            return;
        session.holdUndo();
        session.recorrect ((float) (v / 100.0));
        refreshInspector();
        roll.repaint();
    };
    amountKnob.onGestureEnd = [this]
    {
        endKnobMove();
        refreshInspector();
        roll.repaint();
    };

    correctAllButton.setTooltip ("Pull every note towards the scale by AMOUNT. What was done to individual notes is kept.");
    detectKeyButton.setTooltip ("Find the key of the melody and set KEY and SCALE (major or its relative minor).");
    detectTuneButton.setTooltip ("Find the reference pitch the notes are tuned to and set TUNING A4.");
    resetAllButton.setTooltip ("Take every correction back.");
    correctAllButton.onClick = [this]
    {
        if (! session.isAnalysed())
            return;
        session.correct ((float) (correctAmount / 100.0));
        roll.pruneSelection();
        refreshInspector();
        roll.repaint();
    };
    resetAllButton.onClick = [this]
    {
        if (! session.isAnalysed())
            return;
        session.resetNotes();
        refreshInspector();
        roll.repaint();
    };
    detectKeyButton.onClick = [this]
    {
        if (! session.isAnalysed())
            return;
        const auto guess = detectKeyAuto (session.notes);
        session.pushUndo();
        session.key.root = guess.root;
        session.key.scale = guess.minor ? kMinor : kMajor;
        ++session.version;
        refreshScalePanel();
        say (juce::String ("Key: ") + kNoteNames[guess.root] + (guess.minor ? " minor" : " major") + "  (match " + numberText (guess.score * 100.0) + " %)");
        roll.repaint();
    };
    detectTuneButton.onClick = [this]
    {
        if (! session.isAnalysed())
            return;
        const auto tuning = detectTuning (session.notes);
        if (tuning.strength < kTuningStrengthNeeded)
        {
            say ("No clear reference: the notes are each off in their own way (" + numberText (tuning.strength * 100.0) + " %)");
            return;
        }
        session.pushUndo();
        session.key.a4Hz = std::round (tuning.a4Hz * 10.0) / 10.0;
        ++session.version;
        refreshScalePanel();
        say ("Reference " + numberText (session.key.a4Hz, 1) + " Hz  (" + numberText (tuning.strength * 100.0) + " % sure)");
        roll.repaint();
    };

    // ---- note panel ---------------------------------------------------------------------------------------------------
    setupKnob (correctKnob, "Correct", 0.0, 100.0, 1.0, 100.0, " %", 0, "How far the selected notes are pulled to the nearest note of the scale.");
    setupKnob (shiftKnob, "Shift", -1200.0, 1200.0, 1.0, 0.0, " ct", 0, "Where the note is, in cents from where it was sung. Type an exact value; 100 cents = one semitone. \"+2st\" works too.");
    setupKnob (driftKnob, "Drift", 0.0, 100.0, 1.0, 0.0, " %", 0, "Removes the slow wander of the pitch inside the note (a note that sags or creeps), keeping the vibrato.");
    setupKnob (vibratoKnob, "Vibrato", 0.0, 200.0, 1.0, 100.0, " %", 0, "The fast modulation: 0 = flat, 100 = as sung, 200 = twice as deep.");
    setupKnob (formantKnob, "Formant", -12.0, 12.0, 0.1, 0.0, " st", 1, "Moves the character of the voice (the vowel colour) without moving the pitch.");
    setupKnob (gainKnob, "Gain", -12.0, 12.0, 0.1, 0.0, " dB", 1, "The level of the selected notes.");
    setupKnob (transitionKnob, "Transition", 0.0, 100.0, 1.0, 0.0, " %", 0,
               "How much of the sung pitch comes back in around the start of the selected notes, 40 ms each side (the end of the note before too, if the voice goes on), so a slide into the note is kept. 0 = the glide alone (as before); "
               "100 = the sung pitch at the start, the corrected pitch from 40 ms on. A design recipe: check it by ear.");
    shiftKnob.setup ("Shift", -1200.0, 1200.0, 1.0, 0.0, [] (double v) { return (v > 0.5 ? "+" : "") + numberText (v) + " ct"; },
                     [] (const juce::String& t) -> double
                     {
                         const double v = t.upToFirstOccurrenceOf (" ", false, false).retainCharacters ("+-.0123456789").getDoubleValue();
                         return t.containsIgnoreCase ("st") && ! t.containsIgnoreCase ("ct") ? v * 100.0 : v;
                     },
                     "Where the note is, in cents from where it was sung. Type an exact value; 100 cents = one semitone. \"+2st\" works too.");

    for (auto* k : { &correctKnob, &shiftKnob, &driftKnob, &vibratoKnob, &formantKnob, &gainKnob, &transitionKnob })
    {
        k->onGestureStart = [this] { endKnobMove(); };
        k->onGestureEnd = [this] { endKnobMove(); };
    }

    correctKnob.onChange = [this] (double v) { session.holdUndo(); applyToSelection ([&, v] (Note& n) { edit::snap (n, session.key, (float) (v / 100.0)); }); };
    shiftKnob.onChange = [this] (double v) { session.holdUndo(); applyToSelection ([v] (Note& n) { n.target = n.centre + (float) (v / 100.0); }); };
    driftKnob.onChange = [this] (double v) { session.holdUndo(); applyToSelection ([v] (Note& n) { n.drift = (float) (v / 100.0); }); };
    vibratoKnob.onChange = [this] (double v) { session.holdUndo(); applyToSelection ([v] (Note& n) { n.vibrato = (float) (v / 100.0); }); };
    formantKnob.onChange = [this] (double v) { session.holdUndo(); applyToSelection ([v] (Note& n) { n.formant = (float) v; }); };
    gainKnob.onChange = [this] (double v) { session.holdUndo(); applyToSelection ([v] (Note& n) { n.gainDb = (float) v; }); };
    transitionKnob.onChange = [this] (double v) { session.holdUndo(); applyToSelection ([v] (Note& n) { n.transition = (float) (v / 100.0); }); };

    snapNoteButton.setTooltip ("Snap the selected notes onto the scale (Enter)");
    straightenButton.setTooltip ("Remove drift and vibrato from the selected notes");
    splitButton.setTooltip ("Cut the selected note in two at the playhead, or at the pointer if it is over the note (S)");
    mergeButton.setTooltip ("Join the selected note with the next one, or the selected notes into one (M)");
    resetNoteButton.setTooltip ("Take back everything done to the selected notes (Backspace). Shift+Backspace removes a note you added yourself");
    snapNoteButton.onClick = [this] { roll.snapSelected(); };
    straightenButton.onClick = [this] { roll.straightenSelected(); };
    resetNoteButton.onClick = [this] { roll.resetSelected(); };
    splitButton.onClick = [this] { juce::int64 a, b; if (roll.selectionSpan (a, b)) { const auto at = playback.position(); roll.splitAtSample (at > a && at < b ? at : (a + b) / 2); } };
    mergeButton.onClick = [this] { roll.mergeSelected(); };

    copyButton.setTooltip ("Copy the settings of the selected note: shift, drift, vibrato, formant, gain and transition (Cmd/Ctrl+C)");
    pasteButton.setTooltip ("Put the copied settings on the selected notes (Cmd/Ctrl+V). The shift is the same distance from each note's own pitch.");
    copyButton.onClick = [this] { copySettings(); };
    pasteButton.onClick = [this] { pasteSettings(); };
    for (const int cents : { 5, 10, 15, 25, 50 })
        offBox.addItem (juce::String (cents) + " ct", cents);
    offBox.setSelectedId (15, juce::dontSendNotification);
    offBox.setTooltip ("How far from the nearest note of the scale counts as out of tune.");
    selectOffButton.setTooltip ("Select the notes whose pitch, as it is now, is more than this far from the nearest note of the scale (the orange and red ones).");
    selectOffButton.onClick = [this]
    {
        const double limit = offBox.getSelectedId();
        const int found = roll.selectOffScale (limit);
        say (found > 0 ? juce::String (found) + (found == 1 ? " note is" : " notes are") + " off by more than " + numberText (limit) + " ct"
                       : "No note is off by more than " + numberText (limit) + " ct");
    };

    // ---- files ---------------------------------------------------------------------------------------------------------
    ask = [this] (const juce::String& message, const juce::String& okText, std::function<void()> onOk)
    {
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, "Orpheus", message, okText, "Cancel", this,
                                            juce::ModalCallbackFunction::create ([onOk] (int result)
                                                                                 {
                                                                                     if (result != 0 && onOk)
                                                                                         onOk();
                                                                                 }));
    };

    // ---- audio --------------------------------------------------------------------------------------------------------
    if (withAudioDevice)
    {
        recent = RecentFiles (RecentFiles::defaultStore()); // the tests and the snapshot keep the list in memory only
        audioError = deviceManager.initialise (0, 2, nullptr, true);
        audioOn = audioError.isEmpty();
        if (audioOn)
        {
            player.setSource (&transport);
            deviceManager.addAudioCallback (&player);
        }
    }

    refreshInspector();
    refreshScalePanel();
    startTimerHz (30);
    setSize (kDesignWidth, kDesignHeight);
}

MainComponent::~MainComponent()
{
    stopTimer();
    job.reset();
    if (audioOn)
    {
        deviceManager.removeAudioCallback (&player);
        player.setSource (nullptr);
    }
    transport.setSource (nullptr);
    setLookAndFeel (nullptr);
}

void MainComponent::setupKnob (ui::ValueKnob& knob, const juce::String& caption, double lo, double hi, double step, double reset, const juce::String& suffix, int decimals,
                               const juce::String& tooltip)
{
    knob.setup (caption, lo, hi, step, reset, [suffix, decimals] (double v) { return numberText (v, decimals) + suffix; },
                [] (const juce::String& t) -> double { return t.retainCharacters ("+-.0123456789").getDoubleValue(); }, tooltip);
}

// ---- files ------------------------------------------------------------------------------------------------------------------
void MainComponent::loadFile (const juce::File& f)
{
    askToDiscard ("Open " + f.getFileName() + " and lose them?", [this, f] { openNow (f); });
}

void MainComponent::chooseAudioOf (const juce::File& missing, std::function<void (const juce::File&)> found)
{
    ask ("The audio of this project is not where it was:\n" + missing.getFullPathName() + "\nShow where it is now?", "Locate...",
         [this, missing, found = std::move (found)]
         {
             chooser = std::make_unique<juce::FileChooser> ("Where is " + missing.getFileName() + " now?", missing, kAudioOnly);
             chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                   [found] (const juce::FileChooser& fc)
                                   {
                                       if (fc.getResult().existsAsFile())
                                           found (fc.getResult());
                                   });
         });
}

void MainComponent::reopenLast()
{
    if (const auto f = recent.last(); f != juce::File())
        openNow (f);
}

// Everything that can fail is done before the open recording is touched: a bad file dropped on the window, or a project for another take,
// must not cancel the analysis that is running or stop the playback.
void MainComponent::openNow (const juce::File& f, const juce::File& located)
{
    juce::File audio = f;
    std::unique_ptr<juce::XmlElement> project;
    const bool isProject = f.hasFileExtension ("orpheus");
    if (isProject)
    {
        project = juce::XmlDocument::parse (f);
        if (project == nullptr || ! project->hasTagName ("Orpheus"))
        {
            showError (f.getFileName() + " is not an Orpheus project.");
            return;
        }
        audio = located != juce::File() ? located : Session::sourceOf (*project, f);
        if (! audio.existsAsFile())
        {
            // The answer comes later: one for a window that has opened something else since, or has edits it did not have, must not take that away.
            locateAudio (audio, [safe = juce::Component::SafePointer<MainComponent> (this), f, serial = analysisSerial, dirty = session.dirty()] (const juce::File& found)
            {
                if (safe == nullptr || safe->analysisSerial != serial)
                    return;
                if (dirty)
                    safe->openNow (f, found); // these edits the user has given up already
                else
                    safe->askToDiscard ("Open " + f.getFileName() + " and lose them?", [safe, f, found] { if (safe != nullptr) safe->openNow (f, found); });
            });
            return;
        }
    }
    juce::AudioBuffer<float> samples;
    double rate = 0.0;
    juce::String error;
    if (! Session::read (audio, samples, rate, error))
    {
        showError (error);
        return;
    }
    if (isProject)
    {
        const auto fingerprint = project->getStringAttribute ("fingerprint");
        // A file the user pointed out is judged before it takes the place of the open recording, so for a project from before the fingerprint by its length.
        const bool otherLength = located != juce::File() && project->getIntAttribute ("frames") != PitchAnalyzer::framesIn (samples.getNumSamples(), rate);
        if (otherLength || (fingerprint.isNotEmpty() && fingerprint != Session::fingerprintOf (Session::mixDown (samples))))
        {
            showError (f.getFileName() + " was made for a different recording than\n" + audio.getFullPathName() + "\n(the audio is not the same any more). Nothing was opened.");
            return;
        }
        session.voiceRange = juce::jlimit (0, kNumVoiceRanges - 1, project->getIntAttribute ("range"));
    }
    job.reset();
    transport.stop();
    session.adoptAudio (std::move (samples), rate, audio);
    pendingProject = std::move (project);
    reanalysing = false;
    relocated = isProject && located != juce::File();
    projectFile = isProject ? f : juce::File();
    recent.add (f);
    copied.reset();
    if (audioOn)
        transport.setSource (&playback, 0, nullptr, session.sampleRate);
    playback.setNextReadPosition (0);
    roll.clearSelection();
    refreshScalePanel();
    startAnalysis();
    updateTitle();
}

void MainComponent::startAnalysis()
{
    roll.overlayText = "Analysing " + session.file.getFileName();
    roll.overlayProgress = 0.0f;
    job = std::make_unique<Job> (*this, session.mono, session.sampleRate, ++analysisSerial, session.voiceRange);
    job->startThread();
    refreshInspector();
    roll.repaint();
}

void MainComponent::analysisDone (Session::Analysis&& result)
{
    job.reset();
    if (result.contour.numFrames() == 0)
    {
        roll.overlayText = "Could not analyse this audio";
        roll.overlayProgress = -1.0f;
        refreshInspector();
        return;
    }
    session.adopt (std::move (result));
    if (pendingProject != nullptr)
    {
        if (! session.applyXml (*pendingProject))
        {
            projectFile = juce::File(); // Save must ask where: the refused project still holds the edits that could not be shown
            updateTitle();
            showError ("This project does not belong to that recording. The audio was opened without it.");
        }
        else if (relocated)
            session.markUnsaved(); // the project on disk still names the old place
        relocated = false;
        pendingProject.reset();
    }
    else if (reanalysing && projectFile != juce::File())
        session.markUnsaved(); // the project on disk has the old notes: the new ones are a change to it
    reanalysing = false;
    roll.overlayText = {};
    roll.overlayProgress = -1.0f;
    roll.fitToSession();
    refreshScalePanel();
    refreshInspector();
    updateLoop();
    updateTitle();
    repaint();
}

void MainComponent::analyseNow()
{
    job.reset();
    session.adopt (Session::analyse (session.mono, session.sampleRate, {}, session.voiceRange));
    roll.overlayText = {};
    roll.overlayProgress = -1.0f;
    roll.fitToSession();
    refreshScalePanel();
    refreshInspector();
}

void MainComponent::reanalyse()
{
    if (! session.isLoaded() || job != nullptr)
        return;
    askToDiscard ("Finding the notes again takes every edit back.",
                  [this]
                  {
                      pendingProject.reset();
                      reanalysing = true;
                      startAnalysis();
                  });
}

void MainComponent::say (const juce::String& message)
{
    notice = message;
    noticeUntil = juce::Time::getMillisecondCounter() + 5000;
    repaint (notePanel);
}

void MainComponent::showError (const juce::String& message)
{
    if (reportError)
        reportError (message);
    else
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Orpheus", message);
}

void MainComponent::askToDiscard (const juce::String& action, std::function<void()> proceed)
{
    if (! session.dirty())
    {
        proceed();
        return;
    }
    ask ("There are edits that are not saved. " + action, "Discard", std::move (proceed));
}

juce::String MainComponent::windowTitle() const
{
    if (! session.isLoaded())
        return "Orpheus";
    return "Orpheus - " + (projectFile != juce::File() ? projectFile : session.file).getFileName() + (session.dirty() ? " *" : "");
}

void MainComponent::updateTitle()
{
    const auto title = windowTitle();
    if (title != lastTitle)
    {
        lastTitle = title;
        if (onTitleChanged)
            onTitleChanged();
    }
}

void MainComponent::showOpenMenu()
{
    juce::PopupMenu menu;
    menu.addItem (1, "Open file...");
    const auto files = recent.files();
    if (! files.isEmpty())
    {
        menu.addSeparator();
        for (int i = 0; i < files.size(); ++i)
            menu.addItem (100 + i, files[i].getFileName() + "    " + files[i].getParentDirectory().getFileName());
        menu.addSeparator();
        menu.addItem (2, "Clear this list");
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (openButton),
                        [this, files] (int id)
                        {
                            if (id == 1)
                                chooseAndOpen();
                            else if (id == 2)
                                recent.clear();
                            else if (id >= 100 && id - 100 < files.size())
                                loadFile (files[id - 100]);
                        });
}

void MainComponent::chooseAndOpen()
{
    chooser = std::make_unique<juce::FileChooser> ("Open audio or project", session.file.getParentDirectory(), kAudioWildcard);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (fc.getResult().existsAsFile())
                                  loadFile (fc.getResult());
                          });
}

bool MainComponent::save()
{
    if (! session.isAnalysed() || job != nullptr)
        return false;
    if (projectFile == juce::File())
    {
        saveAs();
        return false;
    }
    const bool ok = saveTo (projectFile);
    if (ok)
        say ("Saved " + projectFile.getFileName());
    return ok;
}

namespace
{
// The file a name typed in the dialog means. The extension is added, not put in place of what follows the last dot: "Mix 1.5" is "Mix 1.5.wav".
juce::File withExtension (const juce::File& typed, const juce::String& extension)
{
    return typed.hasFileExtension (extension) ? typed : typed.getSiblingFile (typed.getFileName() + "." + extension);
}

// Two paths to one file: the same path, a link, or another name of it on the disk.
bool isSameFile (const juce::File& a, const juce::File& b)
{
    if (a == b || a.getLinkedTarget() == b.getLinkedTarget())
        return true;
    return a.existsAsFile() && b.existsAsFile() && a.getFileIdentifier() == b.getFileIdentifier()
           && a.getSize() == b.getSize() && a.getLastModificationTime() == b.getLastModificationTime();
}
} // namespace

void MainComponent::saveAs()
{
    if (! session.isAnalysed() || job != nullptr)
        return;
    const auto start = projectFile != juce::File() ? projectFile : session.file.withFileExtension ("orpheus");
    chooseWhere ("Save project", start, "*.orpheus", [this] (const juce::File& f) { saveChosen (f); });
}

void MainComponent::saveChosen (const juce::File& chosen)
{
    const auto target = withExtension (chosen, "orpheus");
    askToReplace (chosen, target, [this, target] { saveTo (target); });
}

// The file dialog before a write: what is chosen in it is for the recording that was open when it came up (see forThisRecording).
void MainComponent::chooseWhere (const juce::String& title, const juce::File& start, const juce::String& wildcard, std::function<void (const juce::File&)> write)
{
    const auto chosen = std::make_shared<juce::File>();
    askWhere (title, start, wildcard, [chosen, guarded = forThisRecording ([chosen, write = std::move (write)] { write (*chosen); })] (const juce::File& f)
              {
                  if (f == juce::File())
                      return; // cancelled
                  *chosen = f;
                  guarded();
              });
}

// A file can be opened from outside while a question is up: the answer was about the recording that was open then, and must not write another one,
// nor write over the one just opened.
std::function<void()> MainComponent::forThisRecording (std::function<void()> write)
{
    return [this, serial = analysisSerial, write = std::move (write)]
    {
        if (analysisSerial == serial)
            write();
        else
            showError ("Another recording was opened, or its notes were found again, before you answered. Nothing was written.");
    };
}

// The dialog asks before it replaces the file it was given. When the extension makes that another file, only this can ask.
void MainComponent::askToReplace (const juce::File& chosen, const juce::File& target, std::function<void()> write)
{
    if (target != chosen && target.exists())
        ask ("There is already a file called \"" + target.getFileName() + "\" there. Replace it?", "Replace", forThisRecording (std::move (write)));
    else
        write();
}

// Written to a temporary file and moved over the project, so a failed save does not destroy the last good one.
bool MainComponent::saveTo (const juce::File& f)
{
    juce::TemporaryFile temp (f);
    if (! session.toXml (f)->writeTo (temp.getFile()) || ! temp.overwriteTargetFileWithTemporary())
    {
        showError ("Cannot write " + f.getFullPathName());
        return false;
    }
    projectFile = f;
    session.markSaved();
    recent.add (f);
    updateTitle();
    repaint();
    return true;
}

void MainComponent::chooseAndExport()
{
    if (! session.isAnalysed() || job != nullptr)
        return;
    const auto start = session.file.getSiblingFile (session.file.getFileNameWithoutExtension() + "_tuned.wav");
    chooseWhere ("Export corrected audio", start, "*.wav", [this] (const juce::File& f) { exportTo (f); });
}

void MainComponent::exportTo (const juce::File& chosen)
{
    const auto target = withExtension (chosen, "wav");
    if (isSameFile (target, session.file))
    {
        showError ("\"" + target.getFileName() + "\" is the recording this project corrects. Exporting over it would destroy the original: choose another name.");
        return;
    }
    const auto write = [this, target]
    {
        juce::String error;
        if (session.exportWav (target, error))
            say ("Exported " + target.getFileName());
        else
            showError (error);
    };
    const auto checked = [this, chosen, target, write] { askToReplace (chosen, target, write); };
    const float peak = session.outputPeak();
    if (peak > 1.0001f)
        ask ("The corrected audio peaks at +" + numberText (20.0 * std::log10 ((double) peak), 1) + " dB. A WAV cannot hold more than 0 dB, so the loudest parts "
             "would be clipped. Turn GAIN down on the loud notes first, or export it as it is.",
             "Export anyway", forThisRecording (checked));
    else
        checked();
}

// ---- transport ------------------------------------------------------------------------------------------------------------
void MainComponent::togglePlay()
{
    if (! session.isLoaded() || ! audioOn)
        return;
    if (transport.isPlaying())
    {
        transport.stop();
        return;
    }
    if (playback.position() >= session.numSamples() - 1)
        seek (0);
    updateLoop();
    transport.start();
}

void MainComponent::seek (juce::int64 sample)
{
    sample = juce::jlimit<juce::int64> (0, session.numSamples(), sample);
    if (audioOn)
        transport.setPosition ((double) sample / session.sampleRate);
    else
        playback.setNextReadPosition (sample);
    roll.repaint();
}

void MainComponent::updateLoop()
{
    juce::int64 a = 0, b = session.numSamples();
    if (roll.selectionSpan (a, b))
    {
        const auto pad = (juce::int64) (0.12 * session.sampleRate);
        a = std::max<juce::int64> (0, a - pad);
        b = std::min<juce::int64> (session.numSamples(), b + pad);
    }
    playback.loopStart.store (a);
    playback.loopEnd.store (b);
    playback.looping.store (loopButton.getToggleState());
    roll.repaint();
}

void MainComponent::endKnobMove()
{
    session.endHold();
    undoButton.setEnabled (session.canUndo());
    redoButton.setEnabled (session.canRedo());
}

// The knob shows the amount the notes on screen were corrected by, when they still are what Correct all made.
void MainComponent::followAmount()
{
    if (const auto amount = session.liveAmount())
        correctAmount = std::round (100.0 * (double) *amount);
}

void MainComponent::undo()
{
    roll.endDrag();
    if (session.undo())
    {
        followAmount();
        roll.pruneSelection();
        refreshInspector();
        refreshScalePanel();
        roll.repaint();
    }
}

void MainComponent::redo()
{
    roll.endDrag();
    if (session.redo())
    {
        followAmount();
        roll.pruneSelection();
        refreshInspector();
        refreshScalePanel();
        roll.repaint();
    }
}

// ---- the panels ---------------------------------------------------------------------------------------------------------------
void MainComponent::applyToSelection (const std::function<void (Note&)>& change)
{
    const auto which = roll.selectedIndices();
    if (which.empty())
        return;
    int first = std::numeric_limits<int>::max(), last = 0;
    for (const auto i : which)
    {
        change (session.notes[i]);
        session.notes[i].clampTarget();
        first = std::min (first, session.notes[i].start);
        last = std::max (last, session.notes[i].end);
    }
    session.changed (first, last);
    roll.repaint();
    // the knobs that were not touched follow the new state (the shift moves when CORRECT does)
    refreshInspector();
}

void MainComponent::copySettings()
{
    const auto which = roll.selectedIndices();
    if (which.size() != 1)
    {
        say ("Select one note to copy its settings");
        return;
    }
    const auto& n = session.notes[which[0]];
    copied = NoteSettings { n.shift(), n.drift, n.vibrato, n.formant, n.gainDb, n.transition };
    refreshInspector();
    say ("Copied: shift " + numberText (n.shift() * 100.0) + " ct, drift " + numberText (n.drift * 100.0) + " %, vibrato " + numberText (n.vibrato * 100.0) + " %, formant "
         + numberText (n.formant, 1) + " st, gain " + numberText (n.gainDb, 1) + " dB, transition " + numberText (n.transition * 100.0) + " %");
}

void MainComponent::pasteSettings()
{
    if (! copied.has_value())
    {
        say ("Nothing copied yet: select a note and press COPY");
        return;
    }
    if (roll.selectedIndices().empty())
    {
        say ("Select the notes to paste onto");
        return;
    }
    session.pushUndo();
    applyToSelection ([c = *copied] (Note& n)
                      {
                          n.target = n.centre + c.shift; // the same distance from this note's own pitch, not the same pitch
                          n.drift = c.drift;
                          n.vibrato = c.vibrato;
                          n.formant = c.formant;
                          n.gainDb = c.gainDb;
                          n.transition = c.transition;
                      });
    say ("Pasted onto " + juce::String ((int) roll.selectedIndices().size()) + (roll.selectedIndices().size() == 1 ? " note" : " notes"));
}

void MainComponent::refreshScalePanel()
{
    keyBox.setSelectedId (session.key.root + 1, juce::dontSendNotification);
    scaleBox.setSelectedId (session.key.scale + 1, juce::dontSendNotification);
    keyBox.setEnabled (session.key.scale != kChromatic);
    tuningKnob.setValue (session.key.a4Hz);
    glideKnob.setValue (session.glideMs);
    amountKnob.setValue (correctAmount);
    rangeBox.setSelectedId (session.voiceRange + 1, juce::dontSendNotification);
}

void MainComponent::refreshInspector()
{
    const auto which = roll.selectedIndices();
    const bool any = ! which.empty();
    for (auto* k : { &correctKnob, &shiftKnob, &driftKnob, &vibratoKnob, &formantKnob, &gainKnob, &transitionKnob })
        k->setActive (any);
    for (auto* b : { &snapNoteButton, &straightenButton, &resetNoteButton })
        b->setEnabled (any);
    splitButton.setEnabled (any);
    mergeButton.setEnabled (any);
    undoButton.setEnabled (session.canUndo());
    redoButton.setEnabled (session.canRedo());
    const bool ready = session.isAnalysed() && job == nullptr;
    reanalyseButton.setEnabled (session.isLoaded() && job == nullptr);
    copyButton.setEnabled (which.size() == 1);
    pasteButton.setEnabled (any && copied.has_value());
    selectOffButton.setEnabled (ready);
    zoomSelButton.setEnabled (any);
    for (auto* b : { &saveButton, &saveAsButton, &exportButton, &correctAllButton, &detectKeyButton, &detectTuneButton, &resetAllButton, &playButton, &rewindButton })
        b->setEnabled (ready);

    const auto spread = [&] (auto value, double& lo, double& hi)
    {
        lo = 1.0e9;
        hi = -1.0e9;
        for (const auto i : which)
        {
            const double v = value (session.notes[i]);
            lo = std::min (lo, v);
            hi = std::max (hi, v);
        }
        return std::fabs (hi - lo) > 1.0e-4;
    };
    const auto show = [&] (ui::ValueKnob& knob, auto value, double scale)
    {
        if (! any)
        {
            knob.setValue (knob.getValue(), false);
            return;
        }
        double lo, hi;
        const bool mixed = spread (value, lo, hi);
        knob.setValue (lo * scale, mixed);
    };
    show (correctKnob, [&] (const Note& n) { return std::clamp ((double) edit::correctionOf (n, session.key), 0.0, 1.0); }, 100.0);
    show (shiftKnob, [] (const Note& n) { return (double) n.shift(); }, 100.0);
    show (driftKnob, [] (const Note& n) { return (double) n.drift; }, 100.0);
    show (vibratoKnob, [] (const Note& n) { return (double) n.vibrato; }, 100.0);
    show (formantKnob, [] (const Note& n) { return (double) n.formant; }, 1.0);
    show (gainKnob, [] (const Note& n) { return (double) n.gainDb; }, 1.0);
    show (transitionKnob, [] (const Note& n) { return (double) n.transition; }, 100.0);

    if (! any)
        infoLine = session.isAnalysed() ? juce::String (session.notes.size()) + " notes   click a note to select it" : juce::String();
    else if (which.size() == 1)
    {
        const auto& n = session.notes[which[0]];
        const double grid = session.key.gridOffset();
        infoLine = "sung " + noteText (n.centre, grid) + "   ->   " + noteText (n.target, grid) + "   " + timeText (n.start * session.contour.hop / session.sampleRate)
                   + "  " + numberText ((n.end - n.start) * session.contour.hop * 1000.0 / session.sampleRate) + " ms";
    }
    else
        infoLine = juce::String ((int) which.size()) + " notes selected";
    repaint (notePanel);
}

// ---- keys --------------------------------------------------------------------------------------------------------------------
bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    const auto mods = key.getModifiers();
    const bool cmd = mods.isCommandDown() || mods.isCtrlDown();
    const int code = key.getKeyCode();
    const auto character = juce::CharacterFunctions::toLowerCase (key.getTextCharacter());

    if (cmd && character == 'z')
    {
        mods.isShiftDown() ? redo() : undo();
        return true;
    }
    if (cmd && character == 'o') { chooseAndOpen(); return true; }
    if (cmd && character == 's') { mods.isShiftDown() ? saveAs() : (void) save(); return true; }
    if (cmd && character == 'c') { copySettings(); return true; }
    if (cmd && character == 'v') { pasteSettings(); return true; }
    if (cmd && character == 'e') { chooseAndExport(); return true; }
    if (cmd && character == 'a') { roll.selectAll(); return true; }
    if (cmd && (character == '+' || character == '=')) { roll.zoomTime (1.4, roll.getWidth() * 0.5); return true; }
    if (cmd && character == '-') { roll.zoomTime (1.0 / 1.4, roll.getWidth() * 0.5); return true; }
    if (cmd)
        return false;
    if (character == '+' || character == '=') { roll.zoomTime (1.5, roll.getWidth() * 0.5); return true; }
    if (character == '-') { roll.zoomTime (1.0 / 1.5, roll.getWidth() * 0.5); return true; }

    if (code == juce::KeyPress::spaceKey) { togglePlay(); return true; }
    if (code == juce::KeyPress::homeKey) { seek (0); return true; }
    if (character == 'f' && ! mods.isAnyModifierKeyDown()) { roll.fitToSession(); return true; }
    if (character == 'z' && ! mods.isAnyModifierKeyDown()) { roll.zoomToSelection(); return true; }
    if (code == juce::KeyPress::tabKey) { originalButton.setToggleState (! originalButton.getToggleState(), juce::sendNotification); return true; }
    if (code == juce::KeyPress::backspaceKey || code == juce::KeyPress::deleteKey)
    {
        if (! mods.isShiftDown())
            roll.resetSelected();
        else
            roll.removeAddedSelected();
        return true;
    }
    if (code == juce::KeyPress::returnKey) { roll.snapSelected(); return true; }
    if (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey)
    {
        const double step = mods.isShiftDown() ? 0.1 : mods.isAltDown() ? 0.01 : 1.0;
        roll.nudgeSelected (code == juce::KeyPress::upKey ? step : -step);
        return true;
    }
    if (code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey)
    {
        // the previous / next note
        const auto which = roll.selectedIndices();
        if (session.notes.empty())
            return true;
        size_t target = 0;
        if (! which.empty())
            target = code == juce::KeyPress::rightKey ? std::min (session.notes.size() - 1, which.back() + 1) : (which.front() > 0 ? which.front() - 1 : 0);
        else
        {
            const int frame = session.contour.frameAtSample ((double) playback.position());
            target = 0;
            while (target + 1 < session.notes.size() && session.notes[target].end <= frame)
                ++target;
        }
        roll.select ({ target });
        const auto& n = session.notes[target];
        roll.showSample ((double) n.start * session.contour.hop);
        seek ((juce::int64) n.start * session.contour.hop);
        return true;
    }
    if (character == 's' && ! mods.isAnyModifierKeyDown())
    {
        juce::int64 a, b;
        if (roll.selectionSpan (a, b))
        {
            const auto at = playback.position();
            roll.splitAtSample (at > a && at < b ? at : (a + b) / 2);
        }
        return true;
    }
    if (character == 'n' && ! mods.isAnyModifierKeyDown()) { roll.addNoteAtSample (playback.position()); return true; }
    if (character == 'm') { roll.mergeSelected(); return true; }
    if (character == 'l') { loopButton.setToggleState (! loopButton.getToggleState(), juce::sendNotification); return true; }
    return false;
}

// ---- timer ---------------------------------------------------------------------------------------------------------------------
void MainComponent::timerCallback()
{
    if (job != nullptr)
    {
        roll.overlayProgress = job->progress.load();
        roll.repaint();
    }
    const bool playing = audioOn && transport.isPlaying();
    if (playing)
        roll.followPlayhead();
    if (playButton.getToggleState() != playing)
        playButton.setToggleState (playing, juce::dontSendNotification);
    if (notice.isNotEmpty() && juce::Time::getMillisecondCounter() >= noticeUntil)
    {
        notice = {};
        repaint (notePanel);
    }
    if (playing || lastVersion != session.version.load())
    {
        lastVersion = session.version.load();
        updateTitle();
        repaint (timeBox);
        roll.repaint();
        undoButton.setEnabled (session.canUndo());
        redoButton.setEnabled (session.canRedo());
    }
}

// ---- layout & painting -----------------------------------------------------------------------------------------------------------
AdviceInput MainComponent::adviceInput() const
{
    AdviceInput in;
    in.busy = job != nullptr;
    in.hasAudio = session.isAnalysed();
    in.playingOriginal = ! playback.corrected.load();
    in.unsaved = session.dirty();
    in.amountLive = session.correctLive();
    in.outputPeakDb = session.isAnalysed() ? 20.0 * std::log10 (std::max (1.0e-6, (double) session.outputPeak())) : -120.0;
    for (const auto& n : session.notes)
    {
        in.largestShiftSemitones = std::max (in.largestShiftSemitones, (double) std::fabs (n.shift()));
        in.shortestNoteMs = std::min (in.shortestNoteMs, 1000.0 * n.length() * session.contour.hop / std::max (1.0, session.sampleRate));
    }
    in.notes = (int) session.notes.size();
    return in;
}

void MainComponent::resized()
{
    auto r = getLocalBounds();
    headerArea = r.removeFromTop (66);
    auto h = headerArea.reduced (10, 8);
    nameplate = h.removeFromLeft (190);
    h.removeFromLeft (14);

    const auto place = [&] (juce::Component& c, int w, int gap = 6)
    {
        c.setBounds (h.removeFromLeft (w).withSizeKeepingCentre (w, 30));
        h.removeFromLeft (gap);
    };
    place (rewindButton, 40);
    place (playButton, 74);
    place (loopButton, 64);
    place (originalButton, 84, 14);
    timeBox = h.removeFromLeft (130).withSizeKeepingCentre (130, 34);
    h.removeFromLeft (14);
    place (snapButton, 64, 14);
    place (guideButton, 64, 22);
    // right-aligned: file and history
    auto right = h.removeFromRight (440);
    for (auto* b : { &openButton, &saveButton, &saveAsButton, &exportButton })
        b->setBounds (right.removeFromLeft (76).withSizeKeepingCentre (72, 30)), right.removeFromLeft (4);
    right.removeFromLeft (10);
    undoButton.setBounds (right.removeFromLeft (60).withSizeKeepingCentre (56, 30));
    redoButton.setBounds (right.removeFromLeft (60).withSizeKeepingCentre (56, 30));

    r.removeFromBottom (8);
    noteStrip = r.removeFromBottom (ui::kNoteStripHeight + 6).withTrimmedTop (6).reduced (8, 0);
    auto bottom = r.removeFromBottom (204).reduced (8, 6);
    scalePanel = bottom.removeFromLeft (500);
    bottom.removeFromLeft (8);
    notePanel = bottom;
    auto navRow = r.removeFromBottom (46).reduced (8, 4);
    fitButton.setBounds (navRow.removeFromRight (56).withSizeKeepingCentre (52, 28));
    zoomSelButton.setBounds (navRow.removeFromRight (56).withSizeKeepingCentre (52, 28));
    zoomInButton.setBounds (navRow.removeFromRight (40).withSizeKeepingCentre (36, 28));
    zoomOutButton.setBounds (navRow.removeFromRight (40).withSizeKeepingCentre (36, 28));
    navRow.removeFromRight (4);
    navigator.setBounds (navRow);
    roll.setBounds (r.reduced (8, 2));

    // scale panel
    {
        auto p = scalePanel.reduced (18, 12);
        p.removeFromTop (12);
        auto row = p.removeFromTop (28);
        keyBox.setBounds (row.removeFromLeft (64));
        row.removeFromLeft (6);
        scaleBox.setBounds (row.removeFromLeft (150));
        row.removeFromLeft (10);
        detectKeyButton.setBounds (row.removeFromLeft (94));
        row.removeFromLeft (4);
        detectTuneButton.setBounds (row.removeFromLeft (94));
        p.removeFromTop (8);
        auto knobs = p.removeFromTop (84);
        p.removeFromTop (8);
        auto voiceRow = p.removeFromTop (28);
        rangeBox.setBounds (voiceRow.removeFromLeft (150));
        voiceRow.removeFromLeft (6);
        reanalyseButton.setBounds (voiceRow.removeFromLeft (110));
        tuningKnob.setBounds (knobs.removeFromLeft (92));
        glideKnob.setBounds (knobs.removeFromLeft (92));
        amountKnob.setBounds (knobs.removeFromLeft (92));
        knobs.removeFromLeft (8);
        auto col = knobs.reduced (0, 6);
        correctAllButton.setBounds (col.removeFromTop (30));
        col.removeFromTop (6);
        resetAllButton.setBounds (col.removeFromTop (30));
    }
    // note panel
    {
        auto p = notePanel.reduced (18, 12);
        p.removeFromTop (12);
        auto info = p.removeFromTop (20);
        (void) info;
        p.removeFromTop (6);
        auto buttons = p.removeFromRight (96);
        auto row = p.removeFromBottom (28);
        p.removeFromBottom (8);
        copyButton.setBounds (row.removeFromLeft (70));
        row.removeFromLeft (4);
        pasteButton.setBounds (row.removeFromLeft (70));
        row.removeFromLeft (24);
        offLabelArea = row.removeFromLeft (206);
        offBox.setBounds (row.removeFromLeft (74));
        row.removeFromLeft (4);
        selectOffButton.setBounds (row.removeFromLeft (80));
        auto knobs = p;
        const int w = knobs.getWidth() / 7;
        for (auto* k : { &correctKnob, &shiftKnob, &driftKnob, &vibratoKnob, &formantKnob, &gainKnob, &transitionKnob })
            k->setBounds (knobs.removeFromLeft (w).withTrimmedBottom (0));
        const int bh = (buttons.getHeight() - 4 * 4) / 5;
        for (auto* b : { &snapNoteButton, &straightenButton, &splitButton, &mergeButton, &resetNoteButton })
            b->setBounds (buttons.removeFromTop (bh)), buttons.removeFromTop (4);
    }
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    ui::hw::drawHeaderPlate (g, headerArea.toFloat());
    ui::hw::drawNameplate (g, nameplate, kProjectWord, kSecondWord, "Offline pitch editor", session.isAnalysed() && job == nullptr, 24.0f);

    // the clock
    ui::hw::drawGlass (g, timeBox.toFloat(), 3.0f, colours::highlight);
    g.setColour (colours::highlight);
    g.setFont (ui::lcdFont (19.0f, juce::Font::bold));
    g.drawText (timeText ((double) playback.position() / std::max (1.0, session.sampleRate)), timeBox.reduced (8, 0), juce::Justification::centred);
    ui::hw::drawGlassOverlay (g, timeBox.toFloat(), 3.0f, false);

    ui::hw::drawModule (g, scalePanel.toFloat());
    ui::hw::drawModule (g, notePanel.toFloat());
    ui::hw::drawLabel (g, "Scale", scalePanel.reduced (20, 10).withHeight (14), juce::Justification::left, colours::text, 10.5f);
    ui::hw::drawLabel (g, "Note", notePanel.reduced (20, 10).withHeight (14), juce::Justification::left, colours::text, 10.5f);

    // what the selection is (or what the last button found), on the glass in the corner of the note panel
    const bool noticeShown = notice.isNotEmpty() && juce::Time::getMillisecondCounter() < noticeUntil;
    if (infoLine.isNotEmpty() || noticeShown)
    {
        const auto box = notePanel.reduced (84, 9).withHeight (20).withTrimmedRight (110);
        ui::hw::drawGlass (g, box.toFloat(), 3.0f, colours::highlight);
        g.setColour (colours::highlight);
        g.setFont (ui::lcdFont (11.5f));
        g.drawText (noticeShown ? notice : infoLine, box.reduced (8, 0), juce::Justification::centredLeft, true);
        ui::hw::drawGlassOverlay (g, box.toFloat(), 3.0f, false);
    }
    ui::hw::drawLabel (g, "Select notes off by more than", offLabelArea.withTrimmedRight (8), juce::Justification::centredRight, colours::dim, 10.0f);

    // the loudest sample of what would be exported: red past full scale, where a WAV clips
    if (session.isAnalysed())
    {
        peakBox = notePanel.reduced (20, 9).withHeight (20).removeFromRight (150);
        const double db = 20.0 * std::log10 (std::max (1.0e-6, (double) session.outputPeak()));
        const bool clips = db > 0.001;
        ui::hw::drawGlass (g, peakBox.toFloat(), 3.0f, clips ? colours::bad : colours::highlight);
        g.setColour (clips ? colours::bad : colours::highlight);
        g.setFont (ui::lcdFont (11.5f));
        g.drawText ("OUT PEAK " + (db < -90.0 ? juce::String ("--") : (db > 0.0 ? "+" : "") + numberText (db, 1)) + " dB", peakBox.reduced (8, 0), juce::Justification::centredLeft, true);
        ui::hw::drawGlassOverlay (g, peakBox.toFloat(), 3.0f, false);
    }
    ui::drawNoteStrip (g, noteStrip, adviceFor (adviceInput()));
    if (audioError.isNotEmpty())
    {
        g.setColour (colours::bad);
        g.setFont (ui::labelFont (9.5f));
        g.drawText ("NO AUDIO OUTPUT: " + audioError, getLocalBounds().removeFromTop (10), juce::Justification::centred);
    }
}
} // namespace orpheus::gui
