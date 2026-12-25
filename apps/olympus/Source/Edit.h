// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "MidiFiles.h"
#include "Session.h"
#include "Snapshots.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <set>
#include <vector>

// The one place where the timeline is edited and undone: tracks, plugins, clips, track mix, master, tempo, time signature, loop and markers.
// The window and the MCP server call these; none of them touches the session's tracks any other way.
//
// Every editing function takes the session's lock, checks its arguments (a refusal changes nothing and says why in `error`), and when it
// does change something it marks the session dirty and pushes ONE undo step: the state from before the change (or an XML snapshot for
// structural track/plugin changes) and a label. A Gesture groups many changes (a fader drag) into one step; a gesture that changes nothing
// leaves no step. Snap and the grid are view settings: they are saved with the project and dirty it, but are not undone on their own.
// Positions are samples at the session's rate; indices are from 0.
namespace olympus
{
struct ClipRef
{
    int track = -1;
    int clip = -1;
    bool isMidi = false;
    bool valid() const { return track >= 0 && clip >= 0; }
    bool operator== (const ClipRef& o) const { return track == o.track && clip == o.clip && isMidi == o.isMidi; }
    bool operator!= (const ClipRef& o) const { return ! (*this == o); }
};

struct MidiClipRef
{
    int track = -1;
    int clip = -1;
    bool valid() const { return track >= 0 && clip >= 0; }
};

class Editor
{
public:
    explicit Editor (Session& s) : session (s)
    {
        session.addFileKeeper ({ this, "in an edit that undo or redo brings back, or on the clipboard", [this] (std::set<juce::String>& paths) { collectHistoryFiles (paths); } });
    }
    ~Editor() { session.removeFileKeeper (this); }
    Editor (const Editor&) = delete;
    Editor& operator= (const Editor&) = delete;
    std::function<void()> onBeforeStructureChange;
    // How a slow render of a clip (its stretch, its effects) is run. The window sets one that runs the job on a worker and keeps answering
    // while it waits; with none the job runs here. The job touches no session data and is over when the runner returns; the edit that uses it
    // is made after, on the calling thread, and refuses a clip that changed meanwhile.
    std::function<void (const std::function<void()>&)> runSlow;
    void slowly (const std::function<void()>& job) const { if (runSlow) runSlow (job); else job(); }

    // ---- tracks and chains (structural undo) ---------------------------------------------------------------------------------
    int addEmptyTrack (juce::String trackName)
    {
        auto before = captureStructuralXml();
        const int idx = session.addEmptyTrack (std::move (trackName));
        if (idx >= 0)
            recordStructural (std::move (before), "Add track");
        return idx;
    }

    int addMidiTrack (juce::String trackName)
    {
        auto before = captureStructuralXml();
        const int idx = session.addMidiTrack (std::move (trackName));
        if (idx >= 0)
            recordStructural (std::move (before), "Add MIDI track");
        return idx;
    }

    int addBusTrack (const juce::String& busName, juce::String& error)
    {
        auto before = captureStructuralXml();
        const int idx = session.addBusTrack (busName, error);
        if (idx >= 0)
            recordStructural (std::move (before), "Add bus track");
        return idx;
    }

    bool setTrackOutput (int track, int targetBus, juce::String& error)
    {
        {
            const juce::ScopedLock sl (session.lock);
            if (isTrack (track) && session.tracks[(size_t) track]->outputTrack == targetBus)
                return true;
        }
        auto before = captureStructuralXml();
        if (! session.setTrackOutput (track, targetBus, error))
            return false;
        recordStructural (std::move (before), "Set track output");
        return true;
    }

    bool setTrackSend (int track, int targetBus, float levelDb, bool preFader, bool mute, juce::String& error)
    {
        auto before = captureStructuralXml();
        if (! session.setTrackSend (track, targetBus, levelDb, preFader, mute, error))
            return false;
        recordStructural (std::move (before), "Set track send");
        return true;
    }

    bool removeTrackSend (int track, int sendIndex, juce::String& error)
    {
        auto before = captureStructuralXml();
        if (! session.removeTrackSend (track, sendIndex, error))
            return false;
        recordStructural (std::move (before), "Remove track send");
        return true;
    }

    bool setTrackSends (int track, const std::vector<AuxSend>& newSends, juce::String& error)
    {
        auto before = captureStructuralXml();
        if (! session.setTrackSends (track, newSends, error))
            return false;
        recordStructural (std::move (before), "Set track sends");
        return true;
    }

    bool setSlotSidechain (int track, int slot, int sourceTrack, juce::String& error)
    {
        {
            // a route already set is a no-op only when the slot may still hold it: a refused one goes on to Session and its reason
            const juce::ScopedLock sl (session.lock);
            if (session.checkSidechainRoute (track, slot, sourceTrack, error))
            {
                if (auto* s = session.slotAt (track, slot, error))
                {
                    if (s->sidechainTrack == sourceTrack)
                        return true;
                }
            }
        }
        auto before = captureStructuralXml();
        if (! session.setSlotSidechain (track, slot, sourceTrack, error))
            return false;
        recordStructural (std::move (before), "Set slot sidechain");
        return true;
    }

    bool addTrack (const juce::File& file, juce::String trackName, juce::String& error)
    {
        auto before = captureStructuralXml();
        if (! session.addTrack (file, std::move (trackName), error))
            return false;
        recordStructural (std::move (before), "Add track");
        return true;
    }

    bool removeTrack (int index, juce::String& error)
    {
        auto before = captureStructuralXml();
        if (! session.removeTrack (index, error))
            return false;
        recordStructural (std::move (before), "Remove track");
        return true;
    }

    // Moves a track to another place in the list, one undo step (none when it is already there). The clipboard remembers its clips' track by
    // number, so it is cleared, here and when the step is undone or redone (applyStep).
    bool moveTrack (int from, int to, juce::String& error)
    {
        {
            const juce::ScopedLock sl (session.lock);
            for (int index : { from, to })
                if (! isTrack (index)) { error = "No track " + juce::String (index); return false; }
            if (from == to)
                return true;
        }
        auto before = captureStructuralXml();
        if (! session.moveTrack (from, to, error))
            return false;
        clearClipboard();
        ++trackMoves;
        recordStructural (std::move (before), "Move track", true);
        return true;
    }

    // Puts a copy of a track right after it (Session::duplicateTrack), one undo step; returns the copy's index, or -1. The tracks after it have
    // moved down, so the clipboard is cleared as for a move.
    int duplicateTrack (int index, const juce::String& trackName, juce::String& error, juce::StringArray* problems = nullptr)
    {
        auto before = captureStructuralXml();
        const int copy = session.duplicateTrack (index, *before, trackName, error, problems);
        if (copy < 0)
            return -1;
        clearClipboard();
        ++trackMoves;
        recordStructural (std::move (before), "Duplicate track", true);
        return copy;
    }

    bool freezeTrack (int track, const juce::File& targetWav, juce::String& error)
    {
        auto before = captureStructuralXml();
        if (! session.freezeTrack (track, targetWav, error))
            return false;
        recordStructural (std::move (before), "Freeze track");
        return true;
    }

    bool unfreezeTrack (int track, juce::String& error)
    {
        {
            const juce::ScopedLock sl (session.lock);
            if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
            if (! session.tracks[(size_t) track]->frozen)
                return true;
        }
        auto before = captureStructuralXml();
        if (! session.unfreezeTrack (track, error))
            return false;
        recordStructural (std::move (before), "Unfreeze track");
        return true;
    }

    bool addPlugin (int track, const juce::String& query, int position, juce::String& error, bool postFader = false, int sidechainTrack = -1)
    {
        auto before = captureStructuralXml();
        if (! session.addPlugin (track, query, position, error, postFader, sidechainTrack))
            return false;
        recordStructural (std::move (before), "Add plugin");
        return true;
    }

    bool removePlugin (int track, int slot, juce::String& error)
    {
        auto before = captureStructuralXml();
        if (! session.removePlugin (track, slot, error))
            return false;
        recordStructural (std::move (before), "Remove plugin");
        return true;
    }

    bool movePlugin (int track, int from, int to, juce::String& error)
    {
        {
            const juce::ScopedLock sl (session.lock);
            if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
            const int n = (int) session.tracks[(size_t) track]->chain.size();
            if (! juce::isPositiveAndBelow (from, n) || ! juce::isPositiveAndBelow (to, n))
            {
                error = "No such place in the chain";
                return false;
            }
            if (from == to)
                return true;
        }
        auto before = captureStructuralXml();
        if (! session.movePlugin (track, from, to, error))
            return false;
        recordStructural (std::move (before), "Move plugin");
        return true;
    }

    bool bypassPlugin (int track, int slot, bool bypass, juce::String& error)
    {
        {
            const juce::ScopedLock sl (session.lock);
            auto* s = session.slotAt (track, slot, error);
            if (s == nullptr) return false;
            if (s->bypass == bypass) return true;
        }
        auto before = captureStructuralXml();
        if (! session.setBypass (track, slot, bypass, error))
            return false;
        recordStructural (std::move (before), bypass ? "Bypass plugin" : "Enable plugin");
        return true;
    }

    bool setPluginPoint (int track, int slot, bool postFader, juce::String& error)
    {
        {
            const juce::ScopedLock sl (session.lock);
            auto* s = session.slotAt (track, slot, error);
            if (s == nullptr) return false;
            if (s->postFader == postFader) return true;
        }
        auto before = captureStructuralXml();
        if (! session.setPluginPoint (track, slot, postFader, error))
            return false;
        recordStructural (std::move (before), postFader ? "Plugin post-fader" : "Plugin pre-fader");
        return true;
    }

    // A plugin's wet/dry (a track's or the master's slot) as one undo step; the monitor chain (-1) is not part of the project and has none.
    bool setPluginWet (int track, int slot, float wet, juce::String& error)
    {
        if (! std::isfinite (wet)) { error = "Wet must be a finite number (0..1)."; return false; }
        if (track == -1)
            return session.setPluginWet (track, slot, wet, error);
        {
            const juce::ScopedLock sl (session.lock);
            const auto* s = track == -2 ? session.masterSlot (slot, error) : session.slotAt (track, slot, error);
            if (s == nullptr) return false;
            if (same (s->wet, juce::jlimit (0.0f, 1.0f, wet))) return true;
        }
        auto before = captureStructuralXml();
        if (! session.setPluginWet (track, slot, wet, error))
            return false;
        recordStructural (std::move (before), "Plugin wet/dry");
        return true;
    }

    // For a tool that changes a hosted plugin's own state (set_plugin_state, load_preset): the project as it is before, and the step once it changed.
    // The state is read before the session lock is taken, and the step is recorded after it is let go (as every structural edit does).
    std::shared_ptr<juce::XmlElement> capturePluginEdit() const { return captureStructuralXml(); }
    void recordPluginEdit (std::shared_ptr<juce::XmlElement> before, const juce::String& label) { recordStructural (std::move (before), label); }

    // `lanesRemoved`: the automation lanes of the instrument before, which go with it in the same step.
    bool setTrackInstrument (int track, const juce::String& pluginName, juce::String& error, int* lanesRemoved = nullptr)
    {
        {
            const juce::ScopedLock sl (session.lock);
            if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
            const auto& trk = *session.tracks[(size_t) track];
            if (trk.isBus()) { error = "Cannot set an instrument on a bus track."; return false; }
            if (trk.frozen) { error = "Track '" + trk.name + "' is frozen: unfreeze track to edit plugins."; return false; }
        }
        auto before = captureStructuralXml();
        if (! session.setTrackInstrument (track, pluginName, error, [this] { if (onBeforeStructureChange) onBeforeStructureChange(); }, lanesRemoved))
            return false;
        recordStructural (std::move (before), "Set instrument");
        return true;
    }

    bool removeTrackInstrument (int track, juce::String& error, int* lanesRemoved = nullptr)
    {
        {
            const juce::ScopedLock sl (session.lock);
            if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
            const auto& trk = *session.tracks[(size_t) track];
            if (trk.frozen) { error = "Track '" + trk.name + "' is frozen: unfreeze track to edit plugins."; return false; }
            if (trk.instrument == nullptr) { error = "No instrument on track " + juce::String (track); return false; }
        }
        auto before = captureStructuralXml();
        if (onBeforeStructureChange) onBeforeStructureChange();
        if (! session.removeTrackInstrument (track, error, lanesRemoved))
            return false;
        recordStructural (std::move (before), "Remove instrument");
        return true;
    }

    bool bypassTrackInstrument (int track, bool bypass, juce::String& error)
    {
        {
            const juce::ScopedLock sl (session.lock);
            if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
            const auto& trk = *session.tracks[(size_t) track];
            if (trk.frozen) { error = "Track '" + trk.name + "' is frozen: unfreeze track to edit plugins."; return false; }
            if (trk.instrument == nullptr) { error = "No instrument on track " + juce::String (track); return false; }
            if (trk.instrument->bypass == bypass) return true;
        }
        auto before = captureStructuralXml();
        if (! session.bypassTrackInstrument (track, bypass, error))
            return false;
        recordStructural (std::move (before), "Bypass instrument");
        return true;
    }

    bool setChain (int track, const juce::StringArray& plugins, juce::String& error)
    {
        auto before = captureStructuralXml();
        if (! session.setChain (track, plugins, error))
            return false;
        recordStructural (std::move (before), "Set chain");
        return true;
    }

    bool copyChain (int from, const std::vector<int>& to, juce::String& error, juce::StringArray* dropped = nullptr)
    {
        auto before = captureStructuralXml();
        if (! session.copyChain (from, to, error, dropped))
            return false;
        recordStructural (std::move (before), "Copy chain");
        return true;
    }

    bool addMasterPlugin (const juce::String& query, int position, juce::String& error)
    {
        auto before = captureStructuralXml();
        if (! session.addMasterPlugin (query, position, error))
            return false;
        recordStructural (std::move (before), "Add master plugin");
        return true;
    }

    bool removeMasterPlugin (int index, juce::String& error)
    {
        auto before = captureStructuralXml();
        if (! session.removeMasterPlugin (index, error))
            return false;
        recordStructural (std::move (before), "Remove master plugin");
        return true;
    }

    bool moveMasterPlugin (int from, int to, juce::String& error)
    {
        {
            const juce::ScopedLock sl (session.lock);
            const int n = (int) session.masterChain.size();
            if (! juce::isPositiveAndBelow (from, n) || ! juce::isPositiveAndBelow (to, n))
            {
                error = "No master plugin " + juce::String (juce::isPositiveAndBelow (from, n) ? to : from);
                return false;
            }
            if (from == to)
                return true;
        }
        auto before = captureStructuralXml();
        if (! session.moveMasterPlugin (from, to, error))
            return false;
        recordStructural (std::move (before), "Move master plugin");
        return true;
    }

    bool bypassMasterPlugin (int index, bool bypass, juce::String& error)
    {
        {
            const juce::ScopedLock sl (session.lock);
            if (! juce::isPositiveAndBelow (index, (int) session.masterChain.size()))
            {
                error = "No master plugin " + juce::String (index);
                return false;
            }
            if (session.masterChain[(size_t) index]->bypass == bypass)
                return true;
        }
        auto before = captureStructuralXml();
        if (! session.bypassMasterPlugin (index, bypass, error))
            return false;
        recordStructural (std::move (before), bypass ? "Bypass master plugin" : "Enable master plugin");
        return true;
    }

    bool setMasterChain (const juce::StringArray& plugins, juce::String& error)
    {
        auto before = captureStructuralXml();
        if (! session.setMasterChain (plugins, error))
            return false;
        recordStructural (std::move (before), "Set master chain");
        return true;
    }

    // ---- clips ----------------------------------------------------------------------------------------------------------------
    // Adds a clip of a file to a track, at `start`: from `offset` in the file, for `length` samples (0 = to the end of the file). The file
    // is read into the pool first, so the first file sets the session's rate. A clip that does not fit in the file is refused.
    ClipRef addClip (int track, const juce::File& file, juce::int64 start, juce::int64 offset, juce::int64 length, juce::String& error)
    {
        std::optional<EditState> before;
        {
            const juce::ScopedLock sl (session.lock);
            if (! isTrack (track)) { error = "No track " + juce::String (track); return {}; }
            if (session.tracks[(size_t) track]->frozen) { error = "Track " + juce::String (track) + " is frozen: it plays its frozen audio, so a clip added to it would never be heard. Unfreeze it first."; return {}; }
            before = captureIfNeeded (kNoMidi);
        }
        // The file is decoded by the session with the lock free (the audio callback would be silent for the whole decode otherwise), and the
        // clip is checked and inserted under it in one step: a refusal leaves the session as it was, and nothing is recorded.
        const int index = session.addClip (track, file, juce::jmax ((juce::int64) 0, start), error, offset, length);
        if (index < 0) return {};
        const juce::ScopedLock sl (session.lock);
        record (before, "Add clip");
        return { track, index };
    }

    // Cuts a clip in two at `at` (strictly inside it). The left piece keeps the index, the right one is inserted after it and returned.
    // The left piece loses its fade out, the right one its fade in.
    ClipRef splitClip (int track, int clip, juce::int64 at, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return {};
        if (at <= c->start || at >= c->end()) { error = "The split point must be inside the clip (after " + juce::String (c->start) + ", before " + juce::String (c->end()) + ")."; return {}; }
        Clip right = *c; // keeps the layer, the gain line and the mute: both halves are the same take
        session.placeStart (right.start, right.beatTicks, right.beatLocked, at); // the right half keeps the lock on its own beat
        // a beat-locked half lands on its tick, which may differ from `at`: the cut is where the right half really starts, so the halves meet
        const juce::int64 cut = right.start - c->start;
        if (cut <= 0 || cut >= c->length) { error = "The split point snaps to a beat outside the clip: split nearer its middle."; return {}; }
        auto before = captureIfNeeded (kNoMidi);
        right.offset = c->offset + cut;
        right.length = c->length - cut;
        right.fadeIn = 0;
        right.fadeOut = juce::jmin (c->fadeOut, right.length);
        c->length = cut;
        c->fadeIn = juce::jmin (c->fadeIn, cut);
        c->fadeOut = 0;
        auto& clips = session.tracks[(size_t) track]->clips;
        clips.insert (clips.begin() + clip + 1, std::move (right));
        record (before, "Split clip");
        return { track, clip + 1 };
    }

    // The same for a MIDI clip: the left piece stays the clip it is (its identity), the right one is another clip. A note that sounds over the cut
    // ends there and goes on in the right piece from its start, and what a controller says at the cut (a pedal held, a bend) is said again at that
    // start, so the right piece plays the same wherever it is played from or moved to. The note in the right piece is a note of its own: its attack
    // is heard at the cut. A frozen track refuses it: its audio would not follow.
    MidiClipRef splitMidiClip (int track, int clip, juce::int64 at, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return {};
        if (session.tracks[(size_t) track]->frozen) { error = "Track " + juce::String (track) + " is frozen: it plays its frozen audio, so its clips are not split. Unfreeze it first."; return {}; }
        if (at <= mc->start || at >= mc->end()) { error = "The split point must be inside the clip (after " + juce::String (mc->start) + ", before " + juce::String (mc->end()) + ")."; return {}; }
        MidiClip right = *mc;
        right.identity = {};
        session.placeStart (right.start, right.beatTicks, right.beatLocked, at);
        const juce::int64 cut = right.start; // where the right half really starts, as in splitClip
        if (cut <= mc->start || cut >= mc->end()) { error = "The split point snaps to a beat outside the clip: split nearer its middle."; return {}; }
        auto before = captureIfNeeded (track);
        right.length = mc->end() - cut;
        right.notes.clear();
        right.controllers.clear();

        const double startBeats = session.tempo.samplesToBeats ((double) mc->start);
        const double cutBeats = session.tempo.samplesToBeats ((double) cut) - startBeats;
        // sides are taken in samples, as they are played: a beat on the cut may be a fraction of a sample to either side of it
        const auto sampleOf = [&] (double beat) { return (juce::int64) std::llround (session.tempo.beatsToSamples (startBeats + beat)); };

        std::vector<MidiNote> leftNotes;
        for (const auto& note : mc->notes)
        {
            const double end = note.startBeat + note.durationBeats;
            const bool startsLeft = sampleOf (note.startBeat) < cut;
            if (startsLeft)
            {
                leftNotes.push_back (note);
                if (sampleOf (end) <= cut) continue;
                leftNotes.back().durationBeats = cutBeats - note.startBeat;
            }
            MidiNote rest = note;
            rest.startBeat = juce::jmax (0.0, note.startBeat - cutBeats);
            rest.durationBeats = end - juce::jmax (cutBeats, note.startBeat); // the end stays where it was, also when the start was a fraction before the cut
            right.notes.push_back (rest);
        }

        // a controller a fraction of a sample before its clip is not played, so the first beat must not round to there
        const double edge = session.tempo.beatsToSamples (session.tempo.samplesToBeats ((double) cut)) < (double) cut ? 1.0e-7 : 0.0;
        std::vector<MidiController> leftControllers, held, onTheCut, rightControllers;
        for (auto c : mc->controllers)
        {
            if (sampleOf (c.beat) < cut)
            {
                leftControllers.push_back (c);
                const auto found = std::find_if (held.begin(), held.end(), [&] (const MidiController& h) { return sameControl (h, c); });
                if (found == held.end()) held.push_back (c);
                else if (c.beat >= found->beat) *found = c;
                continue;
            }
            if (sampleOf (c.beat) == cut) onTheCut.push_back (c);
            c.beat = juce::jmax (edge, c.beat - cutBeats);
            rightControllers.push_back (c);
        }
        for (auto h : held)
        {
            const bool rests = h.value == 0 && ((h.kind != MidiController::Kind::Cc && h.kind != MidiController::Kind::Program) || (h.kind == MidiController::Kind::Cc && h.number == 64)); // a pedal that is up, a wheel at rest or no pressure needs no word
            const bool setThere = std::any_of (onTheCut.begin(), onTheCut.end(), [&] (const MidiController& c) { return sameControl (c, h); });
            if (rests || setThere) continue;
            h.beat = edge;
            right.controllers.push_back (h);
        }
        right.controllers.insert (right.controllers.end(), rightControllers.begin(), rightControllers.end());

        mc->length = cut - mc->start;
        mc->notes = std::move (leftNotes);
        mc->controllers = std::move (leftControllers);
        auto& clips = session.tracks[(size_t) track]->midiClips;
        clips.insert (clips.begin() + clip + 1, std::move (right));
        record (before, "Split MIDI clip");
        return { track, clip + 1 };
    }

    // Moves a clip along its track. The start is not before 0.
    bool moveClip (int track, int clip, juce::int64 newStart, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        const juce::int64 start = juce::jmax ((juce::int64) 0, newStart);
        if (start == c->start) return true;
        juce::int64 placed = c->start, ticks = c->beatTicks;
        session.placeStart (placed, ticks, c->beatLocked, start); // a beat-locked start snaps to its tick, which may be where it is
        if (placed == c->start && ticks == c->beatTicks) return true;
        auto before = captureIfNeeded (kNoMidi);
        c->start = placed;
        c->beatTicks = ticks;
        record (before, "Move clip");
        return true;
    }

    // Locks a clip to the beat its start is on (`beats` true) or back to samples. A lock keeps the start on the tick's sample under the
    // map, so the start moves to that sample at once. One undo step; nothing when the clip already has the lock.
    bool setClipLock (int track, int clip, bool beats, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        if (c->beatLocked == beats) return true;
        auto before = captureIfNeeded (kNoMidi);
        c->beatLocked = beats;
        session.placeStart (c->start, c->beatTicks, beats, c->start);
        record (before, beats ? "Lock clip to beats" : "Unlock clip");
        return true;
    }

    // The same for a MIDI clip (its notes are beats already, so only its start moves).
    bool setMidiClipLock (int track, int clip, bool beats, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        if (mc->beatLocked == beats) return true;
        auto before = captureIfNeeded (track);
        mc->beatLocked = beats;
        session.placeStart (mc->start, mc->beatTicks, beats, mc->start);
        record (before, beats ? "Lock MIDI clip to beats" : "Unlock MIDI clip");
        return true;
    }

    // Moves a clip to another track; it is appended at the end of that track. On the same track it only moves (and keeps its index).
    ClipRef moveClipToTrack (int track, int clip, int newTrack, juce::int64 newStart, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (clipAt (track, clip, error) == nullptr) return {};
        if (! isTrack (newTrack)) { error = "No track " + juce::String (newTrack); return {}; }
        if (newTrack == track)
            return moveClip (track, clip, newStart, error) ? ClipRef { track, clip } : ClipRef {};
        if (session.tracks[(size_t) track]->frozen || session.tracks[(size_t) newTrack]->frozen) { error = "A frozen track plays its frozen audio: unfreeze the track before moving a clip off or onto it."; return {}; }
        if (session.tracks[(size_t) newTrack]->isMidi || session.tracks[(size_t) newTrack]->isBus()) { error = "Track " + juce::String (newTrack) + " holds no audio clips (a MIDI track or a bus)."; return {}; }
        auto before = captureIfNeeded (kNoMidi);
        auto& from = session.tracks[(size_t) track]->clips;
        Clip moved = from[(size_t) clip];
        from.erase (from.begin() + clip);
        session.placeStart (moved.start, moved.beatTicks, moved.beatLocked, juce::jmax ((juce::int64) 0, newStart));
        moved.layer = session.nextLayerLocked (newTrack); // on the new track it goes on top, as a new clip does
        auto& to = session.tracks[(size_t) newTrack]->clips;
        to.push_back (std::move (moved));
        record (before, "Move clip");
        return { newTrack, (int) to.size() - 1 };
    }

    // Moves the left edge of a clip. The audio stays where it is on the timeline: the start, the offset and the length change together.
    // Clamped so the offset stays >= 0, the length >= 1 and the start >= 0; a fade in longer than the new length is shortened.
    bool trimStart (int track, int clip, juce::int64 newStart, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        const juce::int64 low = juce::jmax ((juce::int64) 0, c->start - c->offset);
        const juce::int64 high = juce::jmax (low, c->end() - 1);
        const juce::int64 start = juce::jmax (low, juce::jmin (high, newStart));
        juce::int64 placed = c->start, ticks = c->beatTicks;
        session.placeStart (placed, ticks, c->beatLocked, start); // a beat-locked start lands on its tick
        if (c->beatLocked)
        {
            // the tick may fall outside what the clip's audio allows: take the next tick inside
            for (int i = 0; i < 4 && placed < low; ++i) placed = session.lockedSample (++ticks);
            for (int i = 0; i < 4 && placed > high; ++i) placed = session.lockedSample (--ticks);
            if (placed < low || placed > high) { error = "The start snaps to a beat outside the clip's audio."; return false; }
        }
        if (placed == c->start) return true;
        auto before = captureIfNeeded (kNoMidi);
        const juce::int64 shift = placed - c->start;
        c->start = placed;
        c->beatTicks = ticks;
        const juce::int64 length = c->length - shift;
        c->offset += shift;
        c->length = length;
        c->fadeIn = juce::jmin (c->fadeIn, length);
        c->fadeOut = juce::jmin (c->fadeOut, length - c->fadeIn);
        record (before, "Trim start");
        return true;
    }

    // Moves the right edge of a clip. Clamped so the length is >= 1 and the clip does not play past the end of its source (when the audio
    // is there); a fade longer than the new length is shortened.
    bool trimEnd (int track, int clip, juce::int64 newEnd, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        const juce::int64 low = c->start + 1;
        juce::int64 high = std::numeric_limits<juce::int64>::max();
        if (c->audio != nullptr)
            high = c->start + ((juce::int64) c->audio->getNumSamples() - c->offset);
        const juce::int64 end = juce::jmax (low, juce::jmin (juce::jmax (low, high), newEnd));
        const juce::int64 length = end - c->start;
        if (length == c->length) return true;
        auto before = captureIfNeeded (kNoMidi);
        c->length = length;
        c->fadeIn = juce::jmin (c->fadeIn, length);
        c->fadeOut = juce::jmin (c->fadeOut, length - c->fadeIn);
        record (before, "Trim end");
        return true;
    }

    // A copy of the clip placed right after the original ends, on the same track (appended to its clips). Returns the copy.
    ClipRef duplicateClip (int track, int clip, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return {};
        if (session.tracks[(size_t) track]->frozen) { error = "Track " + juce::String (track) + " is frozen: it plays its frozen audio, so a copy on it would never be heard. Unfreeze it first."; return {}; }
        auto before = captureIfNeeded (kNoMidi);
        Clip copy = *c;
        session.placeStart (copy.start, copy.beatTicks, copy.beatLocked, c->end()); // the copy keeps the lock, on its new beat
        copy.layer = session.nextLayerLocked (track); // a copy is a new layer on top
        auto& clips = session.tracks[(size_t) track]->clips;
        clips.push_back (std::move (copy));
        record (before, "Duplicate clip");
        return { track, (int) clips.size() - 1 };
    }

    // The same for a MIDI clip.
    MidiClipRef duplicateMidiClip (int track, int clip, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        const MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return {};
        if (session.tracks[(size_t) track]->frozen) { error = "Track " + juce::String (track) + " is frozen: it plays its frozen audio, so a copy on it would never be heard. Unfreeze it first."; return {}; }
        auto before = captureIfNeeded (track);
        MidiClip copy = *mc;
        copy.identity = {};
        const double beats = session.tempo.samplesToBeats ((double) mc->end()) - session.tempo.samplesToBeats ((double) mc->start);
        session.placeStart (copy.start, copy.beatTicks, copy.beatLocked, mc->end());
        // as many beats as the original, also where the tempo is another one
        const double startBeats = session.tempo.samplesToBeats ((double) copy.start);
        copy.length = juce::jmax ((juce::int64) 1, (juce::int64) std::llround (session.tempo.beatsToSamples (startBeats + beats)) - copy.start);
        auto& clips = session.tracks[(size_t) track]->midiClips;
        clips.push_back (std::move (copy));
        record (before, "Duplicate MIDI clip");
        return { track, (int) clips.size() - 1 };
    }

    // ---- takes and comping (F8) ----------------------------------------------------------------------------------------------------
    // The take group a new recording takes: one above every take group in the session. Recording (Record.h) calls it for each take.
    int newTakeGroup()
    {
        const juce::ScopedLock sl (session.lock);
        return session.nextTakeGroupLocked();
    }

    // Puts a clip that a recording just made into its take group, at its place in the group. Inside the recording's gesture, one step with it.
    bool setTakeOf (ClipRef ref, int group, int index, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (ref.track, ref.clip, error);
        if (c == nullptr) return false;
        auto before = captureIfNeeded (kNoMidi);
        c->takeGroup = group;
        c->takeIndex = index;
        c->comp = false;
        record (before, "Record");
        return true;
    }

    // Comps a range out of a take (F8): a new clip on the take's own audio, on the layer above every other clip of the track, so it plays where
    // it lies and the layering's crossfade makes its edges. The range is in samples on the timeline, inside the take and at least 1 ms. It has
    // no fades of its own. One undo step.
    ClipRef compTake (int track, int clip, juce::int64 start, juce::int64 end, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return {};
        if (c->takeGroup < 0 || c->comp) { error = "Clip " + juce::String (clip) + " on track " + juce::String (track) + " is not a take: only a take can be comped."; return {}; }
        if (start < c->start || end > c->end() || end <= start)
        {
            error = "The range " + juce::String (start) + "-" + juce::String (end) + " must lie inside take " + juce::String (clip) + " ("
                    + juce::String (c->start) + "-" + juce::String (c->end()) + ").";
            return {};
        }
        const juce::int64 minLength = juce::jmax ((juce::int64) 1, (juce::int64) std::llround (session.sampleRate / 1000.0));
        if (end - start < minLength)
        {
            error = "A comp must be at least 1 ms long.";
            return {};
        }
        auto before = captureIfNeeded (kNoMidi);
        Clip copy = *c;
        copy.offset = c->offset + (start - c->start);
        copy.start = start;
        copy.beatLocked = false; // a comp is cut from the take where it sits in samples (the take's lock is not carried over)
        copy.length = end - start;
        copy.fadeIn = 0;
        copy.fadeOut = 0;
        copy.comp = true;
        copy.mute = false; // takes are muted to try others; the range picked from one is picked to be heard
        copy.layer = session.nextLayerLocked (track);
        auto& clips = session.tracks[(size_t) track]->clips;
        clips.push_back (std::move (copy));
        record (before, "Comp take");
        return { track, (int) clips.size() - 1 };
    }

    // Raises a take to the top of its track, so it plays where it lies (F8). A comp is not a take: it is refused, with the reason.
    bool promoteTake (int track, int clip, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        if (c->takeGroup < 0)
        {
            error = "Clip " + juce::String (clip) + " on track " + juce::String (track) + " is not a take: only a recorded take can be promoted.";
            return false;
        }
        if (c->comp) { error = "Clip " + juce::String (clip) + " on track " + juce::String (track) + " is a comp: only a take can be promoted, the take it was comped from is the one to promote."; return false; }
        if (isOnTopLocked (track, clip)) return true;
        auto before = captureIfNeeded (kNoMidi);
        c->layer = session.nextLayerLocked (track);
        record (before, "Promote take");
        return true;
    }

    bool deleteClip (int track, int clip, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (clipAt (track, clip, error) == nullptr) return false;
        auto before = captureIfNeeded (kNoMidi);
        auto& clips = session.tracks[(size_t) track]->clips;
        clips.erase (clips.begin() + clip);
        record (before, "Delete clip");
        return true;
    }

    // A clip that a ripple edit shifts: its track, its kind ("clip" or "midi_clip"), its index before the edit and its start in samples.
    struct RippleMove
    {
        int track = -1;
        juce::String kind;
        int index = -1;
        juce::int64 from = 0;
        juce::int64 to = 0;
    };

    // Ripple delete (P4): removes a clip, and the audio and MIDI clips of the named tracks that start at or after its end move earlier by
    // its length. The clip's own track takes part only when it is named or the list is empty. Clips that start before the end stay where they
    // are. `dryRun` fills `moves` and changes nothing: no undo step, not dirty.
    bool rippleDeleteClip (int track, int clip, const std::vector<int>& rippleTracks, bool dryRun, std::vector<RippleMove>& moves, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        moves.clear();
        const Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        std::vector<int> affected;
        if (! rippleTracksArg (track, rippleTracks, affected, error)) return false;
        const juce::int64 delta = -c->length;
        collectRipple (affected, c->end(), delta, track, clip, moves);
        if (dryRun) return true;
        auto before = captureIfNeeded();
        applyRipple (moves, delta);
        auto& clips = session.tracks[(size_t) track]->clips;
        clips.erase (clips.begin() + clip);
        record (before, "Ripple delete clip");
        return true;
    }

    // Ripple move (P4): moves a clip along its own track (not to another track). The clips of the named tracks that start at or after the
    // clip's OLD end move by the same amount (the start is clamped to 0 first). Markers, the loop, the punch and automation do not move.
    bool rippleMoveClip (int track, int clip, juce::int64 newStart, const std::vector<int>& rippleTracks, bool dryRun, std::vector<RippleMove>& moves, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        moves.clear();
        const Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        std::vector<int> affected;
        if (! rippleTracksArg (track, rippleTracks, affected, error)) return false;
        const juce::int64 start = juce::jmax ((juce::int64) 0, newStart);
        const juce::int64 delta = start - c->start;
        if (delta == 0) return true;
        collectRipple (affected, c->end(), delta, track, clip, moves);
        if (dryRun) return true;
        auto before = captureIfNeeded();
        auto& own = session.tracks[(size_t) track]->clips[(size_t) clip];
        session.placeStart (own.start, own.beatTicks, own.beatLocked, start);
        applyRipple (moves, delta);
        record (before, "Ripple move clip");
        return true;
    }

    // The tracks a ripple edit reaches: the named ones, or the clip's own track when none is named. A duplicate or unknown track is refused,
    // and so is a bus or a frozen track among them (a bus has no clips; a frozen track's audio is baked in). The clip's own track is edited
    // whether or not it is named, so it is refused too when it is frozen.
    bool rippleTracksArg (int track, const std::vector<int>& named, std::vector<int>& affected, juce::String& error) const
    {
        affected.clear();
        if (session.tracks[(size_t) track]->frozen)
        {
            error = "Track '" + session.tracks[(size_t) track]->name + "' is frozen: unfreeze it first, its audio is baked in and cannot move.";
            return false;
        }
        if (named.empty())
            affected.push_back (track);
        for (const int t : named)
        {
            if (! isTrack (t)) { error = "No track " + juce::String (t); return false; }
            for (const int seen : affected)
                if (seen == t) { error = "Track " + juce::String (t) + " is listed twice in the ripple tracks."; return false; }
            affected.push_back (t);
        }
        for (const int t : affected)
        {
            const auto& tr = *session.tracks[(size_t) t];
            if (tr.isBus()) { error = "Track '" + tr.name + "' is a bus: it has no clips, so it cannot take part in a ripple edit."; return false; }
            if (tr.frozen) { error = "Track '" + tr.name + "' is frozen: unfreeze it first, its audio is baked in and cannot move."; return false; }
        }
        return true;
    }

    // The clips of the affected tracks (the ones that play) that start at or after `from`, each with where it goes by `delta`. The clip the
    // edit itself moves or removes (`skipTrack`, `skipClip`) is left out. The target is worked out with a copy, so a dry run gives the same.
    void collectRipple (const std::vector<int>& affected, juce::int64 from, juce::int64 delta, int skipTrack, int skipClip, std::vector<RippleMove>& out) const
    {
        for (const int t : affected)
        {
            const auto& tr = *session.tracks[(size_t) t];
            for (int i = 0; i < (int) tr.clips.size(); ++i)
            {
                const auto& c = tr.clips[(size_t) i];
                if ((t == skipTrack && i == skipClip) || c.start < from) continue;
                juce::int64 start = c.start, ticks = c.beatTicks;
                session.placeStart (start, ticks, c.beatLocked, c.start + delta);
                out.push_back ({ t, "clip", i, c.start, start });
            }
            for (int i = 0; i < (int) tr.midiClips.size(); ++i)
            {
                const auto& mc = tr.midiClips[(size_t) i];
                if (mc.start < from) continue;
                juce::int64 start = mc.start, ticks = mc.beatTicks;
                session.placeStart (start, ticks, mc.beatLocked, mc.start + delta);
                out.push_back ({ t, "midi_clip", i, mc.start, start });
            }
        }
    }

    // Moves the clips of a plan by `delta` through Session::placeStart, so a beat-locked one keeps its beat (the same target as collectRipple).
    void applyRipple (const std::vector<RippleMove>& moves, juce::int64 delta)
    {
        for (const auto& mv : moves)
        {
            auto& tr = *session.tracks[(size_t) mv.track];
            if (mv.kind == "midi_clip")
            {
                auto& mc = tr.midiClips[(size_t) mv.index];
                session.placeStart (mc.start, mc.beatTicks, mc.beatLocked, mv.from + delta);
            }
            else
            {
                auto& c = tr.clips[(size_t) mv.index];
                session.placeStart (c.start, c.beatTicks, c.beatLocked, mv.from + delta);
            }
        }
    }

    // Stretches a clip to `params` (absolute values: the ratio is of the SOURCE's length, not the current stretch). A ratio of 1, pitch 0 and no
    // anchors put the source back. The positions go through both time maps (the same sample of the file stays under the same sample of the
    // clip), so the clip keeps its place in the file. The render is made without the lock; dryRun gives the result and changes nothing.
    bool stretchClip (int track, int clip, const StretchParams& params, bool dryRun, StretchResult& result, juce::String& error)
    {
        std::shared_ptr<const juce::AudioBuffer<float>> source, audioBefore, rendered;
        double rate = 0.0;
        juce::int64 oldOffset = 0, oldLength = 0, oldFadeIn = 0, oldFadeOut = 0;
        std::size_t oldEnvCount = 0;
        juce::int64 newFadeIn = 0, newFadeOut = 0;
        std::vector<ClipGainPoint> newEnv;
        std::vector<pdsp::WarpAnchor> newMap;
        bool identity = false;
        StretchResult r;
        {
            const juce::ScopedLock sl (session.lock);
            if (isTrack (track) && session.tracks[(size_t) track]->isMidi) { error = "Track '" + session.tracks[(size_t) track]->name + "' is a MIDI track: it has no audio clips to stretch."; return false; }
            Clip* c = clipAt (track, clip, error);
            if (c == nullptr) return false;
            if (c->audio == nullptr) { error = "Clip '" + c->name + "' has no audio: its file is missing. Put the file back where the project expects it, then stretch it."; return false; }
            rate = session.sampleRate;
            source = c->source != nullptr ? c->source : c->audio; // the file's audio, unstretched
            const juce::int64 srcLen = source->getNumSamples();
            const juce::String why = stretchProblem (srcLen, rate, params.ratio, params.pitch, params.warp);
            if (why.isNotEmpty()) { error = "Cannot stretch clip '" + c->name + "': " + why + "."; return false; }

            // positions: the old audio sample -> the file's sample -> the new audio sample
            const auto oldMap = stretchMap (srcLen, c->stretch, c->warp);
            newMap = stretchMap (srcLen, params.ratio, params.warp);
            const juce::int64 newLen = (juce::int64) newMap.back().out;
            const auto toNew = [&] (double audioPos) { return pdsp::mapPosition (newMap, pdsp::unmapPosition (oldMap, audioPos)); };
            const juce::int64 newOffset = juce::jlimit ((juce::int64) 0, newLen - 1, (juce::int64) std::llround (toNew ((double) c->offset)));
            const juce::int64 newEnd = (juce::int64) std::llround (toNew ((double) (c->offset + c->length)));
            const juce::int64 newLength = juce::jmin (juce::jmax ((juce::int64) 1, newEnd - newOffset), newLen - newOffset);
            const double scale = (double) newLength / (double) juce::jmax ((juce::int64) 1, c->length);
            newFadeIn = juce::jlimit ((juce::int64) 0, newLength, (juce::int64) std::llround ((double) c->fadeIn * scale));
            newFadeOut = juce::jmin (juce::jlimit ((juce::int64) 0, newLength, (juce::int64) std::llround ((double) c->fadeOut * scale)), newLength - newFadeIn);
            for (const auto& p : c->gainEnv)
                newEnv.push_back (ClipGainPoint { juce::jlimit ((juce::int64) 0, newLen, (juce::int64) std::llround (toNew ((double) p.at))), p.db });

            r = { c->length, newLength, c->offset, newOffset, params.ratio };
            if (dryRun) { result = r; return true; }

            identity = params.ratio == 1.0 && params.pitch == 0.0 && params.warp.empty();
            oldOffset = c->offset;
            oldLength = c->length;
            oldFadeIn = c->fadeIn;
            oldFadeOut = c->fadeOut;
            oldEnvCount = c->gainEnv.size();
            audioBefore = c->audio;
            if (! identity)
                rendered = session.findStretched (source, rate, params.ratio, params.pitch, params.fast, params.warp);
        }
        if (! identity && rendered == nullptr)
        {
            // the render runs without the lock; the cache entry is taken under it
            slowly ([&] { rendered = renderStretched (*source, newMap, params.pitch, params.fast, rate); });
            const juce::ScopedLock sl (session.lock);
            session.rememberStretched (source, rate, params.ratio, params.pitch, params.fast, params.warp, rendered);
        }

        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        // the clip may have changed while the render ran: a changed clip is refused, not guessed at
        if (session.sampleRate != rate || c->audio != audioBefore || (c->source != nullptr ? c->source : c->audio) != source
            || c->offset != oldOffset || c->length != oldLength || c->fadeIn != oldFadeIn || c->fadeOut != oldFadeOut
            || c->gainEnv.size() != oldEnvCount)
        {
            error = "Clip '" + c->name + "' changed while its stretch was rendered; nothing was changed. Try again.";
            return false;
        }
        result = r;
        auto before = captureIfNeeded (kNoMidi);
        c->offset = r.offsetAfter;
        c->length = r.lengthAfter;
        c->fadeIn = newFadeIn;
        c->fadeOut = newFadeOut;
        for (std::size_t i = 0; i < newEnv.size(); ++i)
            c->gainEnv[i].at = newEnv[i].at; // the same points in the same order: the map is monotone
        if (identity)
        {
            c->audio = source; // back to the file's own buffer, which the pool shares
            c->source = nullptr;
            c->stretch = 1.0;
            c->pitch = 0.0;
            c->stretchFast = false;
            c->warp.clear();
        }
        else
        {
            c->source = source;
            c->audio = rendered;
            c->stretch = params.ratio;
            c->pitch = params.pitch;
            c->stretchFast = params.fast;
            c->warp = params.warp;
        }
        record (before, "Stretch clip");
        return true;
    }

    // ---- region effects (P4) -------------------------------------------------------------------------------------------------
    // One plugin of a clip's chain as asked for: its name, and its state (the bytes get_plugin_state gives) or none for its defaults.
    struct ClipEffectSpec
    {
        juce::String plugin;
        juce::MemoryBlock state;
    };

    struct ClipEffectsResult
    {
        juce::StringArray names;          // the plugins of the chain, in order (empty when the original is restored)
        juce::int64 samples = 0;          // the length of the output, which is the original's: the tails are cut
        juce::File file;                  // the rendered WAV written by this call (empty for a dry run and for a restore)
        juce::File original;              // the file the chain is rendered from
    };

    // Where a clip's renders go: beside the project file, or the Music folder while the project is unsaved (tests never use that one).
    juce::File clipEffectsFolder() const
    {
        const juce::ScopedLock sl (session.lock);
        const auto projName = juce::File::createLegalFileName (session.name.isNotEmpty() ? session.name : "Untitled");
        return session.projectFile != juce::File()
                   ? session.projectFile.getParentDirectory().getChildFile (projName + " Effects")
                   : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Olympus Effects");
    }

    // The track's plugins with their settings as a chain for a clip. A bypassed one is left out: it is not heard on the track either. A wet
    // amount under 100% is refused, since a clip's chain has none.
    bool chainAsClipEffects (int track, std::vector<ClipEffectSpec>& specs, juce::String& error) const
    {
        specs.clear();
        const Session::StatePrefetch states (session);   // the plugins' states, read before the lock is taken
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        const auto& t = *session.tracks[(size_t) track];
        for (const auto& slot : t.chain)
        {
            if (slot->bypass) continue;
            if (slot->wet < 1.0f) { error = "'" + slot->plugin + "' is mixed at " + juce::String (juce::roundToInt (slot->wet * 100.0f)) + "%: a clip's effects are always 100% wet. Set it to 100% first."; return false; }
            specs.push_back ({ slot->plugin, session.stateOf (*slot) });
        }
        if (specs.empty()) { error = "Track '" + t.name + "' has no plugin that is on."; return false; }
        return true;
    }

    // Renders a chain onto a clip. The clip's ORIGINAL file (never its last render) goes through fresh private instances in order, in
    // blocks of kBlockSize, with the chain's latency taken off the front, so the output is exactly as long as the original; the render
    // runs outside the lock, and a clip that changed meanwhile is refused. The result is a new WAV beside the project (`folder`, which the
    // caller picks), which the clip then plays; an empty `specs` restores the original. A dry run resolves and checks the plugins and
    // changes nothing. A clip that is stretched keeps its stretch, rendered again from the new audio.
    bool setClipEffects (int track, int clip, const std::vector<ClipEffectSpec>& specs, const juce::File& folder, bool dryRun,
                         ClipEffectsResult& result, juce::String& error)
    {
        // what the render needs, read under the lock
        juce::File original, fileBefore, folderUse = folder;
        std::shared_ptr<const juce::AudioBuffer<float>> audioBefore, sourceBefore;
        juce::String clipName, trackName;
        juce::int64 oldOffset = 0, oldLength = 0, oldFadeIn = 0, oldFadeOut = 0;
        std::size_t oldEnvCount = 0, oldFxCount = 0;
        juce::File oldFxOriginal;
        double rate = 0.0;
        int trackNumber = track;
        StretchParams stretchParams;
        bool stretched = false, hadEffects = false;
        {
            const juce::ScopedLock sl (session.lock);
            if (session.renderBusy.load()) { error = "A render is running: wait for it or cancel it first."; return false; }
            if (session.recording.load()) { error = "A take is recording: stop recording, then set the clip's effects."; return false; }
            if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
            auto& t = *session.tracks[(size_t) track];
            trackName = t.name;
            if (t.isBus()) { error = "Track '" + t.name + "' is a bus: it has no clips, so it has no clip effects."; return false; }
            if (t.isMidi) { error = "Track '" + t.name + "' is a MIDI track: it has no audio clips to process."; return false; }
            if (t.frozen) { error = "Track '" + t.name + "' is frozen: unfreeze it first, its audio is baked in and cannot take effects."; return false; }
            Clip* c = clipAt (track, clip, error);
            if (c == nullptr) return false;
            clipName = c->name;
            // a clip with effects renders from its original, so a lost render can be made again or the original restored
            if (c->audio == nullptr && c->fx.empty()) { error = "Clip '" + c->name + "' has no audio: its file is missing. Put the file back where the project expects it, then set its effects."; return false; }
            for (const auto& s : specs)
                if (! session.catalog.has (s.plugin))
                { error = "No plugin named '" + s.plugin + "' is installed: it cannot go in a clip's chain (list_plugins names the installed ones)."; return false; }
            hadEffects = ! c->fx.empty();
            if (specs.empty() && ! hadEffects)
                return true; // nothing to restore: no change and no undo step
            rate = session.sampleRate;
            original = hadEffects ? c->fxOriginal : c->file;
            fileBefore = c->file;
            audioBefore = c->audio;
            sourceBefore = c->source;
            oldOffset = c->offset;
            oldLength = c->length;
            oldFadeIn = c->fadeIn;
            oldFadeOut = c->fadeOut;
            oldEnvCount = c->gainEnv.size();
            oldFxCount = c->fx.size();
            oldFxOriginal = c->fxOriginal;
            stretched = c->isStretched();
            stretchParams.ratio = c->stretch;
            stretchParams.pitch = c->pitch;
            stretchParams.fast = c->stretchFast;
            stretchParams.warp = c->warp;
        }
        result = {};
        result.original = original;

        // the original, as the project's pool reads it at the session's rate
        juce::String loadErr;
        const auto originalAudio = session.loadPooled (original, loadErr);
        if (originalAudio == nullptr)
        { error = "Clip '" + clipName + "': its original audio cannot be read (" + loadErr + "); nothing was changed."; return false; }
        const juce::int64 length = originalAudio->getNumSamples();
        result.samples = length;

        // the private instances, in order, made the way a track's are (a plugin that cannot run stereo is refused with its reason)
        std::vector<std::unique_ptr<Slot>> slots;
        std::vector<ClipEffect> newFx;
        const auto releaseAll = [&slots]
        {
            for (auto& s : slots)
                if (s->instance != nullptr) s->instance->releaseResources();
            slots.clear();
        };
        for (const auto& spec : specs)
        {
            juce::String problem;
            auto slot = session.makeSlot (spec.plugin, spec.state.getSize() > 0 ? &spec.state : nullptr, problem, rate, false);
            if (slot == nullptr)
            {
                releaseAll();
                error = "Clip '" + clipName + "': " + problem + "; nothing was changed.";
                return false;
            }
            slot->instance->setPlayHead (nullptr); // the render reads no transport: the same bytes whatever the playhead is
            slot->instance->releaseResources();    // an offline render: prepared again in non-realtime mode, as a mix render is
            slot->instance->setNonRealtime (true);
            slot->instance->prepareToPlay (rate, kBlockSize);
            ClipEffect fx;
            fx.plugin = spec.plugin;
            slot->instance->getStateInformation (fx.state); // the whole state, so a re-apply or a save gives the same plugin back
            newFx.push_back (std::move (fx));
            result.names.add (spec.plugin);
            slots.push_back (std::move (slot));
        }

        if (dryRun)
        {
            releaseAll();
            return true;
        }

        // the render: the original plus the chain's latency of silence, through the chain block by block; the first `latency` samples of
        // the chain's output are the latency and are not kept, and the output stops where the original does
        std::shared_ptr<const juce::AudioBuffer<float>> effectsAudio;
        if (! slots.empty())
        {
            juce::int64 latency = 0;
            for (const auto& s : slots)
                latency += s->latency();
            auto out = std::make_shared<juce::AudioBuffer<float>> (2, (int) length);
            out->clear();
            juce::AudioBuffer<float> work (2, kBlockSize);
            juce::MidiBuffer midi;
            const juce::int64 total = length + latency;
            slowly ([&]
            {
                for (juce::int64 pos = 0; pos < total; pos += kBlockSize)
                {
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        float* d = work.getWritePointer (ch);
                        const float* src = originalAudio->getReadPointer (juce::jmin (ch, originalAudio->getNumChannels() - 1));
                        for (int i = 0; i < kBlockSize; ++i)
                        {
                            const juce::int64 t = pos + i;
                            const float x = t < length ? src[t] : 0.0f;
                            d[i] = std::isfinite (x) ? x : 0.0f;
                        }
                    }
                    for (auto& s : slots)
                    {
                        s->instance->processBlock (work, midi);
                        midi.clear();
                        for (int ch = 0; ch < 2; ++ch)
                        {
                            float* d = work.getWritePointer (ch);
                            for (int i = 0; i < kBlockSize; ++i)
                                if (! std::isfinite (d[i])) d[i] = 0.0f;
                        }
                    }
                    for (int i = 0; i < kBlockSize; ++i)
                    {
                        const juce::int64 o = pos + i - latency;
                        if (o >= 0 && o < length)
                            for (int ch = 0; ch < 2; ++ch)
                                out->setSample (ch, (int) o, work.getSample (ch, i));
                    }
                }
            });
            releaseAll();
            effectsAudio = out;
        }

        // the rendered audio goes to a new file (never an old one: undo needs the files it refers to) and is read back as a project
        // would read it, so the clip plays what the project will load
        std::shared_ptr<const juce::AudioBuffer<float>> playAudio;
        juce::File wavFile;
        if (effectsAudio != nullptr)
        {
            folderUse.createDirectory();
            const auto base = juce::String (trackNumber + 1).paddedLeft ('0', 2) + "-" + juce::File::createLegalFileName (trackName.isNotEmpty() ? trackName : "Track")
                              + "-" + juce::File::createLegalFileName (clipName.isNotEmpty() ? clipName : "Clip") + "-fx";
            wavFile = folderUse.getNonexistentChildFile (base, ".wav", false);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream (wavFile.createOutputStream());
            if (stream == nullptr) { error = "Cannot write " + wavFile.getFullPathName() + "; nothing was changed."; return false; }
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                                                           .withSampleRate (rate)
                                                           .withNumChannels (2)
                                                           .withBitsPerSample (32)
                                                           .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            if (writer == nullptr)
            {
                stream.reset();
                wavFile.deleteFile();
                error = "Cannot create a WAV writer for " + wavFile.getFileName() + "; nothing was changed.";
                return false;
            }
            const bool written = writer->writeFromAudioSampleBuffer (*effectsAudio, 0, (int) length);
            writer.reset(); // the file is closed before it is read back
            if (! written)
            {
                wavFile.deleteFile();
                error = "Writing " + wavFile.getFileName() + " failed; nothing was changed.";
                return false;
            }
            playAudio = session.loadPooled (wavFile, loadErr);
            if (playAudio == nullptr)
            {
                wavFile.deleteFile();
                error = "The rendered file " + wavFile.getFileName() + " cannot be read back (" + loadErr + "); nothing was changed.";
                return false;
            }
            result.file = wavFile;
        }
        else
        {
            playAudio = originalAudio; // a restore: the original, as the pool holds it
        }

        // a stretched clip is stretched again from the audio it plays now (outside the lock, as stretchClip does)
        std::shared_ptr<const juce::AudioBuffer<float>> stretchedAudio;
        if (stretched)
        {
            const std::vector<pdsp::WarpAnchor> map = stretchMap (length, stretchParams.ratio, stretchParams.warp);
            {
                const juce::ScopedLock sl (session.lock);
                stretchedAudio = session.findStretched (playAudio, rate, stretchParams.ratio, stretchParams.pitch, stretchParams.fast, stretchParams.warp);
            }
            if (stretchedAudio == nullptr)
            {
                slowly ([&] { stretchedAudio = renderStretched (*playAudio, map, stretchParams.pitch, stretchParams.fast, rate); });
                const juce::ScopedLock sl (session.lock);
                session.rememberStretched (playAudio, rate, stretchParams.ratio, stretchParams.pitch, stretchParams.fast, stretchParams.warp, stretchedAudio);
            }
        }

        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        const bool changed = c == nullptr || session.sampleRate != rate || c->audio != audioBefore || c->file != fileBefore
                             || c->source != sourceBefore || c->offset != oldOffset || c->length != oldLength || c->fadeIn != oldFadeIn
                             || c->fadeOut != oldFadeOut || c->gainEnv.size() != oldEnvCount || c->fx.size() != oldFxCount || c->fxOriginal != oldFxOriginal;
        if (changed)
        {
            if (c != nullptr) error = "Clip '" + c->name + "' changed while its effects were rendered; nothing was changed. Try again.";
            if (wavFile != juce::File()) wavFile.deleteFile(); // the render is not used
            result.file = juce::File();
            return false;
        }
        auto before = captureIfNeeded (kNoMidi);
        c->fxOriginal = specs.empty() ? juce::File() : original;
        c->fx = specs.empty() ? std::vector<ClipEffect>() : newFx;
        c->file = specs.empty() ? original : wavFile;
        if (stretched)
        {
            c->source = playAudio;
            c->audio = stretchedAudio;
        }
        else
        {
            c->source = nullptr;
            c->audio = playAudio;
        }
        record (before, specs.empty() ? "Restore clip" : "Clip effects");
        return true;
    }

    // The stretch a request asks for. At most one length form is set (the tool checks that): `ratio` relative to the source, `lengthSeconds`
    // the wanted length of the clip as it plays, or `fromBpm` and `toBpm` (the ratio is from / to). With none, the ratio stays and so does the
    // warp; the warp is dropped by any length form, since its anchors were for the old length. Pitch and quality keep the clip's when unset.
    struct StretchRequest
    {
        std::optional<double> ratio, lengthSeconds, fromBpm, toBpm, pitch;
        std::optional<bool> fast;
    };

    struct StretchOutcome
    {
        StretchResult result;
        double pitch = 0.0;
        bool fast = false;
    };

    bool stretchClipBy (int track, int clip, const StretchRequest& req, bool dryRun, StretchOutcome& out, juce::String& error)
    {
        StretchParams p;
        {
            const juce::ScopedLock sl (session.lock);
            Clip* c = clipAt (track, clip, error);
            if (c == nullptr) return false;
            const bool lengthForm = req.ratio.has_value() || req.lengthSeconds.has_value() || (req.fromBpm.has_value() && req.toBpm.has_value());
            p.ratio = c->stretch;
            if (req.ratio)
                p.ratio = *req.ratio;
            else if (req.lengthSeconds)
                p.ratio = c->stretch * (*req.lengthSeconds * session.sampleRate) / (double) juce::jmax ((juce::int64) 1, c->length);
            else if (req.fromBpm && req.toBpm)
                p.ratio = *req.fromBpm / *req.toBpm;
            p.pitch = req.pitch ? *req.pitch : c->pitch;
            p.fast = req.fast ? *req.fast : c->stretchFast;
            if (! lengthForm)
                p.warp = c->warp;
        }
        out.pitch = p.pitch;
        out.fast = p.fast;
        return stretchClip (track, clip, p, dryRun, out.result, error);
    }

    // The transients of a clip's played part (the audio from `from`, `count` samples), as indices from `from`. The audio of a clip is
    // immutable once it is shared, so the analysis needs no lock.
    static std::vector<juce::int64> playedTransients (const juce::AudioBuffer<float>& audio, juce::int64 from, juce::int64 count, double rate, double sensitivity)
    {
        std::vector<const float*> channels;
        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            channels.push_back (audio.getReadPointer (ch) + from);
        if (channels.empty() || count < 1)
            return {};
        const auto found = pdsp::detectTransients (channels, count, rate, sensitivity);
        return { found.begin(), found.end() }; // int64_t is not juce::int64 on Linux
    }

    // The transients of a clip's played part, as timeline samples (the clip plays audio sample `offset` at `start`). Read only.
    bool transientsOf (int track, int clip, double sensitivity, std::vector<juce::int64>& timeline, juce::String& error)
    {
        std::shared_ptr<const juce::AudioBuffer<float>> audio;
        juce::int64 start = 0, offset = 0, length = 0;
        double rate = 0.0;
        {
            const juce::ScopedLock sl (session.lock);
            if (isTrack (track) && session.tracks[(size_t) track]->isMidi) { error = "Track '" + session.tracks[(size_t) track]->name + "' is a MIDI track: it has no audio clips."; return false; }
            Clip* c = clipAt (track, clip, error);
            if (c == nullptr) return false;
            if (c->audio == nullptr) { error = "Clip '" + c->name + "' has no audio: its file is missing. Put the file back where the project expects it, then try again."; return false; }
            audio = c->audio;
            start = c->start;
            offset = c->offset;
            length = c->length;
            rate = session.sampleRate;
        }
        if (offset < 0 || length < 1 || offset + length > audio->getNumSamples()) { error = "The clip plays past the end of its audio; nothing was read."; return false; }
        timeline.clear();
        for (const auto i : playedTransients (*audio, offset, length, rate, sensitivity))
            timeline.push_back (start + i);
        return true;
    }

    // Strip silence: the sounding regions of a clip's played part (pdsp::soundingRegions) replace the clip, one clip per region, each at its
    // own place on the timeline. Each cut edge gets a fade of fadeMs; an outer edge keeps the clip's own fade. dryRun reports and changes nothing.
    struct SilenceParams
    {
        double thresholdDb = -50.0, minSilenceMs = 200.0, padMs = 10.0, fadeMs = 5.0;
    };

    struct SilenceResult
    {
        juce::int64 start = 0;              // the clip's start; a region's timeline start is start + region.start
        std::vector<pdsp::Region> regions;  // in samples of the played part
        bool nothingToCut = false;          // one region that covers the whole played part: the clip is left as it is
    };

    bool stripSilence (int track, int clip, const SilenceParams& p, bool dryRun, SilenceResult& out, juce::String& error)
    {
        if (! std::isfinite (p.thresholdDb) || p.thresholdDb > 0.0 || p.thresholdDb < -120.0) { error = "'threshold_db' must be from -120 to 0 dB."; return false; }
        if (! std::isfinite (p.minSilenceMs) || p.minSilenceMs < 0.0 || p.minSilenceMs > 60000.0) { error = "'min_silence_ms' must be from 0 to 60000."; return false; }
        if (! std::isfinite (p.padMs) || p.padMs < 0.0 || p.padMs > 1000.0) { error = "'pad_ms' must be from 0 to 1000."; return false; }
        if (! std::isfinite (p.fadeMs) || p.fadeMs < 0.0 || p.fadeMs > 1000.0) { error = "'fade_ms' must be from 0 to 1000."; return false; }

        std::shared_ptr<const juce::AudioBuffer<float>> audio;
        juce::String name;
        juce::int64 start = 0, offset = 0, length = 0, fadeIn = 0, fadeOut = 0;
        double rate = 0.0;
        {
            const juce::ScopedLock sl (session.lock);
            if (isTrack (track) && session.tracks[(size_t) track]->isMidi) { error = "Track '" + session.tracks[(size_t) track]->name + "' is a MIDI track: it has no audio clips to strip."; return false; }
            Clip* c = clipAt (track, clip, error);
            if (c == nullptr) return false;
            if (c->audio == nullptr) { error = "Clip '" + c->name + "' has no audio: its file is missing. Put the file back where the project expects it, then try again."; return false; }
            audio = c->audio;
            name = c->name;
            start = c->start;
            offset = c->offset;
            length = c->length;
            fadeIn = c->fadeIn;
            fadeOut = c->fadeOut;
            rate = session.sampleRate;
        }
        if (offset < 0 || length < 1 || offset + length > audio->getNumSamples()) { error = "The clip plays past the end of its audio; nothing was changed."; return false; }

        std::vector<const float*> channels;
        for (int ch = 0; ch < audio->getNumChannels(); ++ch)
            channels.push_back (audio->getReadPointer (ch) + offset);
        const auto regions = pdsp::soundingRegions (channels, length, rate, p.thresholdDb, p.minSilenceMs, p.padMs, p.padMs);
        if (regions.empty())
        {
            error = "Clip '" + name + "' is below " + juce::String (p.thresholdDb, 1) + " dB throughout, so stripping it would leave nothing. Use delete_clip to remove it, or a lower threshold_db.";
            return false;
        }
        out.start = start;
        out.regions = regions;
        out.nothingToCut = regions.size() == 1 && regions[0].start <= 0 && regions[0].end >= length;
        if (dryRun || out.nothingToCut)
            return true;

        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        if (c->audio != audio || c->start != start || c->offset != offset || c->length != length || c->fadeIn != fadeIn || c->fadeOut != fadeOut)
        {
            error = "Clip '" + c->name + "' changed while its silence was read; nothing was changed. Try again.";
            return false;
        }
        const juce::int64 fadeSamples = (juce::int64) std::llround (p.fadeMs * 0.001 * rate);
        std::vector<Clip> pieces;
        for (const auto& r : regions)
        {
            Clip piece = *c; // as split does: the layer, the gain line, the mute, the stretch and the take all stay
            piece.offset = offset + r.start;
            piece.length = r.end - r.start;
            session.placeStart (piece.start, piece.beatTicks, piece.beatLocked, start + r.start);
            piece.fadeIn = juce::jlimit ((juce::int64) 0, piece.length, r.start == 0 ? fadeIn : fadeSamples);
            piece.fadeOut = juce::jlimit ((juce::int64) 0, piece.length - piece.fadeIn, r.end == length ? fadeOut : fadeSamples);
            pieces.push_back (std::move (piece));
        }
        auto before = captureIfNeeded (kNoMidi);
        auto& clips = session.tracks[(size_t) track]->clips;
        clips.erase (clips.begin() + clip);
        clips.insert (clips.begin() + clip, std::make_move_iterator (pieces.begin()), std::make_move_iterator (pieces.end()));
        record (before, "Strip silence");
        return true;
    }

    // Conform to tempo: every unmuted audio clip of a track is warped so that its transients land on the nearest line of `grid`. Each clip's
    // warp anchors are in source samples; a transient within 10 ms of the clip's start moves the clip instead, so it sits on its line.
    struct ConformMove
    {
        juce::int64 from = 0, to = 0; // timeline samples
    };

    struct ConformSkip
    {
        juce::int64 at = 0;           // timeline sample of the transient
        juce::String why;
    };

    struct ConformClip
    {
        int clip = 0;
        bool clipMoved = false;
        juce::int64 clipFrom = 0, clipTo = 0;
        std::vector<ConformMove> moves;
        std::vector<ConformSkip> skipped;
        StretchParams params;
    };

    // Plans first and changes nothing when a plan is refused; then (not on dryRun) moves and stretches the clips in one undo step.
    bool conformToTempo (int track, Grid grid, double sensitivity, bool dryRun, std::vector<ConformClip>& out, juce::String& error)
    {
        struct Snap
        {
            int clip = 0;
            juce::String name;
            std::shared_ptr<const juce::AudioBuffer<float>> audio, source;
            juce::int64 start = 0, offset = 0, length = 0, srcLen = 0;
            double stretch = 1.0, pitch = 0.0;
            bool fast = false;
            std::vector<StretchWarp> warp;
            std::vector<juce::int64> transients; // indices from the played part's start
        };
        std::vector<Snap> snaps;
        double rate = 0.0;
        {
            const juce::ScopedLock sl (session.lock);
            if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
            const auto& trk = *session.tracks[(size_t) track];
            if (trk.isMidi) { error = "Track '" + trk.name + "' is a MIDI track: it has no audio clips to conform."; return false; }
            rate = session.sampleRate;
            for (int i = 0; i < (int) trk.clips.size(); ++i)
            {
                const Clip& c = trk.clips[(size_t) i];
                if (c.mute) continue;
                if (c.audio == nullptr) { error = "Clip '" + c.name + "' has no audio: its file is missing. Put the file back where the project expects it, then conform."; return false; }
                Snap s;
                s.clip = i;
                s.name = c.name;
                s.audio = c.audio;
                s.source = c.source != nullptr ? c.source : c.audio;
                s.start = c.start;
                s.offset = c.offset;
                s.length = c.length;
                s.srcLen = s.source->getNumSamples();
                s.stretch = c.stretch;
                s.pitch = c.pitch;
                s.fast = c.stretchFast;
                s.warp = c.warp;
                snaps.push_back (std::move (s));
            }
        }
        if (snaps.empty()) { error = "Track " + juce::String (track) + " has no unmuted audio clip to conform."; return false; }

        for (auto& s : snaps)
        {
            if (s.offset < 0 || s.length < 1 || s.offset + s.length > s.audio->getNumSamples()) { error = "Clip '" + s.name + "' plays past the end of its audio; nothing was changed."; return false; }
            s.transients = playedTransients (*s.audio, s.offset, s.length, rate, sensitivity);
        }

        std::vector<ConformClip> plans;
        {
            const juce::ScopedLock sl (session.lock);
            for (const auto& s : snaps)
            {
                Clip* c = clipAt (track, s.clip, error);
                if (c == nullptr) return false;
                if (c->audio != s.audio || c->start != s.start || c->offset != s.offset || c->length != s.length || c->stretch != s.stretch)
                {
                    error = "Clip '" + c->name + "' changed while its transients were read; nothing was changed. Try again.";
                    return false;
                }
            }

            for (const auto& s : snaps)
            {
                ConformClip plan;
                plan.clip = s.clip;
                plan.clipFrom = s.start;
                plan.clipTo = s.start;
                const auto targetOf = [&] (juce::int64 at) { return (juce::int64) std::llround (session.tempo.snapSample ((double) at, grid)); };
                const auto curMap = stretchMap (s.srcLen, s.stretch, s.warp);
                const juce::int64 sEnd = (juce::int64) std::llround (pdsp::unmapPosition (curMap, (double) (s.offset + s.length)));
                juce::int64 start = s.start;
                std::size_t first = 0;

                if (! s.transients.empty() && s.transients[0] < (juce::int64) std::llround (0.010 * rate))
                {
                    const juce::int64 at0 = s.start + s.transients[0];
                    const juce::int64 to0 = targetOf (at0);
                    const juce::int64 newStart = s.start + (to0 - at0);
                    first = 1;
                    if (newStart < 0)
                        plan.skipped.push_back ({ at0, "moving the clip to put it on the grid would start it before 0" });
                    else
                    {
                        start = newStart;
                        plan.clipMoved = newStart != s.start;
                        plan.clipTo = newStart;
                        plan.moves.push_back ({ at0, to0 });
                    }
                }

                std::vector<StretchWarp> anchors;
                const juce::int64 sOff = (juce::int64) std::llround (pdsp::unmapPosition (curMap, (double) s.offset));
                juce::int64 prevS = 0, prevOut = 0;
                if (sOff > 0)
                {
                    anchors.push_back (StretchWarp { sOff, s.offset });
                    prevS = sOff;
                    prevOut = s.offset;
                }
                for (std::size_t i = first; i < s.transients.size(); ++i)
                {
                    const juce::int64 at = start + s.transients[i];
                    const juce::int64 to = targetOf (at);
                    const juce::int64 sI = (juce::int64) std::llround (pdsp::unmapPosition (curMap, (double) (s.offset + s.transients[i])));
                    const juce::int64 outI = s.offset + (to - start);
                    if (sI >= sEnd) { plan.skipped.push_back ({ at, "it is past the end of the played part" }); continue; }
                    if (sI <= prevS) { plan.skipped.push_back ({ at, "it is on the same source sample as the one before" }); continue; }
                    if (outI <= prevOut) { plan.skipped.push_back ({ at, "its grid line does not come after the previous transient's" }); continue; }
                    const double segment = (double) (outI - prevOut) / (double) (sI - prevS);
                    if (segment < 0.25 || segment > 4.0)
                    {
                        plan.skipped.push_back ({ at, "the stretch of the part before it would be " + juce::String (segment, 3) + " (0.25 to 4 allowed)" });
                        continue;
                    }
                    anchors.push_back (StretchWarp { sI, outI });
                    prevS = sI;
                    prevOut = outI;
                    plan.moves.push_back ({ at, to });
                }

                if (sEnd <= prevS) { error = "Clip '" + s.name + "' is too short to conform; nothing was changed."; return false; }
                const double outEnd = (double) prevOut + (double) (sEnd - prevS) * s.stretch;
                if (sEnd < s.srcLen)
                    anchors.push_back (StretchWarp { sEnd, (juce::int64) std::llround (outEnd) });
                plan.params.ratio = (outEnd + (double) (s.srcLen - sEnd) * s.stretch) / (double) s.srcLen;
                plan.params.pitch = s.pitch;
                plan.params.fast = s.fast;
                plan.params.warp = anchors;

                const juce::String why = stretchProblem (s.srcLen, rate, plan.params.ratio, plan.params.pitch, plan.params.warp);
                if (why.isNotEmpty()) { error = "Cannot conform clip '" + s.name + "': " + why + ". Nothing was changed."; return false; }
                plans.push_back (std::move (plan));
            }
        }

        if (! dryRun)
        {
            // every plan was checked above, so a failure from here on is not expected; if one happens, the earlier clips are put back
            Gesture gesture (*this, "Conform to tempo");
            const auto was = session.captureEdit();
            const auto putBack = [&]
            {
                const juce::ScopedLock sl (session.lock);
                session.restoreEdit (was);
                return false;
            };
            for (const auto& plan : plans)
            {
                if (plan.clipMoved && ! moveClip (track, plan.clip, plan.clipTo, error))
                    return putBack();
                StretchResult r;
                if (! stretchClip (track, plan.clip, plan.params, false, r, error))
                    return putBack();
            }
        }
        out = std::move (plans);
        return true;
    }

    // The clip's gain, clamped to -100..+24 dB.
    bool setClipGain (int track, int clip, float db, juce::String& error)
    {
        if (! std::isfinite (db)) { error = "Clip gain must be a finite number."; return false; }
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        const float gain = juce::jlimit (-100.0f, 24.0f, db);
        if (same (gain, c->gainDb)) return true;
        auto before = captureIfNeeded (kNoMidi);
        c->gainDb = gain;
        record (before, "Clip gain");
        return true;
    }

    // Both fades, in samples. Each is clamped to 0..length, and the fade out to what the fade in leaves (fadeIn + fadeOut <= length).
    bool setClipFades (int track, int clip, juce::int64 fadeIn, juce::int64 fadeOut, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        const juce::int64 in = juce::jlimit ((juce::int64) 0, c->length, fadeIn);
        const juce::int64 out = juce::jmin (juce::jlimit ((juce::int64) 0, c->length, fadeOut), c->length - in);
        if (in == c->fadeIn && out == c->fadeOut) return true;
        auto before = captureIfNeeded (kNoMidi);
        c->fadeIn = in;
        c->fadeOut = out;
        record (before, "Clip fades");
        return true;
    }

    bool setClipMute (int track, int clip, bool mute, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        if (mute == c->mute) return true;
        auto before = captureIfNeeded (kNoMidi);
        c->mute = mute;
        record (before, mute ? "Mute clip" : "Unmute clip");
        return true;
    }

    bool renameClip (int track, int clip, const juce::String& name, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        const auto text = name.trim();
        if (text.isEmpty()) { error = "The name is empty."; return false; }
        if (text == c->name) return true;
        auto before = captureIfNeeded (kNoMidi);
        c->name = text;
        record (before, "Rename clip");
        return true;
    }

    // ---- layers, crossfades and the clip gain line (F3) -----------------------------------------------------------------------------
    // Raises a clip above every other clip of its track, or lowers it below them: one undo step each. Already there: nothing changes.
    bool raiseClipToTop (int track, int clip, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        if (isOnTopLocked (track, clip)) return true;
        auto before = captureIfNeeded (kNoMidi);
        c->layer = session.nextLayerLocked (track);
        record (before, "Raise clip");
        return true;
    }

    bool lowerClipToBottom (int track, int clip, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        if (isAtBottomLocked (track, clip)) return true;
        const auto& clips = session.tracks[(size_t) track]->clips;
        int lowest = c->layer;
        for (const auto& other : clips)
            lowest = juce::jmin (lowest, other.layer);
        auto before = captureIfNeeded (kNoMidi);
        c->layer = lowest - 1; // a negative layer is allowed: the file keeps it
        record (before, "Lower clip");
        return true;
    }

    // Switches layered mode for the whole session (structural undo: the project XML carries the flag). Returns false only when the
    // setting is already that, which changes nothing.
    bool setLayered (bool on)
    {
        {
            const juce::ScopedLock sl (session.lock);
            if (session.layered == on) return true;
        }
        auto before = captureStructuralXml();
        {
            const juce::ScopedLock sl (session.lock);
            session.layered = on;
            if (! on) session.punchOn = false; // a punch needs layers (setPunch): it goes off with them, in the same undo step
            session.dirty = true;
            session.publishPlaybackSnapshotLocked();
            session.bumpRevision();
        }
        recordStructural (std::move (before), on ? "Layered clips on" : "Layered clips off");
        return true;
    }

    // The crossfade length at each layer's edge, 0..2000 ms (structural undo, as setLayered).
    bool setCrossfadeMs (int ms, juce::String& error)
    {
        if (ms < 0 || ms > 2000) { error = "The crossfade length must be 0 to 2000 ms."; return false; }
        {
            const juce::ScopedLock sl (session.lock);
            if (session.crossfadeMs == ms) return true;
        }
        auto before = captureStructuralXml();
        {
            const juce::ScopedLock sl (session.lock);
            session.crossfadeMs = ms;
            session.updateCrossfadeLocked();
            session.dirty = true;
            session.publishPlaybackSnapshotLocked();
            session.bumpRevision();
        }
        recordStructural (std::move (before), "Crossfade length");
        return true;
    }

    // The clip gain line. A point is a SOURCE sample (`at`, the one `offset` counts in) and a gain in dB, clamped to -60..+12. The line
    // is kept sorted by `at`. A point at a sample that already has one replaces its dB. Returns the point's index on the line, or -1.
    int addClipGainPoint (int track, int clip, juce::int64 at, float db, juce::String& error)
    {
        if (! std::isfinite (db)) { error = "A gain point must be a finite dB value."; return -1; }
        if (at < 0) { error = "A gain point must be at a source sample of 0 or later."; return -1; }
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return -1;
        const float value = juce::jlimit (-60.0f, 12.0f, db);
        auto& pts = c->gainEnv;
        const auto it = gainPointPosition (pts, at);
        const bool exists = it != pts.end() && it->at == at;
        if (exists && same (it->db, value))
            return (int) (it - pts.begin());
        auto before = captureIfNeeded (kNoMidi);
        int index = (int) (it - pts.begin());
        if (exists)
            it->db = value;
        else
            pts.insert (it, ClipGainPoint { at, value });
        record (before, "Add gain point");
        return index;
    }

    // Moves point `point` of the line to another source sample and dB (clamped as addClipGainPoint). Returns its new index, or -1. A sample
    // that has another point is not taken: the moved one stops beside it, on the side it came from, so a drag across a point never eats it.
    int moveClipGainPoint (int track, int clip, int point, juce::int64 at, float db, juce::String& error)
    {
        if (! std::isfinite (db)) { error = "A gain point must be a finite dB value."; return -1; }
        if (at < 0) { error = "A gain point must be at a source sample of 0 or later."; return -1; }
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return -1;
        auto& pts = c->gainEnv;
        if (! juce::isPositiveAndBelow (point, (int) pts.size())) { error = "No gain point " + juce::String (point) + " on that clip."; return -1; }
        const float value = juce::jlimit (-60.0f, 12.0f, db);
        if (pts[(size_t) point].at == at && same (pts[(size_t) point].db, value))
            return point;
        const auto from = pts[(size_t) point].at;
        const auto taken = [&pts, point] (juce::int64 sample)
        {
            for (size_t i = 0; i < pts.size(); ++i)
                if ((int) i != point && pts[i].at == sample) return true;
            return false;
        };
        while (at != from && taken (at)) // ends at `from` at the latest, which is the point's own sample
            at += from < at ? -1 : 1;
        if (pts[(size_t) point].at == at && same (pts[(size_t) point].db, value))
            return point;
        auto before = captureIfNeeded (kNoMidi);
        pts.erase (pts.begin() + point);
        const auto it = gainPointPosition (pts, at);
        const int index = (int) (it - pts.begin());
        pts.insert (it, ClipGainPoint { at, value });
        record (before, "Move gain point");
        return index;
    }

    bool removeClipGainPoint (int track, int clip, int point, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        auto& pts = c->gainEnv;
        if (! juce::isPositiveAndBelow (point, (int) pts.size())) { error = "No gain point " + juce::String (point) + " on that clip."; return false; }
        auto before = captureIfNeeded (kNoMidi);
        pts.erase (pts.begin() + point);
        record (before, "Delete gain point");
        return true;
    }

    // Takes the whole gain line off the clip (one undo step; nothing if it had none).
    bool clearClipGain (int track, int clip, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        Clip* c = clipAt (track, clip, error);
        if (c == nullptr) return false;
        if (c->gainEnv.empty()) return true;
        auto before = captureIfNeeded (kNoMidi);
        c->gainEnv.clear();
        record (before, "Clear clip gain");
        return true;
    }

    bool relinkMissingAudio (const juce::File& oldFile, const juce::File& newFile, int& relinkedCount, juce::String& error)
    {
        return relinkClipOrMatching (-1, -1, oldFile, newFile, relinkedCount, error);
    }

    // `relinked`: how many clips were (every missing clip of the same file is).
    bool relinkClipAudio (int track, int clip, const juce::File& newFile, juce::String& error, int* relinked = nullptr)
    {
        int relinkedCount = 0;
        const struct Tell { int& n; int* out; ~Tell() { if (out != nullptr) *out = n; } } tell { relinkedCount, relinked };
        juce::File oldFile;
        {
            const juce::ScopedLock sl (session.lock);
            Clip* c = clipAt (track, clip, error);
            if (c == nullptr) return false;
            oldFile = c->file;
        }
        return relinkClipOrMatching (track, clip, oldFile, newFile, relinkedCount, error);
    }

    int rescanMissingAudio (const juce::File& searchRoot, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        auto before = captureIfNeeded (kNoMidi);
        const int relinked = session.rescanMissingAudioLocked (searchRoot, error);
        if (relinked > 0)
            record (before, "Rescan missing audio");
        return relinked;
    }

    // ---- Standard MIDI Files (F1) ---------------------------------------------------------------------------------------------
    // Reads a .mid file into the timeline as one undo step. intoTrack < 0: one new MIDI track per track of the file, its clip at
    // atSample. intoTrack >= 0: all the notes go into one clip on that MIDI track. useFileTempo sets the tempo at beat 0 and the
    // time signature from the file, inside the same step. Nothing changes when it returns false.
    bool importMidiFile (const juce::File& file, juce::int64 atSample, int intoTrack, bool useFileTempo, juce::String& error,
                         std::vector<int>* newTracks = nullptr)
    {
        std::vector<ImportedMidiTrack> imported;
        MidiTimeInfo time;
        if (! readMidiFile (file, imported, time, error))
            return false;
        if (imported.empty())
        {
            error = file.getFileName() + " has no notes to import.";
            return false;
        }
        {
            const juce::ScopedLock sl (session.lock);
            if (intoTrack >= 0 && (! isTrack (intoTrack) || ! session.tracks[(size_t) intoTrack]->isMidi))
            {
                error = isTrack (intoTrack) ? "Track " + juce::String (intoTrack) + " is not a MIDI track."
                                            : "No track " + juce::String (intoTrack);
                return false;
            }
            if (useFileTempo)
            {
                TempoMap probe = session.tempo;
                applyMidiTimeInfo (probe, time);
                TempoMap::Refusal refusal;
                if (frozenMoveRefused (session.relockBeats (probe, false), refusal)) { error = juce::String (refusal.why + " " + refusal.fix); return false; }
            }
        }

        auto before = captureStructuralXml();
        std::vector<int> touched;
        {
            const juce::ScopedLock sl (session.lock);
            // a new track sets the session's rate when there is none, so the tracks come first and the clip maths after
            std::vector<int> tracksForClips;
            if (intoTrack >= 0)
                tracksForClips.assign (1, intoTrack);
            else
                for (const auto& it : imported)
                    tracksForClips.push_back (session.addMidiTrack (it.name));

            if (useFileTempo)
            {
                TempoMap next = session.tempo;
                applyMidiTimeInfo (next, time);
                const auto sounding = session.soundingLocked();
                session.relockBeats (next, true);   // the clips already here follow, as in every tempo edit
                session.tempo = next;
                session.releaseStoppedLocked (sounding);   // this step does not go through record()
            }
            const TempoMap& map = session.tempo;

            const auto addClip = [&] (int track, const std::vector<MidiNote>& notes, const std::vector<MidiController>& controllers, const juce::String& name)
            {
                double lastEnd = 0.0;
                for (const auto& n : notes) lastEnd = std::max (lastEnd, n.startBeat + n.durationBeats);
                // whole bars, at least one, measured from the clip's start with the metres in force there
                const double startBeat = map.samplesToBeats ((double) atSample);
                const double lengthSamples = map.beatsToSamples (map.barsEndAfter (startBeat, lastEnd)) - map.beatsToSamples (startBeat);
                MidiClip mc;
                mc.name = name;
                mc.start = juce::jlimit ((juce::int64) 0, kMaxSafeSample, atSample);
                mc.length = juce::jlimit ((juce::int64) 1, kMaxSafeSample, (juce::int64) std::llround (lengthSamples));
                mc.notes = notes;
                mc.controllers = controllers;
                session.tracks[(size_t) track]->midiClips.push_back (std::move (mc));
            };

            if (intoTrack >= 0)
            {
                std::vector<MidiNote> all;
                std::vector<MidiController> allControllers;
                for (const auto& it : imported)
                {
                    all.insert (all.end(), it.notes.begin(), it.notes.end());
                    allControllers.insert (allControllers.end(), it.controllers.begin(), it.controllers.end());
                }
                sortControllers (allControllers);
                std::stable_sort (all.begin(), all.end(), [] (const MidiNote& a, const MidiNote& b) { return a.startBeat < b.startBeat; });
                addClip (intoTrack, all, allControllers, file.getFileNameWithoutExtension());
                touched.push_back (intoTrack);
            }
            else
            {
                for (size_t i = 0; i < imported.size(); ++i)
                {
                    addClip (tracksForClips[i], imported[i].notes, imported[i].controllers, imported[i].name);
                    touched.push_back (tracksForClips[i]);
                }
            }
            session.publishPlaybackSnapshotLocked();
            session.bumpRevision();
            session.dirty = true;
        }
        recordStructural (std::move (before), "Import MIDI");
        if (newTracks != nullptr)
            *newTracks = touched;
        return true;
    }

    // Writes the MIDI clips to a .mid file. Not an edit: no undo step. track < 0: every MIDI track's unmuted clips, at their
    // absolute beats. track >= 0, clip < 0: that track's unmuted clips. Both >= 0: that clip alone, from beat 0, cut at its end.
    bool exportMidi (const juce::File& file, int track, int clip, juce::String& error)
    {
        std::vector<ExportMidiTrack> out;
        TempoMap map;
        {
            const juce::ScopedLock sl (session.lock);
            map = session.tempo;
            if (track < 0)
            {
                if (clip >= 0) { error = "Give a track with a clip to export one clip."; return false; }
                for (const auto& t : session.tracks)
                {
                    if (! t->isMidi) continue;
                    ExportMidiTrack e;
                    e.name = t->name;
                    for (const auto& mc : t->midiClips)
                        if (! mc.mute) appendClipNotes (map, mc, true, e.notes, &e.controllers);
                    out.push_back (std::move (e));
                }
                if (out.empty()) { error = "There are no MIDI tracks to export."; return false; }
            }
            else
            {
                if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
                const auto& t = *session.tracks[(size_t) track];
                if (! t.isMidi) { error = "Track " + juce::String (track) + " is not a MIDI track."; return false; }
                ExportMidiTrack e;
                e.name = t.name;
                if (clip < 0)
                {
                    for (const auto& mc : t.midiClips)
                        if (! mc.mute) appendClipNotes (map, mc, true, e.notes, &e.controllers);
                }
                else
                {
                    const MidiClip* mc = midiClipAt (track, clip, error);
                    if (mc == nullptr) return false;
                    e.name = mc->name.isNotEmpty() ? mc->name : t.name;
                    appendClipNotes (map, *mc, false, e.notes, &e.controllers);
                }
                out.push_back (std::move (e));
            }
        }
        return writeMidiFile (file, out, map, error);
    }

    // ---- MIDI clips and notes -------------------------------------------------------------------------------------------------
    MidiClipRef addMidiClip (int track, juce::int64 start, juce::int64 length, const juce::String& name, juce::String& error)
    {
        if (length < 1) { error = "MIDI clip length must be at least 1 sample."; return {}; }
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return {}; }
        auto before = captureIfNeeded (track);
        auto& clips = session.tracks[(size_t) track]->midiClips;
        MidiClip mc;
        const auto trimmed = name.trim();
        mc.name = trimmed.isNotEmpty() ? trimmed : "MIDI " + juce::String ((int) clips.size() + 1);
        mc.start = juce::jlimit ((juce::int64) 0, kMaxSafeSample, start);
        mc.length = juce::jlimit ((juce::int64) 1, kMaxSafeSample, length);
        clips.push_back (std::move (mc));
        record (before, "Add MIDI clip");
        return { track, (int) clips.size() - 1 };
    }

    bool deleteMidiClip (int track, int clip, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (midiClipAt (track, clip, error) == nullptr) return false;
        auto before = captureIfNeeded (track);
        auto& clips = session.tracks[(size_t) track]->midiClips;
        clips.erase (clips.begin() + clip);
        record (before, "Delete MIDI clip");
        return true;
    }

    bool renameMidiClip (int track, int clip, const juce::String& name, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        const auto text = name.trim();
        if (text.isEmpty()) { error = "The name is empty."; return false; }
        if (text == mc->name) return true;
        auto before = captureIfNeeded (kNoMidi);
        mc->name = text;
        record (before, "Rename MIDI clip");
        return true;
    }

    // A muted MIDI clip plays no note and no controller, in any path (Session::collectMidiEvents); one that sounds now stops at once.
    bool setMidiClipMute (int track, int clip, bool mute, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        if (mc->mute == mute) return true;
        auto before = captureIfNeeded (track);
        mc->mute = mute;
        record (before, mute ? "Mute MIDI clip" : "Unmute MIDI clip");
        return true;
    }

    // Moves a MIDI clip to another MIDI track, at the end of its clips. On the same track it only moves (and keeps its index).
    MidiClipRef moveMidiClipToTrack (int track, int clip, int newTrack, juce::int64 newStart, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (midiClipAt (track, clip, error) == nullptr) return {};
        if (! isTrack (newTrack)) { error = "No track " + juce::String (newTrack); return {}; }
        if (newTrack == track)
            return moveMidiClip (track, clip, newStart, error) ? MidiClipRef { track, clip } : MidiClipRef {};
        if (session.tracks[(size_t) track]->frozen || session.tracks[(size_t) newTrack]->frozen) { error = "A frozen track plays its frozen audio: unfreeze the track before moving a clip off or onto it."; return {}; }
        if (! session.tracks[(size_t) newTrack]->isMidi) { error = "Track " + juce::String (newTrack) + " is not a MIDI track: a MIDI clip moves to MIDI tracks only."; return {}; }
        auto before = captureIfNeeded();
        auto& from = session.tracks[(size_t) track]->midiClips;
        MidiClip moved = from[(size_t) clip];
        from.erase (from.begin() + clip);
        session.placeStart (moved.start, moved.beatTicks, moved.beatLocked, juce::jlimit ((juce::int64) 0, kMaxSafeSample, newStart));
        auto& to = session.tracks[(size_t) newTrack]->midiClips;
        to.push_back (std::move (moved));
        record (before, "Move MIDI clip");
        return { newTrack, (int) to.size() - 1 };
    }

    bool moveMidiClip (int track, int clip, juce::int64 newStart, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        const juce::int64 start = juce::jlimit ((juce::int64) 0, kMaxSafeSample, newStart);
        if (start == mc->start) return true;
        auto before = captureIfNeeded (track);
        session.placeStart (mc->start, mc->beatTicks, mc->beatLocked, start);
        record (before, "Move MIDI clip");
        return true;
    }

    bool resizeMidiClip (int track, int clip, juce::int64 newLength, juce::String& error)
    {
        if (newLength < 1) { error = "MIDI clip length must be at least 1 sample."; return false; }
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        const juce::int64 len = juce::jlimit ((juce::int64) 1, kMaxSafeSample, newLength);
        if (len == mc->length) return true;
        auto before = captureIfNeeded (track);
        mc->length = len;
        record (before, "Resize MIDI clip");
        return true;
    }

    static bool sameControl (const MidiController& a, const MidiController& b) { return a.kind == b.kind && a.number == b.number && a.channel == b.channel; }

    // Moves the controllers `deltaBeats` earlier with the clip's left edge. Those that fall before the edge go, but the last value of each
    // one (its kind, number and channel) is still in force there, so it is set on the edge: a pedal held over the cut stays held.
    static void trimControllersStart (std::vector<MidiController>& list, double deltaBeats)
    {
        constexpr double kEdge = 1e-6;
        std::vector<MidiController> held, kept;
        for (auto c : list)
        {
            c.beat -= deltaBeats;
            if (c.beat >= -kEdge)
            {
                c.beat = juce::jmax (0.0, c.beat);
                kept.push_back (c);
                continue;
            }
            const auto found = std::find_if (held.begin(), held.end(), [&] (const MidiController& h) { return sameControl (h, c); });
            if (found == held.end()) held.push_back (c);
            else if (c.beat >= found->beat) *found = c;
        }
        std::vector<MidiController> out;
        for (auto h : held)
        {
            if (std::any_of (kept.begin(), kept.end(), [&] (const MidiController& k) { return k.beat <= kEdge && sameControl (k, h); }))
                continue;   // it is set again on the edge itself
            h.beat = 0.0;
            out.push_back (h);
        }
        out.insert (out.end(), kept.begin(), kept.end());
        list = std::move (out);
    }

    bool resizeMidiClipStart (int track, int clip, juce::int64 newStart, juce::String& error, const MidiClip* baseClip = nullptr)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        const juce::int64 baseStart = (baseClip != nullptr) ? baseClip->start : mc->start;
        const juce::int64 baseEnd = (baseClip != nullptr) ? baseClip->end() : mc->end();
        const juce::int64 start = juce::jlimit ((juce::int64) 0, juce::jmax ((juce::int64) 0, baseEnd - 1), newStart);
        if (start == mc->start && baseEnd == mc->end()) return true;
        auto before = captureIfNeeded (track);
        juce::int64 placed = mc->start;
        session.placeStart (placed, mc->beatTicks, mc->beatLocked, start); // a beat-locked start lands on its tick, and the notes move by that
        const double deltaBeats = session.tempo.samplesToBeats ((double) placed) - session.tempo.samplesToBeats ((double) baseStart);
        mc->length = baseEnd - placed;
        mc->start = placed;
        if (baseClip != nullptr && baseClip != mc)
        {
            mc->notes = baseClip->notes;
            mc->controllers = baseClip->controllers;
        }
        trimControllersStart (mc->controllers, deltaBeats);
        for (auto it = mc->notes.begin(); it != mc->notes.end();)
        {
            it->startBeat -= deltaBeats;
            if (it->startBeat + it->durationBeats <= 1e-6)
                it = mc->notes.erase (it);
            else
            {
                if (it->startBeat < 0.0)
                {
                    it->durationBeats += it->startBeat;
                    it->startBeat = 0.0;
                }
                ++it;
            }
        }
        record (before, "Resize MIDI clip");
        return true;
    }

    int addMidiNote (int track, int clip, double startBeat, double durationBeats, int pitch, int velocity, int channel, juce::String& error)
    {
        if (! std::isfinite (startBeat) || ! std::isfinite (durationBeats))
        {
            error = "Note start and duration must be finite numbers.";
            return -1;
        }
        if (startBeat < 0.0 || startBeat > 1e7) { error = "Note start beat must be between 0 and 1e7."; return -1; }
        if (durationBeats <= 0.0 || durationBeats > 1e6) { error = "Note duration must be between 0 and 1e6 beats."; return -1; }
        if (pitch < 0 || pitch > 127) { error = "Note pitch must be between 0 and 127."; return -1; }
        if (velocity < 1 || velocity > 127) { error = "Note velocity must be between 1 and 127."; return -1; }
        if (channel < 1 || channel > 16) { error = "MIDI channel must be between 1 and 16."; return -1; }

        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return -1;
        auto before = captureIfNeeded (track);
        MidiNote note;
        note.startBeat = startBeat;
        note.durationBeats = durationBeats;
        note.pitch = pitch;
        note.velocity = velocity;
        note.channel = channel;
        mc->notes.push_back (note);
        record (before, "Add MIDI note");
        return (int) mc->notes.size() - 1;
    }

    int addMidiNote (int track, int clip, double startBeat, double durationBeats, int pitch, int velocity, juce::String& error)
    {
        return addMidiNote (track, clip, startBeat, durationBeats, pitch, velocity, 1, error);
    }

    bool deleteMidiNote (int track, int clip, int note, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        if (! juce::isPositiveAndBelow (note, (int) mc->notes.size()))
        {
            error = "No note " + juce::String (note) + " in MIDI clip " + juce::String (clip);
            return false;
        }
        auto before = captureIfNeeded (track);
        mc->notes.erase (mc->notes.begin() + note);
        record (before, "Delete MIDI note");
        return true;
    }

    // Deletes the notes of these indices as one undo step; one that is not there refuses them all. A repeated index counts once.
    bool deleteMidiNotes (int track, int clip, const std::vector<int>& notes, int& deleted, juce::String& error)
    {
        deleted = 0;
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        std::vector<bool> gone (mc->notes.size(), false);
        for (const int n : notes)
        {
            if (! juce::isPositiveAndBelow (n, (int) mc->notes.size()))
            {
                error = "No note " + juce::String (n) + " in MIDI clip " + juce::String (clip) + " (it has " + juce::String ((int) mc->notes.size()) + ").";
                return false;
            }
            gone[(size_t) n] = true;
        }
        if (notes.empty()) return true;
        auto before = captureIfNeeded (track);
        std::vector<MidiNote> kept;
        for (size_t i = 0; i < mc->notes.size(); ++i)
            if (! gone[i]) kept.push_back (mc->notes[i]);
        deleted = (int) (mc->notes.size() - kept.size());
        mc->notes = std::move (kept);
        record (before, "Delete MIDI notes");
        return true;
    }

    bool moveMidiNote (int track, int clip, int note, double newStartBeat, int newPitch, juce::String& error)
    {
        if (! std::isfinite (newStartBeat)) { error = "Note start beat must be a finite number."; return false; }
        const juce::ScopedLock sl (session.lock);
        MidiNote* n = midiNoteAt (track, clip, note, error);
        if (n == nullptr) return false;
        const double startBeat = juce::jlimit (0.0, 1e7, newStartBeat);
        const int pitch = juce::jlimit (0, 127, newPitch);
        if (std::abs (startBeat - n->startBeat) < 1e-9 && pitch == n->pitch) return true;
        auto before = captureIfNeeded (track);
        n->startBeat = startBeat;
        n->pitch = pitch;
        record (before, "Move MIDI note");
        return true;
    }

    bool resizeMidiNote (int track, int clip, int note, double newDurationBeats, juce::String& error)
    {
        if (! std::isfinite (newDurationBeats) || newDurationBeats <= 0.0 || newDurationBeats > 1e6)
        {
            error = "Note duration must be a positive finite number up to 1e6.";
            return false;
        }
        const juce::ScopedLock sl (session.lock);
        MidiNote* n = midiNoteAt (track, clip, note, error);
        if (n == nullptr) return false;
        if (std::abs (newDurationBeats - n->durationBeats) < 1e-9) return true;
        auto before = captureIfNeeded (track);
        n->durationBeats = newDurationBeats;
        record (before, "Resize MIDI note");
        return true;
    }

    bool setMidiNoteVelocity (int track, int clip, int note, int velocity, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiNote* n = midiNoteAt (track, clip, note, error);
        if (n == nullptr) return false;
        const int vel = juce::jlimit (1, 127, velocity);
        if (vel == n->velocity) return true;
        auto before = captureIfNeeded (track);
        n->velocity = vel;
        record (before, "MIDI note velocity");
        return true;
    }

    // The notes' key pressure goes with their pitch, unless `keyPressure` is false: a drag moves in steps and calls carryKeyPressure at its end.
    bool moveMidiNotes (int track, int clip, const std::vector<int>& notes, double deltaBeats, int deltaPitch, juce::String& error, bool keyPressure = true)
    {
        if (! std::isfinite (deltaBeats)) { error = "Delta beats must be a finite number."; return false; }
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        const auto targets = resolveMidiNoteTargets (*mc, notes, false);
        bool changed = false;
        for (int idx : targets)
        {
            const auto& n = mc->notes[(size_t) idx];
            const double nextStart = juce::jlimit (0.0, 1e7, n.startBeat + deltaBeats);
            const int nextPitch = juce::jlimit (0, 127, n.pitch + deltaPitch);
            if (std::abs (nextStart - n.startBeat) >= 1e-9 || nextPitch != n.pitch)
            {
                changed = true;
                break;
            }
        }
        if (! changed) return true;
        auto before = captureIfNeeded (track);
        if (keyPressure) rekeyPressure (mc->controllers, notesAt (*mc, targets), [deltaPitch] (size_t, int pitch) { return juce::jlimit (0, 127, pitch + deltaPitch); });
        for (int idx : targets)
        {
            auto& n = mc->notes[(size_t) idx];
            n.startBeat = juce::jlimit (0.0, 1e7, n.startBeat + deltaBeats);
            n.pitch = juce::jlimit (0, 127, n.pitch + deltaPitch);
        }
        record (before, "Move MIDI notes");
        return true;
    }

    bool resizeMidiNotes (int track, int clip, const std::vector<int>& notes, double deltaDurationBeats, juce::String& error)
    {
        if (! std::isfinite (deltaDurationBeats)) { error = "Delta duration must be a finite number."; return false; }
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        const auto targets = resolveMidiNoteTargets (*mc, notes, false);
        bool changed = false;
        for (int idx : targets)
        {
            const auto& n = mc->notes[(size_t) idx];
            const double nextDur = juce::jlimit (0.05, 1e6, n.durationBeats + deltaDurationBeats);
            if (std::abs (nextDur - n.durationBeats) >= 1e-9)
            {
                changed = true;
                break;
            }
        }
        if (! changed) return true;
        auto before = captureIfNeeded (track);
        for (int idx : targets)
        {
            auto& n = mc->notes[(size_t) idx];
            n.durationBeats = juce::jlimit (0.05, 1e6, n.durationBeats + deltaDurationBeats);
        }
        record (before, "Resize MIDI notes");
        return true;
    }

    // Runs `op` (one of the note operators here) and puts everything back as it was: the session, the undo and redo history and the dirty flag.
    // `after` gets the clip's notes as the operator left them. This is the server's dry run for the MIDI tools; the MCP server has no live
    // playback, so the moment the changed notes sit in the session is not heard.
    bool previewMidi (int track, int clip, const std::function<bool (juce::String&)>& op, std::vector<MidiNote>& after, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (gestureDepth > 0) { error = "A drag is in progress; try again when it ends."; return false; }
        if (midiClipAt (track, clip, error) == nullptr) return false;
        const auto state = session.captureEdit();
        const auto undoCopy = undoSteps;
        const auto redoCopy = redoSteps;
        const bool wasDirty = session.dirty;
        const bool ok = op (error);
        if (ok)
            if (const auto* mc = midiClipAt (track, clip, error))
                after = mc->notes;
        session.restoreEdit (state);
        undoSteps = undoCopy;
        redoSteps = redoCopy;
        session.dirty = wasDirty;
        session.publishPlaybackSnapshotLocked();
        session.bumpRevision();
        return ok;
    }

    // The project as save_project would write it (a snapshot's content); see Snapshots.h.
    std::shared_ptr<juce::XmlElement> captureSnapshot() const { return captureStructuralXml (false); }

    // Puts the project back to `xml` (a snapshot) as ONE undo step named `label`; the state it replaces is what undo brings back.
    bool restoreSnapshot (const juce::XmlElement& xml, const juce::String& label, juce::String& error)
    {
        {
            const juce::ScopedLock sl (session.lock);
            if (gestureDepth > 0) { error = "A drag is in progress; try again when it ends."; return false; }
        }
        auto before = captureStructuralXml();
        if (onBeforeStructureChange)
            onBeforeStructureChange();
        juce::String why;
        if (! session.restoreEditXml (xml, nullptr, &why))
        {
            error = "The snapshot could not be restored: " + (why.isNotEmpty() ? why : juce::String ("it was written by a newer version of Olympus."));
            return false;
        }
        // The snapshot may hold the tracks in another order: what remembers one by number lets go, as after a move (here, and at undo and redo).
        clearClipboard();
        recordStructural (std::move (before), label, true);
        return true;
    }

    // Runs `calls` (a batch of tool calls) as ONE edit that is all or nothing. When `calls` returns false (it has set `error`), when `dryRun`
    // is set, or when the session cannot be put back by the end, the session, the undo and redo history and the dirty flag are exactly what they
    // were. When it returns true and something changed, the calls' own steps are replaced by one structural step named `label`; `changed` says
    // whether anything did. The calls run under the session lock, so no other edit comes between them.
    bool runBatch (const juce::String& label, const std::function<bool (juce::String&)>& calls, bool dryRun, bool& changed, juce::String& error)
    {
        changed = false;
        const juce::ScopedLock sl (session.lock);
        if (gestureDepth > 0) { error = "A drag is in progress; try again when it ends."; return false; }
        const auto before = captureStructuralXml();
        const auto undoCopy = undoSteps;
        const auto redoCopy = redoSteps;
        const bool wasDirty = session.dirty;
        const int movesBefore = trackMoves;
        const bool ok = calls (error);
        const auto after = captureStructuralXml();
        changed = ok && (before == nullptr || after == nullptr || ! sameProject (*after, *before));
        if (ok && ! dryRun)
        {
            undoSteps = undoCopy;
            redoSteps = redoCopy;
            if (changed)
            {
                Step step;
                step.label = label;
                step.structural = true;
                step.beforeXml = before;
                step.afterXml = after;
                step.reorders = trackMoves != movesBefore;
                push (std::move (step));
                session.dirty = true;
            }
            else
                session.dirty = wasDirty;
            return true;
        }
        // a refusal, or a dry run: put everything back
        const bool same = before != nullptr && after != nullptr && after->isEquivalentTo (before.get(), true);
        if (! same)
        {
            if (onBeforeStructureChange)
                onBeforeStructureChange();
            if (before == nullptr || ! session.restoreEditXml (*before))
            {
                error = (ok ? juce::String() : error + " ") + "The batch could not be rolled back: reopen the project from its file.";
                return false;
            }
        }
        undoSteps = undoCopy;
        redoSteps = redoCopy;
        session.dirty = wasDirty;
        session.publishPlaybackSnapshotLocked();
        session.bumpRevision();
        return ok;
    }

    bool quantizeMidiNotes (int track, int clip, const std::vector<int>& notes, Grid grid, double strength, double swing, juce::String& error)
    {
        if (! std::isfinite (strength)) { error = "Quantize strength must be a finite number."; return false; }
        if (! std::isfinite (swing)) { error = "Quantize swing must be a finite number."; return false; }
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        const double s = juce::jlimit (0.0, 1.0, strength);
        const double sw = juce::jlimit (0.0, 1.0, swing);
        const TempoMap map = session.tempo;
        if (! (map.gridBeats (grid, 0.0) > 0.0) || s <= 0.0) return true;
        const auto targets = resolveMidiNoteTargets (*mc, notes, true);
        if (targets.empty()) return true;
        const double clipStartBeats = session.tempo.sampleRate > 0.0
                                        ? session.tempo.samplesToBeats ((double) mc->start)
                                        : 0.0;
        // the grid's line is the map's (a bar is as long as the metre at the note); swing moves every other line of a note-free step
        auto snapBeat = [map, grid, clipStartBeats, s, sw] (double localBeat)
        {
            const double timelineBeat = clipStartBeats + localBeat;
            double snapped = map.snapBeat (timelineBeat, grid);
            const double step = map.gridBeats (grid, timelineBeat);
            if (sw > 0.0 && grid != Grid::Bar && (std::llround (std::abs (std::floor (timelineBeat / step + 0.5 + TempoMap::kGridEps))) % 2) == 1)
                snapped += sw * 0.5 * step;
            const double snappedLocal = juce::jlimit (0.0, 1e7, snapped - clipStartBeats);
            return juce::jlimit (0.0, 1e7, localBeat + (snappedLocal - localBeat) * s);
        };
        bool changed = false;
        for (int idx : targets)
        {
            const double q = snapBeat (mc->notes[(size_t) idx].startBeat);
            if (std::abs (q - mc->notes[(size_t) idx].startBeat) > 1e-9) { changed = true; break; }
        }
        if (! changed) return true;
        auto before = captureIfNeeded (track);
        for (int idx : targets)
            mc->notes[(size_t) idx].startBeat = snapBeat (mc->notes[(size_t) idx].startBeat);
        record (before, notes.empty() ? "Quantize MIDI clip" : "Quantize MIDI notes");
        return true;
    }

    bool quantizeMidiNotes (int track, int clip, const std::vector<int>& notes, Grid grid, double strength, juce::String& error)
    {
        return quantizeMidiNotes (track, clip, notes, grid, strength, 0.0, error);
    }

    bool quantizeMidiClip (int track, int clip, Grid grid, juce::String& error)
    {
        return quantizeMidiNotes (track, clip, {}, grid, 1.0, error);
    }

    std::vector<int> duplicateMidiNotes (int track, int clip, const std::vector<int>& notes, double offsetBeats, juce::String& error)
    {
        if (! std::isfinite (offsetBeats)) { error = "Offset beats must be a finite number."; return {}; }
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return {};
        const auto targets = resolveMidiNoteTargets (*mc, notes, false);
        if (targets.empty()) return {};
        auto before = captureIfNeeded (track);
        std::vector<int> created;
        created.reserve (targets.size());
        mc->notes.reserve (mc->notes.size() + targets.size());
        for (int idx : targets)
        {
            MidiNote copy = mc->notes[(size_t) idx];
            copy.startBeat = juce::jlimit (0.0, 1e7, copy.startBeat + offsetBeats);
            created.push_back ((int) mc->notes.size());
            mc->notes.push_back (copy);
        }
        record (before, "Duplicate MIDI notes");
        return created;
    }

    // The key pressure under a note goes to the note's new key, once each; `was` are the notes before the change, and newPitch (k, pitch) is where
    // the k-th goes. Its place in time stays, as every controller's does. True when one moved.
    template <class Fn>
    static bool rekeyPressure (std::vector<MidiController>& list, const std::vector<MidiNote>& was, Fn&& newPitch)
    {
        if (std::none_of (list.begin(), list.end(), [] (const MidiController& c) { return c.kind == MidiController::Kind::KeyPressure; })) return false;
        std::vector<std::vector<size_t>> onKey (17 * 128);   // a take may hold a hundred thousand of them: each asks only the notes of its key
        for (size_t k = 0; k < was.size(); ++k)
            if (was[k].channel >= 1 && was[k].channel <= 16 && was[k].pitch >= 0 && was[k].pitch < 128) onKey[(size_t) (was[k].channel * 128 + was[k].pitch)].push_back (k);
        bool moved = false;
        for (auto& c : list)
        {
            if (c.kind != MidiController::Kind::KeyPressure || c.channel < 1 || c.channel > 16 || c.number < 0 || c.number > 127) continue;
            for (const auto k : onKey[(size_t) (c.channel * 128 + c.number)])
            {
                if (c.beat < was[k].startBeat || c.beat >= was[k].startBeat + was[k].durationBeats) continue;
                const int to = newPitch (k, was[k].pitch);
                moved = moved || to != c.number;
                c.number = to;
                break;
            }
        }
        return moved;
    }
    static std::vector<MidiNote> notesAt (const MidiClip& mc, const std::vector<int>& targets)
    {
        std::vector<MidiNote> out;
        for (const int idx : targets) out.push_back (mc.notes[(size_t) idx]);
        return out;
    }

    // For an edit made in many small moves (a drag, a step in the scale): the pressure goes with the notes once, from where they were to where
    // they are, so a note that is dragged past another does not take that one's. `pitches` are the new ones of `was`.
    bool carryKeyPressure (int track, int clip, const std::vector<MidiNote>& was, const std::vector<int>& pitches, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        if (pitches.size() != was.size()) { error = "Each note needs its new pitch."; return false; }
        auto list = mc->controllers;
        if (! rekeyPressure (list, was, [&pitches] (size_t k, int) { return juce::jlimit (0, 127, pitches[k]); })) return true;
        auto before = captureIfNeeded (track);
        mc->controllers = std::move (list);
        record (before, "Move MIDI notes");
        return true;
    }

    bool transposeMidiNotes (int track, int clip, const std::vector<int>& notes, int semitones, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        const auto targets = resolveMidiNoteTargets (*mc, notes, true);
        bool changed = false;
        for (int idx : targets)
        {
            const int nextPitch = juce::jlimit (0, 127, mc->notes[(size_t) idx].pitch + semitones);
            if (nextPitch != mc->notes[(size_t) idx].pitch)
            {
                changed = true;
                break;
            }
        }
        if (! changed) return true;
        auto before = captureIfNeeded (track);
        rekeyPressure (mc->controllers, notesAt (*mc, targets), [semitones] (size_t, int pitch) { return juce::jlimit (0, 127, pitch + semitones); });
        for (int idx : targets)
            mc->notes[(size_t) idx].pitch = juce::jlimit (0, 127, mc->notes[(size_t) idx].pitch + semitones);
        record (before, "Transpose MIDI notes");
        return true;
    }

    bool legatoMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        auto targets = resolveMidiNoteTargets (*mc, notes, true);
        if (targets.size() < 2) return true;

        std::sort (targets.begin(), targets.end(), [mc] (int a, int b)
        {
            const auto& na = mc->notes[(size_t) a];
            const auto& nb = mc->notes[(size_t) b];
            if (na.startBeat < nb.startBeat) return true;
            if (nb.startBeat < na.startBeat) return false;
            if (na.pitch != nb.pitch) return na.pitch < nb.pitch;
            return a < b;
        });

        const size_t m = targets.size();
        std::vector<double> durations (m);
        for (size_t k = 0; k < m; ++k)
            durations[k] = mc->notes[(size_t) targets[k]].durationBeats;

        // First: trim same-pitch overlaps.
        for (size_t i = 0; i < m; ++i)
        {
            const auto& a = mc->notes[(size_t) targets[i]];
            for (size_t j = i + 1; j < m; ++j)
            {
                const auto& b = mc->notes[(size_t) targets[j]];
                if (b.pitch == a.pitch)
                {
                    if (a.startBeat + durations[i] > b.startBeat)
                        durations[i] = juce::jmin (durations[i], juce::jmax (1e-4, b.startBeat - a.startBeat));
                    break;
                }
            }
        }

        // Second: extend each note to the next note starting strictly later unless followed by an earlier same-pitch note.
        for (size_t i = 0; i < m; ++i)
        {
            const auto& ni = mc->notes[(size_t) targets[i]];
            size_t nextIdx = m;
            for (size_t j = i + 1; j < m; ++j)
            {
                if (mc->notes[(size_t) targets[j]].startBeat > ni.startBeat + 1e-6)
                {
                    nextIdx = j;
                    break;
                }
            }
            if (nextIdx == m)
                continue;

            bool earlierSamePitch = false;
            for (size_t k = i + 1; k < nextIdx; ++k)
            {
                if (mc->notes[(size_t) targets[k]].pitch == ni.pitch)
                {
                    earlierSamePitch = true;
                    break;
                }
            }
            if (! earlierSamePitch)
                durations[i] = juce::jlimit (0.05, 1e6, mc->notes[(size_t) targets[nextIdx]].startBeat - ni.startBeat);
        }

        bool changed = false;
        for (size_t k = 0; k < m; ++k)
        {
            if (std::abs (durations[k] - mc->notes[(size_t) targets[k]].durationBeats) >= 1e-9)
            {
                changed = true;
                break;
            }
        }
        if (! changed) return true;

        auto before = captureIfNeeded (track);
        for (size_t k = 0; k < m; ++k)
            mc->notes[(size_t) targets[k]].durationBeats = durations[k];
        record (before, "Legato MIDI notes");
        return true;
    }

    bool removeOverlapsMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        auto targets = resolveMidiNoteTargets (*mc, notes, true);
        if (targets.size() < 2) return true;

        std::sort (targets.begin(), targets.end(), [mc] (int a, int b)
        {
            const auto& na = mc->notes[(size_t) a];
            const auto& nb = mc->notes[(size_t) b];
            if (na.startBeat < nb.startBeat) return true;
            if (nb.startBeat < na.startBeat) return false;
            if (na.pitch != nb.pitch) return na.pitch < nb.pitch;
            return a < b;
        });

        const size_t m = targets.size();
        std::vector<double> durations (m);
        for (size_t k = 0; k < m; ++k)
            durations[k] = mc->notes[(size_t) targets[k]].durationBeats;

        for (size_t i = 0; i < m; ++i)
        {
            const auto& a = mc->notes[(size_t) targets[i]];
            for (size_t j = i + 1; j < m; ++j)
            {
                const auto& b = mc->notes[(size_t) targets[j]];
                if (b.pitch == a.pitch && b.startBeat > a.startBeat + 1e-9)
                {
                    if (a.startBeat + durations[i] > b.startBeat)
                        durations[i] = juce::jmin (durations[i], juce::jmax (1e-4, b.startBeat - a.startBeat));
                    break;
                }
            }
        }

        bool changed = false;
        for (size_t k = 0; k < m; ++k)
        {
            if (std::abs (durations[k] - mc->notes[(size_t) targets[k]].durationBeats) >= 1e-9)
            {
                changed = true;
                break;
            }
        }
        if (! changed) return true;

        auto before = captureIfNeeded (track);
        for (size_t k = 0; k < m; ++k)
            mc->notes[(size_t) targets[k]].durationBeats = durations[k];
        record (before, "Remove MIDI note overlaps");
        return true;
    }

    bool invertMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        const auto targets = resolveMidiNoteTargets (*mc, notes, true);
        if (targets.size() < 2) return true;

        int minPitch = 127;
        int maxPitch = 0;
        for (int idx : targets)
        {
            minPitch = juce::jmin (minPitch, mc->notes[(size_t) idx].pitch);
            maxPitch = juce::jmax (maxPitch, mc->notes[(size_t) idx].pitch);
        }

        bool changed = false;
        for (int idx : targets)
        {
            const int inv = juce::jlimit (0, 127, minPitch + maxPitch - mc->notes[(size_t) idx].pitch);
            if (inv != mc->notes[(size_t) idx].pitch) { changed = true; break; }
        }
        if (! changed) return true;

        auto before = captureIfNeeded (track);
        rekeyPressure (mc->controllers, notesAt (*mc, targets), [sum = minPitch + maxPitch] (size_t, int pitch) { return juce::jlimit (0, 127, sum - pitch); });
        for (int idx : targets)
            mc->notes[(size_t) idx].pitch = juce::jlimit (0, 127, minPitch + maxPitch - mc->notes[(size_t) idx].pitch);
        record (before, "Invert MIDI notes");
        return true;
    }

    bool reverseMidiNotes (int track, int clip, const std::vector<int>& notes, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        const auto targets = resolveMidiNoteTargets (*mc, notes, true);
        if (targets.size() < 2) return true;

        double minStart = std::numeric_limits<double>::max();
        double maxEnd = 0.0;
        for (int idx : targets)
        {
            const auto& n = mc->notes[(size_t) idx];
            minStart = juce::jmin (minStart, n.startBeat);
            maxEnd = juce::jmax (maxEnd, n.startBeat + n.durationBeats);
        }

        bool changed = false;
        for (int idx : targets)
        {
            const auto& n = mc->notes[(size_t) idx];
            const double rev = juce::jlimit (0.0, 1e7, minStart + maxEnd - (n.startBeat + n.durationBeats));
            if (std::abs (rev - n.startBeat) > 1e-9) { changed = true; break; }
        }
        if (! changed) return true;

        auto before = captureIfNeeded (track);
        for (int idx : targets)
        {
            auto& n = mc->notes[(size_t) idx];
            n.startBeat = juce::jlimit (0.0, 1e7, minStart + maxEnd - (n.startBeat + n.durationBeats));
        }
        record (before, "Reverse MIDI notes");
        return true;
    }

    // Strum: the notes of each chord (notes that start together, within a 32nd of a beat) start one after the other, `spacingBeats` apart, low
    // note first when `down` (a down-stroke) else high first. Each note ends where it did, so the chord rings together.
    bool strumMidiNotes (int track, int clip, const std::vector<int>& notes, double spacingBeats, bool down, juce::String& error)
    {
        if (! std::isfinite (spacingBeats) || spacingBeats <= 0.0 || spacingBeats > 4.0) { error = "Strum spacing must be above 0 and at most 4 beats."; return false; }
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        auto targets = resolveMidiNoteTargets (*mc, notes, true);
        std::sort (targets.begin(), targets.end(), [mc] (int x, int y)
        {
            const auto& a = mc->notes[(size_t) x]; const auto& b = mc->notes[(size_t) y];
            return a.startBeat != b.startBeat ? a.startBeat < b.startBeat : a.pitch < b.pitch;
        });
        constexpr double kChordTolerance = 1.0 / 32.0;
        std::vector<std::pair<int, double>> moves;   // note index, new start
        for (size_t i = 0; i < targets.size();)
        {
            size_t j = i + 1;
            while (j < targets.size() && mc->notes[(size_t) targets[j]].startBeat - mc->notes[(size_t) targets[i]].startBeat < kChordTolerance) ++j;
            const double chordStart = mc->notes[(size_t) targets[i]].startBeat;
            const size_t n = j - i;
            if (n >= 2)
                for (size_t k = 0; k < n; ++k)
                {
                    const size_t order = down ? k : n - 1 - k;   // targets are low to high
                    moves.push_back ({ targets[i + k], chordStart + spacingBeats * (double) order });
                }
            i = j;
        }
        if (moves.empty()) return true;
        auto before = captureIfNeeded (track);
        for (const auto& [idx, start] : moves)
        {
            auto& n = mc->notes[(size_t) idx];
            const double end = n.startBeat + n.durationBeats;
            n.startBeat = start;
            n.durationBeats = juce::jmax (0.05, end - start);
        }
        record (before, "Strum MIDI notes");
        return true;
    }

    // Adds `notes` to a MIDI clip as ONE undo step; false (and nothing added) when one is out of range. `first` is the index of the first one added.
    bool addMidiNotes (int track, int clip, const std::vector<MidiNote>& notes, int& first, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        for (const auto& n : notes)
        {
            if (! std::isfinite (n.startBeat) || n.startBeat < 0.0 || n.startBeat > 1e7) { error = "A note start must be between 0 and 1e7 beats."; return false; }
            if (! std::isfinite (n.durationBeats) || n.durationBeats <= 0.0 || n.durationBeats > 1e6) { error = "A note duration must be above 0 and at most 1e6 beats."; return false; }
            if (n.pitch < 0 || n.pitch > 127 || n.velocity < 1 || n.velocity > 127 || n.channel < 1 || n.channel > 16) { error = "A note's pitch is 0-127, its velocity 1-127 and its channel 1-16."; return false; }
        }
        first = (int) mc->notes.size();
        if (notes.empty()) return true;
        auto before = captureIfNeeded (track);
        for (const auto& n : notes) mc->notes.push_back (n);
        record (before, "Add MIDI notes");
        return true;
    }

    // The checks every controller event meets before a clip keeps it (addMidiControllers and setMidiControllers).
    static bool controllersValid (const std::vector<MidiController>& events, juce::String& error)
    {
        for (const auto& c : events)
        {
            if (! std::isfinite (c.beat) || c.beat < 0.0 || c.beat > 1e7) { error = "A controller's beat must be between 0 and 1e7."; return false; }
            if (c.channel < 1 || c.channel > 16) { error = "A controller's channel is 1-16."; return false; }
            if (c.kind == MidiController::Kind::Cc && (c.number < 0 || c.number > 127 || c.value < 0 || c.value > 127)) { error = "A control change's number and value are 0-127."; return false; }
            if (c.kind == MidiController::Kind::Bend && (c.value < -8192 || c.value > 8191)) { error = "A pitch bend is -8192 to 8191."; return false; }
            if (c.kind != MidiController::Kind::Cc && c.kind != MidiController::Kind::Bend && (c.value < 0 || c.value > 127)) { error = "A pressure's value and a program number are 0-127."; return false; }
            if (c.kind == MidiController::Kind::KeyPressure && (c.number < 0 || c.number > 127)) { error = "The key of a key pressure is 0-127."; return false; }
        }
        return true;
    }

    // Controller events (MidiController's kinds) into a MIDI clip, one undo step; `clear` removes the clip's own first.
    bool addMidiControllers (int track, int clip, const std::vector<MidiController>& events, bool clear, int& added, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        if (! controllersValid (events, error)) return false;
        added = (int) events.size();
        if (events.empty() && (! clear || mc->controllers.empty())) return true;
        auto before = captureIfNeeded (track);
        if (clear) mc->controllers.clear();
        for (const auto& c : events) mc->controllers.push_back (c);
        sortControllers (mc->controllers);
        record (before, "Add MIDI controllers");
        return true;
    }

    // Replaces a MIDI clip's controller events with `list` (kept sorted by beat), as ONE undo step under `label`. A list the same as the
    // clip's changes nothing. The piano roll's lane makes each edit this way, and a Gesture of several calls is one step.
    bool setMidiControllers (int track, int clip, const std::vector<MidiController>& list, const juce::String& label, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        if (! controllersValid (list, error)) return false;
        std::vector<MidiController> sorted = list;
        sortControllers (sorted);
        bool same = sorted.size() == mc->controllers.size();
        for (size_t i = 0; same && i < sorted.size(); ++i)
        {
            const auto& a = sorted[i];
            const auto& b = mc->controllers[i];
            same = std::abs (a.beat - b.beat) < 1.0e-12 && a.kind == b.kind && a.number == b.number && a.value == b.value && a.channel == b.channel;
        }
        if (same) return true;
        auto before = captureIfNeeded (track);
        mc->controllers = std::move (sorted);
        record (before, label.isEmpty() ? juce::String ("Edit MIDI controllers") : label);
        return true;
    }

    bool humanizeMidiNotes (int track, int clip, const std::vector<int>& notes, double maxTimingBeats, int maxVelocityDelta, juce::String& error)
    {
        if (! std::isfinite (maxTimingBeats)) { error = "Timing humanize amount must be a finite number."; return false; }
        const juce::ScopedLock sl (session.lock);
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return false;
        const double timingRange = juce::jlimit (0.0, 1e6, maxTimingBeats);
        const int velRange = juce::jlimit (0, 127, maxVelocityDelta);
        if (timingRange <= 0.0 && velRange <= 0) return true;
        const auto targets = resolveMidiNoteTargets (*mc, notes, true);
        if (targets.empty()) return true;

        auto splitMix64 = [] (std::uint64_t x) -> std::uint64_t
        {
            x += 0x9e3779b97f4a7c15ULL;
            x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
            x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
            return x ^ (x >> 31);
        };

        std::vector<double> nextStarts (targets.size());
        std::vector<int> nextVels (targets.size());
        bool changed = false;
        for (size_t k = 0; k < targets.size(); ++k)
        {
            const int idx = targets[k];
            const auto& n = mc->notes[(size_t) idx];
            const std::uint64_t seed = splitMix64 (static_cast<std::uint64_t> (idx) * 0x9e3779b97f4a7c15ULL
                                                   ^ static_cast<std::uint64_t> (n.pitch) * 0xbf58476d1ce4e5b9ULL
                                                   ^ static_cast<std::uint64_t> (std::llround (n.startBeat * 1e6)));
            const std::uint64_t h1 = splitMix64 (seed);
            const std::uint64_t h2 = splitMix64 (seed ^ 0x517cc1b727220a95ULL);
            const double u1 = static_cast<double> (h1 >> 11) * (1.0 / 9007199254740992.0);
            const double dt = (u1 * 2.0 - 1.0) * timingRange;
            const int dv = velRange > 0 ? static_cast<int> (h2 % static_cast<std::uint64_t> (2 * velRange + 1)) - velRange : 0;

            nextStarts[k] = juce::jlimit (0.0, 1e7, n.startBeat + dt);
            nextVels[k] = juce::jlimit (1, 127, n.velocity + dv);
            if (std::abs (nextStarts[k] - n.startBeat) >= 1e-9 || nextVels[k] != n.velocity)
                changed = true;
        }
        if (! changed) return true;

        auto before = captureIfNeeded (track);
        for (size_t k = 0; k < targets.size(); ++k)
        {
            auto& n = mc->notes[(size_t) targets[k]];
            n.startBeat = nextStarts[k];
            n.velocity = nextVels[k];
        }
        record (before, "Humanize MIDI notes");
        return true;
    }

    // ---- clipboard ------------------------------------------------------------------------------------------------------------
    // The clipboard holds one or more clips (audio or MIDI) with offsets relative to the earliest clip's start and lowest track
    // index. Audio clips share their buffer (not copied). It lives in the Editor only: it is not the system clipboard, it is not
    // saved in the project and it is not an undo step, so it survives undo and redo. It is cleared by NEW and OPEN (clearClipboard),
    // and a paste is refused when the session's rate has changed since the copy.
    struct ClipboardClip
    {
        bool isMidi = false;
        Clip audio;
        MidiClip midi;
        double midiBeats = 0.0;          // the MIDI clip's length in beats, for a paste after the tempo changed
        int trackOffset = 0;
    };

    bool hasClipboard() const { return ! clipboardClips.empty(); }
    int clipboardTrack() const { return clipboardFrom; }   // the lowest track the copied clip(s) came from; -1 when empty
    int clipboardCount() const { return (int) clipboardClips.size(); }

    // Copies one clip, replacing what the clipboard held. Changes nothing in the session.
    bool copyClip (ClipRef ref, juce::String& error)
    {
        return copyClips (std::vector<ClipRef> { ref }, error);
    }

    // Copies multiple clips, preserving their relative sample and track offsets. Changes nothing in the session.
    bool copyClips (const std::vector<ClipRef>& refs, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        std::vector<ClipRef> unique;
        if (! resolveUniqueClipsLocked (refs, unique, error)) return false;
        storeClipboardClipsLocked (unique);
        return true;
    }

    bool copyClips (const std::vector<std::pair<int, int>>& audioClips, const std::vector<std::pair<int, int>>& midiClips, juce::String& error)
    {
        return copyClips (toClipRefs (audioClips, midiClips), error);
    }

    bool copyClips (const std::vector<std::pair<int, int>>& audioClips, juce::String& error)
    {
        return copyClips (toClipRefs (audioClips), error);
    }

    // Copies the clip and deletes it: ONE undo step ("Cut clip").
    bool cutClip (ClipRef ref, juce::String& error)
    {
        return cutClips (std::vector<ClipRef> { ref }, error);
    }

    // Copies multiple clips and deletes all of them in ONE undo step.
    bool cutClips (const std::vector<ClipRef>& refs, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        std::vector<ClipRef> unique;
        if (! resolveUniqueClipsLocked (refs, unique, error)) return false;
        storeClipboardClipsLocked (unique);
        auto before = captureIfNeeded();
        eraseClipsLocked (unique);
        record (before, unique.size() == 1 ? "Cut clip" : "Cut clips");
        return true;
    }

    bool cutClips (const std::vector<std::pair<int, int>>& audioClips, const std::vector<std::pair<int, int>>& midiClips, juce::String& error)
    {
        return cutClips (toClipRefs (audioClips, midiClips), error);
    }

    bool cutClips (const std::vector<std::pair<int, int>>& audioClips, juce::String& error)
    {
        return cutClips (toClipRefs (audioClips), error);
    }

    // Deletes multiple clips in ONE undo step.
    bool deleteClips (const std::vector<ClipRef>& refs, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        std::vector<ClipRef> unique;
        if (! resolveUniqueClipsLocked (refs, unique, error)) return false;
        auto before = captureIfNeeded();
        eraseClipsLocked (unique);
        record (before, unique.size() == 1 ? "Delete clip" : "Delete clips");
        return true;
    }

    bool deleteClips (const std::vector<std::pair<int, int>>& audioClips, const std::vector<std::pair<int, int>>& midiClips, juce::String& error)
    {
        return deleteClips (toClipRefs (audioClips, midiClips), error);
    }

    bool deleteClips (const std::vector<std::pair<int, int>>& audioClips, juce::String& error)
    {
        return deleteClips (toClipRefs (audioClips), error);
    }

    // Adds a copy of the clipboard's clip(s) starting at `track` and sample `at`: ONE undo step ("Paste clip" / "Paste clips").
    // Returns the first pasted clip. Refused, with the reason, when the clipboard is empty, the track is not there, `at` is
    // before 0, or the session's rate is not the one the clip was copied at.
    ClipRef pasteClip (int track, juce::int64 at, juce::String& error)
    {
        const auto pasted = pasteClips (track, at, error);
        return pasted.empty() ? ClipRef {} : pasted.front();
    }

    std::vector<ClipRef> pasteClips (int baseTrack, juce::int64 at, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (clipboardClips.empty()) { error = "The clipboard is empty: copy or cut a clip first."; return {}; }
        if (! isTrack (baseTrack)) { error = "No track " + juce::String (baseTrack); return {}; }
        if (at < 0) { error = "The paste position must be 0 or later."; return {}; }
        if (std::abs (clipboardRate - session.sampleRate) > 0.5) { error = "The clipboard holds audio at another sample rate: copy the clip again."; return {}; }
        // every destination is checked before anything is placed: a clip does not land on another track than its own offset says, or on a track of the wrong kind
        for (const auto& cc : clipboardClips)
        {
            const int dst = baseTrack + cc.trackOffset;
            if (! isTrack (dst)) { error = "The clipboard's clips reach track " + juce::String (dst) + ", which does not exist: paste on an earlier track."; return {}; }
            const auto& t = *session.tracks[(size_t) dst];
            if (cc.isMidi != t.isMidi) { error = juce::String (cc.isMidi ? "A MIDI clip" : "An audio clip") + " cannot go on track " + juce::String (dst) + " ('" + t.name + "'): it is " + (t.isMidi ? "a MIDI track." : "an audio track."); return {}; }
            if (t.frozen) { error = "Track " + juce::String (dst) + " ('" + t.name + "') is frozen: it plays its frozen audio, so a clip pasted on it would never be heard. Unfreeze it first."; return {}; }
            if (! cc.isMidi && t.isBus()) { error = "Track " + juce::String (dst) + " ('" + t.name + "') is a bus: it holds no clips."; return {}; }
        }
        // Where the clip the copy was made of would start now: a tempo change since the copy moves a beat-locked one. Clips keep these distances.
        const auto startNow = [this] (const ClipboardClip& cc)
        {
            const bool locked = cc.isMidi ? cc.midi.beatLocked : cc.audio.beatLocked;
            return locked ? session.lockedSample (cc.isMidi ? cc.midi.beatTicks : cc.audio.beatTicks) : cc.isMidi ? cc.midi.start : cc.audio.start;
        };
        auto first = std::numeric_limits<juce::int64>::max();
        for (const auto& cc : clipboardClips) first = juce::jmin (first, startNow (cc));
        auto before = captureIfNeeded();
        std::vector<ClipRef> pasted;
        pasted.reserve (clipboardClips.size());
        for (const auto& cc : clipboardClips)
        {
            const int dstTrack = baseTrack + cc.trackOffset;
            const juce::int64 dstStart = juce::jlimit ((juce::int64) 0, kMaxSafeSample, at + startNow (cc) - first);
            if (cc.isMidi)
            {
                MidiClip copy = cc.midi;
                copy.identity = {};
                if (copy.length > 0) // as long as the clip it was copied from is now: a tempo change since the copy keeps a MIDI clip's beats, not its samples
                {
                    const juce::int64 from = startNow (cc);
                    copy.length = Session::midiLengthUnder (session.tempo, from, copy.beatLocked ? ticksToBeats (copy.beatTicks) : session.tempo.samplesToBeats ((double) from), cc.midiBeats);
                }
                session.placeStart (copy.start, copy.beatTicks, copy.beatLocked, dstStart); // a paste keeps the lock, on its new beat
                auto& clips = session.tracks[(size_t) dstTrack]->midiClips;
                clips.push_back (std::move (copy));
                pasted.push_back ({ dstTrack, (int) clips.size() - 1, true });
            }
            else
            {
                Clip copy = cc.audio;
                session.placeStart (copy.start, copy.beatTicks, copy.beatLocked, dstStart); // a paste keeps the lock, on its new beat
                copy.layer = session.nextLayerLocked (dstTrack); // each pasted clip goes on top of what is there, the earlier ones included
                auto& clips = session.tracks[(size_t) dstTrack]->clips;
                clips.push_back (std::move (copy));
                pasted.push_back ({ dstTrack, (int) clips.size() - 1, false });
            }
        }
        record (before, clipboardClips.size() == 1 ? "Paste clip" : "Paste clips");
        return pasted;
    }

    void clearClipboard()
    {
        clipboardClips.clear();
        clipboardFrom = -1;
        clipboardRate = 0.0;
    }

    // ---- track mix and master -------------------------------------------------------------------------------------------------
    // The fader, clamped to -100..+12 dB. In an active group whose gain link is on, every member moves by the same dB step, so the group
    // keeps its balance; the step is limited so that no member leaves -100..+12. `alone` moves this track only.
    bool setTrackGain (int track, float db, juce::String& error, bool alone = false)
    {
        if (! std::isfinite (db)) { error = "Track gain must be a finite number."; return false; }
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        const float target = juce::jlimit (-100.0f, 12.0f, db);
        const auto members = session.linkedTracksLocked (track, alone, &TrackGroup::gain);
        if (members.size() == 1)
        {
            auto& t = *session.tracks[(size_t) track];
            if (same (target, t.gainDb)) return true;
            auto before = captureIfNeeded (kNoMidi);
            t.gainDb = target;
            record (before, "Track gain");
            return true;
        }
        // the step is the requested change of this track, limited so that the quietest audible member stays above -100 and the loudest below +12;
        // a member at -100 (silent) is not counted in the fall, so it stays silent and does not hold the others back
        float lowest = 12.0f, highest = -100.0f;
        bool audible = false;
        for (int m : members)
        {
            const float g = session.tracks[(size_t) m]->gainDb;
            if (g > -99.999f) { lowest = juce::jmin (lowest, g); audible = true; }
            highest = juce::jmax (highest, g);
        }
        const float fallLimit = audible ? -100.0f - lowest : 0.0f;
        const float step = juce::jlimit (fallLimit, 12.0f - highest, target - session.tracks[(size_t) track]->gainDb);
        if (step == 0.0f) return true;
        auto before = captureIfNeeded (kNoMidi);
        for (int m : members)
        {
            auto& t = *session.tracks[(size_t) m];
            t.gainDb = juce::jlimit (-100.0f, 12.0f, t.gainDb + step);
        }
        record (before, "Track gain");
        return true;
    }

    // The balance, clamped to -1..1.
    bool setTrackPan (int track, float pan, juce::String& error)
    {
        if (! std::isfinite (pan)) { error = "Track pan must be a finite number."; return false; }
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        const float value = juce::jlimit (-1.0f, 1.0f, pan);
        if (same (value, t.pan)) return true;
        auto before = captureIfNeeded (kNoMidi);
        t.pan = value;
        record (before, "Track pan");
        return true;
    }

    // The stereo width, -1..1 (1 as is, 0 mono, -1 channels swapped). Of the one track: no group link carries it, as with the pan.
    bool setTrackWidth (int track, float width, juce::String& error)
    {
        if (! std::isfinite (width)) { error = "Track width must be a finite number."; return false; }
        if (width < -1.0f || width > 1.0f) { error = "Track width must be from -1 to 1."; return false; }
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        if (juce::exactlyEqual (width, t.width)) return true;
        auto before = captureIfNeeded (kNoMidi);
        t.width = width;
        record (before, "Track width");
        return true;
    }

    // Mute, solo: in an active group whose link is on, every member gets the same state, unless `alone`.
    bool setTrackMute (int track, bool on, juce::String& error, bool alone = false)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        const auto members = session.linkedTracksLocked (track, alone, &TrackGroup::mute);
        if (std::none_of (members.begin(), members.end(), [this, on] (int m) { return session.tracks[(size_t) m]->mute != on; })) return true;
        auto before = captureIfNeeded (kNoMidi);
        for (int m : members)
            session.tracks[(size_t) m]->mute = on;
        record (before, on ? "Mute track" : "Unmute track");
        return true;
    }

    // A solo-safe track refuses a change of its own solo; a group link passes over it and the other members follow.
    static juce::String soloSafeError (int track)
    {
        return "Track " + juce::String (track) + " is solo_safe, so its solo cannot be changed: set solo_safe to false first.";
    }

    bool setTrackSolo (int track, bool on, juce::String& error, bool alone = false)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        if (session.tracks[(size_t) track]->soloSafe && session.tracks[(size_t) track]->solo != on) { error = soloSafeError (track); return false; }
        auto members = session.linkedTracksLocked (track, alone, &TrackGroup::solo);
        members.erase (std::remove_if (members.begin(), members.end(), [this] (int m) { return session.tracks[(size_t) m]->soloSafe; }), members.end());
        if (std::none_of (members.begin(), members.end(), [this, on] (int m) { return session.tracks[(size_t) m]->solo != on; })) return true;
        auto before = captureIfNeeded (kNoMidi);
        for (int m : members)
            session.tracks[(size_t) m]->solo = on;
        record (before, on ? "Solo track" : "Unsolo track");
        return true;
    }

    // Solo-isolate and solo-safe belong to the one track: no group link carries them.
    bool setTrackSoloIsolate (int track, bool on, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        if (t.soloIsolate == on) return true;
        auto before = captureIfNeeded (kNoMidi);
        t.soloIsolate = on;
        record (before, "Solo isolate");
        return true;
    }

    // Off, the track's own mute leaves its pre-fader sends sounding. Of the one track: no group link and no scene carries it.
    bool setTrackMutePreSends (int track, bool on, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        if (t.mutePreSends == on) return true;
        auto before = captureIfNeeded (kNoMidi);
        t.mutePreSends = on;
        record (before, "Mute pre sends");
        return true;
    }

    bool setTrackSoloSafe (int track, bool on, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        if (t.soloSafe == on) return true;
        auto before = captureIfNeeded (kNoMidi);
        t.soloSafe = on;
        record (before, "Solo safe");
        return true;
    }

    // Software input monitoring (F6): what an armed audio track plays while the transport is stopped or a take records (Auto), or always (In).
    // One undo step (EditState). Refused for a bus or a MIDI track, which has no input to hear.
    bool setTrackMonitor (int track, MonitorMode mode, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        if (t.isBus() || t.isMidi) { error = "Track '" + t.name + "' has no input to monitor: input monitoring is for audio tracks."; return false; }
        if (t.monitor == mode) return true;
        auto before = captureIfNeeded (kNoMidi);
        t.monitor = mode;
        session.refreshMonitoringLocked();
        record (before, "Input monitoring");
        return true;
    }

    // ---- colour, polarity, groups (structural undo: the project XML carries them) ----------------------------------------------
    // The session setters publish the playback snapshot and bump the revision; these structure edits set fields directly, so they do it here.
    void publishDirect()
    {
        session.dirty = true;
        session.publishPlaybackSnapshotLocked();
        session.bumpRevision();
    }

    // A track's colour (ARGB, opaque); 0 = automatic, the palette by index.
    bool setTrackColour (int track, juce::uint32 argb, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        if (t.colour == argb) return true;
        auto before = captureStructuralXml();
        t.colour = argb;
        publishDirect();
        recordStructural (std::move (before), "Track colour");
        return true;
    }

    // Ø: both channels inverted at the track's source, before its chain.
    bool setTrackPolarity (int track, bool on, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        if (t.polarity == on) return true;
        auto before = captureStructuralXml();
        t.polarity = on;
        publishDirect();
        recordStructural (std::move (before), on ? "Polarity on" : "Polarity off");
        return true;
    }

    // Puts a track in a group (-1 = none). A group index that does not exist is refused.
    bool setTrackGroup (int track, int group, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        if (! (group == -1 || juce::isPositiveAndBelow (group, (int) session.groups.size())))
        {
            error = "No group " + juce::String (group);
            return false;
        }
        auto& t = *session.tracks[(size_t) track];
        if (t.group == group) return true;
        auto before = captureStructuralXml();
        t.group = group;
        publishDirect();
        recordStructural (std::move (before), "Track group");
        return true;
    }

    // Adds a group at the end, with the given links (all on by default), and returns its index, or -1 with the reason (an empty name).
    // One undo step, so a new group with its links, and with the track `member` in it (-1: none), is one step.
    int addGroup (juce::String name, juce::String& error, TrackGroup links = {}, int member = -1)
    {
        const juce::ScopedLock sl (session.lock);
        if (member != -1 && ! isTrack (member)) { error = "No track " + juce::String (member); return -1; }
        const auto text = name.trim();
        if (text.isEmpty()) { error = "The group needs a name."; return -1; }
        if (! std::isfinite (links.vcaDb)) { error = "The VCA offset must be a finite number."; return -1; }
        auto before = captureStructuralXml();
        TrackGroup g = links;
        g.name = text;
        g.vcaDb = juce::jlimit (-100.0f, 12.0f, g.vcaDb);
        session.groups.push_back (g);
        const int index = (int) session.groups.size() - 1;
        if (member != -1)
            session.tracks[(size_t) member]->group = index;
        publishDirect();
        recordStructural (std::move (before), "Add group");
        return index;
    }

    // Replaces a group's name, colour, links and VCA offset (-100..+12). Refused: a group that is not there, an empty name, a
    // non-finite offset. The VCA fader's drag uses setGroupVca instead, which is a plain fader step.
    bool setGroup (int group, TrackGroup value, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! juce::isPositiveAndBelow (group, (int) session.groups.size())) { error = "No group " + juce::String (group); return false; }
        if (! std::isfinite (value.vcaDb)) { error = "The VCA offset must be a finite number."; return false; }
        value.name = value.name.trim();
        if (value.name.isEmpty()) { error = "The group needs a name."; return false; }
        value.vcaDb = juce::jlimit (-100.0f, 12.0f, value.vcaDb);
        auto& g = session.groups[(size_t) group];
        if (g.name == value.name && g.colour == value.colour && g.active == value.active && g.gain == value.gain && g.mute == value.mute
            && g.solo == value.solo && g.arm == value.arm && same (g.vcaDb, value.vcaDb))
            return true;
        auto before = captureStructuralXml();
        if (g.name != value.name) renameInScenesLocked (group, value.name);
        g = value;
        publishDirect();
        recordStructural (std::move (before), "Edit group");
        return true;
    }

    // Scenes know a group by its name (the nth of that name), so a renamed group takes its saved VCA offsets with it. An offset saved for a group
    // that had the new name and is gone would come first and be taken for this one: it goes.
    void renameInScenesLocked (int group, const juce::String& to)
    {
        const auto from = session.groups[(size_t) group].name;
        int nth = 0;
        for (int g = 0; g < group; ++g)
            if (session.groups[(size_t) g].name == from) ++nth;
        const bool taken = std::any_of (session.groups.begin(), session.groups.end(), [&to] (const TrackGroup& g) { return g.name == to; });
        for (auto& saved : session.scenes)
        {
            auto scene = *saved;
            int left = nth;
            const auto own = std::find_if (scene.vcas.begin(), scene.vcas.end(), [&] (const SceneVca& v) { return v.group == from && left-- == 0; });
            const float db = own != scene.vcas.end() ? own->vcaDb : 0.0f;
            if (own != scene.vcas.end()) own->group = from + "\n"; // no name has a line break: set apart while the stale ones go
            if (! taken)
                scene.vcas.erase (std::remove_if (scene.vcas.begin(), scene.vcas.end(), [&to] (const SceneVca& v) { return v.group == to; }), scene.vcas.end());
            for (auto& v : scene.vcas)
                if (v.group == from + "\n") v = { to, db };
            saved = std::make_shared<const Scene> (std::move (scene));
        }
    }

    // Removes a group: its members are in no group, and the groups above it move down one index.
    bool removeGroup (int group, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! juce::isPositiveAndBelow (group, (int) session.groups.size())) { error = "No group " + juce::String (group); return false; }
        auto before = captureStructuralXml();
        for (auto& t : session.tracks)
        {
            if (t->group == group)
                t->group = -1;
            else if (t->group > group)
                --t->group;
        }
        session.groups.erase (session.groups.begin() + group);
        publishDirect();
        recordStructural (std::move (before), "Remove group");
        return true;
    }

    // The VCA fader of a group, -100..+12 dB. A plain step (no structure change), so a Gesture around a drag makes it one undo step.
    bool setGroupVca (int group, float db, juce::String& error)
    {
        if (! std::isfinite (db)) { error = "The VCA offset must be a finite number."; return false; }
        const juce::ScopedLock sl (session.lock);
        if (! juce::isPositiveAndBelow (group, (int) session.groups.size())) { error = "No group " + juce::String (group); return false; }
        auto& g = session.groups[(size_t) group];
        const float value = juce::jlimit (-100.0f, 12.0f, db);
        if (same (value, g.vcaDb)) return true;
        auto before = captureIfNeeded (kNoMidi);
        g.vcaDb = value;
        record (before, "Group VCA");
        return true;
    }

    bool renameTrack (int track, const juce::String& name, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        const auto text = name.trim();
        if (text.isEmpty()) { error = "The name is empty."; return false; }
        if (text == t.name) return true;
        auto before = captureIfNeeded (kNoMidi);
        t.name = text;
        record (before, "Rename track");
        return true;
    }

    // ---- mixer scenes (P5): named snapshots of the mix (Session.h, Scene) -----------------------------------------------------
    // One thing that differs between two mixes. `track` is -1 for the master and a group; `where` is the track's name, "Master" or the
    // group's name. `slot` is the chain place of a plugin or bypass entry and `target` the bus of a send, -1 otherwise. A void value is a
    // thing that side does not have.
    struct SceneChange
    {
        int track = -1;
        juce::String where, field;
        int slot = -1, target = -1;
        juce::var from, to;
        juce::String text;
    };
    // Something a recall left as it is, and why.
    struct SceneSkip
    {
        int track = -1;
        juce::String where, item, reason;
    };
    struct SceneRecall
    {
        std::vector<SceneChange> changes;   // from the mix as it was to the mix the recall makes
        std::vector<SceneSkip> skipped;
        juce::StringArray automation;       // the lanes that will play over, or beside, what was recalled
    };

    // Saves the mix as it is now under `name` (trimmed, unique in any case). One undo step.
    bool saveScene (const juce::String& name, bool overwrite, juce::String& error, bool* replaced = nullptr)
    {
        if (sceneBusy (error)) return false;
        const juce::ScopedLock sl (session.lock);
        const auto text = name.trim();
        if (text.isEmpty()) { error = "The scene needs a name."; return false; }
        const int at = session.findSceneLocked (text);
        if (at >= 0 && ! overwrite)
        {
            error = "A scene named '" + session.scenes[(size_t) at]->name + "' exists: give overwrite true to replace it, or another name.";
            return false;
        }
        if (at < 0 && (int) session.scenes.size() >= kMaxScenes)
        {
            error = "A project holds " + juce::String (kMaxScenes) + " scenes at most: delete one first.";
            return false;
        }
        auto before = captureIfNeeded (kNoMidi);
        auto scene = std::make_shared<const Scene> (session.captureSceneLocked (text));
        if (replaced != nullptr) *replaced = at >= 0;
        if (at >= 0) session.scenes[(size_t) at] = std::move (scene);
        else         session.scenes.push_back (std::move (scene));
        record (before, "Save scene");
        return true;
    }

    bool deleteScene (const juce::String& name, juce::String& error)
    {
        if (sceneBusy (error)) return false;
        const juce::ScopedLock sl (session.lock);
        const int at = session.findSceneLocked (name);
        if (at < 0) { error = noSceneError (name); return false; }
        auto before = captureIfNeeded (kNoMidi);
        session.scenes.erase (session.scenes.begin() + at);
        record (before, "Delete scene");
        return true;
    }

    // Gives a scene another name; one that another scene has, in any case, is refused.
    bool renameScene (const juce::String& name, const juce::String& newName, juce::String& error)
    {
        if (sceneBusy (error)) return false;
        const juce::ScopedLock sl (session.lock);
        const int at = session.findSceneLocked (name);
        if (at < 0) { error = noSceneError (name); return false; }
        const auto text = newName.trim();
        if (text.isEmpty()) { error = "The scene needs a name."; return false; }
        if (const int other = session.findSceneLocked (text); other >= 0 && other != at)
        {
            error = "A scene named '" + session.scenes[(size_t) other]->name + "' exists: give another name.";
            return false;
        }
        if (text == session.scenes[(size_t) at]->name) return true;
        auto before = captureIfNeeded (kNoMidi);
        Scene renamed = *session.scenes[(size_t) at]; // the undo steps share the old one
        renamed.name = text;
        session.scenes[(size_t) at] = std::make_shared<const Scene> (std::move (renamed));
        record (before, "Rename scene");
        return true;
    }

    // Puts a scene's values on the mix, one undo step (none when nothing differs, or on a dry run). What no longer fits is left and listed.
    bool recallScene (const juce::String& name, bool dryRun, SceneRecall& out, juce::String& error)
    {
        out = {};
        if (sceneBusy (error)) return false;
        const juce::ScopedLock sl (session.lock);
        const int at = session.findSceneLocked (name);
        if (at < 0) { error = noSceneError (name); return false; }
        const auto scene = session.scenes[(size_t) at]; // held: an undo snapshot below must not be able to drop it
        const Scene mix = planSceneLocked (*scene, out);
        if (dryRun || out.changes.empty())
            return true;
        // the sends and bypasses are structure, so the step is an XML snapshot, as theirs are
        auto before = captureStructuralXml();
        applyMixLocked (mix);
        publishDirect();
        recordStructural (std::move (before), "Recall scene");
        return true;
    }

    // What differs from scene `a` to scene `b`, or to the mix as it is now when there is no `b`. Reads only.
    bool diffScenes (const juce::String& a, const std::optional<juce::String>& b, std::vector<SceneChange>& out, juce::String& error) const
    {
        out.clear();
        const juce::ScopedLock sl (session.lock);
        const int first = session.findSceneLocked (a);
        if (first < 0) { error = noSceneError (a); return false; }
        if (! b)
        {
            out = compareMixesLocked (*session.scenes[(size_t) first], session.captureSceneLocked ({}));
            return true;
        }
        const int second = session.findSceneLocked (*b);
        if (second < 0) { error = noSceneError (*b); return false; }
        out = compareMixesLocked (*session.scenes[(size_t) first], *session.scenes[(size_t) second]);
        return true;
    }

private:
    bool sceneBusy (juce::String& error) const
    {
        // asked before the lock: a render holds it for its whole run
        if (session.renderBusy.load()) { error = "A render is running: wait for it or cancel it first."; return true; }
        if (session.recording.load()) { error = "A take is recording: stop recording, then use the scenes."; return true; }
        return false;
    }

    static juce::String noSceneError (const juce::String& name)
    {
        return "No scene named '" + name.trim() + "' (list_scenes names the saved ones).";
    }

    juce::String sceneTrackName (int track) const
    {
        return isTrack (track) ? session.tracks[(size_t) track]->name : "Track " + juce::String (track);
    }

    static void planInserts (const std::vector<SceneInsert>& wanted, std::vector<SceneInsert>& mix, int track, const juce::String& where,
                             SceneRecall& out)
    {
        for (size_t j = 0; j < wanted.size(); ++j)
        {
            const auto item = "bypass of '" + wanted[j].plugin + "' in slot " + juce::String ((int) j);
            if (j >= mix.size())
                out.skipped.push_back ({ track, where, item, "there is no slot " + juce::String ((int) j) + " now" });
            else if (mix[j].plugin != wanted[j].plugin)
                out.skipped.push_back ({ track, where, item, "slot " + juce::String ((int) j) + " now holds '" + mix[j].plugin + "'" });
            else
                mix[j].bypass = wanted[j].bypass;
        }
    }

    // The mix a recall of `scene` would leave (the current one with what can be restored written over it), with what differs, what is left
    // and what automation plays over it in `out`. Under the lock; the live sends are taken out for the cycle checks and put back.
    Scene planSceneLocked (const Scene& scene, SceneRecall& out)
    {
        const Scene now = session.captureSceneLocked ({});
        Scene mix = now;
        const int recorded = (int) scene.strips.size();
        const int n = juce::jmin (recorded, (int) session.tracks.size());   // a strip that is not recorded among them is passed over

        mix.masterDb = scene.masterDb;
        planInserts (scene.masterInserts, mix.masterInserts, -1, "Master", out);
        for (int i = n; i < recorded; ++i)
            if (scene.records (i))
                out.skipped.push_back ({ i, sceneTrackName (i), "the whole track", "there is no track " + juce::String (i) + " now" });

        // the sends are added one by one onto the recorded tracks emptied of theirs, so a cycle is judged against the routing the recall leaves
        std::vector<std::vector<AuxSend>> live;
        for (int i = 0; i < n; ++i)
            live.push_back (scene.records (i) ? std::exchange (session.tracks[(size_t) i]->sends, {}) : session.tracks[(size_t) i]->sends);
        for (int i = 0; i < n; ++i)
            for (const auto& send : scene.strips[(size_t) i].sends)
            {
                juce::String reason;
                if (! isTrack (send.targetTrack))
                    reason = "there is no track " + juce::String (send.targetTrack) + " now";
                else if (send.targetTrack == i || ! session.tracks[(size_t) send.targetTrack]->isBus())
                    reason = "'" + sceneTrackName (send.targetTrack) + "' is not a bus this track can send to";
                else if (session.sendWouldCycleLocked (i, send.targetTrack))
                    reason = "it would create a feedback cycle with the routing as it is now";
                if (reason.isNotEmpty())
                    out.skipped.push_back ({ i, sceneTrackName (i), "send to track " + juce::String (send.targetTrack), reason });
                else
                    session.tracks[(size_t) i]->sends.push_back (send);
            }
        for (int i = 0; i < n; ++i)
            mix.strips[(size_t) i].sends = std::exchange (session.tracks[(size_t) i]->sends, std::move (live[(size_t) i]));

        for (int i = 0; i < n; ++i)
        {
            if (! scene.records (i)) continue;
            const auto& wanted = scene.strips[(size_t) i];
            auto& strip = mix.strips[(size_t) i];
            const auto& t = *session.tracks[(size_t) i];
            strip.gainDb = wanted.gainDb;
            strip.pan = wanted.pan;
            strip.width = wanted.width;
            strip.mute = wanted.mute;
            if (! t.soloSafe)
                strip.solo = wanted.solo;
            else if (wanted.solo != strip.solo)
                out.skipped.push_back ({ i, t.name, "the solo", "the track is solo_safe" });
            if (! t.frozen)
                planInserts (wanted.inserts, strip.inserts, i, t.name, out);
            else if (! wanted.inserts.empty())
                out.skipped.push_back ({ i, t.name, "the chain's bypasses", "the track is frozen" });

            if (wanted.instrument)
            {
                const auto item = "bypass of the instrument '" + wanted.instrument->plugin + "'";
                if (t.frozen)
                    out.skipped.push_back ({ i, t.name, item, "the track is frozen" });
                else if (t.instrument == nullptr)
                    out.skipped.push_back ({ i, t.name, item, "the track has no instrument now" });
                else if (t.instrument->plugin != wanted.instrument->plugin)
                    out.skipped.push_back ({ i, t.name, item, "the instrument now holds '" + t.instrument->plugin + "'" });
                else if (strip.instrument)
                    strip.instrument->bypass = wanted.instrument->bypass;
            }

            for (const auto& lane : t.automation)
            {
                if (! lane.enabled || lane.points.empty())
                    continue;
                if (lane.targetId == "volume")
                    out.automation.add ("Track '" + t.name + "': volume automation plays instead of the recalled fader.");
                else if (lane.targetId == "pan")
                    out.automation.add ("Track '" + t.name + "': pan automation plays instead of the recalled pan.");
                else if (juce::isPositiveAndBelow (lane.slotIndex, (int) strip.inserts.size()))
                    out.automation.add ("Track '" + t.name + "': automation keeps driving a parameter of '" + strip.inserts[(size_t) lane.slotIndex].plugin
                                        + "' in slot " + juce::String (lane.slotIndex) + "; a scene does not record plugin settings.");
            }
        }

        // groups by name; groups that share a name are matched in order
        for (size_t k = 0; k < scene.vcas.size(); ++k)
        {
            const auto& wanted = scene.vcas[k];
            int nth = 0;
            for (size_t j = 0; j < k; ++j)
                if (scene.vcas[j].group == wanted.group) ++nth;
            SceneVca* found = nullptr;
            for (auto& vca : mix.vcas)
                if (vca.group == wanted.group && nth-- == 0) { found = &vca; break; }
            if (found != nullptr) found->vcaDb = wanted.vcaDb;
            else out.skipped.push_back ({ -1, wanted.group, "the group's VCA offset", "there is no group of this name now" });
        }

        out.changes = compareMixesLocked (now, mix);
        return mix;
    }

    // Writes a planned mix (planSceneLocked: it has exactly the session's tracks, slots and groups) onto the session.
    void applyMixLocked (const Scene& mix)
    {
        session.masterDb = mix.masterDb;
        for (size_t j = 0; j < session.masterChain.size(); ++j)
            session.masterChain[j]->bypass = mix.masterInserts[j].bypass;
        for (size_t i = 0; i < session.tracks.size(); ++i)
        {
            auto& t = *session.tracks[i];
            const auto& strip = mix.strips[i];
            t.gainDb = strip.gainDb;
            t.pan = strip.pan;
            t.width = strip.width;
            t.mute = strip.mute;
            t.solo = strip.solo;
            t.sends = strip.sends;
            for (size_t j = 0; j < t.chain.size(); ++j)
                t.chain[j]->bypass = strip.inserts[j].bypass;
            if (t.instrument != nullptr && strip.instrument)
                t.instrument->bypass = strip.instrument->bypass;
        }
        for (size_t g = 0; g < session.groups.size(); ++g)
            session.groups[g].vcaDb = mix.vcas[g].vcaDb;
        session.routingChangedLocked();
    }

    static juce::String sceneValueText (const juce::var& v, const char* unit)
    {
        if (v.isVoid()) return "none";
        if (v.isBool()) return (bool) v ? "on" : "off";
        if (v.isDouble()) return juce::String ((double) v, 2) + unit;
        if (v.isObject())
            return juce::String ((double) v["level_db"], 2) + " dB " + ((bool) v["pre_fader"] ? "pre-fader" : "post-fader")
                   + ((bool) v["mute"] ? ", muted" : "");
        return v.toString();
    }

    static void addSceneChange (std::vector<SceneChange>& out, int track, const juce::String& where, const juce::String& field,
                                const juce::String& what, const juce::var& from, const juce::var& to, const char* unit = "",
                                int slot = -1, int target = -1)
    {
        out.push_back ({ track, where, field, slot, target, from, to,
                         where + ": " + what + " " + sceneValueText (from, unit) + " -> " + sceneValueText (to, unit) });
    }

    static void compareInserts (std::vector<SceneChange>& out, int track, const juce::String& where, const std::vector<SceneInsert>& a,
                                const std::vector<SceneInsert>& b)
    {
        for (size_t j = 0; j < juce::jmax (a.size(), b.size()); ++j)
        {
            const bool inA = j < a.size(), inB = j < b.size();
            if (! inA || ! inB || a[j].plugin != b[j].plugin)
                addSceneChange (out, track, where, "plugin", "slot " + juce::String ((int) j) + " holds",
                                inA ? juce::var (a[j].plugin) : juce::var(), inB ? juce::var (b[j].plugin) : juce::var(), "", (int) j);
            else if (a[j].bypass != b[j].bypass)
                addSceneChange (out, track, where, "bypass", "bypass of '" + a[j].plugin + "' (slot " + juce::String ((int) j) + ")",
                                a[j].bypass, b[j].bypass, "", (int) j);
        }
    }

    static void compareInstrument (std::vector<SceneChange>& out, int track, const juce::String& where,
                                   const std::optional<SceneInsert>& a, const std::optional<SceneInsert>& b)
    {
        if (! a && ! b)
            return;
        if (! a || ! b || a->plugin != b->plugin)
            addSceneChange (out, track, where, "instrument", "instrument holds", a ? juce::var (a->plugin) : juce::var(),
                            b ? juce::var (b->plugin) : juce::var());
        else if (a->bypass != b->bypass)
            addSceneChange (out, track, where, "bypass", "bypass of the instrument '" + a->plugin + "'", a->bypass, b->bypass);
    }

    std::vector<SceneChange> compareMixesLocked (const Scene& a, const Scene& b) const
    {
        std::vector<SceneChange> out;
        const auto number = [&out] (int track, const juce::String& where, const char* field, const char* what, float from, float to, const char* unit)
        {
            if (! juce::exactlyEqual (from, to))
                addSceneChange (out, track, where, field, what, (double) from, (double) to, unit);
        };
        const auto sendValue = [] (const AuxSend& s)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("level_db", (double) s.levelDb);
            o->setProperty ("pre_fader", s.preFader);
            o->setProperty ("mute", s.mute);
            return juce::var (o);
        };
        const auto sendTo = [] (const std::vector<AuxSend>& sends, int target) -> const AuxSend*
        {
            for (const auto& s : sends)
                if (s.targetTrack == target) return &s;
            return nullptr;
        };

        number (-1, "Master", "master_db", "fader", a.masterDb, b.masterDb, " dB");
        compareInserts (out, -1, "Master", a.masterInserts, b.masterInserts);

        for (size_t i = 0; i < juce::jmax (a.strips.size(), b.strips.size()); ++i)
        {
            const int track = (int) i;
            const auto where = sceneTrackName (track);
            const bool inA = a.records (track), inB = b.records (track);
            if (! inA || ! inB)
            {
                if (inA != inB)
                    addSceneChange (out, track, where, "strip", "the track is", inA ? "recorded" : "not recorded", inB ? "recorded" : "not recorded");
                continue;
            }
            const auto& x = a.strips[i];
            const auto& y = b.strips[i];
            number (track, where, "gain_db", "fader", x.gainDb, y.gainDb, " dB");
            number (track, where, "pan", "pan", x.pan, y.pan, "");
            number (track, where, "width", "width", x.width, y.width, "");
            if (x.mute != y.mute) addSceneChange (out, track, where, "mute", "mute", x.mute, y.mute);
            if (x.solo != y.solo) addSceneChange (out, track, where, "solo", "solo", x.solo, y.solo);
            for (const auto& s : x.sends)
            {
                const auto* other = sendTo (y.sends, s.targetTrack);
                if (other == nullptr || ! juce::exactlyEqual (s.levelDb, other->levelDb) || s.preFader != other->preFader || s.mute != other->mute)
                    addSceneChange (out, track, where, "send", "send to '" + sceneTrackName (s.targetTrack) + "'", sendValue (s),
                                    other != nullptr ? sendValue (*other) : juce::var(), "", -1, s.targetTrack);
            }
            for (const auto& s : y.sends)
                if (sendTo (x.sends, s.targetTrack) == nullptr)
                    addSceneChange (out, track, where, "send", "send to '" + sceneTrackName (s.targetTrack) + "'", juce::var(), sendValue (s),
                                    "", -1, s.targetTrack);
            compareInserts (out, track, where, x.inserts, y.inserts);
            compareInstrument (out, track, where, x.instrument, y.instrument);
        }

        // groups by name and, among equal names, by order
        const auto vcaOf = [] (const std::vector<SceneVca>& list, const juce::String& group, int nth) -> const SceneVca*
        {
            for (const auto& v : list)
                if (v.group == group && nth-- == 0) return &v;
            return nullptr;
        };
        const auto nthOf = [] (const std::vector<SceneVca>& list, size_t k)
        {
            int nth = 0;
            for (size_t j = 0; j < k; ++j)
                if (list[j].group == list[k].group) ++nth;
            return nth;
        };
        for (size_t k = 0; k < a.vcas.size(); ++k)
        {
            const auto* other = vcaOf (b.vcas, a.vcas[k].group, nthOf (a.vcas, k));
            if (other == nullptr || ! juce::exactlyEqual (a.vcas[k].vcaDb, other->vcaDb))
                addSceneChange (out, -1, a.vcas[k].group, "vca_db", "VCA offset", (double) a.vcas[k].vcaDb,
                                other != nullptr ? juce::var ((double) other->vcaDb) : juce::var(), " dB");
        }
        for (size_t k = 0; k < b.vcas.size(); ++k)
            if (vcaOf (a.vcas, b.vcas[k].group, nthOf (b.vcas, k)) == nullptr)
                addSceneChange (out, -1, b.vcas[k].group, "vca_db", "VCA offset", juce::var(), (double) b.vcas[k].vcaDb, " dB");
        return out;
    }

public:
    // ---- playlists (P4): alternatives of a track's clips, one of which plays --------------------------------------------------
    // A track with no playlist of its own has one implicit playlist, "Playlist 1", which plays. The playing clips stay in the track's clips;
    // the other playlists hold theirs (Session.h, Track::playlists). Each operation is one undo step (a non-structural one: the EditState
    // carries the playlists). A refusal names the reason and changes nothing.
    bool playlistTrackOk (int track, bool refuseFrozen, juce::String& error) const
    {
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        const auto& t = *session.tracks[(size_t) track];
        if (t.isBus()) { error = "Track '" + t.name + "' is a bus: it has no clips, so it has no playlists."; return false; }
        if (refuseFrozen && t.frozen) { error = "Track '" + t.name + "' is frozen: unfreeze it to switch or make a playlist."; return false; }
        return true;
    }

    // The entry that plays (0 for a track with none of its own).
    static int playingPlaylistIndex (const Track& t) { return t.playingPlaylist(); }

    // The playing clips go into the playing entry and the target's clips come out into the track. The entries keep their order.
    static void swapPlaylistLocked (Track& t, int target)
    {
        auto& from = t.playlists[(size_t) t.activePlaylist];
        from.clips = std::move (t.clips);
        from.midiClips = std::move (t.midiClips);
        t.clips.clear();
        t.midiClips.clear();
        auto& to = t.playlists[(size_t) target];
        t.clips = std::move (to.clips);
        t.midiClips = std::move (to.midiClips);
        to.clips.clear();
        to.midiClips.clear();
        t.activePlaylist = target;
    }

    // A new playlist, which then plays: a copy of the playing clips, or none. An empty name is the smallest free "Playlist N".
    bool newPlaylist (int track, const juce::String& name, bool copyCurrent, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! playlistTrackOk (track, true, error)) return false;
        auto& t = *session.tracks[(size_t) track];
        const auto text = name.trim();
        const juce::String chosen = text.isEmpty() ? t.freePlaylistName() : text;
        if (t.playlistNames().contains (chosen, true))
        {
            error = "Track '" + t.name + "' already has a playlist called '" + chosen + "'. Give another name.";
            return false;
        }
        auto before = captureIfNeeded (track);
        if (t.playlists.empty())
        {
            Playlist first;
            first.name = "Playlist 1";
            t.playlists.push_back (std::move (first));
            t.activePlaylist = 0;
        }
        Playlist fresh;
        fresh.name = chosen;
        if (copyCurrent)
        {
            fresh.clips = t.clips;
            fresh.midiClips = t.midiClips;
        }
        t.playlists.push_back (std::move (fresh));
        const auto original = (size_t) t.activePlaylist;
        swapPlaylistLocked (t, (int) t.playlists.size() - 1);
        if (copyCurrent)   // the copy that plays now goes on as the clips that played; the ones put away are the others
            for (auto& mc : t.playlists[original].midiClips) mc.identity = {};
        record (before, "New playlist");
        return true;
    }

    // Plays the named playlist (case-insensitively). The one that plays already changes nothing.
    bool switchPlaylist (int track, const juce::String& name, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! playlistTrackOk (track, true, error)) return false;
        auto& t = *session.tracks[(size_t) track];
        const auto wanted = name.trim();
        const auto names = t.playlistNames();
        if (wanted.isEmpty()) { error = "Give the name of the playlist to switch to. Its playlists: " + names.joinIntoString (", ") + "."; return false; }
        const int index = names.indexOf (wanted, true);
        if (index < 0) { error = "Track '" + t.name + "' has no playlist called '" + wanted + "'. Its playlists: " + names.joinIntoString (", ") + "."; return false; }
        if (index == playingPlaylistIndex (t)) return true;
        auto before = captureIfNeeded (track);
        swapPlaylistLocked (t, index);
        record (before, "Switch playlist");
        return true;
    }

    // Renames a playlist, the playing one too. The new name is trimmed, non-empty and unique on the track (case-insensitively).
    bool renamePlaylist (int track, const juce::String& name, const juce::String& newName, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! playlistTrackOk (track, false, error)) return false;
        auto& t = *session.tracks[(size_t) track];
        const auto names = t.playlistNames();
        const int index = names.indexOf (name.trim(), true);
        if (index < 0) { error = "Track '" + t.name + "' has no playlist called '" + name.trim() + "'. Its playlists: " + names.joinIntoString (", ") + "."; return false; }
        const auto text = newName.trim();
        if (text.isEmpty()) { error = "The new name is empty. Give the playlist a name."; return false; }
        if (names[index] == text) return true;
        for (int j = 0; j < names.size(); ++j)
            if (j != index && names[j].equalsIgnoreCase (text))
            {
                error = "Track '" + t.name + "' already has a playlist called '" + names[j] + "'. Give another name.";
                return false;
            }
        auto before = captureIfNeeded (kNoMidi);
        if (t.playlists.empty())
        {
            Playlist first;
            first.name = "Playlist 1";
            t.playlists.push_back (std::move (first));
            t.activePlaylist = 0;
        }
        t.playlists[(size_t) index].name = text;
        record (before, "Rename playlist");
        return true;
    }

    // Deletes a playlist that does not play: its clips go with it (one undo step gets them back). The playing one cannot be deleted.
    bool deletePlaylist (int track, const juce::String& name, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! playlistTrackOk (track, false, error)) return false;
        auto& t = *session.tracks[(size_t) track];
        const auto names = t.playlistNames();
        const int index = names.indexOf (name.trim(), true);
        if (index < 0) { error = "Track '" + t.name + "' has no playlist called '" + name.trim() + "'. Its playlists: " + names.joinIntoString (", ") + "."; return false; }
        if (index == playingPlaylistIndex (t))
        {
            error = "Playlist '" + names[index] + "' is the one that plays: switch to another playlist, then delete it.";
            return false;
        }
        auto before = captureIfNeeded (kNoMidi);
        t.playlists.erase (t.playlists.begin() + index);
        if (index < t.activePlaylist) --t.activePlaylist;
        record (before, "Delete playlist");
        return true;
    }

    // The master gain, clamped to -100..+12 dB.
    void setMasterDb (float db)
    {
        if (! std::isfinite (db)) return;
        const juce::ScopedLock sl (session.lock);
        const float value = juce::jlimit (-100.0f, 12.0f, db);
        if (same (value, session.masterDb)) return;
        auto before = captureIfNeeded (kNoMidi);
        session.masterDb = value;
        record (before, "Master gain");
    }

    // ---- tempo, signature, loop -----------------------------------------------------------------------------------------------
    // A frozen track plays its baked audio, so a beat-locked clip or MIDI clip on it must not move (it would move on the timeline
    // while its sound does not). `moves` is what relockBeats lists for the new map; true, with the reason, when one would move.
    bool frozenMoveRefused (const std::vector<Session::BeatMove>& moves, TempoMap::Refusal& refusal) const
    {
        for (const auto& mv : moves)
        {
            if (mv.track < 0 || mv.kind == "marker") continue;
            if (mv.from == mv.to) continue; // only a MIDI clip's length follows the tempo: the clip stays where the frozen audio has it
            if (mv.playlist.isNotEmpty()) continue; // a playlist that does not play is silent: its clip is not what the frozen audio holds
            const auto& tr = *session.tracks[(size_t) mv.track];
            if (! tr.frozen) continue;
            refusal.why = "Track '" + tr.name.toStdString() + "' is frozen and has a beat-locked clip that this tempo change would move:";
            refusal.fix = "unfreeze it or set the clip's lock to samples first.";
            return true;
        }
        return false;
    }

    // Adds or changes the tempo at a beat (TempoMap::setTempo: the bpm is clamped to 20..300, a beat before 0 is 0).
    bool setTempo (double beat, double bpm, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! std::isfinite (beat) || ! std::isfinite (bpm)) { error = "The beat and the tempo must be numbers."; return false; }
        if (beat > TempoMap::kMaxBeat) { error = "The beat is past the last one the tempo map allows (" + juce::String (TempoMap::kMaxBeat, 0) + " quarter notes)."; return false; }
        TempoMap probe = session.tempo;
        probe.setTempo (beat, bpm);
        if (sameTempo (probe, session.tempo)) return true;
        TempoMap::Refusal refusal;
        if (frozenMoveRefused (session.relockBeats (probe, false), refusal)) { error = juce::String (refusal.why + " " + refusal.fix); return false; }
        auto before = captureIfNeeded();
        session.relockBeats (probe, true); // beat-locked items move and MIDI clips keep their beats, in this same step
        session.tempo = probe;
        record (before, "Tempo");
        return true;
    }

    // Removes a tempo point. The first one is the project's start and stays.
    bool removeTempo (int index, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        TempoMap probe = session.tempo;
        if (! probe.removeTempo (index))
        {
            error = index == 0 ? "The first tempo is the start of the project and cannot be removed." : "No tempo " + juce::String (index);
            return false;
        }
        TempoMap::Refusal refusal;
        if (frozenMoveRefused (session.relockBeats (probe, false), refusal)) { error = juce::String (refusal.why + " " + refusal.fix); return false; }
        auto before = captureIfNeeded();
        session.relockBeats (probe, true); // beat-locked items move and MIDI clips keep their beats, in this same step
        session.tempo = probe;
        record (before, "Remove tempo");
        return true;
    }

    // Whether the tempo point at `index` glides to the next one (TempoMap::setRamp). The last point cannot.
    bool setTempoRamp (int index, bool ramp, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        TempoMap probe = session.tempo;
        if (! probe.setRamp (index, ramp))
        {
            error = index >= 0 && index < (int) session.tempo.points.size() ? "The last tempo has nothing to ramp to." : "No tempo " + juce::String (index);
            return false;
        }
        if (sameTempo (probe, session.tempo)) return true;
        TempoMap::Refusal refusal;
        if (frozenMoveRefused (session.relockBeats (probe, false), refusal)) { error = juce::String (refusal.why + " " + refusal.fix); return false; }
        auto before = captureIfNeeded();
        session.relockBeats (probe, true); // beat-locked items move and MIDI clips keep their beats, in this same step
        session.tempo = probe;
        record (before, ramp ? "Tempo ramp" : "Tempo ramp off");
        return true;
    }

    // The project's time signature, the first meter. An invalid denominator is ignored (see TempoMap::setSignature).
    void setSignature (int num, int den)
    {
        const juce::ScopedLock sl (session.lock);
        TempoMap probe = session.tempo;
        probe.setSignature (num, den);
        if (sameTempo (probe, session.tempo)) return;
        auto before = captureIfNeeded();
        session.tempo.setSignature (num, den);
        record (before, "Time signature");
    }

    // Replaces the whole tempo map (points and meters) in one undo step. The lists are validated as a whole (TempoMap::validate):
    // a refusal names the reason and the fix, and nothing changes. An identical map is not a step. `changed` says whether the
    // map differs from the current one; dryRun checks and says that, and changes nothing.
    // `moves` (optional) gets the beat-locked items that the map moves and the MIDI clips whose length in samples it changes, listed before anything changes (dry run or not).
    bool setTempoMap (const std::vector<TempoPoint>& points, const std::vector<MeterPoint>& meters, TempoMap::Refusal& refusal,
                      bool dryRun, bool& changed, std::vector<Session::BeatMove>* moves = nullptr)
    {
        const juce::ScopedLock sl (session.lock);
        changed = false;
        if (! TempoMap::validate (points, meters, refusal)) return false;
        TempoMap probe = session.tempo;
        probe.points = points;
        probe.meters = meters;
        changed = ! sameTempo (probe, session.tempo);
        const auto found = session.relockBeats (probe, false);
        if (moves != nullptr) *moves = found;
        if (frozenMoveRefused (found, refusal)) { changed = false; return false; }
        if (! changed || dryRun) return true;
        auto before = captureIfNeeded();
        session.relockBeats (probe, true);
        session.tempo = probe;
        record (before, "Tempo map");
        return true;
    }

    // A meter from bar `bar` on (a bar line, 1-based; bar 1 is the first meter). Refused with a reason for a bar below 1 or a
    // denominator that is not 1, 2, 4, 8, 16 or 32.
    bool setMeter (int bar, int num, int den, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (bar < 1) { error = "The meter starts at bar 1 or later."; return false; }
        TempoMap probe = session.tempo;
        if (! probe.setMeter (bar, num, den)) { error = "The denominator must be 1, 2, 4, 8, 16 or 32."; return false; }
        if (sameTempo (probe, session.tempo)) return true;
        auto before = captureIfNeeded();
        session.tempo.setMeter (bar, num, den);
        record (before, "Time signature");
        return true;
    }

    // Removes a meter. The first one is the project's start and stays.
    bool removeMeter (int index, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        TempoMap probe = session.tempo;
        if (! probe.removeMeter (index))
        {
            error = index == 0 ? "The first time signature is the start of the project and cannot be removed." : "No time signature " + juce::String (index);
            return false;
        }
        auto before = captureIfNeeded();
        session.tempo.removeMeter (index);
        record (before, "Remove time signature");
        return true;
    }

    // The loop, from `start` to `end` (both >= 0). An end that is not after the start leaves the loop off.
    void setLoop (juce::int64 start, juce::int64 end, bool on)
    {
        const juce::ScopedLock sl (session.lock);
        const juce::int64 s = juce::jmax ((juce::int64) 0, start), e = juce::jmax ((juce::int64) 0, end);
        const bool isOn = on && e > s;
        if (s == session.loopStart && e == session.loopEnd && isOn == session.loopOn) return;
        auto before = captureIfNeeded (kNoMidi);
        session.loopStart = s;
        session.loopEnd = e;
        session.loopOn = isOn;
        record (before, "Loop");
    }

    // Punch (F5): the range a take is trimmed to at the stop, one undo step like the loop. Refuses, with the reason and nothing changed, a start
    // before 0, an end not after the start, and turning on while the session is not layered (a punched take replaces what lies under it).
    bool setPunch (bool on, juce::int64 start, juce::int64 end, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (start < 0) { error = "Punch start cannot be negative."; return false; }
        if (end <= start) { error = "Punch end must be after punch start."; return false; }
        if (on && ! session.layered)
        {
            // the triangle is written as its UTF-8 bytes: a plain literal is not read as UTF-8 by every build of the string type
            error = juce::String (juce::CharPointer_UTF8 ("Punch needs layered clips (Project \xE2\x96\xB8 Layered clips): a punched take must replace what lies under it."));
            return false;
        }
        if (on == session.punchOn && start == session.punchStart && end == session.punchEnd) return true;
        auto before = captureIfNeeded (kNoMidi);
        session.punchOn = on;
        session.punchStart = start;
        session.punchEnd = end;
        record (before, "Punch");
        return true;
    }

    // The metronome (a click, not in the stems): an undo step like the loop.
    void setMetronome (bool on)
    {
        const juce::ScopedLock sl (session.lock);
        if (on == session.metronomeOn) return;
        auto before = captureIfNeeded (kNoMidi);
        session.metronomeOn = on;
        record (before, on ? "Metronome on" : "Metronome off");
    }

    // ---- markers --------------------------------------------------------------------------------------------------------------
    // Adds a marker. Returns its index in the sorted list.
    // `beatLocked`: the marker keeps the beat its position is on, as a tempo change moves it with its beat (see Session::placeStart).
    int addMarker (const juce::String& name, juce::int64 at, bool beatLocked = false)
    {
        const juce::ScopedLock sl (session.lock);
        auto before = captureIfNeeded (kNoMidi);
        const int index = session.addMarker (name, at, beatLocked);
        record (before, "Add marker");
        return index;
    }

    // Moves a marker; the list stays sorted and the marker keeps its name.
    // `movedTo` is its place in the list afterwards (a drag follows it by that: two markers can share a name and a position).
    bool moveMarker (int index, juce::int64 at, juce::String& error, int* movedTo = nullptr)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isMarker (index)) { error = "No marker " + juce::String (index); return false; }
        if (movedTo != nullptr) *movedTo = index;
        const juce::int64 start = juce::jmax ((juce::int64) 0, at);
        if (start == session.markers[(size_t) index].start) return true;
        auto before = captureIfNeeded (kNoMidi);
        session.moveMarker (index, start, error, movedTo);
        record (before, "Move marker");
        return true;
    }

    bool renameMarker (int index, const juce::String& name, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isMarker (index)) { error = "No marker " + juce::String (index); return false; }
        const auto text = name.trim();
        if (text.isEmpty()) { error = "The name is empty."; return false; }
        if (text == session.markers[(size_t) index].name) return true;
        auto before = captureIfNeeded (kNoMidi);
        session.markers[(size_t) index].name = text;
        record (before, "Rename marker");
        return true;
    }

    // Locks a marker to the beat it is on, or back to samples (as setClipLock). `movedTo` is its place in the list afterwards.
    bool setMarkerLock (int index, bool beats, juce::String& error, int* movedTo = nullptr)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isMarker (index)) { error = "No marker " + juce::String (index); return false; }
        if (movedTo != nullptr) *movedTo = index;
        if (session.markers[(size_t) index].beatLocked == beats) return true;
        auto before = captureIfNeeded (kNoMidi);
        session.markers[(size_t) index].beatLocked = beats;
        session.moveMarker (index, session.markers[(size_t) index].start, error, movedTo);
        record (before, beats ? "Lock marker to beats" : "Unlock marker");
        return true;
    }

    bool removeMarker (int index, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isMarker (index)) { error = "No marker " + juce::String (index); return false; }
        auto before = captureIfNeeded (kNoMidi);
        session.removeMarker (index, error);
        record (before, "Remove marker");
        return true;
    }

    // ---- automation -----------------------------------------------------------------------------------------------------------
    int addAutomationPoint (int track, const juce::String& targetId, juce::int64 sample, float value, AutoCurveType curve, juce::String& error)
    {
        if (! std::isfinite (value)) { error = "Automation value must be a finite number."; return -1; }
        int slotIdx = -1, paramIdx = -1;
        if (! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return -1;
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return -1; }
        auto& t = *session.tracks[(size_t) track];
        if (! autoTargetIsThere (t, track, slotIdx, paramIdx, error)) return -1;
        auto before = captureIfNeeded (kNoMidi);
        auto& lane = findOrCreateLane (t, targetId, slotIdx, paramIdx);
        const juce::int64 clampedSample = juce::jlimit ((juce::int64) 0, kMaxSafeSample, sample);
        const float clampedValue = juce::jlimit (0.0f, 1.0f, value);
        AutoPoint pt { clampedSample, clampedValue, curve };
        auto it = std::upper_bound (lane.points.begin(), lane.points.end(), pt.sample,
                                    [] (juce::int64 s, const AutoPoint& p) { return s < p.sample; });
        const int insertedIndex = (int) (it - lane.points.begin());
        lane.points.insert (it, pt);
        record (before, "Add automation point");
        return insertedIndex;
    }

    bool moveAutomationPoint (int track, const juce::String& targetId, int pointIndex, juce::int64 newSample, float newValue, juce::String& error, int* outNewIndex = nullptr)
    {
        if (! std::isfinite (newValue)) { error = "Automation value must be a finite number."; return false; }
        const juce::ScopedLock sl (session.lock);
        auto* lane = findAutomationLane (track, targetId, error);
        if (lane == nullptr) return false;
        if (! juce::isPositiveAndBelow (pointIndex, (int) lane->points.size()))
        {
            error = "No automation point " + juce::String (pointIndex) + " on lane '" + targetId + "'";
            return false;
        }
        const juce::int64 s = juce::jlimit ((juce::int64) 0, kMaxSafeSample, newSample);
        const float v = juce::jlimit (0.0f, 1.0f, newValue);
        auto& pt = lane->points[(size_t) pointIndex];
        if (pt.sample == s && same (pt.value, v))
        {
            if (outNewIndex != nullptr)
                *outNewIndex = pointIndex;
            return true;
        }
        auto before = captureIfNeeded (kNoMidi);
        pt.sample = s;
        pt.value = v;
        struct TaggedPoint { AutoPoint point; bool isMoved; };
        std::vector<TaggedPoint> tagged;
        tagged.reserve (lane->points.size());
        for (int i = 0; i < (int) lane->points.size(); ++i)
            tagged.push_back ({ lane->points[(size_t) i], i == pointIndex });
        std::stable_sort (tagged.begin(), tagged.end(),
                          [] (const TaggedPoint& a, const TaggedPoint& b) { return a.point.sample < b.point.sample; });
        int newIdx = pointIndex;
        for (int i = 0; i < (int) tagged.size(); ++i)
        {
            lane->points[(size_t) i] = tagged[(size_t) i].point;
            if (tagged[(size_t) i].isMoved)
                newIdx = i;
        }
        if (outNewIndex != nullptr)
            *outNewIndex = newIdx;
        record (before, "Move automation point");
        return true;
    }

    bool setAutomationPointCurve (int track, const juce::String& targetId, int pointIndex, AutoCurveType curve, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        auto* lane = findAutomationLane (track, targetId, error);
        if (lane == nullptr) return false;
        if (! juce::isPositiveAndBelow (pointIndex, (int) lane->points.size()))
        {
            error = "No automation point " + juce::String (pointIndex) + " on lane '" + targetId + "'";
            return false;
        }
        auto& pt = lane->points[(size_t) pointIndex];
        if (pt.curve == curve) return true;
        auto before = captureIfNeeded (kNoMidi);
        pt.curve = curve;
        record (before, "Automation curve");
        return true;
    }

    bool deleteAutomationPoint (int track, const juce::String& targetId, int pointIndex, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        auto* lane = findAutomationLane (track, targetId, error);
        if (lane == nullptr) return false;
        if (! juce::isPositiveAndBelow (pointIndex, (int) lane->points.size()))
        {
            error = "No automation point " + juce::String (pointIndex) + " on lane '" + targetId + "'";
            return false;
        }
        auto before = captureIfNeeded (kNoMidi);
        lane->points.erase (lane->points.begin() + pointIndex);
        record (before, "Delete automation point");
        return true;
    }

    bool setAutomationLaneEnabled (int track, const juce::String& targetId, bool enabled, juce::String& error)
    {
        int slotIdx = -1, paramIdx = -1;
        if (! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return false;
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        AutomationLane* existing = nullptr;
        for (auto& l : t.automation)
            if (l.targetId == targetId) { existing = &l; break; }
        if (existing != nullptr && existing->enabled == enabled) return true;
        if (existing == nullptr && ! autoTargetIsThere (t, track, slotIdx, paramIdx, error)) return false; // a lane that is there can always be switched
        auto before = captureIfNeeded (kNoMidi);
        auto& lane = existing != nullptr ? *existing : findOrCreateLane (t, targetId, slotIdx, paramIdx);
        lane.enabled = enabled;
        record (before, enabled ? "Enable automation" : "Disable automation");
        return true;
    }

    // Replaces the points of a lane (created when it is missing) with `points`, sorted by time. The same points change nothing.
    bool replaceAutomationPoints (int track, const juce::String& targetId, std::vector<AutoPoint> points, juce::String& error)
    {
        int slotIdx = -1, paramIdx = -1;
        if (! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return false;
        for (auto& p : points)
        {
            if (! std::isfinite (p.value)) { error = "Automation value must be a finite number."; return false; }
            p.sample = juce::jlimit ((juce::int64) 0, kMaxSafeSample, p.sample);
            p.value = juce::jlimit (0.0f, 1.0f, p.value);
        }
        std::stable_sort (points.begin(), points.end(), [] (const AutoPoint& a, const AutoPoint& b) { return a.sample < b.sample; });
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        if (! autoTargetIsThere (t, track, slotIdx, paramIdx, error)) return false;
        if (paramIdx >= 0)
        {
            const auto& slot = slotIdx < 0 ? t.instrument : t.chain[(size_t) slotIdx];
            if (slot != nullptr && slot->instance != nullptr && paramIdx >= slot->instance->getParameters().size())
            {
                error = "'" + slot->plugin + "' has no parameter " + juce::String (paramIdx) + " (it has " + juce::String (slot->instance->getParameters().size()) + ", numbered from 0).";
                return false;
            }
        }
        for (const auto& lane : t.automation)
            if (lane.targetId == targetId && std::equal (lane.points.begin(), lane.points.end(), points.begin(), points.end(),
                                                         [] (const AutoPoint& a, const AutoPoint& b) { return a.sample == b.sample && juce::exactlyEqual (a.value, b.value) && a.curve == b.curve; }))
                return true;
        auto before = captureIfNeeded (kNoMidi);
        findOrCreateLane (t, targetId, slotIdx, paramIdx).points = std::move (points);
        record (before, "Set automation");
        return true;
    }

    bool deleteAutomationLane (int track, const juce::String& targetId, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        const auto* lane = findAutomationLane (track, targetId, error);
        if (lane == nullptr) return false;
        auto before = captureIfNeeded (kNoMidi);
        auto& lanes = session.tracks[(size_t) track]->automation;
        lanes.erase (lanes.begin() + (lane - lanes.data()));
        record (before, "Delete automation lane");
        return true;
    }

    bool setTrackShowAutomation (int track, bool show, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        if (t.showAutomation == show) return true;
        t.showAutomation = show;
        session.dirty = true;
        session.bumpRevision();
        return true;
    }

    // The take sub-lanes of a track are shown or not (a view setting, saved with the project, not undone: as the automation lanes are).
    bool setTrackShowTakes (int track, bool show, juce::String& error)
    {
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        if (t.showTakes == show) return true;
        t.showTakes = show;
        session.dirty = true;
        session.bumpRevision();
        return true;
    }

    bool setTrackActiveAutoTarget (int track, const juce::String& targetId, juce::String& error)
    {
        int slotIdx = -1, paramIdx = -1;
        if (! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return false;
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        if (t.activeAutoTarget == targetId) return true;
        t.activeAutoTarget = targetId;
        session.dirty = true;
        session.bumpRevision();
        return true;
    }

    // The mode of a lane (F4): one undo step, or part of the gesture around it (the automation pass ends a Write lane as Touch inside its own
    // gesture). A lane that is missing is created, as a first point creates it, unless the mode is Read (then nothing changes).
    bool setAutomationMode (int track, const juce::String& targetId, AutoMode mode, juce::String& error)
    {
        int slotIdx = -1, paramIdx = -1;
        if (! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return false;
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
        auto& t = *session.tracks[(size_t) track];
        AutomationLane* existing = nullptr;
        for (auto& l : t.automation)
            if (l.targetId == targetId) { existing = &l; break; }
        if (! autoTargetIsThere (t, track, slotIdx, paramIdx, error)) return false;
        if (existing != nullptr ? existing->mode == mode : mode == AutoMode::Read) return true;
        auto before = captureIfNeeded (kNoMidi);
        auto& lane = existing != nullptr ? *existing : findOrCreateLane (t, targetId, slotIdx, paramIdx);
        lane.mode = mode;
        record (before, "Automation mode");
        return true;
    }

    // The automation writer's segment (F4): erases the points in (from, to] and puts one at `to` with `value`. With from == to it only sets
    // the point at `to` (a guard point beside the curve, erasing nothing). Creates the lane when it is missing. False for a bad track or target.
    bool writeAutomationSegment (int track, const juce::String& targetId, juce::int64 from, juce::int64 to, float value)
    {
        int slotIdx = -1, paramIdx = -1;
        juce::String error;
        if (! std::isfinite (value) || ! parseAutoTargetId (targetId, slotIdx, paramIdx, error)) return false;
        const juce::ScopedLock sl (session.lock);
        if (! isTrack (track)) return false;
        const juce::int64 a = juce::jlimit ((juce::int64) 0, kMaxSafeSample, from);
        const juce::int64 b = juce::jlimit ((juce::int64) 0, kMaxSafeSample, to);
        if (b < a) return false;
        auto before = captureIfNeeded (kNoMidi);
        const auto laneCount = session.tracks[(size_t) track]->automation.size();
        auto& lane = findOrCreateLane (*session.tracks[(size_t) track], targetId, slotIdx, paramIdx);
        const bool laneMade = session.tracks[(size_t) track]->automation.size() != laneCount;
        auto& pts = lane.points;
        const auto ptsBefore = pts;
        if (b > a)
            pts.erase (std::remove_if (pts.begin(), pts.end(), [a, b] (const AutoPoint& p) { return p.sample > a && p.sample <= b; }), pts.end());
        const float v = juce::jlimit (0.0f, 1.0f, value);
        auto it = std::lower_bound (pts.begin(), pts.end(), b, [] (const AutoPoint& p, juce::int64 s) { return p.sample < s; });
        if (it != pts.end() && it->sample == b)
        {
            it->value = v;
            it->curve = AutoCurveType::Linear;
        }
        else
        {
            pts.insert (it, AutoPoint { b, v, AutoCurveType::Linear });
        }
        const bool same = pts.size() == ptsBefore.size() && std::equal (pts.begin(), pts.end(), ptsBefore.begin(),
                              [] (const AutoPoint& x, const AutoPoint& y) { return x.sample == y.sample && x.value == y.value && x.curve == y.curve; });
        if (same && ! laneMade) return true; // nothing changed: no undo step
        record (before, "Write automation");
        return true;
    }

    // The writer's thinning (F4): removes the Linear points strictly inside [from, to] that lie within `tolerance` (normalised) of the line
    // through their neighbours; the ends stay. Returns how many it removed (0 for a missing lane, and nothing is recorded then).
    int thinAutomationRange (int track, const juce::String& targetId, juce::int64 from, juce::int64 to, float tolerance)
    {
        juce::String error;
        const juce::ScopedLock sl (session.lock);
        auto* lane = findAutomationLane (track, targetId, error);
        if (lane == nullptr) return 0;
        auto& pts = lane->points;
        const auto lo = (int) (std::lower_bound (pts.begin(), pts.end(), from, [] (const AutoPoint& p, juce::int64 s) { return p.sample < s; }) - pts.begin());
        const auto hi = (int) (std::upper_bound (pts.begin(), pts.end(), to, [] (juce::int64 s, const AutoPoint& p) { return s < p.sample; }) - pts.begin());
        // the candidates, found first: a change is recorded only when there is one
        int removable = 0;
        for (int i = lo + 1; i + 1 < hi; ++i)
        {
            const auto& p0 = pts[(size_t) (i - 1)];
            const auto& p1 = pts[(size_t) i];
            const auto& p2 = pts[(size_t) (i + 1)];
            if (p1.curve != AutoCurveType::Linear || p2.sample <= p0.sample) continue;
            const double t = (double) (p1.sample - p0.sample) / (double) (p2.sample - p0.sample);
            if (std::abs (p1.value - (p0.value + (p2.value - p0.value) * t)) <= tolerance) ++removable;
        }
        if (removable == 0) return 0;
        auto before = captureIfNeeded (kNoMidi);
        int removed = 0;
        int i = lo + 1, end = hi - 1; // interior points are i in (lo, end)
        while (i < end)
        {
            const auto& p0 = pts[(size_t) (i - 1)];
            const auto& p1 = pts[(size_t) i];
            const auto& p2 = pts[(size_t) (i + 1)];
            bool drop = false;
            if (p1.curve == AutoCurveType::Linear && p2.sample > p0.sample)
            {
                const double t = (double) (p1.sample - p0.sample) / (double) (p2.sample - p0.sample);
                drop = std::abs (p1.value - (p0.value + (p2.value - p0.value) * t)) <= tolerance;
            }
            if (drop)
            {
                pts.erase (pts.begin() + i);
                --end;
                ++removed;
            }
            else
            {
                ++i;
            }
        }
        if (removed > 0)
            record (before, "Thin automation");
        return removed;
    }

    // The writer's mark on a lane while a pass writes it (F4): a lane marked overriding is not played (findActiveLane, runChain). It is not an
    // edit: no undo step and not saved. The playback snapshot is republished so the audio thread sees the change.
    bool setAutomationOverriding (int track, const juce::String& targetId, bool overriding)
    {
        juce::String error;
        const juce::ScopedLock sl (session.lock);
        auto* lane = findAutomationLane (track, targetId, error);
        if (lane == nullptr) return false;
        if (lane->overriding == overriding) return true;
        lane->overriding = overriding;
        session.publishPlaybackSnapshotLocked();
        session.bumpRevision();
        return true;
    }

    // ---- view settings (not undone; saved with the project) -------------------------------------------------------------------
    void setSnap (bool on)
    {
        const juce::ScopedLock sl (session.lock);
        if (on == session.snapOn) return;
        session.snapOn = on;
        session.dirty = true;
        session.bumpRevision();
    }

    void setGrid (Grid g)
    {
        const juce::ScopedLock sl (session.lock);
        if (g == session.grid) return;
        session.grid = g;
        session.dirty = true;
        session.bumpRevision();
    }

    // The sample a position snaps to: the nearest grid line of the session's grid when snap is on (halfway goes up), else the sample
    // itself. Never before 0.
    juce::int64 snap (juce::int64 sample) const
    {
        const juce::ScopedLock sl (session.lock);
        const juce::int64 at = juce::jmax ((juce::int64) 0, sample);
        if (! session.snapOn)
            return at;
        return juce::jmax ((juce::int64) 0, (juce::int64) std::llround (session.tempo.snapSample ((double) at, session.grid)));
    }

    // ---- undo -----------------------------------------------------------------------------------------------------------------
    // The checks' view of the history's memory bound: a step of two given snapshots, and how many steps are kept.
    void pushStructuralForTest (std::shared_ptr<juce::XmlElement> before, std::shared_ptr<juce::XmlElement> after, const juce::String& label)
    {
        Step step;
        step.label = label;
        step.structural = true;
        step.beforeXml = std::move (before);
        step.afterXml = std::move (after);
        push (std::move (step));
    }
    int undoDepthForTest() const { return (int) undoSteps.size(); }

    bool canUndo() const { return gestureDepth == 0 && ! undoSteps.empty(); }
    bool canRedo() const { return gestureDepth == 0 && ! redoSteps.empty(); }

    // Puts back the state before the last edit (the current one goes to the redo stack). False when there is nothing to undo, or when
    // a non-structural step was taken at another track count: then both stacks are cleared.
    bool undo() { return applyStep (undoSteps, redoSteps, true); }

    // The mirror of undo: puts back the edit that was undone.
    bool redo() { return applyStep (redoSteps, undoSteps, false); }

    void clearUndo()
    {
        const juce::ScopedLock sl (session.lock);
        undoSteps.clear();
        redoSteps.clear();
        if (gestureDepth > 0)
        {
            gestureInvalid = true;
            gestureChanged = false;
        }
    }

    // The label of the edit that undo would revert ("Split clip"), or "" when there is none.
    juce::String undoLabel() const { return undoSteps.empty() ? juce::String() : undoSteps.back().label; }
    // The label of the edit that redo would make again, or "" when there is none.
    juce::String redoLabel() const { return redoSteps.empty() ? juce::String() : redoSteps.back().label; }

    // Whether undo (redo) puts the tracks in another order: whoever holds a track's number then has to let go of it.
    bool undoReorders() const { return ! undoSteps.empty() && undoSteps.back().reorders; }
    bool redoReorders() const { return ! redoSteps.empty() && redoSteps.back().reorders; }

    // Groups every edit made while it lives into ONE undo step, labelled `label`. Gestures nest: only the outermost one counts. The step
    // is pushed when the outermost one ends, and only if something in it changed.
    struct Gesture
    {
        Gesture (Editor& e, const juce::String& label) : editor (e)
        {
            const juce::ScopedLock sl (editor.session.lock);
            if (editor.gestureDepth++ == 0)
            {
                editor.gestureBefore = editor.session.captureEdit();
                editor.gestureTracks = (int) editor.session.tracks.size();
                editor.gestureLabel = label;
                editor.gestureChanged = false;
                editor.gestureInvalid = false;
            }
        }

        ~Gesture()
        {
            const juce::ScopedLock sl (editor.session.lock);
            if (--editor.gestureDepth == 0)
            {
                if (editor.gestureChanged && ! editor.gestureInvalid)
                    editor.push ({ std::move (editor.gestureBefore), editor.gestureTracks, editor.gestureLabel, false, {}, {} });
                editor.gestureInvalid = false;
                editor.gestureChanged = false;
                editor.gestureBefore = {};
            }
        }

        Gesture (const Gesture&) = delete;
        Gesture& operator= (const Gesture&) = delete;

    private:
        Editor& editor;
    };

private:
    static constexpr size_t kMaxSteps = 100;
    static constexpr size_t kMaxUndoBytes = 256u * 1024u * 1024u; // per list (undo, redo)
public:
    static constexpr int maxUndoSteps() { return (int) kMaxSteps; }
private:

    struct Step
    {
        EditState state;
        int tracks = 0;
        juce::String label;
        bool structural = false;
        std::shared_ptr<juce::XmlElement> beforeXml, afterXml;
        size_t bytes = 0; // what the step's two XML snapshots hold (see trimSteps)
        bool reorders = false; // a structural step after which a track number may be another track's (moveTrack, a batch with one, a restored snapshot)
    };

    // The audio files of the clips and the frozen tracks in the undo and redo steps, and of the clipboard (Session::canWriteOver). Called with the lock held.
    void collectHistoryFiles (std::set<juce::String>& paths) const
    {
        const auto fromClips = [&] (const std::vector<Clip>& clips)
        {
            for (const auto& c : clips)
                for (const auto& f : { c.file, c.fxOriginal }) paths.insert (f.getFullPathName());
        };
        for (const auto& cc : clipboardClips)
            if (! cc.isMidi)
                for (const auto& f : { cc.audio.file, cc.audio.fxOriginal }) paths.insert (f.getFullPathName());
        for (const auto* steps : { &undoSteps, &redoSteps })
            for (const auto& step : *steps)
            {
                for (const auto& xml : { step.beforeXml, step.afterXml })
                    if (xml != nullptr) snapshots::collectAudioPaths (*xml, {}, paths);
                for (const auto& clips : step.state.clips) fromClips (clips);
                for (const auto& lists : step.state.playlists)
                    for (const auto& p : lists) fromClips (p.clips);
            }
    }

    // The text a snapshot holds, counted by its attributes (the plugins' states are base64 attributes, nearly all of it).
    static size_t xmlBytes (const juce::XmlElement* e)
    {
        if (e == nullptr)
            return 0;
        size_t n = 64;
        for (int i = 0; i < e->getNumAttributes(); ++i)
            n += (size_t) e->getAttributeValue (i).length() + 16;
        for (auto* c : e->getChildIterator())
            n += xmlBytes (c);
        return n;
    }

    Session& session;
    std::vector<Step> undoSteps, redoSteps;
    std::vector<ClipboardClip> clipboardClips; // what copy/cut put there (see the clipboard section)
    int clipboardFrom = -1;
    int trackMoves = 0;                   // the tracks moved so far: runBatch reads whether its calls moved one
    double clipboardRate = 0.0;           // the session's rate when it was copied: a paste at another rate is refused
    int gestureDepth = 0;
    bool gestureChanged = false;
    bool gestureInvalid = false;
    EditState gestureBefore;
    std::vector<Session::Sounding> soundingBefore; // from captureIfNeeded to record
    int soundingScope = Session::kAllTracks;
    int gestureTracks = 0;
    juce::String gestureLabel;

    bool relinkClipOrMatching (int track, int clip, const juce::File& oldFile, const juce::File& newFile, int& relinkedCount, juce::String& error)
    {
        relinkedCount = 0;
        if (! newFile.existsAsFile())
        {
            error = newFile.getFileName() + " could not be found.";
            return false;
        }
        const juce::ScopedLock sl (session.lock);
        Clip* target = nullptr;
        if (track >= 0)
        {
            target = clipAt (track, clip, error);
            if (target == nullptr)
                return false;
        }
        if (target == nullptr)
        {
            bool hasMatch = false;
            if (oldFile != juce::File())
            {
                for (const auto& t : session.tracks) // every playlist: a missing file on one that does not play is relinked too
                    for (const auto* clipList : t->clipLists())
                        for (const auto& c : *clipList)
                            if (c.audio == nullptr && c.file == oldFile)
                                hasMatch = true;
            }
            if (! hasMatch)
            {
                error = "No matching missing audio clip was found.";
                return false;
            }
        }
        auto before = captureIfNeeded (kNoMidi);
        auto buf = session.loadPooledLocked (newFile, error);
        if (buf == nullptr)
            return false;
        auto applyRelink = [&] (Clip& c)
        {
            session.relinkClipLocked (c, newFile, buf);
            ++relinkedCount;
        };
        if (oldFile != juce::File())
        {
            for (auto& t : session.tracks)
                for (auto* clipList : t->clipLists())
                    for (auto& c : *clipList)
                        if (c.audio == nullptr && c.file == oldFile)
                            applyRelink (c);
        }
        if (relinkedCount == 0 && target != nullptr)
            applyRelink (*target);
        if (relinkedCount == 0)
        {
            error = "No matching missing audio clip was found.";
            return false;
        }
        session.finishRelinkLocked();
        record (before, "Locate audio");
        return true;
    }

    // Called under the lock before a change. What the clips sound is taken inside a gesture too: every step of a drag can stop a note. `midi` says whose MIDI
    // clips the change can reach: a track, all of them, or none (a fader, a marker, an audio clip), so that a drag does not read every note of the project.
    static constexpr int kAllMidi = Session::kAllTracks, kNoMidi = -2;
    std::optional<EditState> captureIfNeeded (int midi = kAllMidi)
    {
        soundingScope = midi;
        soundingBefore = midi == kNoMidi ? std::vector<Session::Sounding>() : session.soundingLocked (midi);
        if (gestureDepth > 0)
            return std::nullopt;
        return session.captureEdit();
    }

    // Called after a change, with the state from before it. Inside a gesture the step waits for the gesture's end.
    void record (std::optional<EditState>& before, const juce::String& label)
    {
        session.dirty = true;
        session.releaseStoppedLocked (soundingBefore, soundingScope); // whatever the edit was, a note it took away while it sounded ends
        soundingBefore.clear();
        session.publishPlaybackSnapshotLocked();
        session.bumpRevision();
        if (gestureDepth > 0)
        {
            if (! gestureInvalid)
                gestureChanged = true;
            return;
        }
        if (before)
            push ({ std::move (*before), (int) session.tracks.size(), label, false, {}, {} });
    }

    // Whether two captures hold the same project: which clip a clip is (its identity) is not part of it, so a clip deleted and made again as it
    // was changes nothing.
    static bool sameProject (const juce::XmlElement& a, const juce::XmlElement& b)
    {
        if (a.isEquivalentTo (&b, true)) return true;
        juce::XmlElement x (a), y (b);
        for (auto* root : { &x, &y })
            for (auto* track : root->getChildIterator())
            {
                for (auto* clip : track->getChildWithTagNameIterator ("MidiClip")) clip->removeAttribute ("identity");
                for (auto* list : track->getChildWithTagNameIterator ("Playlist"))
                    for (auto* clip : list->getChildWithTagNameIterator ("MidiClip")) clip->removeAttribute ("identity");
            }
        return x.isEquivalentTo (&y, true);
    }

    std::shared_ptr<juce::XmlElement> captureStructuralXml (bool forUndo = true) const
    {
        const Session::StatePrefetch states (session); // plugin states are read before the lock, not under it
        const juce::ScopedLock sl (session.lock);
        auto xml = session.toXml (session.projectFile, forUndo);
        // the folder the relative audio paths were written against: after a Save As elsewhere, an undo must still find these files there
        if (xml != nullptr && session.projectFile != juce::File())
            xml->setAttribute ("undoBase", session.projectFile.getParentDirectory().getFullPathName());
        return xml;
    }

    void recordStructural (std::shared_ptr<juce::XmlElement> before, const juce::String& label, bool reorders = false)
    {
        auto after = captureStructuralXml();
        const juce::ScopedLock sl (session.lock);
        if (gestureDepth > 0)
        {
            gestureInvalid = true;
            return;
        }
        Step step;
        step.label = label;
        step.structural = true;
        step.reorders = reorders;
        step.beforeXml = std::move (before);
        step.afterXml = std::move (after);
        push (std::move (step));
    }

    bool applyStep (std::vector<Step>& from, std::vector<Step>& to, bool undoing)
    {
        Step step;
        {
            const juce::ScopedLock sl (session.lock);
            if (gestureDepth > 0 || from.empty()) return false;
            if (! from.back().structural)
            {
                if (from.back().tracks != (int) session.tracks.size()) { clearUndo(); return false; }
                step = std::move (from.back());
                from.pop_back();
                to.push_back ({ session.captureEdit(), step.tracks, step.label, false, {}, {} });
                trimSteps (to);
                session.restoreEdit (step.state);
                return true;
            }
            step = std::move (from.back());
            from.pop_back();
        }
        if (onBeforeStructureChange)
            onBeforeStructureChange();
        auto currentXml = captureStructuralXml();
        const auto& targetXml = undoing ? step.beforeXml : step.afterXml;
        if (targetXml == nullptr || ! session.restoreEditXml (*targetXml))
        {
            // nothing changed: the step goes back, so a refused restore does not erase the history
            const juce::ScopedLock sl (session.lock);
            from.push_back (std::move (step));
            return false;
        }
        Step opposite;
        opposite.label = step.label;
        opposite.structural = true;
        opposite.reorders = step.reorders;
        if (step.reorders)
            clearClipboard();
        opposite.beforeXml = undoing ? std::move (step.beforeXml) : std::move (currentXml);
        opposite.afterXml = undoing ? std::move (currentXml) : std::move (step.afterXml);
        const juce::ScopedLock sl (session.lock);
        to.push_back (std::move (opposite));
        trimSteps (to);
        return true;
    }

    void push (Step step)
    {
        undoSteps.push_back (std::move (step));
        trimSteps (undoSteps);
        redoSteps.clear();
    }

    // The history is bounded by count and by memory. A structural step keeps two whole project XMLs, plugin states included; a sampler's state
    // is megabytes, so 100 steps could hold gigabytes and stall the window. The oldest steps go first; the newest always stays.
    static void trimSteps (std::vector<Step>& steps)
    {
        if (steps.size() > kMaxSteps)
            steps.erase (steps.begin(), steps.begin() + (std::ptrdiff_t) (steps.size() - kMaxSteps));
        size_t total = 0;
        for (auto& st : steps)
        {
            if (st.structural && st.bytes == 0)
                st.bytes = xmlBytes (st.beforeXml.get()) + xmlBytes (st.afterXml.get());
            total += st.bytes;
        }
        size_t drop = 0;
        while (total > kMaxUndoBytes && drop + 1 < steps.size())
            total -= steps[drop++].bytes;
        if (drop > 0)
            steps.erase (steps.begin(), steps.begin() + (std::ptrdiff_t) drop);
    }

    static std::vector<ClipRef> toClipRefs (const std::vector<std::pair<int, int>>& audioClips,
                                            const std::vector<std::pair<int, int>>& midiClips = {})
    {
        std::vector<ClipRef> refs;
        refs.reserve (audioClips.size() + midiClips.size());
        for (const auto& p : audioClips) refs.push_back ({ p.first, p.second, false });
        for (const auto& p : midiClips)  refs.push_back ({ p.first, p.second, true });
        return refs;
    }

    bool resolveUniqueClipsLocked (const std::vector<ClipRef>& refs, std::vector<ClipRef>& uniqueOut, juce::String& error)
    {
        uniqueOut.clear();
        for (const auto& r : refs)
        {
            if (r.isMidi)
            {
                if (midiClipAt (r.track, r.clip, error) == nullptr)
                    return false;
            }
            else
            {
                if (clipAt (r.track, r.clip, error) == nullptr)
                    return false;
            }
            if (std::find (uniqueOut.begin(), uniqueOut.end(), r) == uniqueOut.end())
                uniqueOut.push_back (r);
        }
        if (uniqueOut.empty())
        {
            error = "No clips selected.";
            return false;
        }
        return true;
    }

    void storeClipboardClipsLocked (const std::vector<ClipRef>& uniqueRefs)
    {
        int minTrack = std::numeric_limits<int>::max();
        for (const auto& r : uniqueRefs)
            minTrack = juce::jmin (minTrack, r.track);
        std::vector<ClipboardClip> next;
        next.reserve (uniqueRefs.size());
        for (const auto& r : uniqueRefs)
        {
            ClipboardClip item;
            item.isMidi = r.isMidi;
            item.trackOffset = r.track - minTrack;
            if (r.isMidi)
            {
                item.midi = session.tracks[(size_t) r.track]->midiClips[(size_t) r.clip];
                item.midiBeats = item.midi.length > 0 ? Session::midiClipBeats (session.tempo, item.midi) : 0.0;
            }
            else
            {
                item.audio = session.tracks[(size_t) r.track]->clips[(size_t) r.clip];
            }
            next.push_back (std::move (item));
        }
        clipboardClips = std::move (next);
        clipboardFrom = minTrack;
        clipboardRate = session.sampleRate;
    }

    void eraseClipsLocked (std::vector<ClipRef> uniqueRefs)
    {
        std::sort (uniqueRefs.begin(), uniqueRefs.end(), [] (const ClipRef& a, const ClipRef& b)
        {
            if (a.track != b.track) return a.track > b.track;
            if (a.isMidi != b.isMidi) return a.isMidi > b.isMidi;
            return a.clip > b.clip;
        });
        for (const auto& r : uniqueRefs)
        {
            if (r.isMidi)
            {
                auto& clips = session.tracks[(size_t) r.track]->midiClips;
                clips.erase (clips.begin() + r.clip);
            }
            else
            {
                auto& clips = session.tracks[(size_t) r.track]->clips;
                clips.erase (clips.begin() + r.clip);
            }
        }
    }

    // Appends a clip's notes in absolute beats (`absolute`: the clip's start is added, the clip's own beats are from its start),
    // cut at the clip's end. Called under the lock.
    static void appendClipNotes (const TempoMap& map, const MidiClip& mc, bool absolute, std::vector<MidiNote>& out, std::vector<MidiController>* controllersOut = nullptr)
    {
        const double startBeat = absolute ? map.samplesToBeats ((double) mc.start) : 0.0;
        const double endBeat = absolute ? map.samplesToBeats ((double) mc.end())
                                        : map.samplesToBeats ((double) mc.end()) - map.samplesToBeats ((double) mc.start);
        for (const auto& n : mc.notes)
        {
            if (! std::isfinite (n.startBeat) || ! std::isfinite (n.durationBeats) || n.durationBeats <= 0.0)
                continue;
            const double on = startBeat + n.startBeat;
            if (on >= endBeat) continue;
            const double off = std::min (on + n.durationBeats, endBeat);
            MidiNote copy = n;
            copy.startBeat = on;
            copy.durationBeats = off - on;
            out.push_back (copy);
        }
        if (controllersOut != nullptr)
            for (const auto& c : mc.controllers)
            {
                if (! std::isfinite (c.beat) || startBeat + c.beat >= endBeat) continue;
                MidiController copy = c;
                copy.beat = startBeat + c.beat;
                controllersOut->push_back (copy);
            }
    }

    // No other clip of the track is above clip `clip` (it is on top), or below it (it is at the bottom), by Session::isUpperOf. Under the lock.
    bool isOnTopLocked (int track, int clip) const
    {
        const auto& clips = session.tracks[(size_t) track]->clips;
        const Clip& c = clips[(size_t) clip];
        for (size_t j = 0; j < clips.size(); ++j)
            if (j != (size_t) clip && Session::isUpperOf (clips[j], j, c, (size_t) clip))
                return false;
        return true;
    }

    bool isAtBottomLocked (int track, int clip) const
    {
        const auto& clips = session.tracks[(size_t) track]->clips;
        const Clip& c = clips[(size_t) clip];
        for (size_t j = 0; j < clips.size(); ++j)
            if (j != (size_t) clip && Session::isUpperOf (c, (size_t) clip, clips[j], j))
                return false;
        return true;
    }

    // Where a point at source sample `at` goes on a gain line sorted by sample: the point that has that sample, or the first one after it.
    static std::vector<ClipGainPoint>::iterator gainPointPosition (std::vector<ClipGainPoint>& pts, juce::int64 at)
    {
        return std::lower_bound (pts.begin(), pts.end(), at, [] (const ClipGainPoint& p, juce::int64 a) { return p.at < a; });
    }

    bool isTrack (int track) const { return juce::isPositiveAndBelow (track, (int) session.tracks.size()); }
    bool isMarker (int index) const { return juce::isPositiveAndBelow (index, (int) session.markers.size()); }

    // The clip, or null with the reason. Valid until the clips of its track change.
    Clip* clipAt (int track, int clip, juce::String& error)
    {
        if (! isTrack (track)) { error = "No track " + juce::String (track); return nullptr; }
        auto& clips = session.tracks[(size_t) track]->clips;
        if (! juce::isPositiveAndBelow (clip, (int) clips.size()))
        {
            error = "No clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + ")";
            return nullptr;
        }
        return &clips[(size_t) clip];
    }

    MidiClip* midiClipAt (int track, int clip, juce::String& error)
    {
        if (! isTrack (track)) { error = "No track " + juce::String (track); return nullptr; }
        auto& clips = session.tracks[(size_t) track]->midiClips;
        if (! juce::isPositiveAndBelow (clip, (int) clips.size()))
        {
            error = "No MIDI clip " + juce::String (clip) + " on track " + juce::String (track) + " (it has " + juce::String ((int) clips.size()) + ")";
            return nullptr;
        }
        return &clips[(size_t) clip];
    }

    MidiNote* midiNoteAt (int track, int clip, int note, juce::String& error)
    {
        MidiClip* mc = midiClipAt (track, clip, error);
        if (mc == nullptr) return nullptr;
        if (! juce::isPositiveAndBelow (note, (int) mc->notes.size()))
        {
            error = "No note " + juce::String (note) + " in MIDI clip " + juce::String (clip);
            return nullptr;
        }
        return &mc->notes[(size_t) note];
    }

    static std::vector<int> resolveMidiNoteTargets (const MidiClip& mc, const std::vector<int>& notes, bool allIfEmpty)
    {
        std::vector<int> targets;
        const int count = (int) mc.notes.size();
        if (notes.empty())
        {
            if (! allIfEmpty)
                return targets;
            targets.reserve ((size_t) count);
            for (int i = 0; i < count; ++i)
                targets.push_back (i);
            return targets;
        }
        std::vector<bool> seen ((size_t) count, false);
        targets.reserve (notes.size());
        for (int idx : notes)
        {
            if (juce::isPositiveAndBelow (idx, count) && ! seen[(size_t) idx])
            {
                seen[(size_t) idx] = true;
                targets.push_back (idx);
            }
        }
        return targets;
    }

    static bool parseAutoTargetId (const juce::String& targetId, int& slotIndex, int& paramIndex, juce::String& error)
    {
        if (targetId == "volume" || targetId == "pan")
        {
            slotIndex = -1;
            paramIndex = -1;
            return true;
        }
        if (targetId.startsWith ("plugin:"))
        {
            const auto rest = targetId.substring (7);
            const int colon = rest.indexOfChar (':');
            if (colon > 0 && colon + 1 < rest.length())
            {
                const auto sStr = rest.substring (0, colon);
                const auto pStr = rest.substring (colon + 1);
                const bool isInst = (sStr == "-1");
                if ((isInst || sStr.containsOnly ("0123456789")) && pStr.containsOnly ("0123456789"))
                {
                    slotIndex = isInst ? -1 : sStr.getIntValue();
                    paramIndex = pStr.getIntValue();
                    if (slotIndex >= -1 && paramIndex >= 0)
                        return true;
                }
            }
        }
        error = "Invalid automation target '" + targetId + "'.";
        return false;
    }

    // Whether the plugin slot (or the instrument) a parsed target names is on the track.
    static bool autoTargetIsThere (const Track& t, int track, int slotIdx, int paramIdx, juce::String& error)
    {
        if (slotIdx >= (int) t.chain.size())
        {
            error = "No plugin " + juce::String (slotIdx) + " on track " + juce::String (track) + " (its chain has " + juce::String ((int) t.chain.size()) + ").";
            return false;
        }
        if (slotIdx == -1 && paramIdx >= 0 && t.instrument == nullptr) { error = "No instrument on track " + juce::String (track) + "."; return false; }
        return true;
    }

    AutomationLane* findAutomationLane (int track, const juce::String& targetId, juce::String& error)
    {
        if (! isTrack (track)) { error = "No track " + juce::String (track); return nullptr; }
        for (auto& lane : session.tracks[(size_t) track]->automation)
            if (lane.targetId == targetId)
                return &lane;
        error = "No automation lane '" + targetId + "' on track " + juce::String (track);
        return nullptr;
    }

    static AutomationLane& findOrCreateLane (Track& t, const juce::String& targetId, int slotIdx, int paramIdx)
    {
        for (auto& lane : t.automation)
            if (lane.targetId == targetId)
                return lane;
        AutomationLane lane;
        lane.targetId = targetId;
        lane.slotIndex = slotIdx;
        lane.paramIndex = paramIdx;
        lane.enabled = true;
        t.automation.push_back (std::move (lane));
        return t.automation.back();
    }

    // Two dB, pan or master values that are the same to a millionth (a value set by the editor is exact anyway).
    static bool same (float a, float b) { return std::abs (a - b) < 1e-6f; }

    // The tempo points (beat, bpm, ramp) and the meters (bar, numerator, denominator), so undo and redo and the repaint see every change.
    static bool sameTempo (const TempoMap& a, const TempoMap& b)
    {
        if (a.points.size() != b.points.size() || a.meters.size() != b.meters.size()) return false;
        for (size_t i = 0; i < a.points.size(); ++i)
            if (std::abs (a.points[i].beat - b.points[i].beat) > 1e-9 || std::abs (a.points[i].bpm - b.points[i].bpm) > 1e-9
                || a.points[i].ramp != b.points[i].ramp)
                return false;
        for (size_t i = 0; i < a.meters.size(); ++i)
            if (a.meters[i].bar != b.meters[i].bar || a.meters[i].numerator != b.meters[i].numerator
                || a.meters[i].denominator != b.meters[i].denominator)
                return false;
        return true;
    }
};

using Gesture = Editor::Gesture;
}
