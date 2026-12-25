// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// ArrangeView: the keys, the edits they make and dropped files.

#include "ArrangeShared.h"

namespace olympus::gui
{
bool ArrangeView::keyPressed (const juce::KeyPress& key)
{
    if (editsHeld && editsHeld()) return true;   // the view has the focus under the overlay, and gets the key before the window
    const auto code = key.getKeyCode();
    const auto mods = key.getModifiers();

    // The clip keys (Delete, Cmd+D, S) and the transport keys belong to the window, which calls the methods below; the view takes only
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
} // namespace olympus::gui
