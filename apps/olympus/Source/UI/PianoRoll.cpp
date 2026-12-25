// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// PianoRollView: drawing and editing the notes, velocities and controllers of a MIDI clip.

#include "PianoRoll.h"

#include "StepGrid.h"
#include "../MidiTools.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace olympus::gui
{
namespace
{
constexpr int kEdgeGrab = 6;
constexpr double kMinPxPerBeat = 16.0;
constexpr double kMaxPxPerBeat = 400.0;
constexpr double kFallbackRate = 48000.0;

struct ScalePreset
{
    const char* name;
    int root;
    unsigned mask;
};

constexpr unsigned makeScaleMask (int root, int a, int b, int c, int d, int e, int f = -1, int g = -1)
{
    unsigned m = 0u;
    const int steps[7] = { a, b, c, d, e, f, g };
    for (int s : steps)
        if (s >= 0)
            m |= (1u << ((root + s) % 12));
    return m;
}

constexpr ScalePreset kScales[] = {
    { "Off",          -1, 0u },
    { "C Major",       0, makeScaleMask (0, 0, 2, 4, 5, 7, 9, 11) },
    { "A Minor",       9, makeScaleMask (9, 0, 2, 3, 5, 7, 8, 10) },
    { "D Dorian",      2, makeScaleMask (2, 0, 2, 3, 5, 7, 9, 10) },
    { "G Major",       7, makeScaleMask (7, 0, 2, 4, 5, 7, 9, 11) },
    { "E Minor",       4, makeScaleMask (4, 0, 2, 3, 5, 7, 8, 10) },
    { "F Major",       5, makeScaleMask (5, 0, 2, 4, 5, 7, 9, 11) },
    { "C Pentatonic",  0, makeScaleMask (0, 0, 2, 4, 7, 9) }
};
constexpr int kNumScales = (int) (sizeof (kScales) / sizeof (kScales[0]));

juce::juce_wchar lowerCase (juce::juce_wchar c)
{
    return juce::CharacterFunctions::toLowerCase (c);
}

bool isBlackKey (int pitch)
{
    const int n = ((pitch % 12) + 12) % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

juce::String pitchName (int pitch)
{
    static const char* const kNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int p = juce::jlimit (0, 127, pitch);
    const int octave = (p / 12) - 1;
    return juce::String (kNames[p % 12]) + juce::String (octave);
}

// The controllers the box always lists; the other control changes a clip holds, or a lane shows, follow by number.
struct ControllerChoice
{
    const char* label;
    const char* tag;      // the gutter's word
    PianoRollView::LaneControl control;
};
using Kind = MidiController::Kind;
constexpr ControllerChoice kControllerChoices[] = {
    { "Sustain (64)",     "SUS",  { Kind::Cc, 64 } },
    { "Mod wheel (1)",    "MOD",  { Kind::Cc, 1 } },
    { "Volume (7)",       "VOL",  { Kind::Cc, 7 } },
    { "Expression (11)",  "EXP",  { Kind::Cc, 11 } },
    { "Pitch bend",       "BEND", { Kind::Bend, 0 } },
    { "Channel pressure", "PRES", { Kind::Pressure, 0 } },
    { "Key pressure",     "KEY",  { Kind::KeyPressure, 0 } },
    { "Program change",   "PROG", { Kind::Program, 0 } } };
constexpr int kOtherControllerId = 99, kNumberId = 100;   // ids of the box: 1 and up the list above, kNumberId + n control change n

PianoRollView::LaneControl controlOf (const MidiController& c)
{
    return { c.kind, c.kind == Kind::Cc ? c.number : 0 };   // a lane of key pressure shows every key's
}

const ControllerChoice* usualChoice (const PianoRollView::LaneControl& control)
{
    for (const auto& c : kControllerChoices)
        if (c.control == control) return &c;
    return nullptr;
}

juce::String controllerLabel (const PianoRollView::LaneControl& control)
{
    const auto* usual = usualChoice (control);
    return usual != nullptr ? juce::String (usual->label) : "Controller " + juce::String (control.number);
}
constexpr Grid kStepGrids[] = { Grid::Quarter, Grid::Eighth, Grid::Sixteenth, Grid::ThirtySecond };

// A whole number typed in a dialog field, or -1 when it is not one (the step checks refuse -1 with their own reason).
int typedWhole (const juce::String& text)
{
    const auto t = text.trim();
    return (t.isNotEmpty() && t.length() <= 6 && t.containsOnly ("0123456789")) ? t.getIntValue() : -1;
}

// A pitch typed as a number 0-127 or a note name, or -1.
int typedPitch (const juce::String& text)
{
    const auto t = text.trim();
    if (t.isNotEmpty() && t.length() <= 3 && t.containsOnly ("0123456789"))
        return t.getIntValue() <= 127 ? t.getIntValue() : -1;
    return miditools::parsePitch (juce::var (t));
}

bool samePoint (const MidiController& a, const MidiController& b)
{
    return std::abs (a.beat - b.beat) < 1.0e-9 && a.kind == b.kind && a.number == b.number && a.value == b.value && a.channel == b.channel;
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

struct PianoRollSnapshot
{
    bool valid = false;
    bool missing = false;
    bool isMidiTrack = false;
    bool trackArmed = false;
    juce::String trackName;
    MidiClip clip;
    std::vector<MidiNote> ghostNotes;
    double rate = kFallbackRate;
    TempoMap tempo;
    Grid grid = Grid::Quarter;
    bool snapOn = true;
};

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

void PianoRollView::runToolsAction (int actionId)
{
    if (! targetRef.valid()) return;
    if (actionId != 7 && actionId != 8 && actionId != 13 && actionId != 16 && refusedByRender()) return; // 7 asks for itself, 8 and 16 only select and 13 only shows
    const auto sp = snapshotPtr();
    if (! sp->valid) return;
    followNotes (*sp);
    juce::String error;
    switch (actionId)
    {
        case 1:
            if (! editor.quantizeMidiNotes (editRef().track, editRef().clip, selectedNotes, sp->grid, 1.0, error))
                report (error);
            edited();
            break;
        case 2:
            if (! editor.quantizeMidiNotes (editRef().track, editRef().clip, selectedNotes, sp->grid, 0.5, error))
                report (error);
            edited();
            break;
        case 3:
            if (! editor.legatoMidiNotes (editRef().track, editRef().clip, selectedNotes, error))
                report (error);
            edited();
            break;
        case 4:
            if (! editor.humanizeMidiNotes (editRef().track, editRef().clip, selectedNotes, 0.05, 10, error))
                report (error);
            edited();
            break;
        case 5:
            if (! editor.transposeMidiNotes (editRef().track, editRef().clip, selectedNotes, 12, error))
                report (error);
            edited();
            break;
        case 6:
            if (! editor.transposeMidiNotes (editRef().track, editRef().clip, selectedNotes, -12, error))
                report (error);
            edited();
            break;
        case 7:
            duplicateSelectedNotes();
            break;
        case 8:
            selectAllNotes();
            break;
        case 9:
            if (! editor.quantizeMidiNotes (editRef().track, editRef().clip, selectedNotes, sp->grid, 1.0, 0.5, error))
                report (error);
            edited();
            break;
        case 10:
            if (! editor.removeOverlapsMidiNotes (editRef().track, editRef().clip, selectedNotes, error))
                report (error);
            edited();
            break;
        case 11:
            if (! editor.invertMidiNotes (editRef().track, editRef().clip, selectedNotes, error))
                report (error);
            edited();
            break;
        case 12:
            if (! editor.reverseMidiNotes (editRef().track, editRef().clip, selectedNotes, error))
                report (error);
            edited();
            break;
        case 14:
        case 15:   // a stroke is a 1/16 of a beat from note to note
            if (! editor.strumMidiNotes (editRef().track, editRef().clip, selectedNotes, 1.0 / 16.0, actionId == 14, error))
                report (error);
            edited();
            break;
        case 16:
            openSelectDialog();
            break;
        case 13:
            showGhostNotes = ! showGhostNotes;
            repaint();
            break;
        default:
            break;
    }
}

void PianoRollView::runToolsActionForTest (int actionId)
{
    runToolsAction (actionId);
}

void PianoRollView::showToolsMenu (juce::Component* target, juce::Point<int> localPoint)
{
    if (! targetRef.valid()) return;
    juce::PopupMenu menu;
    menu.addItem (1, "Quantize 100%");
    menu.addItem (2, "Quantize 50%");
    menu.addItem (9, "Quantize Swing 50%");
    menu.addSeparator();
    menu.addItem (3, "Legato (Trim & Extend)");
    menu.addItem (10, "Remove Overlaps");
    menu.addItem (4, "Humanize");
    menu.addItem (14, "Strum Down (Low Note First)");
    menu.addItem (15, "Strum Up (High Note First)");
    menu.addSeparator();
    menu.addItem (5, "Transpose +1 Oct");
    menu.addItem (6, "Transpose -1 Oct");
    menu.addItem (11, "Invert Pitch");
    menu.addItem (12, "Reverse Timing");
    menu.addSeparator();
    menu.addItem (7, "Duplicate", ! selectedNotes.empty());
    menu.addItem (8, "Select All");
    menu.addItem (16, "Select Notes By...");
    menu.addSeparator();
    menu.addItem (13, "Ghost Notes", true, showGhostNotes);

    auto opts = juce::PopupMenu::Options();
    if (target != nullptr)
        opts = opts.withTargetComponent (target);
    else
    {
        const auto sp = localPointToGlobal (localPoint);
        opts = opts.withTargetScreenArea ({ sp.x, sp.y, 1, 1 });
    }
    juce::Component::SafePointer<PianoRollView> safe (this);
    menu.showMenuAsync (opts, [safe] (int result)
    {
        if (safe == nullptr || result <= 0) return;
        safe->runToolsAction (result);
    });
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

// The controller lanes sit under the velocity lane and take their height out of the note grid; hidden, they are no height at all. Several share
// what a low window has left beside six rows of notes, but each keeps 30 pixels while two rows are left (the splitter above gives the roll more).
int PianoRollView::controllerLaneHeight() const
{
    if (! controllerLaneShown()) return 0;
    const int n = (int) lanes.size(), below = getHeight() - kToolbarHeight - kRulerHeight - kVelocityHeight;
    const int wanted = juce::jmax (below - 6 * kRowHeight, juce::jmin (n * 30, below - 2 * kRowHeight));
    return juce::jmin (n * kControllerHeight, juce::jmax (juce::jmin (kControllerHeight, getHeight()), wanted));
}

juce::Rectangle<int> PianoRollView::controllerLaneBounds (int lane) const
{
    if (lane < 0) lane = activeLane;
    const int h = controllerLaneHeight(), n = (int) lanes.size(), top = getHeight() - h;
    const int y0 = top + lane * h / n, y1 = top + (lane + 1) * h / n;
    return { kKeyWidth, y0, juce::jmax (0, getWidth() - kKeyWidth), y1 - y0 };
}

PianoRollView::LaneControl PianoRollView::laneControl (int lane) const
{
    return lanes[(size_t) (lane < 0 ? activeLane : lane)];
}

void PianoRollView::setActiveLane (int lane)
{
    if (lane == activeLane || ! juce::isPositiveAndBelow (lane, (int) lanes.size())) return;
    activeLane = lane;
    lanesChanged();
}

void PianoRollView::showController (LaneControl control)
{
    const auto found = std::find (lanes.begin(), lanes.end(), control);
    if (found != lanes.end()) activeLane = (int) (found - lanes.begin());
    else lanes[(size_t) activeLane] = control;
    lanesChanged();
}

// A new lane under the others: the first of the usual controllers that none shows, those the clip holds before the rest.
void PianoRollView::addLane()
{
    if ((int) lanes.size() >= kMaxLanes) return;
    const auto sp = snapshotPtr();
    const auto isNew = [this] (const LaneControl& c) { return std::find (lanes.begin(), lanes.end(), c) == lanes.end(); };
    std::optional<LaneControl> next;
    if (sp->valid)
        for (const auto& c : sp->clip.controllers)
            if (! next && isNew (controlOf (c))) next = controlOf (c);
    for (const auto& c : kControllerChoices)
        if (! next && isNew (c.control)) next = c.control;
    if (! next) return;
    lanes.push_back (*next);
    activeLane = (int) lanes.size() - 1;
    lanesChanged();
}

void PianoRollView::removeLane()
{
    if (lanes.size() < 2) return;
    lanes.erase (lanes.begin() + activeLane);   // the lane only: its points stay in the clip
    activeLane = juce::jmin (activeLane, (int) lanes.size() - 1);
    lanesChanged();
}

void PianoRollView::lanesChanged()
{
    selectedControllers.clear();   // the keys act on the active lane's points alone
    const auto sp = snapshotPtr();
    updateControllerBox (sp->valid ? &sp->clip : nullptr);
    resized();
    repaint();
}

void PianoRollView::updateControllerBox (const MidiClip* clip)
{
    std::vector<int> numbers;
    const auto add = [&numbers] (const LaneControl& c)
    {
        if (c.kind == Kind::Cc && usualChoice (c) == nullptr && std::find (numbers.begin(), numbers.end(), c.number) == numbers.end()) numbers.push_back (c.number);
    };
    for (const auto& l : lanes) add (l);
    if (clip != nullptr)
        for (const auto& c : clip->controllers) add (controlOf (c));
    std::sort (numbers.begin(), numbers.end());
    if (controllerBox.getNumItems() == 0 || numbers != boxNumbers)
    {
        boxNumbers = numbers;
        controllerBox.clear (juce::dontSendNotification);
        for (int i = 0; i < juce::numElementsInArray (kControllerChoices); ++i) controllerBox.addItem (kControllerChoices[i].label, i + 1);
        for (const int n : numbers) controllerBox.addItem (controllerLabel ({ Kind::Cc, n }), kNumberId + n);
        controllerBox.addItem ("Other controller...", kOtherControllerId);
    }
    const auto control = laneControl();
    const auto* usual = usualChoice (control);
    controllerBox.setSelectedId (usual != nullptr ? (int) (usual - kControllerChoices) + 1 : kNumberId + control.number, juce::dontSendNotification);
    moreLanesButton.setEnabled ((int) lanes.size() < kMaxLanes);
    fewerLanesButton.setEnabled (lanes.size() > 1);
}

void PianoRollView::controllerBoxChanged()
{
    const int id = controllerBox.getSelectedId();
    if (id == kOtherControllerId)
    {
        const auto show = [this] (int number)
        {
            if (number >= 0 && number < 120) showController ({ Kind::Cc, number });
            else
            {
                if (number != -1) report ("A control change's number is 0 to 119.");
                lanesChanged();   // the box goes back to what the lane shows
            }
        };
        if (chooseControllerNumber) { show (chooseControllerNumber()); return; }
        auto* box = new juce::AlertWindow ("Other controller", "The number of the control change to show, 0 to 119.", juce::MessageBoxIconType::NoIcon);
        box->addTextEditor ("number", "74");
        box->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        box->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        box->enterModalState (true, juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<PianoRollView> (this), show, box] (int result)
        {
            if (safe == nullptr) return;
            const int typed = typedWhole (box->getTextEditorContents ("number"));
            show (result != 1 ? -1 : typed < 0 ? 128 : typed);
        }), true);
        return;
    }
    if (id >= kNumberId) showController ({ Kind::Cc, id - kNumberId });
    else if (id >= 1) showController (kControllerChoices[id - 1].control);
}

// The leftmost control of the toolbar's right-hand group: the title stops before it.
int PianoRollView::toolbarLeftEdge() const
{
    int left = juce::jmin (scaleButton.getX(), juce::jmin (stepsButton.getX(), ctrlButton.getX()));
    if (controllerBox.isVisible())
        left = juce::jmin (left, fewerLanesButton.getX());
    return left;
}

bool PianoRollView::isShownController (const MidiController& c, int lane) const
{
    return controlOf (c) == laneControl (lane);
}

// A controller value as a height in its lane: 0 at the bottom and 127 at the top, a pitch bend 0 at the middle.
int PianoRollView::ctrlValueToY (int value, int lane) const
{
    const auto r = controllerLaneBounds (lane);
    const double usable = juce::jmax (1, r.getHeight() - 12);
    if (laneControl (lane).kind == Kind::Bend)
        return juce::roundToInt ((double) r.getCentreY() - (double) juce::jlimit (-8192, 8191, value) / 8192.0 * usable / 2.0);
    return r.getBottom() - 4 - juce::roundToInt ((double) juce::jlimit (0, 127, value) / 127.0 * usable);
}

int PianoRollView::yToCtrlValue (int y) const
{
    const auto r = controllerLaneBounds();
    const double usable = juce::jmax (1, r.getHeight() - 12);
    if (laneControl().kind == Kind::Bend)
        return juce::jlimit (-8192, 8191, juce::roundToInt ((double) (r.getCentreY() - y) / (usable / 2.0) * 8192.0));
    return juce::jlimit (0, 127, juce::roundToInt ((double) (r.getBottom() - 4 - y) / usable * 127.0));
}

// The nearest point of the shown controller within a few pixels of `p`, or -1.
int PianoRollView::controllerIndexAt (const PianoRollSnapshot& s, juce::Point<int> p) const
{
    int best = -1;
    int bestD2 = 7 * 7 + 1;
    for (int i = 0; i < (int) s.clip.controllers.size(); ++i)
    {
        const auto& c = s.clip.controllers[(size_t) i];
        if (! isShownController (c)) continue;
        const int dx = juce::roundToInt (beatToX (c.beat)) - p.x;
        const int dy = ctrlValueToY (c.value) - p.y;
        const int d2 = dx * dx + dy * dy;
        if (d2 < bestD2) { bestD2 = d2; best = i; }
    }
    return best;
}

juce::Point<int> PianoRollView::controllerPointCentreForTest (int controllerIndex) const
{
    const auto sp = snapshotPtr();
    if (! sp->valid || ! juce::isPositiveAndBelow (controllerIndex, (int) sp->clip.controllers.size()))
        return {};
    const auto& c = sp->clip.controllers[(size_t) controllerIndex];
    return { juce::roundToInt (beatToX (c.beat)), ctrlValueToY (c.value) };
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

void PianoRollView::paint (juce::Graphics& g)
{
    const auto sp = snapshotPtr();
    const auto& s = *sp;
    const auto bounds = getLocalBounds();

    g.fillAll (colours::background);

    // Top toolbar
    const auto tb = toolbarBounds();
    ui::hw::fillMetal (g, tb.toFloat(), colours::panel);
    g.setColour (colours::brown.withAlpha (0.6f));
    g.fillRect (0, tb.getBottom() - 1, getWidth(), 1);

    const auto title = s.valid ? (s.trackName + "  \xe2\x80\x94  " + s.clip.name) : juce::String ("Piano Roll");
    const int titleW = juce::jmax (0, toolbarLeftEdge() - 18);
    if (titleW > 0)
        ui::hw::drawLabel (g, title, { 10, 0, titleW, kToolbarHeight },
                           juce::Justification::centredLeft, s.valid ? colours::text : colours::dim, 11.0f);

    const auto ruler = rulerBounds();
    const auto kb = keyboardBounds();
    const auto grid = noteGridBounds();
    const auto vel = velocityLaneBounds();

    // Left corner above piano keys
    ui::hw::fillMetal (g, juce::Rectangle<float> (0.0f, (float) kToolbarHeight, (float) kKeyWidth, (float) kRulerHeight),
                       colours::background);
    ui::hw::drawLabel (g, "PITCH", { 4, kToolbarHeight, kKeyWidth - 8, kRulerHeight }, juce::Justification::centred, colours::dim, 9.0f);

    // Beat ruler
    g.setColour (colours::background);
    g.fillRect (ruler);
    g.setColour (colours::brown.withAlpha (0.6f));
    g.fillRect (ruler.getX(), ruler.getBottom() - 1, ruler.getWidth(), 1);

    const auto& activeScale = kScales[juce::jlimit (0, kNumScales - 1, activeScaleIndex)];

    // Note grid background & rows
    g.setColour (colours::glass);
    g.fillRect (grid);
    if (grid.getHeight() > 0 && grid.getWidth() > 0)
    {
        g.saveState();
        g.reduceClipRegion (grid);

        for (int p = 127; p >= 0; --p)
        {
            const int y = pitchToY (p);
            if (y + kRowHeight < grid.getY() || y > grid.getBottom())
                continue;
            const bool black = isBlackKey (p);
            g.setColour (black ? colours::panel.interpolatedWith (colours::background, 0.5f) : colours::glass);
            g.fillRect (grid.getX(), y, grid.getWidth(), kRowHeight);
            if (activeScaleIndex > 0)
            {
                const int pc = ((p % 12) + 12) % 12;
                if (pc == activeScale.root)
                {
                    g.setColour (colours::highlight.withAlpha (0.07f));
                    g.fillRect (grid.getX(), y, grid.getWidth(), kRowHeight);
                }
                else if ((activeScale.mask & (1u << pc)) != 0u)
                {
                    g.setColour (colours::accent.withAlpha (0.045f));
                    g.fillRect (grid.getX(), y, grid.getWidth(), kRowHeight);
                }
                else
                {
                    g.setColour (colours::panelEdge.withAlpha (0.55f));
                    g.fillRect (grid.getX(), y, grid.getWidth(), kRowHeight);
                }
            }
            g.setColour ((p % 12 == 0) ? colours::panelEdge.withAlpha (0.85f) : colours::glassGrid.withAlpha (0.45f));
            g.drawHorizontalLine (y + kRowHeight - 1, (float) grid.getX(), (float) grid.getRight());
        }

        // Shade area past clip end
        const int clipEndX = juce::roundToInt (beatToX (clipBeats (s)));
        if (clipEndX < grid.getRight())
        {
            const int sx = juce::jmax (grid.getX(), clipEndX);
            g.setColour (colours::panelEdge.withAlpha (0.35f));
            g.fillRect (sx, grid.getY(), grid.getRight() - sx, grid.getHeight());
        }
        if (s.valid)
        {
            g.setColour (colours::highlight.withAlpha (0.85f));
            g.fillRect (clipEndX - 1, grid.getY(), 2, grid.getHeight());
        }

        // Grid lines
        const double step = juce::jmax (0.125, s.tempo.gridBeats (s.grid, s.tempo.samplesToBeats ((double) s.clip.start)));
        double drawStep = step;
        while (drawStep * pxPerBeat < 8.0)
            drawStep *= 2.0;
        // the map's bars, from the clip's start: the lines are the clip-relative beats of the absolute grid lines
        const double clipStartBeat = s.tempo.samplesToBeats ((double) s.clip.start);
        const double startBeat = juce::jmax (0.0, scrollBeats);
        const double endBeat = xToBeat (grid.getRight());
        for (const auto& line : s.tempo.gridLines (clipStartBeat + startBeat, clipStartBeat + endBeat + drawStep, drawStep))
        {
            const double b = line.beat - clipStartBeat;
            const int x = juce::roundToInt (beatToX (b));
            if (x < grid.getX() || x > grid.getRight()) continue;
            const bool isBar = line.isBar;
            const bool isBeat = std::abs (b - std::round (b)) < 1.0e-6;
            g.setColour (colours::dim.withAlpha (isBar ? 0.42f : isBeat ? 0.24f : 0.11f));
            g.drawVerticalLine (x, (float) grid.getY(), (float) grid.getBottom());
        }

        // Ghost notes from other MIDI tracks
        if (s.valid && showGhostNotes)
        {
            for (const auto& gn : s.ghostNotes)
            {
                const auto nr = noteRect (gn);
                if (nr.getRight() < grid.getX() || nr.getX() > grid.getRight()
                    || nr.getBottom() < grid.getY() || nr.getY() > grid.getBottom())
                    continue;
                g.setColour (colours::dim.withAlpha (0.14f));
                g.fillRoundedRectangle (nr.toFloat(), 2.0f);
                g.setColour (colours::dim.withAlpha (0.35f));
                g.drawRoundedRectangle (nr.toFloat().reduced (0.5f), 2.0f, 1.0f);
            }
        }

        // Notes
        if (s.valid)
        {
            for (int i = 0; i < (int) s.clip.notes.size(); ++i)
            {
                const auto& note = s.clip.notes[(size_t) i];
                const auto nr = noteRect (note);
                if (nr.getRight() < grid.getX() || nr.getX() > grid.getRight()
                    || nr.getBottom() < grid.getY() || nr.getY() > grid.getBottom())
                    continue;
                const bool sel = isSelected (i);
                const float velAlpha = 0.55f + 0.45f * ((float) juce::jlimit (1, 127, note.velocity) / 127.0f);
                const auto fill = (sel ? colours::pink : colours::mauve).withAlpha (velAlpha);
                g.setColour (fill);
                g.fillRoundedRectangle (nr.toFloat(), 2.5f);
                g.setColour (sel ? colours::highlight : colours::accent);
                g.drawRoundedRectangle (nr.toFloat().reduced (0.5f), 2.5f, sel ? 1.5f : 1.0f);
                if (nr.getWidth() >= 30)
                {
                    g.setFont (ui::labelFont (8.5f));
                    g.setColour (colours::lampInk);
                    g.drawText (pitchName (note.pitch), nr.reduced (3, 0), juce::Justification::centredLeft, false);
                }
            }
        }

        // Marquee selection rectangle
        if (mode == Mode::marquee && ! marqueeRect.isEmpty())
        {
            const auto mr = marqueeRect.toFloat();
            g.setColour (colours::highlight.withAlpha (0.14f));
            g.fillRect (mr);
            g.setColour (colours::highlight.withAlpha (0.8f));
            g.drawRect (mr, 1.0f);
        }
        g.restoreState();
    }

    // Ruler markings
    if (ruler.getWidth() > 0)
    {
        g.saveState();
        g.reduceClipRegion (ruler);
        const double clipStartBeat = s.tempo.samplesToBeats ((double) s.clip.start);
        const double startBeat = juce::jmax (0.0, scrollBeats);
        const double endBeat = xToBeat (ruler.getRight());
        g.setFont (ui::labelFont (9.5f));
        for (const auto& line : s.tempo.gridLines (clipStartBeat + startBeat, clipStartBeat + endBeat + 1.0, 1.0))
        {
            const double b = line.beat - clipStartBeat;
            const int x = juce::roundToInt (beatToX (b));
            if (x < ruler.getX() || x > ruler.getRight()) continue;
            const bool isBar = line.isBar;
            g.setColour (colours::dim.withAlpha (isBar ? 0.85f : 0.4f));
            g.drawVerticalLine (x, (float) (ruler.getBottom() - (isBar ? 12 : 6)), (float) ruler.getBottom());
            if (isBar)
                g.drawText (juce::String (line.bar), x + 3, ruler.getY() + 2, 36, ruler.getHeight() - 4, juce::Justification::centredLeft);
            else if (pxPerBeat >= 32.0)
                g.drawText (juce::String (line.beatInBar), x + 3, ruler.getY() + 4, 24, ruler.getHeight() - 6, juce::Justification::centredLeft);
        }
        if (s.valid)
        {
            const int clipEndX = juce::roundToInt (beatToX (clipBeats (s)));
            g.setColour (colours::highlight);
            g.fillRect (clipEndX - 1, ruler.getY(), 2, ruler.getHeight());
        }
        g.restoreState();
    }

    // Piano keyboard on left
    if (kb.getHeight() > 0)
    {
        g.saveState();
        g.reduceClipRegion (kb);
        g.setColour (colours::panel);
        g.fillRect (kb);
        for (int p = 127; p >= 0; --p)
        {
            const int y = pitchToY (p);
            if (y + kRowHeight < kb.getY() || y > kb.getBottom())
                continue;
            const bool black = isBlackKey (p);
            const bool active = (previewPitch == p);
            const auto keyColour = active ? colours::pink : (black ? colours::brown : colours::glass);
            g.setColour (keyColour);
            g.fillRect (kb.getX(), y, kb.getWidth() - 1, kRowHeight - 1);
            if (black && ! active)
            {
                g.setColour (colours::glass);
                g.fillRect (kb.getRight() - 16, y, 15, kRowHeight - 1);
            }
            g.setColour (colours::panelEdge);
            g.drawHorizontalLine (y + kRowHeight - 1, (float) kb.getX(), (float) kb.getRight());
            if (p % 12 == 0)
            {
                g.setFont (ui::labelFont (8.5f));
                g.setColour (active ? colours::lampInk : colours::text);
                g.drawText (pitchName (p), kb.getX() + 3, y, kb.getWidth() - 6, kRowHeight, juce::Justification::centredLeft);
            }
            if (activeScaleIndex > 0 && (((p % 12) + 12) % 12) == activeScale.root)
            {
                g.setColour (active ? colours::lampInk : colours::highlight.withAlpha (0.85f));
                g.fillEllipse ((float) (kb.getRight() - 10), (float) y + (float) kRowHeight * 0.5f - 2.5f, 5.0f, 5.0f);
            }
        }
        g.setColour (colours::brown.withAlpha (0.7f));
        g.fillRect (kb.getRight() - 1, kb.getY(), 1, kb.getHeight());
        g.restoreState();
    }

    // Velocity lane gutter & graph
    const int velTop = vel.getY();
    ui::hw::fillMetal (g, juce::Rectangle<float> (0.0f, (float) velTop, (float) kKeyWidth, (float) vel.getHeight()),
                       colours::background);
    ui::hw::drawLabel (g, "VEL", { 4, velTop, kKeyWidth - 8, vel.getHeight() }, juce::Justification::centred, colours::dim, 9.5f);
    g.setColour (colours::panelEdge);
    g.fillRect (0, velTop, bounds.getWidth(), 1);

    g.setColour (colours::glass);
    g.fillRect (vel);
    if (vel.getWidth() > 0 && vel.getHeight() > 0)
    {
        g.saveState();
        g.reduceClipRegion (vel);
        g.setColour (colours::glassGrid.withAlpha (0.5f));
        g.drawHorizontalLine (velToY (64), (float) vel.getX(), (float) vel.getRight());
        g.drawHorizontalLine (velToY (127), (float) vel.getX(), (float) vel.getRight());

        if (s.valid)
        {
            for (int i = 0; i < (int) s.clip.notes.size(); ++i)
            {
                const auto& note = s.clip.notes[(size_t) i];
                const int cx = juce::roundToInt (beatToX (note.startBeat));
                if (cx < vel.getX() - 8 || cx > vel.getRight() + 8)
                    continue;
                const int vy = velToY (note.velocity);
                const bool sel = isSelected (i);
                const auto c = sel ? colours::highlight : colours::accent;
                g.setColour (c.withAlpha (0.85f));
                g.drawVerticalLine (cx, (float) vy, (float) (vel.getBottom() - 4));
                g.fillRect (cx - 1, vy, 3, juce::jmax (2, vel.getBottom() - 4 - vy));
                g.setColour (c);
                g.fillEllipse ((float) cx - 4.0f, (float) vy - 4.0f, 8.0f, 8.0f);
                if (sel)
                {
                    g.setColour (colours::text);
                    g.drawEllipse ((float) cx - 4.0f, (float) vy - 4.0f, 8.0f, 8.0f, 1.0f);
                }
            }
        }
        if (mode == Mode::velocity)
        {
            const auto badge = juce::Rectangle<int> (vel.getRight() - 62, vel.getY() + 4, 56, 16);
            g.setColour (colours::glass.withAlpha (0.9f));
            g.fillRoundedRectangle (badge.toFloat(), 3.0f);
            g.setColour (colours::highlight.withAlpha (0.85f));
            g.drawRoundedRectangle (badge.toFloat(), 3.0f, 1.0f);
            g.setFont (ui::lcdFont (9.5f));
            g.setColour (colours::text);
            g.drawText ("VEL " + juce::String (lastVel), badge, juce::Justification::centred);
        }
        g.restoreState();
    }

    for (int lane = 0; controllerLaneShown() && lane < (int) lanes.size(); ++lane)
        paintControllerLane (g, s, lane);

    // Playhead across ruler, grid, and velocity lane (and the controller lane, when it is shown)
    const int phBottom = controllerLaneHeight() > 0 ? getHeight() : vel.getBottom();
    if (s.valid && s.tempo.sampleRate > 0.0)
    {
        const double phBeat = s.tempo.samplesToBeats (playhead) - s.tempo.samplesToBeats ((double) s.clip.start);
        if (phBeat >= 0.0)
        {
            const float phX = (float) beatToX (phBeat);
            if (phX >= (float) grid.getX() && phX <= (float) grid.getRight())
            {
                g.saveState();
                g.reduceClipRegion (juce::Rectangle<int> (grid.getX(), ruler.getY(), grid.getWidth(), phBottom - ruler.getY()));
                g.setColour (colours::text.withAlpha (0.85f));
                g.fillRect (phX - 0.75f, (float) ruler.getY(), 1.5f, (float) (phBottom - ruler.getY()));
                juce::Path cap;
                cap.addTriangle (phX - 4.5f, (float) ruler.getY(),
                                 phX + 4.5f, (float) ruler.getY(),
                                 phX, (float) (ruler.getY() + 7));
                g.fillPath (cap);
                g.restoreState();
            }
        }
    }
}

// One controller lane: its points as stems from the baseline (a pitch bend's is the centre, 0). The active lane's word is lit when there are several.
void PianoRollView::paintControllerLane (juce::Graphics& g, const PianoRollSnapshot& s, int lane)
{
    const auto ctl = controllerLaneBounds (lane);
    if (ctl.getHeight() <= 0) return;
    const auto control = laneControl (lane);
    const auto* usual = usualChoice (control);
    const bool isBend = control.kind == Kind::Bend, isActive = lane == activeLane;
    ui::hw::fillMetal (g, juce::Rectangle<float> (0.0f, (float) ctl.getY(), (float) kKeyWidth, (float) ctl.getHeight()),
                       colours::background);
    ui::hw::drawLabel (g, usual != nullptr ? juce::String (usual->tag) : "CC" + juce::String (control.number), { 4, ctl.getY(), kKeyWidth - 8, ctl.getHeight() }, juce::Justification::centred, isActive && lanes.size() > 1 ? colours::highlight : colours::dim, 9.5f);
    g.setColour (colours::panelEdge);
    g.fillRect (0, ctl.getY(), getWidth(), 1);

    g.setColour (colours::glass);
    g.fillRect (ctl);
    g.saveState();
    g.reduceClipRegion (ctl);
    const int baseline = ctrlValueToY (0, lane);
    g.setColour (colours::glassGrid.withAlpha (0.5f));
    g.drawHorizontalLine (ctrlValueToY (isBend ? 0 : 127, lane), (float) ctl.getX(), (float) ctl.getRight());
    g.drawHorizontalLine (baseline, (float) ctl.getX(), (float) ctl.getRight());
    if (s.valid)
    {
        if (isActive && mode == Mode::controllerRange && ! marqueeRect.isEmpty())
        {
            g.setColour (colours::highlight.withAlpha (0.14f));
            g.fillRect (marqueeRect);
            g.setColour (colours::highlight.withAlpha (0.8f));
            g.drawRect (marqueeRect, 1);
        }
        for (const auto& c : s.clip.controllers)
        {
            if (! isShownController (c, lane)) continue;
            const int cx = juce::roundToInt (beatToX (c.beat));
            if (cx < ctl.getX() - 8 || cx > ctl.getRight() + 8)
                continue;
            const int vy = ctrlValueToY (c.value, lane);
            const bool sel = isControllerSelected (c);
            const auto colour = sel ? colours::highlight : colours::accent;
            g.setColour (colour.withAlpha (0.85f));
            g.fillRect (cx - 1, juce::jmin (baseline, vy), 3, juce::jmax (2, std::abs (vy - baseline)));
            g.setColour (colour);
            g.fillEllipse ((float) cx - 3.5f, (float) vy - 3.5f, 7.0f, 7.0f);
            if (sel)
            {
                g.setColour (colours::text);
                g.drawEllipse ((float) cx - 4.0f, (float) vy - 4.0f, 8.0f, 8.0f, 1.0f);
            }
        }
    }
    g.restoreState();
}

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

// A press in the controller lane: on a point it selects it and starts a move (Alt or right-click deletes it instead); on empty space it adds a
// point at the snapped beat, its value from the height. Each action is one undo step. With Shift it only selects: on a point it adds it or takes
// it away, on empty space it starts a range.
void PianoRollView::controllerPress (const PianoRollSnapshot& s, const juce::MouseEvent& e)
{
    const auto p = e.getPosition();
    const int hit = controllerIndexAt (s, p);
    if (e.mods.isPopupMenu() || e.mods.isAltDown())
    {
        if (hit < 0) return;
        auto list = s.clip.controllers;
        list.erase (list.begin() + hit);
        setControllerList (list, "Delete MIDI controller");
        return;
    }
    if (e.mods.isShiftDown())
    {
        auto points = selectedControllers;
        if (hit < 0)
        {
            mode = Mode::controllerRange;
            marqueeOrigin = p;
            rangeInitialSelection = std::move (points);
            return;
        }
        const auto& point = s.clip.controllers[(size_t) hit];
        if (isControllerSelected (point))
            points.erase (std::remove_if (points.begin(), points.end(), [&] (const MidiController& c) { return samePoint (c, point); }), points.end());
        else
            points.push_back (point);
        selectControllers (std::move (points));
        return;
    }
    if (hit >= 0)
    {
        selectControllers ({ s.clip.controllers[(size_t) hit] });
        dragController = hit;
        controllerOrig = s.clip.controllers;
        beginDrag (Mode::controllerPoint, "Move MIDI controller");
        return;
    }
    const double step = juce::jmax (0.125, s.tempo.gridBeats (s.grid, s.tempo.samplesToBeats ((double) s.clip.start)));
    double beat = juce::jmin (1.0e7, juce::jmax (0.0, xToBeat (p.x)));
    if (s.snapOn)
        beat = juce::jmax (0.0, std::floor (beat / step + 0.5 + TempoMap::kGridEps) * step);
    const auto control = laneControl();
    MidiController c;
    c.beat = beat;
    c.kind = control.kind;
    c.number = control.number;
    if (c.kind == Kind::KeyPressure)
    {
        if (! selectedNotes.empty() && juce::isPositiveAndBelow (selectedNotes.front(), (int) s.clip.notes.size()))
            lastKey = s.clip.notes[(size_t) selectedNotes.front()].pitch;
        if (lastKey < 0) { report ("Key pressure is for one key: select a note of that key first."); return; }
        c.number = lastKey;
    }
    c.value = yToCtrlValue (p.y);
    c.channel = 1;
    auto list = s.clip.controllers;
    list.push_back (c);
    if (setControllerList (list, "Add MIDI controller"))
        selectControllers ({ c });
}

// Every edit of the lane goes through here.
bool PianoRollView::setControllerList (const std::vector<MidiController>& list, const juce::String& label)
{
    if (refusedByRender()) return false;
    juce::String error;
    const bool ok = editor.setMidiControllers (editRef().track, editRef().clip, list, label, error);
    if (! ok) report (error);
    edited();
    return ok;
}

bool PianoRollView::isControllerSelected (const MidiController& c) const
{
    return std::any_of (selectedControllers.begin(), selectedControllers.end(), [&] (const MidiController& s) { return samePoint (s, c); });
}

void PianoRollView::selectControllers (std::vector<MidiController> points)
{
    selectedControllers = std::move (points);
    if (! selectedControllers.empty()) selectedNotes.clear();
    repaint();
}

void PianoRollView::removeSelectedControllers (const juce::String& verb)
{
    const auto sp = snapshotPtr();
    if (! sp->valid) return;
    auto list = sp->clip.controllers;
    list.erase (std::remove_if (list.begin(), list.end(), [this] (const MidiController& c) { return isControllerSelected (c); }), list.end());
    setControllerList (list, verb + (selectedControllers.size() == 1 ? " MIDI controller" : " MIDI controllers"));
}

void PianoRollView::copySelectedControllers()
{
    if (selectedControllers.empty()) return;
    copiedControllers = selectedControllers;
    double first = std::numeric_limits<double>::max();
    for (const auto& c : copiedControllers) first = juce::jmin (first, c.beat);
    for (auto& c : copiedControllers) c.beat -= first;
    copiedNotes.clear();
}

// The copied points where notes are pasted. A point past the clip's end would never play, so it is left out; one that is there already at a
// pasted point's beat gives way to it, because only the later of the two would be heard.
void PianoRollView::pasteControllers()
{
    const auto sp = snapshotPtr();
    if (! sp->valid || copiedControllers.empty() || refusedByRender()) return;
    if (! controllerLaneShown() || ! isShownController (copiedControllers.front()))
    {
        report ("The copied points are for " + controllerLabel (controlOf (copiedControllers.front())) + ": show that controller in the CTRL lane to paste them.");
        return;
    }
    const double from = pasteBeat (*sp), end = clipBeats (*sp);
    auto list = sp->clip.controllers;
    std::vector<MidiController> pasted;
    for (auto c : copiedControllers)
    {
        c.beat += from;
        if (c.beat >= end - 1.0e-9) continue;
        list.erase (std::remove_if (list.begin(), list.end(), [&] (const MidiController& o)
                                    { return std::abs (o.beat - c.beat) < 1.0e-9 && o.kind == c.kind && o.number == c.number && o.channel == c.channel; }), list.end());
        pasted.push_back (c);
    }
    list.insert (list.end(), pasted.begin(), pasted.end());
    if (setControllerList (list, pasted.size() == 1 ? "Paste MIDI controller" : "Paste MIDI controllers"))
        selectControllers (std::move (pasted));
}

// An edit takes the session lock, which a render holds to its end (as ArrangeView::refusedByRender).
bool PianoRollView::refusedByRender()
{
    if (editsHeld && editsHeld()) return true;   // the overlay says why
    if (! session.renderRunning()) return false;
    report ("A render is running: wait for it or cancel it first.");
    return true;
}

void PianoRollView::fillGrid (StepGrid& grid, const StepDialog& d)
{
    grid.setLane (0, d.pitch, d.pattern);
    for (int r = 0; r < juce::jmin ((int) d.rows.size(), StepGrid::kRows - 1); ++r)
        grid.setLane (r + 1, d.rows[(size_t) r].pitch, d.rows[(size_t) r].pattern);
}

void PianoRollView::readGrid (const StepGrid& grid, StepDialog& d)
{
    d.pitch = grid.pitchText (0);
    d.pattern = grid.patternText (0);
    d.rows.clear();
    for (int r = 1; r < StepGrid::kRows; ++r)
        if (grid.hasHits (r)) d.rows.push_back ({ grid.pitchText (r), grid.patternText (r) });
}

// The Steps dialog: the test seam answers it when set; otherwise a modal box asks, and OK writes the notes.
void PianoRollView::openStepDialog()
{
    if (! targetRef.valid() || stepDialogOpen) return;
    const auto sp = snapshotPtr();
    if (! sp->valid) return;
    StepDialog d;
    if (chooseSteps)
    {
        if (chooseSteps (d))
            applySteps (d);
        return;
    }
    stepDialogOpen = true;
    auto* box = new juce::AlertWindow ("Steps", "Click a step for a hit, again for an accent, again for a rest; drag to fill. The notes are one undo step.",
                                       juce::MessageBoxIconType::NoIcon);
    auto grid = std::make_shared<StepGrid>();   // the box does not own it: the callback below does
    fillGrid (*grid, d);
    box->addCustomComponent (grid.get());
    static constexpr int kStepCounts[] = { 8, 12, 16, 24, 32, 48, 64 };
    juce::StringArray counts;
    for (const int n : kStepCounts) counts.add (juce::String (n));
    box->addComboBox ("steps", counts, "Steps");
    auto* count = box->getComboBoxComponent ("steps");
    count->setSelectedItemIndex (2, juce::dontSendNotification);
    count->onChange = [grid = grid.get(), count] { grid->setSteps (kStepCounts[juce::jlimit (0, juce::numElementsInArray (kStepCounts) - 1, count->getSelectedItemIndex())]); };
    box->addComboBox ("grid", { "1/4", "1/8", "1/16", "1/32" }, "Step");
    box->getComboBoxComponent ("grid")->setSelectedItemIndex (d.gridIndex, juce::dontSendNotification);
    box->addTextEditor ("repeat", d.repeat, "Repeat");
    box->addTextEditor ("velocity", d.velocity, "Velocity");
    box->addTextEditor ("accent", d.accentVelocity, "Accent velocity");
    box->addTextEditor ("gate", d.gate, "Gate (share of a step)");
    box->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    box->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    juce::Component::SafePointer<PianoRollView> safe (this);
    box->enterModalState (true, juce::ModalCallbackFunction::create ([safe, box, grid] (int result)
    {
        if (safe == nullptr) return;
        safe->stepDialogOpen = false;
        if (result != 1) return;
        StepDialog answer;
        readGrid (*grid, answer);
        answer.gridIndex = box->getComboBoxComponent ("grid")->getSelectedItemIndex();
        answer.repeat = box->getTextEditorContents ("repeat");
        answer.velocity = box->getTextEditorContents ("velocity");
        answer.accentVelocity = box->getTextEditorContents ("accent");
        answer.gate = box->getTextEditorContents ("gate");
        safe->applySteps (answer);
    }), true);
}

void PianoRollView::openSelectDialog()
{
    SelectDialog d;
    if (chooseSelection)
    {
        if (chooseSelection (d)) applySelection (d);
        return;
    }
    auto* box = new juce::AlertWindow ("Select notes by", "Every field that is filled in must hold; an empty one is no condition. The tools then act on the selected notes.",
                                       juce::MessageBoxIconType::NoIcon);
    struct Field { const char* id; const char* label; juce::String SelectDialog::* value; };
    static const Field fields[] = { { "pitch_min", "Lowest pitch (C3 or 48)", &SelectDialog::pitchMin }, { "pitch_max", "Highest pitch", &SelectDialog::pitchMax },
                                    { "velocity_min", "Lowest velocity (1-127)", &SelectDialog::velocityMin }, { "velocity_max", "Highest velocity", &SelectDialog::velocityMax },
                                    { "channel", "Channel (1-16)", &SelectDialog::channel }, { "start_min", "Starts at beat, or later (0 is the clip's start)", &SelectDialog::startMin },
                                    { "start_max", "Starts before beat", &SelectDialog::startMax } };
    for (const auto& f : fields) box->addTextEditor (f.id, {}, f.label);
    box->addButton ("Select", 1, juce::KeyPress (juce::KeyPress::returnKey));
    box->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    box->enterModalState (true, juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<PianoRollView> (this), box] (int result)
    {
        if (safe == nullptr || result != 1) return;
        SelectDialog answer;
        for (const auto& f : fields) answer.*f.value = box->getTextEditorContents (f.id);
        safe->applySelection (answer);
    }), true);
}

// The notes that meet every condition become the selection (miditools::select, which transform_notes uses). A field that cannot be read, or no
// note that matches, says so and leaves the selection as it was.
void PianoRollView::applySelection (const SelectDialog& d)
{
    const auto sp = snapshotPtr();
    if (! sp->valid) return;
    miditools::Selection sel;
    juce::String bad;
    const auto whole = [&bad] (const juce::String& text, const char* what, int lo, int hi, int& out)
    {
        if (text.trim().isEmpty()) return;
        const int n = typedWhole (text);
        if (n < lo || n > hi) bad = juce::String (what) + " must be a whole number from " + juce::String (lo) + " to " + juce::String (hi) + ".";
        else out = n;
    };
    const auto pitch = [&bad] (const juce::String& text, int& out)
    {
        if (text.trim().isEmpty()) return;
        const int n = typedPitch (text);
        if (n < 0) bad = "A pitch must be a number 0-127 or a note name like \"C2\". 60 is C4.";
        else out = n;
    };
    const auto beat = [&bad] (const juce::String& text, double& out)
    {
        const auto t = text.trim();
        if (t.isEmpty()) return;
        if (t.length() > 12 || ! t.containsOnly ("0123456789.") || ! t.containsAnyOf ("0123456789") || t.indexOfChar ('.') != t.lastIndexOfChar ('.')) bad = "A beat must be a number, 0 or more.";
        else out = t.getDoubleValue();
    };
    pitch (d.pitchMin, sel.pitchMin);
    pitch (d.pitchMax, sel.pitchMax);
    whole (d.velocityMin, "A velocity", 1, 127, sel.velocityMin);
    whole (d.velocityMax, "A velocity", 1, 127, sel.velocityMax);
    whole (d.channel, "The channel", 1, 16, sel.channel);
    beat (d.startMin, sel.startMin);
    beat (d.startMax, sel.startMax);
    if (bad.isEmpty() && (sel.pitchMin > sel.pitchMax || sel.velocityMin > sel.velocityMax || sel.startMin >= sel.startMax)) bad = "The lowest must be below the highest.";
    const auto found = bad.isEmpty() ? miditools::select (sp->clip, sel) : std::vector<int> {};
    if (bad.isEmpty() && found.empty()) bad = "No note matches, so the selection is as it was.";
    if (bad.isNotEmpty()) { report (bad); return; }
    selectNotes (found);
    repaint();
}

// The pattern becomes notes at the grid's step from the start: the first selected note's start, else the playhead when it is inside the
// clip, else 0. Refusals are shown and change nothing.
void PianoRollView::applySteps (const StepDialog& d)
{
    if (! targetRef.valid() || refusedByRender()) return;
    const auto sp = snapshotPtr();
    if (! sp->valid) return;

    std::vector<miditools::StepLane> stepLanes;
    const auto addLaneOf = [&stepLanes] (const juce::String& pitchText, const juce::String& pattern)
    {
        miditools::StepLane lane;
        lane.pitch = typedPitch (pitchText);
        lane.pattern = pattern;
        stepLanes.push_back (lane);
        return lane.pitch >= 0;
    };
    bool pitchesOk = addLaneOf (d.pitch, d.pattern);
    for (const auto& row : d.rows) pitchesOk = addLaneOf (row.pitch, row.pattern) && pitchesOk;
    if (! pitchesOk)
    {
        report ("'pitch' must be a number 0-127 or a note name like \"C2\". 60 is C4.");
        return;
    }

    const auto gridIndex = juce::jlimit (0, 3, d.gridIndex);
    const double step = sp->tempo.gridBeats (kStepGrids[gridIndex], 0.0);
    const double clipStart = sp->tempo.samplesToBeats ((double) sp->clip.start);
    double start = 0.0;
    bool fromSelection = false;
    for (int idx : selectedNotes)
    {
        if (! juce::isPositiveAndBelow (idx, (int) sp->clip.notes.size())) continue;
        const double b = sp->clip.notes[(size_t) idx].startBeat;
        start = fromSelection ? juce::jmin (start, b) : b;
        fromSelection = true;
    }
    if (! fromSelection && sp->clip.length > 0 && playhead >= (double) sp->clip.start && playhead < (double) sp->clip.end())
    {
        start = sp->tempo.samplesToBeats (playhead) - clipStart;
        if (sp->snapOn)
            start = std::floor (start / step + 0.5 + TempoMap::kGridEps) * step;
    }
    start = juce::jmax (0.0, start);

    miditools::StepSpec spec;
    spec.stepBeats = step;
    spec.startBeats = start;
    spec.repeat = typedWhole (d.repeat);
    spec.velocity = typedWhole (d.velocity);
    spec.accentVelocity = typedWhole (d.accentVelocity);
    const auto gateText = d.gate.trim();
    spec.gate = (gateText.isNotEmpty() && gateText.containsOnly ("0123456789.")) ? gateText.getDoubleValue() : -1.0;

    std::vector<MidiNote> notes;
    miditools::StepRefusal refusal;
    if (! miditools::stepNotes (spec, stepLanes, notes, refusal))
    {
        report (refusal.why + " " + refusal.fix);
        return;
    }

    int first = 0;
    juce::String error;
    if (! editor.addMidiNotes (editRef().track, editRef().clip, notes, first, error))
    {
        report (error);
        return;
    }
    selectNotes ({});
    for (int i = 0; i < (int) notes.size(); ++i)
        selectedNotes.push_back (first + i);
    edited();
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
