// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The Lib menu: recent projects, templates, snapshots and imports.

#include "MainComponentShared.h"

namespace olympus::gui
{
// ---- the library ----------------------------------------------------------------------------------------------------------------
namespace
{
enum LibraryId { recentBase = 1, templateBase = 100, chooseTemplateFolder = 300, importDawprojectId = 310, clearRecentId = 320, saveSnapshotId = 400, restoreBase = 500, deleteBase = 600 };
}

// Says that the automation of an instrument went with it (UNDO brings both back). Nothing for no lanes.
void MainComponent::tellLanesRemoved (int lanes)
{
    if (lanes > 0 && notify)
        notify (juce::String (lanes) + (lanes == 1 ? " automation lane" : " automation lanes") + " of the instrument before went with it. UNDO brings both back.");
}

juce::PopupMenu MainComponent::buildLibraryMenu()
{
    juce::PopupMenu menu;
    settings.refreshShared (opts.settingsFile);   // the MCP server keeps its projects and the template folder there too
    menu.addSectionHeader ("Recent projects");
    int shown = 0;
    for (int i = 0; i < settings.recentProjects.size(); ++i)
    {
        const juce::File f (settings.recentProjects[i]);
        if (! f.existsAsFile()) continue;
        menu.addItem (recentBase + i, f.getFileNameWithoutExtension() + "   " + f.getParentDirectory().getFileName());
        ++shown;
    }
    if (shown == 0)
        menu.addItem (-1, "(none yet)", false);
    menu.addItem (clearRecentId, "Clear the recent projects", settings.recentProjects.size() > 0);

    menu.addSeparator();
    menu.addSectionHeader ("New from a template");
    const juce::File folder (settings.templateFolder);
    int templates = 0;
    if (settings.templateFolder.isNotEmpty() && folder.isDirectory())
        for (const auto& f : folder.findChildFiles (juce::File::findFiles, false, "*.olympus"))
            if (templates < 90)
                menu.addItem (templateBase + templates++, f.getFileNameWithoutExtension());
    if (templates == 0)
        menu.addItem (-2, settings.templateFolder.isEmpty() ? "(no template folder)" : "(no templates in the folder)", false);
    menu.addItem (chooseTemplateFolder, "Choose the template folder...");

    menu.addSeparator();
    menu.addItem (importDawprojectId, "Import DAWproject session...");

    menu.addSeparator();
    addScenesMenu (menu);

    menu.addSeparator();
    menu.addSectionHeader ("Snapshots of this project");
    menu.addItem (saveSnapshotId, "Save a snapshot...");
    const auto& store = snapshotList();
    juce::PopupMenu restore, remove;
    for (int i = 0; i < store.size() && i < 20; ++i)
    {
        const auto& sn = store.all()[(std::size_t) i];
        const auto label = sn.name + (sn.onDisk ? "" : "  (this run)");
        restore.addItem (restoreBase + i, label);
        remove.addItem (deleteBase + i, label);
    }
    if (store.size() == 0)
    {
        restore.addItem (-3, "(none)", false);
        remove.addItem (-4, "(none)", false);
    }
    if (const int more = store.numNotShown(); more > 0)
        for (auto* m : { &restore, &remove })
            m->addItem (-5, juce::String (more) + " more on disk: delete one to see the next", false);
    menu.addSubMenu ("Restore a snapshot", restore, store.size() > 0);
    menu.addSubMenu ("Delete a snapshot", remove, store.size() > 0);
    return menu;
}

void MainComponent::addScenesMenu (juce::PopupMenu& menu)
{
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::StringArray names;
    if (const juce::ScopedTryLock sl (session.lock); sl.isLocked())
        for (const auto& scene : session.scenes) names.add (scene->name);
    menu.addSectionHeader ("Mixer scenes");
    menu.addItem ("Save the mix as a scene...", [safe]
    {
        if (safe == nullptr || safe->refuseWhileBusy()) return;
        juce::String offered;
        {
            const juce::ScopedLock sl (safe->session.lock);
            for (int n = 1; offered.isEmpty() || safe->session.findSceneLocked (offered) >= 0; ++n) offered = "Scene " + juce::String (n);
        }
        safe->arrange.askText ("Save the mix as a scene", "The faders, pans, mutes, sends and bypasses as they are now, under the name", offered, [safe] (const juce::String& name)
        {
            // on the next message, when this box is gone: the save may ask a question of its own
            juce::MessageManager::callAsync ([safe, name] { if (safe != nullptr) safe->saveSceneNamed (name); });
        });
    });
    juce::PopupMenu recall, rename, remove;
    for (const auto& name : names)
    {
        recall.addItem (name, [safe, name] { if (safe != nullptr) safe->recallSceneNamed (name); });
        rename.addItem (name, [safe, name] { if (safe != nullptr) safe->renameSceneAsked (name); });
        remove.addItem (name, [safe, name] { if (safe != nullptr) safe->deleteSceneNamed (name); });
    }
    menu.addSubMenu ("Recall a scene", recall, ! names.isEmpty());
    menu.addSubMenu ("Rename a scene", rename, ! names.isEmpty());
    menu.addSubMenu ("Delete a scene", remove, ! names.isEmpty());
}

bool MainComponent::saveSceneNamed (const juce::String& name)
{
    if (refuseWhileBusy()) return false;
    juce::String existing, error;
    {
        const juce::ScopedLock sl (session.lock);
        if (const int at = session.findSceneLocked (name.trim()); at >= 0) existing = session.scenes[(size_t) at]->name;
    }
    if (existing.isNotEmpty())
    {
        const DialogBusy busy (dialogOpen);
        if (! askReplace || ! askReplace ("There is already a scene called '" + existing + "'. Replace it with the mix as it is now?")) return false;
    }
    const bool ok = editor.saveScene (name, existing.isNotEmpty(), error);
    if (! ok) showError (error);
    updateTitle();
    requestRefresh();
    return ok;
}

bool MainComponent::recallSceneNamed (const juce::String& name)
{
    if (refuseWhileBusy()) return false;
    automation.forgetTracks();   // an open automation pass ends as its own undo step, before the recall's
    Editor::SceneRecall out;
    juce::String error;
    const bool ok = editor.recallScene (name, false, out, error);
    if (! ok) showError (error);
    else if (notify && (! out.skipped.empty() || ! out.automation.isEmpty()))
    {
        juce::StringArray lines;
        for (const auto& s : out.skipped) lines.add (s.where + ", " + s.item + ": " + s.reason);
        if (! out.automation.isEmpty()) lines.add ("Automation plays over: " + out.automation.joinIntoString (", "));
        notify ("The scene '" + name + "' is recalled, but for:\n" + lines.joinIntoString ("\n"));
    }
    updateTitle();
    requestRefresh();
    return ok;
}

void MainComponent::renameSceneAsked (const juce::String& name)
{
    if (refuseWhileBusy()) return;
    arrange.askText ("Rename scene", "The new name", name, [safe = juce::Component::SafePointer<MainComponent> (this), name] (const juce::String& text)
    {
        if (safe == nullptr) return;
        juce::String error;
        if (! safe->editor.renameScene (name, text, error)) safe->showError (error);
        safe->requestRefresh();
    });
}

bool MainComponent::deleteSceneNamed (const juce::String& name)
{
    if (refuseWhileBusy()) return false;
    juce::String error;
    const bool ok = editor.deleteScene (name, error);
    if (! ok) showError (error);
    updateTitle();
    requestRefresh();
    return ok;
}

// The list is in the settings file, which the MCP server reads again before it answers list_recent.
void MainComponent::clearRecentProjects()
{
    settings.saveShared (opts.settingsFile, [] (Settings& s) { s.recentProjects.clear(); });
}

void MainComponent::showLibraryMenu()
{
    if (refuseWhileBusy()) return;
    auto menu = buildLibraryMenu();
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&libraryButton),
                        [safe = juce::Component::SafePointer<MainComponent> (this), recent = settings.recentProjects, templates = settings.templateFolder] (int id)
    {
        // the lists the menu was made from: a save may read the settings again while it is open
        if (safe == nullptr || id <= 0) return;
        auto& self = *safe;
        if (id >= recentBase && id < recentBase + 100 - 1 && id < templateBase)
        {
            const juce::File f (recent[id - recentBase]);
            self.openProjectRequested (f);
        }
        else if (id >= templateBase && id < chooseTemplateFolder)
        {
            int n = 0;
            for (const auto& f : juce::File (templates).findChildFiles (juce::File::findFiles, false, "*.olympus"))
                if (n++ == id - templateBase)
                {
                    self.askToDiscard ("Start from the template and lose them?", [safe, f] { if (safe != nullptr) safe->newFromTemplate (f); });
                    break;
                }
        }
        else if (id == chooseTemplateFolder)
        {
            if (self.dialogOpen) return;
            self.dialogOpen = true;
            self.chooser = std::make_unique<juce::FileChooser> ("The folder whose projects are the templates",
                                                                self.settings.templateFolder.isNotEmpty() ? juce::File (self.settings.templateFolder) : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory));
            self.chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [safe] (const juce::FileChooser& fc)
            {
                if (safe == nullptr) return;
                safe->dialogOpen = false;
                if (fc.getResult() == juce::File()) return;
                safe->settings.saveShared (safe->opts.settingsFile, [folder = fc.getResult().getFullPathName()] (Settings& s) { s.templateFolder = folder; });
            });
        }
        else if (id == clearRecentId)
        {
            self.clearRecentProjects();
        }
        else if (id == importDawprojectId)
        {
            self.chooseAndImportDawproject();
        }
        else if (id == saveSnapshotId)
        {
            if (self.refuseWhileBusy() || self.dialogOpen) return;
            self.dialogOpen = true;
            auto* box = new juce::AlertWindow ("Save a snapshot", "A name for this state of the project:", juce::MessageBoxIconType::NoIcon);
            box->addTextEditor ("name", self.freeSnapshotName(), {});
            box->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
            box->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
            box->enterModalState (true, juce::ModalCallbackFunction::create ([safe, box] (int result)
            {
                if (safe != nullptr) safe->dialogOpen = false;
                if (safe == nullptr || result != 1) return;
                // on the next message, when this box is gone: the save may ask a question of its own
                juce::MessageManager::callAsync ([safe, name = box->getTextEditorContents ("name")] { if (safe != nullptr) safe->saveSnapshotNamed (name); });
            }), true);
        }
        else if (id >= restoreBase && id < deleteBase)
        {
            const auto& store = self.snapshotList();
            if (id - restoreBase < store.size()) self.restoreSnapshotNamed (store.all()[(std::size_t) (id - restoreBase)].name);
        }
        else if (id >= deleteBase)
        {
            const auto& store = self.snapshotList();
            if (id - deleteBase < store.size()) self.deleteSnapshotNamed (store.all()[(std::size_t) (id - deleteBase)].name);
        }
    });
}

bool MainComponent::newFromTemplate (const juce::File& file)
{
    const auto discarded = autosaveFile(); // the session this replaces, as OPEN does
    // the template is read and let go: the new project has no file, and the recent list and the last project do not name the template
    if (! openProject (file, false))
        return false;
    deleteUnlessDeclined (discarded);
    declinedAutosave = juce::File();
    {
        const juce::ScopedLock sl (session.lock);
        session.projectFile = juce::File();
        session.name = file.getFileNameWithoutExtension();
        session.dirty = true;
    }
    snapshotStore.clear();
    updateTitle();
    refreshNow();
    return true;
}

juce::String MainComponent::freeSnapshotName()
{
    const auto& store = snapshotList();
    const auto own = session.name.trim();
    const auto base = own.isEmpty() ? juce::String ("Snapshot") : own;
    auto name = base.substring (0, snapshots::kMaxNameChars).trim();
    for (int n = 2; store.find (name) >= 0; ++n)
    {
        const auto suffix = " " + juce::String (n);
        name = base.substring (0, snapshots::kMaxNameChars - suffix.length()).trim() + suffix;
    }
    return name;
}

bool MainComponent::saveSnapshotNamed (const juce::String& rawName)
{
    if (refuseWhileBusy()) return false;
    const auto name = rawName.trim();
    if (name.isEmpty() || name.length() > snapshots::kMaxNameChars) { showError ("Give the snapshot a name of 1 to " + juce::String (snapshots::kMaxNameChars) + " characters."); return false; }
    snapshotStore.syncFromDisk (session.projectFile);
    const int at = snapshotStore.find (name);
    if (at < 0 && snapshotStore.size() >= snapshots::kMaxSnapshots) { showError ("There are " + juce::String (snapshots::kMaxSnapshots) + " snapshots: delete one first."); return false; }
    if (at >= 0)
    {
        const DialogBusy busy (dialogOpen);
        if (! askReplace || ! askReplace ("There is already a snapshot called '" + snapshotStore.all()[(std::size_t) at].name + "'. Replace it with the project as it is now?"))
            return false;
    }
    snapshots::Snapshot sn;
    sn.name = name;
    sn.created = juce::Time::getCurrentTime().toISO8601 (true);
    sn.project = session.projectFile;
    sn.xml = editor.captureSnapshot();
    if (sn.xml == nullptr) { showError ("The project could not be captured."); return false; }
    sn.bytes = (int) sn.xml->toString().getNumBytesAsUTF8();
    sn.onDisk = session.projectFile != juce::File();
    juce::String error;
    if (sn.onDisk && ! snapshots::Store::writeFile (sn, session.projectFile, error)) { showError (error); return false; }
    snapshotStore.put (std::move (sn));
    return true;
}

bool MainComponent::restoreSnapshotNamed (const juce::String& name)
{
    if (refuseWhileBusy()) return false;
    if (recorder.isRecording()) { showError ("Stop the recording before you restore a snapshot."); return false; }
    const int at = snapshotList().find (name);
    if (at < 0) { showError ("There is no snapshot called '" + name + "'."); return false; }
    const auto sn = snapshotStore.all()[(std::size_t) at];
    if (sn.project != session.projectFile) { showError ("The snapshot '" + sn.name + "' was taken in another project file: its audio paths would point to the wrong folder."); return false; }
    // At another sample rate all its audio is converted, which can take seconds: the old project must not go on playing meanwhile.
    if (const double rate = sn.xml->getDoubleAttribute ("sampleRate"); rate > 0.0 && std::abs (rate - session.sampleRate) >= 0.5)
        source.playing = false;
    juce::String error;
    if (! editor.restoreSnapshot (*sn.xml, "Restore snapshot '" + sn.name + "'", error)) { showError (error); return false; }
    lastEditorHash = 0;
    arrange.clearSelection();
    tracksReordered();   // the snapshot may hold the tracks in another order
    refreshNow();
    return true;
}

bool MainComponent::deleteSnapshotNamed (const juce::String& name)
{
    const int at = snapshotList().find (name);
    if (at < 0) return false;
    juce::String error;
    if (snapshotStore.all()[(std::size_t) at].onDisk
        && ! snapshots::Store::deleteFileOf (snapshotStore.all()[(std::size_t) at].project, snapshotStore.all()[(std::size_t) at].name, error)) // beside the project it was taken in
    {
        showError (error);
        return false;
    }
    snapshotStore.remove (at);
    return true;
}

// An edit takes the session lock, which a render holds to its end (as ArrangeView::refusedByRender).
bool MainComponent::refusedByRender()
{
    if (! session.renderRunning()) return false;
    showError ("A render is running: wait for it or cancel it first.");
    return true;
}

bool MainComponent::refuseWhileBusy()
{
    if (refusedByRender())
        return true;
    if (loadingProject)
        return true;     // a project is being opened: its plugins are still being made
    if (closingTake)
        return true;     // a take's files are being closed on a slow disk: the session is what the take is placed on
    return dialogOpen;   // a dialog is open: its answer is the one that counts
}

// Puts the session's transport on the controls and the audio callback's copy of the loop and the end. The timer calls it; so does every
// action, so a button shows what it did at once.
void MainComponent::updateTransport()
{
    const bool playing = isPlaying();
    playButton.setToggleState (playing, juce::dontSendNotification);
    if (playButton.getButtonText() != (playing ? "Stop" : "Play")) playButton.setButtonText (playing ? "Stop" : "Play");
    recordButton.setToggleState (recorder.isRecording(), juce::dontSendNotification);
    loopButton.setToggleState (session.loopOn, juce::dontSendNotification);
    metronomeButton.setToggleState (session.metronomeOn, juce::dontSendNotification);
    punchButton.setToggleState (session.punchOn, juce::dontSendNotification);
    if (countInButton.getButtonText() != "COUNT " + juce::String (settings.countInBars))
        countInButton.setButtonText ("COUNT " + juce::String (settings.countInBars));
    snapButton.setToggleState (session.snapOn, juce::dontSendNotification);
    mixerButton.setToggleState (mixer.isVisible(), juce::dontSendNotification);
    if (gridBox.getSelectedItemIndex() != (int) session.grid) gridBox.setSelectedItemIndex ((int) session.grid, juce::dontSendNotification);
    // the meter at the playhead; with several meters the box is read-only, as the tempo field is with several tempos
    const MeterPoint meter = session.tempo.meterAtBeat (session.tempo.samplesToBeats ((double) position()));
    showSignature (meter.numerator, meter.denominator);
    const bool singleMeter = session.tempo.meters.size() <= 1;
    if (signatureBox.isEnabled() != singleMeter) signatureBox.setEnabled (singleMeter);
    undoButton.setEnabled (editor.canUndo());
    redoButton.setEnabled (editor.canRedo());

    // the device, as the top bar names it and its tooltip says what it means for the takes
    const auto summary = deviceSummary();
    if (deviceLabel.getText() != summary) deviceLabel.setText (summary, juce::dontSendNotification);
    const auto tip = device.running
        ? "Round trip about " + juce::String (roundTripMs(), 1) + " ms (input " + juce::String (device.inputLatency) + " + output "
              + juce::String (device.outputLatency) + " samples). Each take is placed earlier by that, and by the extra latency in the settings."
        : juce::String ("No audio device is running. Click Audio to choose the input and the output.");
    if (deviceLabel.getTooltip() != tip) deviceLabel.setTooltip (tip);

    if (! bpmField.hasKeyboardFocus (true))
    {
        // one tempo: the field sets it. Tempo changes: the field shows the tempo at the playhead, and the ruler's flags are where they are edited.
        const bool single = session.tempo.points.size() <= 1;
        const double bpm = single ? session.tempo.bpmAtBeat (0.0) : session.tempo.bpmAtSample ((double) position());
        const auto text = bpmText (bpm);
        if (bpmField.getText() != text) bpmField.setText (text, juce::dontSendNotification);
        bpmField.setReadOnly (! single);
    }
    const auto posText = positionText (session, position());
    const bool recNow = recorder.isRecording();
    const bool recChanged = recNow != lastRecordingState;
    if (posText != lastPositionText || recChanged)
    {
        lastPositionText = posText;
        lastRecordingState = recNow;
        repaint (positionBox);
    }
    if (recChanged || recNow)
        repaint ({ positionBox.getX() - 148, kRowC, 140, 28 });
    refreshMonitorStrip();
    refreshMasterFxButton();
    updateTitle();
}

void MainComponent::showSignature (int numerator, int denominator)
{
    const auto text = juce::String (numerator) + "/" + juce::String (denominator);
    if (! signatures.contains (text))
    {
        signatures.add (text);   // a signature set elsewhere (an agent, a project) is listed too
        signatureBox.clear (juce::dontSendNotification);
        for (int i = 0; i < signatures.size(); ++i)
            signatureBox.addItem (signatures[i], i + 1);
    }
    const int index = signatures.indexOf (text);
    if (signatureBox.getSelectedItemIndex() != index) signatureBox.setSelectedItemIndex (index, juce::dontSendNotification);
}

// Reads the tempo field: a number from 20 to 300 sets the tempo at beat 0 (one undo step). Anything else is refused and the field goes back.
void MainComponent::applyBpm()
{
    if (session.tempo.points.size() > 1) { updateTransport(); return; }   // read-only: the tempo at the playhead
    const auto text = bpmField.getText().trim();
    if (session.renderRunning())
    {
        // the field also applies when it loses the focus: nothing was typed then, so there is nothing to refuse
        const auto shown = bpmText (session.tempo.bpmAtBeat (0.0));
        bpmField.setText (shown, juce::dontSendNotification);
        if (text != shown) refusedByRender();
        return;
    }
    const double bpm = text.getDoubleValue();
    if (! text.containsOnly ("0123456789.") || text.isEmpty() || bpm < TempoMap::kMinBpm || bpm > TempoMap::kMaxBpm)
    {
        showError ("The tempo must be a number from 20 to 300 bpm.");
        bpmField.setText (bpmText (session.tempo.bpmAtBeat (0.0)), juce::dontSendNotification);
        return;
    }
    juce::String error;
    if (! editor.setTempo (0.0, bpm, error)) showError (error);
    bpmField.setText (bpmText (session.tempo.bpmAtBeat (0.0)), juce::dontSendNotification);
    updateTransport();
    arrange.repaint();
}

// Everything the arrangement shows is taken from the session again: its headers, its meters, the transport and the title.
void MainComponent::refreshNow()
{
    cancelPendingUpdate();
    syncTransport();
    arrange.refresh();
    if (pianoRoll.isVisible())
        pianoRoll.refresh();
    if (mixer.isVisible())
        mixer.refresh();
    updateTransport();
    repaint();
}
} // namespace olympus::gui
