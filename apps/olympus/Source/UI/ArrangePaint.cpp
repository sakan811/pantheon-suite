// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// ArrangeView: painting.

#include "ArrangeShared.h"

namespace olympus::gui
{
// ---- painting --------------------------------------------------------------------------------------------------------------------
void ArrangeView::drawWave (juce::Graphics& g, const Clip& clip, juce::Rectangle<int> area, double pps, juce::Colour colour)
{
    if (clip.audio == nullptr || clip.audio->getNumSamples() == 0 || clip.length <= 0) return;
    const auto visible = area.getIntersection (g.getClipBounds());
    if (visible.isEmpty()) return;
    const auto& buffer = *clip.audio;
    const auto& peaks = waves->of (clip.audio);
    const auto frames = (juce::int64) buffer.getNumSamples();
    const int channels = buffer.getNumChannels();
    const float mid = (float) area.getCentreY(), half = juce::jmax (1.0f, (float) area.getHeight() * 0.5f - 3.0f);
    const int blockSize = ArrangeWaves::kBlock;

    juce::RectangleList<float> rects;
    rects.ensureStorageAllocated (visible.getWidth());
    for (int x = visible.getX(); x < visible.getRight(); ++x)
    {
        // the column's samples, relative to the clip's start and to its place in the file
        const double t0 = xToSample (x, pps) - (double) clip.start;
        const double t1 = t0 + 1.0 / pps;
        const double a = juce::jlimit (0.0, (double) clip.length, t0), b = juce::jlimit (0.0, (double) clip.length, t1);
        if (b <= a) continue;
        juce::int64 f0 = clip.offset + (juce::int64) std::floor (a);
        juce::int64 f1 = clip.offset + (juce::int64) std::ceil (b);
        f0 = juce::jlimit ((juce::int64) 0, frames - 1, f0);
        f1 = juce::jlimit (f0 + 1, frames, f1);

        float lo = 1.0f, hi = -1.0f;
        if (f1 - f0 <= blockSize)
        {
            for (int ch = 0; ch < channels; ++ch)
            {
                const float* p = buffer.getReadPointer (ch);
                for (juce::int64 i = f0; i < f1; ++i) { lo = std::min (lo, p[i]); hi = std::max (hi, p[i]); }
            }
        }
        else
        {
            const auto b0 = (size_t) (f0 / blockSize), b1 = (size_t) ((f1 - 1) / blockSize);
            const size_t numBlocks = b1 - b0 + 1;
            const size_t stride = numBlocks > 4 ? numBlocks / 4 : 1;
            for (size_t k = b0; k <= b1; k += stride)
            {
                lo = std::min (lo, peaks.lo[k]);
                hi = std::max (hi, peaks.hi[k]);
            }
            if (stride > 1)
            {
                lo = std::min (lo, peaks.lo[b1]);
                hi = std::max (hi, peaks.hi[b1]);
            }
        }
        if (hi < lo) continue;
        const float y1 = mid - juce::jlimit (-1.0f, 1.0f, hi) * half;
        const float y2 = mid - juce::jlimit (-1.0f, 1.0f, lo) * half;
        rects.addWithoutMerging (juce::Rectangle<float> ((float) x, y1, 1.0f, juce::jmax (1.0f, y2 - y1)));
    }
    g.setColour (colour);
    g.fillRectList (rects);
}

void ArrangeView::paintClip (juce::Graphics& g, const ArrangeSnapshot& s, double pps, int track, size_t clipIndex, bool selectedNow)
{
    const Clip& clip = s.tracks[(size_t) track].clips[clipIndex];
    const auto rect = clipRect (s, track, clip.start, clip.length, pps);
    const auto r = rect.toFloat();
    const bool dimmed = clip.mute || s.tracks[(size_t) track].mute;

    g.saveState();
    g.reduceClipRegion (rect.getIntersection (getLocalBounds().withTrimmedLeft (kHeaderWidth)));
    // a clip is filled with its track's colour at low strength, so the arrangement reads by track
    g.setColour (colours::panel.brighter (0.06f).interpolatedWith (trackColour (s.tracks[(size_t) track].colour, track), 0.22f).withAlpha (0.92f));
    g.fillRoundedRectangle (r, 3.0f);

    if (clip.audio == nullptr)
    {
        g.setColour (colours::warn.withAlpha (0.28f));
        for (float x = r.getX() - r.getHeight(); x < r.getRight(); x += 9.0f)
            g.drawLine (x, r.getBottom(), x + r.getHeight(), r.getY(), 1.0f);
        g.setColour (colours::warn);
        g.setFont (ui::labelFont (9.5f));
        g.drawText ("MISSING AUDIO", r.reduced (5.0f, 3.0f), juce::Justification::topLeft, false);
    }
    else
    {
        drawWave (g, clip, rect.reduced (0, 2), pps, (dimmed ? colours::dim : colours::accent).withAlpha (0.8f));
    }

    // fades: the silence above the curve
    const float fadeInX = r.getX() + (float) clip.fadeIn * (float) pps;
    const float fadeOutX = r.getRight() - (float) clip.fadeOut * (float) pps;
    g.setColour (colours::panelEdge.withAlpha (0.45f));
    if (clip.fadeIn > 0)
    {
        juce::Path p;
        p.startNewSubPath (r.getX(), r.getY());
        p.lineTo (fadeInX, r.getY());
        p.lineTo (r.getX(), r.getBottom());
        p.closeSubPath();
        g.fillPath (p);
    }
    if (clip.fadeOut > 0)
    {
        juce::Path p;
        p.startNewSubPath (fadeOutX, r.getY());
        p.lineTo (r.getRight(), r.getY());
        p.lineTo (r.getRight(), r.getBottom());
        p.closeSubPath();
        g.fillPath (p);
    }

    if (clip.mute)
    {
        g.setColour (colours::panelEdge.withAlpha (0.45f));
        g.fillRoundedRectangle (r, 3.0f);
    }

    juce::String title = clip.name;
    if (std::abs (clip.gainDb) > 0.05f) title += "  " + juce::String (clip.gainDb, 1) + " dB";
    if (clip.mute) title += "  (muted)";
    if (clip.audio != nullptr)
    {
        g.setFont (ui::labelFont (9.5f));
        g.setColour (dimmed ? colours::dim : colours::text);
        g.drawText (title, r.reduced (5.0f, 2.0f), juce::Justification::topLeft, true);
    }
    else
    {
        g.setFont (ui::labelFont (9.5f));
        g.setColour (colours::dim);
        g.drawText (title, r.withTrimmedTop (14.0f).reduced (5.0f, 0.0f), juce::Justification::topLeft, true);
    }

    // fade handles, at the top
    if (clip.fadeIn > 0)
    {
        g.setColour (colours::highlight);
        g.fillRect (fadeInX - 3.0f, r.getY(), 6.0f, 6.0f);
    }
    else if (r.getWidth() >= 28.0f)
    {
        g.setColour (colours::highlight.withAlpha (0.45f));
        g.fillRect (r.getX() + (float) kEdgeGrab, r.getY(), 6.0f, 6.0f);
    }
    if (clip.fadeOut > 0)
    {
        g.setColour (colours::highlight);
        g.fillRect (fadeOutX - 3.0f, r.getY(), 6.0f, 6.0f);
    }
    else if (r.getWidth() >= 28.0f)
    {
        g.setColour (colours::highlight.withAlpha (0.45f));
        g.fillRect (r.getRight() - (float) kEdgeGrab - 6.0f, r.getY(), 6.0f, 6.0f);
    }

    paintCrossfades (g, s, pps, track, clipIndex, rect);
    if (showClipGain)
        paintGainLine (g, pps, clip, rect);

    g.setColour (selectedNow ? colours::highlight : colours::panelEdge);
    g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, selectedNow ? 2.0f : 1.0f);
    g.restoreState();
}

// The clip gain line's points, one per click: the point of the line under `p` (within a few pixels), or -1.
int ArrangeView::hitGainPoint (const ArrangeSnapshot& s, ClipRef ref, juce::Point<int> p, double pps) const
{
    const auto& c = s.tracks[(size_t) ref.track].clips[(size_t) ref.clip];
    const auto r = clipRect (s, ref.track, c.start, c.length, pps);
    for (size_t i = 0; i < c.gainEnv.size(); ++i)
    {
        const int x = sampleToX ((double) (c.start + (c.gainEnv[i].at - c.offset)), pps);
        const float y = gainYOf (c.gainEnv[i].db, r);
        if (std::abs (p.x - x) <= kGainGrab && std::abs ((float) p.y - y) <= (float) kGainGrab)
            return (int) i;
    }
    return -1;
}

// Whether `p` is on the gain line of its clip (inside the clip, within a few pixels of the line's height at that x).
bool ArrangeView::onGainLine (const ArrangeSnapshot& s, ClipRef ref, juce::Point<int> p, double pps) const
{
    const auto& c = s.tracks[(size_t) ref.track].clips[(size_t) ref.clip];
    const auto r = clipRect (s, ref.track, c.start, c.length, pps);
    if (! r.contains (p))
        return false;
    const float db = Session::gainLineDbAt (c.gainEnv, c.offset + (juce::int64) std::llround (xToSample ((double) p.x, pps) - (double) c.start));
    return std::abs ((float) p.y - gainYOf (db, r)) <= (float) kGainGrab;
}

// The source sample under x in a clip: the frame a gain point is kept at (the clip's offset, so a trim keeps it on the audio).
juce::int64 ArrangeView::sourceSampleAt (const Clip& c, int x, double pps) const
{
    const double timeline = xToSample ((double) x, pps);
    return juce::jmax ((juce::int64) 0, c.offset + (juce::int64) std::llround (timeline - (double) c.start));
}

// The clip gain line: flat at 0 dB with no points, else linear in dB between them and flat beyond the ends (Session::gainLineDbAt, the line
// the mix plays). Its points are drawn on it.
void ArrangeView::paintGainLine (juce::Graphics& g, double pps, const Clip& clip, juce::Rectangle<int> rect) const
{
    const auto r = rect.toFloat();
    juce::Path line;
    bool first = true;
    for (float x = r.getX(); x <= r.getRight() + 2.0f; x += 2.0f)
    {
        const float db = Session::gainLineDbAt (clip.gainEnv, clip.offset + (juce::int64) std::llround (xToSample ((double) x, pps) - (double) clip.start));
        const float y = gainYOf (db, rect);
        if (first)
            line.startNewSubPath (x, y);
        else
            line.lineTo (x, y);
        first = false;
    }
    g.setColour (colours::highlight.withAlpha (0.9f));
    g.strokePath (line, juce::PathStrokeType (1.2f));
    for (const auto& p : clip.gainEnv)
    {
        const float x = (float) sampleToX ((double) (clip.start + (p.at - clip.offset)), pps);
        if (x < r.getX() || x > r.getRight())
            continue;
        g.fillEllipse (x - 3.0f, gainYOf (p.db, rect) - 3.0f, 6.0f, 6.0f);
    }
}

// With layered clips, the crossfade regions of an upper clip where a lower clip sounds under its edge are drawn as an X: the start and the end
// region, each the longer of the crossfade and the clip's own fade (the same lengths Session::mixClipList crosses over).
void ArrangeView::paintCrossfades (juce::Graphics& g, const ArrangeSnapshot& s, double pps, int track, size_t clipIndex, juce::Rectangle<int> rect) const
{
    if (! s.layered)
        return;
    const auto& clips = s.tracks[(size_t) track].clips;
    const Clip& u = clips[clipIndex];
    if (! Session::clipPlays (u))
        return;
    const juce::int64 rIn = Session::edgeLength (u.fadeIn, s.crossfadeSamples, u.length);
    const juce::int64 rOut = Session::edgeLength (u.fadeOut, s.crossfadeSamples, u.length);
    const float top = (float) rect.getY(), bottom = (float) rect.getBottom();
    const auto xOf = [this, pps] (juce::int64 timeline) { return (float) sampleToX ((double) timeline, pps); };
    const auto cross = [&g, top, bottom] (float x0, float x1)
    {
        g.drawLine (x0, top, x1, bottom, 1.0f);
        g.drawLine (x0, bottom, x1, top, 1.0f);
    };
    g.setColour (colours::highlight.withAlpha (0.55f));
    for (size_t j = 0; j < clips.size(); ++j)
    {
        const Clip& l = clips[j];
        if (j == clipIndex || ! Session::clipPlays (l) || Session::isUpperOf (l, j, u, clipIndex))
            continue;
        if (rIn > 0 && l.start < u.start + rIn && l.end() > u.start)
        {
            const juce::int64 a = juce::jmax (u.start, l.start), b = juce::jmin (u.start + rIn, l.end());
            if (b > a) cross (xOf (a), xOf (b));
        }
        if (rOut > 0 && l.start < u.end() && l.end() > u.end() - rOut)
        {
            const juce::int64 a = juce::jmax (u.end() - rOut, l.start), b = juce::jmin (u.end(), l.end());
            if (b > a) cross (xOf (a), xOf (b));
        }
    }
}

// The crossfade length (ms) from a text prompt, as the New group prompt asks its name: refused with the reason when it is not a whole
// number from 0 to 2000.
void ArrangeView::promptCrossfade()
{
    juce::Component::SafePointer<ArrangeView> safe (this);
    askText ("Crossfade length", "Milliseconds, from 0 to 2000", juce::String (snapshot().crossfadeMs), [safe] (const juce::String& text)
    {
        if (safe == nullptr || safe->refusedByRender()) return;
        const auto t = text.trim();
        if (t.isEmpty() || ! t.containsOnly ("0123456789")) { safe->report ("Type a whole number of milliseconds, from 0 to 2000."); return; }
        juce::String error;
        if (! safe->editor.setCrossfadeMs (t.getIntValue(), error)) safe->report (error);
        safe->edited();
    });
}

void ArrangeView::paintMidiClip (juce::Graphics& g, const ArrangeSnapshot& s, double pps, int track, const MidiClip& clip, bool selectedNow)
{
    const auto rect = clipRect (s, track, clip.start, clip.length, pps);
    const auto r = rect.toFloat();
    const bool dimmed = clip.mute || s.tracks[(size_t) track].mute;

    g.saveState();
    g.reduceClipRegion (rect.getIntersection (getLocalBounds().withTrimmedLeft (kHeaderWidth)));
    g.setColour (colours::panel.brighter (0.08f).interpolatedWith (trackColour (s.tracks[(size_t) track].colour, track), 0.22f).withAlpha (0.94f));
    g.fillRoundedRectangle (r, 3.0f);

    // Header tag ("MIDI") + clip name
    const auto headerArea = r.reduced (4.0f, 2.0f).withHeight (13.0f);
    g.setFont (ui::labelFont (8.5f));
    g.setColour ((dimmed ? colours::dim : colours::accent).withAlpha (0.9f));
    g.drawText ("MIDI", headerArea.withWidth (28.0f), juce::Justification::centredLeft, false);
    g.setFont (ui::labelFont (9.5f));
    g.setColour (dimmed ? colours::dim : colours::text);
    g.drawText (clip.name + (clip.mute ? "  (muted)" : ""), headerArea.withTrimmedLeft (30.0f), juce::Justification::centredLeft, true);

    // Miniature piano-roll note preview
    const auto noteArea = r.reduced (3.0f, 3.0f).withTrimmedTop (14.0f);
    if (! clip.notes.empty() && noteArea.getWidth() >= 4.0f && noteArea.getHeight() >= 6.0f)
    {
        int minP = 127, maxP = 0;
        for (const auto& n : clip.notes)
        {
            minP = juce::jmin (minP, n.pitch);
            maxP = juce::jmax (maxP, n.pitch);
        }
        if (maxP - minP < 12)
        {
            const int mid = (minP + maxP) / 2;
            minP = juce::jmax (0, mid - 6);
            maxP = juce::jmin (127, minP + 12);
        }
        const int span = juce::jmax (1, maxP - minP + 1);
        const float noteH = juce::jlimit (2.0f, 6.0f, noteArea.getHeight() / (float) span);
        const double clipStartBeats = s.tempo.samplesToBeats ((double) clip.start);
        const auto barColour = (dimmed ? colours::dim : colours::accent).withAlpha (0.85f);
        g.setColour (barColour);
        for (const auto& n : clip.notes)
        {
            const float nx0 = (float) sampleToX (s.tempo.beatsToSamples (clipStartBeats + n.startBeat), pps);
            const float nx1 = (float) sampleToX (s.tempo.beatsToSamples (clipStartBeats + n.startBeat + n.durationBeats), pps);
            const float frac = (float) (n.pitch - minP) / (float) span;
            const float ny = noteArea.getBottom() - noteH - frac * juce::jmax (1.0f, noteArea.getHeight() - noteH);
            g.fillRoundedRectangle (nx0, ny, juce::jmax (2.0f, nx1 - nx0), noteH, 1.0f);
        }
    }

    if (clip.mute)
    {
        g.setColour (colours::panelEdge.withAlpha (0.45f));   // as a muted audio clip
        g.fillRoundedRectangle (r, 3.0f);
    }

    g.setColour (selectedNow ? colours::highlight : colours::accent.withAlpha (0.55f));
    g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, selectedNow ? 2.0f : 1.0f);
    g.restoreState();
}

void ArrangeView::paintAutomationLane (juce::Graphics& g, const ArrangeSnapshot& s, double pps, int track)
{
    const auto r = autoLaneRect (s, track);
    if (r.isEmpty())
        return;

    const auto& t = s.tracks[(size_t) track];
    const auto laneBounds = r.toFloat().reduced (2.0f, 1.0f);
    g.setColour (colours::glass.withAlpha (0.9f));
    g.fillRoundedRectangle (laneBounds, 3.0f);
    g.setColour (colours::panelEdge.withAlpha (0.8f));
    g.drawRoundedRectangle (laneBounds.reduced (0.5f), 3.0f, 1.0f);

    // Reference guide line (0 dB for volume, centre for pan/plugin)
    const float refVal = t.activeAutoTarget == "volume" ? dbToAutoNorm (0.0f) : 0.5f;
    const float refY = valueToAutoY (refVal, r);
    g.setColour (colours::dim.withAlpha (0.22f));
    g.drawHorizontalLine (juce::roundToInt (refY), laneBounds.getX() + 2.0f, laneBounds.getRight() - 2.0f);

    const AutomationLane* activeLane = nullptr;
    for (const auto& lane : t.automation)
    {
        if (lane.targetId == t.activeAutoTarget)
        {
            activeLane = &lane;
            break;
        }
    }

    juce::Colour curveColour = colours::highlight;
    if (t.activeAutoTarget == "pan")
        curveColour = colours::accent;
    else if (t.activeAutoTarget.startsWith ("plugin:"))
        curveColour = colours::good;
    if (activeLane != nullptr && ! activeLane->enabled)
        curveColour = curveColour.withAlpha (0.35f);

    if (activeLane == nullptr || activeLane->points.empty())
    {
        g.setFont (ui::labelFont (9.0f));
        g.setColour (colours::dim.withAlpha (0.55f));
        g.drawText ("Click to add automation point", r.reduced (8, 2), juce::Justification::centredLeft, false);
        return;
    }

    g.saveState();
    g.reduceClipRegion (r);

    const float xLeft = (float) r.getX();
    const float xRight = (float) r.getRight();
    const double leftSample = juce::jmax (0.0, xToSample (xLeft, pps));
    const auto& pts = activeLane->points;

    juce::Path path;
    const float startY = valueToAutoY (activeLane->evaluateAt ((juce::int64) std::llround (leftSample)), r);
    path.startNewSubPath (xLeft, startY);

    const float firstX = (float) sampleToX ((double) pts.front().sample, pps);
    const float firstY = valueToAutoY (pts.front().value, r);
    if (firstX > xLeft)
        path.lineTo (firstX, firstY);
    else
        path.startNewSubPath (firstX, firstY);

    for (size_t i = 0; i + 1 < pts.size(); ++i)
    {
        const auto& p0 = pts[i];
        const auto& p1 = pts[i + 1];
        const float x0 = (float) sampleToX ((double) p0.sample, pps);
        const float y0 = valueToAutoY (p0.value, r);
        const float x1 = (float) sampleToX ((double) p1.sample, pps);
        const float y1 = valueToAutoY (p1.value, r);

        if (p0.curve == AutoCurveType::Step)
        {
            path.lineTo (x1, y0);
            path.lineTo (x1, y1);
        }
        else if (p0.curve == AutoCurveType::Smooth && x1 > x0 + 2.0f)
        {
            const int steps = juce::jlimit (4, 32, (int) ((x1 - x0) / 4.0f));
            for (int k = 1; k <= steps; ++k)
            {
                const float frac = (float) k / (float) steps;
                const float mu = frac * frac * (3.0f - 2.0f * frac);
                const float xx = x0 + (x1 - x0) * frac;
                const float yy = y0 + (y1 - y0) * mu;
                path.lineTo (xx, yy);
            }
        }
        else
        {
            path.lineTo (x1, y1);
        }
    }

    const float lastX = (float) sampleToX ((double) pts.back().sample, pps);
    const float lastY = valueToAutoY (pts.back().value, r);
    if (xRight > lastX)
        path.lineTo (xRight, lastY);

    juce::Path fillPath (path);
    fillPath.lineTo (xRight, (float) r.getBottom() - 2.0f);
    fillPath.lineTo (xLeft, (float) r.getBottom() - 2.0f);
    fillPath.closeSubPath();
    g.setColour (curveColour.withAlpha (0.12f));
    g.fillPath (fillPath);

    g.setColour (curveColour);
    g.strokePath (path, juce::PathStrokeType (1.75f));

    for (int i = 0; i < (int) pts.size(); ++i)
    {
        const float px = (float) sampleToX ((double) pts[(size_t) i].sample, pps);
        if (px < xLeft - 8.0f || px > xRight + 8.0f) continue;
        const float py = valueToAutoY (pts[(size_t) i].value, r);
        const bool isDragged = (mode == Mode::autoPoint && dragAutoTrack == track && dragAutoPoint == i);
        const float rad = isDragged ? 5.0f : 3.75f;
        g.setColour (colours::glass);
        g.fillEllipse (px - rad - 1.0f, py - rad - 1.0f, (rad + 1.0f) * 2.0f, (rad + 1.0f) * 2.0f);
        g.setColour (isDragged ? colours::text : curveColour);
        g.fillEllipse (px - rad, py - rad, rad * 2.0f, rad * 2.0f);
    }

    g.restoreState();
}

void ArrangeView::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    const auto sp = snapshotPtr();
    const auto& s = *sp;
    const double pps = pxPerSample (s.rate);
    const int width = getWidth(), height = getHeight(), top = laneTop();
    const auto timeline = juce::Rectangle<int> (kHeaderWidth, 0, juce::jmax (0, width - kHeaderWidth), height);
    const int count = (int) s.tracks.size();
    const double leftSample = scrollSamples, rightSample = xToSample (width, pps);

    // the column on the left, above the lanes
    ui::hw::fillMetal (g, juce::Rectangle<float> (0.0f, 0.0f, (float) kHeaderWidth, (float) top), colours::background);
    ui::hw::drawLabel (g, "Tracks  " + juce::String (count), { 10, 0, kHeaderWidth - 20, kRulerHeight }, juce::Justification::centredLeft, colours::dim, 10.0f);
    ui::hw::drawLabel (g, s.loopOn ? "Loop on" : "Loop off  (click)", { 10, kRulerHeight, kHeaderWidth - 20, kLoopHeight },
                       juce::Justification::centredLeft, s.loopOn ? colours::highlight : colours::dim, 10.0f);
    ui::hw::drawLabel (g, "Markers  " + juce::String ((int) s.markers.size()), { 10, kRulerHeight + kLoopHeight + kPunchHeight, kHeaderWidth - 20, kMarkerHeight },
                       juce::Justification::centredLeft, colours::dim, 10.0f);
    g.setColour (colours::brown.withAlpha (0.6f));
    g.fillRect (kHeaderWidth - 1, 0, 1, top);

    g.setColour (colours::glass);
    g.fillRect (timeline);

    g.saveState();
    g.reduceClipRegion (timeline);

    // lanes
    for (int i = 0; i < count; ++i)
    {
        const int y = trackTop (s, i);
        const int h = trackHeight (s, i);
        if (y + h < top || y > height) continue;
        const auto& tr = s.tracks[(size_t) i];
        const auto lane = juce::Rectangle<float> ((float) kHeaderWidth, (float) (y + 1), (float) (width - kHeaderWidth), (float) (kLaneHeight - 2)).reduced (2.0f, 0.0f);
        if (tr.kind == TrackKind::Bus)
        {
            ui::hw::drawGlass (g, lane, 3.0f, colours::highlight);
            g.setColour (colours::accent.withAlpha (0.04f));
            g.fillRoundedRectangle (lane, 3.0f);

            juce::StringArray sources;
            for (int j = 0; j < count; ++j)
            {
                if (j == i) continue;
                const auto& src = s.tracks[(size_t) j];
                bool feeds = (src.outputTrack == i);
                if (! feeds)
                {
                    for (const auto& snd : src.sends)
                        if (snd.targetTrack == i) { feeds = true; break; }
                }
                if (feeds)
                    sources.add (src.name);
            }
            juce::String label = sources.isEmpty() ? juce::String ("Bus (route tracks or sends here)")
                                                   : ("Bus <- " + sources.joinIntoString (", "));
            if (juce::isPositiveAndBelow (tr.outputTrack, count))
                label += "  -> " + s.tracks[(size_t) tr.outputTrack].name;
            g.setFont (ui::labelFont (10.0f));
            g.setColour (colours::dim.withAlpha (0.75f));
            g.drawText (label, lane.reduced (10.0f, 4.0f), juce::Justification::centredLeft, true);
        }
        else
        {
            ui::hw::drawGlass (g, lane, 3.0f, colours::accent);
            juce::StringArray parts;
            if (juce::isPositiveAndBelow (tr.outputTrack, count))
                parts.add ("-> " + s.tracks[(size_t) tr.outputTrack].name);
            if (! tr.sends.empty())
            {
                juce::StringArray sendNames;
                for (const auto& snd : tr.sends)
                    if (juce::isPositiveAndBelow (snd.targetTrack, count))
                        sendNames.add (s.tracks[(size_t) snd.targetTrack].name);
                if (! sendNames.isEmpty())
                    parts.add ("Send: " + sendNames.joinIntoString (", "));
            }
            if (! parts.isEmpty())
            {
                g.setFont (ui::labelFont (9.5f));
                g.setColour (colours::dim.withAlpha (0.7f));
                g.drawText (parts.joinIntoString ("  |  "), lane.reduced (8.0f, 3.0f), juce::Justification::topRight, true);
            }
        }
    }

    // empty state prompt when there are no tracks
    if (count == 0)
    {
        const auto body = juce::Rectangle<int> (kHeaderWidth, top, juce::jmax (0, width - kHeaderWidth), juce::jmax (0, height - top - kScrollStripHeight)).reduced (24, 12);
        g.setFont (ui::font (13.0f));
        g.setColour (colours::dim);
        g.drawFittedText (juce::String::fromUTF8 ("Drop audio files or a .olympus project here \xe2\x80\x94 or click + Track / Import Audio"),
                          body, juce::Justification::centred, 2);
    }

    // file-drag drop highlight
    if (draggingFiles)
    {
        if (dragHoverTrack >= 0 && dragHoverTrack < count)
        {
            const int y = trackTop (s, dragHoverTrack);
            const auto lane = juce::Rectangle<float> ((float) kHeaderWidth, (float) (y + 1), (float) (width - kHeaderWidth), (float) (kLaneHeight - 2)).reduced (2.0f, 0.0f);
            g.setColour (colours::highlight.withAlpha (0.12f));
            g.fillRoundedRectangle (lane, 3.0f);
            g.setColour (colours::highlight.withAlpha (0.8f));
            g.drawRoundedRectangle (lane.reduced (0.5f), 3.0f, 1.5f);
        }
        else
        {
            const auto dropArea = juce::Rectangle<float> ((float) kHeaderWidth, (float) top, (float) juce::jmax (0, width - kHeaderWidth),
                                                          (float) juce::jmax (0, height - top - kScrollStripHeight)).reduced (4.0f);
            g.setColour (colours::highlight.withAlpha (0.08f));
            g.fillRoundedRectangle (dropArea, 4.0f);
            g.setColour (colours::highlight.withAlpha (0.7f));
            g.drawRoundedRectangle (dropArea.reduced (0.5f), 4.0f, 1.5f);
        }
    }

    // the loop, shaded across the lanes
    if (s.loopEnd > s.loopStart)
    {
        const int x0 = sampleToX ((double) s.loopStart, pps), x1 = sampleToX ((double) s.loopEnd, pps);
        g.setColour (colours::highlight.withAlpha (s.loopOn ? 0.10f : 0.04f));
        g.fillRect (x0, top, x1 - x0, height - top);
    }

    // grid lines from the tempo map
    {
        const double bpm = s.tempo.bpmAtSample (leftSample);
        const double step = chooseStepBeats (s.tempo, pps * s.rate * 60.0 / bpm);
        const double startBeat = s.tempo.samplesToBeats (leftSample), endBeat = s.tempo.samplesToBeats (rightSample);
        for (const auto& line : s.tempo.gridLines (startBeat, endBeat, step))
        {
            const int x = sampleToX (s.tempo.beatsToSamples (line.beat), pps);
            g.setColour (colours::dim.withAlpha (line.isBar ? 0.35f : 0.14f));
            g.drawVerticalLine (x, (float) top, (float) height);
        }
    }

    // clips and automation lanes
    for (int i = 0; i < count; ++i)
    {
        const int y = trackTop (s, i);
        const int h = trackHeight (s, i);
        if (y + h < top || y > height) continue;
        const auto& clips = s.tracks[(size_t) i].clips;
        for (int c = 0; c < (int) clips.size(); ++c)
        {
            const auto rect = clipRect (s, i, clips[(size_t) c].start, clips[(size_t) c].length, pps);
            if (rect.getRight() < kHeaderWidth || rect.getX() > width) continue;
            paintClip (g, s, pps, i, (size_t) c, isSelected (i, c, false));
        }
        const auto& midiClips = s.tracks[(size_t) i].midiClips;
        for (int mc = 0; mc < (int) midiClips.size(); ++mc)
        {
            const auto rect = clipRect (s, i, midiClips[(size_t) mc].start, midiClips[(size_t) mc].length, pps);
            if (rect.getRight() < kHeaderWidth || rect.getX() > width) continue;
            paintMidiClip (g, s, pps, i, midiClips[(size_t) mc], isSelected (i, mc, true));
        }
        paintTakeLanes (g, s, pps, i);
        if (s.tracks[(size_t) i].showAutomation)
            paintAutomationLane (g, s, pps, i);
    }

    // a take in progress: a red strip across each armed lane, from where the recording began to the playhead
    if (recordingFrom >= 0.0)
    {
        const int x0 = sampleToX (recordingFrom, pps), x1 = sampleToX (juce::jmax (recordingFrom, recordingTo), pps);
        for (int track : recordingTracks)
        {
            if (track < 0 || track >= count) continue;
            const int y = trackTop (s, track);
            g.setColour (colours::bad.withAlpha (0.22f));
            g.fillRect (x0, y + 1, juce::jmax (0, x1 - x0), kLaneHeight - 2);
            g.setColour (colours::bad);
            g.fillRect (x0, y + 1, 2, kLaneHeight - 2);
        }
    }

    // markers run down the lanes
    for (const auto& m : s.markers)
    {
        const int x = sampleToX ((double) m.start, pps);
        g.setColour (colours::highlight.withAlpha (0.45f));
        g.drawVerticalLine (x, (float) kRulerHeight + kLoopHeight, (float) height);
    }

    // playhead
    const int px = sampleToX (playhead, pps);
    g.setColour (colours::highlight);
    g.fillRect (px - 1, kRulerHeight, 2, height - kRulerHeight);

    // marquee selection rectangle
    if (mode == Mode::marquee && ! marqueeRect.isEmpty())
    {
        const auto mr = marqueeRect.toFloat();
        g.setColour (colours::highlight.withAlpha (0.14f));
        g.fillRect (mr);
        g.setColour (colours::highlight.withAlpha (0.75f));
        g.drawRect (mr, 1.0f);
    }
    g.restoreState();

    // the ruler
    g.setColour (colours::background);
    g.fillRect (kHeaderWidth, 0, juce::jmax (0, width - kHeaderWidth), kRulerHeight);
    {
        const double bpm = s.tempo.bpmAtSample (leftSample);
        const double step = chooseStepBeats (s.tempo, pps * s.rate * 60.0 / bpm);
        const double startBeat = s.tempo.samplesToBeats (leftSample), endBeat = s.tempo.samplesToBeats (rightSample);
        g.setFont (ui::labelFont (10.0f));
        for (const auto& line : s.tempo.gridLines (startBeat, endBeat, step))
        {
            const double b = line.beat;
            const int x = sampleToX (s.tempo.beatsToSamples (b), pps);
            const bool bar = line.isBar;
            const bool wholeBeat = std::abs (b - std::round (b)) < 1.0e-6;
            g.setColour (colours::dim.withAlpha (bar ? 0.9f : 0.5f));
            g.drawVerticalLine (x, (float) (kRulerHeight - (bar ? 14 : 7)), (float) kRulerHeight);
            if (bar)
            {
                // under the tempo flag's number when there is one on this bar line
                bool flagged = false;
                for (size_t i = s.tempo.rampsFrom (0) ? 0 : 1; i < s.tempo.points.size(); ++i)
                    flagged = flagged || std::abs (s.tempo.points[i].beat - b) < 1.0e-6;
                g.drawText (juce::String (line.bar), x + 3, flagged ? 11 : 4, 60, flagged ? 13 : 16, juce::Justification::centredLeft);
            }
            else if (wholeBeat && step < s.tempo.beatsPerBarAt (b))
                g.drawText (juce::String (line.beatInBar), x + 3, 20, 40, 14, juce::Justification::centredLeft);
        }
    }
    // tempo flags: each change of tempo after the start, and the start when it glides
    for (size_t i = s.tempo.rampsFrom (0) ? 0 : 1; i < s.tempo.points.size(); ++i)
    {
        const int x = sampleToX (s.tempo.beatsToSamples (s.tempo.points[i].beat), pps);
        if (x < kHeaderWidth || x > width) continue;
        g.setColour (colours::highlight);
        g.fillRect (x, 0, 2, kRulerHeight);
        g.setFont (ui::lcdFont (10.0f));
        g.drawText (juce::String (s.tempo.points[i].bpm, 1) + (s.tempo.rampsFrom (i) ? " >" : ""), x + 4, 0, 60, 12, juce::Justification::centredLeft); // ">": it glides to the next
    }
    // time signature flags, under the bar's number: each change after the start
    for (size_t i = 1; i < s.tempo.meters.size(); ++i)
    {
        const int x = sampleToX (s.tempo.beatsToSamples (s.tempo.meterStartBeat (i)), pps);
        if (x < kHeaderWidth || x > width) continue;
        g.setColour (colours::accent);
        g.fillRect (x, kMeterFlagTop, 2, kRulerHeight - kMeterFlagTop);
        g.setFont (ui::lcdFont (10.0f));
        g.drawText (meterText (s.tempo.meters[i]), x + 4, kMeterFlagTop, 40, 14, juce::Justification::centredLeft);
    }

    // the loop strip
    g.setColour (colours::glass);
    g.fillRect (kHeaderWidth, kRulerHeight, juce::jmax (0, width - kHeaderWidth), kLoopHeight);
    if (s.loopEnd > s.loopStart)
    {
        const int x0 = sampleToX ((double) s.loopStart, pps), x1 = sampleToX ((double) s.loopEnd, pps);
        g.setColour (colours::highlight.withAlpha (s.loopOn ? 0.75f : 0.25f));
        g.fillRect (x0, kRulerHeight + 4, juce::jmax (2, x1 - x0), kLoopHeight - 8);
    }

    // the punch lane (F5): a red bar from the punch-in to the punch-out, dim while the punch is off
    g.setColour (colours::glass);
    g.fillRect (kHeaderWidth, kRulerHeight + kLoopHeight, juce::jmax (0, width - kHeaderWidth), kPunchHeight);
    if (s.punchEnd > s.punchStart)
    {
        const int x0 = sampleToX ((double) s.punchStart, pps), x1 = sampleToX ((double) s.punchEnd, pps);
        g.setColour (colours::bad.withAlpha (s.punchOn ? 0.85f : 0.25f));
        g.fillRect (x0, kRulerHeight + kLoopHeight + 1, juce::jmax (2, x1 - x0), kPunchHeight - 2);
    }

    // the marker lane
    const int markerTop = kRulerHeight + kLoopHeight + kPunchHeight;
    g.setColour (colours::glass);
    g.fillRect (kHeaderWidth, markerTop, juce::jmax (0, width - kHeaderWidth), kMarkerHeight);
    for (const auto& m : s.markers)
    {
        const int x = sampleToX ((double) m.start, pps);
        if (x < kHeaderWidth - 60 || x > width) continue;
        g.setColour (colours::highlight);
        g.fillRect (x, markerTop + 2, 2, kMarkerHeight - 4);
        g.setFont (ui::labelFont (9.5f));
        g.drawText (m.name, x + 5, markerTop + 4, 160, kMarkerHeight - 6, juce::Justification::centredLeft);
    }

    // the playhead's head, in the ruler
    g.setColour (colours::highlight);
    if (px >= kHeaderWidth - 1 && px <= width)
        g.fillRect (px - 4, 0, 9, 6);

    // slim horizontal overview/scrollbar strip at the bottom of the lane area
    const auto strip = scrollStripBounds();
    if (! strip.isEmpty())
    {
        float thumbX = 0.0f, thumbW = 0.0f;
        double totalSamples = 1.0;
        scrollThumbMetrics (s, pps, thumbX, thumbW, totalSamples);
        g.setColour (colours::background);
        g.fillRect (strip);
        g.setColour (colours::brown.withAlpha (0.5f));
        g.fillRect (strip.getX(), strip.getY(), strip.getWidth(), 1);
        g.setColour (colours::highlight.withAlpha (mode == Mode::scrollX ? 0.75f : 0.45f));
        g.fillRoundedRectangle (thumbX, (float) strip.getY() + 1.5f, thumbW, (float) strip.getHeight() - 3.0f, 2.5f);
    }
}
} // namespace olympus::gui
