// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Plugins and tracks, from the window.

#include "MainComponentShared.h"

namespace olympus::gui
{
// ---- plugins and tracks ------------------------------------------------------------------------------------------------------
void MainComponent::showPluginsMenu()
{
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu;
    menu.addSectionHeader ("Found: " + juce::String (session.catalog.names().size()) + " plugins");
    for (auto& n : session.catalog.names()) menu.addItem (n, false, false, nullptr);
    menu.addSeparator();
    menu.addItem ("Suite plugins only", true, settings.scanSuiteOnly, [safe]
    {
        if (safe == nullptr) return;
        safe->settings.scanSuiteOnly = ! safe->settings.scanSuiteOnly;
        safe->session.catalog.setSuiteOnly (safe->settings.scanSuiteOnly);
        safe->settings.saveShared (safe->opts.settingsFile);
        safe->requestRefresh();
    });
    menu.addItem ("Run tracks in parallel", true, settings.parallelTracks, [safe] { if (safe != nullptr) safe->setParallelTracks (! safe->settings.parallelTracks); });
    takeLibraries();
    juce::PopupMenu sounds;
    for (const auto& n : session.catalog.names())
        if (! session.catalog.isSuite (n))
            sounds.addItem (n + (session.catalog.isUnlicensed (n) ? " (not licensed)" : ""), true, session.catalog.libraryOf (n) != nullptr, [safe, n] { if (safe != nullptr) safe->openSoundsDialog (n); });
    menu.addSubMenu ("Sounds I have", sounds, sounds.getNumItems() > 0);
    menu.addItem ("Look in a folder...", [safe] { if (safe != nullptr) safe->chooseFolder(); });
    menu.addItem ("Rescan plugins", [safe] { if (safe != nullptr) { safe->scanPlugins (true); safe->requestRefresh(); } });
    if (! session.catalog.blacklisted().isEmpty())
        menu.addItem ("Forget blacklisted plugins", [safe] { if (safe != nullptr) { safe->session.catalog.clearBlacklist(); safe->scanPlugins (true); safe->requestRefresh(); } });
    if (monitorChainSkipped())
        menu.addItem ("Load saved monitor chain", [safe] { if (safe != nullptr) { safe->loadSkippedMonitorChain(); safe->requestRefresh(); } });
    if (! settings.pluginFolders.isEmpty())
    {
        menu.addSeparator();
        menu.addSectionHeader ("Folders");
        for (auto& f : settings.pluginFolders)
            menu.addItem ("Forget " + juce::File (f).getFileName(), [safe, f]
            {
                if (safe == nullptr) return;
                safe->settings.pluginFolders.removeString (f);
                safe->settings.saveShared (safe->opts.settingsFile);
                safe->scanPlugins();
            });
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&pluginsButton));
}

void MainComponent::takeLibraries()
{
    settings.refreshShared (opts.settingsFile);
    session.catalog.setUnlicensed (settings.unlicensedPlugins);
    session.catalog.setLibraries (settings.libraries);
}

void MainComponent::openSoundsDialog (const juce::String& plugin)
{
    if (dialogOpen) return;
    takeLibraries();
    SoundsDialog d;
    if (const auto* e = session.catalog.libraryOf (plugin))
    {
        d.have = e->have.joinIntoString (", ");
        d.missing = e->missing.joinIntoString (", ");
        d.complete = e->complete;
    }
    d.licensed = ! session.catalog.isUnlicensed (plugin);
    if (chooseSounds)
    {
        auto answer = d;
        if (chooseSounds (plugin, answer)) applySounds (plugin, d, answer);
        return;
    }
    dialogOpen = true;
    auto* box = new juce::AlertWindow ("Sounds I have in " + plugin,
                                       "The models, kits or libraries of this plugin, with commas between them. An agent that works in Olympus reads this and leaves the ones you do not have alone.",
                                       juce::MessageBoxIconType::NoIcon);
    box->addTextEditor ("have", d.have, "I have");
    box->addTextEditor ("missing", d.missing, "I do not have");
    box->addComboBox ("complete", { "There may be more: ask me", "That is all I have" }, "The first list");
    box->getComboBoxComponent ("complete")->setSelectedItemIndex (d.complete ? 1 : 0, juce::dontSendNotification);
    box->addComboBox ("licensed", { "Licensed", "Not licensed" }, "The plugin itself");
    box->getComboBoxComponent ("licensed")->setSelectedItemIndex (d.licensed ? 0 : 1, juce::dontSendNotification);
    box->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    box->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    box->enterModalState (true, juce::ModalCallbackFunction::create ([safe, box, plugin, d] (int result)
    {
        if (safe != nullptr) safe->dialogOpen = false;
        if (safe == nullptr || result != 1) return;
        const SoundsDialog answer { box->getTextEditorContents ("have"), box->getTextEditorContents ("missing"), box->getComboBoxComponent ("complete")->getSelectedItemIndex() == 1,
                                    box->getComboBoxComponent ("licensed")->getSelectedItemIndex() == 0 };
        safe->applySounds (plugin, d, answer);
    }), true);
}

// Only what the user changed in the dialog is written, on what the file holds now: the server may have added a sound while it was open.
void MainComponent::applySounds (const juce::String& plugin, const SoundsDialog& before, const SoundsDialog& answer)
{
    const auto have = library::typed (answer.have), missing = library::typed (answer.missing);
    juce::String problem;
    for (const auto* list : { &have, &missing })
        for (const auto& n : *list)
            if (problem.isEmpty()) problem = library::nameProblem (n);
    for (const auto& n : have)
        if (problem.isEmpty() && library::indexOf (missing, n) >= 0) problem = "'" + n + "' is on both lists.";
    if (problem.isEmpty() && answer.complete && have.isEmpty()) problem = "\"That is all I have\" needs the sounds you have. If you have none, choose \"Not licensed\".";
    if (problem.isNotEmpty()) { showError (problem + " Nothing was changed."); return; }
    settings.saveShared (opts.settingsFile, [&] (Settings& s)
    {
        library::Entry e;
        if (const auto* old = library::find (s.libraries, plugin)) e = *old;
        e.plugin = plugin;
        const bool complete = answer.complete != before.complete ? answer.complete : e.complete; // before a name is taken out: an empty list drops it
        for (const auto& text : { before.have, before.missing })
            for (const auto& n : library::typed (text))
                if (library::indexOf (have, n) < 0 && library::indexOf (missing, n) < 0) e.forget (n);
        const auto hadHave = library::typed (before.have), hadMissing = library::typed (before.missing);
        for (const auto& n : have) if (! hadHave.contains (n)) e.put (n, true);
        for (const auto& n : missing) if (! hadMissing.contains (n)) e.put (n, false);
        e.complete = complete;
        if (e.have.isEmpty()) e.complete = false;
        if (e.have.size() + e.missing.size() > library::kMaxSounds) { problem = "At most " + juce::String (library::kMaxSounds) + " sounds are kept for one plugin."; return; }
        if (library::find (s.libraries, plugin) == nullptr && ! e.empty() && (int) s.libraries.size() >= library::kMaxPlugins) { problem = "Sounds are kept for at most " + juce::String (library::kMaxPlugins) + " plugins."; return; }
        library::replace (s.libraries, e);
        if (answer.licensed == before.licensed) return;
        s.unlicensedPlugins.removeString (plugin, true);
        if (! answer.licensed) s.unlicensedPlugins.add (plugin);
    });
    if (problem.isNotEmpty()) showError (problem + " Nothing was changed.");
    session.catalog.setUnlicensed (settings.unlicensedPlugins);
    session.catalog.setLibraries (settings.libraries);
}

void MainComponent::setParallelTracks (bool on)
{
    if (refusedByRender()) return;   // the switch takes the session's lock, which a render holds
    settings.saveShared (opts.settingsFile, [on] (Settings& s) { s.parallelTracks = on; });
    session.setParallelTracks (on);
    requestRefresh();
}

void MainComponent::copyChain (int from, int to)
{
    if (refusedByRender()) return;
    if (recorder.isRecording())
    {
        showError ("Stop the recording before you copy a track's plugins.");
        return;
    }
    closeTrackEditors();
    juce::String error;
    juce::StringArray dropped;
    if (! editor.copyChain (from, { to }, error, &dropped)) showError (error);
    else if (! dropped.isEmpty()) showError (dropped.joinIntoString ("\n"));
    updateTitle();
    requestRefresh();
}

void MainComponent::choosePoint (int track, int slotIndex, bool postFader)
{
    if (refusedByRender()) return;
    juce::String error;
    if (! editor.setPluginPoint (track, slotIndex, postFader, error)) showError (error);
    updateTitle();
    requestRefresh();
}

// Only a track has an insert point: the master's and the monitor's chains have no fader inside them.
void MainComponent::addPointItem (juce::PopupMenu& menu, int track, int slotIndex, bool postFader)
{
    if (track < 0) return;
    menu.addItem ("After the fader", true, postFader, [safe = juce::Component::SafePointer<MainComponent> (this), track, slotIndex, postFader]
    {
        if (safe != nullptr) safe->choosePoint (track, slotIndex, ! postFader);
    });
}

void MainComponent::markDirty()
{
    session.dirty = true;
    updateTitle();
}

void MainComponent::chooseWet (int track, int slotIndex, float wet)
{
    juce::String error;
    if (! editor.setPluginWet (track, slotIndex, wet, error))
    {
        showError (error);
        return;
    }
    if (track == -1)
    {
        saveMonitorChain();
        refreshMonitorStrip();
    }
    else
    {
        updateTitle();
        requestRefresh();
    }
}

void MainComponent::addWetDryMenu (juce::PopupMenu& menu, int track, int slotIndex, float currentWet)
{
    juce::PopupMenu wetMenu;
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    static constexpr float kWetPresets[] = { 1.0f, 0.75f, 0.50f, 0.25f, 0.10f, 0.0f };
    for (const float w : kWetPresets)
    {
        const int pct = juce::roundToInt (w * 100.0f);
        const bool ticked = std::abs (currentWet - w) <= 0.01f;
        wetMenu.addItem (juce::String (pct) + "%", true, ticked, [safe, track, slotIndex, w]
        {
            if (safe != nullptr)
                safe->chooseWet (track, slotIndex, w);
        });
    }
    menu.addSubMenu ("Wet / Dry", wetMenu);
}

void MainComponent::addSidechainMenu (juce::PopupMenu& menu, int track, int slotIndex, int currentSource)
{
    if (track < 0)
        return;
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu scMenu;
    scMenu.addItem ("None", true, currentSource == -1, [safe, track, slotIndex]
    {
        if (safe == nullptr) return;
        juce::String error;
        if (! safe->editor.setSlotSidechain (track, slotIndex, -1, error))
            safe->showError (error);
        safe->requestRefresh();
    });
    const int n = (int) session.tracks.size();
    for (int src = 0; src < n; ++src)
    {
        if (src == track) continue;
        juce::String scErr;
        const bool allowed = session.checkSidechainRoute (track, slotIndex, src, scErr);   // greyed out for a plugin with no sidechain input
        const auto label = "Track " + juce::String (src + 1) + ": " + session.tracks[(size_t) src]->name
                           + (session.tracks[(size_t) src]->isBus() ? " (Bus)" : "");
        scMenu.addItem (label, allowed, currentSource == src, [safe, track, slotIndex, src]
        {
            if (safe == nullptr) return;
            juce::String error;
            if (! safe->editor.setSlotSidechain (track, slotIndex, src, error))
                safe->showError (error);
            safe->requestRefresh();
        });
    }
    menu.addSubMenu ("Sidechain", scMenu);
}

void MainComponent::openPluginPicker (juce::Rectangle<int> anchor, std::function<void (const juce::String&)> onPick)
{
    openPluginPicker (anchor, PluginPicker::FilterMode::All, std::move (onPick));
}

void MainComponent::openPluginPicker (juce::Rectangle<int> anchor, PluginPicker::FilterMode filter, std::function<void (const juce::String&)> onPick)
{
    if (PluginPicker::entriesFromCatalog (session.catalog, filter).empty())
    {
        juce::PopupMenu emptyMenu;
        emptyMenu.addItem (filter == PluginPicker::FilterMode::Instruments
                               ? "No instrument plugin found: use PLUGINS"
                               : "No plugin found: use PLUGINS",
                           false, false, nullptr);
        emptyMenu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (anchor)));
        return;
    }
    closePluginPicker();
    auto picker = std::make_unique<PluginPicker> (session.catalog, filter, std::move (onPick));
    auto& box = juce::CallOutBox::launchAsynchronously (std::move (picker), anchor, this);
    pickerBox = &box;
}

void MainComponent::showAddPluginMenu (int track)
{
    if (! juce::isPositiveAndBelow (track, (int) session.tracks.size())) return;
    if (session.tracks[(size_t) track]->frozen)
    {
        showError ("Unfreeze track to edit plugins.");
        return;
    }
    if (session.catalog.names().isEmpty())
    {
        juce::PopupMenu menu;
        menu.addItem ("No plugin found: use PLUGINS", false, false, nullptr);
        menu.showMenuAsync (juce::PopupMenu::Options());
        return;
    }
    const auto pos = getMouseXYRelative();
    const auto anchor = getLocalBounds().contains (pos)
                        ? juce::Rectangle<int> (pos.x, pos.y, 1, 1)
                        : juce::Rectangle<int> (arrange.getX() + 120, arrange.getY() + 40, 1, 1);
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    openPluginPicker (anchor, [safe, track] (const juce::String& n)
    {
        if (safe == nullptr) return;
        if (! juce::isPositiveAndBelow (track, (int) safe->session.tracks.size())) return;
        juce::String error;
        if (! safe->editor.addPlugin (track, n, -1, error)) safe->showError (error);
        safe->requestRefresh();
    });
}

// The FX menu of a track: one submenu per plugin (its first item opens the plugin's window, then bypass, wet/dry, sidechain, move and remove), Add plugin, Output, Aux Sends, and Freeze/Unfreeze track.
void MainComponent::showTrackMenu (int track)
{
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu;
    bool frozen = false;
    bool isBus = false;
    bool isMidi = false;
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked())
            return;
        if (! juce::isPositiveAndBelow (track, (int) session.tracks.size()))
            return;
        const auto& trk = *session.tracks[(size_t) track];
        frozen = trk.frozen;
        isBus = trk.isBus();
        isMidi = trk.isMidi;
        const auto& chain = trk.chain;
        const int count = (int) chain.size();

        if (count == 0)
            menu.addItem ("No plugins on this track yet", false, false, nullptr);
        for (int s = 0; s < count; ++s)
        {
            const bool missing = chain[(size_t) s]->instance == nullptr;
            const bool bypassed = chain[(size_t) s]->bypass;
            const float wet = chain[(size_t) s]->wet;
            const bool hasSidechain = ! missing && chain[(size_t) s]->instance->getTotalNumInputChannels() > 2;
            const int scTrack = chain[(size_t) s]->sidechainTrack;
            juce::PopupMenu sub;
            sub.addItem ("Open", ! missing && ! frozen, false, [safe, track, s] { if (safe != nullptr) safe->openEditor (track, s); });
            sub.addItem ("Controllers (Generic UI)...", ! missing && ! frozen, false, [safe, track, s] { if (safe != nullptr) safe->openEditor (track, s, true); });
            sub.addItem (bypassed ? "Switch on" : "Bypass", ! frozen, false, [safe, track, s, bypassed]
            {
                if (safe == nullptr) return;
                juce::String error;
                if (! safe->editor.bypassPlugin (track, s, ! bypassed, error)) safe->showError (error);
                safe->requestRefresh();
            });
            if (! frozen)
            {
                addWetDryMenu (sub, track, s, wet);
                addPointItem (sub, track, s, chain[(size_t) s]->postFader);
            }
            if (! frozen && hasSidechain)
                addSidechainMenu (sub, track, s, scTrack);
            sub.addItem ("Move earlier", ! frozen && s > 0, false, [safe, track, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String e;
                safe->editor.movePlugin (track, s, s - 1, e);
                safe->requestRefresh();
            });
            sub.addItem ("Move later", ! frozen && s < count - 1, false, [safe, track, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String e;
                safe->editor.movePlugin (track, s, s + 1, e);
                safe->requestRefresh();
            });
            sub.addSeparator();
            sub.addItem ("Remove", ! frozen, false, [safe, track, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String error;
                if (! safe->editor.removePlugin (track, s, error)) safe->showError (error);
                safe->requestRefresh();
            });
            menu.addSubMenu (chain[(size_t) s]->plugin + (missing ? "  (not installed)" : bypassed ? "  (bypassed)" : "") + slotWetSuffix (wet) + (chain[(size_t) s]->postFader ? "  (after the fader)" : ""), sub);
        }
        menu.addSeparator();
        menu.addItem ("Add plugin...", ! frozen, false, [safe, track] { if (safe != nullptr) safe->showAddPluginMenu (track); });
        if (frozen)
            menu.addItem ("Unfreeze track to edit plugins", false, false, nullptr);

        // Output routing submenu (Master or any non-self Bus track)
        juce::PopupMenu outMenu;
        outMenu.addItem ("Master", true, trk.outputTrack == -1, [safe, track]
        {
            if (safe == nullptr) return;
            juce::String error;
            if (! safe->editor.setTrackOutput (track, -1, error)) safe->showError (error);
            safe->requestRefresh();
        });
        for (int b = 0; b < (int) session.tracks.size(); ++b)
        {
            if (b == track || ! session.tracks[(size_t) b]->isBus())
                continue;
            const auto busLabel = "Track " + juce::String (b + 1) + ": " + session.tracks[(size_t) b]->name;
            outMenu.addItem (busLabel, true, trk.outputTrack == b, [safe, track, b]
            {
                if (safe == nullptr) return;
                juce::String error;
                if (! safe->editor.setTrackOutput (track, b, error)) safe->showError (error);
                safe->requestRefresh();
            });
        }
        menu.addSeparator();
        menu.addSubMenu ("Output", outMenu);

        // Aux Sends submenu
        juce::PopupMenu sendsMenu;
        bool anyBus = false;
        for (int b = 0; b < (int) session.tracks.size(); ++b)
        {
            if (b == track || ! session.tracks[(size_t) b]->isBus())
                continue;
            anyBus = true;
            int sendIdx = -1;
            AuxSend cur;
            for (int si = 0; si < (int) trk.sends.size(); ++si)
            {
                if (trk.sends[(size_t) si].targetTrack == b)
                {
                    sendIdx = si;
                    cur = trk.sends[(size_t) si];
                    break;
                }
            }
            juce::PopupMenu busMenu;
            if (sendIdx < 0)
            {
                for (float db : { 0.0f, -6.0f, -12.0f })
                {
                    busMenu.addItem ("Send at " + juce::String (juce::roundToInt (db)) + " dB", true, false, [safe, track, b, db]
                    {
                        if (safe == nullptr) return;
                        juce::String error;
                        if (! safe->editor.setTrackSend (track, b, db, false, false, error)) safe->showError (error);
                        safe->requestRefresh();
                    });
                }
            }
            else
            {
                for (float db : { 0.0f, -6.0f, -12.0f })
                {
                    const bool ticked = std::abs (cur.levelDb - db) < 0.05f;
                    busMenu.addItem (juce::String (juce::roundToInt (db)) + " dB", true, ticked, [safe, track, b, db, pre = cur.preFader, mute = cur.mute]
                    {
                        if (safe == nullptr) return;
                        juce::String error;
                        if (! safe->editor.setTrackSend (track, b, db, pre, mute, error)) safe->showError (error);
                        safe->requestRefresh();
                    });
                }
                busMenu.addSeparator();
                busMenu.addItem ("Pre-fader", true, cur.preFader, [safe, track, b, lvl = cur.levelDb, pre = cur.preFader, mute = cur.mute]
                {
                    if (safe == nullptr) return;
                    juce::String error;
                    if (! safe->editor.setTrackSend (track, b, lvl, ! pre, mute, error)) safe->showError (error);
                    safe->requestRefresh();
                });
                busMenu.addItem ("Mute", true, cur.mute, [safe, track, b, lvl = cur.levelDb, pre = cur.preFader, mute = cur.mute]
                {
                    if (safe == nullptr) return;
                    juce::String error;
                    if (! safe->editor.setTrackSend (track, b, lvl, pre, ! mute, error)) safe->showError (error);
                    safe->requestRefresh();
                });
                busMenu.addSeparator();
                busMenu.addItem ("Remove", true, false, [safe, track, sendIdx]
                {
                    if (safe == nullptr) return;
                    juce::String error;
                    if (! safe->editor.removeTrackSend (track, sendIdx, error)) safe->showError (error);
                    safe->requestRefresh();
                });
            }
            auto busLabel = "Track " + juce::String (b + 1) + ": " + session.tracks[(size_t) b]->name;
            if (sendIdx >= 0)
                busLabel += " (" + juce::String (cur.levelDb, 1) + " dB" + (cur.preFader ? ", pre" : "") + (cur.mute ? ", muted" : "") + ")";
            sendsMenu.addSubMenu (busLabel, busMenu);
        }
        if (! anyBus)
            sendsMenu.addItem ("No bus tracks yet", false, false, nullptr);
        menu.addSubMenu ("Aux Sends", sendsMenu);
    }

    if (! isBus || frozen)
    {
        menu.addSeparator();
        menu.addItem (frozen ? "Unfreeze track" : "Freeze track", [safe, track, frozen]
        {
            if (safe == nullptr) return;
            if (safe->session.renderRunning())
            {
                safe->showError ("A render is running: wait for it or cancel it first.");
                return;
            }
            if (safe->recorder.isRecording() || safe->closingTake)
            {
                safe->showError ("Stop the recording before freezing or unfreezing a track.");
                return;
            }
            juce::String error;
            if (frozen)
            {
                if (! safe->editor.unfreezeTrack (track, error))
                    safe->showError (error);
            }
            else
            {
                safe->closeTrackEditors();
                juce::File folder;
                juce::String trackName;
                {
                    const juce::ScopedLock sl (safe->session.lock);
                    if (! juce::isPositiveAndBelow (track, (int) safe->session.tracks.size()))
                        return;
                    const auto projName = juce::File::createLegalFileName (safe->session.name.isNotEmpty() ? safe->session.name : "Untitled");
                    folder = safe->session.projectFile != juce::File()
                                 ? safe->session.projectFile.getParentDirectory().getChildFile (projName + " Frozen")
                                 : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Olympus Frozen");
                    trackName = safe->session.tracks[(size_t) track]->name;
                }
                const auto trackLegal = juce::File::createLegalFileName (trackName.isNotEmpty() ? trackName : ("Track " + juce::String (track + 1)));
                const auto targetWav = folder.getNonexistentChildFile (juce::String (track + 1).paddedLeft ('0', 2) + "-" + trackLegal + "-frozen", ".wav", false);
                if (! safe->editor.freezeTrack (track, targetWav, error))
                    safe->showError (error);
            }
            safe->requestRefresh();
        });
    }
    if (isMidi)
    {
        menu.addSeparator();
        menu.addItem ("Export track as MIDI...", [safe, track]
        {
            if (safe != nullptr && ! safe->refuseWhileBusy()) safe->chooseAndExportMidi (track, -1);
        });
    }
    menu.showMenuAsync (juce::PopupMenu::Options());
}

void MainComponent::showInstrumentMenu (int track)
{
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu;
    juce::Rectangle<int> anchor;
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked())
            return;
        if (! juce::isPositiveAndBelow (track, (int) session.tracks.size()))
            return;
        const auto& trk = *session.tracks[(size_t) track];
        if (trk.isBus() || ! trk.isMidi)
            return;
        const bool frozen = trk.frozen;
        if (auto* btn = arrange.instrumentButton (track))
            anchor = getLocalArea (btn, btn->getLocalBounds());
        if (anchor.isEmpty())
            anchor = juce::Rectangle<int> (arrange.getX() + 60, arrange.getY() + 80, 1, 1);

        auto pickInstrument = [safe, track, anchor]
        {
            if (safe == nullptr) return;
            if (safe->session.renderRunning())
            {
                safe->showError ("A render is running: wait for it or cancel it first.");
                return;
            }
            if (! juce::isPositiveAndBelow (track, (int) safe->session.tracks.size())) return;
            if (safe->session.tracks[(size_t) track]->frozen)
            {
                safe->showError ("Unfreeze track to edit plugins.");
                return;
            }
            safe->openPluginPicker (anchor, PluginPicker::FilterMode::Instruments, [safe, track] (const juce::String& n)
            {
                if (safe == nullptr) return;
                if (safe->session.renderRunning())
                {
                    safe->showError ("A render is running: wait for it or cancel it first.");
                    return;
                }
                if (! juce::isPositiveAndBelow (track, (int) safe->session.tracks.size())) return;
                juce::String error;
                int lanes = 0;
                if (! safe->editor.setTrackInstrument (track, n, error, &lanes)) safe->showError (error);
                safe->tellLanesRemoved (lanes);
                safe->requestRefresh();
            });
        };

        if (trk.instrument != nullptr)
        {
            const bool missing = trk.instrument->instance == nullptr;
            const bool bypassed = trk.instrument->bypass;
            menu.addItem ("Open " + trk.instrument->plugin, ! missing && ! frozen, false,
                          [safe, track] { if (safe != nullptr) safe->openInstrumentEditor (track); });
            menu.addItem ("Controllers (Generic UI)...", ! missing && ! frozen, false,
                          [safe, track] { if (safe != nullptr) safe->openInstrumentEditor (track, true); });
            menu.addItem (bypassed ? "Switch on" : "Bypass", ! frozen, false, [safe, track, bypassed]
            {
                if (safe == nullptr) return;
                if (safe->session.renderRunning()) { safe->showError ("A render is running: wait for it or cancel it first."); return; }
                juce::String error;
                if (! safe->editor.bypassTrackInstrument (track, ! bypassed, error)) safe->showError (error);
                safe->requestRefresh();
            });
            menu.addSeparator();
            menu.addItem ("Change instrument...", ! frozen, false, pickInstrument);
            menu.addItem ("Remove instrument (use BasicSynth)", ! frozen, false, [safe, track]
            {
                if (safe == nullptr) return;
                if (safe->session.renderRunning()) { safe->showError ("A render is running: wait for it or cancel it first."); return; }
                safe->closeTrackEditors();
                juce::String error;
                int lanes = 0;
                if (! safe->editor.removeTrackInstrument (track, error, &lanes)) safe->showError (error);
                safe->tellLanesRemoved (lanes);
                safe->requestRefresh();
            });
            if (frozen)
            {
                menu.addSeparator();
                menu.addItem ("Unfreeze track to edit plugins", false, false, nullptr);
            }
        }
        else
        {
            menu.addItem ("Built-in: BasicSynth", false, true, nullptr);
            menu.addSeparator();
            menu.addItem ("Choose instrument...", ! frozen, false, pickInstrument);
            if (frozen)
            {
                menu.addSeparator();
                menu.addItem ("Unfreeze track to edit plugins", false, false, nullptr);
            }
        }
    }
    auto* target = arrange.instrumentButton (track);
    menu.showMenuAsync (target != nullptr ? juce::PopupMenu::Options().withTargetComponent (target)
                                          : juce::PopupMenu::Options().withTargetComponent (&arrange));
}

void MainComponent::showAddMasterPluginMenu()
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
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&masterFxButton));
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    openPluginPicker (masterFxButton.getBounds(), [safe] (const juce::String& n)
    {
        if (safe == nullptr) return;
        if (safe->session.renderRunning())
        {
            safe->showError ("A render is running: wait for it or cancel it first.");
            return;
        }
        juce::String error;
        if (! safe->editor.addMasterPlugin (n, -1, error))
            safe->showError (error);
        safe->requestRefresh();
    });
}

// The FX menu of the master bus: one submenu per plugin (open, bypass, wet/dry, move, remove), and Add plugin.
void MainComponent::showMasterMenu()
{
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu;
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked())
            return;
        const auto& chain = session.masterChain;
        const int count = (int) chain.size();
        if (count == 0)
            menu.addItem ("No plugins on the master bus yet", false, false, nullptr);
        for (int s = 0; s < count; ++s)
        {
            const bool missing = chain[(size_t) s]->instance == nullptr;
            const bool bypassed = chain[(size_t) s]->bypass;
            const float wet = chain[(size_t) s]->wet;
            juce::PopupMenu sub;
            sub.addItem ("Open", ! missing, false, [safe, s] { if (safe != nullptr) safe->openEditor (-2, s); });
            sub.addItem ("Controllers (Generic UI)...", ! missing, false, [safe, s] { if (safe != nullptr) safe->openEditor (-2, s, true); });
            sub.addItem (bypassed ? "Switch on" : "Bypass", [safe, s, bypassed]
            {
                if (safe == nullptr) return;
                juce::String error;
                if (! safe->editor.bypassMasterPlugin (s, ! bypassed, error)) safe->showError (error);
                safe->requestRefresh();
            });
            addWetDryMenu (sub, -2, s, wet);
            sub.addItem ("Move earlier", s > 0, false, [safe, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String e;
                safe->editor.moveMasterPlugin (s, s - 1, e);
                safe->requestRefresh();
            });
            sub.addItem ("Move later", s < count - 1, false, [safe, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String e;
                safe->editor.moveMasterPlugin (s, s + 1, e);
                safe->requestRefresh();
            });
            sub.addSeparator();
            sub.addItem ("Remove", [safe, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String error;
                if (! safe->editor.removeMasterPlugin (s, error)) safe->showError (error);
                safe->requestRefresh();
            });
            menu.addSubMenu (chain[(size_t) s]->plugin + (missing ? "  (not installed)" : bypassed ? "  (bypassed)" : "") + slotWetSuffix (wet), sub);
        }
    }
    menu.addSeparator();
    menu.addItem ("Add plugin...", [safe] { if (safe != nullptr) safe->showAddMasterPluginMenu(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&masterFxButton));
}

void MainComponent::toggleMixer()
{
    const bool show = ! mixer.isVisible();
    if (show && pianoRoll.isVisible())
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
    }
    mixer.setVisible (show);
    mixerButton.setToggleState (show, juce::dontSendNotification);
    if (show)
        mixer.refresh();
    resized();
    repaint();
}

void MainComponent::showMixerSlotMenu (int track, int slot, juce::Rectangle<int> anchor)
{
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu;
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked())
            return;
        const std::vector<std::unique_ptr<Slot>>* chain = nullptr;
        if (track == -2)
            chain = &session.masterChain;
        else if (juce::isPositiveAndBelow (track, (int) session.tracks.size()))
            chain = &session.tracks[(size_t) track]->chain;
        if (chain == nullptr || ! juce::isPositiveAndBelow (slot, (int) chain->size()))
            return;

        const auto& s = (*chain)[(size_t) slot];
        const bool missing = s->instance == nullptr;
        const bool bypassed = s->bypass;
        const float wet = s->wet;
        const int count = (int) chain->size();
        const bool frozen = track >= 0 && session.tracks[(size_t) track]->frozen;

        menu.addItem ("Open", ! missing && ! frozen, false, [safe, track, slot] { if (safe != nullptr) safe->openEditor (track, slot); });
        menu.addItem ("Controllers (Generic UI)...", ! missing && ! frozen, false, [safe, track, slot] { if (safe != nullptr) safe->openEditor (track, slot, true); });
        menu.addItem (bypassed ? "Switch on" : "Bypass", ! frozen, false, [safe, track, slot, bypassed]
        {
            if (safe == nullptr) return;
            juce::String error;
            const bool ok = track == -2 ? safe->editor.bypassMasterPlugin (slot, ! bypassed, error)
                                        : safe->editor.bypassPlugin (track, slot, ! bypassed, error);
            if (! ok) safe->showError (error);
            safe->requestRefresh();
        });
        if (! frozen)
        {
            addWetDryMenu (menu, track, slot, wet);
            addPointItem (menu, track, slot, s->postFader);
        }
        if (! frozen && track >= 0 && ! missing && s->instance->getTotalNumInputChannels() > 2)
            addSidechainMenu (menu, track, slot, s->sidechainTrack);
        menu.addItem ("Move earlier", ! frozen && slot > 0, false, [safe, track, slot]
        {
            if (safe == nullptr) return;
            safe->closeTrackEditors();
            juce::String error;
            const bool ok = track == -2 ? safe->editor.moveMasterPlugin (slot, slot - 1, error)
                                        : safe->editor.movePlugin (track, slot, slot - 1, error);
            if (! ok) safe->showError (error);
            safe->requestRefresh();
        });
        menu.addItem ("Move later", ! frozen && slot < count - 1, false, [safe, track, slot]
        {
            if (safe == nullptr) return;
            safe->closeTrackEditors();
            juce::String error;
            const bool ok = track == -2 ? safe->editor.moveMasterPlugin (slot, slot + 1, error)
                                        : safe->editor.movePlugin (track, slot, slot + 1, error);
            if (! ok) safe->showError (error);
            safe->requestRefresh();
        });
        menu.addSeparator();
        menu.addItem ("Remove", ! frozen, false, [safe, track, slot]
        {
            if (safe == nullptr) return;
            safe->closeTrackEditors();
            juce::String error;
            const bool ok = track == -2 ? safe->editor.removeMasterPlugin (slot, error)
                                        : safe->editor.removePlugin (track, slot, error);
            if (! ok) safe->showError (error);
            safe->requestRefresh();
        });
        if (frozen)
        {
            menu.addSeparator();
            menu.addItem ("Unfreeze track to edit plugins", false, false, nullptr);
        }
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (mixer.localAreaToGlobal (anchor)));
}

// A plugin's slot: a track's chain (track >= 0, or slot == -1 for the track's instrument), the monitor chain (track == -1), or the master chain (track == -2).
Slot* MainComponent::slotOf (int track, int slot, juce::String& error)
{
    if (track >= 0) return slot == -1 ? session.instrumentSlot (track, error) : session.slotAt (track, slot, error);
    if (track == -1) return session.monitorSlotAt (slot, error);
    if (track == -2) return session.masterSlot (slot, error);
    error = "No track " + juce::String (track);
    return nullptr;
}

void MainComponent::openSlotEditor (Slot* s, const juce::String& title, bool isTrackEditor, bool forceGeneric)
{
    const bool useGeneric = forceGeneric || ! s->instance->hasEditor();
    const std::pair<const Slot*, bool> key { s, useGeneric };
    if (auto it = windows.find (key); it != windows.end()) { it->second->toFront (true); return; }
    juce::AudioProcessorEditor* pluginEditor = useGeneric ? static_cast<juce::AudioProcessorEditor*> (new juce::GenericAudioProcessorEditor (*s->instance))
                                                          : s->instance->createEditorAndMakeActive();
    if (pluginEditor == nullptr)
    {
        showError (s->plugin + " has no editor window");   // a plugin that says it has one but gives none: said, not silent
        return;
    }
    // the window that opens now is the first of the project's (a track or the master chain), so the state the timer compares against has to
    // be the state as it is now: the periodic read only runs every 15 ticks, and an edit made and its window closed inside half a second
    // would never be noticed
    const bool firstTrackEditor = isTrackEditor && ! hasOpenTrackEditor();
    const auto winTitle = forceGeneric ? (title + " (Controllers)") : title;
    windows[key] = makeEditorWindow (winTitle, pluginEditor,
                                     [key, safe = juce::Component::SafePointer<MainComponent> (this)]
                                     {
                                         juce::MessageManager::callAsync ([safe, key]
                                         {
                                             if (safe == nullptr) return;
                                             safe->windows.erase (key);
                                             safe->monitorEditorClosed (key.first);   // its state may have changed in the window: saved if it is a monitor plugin
                                         });
                                     });
    if (firstTrackEditor)
    {
        const juce::ScopedTryLock sl (session.lock);
        if (sl.isLocked() && ! session.renderRunning())
            lastEditorHash = trackPluginStateHash();   // the same read as the timer's: a busy lock leaves it to the next look
    }
}

void MainComponent::openEditor (int track, int slot, bool forceGeneric)
{
    if (track >= 0 && slot == -1)
    {
        openInstrumentEditor (track, forceGeneric);
        return;
    }
    if (track >= 0 && juce::isPositiveAndBelow (track, (int) session.tracks.size()) && session.tracks[(size_t) track]->frozen)
    {
        showError ("Unfreeze track to edit plugins.");
        return;
    }
    juce::String error;
    auto* s = slotOf (track, slot, error);
    if (s == nullptr || s->instance == nullptr)
    {
        showError (s == nullptr ? error : "That plugin is not installed here, so there is nothing to open.");
        return;
    }
    const auto owner = track == -1 ? juce::String ("Monitor")
                     : track == -2 ? juce::String ("Master")
                                   : session.tracks[(size_t) track]->name;
    openSlotEditor (s, owner + " - " + s->plugin, track != -1, forceGeneric);
}

void MainComponent::openInstrumentEditor (int track, bool forceGeneric)
{
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    if (! juce::isPositiveAndBelow (track, (int) session.tracks.size()))
    {
        showError ("No track " + juce::String (track));
        return;
    }
    if (session.tracks[(size_t) track]->frozen)
    {
        showError ("Unfreeze track to edit plugins.");
        return;
    }
    juce::String error;
    auto* s = session.instrumentSlot (track, error);
    if (s == nullptr || s->instance == nullptr)
    {
        showError (s == nullptr ? error : "That plugin is not installed here, so there is nothing to open.");
        return;
    }
    openSlotEditor (s, "Track " + juce::String (track + 1) + juce::String::fromUTF8 (" \xe2\x80\x94 ") + s->plugin, true, forceGeneric);
}

void MainComponent::closeEditors() { windows.clear(); }

// The editors of the project's plugins (tracks and master): a monitor plugin's window stays open across NEW and OPEN, and when a track is removed or rendered.
void MainComponent::closeTrackEditors()
{
    for (auto it = windows.begin(); it != windows.end();)
    {
        bool monitorSlot = false;
        for (auto& m : session.monitor)
            monitorSlot = monitorSlot || m.get() == it->first.first;
        it = monitorSlot ? std::next (it) : windows.erase (it);
    }
}
} // namespace olympus::gui
