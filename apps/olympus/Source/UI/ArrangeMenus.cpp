// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// ArrangeView: the menus of the ruler, the markers, the automation lanes and the tracks.

#include "ArrangeShared.h"

namespace olympus::gui
{
juce::PopupMenu ArrangeView::rulerMenuItems (const ArrangeSnapshot& s, const RulerSpot& spot) const
{
    const auto& map = s.tempo;
    juce::PopupMenu menu;
    if (juce::isPositiveAndBelow (spot.tempo, (int) map.points.size()))
    {
        const auto index = (size_t) spot.tempo;
        menu.addItem (setTempoHere, "Tempo " + juce::String (map.points[index].bpm, 1) + "...");
        menu.addItem (rampFromHere, "Glide to the next tempo", index + 1 < map.points.size(), map.rampsFrom (index));
        menu.addItem (removeTempoHere, "Remove this tempo", index > 0);
    }
    else
    {
        const double bar0 = map.barStartBeatAt (spot.beat), unit = 4.0 / map.meterAtBeat (bar0).denominator;
        menu.addItem (setTempoHere, "New tempo at bar " + juce::String (map.barBeatAt (map.beatsToSamples (bar0)).bar) + ", beat " + juce::String (juce::roundToInt ((spot.beat - bar0) / unit) + 1) + "...");
    }
    menu.addSeparator();
    if (juce::isPositiveAndBelow (spot.meter, (int) map.meters.size()))
    {
        menu.addItem (setMeterHere, "Time signature " + meterText (map.meters[(size_t) spot.meter]) + " from bar " + juce::String (spot.bar) + "...");
        menu.addItem (removeMeterHere, "Remove this time signature", spot.meter > 0);
    }
    else
        menu.addItem (setMeterHere, "New time signature from bar " + juce::String (spot.bar) + "...");
    return menu;
}

juce::PopupMenu ArrangeView::rulerMenuForTest (const RulerSpot& spot) const
{
    return rulerMenuItems (snapshot(), spot);
}

// An edit takes the session lock, which a render holds to its end: the window would stand still and Cancel could not be clicked.
bool ArrangeView::refusedByRender()
{
    if (editsHeld && editsHeld()) return true;   // the overlay says why
    if (! session.renderRunning()) return false;
    report ("A render is running: wait for it or cancel it first.");
    return true;
}

void ArrangeView::rulerMenu (const RulerSpot& spot)
{
    if (dialogFlag() || refusedByRender()) return;
    if (headlessDialogs)
    {
        rulerMenuAsked = std::make_unique<RulerSpot> (spot);
        return;
    }
    dialogFlag() = true;
    juce::Component::SafePointer<ArrangeView> safe (this);
    rulerMenuItems (snapshot(), spot).showMenuAsync ({}, [safe, spot] (int result)
    {
        if (safe == nullptr) return;
        safe->dialogFlag() = false;
        if (result > 0) safe->rulerAction (spot, result);
    });
}

void ArrangeView::rulerAction (const RulerSpot& spot, int action)
{
    if (refusedByRender()) return;
    const auto s = snapshot();
    const auto& map = s.tempo;
    // an index of the map as it was at the click: not another point that took its place since
    const auto tempoIsThere = [spot] (const TempoMap& now) { return juce::isPositiveAndBelow (spot.tempo, (int) now.points.size()) && std::abs (now.points[(size_t) spot.tempo].beat - spot.beat) < 1.0e-9; };
    const auto meterIsThere = [spot] (const TempoMap& now) { return juce::isPositiveAndBelow (spot.meter, (int) now.meters.size()) && now.meters[(size_t) spot.meter].bar == spot.bar; };
    if ((spot.tempo >= 0 && action <= rampFromHere && ! tempoIsThere (map)) || (spot.meter >= 0 && action >= setMeterHere && ! meterIsThere (map)))
        return;
    juce::String error;
    juce::Component::SafePointer<ArrangeView> safe (this);
    switch (action)
    {
        case setTempoHere:
            askText (spot.tempo >= 0 ? "Tempo" : "New tempo", "Beats per minute, from 20 to 300", juce::String (map.bpmAtBeat (spot.beat), 2), [safe, spot, tempoIsThere, shown = juce::String (map.bpmAtBeat (spot.beat), 2)] (const juce::String& typed)
            {
                if (safe == nullptr || safe->refusedByRender() || (spot.tempo >= 0 && ! tempoIsThere (safe->snapshot().tempo))) return;
                const auto text = typed.trim();
                if (spot.tempo >= 0 && text == shown) return; // OK with nothing typed: a tempo of more decimals than are shown stays as it is
                const double bpm = text.getDoubleValue();
                juce::String e;
                if (text.isEmpty() || ! text.containsOnly ("0123456789.") || bpm < TempoMap::kMinBpm || bpm > TempoMap::kMaxBpm)
                    safe->report ("The tempo must be a number from 20 to 300 bpm.");
                else if (! safe->editor.setTempo (spot.beat, bpm, e))
                    safe->report (e);
                safe->edited();
            });
            return;
        case setMeterHere:
            askText (spot.meter >= 0 ? "Time signature" : "New time signature", "From bar " + juce::String (spot.bar) + " on, for example 3/4 or 7/8",
                     meterText (spot.meter >= 0 ? map.meters[(size_t) spot.meter] : map.meterAtBeat (map.beatOfBar (spot.bar))), [safe, spot, meterIsThere] (const juce::String& typed)
            {
                if (safe == nullptr || safe->refusedByRender() || (spot.meter >= 0 && ! meterIsThere (safe->snapshot().tempo))) return;
                const auto parts = juce::StringArray::fromTokens (typed.removeCharacters (" "), "/", "");
                const bool numbers = parts.size() == 2 && parts[0].isNotEmpty() && parts[1].isNotEmpty() && (parts[0] + parts[1]).containsOnly ("0123456789") && typed.length() <= 12;
                juce::String e;
                if (! numbers || parts[0].getIntValue() < 1 || parts[0].getIntValue() > 32)
                    safe->report ("The time signature must be two numbers with a / between them, such as 3/4: 1 to 32 beats, of 1, 2, 4, 8, 16 or 32.");
                else if (! safe->editor.setMeter (spot.bar, parts[0].getIntValue(), parts[1].getIntValue(), e))
                    safe->report (e);
                safe->edited();
            });
            return;
        case removeTempoHere:
            if (! editor.removeTempo (spot.tempo, error)) report (error);
            break;
        case rampFromHere:
            if (! editor.setTempoRamp (spot.tempo, ! map.rampsFrom ((size_t) juce::jmax (0, spot.tempo)), error)) report (error);
            break;
        case removeMeterHere:
            if (! editor.removeMeter (spot.meter, error)) report (error);
            break;
        default:
            return;
    }
    edited();
}

juce::PopupMenu ArrangeView::markerMenuItems (const Marker& m) const
{
    juce::PopupMenu menu;
    menu.addItem (markerRename, "Rename...");
    menu.addItem (markerLock, "Lock to beats", true, m.beatLocked);
    menu.addItem (markerDelete, "Delete");
    return menu;
}

void ArrangeView::markerMenu (int index)
{
    if (dialogFlag() || refusedByRender()) return;
    const auto s = snapshot();
    if (! juce::isPositiveAndBelow (index, (int) s.markers.size())) return;
    auto menu = markerMenuItems (s.markers[(size_t) index]);
    dialogFlag() = true;
    juce::Component::SafePointer<ArrangeView> safe (this);
    menu.showMenuAsync ({}, [safe, index] (int result)
    {
        if (safe == nullptr) return;
        safe->dialogFlag() = false;
        if (result > 0) safe->markerAction (index, result);
    });
}

void ArrangeView::markerAction (int index, int action)
{
    if (refusedByRender()) return;
    const auto s = snapshot();
    if (! juce::isPositiveAndBelow (index, (int) s.markers.size())) return;
    juce::String error;
    if (action == markerLock)
    {
        if (! editor.setMarkerLock (index, ! s.markers[(size_t) index].beatLocked, error)) report (error);
        edited();
        return;
    }
    if (action == markerDelete)
    {
        if (! editor.removeMarker (index, error)) report (error);
        edited();
        return;
    }
    const auto markerStart = s.markers[(size_t) index].start;
    const auto markerName = s.markers[(size_t) index].name;
    juce::Component::SafePointer<ArrangeView> safe (this);
    askText ("Rename marker", "The new name", markerName, [safe, index, markerStart, markerName] (const juce::String& text)
    {
        if (safe == nullptr || safe->refusedByRender()) return;
        const auto now = safe->snapshot();
        if (! juce::isPositiveAndBelow (index, (int) now.markers.size())
            || now.markers[(size_t) index].start != markerStart || now.markers[(size_t) index].name != markerName)
            return;
        juce::String e;
        if (! safe->editor.renameMarker (index, text, e)) safe->report (e);
        safe->edited();
    });
}

void ArrangeView::askText (const juce::String& title, const juce::String& prompt, const juce::String& initial, std::function<void (const juce::String&)> onOk)
{
    if (dialogFlag()) return;
    dialogFlag() = true;
    juce::Component::SafePointer<ArrangeView> safe (this);
    pendingDialogEnd = [safe, okCb = std::move (onOk)] (bool accept, const juce::String& text)
    {
        if (safe == nullptr) return;
        safe->pendingDialogEnd = nullptr;
        safe->activeDialog = nullptr;
        safe->dialogFlag() = false;
        if (accept && okCb) okCb (text);
    };
    if (headlessDialogs) return;   // checks only: no native window; finishOpenDialogForTest ends the dialog
    auto* box = new juce::AlertWindow (title, prompt, juce::MessageBoxIconType::NoIcon);
    box->addTextEditor ("text", initial, {});
    box->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    box->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    activeDialog = box;
    box->enterModalState (true, juce::ModalCallbackFunction::create ([safe, box] (int result)
    {
        if (safe == nullptr || ! safe->pendingDialogEnd) return;
        const auto text = result == 1 ? box->getTextEditorContents ("text") : juce::String();
        auto done = std::move (safe->pendingDialogEnd);
        done (result == 1, text);
    }), true);
}

void ArrangeView::finishOpenDialogForTest (bool accept, const juce::String& text)
{
    if (! pendingDialogEnd) return;
    auto done = std::move (pendingDialogEnd);
    if (activeDialog != nullptr)
    {
        auto* box = activeDialog.getComponent();
        activeDialog = nullptr;
        box->exitModalState (0);
        delete box;
    }
    done (accept, text);
}

void ArrangeView::autoTargetMenu (int track)
{
    if (refusedByRender()) return;
    const auto s = snapshot();
    if (! juce::isPositiveAndBelow (track, (int) s.tracks.size())) return;
    const auto& t = s.tracks[(size_t) track];

    juce::PopupMenu menu;
    std::vector<juce::String> targets;
    auto addItem = [&] (const juce::String& targetId, const juce::String& label)
    {
        targets.push_back (targetId);
        menu.addItem ((int) targets.size(), label, true, t.activeAutoTarget == targetId);
    };
    addItem ("volume", "Volume");
    addItem ("pan", "Pan");
    if (! t.pluginParams.empty())
    {
        juce::PopupMenu instSub;
        bool hasInstParams = false;
        bool hasFxParams = false;
        for (const auto& pp : t.pluginParams)
        {
            if (pp.slot == -1)
            {
                hasInstParams = true;
                const auto targetId = "plugin:-1:" + juce::String (pp.param);
                targets.push_back (targetId);
                const auto label = pp.name.startsWith ("INST:") ? pp.name.substring (5) : pp.name;
                instSub.addItem ((int) targets.size(), label, true, t.activeAutoTarget == targetId);
            }
            else
            {
                hasFxParams = true;
            }
        }
        if (hasInstParams)
        {
            menu.addSeparator();
            const auto instTitle = "INST: " + (t.instrumentName.isNotEmpty() ? t.instrumentName : juce::String ("Instrument"));
            menu.addSubMenu (instTitle, instSub);
        }
        if (hasFxParams)
        {
            menu.addSeparator();
            for (const auto& pp : t.pluginParams)
                if (pp.slot >= 0)
                    addItem ("plugin:" + juce::String (pp.slot) + ":" + juce::String (pp.param), pp.name);
        }
    }
    constexpr int kDeleteLane = 1000000;   // past any parameter's number
    menu.addSeparator();
    menu.addItem (kDeleteLane, "Delete this automation", std::any_of (t.automation.begin(), t.automation.end(), [&t] (const AutomationLane& lane) { return lane.targetId == t.activeAutoTarget; }));

    if (dialogFlag()) return;
    dialogFlag() = true;
    juce::Component::SafePointer<ArrangeView> safe (this);
    menu.showMenuAsync ({}, [safe, track, menuTargets = std::move (targets)] (int result)
    {
        if (safe == nullptr) return;
        safe->dialogFlag() = false;
        if (result == kDeleteLane)
            safe->deleteShownAutomationLane (track);
        else if (result > 0 && result <= (int) menuTargets.size() && ! safe->refusedByRender())
        {
            juce::String error;
            if (! safe->editor.setTrackActiveAutoTarget (track, menuTargets[(size_t) (result - 1)], error))
                safe->report (error);
            safe->edited();
        }
    });
}

void ArrangeView::deleteShownAutomationLane (int track)
{
    if (refusedByRender()) return;
    const auto s = snapshot();
    if (! juce::isPositiveAndBelow (track, (int) s.tracks.size())) return;
    juce::String error;
    if (! editor.deleteAutomationLane (track, s.tracks[(size_t) track].activeAutoTarget, error)) report (error);
    edited();
}

void ArrangeView::autoPointMenu (int track, const juce::String& targetId, int pointIndex)
{
    const auto s = snapshot();
    if (! juce::isPositiveAndBelow (track, (int) s.tracks.size())) return;
    AutoCurveType cur = AutoCurveType::Linear;
    for (const auto& lane : s.tracks[(size_t) track].automation)
    {
        if (lane.targetId == targetId)
        {
            if (! juce::isPositiveAndBelow (pointIndex, (int) lane.points.size())) return;
            cur = lane.points[(size_t) pointIndex].curve;
            break;
        }
    }

    juce::PopupMenu menu;
    menu.addItem (1, "Curve: Linear", true, cur == AutoCurveType::Linear);
    menu.addItem (2, "Curve: Step", true, cur == AutoCurveType::Step);
    menu.addItem (3, "Curve: Smooth", true, cur == AutoCurveType::Smooth);
    menu.addSeparator();
    menu.addItem (4, "Delete point");

    if (dialogFlag()) return;
    dialogFlag() = true;
    juce::Component::SafePointer<ArrangeView> safe (this);
    menu.showMenuAsync ({}, [safe, track, targetId, pointIndex] (int result)
    {
        if (safe == nullptr) return;
        safe->dialogFlag() = false;
        if (result > 0) safe->autoPointAction (track, targetId, pointIndex, result);
    });
}

void ArrangeView::autoPointAction (int track, const juce::String& targetId, int pointIndex, int action)
{
    if (refusedByRender()) return;
    juce::String error;
    switch (action)
    {
        case 1: editor.setAutomationPointCurve (track, targetId, pointIndex, AutoCurveType::Linear, error); break;
        case 2: editor.setAutomationPointCurve (track, targetId, pointIndex, AutoCurveType::Step, error); break;
        case 3: editor.setAutomationPointCurve (track, targetId, pointIndex, AutoCurveType::Smooth, error); break;
        case 4: editor.deleteAutomationPoint (track, targetId, pointIndex, error); break;
        default: return;
    }
    report (error);
    edited();
}

// The track's menu (the name's right-click): Move up and Move down, Duplicate track, Colour (Auto and the palette), Polarity (Ø), and Group (None, each group, New group, Edit
// group for the track's own group, Remove group).
juce::PopupMenu ArrangeView::trackNameMenuItems (int track) const
{
    const auto s = snapshot();
    if (! juce::isPositiveAndBelow (track, (int) s.tracks.size())) return {};
    const auto& t = s.tracks[(size_t) track];
    const auto palette = trackPalette();
    const bool inGroup = juce::isPositiveAndBelow (t.group, (int) s.groups.size());

    juce::PopupMenu colourMenu;
    colourMenu.addItem (menuColourAuto, "Auto", true, t.colour == 0);
    for (size_t k = 0; k < palette.size(); ++k)
        colourMenu.addColouredItem ((int) menuColourFirst + (int) k, palette[k].name, juce::Colour (palette[k].argb), true,
                                    currentColour (t.colour) == palette[k].argb);

    juce::PopupMenu editMenu;
    editMenu.addItem (menuGroupRename, "Name...", inGroup);
    if (inGroup)
    {
        const auto& g = s.groups[(size_t) t.group];
        editMenu.addItem (menuGroupActive, "Active", true, g.active);
        editMenu.addItem (menuGroupGain, "Link gain", true, g.gain);
        editMenu.addItem (menuGroupMute, "Link mute", true, g.mute);
        editMenu.addItem (menuGroupSolo, "Link solo", true, g.solo);
        editMenu.addItem (menuGroupArm, "Link arm", true, g.arm);
    }

    juce::PopupMenu groupMenu;
    groupMenu.addItem (menuGroupNone, "None", true, ! inGroup);
    for (size_t g = 0; g < s.groups.size(); ++g)
        groupMenu.addItem ((int) menuGroupFirst + (int) g, s.groups[g].name, true, t.group == (int) g);
    groupMenu.addItem (menuGroupNew, "New group...");
    groupMenu.addSubMenu ("Edit group", editMenu, inGroup);
    groupMenu.addItem (menuGroupRemove, "Remove group", inGroup);

    juce::PopupMenu menu;
    menu.addItem (menuMoveUp, "Move up", track > 0);
    menu.addItem (menuMoveDown, "Move down", track < (int) s.tracks.size() - 1);
    menu.addItem (menuDuplicate, "Duplicate track");
    menu.addSeparator();
    menu.addSubMenu ("Colour", colourMenu);
    menu.addItem (menuPolarity, juce::String (juce::CharPointer_UTF8 ("Polarity (\xC3\x98)")), true, t.polarity);
    menu.addSubMenu ("Group", groupMenu);
    menu.addSeparator();
    menu.addItem (menuSoloIsolate, "Solo isolate (another track's solo does not silence it)", true, t.soloIsolate);
    menu.addItem (menuSoloSafe, "Solo safe (its solo cannot be changed)", true, t.soloSafe);
    menu.addItem (menuMutePreSends, "Mute silences the pre-fader sends too", true, t.mutePreSends);
    juce::PopupMenu widthMenu;
    bool named = false;
    for (int i = 0; i < juce::numElementsInArray (kWidths); ++i)
    {
        const float w = kWidths[i];
        const bool ticked = std::abs (t.width - w) < 0.005f;
        named = named || ticked;
        widthMenu.addItem ((int) menuWidthFirst + i, w == 0.0f ? juce::String ("Mono") : w < 0.0f ? juce::String ("Left and right swapped") : juce::String (juce::roundToInt (w * 100.0f)) + "%", true, ticked);
    }
    widthMenu.addItem (menuWidthOther, named ? juce::String ("Other...") : "Other (" + juce::String (juce::roundToInt (t.width * 100.0f)) + "%)...", true, ! named);
    menu.addSubMenu ("Stereo width", widthMenu);
    if (t.kind != TrackKind::Bus)
    {
        menu.addSubMenu ("Playlist: " + t.playlists[t.activePlaylist], playlistMenuItems (s, track));
        juce::PopupMenu conform;
        for (int i = 0; i < juce::numElementsInArray (kGrids); ++i)
            conform.addItem ((int) menuConformFirst + i, juce::String ("To the nearest ") + gridName (kGrids[i]));
        menu.addSubMenu ("Conform the audio to the tempo", conform, ! t.isMidi && ! t.frozen && ! t.clips.empty());
    }
    juce::PopupMenu copyTo;
    for (int i = 0; i < (int) s.tracks.size(); ++i)
        if (i != track)
            copyTo.addItem ((int) menuCopyChainFirst + i, "Track " + juce::String (i + 1) + ": " + s.tracks[(size_t) i].name, ! s.tracks[(size_t) i].frozen);
    menu.addSubMenu ("Copy the plugins to", copyTo, ! t.chain.isEmpty() && s.tracks.size() > 1);
    return menu;
}

juce::PopupMenu ArrangeView::playlistMenuItems (const ArrangeSnapshot& s, int track) const
{
    const auto& t = s.tracks[(size_t) track];
    juce::PopupMenu menu, remove;
    for (int i = 0; i < t.playlists.size(); ++i)
    {
        menu.addItem ((int) menuPlaylistFirst + i, t.playlists[i], ! t.frozen, i == t.activePlaylist);
        if (i != t.activePlaylist) remove.addItem ((int) menuPlaylistDeleteFirst + i, t.playlists[i]);
    }
    menu.addSeparator();
    menu.addItem (menuPlaylistNew, "New, empty", ! t.frozen);
    menu.addItem (menuPlaylistCopy, "New, with these clips", ! t.frozen);
    menu.addItem (menuPlaylistRename, "Rename this one...");
    menu.addSubMenu ("Delete", remove, t.playlists.size() > 1);
    return menu;
}

// The entries of the track's menu under its groups. False: `id` is not one of them.
bool ArrangeView::trackToolAction (const ArrangeSnapshot& s, int track, int id)
{
    const auto& t = s.tracks[(size_t) track];
    juce::Component::SafePointer<ArrangeView> safe (this);
    juce::String error;
    const auto done = [this, &error] (bool ok)
    {
        if (! ok) report (error);
        edited();
        return true;
    };
    if (id == menuSoloIsolate)  return done (editor.setTrackSoloIsolate (track, ! t.soloIsolate, error));
    if (id == menuSoloSafe)     return done (editor.setTrackSoloSafe (track, ! t.soloSafe, error));
    if (id == menuMutePreSends) return done (editor.setTrackMutePreSends (track, ! t.mutePreSends, error));
    if (id >= menuWidthFirst && id < menuWidthFirst + juce::numElementsInArray (kWidths))
        return done (editor.setTrackWidth (track, kWidths[id - menuWidthFirst], error));
    if (id == menuWidthOther)
    {
        askText ("Stereo width", "Per cent, from -100 (left and right swapped) over 0 (mono) to 100", juce::String (juce::roundToInt (t.width * 100.0f)), [safe, track, name = t.name] (const juce::String& text)
        {
            if (safe == nullptr || safe->refusedByRender()) return;
            const auto now = safe->snapshot();
            if (! juce::isPositiveAndBelow (track, (int) now.tracks.size()) || now.tracks[(size_t) track].name != name) return;
            const auto typed = text.trim().trimCharactersAtEnd ("% ");
            juce::String e;
            if (! typed.containsAnyOf ("0123456789") || ! typed.containsOnly ("0123456789.-+")) e = "Type a number of per cent.";
            else safe->editor.setTrackWidth (track, typed.getFloatValue() / 100.0f, e);
            safe->report (e);
            safe->edited();
        });
        return true;
    }
    if (id == menuPlaylistNew || id == menuPlaylistCopy || (id >= menuPlaylistFirst && id < menuPlaylistFirst + t.playlists.size()))
    {
        // the track's clips are others now: a selection by number would name clips that were not chosen
        const bool ok = id >= menuPlaylistFirst ? editor.switchPlaylist (track, t.playlists[id - menuPlaylistFirst], error)
                                                : editor.newPlaylist (track, {}, id == menuPlaylistCopy, error);
        if (ok) clearSelection();
        return done (ok);
    }
    if (id >= menuPlaylistDeleteFirst && id < menuPlaylistDeleteFirst + t.playlists.size())
        return done (editor.deletePlaylist (track, t.playlists[id - menuPlaylistDeleteFirst], error));
    if (id == menuPlaylistRename)
    {
        const auto name = t.playlists[t.activePlaylist];
        askText ("Rename playlist", "The new name", name, [safe, track, name] (const juce::String& text)
        {
            if (safe == nullptr || safe->refusedByRender()) return;
            juce::String e;
            if (! safe->editor.renamePlaylist (track, name, text, e)) safe->report (e);
            safe->edited();
        });
        return true;
    }
    if (id >= menuConformFirst && id < menuConformFirst + juce::numElementsInArray (kGrids))
    {
        std::vector<Editor::ConformClip> plans;
        const bool ok = editor.conformToTempo (track, kGrids[id - menuConformFirst], 0.5, false, plans, error);
        size_t skipped = 0;
        for (const auto& p : plans) skipped += p.skipped.size();
        if (ok && skipped > 0) report (juce::String ((int) skipped) + (skipped == 1 ? " hit was" : " hits were") + " left where it was: too far from a grid line to stretch cleanly. A finer grid may reach it.");
        return done (ok);
    }
    if (id >= menuCopyChainFirst && id < menuCopyChainFirst + (int) s.tracks.size())
    {
        if (onCopyChain) onCopyChain (track, id - menuCopyChainFirst);
        return true;
    }
    return false;
}

void ArrangeView::trackNameMenu (int track)
{
    auto menu = trackNameMenuItems (track);
    if (menu.getNumItems() == 0 || dialogFlag()) return;
    dialogFlag() = true;
    juce::Component::SafePointer<ArrangeView> safe (this);
    menu.showMenuAsync ({}, [safe, track] (int result)
    {
        if (safe == nullptr) return;
        safe->dialogFlag() = false;
        if (result > 0) safe->trackMenuAction (track, result);
    });
}

void ArrangeView::trackMenuAction (int track, int id)
{
    if (refusedByRender()) return;
    const auto s = snapshot();
    if (! juce::isPositiveAndBelow (track, (int) s.tracks.size())) return;
    const auto& t = s.tracks[(size_t) track];
    const auto palette = trackPalette();
    const bool inGroup = juce::isPositiveAndBelow (t.group, (int) s.groups.size());
    juce::String error;

    if (id == menuMoveUp || id == menuMoveDown)
    {
        const int to = id == menuMoveUp ? track - 1 : track + 1;
        if (juce::isPositiveAndBelow (to, (int) s.tracks.size()) && onMoveTrack) onMoveTrack (track, to);
        return;
    }
    if (id == menuDuplicate)
    {
        if (onDuplicateTrack) onDuplicateTrack (track);
        return;
    }
    if (trackToolAction (s, track, id)) return;
    if (id == menuGroupNew)
    {
        juce::Component::SafePointer<ArrangeView> safe (this);
        askText ("New group", "The group's name", "Group " + juce::String (s.groups.size() + 1), [safe, track] (const juce::String& text)
        {
            if (safe == nullptr || safe->refusedByRender()) return;
            juce::String err;
            safe->editor.addGroup (text, err, {}, track);
            safe->report (err);
            safe->edited();
        });
        return;
    }
    if (id == menuGroupRename && inGroup)
    {
        juce::Component::SafePointer<ArrangeView> safe (this);
        const auto group = t.group;
        const auto value = s.groups[(size_t) group];
        askText ("Rename group", "The new name", value.name, [safe, group, value] (const juce::String& text)
        {
            if (safe == nullptr || safe->refusedByRender()) return;
            auto edited = value;
            edited.name = text;
            juce::String err;
            if (! safe->editor.setGroup (group, edited, err)) safe->report (err);
            safe->edited();
        });
        return;
    }

    if (id == menuColourAuto || (id >= menuColourFirst && id < menuColourFirst + (int) palette.size()))
    {
        const juce::uint32 colour = id == menuColourAuto ? 0u : palette[(size_t) (id - menuColourFirst)].argb;
        if (! editor.setTrackColour (track, colour, error)) report (error);
    }
    else if (id == menuPolarity)
    {
        if (! editor.setTrackPolarity (track, ! t.polarity, error)) report (error);
    }
    else if (id == menuGroupNone)
    {
        if (! editor.setTrackGroup (track, -1, error)) report (error);
    }
    else if (id >= menuGroupFirst && id < menuGroupFirst + (int) s.groups.size())
    {
        if (! editor.setTrackGroup (track, id - menuGroupFirst, error)) report (error);
    }
    else if (id == menuGroupRemove && inGroup)
    {
        if (! editor.removeGroup (t.group, error)) report (error);
    }
    else if (inGroup && id >= menuGroupActive && id <= menuGroupArm)
    {
        auto value = s.groups[(size_t) t.group];
        if (id == menuGroupActive) value.active = ! value.active;
        else if (id == menuGroupGain) value.gain = ! value.gain;
        else if (id == menuGroupMute) value.mute = ! value.mute;
        else if (id == menuGroupSolo) value.solo = ! value.solo;
        else value.arm = ! value.arm;
        if (! editor.setGroup (t.group, value, error)) report (error);
    }
    edited();
}
} // namespace olympus::gui
