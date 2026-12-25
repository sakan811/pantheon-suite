// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// ArrangeView: the keys, the menus and dropped files.

#include "ArrangeShared.h"

namespace olympus::gui
{
// ---- keys and the menus --------------------------------------------------------------------------------------------------------
bool ArrangeView::keyPressed (const juce::KeyPress& key)
{
    if (editsHeld && editsHeld()) return true;   // the view has the focus under the overlay, and gets the key before the window
    const auto code = key.getKeyCode();
    const auto mods = key.getModifiers();

    // The clip keys (Delete, Cmd+D, S) and the transport keys belong to the window, which calls the methods above; the view takes only
    // the selection and the nudges, so a key is never handled twice.
    if (mods.isCommandDown()) return false;
    if (code == juce::KeyPress::escapeKey) { clearSelection(); return true; }
    const int typed = key.getTextCharacter() != 0 ? (int) key.getTextCharacter() : code;  // G, either case, typed or by key code
    if (typed == 'g' || typed == 'G') { setClipGainShown (! showClipGain); return true; }
    if (code == juce::KeyPress::leftKey) { nudgeSelected (-1, 0, mods.isShiftDown()); return true; }
    if (code == juce::KeyPress::rightKey) { nudgeSelected (1, 0, mods.isShiftDown()); return true; }
    if (code == juce::KeyPress::upKey) { nudgeSelected (0, -1, false); return true; }
    if (code == juce::KeyPress::downKey) { nudgeSelected (0, 1, false); return true; }
    return false;
}

// Left and right move the selected clip one grid step (a bar with Shift); up and down move it to the track above or below. Without a
// selection left and right move the playhead one step.
void ArrangeView::nudgeSelected (int dx, int dy, bool bar)
{
    const auto s = snapshot();
    // the step is the grid (or the bar) at the playhead, the meter in force there
    const double here = s.tempo.samplesToBeats (playhead);
    const double beats = bar ? s.tempo.beatsPerBarAt (here) : s.tempo.gridBeats (s.grid, here);
    const double stepSamples = s.tempo.beatsToSamples (beats) - s.tempo.beatsToSamples (0.0);
    juce::String error;

    const auto sel = effectiveSelection();
    if (sel.empty())
    {
        if (dx != 0) seekTo ((juce::int64) juce::jmax (0.0, (double) playhead + dx * stepSamples));
        return;
    }
    if (refusedByRender()) return;

    if (sel.size() == 1)
    {
        const auto r = sel[0];
        if (! juce::isPositiveAndBelow (r.track, (int) s.tracks.size()))
        {
            clearSelection();
            return;
        }
        if (r.isMidi)
        {
            if (! juce::isPositiveAndBelow (r.clip, (int) s.tracks[(size_t) r.track].midiClips.size()))
            {
                clearSelection();
                return;
            }
            if (dx != 0)
            {
                const auto& mc = s.tracks[(size_t) r.track].midiClips[(size_t) r.clip];
                const auto target = snapped (s, (juce::int64) juce::jmax (0.0, (double) mc.start + dx * stepSamples));
                if (! editor.moveMidiClip (r.track, r.clip, target, error)) report (error);
                edited();
            }
            return;
        }
        if (! juce::isPositiveAndBelow (r.clip, (int) s.tracks[(size_t) r.track].clips.size()))
        {
            clearSelection();
            return;
        }
        const auto& c = s.tracks[(size_t) r.track].clips[(size_t) r.clip];
        if (dx != 0)
        {
            const auto target = snapped (s, (juce::int64) juce::jmax (0.0, (double) c.start + dx * stepSamples));
            if (! editor.moveClip (r.track, r.clip, target, error)) report (error);
        }
        else if (dy != 0)
        {
            const int to = r.track + dy;
            if (juce::isPositiveAndBelow (to, (int) s.tracks.size()))
            {
                const auto moved = editor.moveClipToTrack (r.track, r.clip, to, c.start, error);
                if (moved.valid()) selectSingleClip (moved);
                else report (error);
            }
        }
        edited();
        return;
    }

    if (dx != 0)
    {
        std::vector<DragClipOrigin> items;
        juce::int64 minStart = std::numeric_limits<juce::int64>::max();
        for (const auto& r : sel)
        {
            if (! r.valid() || ! juce::isPositiveAndBelow (r.track, (int) s.tracks.size())) continue;
            if (r.isMidi)
            {
                if (! juce::isPositiveAndBelow (r.clip, (int) s.tracks[(size_t) r.track].midiClips.size())) continue;
                const auto st = s.tracks[(size_t) r.track].midiClips[(size_t) r.clip].start;
                items.push_back ({ r, st });
                minStart = juce::jmin (minStart, st);
            }
            else
            {
                if (! juce::isPositiveAndBelow (r.clip, (int) s.tracks[(size_t) r.track].clips.size())) continue;
                const auto st = s.tracks[(size_t) r.track].clips[(size_t) r.clip].start;
                items.push_back ({ r, st });
                minStart = juce::jmin (minStart, st);
            }
        }
        if (items.empty())
        {
            clearSelection();
            return;
        }
        const auto primaryStart = items.front().origStart;
        const auto target0 = snapped (s, (juce::int64) juce::jmax (0.0, (double) primaryStart + dx * stepSamples));
        juce::int64 delta = target0 - primaryStart;
        if (minStart + delta < 0) delta = -minStart;
        const bool ownGesture = gesture == nullptr; // a key pressed in the middle of a mouse drag joins the drag's step instead of ending it
        if (ownGesture) beginGesture ("Move clips");
        for (const auto& item : items)
        {
            const juce::int64 target = juce::jmax ((juce::int64) 0, item.origStart + delta);
            if (item.ref.isMidi)
            {
                if (! editor.moveMidiClip (item.ref.track, item.ref.clip, target, error)) report (error);
            }
            else
            {
                if (! editor.moveClip (item.ref.track, item.ref.clip, target, error)) report (error);
            }
        }
        if (ownGesture) endGesture();
        edited();
    }
}

void ArrangeView::splitAtPlayhead()
{
    if (refusedByRender()) return;
    const auto s = snapshot();
    juce::String error;
    const auto at = (juce::int64) playhead;

    const auto inside = [&] (ClipRef r)
    {
        if (! r.valid() || ! juce::isPositiveAndBelow (r.track, (int) s.tracks.size())) return false;
        const auto& t = s.tracks[(size_t) r.track];
        const auto within = [&] (const auto& clips) { return juce::isPositiveAndBelow (r.clip, (int) clips.size()) && at > clips[(size_t) r.clip].start && at < clips[(size_t) r.clip].end(); };
        return r.isMidi ? within (t.midiClips) : within (t.clips);
    };
    const auto split = [&] (ClipRef r) -> ClipRef
    {
        if (! r.isMidi) return editor.splitClip (r.track, r.clip, at, error);
        const auto right = editor.splitMidiClip (r.track, r.clip, at, error);
        return { right.track, right.clip, true };
    };

    for (const auto ref : { ClipRef { selected.track, selected.clip, false }, ClipRef { selectedMidi.track, selectedMidi.clip, true } })
    {
        if (! inside (ref)) continue;
        const auto right = split (ref);
        if (right.valid()) selectSingleClip (right);
        else report (error);
        edited();
        return;
    }

    bool any = false;
    beginGesture ("Split clip");
    for (int t = 0; t < (int) s.tracks.size(); ++t)
        for (const bool midi : { false, true })
            for (int c = (int) (midi ? s.tracks[(size_t) t].midiClips.size() : s.tracks[(size_t) t].clips.size()) - 1; c >= 0; --c)
                if (inside ({ t, c, midi })) { split ({ t, c, midi }); any = true; }
    endGesture();
    report (any ? error : juce::String ("No clip is under the playhead.")); // a clip that could not be split says why; no error says nothing
    clearSelection();
    edited();
}

void ArrangeView::deleteSelected()
{
    const auto sel = effectiveSelection();
    if (sel.empty()) return;
    if (refusedByRender()) return;
    juce::String error;
    if (sel.size() == 1)
    {
        const auto r = sel[0];
        const bool ok = r.isMidi ? editor.deleteMidiClip (r.track, r.clip, error)
                                 : editor.deleteClip (r.track, r.clip, error);
        if (ok) clearSelection();
        else report (error);
        edited();
        return;
    }
    if (editor.deleteClips (sel, error)) clearSelection();
    else report (error);
    edited();
}

void ArrangeView::duplicateSelected()
{
    const auto sel = effectiveSelection();
    if (sel.empty()) return;
    if (refusedByRender()) return;
    juce::String error;
    const auto duplicate = [&] (ClipRef r) -> ClipRef
    {
        if (! r.isMidi) return editor.duplicateClip (r.track, r.clip, error);
        const auto copy = editor.duplicateMidiClip (r.track, r.clip, error);
        return { copy.track, copy.clip, true };
    };
    if (sel.size() == 1)
    {
        const auto copy = duplicate (sel[0]);
        if (copy.valid()) selectSingleClip (copy);
        else report (error);
        edited();
        return;
    }
    const auto s = snapshot();
    for (const auto& r : sel) // all or none, as a paste
    {
        if (! juce::isPositiveAndBelow (r.track, (int) s.tracks.size())
            || ! juce::isPositiveAndBelow (r.clip, (int) (r.isMidi ? s.tracks[(size_t) r.track].midiClips.size() : s.tracks[(size_t) r.track].clips.size())))
        {
            clearSelection(); // a clip of the selection is gone
            return;
        }
        if (session.tracks[(size_t) r.track]->frozen)
        {
            report ("Track '" + session.tracks[(size_t) r.track]->name + "' is frozen: a copy on it would never be heard. Unfreeze it, or leave its clips out. Nothing was duplicated.");
            return;
        }
    }
    std::vector<ClipRef> copies;
    beginGesture ("Duplicate clips");
    for (const auto& r : sel)
    {
        const auto copy = duplicate (r);
        if (copy.valid()) copies.push_back (copy);
        else { report (error); break; }
    }
    endGesture();
    if (! copies.empty())
    {
        selectedClips = std::move (copies);
        syncPrimaryFromSelection();
    }
    edited();
}

void ArrangeView::copySelected()
{
    const auto sel = effectiveSelection();
    if (sel.empty()) return;
    if (refusedByRender()) return;
    juce::String error;
    if (sel.size() == 1)
    {
        if (! editor.copyClip (sel[0], error)) report (error);
        return;
    }
    if (! editor.copyClips (sel, error)) report (error);
}

void ArrangeView::cutSelected()
{
    const auto sel = effectiveSelection();
    if (sel.empty()) return;
    if (refusedByRender()) return;
    juce::String error;
    if (sel.size() == 1)
    {
        if (editor.cutClip (sel[0], error)) clearSelection();
        else report (error);
        edited();
        return;
    }
    if (editor.cutClips (sel, error)) clearSelection();
    else report (error);
    edited();
}

void ArrangeView::pasteAtPlayhead()
{
    if (refusedByRender()) return;
    if (! editor.hasClipboard()) { report ("The clipboard is empty: copy or cut a clip first."); return; }
    const auto sel = effectiveSelection();
    const int targetTrack = (sel.size() == 1) ? sel[0].track : editor.clipboardTrack();
    pasteAt (targetTrack, (juce::int64) playhead);
}

void ArrangeView::pasteAt (int track, juce::int64 at)
{
    if (refusedByRender()) return;
    if (recordingFrom >= 0.0) { report ("Stop the recording before you paste."); return; }
    juce::String error;
    const auto made = editor.pasteClips (track, at, error);
    if (made.empty()) { report (error); return; }
    selectedClips = made;
    syncPrimaryFromSelection();
    edited();
}

void ArrangeView::addMarkerAtPlayhead()
{
    if (refusedByRender()) return;
    const auto s = snapshot();
    editor.addMarker ("Marker " + juce::String ((int) s.markers.size() + 1), (juce::int64) playhead);
    edited();
}

juce::PopupMenu ArrangeView::clipMenuItems (const Clip& c) const
{
    juce::PopupMenu menu;
    if (c.audio == nullptr)
    {
        menu.addItem (12, "Locate audio file...");
        menu.addItem (13, "Rescan folder for missing audio...");
        menu.addSeparator();
    }
    menu.addItem (1, "Split at playhead");
    menu.addItem (2, "Duplicate");
    menu.addItem (3, "Copy");
    menu.addItem (4, "Cut");
    menu.addItem (5, c.mute ? "Unmute" : "Mute");
    menu.addItem (6, "Gain...");
    menu.addItem (7, "Rename...");
    menu.addItem (14, "Raise to top");
    menu.addItem (15, "Lower to bottom");
    menu.addItem (16, "Lock to beats", true, c.beatLocked);
    menu.addSeparator();
    const bool hasAudio = c.audio != nullptr;
    juce::PopupMenu stretch;
    stretch.addItem (clipStretch, "Length " + juce::String (c.stretch * 100.0, 1) + "%...", hasAudio);
    stretch.addItem (clipPitch, "Pitch " + juce::String (c.pitch, 2) + " st...", hasAudio);
    stretch.addItem (clipFastStretch, "Fast (lower quality)", hasAudio && c.isStretched(), c.stretchFast);
    stretch.addItem (clipUnstretch, "Back to the original", hasAudio && c.isStretched());
    menu.addSubMenu ("Stretch and pitch", stretch);
    juce::PopupMenu effects;
    for (size_t i = 0; i < c.fx.size(); ++i)
        effects.addItem ((int) clipEffectRemoveFirst + (int) i, "Remove " + juce::String ((int) i + 1) + ": " + c.fx[i].plugin);
    if (! c.fx.empty()) effects.addSeparator();
    effects.addItem (clipEffectAdd, "Add a plugin...", hasAudio);
    effects.addItem (clipEffectsFromTrack, "Use the track's plugins and settings", hasAudio);
    effects.addItem (clipEffectsRestore, "Back to the original", ! c.fx.empty());
    menu.addSubMenu (c.fx.empty() ? juce::String ("Effects") : "Effects (" + juce::String ((int) c.fx.size()) + ")", effects);
    menu.addItem (clipStripSilence, "Strip silence...", hasAudio);
    juce::PopupMenu ripple;
    ripple.addItem (clipRippleDelete, "Delete, and close the gap on this track");
    ripple.addItem (clipRippleDeleteAll, "Delete, and close the gap on all tracks");
    ripple.addItem (clipRippleMove, "Move to the playhead with what follows on this track");
    ripple.addItem (clipRippleMoveAll, "Move to the playhead with what follows on all tracks");
    menu.addSubMenu ("Ripple", ripple);
    menu.addSeparator();
    menu.addItem (9, "Fade in (0.5 s)");
    menu.addItem (10, "Fade out (0.5 s)");
    menu.addItem (11, "Clear fades");
    menu.addSeparator();
    menu.addItem (8, "Delete");
    return menu;
}

juce::PopupMenu ArrangeView::clipMenuForTest (ClipRef ref) const
{
    const auto s = snapshot();
    return ref.isMidi ? midiClipMenuItems (s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip])
                      : clipMenuItems (s.tracks[(size_t) ref.track].clips[(size_t) ref.clip]);
}

void ArrangeView::clipMenu (ClipRef ref)
{
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size() || ref.clip >= (int) s.tracks[(size_t) ref.track].clips.size()) return;
    auto menu = clipMenuItems (s.tracks[(size_t) ref.track].clips[(size_t) ref.clip]);
    if (dialogFlag()) return;
    dialogFlag() = true; // an open menu is a dialog: the timer's external reload must not replace the session under the captured index
    juce::Component::SafePointer<ArrangeView> safe (this);
    menu.showMenuAsync ({}, [safe, ref] (int result)
    {
        if (safe == nullptr) return;
        safe->dialogFlag() = false;
        if (result > 0) safe->clipAction (ref, result);
    });
}

// The empty lane's menu: Paste here (when clipboard holds a clip) and Create MIDI clip.
void ArrangeView::laneMenu (int track, juce::int64 at)
{
    juce::PopupMenu menu;
    if (editor.hasClipboard())
        menu.addItem (1, "Paste here");
    menu.addItem (2, "Create MIDI clip");
    // the arrangement's options: layered clips and the crossfade length (the Editor's settings, one undo step each), and the gain line
    const auto now = snapshot();
    menu.addSeparator();
    menu.addItem (3, "Layered clips", true, now.layered);
    menu.addItem (4, "Crossfade length...");
    menu.addItem (5, "Clip gain (G)", true, showClipGain);
    if (dialogFlag()) return;
    dialogFlag() = true;
    juce::Component::SafePointer<ArrangeView> safe (this);
    menu.showMenuAsync ({}, [safe, track, at] (int result)
    {
        if (safe == nullptr) return;
        safe->dialogFlag() = false;
        if (result > 0) safe->laneAction (track, at, result);
    });
}

void ArrangeView::laneAction (int track, juce::int64 at, int action)
{
    if (action == 1)
        pasteAt (track, at);
    else if (action == 2)
        createMidiClipAt (track, at);
    else if (action == 3)
    {
        if (refusedByRender()) return;
        juce::String error;
        if (! editor.setLayered (! snapshot().layered)) report (error);
        edited();
    }
    else if (action == 4)
    {
        if (! refusedByRender()) promptCrossfade();
    }
    else if (action == 5)
        setClipGainShown (! showClipGain);
}

void ArrangeView::createMidiClipAt (int track, juce::int64 at)
{
    if (refusedByRender()) return;
    const auto s = snapshot();
    if (! juce::isPositiveAndBelow (track, (int) s.tracks.size())) return;
    const juce::int64 start = snapped (s, juce::jmax ((juce::int64) 0, at));
    const double startBeats = s.tempo.sampleRate > 0.0 ? s.tempo.samplesToBeats ((double) start) : 0.0;
    const double barBeats = juce::jmax (1.0, s.tempo.beatsPerBarAt (startBeats));
    const juce::int64 len = s.tempo.sampleRate > 0.0
        ? juce::jmax ((juce::int64) 1, (juce::int64) std::llround (s.tempo.beatsToSamples (startBeats + barBeats) - (double) start))
        : (juce::int64) (s.rate * 2.0);
    juce::String error;
    const auto made = editor.addMidiClip (track, start, len, {}, error);
    if (! made.valid()) { report (error); return; }
    selectSingleClip ({ made.track, made.clip, true });
    edited();
}

juce::PopupMenu ArrangeView::midiClipMenuItems (const MidiClip& mc) const
{
    juce::PopupMenu menu;
    menu.addItem (1, "Edit in Piano Roll");
    menu.addItem (2, "Quantize");
    menu.addSeparator();
    menu.addItem (8, "Split at playhead");
    menu.addItem (9, "Duplicate");
    menu.addItem (10, "Copy");
    menu.addItem (11, "Cut");
    menu.addItem (5, mc.mute ? "Unmute" : "Mute");
    menu.addItem (6, "Rename...");
    menu.addItem (7, "Lock to beats", true, mc.beatLocked);
    menu.addItem (4, "Export MIDI clip...");
    menu.addSeparator();
    menu.addItem (3, "Delete");
    return menu;
}

void ArrangeView::midiClipMenu (MidiClipRef ref)
{
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size()
        || ref.clip >= (int) s.tracks[(size_t) ref.track].midiClips.size()) return;
    auto menu = midiClipMenuItems (s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip]);
    if (dialogFlag()) return;
    dialogFlag() = true;
    juce::Component::SafePointer<ArrangeView> safe (this);
    menu.showMenuAsync ({}, [safe, ref] (int result)
    {
        if (safe == nullptr) return;
        safe->dialogFlag() = false;
        if (result > 0) safe->midiClipAction (ref, result);
    });
}

void ArrangeView::midiClipAction (MidiClipRef ref, int action)
{
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size()
        || ref.clip >= (int) s.tracks[(size_t) ref.track].midiClips.size()) return;
    if (action != 1 && refusedByRender()) return;   // opening the piano roll changes nothing
    juce::String error;
    switch (action)
    {
        case 1:
            if (onOpenMidiClip) onOpenMidiClip (ref);
            return;
        case 2:
            if (! editor.quantizeMidiClip (ref.track, ref.clip, s.grid, error)) report (error);
            edited();
            return;
        case 4:
            if (onExportMidiClip) onExportMidiClip (ref);
            return;
        case 3:
            if (editor.deleteMidiClip (ref.track, ref.clip, error))
            {
                if (isSelected (ref.track, ref.clip, true))
                    clearSelection();
            }
            else report (error);
            edited();
            return;
        case 5:
            if (! editor.setMidiClipMute (ref.track, ref.clip, ! s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip].mute, error)) report (error);
            edited();
            return;
        case 6:
        {
            const auto& mc = s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip];
            juce::Component::SafePointer<ArrangeView> safe (this);
            askText ("Rename MIDI clip", "The new name", mc.name, [safe, ref, start = mc.start, length = mc.length, name = mc.name] (const juce::String& text)
            {
                if (safe == nullptr || safe->refusedByRender()) return;
                const auto now = safe->snapshot();
                if (! juce::isPositiveAndBelow (ref.track, (int) now.tracks.size())
                    || ! juce::isPositiveAndBelow (ref.clip, (int) now.tracks[(size_t) ref.track].midiClips.size()))
                    return;
                const auto& cur = now.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip];
                if (cur.start != start || cur.length != length || cur.name != name) return; // another clip has that number by now
                juce::String e;
                if (! safe->editor.renameMidiClip (ref.track, ref.clip, text, e)) safe->report (e);
                safe->edited();
            });
            return;
        }
        case 7:
            if (! editor.setMidiClipLock (ref.track, ref.clip, ! s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip].beatLocked, error)) report (error);
            edited();
            return;
        case 8:
        {
            const auto& mc = s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip];
            if (playhead > (double) mc.start && playhead < (double) mc.end())
            {
                selectSingleClip ({ ref.track, ref.clip, true });
                splitAtPlayhead();
            }
            else report ("The playhead is not inside that clip.");
            return;
        }
        case 9:
            if (const auto copy = editor.duplicateMidiClip (ref.track, ref.clip, error); copy.valid()) selectSingleClip ({ copy.track, copy.clip, true });
            else report (error);
            edited();
            return;
        case 10:
            if (! editor.copyClip ({ ref.track, ref.clip, true }, error)) report (error);
            return;
        case 11:
            if (editor.cutClip ({ ref.track, ref.clip, true }, error)) clearSelection();
            else report (error);
            edited();
            return;
        default:
            return;
    }
}

void ArrangeView::clipAction (ClipRef ref, int action)
{
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size() || ref.clip >= (int) s.tracks[(size_t) ref.track].clips.size()) return;
    const auto c = s.tracks[(size_t) ref.track].clips[(size_t) ref.clip];
    if (refusedByRender()) return;
    juce::String error;

    switch (action)
    {
        case 1:
            if (playhead > (double) c.start && playhead < (double) c.end())
            {
                selectSingleClip (ref);
                splitAtPlayhead();
            }
            else report ("The playhead is not inside that clip.");
            return;
        case 2:
            if (auto copy = editor.duplicateClip (ref.track, ref.clip, error); copy.valid()) selectSingleClip (copy);
            else report (error);
            break;
        case 3:
            if (! editor.copyClip (ref, error)) report (error);
            return;
        case 4:
            if (editor.cutClip (ref, error)) clearSelection();
            else report (error);
            break;
        case 5:
            if (! editor.setClipMute (ref.track, ref.clip, ! c.mute, error)) report (error);
            break;
        case 6:
        {
            const auto clipStart = c.start, clipLength = c.length, clipOffset = c.offset;
            const auto clipName = c.name;
            juce::Component::SafePointer<ArrangeView> safe (this);
            askText ("Clip gain", "Gain in dB, from -100 to +24", juce::String (c.gainDb, 1),
                     [safe, ref, clipStart, clipLength, clipOffset, clipName] (const juce::String& text)
                     {
                         if (safe == nullptr || safe->refusedByRender()) return;
                         if (! text.containsAnyOf ("0123456789")) { safe->report ("Type a number of dB."); return; }
                         const auto now = safe->snapshot();
                         if (! ref.valid() || ! juce::isPositiveAndBelow (ref.track, (int) now.tracks.size())
                             || ! juce::isPositiveAndBelow (ref.clip, (int) now.tracks[(size_t) ref.track].clips.size()))
                             return;
                         const auto& cur = now.tracks[(size_t) ref.track].clips[(size_t) ref.clip];
                         if (cur.start != clipStart || cur.length != clipLength || cur.offset != clipOffset || cur.name != clipName)
                             return;
                         juce::String e;
                         if (! safe->editor.setClipGain (ref.track, ref.clip, text.getFloatValue(), e)) safe->report (e);
                         safe->edited();
                     });
            return;
        }
        case 7:
        {
            const auto clipStart = c.start, clipLength = c.length, clipOffset = c.offset;
            const auto clipName = c.name;
            juce::Component::SafePointer<ArrangeView> safe (this);
            askText ("Rename clip", "The new name", c.name,
                     [safe, ref, clipStart, clipLength, clipOffset, clipName] (const juce::String& text)
                     {
                         if (safe == nullptr || safe->refusedByRender()) return;
                         const auto now = safe->snapshot();
                         if (! ref.valid() || ! juce::isPositiveAndBelow (ref.track, (int) now.tracks.size())
                             || ! juce::isPositiveAndBelow (ref.clip, (int) now.tracks[(size_t) ref.track].clips.size()))
                             return;
                         const auto& cur = now.tracks[(size_t) ref.track].clips[(size_t) ref.clip];
                         if (cur.start != clipStart || cur.length != clipLength || cur.offset != clipOffset || cur.name != clipName)
                             return;
                         juce::String e;
                         if (! safe->editor.renameClip (ref.track, ref.clip, text, e)) safe->report (e);
                         safe->edited();
                     });
            return;
        }
        case 8:
            if (editor.deleteClip (ref.track, ref.clip, error)) clearSelection();
            else report (error);
            break;
        case 9:
            if (! editor.setClipFades (ref.track, ref.clip, (juce::int64) std::llround (0.5 * s.rate), c.fadeOut, error)) report (error);
            break;
        case 10:
            if (! editor.setClipFades (ref.track, ref.clip, c.fadeIn, (juce::int64) std::llround (0.5 * s.rate), error)) report (error);
            break;
        case 11:
            if (! editor.setClipFades (ref.track, ref.clip, 0, 0, error)) report (error);
            break;
        case 14:
            if (! editor.raiseClipToTop (ref.track, ref.clip, error)) report (error);
            break;
        case 15:
            if (! editor.lowerClipToBottom (ref.track, ref.clip, error)) report (error);
            break;
        case 16:
            if (! editor.setClipLock (ref.track, ref.clip, ! c.beatLocked, error)) report (error);
            break;
        case 12:
            if (onLocateMissingAudio) onLocateMissingAudio (ref);
            return;
        case 13:
            if (onRescanMissingAudio) onRescanMissingAudio();
            return;
        default:
            clipToolAction (ref, c, action);
            return;
    }
    edited();
}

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

// ---- files ---------------------------------------------------------------------------------------------------------------------------
bool ArrangeView::isInterestedInFileDrag (const juce::StringArray& files)
{
    if (files.size() == 1 && juce::File (files[0]).hasFileExtension ("olympus"))
        return (bool) onProjectDropped;
    for (auto& f : files)
        if (isImportFile (juce::File (f))) return true;
    return false;
}

void ArrangeView::updateDropHover (const juce::StringArray& files, int x, int y)
{
    const bool isProject = files.size() == 1 && juce::File (files[0]).hasFileExtension ("olympus");
    const int newTrack = (isProject || y < laneTop() || x < kHeaderWidth) ? -1 : trackAt (snapshot(), y);
    if (! draggingFiles || dragHoverTrack != newTrack)
    {
        draggingFiles = true;
        dragHoverTrack = newTrack;
        repaint();
    }
}

void ArrangeView::fileDragEnter (const juce::StringArray& files, int x, int y)
{
    updateDropHover (files, x, y);
}

void ArrangeView::fileDragMove (const juce::StringArray& files, int x, int y)
{
    updateDropHover (files, x, y);
}

void ArrangeView::fileDragExit (const juce::StringArray&)
{
    if (draggingFiles || dragHoverTrack != -1)
    {
        draggingFiles = false;
        dragHoverTrack = -1;
        repaint();
    }
}

void ArrangeView::filesDropped (const juce::StringArray& files, int x, int y)
{
    draggingFiles = false;
    dragHoverTrack = -1;
    repaint();
    if (files.size() == 1 && juce::File (files[0]).hasFileExtension ("olympus"))
    {
        if (onProjectDropped) onProjectDropped (juce::File (files[0]));
        return;
    }
    if (y < laneTop() || ! onFilesDropped || refusedByRender()) return;
    const auto s = snapshot();
    const double pps = pxPerSample (s.rate);
    const int track = trackAt (s, y);
    const auto at = x < kHeaderWidth ? juce::int64 (0) : snapped (s, (juce::int64) juce::jmax (0.0, xToSample (x, pps)));
    juce::StringArray imports;
    for (auto& f : files)
        if (isImportFile (juce::File (f))) imports.add (f);
    if (! imports.isEmpty()) onFilesDropped (imports, track, at);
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

// Asks for a number about one clip and applies it to that clip, unless another clip has its place by then.
void ArrangeView::askClipNumber (ClipRef ref, const Clip& c, const juce::String& title, const juce::String& prompt, const juce::String& initial, double lowest, double highest,
                                 std::function<bool (double, juce::String&)> apply)
{
    juce::Component::SafePointer<ArrangeView> safe (this);
    askText (title, prompt, initial, [=, start = c.start, length = c.length, offset = c.offset, name = c.name, call = std::move (apply)] (const juce::String& text)
    {
        const auto run = [=]
        {
            if (safe == nullptr || safe->refusedByRender()) return;
            const auto now = safe->snapshot();
            if (! juce::isPositiveAndBelow (ref.track, (int) now.tracks.size()) || ! juce::isPositiveAndBelow (ref.clip, (int) now.tracks[(size_t) ref.track].clips.size())) return;
            const auto& cur = now.tracks[(size_t) ref.track].clips[(size_t) ref.clip];
            if (cur.start != start || cur.length != length || cur.offset != offset || cur.name != name) return;
            const auto typed = text.trim();
            const double value = typed.getDoubleValue();
            juce::String e;
            if (! typed.containsAnyOf ("0123456789") || ! typed.containsOnly ("0123456789.-+") || value < lowest || value > highest)
                e = "Type a number from " + juce::String (lowest) + " to " + juce::String (highest) + ".";
            else
                call (value, e);
            if (safe == nullptr) return;
            safe->report (e);
            safe->edited();
        };
        // a render may pump messages while it waits: on the next message, when the box this came from is gone
        if (safe != nullptr && safe->headlessDialogs) run();
        else juce::MessageManager::callAsync (run);
    });
}

bool ArrangeView::setClipEffects (ClipRef ref, const std::vector<Editor::ClipEffectSpec>& specs)
{
    Editor::ClipEffectsResult result;
    juce::String error;
    const bool ok = editor.setClipEffects (ref.track, ref.clip, specs, editor.clipEffectsFolder(), false, result, error);
    if (! ok) report (error);
    edited();
    return ok;
}

void ArrangeView::addClipEffect (ClipRef ref, const juce::String& plugin)
{
    if (refusedByRender()) return;
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size() || ref.clip >= (int) s.tracks[(size_t) ref.track].clips.size()) return;
    std::vector<Editor::ClipEffectSpec> specs;
    for (const auto& fx : s.tracks[(size_t) ref.track].clips[(size_t) ref.clip].fx) specs.push_back ({ fx.plugin, fx.state });
    specs.push_back ({ plugin, {} });
    setClipEffects (ref, specs);
}

void ArrangeView::clipToolAction (ClipRef ref, const Clip& c, int action)
{
    juce::String error;
    const auto stretch = [this, ref] (const Editor::StretchRequest& req, juce::String& e)
    {
        Editor::StretchOutcome out;
        return editor.stretchClipBy (ref.track, ref.clip, req, false, out, e);
    };
    const auto everyTrack = [this]
    {
        std::vector<int> list;
        const auto s = snapshot();
        for (int i = 0; i < (int) s.tracks.size(); ++i)
            if (s.tracks[(size_t) i].kind != TrackKind::Bus) list.push_back (i);
        return list;
    };
    if (action >= clipEffectRemoveFirst)
    {
        const auto at = (size_t) (action - clipEffectRemoveFirst);
        if (at >= c.fx.size()) return;
        std::vector<Editor::ClipEffectSpec> specs;
        for (size_t i = 0; i < c.fx.size(); ++i)
            if (i != at) specs.push_back ({ c.fx[i].plugin, c.fx[i].state });
        setClipEffects (ref, specs);
        return;
    }
    switch (action)
    {
        case clipStretch:
            askClipNumber (ref, c, "Stretch", "The length in per cent of the file's, from 25 to 400", juce::String (c.stretch * 100.0, 1), 25.0, 400.0, [stretch] (double v, juce::String& e)
            {
                Editor::StretchRequest req;
                req.ratio = v / 100.0;
                return stretch (req, e);
            });
            return;
        case clipPitch:
            askClipNumber (ref, c, "Pitch", "Semitones, from -24 to 24; the length stays", juce::String (c.pitch, 2), -24.0, 24.0, [stretch] (double v, juce::String& e)
            {
                Editor::StretchRequest req;
                req.pitch = v;
                return stretch (req, e);
            });
            return;
        case clipFastStretch:
        case clipUnstretch:
        {
            Editor::StretchRequest req;
            if (action == clipFastStretch) req.fast = ! c.stretchFast;
            else { req.ratio = 1.0; req.pitch = 0.0; req.fast = false; }
            if (! stretch (req, error)) report (error);
            break;
        }
        case clipStripSilence:
            askClipNumber (ref, c, "Strip silence", "Quieter than this many dB is silence, from -120 to 0", "-50", -120.0, 0.0, [this, ref] (double v, juce::String& e)
            {
                Editor::SilenceParams p;
                p.thresholdDb = v;
                Editor::SilenceResult result;
                if (! editor.stripSilence (ref.track, ref.clip, p, false, result, e)) return false;
                if (result.nothingToCut) e = "Nothing in the clip is quieter than that for long enough: it is as it was.";
                else clearSelection();   // the clip is several now
                return true;
            });
            return;
        case clipRippleDelete:
        case clipRippleDeleteAll:
        {
            std::vector<Editor::RippleMove> moves;
            if (editor.rippleDeleteClip (ref.track, ref.clip, action == clipRippleDeleteAll ? everyTrack() : std::vector<int>(), false, moves, error)) clearSelection();
            else report (error);
            break;
        }
        case clipRippleMove:
        case clipRippleMoveAll:
        {
            std::vector<Editor::RippleMove> moves;
            if (! editor.rippleMoveClip (ref.track, ref.clip, (juce::int64) std::llround (playhead), action == clipRippleMoveAll ? everyTrack() : std::vector<int>(), false, moves, error)) report (error);
            break;
        }
        case clipEffectAdd:
            if (onAddClipEffect) onAddClipEffect (ref);
            return;
        case clipEffectsFromTrack:
        {
            std::vector<Editor::ClipEffectSpec> specs;
            if (! editor.chainAsClipEffects (ref.track, specs, error)) { report (error); return; }
            setClipEffects (ref, specs);
            return;
        }
        case clipEffectsRestore:
            setClipEffects (ref, {});
            return;
        default:
            return;
    }
    edited();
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
