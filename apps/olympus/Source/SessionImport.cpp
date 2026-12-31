// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Imports a session file: plans its tracks, clips, automation and tempo, writes and reads its audio, renders the stretches, then makes it all in one batch.

#include "SessionImport.h"

#include "ImportAutomation.h"
#include "ImportClips.h"
#include "OlympusLimits.h"
#include "ReaperProject.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <map>
#include <set>
#include <utility>

namespace olympus::sessionimport
{
namespace
{
using Audio = std::shared_ptr<const juce::AudioBuffer<float>>;
using Pair = std::pair<const char*, juce::var>;

juce::var object (std::initializer_list<Pair> items)
{
    auto* o = new juce::DynamicObject();
    for (auto& [k, v] : items) o->setProperty (k, v);
    return juce::var (o);
}

// An audio file of the import: where it is, and its audio at the session's rate (null when it cannot be read).
struct Source
{
    juce::String entry;
    juce::File file;
    Audio audio;
};

// A clip as it will stand on its track. `offset` and `length` are samples of what plays: the file, or its stretch.
struct PlannedClip
{
    int track = 0;            // counted among the tracks of the import
    juce::String label, entry;   // the clip and its track by name, and its audio's path in the file
    const Source* source = nullptr;
    juce::int64 start = 0, offset = 0, length = 0;
    bool stretched = false;
    StretchParams stretch;
    Audio rendered;           // kept until the batch is over, so the session's cache still has it there
};

bool isImported (const dawproject::Track& t) { return t.kind != "other"; }
bool holdsAudio (const dawproject::Track& t) { return t.kind == "audio"; }   // a notes track becomes a MIDI track, which takes no audio clip
juce::String labelOf (const dawproject::Clip& c, const dawproject::Track& t) { return "'" + (c.name.isNotEmpty() ? c.name : t.name) + "' on '" + t.name + "'"; }

// The tempo the file gives, checked as a whole: a list that a project cannot hold is named and dropped, never the reason an import fails.
void checkTempo (dawproject::Parsed& parsed)
{
    TempoMap::Refusal refusal;
    const auto why = [&refusal] { return " (" + juce::String (refusal.why).trimCharactersAtEnd (".") + ")"; };
    if (! parsed.tempo.empty() && ! TempoMap::validate (parsed.tempo, { MeterPoint {} }, refusal)) { parsed.skipped.add ("the tempo" + why()); parsed.tempo.clear(); }
    if (! parsed.meters.empty() && ! TempoMap::validate ({ TempoPoint {} }, parsed.meters, refusal)) { parsed.skipped.add ("the meter" + why()); parsed.meters.clear(); }
}

// The clips of the file on the timeline, with their stretches. What is left out is added to `notes`. `sources` is null in a dry run, which has no
// audio: a stretch is then judged by the part of the audio its warp markers cover.
std::vector<PlannedClip> planClips (const dawproject::Parsed& parsed, const ImportTimeline& timeline, const std::vector<Source>* sources, juce::StringArray& notes)
{
    std::vector<PlannedClip> plan;
    const double rate = timeline.rate();
    auto warpsLeft = kMostWarpsTogether;
    std::map<juce::String, const Source*> byEntry;
    if (sources != nullptr) for (const auto& s : *sources) byEntry[s.entry] = &s;
    int track = -1;
    for (const auto& t : parsed.tracks)
    {
        if (! isImported (t)) continue;
        ++track;
        // a notes track whose clips held no note is named: its MIDI track comes over empty
        if (t.kind == "notes" && t.noteClips.empty()) notes.add ("the notes of '" + t.name + "' (kept as an empty MIDI track)");
        for (const auto& c : t.clips)
        {
            const auto placed = placeClip (c, timeline);
            if (placed.result == PlacedClip::Result::tooFar) { notes.add ("clip " + labelOf (c, t) + " (too far from the start, left out)"); continue; }
            if (placed.result == PlacedClip::Result::notHeard) continue;   // outside the clip that holds it: the file does not play it either
            if (placed.result == PlacedClip::Result::onlyLater) { notes.add ("the loop of the clip " + labelOf (c, t) + " (only its later passes play the clip, left out)"); continue; }
            if (! holdsAudio (t)) { notes.add ("clip " + labelOf (c, t) + " (an audio clip on a note track, left out)"); continue; }
            if (placed.loops) notes.add ("the loop of the clip " + labelOf (c, t) + " (it plays once)");

            PlannedClip p;
            p.track = track;
            p.label = labelOf (c, t);
            p.entry = c.entry;
            auto sourceLength = (juce::int64) 0;
            if (sources != nullptr)
            {
                if (const auto found = byEntry.find (c.entry); found != byEntry.end()) p.source = found->second;
                if (p.source == nullptr || p.source->audio == nullptr)
                {
                    notes.add ("the audio file '" + c.entry + "' cannot be read (its clips on '" + t.name + "' are left out)");
                    continue;
                }
                sourceLength = p.source->audio->getNumSamples();
            }
            else if (! c.warps.empty())
                sourceLength = juce::jmax ((juce::int64) 1, wholeSample (juce::jlimit (0.0, 1.0e6, c.warps.back().content) * rate));

            const auto st = stretchOf (c, placed, timeline, sourceLength, warpsLeft);
            if (st.problem.isNotEmpty()) { notes.add ("clip " + labelOf (c, t) + " (left out, its stretch cannot be made: " + st.problem + ")"); continue; }
            p.stretched = st.stretched;
            p.stretch.ratio = st.ratio;
            p.stretch.warp = st.warp;
            const double from = timeline.samples (placed.from), to = timeline.samples (placed.to);
            p.start = wholeSample (from);
            p.offset = wholeSample (from - st.zero);
            p.length = wholeSample (to - from);
            // what lies before the project's start, or before the audio's, is not there to play
            const auto cut = juce::jmax (-p.start, -p.offset, (juce::int64) 0);
            p.start += cut;
            p.offset += cut;
            p.length -= cut;
            if (p.length < 1) { notes.add ("clip " + labelOf (c, t) + " (none of its audio is heard, left out)"); continue; }
            if (sources != nullptr)
            {
                // a clip longer than its file plays what the file holds, and the cut is said
                const auto held = (p.stretched ? wholeSample ((double) sourceLength * p.stretch.ratio) : sourceLength) - p.offset;
                if (held < 1) { notes.add ("clip on '" + t.name + "' starts after the end of its audio and was left out"); continue; }
                if ((double) (p.length - held) > rate * 0.001) notes.add ("clip on '" + t.name + "' shortened to the audio's end (" + juce::String ((double) held / rate, 3) + " s)");
                p.length = juce::jmin (p.length, held);
            }
            plan.push_back (std::move (p));
        }
    }
    return plan;
}

// Leaves out, and names, each clip whose stretch would take the stretches of the plan past `most` bytes. Clips that share a stretch share its audio.
void limitStretches (std::vector<PlannedClip>& plan, juce::int64 most, juce::StringArray& notes)
{
    const auto sameStretch = [] (const PlannedClip& a, const PlannedClip& b)
    {
        return a.source == b.source && juce::exactlyEqual (a.stretch.ratio, b.stretch.ratio)
               && std::equal (a.stretch.warp.begin(), a.stretch.warp.end(), b.stretch.warp.begin(), b.stretch.warp.end(),
                              [] (const StretchWarp& x, const StretchWarp& y) { return x.source == y.source && x.out == y.out; });
    };
    std::vector<PlannedClip> kept;
    std::vector<size_t> counted;   // in `kept`: the first clip of each stretch
    juce::int64 total = 0;
    for (auto& p : plan)
    {
        if (p.stretched && std::none_of (counted.begin(), counted.end(), [&] (size_t i) { return sameStretch (kept[i], p); }))
        {
            const auto& audio = *p.source->audio;
            const auto bytes = (juce::int64) std::llround ((double) audio.getNumSamples() * p.stretch.ratio) * audio.getNumChannels() * (juce::int64) sizeof (float);
            if (bytes > most - total)
            {
                notes.add ("clip " + p.label + " (left out: the stretched audio of one import is at most " + juce::File::descriptionOfSizeInBytes (most) + ")");
                continue;
            }
            total += bytes;
            counted.push_back (kept.size());
        }
        kept.push_back (std::move (p));
    }
    plan = std::move (kept);
}

// Renders each stretch of the plan once and puts it in the session's cache, where Editor::stretchClip finds it inside the batch.
void renderStretches (Session& session, Editor& editor, std::vector<PlannedClip>& plan, double rate)
{
    for (size_t i = 0; i < plan.size(); ++i)
    {
        auto& p = plan[i];
        if (! p.stretched) continue;
        const auto& source = p.source->audio;
        {
            const juce::ScopedLock sl (session.lock);
            p.rendered = session.findStretched (source, rate, p.stretch.ratio, p.stretch.pitch, p.stretch.fast, p.stretch.warp);
        }
        if (p.rendered != nullptr) continue;
        const auto map = stretchMap (source->getNumSamples(), p.stretch.ratio, p.stretch.warp);
        editor.slowly ([&] { p.rendered = renderStretched (*source, map, p.stretch.pitch, p.stretch.fast, rate); });
        const juce::ScopedLock sl (session.lock);
        session.rememberStretched (source, rate, p.stretch.ratio, p.stretch.pitch, p.stretch.fast, p.stretch.warp, p.rendered);
    }
}

bool makeClip (Editor& editor, int track, const PlannedClip& p, juce::String& error)
{
    if (! p.stretched) return editor.addClip (track, p.source->file, p.start, p.offset, p.length, error).valid();
    // the whole file first, then its stretch, then the cut: positions in the stretch are exact, the ones a stretch makes of a cut are rounded
    Editor::Gesture whole (editor, "Add clip");
    const auto ref = editor.addClip (track, p.source->file, 0, 0, 0, error);
    StretchResult made;
    return ref.valid() && editor.stretchClip (ref.track, ref.clip, p.stretch, false, made, error)
           && editor.trimEnd (ref.track, ref.clip, p.offset + p.length, error) && editor.trimStart (ref.track, ref.clip, p.offset, error)
           && editor.moveClip (ref.track, ref.clip, p.start, error);
}

bool makeNoteClip (Session& session, Editor& editor, int track, const dawproject::NoteClip& nc, juce::String& error)
{
    juce::int64 start = 0, length = 0;
    {
        const juce::ScopedLock sl (session.lock);
        start = (juce::int64) std::llround (session.tempo.beatsToSamples (nc.beat));
        length = (juce::int64) std::llround (session.tempo.beatsToSamples (nc.beat + nc.durationBeats)) - start;
    }
    const auto ref = editor.addMidiClip (track, start, juce::jmax ((juce::int64) 1, length), nc.name, error);
    if (! ref.valid()) return false;
    // all in one change: each copies the clip
    std::vector<MidiNote> notes (nc.notes.size());
    for (size_t i = 0; i < notes.size(); ++i)
    {
        const auto& n = nc.notes[i];
        notes[i].startBeat = n.beat;
        notes[i].durationBeats = n.durationBeats;
        notes[i].pitch = n.key;
        notes[i].velocity = n.velocity;
        notes[i].channel = n.channel;
    }
    int first = 0;
    return editor.addMidiNotes (ref.track, ref.clip, notes, first, error);
}

// The volume in dB as the fader's place, the pan as the lane's own 0-1 value: the whole lane in one change.
bool makeAutomation (Session& session, Editor& editor, int track, const dawproject::Automation& au, juce::String& error)
{
    std::vector<AutoPoint> points;
    points.reserve (au.points.size());
    {
        const TempoLookup tempo ([&session] { const juce::ScopedLock sl (session.lock); return session.tempo; }());
        for (const auto& p : au.points)
            points.push_back ({ (juce::int64) std::llround (tempo.beatsToSamples (juce::jlimit (0.0, TempoMap::kMaxBeat, p.beat))),
                                au.parameter == "volume" ? dbToAutoNorm ((float) p.value) : (float) p.value, p.hold ? AutoCurveType::Step : AutoCurveType::Linear });
    }
    return editor.replaceAutomationPoints (track, au.parameter, std::move (points), error);
}

juce::var tempoArguments (const dawproject::Parsed& parsed)
{
    auto args = object ({});
    juce::Array<juce::var> points, meters;
    for (const auto& p : parsed.tempo) points.add (object ({ { "beat", p.beat }, { "bpm", p.bpm }, { "ramp", p.ramp } }));
    for (const auto& m : parsed.meters) meters.add (object ({ { "bar", m.bar }, { "numerator", m.numerator }, { "denominator", m.denominator } }));
    if (! points.isEmpty()) args.getDynamicObject()->setProperty ("points", juce::var (points));
    if (! meters.isEmpty()) args.getDynamicObject()->setProperty ("meters", juce::var (meters));
    return args;
}

// The audio of an import, and what is put back when it does not go through: the files it wrote and the rate an empty session took from them.
class AudioFiles
{
public:
    AudioFiles (Session& s, const juce::File& target, bool isReferenced) : session (s), folder (target), referenced (isReferenced), hadFolder (target.exists()) {}

    // Writes the files of the zip into the folder (a referenced file stays where it is).
    bool extract (const juce::File& zip, const juce::StringArray& entries, juce::String& why)
    {
        std::optional<dawproject::AudioArchive> archive;
        if (! referenced) archive.emplace (zip);
        for (const auto& e : entries)
        {
            const auto file = referenced ? juce::File (e) : archive->extract (e, folder, why);
            if (file == juce::File()) return false;
            sources.push_back ({ e, file, nullptr });
        }
        return true;
    }

    // Reads each file. A session without a rate takes that of the first one that can be read, as the first imported file would give it.
    void load()
    {
        for (auto& s : sources)
        {
            const bool first = ! hasRate();
            juce::String unread;
            if (first)
            {
                juce::AudioFormatManager formats;
                formats.registerBasicFormats();
                const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (s.file));
                if (reader == nullptr || ! takeRate (reader->sampleRate)) continue;
            }
            s.audio = session.loadPooled (s.file, unread);
            if (s.audio == nullptr && first) giveRateBack();
        }
    }

    bool hasRate() const { const juce::ScopedLock sl (session.lock); return session.sampleRate > 0.0; }
    bool takeRate (double rate)
    {
        juce::String ignored;
        return tookRate = session.adoptRate (rate, ignored);
    }

    // Deletes the files that no clip of the plan plays.
    void keepOnly (const std::vector<PlannedClip>& plan)
    {
        if (referenced) return;
        for (auto& s : sources)
            if (std::none_of (plan.begin(), plan.end(), [&s] (const PlannedClip& p) { return p.source == &s; }))
            {
                s.file.deleteFile();
                s.file = juce::File();
            }
        dropEmptyFolder();
    }

    juce::StringArray written() const
    {
        juce::StringArray names;
        if (! referenced)
            for (const auto& s : sources)
                if (s.file != juce::File()) names.add (s.file.getFullPathName());
        return names;
    }

    void takeBack()
    {
        if (! referenced)
            for (auto& s : sources)
                if (s.file != juce::File()) s.file.deleteFile();
        dropEmptyFolder();
        if (tookRate) giveRateBack();
    }

    std::vector<Source> sources;

private:
    void giveRateBack()
    {
        const juce::ScopedLock sl (session.lock);
        if (session.tracks.empty()) session.sampleRate = 0.0;
        tookRate = false;
    }
    void dropEmptyFolder()
    {
        if (! referenced && ! hadFolder && folder.isDirectory() && folder.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0) folder.deleteFile();
    }

    Session& session;
    const juce::File folder;
    const bool referenced, hadFolder;
    bool tookRate = false;
};
} // namespace

Result run (Session& session, Editor& editor, const juce::File& file, const juce::File& folder, bool dryRun, const Call& call, juce::int64 maxStretchBytes)
{
    Result r;
    const auto refuse = [&r] (const juce::String& why, const juce::String& fix)
    {
        r.ok = false;
        r.why = why;
        r.fix = fix;
        return r;
    };
    // two formats: a DAWproject zip, and an .rpp text session (.rpp), whose audio stays where it is (it is referenced, not copied)
    const bool reaperProject = file.hasFileExtension (".rpp");
    if (! reaperProject && ! file.hasFileExtension (".dawproject"))
        return refuse ("The file " + file.getFileName() + " is not a supported session. Supported: .dawproject (DAWproject) and .rpp (.rpp text session).",
                       "Give a .dawproject file exported from the other program, or an .rpp text session (.rpp).");
    dawproject::Parsed parsed;
    juce::String parseError;
    const bool parsedOk = reaperProject ? reaper::parse (file, parsed, parseError) : dawproject::parse (file, parsed, parseError);
    if (! parsedOk) return refuse (parseError, reaperProject ? "Give an .rpp text session saved as text (.rpp)." : "Give a file exported as DAWproject.");
    int clipCount = 0;
    for (const auto& t : parsed.tracks) clipCount += (int) (t.clips.size() + t.noteClips.size());
    if ((int) parsed.tracks.size() > limits::kBatchCalls * 4 || clipCount > 2000)
        return refuse ("The file holds " + juce::String ((int) parsed.tracks.size()) + " tracks and " + juce::String (clipCount) + " clips, more than one import takes.",
                       "Import a smaller session.");
    checkTempo (parsed);
    const bool hasTempo = ! parsed.tempo.empty() || ! parsed.meters.empty();
    const auto currentTempo = [&session] { const juce::ScopedLock sl (session.lock); return session.tempo; };
    const auto trackCount = [&session] { const juce::ScopedLock sl (session.lock); return (int) session.tracks.size(); };
    const int baseTrack = trackCount();
    const bool takesTempo = baseTrack == 0 && hasTempo;
    // the tempo everything is placed by: the file's when the project takes it, else the project's own
    auto map = currentTempo();
    if (takesTempo && ! parsed.tempo.empty()) map.points = parsed.tempo;

    juce::StringArray skipped = parsed.skipped;
    if (hasTempo && ! takesTempo)
        skipped.add ("tempo and meter (the project already has tracks; open an empty project to take them)");
    evenInBeats (parsed.tracks, map, skipped);
    int noteClips = 0;
    bool needsRate = ! parsed.markers.empty();
    for (const auto& t : parsed.tracks)
    {
        if (! isImported (t)) { skipped.add ("track '" + t.name + "' (not an audio or note track)"); continue; }
        ++r.tracks;
        noteClips += (int) t.noteClips.size();
        needsRate = needsRate || ! t.automation.empty();
    }
    r.markers = (int) parsed.markers.size();
    r.tempoTaken = takesTempo;

    // the files the clips that are heard play (an import deletes those no clip of its plan takes); whether one is does not depend on the rate
    juce::StringArray entries;
    std::set<juce::String> known;
    const ImportTimeline nominal (map, map.sampleRate > 0.0 ? map.sampleRate : 48000.0);
    for (const auto& t : parsed.tracks)
        if (holdsAudio (t))
            for (const auto& c : t.clips)
                if (placeClip (c, nominal).result == PlacedClip::Result::heard && known.insert (c.entry).second) entries.add (c.entry);
    if (dryRun)
    {
        const auto plan = planClips (parsed, nominal, nullptr, skipped);
        std::set<juce::String> played;
        for (const auto& p : plan) played.insert (p.entry);
        r.clips = (int) plan.size() + noteClips;
        r.audioFiles = (int) played.size();
        r.skipped = dawproject::namedOnce (skipped, r.skippedCount);
        r.ok = true;
        r.dryRun = true;
        r.tempoBpm = takesTempo && ! parsed.tempo.empty() ? parsed.tempo.front().bpm : 0.0;
        return r;
    }

    // the audio first (files, not the session), then the stretches, then every change as one batch. A refusal removes the audio this import wrote
    // (never an .rpp session's own files, which are only read)
    AudioFiles audio (session, folder, reaperProject);
    juce::String extractError;
    if (! audio.extract (file, entries, extractError))
    {
        audio.takeBack();
        return refuse (extractError, "Nothing was imported.");
    }
    audio.load();
    // a time needs a rate: without a readable file it is the one the first MIDI track of an empty project sets
    if (needsRate && ! audio.hasRate()) audio.takeRate (44100.0);
    map.sampleRate = currentTempo().sampleRate;
    const ImportTimeline timeline (map, map.sampleRate);
    auto plan = planClips (parsed, timeline, &audio.sources, skipped);
    limitStretches (plan, maxStretchBytes, skipped);
    audio.keepOnly (plan);

    const auto revision = session.revision.load();
    renderStretches (session, editor, plan, timeline.rate());
    if (session.revision.load() != revision || trackCount() != baseTrack)
    {
        audio.takeBack();
        return refuse ("The project changed while the import rendered its stretched clips. Nothing was imported.", "Import the file again.");
    }

    // a step is a tool call, or (`direct`) an Editor change
    struct Step { juce::String tool; juce::var args; std::function<bool (juce::String&)> direct; };
    std::vector<Step> steps;
    const auto add = [&steps] (const char* tool, juce::var args) { steps.push_back ({ tool, args, {} }); };
    const auto addDirect = [&steps] (const char* what, std::function<bool (juce::String&)> fn) { steps.push_back ({ what, juce::var(), std::move (fn) }); };
    if (takesTempo) add ("set_tempo_map", tempoArguments (parsed));
    int next = 0;
    for (const auto& t : parsed.tracks)
    {
        if (! isImported (t)) continue;
        const int track = baseTrack + next;
        auto args = object ({ { "name", t.name } });
        if (t.kind == "notes") args.getDynamicObject()->setProperty ("kind", "midi");
        else args.getDynamicObject()->setProperty ("empty", true);
        add ("add_track", args);
        add ("set_track", object ({ { "track", track }, { "gain_db", t.gainDb }, { "pan", t.pan }, { "mute", t.mute } }));
        // placed by the tempo in force when the step runs: the batch's tempo step comes before it
        for (const auto& nc : t.noteClips)
            addDirect ("note clip", [&session, &editor, track, &nc] (juce::String& e) { return makeNoteClip (session, editor, track, nc, e); });
        for (const auto& au : t.automation)
            addDirect ("automation", [&session, &editor, track, &au] (juce::String& e) { return makeAutomation (session, editor, track, au, e); });
        for (const auto& p : plan)
            if (p.track == next) addDirect ("audio clip", [&editor, track, &p] (juce::String& e) { return makeClip (editor, track, p, e); });
        ++next;
    }
    for (const auto& m : parsed.markers)
        add ("add_marker", object ({ { "name", m.name }, { m.inBeats ? "at_beats" : "at_seconds", m.time } }));

    juce::String batchError;
    bool changed = false;
    const auto label = "Import " + file.getFileName();
    const bool ok = editor.runBatch (label, [&] (juce::String& err)
    {
        for (size_t i = 0; i < steps.size(); ++i)
        {
            juce::String callError;
            if (steps[i].direct) steps[i].direct (callError);
            else call (steps[i].tool, steps[i].args, callError);
            if (callError.isNotEmpty())
            {
                err = "Call " + juce::String ((int) i) + " (" + steps[i].tool + ") was refused: " + callError;
                return false;
            }
        }
        return true;
    }, false, changed, batchError);
    if (! ok)
    {
        audio.takeBack();
        return refuse (batchError + " Nothing was imported.", "Fix the file or the project and import again; the audio written for it was removed.");
    }
    r.clips = (int) plan.size() + noteClips;
    r.skipped = dawproject::namedOnce (skipped, r.skippedCount);
    r.files = audio.written();
    r.audioFiles = r.files.size();
    r.ok = true;
    r.undoStep = label;
    r.canUndo = editor.canUndo();
    return r;
}
} // namespace olympus::sessionimport
