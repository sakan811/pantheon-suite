// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: the project as XML, saving it, and the state an undo step keeps.

#include "../Session.h"

namespace olympus
{
namespace
{
// The children of an element that has none yet, in the order they are added, put in at the end of the scope. XmlElement walks all the children it
// has to add one, so a lane of 300000 points took minutes to write.
class Children
{
public:
    explicit Children (juce::XmlElement& e) : parent (e) {}
    ~Children() { for (auto c = all.rbegin(); c != all.rend(); ++c) parent.prependChildElement (c->release()); }

    juce::XmlElement* add (const char* tag)
    {
        all.push_back (std::make_unique<juce::XmlElement> (tag));
        return all.back().get();
    }

private:
    juce::XmlElement& parent;
    std::vector<std::unique_ptr<juce::XmlElement>> all;
    JUCE_DECLARE_NON_COPYABLE (Children)
};
} // namespace

void Session::writeClipsXml (juce::XmlElement* e, const std::vector<Clip>& clips, const std::vector<MidiClip>& midiClips, const juce::File& relativeTo, bool forUndo)
{
    for (auto& c : clips)
    {
        auto* k = e->createNewChildElement ("Clip");
        Children inside (*k);
        k->setAttribute ("name", c.name);
        k->setAttribute ("file", c.file != juce::File() && relativeTo != juce::File()
                                      ? c.file.getRelativePathFrom (relativeTo.getParentDirectory())
                                      : c.file.getFullPathName());
        k->setAttribute ("path", c.file.getFullPathName());
        k->setAttribute ("start", juce::String (c.start));
        k->setAttribute ("offset", juce::String (c.offset));
        k->setAttribute ("length", juce::String (c.length));
        k->setAttribute ("gainDb", (double) c.gainDb);
        k->setAttribute ("fadeIn", juce::String (c.fadeIn));
        k->setAttribute ("fadeOut", juce::String (c.fadeOut));
        k->setAttribute ("mute", c.mute);
        k->setAttribute ("layer", c.layer);
        if (c.beatLocked) k->setAttribute ("beatTicks", juce::String (c.beatTicks));
        if (c.takeGroup >= 0)
        {
            k->setAttribute ("takeGroup", c.takeGroup);
            k->setAttribute ("takeIndex", c.takeIndex);
            k->setAttribute ("comp", c.comp);
        }
        for (const auto& p : c.gainEnv)
        {
            auto* pe = inside.add ("GainPoint");
            pe->setAttribute ("at", juce::String (p.at));
            pe->setAttribute ("db", (double) p.db);
        }
        if (c.isStretched()) // written only when stretched, so an unstretched project keeps its bytes
        {
            k->setAttribute ("stretch", juce::String (c.stretch, 17)); // 17 decimals: the ratio reads back to the same bits
            k->setAttribute ("pitch", juce::String (c.pitch, 17));
            k->setAttribute ("stretchFast", c.stretchFast);
            for (const auto& w : c.warp)
            {
                auto* we = inside.add ("Warp");
                we->setAttribute ("source", juce::String (w.source));
                we->setAttribute ("out", juce::String (w.out));
            }
        }
        if (! c.fx.empty()) // written only with effects, so an unused clip keeps its bytes; the original is written as the clip's file is
        {
            k->setAttribute ("originalFile", c.fxOriginal != juce::File() && relativeTo != juce::File()
                                                 ? c.fxOriginal.getRelativePathFrom (relativeTo.getParentDirectory())
                                                 : c.fxOriginal.getFullPathName());
            k->setAttribute ("originalPath", c.fxOriginal.getFullPathName());
            for (const auto& fx : c.fx)
            {
                auto* fe = inside.add ("Effect");
                fe->setAttribute ("plugin", fx.plugin);
                fe->setAttribute ("state", fx.state.toBase64Encoding());
            }
        }
    }
    for (auto& mc : midiClips)
    {
        auto* k = e->createNewChildElement ("MidiClip");
        Children inside (*k);
        k->setAttribute ("name", mc.name);
        if (forUndo) k->setAttribute ("identity", juce::String (mc.identity.value));
        k->setAttribute ("start", juce::String (mc.start));
        k->setAttribute ("length", juce::String (mc.length));
        k->setAttribute ("mute", mc.mute);
        if (mc.beatLocked) k->setAttribute ("beatTicks", juce::String (mc.beatTicks));
        for (auto& note : mc.notes)
        {
            auto* ne = inside.add ("Note");
            ne->setAttribute ("startBeat", note.startBeat);
            ne->setAttribute ("durationBeats", note.durationBeats);
            ne->setAttribute ("pitch", note.pitch);
            ne->setAttribute ("velocity", note.velocity);
            ne->setAttribute ("channel", note.channel);
        }
        for (auto& c : mc.controllers)
        {
            auto* ce = inside.add ("Controller");
            ce->setAttribute ("beat", c.beat);
            ce->setAttribute ("kind", MidiController::kindName (c.kind));
            if (c.kind == MidiController::Kind::Cc || c.kind == MidiController::Kind::KeyPressure) ce->setAttribute ("number", c.number);
            ce->setAttribute ("value", c.value);
            ce->setAttribute ("channel", c.channel);
        }
    }
}

std::unique_ptr<juce::XmlElement> Session::toXml (const juce::File& relativeTo, bool forUndo) const
{
    auto xml = std::make_unique<juce::XmlElement> ("OlympusProject");
    xml->setAttribute ("version", anyControllers (true) ? kProjectVersion : anyAbsentStrip() ? kProjectVersionAbsentStrip : anyControllers() ? kProjectVersionControllers : anyWidth() ? kProjectVersionWidth : anyMuteKeepsPreSends() ? kProjectVersionMute : anyPostFader() ? kProjectVersionPost : anySoloFlags() ? kProjectVersionSolo : ! scenes.empty() ? kProjectVersionScenes : anyEffects() ? kProjectVersionEffects
                                  : anyPlaylists() ? kProjectVersionPlaylists : anyStretched() ? kProjectVersionStretched
                                  : (tempo.needsVersion5() || anyBeatLocked()) ? kProjectVersionBeats : kProjectVersionPlain);
    xml->setAttribute ("name", name);
    xml->setAttribute ("sampleRate", sampleRate);
    xml->setAttribute ("masterDb", (double) masterDb);
    xml->setAttribute ("loopStart", juce::String (loopStart));
    xml->setAttribute ("loopEnd", juce::String (loopEnd));
    xml->setAttribute ("loopOn", loopOn);
    xml->setAttribute ("punchOn", punchOn);
    xml->setAttribute ("punchStart", juce::String (punchStart));
    xml->setAttribute ("punchEnd", juce::String (punchEnd));
    xml->setAttribute ("metronome", metronomeOn);
    xml->setAttribute ("snap", snapOn);
    xml->setAttribute ("grid", (int) grid);
    xml->setAttribute ("layered", layered);
    xml->setAttribute ("crossfadeMs", crossfadeMs);
    xml->setAttribute ("tsNum", tempo.meters.front().numerator);
    xml->setAttribute ("tsDen", tempo.meters.front().denominator);
    for (std::size_t i = 0; i < tempo.points.size(); ++i)
    {
        auto* e = xml->createNewChildElement ("Tempo");
        e->setAttribute ("beat", tempo.points[i].beat);
        e->setAttribute ("bpm", tempo.points[i].bpm);
        if (tempo.rampsFrom (i))
            e->setAttribute ("ramp", 1);
    }
    for (std::size_t i = 1; i < tempo.meters.size(); ++i)
    {
        auto* e = xml->createNewChildElement ("Meter");
        e->setAttribute ("bar", tempo.meters[i].bar);
        e->setAttribute ("num", tempo.meters[i].numerator);
        e->setAttribute ("den", tempo.meters[i].denominator);
    }
    for (auto& m : markers)
    {
        auto* e = xml->createNewChildElement ("Marker");
        e->setAttribute ("name", m.name);
        e->setAttribute ("sample", juce::String (m.start));
        if (m.beatLocked) e->setAttribute ("beatTicks", juce::String (m.beatTicks));
    }
    auto* groupsXml = xml->createNewChildElement ("Groups");
    for (const auto& g : groups)
    {
        auto* ge = groupsXml->createNewChildElement ("Group");
        ge->setAttribute ("name", g.name);
        if (g.colour != 0)
            ge->setAttribute ("colour", juce::String::toHexString ((juce::int64) g.colour).toUpperCase());
        ge->setAttribute ("active", g.active);
        ge->setAttribute ("gain", g.gain);
        ge->setAttribute ("mute", g.mute);
        ge->setAttribute ("solo", g.solo);
        ge->setAttribute ("arm", g.arm);
        ge->setAttribute ("vcaDb", (double) g.vcaDb);
    }
    for (auto& t : tracks)
    {
        auto* e = xml->createNewChildElement ("Track");
        e->setAttribute ("name", t->name);
        if (t->colour != 0)
            e->setAttribute ("colour", juce::String::toHexString ((juce::int64) t->colour).toUpperCase());
        e->setAttribute ("polarity", t->polarity);
        e->setAttribute ("monitor", monitorName (t->monitor));
        e->setAttribute ("group", t->group);
        e->setAttribute ("kind", t->isBus() ? "bus" : (t->kind == TrackKind::Midi ? "midi" : "audio"));
        e->setAttribute ("outputTrack", t->outputTrack);
        if (t->mixOrder != Track::kNoMixOrder)
            e->setAttribute ("mixOrder", t->mixOrder);
        e->setAttribute ("pan", (double) t->pan);
        if (t->width != 1.0f)
            e->setAttribute ("width", (double) t->width);
        e->setAttribute ("gainDb", (double) t->gainDb);
        e->setAttribute ("mute", t->mute);
        e->setAttribute ("solo", t->solo);
        if (t->soloIsolate)
            e->setAttribute ("soloIsolate", true);
        if (t->soloSafe)
            e->setAttribute ("soloSafe", true);
        if (! t->mutePreSends)
            e->setAttribute ("mutePreSends", false);
        e->setAttribute ("armed", t->armed);
        e->setAttribute ("inputLeft", t->inputLeft);
        e->setAttribute ("inputRight", t->inputRight);
        e->setAttribute ("isMidi", t->isMidi);
        e->setAttribute ("showAutomation", t->showAutomation);
        e->setAttribute ("showTakes", t->showTakes);
        e->setAttribute ("activeAutoTarget", t->activeAutoTarget);
        e->setAttribute ("frozen", t->frozen);
        if (t->frozen && t->frozenFile != juce::File())
        {
            e->setAttribute ("frozenFile", relativeTo != juce::File()
                                               ? t->frozenFile.getRelativePathFrom (relativeTo.getParentDirectory())
                                               : t->frozenFile.getFullPathName());
            e->setAttribute ("frozenPath", t->frozenFile.getFullPathName());
        }
        for (const auto& snd : t->sends)
        {
            auto* se = e->createNewChildElement ("Send");
            se->setAttribute ("targetTrack", snd.targetTrack);
            se->setAttribute ("levelDb", (double) snd.levelDb);
            se->setAttribute ("preFader", snd.preFader);
            se->setAttribute ("mute", snd.mute);
        }
        writeClipsXml (e, t->clips, t->midiClips, relativeTo, forUndo);
        // The other playlists: a <Playlist> with its clips, the playing one with none (its clips are the Clip children above).
        if (! t->playlists.empty())
            for (std::size_t pi = 0; pi < t->playlists.size(); ++pi)
            {
                const auto& p = t->playlists[pi];
                auto* pe = e->createNewChildElement ("Playlist");
                pe->setAttribute ("name", p.name);
                pe->setAttribute ("active", juce::String ((int) pi == t->activePlaylist ? "true" : "false"));
                writeClipsXml (pe, p.clips, p.midiClips, relativeTo, forUndo);
            }
        if (t->instrument != nullptr)
            writeSlotXml (*e, "Instrument", *t->instrument);
        for (auto& s : t->chain)
            writeSlotXml (*e, "Slot", *s);
        for (const auto& lane : t->automation)
        {
            auto* ae = e->createNewChildElement ("AutomationLane");
            Children inside (*ae);
            ae->setAttribute ("targetId", lane.targetId);
            ae->setAttribute ("slotIndex", lane.slotIndex);
            ae->setAttribute ("paramIndex", lane.paramIndex);
            ae->setAttribute ("enabled", lane.enabled);
            ae->setAttribute ("mode", autoModeName (lane.mode));
            for (const auto& pt : lane.points)
            {
                auto* pe = inside.add ("Point");
                pe->setAttribute ("sample", juce::String (pt.sample));
                pe->setAttribute ("value", (double) pt.value);
                pe->setAttribute ("curve", (int) pt.curve);
            }
        }
    }
    auto* mc = xml->createNewChildElement ("MasterChain");
    for (auto& s : masterChain)
        writeSlotXml (*mc, "Plugin", *s);
    writeScenesXml (*xml);
    return xml;
}

bool Session::save (const juce::File& file, juce::String& error)
{
    const auto nextName = file.getFileNameWithoutExtension(); // the project is named after its file
    std::unique_ptr<juce::XmlElement> xml;
    const StatePrefetch states (*this); // the plugins' states are read before the lock is taken
    {
        const juce::ScopedLock sl (lock);
        const auto previousName = name;
        name = nextName;
        xml = toXml (file);
        name = previousName;
    }
    file.getParentDirectory().createDirectory();
    juce::TemporaryFile temp (file);
    if (! xml->writeTo (temp.getFile()) || ! temp.overwriteTargetFileWithTemporary())
    {
        error = "Cannot write " + file.getFullPathName();
        return false;
    }
    const juce::ScopedLock sl (lock);
    name = nextName;
    projectFile = file;
    dirty = false;
    bumpRevision();
    return true;
}

bool Session::saveCopy (const juce::File& file, juce::String& error)
{
    std::unique_ptr<juce::XmlElement> xml;
    const StatePrefetch states (*this);
    {
        const juce::ScopedLock sl (lock);
        xml = toXml (file);
    }
    file.getParentDirectory().createDirectory();
    juce::TemporaryFile temp (file);
    if (! xml->writeTo (temp.getFile()) || ! temp.overwriteTargetFileWithTemporary())
    {
        error = "Cannot write " + file.getFullPathName();
        return false;
    }
    return true;
}

bool Session::restoreEditXml (const juce::XmlElement& xml, juce::StringArray* warningsOut, juce::String* why)
{
    if (! xml.hasTagName ("OlympusProject"))
        return false;
    if (xml.getIntAttribute ("version", 1) > kProjectVersion)
        return false;

    juce::File baseDir;
    double currentRate = 0.0;
    {
        const juce::ScopedLock sl (lock);
        baseDir = projectFile != juce::File() ? projectFile.getParentDirectory() : juce::File();
        currentRate = sampleRate;
    }
    // an undo step names the folder its relative paths were written against (Editor::captureStructuralXml), which a Save As may have left
    if (const auto undoBase = xml.getStringAttribute ("undoBase"); undoBase.isNotEmpty() && juce::File::isAbsolutePath (undoBase) && juce::File (undoBase).isDirectory())
        baseDir = juce::File (undoBase);
    const double xmlRate = xml.getDoubleAttribute ("sampleRate", 0.0);
    const double usableXmlRate = (std::isfinite (xmlRate) && xmlRate >= kMinValidRate && xmlRate <= kMaxValidRate) ? xmlRate : 0.0;
    const bool convert = currentRate > 0.0 && usableXmlRate > 0.0 && std::abs (usableXmlRate - currentRate) >= 0.5;
    const double parseRate = convert || currentRate <= 0.0 ? usableXmlRate : currentRate;

    if (convert)
        pool.clear();   // it holds the files at the session's rate, and this XML is read at another
    auto parsed = parseXml (xml, baseDir, parseRate);
    if (juce::String problem; convert && ! canResampleTracks (parsed.tracks, usableXmlRate, currentRate, problem))
    {
        pool.clear();
        if (why != nullptr) *why = problem;
        return false;
    }

    const juce::ScopedLock sl (lock);
    clearProjectPlayheadsLocked();
    tracks.swap (parsed.tracks);   // the old ones go with `parsed`, after the lock
    ++trackOrder;
    refreshMonitoringLocked();
    groups = std::move (parsed.groups);
    masterChain.swap (parsed.masterChain);
    attachProjectPlayheadsLocked();
    masterDb = parsed.masterDb;
    scenes = std::move (parsed.scenes);
    tempo = parsed.tempo;
    if (sampleRate > 0.0)
        tempo.sampleRate = sampleRate;
    markers = std::move (parsed.markers);
    loopStart = parsed.loopStart;
    loopEnd = parsed.loopEnd;
    loopOn = parsed.loopOn;
    punchOn = parsed.punchOn;
    punchStart = parsed.punchStart;
    punchEnd = parsed.punchEnd;
    metronomeOn = parsed.metronomeOn;
    grid = parsed.grid;
    snapOn = parsed.snapOn;
    layered = parsed.layered;
    crossfadeMs = parsed.crossfadeMs;
    updateCrossfadeLocked();
    if (warningsOut != nullptr)
        *warningsOut = parsed.problems;
    if (convert)
    {
        // everything put in above counts samples of the XML's rate: the session is at that rate for the length of this conversion
        sampleRate = usableXmlRate;
        tempo.sampleRate = usableXmlRate;
        juce::String problem;
        const bool converted = adoptRate (currentRate, problem);
        jassertquiet (converted);   // canResampleTracks answered for it
        pool.clear();   // converted twice (the file to the XML's rate, that to the session's): an undo, or a clip added later, reads the file itself
    }

    prepareLocked (offline);
    updateLatenciesLocked();
    publishPlaybackSnapshotLocked();
    dirty = true;
    bumpRevision();
    return true;
}

juce::MemoryBlock Session::stateOf (const Slot& s) const
{
    if (const auto it = prefetched.find (&s); it != prefetched.end())
        return it->second;
    juce::MemoryBlock mb;
    if (s.instance != nullptr) s.instance->getStateInformation (mb);
    else mb = s.savedState;
    return mb;
}

EditState Session::captureEdit() const
{
    const juce::ScopedLock sl (lock);
    EditState e;
    for (auto& t : tracks)
    {
        e.clips.push_back (t->clips);
        e.midiClips.push_back (t->midiClips);
        e.playlists.push_back (t->playlists);
        e.activePlaylist.push_back (t->activePlaylist);
        e.automation.push_back (t->automation);
        EditState::Mix mix;
        mix.name = t->name;
        mix.gainDb = t->gainDb;
        mix.pan = t->pan;
        mix.width = t->width;
        mix.mute = t->mute;
        mix.solo = t->solo;
        mix.soloIsolate = t->soloIsolate;
        mix.soloSafe = t->soloSafe;
        mix.mutePreSends = t->mutePreSends;
        mix.monitor = t->monitor;
        e.mix.push_back (mix);
    }
    for (const auto& g : groups)
        e.groupVcaDb.push_back (g.vcaDb);
    e.masterDb = masterDb;
    e.scenes = scenes;
    e.tempo = tempo;
    e.markers = markers;
    e.loopStart = loopStart;
    e.loopEnd = loopEnd;
    e.loopOn = loopOn;
    e.punchOn = punchOn;
    e.punchStart = punchStart;
    e.punchEnd = punchEnd;
    e.metronomeOn = metronomeOn;
    return e;
}

std::vector<Session::Sounding> Session::soundingLocked (int only) const   // of every track, or of one: the others are empty then
{
    std::vector<Sounding> all;
    const juce::int64 now = lastProcessedEnd;
    if (now < 0) return all;   // nothing has played
    all.resize (tracks.size());
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        if (only != kAllTracks && only != (int) i) continue;
        midiClipsScanned += (int) tracks[i]->midiClips.size();
        for (const auto& mc : tracks[i]->midiClips)
            if (! mc.mute && mc.length > 0 && mc.start < now && mc.end() >= now)
                forEachPlayedNote (mc, tempo, [&] (juce::int64 on, juce::int64 off, int ch, int pitch, juce::uint8)
                {
                    if (on < now && off >= now) all[i].notes.push_back ((ch - 1) * 128 + pitch);
                });
        std::sort (all[i].notes.begin(), all[i].notes.end());
        all[i].controllers = heldControllers (tracks[i]->midiClips, tempo, now);
    }
    return all;
}

void Session::releaseStoppedLocked (const std::vector<Sounding>& before, int only)
{
    if (before.size() != tracks.size() || before.empty()) return;
    const auto after = soundingLocked (only);
    if (after.size() != before.size()) return;
    for (size_t i = 0; i < before.size(); ++i)
    {
        auto& t = *tracks[i];
        std::vector<int> stopped;
        std::set_difference (before[i].notes.begin(), before[i].notes.end(), after[i].notes.begin(), after[i].notes.end(), std::back_inserter (stopped));
        for (const int n : stopped)
            t.releasedNotes.set (n / 128 + 1, n % 128);
        std::vector<int> held;
        std::set_difference (after[i].notes.begin(), after[i].notes.end(), before[i].notes.begin(), before[i].notes.end(), std::back_inserter (held));
        for (const int n : held)
            t.releasedNotes.clear (n / 128 + 1, n % 128);
        const auto& was = before[i].controllers;
        const auto& is = after[i].controllers;
        for (size_t ch = 0; ch < 16; ++ch)
            if ((was.pedal[ch] != 0 && was.pedal[ch] != is.pedal[ch]) || (was.bend[ch] != 0 && was.bend[ch] != is.bend[ch])
                || (was.pressure[ch] != 0 && was.pressure[ch] != is.pressure[ch]))
                t.releasedChannels = (juce::uint16) (t.releasedChannels | (1u << ch));
    }
}

void Session::restoreEdit (const EditState& e)
{
    const juce::ScopedLock sl (lock);
    if (e.clips.size() != tracks.size() || e.midiClips.size() != tracks.size() || e.mix.size() != tracks.size()
        || e.playlists.size() != tracks.size() || e.activePlaylist.size() != tracks.size())
        return;
    const auto sounding = soundingLocked();
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        auto& t = *tracks[i];
        t.clips = e.clips[i];
        t.midiClips = e.midiClips[i];
        t.playlists = e.playlists[i];
        t.activePlaylist = e.activePlaylist[i];
        if (e.automation.size() == tracks.size())
        {
            // `overriding` is not part of an edit: a lane an automation pass is writing keeps the flag it has now
            auto restored = e.automation[i];
            for (auto& lane : restored)
                for (const auto& now : t.automation)
                    if (now.overriding && now.targetId == lane.targetId)
                        lane.overriding = true;
            t.automation = std::move (restored);
        }
        t.name = e.mix[i].name;
        t.gainDb = e.mix[i].gainDb;
        t.pan = e.mix[i].pan;
        t.width = e.mix[i].width;
        t.mute = e.mix[i].mute;
        t.solo = e.mix[i].solo;
        t.soloIsolate = e.mix[i].soloIsolate;
        t.soloSafe = e.mix[i].soloSafe;
        t.mutePreSends = e.mix[i].mutePreSends;
        t.monitor = e.mix[i].monitor;
    }
    if (e.groupVcaDb.size() == groups.size())
        for (size_t g = 0; g < groups.size(); ++g)
            groups[g].vcaDb = e.groupVcaDb[g];
    masterDb = e.masterDb;
    scenes = e.scenes;
    refreshMonitoringLocked();
    const double rate = tempo.sampleRate;
    tempo = e.tempo;
    tempo.sampleRate = sampleRate > 0.0 ? sampleRate : rate;
    markers = e.markers;
    loopStart = e.loopStart;
    loopEnd = e.loopEnd;
    loopOn = e.loopOn;
    punchOn = e.punchOn;
    punchStart = e.punchStart;
    punchEnd = e.punchEnd;
    metronomeOn = e.metronomeOn;
    releaseStoppedLocked (sounding);
    publishPlaybackSnapshotLocked();
    dirty = true;
    bumpRevision();
}

void Session::writeSlotXml (juce::XmlElement& parent, const juce::String& tagName, const Slot& s) const
{
    auto* c = parent.createNewChildElement (tagName);
    c->setAttribute ("plugin", s.plugin);
    c->setAttribute ("bypass", s.bypass);
    if (s.postFader)
        c->setAttribute ("postFader", true);
    if (s.wet < 0.9999f)
        c->setAttribute ("wet", (double) s.wet);
    if (s.sidechainTrack >= 0)
        c->setAttribute ("sidechainTrack", s.sidechainTrack);
    c->setAttribute ("state", stateOf (s).toBase64Encoding());
}

void Session::writeScenesXml (juce::XmlElement& project) const
{
    if (scenes.empty())
        return;
    auto* list = project.createNewChildElement ("Scenes");
    const auto insertXml = [] (juce::XmlElement& parent, const char* tag, const SceneInsert& insert)
    {
        auto* e = parent.createNewChildElement (tag);
        e->setAttribute ("plugin", insert.plugin);
        e->setAttribute ("bypass", insert.bypass);
    };
    for (const auto& scene : scenes)
    {
        auto* se = list->createNewChildElement ("Scene");
        se->setAttribute ("name", scene->name);
        se->setAttribute ("masterDb", (double) scene->masterDb);
        for (const auto& insert : scene->masterInserts)
            insertXml (*se, "MasterInsert", insert);
        for (const auto& strip : scene->strips)
        {
            auto* te = se->createNewChildElement ("Strip");
            if (! strip.recorded)
            {
                te->setAttribute ("absent", true);
                continue;
            }
            te->setAttribute ("gainDb", (double) strip.gainDb);
            te->setAttribute ("pan", (double) strip.pan);
            if (strip.width != 1.0f)
                te->setAttribute ("width", (double) strip.width);
            te->setAttribute ("mute", strip.mute);
            te->setAttribute ("solo", strip.solo);
            for (const auto& snd : strip.sends)
            {
                auto* e = te->createNewChildElement ("Send");
                e->setAttribute ("targetTrack", snd.targetTrack);
                e->setAttribute ("levelDb", (double) snd.levelDb);
                e->setAttribute ("preFader", snd.preFader);
                e->setAttribute ("mute", snd.mute);
            }
            for (const auto& insert : strip.inserts)
                insertXml (*te, "Insert", insert);
            if (strip.instrument)
                insertXml (*te, "Instrument", *strip.instrument);
        }
        for (const auto& vca : scene->vcas)
        {
            auto* e = se->createNewChildElement ("Vca");
            e->setAttribute ("group", vca.group);
            e->setAttribute ("vcaDb", (double) vca.vcaDb);
        }
    }
}
} // namespace olympus
