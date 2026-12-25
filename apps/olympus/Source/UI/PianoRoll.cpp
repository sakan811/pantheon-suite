// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// PianoRollView: the clip it is open on, its toolbar, the layout and the selection.

#include "PianoRollShared.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace olympus::gui
{
using namespace roll;

PianoRollView::PianoRollView (Session& s, Editor& e) : session (s), editor (e)
{
    setOpaque (true);
    setWantsKeyboardFocus (true);

    snapButton.lamp = colours::highlight;
    snapButton.setClickingTogglesState (false);
    snapButton.setWantsKeyboardFocus (false);
    snapButton.setTooltip ("Snap note moves and edits to the grid.");
    snapButton.onClick = [this]
    {
        if (refusedByRender()) return;
        const auto sp = snapshotPtr();
        editor.setSnap (! sp->snapOn);
        edited();
    };

    gridButton.setWantsKeyboardFocus (false);
    gridButton.setTooltip ("Cycle grid division (1/4, 1/8, 1/16, 1/32).");
    gridButton.onClick = [this] { cycleGrid(); };

    quantizeButton.setWantsKeyboardFocus (false);
    quantizeButton.setTooltip ("Quantize selected notes (or all notes if none selected) to the current grid.");
    quantizeButton.onClick = [this]
    {
        if (! targetRef.valid() || refusedByRender()) return;
        const auto sp = snapshotPtr();
        followNotes (*sp);
        juce::String error;
        if (! editor.quantizeMidiNotes (editRef().track, editRef().clip, selectedNotes, sp->grid, 1.0, error))
            report (error);
        edited();
    };

    scaleButton.setWantsKeyboardFocus (false);
    scaleButton.setTooltip ("Highlight scale notes and roots in the grid.");
    scaleButton.onClick = [this] { showScaleMenu(); };

    toolsButton.setWantsKeyboardFocus (false);
    toolsButton.setTooltip ("MIDI editing tools (Quantize, Legato, Humanize, Transpose, Duplicate, Select All).");
    toolsButton.onClick = [this] { showToolsMenu (&toolsButton, {}); };

    closeButton.setWantsKeyboardFocus (false);
    closeButton.setTooltip ("Close the Piano Roll.");
    closeButton.onClick = [this] { if (onClose) onClose(); };

    stepsButton.setWantsKeyboardFocus (false);
    stepsButton.setTooltip ("Write a step pattern (x hit, X accent, . rest) into this clip as notes, one undo step.");
    stepsButton.onClick = [this] { openStepDialog(); };

    ctrlButton.setWantsKeyboardFocus (false);
    ctrlButton.setClickingTogglesState (true);
    ctrlButton.setTooltip ("Show the controller lane under the velocity lane: click to add a point, drag to move it, Alt+click to delete it. A click on a point selects it, "
                           "Shift+click adds it or takes it away, Shift+drag selects a range; Delete, Cmd+C, Cmd+X and Cmd+V act on the selected points.");
    ctrlButton.onClick = [this] { selectedControllers.clear(); resized(); repaint(); };

    updateControllerBox (nullptr);
    controllerBox.setWantsKeyboardFocus (false);
    controllerBox.setTooltip ("The controller the lane shows; with several lanes, the lane that was clicked last (its name is lit).");
    controllerBox.onChange = [this] { controllerBoxChanged(); };
    moreLanesButton.setWantsKeyboardFocus (false);
    moreLanesButton.setTooltip ("Show another controller in a lane of its own (up to 4).");
    moreLanesButton.onClick = [this] { addLane(); };
    fewerLanesButton.setWantsKeyboardFocus (false);
    fewerLanesButton.setTooltip ("Take away the lane that was clicked last. Its points stay in the clip.");
    fewerLanesButton.onClick = [this] { removeLane(); };

    const auto stepBars = [this] (int deltaBars)
    {
        if (! targetRef.valid() || refusedByRender()) return;
        const auto sp = snapshotPtr();
        if (! sp->valid) return;
        const double bpb = sp->tempo.beatsPerBarAt (sp->tempo.samplesToBeats ((double) sp->clip.start));
        const double curBeats = clipBeats (*sp);
        double newBeats = curBeats + deltaBars * bpb;
        if (deltaBars < 0)
        {
            const double floorBeats = juce::jmin (curBeats, 1.0);
            if (curBeats <= floorBeats + 1e-6)
                return;
            const double minBeats = (curBeats > bpb + 1e-6) ? bpb : floorBeats;
            newBeats = juce::jmax (minBeats, newBeats);
        }
        const double startBeat = sp->tempo.samplesToBeats ((double) sp->clip.start);
        const auto endSample = (juce::int64) std::llround (sp->tempo.beatsToSamples (startBeat + newBeats));
        const auto newLen = juce::jmax ((juce::int64) 1, endSample - sp->clip.start);
        juce::String error;
        if (! editor.resizeMidiClip (editRef().track, editRef().clip, newLen, error))
            report (error);
        edited();
    };

    lengthMinusButton.setWantsKeyboardFocus (false);
    lengthMinusButton.setTooltip ("Shorten MIDI clip by 1 bar.");
    lengthMinusButton.onClick = [stepBars] { stepBars (-1); };

    lengthLabel.setFont (ui::labelFont (10.5f));
    lengthLabel.setColour (juce::Label::textColourId, colours::text);
    lengthLabel.setJustificationType (juce::Justification::centred);

    lengthPlusButton.setWantsKeyboardFocus (false);
    lengthPlusButton.setTooltip ("Extend MIDI clip by 1 bar.");
    lengthPlusButton.onClick = [stepBars] { stepBars (1); };

    for (auto* b : std::initializer_list<juce::Component*> { &scaleButton, &stepsButton, &ctrlButton, &toolsButton, &lengthMinusButton, &lengthLabel, &lengthPlusButton, &snapButton, &gridButton, &quantizeButton, &closeButton })
        addAndMakeVisible (*b);
    for (auto* b : std::initializer_list<juce::Component*> { &controllerBox, &moreLanesButton, &fewerLanesButton })
        addChildComponent (*b);

    centerOnPitch (60);
}

PianoRollView::~PianoRollView()
{
    sendPreviewNoteOff();
    gesture.reset();
}

void PianoRollView::setTarget (MidiClipRef ref)
{
    sendPreviewNoteOff();
    gesture.reset();
    mode = Mode::none;
    dragNote = -1;
    origNotes.clear();
    marqueeRect = {};
    marqueeInitialSelection.clear();
    targetRef = ref;
    targetIdentity.reset();
    selectedNotes.clear();
    selectedControllers.clear();
    scrollBeats = 0.0;
    lastSnapshotRevision = 0;
    lastSnapshot.reset();
    const auto sp = snapshotPtr();
    setFollowed (*sp);
    syncToolbar (*sp);
    if (! centeredOnce && noteGridBounds().getHeight() > 0)
    {
        centerOnPitch (60);
        centeredOnce = true;
    }
    repaint();
}

void PianoRollView::clearTarget()
{
    sendPreviewNoteOff();
    gesture.reset();
    mode = Mode::none;
    dragNote = -1;
    origNotes.clear();
    marqueeRect = {};
    marqueeInitialSelection.clear();
    targetRef = {};
    targetIdentity.reset();
    selectedNotes.clear();
    selectedControllers.clear();
    lastSnapshotRevision = 0;
    lastSnapshot.reset();
    lengthLabel.setText ({}, juce::dontSendNotification);
    repaint();
}

void PianoRollView::trackMoved (int from, int to)
{
    targetRef.track = Session::movedIndex (targetRef.track, from, to);
    lastSnapshotRevision = 0;
    lastSnapshot.reset();
    repaint();
}

// The clip the roll is open on, wherever it is now: its place changes when an earlier clip goes or comes back, and when it moves to another
// track. Null when it is gone, never the clip that took its place. Called with the session lock held.
const MidiClip* PianoRollView::findTargetLocked() const
{
    if (juce::isPositiveAndBelow (targetRef.track, (int) session.tracks.size()))
    {
        const auto& clips = session.tracks[(size_t) targetRef.track]->midiClips;
        if (juce::isPositiveAndBelow (targetRef.clip, (int) clips.size()))
        {
            const auto& clip = clips[(size_t) targetRef.clip];
            if (! targetIdentity)
                targetIdentity = clip.identity;
            if (clip.identity == *targetIdentity)
                return &clip;
        }
    }
    if (! targetIdentity)
        return nullptr;
    for (size_t t = 0; t < session.tracks.size(); ++t)
    {
        const auto& clips = session.tracks[t]->midiClips;
        for (size_t c = 0; c < clips.size(); ++c)
            if (clips[c].identity == *targetIdentity)
            {
                targetRef = { (int) t, (int) c };
                return &clips[c];
            }
    }
    return nullptr;
}

// Where an edit goes: looked up as the edit is made, because the last picture may be older than the session. Invalid (so the edit is refused)
// when the clip is gone. It waits for the lock, as the edit that follows does.
MidiClipRef PianoRollView::editRef() const
{
    const juce::ScopedLock sl (session.lock);
    return targetRef.valid() && findTargetLocked() != nullptr ? targetRef : MidiClipRef {};
}

std::shared_ptr<const PianoRollSnapshot> PianoRollView::snapshotPtr() const
{
    if (! targetRef.valid())
        return std::make_shared<const PianoRollSnapshot>();

    const auto rev = session.revision.load (std::memory_order_acquire);
    if (lastSnapshot != nullptr && rev == lastSnapshotRevision
        && lastSnapshotRef.track == targetRef.track && lastSnapshotRef.clip == targetRef.clip)
    {
        return lastSnapshot;
    }

    auto build = [this]() -> std::shared_ptr<const PianoRollSnapshot>
    {
        auto s = std::make_shared<PianoRollSnapshot>();
        s->rate = session.sampleRate > 0.0 ? session.sampleRate : kFallbackRate;
        s->tempo = session.tempo;
        s->grid = session.grid;
        s->snapOn = session.snapOn;

        const MidiClip* clip = findTargetLocked();
        if (clip == nullptr)
        {
            s->missing = true;
            lastSnapshot = s;
            lastSnapshotRevision = session.revision.load (std::memory_order_acquire);
            lastSnapshotRef = targetRef;
            return s;
        }

        const auto& t = *session.tracks[(size_t) targetRef.track];
        s->valid = true;
        s->isMidiTrack = t.isMidi;
        s->trackArmed = t.armed;
        s->trackName = t.name;
        s->clip = *clip;

        if (s->clip.length > 0 && s->tempo.sampleRate > 0.0)
        {
            const double activeStartBeat = s->tempo.samplesToBeats ((double) s->clip.start);
            const double activeLenBeats = juce::jmax (0.25, s->tempo.samplesToBeats ((double) s->clip.end()) - activeStartBeat);
            for (int ti = 0; ti < (int) session.tracks.size(); ++ti)
            {
                if (ti == targetRef.track)
                    continue;
                const auto& ot = *session.tracks[(size_t) ti];
                if (! ot.isMidi || ot.mute)
                    continue;
                for (const auto& mc : ot.midiClips)
                {
                    if (mc.mute || mc.length <= 0 || mc.end() <= s->clip.start || mc.start >= s->clip.end())
                        continue;
                    const double offsetBeats = s->tempo.samplesToBeats ((double) mc.start) - activeStartBeat;
                    for (const auto& gn : mc.notes)
                    {
                        MidiNote copy = gn;
                        copy.startBeat += offsetBeats;
                        if (copy.startBeat + copy.durationBeats > 0.0 && copy.startBeat < activeLenBeats)
                            s->ghostNotes.push_back (copy);
                    }
                }
            }
        }

        lastSnapshot = s;
        lastSnapshotRevision = session.revision.load (std::memory_order_acquire);
        lastSnapshotRef = targetRef;
        return s;
    };

    {
        const juce::ScopedTryLock sl (session.lock);
        if (sl.isLocked())
            return build();
    }
    if (lastSnapshot != nullptr || session.renderRunning())
        return lastSnapshot != nullptr ? lastSnapshot : std::make_shared<const PianoRollSnapshot>();

    const juce::ScopedLock waitSl (session.lock);
    return build();
}

void PianoRollView::refresh()
{
    const auto sp = snapshotPtr();
    if (sp->missing && targetRef.valid())
    {
        clearTarget();
        if (onClose) onClose();
        return;
    }
    followNotes (*sp);
    selectedControllers.erase (std::remove_if (selectedControllers.begin(), selectedControllers.end(), [&] (const MidiController& c)
                                               { return std::none_of (sp->clip.controllers.begin(), sp->clip.controllers.end(), [&] (const MidiController& p) { return samePoint (p, c); }); }),
                               selectedControllers.end());
    syncToolbar (*sp);
    repaint();
}

void PianoRollView::setFollowed (const PianoRollSnapshot& s)
{
    followedNotes = s.clip.notes;
    followedStart = s.valid ? s.tempo.samplesToBeats ((double) s.clip.start) : 0.0;
}

// The selection holds numbers, and an edit made elsewhere (a split of the clip, UNDO, the server) gives the notes other ones: each selected note
// is found again by its place in the song, pitch and channel, and one that is gone is let go, so that Delete never takes a note that was not selected.
void PianoRollView::followNotes (const PianoRollSnapshot& s)
{
    if (! s.valid) return;
    const auto& now = s.clip.notes;
    const auto was = std::move (followedNotes);
    const double startWas = followedStart;
    setFollowed (s);
    if (selectedNotes.empty()) return;
    std::vector<int> found;
    for (const int idx : selectedNotes)
    {
        if (was.size() == now.size()) // moved, resized or transposed: the numbers stand
        {
            if (juce::isPositiveAndBelow (idx, (int) now.size())) found.push_back (idx);
            continue;
        }
        if (! juce::isPositiveAndBelow (idx, (int) was.size())) continue;
        const auto& n = was[(size_t) idx];
        for (int i = 0; i < (int) now.size(); ++i)
        {
            const auto& c = now[(size_t) i];
            if (std::abs (followedStart + c.startBeat - startWas - n.startBeat) < 1.0e-3 && c.pitch == n.pitch && c.channel == n.channel && std::find (found.begin(), found.end(), i) == found.end())
            {
                found.push_back (i);
                break;
            }
        }
    }
    selectedNotes = std::move (found);
}

void PianoRollView::syncToolbar (const PianoRollSnapshot& s)
{
    snapButton.setToggleState (s.snapOn, juce::dontSendNotification);
    updateControllerBox (s.valid ? &s.clip : nullptr);
    const auto gText = juce::String (gridName (s.grid));
    if (gridButton.getButtonText() != gText)
        gridButton.setButtonText (gText);

    if (s.valid)
    {
        const double bars = clipBeats (s) / juce::jmax (0.25, s.tempo.beatsPerBarAt (s.tempo.samplesToBeats ((double) s.clip.start)));
        juce::String barText;
        if (std::abs (bars - std::round (bars)) < 0.005)
        {
            const int n = juce::roundToInt (bars);
            barText = juce::String (n) + (n == 1 ? " bar" : " bars");
        }
        else
        {
            auto num = juce::String (bars, 2);
            while (num.endsWithChar ('0'))
                num = num.dropLastCharacters (1);
            if (num.endsWithChar ('.'))
                num = num.dropLastCharacters (1);
            barText = num + " bars";
        }
        if (lengthLabel.getText() != barText)
            lengthLabel.setText (barText, juce::dontSendNotification);
    }
    else if (lengthLabel.getText().isNotEmpty())
    {
        lengthLabel.setText ({}, juce::dontSendNotification);
    }
}

void PianoRollView::edited()
{
    setFollowed (*snapshotPtr()); // the roll's own edit has set the selection already
    refresh();
    if (onStructure) onStructure();
}

juce::Rectangle<int> PianoRollView::toolbarBounds() const
{
    return { 0, 0, getWidth(), kToolbarHeight };
}

juce::Rectangle<int> PianoRollView::rulerBounds() const
{
    const int gridH = juce::jmax (0, getHeight() - kToolbarHeight - kRulerHeight - kVelocityHeight - controllerLaneHeight());
    juce::ignoreUnused (gridH);
    return { kKeyWidth, kToolbarHeight, juce::jmax (0, getWidth() - kKeyWidth), kRulerHeight };
}

juce::Rectangle<int> PianoRollView::keyboardBounds() const
{
    const int gridH = juce::jmax (0, getHeight() - kToolbarHeight - kRulerHeight - kVelocityHeight - controllerLaneHeight());
    return { 0, kToolbarHeight + kRulerHeight, kKeyWidth, gridH };
}

juce::Rectangle<int> PianoRollView::noteGridBounds() const
{
    const int gridH = juce::jmax (0, getHeight() - kToolbarHeight - kRulerHeight - kVelocityHeight - controllerLaneHeight());
    return { kKeyWidth, kToolbarHeight + kRulerHeight, juce::jmax (0, getWidth() - kKeyWidth), gridH };
}

juce::Rectangle<int> PianoRollView::velocityLaneBounds() const
{
    const int bottom = getHeight() - controllerLaneHeight();
    const int vy = juce::jmax (kToolbarHeight + kRulerHeight, bottom - kVelocityHeight);
    return { kKeyWidth, vy, juce::jmax (0, getWidth() - kKeyWidth), juce::jmax (0, bottom - vy) };
}

// The leftmost control of the toolbar's right-hand group: the title stops before it.
int PianoRollView::toolbarLeftEdge() const
{
    int left = juce::jmin (scaleButton.getX(), juce::jmin (stepsButton.getX(), ctrlButton.getX()));
    if (controllerBox.isVisible())
        left = juce::jmin (left, fewerLanesButton.getX());
    return left;
}

double PianoRollView::beatToX (double beat) const
{
    return (double) noteGridBounds().getX() + (beat - scrollBeats) * pxPerBeat;
}

double PianoRollView::xToBeat (double x) const
{
    return scrollBeats + (x - (double) noteGridBounds().getX()) / pxPerBeat;
}

int PianoRollView::pitchToY (int pitch) const
{
    return noteGridBounds().getY() + (127 - juce::jlimit (0, 127, pitch)) * kRowHeight - scrollY;
}

int PianoRollView::yToPitch (int y) const
{
    const int row = (int) std::floor ((double) (y - noteGridBounds().getY() + scrollY) / (double) kRowHeight);
    return juce::jlimit (0, 127, 127 - row);
}

int PianoRollView::velToY (int velocity) const
{
    const auto r = velocityLaneBounds();
    const int usableH = juce::jmax (1, r.getHeight() - 12);
    const double norm = juce::jlimit (1, 127, velocity) / 127.0;
    return r.getBottom() - 4 - juce::roundToInt (norm * usableH);
}

int PianoRollView::yToVel (int y) const
{
    const auto r = velocityLaneBounds();
    const int usableH = juce::jmax (1, r.getHeight() - 12);
    const double norm = (double) (r.getBottom() - 4 - y) / (double) usableH;
    return juce::jlimit (1, 127, juce::roundToInt (norm * 127.0));
}

int PianoRollView::maxScrollY() const
{
    return juce::jmax (0, 128 * kRowHeight - noteGridBounds().getHeight());
}

void PianoRollView::centerOnPitch (int pitch)
{
    const int gridH = juce::jmax (kRowHeight, noteGridBounds().getHeight());
    const int target = (127 - juce::jlimit (0, 127, pitch)) * kRowHeight - gridH / 2 + kRowHeight / 2;
    scrollY = juce::jlimit (0, juce::jmax (target, maxScrollY()), juce::jmax (0, target));
}

juce::Rectangle<int> PianoRollView::noteRect (const MidiNote& note) const
{
    const int x0 = juce::roundToInt (beatToX (note.startBeat));
    const int x1 = juce::roundToInt (beatToX (note.startBeat + note.durationBeats));
    const int y = pitchToY (note.pitch) + 1;
    return { x0, y, juce::jmax (4, x1 - x0), kRowHeight - 2 };
}

int PianoRollView::hitNoteAt (const PianoRollSnapshot& s, juce::Point<int> p) const
{
    for (int i = (int) s.clip.notes.size() - 1; i >= 0; --i)
        if (noteRect (s.clip.notes[(size_t) i]).contains (p))
            return i;
    return -1;
}

bool PianoRollView::isSelected (int index) const
{
    return std::find (selectedNotes.begin(), selectedNotes.end(), index) != selectedNotes.end();
}

void PianoRollView::selectNotes (std::vector<int> indices)
{
    selectedNotes = std::move (indices);
    selectedControllers.clear();
}

void PianoRollView::toggleSelection (int index)
{
    selectedControllers.clear();
    auto it = std::find (selectedNotes.begin(), selectedNotes.end(), index);
    if (it != selectedNotes.end())
        selectedNotes.erase (it);
    else
        selectedNotes.push_back (index);
}

void PianoRollView::sendPreviewNoteOn (int pitch, int velocity)
{
    const int p = juce::jlimit (0, 127, pitch);
    if (previewPitch == p)
        return;
    sendPreviewNoteOff();
    const auto sp = snapshotPtr();
    if (! sp->valid || ! sp->isMidiTrack)
        return;
    previewPitch = p;
    session.liveMidiFifo.push (0x90, (std::uint8_t) p, (std::uint8_t) juce::jlimit (1, 127, velocity), 0);
    repaint();
}

void PianoRollView::sendPreviewNoteOff()
{
    if (previewPitch < 0)
        return;
    session.liveMidiFifo.push (0x80, (std::uint8_t) previewPitch, 0, 0);
    previewPitch = -1;
    repaint();
}

void PianoRollView::addNoteForTest (double startBeat, double durationBeats, int pitch, int velocity)
{
    if (! targetRef.valid()) return;
    juce::String error;
    const int idx = editor.addMidiNote (editRef().track, editRef().clip, startBeat, durationBeats, pitch, velocity, error);
    if (idx >= 0)
        selectNotes ({ idx });
    else
        report (error);
    edited();
}

juce::Rectangle<int> PianoRollView::noteBoundsForTest (int noteIndex) const
{
    const auto sp = snapshotPtr();
    if (! sp->valid || ! juce::isPositiveAndBelow (noteIndex, (int) sp->clip.notes.size()))
        return {};
    return noteRect (sp->clip.notes[(size_t) noteIndex]);
}

double PianoRollView::clipBeats (const PianoRollSnapshot& s) const
{
    if (! s.valid || s.tempo.sampleRate <= 0.0)
        return 4.0;
    const double b0 = s.tempo.samplesToBeats ((double) s.clip.start);
    const double b1 = s.tempo.samplesToBeats ((double) s.clip.end());
    return juce::jmax (0.25, b1 - b0);
}

int PianoRollView::clipEndXForTest() const
{
    const auto sp = snapshotPtr();
    if (! sp->valid)
        return -1;
    return juce::roundToInt (beatToX (clipBeats (*sp)));
}

juce::Point<int> PianoRollView::pianoKeyCenterForTest (int pitch) const
{
    const auto kb = keyboardBounds();
    return { kb.getCentreX(), pitchToY (pitch) + kRowHeight / 2 };
}

void PianoRollView::resized()
{
    const int w = getWidth();
    const int bh = 20;
    const int by = (kToolbarHeight - bh) / 2;
    closeButton.setBounds (w - 64, by, 56, bh);
    quantizeButton.setBounds (closeButton.getX() - 78, by, 72, bh);
    gridButton.setBounds (quantizeButton.getX() - 62, by, 56, bh);
    snapButton.setBounds (gridButton.getX() - 60, by, 54, bh);
    lengthPlusButton.setBounds (snapButton.getX() - 32, by, 24, bh);
    lengthLabel.setBounds (lengthPlusButton.getX() - 62, by, 60, bh);
    lengthMinusButton.setBounds (lengthLabel.getX() - 26, by, 24, bh);
    toolsButton.setBounds (lengthMinusButton.getX() - 60, by, 54, bh);
    scaleButton.setBounds (toolsButton.getX() - 92, by, 86, bh);
    stepsButton.setBounds (scaleButton.getX() - 66, by, 60, bh);
    ctrlButton.setBounds (stepsButton.getX() - 52, by, 46, bh);
    controllerBox.setBounds (ctrlButton.getX() - 126, by, 120, bh);
    moreLanesButton.setBounds (controllerBox.getX() - 28, by, 24, bh);
    fewerLanesButton.setBounds (moreLanesButton.getX() - 28, by, 24, bh);
    for (auto* b : std::initializer_list<juce::Component*> { &controllerBox, &moreLanesButton, &fewerLanesButton })
        b->setVisible (controllerLaneShown());

    if (! centeredOnce && noteGridBounds().getHeight() > 0)
    {
        centerOnPitch (60);
        centeredOnce = true;
    }
    scrollY = juce::jlimit (0, maxScrollY(), scrollY);
}
} // namespace olympus::gui
