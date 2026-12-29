// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// ArrangeView: its making, its model and what the window asks of it.

#include "ArrangeShared.h"

namespace olympus::gui
{
// ---- ArrangeView ---------------------------------------------------------------------------------------------------------------
ArrangeView::ArrangeView (Session& s, Editor& e) : session (s), editor (e), waves (std::make_unique<ArrangeWaves>())
{
    setOpaque (true);
    setWantsKeyboardFocus (true);
    addAndMakeVisible (headerPort);
    setSize (kDesignWidth, kDesignHeight);
    syncHeaders (false);
}

ArrangeView::~ArrangeView()
{
    pendingDialogEnd = nullptr;
    if (activeDialog != nullptr)
    {
        activeDialog->exitModalState (0);
        delete activeDialog.getComponent();
    }
    dialogFlag() = false;
    gesture.reset();
    headers.clear();
}

juce::String ArrangeView::inputText (int left, int right)
{
    if (right < 0) return "IN " + juce::String (left + 1);
    return "IN " + juce::String (left + 1) + "+" + juce::String (right + 1);
}

juce::Button* ArrangeView::armButton (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? &headers[(size_t) track]->armButton : nullptr;
}

juce::Button* ArrangeView::soloButton (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? &headers[(size_t) track]->solo() : nullptr;
}

juce::Button* ArrangeView::inputButton (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? &headers[(size_t) track]->inputButton : nullptr;
}

juce::Button* ArrangeView::monitorButton (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? &headers[(size_t) track]->monitorButton : nullptr;
}

juce::Button* ArrangeView::instrumentButton (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? &headers[(size_t) track]->instButton : nullptr;
}

juce::Button* ArrangeView::automationButton (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? &headers[(size_t) track]->autoButton : nullptr;
}

juce::Button* ArrangeView::autoTargetButton (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? &headers[(size_t) track]->autoTargetButton : nullptr;
}

juce::Button* ArrangeView::takesButton (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? &headers[(size_t) track]->takesButton : nullptr;
}

juce::Button* ArrangeView::autoModeButton (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? &headers[(size_t) track]->autoModeButton : nullptr;
}

juce::Slider* ArrangeView::faderSlider (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? &headers[(size_t) track]->fader() : nullptr;
}

juce::Rectangle<int> ArrangeView::autoLaneBounds (int track) const
{
    return autoLaneRect (snapshot(), track);
}

bool ArrangeView::isInteracting() const
{
    if (mode != Mode::none || gesture != nullptr || hasOpenDialog() || headerDropGap >= 0)
        return true;
    for (const auto& h : headers)
        if (h->isInteracting())
            return true;
    return false;
}

std::vector<ClipRef> ArrangeView::effectiveSelection() const
{
    if (selectedClips.size() > 1)
        return selectedClips;
    if (selectedClips.size() == 1)
    {
        const auto& c = selectedClips[0];
        const bool matches = c.isMidi ? (! selected.valid() && selectedMidi.track == c.track && selectedMidi.clip == c.clip)
                                      : (! selectedMidi.valid() && selected == c);
        if (matches)
            return selectedClips;
    }
    std::vector<ClipRef> out;
    if (selected.valid())
        out.push_back ({ selected.track, selected.clip, false });
    if (selectedMidi.valid())
        out.push_back ({ selectedMidi.track, selectedMidi.clip, true });
    return out;
}

bool ArrangeView::isSelected (int track, int index, bool isMidi) const
{
    for (const auto& r : effectiveSelection())
        if (r.track == track && r.clip == index && r.isMidi == isMidi)
            return true;
    return false;
}

int ArrangeView::selectedCount() const
{
    return (int) effectiveSelection().size();
}

void ArrangeView::syncPrimaryFromSelection()
{
    selected = {};
    selectedMidi = {};
    for (const auto& r : selectedClips)
    {
        if (! r.valid()) continue;
        if (! r.isMidi && ! selected.valid())
            selected = r;
        else if (r.isMidi && ! selectedMidi.valid())
            selectedMidi = { r.track, r.clip };
    }
}

void ArrangeView::clearSelection()
{
    selectedClips.clear();
    selected = {};
    selectedMidi = {};
    marqueeRect = {};
    marqueeBaseSelection.clear();
    headerDragTrack = headerDropGap = -1;   // a track is held by its number too: an undo during the drag may give it to another
    repaint();
}

void ArrangeView::trackMoved (int from, int to)
{
    for (auto& r : selectedClips)
        r.track = Session::movedIndex (r.track, from, to);
    selected.track = Session::movedIndex (selected.track, from, to);
    selectedMidi.track = Session::movedIndex (selectedMidi.track, from, to);
    repaint();
}

// ---- a drag of a track's header -------------------------------------------------------------------------------------------------
void ArrangeView::headerPressed (int track, juce::Point<int> p)
{
    headerDragTrack = track;
    headerDragPressY = p.y;
    headerDropGap = -1;
}

void ArrangeView::headerDragged (juce::Point<int> p)
{
    if (headerDragTrack < 0 || (headerDropGap < 0 && std::abs (p.y - headerDragPressY) < kHeaderDragStart))
        return;
    const auto sp = snapshotPtr();
    const auto& s = *sp;
    const int bottom = getHeight() - kScrollStripHeight;
    if (p.y < laneTop() || p.y >= bottom)
    {
        scrollY += p.y < laneTop() ? -16 : 16;
        layoutHeaders (s);   // limits scrollY
        repaint();
    }
    int gap = 0;
    while (gap < (int) s.tracks.size() && p.y >= trackTop (s, gap) + trackHeight (s, gap) / 2)
        ++gap;
    if (gap != headerDropGap)
    {
        headerDropGap = gap;
        repaint();
    }
}

int ArrangeView::headerDropTarget() const
{
    if (headerDragTrack < 0 || headerDropGap < 0) return -1;
    const int to = headerDropGap > headerDragTrack ? headerDropGap - 1 : headerDropGap;   // the track itself leaves the list first
    return to != headerDragTrack ? to : -1;
}

void ArrangeView::headerReleased()
{
    const int from = headerDragTrack, to = headerDropTarget();
    const bool dragged = headerDropGap >= 0;
    headerDragTrack = headerDropGap = -1;
    if (dragged) repaint();
    if (to >= 0 && onMoveTrack) onMoveTrack (from, to);
}

int ArrangeView::headerDropLineY (const ArrangeSnapshot& s) const
{
    if (headerDropTarget() < 0) return -1;
    return juce::jlimit (laneTop() + 1, juce::jmax (laneTop() + 1, getHeight() - kScrollStripHeight - 2), trackTop (s, headerDropGap));
}

void ArrangeView::paintOverChildren (juce::Graphics& g)
{
    if (headerDropTarget() < 0) return;
    g.setColour (colours::highlight);
    g.fillRect (0, headerDropLineY (*snapshotPtr()) - 1, getWidth(), 3);
}

juce::Component* ArrangeView::trackHeaderForTest (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? headers[(size_t) track].get() : nullptr;
}

juce::Component* ArrangeView::trackNameForTest (int track)
{
    return juce::isPositiveAndBelow (track, (int) headers.size()) ? &headers[(size_t) track]->nameComponent() : nullptr;
}

int ArrangeView::headerDropLineForTest() const { return headerDropLineY (*snapshotPtr()); }

void ArrangeView::selectSingleClip (ClipRef ref)
{
    if (ref.valid())
        selectedClips = { ref };
    else
        selectedClips.clear();
    syncPrimaryFromSelection();
}

void ArrangeView::toggleClipSelection (ClipRef ref)
{
    if (! ref.valid()) return;
    if (selectedClips.empty() && (selected.valid() || selectedMidi.valid()))
        selectedClips = effectiveSelection();
    auto it = std::find (selectedClips.begin(), selectedClips.end(), ref);
    if (it != selectedClips.end())
        selectedClips.erase (it);
    else
        selectedClips.push_back (ref);
    syncPrimaryFromSelection();
}

void ArrangeView::selectAll()
{
    const auto s = snapshot();
    selectedClips.clear();
    for (int t = 0; t < (int) s.tracks.size(); ++t)
    {
        for (int c = 0; c < (int) s.tracks[(size_t) t].clips.size(); ++c)
            selectedClips.push_back ({ t, c, false });
        for (int mc = 0; mc < (int) s.tracks[(size_t) t].midiClips.size(); ++mc)
            selectedClips.push_back ({ t, mc, true });
    }
    syncPrimaryFromSelection();
    repaint();
}

std::shared_ptr<const ArrangeSnapshot> ArrangeView::snapshotPtr (bool takePeaks) const
{
    // Fast path when the session's revision has not changed since lastSnapshot was built:
    // - without peaks (paint, hit testing), return lastSnapshot immediately without acquiring session.lock;
    // - with peaks (30 Hz refresh), exchange the track peaks into livePeaks and return lastSnapshot, without the lock too: the peaks are
    //   atomics and only this thread adds or removes a track. A lock taken on every tick makes the audio callback miss a block now and then.
    if (lastSnapshot != nullptr && session.revision.load (std::memory_order_acquire) == lastSnapshotRevision)
    {
        if (takePeaks)
        {
            if (! session.renderRunning() && session.tracks.size() == lastSnapshot->tracks.size())
            {
                const size_t n = session.tracks.size();
                livePeaks.resize (n);
                for (size_t i = 0; i < n; ++i)
                    livePeaks[i] = { session.tracks[i]->peakL.exchange (0.0f), session.tracks[i]->peakR.exchange (0.0f) };
            }
            else
            {
                livePeaks.assign (lastSnapshot->tracks.size(), { 0.0f, 0.0f });
            }
        }
        return lastSnapshot;
    }

    // Rebuild path (first snapshot or revision changed). Try-lock first; never sleep/spin if another thread holds the lock when a
    // cached snapshot exists or a render is running. Only wait once if lastSnapshot is null and no render is running.
    auto buildSnapshot = [this, takePeaks]() -> std::shared_ptr<const ArrangeSnapshot>
    {
        const auto rev = session.revision.load (std::memory_order_acquire);
        auto s = std::make_shared<ArrangeSnapshot>();
        s->rate = session.sampleRate > 0.0 ? session.sampleRate : kFallbackRate;
        s->tempo = session.tempo;
        s->grid = session.grid;
        s->snapOn = session.snapOn;
        s->markers = session.markers;
        s->loopOn = session.loopOn;
        s->loopStart = session.loopStart;
        s->loopEnd = session.loopEnd;
        s->punchOn = session.punchOn;
        s->punchStart = session.punchStart;
        s->punchEnd = session.punchEnd;
        s->groups = session.groups;
        s->layered = session.layered;
        s->crossfadeMs = session.crossfadeMs;
        s->crossfadeSamples = session.crossfadeSamples;
        const size_t n = session.tracks.size();
        if (takePeaks)
            livePeaks.resize (n);
        auto isMidiCcPassthrough = [] (const juce::String& name)
        {
            return name.startsWithIgnoreCase ("MIDI CC ") || name.startsWithIgnoreCase ("MIDI CC#");
        };
        for (size_t i = 0; i < n; ++i)
        {
            const auto& t = session.tracks[i];
            ArrangeSnapshot::TrackView v;
            v.name = t->name;
            v.colour = t->colour;
            v.group = t->group;
            v.polarity = t->polarity;
            v.soloIsolate = t->soloIsolate;
            v.soloSafe = t->soloSafe;
            v.mutePreSends = t->mutePreSends;
            v.frozen = t->frozen;
            v.width = t->width;
            v.playlists = t->playlistNames();
            v.activePlaylist = t->playingPlaylist();
            for (const auto& slot : t->chain) v.chain.add (slot->plugin);
            v.gainDb = t->gainDb;
            v.pan = t->pan;
            v.mute = t->mute;
            v.solo = t->solo;
            v.armed = t->armed;
            v.monitor = t->monitor;
            v.inputLeft = t->inputLeft;
            v.inputRight = t->inputRight;
            v.isMidi = t->isMidi;
            v.hasInstrument = (t->instrument != nullptr);
            v.instrumentBypassed = (t->instrument != nullptr && t->instrument->bypass);
            v.instrumentName = (t->instrument != nullptr ? t->instrument->plugin : juce::String());
            v.kind = t->kind;
            v.outputTrack = t->outputTrack;
            v.sends = t->sends;
            v.clips = t->clips;
            v.midiClips = t->midiClips;
            v.showAutomation = t->showAutomation;
            v.showTakes = t->showTakes;
            v.activeAutoTarget = t->activeAutoTarget;
            v.automation = t->automation;
            // the names were read when each slot was made (Slot::paramNames): this runs under the session's lock, which the audio
            // callback needs every block, so it must not ask the plugins anything
            if (t->instrument != nullptr && t->instrument->instance != nullptr)
            {
                for (const auto& pn : t->instrument->paramNames)
                {
                    if (isMidiCcPassthrough (pn.name)) continue;
                    v.pluginParams.push_back ({ -1, pn.index, "INST:" + pn.name });
                }
            }
            for (int si = 0; si < (int) t->chain.size(); ++si)
            {
                if (t->chain[(size_t) si]->instance == nullptr) continue;
                for (const auto& pn : t->chain[(size_t) si]->paramNames)
                {
                    if (isMidiCcPassthrough (pn.name)) continue;
                    v.pluginParams.push_back ({ si, pn.index, "FX" + juce::String (si + 1) + ":" + pn.name.substring (0, 24) });
                }
            }
            if (takePeaks)
                livePeaks[i] = { t->peakL.exchange (0.0f), t->peakR.exchange (0.0f) };
            s->length = juce::jmax (s->length, t->length());
            s->tracks.push_back (std::move (v));
        }
        lastSnapshot = s;
        lastSnapshotRevision = rev;
        return s;
    };

    {
        const juce::ScopedTryLock sl (session.lock);
        if (sl.isLocked())
            return buildSnapshot();
    }
    if (lastSnapshot != nullptr || session.renderRunning())
        return lastSnapshot != nullptr ? lastSnapshot : std::make_shared<const ArrangeSnapshot>();

    const juce::ScopedLock waitSl (session.lock);
    return buildSnapshot();
}

const ArrangeSnapshot* ArrangeView::snapshotPtrForTest (bool takePeaks) const
{
    return snapshotPtr (takePeaks).get();
}

ArrangeSnapshot ArrangeView::snapshot (bool takePeaks) const
{
    return *snapshotPtr (takePeaks);
}

juce::Rectangle<int> ArrangeView::takeLaneBoundsForTest (int track, int lane) const
{
    return takeLaneRect (*snapshotPtr(), track, lane);
}

int ArrangeView::trackRowHeightForTest (int track) const
{
    return trackHeight (*snapshotPtr(), track);
}

int ArrangeView::sampleXForTest (juce::int64 sample) const
{
    return sampleToX ((double) sample, pxPerSample (snapshotPtr()->rate));
}

double ArrangeView::pxPerSample (double rate) const
{
    return juce::jlimit (kMinZoom, kMaxZoom, zoom) / rate;
}

int ArrangeView::sampleToX (double sample, double pps) const
{
    return kHeaderWidth + juce::roundToInt ((sample - scrollSamples) * pps);
}

double ArrangeView::xToSample (double x, double pps) const
{
    return scrollSamples + (x - kHeaderWidth) / pps;
}

int ArrangeView::laneTop() const
{
    return kRulerHeight + kLoopHeight + kPunchHeight + kMarkerHeight;
}

int ArrangeView::trackHeight (const ArrangeSnapshot& s, int index) const
{
    if (! juce::isPositiveAndBelow (index, (int) s.tracks.size()))
        return kLaneHeight;
    return kLaneHeight + takeLanesHeight (s, index) + (s.tracks[(size_t) index].showAutomation ? kAutoLaneHeight : 0);
}

// Take lanes (F8). A take is a clip of a take group that is not a comp; the sub-lanes list them in take order (takeGroup, then takeIndex).
std::vector<int> ArrangeView::takeClipsOf (const ArrangeSnapshot& s, int track) const
{
    std::vector<int> out;
    if (! juce::isPositiveAndBelow (track, (int) s.tracks.size()) || ! s.tracks[(size_t) track].showTakes)
        return out;
    const auto& clips = s.tracks[(size_t) track].clips;
    for (int c = 0; c < (int) clips.size(); ++c)
        if (clips[(size_t) c].takeGroup >= 0 && ! clips[(size_t) c].comp)
            out.push_back (c);
    std::stable_sort (out.begin(), out.end(), [&clips] (int a, int b)
    {
        const auto& ca = clips[(size_t) a];
        const auto& cb = clips[(size_t) b];
        return ca.takeGroup != cb.takeGroup ? ca.takeGroup < cb.takeGroup : ca.takeIndex < cb.takeIndex;
    });
    return out;
}

int ArrangeView::takeLanesHeight (const ArrangeSnapshot& s, int track) const
{
    return (int) takeClipsOf (s, track).size() * kTakeLaneHeight;
}

juce::Rectangle<int> ArrangeView::takeLaneRect (const ArrangeSnapshot& s, int track, int lane) const
{
    const int y = trackTop (s, track) + kLaneHeight + lane * kTakeLaneHeight;
    return { kHeaderWidth, y, juce::jmax (0, getWidth() - kHeaderWidth), kTakeLaneHeight };
}

int ArrangeView::takeLaneAt (const ArrangeSnapshot& s, juce::Point<int> p, int& track) const
{
    track = -1;
    if (p.x < kHeaderWidth)
        return -1;
    track = trackAt (s, p.y);
    if (track < 0)
        return -1;
    const int top = trackTop (s, track) + kLaneHeight;
    if (p.y < top)
        return -1;
    const int lane = (p.y - top) / kTakeLaneHeight;
    return lane < (int) takeClipsOf (s, track).size() ? lane : -1;
}

// The parts of a take that play: its own range less every clip above it on the track that is not muted (the same order as Session's layers:
// a higher layer, or the same layer and a later index). Message thread; a track has few clips, so the lists stay small.
std::vector<std::pair<juce::int64, juce::int64>> ArrangeView::audibleSegments (const ArrangeSnapshot& s, int track, int clipIndex) const
{
    const auto& clips = s.tracks[(size_t) track].clips;
    const auto& c = clips[(size_t) clipIndex];
    std::vector<std::pair<juce::int64, juce::int64>> segs { { c.start, c.end() } };
    if (! s.layered)
        return segs;   // without layers every clip is fully audible (the mixer sums them)
    for (int u = 0; u < (int) clips.size(); ++u)
    {
        const auto& o = clips[(size_t) u];
        const bool above = o.layer > c.layer || (o.layer == c.layer && u > clipIndex);
        // a clip that does not play (muted, or its file is missing) covers nothing: the same test as the mixer's (Session::clipPlays)
        if (u == clipIndex || ! above || ! Session::clipPlays (o) || o.start >= c.end() || o.end() <= c.start)
            continue;
        std::vector<std::pair<juce::int64, juce::int64>> next;
        for (const auto& seg : segs)
        {
            if (o.end() <= seg.first || o.start >= seg.second)
            {
                next.push_back (seg);
                continue;
            }
            if (seg.first < o.start) next.push_back ({ seg.first, o.start });
            if (o.end() < seg.second) next.push_back ({ o.end(), seg.second });
        }
        segs = std::move (next);
    }
    return segs;
}

void ArrangeView::paintTakeLanes (juce::Graphics& g, const ArrangeSnapshot& s, double pps, int track) const
{
    const auto lanes = takeClipsOf (s, track);
    const auto& clips = s.tracks[(size_t) track].clips;
    const auto colour = trackColour (s.tracks[(size_t) track].colour, track);
    for (int k = 0; k < (int) lanes.size(); ++k)
    {
        const int ci = lanes[(size_t) k];
        const auto& c = clips[(size_t) ci];
        const auto r = takeLaneRect (s, track, k);
        g.setColour (colours::background);
        g.fillRect (r);
        const int x0 = sampleToX ((double) c.start, pps), x1 = sampleToX ((double) c.end(), pps);
        const juce::Rectangle<int> body (x0, r.getY() + 2, juce::jmax (2, x1 - x0), r.getHeight() - 4);
        // dimmed where another take or a comp covers it, lit where this one is the top clip (what plays)
        g.setColour (colour.withAlpha (0.16f));
        g.fillRect (body);
        // a comp cut from this take is a clip of its own, above the take: where it plays, the take's lane is lit too
        std::vector<int> lit { ci };
        for (int u = 0; u < (int) clips.size(); ++u)
            if (clips[(size_t) u].comp && clips[(size_t) u].takeGroup == c.takeGroup && clips[(size_t) u].takeIndex == c.takeIndex)
                lit.push_back (u);
        for (const int u : lit)
            for (const auto& seg : audibleSegments (s, track, u))
            {
                const int sx0 = sampleToX ((double) seg.first, pps), sx1 = sampleToX ((double) seg.second, pps);
                g.setColour (colour.withAlpha (0.8f));
                g.fillRect (sx0, body.getY(), juce::jmax (1, sx1 - sx0), body.getHeight());
            }
        if (mode == Mode::takeComp && track == dragTakeTrack && ci == dragTakeClip)
        {
            const int a = sampleToX ((double) juce::jmin (takeAnchor, takeCurrent), pps), b = sampleToX ((double) juce::jmax (takeAnchor, takeCurrent), pps);
            g.setColour (colours::highlight);
            g.drawRect (juce::Rectangle<int> (a, body.getY(), juce::jmax (2, b - a), body.getHeight()), 2);
        }
        g.setColour (colours::dim.withAlpha (0.25f));
        g.drawHorizontalLine (r.getBottom() - 1, (float) r.getX(), (float) r.getRight());
        g.setFont (ui::labelFont (9.5f));
        g.setColour (colours::text.withAlpha (0.85f));
        g.drawText ("Take " + juce::String (c.takeIndex + 1), r.withWidth (kTakeLabelWidth).reduced (6, 0), juce::Justification::centredLeft, true);
    }
}

int ArrangeView::trackTop (const ArrangeSnapshot& s, int index) const
{
    int y = laneTop() - scrollY;
    const int n = juce::jmin (index, (int) s.tracks.size());
    for (int i = 0; i < n; ++i)
        y += trackHeight (s, i);
    return y;
}

int ArrangeView::trackAt (const ArrangeSnapshot& s, int y) const
{
    if (y < laneTop() || y >= getHeight() - kScrollStripHeight) return -1;
    int top = laneTop() - scrollY;
    for (int i = 0; i < (int) s.tracks.size(); ++i)
    {
        const int h = trackHeight (s, i);
        if (y >= top && y < top + h)
            return i;
        top += h;
    }
    return -1;
}

juce::Rectangle<int> ArrangeView::clipRect (const ArrangeSnapshot& s, int track, juce::int64 start, juce::int64 length, double pps) const
{
    const int x0 = sampleToX ((double) start, pps);
    const int x1 = sampleToX ((double) (start + length), pps);
    const int top = trackTop (s, track);
    return { x0, top + kClipPad, juce::jmax (2, x1 - x0), kLaneHeight - 2 * kClipPad };
}

juce::Rectangle<int> ArrangeView::autoLaneRect (const ArrangeSnapshot& s, int track) const
{
    if (! juce::isPositiveAndBelow (track, (int) s.tracks.size()) || ! s.tracks[(size_t) track].showAutomation)
        return {};
    const int y = trackTop (s, track) + kLaneHeight + takeLanesHeight (s, track);
    return { kHeaderWidth, y, juce::jmax (0, getWidth() - kHeaderWidth), kAutoLaneHeight };
}

float ArrangeView::valueToAutoY (float val, const juce::Rectangle<int>& r) const
{
    const float usableH = (float) juce::jmax (1, r.getHeight() - 8);
    return (float) (r.getBottom() - 4) - juce::jlimit (0.0f, 1.0f, val) * usableH;
}

float ArrangeView::autoYToValue (int y, const juce::Rectangle<int>& r) const
{
    const float usableH = (float) juce::jmax (1, r.getHeight() - 8);
    return juce::jlimit (0.0f, 1.0f, ((float) (r.getBottom() - 4) - (float) y) / usableH);
}

int ArrangeView::hitAutoPoint (const ArrangeSnapshot& s, int track, juce::Point<int> p, double pps) const
{
    const auto r = autoLaneRect (s, track);
    if (r.isEmpty() || ! r.contains (p))
        return -1;
    const auto& t = s.tracks[(size_t) track];
    for (const auto& lane : t.automation)
    {
        if (lane.targetId != t.activeAutoTarget)
            continue;
        for (int i = 0; i < (int) lane.points.size(); ++i)
        {
            const float px = (float) sampleToX ((double) lane.points[(size_t) i].sample, pps);
            const float py = valueToAutoY (lane.points[(size_t) i].value, r);
            if (std::abs ((float) p.x - px) <= 7.0f && std::abs ((float) p.y - py) <= 7.0f)
                return i;
        }
        break;
    }
    return -1;
}

int ArrangeView::markerAtForTest (juce::Point<int> p) const
{
    const auto s = snapshot();
    return markerAt (s, p, pxPerSample (s.rate));
}

ArrangeView::RulerSpot ArrangeView::rulerSpotAt (const ArrangeSnapshot& s, juce::Point<int> p, double pps) const
{
    const auto& map = s.tempo;
    RulerSpot spot;
    const double beat = juce::jmax (0.0, map.samplesToBeats (xToSample (p.x, pps)));
    const double bar0 = map.barStartBeatAt (beat);
    const double unit = 4.0 / map.meterAtBeat (bar0).denominator; // the beat of the meter: an eighth in 6/8
    spot.beat = bar0 + std::round ((beat - bar0) / unit) * unit;
    spot.bar = map.barBeatAt (map.beatsToSamples (bar0)).bar + (beat - bar0 > 0.5 * map.beatsPerBarAt (bar0) ? 1 : 0);
    // what is at that beat or bar line, and before it the flag that is drawn under the pointer (the last one drawn is on top)
    const auto xOf = [&] (double at) { return sampleToX (map.beatsToSamples (at), pps); };
    const auto onFlag = [&] (double flagBeat, bool row)
    {
        const int x = xOf (flagBeat);
        return row && x >= kHeaderWidth && p.x >= x - 2 && p.x < x + 36; // one scrolled off is not drawn, so it takes no click
    };
    // zoomed out, a beat is narrower than a click: what is within a few pixels is meant, the first ones too, which have no flag
    int under = -1, near = -1, nearest = kRulerReach + 1;
    const auto isNearer = [&] (double at)
    {
        const int away = std::abs (xOf (at) - p.x);
        if (away >= nearest) return false;
        nearest = away;
        return true;
    };
    for (int i = 0; i < (int) map.points.size(); ++i)
    {
        if (i > 0 && onFlag (map.points[(size_t) i].beat, p.y < 12)) under = i;
        if (isNearer (map.points[(size_t) i].beat)) near = i;
        if (std::abs (map.points[(size_t) i].beat - spot.beat) < 1.0e-6) spot.tempo = i;
    }
    if (near >= 0) spot.tempo = near;
    if (under >= 0) spot.tempo = under;
    if (spot.tempo >= 0) spot.beat = map.points[(size_t) spot.tempo].beat;
    under = near = -1;
    nearest = kRulerReach + 1;
    for (int i = 0; i < (int) map.meters.size(); ++i)
    {
        if (i > 0 && onFlag (map.meterStartBeat ((size_t) i), p.y >= kMeterFlagTop)) under = i;
        if (isNearer (map.meterStartBeat ((size_t) i))) near = i;
        if (map.meters[(size_t) i].bar == spot.bar) spot.meter = i;
    }
    if (near >= 0) spot.meter = near;
    if (under >= 0) spot.meter = under;
    if (spot.meter >= 0) spot.bar = map.meters[(size_t) spot.meter].bar;
    return spot;
}

ArrangeView::RulerSpot ArrangeView::rulerSpotForTest (juce::Point<int> p) const
{
    const auto s = snapshot();
    return rulerSpotAt (s, p, pxPerSample (s.rate));
}

int ArrangeView::markerAt (const ArrangeSnapshot& s, juce::Point<int> p, double pps) const
{
    const auto font = ui::labelFont (9.5f);
    for (int i = 0; i < (int) s.markers.size(); ++i)
    {
        const int x = sampleToX ((double) s.markers[(size_t) i].start, pps);
        juce::GlyphArrangement glyphs;
        glyphs.addLineOfText (font, s.markers[(size_t) i].name, 0.0f, 0.0f);
        const float width = juce::jmin (glyphs.getBoundingBox (0, -1, true).getWidth() + 14.0f, 165.0f); // the name is drawn in 160 px from x+5: the hit area is not wider than what is seen
        if (p.x >= x - 4 && (float) p.x <= (float) x + width) return i;
    }
    return -1;
}

int ArrangeView::maxScrollY (const ArrangeSnapshot& s) const
{
    int total = 0;
    for (int i = 0; i < (int) s.tracks.size(); ++i)
        total += trackHeight (s, i);
    return juce::jmax (0, total - (getHeight() - laneTop() - kScrollStripHeight));
}

juce::Rectangle<int> ArrangeView::scrollStripBounds() const
{
    const int h = getHeight();
    if (h <= laneTop() + kScrollStripHeight || getWidth() <= kHeaderWidth)
        return {};
    return { kHeaderWidth, h - kScrollStripHeight, getWidth() - kHeaderWidth, kScrollStripHeight };
}

void ArrangeView::scrollThumbMetrics (const ArrangeSnapshot& s, double pps, float& thumbX, float& thumbW, double& totalSamples) const
{
    const auto strip = scrollStripBounds();
    const float sw = (float) juce::jmax (1, strip.getWidth());
    const double visibleSpan = (double) juce::jmax (1, strip.getWidth()) / pps;
    totalSamples = juce::jmax ((double) s.length, visibleSpan, 1.0); // the content only: overscroll must not stretch the strip's own total
    const double fracLen = juce::jlimit (0.0, 1.0, visibleSpan / totalSamples);
    thumbW = juce::jlimit (1.0f, sw, juce::jmax (20.0f, (float) (fracLen * sw)));
    const double maxScroll = juce::jmax (0.0, totalSamples - visibleSpan);
    const double scrollRatio = maxScroll > 0.0 ? juce::jlimit (0.0, 1.0, scrollSamples / maxScroll) : 0.0;
    thumbX = (float) strip.getX() + (float) scrollRatio * (sw - thumbW);
}

bool ArrangeView::hitFadeIn (const ArrangeSnapshot& s, ClipRef ref, juce::Point<int> p, double pps) const
{
    if (! ref.valid() || ! juce::isPositiveAndBelow (ref.track, (int) s.tracks.size())) return false;
    const auto& clips = s.tracks[(size_t) ref.track].clips;
    if (! juce::isPositiveAndBelow (ref.clip, (int) clips.size())) return false;
    const auto& c = clips[(size_t) ref.clip];
    const auto r = clipRect (s, ref.track, c.start, c.length, pps);
    if (r.getWidth() < 28 || p.y < r.getY() || p.y - r.getY() >= kFadeZone) return false;
    if (c.fadeIn > 0)
    {
        const int fadeInX = sampleToX ((double) (c.start + c.fadeIn), pps);
        return std::abs (p.x - fadeInX) <= kFadeGrab;
    }
    return p.x > r.getX() + kEdgeGrab && p.x <= r.getX() + kEdgeGrab + kFadeGrab;
}

bool ArrangeView::hitFadeOut (const ArrangeSnapshot& s, ClipRef ref, juce::Point<int> p, double pps) const
{
    if (! ref.valid() || ! juce::isPositiveAndBelow (ref.track, (int) s.tracks.size())) return false;
    const auto& clips = s.tracks[(size_t) ref.track].clips;
    if (! juce::isPositiveAndBelow (ref.clip, (int) clips.size())) return false;
    const auto& c = clips[(size_t) ref.clip];
    const auto r = clipRect (s, ref.track, c.start, c.length, pps);
    if (r.getWidth() < 28 || p.y < r.getY() || p.y - r.getY() >= kFadeZone) return false;
    if (c.fadeOut > 0)
    {
        const int fadeOutX = sampleToX ((double) (c.end() - c.fadeOut), pps);
        return std::abs (p.x - fadeOutX) <= kFadeGrab;
    }
    return p.x >= r.getRight() - kEdgeGrab - kFadeGrab && p.x < r.getRight() - kEdgeGrab;
}

bool ArrangeView::hitFadeIn (ClipRef ref, juce::Point<int> point) const
{
    const auto s = snapshot();
    return hitFadeIn (s, ref, point, pxPerSample (s.rate));
}

bool ArrangeView::hitFadeOut (ClipRef ref, juce::Point<int> point) const
{
    const auto s = snapshot();
    return hitFadeOut (s, ref, point, pxPerSample (s.rate));
}

void ArrangeView::seekTo (juce::int64 sample)
{
    if (recordingFrom >= 0.0)
        return; // a take is one continuous recording: the transport refuses a seek, so the view does not ask (a ruler drag would stack one error box per event)
    const auto at = juce::jmax ((juce::int64) 0, sample);
    playhead = (double) at;
    if (onSeek) onSeek (at);
    repaint();
}

void ArrangeView::layoutHeaders()
{
    layoutHeaders (snapshot());
}

void ArrangeView::layoutHeaders (const ArrangeSnapshot& s)
{
    scrollY = juce::jlimit (0, maxScrollY (s), scrollY);
    headerPort.setBounds (0, laneTop(), kHeaderWidth, juce::jmax (0, getHeight() - laneTop() - kScrollStripHeight));
    for (int i = 0; i < (int) headers.size(); ++i)
        headers[(size_t) i]->setBounds (0, trackTop (s, i) - laneTop(), kHeaderWidth, trackHeight (s, i));
}

void ArrangeView::syncHeaders (bool readMeters)
{
    syncHeaders (snapshot (readMeters), readMeters);
}

void ArrangeView::syncHeaders (const ArrangeSnapshot& s, bool readMeters)
{
    const int n = (int) s.tracks.size();
    if ((int) headers.size() != n)
        headerDragTrack = headerDropGap = -1;   // the pressed header may be another track's now, or gone with its mouse-up
    while ((int) headers.size() > n)
    {
        headerPort.removeChildComponent (headers.back().get());
        headers.pop_back();
    }
    while ((int) headers.size() < n)
    {
        headers.push_back (std::make_unique<ArrangeTrackHeader> (*this, (int) headers.size()));
        headerPort.addAndMakeVisible (*headers.back());
    }
    for (int i = 0; i < n; ++i)
    {
        auto& h = *headers[(size_t) i];
        const auto& t = s.tracks[(size_t) i];
        h.index = i;
        juce::String targetLabel = "VOL";
        if (t.activeAutoTarget == "pan")
            targetLabel = "PAN";
        else if (t.activeAutoTarget.startsWith ("plugin:"))
        {
            targetLabel = t.activeAutoTarget.fromFirstOccurrenceOf ("plugin:", false, false);
            const auto rest = targetLabel;
            const int colon = rest.indexOfChar (':');
            if (colon > 0)
            {
                const int sIdx = rest.substring (0, colon).getIntValue();
                const int pIdx = rest.substring (colon + 1).getIntValue();
                for (const auto& info : t.pluginParams)
                    if (info.slot == sIdx && info.param == pIdx) { targetLabel = info.name; break; }
            }
        }
        bool laneEnabled = true;
        AutoMode laneMode = AutoMode::Read;
        for (const auto& lane : t.automation)
            if (lane.targetId == t.activeAutoTarget) { laneEnabled = lane.enabled; laneMode = lane.mode; break; }
        h.setAutoMode (laneMode, automation != nullptr && automation->isWriting (i, t.activeAutoTarget));
        h.setStripColour (trackColour (t.colour, (int) i));
        h.setState (t.name, t.gainDb, t.pan, t.mute, t.solo, t.armed, inputText (t.inputLeft, t.inputRight),
                    t.showAutomation, targetLabel, laneEnabled, t.kind == TrackKind::Bus,
                    t.isMidi, t.hasInstrument, t.instrumentBypassed, t.instrumentName);
        h.setMonitor (t.monitor, t.kind == TrackKind::Audio);
        const int takesHeight = takeLanesHeight (s, i);
        h.setTakes (hasTakeGroupWith2Clips (t) || takesHeight > 0, t.showTakes, takesHeight);   // open lanes can always be closed
        if (! readMeters) continue;
        if (t.armed && showInputLevels && inputLevel)
        {
            const float peak = inputLevel (i);
            h.addPeaks (peak, peak);
        }
        else
        {
            const auto pk = (size_t) i < livePeaks.size() ? livePeaks[(size_t) i] : std::pair<float, float> { 0.0f, 0.0f };
            h.addPeaks (pk.first, pk.second);
        }
    }

    // a selection the model no longer has is dropped
    if (! selectedClips.empty())
    {
        const auto oldSize = selectedClips.size();
        selectedClips.erase (std::remove_if (selectedClips.begin(), selectedClips.end(), [&] (const ClipRef& r)
        {
            if (! r.valid() || r.track >= n) return true;
            const int count = r.isMidi ? (int) s.tracks[(size_t) r.track].midiClips.size()
                                       : (int) s.tracks[(size_t) r.track].clips.size();
            return r.clip >= count;
        }), selectedClips.end());
        if (selectedClips.size() != oldSize)
            syncPrimaryFromSelection();
    }
    if (selected.valid())
    {
        const bool ok = selected.track < n && selected.clip < (int) s.tracks[(size_t) selected.track].clips.size();
        if (! ok) selected = {};
    }
    if (selectedMidi.valid())
    {
        const bool ok = selectedMidi.track < n && selectedMidi.clip < (int) s.tracks[(size_t) selectedMidi.track].midiClips.size();
        if (! ok) selectedMidi = {};
    }
    layoutHeaders (s);
}

void ArrangeView::changed()
{
    if (onStructure) onStructure();
    repaint();
}

void ArrangeView::edited()
{
    syncHeaders (false);
    changed();
}

void ArrangeView::refresh()
{
    const auto sp = snapshotPtr (true);
    const auto& s = *sp;
    syncHeaders (s, true);
    const double pps = pxPerSample (s.rate);
    const double span = juce::jmax (0.0, (double) (getWidth() - kHeaderWidth) / pps);
    if (followPlayhead && ! juce::exactlyEqual (playhead, lastPlayhead) && (playhead < scrollSamples || playhead > scrollSamples + span))
    {
        const double target = juce::jmax (0.0, playhead - span * 0.125);
        // a take runs past the end of the audio, so following it may scroll past the content; otherwise the view stays on the content
        scrollSamples = recordingFrom >= 0.0 ? target : juce::jlimit (0.0, juce::jmax (0.0, (double) s.length - span), target);
    }

    const bool fullVisualChanged = ! hasRefreshed
        || lastRefreshSnapshot == nullptr
        || (sp != lastRefreshSnapshot && ! sameArrangeVisual (s, *lastRefreshSnapshot))
        || ! juce::exactlyEqual (scrollSamples, lastRefreshScrollSamples)
        || scrollY != lastRefreshScrollY
        || ! juce::exactlyEqual (zoom, lastRefreshZoom)
        || selected.track != lastRefreshSelected.track
        || selected.clip != lastRefreshSelected.clip
        || selected.isMidi != lastRefreshSelected.isMidi
        || selectedMidi.track != lastRefreshSelectedMidi.track
        || selectedMidi.clip != lastRefreshSelectedMidi.clip
        || selectedClips != lastRefreshSelectedClips
        || marqueeRect != lastRefreshMarqueeRect
        || ! juce::exactlyEqual (recordingFrom, lastRefreshRecFrom)
        || ! juce::exactlyEqual (recordingTo, lastRefreshRecTo)
        || recordingTracks != lastRefreshRecTracks;

    if (fullVisualChanged)
    {
        repaint();
    }
    else if (! juce::exactlyEqual (playhead, lastPlayhead))
    {
        const int oldPx = sampleToX (lastPlayhead, pps);
        const int newPx = sampleToX (playhead, pps);
        if (oldPx != newPx)
        {
            const int x0 = juce::jmax (kHeaderWidth - 5, juce::jmin (oldPx, newPx) - 5);
            const int x1 = juce::jmin (getWidth(), juce::jmax (oldPx, newPx) + 6);
            if (x1 > x0)
                repaint (x0, 0, x1 - x0, getHeight());
        }
    }

    hasRefreshed = true;
    lastPlayhead = playhead;
    lastRefreshSnapshot = sp;
    lastRefreshScrollSamples = scrollSamples;
    lastRefreshScrollY = scrollY;
    lastRefreshZoom = zoom;
    lastRefreshSelected = selected;
    lastRefreshSelectedMidi = selectedMidi;
    lastRefreshSelectedClips = selectedClips;
    lastRefreshMarqueeRect = marqueeRect;
    lastRefreshRecFrom = recordingFrom;
    lastRefreshRecTo = recordingTo;
    lastRefreshRecTracks = recordingTracks;
}

void ArrangeView::zoomToFit()
{
    const auto s = snapshot();
    if (s.length <= 0)
    {
        zoom = kDefaultZoom;
    }
    else
    {
        const double seconds = (double) s.length / s.rate;
        const double avail = juce::jmax (100.0, (double) (getWidth() - kHeaderWidth - 24));
        zoom = juce::jlimit (kMinZoom, kMaxZoom, avail / seconds);
    }
    scrollSamples = 0.0;
    repaint();
}

void ArrangeView::zoomBy (double factor)
{
    const auto s = snapshot();
    const double oldPps = pxPerSample (s.rate);
    const int timelineWidth = juce::jmax (1, getWidth() - kHeaderWidth);
    const double leftSample = scrollSamples;
    const double rightSample = leftSample + (double) timelineWidth / oldPps;
    const bool playheadVisible = playhead >= leftSample && playhead <= rightSample;
    const double anchorSample = playheadVisible ? playhead : (leftSample + rightSample) * 0.5;
    const double anchorPxFromLeft = (anchorSample - leftSample) * oldPps;

    zoom = juce::jlimit (kMinZoom, kMaxZoom, zoom * factor);
    const double newPps = pxPerSample (s.rate);
    scrollSamples = juce::jlimit (0.0, juce::jmax (0.0, (double) s.length - (double) timelineWidth / newPps),
                                  juce::jmax (0.0, anchorSample - anchorPxFromLeft / newPps));
    repaint();
}

void ArrangeView::scrollTo (juce::int64 sample)
{
    const auto s = snapshot();
    const double span = (double) juce::jmax (1, getWidth() - kHeaderWidth) / pxPerSample (s.rate);
    scrollSamples = juce::jlimit (0.0, juce::jmax (0.0, (double) s.length - span), (double) juce::jmax ((juce::int64) 0, sample));
    repaint();
}
} // namespace olympus::gui
