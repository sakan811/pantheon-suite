// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// PianoRollView: the mouse.

#include "PianoRollShared.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace olympus::gui
{
using namespace roll;

namespace
{
constexpr int kEdgeGrab = 6;
constexpr double kMinPxPerBeat = 16.0;
constexpr double kMaxPxPerBeat = 400.0;
} // namespace

void PianoRollView::mouseMove (const juce::MouseEvent& e)
{
    hoverPos = e.getPosition();
}

juce::MouseCursor PianoRollView::getMouseCursor()
{
    if (mode == Mode::resizeNote || mode == Mode::resizeClipEnd)
        return juce::MouseCursor::LeftRightResizeCursor;
    if (mode == Mode::velocity)
        return juce::MouseCursor::UpDownResizeCursor;
    const auto ruler = rulerBounds();
    const auto grid = noteGridBounds();
    if (ruler.contains (hoverPos) || grid.contains (hoverPos))
    {
        const auto sp = snapshotPtr();
        if (sp->valid)
        {
            if (grid.contains (hoverPos))
            {
                const int hit = hitNoteAt (*sp, hoverPos);
                if (hit >= 0)
                {
                    const auto r = noteRect (sp->clip.notes[(size_t) hit]);
                    if (r.getRight() - hoverPos.x <= kEdgeGrab && hoverPos.x >= r.getX() + r.getWidth() / 2)
                        return juce::MouseCursor::LeftRightResizeCursor;
                    return juce::MouseCursor::NormalCursor;
                }
            }
            const int clipEndX = juce::roundToInt (beatToX (clipBeats (*sp)));
            if (std::abs (hoverPos.x - clipEndX) <= kEdgeGrab)
                return juce::MouseCursor::LeftRightResizeCursor;
        }
    }
    return juce::MouseCursor::NormalCursor;
}

void PianoRollView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) return;
    const auto grid = noteGridBounds();
    const auto p = e.getPosition();
    if (! grid.contains (p) || ! targetRef.valid())
        return;

    const auto sp = snapshotPtr();
    if (! sp->valid) return;
    if (hitNoteAt (*sp, p) >= 0 || refusedByRender())
        return;

    const double step = juce::jmax (0.125, sp->tempo.gridBeats (sp->grid, sp->tempo.samplesToBeats ((double) sp->clip.start)));
    double beat = juce::jmax (0.0, xToBeat (p.x));
    if (sp->snapOn)
        beat = juce::jmax (0.0, std::floor (beat / step + TempoMap::kGridEps) * step);
    const int pitch = snapPitchToScale (yToPitch (p.y));
    juce::String error;
    const int idx = editor.addMidiNote (editRef().track, editRef().clip, beat, step, pitch, 100, error);
    if (idx >= 0)
        selectNotes ({ idx });
    else
        report (error);
    edited();
}

void PianoRollView::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    sendPreviewNoteOff();
    endGesture();
    dragSourceIndex = e.source.getIndex();
    const auto p = e.getPosition();
    hoverPos = p;
    pressX = p.x;
    pressY = p.y;
    mode = Mode::none;
    dragNote = -1;
    origNotes.clear();
    appliedDeltaBeats = 0.0;
    appliedDeltaPitch = 0;
    appliedDeltaDur = 0.0;
    marqueeRect = {};
    marqueeInitialSelection.clear();

    if (controllerLaneShown() && p.x >= kKeyWidth && p.y >= getHeight() - controllerLaneHeight() && targetRef.valid())
    {
        for (int lane = 0; lane < (int) lanes.size(); ++lane)
            if (controllerLaneBounds (lane).contains (p)) setActiveLane (lane);
        const auto sp = snapshotPtr();
        if (sp->valid)
            controllerPress (*sp, e);
        return;
    }
    if (targetRef.valid())
        followNotes (*snapshotPtr()); // before the press adds to the selection

    if (e.mods.isPopupMenu())
    {
        if (noteGridBounds().contains (p))
        {
            const auto sp = snapshotPtr();
            if (sp->valid)
            {
                const int hit = hitNoteAt (*sp, p);
                if (hit >= 0 && ! isSelected (hit))
                {
                    selectNotes ({ hit });
                    repaint();
                }
            }
            showToolsMenu (nullptr, p);
        }
        return;
    }

    const auto kb = keyboardBounds();
    if (kb.contains (p))
    {
        mode = Mode::previewKey;
        sendPreviewNoteOn (yToPitch (p.y));
        return;
    }

    const auto sp = snapshotPtr();
    if (! sp->valid)
        return;

    const auto vel = velocityLaneBounds();
    if (vel.contains (p))
    {
        if (refusedByRender()) return;
        mode = Mode::velocity;
        beginGesture ("Edit MIDI velocity");
        lastVelX = p.x;
        lastVel = yToVel (p.y);
        applyVelocitySweep (*sp, p.x, lastVel, p.x, lastVel);
        refresh();
        if (onStructure) onStructure();
        return;
    }

    const auto ruler = rulerBounds();
    const auto grid = noteGridBounds();
    const int clipEndX = juce::roundToInt (beatToX (clipBeats (*sp)));
    if (ruler.contains (p) && std::abs (p.x - clipEndX) <= kEdgeGrab)
    {
        beginDrag (Mode::resizeClipEnd, "Resize MIDI clip");
        return;
    }

    if (grid.contains (p))
    {
        const int hit = hitNoteAt (*sp, p);
        if (hit >= 0)
        {
            if (e.mods.isAltDown())
            {
                const auto& n = sp->clip.notes[(size_t) hit];
                const double step = juce::jmax (0.125, sp->tempo.gridBeats (sp->grid, sp->tempo.samplesToBeats ((double) sp->clip.start)));
                double splitBeat = juce::jmax (0.0, xToBeat (p.x));
                if (sp->snapOn)
                    splitBeat = std::floor (splitBeat / step + 0.5 + TempoMap::kGridEps) * step;
                if (splitBeat > n.startBeat + 0.05 && splitBeat < n.startBeat + n.durationBeats - 0.05 && ! refusedByRender())
                {
                    const double firstDur = splitBeat - n.startBeat;
                    const double secondDur = (n.startBeat + n.durationBeats) - splitBeat;
                    beginGesture ("Split MIDI note");
                    juce::String error;
                    if (editor.resizeMidiNote (editRef().track, editRef().clip, hit, firstDur, error))
                    {
                        const int newIdx = editor.addMidiNote (editRef().track, editRef().clip, splitBeat, secondDur,
                                                               n.pitch, n.velocity, n.channel, error);
                        if (newIdx >= 0)
                            selectNotes ({ newIdx });
                        else
                            report (error);
                    }
                    else
                    {
                        report (error);
                    }
                    endGesture();
                    edited();
                }
                return;
            }
            if (e.mods.isShiftDown())
                toggleSelection (hit);
            else if (! isSelected (hit))
                selectNotes ({ hit });

            if (isSelected (hit))
            {
                const auto& n = sp->clip.notes[(size_t) hit];
                const auto nr = noteRect (n);
                dragNote = hit;
                origStartBeat = n.startBeat;
                origDuration = n.durationBeats;
                origPitch = n.pitch;
                pressPitch = yToPitch (p.y);
                for (int idx : selectedNotes)
                {
                    if (! juce::isPositiveAndBelow (idx, (int) sp->clip.notes.size()))
                        continue;
                    const auto& sn = sp->clip.notes[(size_t) idx];
                    origNotes.push_back ({ idx, sn.startBeat, sn.durationBeats, sn.pitch, sn.channel });
                }
                sendPreviewNoteOn (n.pitch, n.velocity);

                if (nr.getRight() - p.x <= kEdgeGrab && p.x >= nr.getX() + nr.getWidth() / 2)
                {
                    beginDrag (Mode::resizeNote, selectedNotes.size() > 1 ? "Resize MIDI notes" : "Resize MIDI note");
                }
                else
                {
                    beginDrag (Mode::moveNote, selectedNotes.size() > 1 ? "Move MIDI notes" : "Move MIDI note");
                }
            }
            repaint();
            return;
        }
        if (std::abs (p.x - clipEndX) <= kEdgeGrab)
        {
            beginDrag (Mode::resizeClipEnd, "Resize MIDI clip");
            return;
        }
        mode = Mode::marquee;
        marqueeOrigin = p;
        marqueeRect = { p.x, p.y, 0, 0 };
        marqueeInitialSelection = e.mods.isShiftDown() ? selectedNotes : std::vector<int>{};
        selectNotes (marqueeInitialSelection);
        repaint();
    }
}

void PianoRollView::mouseDrag (const juce::MouseEvent& e)
{
    if (e.source.getIndex() != dragSourceIndex) return;
    const auto p = e.getPosition();
    hoverPos = p;

    if (mode == Mode::previewKey)
    {
        if (keyboardBounds().contains (p))
            sendPreviewNoteOn (yToPitch (p.y));
        return;
    }

    if (mode == Mode::none || ! targetRef.valid())
        return;

    if (mode == Mode::refused)   // the press only selected; it is the drag that would edit
    {
        mode = Mode::none;
        refusedByRender();
        return;
    }

    const auto sp = snapshotPtr();
    if (! sp->valid) return;
    juce::String error;

    if (mode == Mode::marquee)
    {
        const auto grid = noteGridBounds();
        const auto cp = grid.getConstrainedPoint (p);
        marqueeRect = juce::Rectangle<int>::leftTopRightBottom (
            juce::jmin (marqueeOrigin.x, cp.x),
            juce::jmin (marqueeOrigin.y, cp.y),
            juce::jmax (marqueeOrigin.x, cp.x),
            juce::jmax (marqueeOrigin.y, cp.y));
        selectedNotes = marqueeInitialSelection;
        if (cp != marqueeOrigin)
        {
            const juce::Rectangle<int> hitRect (marqueeRect.getX(), marqueeRect.getY(),
                                                juce::jmax (1, marqueeRect.getWidth()),
                                                juce::jmax (1, marqueeRect.getHeight()));
            for (int i = 0; i < (int) sp->clip.notes.size(); ++i)
                if (noteRect (sp->clip.notes[(size_t) i]).intersects (hitRect) && ! isSelected (i))
                    selectedNotes.push_back (i);
        }
        repaint();
    }
    else if (mode == Mode::moveNote)
    {
        const double rawDeltaBeats = (double) (p.x - pressX) / pxPerBeat;
        const int rawDeltaPitch = yToPitch (p.y) - pressPitch;
        const double rawStart = juce::jmax (0.0, origStartBeat + rawDeltaBeats);
        const double step = juce::jmax (0.125, sp->tempo.gridBeats (sp->grid, sp->tempo.samplesToBeats ((double) sp->clip.start)));
        const double targetStart = sp->snapOn
            ? juce::jmax (0.0, std::floor (rawStart / step + 0.5 + TempoMap::kGridEps) * step)
            : rawStart;
        const int targetPitch = snapPitchToScale (origPitch + rawDeltaPitch);
        double deltaBeats = targetStart - origStartBeat;
        int deltaPitch = targetPitch - origPitch;
        if (! origNotes.empty())
        {
            double minStart = origNotes.front().startBeat;
            double maxStart = origNotes.front().startBeat;
            int minPitch = origNotes.front().pitch;
            int maxPitch = origNotes.front().pitch;
            for (const auto& o : origNotes)
            {
                minStart = juce::jmin (minStart, o.startBeat);
                maxStart = juce::jmax (maxStart, o.startBeat);
                minPitch = juce::jmin (minPitch, o.pitch);
                maxPitch = juce::jmax (maxPitch, o.pitch);
            }
            const double loBeats = -minStart;
            const double hiBeats = 1e7 - maxStart;
            if (loBeats <= hiBeats)
                deltaBeats = juce::jlimit (loBeats, hiBeats, deltaBeats);
            const int loPitch = -minPitch;
            const int hiPitch = 127 - maxPitch;
            if (loPitch <= hiPitch)
                deltaPitch = juce::jlimit (loPitch, hiPitch, deltaPitch);
        }
        const double incBeats = deltaBeats - appliedDeltaBeats;
        const int incPitch = deltaPitch - appliedDeltaPitch;
        if (std::abs (incBeats) >= 1e-9 || incPitch != 0)
        {
            if (editor.moveMidiNotes (editRef().track, editRef().clip, selectedNotes, incBeats, incPitch, error, false))
            {
                appliedDeltaBeats = deltaBeats;
                appliedDeltaPitch = deltaPitch;
            }
            else
            {
                report (error);
            }
        }
        const int nextPreviewPitch = juce::jlimit (0, 127, origPitch + deltaPitch);
        if (nextPreviewPitch != previewPitch)
        {
            const int vel = juce::isPositiveAndBelow (dragNote, (int) sp->clip.notes.size())
                ? sp->clip.notes[(size_t) dragNote].velocity
                : 100;
            sendPreviewNoteOn (nextPreviewPitch, vel);
        }
        refresh();
        if (onStructure) onStructure();
    }
    else if (mode == Mode::resizeNote)
    {
        const double rawDeltaBeats = (double) (p.x - pressX) / pxPerBeat;
        const double step = juce::jmax (0.125, sp->tempo.gridBeats (sp->grid, sp->tempo.samplesToBeats ((double) sp->clip.start)));
        const double rawEnd = origStartBeat + origDuration + rawDeltaBeats;
        double targetDur = juce::jmax (0.05, origDuration + rawDeltaBeats);
        if (sp->snapOn)
        {
            const double snappedEnd = std::floor (rawEnd / step + 0.5 + TempoMap::kGridEps) * step;
            targetDur = juce::jmax (step, snappedEnd - origStartBeat);
        }
        double deltaDur = targetDur - origDuration;
        if (! origNotes.empty())
        {
            double minDur = origNotes.front().durationBeats;
            double maxDur = origNotes.front().durationBeats;
            for (const auto& o : origNotes)
            {
                minDur = juce::jmin (minDur, o.durationBeats);
                maxDur = juce::jmax (maxDur, o.durationBeats);
            }
            const double loDur = 0.05 - minDur;
            const double hiDur = 1e6 - maxDur;
            if (loDur <= hiDur)
                deltaDur = juce::jlimit (loDur, hiDur, deltaDur);
        }
        const double incDur = deltaDur - appliedDeltaDur;
        if (std::abs (incDur) >= 1e-9)
        {
            if (editor.resizeMidiNotes (editRef().track, editRef().clip, selectedNotes, incDur, error))
                appliedDeltaDur = deltaDur;
            else
                report (error);
        }
        refresh();
        if (onStructure) onStructure();
    }
    else if (mode == Mode::resizeClipEnd)
    {
        const double step = juce::jmax (0.125, sp->tempo.gridBeats (sp->grid, sp->tempo.samplesToBeats ((double) sp->clip.start)));
        const double rawBeat = juce::jmax (0.25, xToBeat (p.x));
        const double targetBeat = sp->snapOn
            ? juce::jmax (step, std::floor (rawBeat / step + 0.5 + TempoMap::kGridEps) * step)
            : rawBeat;
        const double clipStartBeat = sp->tempo.samplesToBeats ((double) sp->clip.start);
        const auto endSample = (juce::int64) std::llround (sp->tempo.beatsToSamples (clipStartBeat + targetBeat));
        const auto newLen = juce::jmax ((juce::int64) 1, endSample - sp->clip.start);
        if (! editor.resizeMidiClip (editRef().track, editRef().clip, newLen, error))
            report (error);
        refresh();
        if (onStructure) onStructure();
    }
    else if (mode == Mode::controllerPoint)
    {
        if (! juce::isPositiveAndBelow (dragController, (int) controllerOrig.size()))
            return;
        // the point goes to the pointer (snapped in beats when Snap is on); the list it started from is the base of every step
        const double step = juce::jmax (0.125, sp->tempo.gridBeats (sp->grid, sp->tempo.samplesToBeats ((double) sp->clip.start)));
        double beat = juce::jmin (1.0e7, juce::jmax (0.0, xToBeat (p.x)));
        if (sp->snapOn)
            beat = juce::jmax (0.0, std::floor (beat / step + 0.5 + TempoMap::kGridEps) * step);
        auto list = controllerOrig;
        list[(size_t) dragController].beat = beat;
        list[(size_t) dragController].value = yToCtrlValue (p.y);
        selectControllers ({ list[(size_t) dragController] });
        setControllerList (list, "Move MIDI controller");
    }
    else if (mode == Mode::controllerRange)
    {
        const auto lane = controllerLaneBounds();
        const int x = lane.getConstrainedPoint (p).x;
        marqueeRect = { juce::jmin (marqueeOrigin.x, x), lane.getY(), std::abs (x - marqueeOrigin.x), lane.getHeight() };
        selectedControllers = rangeInitialSelection;
        for (const auto& c : sp->clip.controllers)
        {
            const int cx = juce::roundToInt (beatToX (c.beat));
            if (isShownController (c) && cx >= marqueeRect.getX() && cx <= marqueeRect.getRight() && ! isControllerSelected (c))
                selectedControllers.push_back (c);
        }
        selectControllers (selectedControllers);
    }
    else if (mode == Mode::velocity)
    {
        const int curVel = yToVel (p.y);
        applyVelocitySweep (*sp, lastVelX, lastVel, p.x, curVel);
        lastVelX = p.x;
        lastVel = curVel;
        refresh();
        if (onStructure) onStructure();
    }
}

void PianoRollView::mouseUp (const juce::MouseEvent& e)
{
    if (e.source.getIndex() != dragSourceIndex) return;
    dragSourceIndex = -1;
    sendPreviewNoteOff();
    if (mode == Mode::marquee || mode == Mode::controllerRange)
    {
        mode = Mode::none;
        marqueeRect = {};
        marqueeInitialSelection.clear();
        repaint();
        return;
    }
    const bool wasEdit = (mode == Mode::moveNote || mode == Mode::resizeNote || mode == Mode::resizeClipEnd || mode == Mode::velocity || mode == Mode::controllerPoint);
    endDrag();
    if (wasEdit)
        edited();
}

// While a render runs the press selects and the drag is refused: a gesture takes the lock the render holds.
void PianoRollView::beginDrag (Mode kind, const juce::String& label)
{
    mode = session.renderRunning() ? Mode::refused : kind;
    if (mode == kind) beginGesture (label);
}

void PianoRollView::endDrag()
{
    if (mode == Mode::moveNote && appliedDeltaPitch != 0 && targetRef.valid())
    {
        std::vector<MidiNote> was;
        std::vector<int> pitches;
        for (const auto& n : origNotes)
        {
            was.push_back ({ n.startBeat, n.durationBeats, n.pitch, 100, n.channel });
            pitches.push_back (n.pitch + appliedDeltaPitch);
        }
        juce::String error;
        if (! editor.carryKeyPressure (editRef().track, editRef().clip, was, pitches, error)) report (error);
    }
    mode = Mode::none;
    dragNote = -1;
    origNotes.clear();
    controllerOrig.clear();
    dragController = -1;
    marqueeRect = {};
    endGesture();
}

void PianoRollView::applyVelocitySweep (const PianoRollSnapshot& s, int x0, int v0, int x1, int v1)
{
    const int xMin = juce::jmin (x0, x1) - 6;
    const int xMax = juce::jmax (x0, x1) + 6;
    const int dx = x1 - x0;
    const bool filterSel = ! selectedNotes.empty();
    juce::String error;
    for (int i = 0; i < (int) s.clip.notes.size(); ++i)
    {
        if (filterSel && ! isSelected (i))
            continue;
        const int cx = juce::roundToInt (beatToX (s.clip.notes[(size_t) i].startBeat));
        if (cx < xMin || cx > xMax)
            continue;
        int vel = v1;
        if (std::abs (dx) >= 2)
        {
            const double t = juce::jlimit (0.0, 1.0, (double) (cx - x0) / (double) dx);
            vel = juce::jlimit (1, 127, juce::roundToInt ((double) v0 + ((double) v1 - (double) v0) * t));
        }
        if (! editor.setMidiNoteVelocity (editRef().track, editRef().clip, i, vel, error))
            report (error);
    }
}

void PianoRollView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        const int anchorX = juce::jmax (noteGridBounds().getX(), e.x);
        const double anchorBeat = juce::jmax (0.0, xToBeat (anchorX));
        pxPerBeat = juce::jlimit (kMinPxPerBeat, kMaxPxPerBeat, pxPerBeat * std::pow (2.0, wheel.deltaY * 3.0));
        scrollBeats = juce::jmax (0.0, anchorBeat - (double) (anchorX - noteGridBounds().getX()) / pxPerBeat);
    }
    else if (e.mods.isShiftDown() || std::abs (wheel.deltaX) > std::abs (wheel.deltaY))
    {
        const double delta = (! e.mods.isShiftDown() && std::abs (wheel.deltaX) > std::abs (wheel.deltaY))
            ? wheel.deltaX : (std::abs (wheel.deltaY) > 0.0f ? wheel.deltaY : wheel.deltaX);
        scrollBeats = juce::jmax (0.0, scrollBeats - delta * 2.0);
    }
    else
    {
        scrollY = juce::jlimit (0, maxScrollY(), scrollY - juce::roundToInt (wheel.deltaY * 180.0));
    }
    repaint();
}
} // namespace olympus::gui
