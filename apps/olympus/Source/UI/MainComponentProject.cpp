// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// What the buttons do: open, save, render, export and import.

#include "MainComponentShared.h"

namespace olympus::gui
{
// ---- actions -----------------------------------------------------------------------------------------------------------------
void MainComponent::newProject()
{
    stopRecording();
    deleteAutosaves();   // the session it replaces is gone: its autosave goes with it
    closeTrackEditors();
    source.halt();
    session.newProject ("Untitled");
    session.liveLoudness.requestReset();
    snapshotStore.clear();
    lastEditorHash = 0;
    loadedProjectMtime = {};
    editor.clearUndo();
    editor.clearClipboard();
    clearMasterClip();   // a new project starts with no CLIP latched
    adoptDeviceRate();
    seek (0);
    arrange.clearSelection();
    if (pianoRoll.isVisible())
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
        resized();
    }
    arrange.zoom = ArrangeView::kDefaultZoom;
    arrange.scrollTo (0);
    refreshNow();
}

bool MainComponent::openProject (const juce::File& file, bool remember)
{
    if (! file.existsAsFile())
    {
        showError (file.getFileName() + " could not be found.");
        return false;
    }
    projectSkipped = false;   // the user opened one: the note about the last start's project is no longer news
    stopRecording();
    closeTrackEditors();
    source.halt();
    if (loadingProject)
        return false;
    juce::String error;
    // Making the plugins is the slow part (a sample library scans its files while it starts, 30 s in one project): the window says which one
    // and keeps answering, since the plugins must still be made on this thread. Each one's time goes to the diagnostics log.
    loadingProject = true;
    diag.loading.store (true);   // the freeze watchdog does not sample a load (Diagnostics.h)
    loadingOverlay.text = "Opening " + file.getFileNameWithoutExtension();
    loadingOverlay.toFront (false);
    loadingOverlay.setVisible (true);
    const auto began = juce::Time::getMillisecondCounterHiRes();
    session.onLoadProgress = [this, &file] (const Session::LoadProgress& p)
    {
        diag.heartbeatMs.store (juce::Time::getMillisecondCounterHiRes());
        if (p.ms >= 0.0)
            diag.write ("load: " + p.plugin + " took " + juce::String (juce::roundToInt (p.ms)) + " ms (" + juce::String (p.done) + "/"
                        + juce::String (p.total) + ")");
        loadingOverlay.text = "Opening " + file.getFileNameWithoutExtension() + "\n\n" + (p.ms < 0.0 ? "Loading " : "Loaded ") + p.plugin
                              + "   (" + juce::String (p.done) + " of " + juce::String (p.total) + ")";
        loadingOverlay.repaint();
        if (isShowing())
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
    };
    const auto mtime = file.getLastModificationTime();   // before the read: a change during a slow load is one this window has not seen
    const bool loaded = session.load (file, error);
    session.onLoadProgress = nullptr;
    loadingProject = false;
    diag.heartbeatMs.store (juce::Time::getMillisecondCounterHiRes());   // the window is answering again: the watchdog's clock starts now
    diag.loading.store (false);
    loadingOverlay.setVisible (false);
    diag.write ("load: " + file.getFileName() + " opened in " + juce::String (juce::roundToInt (juce::Time::getMillisecondCounterHiRes() - began))
                + " ms, ok=" + juce::String (loaded ? 1 : 0));
    if (! loaded)
    {
        showError (error);
        return false;
    }
    session.liveLoudness.requestReset();
    if (session.hasMissingAudio())
    {
        const auto searchRoot = file.getParentDirectory().getParentDirectory();
        if (searchRoot.isDirectory())
        {
            juce::String rescanErr;
            session.rescanMissingAudio (searchRoot, rescanErr);
        }
    }
    lastEditorHash = 0;
    loadedProjectMtime = mtime;
    editor.clearUndo();
    editor.clearClipboard();
    clearMasterClip(); // a project opened starts with no CLIP latched, as NEW does
    adoptDeviceRate(); // a project at another rate is converted to the device's
    arrange.clearSelection();
    if (pianoRoll.isVisible())
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
        resized();
    }
    seek (0);
    if (remember)
    {
        settings.lastProject = file.getFullPathName();
        settings.saveShared (opts.settingsFile, [&file] (Settings& s) { s.addRecent (file.getFullPathName()); });
    }
    snapshotStore.clear();   // the snapshots of the project before are not this one's
    refreshNow();
    arrange.zoomToFit();
    arrange.repaint();
    if (session.warnings.size() > 0)
    {
        auto msg = "Opened with notes:\n\n" + session.warnings.joinIntoString ("\n");
        if (session.hasMissingAudio())
            msg += "\n\nTip: Right-click any MISSING AUDIO clip to locate its file or rescan a folder.";
        showError (msg);
    }
    return true;
}

void MainComponent::openProjectRequested (const juce::File& file)
{
    if (refuseWhileBusy()) return;
    askToDiscard ("Open another project and lose them?", [safe = juce::Component::SafePointer<MainComponent> (this), file]
    {
        if (safe == nullptr) return;
        safe->openInPlace (file);
    });
}

// OPEN, once the session it replaces was saved or discarded. A failed open keeps that session's autosave: only an open that happened
// discards the work. The autosave of the project itself is offered after it, as the start does.
void MainComponent::openInPlace (const juce::File& file)
{
    const auto discarded = autosaveFile();
    if (! openProject (file)) return;
    deleteUnlessDeclined (discarded);
    declinedAutosave = juce::File();
    offerRecovery (true);
}

bool MainComponent::saveProject()
{
    if (session.projectFile == juce::File()) { saveProjectAs(); return false; }
    return saveTo (session.projectFile);
}

void MainComponent::saveProjectAs (std::function<void (bool)> done)
{
    const auto start = session.projectFile == juce::File() ? juce::File::getSpecialLocation (juce::File::userDocumentsDirectory) : session.projectFile;
    chooseSaveFile ("Save the project", start, [safe = juce::Component::SafePointer<MainComponent> (this), done] (const juce::File& file)
    {
        if (safe == nullptr) return;
        bool saved = false;
        if (file != juce::File())
        {
            const auto target = withProjectExtension (file);
            bool go = true;
            // the chooser asked about the name as it was typed, not about the one with the extension added
            if (target != file && target != safe->session.projectFile && target.existsAsFile())
            {
                const DialogBusy busy (safe->dialogOpen);
                go = safe->askReplace && safe->askReplace (target.getFileName() + " already exists. Replace it?");
            }
            saved = go && safe->saveTo (target);
        }
        if (done) done (saved);
    });
}

bool MainComponent::saveTo (const juce::File& file)
{
    const juce::File before = session.projectFile;   // the file this session was saved to until now (none when untitled)
    // The timer looks for a file changed by others, but not while playing or recording, and a save may come before its next look. The time that
    // is remembered stays, so after a no the timer still offers the reload.
    if (file == before && loadedProjectMtime != juce::Time() && file.existsAsFile() && file.getLastModificationTime() != loadedProjectMtime)
    {
        const DialogBusy busy (dialogOpen);
        if (! askReplace || ! askReplace ("The project file was changed on disk (for example by the MCP server) since this window read or saved it. Replace it with the project in this window?"))
            return false;
    }
    juce::String error;
    if (! session.save (file, error)) { showError (error); return false; }
    lastEditorHash = 0;
    loadedProjectMtime = file.getLastModificationTime();
    settings.lastProject = file.getFullPathName();
    settings.saveShared (opts.settingsFile, [&file] (Settings& s) { s.addRecent (file.getFullPathName()); });
    const auto kept = declinedAutosave;
    declinedAutosave = juce::File();
    deleteAutosaves();   // the project is on disk: its autosave is no longer news
    // Save As: the old project's autosave holds this session's work too, so it goes; an untitled session's autosave goes with its first save
    // (one that OPEN offered and the user declined is other work: it stays with the old project)
    if (before != juce::File() && before != file && autosaveFileFor (before) != kept) autosaveFileFor (before).deleteFile();
    if (before == juce::File()) untitledAutosaveFile().deleteFile();
    updateTitle();
    return true;
}

void MainComponent::addTracks (const juce::StringArray& files) { importFiles (files, -1, 0); }

void MainComponent::importFiles (const juce::StringArray& files, int track, juce::int64 at)
{
    juce::StringArray problems;
    juce::int64 next = juce::jmax ((juce::int64) 0, at);
    for (const auto& f : files)
    {
        const juce::File file (f);
        // a MIDI file always becomes new tracks at `at`: its tracks are its own, not a clip to place on one
        if (file.hasFileExtension ("mid;midi"))
        {
            juce::String midiError;
            if (! editor.importMidiFile (file, at, -1, false, midiError))
                problems.add (midiError);
            continue;
        }
        const bool fresh = track < 0;
        int target = track;
        if (fresh)
        {
            juce::String loadErr;
            if (session.loadPooled (file, loadErr) == nullptr)
            {
                problems.add (loadErr);
                continue;
            }
            // each file is a track of its own, its clip at `at`
            target = editor.addEmptyTrack (file.getFileNameWithoutExtension());
            next = juce::jmax ((juce::int64) 0, at);
        }
        juce::String error;
        const auto clip = editor.addClip (target, file, next, 0, 0, error);
        if (! clip.valid())
        {
            problems.add (error);
            if (fresh)
            {
                juce::String ignored;
                editor.removeTrack (target, ignored);
            }
            continue;
        }
        // files dropped on one track follow each other
        const juce::ScopedLock sl (session.lock);
        next = session.tracks[(size_t) target]->clips[(size_t) clip.clip].end();
    }
    refreshNow();
    if (problems.size() > 0)
        showError (problems.joinIntoString ("\n"));
}

void MainComponent::addEmptyTrack()
{
    editor.addEmptyTrack ({});
    refreshNow();
}

void MainComponent::addMidiTrack()
{
    editor.addMidiTrack ({});
    refreshNow();
}

void MainComponent::addBusTrack()
{
    juce::String error;
    if (editor.addBusTrack ({}, error) < 0 && error.isNotEmpty())
        showError (error);
    refreshNow();
}

void MainComponent::undoEdit()
{
    if (recorder.isRecording() || closingTake || session.renderRunning()) return;   // a take being written is placed by track index; a render holds the session lock
    const bool reorders = editor.undoReorders();
    if (reorders && dialogOpen) return;   // as moveTrack
    if (editor.undo() && reorders) tracksReordered();
    refreshNow();
}

void MainComponent::redoEdit()
{
    if (recorder.isRecording() || closingTake || session.renderRunning()) return;   // a take being written is placed by track index; a render holds the session lock
    const bool reorders = editor.redoReorders();
    if (reorders && dialogOpen) return;   // as moveTrack
    if (editor.redo() && reorders) tracksReordered();
    refreshNow();
}

// Switches the loop on or off. Turned on with no range yet, the loop covers the first four bars or the whole audio, whichever is longer.
void MainComponent::toggleLoop()
{
    const bool on = ! session.loopOn;
    juce::int64 start = session.loopStart, end = session.loopEnd;
    if (on && end <= start)
    {
        start = 0;
        end = (juce::int64) std::llround (juce::jmax (session.tempo.sampleAtBar (5), (double) session.length()));
    }
    editor.setLoop (start, end, on);
    syncTransport();
    updateTransport();
    arrange.repaint();
}

void MainComponent::toggleMetronome()
{
    editor.setMetronome (! session.metronomeOn);
    syncTransport();   // the callback's copy of the click follows the switch, so a click-only playback stops when it goes off
    updateTransport();
}

// The PUNCH button (F5). Turned on with no range yet, the punch takes the loop's range, or else one bar from the playhead.
void MainComponent::togglePunch()
{
    const bool on = ! session.punchOn;
    juce::int64 start = session.punchStart, end = session.punchEnd;
    if (on && end <= start)
    {
        if (session.loopOn && session.loopEnd > session.loopStart)
        {
            start = session.loopStart;
            end = session.loopEnd;
        }
        else
        {
            start = position();
            const double beat = session.tempo.samplesToBeats ((double) start);
            end = (juce::int64) std::llround (session.tempo.beatsToSamples (beat + session.tempo.beatsPerBarAt (beat)));
        }
    }
    juce::String error;
    if (! editor.setPunch (on, start, end, error))
        showError (error);
    updateTransport();
    arrange.repaint();
}

// I and O (F5): the punch-in or the punch-out at the playhead. The other edge stays where it is when it is still on the right side of the
// playhead; when it is not, it moves one bar away from the playhead on that side.
void MainComponent::setPunchEdge (bool out)
{
    const juce::int64 at = position();
    juce::int64 start = session.punchStart, end = session.punchEnd;
    // a bar away from `from`, in the metre in force at `from` (going back, the metre before it)
    const auto barAfter = [this] (juce::int64 from)
    {
        const double beat = session.tempo.samplesToBeats ((double) from);
        return (juce::int64) std::llround (session.tempo.beatsToSamples (beat + session.tempo.beatsPerBarAt (beat)));
    };
    const auto barBefore = [this] (juce::int64 from)
    {
        const double beat = session.tempo.samplesToBeats ((double) from);
        return (juce::int64) std::llround (session.tempo.beatsToSamples (std::max (0.0, beat - session.tempo.beatsPerBarAt (beat - TempoMap::kBeatEps))));
    };
    if (out)
    {
        end = at;
        if (start >= at) start = barBefore (at);
    }
    else
    {
        start = at;
        if (end <= at) end = barAfter (at);
    }
    juce::String error;
    if (! editor.setPunch (session.punchOn, start, end, error))
        showError (error);
    updateTransport();
    arrange.repaint();
}

// The COUNT-IN button (F5): 0, then 1, then 2 bars of clicks before a take. A preference of the machine: saved with the settings.
void MainComponent::cycleCountIn()
{
    settings.countInBars = (settings.countInBars + 1) % 3;
    settings.saveShared (opts.settingsFile);
    updateTransport();
}

void MainComponent::zoomBy (double factor)
{
    arrange.zoomBy (factor);
}

void MainComponent::removeTrack (int index)
{
    if (refusedByRender()) return;
    // a take on this track's index would land on another track: it is stopped first, which is the user's choice to make
    if (recorder.isRecording())
    {
        showError ("Stop the recording before you remove a track.");
        return;
    }
    if (closingTake)
        return;   // the same while the take's files are being written: it is not placed yet
    if (dialogOpen)
        return;   // a chooser that holds a track's number (export as MIDI, locate audio) must find the same track when it answers
    closeTrackEditors();
    juce::String error;
    if (editor.removeTrack (index, error))
    {
        editor.clearClipboard();   // it remembers the copy's track by number: the tracks after the removed one have moved up
        arrange.clearSelection();
        if (pianoRoll.isVisible())
        {
            pianoRoll.clearTarget();
            pianoRoll.setVisible (false);
            resized();
        }
    }
    else showError (error);
    requestRefresh();
}

void MainComponent::moveTrack (int from, int to)
{
    if (refusedByRender()) return;
    if (recorder.isRecording())
    {
        showError ("Stop the recording before you move a track.");
        return;
    }
    if (closingTake || loadingProject)
        return;   // the take is placed by its track's number, and a project being opened has no tracks to move yet
    if (dialogOpen)
        return;   // as removeTrack: a chooser that holds a track's number must find the same track when it answers
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    if (from == to)
        return;
    automation.forgetTracks();   // an open automation pass ends as its own undo step, before the move's
    closeTrackEditors();
    juce::String error;
    if (editor.moveTrack (from, to, error))
    {
        closePluginPicker();
        arrange.trackMoved (from, to);
        pianoRoll.trackMoved (from, to);
    }
    else showError (error);
    requestRefresh();
}

void MainComponent::duplicateTrack (int index)
{
    if (refusedByRender()) return;
    if (recorder.isRecording())
    {
        showError ("Stop the recording before you duplicate a track.");
        return;
    }
    if (closingTake || loadingProject || dialogOpen)
        return;   // as moveTrack: the tracks after the copy get other numbers
    automation.forgetTracks();   // an open automation pass ends as its own undo step, before the copy's
    closeTrackEditors();
    juce::String error;
    juce::StringArray problems;
    const int last = (int) session.tracks.size();   // the copy is made at the end and moved to its place
    if (const int copy = editor.duplicateTrack (index, {}, error, &problems); copy >= 0)
    {
        closePluginPicker();
        arrange.trackMoved (last, copy);
        pianoRoll.trackMoved (last, copy);
        if (problems.size() > 0) showError (problems.joinIntoString ("\n"));
    }
    else showError (error);
    requestRefresh();
}

// An undo or a redo put the tracks in another order: what holds a track's number lets go of it (the selection and the clipboard already have).
void MainComponent::tracksReordered()
{
    automation.forgetTracks();
    closePluginPicker();
    if (pianoRoll.isVisible())
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
        resized();
    }
}

void MainComponent::closePluginPicker()
{
    if (pickerBox == nullptr) return;
    pickerBox->exitModalState (0);
    pickerBox = nullptr;
}

// editorsClosed: the caller (chooseAndRender) has already closed the tracks' windows on the message thread, so this may run on the progress
// window's worker thread; a direct call (the checks, on the message thread) closes them here.
juce::String MainComponent::renderTo (const juce::File& folder, const std::function<bool (float)>& progress, bool editorsClosed,
                                     RenderOptions options, RenderResult* result)
{
    source.halt();
    if (! editorsClosed)
        closeTrackEditors();
    options.folder = folder;
    RenderResult local;
    juce::String error;
    if (! session.renderStems (options, result != nullptr ? *result : local, error, progress))
        return error.isNotEmpty() ? error : juce::String ("The render failed.");
    return {};
}

void MainComponent::togglePlay()
{
    if (session.renderRunning() || closingTake) return;
    if (recorder.isRecording()) { stopRecording(); return; }
    if (source.playing.load()) { source.playing = false; return; }
    if (session.tracks.empty() || (session.length() <= 0 && ! session.loopOn && ! session.metronomeOn))
    {
        if (notify) notify ("No tracks or audio yet: drop audio files on the window or click Import audio.");
        return;
    }
    syncTransport();
    // at the end of the audio (and not looping), playing starts again from the beginning
    if (! session.loopOn && position() >= endOfPlay()) seek (0);
    session.prepare (false);
    source.playing = true;
}

// , and . : the marker before or after the playhead. With no marker that way nothing moves (and nothing is said).
void MainComponent::jumpToMarker (bool forward)
{
    const juce::int64 at = position();
    bool found = false;
    juce::int64 target = 0;
    {
        const juce::ScopedLock sl (session.lock);
        for (auto& m : session.markers)
        {
            const bool beyond = forward ? m.start > at : m.start < at;
            if (! beyond) continue;
            if (! found || (forward ? m.start < target : m.start > target))
            {
                target = m.start;
                found = true;
            }
        }
    }
    if (found) seek (target);
}

void MainComponent::rewind()
{
    if (closingTake) return;
    seek (session.loopOn && session.loopEnd > session.loopStart ? session.loopStart : 0);
}

// The playhead may be put anywhere from 0; playing stops at the end of the audio (or wraps at the loop's end). While a take runs it stays
// where the take is: the take is a continuous recording from where it began.
void MainComponent::seek (juce::int64 sample)
{
    if (recorder.isRecording())
    {
        showError ("Stop the recording before you move the playhead.");
        return;
    }
    // the lines are not cleared here: a stop's tail may still be rendering from them (the audio thread takes the stop in its next block). The
    // transport clears them at its next start or locate (Source::getNextAudioBlock), so a seek needs no clear of its own.
    source.position = juce::jmax ((juce::int64) 0, sample);
    syncPlayhead();
}

void MainComponent::syncTransport()
{
    const juce::ScopedLock sl (session.lock);
    source.loopOn = session.loopOn;
    source.loopStart = session.loopStart;
    source.loopEnd = session.loopEnd;
    source.metronomeOn = session.metronomeOn;
    source.endOfAudio = session.length() > 0 ? endOfPlay() : 0;   // with no audio a late chain is no end either: the click alone runs on (clickOnly)
    source.joinDelay = session.mixLatency();
    source.monitorDelay = session.monitorLatency();
}

void MainComponent::filesDropped (const juce::StringArray& files, int, int)
{
    if (refuseWhileBusy()) return;
    // dropped outside the arrangement: a project opens, audio goes on new tracks at the playhead
    if (files.size() == 1 && juce::File (files[0]).hasFileExtension ("olympus"))
        openProjectRequested (juce::File (files[0]));
    else
        importFiles (files, -1, position());
}

// ---- file choosers -----------------------------------------------------------------------------------------------------------
void MainComponent::chooseAndOpen()
{
    if (dialogOpen) return;
    dialogOpen = true;
    chooser = std::make_unique<juce::FileChooser> ("Open a project", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.olympus");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<MainComponent> (this)] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              safe->dialogOpen = false;
                              const auto file = fc.getResult();
                              if (file == juce::File()) return;
                              juce::MessageManager::callAsync ([safe, file]
                              {
                                  if (safe != nullptr) safe->openInPlace (file);
                              });
                          });
}

void MainComponent::chooseAndImport()
{
    if (refuseWhileBusy()) return;
    const auto at = position();
    if (dialogOpen) return;
    dialogOpen = true;
    const auto start = juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    auto finish = [safe = juce::Component::SafePointer<MainComponent> (this), at] (const juce::StringArray& files)
    {
        if (safe == nullptr) return;
        safe->dialogOpen = false;
        if (! files.isEmpty()) safe->importFiles (files, -1, at);
    };
    if (chooseImportFiles)
    {
        chooseImportFiles (start, std::move (finish));
        return;
    }
    chooser = std::make_unique<juce::FileChooser> ("Import audio", start, kImportWildcard);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectMultipleItems,
                          [finishCb = std::move (finish)] (const juce::FileChooser& fc)
                          {
                              juce::StringArray files;
                              for (auto& f : fc.getResults()) files.add (f.getFullPathName());
                              finishCb (files);
                          });
}

// The Lib menu's DAWproject import. The chooser answers one file; the import is the MCP server's (SessionImport.h) run on this window's
// editor, so it is one undo step here and the same answers.
void MainComponent::chooseAndImportDawproject()
{
    if (refuseWhileBusy()) return;
    if (recorder.isRecording()) { showError ("Stop the recording before you import a session."); return; }
    dialogOpen = true;
    const auto start = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    auto finish = [safe = juce::Component::SafePointer<MainComponent> (this)] (const juce::StringArray& files)
    {
        if (safe == nullptr) return;
        safe->dialogOpen = false;
        if (! files.isEmpty()) safe->importDawprojectFile (juce::File (files[0]));
    };
    if (chooseDawprojectFile)
    {
        chooseDawprojectFile (start, std::move (finish));
        return;
    }
    chooser = std::make_unique<juce::FileChooser> ("Import a DAWproject or .rpp session", start, "*.dawproject;*.rpp");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [finishCb = std::move (finish)] (const juce::FileChooser& fc)
                          {
                              juce::StringArray files;
                              for (auto& f : fc.getResults()) files.add (f.getFullPathName());
                              finishCb (files);
                          });
}

void MainComponent::importDawprojectFile (const juce::File& file)
{
    if (refuseWhileBusy()) return;
    if (recorder.isRecording()) { showError ("Stop the recording before you import a session."); return; }
    // the audio goes beside the file, in NAME.import, as import_session puts it when no audio_folder is given
    const auto folder = file.getParentDirectory().getChildFile (file.getFileNameWithoutExtension() + ".import");
    olympus::McpServer tools (session, editor);
    const auto result = olympus::sessionimport::run (session, editor, file, folder, false, [&tools] (const juce::String& tool, const juce::var& args, juce::String& error)
    {
        tools.callTool (tool, args, error);
    });
    refreshNow();
    if (! result.ok)
    {
        showError (result.why + " " + result.fix);
        return;
    }
    if (! notify) return;
    const auto counted = [] (int n, const char* one, const char* many) { return juce::String (n) + " " + (n == 1 ? one : many); };
    juce::String text = "Imported " + counted (result.tracks, "track", "tracks") + ", " + counted (result.clips, "clip", "clips") + " from " + file.getFileName();
    if (! result.skipped.isEmpty())
    {
        juce::StringArray first;
        for (int i = 0; i < juce::jmin (5, result.skipped.size()); ++i) first.add (result.skipped[i]);
        text += "; " + juce::String (result.skippedCount) + " items not carried over: " + first.joinIntoString (", ");
        if (result.skippedCount > 5) text += " and " + juce::String (result.skippedCount - 5) + " more";
    }
    notify (text);
}

void MainComponent::locateMissingAudio (ClipRef ref)
{
    if (refuseWhileBusy()) return;
    dialogOpen = true;
    const auto startDir = session.projectFile != juce::File()
                              ? session.projectFile.getParentDirectory()
                              : juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    chooser = std::make_unique<juce::FileChooser> ("Locate missing audio...", startDir, kAudioWildcard);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<MainComponent> (this), ref] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              safe->dialogOpen = false;
                              const auto chosen = fc.getResult();
                              if (chosen == juce::File()) return;
                              juce::String error;
                              const int warningsBefore = safe->session.warnings.size();
                              if (! safe->editor.relinkClipAudio (ref.track, ref.clip, chosen, error))
                              {
                                  safe->showError (error);
                                  return;
                              }
                              safe->refreshNow();
                              safe->arrange.repaint();
                              safe->showWarningsFrom (warningsBefore);
                          });
}

void MainComponent::showWarningsFrom (int index)
{
    juce::StringArray fresh;
    for (int i = index; i < session.warnings.size(); ++i) fresh.add (session.warnings[i]);
    if (! fresh.isEmpty()) showError (fresh.joinIntoString ("\n"));
}

void MainComponent::rescanMissingAudio()
{
    if (refuseWhileBusy()) return;
    dialogOpen = true;
    const auto parentDir = session.projectFile != juce::File() ? session.projectFile.getParentDirectory().getParentDirectory() : juce::File();
    const auto startDir = parentDir.isDirectory()
                              ? parentDir
                              : (session.projectFile != juce::File()
                                     ? session.projectFile.getParentDirectory()
                                     : juce::File::getSpecialLocation (juce::File::userMusicDirectory));
    chooser = std::make_unique<juce::FileChooser> ("Choose folder to rescan for missing audio", startDir);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::Component::SafePointer<MainComponent> (this)] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              safe->dialogOpen = false;
                              const auto folder = fc.getResult();
                              if (folder == juce::File()) return;
                              juce::String error;
                              const int warningsBefore = safe->session.warnings.size();
                              const int relinked = safe->editor.rescanMissingAudio (folder, error);
                              if (relinked > 0)
                              {
                                  safe->refreshNow();
                                  safe->arrange.repaint();
                                  safe->showWarningsFrom (warningsBefore);
                              }
                              else
                              {
                                  safe->showError (error.isNotEmpty() ? error : "No missing audio files matched in " + folder.getFullPathName() + ".");
                              }
                          });
}

juce::File MainComponent::defaultPluginFolder() const
{
    if (! settings.pluginFolders.isEmpty())
    {
        const juce::File last (settings.pluginFolders[settings.pluginFolders.size() - 1]);
        if (last.isDirectory() && ! Catalog::isForbiddenPluginRoot (last))
            return last;
    }
    const juce::File sysVst3 ("/Library/Audio/Plug-Ins/VST3");
    if (sysVst3.isDirectory())
        return sysVst3;
    const juce::File userVst3 = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Audio/Plug-Ins/VST3");
    if (userVst3.isDirectory())
        return userVst3;
    return opts.settingsFile.getParentDirectory();
}

bool MainComponent::addPluginFolder (const juce::File& folder)
{
    if (folder == juce::File())
        return false;
    if (Catalog::isForbiddenPluginRoot (folder))
    {
        showError ("Choose a specific plugin folder (such as a VST3 or build folder), not your home or a protected folder.");
        return false;
    }
    settings.pluginFolders.addIfNotAlreadyThere (folder.getFullPathName());
    settings.saveShared (opts.settingsFile);
    scanPlugins (false, false);
    return true;
}

void MainComponent::chooseFolder()
{
    if (dialogOpen) return;
    dialogOpen = true;
    chooser = std::make_unique<juce::FileChooser> ("The folder with the built plugins (.vst3), or the repository's plugins folder", defaultPluginFolder());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::Component::SafePointer<MainComponent> (this)] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              safe->dialogOpen = false;
                              safe->addPluginFolder (fc.getResult());
                          });
}

// The render dialog's default: bit depth and mix only, the choice remembered in settings.xml. Modal, so the caller gets the answer at once.
bool MainComponent::askRenderDialog (RenderOptions& options)
{
    juce::ToggleButton mixOnly ("Mix only (no stems)");   // before the box: the box does not own it
    juce::AlertWindow box ("Render the stems", "The mix is the sum of every audible track, with the master gain. Stems are one file per track.",
                           juce::AlertWindow::NoIcon);
    box.addComboBox ("bits", { "32-bit float", "24-bit", "16-bit" }, "Bit depth:");
    box.getComboBoxComponent ("bits")->setSelectedItemIndex (options.bits == 16 ? 2 : options.bits == 24 ? 1 : 0, juce::dontSendNotification);
    mixOnly.setSize (360, 24);   // the box lays it out by the size it has
    mixOnly.setToggleState (! options.writeStems, juce::dontSendNotification);
    box.addCustomComponent (&mixOnly);
    box.addButton ("Render", 1, juce::KeyPress (juce::KeyPress::returnKey));
    box.addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    if (box.runModalLoop() != 1)
        return false;
    const int index = box.getComboBoxComponent ("bits")->getSelectedItemIndex();
    options.bits = index == 2 ? 16 : index == 1 ? 24 : 32;
    options.writeStems = ! mixOnly.getToggleState();
    options.writeMix = true;
    return true;
}

bool MainComponent::askExportDialog (RenderOptions& options, bool& exportMidi)
{
    exportMidi = false;
    juce::ToggleButton stemsToo ("Also the stems, in a folder \"stems\"");   // before the box: the box does not own it
    juce::AlertWindow box ("Export final audio",
                           "Writes the final mix (mix.wav) with the master gain, or one file per range. The monitor/headphone chain is never rendered. A profile of your own sets everything but the range.",
                           juce::AlertWindow::NoIcon);
    box.addComboBox ("bits", { "32-bit float", "24-bit", "16-bit" }, "Bit depth (a profile sets its own):");
    box.getComboBoxComponent ("bits")->setSelectedItemIndex (options.bits == 16 ? 2 : options.bits == 24 ? 1 : 0, juce::dontSendNotification);
    settings.refreshShared (opts.settingsFile);   // the MCP server keeps its profiles there too
    juce::StringArray profileLabels { "Plain mix, no level change", "Streaming, -14 LUFS, 24-bit", "CD, 16-bit with dither", "Master, 24-bit" };
    juce::StringArray profileIds { "plain", "streaming", "cd_16", "master_24" };
    for (const auto& p : settings.exportProfiles) { profileLabels.add ("Yours: " + p.name); profileIds.add (p.name); }
    box.addComboBox ("profile", profileLabels, "Profile:");
    box.getComboBoxComponent ("profile")->setSelectedItemIndex (juce::jmax (0, profileIds.indexOf (settings.exportProfile)), juce::dontSendNotification);
    box.addComboBox ("format", { "WAV", "FLAC (16 or 24-bit)", "AIFF (16 or 24-bit)" }, "File format:");
    box.getComboBoxComponent ("format")->setSelectedItemIndex (settings.exportFormat == "flac" ? 1 : settings.exportFormat == "aiff" ? 2 : 0, juce::dontSendNotification);
    box.addComboBox ("lufs", { "As it is", "-14 LUFS (streaming)", "-16 LUFS", "-23 LUFS (broadcast)" }, "Loudness target (stops at -1 dBTP):");
    box.getComboBoxComponent ("lufs")->setSelectedItemIndex (settings.exportLufs == -14.0 ? 1 : settings.exportLufs == -16.0 ? 2 : settings.exportLufs == -23.0 ? 3 : 0, juce::dontSendNotification);
    box.addComboBox ("range", { "Whole mix", "Loop range (loop.wav)", "Each marker section (one file per marker)" }, "Range:");
    box.getComboBoxComponent ("range")->setSelectedItemIndex (settings.exportRange == "loop" ? 1 : settings.exportRange == "markers" ? 2 : 0, juce::dontSendNotification);
    box.addTextBlock ("Mono averages left and right into one channel.");
    box.addComboBox ("channels", { "Stereo", "Mono" }, "Channels:");
    box.getComboBoxComponent ("channels")->setSelectedItemIndex (settings.exportMono ? 1 : 0, juce::dontSendNotification);
    juce::StringArray rates { "The project's" };
    for (const int r : kExportRates) rates.add (juce::String (r / 1000.0, 1) + " kHz");
    box.addComboBox ("rate", rates, "Sample rate:");
    int rateIndex = 0;
    for (int i = 0; i < juce::numElementsInArray (kExportRates); ++i)
        if (kExportRates[i] == settings.exportRate) rateIndex = i + 1;
    box.getComboBoxComponent ("rate")->setSelectedItemIndex (rateIndex, juce::dontSendNotification);
    stemsToo.setName ({});   // the box writes a name above the field: the text beside the tick says it
    stemsToo.setSize (360, 24);
    stemsToo.setToggleState (settings.exportStems, juce::dontSendNotification);
    box.addCustomComponent (&stemsToo);
    box.addTextEditor ("keep", {}, "Keep these choices as a profile named (optional):");
    box.addButton ("Export", 1, juce::KeyPress (juce::KeyPress::returnKey));
    box.addButton ("Export all MIDI...", 2);
    box.addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    keepFieldsAboveButtons (box);
    const int answer = box.runModalLoop();
    if (answer == 2)
    {
        exportMidi = true;
        return false;
    }
    if (answer != 1)
        return false;
    const int index = box.getComboBoxComponent ("bits")->getSelectedItemIndex();
    options.bits = index == 2 ? 16 : index == 1 ? 24 : 32;
    settings.exportProfile = profileIds[box.getComboBoxComponent ("profile")->getSelectedItemIndex()];
    const int rate = box.getComboBoxComponent ("rate")->getSelectedItemIndex();
    settings.exportRate = rate > 0 ? kExportRates[rate - 1] : 0;
    settings.exportStems = stemsToo.getToggleState();
    const int format = box.getComboBoxComponent ("format")->getSelectedItemIndex();
    settings.exportFormat = format == 1 ? "flac" : format == 2 ? "aiff" : "wav";
    settings.exportMono = box.getComboBoxComponent ("channels")->getSelectedItemIndex() == 1;
    const int lufs = box.getComboBoxComponent ("lufs")->getSelectedItemIndex();
    settings.exportLufs = lufs == 1 ? -14.0 : lufs == 2 ? -16.0 : lufs == 3 ? -23.0 : 0.0;
    const int range = box.getComboBoxComponent ("range")->getSelectedItemIndex();
    settings.exportRange = range == 1 ? "loop" : range == 2 ? "markers" : "whole";
    options.writeStems = false;
    options.writeMix = true;
    if (const auto name = box.getTextEditorContents ("keep").trim(); name.isNotEmpty())
        return keepExportProfile (name, options.bits);
    return true;
}

// The Export dialog's choices as the options of an export (`bits`: the dialog's depth, which only a plain mix uses).
exportmix::Options MainComponent::exportChoices (int bits) const
{
    exportmix::Options o;
    if (const auto* saved = findSaved (settings.exportProfiles, settings.exportProfile))
    {
        exportmix::applySaved (*saved, o);
        return o;
    }
    const bool plainLevel = settings.exportProfile == "plain";
    o.profile = plainLevel ? juce::String ("float") : settings.exportProfile;
    // a plain mix keeps the dialog's bit depth; FLAC and AIFF hold 16 or 24 bits, so 32 becomes 24
    if (plainLevel)
        o.bits = (settings.exportFormat != "wav" && bits == 32) ? 24 : bits;
    o.format = settings.exportFormat;
    o.channels = settings.exportMono ? 1 : 2;
    o.sampleRate = settings.exportRate;
    o.stems = settings.exportStems;
    if (settings.exportLufs != 0.0)
    {
        o.normalise = (int) exportmix::Normalise::Loudness;
        o.target = settings.exportLufs;
    }
    return o;
}

// Keeps the dialog's choices under `name` and chooses that profile. False, with the reason shown, when it cannot.
bool MainComponent::keepExportProfile (const juce::String& name, int bits)
{
    SavedExportProfile saved;
    juce::String error;
    if (exportmix::toSaved (name, exportChoices (bits), saved, error))
        settings.saveShared (opts.settingsFile, [&] (Settings& s)
        {
            if (exportmix::keepSaved (s.exportProfiles, saved, error)) s.exportProfile = saved.name;
        });
    if (error.isNotEmpty()) showError (error);
    return error.isEmpty();
}

void MainComponent::runRenderJob (const juce::File& folder, RenderOptions choice, const juce::String& title)
{
    if (folder == juce::File())
        return;
    // the message thread stops the transport, closes the tracks' plugin windows and prepares plugins for offline
    // rendering before the worker starts: a window or prepare call is never run on the worker
    source.halt();
    automation.stop(); // an open pass ends here: its lanes play again, so the render takes their automation
    closeTrackEditors();
    session.prepare (true);
    struct RestoreRealtime { Session& s; ~RestoreRealtime() { s.prepare (false); } } restoreRealtime { session };
    if (chooseRenderFolder)
    {
        RenderResult result;
        const auto error = renderTo (folder, {}, true, choice, &result);
        finishRender (folder, result, error);
        return;
    }
    struct Job : juce::ThreadWithProgressWindow
    {
        Job (MainComponent& m, juce::File f, RenderOptions o, const juce::String& t)
            : juce::ThreadWithProgressWindow (t, true, true), owner (m), folder (std::move (f)), options (o) {}
        void run() override
        {
            error = owner.renderTo (folder, [this] (float p) { setProgress ((double) p); return ! threadShouldExit(); }, true, options, &result);
        }
        MainComponent& owner;
        juce::File folder;
        RenderOptions options;
        RenderResult result;
        juce::String error;
    } job (*this, folder, choice, title);
    job.runThread();
    finishRender (folder, job.result, job.error);
}

void MainComponent::launchRenderChooser (const juce::String& chooserTitle, const juce::String& progressTitle, const juce::File& start, RenderOptions choice,
                                         std::function<void (const juce::File&)> run)
{
    if (dialogOpen) return;
    dialogOpen = true;
    auto finish = [safe = juce::Component::SafePointer<MainComponent> (this), choice, progressTitle, run] (const juce::File& folder)
    {
        if (safe == nullptr) return;
        struct BusyReset
        {
            juce::Component::SafePointer<MainComponent> s;
            ~BusyReset() { if (s != nullptr) s->dialogOpen = false; }
        } reset { safe };
        if (run)
            run (folder);
        else
            safe->runRenderJob (folder, choice, progressTitle);
    };
    if (chooseRenderFolder)
    {
        chooseRenderFolder (chooserTitle, start, std::move (finish));
        return;
    }
    chooser = std::make_unique<juce::FileChooser> (chooserTitle, start);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [finishCb = std::move (finish)] (const juce::FileChooser& fc)
                          {
                              finishCb (fc.getResult());
                          });
}

void MainComponent::chooseAndRender()
{
    if (refuseWhileBusy()) return;
    if (session.tracks.empty()) { showError ("There are no tracks to render."); return; }
    if (recorder.isRecording()) { showError ("Stop the recording before you render the stems."); return; }
    RenderOptions choice;
    choice.bits = settings.renderBits;
    choice.writeStems = settings.renderStems;
    bool chosen = true;
    {
        const DialogBusy busy (dialogOpen);
        chosen = chooseRenderOptions ? chooseRenderOptions (choice) : askRenderDialog (choice);
    }
    if (! chosen)
        return;
    settings.renderBits = choice.bits;
    settings.renderStems = choice.writeStems;
    settings.saveShared (opts.settingsFile);
    const auto start = session.projectFile != juce::File() ? session.projectFile.getParentDirectory().getChildFile (session.name + " stems") : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    launchRenderChooser ("Render the stems into this folder", "Rendering the stems", start, choice);
}

void MainComponent::chooseAndExport()
{
    if (refuseWhileBusy()) return;
    if (session.tracks.empty()) { showError ("There are no tracks to export."); return; }
    if (recorder.isRecording()) { showError ("Stop the recording before you export the mix."); return; }
    RenderOptions choice;
    choice.bits = settings.renderBits;
    choice.writeStems = false;
    choice.writeMix = true;
    bool chosen = true;
    bool exportMidi = false;
    {
        const DialogBusy busy (dialogOpen);
        chosen = chooseRenderOptions ? chooseRenderOptions (choice) : askExportDialog (choice, exportMidi);
    }
    if (exportMidi)
    {
        chooseAndExportMidi (-1, -1);
        return;
    }
    if (! chosen)
        return;
    choice.writeStems = false;
    choice.writeMix = true;
    settings.renderBits = choice.bits;
    settings.saveShared (opts.settingsFile);
    // a range that cannot be written is refused before the folder is asked for
    if (settings.exportRange != "whole")
    {
        std::vector<exportmix::Options::Range> ranges;
        juce::String rangeError;
        if (! exportmix::rangesFor (session, settings.exportRange, ranges, rangeError)) { showError (rangeError); return; }
    }
    const auto start = session.projectFile != juce::File() ? session.projectFile.getParentDirectory() : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    // a plain WAV mix keeps the old path (the render's own bytes); a profile, FLAC, AIFF, mono, a rate, stems or a range goes through exportmix::run
    const bool plain = settings.exportRange == "whole" && settings.exportProfile == "plain" && settings.exportFormat == "wav" && ! settings.exportMono && settings.exportLufs == 0.0
                       && settings.exportRate == 0 && ! settings.exportStems;
    if (plain)
    {
        launchRenderChooser ("Export final audio into this folder", "Exporting final audio", start, choice);
        return;
    }
    launchRenderChooser ("Export final audio into this folder", "Exporting final audio", start, choice,
                         [safe = juce::Component::SafePointer<MainComponent> (this), bits = choice.bits, range = settings.exportRange] (const juce::File& folder)
                         {
                             if (safe != nullptr) safe->runProfiledExport (folder, bits, range);
                         });
}

void MainComponent::runProfiledExport (const juce::File& folder, int bits, const juce::String& range)
{
    if (folder == juce::File())
        return;
    std::vector<exportmix::Options::Range> ranges;
    juce::String rangeError;
    if (range != "whole" && ! exportmix::rangesFor (session, range, ranges, rangeError))
    {
        showError (rangeError);
        return;
    }
    source.halt();
    automation.stop();
    closeTrackEditors();
    session.prepare (true);
    struct RestoreRealtime { Session& s; ~RestoreRealtime() { s.prepare (false); } } restoreRealtime { session };
    auto o = exportChoices (bits);
    o.folder = folder;
    o.ranges = ranges;
    exportmix::Result result;
    juce::String error;
    bool ok = false;
    if (chooseRenderFolder || shouldCancelForTest) // the checks: no progress window; the cancel seam is asked at each step
        ok = exportmix::run (session, o, result, error, [this] (float) { return ! (shouldCancelForTest && shouldCancelForTest()); });
    else
    {
    struct Job : juce::ThreadWithProgressWindow
    {
        Job (MainComponent& m, exportmix::Options opts) : juce::ThreadWithProgressWindow ("Exporting final audio", true, true), owner (m), options (std::move (opts)) {}
        void run() override
        {
            ok = exportmix::run (owner.session, options, result, error, [this] (float p) { setProgress ((double) p); return ! threadShouldExit() && ! (owner.shouldCancelForTest && owner.shouldCancelForTest()); });
        }
        MainComponent& owner;
        exportmix::Options options;
        exportmix::Result result;
        juce::String error;
        bool ok = false;
    } job (*this, o);
    job.runThread();
    result = job.result;
    error = job.error;
    ok = job.ok;
    }
    if (result.stopped)
        return;
    if (! ok)
    {
        showError (error);
        return;
    }
    if (notify && ! result.items.empty())
    {
        const auto& item = result.items.front();
        if (o.ranges.empty())
            notify ("Exported " + juce::File (item.file).getFileName() + " into " + folder.getFullPathName()
                    + juce::String::formatted (": %.1f LUFS, true peak %.1f dBTP", item.measured.integratedLufs, item.measured.truePeakDb));
        else
            notify ("Exported " + juce::String ((int) result.items.size()) + (result.items.size() == 1 ? " file" : " files") + " into " + folder.getFullPathName()
                    + ", the first " + juce::File (item.file).getFileName()
                    + juce::String::formatted (" at %.1f LUFS, true peak %.1f dBTP", item.measured.integratedLufs, item.measured.truePeakDb));
    }
    if (reveal)
        reveal (folder);
}

// The LUFS button: exportmix::run renders the whole mix as float into a temporary folder, measures it there, and the folder is deleted.
// Nothing in the project is touched (no undo step, not dirty); a cancel is quiet, as a render's is.
void MainComponent::measureLoudness()
{
    if (refuseWhileBusy()) return;
    if (session.tracks.empty()) { showError ("There are no tracks to measure."); return; }
    if (recorder.isRecording()) { showError ("Stop the recording before you measure the loudness."); return; }
    source.halt();
    automation.stop();
    closeTrackEditors();
    session.prepare (true);
    struct RestoreRealtime { Session& s; ~RestoreRealtime() { s.prepare (false); } } restoreRealtime { session };
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("olympus-loudness-" + juce::Uuid().toString());
    struct DeleteFolder { juce::File dir; ~DeleteFolder() { dir.deleteRecursively(); } } deleteFolder { folder };
    exportmix::Options o;
    o.folder = folder;
    o.profile = "float";
    exportmix::Result result;
    juce::String error;
    bool ok = false;
    if (chooseRenderFolder || shouldCancelForTest) // the checks: no progress window; the cancel seam is asked at each step
        ok = exportmix::run (session, o, result, error, [this] (float) { return ! (shouldCancelForTest && shouldCancelForTest()); });
    else
    {
    struct Job : juce::ThreadWithProgressWindow
    {
        Job (MainComponent& m, exportmix::Options opts) : juce::ThreadWithProgressWindow ("Measuring the loudness", true, true), owner (m), options (std::move (opts)) {}
        void run() override
        {
            ok = exportmix::run (owner.session, options, result, error, [this] (float p) { setProgress ((double) p); return ! threadShouldExit() && ! (owner.shouldCancelForTest && owner.shouldCancelForTest()); });
        }
        MainComponent& owner;
        exportmix::Options options;
        exportmix::Result result;
        juce::String error;
        bool ok = false;
    } job (*this, o);
    job.runThread();
    result = job.result;
    error = job.error;
    ok = job.ok;
    }
    if (result.stopped)
        return;
    if (! ok)
    {
        showError (error);
        return;
    }
    if (notify && ! result.items.empty())
    {
        const auto& m = result.items.front().measured;
        notify (juce::String::formatted ("Mix loudness: %.1f LUFS integrated, true peak %.1f dBTP", m.integratedLufs, m.truePeakDb));
    }
}

// Standard MIDI File export: the chooser names the file after the clip or track, then Editor::exportMidi writes it (not an undo step).
void MainComponent::chooseAndExportMidi (int track, int clip)
{
    if (dialogOpen) return;
    juce::String name = "Olympus MIDI";
    {
        const juce::ScopedLock sl (session.lock);
        if (juce::isPositiveAndBelow (track, (int) session.tracks.size()))
        {
            const auto& t = *session.tracks[(size_t) track];
            name = t.name;
            if (clip >= 0 && juce::isPositiveAndBelow (clip, (int) t.midiClips.size()) && t.midiClips[(size_t) clip].name.isNotEmpty())
                name = t.midiClips[(size_t) clip].name;
        }
    }
    const auto start = session.projectFile != juce::File() ? session.projectFile.getParentDirectory() : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    dialogOpen = true;
    chooser = std::make_unique<juce::FileChooser> (clip >= 0 ? "Export MIDI clip" : track >= 0 ? "Export track as MIDI" : "Export all MIDI",
                                                   start.getChildFile (juce::File::createLegalFileName (name) + ".mid"), "*.mid;*.midi");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                          [safe = juce::Component::SafePointer<MainComponent> (this), track, clip] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              safe->dialogOpen = false;
                              if (fc.getResult() != juce::File()) safe->exportMidiTo (fc.getResult(), track, clip);
                          });
}

bool MainComponent::exportMidiTo (const juce::File& chosen, int track, int clip)
{
    const auto file = withMidiExtension (chosen);
    // the chooser asked about the name as it was typed, not about the one with the extension added
    if (file != chosen && file.existsAsFile())
    {
        const DialogBusy busy (dialogOpen);
        if (! askReplace || ! askReplace (file.getFileName() + " already exists. Replace it?")) return false;
    }
    juce::String error;
    if (editor.exportMidi (file, track, clip, error)) return true;
    showError (error);
    return false;
}

// After a render: a cancel is quiet (its files are gone); a failure is shown; a success names the folder and the files and reveals it.
void MainComponent::finishRender (const juce::File& folder, const RenderResult& result, const juce::String& error)
{
    if (result.stopped)
        return;
    if (error.isNotEmpty())
    {
        showError (error);
        return;
    }
    const int stems = (int) result.stems.size();
    juce::String what;
    if (stems > 0)
        what = juce::String (stems) + (stems == 1 ? " stem" : " stems");
    if (! result.mixFile.isEmpty())
        what = what.isEmpty() ? juce::String ("mix.wav") : what + " and mix.wav";
    if (notify)
        notify ("Rendered " + what + " into " + folder.getFullPathName());
    if (reveal)
        reveal (folder);
}
} // namespace olympus::gui
