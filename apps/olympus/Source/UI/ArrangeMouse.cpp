// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// ArrangeView: the layout and the mouse.

#include "ArrangeShared.h"

namespace olympus::gui
{
// ---- layout ------------------------------------------------------------------------------------------------------------------------
void ArrangeView::resized()
{
    layoutHeaders();
}

ClipRef ArrangeView::clipAt (juce::Point<int> p) const
{
    if (p.x < kHeaderWidth || scrollStripBounds().contains (p)) return {};
    const auto s = snapshot();
    const double pps = pxPerSample (s.rate);
    const int track = trackAt (s, p.y);
    if (track < 0) return {};
    const auto& clips = s.tracks[(size_t) track].clips;
    for (int c = (int) clips.size() - 1; c >= 0; --c)
        if (clipRect (s, track, clips[(size_t) c].start, clips[(size_t) c].length, pps).contains (p))
            return { track, c };
    return {};
}

juce::Rectangle<int> ArrangeView::clipBounds (ClipRef ref) const
{
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size()) return {};
    const auto& clips = s.tracks[(size_t) ref.track].clips;
    if (ref.clip >= (int) clips.size()) return {};
    const auto& c = clips[(size_t) ref.clip];
    return clipRect (s, ref.track, c.start, c.length, pxPerSample (s.rate));
}

MidiClipRef ArrangeView::midiClipAt (juce::Point<int> p) const
{
    if (p.x < kHeaderWidth || scrollStripBounds().contains (p)) return {};
    const auto s = snapshot();
    const double pps = pxPerSample (s.rate);
    const int track = trackAt (s, p.y);
    if (track < 0) return {};
    const auto& clips = s.tracks[(size_t) track].midiClips;
    for (int c = (int) clips.size() - 1; c >= 0; --c)
        if (clipRect (s, track, clips[(size_t) c].start, clips[(size_t) c].length, pps).contains (p))
            return { track, c };
    return {};
}

juce::Rectangle<int> ArrangeView::midiClipBounds (MidiClipRef ref) const
{
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size()) return {};
    const auto& clips = s.tracks[(size_t) ref.track].midiClips;
    if (ref.clip >= (int) clips.size()) return {};
    const auto& c = clips[(size_t) ref.clip];
    return clipRect (s, ref.track, c.start, c.length, pxPerSample (s.rate));
}

// ---- mouse -------------------------------------------------------------------------------------------------------------------------
void ArrangeView::mouseMove (const juce::MouseEvent& e)
{
    hoverPos = e.getPosition();
}

void ArrangeView::mouseExit (const juce::MouseEvent&)
{
    hoverPos = { -1, -1 };
}

juce::MouseCursor ArrangeView::getMouseCursor()
{
    if (mode == Mode::trimStart || mode == Mode::trimEnd || mode == Mode::fadeIn || mode == Mode::fadeOut
        || mode == Mode::resizeMidiStart || mode == Mode::resizeMidiEnd)
        return juce::MouseCursor::LeftRightResizeCursor;
    if (mode == Mode::marker || mode == Mode::autoPoint)
        return juce::MouseCursor::PointingHandCursor;
    if (hoverPos.x < kHeaderWidth || hoverPos.y < 0 || scrollStripBounds().contains (hoverPos))
        return juce::MouseCursor::NormalCursor;

    const auto s = snapshot();
    const double pps = pxPerSample (s.rate);
    if (hoverPos.y >= kRulerHeight + kLoopHeight + kPunchHeight && hoverPos.y < laneTop())
    {
        if (markerAt (s, hoverPos, pps) >= 0)
            return juce::MouseCursor::PointingHandCursor;
        return juce::MouseCursor::NormalCursor;
    }
    if (hoverPos.y < laneTop())
        return juce::MouseCursor::NormalCursor;

    const int track = trackAt (s, hoverPos.y);
    if (track < 0)
        return juce::MouseCursor::NormalCursor;
    if (s.tracks[(size_t) track].showAutomation && autoLaneRect (s, track).contains (hoverPos))
    {
        if (hitAutoPoint (s, track, hoverPos, pps) >= 0)
            return juce::MouseCursor::PointingHandCursor;
        return juce::MouseCursor::NormalCursor;
    }
    const auto midiHit = midiClipAt (hoverPos);
    if (midiHit.valid())
    {
        const auto r = midiClipBounds (midiHit);
        const bool canEdge = r.getWidth() >= 12;
        const bool edgeStart = canEdge && (hoverPos.x - r.getX() <= kEdgeGrab);
        const bool edgeEnd = canEdge && ! edgeStart && (r.getRight() - hoverPos.x <= kEdgeGrab);
        if (edgeStart || edgeEnd)
            return juce::MouseCursor::LeftRightResizeCursor;
        return juce::MouseCursor::NormalCursor;
    }
    const auto& clips = s.tracks[(size_t) track].clips;
    for (int c = (int) clips.size() - 1; c >= 0; --c)
    {
        const auto r = clipRect (s, track, clips[(size_t) c].start, clips[(size_t) c].length, pps);
        if (! r.contains (hoverPos)) continue;
        const ClipRef hit { track, c };
        const auto& clip = clips[(size_t) c];
        const bool edgeStart = hoverPos.x - r.getX() <= kEdgeGrab;
        const bool edgeEnd = r.getRight() - hoverPos.x <= kEdgeGrab;
        const bool fadeInHit = (clip.fadeIn > 0 || ! edgeStart) && hitFadeIn (s, hit, hoverPos, pps);
        const bool fadeOutHit = (clip.fadeOut > 0 || ! edgeEnd) && hitFadeOut (s, hit, hoverPos, pps);
        if (fadeInHit || fadeOutHit || edgeStart || edgeEnd)
            return juce::MouseCursor::LeftRightResizeCursor;
        break;
    }
    return juce::MouseCursor::NormalCursor;
}

void ArrangeView::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    endGesture(); // a second press (another pointer, or a release a modal loop swallowed) closes the first drag's step instead of nesting inside it
    dragSourceIndex = e.source.getIndex();
    const auto p = e.getPosition();
    hoverPos = p;
    const auto s = snapshot();
    const double pps = pxPerSample (s.rate);
    pressX = p.x;
    pressY = p.y;
    mode = Mode::none;
    dragClips.clear();
    dragMinOrigStart = 0;
    pendingSingleSelect = {};
    didDragMove = false;
    marqueeRect = {};
    marqueeAdditive = false;
    marqueeBaseSelection.clear();

    if (p.x < kHeaderWidth)
    {
        // the LOOP label switches the loop on and off
        if (p.y >= kRulerHeight && p.y < kRulerHeight + kLoopHeight)
        {
            if (refusedByRender()) return;
            editor.setLoop (s.loopStart, s.loopEnd, ! s.loopOn);
            edited();
        }
        return;
    }

    const auto strip = scrollStripBounds();
    if (strip.contains (p))
    {
        if (e.mods.isPopupMenu()) return;
        mode = Mode::scrollX;
        float thumbX = 0.0f, thumbW = 0.0f;
        scrollThumbMetrics (s, pps, thumbX, thumbW, dragTotalSamples);
        const double visibleSpan = (double) juce::jmax (1, strip.getWidth()) / pps;
        const double maxScroll = juce::jmax (0.0, dragTotalSamples - visibleSpan);
        if ((float) p.x < thumbX || (float) p.x > thumbX + thumbW)
        {
            const float sw = (float) juce::jmax (1, strip.getWidth());
            const float avail = juce::jmax (1.0f, sw - thumbW);
            const float targetThumbX = juce::jlimit (0.0f, avail, (float) (p.x - strip.getX()) - thumbW * 0.5f);
            scrollSamples = ((double) targetThumbX / (double) avail) * maxScroll;
        }
        dragScrollStart = scrollSamples;
        repaint();
        return;
    }

    if (p.y < kRulerHeight)
    {
        if (e.mods.isPopupMenu())
        {
            rulerMenu (rulerSpotAt (s, p, pps));
            return;
        }
        mode = Mode::ruler;
        seekTo ((juce::int64) xToSample (p.x, pps));
        return;
    }

    if (p.y < kRulerHeight + kLoopHeight)
    {
        if (e.mods.isPopupMenu()) return;
        if (session.renderRunning()) { mode = Mode::refused; return; }
        mode = Mode::loop;
        anchor = snapped (s, (juce::int64) juce::jmax (0.0, xToSample (p.x, pps)));
        beginGesture ("Loop");
        return;
    }

    if (p.y < kRulerHeight + kLoopHeight + kPunchHeight)
    {
        // the punch lane (F5): dragged like the loop; the punch keeps its on or off state
        if (e.mods.isPopupMenu()) return;
        if (session.renderRunning()) { mode = Mode::refused; return; }
        mode = Mode::punch;
        anchor = snapped (s, (juce::int64) juce::jmax (0.0, xToSample (p.x, pps)));
        beginGesture ("Punch");
        return;
    }

    if (p.y < laneTop())
    {
        const int m = markerAt (s, p, pps);
        if (m >= 0)
        {
            if (e.mods.isPopupMenu()) { markerMenu (m); return; }
            if (session.renderRunning()) { mode = Mode::refused; return; }
            mode = Mode::marker;
            dragMarker = m;
            origMarker = s.markers[(size_t) m].start;
            beginGesture ("Move marker");
            return;
        }
        mode = Mode::ruler;
        seekTo ((juce::int64) xToSample (p.x, pps));
        return;
    }

    // take lanes (F8): a click on a sub-lane's label promotes that take; a press on the lane starts a comp (mouseDrag, mouseUp)
    int takeTrack = -1;
    const int takeLane = takeLaneAt (s, p, takeTrack);
    if (takeLane >= 0)
    {
        if (e.mods.isPopupMenu()) return;
        const int clip = takeClipsOf (s, takeTrack)[(size_t) takeLane];
        if (refusedByRender()) return;
        if (p.x < kHeaderWidth + kTakeLabelWidth)
        {
            juce::String error;
            if (! editor.promoteTake (takeTrack, clip, error)) report (error);
            edited();
            return;
        }
        mode = Mode::takeComp;
        dragTakeTrack = takeTrack;
        dragTakeClip = clip;
        takeAnchor = snapped (s, (juce::int64) juce::jmax (0.0, xToSample (p.x, pps)));
        takeCurrent = takeAnchor;
        repaint();
        return;
    }

    // automation lanes
    const int hoverTrack = trackAt (s, p.y);
    if (hoverTrack >= 0 && s.tracks[(size_t) hoverTrack].showAutomation)
    {
        const auto autoR = autoLaneRect (s, hoverTrack);
        if (autoR.contains (p))
        {
            const auto& targetId = s.tracks[(size_t) hoverTrack].activeAutoTarget;
            const int hitPt = hitAutoPoint (s, hoverTrack, p, pps);
            if (e.mods.isPopupMenu())
            {
                if (hitPt >= 0)
                    autoPointMenu (hoverTrack, targetId, hitPt);
                return;
            }
            if (hitPt < 0 && refusedByRender()) return;
            if (hitPt >= 0)
            {
                if (session.renderRunning()) { mode = Mode::refused; return; }
                mode = Mode::autoPoint;
                dragAutoTrack = hoverTrack;
                dragAutoTarget = targetId;
                dragAutoPoint = hitPt;
                beginGesture ("Move automation point");
                return;
            }
            const juce::int64 sample = snapped (s, (juce::int64) juce::jmax (0.0, xToSample (p.x, pps)));
            const float val = autoYToValue (p.y, autoR);
            beginGesture ("Add automation point");
            juce::String error;
            const int added = editor.addAutomationPoint (hoverTrack, targetId, sample, val, AutoCurveType::Linear, error);
            if (added >= 0)
            {
                mode = Mode::autoPoint;
                dragAutoTrack = hoverTrack;
                dragAutoTarget = targetId;
                dragAutoPoint = added;
                changed();
            }
            else
            {
                endGesture();
                report (error);
            }
            return;
        }
    }

    // the lanes
    auto beginGroupMove = [&] (ClipRef primaryRef, juce::int64 primaryStart)
    {
        dragClips.clear();
        dragMinOrigStart = std::numeric_limits<juce::int64>::max();
        for (const auto& r : effectiveSelection())
        {
            if (! r.valid() || ! juce::isPositiveAndBelow (r.track, (int) s.tracks.size())) continue;
            if (r.isMidi)
            {
                if (! juce::isPositiveAndBelow (r.clip, (int) s.tracks[(size_t) r.track].midiClips.size())) continue;
                const auto st = s.tracks[(size_t) r.track].midiClips[(size_t) r.clip].start;
                dragClips.push_back ({ r, st });
                dragMinOrigStart = juce::jmin (dragMinOrigStart, st);
            }
            else
            {
                if (! juce::isPositiveAndBelow (r.clip, (int) s.tracks[(size_t) r.track].clips.size())) continue;
                const auto st = s.tracks[(size_t) r.track].clips[(size_t) r.clip].start;
                dragClips.push_back ({ r, st });
                dragMinOrigStart = juce::jmin (dragMinOrigStart, st);
            }
        }
        if (dragClips.empty())
        {
            dragMinOrigStart = primaryStart;
            dragClips.push_back ({ primaryRef, primaryStart });
        }
        dragClip = primaryRef;
        origStart = primaryStart;
        mode = Mode::move;
        beginGesture ("Move clips");
    };

    const auto midiHit = midiClipAt (p);
    if (midiHit.valid())
    {
        const ClipRef midiRef { midiHit.track, midiHit.clip, true };
        if (e.mods.isPopupMenu())
        {
            if (! isSelected (midiHit.track, midiHit.clip, true))
                selectSingleClip (midiRef);
            repaint();
            midiClipMenu (midiHit);
            return;
        }
        if (e.mods.isShiftDown())
        {
            toggleClipSelection (midiRef);
            repaint();
            return;
        }
        const auto& mc = s.tracks[(size_t) midiHit.track].midiClips[(size_t) midiHit.clip];
        if (session.renderRunning())
        {
            // a click selects; a drag is refused when it moves (mouseDrag)
            if (! isSelected (midiHit.track, midiHit.clip, true)) selectSingleClip (midiRef);
            mode = Mode::refused;
            repaint();
            return;
        }
        const auto r = midiClipBounds (midiHit);
        const bool canEdge = r.getWidth() >= 12;
        const bool edgeStart = canEdge && (p.x - r.getX() <= kEdgeGrab);
        const bool edgeEnd = canEdge && ! edgeStart && (r.getRight() - p.x <= kEdgeGrab);
        if (edgeStart)
        {
            selectSingleClip (midiRef);
            repaint();
            dragMidiClip = midiHit;
            origMidiClip = mc;
            origStart = mc.start;
            origEnd = mc.end();
            mode = Mode::resizeMidiStart;
            beginGesture ("Resize MIDI clip");
            return;
        }
        if (edgeEnd)
        {
            selectSingleClip (midiRef);
            repaint();
            dragMidiClip = midiHit;
            origStart = mc.start;
            origEnd = mc.end();
            mode = Mode::resizeMidiEnd;
            beginGesture ("Resize MIDI clip");
            return;
        }
        if (isSelected (midiHit.track, midiHit.clip, true) && effectiveSelection().size() > 1)
        {
            pendingSingleSelect = midiRef;
            repaint();
            beginGroupMove (midiRef, mc.start);
            return;
        }
        selectSingleClip (midiRef);
        repaint();
        dragMidiClip = midiHit;
        origStart = mc.start;
        mode = Mode::moveMidi;
        beginGesture ("Move MIDI clip");
        return;
    }

    const auto hit = clipAt (p);
    if (! hit.valid())
    {
        if (! e.mods.isPopupMenu())
        {
            if (e.mods.isAltDown())
            {
                seekTo (snapped (s, (juce::int64) juce::jmax (0.0, xToSample (p.x, pps))));
                return;
            }
            marqueeAdditive = e.mods.isShiftDown();
            if (marqueeAdditive)
                marqueeBaseSelection = effectiveSelection();
            else
                clearSelection();
            mode = Mode::marquee;
            marqueeRect = { p.x, p.y, 0, 0 };
        }
        else
        {
            const int track = trackAt (s, p.y);
            if (track >= 0) laneMenu (track, (juce::int64) juce::jmax (0.0, xToSample (p.x, pps)));
        }
        repaint();
        return;
    }

    const ClipRef hitRef { hit.track, hit.clip, false };
    if (e.mods.isPopupMenu())
    {
        if (! isSelected (hit.track, hit.clip, false))
            selectSingleClip (hitRef);
        repaint();
        clipMenu (hit);
        return;
    }
    if (e.mods.isShiftDown())
    {
        toggleClipSelection (hitRef);
        repaint();
        return;
    }

    if (session.renderRunning())
    {
        if (! isSelected (hit.track, hit.clip, false)) selectSingleClip (hitRef);
        mode = Mode::refused;
        repaint();
        return;
    }

    // the clip gain line (G): a point under the press is dragged, a press on the line adds a point there (and a drag moves it), Alt-click
    // on a point deletes it; anywhere else the clip is moved as before
    if (showClipGain)
    {
        const int gainPoint = hitGainPoint (s, hit, p, pps);
        if (gainPoint >= 0 || onGainLine (s, hit, p, pps))
        {
            juce::String error;
            if (e.mods.isAltDown())
            {
                if (gainPoint >= 0 && ! editor.removeClipGainPoint (hit.track, hit.clip, gainPoint, error)) report (error);
                repaint();
                return;
            }
            beginGesture (gainPoint >= 0 ? "Move gain point" : "Add gain point");
            int index = gainPoint;
            if (index < 0)
            {
                const auto& gc = s.tracks[(size_t) hit.track].clips[(size_t) hit.clip];
                index = editor.addClipGainPoint (hit.track, hit.clip, sourceSampleAt (gc, p.x, pps), gainDbOfY ((float) p.y, clipBounds (hit)), error);
                if (index < 0)
                {
                    endGesture();
                    report (error);
                    repaint();
                    return;
                }
            }
            dragClip = hit;
            dragGainPoint = index;
            mode = Mode::gainPoint;
            repaint();
            return;
        }
    }

    const auto& c = s.tracks[(size_t) hit.track].clips[(size_t) hit.clip];
    const auto r = clipBounds (hit);
    const bool edgeStart = p.x - r.getX() <= kEdgeGrab;
    const bool edgeEnd = r.getRight() - p.x <= kEdgeGrab;
    const bool fadeInHit = c.fadeIn > 0 && hitFadeIn (s, hit, p, pps);
    const bool fadeOutHit = c.fadeOut > 0 && hitFadeOut (s, hit, p, pps);
    const bool edgeOrFade = fadeInHit || fadeOutHit || edgeStart || edgeEnd || hitFadeIn (s, hit, p, pps) || hitFadeOut (s, hit, p, pps);

    if (! edgeOrFade && isSelected (hit.track, hit.clip, false) && effectiveSelection().size() > 1)
    {
        pendingSingleSelect = hitRef;
        repaint();
        beginGroupMove (hitRef, c.start);
        return;
    }

    selectSingleClip (hitRef);
    repaint();

    dragClip = hit;
    origStart = c.start;
    origEnd = c.end();
    origFadeIn = c.fadeIn;
    origFadeOut = c.fadeOut;

    if (fadeInHit) mode = Mode::fadeIn;
    else if (fadeOutHit) mode = Mode::fadeOut;
    else if (edgeStart) mode = Mode::trimStart;
    else if (edgeEnd) mode = Mode::trimEnd;
    else if (hitFadeIn (s, hit, p, pps)) mode = Mode::fadeIn;
    else if (hitFadeOut (s, hit, p, pps)) mode = Mode::fadeOut;
    else mode = Mode::move;

    switch (mode)
    {
        case Mode::fadeIn: beginGesture ("Clip fade in"); break;
        case Mode::fadeOut: beginGesture ("Clip fade out"); break;
        case Mode::trimStart: beginGesture ("Trim clip start"); break;
        case Mode::trimEnd: beginGesture ("Trim clip end"); break;
        default: beginGesture ("Move clip"); break;
    }
}

void ArrangeView::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) return;
    const auto midiHit = midiClipAt (e.getPosition());
    if (! midiHit.valid()) return;
    selectSingleClip ({ midiHit.track, midiHit.clip, true });
    repaint();
    if (onOpenMidiClip) onOpenMidiClip (midiHit);
}

void ArrangeView::mouseDrag (const juce::MouseEvent& e)
{
    if (e.source.getIndex() != dragSourceIndex) return; // only the pointer that began the drag moves it
    if (mode == Mode::none) return;
    const auto p = e.getPosition();
    hoverPos = p;
    if (mode == Mode::refused)   // a press while a render runs: the reason comes once, and only when something would have moved
    {
        if (std::abs (p.x - pressX) + std::abs (p.y - pressY) < 4) return;
        mode = Mode::none;
        refusedByRender();
        return;
    }
    const auto s = snapshot();
    const double pps = pxPerSample (s.rate);
    const double deltaSamples = (double) (p.x - pressX) / pps;
    juce::String error;

    switch (mode)
    {
        case Mode::ruler:
            seekTo ((juce::int64) xToSample (p.x, pps));
            return;

        case Mode::gainPoint:
        {
            if (! juce::isPositiveAndBelow (dragClip.track, (int) s.tracks.size())
                || ! juce::isPositiveAndBelow (dragClip.clip, (int) s.tracks[(size_t) dragClip.track].clips.size()))
                return;
            const auto& gc = s.tracks[(size_t) dragClip.track].clips[(size_t) dragClip.clip];
            const int index = editor.moveClipGainPoint (dragClip.track, dragClip.clip, dragGainPoint, sourceSampleAt (gc, p.x, pps),
                                                        gainDbOfY ((float) p.y, clipBounds (dragClip)), error);
            if (index < 0) report (error);
            else dragGainPoint = index;
            changed();
            return;
        }

        case Mode::scrollX:
        {
            const auto strip = scrollStripBounds();
            if (strip.isEmpty()) return;
            const double visibleSpan = (double) juce::jmax (1, strip.getWidth()) / pps;
            const double maxScroll = juce::jmax (0.0, dragTotalSamples - visibleSpan);
            const float sw = (float) juce::jmax (1, strip.getWidth());
            const float thumbW = juce::jlimit (1.0f, sw, juce::jmax (20.0f, (float) (visibleSpan / juce::jmax (1.0, dragTotalSamples) * sw)));
            const float avail = juce::jmax (1.0f, sw - thumbW);
            const double delta = ((double) (p.x - pressX) / (double) avail) * maxScroll;
            scrollSamples = juce::jlimit (0.0, maxScroll, dragScrollStart + delta);
            repaint();
            return;
        }

        case Mode::loop:
        {
            const auto end = snapped (s, (juce::int64) juce::jmax (0.0, xToSample (p.x, pps)));
            if (end != anchor)
                editor.setLoop (std::min (anchor, end), std::max (anchor, end), true);
            break;
        }

        case Mode::punch:
        {
            const auto end = snapped (s, (juce::int64) juce::jmax (0.0, xToSample (p.x, pps)));
            if (end != anchor)
            {
                juce::String error;
                if (! editor.setPunch (s.punchOn, std::min (anchor, end), std::max (anchor, end), error)) { report (error); return; }
            }
            break;
        }

        case Mode::marker:
        {
            if (! juce::isPositiveAndBelow (dragMarker, (int) s.markers.size())) return;
            const auto target = snapped (s, (juce::int64) juce::jmax (0.0, (double) origMarker + deltaSamples));
            // the list stays sorted, so the marker held can change its place in it; a beat-locked one also lands beside `target`
            if (! editor.moveMarker (dragMarker, target, error, &dragMarker)) { report (error); return; }
            break;
        }

        case Mode::marquee:
        {
            marqueeRect = juce::Rectangle<int>::leftTopRightBottom (std::min (pressX, p.x), std::min (pressY, p.y),
                                                                    std::max (pressX, p.x), std::max (pressY, p.y));
            selectedClips = marqueeBaseSelection;
            if (p.x != pressX || p.y != pressY)
            {
                const juce::Rectangle<int> hitRect (marqueeRect.getX(), marqueeRect.getY(),
                                                    juce::jmax (1, marqueeRect.getWidth()),
                                                    juce::jmax (1, marqueeRect.getHeight()));
                for (int t = 0; t < (int) s.tracks.size(); ++t)
                {
                    const auto& clips = s.tracks[(size_t) t].clips;
                    for (int c = 0; c < (int) clips.size(); ++c)
                    {
                        if (clipRect (s, t, clips[(size_t) c].start, clips[(size_t) c].length, pps).intersects (hitRect))
                        {
                            const ClipRef r { t, c, false };
                            if (std::find (selectedClips.begin(), selectedClips.end(), r) == selectedClips.end())
                                selectedClips.push_back (r);
                        }
                    }
                    const auto& midiClips = s.tracks[(size_t) t].midiClips;
                    for (int mc = 0; mc < (int) midiClips.size(); ++mc)
                    {
                        if (clipRect (s, t, midiClips[(size_t) mc].start, midiClips[(size_t) mc].length, pps).intersects (hitRect))
                        {
                            const ClipRef r { t, mc, true };
                            if (std::find (selectedClips.begin(), selectedClips.end(), r) == selectedClips.end())
                                selectedClips.push_back (r);
                        }
                    }
                }
            }
            syncPrimaryFromSelection();
            repaint();
            return;
        }

        case Mode::move:
        {
            if (dragClips.size() > 1)
            {
                const auto snappedPrimary = snapped (s, (juce::int64) juce::jmax (0.0, (double) origStart + (double) std::llround (deltaSamples)));
                juce::int64 delta = snappedPrimary - origStart;
                if (dragMinOrigStart + delta < 0)
                    delta = -dragMinOrigStart;
                if (std::abs (p.x - pressX) > 2 || std::abs (p.y - pressY) > 2 || delta != 0)
                    didDragMove = true;
                for (const auto& item : dragClips)
                {
                    const juce::int64 target = juce::jmax ((juce::int64) 0, item.origStart + delta);
                    if (item.ref.isMidi)
                    {
                        if (! editor.moveMidiClip (item.ref.track, item.ref.clip, target, error))
                            report (error);
                    }
                    else
                    {
                        if (! editor.moveClip (item.ref.track, item.ref.clip, target, error))
                            report (error);
                    }
                }
                break;
            }
            const int lane = trackAt (s, p.y);
            const auto newStart = snapped (s, (juce::int64) juce::jmax (0.0, (double) origStart + std::llround (deltaSamples)));
            if (lane >= 0 && lane != dragClip.track)
            {
                const auto moved = editor.moveClipToTrack (dragClip.track, dragClip.clip, lane, newStart, error);
                if (moved.valid()) { dragClip = moved; selectSingleClip (moved); }
                else report (error);
            }
            else if (! editor.moveClip (dragClip.track, dragClip.clip, newStart, error))
                report (error);
            break;
        }

        case Mode::moveMidi:
        {
            const auto newStart = snapped (s, (juce::int64) juce::jmax (0.0, (double) origStart + (double) std::llround (deltaSamples)));
            if (! editor.moveMidiClip (dragMidiClip.track, dragMidiClip.clip, newStart, error))
                report (error);
            break;
        }

        case Mode::resizeMidiStart:
        {
            const auto targetStart = juce::jlimit ((juce::int64) 0, juce::jmax ((juce::int64) 0, origEnd - 1),
                                                   snapped (s, (juce::int64) juce::jmax (0.0, (double) origStart + (double) std::llround (deltaSamples))));
            if (! editor.resizeMidiClipStart (dragMidiClip.track, dragMidiClip.clip, targetStart, error, &origMidiClip))
                report (error);
            break;
        }

        case Mode::resizeMidiEnd:
        {
            const auto targetEnd = snapped (s, (juce::int64) juce::jmax (0.0, (double) origEnd + (double) std::llround (deltaSamples)));
            const auto newLen = juce::jmax ((juce::int64) 1, targetEnd - origStart);
            if (! editor.resizeMidiClip (dragMidiClip.track, dragMidiClip.clip, newLen, error))
                report (error);
            break;
        }

        case Mode::trimStart:
        {
            const auto targetStart = snapped (s, (juce::int64) juce::jmax (0.0, (double) origStart + std::llround (deltaSamples)));
            if (! editor.trimStart (dragClip.track, dragClip.clip, targetStart, error))
                report (error);
            else if (origFadeIn > 0 || origFadeOut > 0)
                editor.setClipFades (dragClip.track, dragClip.clip, origFadeIn, origFadeOut, error);
            break;
        }

        case Mode::trimEnd:
        {
            const auto targetEnd = snapped (s, (juce::int64) juce::jmax (0.0, (double) origEnd + std::llround (deltaSamples)));
            if (! editor.trimEnd (dragClip.track, dragClip.clip, targetEnd, error))
                report (error);
            else if (origFadeIn > 0 || origFadeOut > 0)
                editor.setClipFades (dragClip.track, dragClip.clip, origFadeIn, origFadeOut, error);
            break;
        }

        case Mode::fadeIn:
            if (! editor.setClipFades (dragClip.track, dragClip.clip, origFadeIn + std::llround (deltaSamples), origFadeOut, error))
                report (error);
            break;

        case Mode::fadeOut:
            if (! editor.setClipFades (dragClip.track, dragClip.clip, origFadeIn, origFadeOut - std::llround (deltaSamples), error))
                report (error);
            break;

        case Mode::autoPoint:
        {
            if (! juce::isPositiveAndBelow (dragAutoTrack, (int) s.tracks.size())) break;
            const auto autoR = autoLaneRect (s, dragAutoTrack);
            if (autoR.isEmpty()) break;
            const juce::int64 targetSample = snapped (s, (juce::int64) juce::jmax (0.0, xToSample (p.x, pps)));
            const float targetVal = autoYToValue (p.y, autoR);
            int newIndex = dragAutoPoint;
            if (! editor.moveAutomationPoint (dragAutoTrack, dragAutoTarget, dragAutoPoint, targetSample, targetVal, error, &newIndex))
            {
                report (error);
                break;
            }
            dragAutoPoint = newIndex;
            break;
        }

        case Mode::takeComp:
            takeCurrent = snapped (s, (juce::int64) juce::jmax (0.0, xToSample (p.x, pps)));
            break;

        case Mode::none:
            break;
    }
    changed();
}

void ArrangeView::mouseUp (const juce::MouseEvent& e)
{
    if (e.source.getIndex() != dragSourceIndex) return; // another pointer's release does not end this drag
    dragSourceIndex = -1;
    if (mode == Mode::marquee)
    {
        mode = Mode::none;
        marqueeRect = {};
        marqueeAdditive = false;
        marqueeBaseSelection.clear();
        repaint();
        return;
    }
    if (mode == Mode::move && pendingSingleSelect.valid() && ! didDragMove)
    {
        selectSingleClip (pendingSingleSelect);
        pendingSingleSelect = {};
        dragClips.clear();
        didDragMove = false;
        mode = Mode::none;
        endGesture();
        repaint();
        return;
    }
    if (mode == Mode::takeComp)
    {
        mode = Mode::none;
        // a press that did not move is no comp; a drag comps its range from the take (one undo step, in compTake)
        if (takeCurrent != takeAnchor)
        {
            juce::String error;
            if (! editor.compTake (dragTakeTrack, dragTakeClip, juce::jmin (takeAnchor, takeCurrent), juce::jmax (takeAnchor, takeCurrent), error).valid())
                report (error);
        }
        dragTakeTrack = -1;
        dragTakeClip = -1;
        edited();
        return;
    }
    pendingSingleSelect = {};
    dragClips.clear();
    didDragMove = false;
    const bool wasEdit = mode != Mode::none && mode != Mode::refused && mode != Mode::ruler && mode != Mode::scrollX;
    mode = Mode::none;
    endGesture();
    if (wasEdit) edited();
    else repaint();
}

void ArrangeView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const auto s = snapshot();
    const int timelineWidth = juce::jmax (1, getWidth() - kHeaderWidth);
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        const double x = (double) juce::jmax (kHeaderWidth, e.x);
        const double pps = pxPerSample (s.rate);
        const double anchorSample = xToSample (x, pps);
        zoom = juce::jlimit (kMinZoom, kMaxZoom, zoom * std::pow (2.0, wheel.deltaY * 4.0));
        const double newPps = pxPerSample (s.rate);
        scrollSamples = juce::jlimit (0.0, juce::jmax (0.0, (double) s.length - (double) timelineWidth / newPps),
                                      juce::jmax (0.0, anchorSample - (x - kHeaderWidth) / newPps));
    }
    else if (e.mods.isShiftDown() || std::abs (wheel.deltaX) > std::abs (wheel.deltaY))
    {
        const double pps = pxPerSample (s.rate);
        const bool useX = ! e.mods.isShiftDown() && std::abs (wheel.deltaX) > std::abs (wheel.deltaY);
        const double delta = useX ? wheel.deltaX : (std::abs (wheel.deltaY) > 0.0f ? wheel.deltaY : wheel.deltaX);
        scrollSamples = juce::jlimit (0.0, juce::jmax (0.0, (double) s.length - (double) timelineWidth / pps),
                                      juce::jmax (0.0, scrollSamples - delta * 0.25 * timelineWidth / pps));
    }
    else
    {
        scrollY = juce::jlimit (0, maxScrollY (s), scrollY - juce::roundToInt (wheel.deltaY * 300.0));
    }
    layoutHeaders();
    repaint();
}
} // namespace olympus::gui
