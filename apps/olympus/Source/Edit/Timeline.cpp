// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Editor: playlists, tempo, meters, loop, markers and the view settings.

#include "../Edit.h"

namespace olympus
{
bool Editor::playlistTrackOk (int track, bool refuseFrozen, juce::String& error) const
{
    if (! isTrack (track)) { error = "No track " + juce::String (track); return false; }
    const auto& t = *session.tracks[(size_t) track];
    if (t.isBus()) { error = "Track '" + t.name + "' is a bus: it has no clips, so it has no playlists."; return false; }
    if (refuseFrozen && t.frozen) { error = "Track '" + t.name + "' is frozen: unfreeze it to switch or make a playlist."; return false; }
    return true;
}

void Editor::swapPlaylistLocked (Track& t, int target)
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

bool Editor::newPlaylist (int track, const juce::String& name, bool copyCurrent, juce::String& error)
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

bool Editor::switchPlaylist (int track, const juce::String& name, juce::String& error)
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

bool Editor::renamePlaylist (int track, const juce::String& name, const juce::String& newName, juce::String& error)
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

bool Editor::deletePlaylist (int track, const juce::String& name, juce::String& error)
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

void Editor::setMasterDb (float db)
{
    if (! std::isfinite (db)) return;
    const juce::ScopedLock sl (session.lock);
    const float value = juce::jlimit (-100.0f, 12.0f, db);
    if (same (value, session.masterDb)) return;
    auto before = captureIfNeeded (kNoMidi);
    session.masterDb = value;
    record (before, "Master gain");
}

bool Editor::frozenMoveRefused (const std::vector<Session::BeatMove>& moves, TempoMap::Refusal& refusal) const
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

bool Editor::setTempo (double beat, double bpm, juce::String& error)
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

bool Editor::removeTempo (int index, juce::String& error)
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

bool Editor::setTempoRamp (int index, bool ramp, juce::String& error)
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

void Editor::setSignature (int num, int den)
{
    const juce::ScopedLock sl (session.lock);
    TempoMap probe = session.tempo;
    probe.setSignature (num, den);
    if (sameTempo (probe, session.tempo)) return;
    auto before = captureIfNeeded();
    session.tempo.setSignature (num, den);
    record (before, "Time signature");
}

bool Editor::setTempoMap (const std::vector<TempoPoint>& points, const std::vector<MeterPoint>& meters, TempoMap::Refusal& refusal,
                  bool dryRun, bool& changed, std::vector<Session::BeatMove>* moves)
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

bool Editor::setMeter (int bar, int num, int den, juce::String& error)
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

bool Editor::removeMeter (int index, juce::String& error)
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

void Editor::setLoop (juce::int64 start, juce::int64 end, bool on)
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

bool Editor::setPunch (bool on, juce::int64 start, juce::int64 end, juce::String& error)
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

void Editor::setMetronome (bool on)
{
    const juce::ScopedLock sl (session.lock);
    if (on == session.metronomeOn) return;
    auto before = captureIfNeeded (kNoMidi);
    session.metronomeOn = on;
    record (before, on ? "Metronome on" : "Metronome off");
}

int Editor::addMarker (const juce::String& name, juce::int64 at, bool beatLocked)
{
    const juce::ScopedLock sl (session.lock);
    auto before = captureIfNeeded (kNoMidi);
    const int index = session.addMarker (name, at, beatLocked);
    record (before, "Add marker");
    return index;
}

bool Editor::moveMarker (int index, juce::int64 at, juce::String& error, int* movedTo)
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

bool Editor::renameMarker (int index, const juce::String& name, juce::String& error)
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

bool Editor::setMarkerLock (int index, bool beats, juce::String& error, int* movedTo)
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

bool Editor::removeMarker (int index, juce::String& error)
{
    const juce::ScopedLock sl (session.lock);
    if (! isMarker (index)) { error = "No marker " + juce::String (index); return false; }
    auto before = captureIfNeeded (kNoMidi);
    session.removeMarker (index, error);
    record (before, "Remove marker");
    return true;
}

void Editor::setSnap (bool on)
{
    const juce::ScopedLock sl (session.lock);
    if (on == session.snapOn) return;
    session.snapOn = on;
    session.dirty = true;
    session.bumpRevision();
}

void Editor::setGrid (Grid g)
{
    const juce::ScopedLock sl (session.lock);
    if (g == session.grid) return;
    session.grid = g;
    session.dirty = true;
    session.bumpRevision();
}

juce::int64 Editor::snap (juce::int64 sample) const
{
    const juce::ScopedLock sl (session.lock);
    const juce::int64 at = juce::jmax ((juce::int64) 0, sample);
    if (! session.snapOn)
        return at;
    return juce::jmax ((juce::int64) 0, (juce::int64) std::llround (session.tempo.snapSample ((double) at, session.grid)));
}
} // namespace olympus
