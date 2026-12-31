// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The monitor chain's strip, and autosave and recovery.

#include "MainComponentShared.h"

namespace olympus::gui
{
// ---- the monitor chain ---------------------------------------------------------------------------------------------------------------
// Read once, after the catalog has its plugins. A file that is not a monitor chain (or is newer) is kept as it is: nothing is saved over it.
// Safe start: the pedal is written around the read, so a crash in a plugin's load leaves it for the next start, which then skips the chain
// (monitorSkipped, set in the constructor). A skipped chain is unread: nothing is saved over monitor.xml until PLUGINS loads it.
void MainComponent::loadMonitorChain()
{
    if (monitorLoaded || monitorSkipped)
        return;
    const auto pedal = Settings::monitorPedalFile (opts.settingsFile);
    pedal.getParentDirectory().createDirectory();
    pedal.replaceWithText ("loading the monitor chain\n");
    juce::StringArray problems;
    monitorLoaded = session.loadMonitor (Settings::monitorFile (opts.settingsFile), problems);
    monitorProblem = monitorLoaded ? juce::String() : problems.joinIntoString (" ");
    refreshMonitorStrip();
    adoptDeviceRate(); // the chain's plugins were made at the session's rate, which may not be the device's yet: they are prepared again here, so the pedal stays until it is done
    pedal.deleteFile();
}

// PLUGINS > Load saved monitor chain: the chain the last start skipped, read now (the pedal around it, as at start).
void MainComponent::loadSkippedMonitorChain()
{
    monitorSkipped = false;
    loadMonitorChain();
    updateTransport();
    repaint();
}

// The last project, at start (the window's own startup, unless the command line named one). Skipped when the last start died opening it.
void MainComponent::openLastProjectAtStart()
{
    const juce::File last (settings.lastProject);
    if (! last.existsAsFile() || projectSkipped)
        return;
    const auto pedal = Settings::projectPedalFile (opts.settingsFile);
    pedal.getParentDirectory().createDirectory();
    pedal.replaceWithText ("opening the last project\n");
    openProject (last);
    pedal.deleteFile();
}

// Writes the chain beside settings.xml. Never before the chain was read: an unread file is not overwritten.
void MainComponent::saveMonitorChain()
{
    if (! monitorLoaded)
        return;
    juce::String error;
    if (! session.saveMonitor (Settings::monitorFile (opts.settingsFile), error))
        showError (error);
}

void MainComponent::monitorEditorClosed (const Slot* slot)
{
    for (auto& m : session.monitor)
        if (m.get() == slot)
        {
            saveMonitorChain();
            return;
        }
}

double MainComponent::monitorLatencyMs() const
{
    const double rate = device.running && device.rate > 0.0 ? device.rate : (session.sampleRate > 0.0 ? session.sampleRate : 48000.0);
    // Paint and the timer read this: they never wait for Session::lock (a render holds it for its whole run). Only re-read under a try-lock
    // when session.revision changed; keep the last value while the lock is busy or a render runs.
    const auto rev = session.revision.load (std::memory_order_acquire);
    if (rev != monitorLatencyCacheRevision)
    {
        const juce::ScopedTryLock sl (session.lock);
        if (sl.isLocked() && ! session.renderRunning())
        {
            int sum = 0;
            if (! session.monitorBypass)
                for (auto& s : session.monitor) sum += s->latency();
            monitorLatencyCacheSamples = sum;
            monitorLatencyCacheRevision = rev;
        }
    }
    return 1000.0 * (double) monitorLatencyCacheSamples / rate;
}

bool MainComponent::addMonitorPlugin (const juce::String& name)
{
    if (! monitorLoaded)
    {
        showError (monitorProblem.isNotEmpty() ? "The monitor chain could not be read, so it is not changed: " + monitorProblem
                                               : juce::String ("The monitor chain is read after the plugin scan has finished."));
        return false;
    }
    juce::String error;
    if (! session.addMonitorPlugin (name, -1, error)) { showError (error); return false; }
    saveMonitorChain();
    refreshMonitorStrip();
    return true;
}

void MainComponent::removeMonitorPlugin (int index)
{
    if (! monitorLoaded) return;
    juce::String error;
    auto* slot = session.monitorSlotAt (index, error);
    if (slot == nullptr) { showError (error); return; }
    windows.erase ({ slot, false });
    windows.erase ({ slot, true });   // its editors close with it
    if (! session.removeMonitorPlugin (index, error)) { showError (error); return; }
    saveMonitorChain();
    refreshMonitorStrip();
}

void MainComponent::moveMonitorPlugin (int index, int to)
{
    if (! monitorLoaded) return;
    juce::String error;
    if (! session.moveMonitorPlugin (index, to, error)) { showError (error); return; }
    saveMonitorChain();
    refreshMonitorStrip();
}

void MainComponent::setMonitorPluginBypass (int index, bool bypass)
{
    if (! monitorLoaded) return;
    juce::String error;
    if (! session.setMonitorPluginBypass (index, bypass, error)) { showError (error); return; }
    saveMonitorChain();
    refreshMonitorStrip();
}

void MainComponent::setMonitorBypassed (bool bypass)
{
    if (! monitorLoaded) return;
    session.setMonitorBypass (bypass);
    saveMonitorChain();
    refreshMonitorStrip();
}

// The strip's buttons follow the chain: one per plugin. The buttons are rebuilt only when their number changes (a button is never deleted
// by its own click); the names, the lamps and the CORRECTION switch are set each time.
void MainComponent::refreshMonitorStrip()
{
    bool changed = false;
    const int count = (int) session.monitor.size();
    if (monitorButtons.size() != count)
    {
        monitorButtons.clear();
        for (int i = 0; i < count; ++i)
        {
            auto* b = monitorButtons.add (new MonitorSlotButton());
            b->setClickingTogglesState (false);
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
            b->onClick = [this, b] { if (const int at = monitorButtons.indexOf (b); at >= 0) openEditor (-1, at); };
            b->onShiftClick = [this, b] { if (const int at = monitorButtons.indexOf (b); at >= 0) setMonitorPluginBypass (at, ! session.monitor[(size_t) at]->bypass); };
            b->onMenu = [this, b] { if (const int at = monitorButtons.indexOf (b); at >= 0) showMonitorMenu (at); };
        }
        resized();
        changed = true;
    }
    for (int i = 0; i < count; ++i)
    {
        auto* b = monitorButtons[i];
        const auto& slot = *session.monitor[(size_t) i];
        if (b->getButtonText() != slot.plugin) { b->setButtonText (slot.plugin); changed = true; }
        const bool isMissing = slot.instance == nullptr;
        if (b->missing != isMissing) { b->missing = isMissing; b->repaint(); changed = true; }
        // lit when it is installed and on; a bypassed or missing plugin is dark (a missing one reads in red)
        const bool lit = slot.instance != nullptr && ! slot.bypass;
        if (b->getToggleState() != lit) { b->setToggleState (lit, juce::dontSendNotification); changed = true; }
        const auto tip = isMissing ? juce::String ("Not installed on this computer: its name is in red. It passes the audio through and keeps its settings.")
                                   : juce::String ("Click: open its window. Shift-click: bypass. Right-click: the menu.");
        if (b->getTooltip() != tip) b->setTooltip (tip);
    }
    const auto correction = juce::String (session.monitorBypass ? "Bypass" : "Correction on");
    if (monitorBypassButton.getButtonText() != correction) { monitorBypassButton.setButtonText (correction); changed = true; }
    if (monitorBypassButton.getToggleState() != ! session.monitorBypass) { monitorBypassButton.setToggleState (! session.monitorBypass, juce::dontSendNotification); changed = true; }
    const double latMs = monitorLatencyMs();
    // the end of play waits for the chain, so a new latency moves it, also while it plays. Only then: the timer comes here 30 times a second, and
    // syncTransport takes the session's lock, which a render holds for its whole run
    if (monitorLatencyCacheSamples != syncedMonitorLatency && ! session.renderRunning())
    {
        syncedMonitorLatency = monitorLatencyCacheSamples;
        syncTransport();
    }
    if (std::abs (latMs - lastMonitorLatencyMs) > 1e-6)
    {
        lastMonitorLatencyMs = latMs;
        changed = true;
    }
    if (changed)
    {
        repaint (monitorStrip);
        repaint (noteStrip);
    }
}

// The menu of a monitor plugin: its window, its bypass, wet/dry, its place, and its removal (the chain is saved after each).
void MainComponent::showMonitorMenu (int index)
{
    juce::String error;
    auto* slot = session.monitorSlotAt (index, error);
    if (slot == nullptr) return;
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    const bool missing = slot->instance == nullptr, bypassed = slot->bypass;
    const int count = (int) session.monitor.size();
    juce::PopupMenu menu;
    menu.addSectionHeader (slot->plugin + (missing ? "  (not installed)" : bypassed ? "  (bypassed)" : "") + slotWetSuffix (slot->wet));
    menu.addItem ("Open", ! missing, false, [safe, slot]
    {
        if (safe == nullptr) return;
        for (int i = 0; i < (int) safe->session.monitor.size(); ++i)
            if (safe->session.monitor[(size_t) i].get() == slot) { safe->openEditor (-1, i); return; }
    });
    menu.addItem ("Controllers (Generic UI)...", ! missing, false, [safe, slot]
    {
        if (safe == nullptr) return;
        for (int i = 0; i < (int) safe->session.monitor.size(); ++i)
            if (safe->session.monitor[(size_t) i].get() == slot) { safe->openEditor (-1, i, true); return; }
    });
    menu.addItem (bypassed ? "Switch on" : "Bypass", [safe, slot, bypassed]
    {
        if (safe == nullptr) return;
        for (int i = 0; i < (int) safe->session.monitor.size(); ++i)
            if (safe->session.monitor[(size_t) i].get() == slot) { safe->setMonitorPluginBypass (i, ! bypassed); return; }
    });
    addWetDryMenu (menu, -1, index, slot->wet);
    menu.addSeparator();
    menu.addItem ("Move left", index > 0, false, [safe, index] { if (safe != nullptr) safe->moveMonitorPlugin (index, index - 1); });
    menu.addItem ("Move right", index < count - 1, false, [safe, index] { if (safe != nullptr) safe->moveMonitorPlugin (index, index + 1); });
    menu.addSeparator();
    menu.addItem ("Remove", [safe, slot]
    {
        if (safe == nullptr) return;
        for (int i = 0; i < (int) safe->session.monitor.size(); ++i)
            if (safe->session.monitor[(size_t) i].get() == slot) { safe->removeMonitorPlugin (i); return; }
    });
    menu.showMenuAsync (juce::PopupMenu::Options());
}

// The plugins to add to the monitor chain: opens the searchable PluginPicker anchored at the '+' button.
void MainComponent::showAddMonitorMenu()
{
    if (! monitorLoaded)
    {
        showError (monitorProblem.isNotEmpty() ? "The monitor chain could not be read, so it is not changed: " + monitorProblem
                                               : juce::String ("The monitor chain is read after the plugin scan has finished."));
        return;
    }
    if (session.catalog.names().isEmpty())
    {
        juce::PopupMenu menu;
        menu.addItem ("No plugin found: use PLUGINS", false, false, nullptr);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&monitorAddButton));
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    openPluginPicker (monitorAddButton.getBounds(), [safe] (const juce::String& n)
    {
        if (safe != nullptr) safe->addMonitorPlugin (n);
    });
}

// ---- autosave and recovery ----------------------------------------------------------------------------------------------------------
juce::File MainComponent::autosaveFileFor (const juce::File& project) const
{
    return project.getSiblingFile (project.getFileName() + ".autosave");   // "mix.olympus.autosave": never a project (saveTo adds .olympus, the chooser filters *.olympus)
}

juce::File MainComponent::untitledAutosaveFile() const
{
    return opts.settingsFile.getSiblingFile ("autosave-untitled.olympus");
}

juce::File MainComponent::autosaveFile() const
{
    return session.projectFile != juce::File() ? autosaveFileFor (session.projectFile) : untitledAutosaveFile();
}

// Writes the project to its autosave file (Session::saveCopy: the session keeps its name, file and dirty flag). Nothing when there are no
// changes, or while a render holds the session.
bool MainComponent::autosaveNow()
{
    if (! session.dirty || session.renderRunning())
        return false;
    juce::String error;
    if (! session.saveCopy (autosaveFile(), error))
    {
        // one message per failure streak, not one every interval
        if (! autosaveFailing) showError ("Autosave failed: " + error);
        autosaveFailing = true;
        return false;
    }
    autosaveFailing = false;
    declinedAutosave = juce::File();   // the file is this session's work now
    return true;
}

// Deletes the autosave of the session as it is now (its project's, or the untitled one). Another project's autosave is never touched.
void MainComponent::deleteAutosaves()
{
    deleteUnlessDeclined (autosaveFile());
}

// Deletes the autosave of work that was discarded, but not one that OPEN offered and the user declined: that was never this session's.
void MainComponent::deleteUnlessDeclined (const juce::File& autosave)
{
    if (autosave != declinedAutosave)
        autosave.deleteFile();
}

bool MainComponent::offerRecovery (bool opened)
{
    // a named project's autosave counts when it is newer than the project; an untitled one counts when it exists
    juce::File autosave, project;
    if (session.projectFile != juce::File())
    {
        const auto named = autosaveFileFor (session.projectFile);
        if (named.existsAsFile() && named.getLastModificationTime() > session.projectFile.getLastModificationTime())
        {
            autosave = named;
            project = session.projectFile;
        }
    }
    // (after an OPEN only the project's own one is about what was opened)
    if (autosave == juce::File() && ! opened && untitledAutosaveFile().existsAsFile())
        autosave = untitledAutosaveFile();
    if (autosave == juce::File())
        return false;
    bool open = false;
    {
        const DialogBusy busy (dialogOpen);
        open = askRecover && askRecover (opened ? "Olympus found unsaved work on " + project.getFileName() + " that is newer than the project. Open it?"
                                                : juce::String ("Olympus found unsaved work from the last session. Open it?"));
    }
    if (open)
    {
        if (! recoverFrom (autosave, project))
            declinedAutosave = autosave;   // it could not be read, but it is still the user's only copy of that work
    }
    else if (opened)
        declinedAutosave = autosave;   // kept, and offered again at the next open
    else
        autosave.deleteFile();   // Ignore: the work is dropped
    return true;
}

// Loads an autosave as the session, with changes, and the project file it belongs to (none for an untitled one), so the next Save writes
// the real file. The settings keep the project as the last one opened.
bool MainComponent::recoverFrom (const juce::File& autosave, const juce::File& project)
{
    stopRecording();
    closeTrackEditors();
    source.halt();
    const auto pedal = Settings::projectPedalFile (opts.settingsFile);
    pedal.getParentDirectory().createDirectory();
    pedal.replaceWithText ("recovering the last project\n");
    struct PedalGuard { juce::File f; ~PedalGuard() { f.deleteFile(); } } pedalGuard { pedal };
    juce::String error;
    if (! session.load (autosave, error))
    {
        showError (error);
        return false;
    }
    lastEditorHash = 0;
    // A named project was opened just before (offerRecovery): the time its open read stays, so a change made since then, while the user was asked
    // or while this loaded, is still one that a save asks about.
    if (project == juce::File()) loadedProjectMtime = juce::Time();
    session.projectFile = project;
    session.dirty = true;
    editor.clearUndo();
    clearMasterClip();
    adoptDeviceRate();
    arrange.selected = {};
    arrange.selectedMidi = {};
    if (pianoRoll.isVisible())
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
        resized();
    }
    seek (0);
    refreshNow();
    arrange.zoomToFit();
    arrange.repaint();
    if (session.warnings.size() > 0)
        showError ("Recovered with notes:\n\n" + session.warnings.joinIntoString ("\n"));
    return true;
}

bool MainComponent::hasOpenTrackEditor() const
{
    for (const auto& [key, win] : windows)
    {
        bool isMonitor = false;
        for (const auto& m : session.monitor)
            if (m.get() == key.first) { isMonitor = true; break; }
        if (! isMonitor)
            return true;
    }
    return false;
}

juce::int64 MainComponent::trackPluginStateHash() const
{
    juce::uint64 h = 14695981039346656037ULL;
    auto hashSlot = [&h, this] (const Slot& s)
    {
        const auto mb = session.stateOf (s);
        const auto* data = static_cast<const juce::uint8*> (mb.getData());
        const size_t n = mb.getSize();
        h ^= (juce::uint64) n;
        h *= 1099511628211ULL;
        for (size_t i = 0; i < n; ++i)
        {
            h ^= data[i];
            h *= 1099511628211ULL;
        }
    };
    for (const auto& t : session.tracks)
    {
        if (t->instrument != nullptr)
            hashSlot (*t->instrument);
        for (const auto& s : t->chain)
            hashSlot (*s);
    }
    for (const auto& s : session.masterChain)
        hashSlot (*s);
    return h == 0 ? 1 : (juce::int64) h;
}

bool MainComponent::checkExternalProjectChange()
{
    if (session.projectFile == juce::File() || session.renderRunning() || dialogOpen || closingTake || recorder.isRecording() || isPlaying()
        || masterGesture != nullptr || masterFader.isMouseButtonDown() || arrange.isInteracting() || mixer.isInteracting())
        return false;
    if (! session.projectFile.existsAsFile())
        return false;
    const auto mtime = session.projectFile.getLastModificationTime();
    if (loadedProjectMtime == juce::Time())
    {
        loadedProjectMtime = mtime;
        return false;
    }
    if (mtime == loadedProjectMtime)
        return false;
    if (hasOpenTrackEditor())
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked())
            return false;
        const auto hash = trackPluginStateHash();
        if (lastEditorHash != 0 && hash != lastEditorHash)
            session.dirty = true;
        lastEditorHash = hash;
    }
    if (session.dirty)
    {
        bool reload = false;
        {
            const DialogBusy busy (dialogOpen);
            reload = askReload && askReload ("The project file was changed on disk (for example by the MCP server). Reload it and lose the unsaved changes in this window?");
        }
        if (! reload)
        {
            loadedProjectMtime = mtime;
            return false;
        }
    }
    const auto file = session.projectFile;
    const auto discarded = autosaveFile();
    if (! openProject (file))
    {
        loadedProjectMtime = mtime; // a file that cannot be opened is not retried on every tick (each try halts the transport)
        return false;
    }
    loadedProjectMtime = mtime;
    deleteUnlessDeclined (discarded);
    return true;
}
} // namespace olympus::gui
