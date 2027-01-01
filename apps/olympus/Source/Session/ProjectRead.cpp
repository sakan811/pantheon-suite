// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: reading a project, and finding audio that is missing.

#include "../Session.h"

namespace olympus
{
bool Session::load (const juce::File& file, juce::String& error)
{
    const auto xml = juce::parseXML (file);
    if (xml == nullptr || ! xml->hasTagName ("OlympusProject")) { error = file.getFileName() + " is not an Olympus project."; return false; }
    if (xml->getIntAttribute ("version", 1) > kProjectVersion) { error = "This project is from a newer Olympus."; return false; }

    pool.clear(); // the rate of the project may differ from the one the pool was read at
    const auto savedRateText = xml->getStringAttribute ("sampleRate");
    const double savedRate = xml->getDoubleAttribute ("sampleRate", 0.0);
    // a saved 0 is the rate the app itself does not know yet and stays unknown in silence, and so does no attribute at all; anything
    // else that is not a rate in the band (a NaN, a negative, one no device runs at, or text that is not a number and reads as 0.0)
    // becomes unknown too, and is said with the text as it was saved. An unknown rate is set by the device or by a file.
    const bool rateIsUsable = std::isfinite (savedRate) && savedRate >= kMinValidRate && savedRate <= kMaxValidRate;
    const double initialRate = rateIsUsable ? savedRate : 0.0;
    juce::String initialProblem;
    if (! (initialRate > 0.0) && ! savedRateText.containsOnly ("0."))   // "0.0" is how a save writes it
        initialProblem = "The saved sample rate '" + savedRateText + "' is not a rate Olympus can use, so it is unknown until the device sets one.";

    loadSlotsDone = 0;
    loadSlotsTotal = countSavedPlugins (*xml);
    auto parsed = parseXml (*xml, file.getParentDirectory(), initialRate, initialProblem);

    const juce::ScopedLock sl (lock);
    clearProjectPlayheadsLocked();
    tracks.swap (parsed.tracks);   // the old ones go with `parsed`, after the lock
    refreshMonitoringLocked();
    groups = std::move (parsed.groups);
    masterChain.swap (parsed.masterChain);
    setSampleRateLocked (parsed.rate);
    attachProjectPlayheadsLocked();
    tempo = parsed.tempo;
    if (sampleRate > 0.0) tempo.sampleRate = sampleRate;
    markers = std::move (parsed.markers);
    masterDb = parsed.masterDb;
    scenes = std::move (parsed.scenes);
    loopStart = parsed.loopStart;
    loopEnd = parsed.loopEnd;
    loopOn = parsed.loopOn;
    punchOn = parsed.punchOn;
    punchStart = parsed.punchStart;
    punchEnd = parsed.punchEnd;
    metronomeOn = parsed.metronomeOn;
    snapOn = parsed.snapOn;
    grid = parsed.grid;
    layered = parsed.layered;
    crossfadeMs = parsed.crossfadeMs;
    updateCrossfadeLocked();
    projectFile = file;
    name = xml->getStringAttribute ("name", file.getFileNameWithoutExtension());
    warnings = parsed.problems;
    const double finalRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    const bool needsPrepare = std::any_of (parsed.slotPreparedRates.begin(), parsed.slotPreparedRates.end(),
                                           [finalRate] (double r) { return std::abs (r - finalRate) > 0.5; });
    if (needsPrepare)
        prepareLocked (false);
    else
    {
        for (auto& t : tracks)
            makeTrackLocked (*t);
        monitorScratch.setSize (kMaxMonitorChannels, kBlockSize, false, true, false);
        updateLatenciesLocked();
        clearDelayRingsLocked();
    }
    publishPlaybackSnapshotLocked();
    dirty = false;
    resetEngineStats();   // the counts describe the project just opened (an undo restores structure, not the counts)
    missedBlocks.store (0);
    bumpRevision();
    return true;
}

void Session::newProject (const juce::String& projectName)
{
    std::vector<std::unique_ptr<Track>> goneTracks;   // before the lock, so they are destroyed after it
    std::vector<std::unique_ptr<Slot>> goneMaster;
    const juce::ScopedLock sl (lock);
    resetEngineStats();   // the engine's counts describe this project, not the one before
    missedBlocks.store (0);
    for (auto& t : tracks)
    {
        if (t->instrument != nullptr && t->instrument->instance != nullptr)
            t->instrument->instance->setPlayHead (nullptr);
        for (auto& s : t->chain)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
    }
    tracks.swap (goneTracks);
    refreshMonitoringLocked();
    groups.clear();
    for (auto& s : masterChain)
        if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
    masterChain.swap (goneMaster);
    pool.clear();
    setSampleRateLocked (0.0);
    tempo = TempoMap();
    masterDb = 0.0f;
    scenes.clear();
    markers.clear();
    loopStart = loopEnd = 0;
    loopOn = false;
    punchOn = false;
    punchStart = punchEnd = 0;
    metronomeOn = false;
    snapOn = true;
    grid = Grid::Quarter;
    layered = true;
    crossfadeMs = 10;
    updateCrossfadeLocked();
    projectFile = juce::File();
    name = projectName.isNotEmpty() ? projectName : "Untitled";
    publishPlaybackSnapshotLocked();
    dirty = false;
    warnings.clear();
    bumpRevision();
}

int Session::retryMissing()
{
    const juce::ScopedLock sl (lock);
    int back = 0;
    const auto retry = [this] (Slot& slot, bool allowSidechain, int& count)
    {
        if (slot.instance != nullptr)
            return;
        juce::String error;
        auto fresh = makeSlot (slot.plugin, &slot.savedState, error, 0.0, allowSidechain);
        if (fresh == nullptr)
            return;
        fresh->stopListeningToParameters();            // the listener is the slot's: it is re-attached to the instance it now holds
        slot.instance = std::move (fresh->instance);   // fresh keeps no instance, so its destructor removes nothing
        slot.watch = fresh->watch;
        slot.paramNames = std::move (fresh->paramNames);
        slot.listenToParameters();
        ++count;
    };
    for (auto& t : tracks)
    {
        if (t->instrument != nullptr)
            retry (*t->instrument, true, back);
        for (auto& s : t->chain)
            retry (*s, true, back);
    }
    for (auto& s : masterChain)
        retry (*s, false, back);
    for (auto& s : monitor)
        retry (*s, false, back);
    if (back > 0)
    {
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
    }
    return back;
}

bool Session::hasMissingAudio() const
{
    const juce::ScopedLock sl (lock);
    for (const auto& t : tracks)
        for (const auto* clipList : t->clipLists())
            for (const auto& c : *clipList)
                if (c.audio == nullptr)
                    return true;
    return false;
}

juce::File Session::findAudioFileByName (const juce::String& fileName, const juce::File& searchRoot, int maxDepth)
{
    if (fileName.isEmpty() || ! searchRoot.isDirectory() || maxDepth < 0)
        return {};
    for (const auto& f : searchRoot.findChildFiles (juce::File::findFiles, false))
    {
        if (f.existsAsFile() && f.getFileName() == fileName)
            return f;
    }
    if (maxDepth > 0)
    {
        for (const auto& d : searchRoot.findChildFiles (juce::File::findDirectories, false))
        {
            if (d.getFileName().startsWithChar ('.'))
                continue;
            auto found = findAudioFileByName (fileName, d, maxDepth - 1);
            if (found != juce::File())
                return found;
        }
    }
    return {};
}

std::shared_ptr<const juce::AudioBuffer<float>> Session::loadPooledLocked (const juce::File& file, juce::String& error)
{
    double targetRate = sampleRate > 0.0 ? sampleRate : 0.0;
    auto buf = pooledAudio (file, targetRate, error);
    if (buf != nullptr && sampleRate <= 0.0 && targetRate > 0.0)
    {
        setSampleRateLocked (targetRate);
        prepareLocked (false);
    }
    return buf;
}

void Session::relinkClipLocked (Clip& clip, const juce::File& newFile, std::shared_ptr<const juce::AudioBuffer<float>> buf)
{
    // a chain belongs to its render: the same file found elsewhere keeps it, any other file is played as it is, with no effects claimed
    if (! clip.fx.empty() && newFile.getFileName() != clip.file.getFileName())
    {
        clip.fx.clear();
        clip.fxOriginal = juce::File();
    }
    if (buf == nullptr)
        return;
    clip.file = newFile;
    clip.source = nullptr;
    if (clip.isStretched())
    {
        const auto why = stretchProblem (buf->getNumSamples(), sampleRate, clip.stretch, clip.pitch, clip.warp);
        if (why.isEmpty())
        {
            clip.source = buf;
            buf = stretchedAudioLocked (clip, sampleRate);
        }
        else
        {
            warnings.addIfNotAlreadyThere (clip.name + ": the stretch is not used (" + why + ")");
            clip.stretch = 1.0;
            clip.pitch = 0.0;
            clip.stretchFast = false;
            clip.warp.clear();
        }
    }
    const juce::int64 source = (juce::int64) buf->getNumSamples();
    clip.audio = std::move (buf);
    clip.offset = juce::jlimit ((juce::int64) 0, source, clip.offset);
    clip.length = juce::jlimit ((juce::int64) 0, source - clip.offset, clip.length);
    clip.fadeIn = juce::jlimit ((juce::int64) 0, clip.length, clip.fadeIn);
    clip.fadeOut = juce::jmin (juce::jlimit ((juce::int64) 0, clip.length, clip.fadeOut), clip.length - clip.fadeIn);
}

int Session::rescanMissingAudioLocked (const juce::File& searchRoot, juce::String& error)
{
    if (! searchRoot.isDirectory())
    {
        error = "Folder does not exist.";
        return 0;
    }
    int relinked = 0;
    std::map<juce::String, juce::File> foundByName;
    for (auto& t : tracks)
    {
        for (auto* clipList : t->clipLists())
        for (auto& c : *clipList)
        {
            if (c.audio != nullptr)
                continue;
            const auto fileName = c.file.getFileName();
            if (fileName.isEmpty())
                continue;
            auto it = foundByName.find (fileName);
            if (it == foundByName.end())
                it = foundByName.emplace (fileName, findAudioFileByName (fileName, searchRoot)).first;
            if (it->second == juce::File())
                continue;
            juce::String loadErr;
            auto buf = loadPooledLocked (it->second, loadErr);
            if (buf == nullptr)
            {
                if (error.isEmpty())
                    error = loadErr;
                continue;
            }
            relinkClipLocked (c, it->second, std::move (buf));
            ++relinked;
        }
    }
    if (relinked > 0)
    {
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        bumpRevision();
    }
    return relinked;
}

int Session::rescanMissingAudio (const juce::File& searchRoot, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    const int relinked = rescanMissingAudioLocked (searchRoot, error);
    if (relinked > 0)
        pruneResolvedAudioWarningsLocked();
    return relinked;
}

void Session::pruneResolvedAudioWarningsLocked()
{
    juce::StringArray stillMissingNames;
    for (const auto& t : tracks)
        for (const auto* clipList : t->clipLists())
            for (const auto& c : *clipList)
                if (c.audio == nullptr && c.file.getFileName().isNotEmpty())
                    stillMissingNames.addIfNotAlreadyThere (c.file.getFileName());

    static const char* const kAudioErrorSuffixes[] = {
        " contains no audio.",
        " has an invalid sample rate.",
        " is too long to load.",
        " is longer than two hours.",
        " is truncated or corrupt.",
        " is too long to resample."
    };
    static const juce::String kCannotReadPrefix ("Cannot read the audio file ");

    for (int i = warnings.size() - 1; i >= 0; --i)
    {
        const auto& w = warnings[i];
        if (! w.startsWith ("Track '"))
            continue;
        const int sep = w.indexOf (7, "': ");
        if (sep < 0)
            continue;
        const auto problem = w.substring (sep + 3);
        juce::String warningFileName;
        if (problem.startsWith (kCannotReadPrefix))
        {
            const auto path = problem.substring (kCannotReadPrefix.length());
            warningFileName = path.fromLastOccurrenceOf ("/", false, false).fromLastOccurrenceOf ("\\", false, false);
        }
        else
        {
            for (const char* suffix : kAudioErrorSuffixes)
            {
                if (problem.endsWith (suffix))
                {
                    warningFileName = problem.dropLastCharacters ((int) std::strlen (suffix));
                    break;
                }
            }
        }
        if (warningFileName.isEmpty())
            continue;
        if (! stillMissingNames.contains (warningFileName))
            warnings.remove (i);
    }
}

juce::File Session::resolveSavedFile (const juce::String& relAttr, const juce::String& pathAttr, const juce::File& base)
{
    const juce::File relFile = relAttr.isEmpty() ? juce::File()
                                                 : (juce::File::isAbsolutePath (relAttr)
                                                    ? juce::File (relAttr)
                                                    : (base != juce::File() ? base.getChildFile (relAttr) : juce::File()));
    const juce::File absFile = pathAttr.isNotEmpty() && juce::File::isAbsolutePath (pathAttr) ? juce::File (pathAttr) : juce::File();
    if (relFile.existsAsFile())
        return relFile;
    if (absFile.existsAsFile())
        return absFile;
    return absFile != juce::File() ? absFile : relFile;
}

bool Session::readBeatTicks (const juce::XmlElement& e, juce::int64& ticks, juce::String& warning)
{
    if (! e.hasAttribute ("beatTicks"))
        return false;
    const auto text = e.getStringAttribute ("beatTicks").trim();
    const bool digits = text.isNotEmpty() && text.length() <= 18 && text.containsOnly ("0123456789");
    if (! digits || text.getLargeIntValue() > (juce::int64) (TempoMap::kMaxBeat * (double) kTicksPerBeat))
    {
        warning = "A beat-locked item has a beatTicks that is not a beat in the tempo map; it is kept in samples.";
        return false;
    }
    ticks = text.getLargeIntValue();
    return true;
}

Clip Session::readClip (const juce::XmlElement& e, const juce::File& base, double& rate, bool legacy, const juce::String& trackName, juce::StringArray& problems,
               int index)
{
    Clip c;
    c.file = resolveSavedFile (e.getStringAttribute ("file").trim(), e.getStringAttribute ("path").trim(), base);

    c.name = legacy ? c.file.getFileNameWithoutExtension() : e.getStringAttribute ("name", c.file.getFileNameWithoutExtension());
    c.start = juce::jlimit ((juce::int64) 0, kMaxSafeSample, e.getStringAttribute ("start", "0").getLargeIntValue());
    c.offset = juce::jlimit ((juce::int64) 0, kMaxSafeSample, e.getStringAttribute ("offset", "0").getLargeIntValue());
    const juce::int64 savedLength = e.getStringAttribute ("length", "-1").getLargeIntValue();
    const double rawGainDb = e.getDoubleAttribute ("gainDb", 0.0);
    c.gainDb = std::isfinite (rawGainDb) ? (float) juce::jlimit (-100.0, 24.0, rawGainDb) : 0.0f;
    c.fadeIn = juce::jmax ((juce::int64) 0, e.getStringAttribute ("fadeIn", "0").getLargeIntValue());
    c.fadeOut = juce::jmax ((juce::int64) 0, e.getStringAttribute ("fadeOut", "0").getLargeIntValue());
    c.mute = e.getBoolAttribute ("mute");
    if (juce::String why; readBeatTicks (e, c.beatTicks, why)) c.beatLocked = true;
    else if (why.isNotEmpty()) problems.add (c.name + ": " + why);
    c.layer = e.getIntAttribute ("layer", index);
    c.takeGroup = juce::jmax (-1, e.getIntAttribute ("takeGroup", -1));
    c.takeIndex = juce::jmax (0, e.getIntAttribute ("takeIndex", 0));
    c.comp = e.getBoolAttribute ("comp", false);
    if (c.takeGroup < 0) { c.takeIndex = 0; c.comp = false; }
    for (auto* pe : e.getChildWithTagNameIterator ("GainPoint"))
    {
        const double db = pe->getDoubleAttribute ("db", 0.0);
        ClipGainPoint p;
        p.at = juce::jlimit ((juce::int64) 0, kMaxSafeSample, pe->getStringAttribute ("at", "0").getLargeIntValue());
        p.db = std::isfinite (db) ? (float) juce::jlimit (-60.0, 12.0, db) : 0.0f;
        c.gainEnv.push_back (p);
    }
    std::stable_sort (c.gainEnv.begin(), c.gainEnv.end(), [] (const ClipGainPoint& a, const ClipGainPoint& b) { return a.at < b.at; });
    // a stretch is read as saved (a missing file keeps it for the next save); it is checked and rendered once the file is read
    c.stretch = e.getDoubleAttribute ("stretch", 1.0);
    c.pitch = e.getDoubleAttribute ("pitch", 0.0);
    c.stretchFast = e.getBoolAttribute ("stretchFast", false);
    for (auto* we : e.getChildWithTagNameIterator ("Warp"))
        c.warp.push_back (StretchWarp { we->getStringAttribute ("source", "0").getLargeIntValue(), we->getStringAttribute ("out", "0").getLargeIntValue() });
    // region effects: the file is the rendered WAV and the chain is kept as saved (nothing is instantiated here, the WAV just plays);
    // a chain with no original, a nameless plugin or more than a chain takes is cut down with a warning, and nothing else is lost
    c.fxOriginal = resolveSavedFile (e.getStringAttribute ("originalFile").trim(), e.getStringAttribute ("originalPath").trim(), base);
    for (auto* fe : e.getChildWithTagNameIterator ("Effect"))
    {
        ClipEffect fx;
        fx.plugin = fe->getStringAttribute ("plugin").trim();
        if (fx.plugin.isEmpty()) { problems.add (c.name + ": an effect with no plugin name is dropped"); continue; }
        if ((int) c.fx.size() >= kMaxEffectsPerClip) { problems.add (c.name + ": more than " + juce::String (kMaxEffectsPerClip) + " effects; the rest are dropped"); break; }
        const auto stateText = fe->getStringAttribute ("state");
        if (stateText.isNotEmpty() && ! fx.state.fromBase64Encoding (stateText))
        {
            fx.state.reset();
            problems.add (c.name + ": the saved settings of " + fx.plugin + " cannot be read; applying the effects again uses its defaults");
        }
        c.fx.push_back (std::move (fx));
    }
    if (c.fx.empty())
        c.fxOriginal = juce::File();
    else if (c.fxOriginal == juce::File())
    {
        problems.add (c.name + ": its effects have no original file, so they are not used; the clip plays its file as it is");
        c.fx.clear();
    }
    else if (! c.fxOriginal.existsAsFile())
        problems.add (c.name + ": its original file " + c.fxOriginal.getFileName() + " is missing; its effects cannot be changed or removed until it is back");

    juce::String problem;
    c.audio = pooledAudio (c.file, rate, problem);
    if (c.audio != nullptr && c.isStretched())
    {
        // a stretch that does not check is dropped with a warning: the clip plays its file as it is, at the saved positions clamped below
        const juce::String why = stretchProblem (c.audio->getNumSamples(), rate, c.stretch, c.pitch, c.warp);
        if (why.isNotEmpty())
        {
            problems.add (c.name + ": the stretch is not used (" + why + ")");
            c.stretch = 1.0;
            c.pitch = 0.0;
            c.stretchFast = false;
            c.warp.clear();
        }
        else
        {
            c.source = c.audio;
            c.audio = stretchedAudioLocked (c, rate);
        }
    }
    if (c.audio != nullptr)
    {
        const juce::int64 source = c.audio->getNumSamples();
        c.offset = juce::jmin (c.offset, source);
        c.length = savedLength < 0 || legacy ? source - c.offset : juce::jlimit ((juce::int64) 0, source - c.offset, savedLength);
    }
    else
    {
        // no audio to take the length from: keep the saved one, capped once the session rate is known
        if (std::isfinite (rate) && rate > 0.0)
        {
            const double maxSamplesD = std::min (rate * 3600.0 * 2.0, (double) std::numeric_limits<juce::int64>::max() / 2.0);
            c.length = juce::jlimit ((juce::int64) 0, (juce::int64) maxSamplesD, savedLength);
        }
        else
        {
            c.length = juce::jmax ((juce::int64) 0, savedLength);
        }
        problems.add ("Track '" + trackName + "': " + problem);
    }
    c.fadeIn = juce::jlimit ((juce::int64) 0, c.length, c.fadeIn);
    c.fadeOut = juce::jmin (juce::jlimit ((juce::int64) 0, c.length, c.fadeOut), c.length - c.fadeIn);
    return c;
}

float Session::readSceneValue (const juce::XmlElement& e, const char* attribute, double low, double high, const juce::String& who,
                             juce::StringArray& problems)
{
    const double raw = e.getDoubleAttribute (attribute, 0.0);
    if (! std::isfinite (raw))
    {
        problems.add (who + ": " + attribute + " is not a number and is read as 0.");
        return 0.0f;
    }
    if (raw < low || raw > high)
        problems.add (who + ": " + attribute + " was outside " + juce::String (low) + " to " + juce::String (high) + " and is limited to it.");
    return (float) juce::jlimit (low, high, raw);
}

float Session::readWidth (const juce::XmlElement& e, const juce::String& who, juce::StringArray& problems)
{
    const double raw = e.getDoubleAttribute ("width", 1.0);
    if (! std::isfinite (raw))
    {
        problems.add (who + ": the width is not a number and is read as 1.");
        return 1.0f;
    }
    if (raw < -1.0 || raw > 1.0)
        problems.add (who + ": the width was outside -1 to 1 and is limited to it.");
    return (float) juce::jlimit (-1.0, 1.0, raw);
}

int Session::countSavedPlugins (const juce::XmlElement& xml)
{
    int n = 0;
    for (auto* e : xml.getChildWithTagNameIterator ("Track"))
    {
        if (e->getChildByName ("Instrument") != nullptr) ++n;
        for (auto* c : e->getChildWithTagNameIterator ("Slot")) { juce::ignoreUnused (c); ++n; }
    }
    if (auto* mc = xml.getChildByName ("MasterChain"))
        for (auto* c : mc->getChildWithTagNameIterator ("Slot")) { juce::ignoreUnused (c); ++n; }
    return n;
}

std::unique_ptr<Slot> Session::readSlotXml (const juce::XmlElement& c, double rate, const juce::String& ownerLabel,
                                   juce::StringArray& problems, std::vector<double>& slotPreparedRates)
{
    juce::MemoryBlock state;
    state.fromBase64Encoding (c.getStringAttribute ("state"));
    juce::String problem;
    const double slotRate = rate > 0.0 ? rate : (sampleRate > 0.0 ? sampleRate : 48000.0);
    const auto pluginName = c.getStringAttribute ("plugin");
    if (onLoadProgress)
        onLoadProgress ({ loadSlotsDone, loadSlotsTotal, pluginName, -1.0 });
    const auto began = juce::Time::getMillisecondCounterHiRes();
    auto slot = makeSlot (pluginName, &state, problem, rate);
    ++loadSlotsDone;
    if (onLoadProgress)
        onLoadProgress ({ loadSlotsDone, loadSlotsTotal, pluginName, juce::Time::getMillisecondCounterHiRes() - began });
    if (slot == nullptr)
    {
        problems.add (ownerLabel + ": " + problem);
        slot = std::make_unique<Slot>();
        slot->plugin = c.getStringAttribute ("plugin");
        slot->savedState = state;
    }
    else
    {
        slotPreparedRates.push_back (slotRate);
    }
    slot->bypass = c.getBoolAttribute ("bypass");
    const double rawWet = c.getDoubleAttribute ("wet", 1.0);
    slot->wet = std::isfinite (rawWet) ? juce::jlimit (0.0f, 1.0f, (float) rawWet) : 1.0f;
    slot->sidechainTrack = juce::jmax (-1, c.getIntAttribute ("sidechainTrack", -1));
    return slot;
}

juce::uint32 Session::readColourAttribute (const juce::XmlElement& e, const char* attribute, const juce::String& who, juce::StringArray& problems)
{
    const auto text = e.getStringAttribute (attribute).trim();
    if (text.isEmpty())
        return 0;
    if (text.length() > 8 || ! text.containsOnly ("0123456789abcdefABCDEF"))
    {
        problems.add (who + ": the colour '" + text + "' is not hex and is ignored.");
        return 0;
    }
    return 0xFF000000u | ((juce::uint32) text.getHexValue64() & 0x00FFFFFFu);
}

void Session::readScenesXml (const juce::XmlElement& list, ParsedXml& out)
{
    const int numTracks = (int) out.tracks.size();
    const auto readInsert = [] (const juce::XmlElement& e) { return SceneInsert { e.getStringAttribute ("plugin"), e.getBoolAttribute ("bypass") }; };
    for (auto* se : list.getChildWithTagNameIterator ("Scene"))
    {
        auto scene = std::make_shared<Scene>();
        scene->name = se->getStringAttribute ("name").trim();
        const auto who = "Scene '" + scene->name + "'";
        if (scene->name.isEmpty()) { out.problems.add ("A scene has no name and is dropped."); continue; }
        if (std::any_of (out.scenes.begin(), out.scenes.end(), [&scene] (const auto& s) { return s->name.equalsIgnoreCase (scene->name); }))
        { out.problems.add (who + ": another scene has this name, so this one is dropped."); continue; }
        if ((int) out.scenes.size() >= kMaxScenes)
        { out.problems.add (who + ": a project holds " + juce::String (kMaxScenes) + " scenes at most, so this one is dropped."); continue; }
        scene->masterDb = readSceneValue (*se, "masterDb", -100.0, 12.0, who, out.problems);
        for (auto* e : se->getChildWithTagNameIterator ("MasterInsert"))
            scene->masterInserts.push_back (readInsert (*e));
        for (auto* te : se->getChildWithTagNameIterator ("Strip"))
        {
            const int index = (int) scene->strips.size();
            if (index >= numTracks) { out.problems.add (who + ": it has more tracks than the project, and the extra ones are dropped."); break; }
            SceneStrip strip;
            if (te->getBoolAttribute ("absent"))
            {
                strip.recorded = false;
                scene->strips.push_back (std::move (strip));
                continue;
            }
            strip.gainDb = readSceneValue (*te, "gainDb", -100.0, 12.0, who, out.problems);
            strip.pan = readSceneValue (*te, "pan", -1.0, 1.0, who, out.problems);
            strip.width = readWidth (*te, who, out.problems);
            strip.mute = te->getBoolAttribute ("mute");
            strip.solo = te->getBoolAttribute ("solo");
            for (auto* e : te->getChildWithTagNameIterator ("Send"))
            {
                AuxSend snd;
                snd.targetTrack = e->getIntAttribute ("targetTrack", -1);
                const bool repeated = std::any_of (strip.sends.begin(), strip.sends.end(),
                                                   [&snd] (const AuxSend& other) { return other.targetTrack == snd.targetTrack; });
                if (repeated || snd.targetTrack == index || ! juce::isPositiveAndBelow (snd.targetTrack, numTracks)
                    || ! out.tracks[(size_t) snd.targetTrack]->isBus())
                {
                    out.problems.add (who + ": a send to no usable bus is dropped.");
                    continue;
                }
                snd.levelDb = readSceneValue (*e, "levelDb", -100.0, 12.0, who, out.problems);
                snd.preFader = e->getBoolAttribute ("preFader");
                snd.mute = e->getBoolAttribute ("mute");
                strip.sends.push_back (snd);
            }
            for (auto* e : te->getChildWithTagNameIterator ("Insert"))
                strip.inserts.push_back (readInsert (*e));
            if (auto* ie = te->getChildByName ("Instrument"))
                strip.instrument = readInsert (*ie);
            scene->strips.push_back (std::move (strip));
        }
        for (auto* e : se->getChildWithTagNameIterator ("Vca"))
            scene->vcas.push_back ({ e->getStringAttribute ("group"), readSceneValue (*e, "vcaDb", -100.0, 12.0, who, out.problems) });
        out.scenes.push_back (std::move (scene));
    }
}

void Session::readClipsXml (const juce::XmlElement& e, const juce::File& baseDir, double& rate, const juce::String& trackName,
                   std::vector<Clip>& clips, std::vector<MidiClip>& midiClips, juce::StringArray& problems)
{
    const bool legacy = e.getChildByName ("Clip") == nullptr && (e.hasAttribute ("file") || e.hasAttribute ("path"));
    if (legacy)
        clips.push_back (readClip (e, baseDir, rate, true, trackName, problems, 0));
    else
        for (auto* c : e.getChildWithTagNameIterator ("Clip"))
            clips.push_back (readClip (*c, baseDir, rate, false, trackName, problems, (int) clips.size()));

    for (auto* mc : e.getChildWithTagNameIterator ("MidiClip"))
    {
        MidiClip m;
        m.name = mc->getStringAttribute ("name");
        if (const auto same = mc->getStringAttribute ("identity").getLargeIntValue(); same > 0) m.identity.value = (juce::uint64) same; // an undo step's
        m.start = juce::jlimit ((juce::int64) 0, kMaxSafeSample, mc->getStringAttribute ("start", "0").getLargeIntValue());
        m.length = juce::jlimit ((juce::int64) 0, kMaxSafeSample, mc->getStringAttribute ("length", "0").getLargeIntValue());
        m.mute = mc->getBoolAttribute ("mute");
        if (juce::String why; readBeatTicks (*mc, m.beatTicks, why)) m.beatLocked = true;
        else if (why.isNotEmpty()) problems.add (m.name + ": " + why);
        for (auto* ne : mc->getChildWithTagNameIterator ("Note"))
        {
            MidiNote note;
            const double sb = ne->getDoubleAttribute ("startBeat", 0.0);
            const double db = ne->getDoubleAttribute ("durationBeats", 1.0);
            note.startBeat = std::isfinite (sb) ? juce::jlimit (0.0, 1e7, sb) : 0.0;
            note.durationBeats = (std::isfinite (db) && db > 0.0) ? juce::jlimit (1.0 / 64.0, 1e6, db) : 1.0;
            note.pitch = juce::jlimit (0, 127, ne->getIntAttribute ("pitch", 60));
            note.velocity = juce::jlimit (1, 127, ne->getIntAttribute ("velocity", 100));
            note.channel = juce::jlimit (1, 16, ne->getIntAttribute ("channel", 1));
            m.notes.push_back (note);
        }
        for (auto* ce : mc->getChildWithTagNameIterator ("Controller"))
        {
            MidiController c;
            const double b = ce->getDoubleAttribute ("beat", 0.0);
            c.beat = std::isfinite (b) ? juce::jlimit (0.0, 1e7, b) : 0.0;
            for (int k = 0; k < MidiController::kKinds; ++k)
                if (ce->getStringAttribute ("kind") == MidiController::kindName ((MidiController::Kind) k)) c.kind = (MidiController::Kind) k;
            c.number = juce::jlimit (0, 127, ce->getIntAttribute ("number", 0));
            c.value = c.kind == MidiController::Kind::Bend ? juce::jlimit (-8192, 8191, ce->getIntAttribute ("value", 0))
                                                            : juce::jlimit (0, 127, ce->getIntAttribute ("value", 0));
            c.channel = juce::jlimit (1, 16, ce->getIntAttribute ("channel", 1));
            m.controllers.push_back (c);
        }
        sortControllers (m.controllers);   // a file may hold them in any order; playback needs them in time
        midiClips.push_back (std::move (m));
    }
}

void Session::readPlaylistsXml (const juce::XmlElement& e, Track& t, const juce::File& baseDir, double& rate, juce::StringArray& problems)
{
    std::vector<Playlist> list;
    std::vector<bool> wantsActive;
    for (auto* pe : e.getChildWithTagNameIterator ("Playlist"))
    {
        Playlist p;
        p.name = pe->getStringAttribute ("name").trim();
        readClipsXml (*pe, baseDir, rate, t.name, p.clips, p.midiClips, problems);
        list.push_back (std::move (p));
        wantsActive.push_back (pe->getBoolAttribute ("active", false));
    }
    if (list.empty())
        return;

    const auto namesOf = [&list] (size_t skip)
    {
        juce::StringArray names;
        for (size_t j = 0; j < list.size(); ++j)
            if (j != skip) names.add (list[j].name);
        return names;
    };
    for (size_t i = 0; i < list.size(); ++i)
    {
        auto names = namesOf (i);
        // only the entries before this one can make it a repeat: the first of two equal names keeps its name
        juce::StringArray earlier;
        for (size_t j = 0; j < i; ++j) earlier.add (list[j].name);
        if (list[i].name.isEmpty())
        {
            const auto named = [&names] { for (int n = 1; ; ++n) if (! names.contains ("Playlist " + juce::String (n), true)) return "Playlist " + juce::String (n); }();
            problems.add ("Track '" + t.name + "': a playlist has no name and is called '" + named + "'.");
            list[i].name = named;
        }
        else if (earlier.contains (list[i].name, true))
        {
            juce::String unique;
            for (int k = 2; unique.isEmpty(); ++k)
                if (! names.contains (list[i].name + " " + juce::String (k), true)) unique = list[i].name + " " + juce::String (k);
            problems.add ("Track '" + t.name + "': two playlists are called '" + list[i].name + "'; the second is called '" + unique + "'.");
            list[i].name = unique;
        }
    }

    int active = -1, actives = 0;
    for (size_t i = 0; i < list.size(); ++i)
        if (wantsActive[i] && actives++ == 0) active = (int) i;
    if (actives > 1)
        problems.add ("Track '" + t.name + "': more than one playlist is marked active; the first one plays.");
    if (active < 0)
    {
        const auto names = namesOf (list.size());
        const auto named = [&names] { for (int n = 1; ; ++n) if (! names.contains ("Playlist " + juce::String (n), true)) return "Playlist " + juce::String (n); }();
        Playlist playing;
        playing.name = named;
        list.insert (list.begin(), std::move (playing));
        active = 0;
        problems.add ("Track '" + t.name + "': no playlist is marked active; the track's clips play as '" + named + "'.");
    }

    // the playing playlist's own clips (a file that wrote them there) join the track's clips; its entry keeps only the name
    auto& playing = list[(size_t) active];
    if (! playing.clips.empty() || ! playing.midiClips.empty())
        problems.add ("Track '" + t.name + "': the clips of its active playlist '" + playing.name + "' are kept on the track.");
    for (auto& c : playing.clips) t.clips.push_back (std::move (c));
    for (auto& m : playing.midiClips) t.midiClips.push_back (std::move (m));
    playing.clips.clear();
    playing.midiClips.clear();

    t.playlists = std::move (list);
    t.activePlaylist = active;
}

Session::ParsedXml Session::parseXml (const juce::XmlElement& xml, const juce::File& baseDir,
                    double initialRate, const juce::String& initialProblem)
{
    ParsedXml out;
    out.rate = initialRate;
    if (initialProblem.isNotEmpty())
        out.problems.add (initialProblem);

    for (auto* e : xml.getChildWithTagNameIterator ("Track"))
    {
        auto t = std::make_unique<Track>();
        t->name = e->getStringAttribute ("name");
        t->colour = readColourAttribute (*e, "colour", "Track '" + t->name + "'", out.problems);
        t->polarity = e->getBoolAttribute ("polarity");
        // an absent or unknown mode is off (a project from before input monitoring has none)
        if (! parseMonitorMode (e->getStringAttribute ("monitor"), t->monitor))
            t->monitor = MonitorMode::Off;
        t->group = juce::jmax (-1, e->getIntAttribute ("group", -1));
        const double trackGain = e->getDoubleAttribute ("gainDb", 0.0);
        const double trackPan = e->getDoubleAttribute ("pan", 0.0);
        // the same range as the fader and Editor::setTrackGain (-100 is silence, +12 the top)
        if (std::isfinite (trackGain) && trackGain > 12.0)
            out.problems.add ("Track '" + t->name + "': the gain was above +12 dB and is set to +12 dB.");
        t->gainDb = std::isfinite (trackGain) ? (float) juce::jlimit (-100.0, 12.0, trackGain) : 0.0f;
        t->pan = std::isfinite (trackPan) ? (float) juce::jlimit (-1.0, 1.0, trackPan) : 0.0f;
        t->width = readWidth (*e, "Track '" + t->name + "'", out.problems);
        t->mute = e->getBoolAttribute ("mute");
        t->solo = e->getBoolAttribute ("solo");
        t->soloIsolate = e->getBoolAttribute ("soloIsolate");
        t->soloSafe = e->getBoolAttribute ("soloSafe");
        t->mutePreSends = e->getBoolAttribute ("mutePreSends", true);
        t->armed = e->getBoolAttribute ("armed");
        t->inputLeft = juce::jmax (0, e->getIntAttribute ("inputLeft", 0));
        t->inputRight = juce::jmax (-1, e->getIntAttribute ("inputRight", 1));
        const auto kindStr = e->getStringAttribute ("kind").trim().toLowerCase();
        if (kindStr == "bus")
        {
            t->kind = TrackKind::Bus;
            t->isMidi = false;
        }
        else if (kindStr == "midi")
        {
            t->kind = TrackKind::Midi;
            t->isMidi = true;
        }
        else if (kindStr == "audio")
        {
            t->kind = TrackKind::Audio;
            t->isMidi = false;
        }
        else
        {
            t->isMidi = e->getBoolAttribute ("isMidi", false);
            t->kind = t->isMidi ? TrackKind::Midi : TrackKind::Audio;
        }
        t->outputTrack = juce::jmax (-1, e->getIntAttribute ("outputTrack", -1));
        t->mixOrder = e->getIntAttribute ("mixOrder", Track::kNoMixOrder);
        for (auto* se : e->getChildWithTagNameIterator ("Send"))
        {
            AuxSend snd;
            snd.targetTrack = se->getIntAttribute ("targetTrack", -1);
            const double rawLvl = se->getDoubleAttribute ("levelDb", 0.0);
            snd.levelDb = std::isfinite (rawLvl) ? (float) juce::jlimit (-100.0, 12.0, rawLvl) : 0.0f;
            snd.preFader = se->getBoolAttribute ("preFader", false);
            snd.mute = se->getBoolAttribute ("mute", false);
            t->sends.push_back (snd);
        }
        t->showAutomation = e->getBoolAttribute ("showAutomation", false);
        t->showTakes = e->getBoolAttribute ("showTakes", false);
        t->activeAutoTarget = e->getStringAttribute ("activeAutoTarget", "volume");
        if (t->activeAutoTarget.isEmpty()) t->activeAutoTarget = "volume";
        if (e->getBoolAttribute ("frozen", false))
        {
            const auto resolved = resolveSavedFile (e->getStringAttribute ("frozenFile").trim(),
                                                    e->getStringAttribute ("frozenPath").trim(), baseDir);
            juce::String problem;
            auto audio = resolved != juce::File() ? pooledAudio (resolved, out.rate, problem) : nullptr;
            if (audio != nullptr)
            {
                t->frozen = true;
                t->frozenFile = resolved;
                t->frozenAudio = std::move (audio);
            }
            else
            {
                out.problems.add ("Track '" + t->name + "': frozen audio missing"
                                  + (problem.isNotEmpty() ? " (" + problem + ")" : juce::String()) + "; unfrozen.");
            }
        }
        if (t->isMidi)
            t->synth = std::make_unique<BasicSynth>();
        readClipsXml (*e, baseDir, out.rate, t->name, t->clips, t->midiClips, out.problems);
        readPlaylistsXml (*e, *t, baseDir, out.rate, out.problems);

        if (auto* instEl = e->getChildByName ("Instrument"))
            if (! t->isBus())
                t->instrument = readSlotXml (*instEl, out.rate, "Track '" + t->name + "'", out.problems, out.slotPreparedRates);
        for (auto* c : e->getChildWithTagNameIterator ("Slot"))
        {
            t->chain.push_back (readSlotXml (*c, out.rate, "Track '" + t->name + "'", out.problems, out.slotPreparedRates));
            t->chain.back()->postFader = c->getBoolAttribute ("postFader");   // only a track's chain has an insert point
        }
        for (auto* ae : e->getChildWithTagNameIterator ("AutomationLane"))
        {
            AutomationLane lane;
            lane.targetId = ae->getStringAttribute ("targetId");
            if (lane.targetId.isEmpty()) continue;
            lane.slotIndex = ae->getIntAttribute ("slotIndex", -1);
            lane.paramIndex = ae->getIntAttribute ("paramIndex", -1);
            lane.enabled = ae->getBoolAttribute ("enabled", true);
            // an absent or unknown mode is Read: a file from before F4 plays its lanes as it always did
            if (! parseAutoMode (ae->getStringAttribute ("mode", "read"), lane.mode))
                lane.mode = AutoMode::Read;
            for (auto* pe : ae->getChildWithTagNameIterator ("Point"))
            {
                AutoPoint pt;
                pt.sample = juce::jlimit ((juce::int64) 0, kMaxSafeSample, pe->getStringAttribute ("sample", "0").getLargeIntValue());
                const double rawVal = pe->getDoubleAttribute ("value", 0.0);
                pt.value = std::isfinite (rawVal) ? (float) juce::jlimit (0.0, 1.0, rawVal) : 0.0f;
                pt.curve = (AutoCurveType) juce::jlimit (0, 2, pe->getIntAttribute ("curve", 0));
                lane.points.push_back (pt);
            }
            std::stable_sort (lane.points.begin(), lane.points.end(),
                              [] (const AutoPoint& a, const AutoPoint& b) { return a.sample < b.sample; });
            t->automation.push_back (std::move (lane));
        }
        out.tracks.push_back (std::move (t));
    }

    if (auto* mc = xml.getChildByName ("MasterChain"))
        for (auto* c : mc->getChildWithTagNameIterator ("Plugin"))
            out.masterChain.push_back (readSlotXml (*c, out.rate, "Master", out.problems, out.slotPreparedRates));

    if (auto* gs = xml.getChildByName ("Groups"))
        for (auto* ge : gs->getChildWithTagNameIterator ("Group"))
        {
            TrackGroup g;
            g.name = ge->getStringAttribute ("name");
            g.colour = readColourAttribute (*ge, "colour", "Group '" + g.name + "'", out.problems);
            g.active = ge->getBoolAttribute ("active", true);
            g.gain = ge->getBoolAttribute ("gain", true);
            g.mute = ge->getBoolAttribute ("mute", true);
            g.solo = ge->getBoolAttribute ("solo", true);
            g.arm = ge->getBoolAttribute ("arm", true);
            const double vca = ge->getDoubleAttribute ("vcaDb", 0.0);
            if (std::isfinite (vca) && vca > 12.0)
                out.problems.add ("Group '" + g.name + "': the VCA offset was above +12 dB and is set to +12 dB.");
            g.vcaDb = std::isfinite (vca) ? (float) juce::jlimit (-100.0, 12.0, vca) : 0.0f;
            out.groups.push_back (g);
        }

    const int numTracks = (int) out.tracks.size();
    for (int ti = 0; ti < numTracks; ++ti)
    {
        auto& t = *out.tracks[(size_t) ti];
        if (t.group != -1 && ! juce::isPositiveAndBelow (t.group, (int) out.groups.size()))
        {
            out.problems.add ("Track '" + t.name + "': group " + juce::String (t.group) + " does not exist; the track is in no group.");
            t.group = -1;
        }
        if (t.outputTrack >= 0)
        {
            if (t.outputTrack == ti || ! juce::isPositiveAndBelow (t.outputTrack, numTracks) || ! out.tracks[(size_t) t.outputTrack]->isBus())
            {
                out.problems.add ("Track '" + t.name + "': invalid outputTrack reset to Master.");
                t.outputTrack = -1;
            }
        }
        std::vector<AuxSend> validSends;
        for (const auto& snd : t.sends)
        {
            if (snd.targetTrack == ti || ! juce::isPositiveAndBelow (snd.targetTrack, numTracks) || ! out.tracks[(size_t) snd.targetTrack]->isBus())
            {
                out.problems.add ("Track '" + t.name + "': invalid aux send ignored.");
                continue;
            }
            validSends.push_back (snd);
        }
        t.sends = std::move (validSends);
        for (auto& slot : t.chain)
        {
            if (slot->sidechainTrack >= 0)
            {
                if (slot->sidechainTrack == ti || ! juce::isPositiveAndBelow (slot->sidechainTrack, numTracks))
                {
                    out.problems.add ("Track '" + t.name + "': invalid sidechainTrack cleared.");
                    slot->sidechainTrack = -1;
                }
            }
        }
    }
    // Break any cycles in malformed XML
    for (int ti = 0; ti < numTracks; ++ti)
    {
        auto& t = *out.tracks[(size_t) ti];
        if (t.outputTrack >= 0 && wouldCreateCycleIn (out.tracks, ti, t.outputTrack))
        {
            out.problems.add ("Track '" + t.name + "': routing cycle broken.");
            t.outputTrack = -1;
        }
        for (auto it = t.sends.begin(); it != t.sends.end();)
        {
            const int target = it->targetTrack;
            it->targetTrack = -1; // temporarily unlink to test if adding it creates a cycle
            if (wouldCreateCycleIn (out.tracks, ti, target))
            {
                out.problems.add ("Track '" + t.name + "': aux send cycle broken.");
                it = t.sends.erase (it);
            }
            else
            {
                it->targetTrack = target;
                ++it;
            }
        }
        for (auto& slot : t.chain)
        {
            if (slot->sidechainTrack >= 0)
            {
                const int sc = slot->sidechainTrack;
                slot->sidechainTrack = -1;
                if (wouldCreateCycleIn (out.tracks, sc, ti))
                    out.problems.add ("Track '" + t.name + "': sidechain cycle broken.");
                else
                    slot->sidechainTrack = sc;
            }
        }
    }

    if (const auto* list = xml.getChildByName ("Scenes"))
        readScenesXml (*list, out);

    const double capRate = (std::isfinite (out.rate) && out.rate > 0.0) ? out.rate : 48000.0;
    const juce::int64 maxMissingSamples = (juce::int64) std::min (capRate * 3600.0 * 2.0, (double) std::numeric_limits<juce::int64>::max() / 2.0);
    for (auto& t : out.tracks)
        for (auto* clipList : t->clipLists())
            for (auto& c : *clipList)
                if (c.audio == nullptr)
                {
                    c.length = juce::jlimit ((juce::int64) 0, maxMissingSamples, c.length);
                    c.fadeIn = juce::jlimit ((juce::int64) 0, c.length, c.fadeIn);
                    c.fadeOut = juce::jmin (juce::jlimit ((juce::int64) 0, c.length, c.fadeOut), c.length - c.fadeIn);
                }

    std::vector<TempoPoint> points;
    for (auto* p : xml.getChildWithTagNameIterator ("Tempo"))
    {
        const double rawBeat = p->getDoubleAttribute ("beat", 0.0);
        const double rawBpm = p->getDoubleAttribute ("bpm", 120.0);
        if (std::isfinite (rawBeat) && std::isfinite (rawBpm))
            points.push_back ({ juce::jmax (0.0, rawBeat), juce::jlimit (TempoMap::kMinBpm, TempoMap::kMaxBpm, rawBpm), p->getIntAttribute ("ramp", 0) == 1 });
    }
    std::stable_sort (points.begin(), points.end(), [] (const TempoPoint& a, const TempoPoint& b) { return a.beat < b.beat; });
    if (points.empty() || points.front().beat > TempoMap::kBeatEps)
        points.insert (points.begin(), { 0.0, points.empty() ? 120.0 : points.front().bpm });
    out.tempo.points.clear();
    for (const auto& p : points)
        if (out.tempo.points.empty() || p.beat > out.tempo.points.back().beat + TempoMap::kBeatEps)
            out.tempo.points.push_back (p);
    out.tempo.meters.assign (1, MeterPoint { 1, 4, 4 });
    out.tempo.setSignature (juce::jlimit (1, 32, xml.getIntAttribute ("tsNum", 4)), xml.getIntAttribute ("tsDen", 4));
    // a meter after the first is on a bar line from bar 2, valid, and after the one before it; anything else is dropped
    for (auto* m : xml.getChildWithTagNameIterator ("Meter"))
    {
        const int bar = m->getIntAttribute ("bar", 0), num = m->getIntAttribute ("num", 0), den = m->getIntAttribute ("den", 0);
        if (bar < 2 || bar <= out.tempo.meters.back().bar)
            out.problems.add (juce::String ("A time signature at bar ") + juce::String (bar) + " is out of order and is dropped.");
        else if (num < 1 || num > 32 || ! TempoMap::validDenominator (den))
            out.problems.add (juce::String ("A time signature at bar ") + juce::String (bar) + " is not valid and is dropped.");
        else
            out.tempo.meters.push_back ({ bar, num, den });
    }

    for (auto* m : xml.getChildWithTagNameIterator ("Marker"))
    {
        Marker mk { m->getStringAttribute ("name"),
                    juce::jlimit ((juce::int64) 0, kMaxSafeSample, m->getStringAttribute ("sample", "0").getLargeIntValue()) };
        if (juce::String why; readBeatTicks (*m, mk.beatTicks, why)) mk.beatLocked = true;
        else if (why.isNotEmpty()) out.problems.add (mk.name + ": " + why);
        out.markers.push_back (mk);
    }
    std::stable_sort (out.markers.begin(), out.markers.end(), [] (const Marker& a, const Marker& b) { return a.start < b.start; });

    // the same range as the fader and Editor::setMasterDb (-100 is silence, +12 the top)
    const double savedMasterDb = xml.getDoubleAttribute ("masterDb", 0.0);
    if (! std::isfinite (savedMasterDb))
    {
        out.masterDb = 0.0f;
    }
    else
    {
        if (savedMasterDb > 12.0)
            out.problems.add ("The master gain was above +12 dB and is set to +12 dB.");
        out.masterDb = (float) juce::jlimit (-100.0, 12.0, savedMasterDb);
    }
    out.loopStart = juce::jlimit ((juce::int64) 0, kMaxSafeSample, xml.getStringAttribute ("loopStart", "0").getLargeIntValue());
    out.loopEnd = juce::jlimit ((juce::int64) 0, kMaxSafeSample, xml.getStringAttribute ("loopEnd", "0").getLargeIntValue());
    out.loopOn = xml.getBoolAttribute ("loopOn") && out.loopEnd > out.loopStart;
    // a punch range that is empty or negative is no range: it stays off (Editor::setPunch refuses it too)
    out.punchStart = juce::jlimit ((juce::int64) 0, kMaxSafeSample, xml.getStringAttribute ("punchStart", "0").getLargeIntValue());
    out.punchEnd = juce::jlimit ((juce::int64) 0, kMaxSafeSample, xml.getStringAttribute ("punchEnd", "0").getLargeIntValue());
    out.punchOn = xml.getBoolAttribute ("punchOn") && out.punchEnd > out.punchStart;
    out.metronomeOn = xml.getBoolAttribute ("metronome");
    out.snapOn = xml.getBoolAttribute ("snap", true);
    out.grid = (Grid) juce::jlimit (0, 5, xml.getIntAttribute ("grid", (int) Grid::Quarter));
    out.layered = xml.getBoolAttribute ("layered", false);
    out.punchOn = out.punchOn && out.layered; // a punch needs layers (Editor::setPunch): a file that is not layered loads with it off
    out.crossfadeMs = juce::jlimit (0, 2000, xml.getIntAttribute ("crossfadeMs", 10));
    return out;
}

void Session::clearProjectPlayheadsLocked()
{
    for (auto& t : tracks)
    {
        if (t->instrument != nullptr && t->instrument->instance != nullptr)
            t->instrument->instance->setPlayHead (nullptr);
        for (auto& s : t->chain)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
    }
    for (auto& s : masterChain)
        if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
}

void Session::attachProjectPlayheadsLocked()
{
    for (auto& t : tracks)
    {
        if (t->instrument != nullptr && t->instrument->instance != nullptr)
            t->instrument->instance->setPlayHead (&head);
        for (auto& s : t->chain)
            if (s->instance != nullptr) s->instance->setPlayHead (&head);
    }
    for (auto& s : masterChain)
        if (s->instance != nullptr) s->instance->setPlayHead (&head);
}

void Session::ensureSlotDryScratch (Slot& s)
{
    if (s.dryScratch.getNumChannels() < 2 || s.dryScratch.getNumSamples() < kBlockSize)
        s.dryScratch.setSize (2, kBlockSize, false, true, false);
    if (s.fadeScratch.getNumChannels() < 2 || s.fadeScratch.getNumSamples() < kBlockSize)
        s.fadeScratch.setSize (2, kBlockSize, false, true, false);
    // the plugin's own latency, bypassed or not: a slot that was switched off still runs while it fades out
    s.dryDelay.setDelay (s.instance != nullptr ? juce::jmax (0, s.instance->getLatencySamples()) : 0);
}
} // namespace olympus
