// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// PianoRollView: the keys, the grid and scale menus and the clipboard.

#include "PianoRollShared.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace olympus::gui
{
using namespace roll;

namespace
{
juce::juce_wchar lowerCase (juce::juce_wchar c)
{
    return juce::CharacterFunctions::toLowerCase (c);
}

Grid nextPianoRollGrid (Grid g)
{
    switch (g)
    {
        case Grid::Bar:
        case Grid::Half:         return Grid::Quarter;
        case Grid::Quarter:      return Grid::Eighth;
        case Grid::Eighth:       return Grid::Sixteenth;
        case Grid::Sixteenth:    return Grid::ThirtySecond;
        case Grid::ThirtySecond: return Grid::Quarter;
    }
    return Grid::Quarter;
}
} // namespace

void PianoRollView::cycleGrid()
{
    if (refusedByRender()) return;
    const auto sp = snapshotPtr();
    editor.setGrid (nextPianoRollGrid (sp->grid));
    edited();
}

void PianoRollView::showGridMenu()
{
    const auto sp = snapshotPtr();
    juce::PopupMenu menu;
    const Grid choices[] = { Grid::Quarter, Grid::Eighth, Grid::Sixteenth, Grid::ThirtySecond };
    for (int i = 0; i < 4; ++i)
        menu.addItem (i + 1, gridName (choices[i]), true, sp->grid == choices[i]);
    juce::Component::SafePointer<PianoRollView> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&gridButton), [safe] (int result)
    {
        if (safe == nullptr || result <= 0 || safe->refusedByRender()) return;
        const Grid choicesInner[] = { Grid::Quarter, Grid::Eighth, Grid::Sixteenth, Grid::ThirtySecond };
        safe->editor.setGrid (choicesInner[result - 1]);
        safe->edited();
    });
}

void PianoRollView::applyScaleIndex (int index)
{
    activeScaleIndex = juce::jlimit (0, kNumScales - 1, index);
    if (activeScaleIndex == 0)
        scaleButton.setButtonText ("Scale");
    else
        scaleButton.setButtonText (juce::String (kScales[activeScaleIndex].name) + (scaleLock ? " *" : ""));
    repaint();
}

void PianoRollView::setScaleForTest (int scaleIndex)
{
    applyScaleIndex (scaleIndex);
}

void PianoRollView::setScaleLockForTest (bool lock)
{
    scaleLock = lock;
    applyScaleIndex (activeScaleIndex);
}

void PianoRollView::setGhostNotesForTest (bool show)
{
    showGhostNotes = show;
    repaint();
}

int PianoRollView::ghostNotesCountForTest() const
{
    const auto sp = snapshotPtr();
    return (int) sp->ghostNotes.size();
}

int PianoRollView::snapPitchToScale (int pitch) const
{
    const int p = juce::jlimit (0, 127, pitch);
    if (! scaleLock || activeScaleIndex <= 0)
        return p;
    const unsigned mask = kScales[juce::jlimit (0, kNumScales - 1, activeScaleIndex)].mask;
    if (mask == 0u)
        return p;
    for (int d = 0; d <= 11; ++d)
    {
        if (p + d <= 127 && (mask & (1u << (((p + d) % 12 + 12) % 12))) != 0u)
            return p + d;
        if (d > 0 && p - d >= 0 && (mask & (1u << (((p - d) % 12 + 12) % 12))) != 0u)
            return p - d;
    }
    return p;
}

int PianoRollView::stepPitchInScale (int pitch, int direction) const
{
    const int p = juce::jlimit (0, 127, pitch);
    if (! scaleLock || activeScaleIndex <= 0 || direction == 0)
        return juce::jlimit (0, 127, p + direction);
    const unsigned mask = kScales[juce::jlimit (0, kNumScales - 1, activeScaleIndex)].mask;
    if (mask == 0u)
        return juce::jlimit (0, 127, p + direction);
    const int step = direction > 0 ? 1 : -1;
    for (int cand = p + step; cand >= 0 && cand <= 127; cand += step)
    {
        const int pc = ((cand % 12) + 12) % 12;
        if ((mask & (1u << pc)) != 0u)
            return cand;
    }
    return p;
}

void PianoRollView::showScaleMenu()
{
    juce::PopupMenu menu;
    menu.addItem (100, "Scale Lock (Snap Pitches)", true, scaleLock);
    menu.addSeparator();
    for (int i = 0; i < kNumScales; ++i)
        menu.addItem (i + 1, kScales[i].name, true, activeScaleIndex == i);
    juce::Component::SafePointer<PianoRollView> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&scaleButton), [safe] (int result)
    {
        if (safe == nullptr || result <= 0) return;
        if (result == 100)
        {
            safe->scaleLock = ! safe->scaleLock;
            safe->applyScaleIndex (safe->activeScaleIndex);
            return;
        }
        safe->applyScaleIndex (result - 1);
    });
}

void PianoRollView::selectAllNotes()
{
    const auto sp = snapshotPtr();
    if (! sp->valid) return;
    selectNotes ({});
    selectedNotes.reserve (sp->clip.notes.size());
    for (int i = 0; i < (int) sp->clip.notes.size(); ++i)
        selectedNotes.push_back (i);
    repaint();
}

void PianoRollView::duplicateSelectedNotes()
{
    if (! targetRef.valid() || selectedNotes.empty() || refusedByRender())
        return;
    const auto sp = snapshotPtr();
    if (! sp->valid) return;

    double minStart = std::numeric_limits<double>::max();
    double maxEnd = 0.0;
    for (int idx : selectedNotes)
    {
        if (! juce::isPositiveAndBelow (idx, (int) sp->clip.notes.size()))
            continue;
        const auto& n = sp->clip.notes[(size_t) idx];
        minStart = juce::jmin (minStart, n.startBeat);
        maxEnd = juce::jmax (maxEnd, n.startBeat + n.durationBeats);
    }
    const double step = juce::jmax (0.125, sp->tempo.gridBeats (sp->grid, sp->tempo.samplesToBeats ((double) sp->clip.start)));
    const double span = (maxEnd > minStart + 1e-6) ? (maxEnd - minStart) : step;
    juce::String error;
    const auto created = editor.duplicateMidiNotes (editRef().track, editRef().clip, selectedNotes, span, error);
    if (! created.empty())
        selectNotes (created);
    else if (error.isNotEmpty())
        report (error);
    edited();
}

void PianoRollView::copySelectedNotes()
{
    if (! targetRef.valid() || selectedNotes.empty())
        return;
    const auto sp = snapshotPtr();
    if (! sp->valid) return;

    double minStart = std::numeric_limits<double>::max();
    for (int idx : selectedNotes)
        if (juce::isPositiveAndBelow (idx, (int) sp->clip.notes.size()))
            minStart = juce::jmin (minStart, sp->clip.notes[(size_t) idx].startBeat);
    if (minStart >= std::numeric_limits<double>::max())
        return;

    copiedNotes.clear();
    for (int idx : selectedNotes)
    {
        if (! juce::isPositiveAndBelow (idx, (int) sp->clip.notes.size()))
            continue;
        MidiNote copy = sp->clip.notes[(size_t) idx];
        copy.startBeat -= minStart;
        copiedNotes.push_back (copy);
    }
    copiedControllers.clear();
}

void PianoRollView::cutSelectedNotes()
{
    if (! targetRef.valid() || selectedNotes.empty() || refusedByRender())
        return;
    copySelectedNotes();
    juce::String error;
    int deleted = 0;
    beginGesture ("Cut MIDI notes");
    if (editor.deleteMidiNotes (editRef().track, editRef().clip, selectedNotes, deleted, error))
        selectedNotes.clear();
    else
        report (error);
    endGesture();
    edited();
}

// Where a paste goes, in beats from the clip's start: the playhead when it is inside the clip, else the start.
double PianoRollView::pasteBeat (const PianoRollSnapshot& s) const
{
    if (s.tempo.sampleRate <= 0.0)
        return 0.0;
    const double beat = s.tempo.samplesToBeats (playhead) - s.tempo.samplesToBeats ((double) s.clip.start);
    return beat >= 0.0 && beat < clipBeats (s) ? beat : 0.0;
}

void PianoRollView::pasteNotes()
{
    if (! targetRef.valid() || copiedNotes.empty() || refusedByRender())
        return;
    const auto sp = snapshotPtr();
    if (! sp->valid) return;

    const double from = pasteBeat (*sp);
    beginGesture ("Paste MIDI notes");
    std::vector<int> pasted;
    pasted.reserve (copiedNotes.size());
    juce::String error;
    for (const auto& n : copiedNotes)
    {
        const int idx = editor.addMidiNote (editRef().track, editRef().clip, from + n.startBeat,
                                            n.durationBeats, n.pitch, n.velocity, n.channel, error);
        if (idx >= 0)
            pasted.push_back (idx);
        else
            report (error);
    }
    endGesture();
    if (! pasted.empty())
        selectNotes (std::move (pasted));
    edited();
}

// An edit takes the session lock, which a render holds to its end (as ArrangeView::refusedByRender).
bool PianoRollView::refusedByRender()
{
    if (editsHeld && editsHeld()) return true;   // the overlay says why
    if (! session.renderRunning()) return false;
    report ("A render is running: wait for it or cancel it first.");
    return true;
}

bool PianoRollView::keyPressed (const juce::KeyPress& key)
{
    if (editsHeld && editsHeld()) return true;   // the view has the focus under the overlay, and gets the key before the window
    const auto code = key.getKeyCode();
    const auto text = lowerCase (key.getTextCharacter());
    const auto mods = key.getModifiers();
    const bool cmd = mods.isCommandDown() || mods.isCtrlDown();
    const auto is = [text, code] (juce::juce_wchar c) { return text == c || lowerCase ((juce::juce_wchar) code) == c; };

    const bool deletes = code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey;
    if (targetRef.valid())
    {
        followNotes (*snapshotPtr());
        if (deletes || (cmd && (is ('d') || is ('x') || is ('v'))))
            endDrag(); // the drag would go on from the list it began with, and put back what the key takes away
    }

    if (cmd)
    {
        if (! targetRef.valid())
            return false;
        if (is ('a')) { selectAllNotes(); return true; }
        if (is ('d')) { duplicateSelectedNotes(); return true; }
        const bool points = ! selectedControllers.empty();
        if (is ('c')) { if (points) copySelectedControllers(); else copySelectedNotes(); return true; }
        if (is ('x')) // taken here also with nothing selected: the window's Cmd+X would cut the clip
        {
            if (! points) cutSelectedNotes();
            else if (! refusedByRender())
            {
                copySelectedControllers();
                removeSelectedControllers ("Cut");
            }
            return true;
        }
        if (is ('v')) { if (copiedControllers.empty()) pasteNotes(); else pasteControllers(); return true; }
        return false;
    }

    if (deletes)
    {
        if (! targetRef.valid())
            return false;
        if (! selectedControllers.empty())
        {
            removeSelectedControllers ("Delete");
            return true;
        }
        if (selectedNotes.empty() || refusedByRender())
            return true;
        std::sort (selectedNotes.begin(), selectedNotes.end(), std::greater<int>());
        selectedNotes.erase (std::unique (selectedNotes.begin(), selectedNotes.end()), selectedNotes.end());
        beginGesture ("Delete MIDI note");
        juce::String error;
        for (int idx : selectedNotes)
            if (! editor.deleteMidiNote (editRef().track, editRef().clip, idx, error))
                report (error);
        endGesture();
        selectedNotes.clear();
        edited();
        return true;
    }
    if (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey)
    {
        if (! targetRef.valid())
            return false;
        if (selectedNotes.empty() || refusedByRender())
            return true;
        const int dir = (code == juce::KeyPress::upKey ? 1 : -1);
        juce::String error;
        if (scaleLock && activeScaleIndex > 0 && ! mods.isShiftDown())
        {
            const auto sp = snapshotPtr();
            if (! sp->valid) return false;
            beginGesture ("Transpose MIDI notes in scale");
            std::vector<MidiNote> was;
            std::vector<int> pitches;
            for (int idx : selectedNotes)
            {
                if (! juce::isPositiveAndBelow (idx, (int) sp->clip.notes.size()))
                    continue;
                const auto& n = sp->clip.notes[(size_t) idx];
                const int nextPitch = stepPitchInScale (n.pitch, dir);
                if (nextPitch != n.pitch && ! editor.moveMidiNote (editRef().track, editRef().clip, idx, n.startBeat, nextPitch, error))
                    report (error);
                else if (nextPitch != n.pitch) { was.push_back (n); pitches.push_back (nextPitch); }
            }
            if (! editor.carryKeyPressure (editRef().track, editRef().clip, was, pitches, error)) report (error);
            endGesture();
        }
        else
        {
            const int semitones = dir * (mods.isShiftDown() ? 12 : 1);
            if (! editor.transposeMidiNotes (editRef().track, editRef().clip, selectedNotes, semitones, error))
                report (error);
        }
        edited();
        return true;
    }
    if (code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey)
    {
        if (! targetRef.valid())
            return false;
        if (selectedNotes.empty() || refusedByRender())
            return true;
        const auto sp = snapshotPtr();
        if (! sp->valid)
            return false;
        const double step = juce::jmax (0.125, sp->tempo.gridBeats (sp->grid, sp->tempo.samplesToBeats ((double) sp->clip.start)));
        const double deltaBeats = (code == juce::KeyPress::rightKey) ? step : -step;
        juce::String error;
        if (! editor.moveMidiNotes (editRef().track, editRef().clip, selectedNotes, deltaBeats, 0, error))
            report (error);
        edited();
        return true;
    }
    if (code == juce::KeyPress::escapeKey)
    {
        selectNotes ({});
        repaint();
        return true;
    }
    return false;
}
} // namespace olympus::gui
