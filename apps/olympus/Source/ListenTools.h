// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Edit.h"
#include "Listen.h"
#include "ListenChain.h"
#include "ListenMix.h"
#include "ListenTime.h"
#include "MidiTools.h"
#include "OlympusLimits.h"
#include "Session.h"
#include "Snapshots.h"

#include <memory>
#include <vector>

// The server's listening tools: they bring the session's audio, its notes or a copy of a plugin to Listen.h and answer with what it hears.
// None of them changes the session. The song is heard through the same render that writes the stems (into a folder that is deleted again), and
// a plugin is measured on a fresh copy with the settings of the one in the chain, so the copy that plays keeps its state.
namespace olympus::listen
{
// Reads a whole audio file. The same guards Session::readAudio applies before it allocates (it is private, so they are repeated here rather than
// shared): a header claiming more frames or more channels than the file can hold would reach setSize with an impossible size and die inside JUCE.
inline bool readSoundFile (const juce::File& f, juce::AudioBuffer<float>& buf, double& rate, juce::String& err)
{
    if (! f.existsAsFile())
    {
        err = "Audio file not found: " + f.getFullPathName();
        return false;
    }
    const juce::int64 fileSize = f.getSize();
    if (fileSize <= 0) { err = f.getFileName() + " contains no audio."; return false; }
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (f));
    if (reader == nullptr)
    {
        err = "Cannot read audio file: " + f.getFullPathName();
        return false;
    }
    if (! std::isfinite (reader->sampleRate) || reader->sampleRate < kMinValidRate || reader->sampleRate > kMaxValidRate) // the analysis sizes its transforms by it
    {
        err = f.getFileName() + " has an invalid sample rate.";
        return false;
    }
    if (reader->numChannels == 0 || reader->lengthInSamples <= 0)
    {
        err = f.getFileName() + " contains no audio.";
        return false;
    }
    if (reader->lengthInSamples > (juce::int64) std::numeric_limits<int>::max())
    {
        err = f.getFileName() + " is too long to load.";
        return false;
    }
    if ((double) reader->lengthInSamples > reader->sampleRate * 3600.0 * limits::kAudioFileHours)
    {
        err = f.getFileName() + " is longer than two hours.";
        return false;
    }
    const bool isWav = reader->getFormatName() == "WAV file";
    const bool isAiff = reader->getFormatName() == "AIFF file";
    if (isWav || isAiff)
    {
        const juce::int64 minHeader = isWav ? 44 : 54;
        const juce::int64 bytesPerSample = (juce::int64) (reader->bitsPerSample / 8);
        if (reader->bitsPerSample < 8 || (reader->bitsPerSample % 8) != 0 || bytesPerSample <= 0
            || fileSize <= minHeader
            || (juce::int64) reader->numChannels > (fileSize - minHeader) / bytesPerSample)
        {
            err = f.getFileName() + " is truncated or corrupt.";
            return false;
        }
        const juce::int64 frameBytes = (juce::int64) reader->numChannels * bytesPerSample;
        if (reader->lengthInSamples > (fileSize - minHeader) / frameBytes)
        {
            err = f.getFileName() + " is truncated or corrupt.";
            return false;
        }
    }
    else if (reader->lengthInSamples / 8192 > fileSize)
    {
        err = f.getFileName() + " is truncated or corrupt.";
        return false;
    }
    const int n = (int) reader->lengthInSamples;
    buf.setSize ((int) reader->numChannels, n);
    if (n > 0 && ! reader->read (&buf, 0, n, 0, true, true))
    {
        err = "Failed to read audio samples from: " + f.getFullPathName();
        return false;
    }
    rate = reader->sampleRate;
    return true;
}

// 'start_seconds' and 'length_seconds': the part of a sound a call is about (left out: all of it).
struct Range
{
    double start = 0.0, length = 0.0;   // length 0: to the end
    bool given = false;

    bool read (const juce::var& a, juce::String& error)
    {
        const auto one = [&] (const char* key, double lo, double& value)
        {
            if (! a.hasProperty (key) || a[key].isVoid()) return true;
            const auto& v = a[key];
            if (! (v.isInt() || v.isInt64() || v.isDouble()) || ! std::isfinite ((double) v) || (double) v < lo || (double) v > 3600.0 * limits::kRenderHours)
            {
                error = "'" + juce::String (key) + "' must be a number of seconds, " + juce::String (lo) + " or more.";
                return false;
            }
            value = (double) v;
            given = true;
            return true;
        };
        return one ("start_seconds", 0.0, start) && one ("length_seconds", limits::kShortestRange, length);
    }

    // Cuts the sound to the range. False when it starts after the end, or leaves less than the shortest range.
    bool cut (Audio& audio, double rate, juce::String& error) const
    {
        if (! given) return true;
        const int n = audio.getNumSamples(), from = (int) std::min<double> (n, start * rate);
        const int count = length > 0.0 ? (int) std::min<double> (n - from, length * rate) : n - from;
        if (count < (int) (0.9 * limits::kShortestRange * rate))
        {
            error = "The sound is " + num ((double) n / rate) + " s long: 'start_seconds' leaves nothing to measure.";
            return false;
        }
        Audio part (audio.getNumChannels(), count);
        for (int c = 0; c < part.getNumChannels(); ++c) part.copyFrom (c, 0, audio, c, from, count);
        audio = std::move (part);
        return true;
    }
};

class Tools
{
public:
    Tools (Session& s, Editor& e, snapshots::Store& st) : session (s), editor (e), store (st) {}

    static bool handles (const juce::String& name)
    {
        for (const char* n : { "describe_arrangement", "describe_harmony", "describe_sound", "measure_plugin", "compare_audio", "view_audio",
                               "describe_mix", "measure_over_time", "describe_rhythm", "describe_chain" })
            if (name == n) return true;
        return false;
    }

    // The answer of view_audio carries its picture under this property; the server takes it out of the text and sends it as an image.
    static constexpr const char* kImageProperty = "png_base64";

    juce::var call (const juce::String& name, const juce::var& a, juce::String& error)
    {
        if (name == "describe_arrangement") return describeArrangement (a, error);
        if (name == "describe_harmony") return describeHarmony (a, error);
        if (name == "describe_sound") return describeOneSound (a, error);
        if (name == "measure_plugin") return measurePlugin (a, error);
        if (name == "compare_audio") return compareAudio (a, error);
        if (name == "describe_mix") return describeBalance (a, error);
        if (name == "measure_over_time") return measureOverTime (a, error);
        if (name == "describe_rhythm") return describeTiming (a, error);
        if (name == "describe_chain") return describeChain (a, error);
        return viewAudio (a, error);
    }

private:
    Session& session;
    Editor& editor;
    snapshots::Store& store;

    struct Sound { Audio audio; double rate = 48000.0; juce::String name; };

    static bool given (const juce::var& a, const char* key) { return a.hasProperty (key) && ! a[key].isVoid(); }
    static bool number (const juce::var& a, const char* key, double lo, double hi, double& value, juce::String& error)
    {
        if (! given (a, key)) return true;
        const auto& v = a[key];
        if (! (v.isInt() || v.isInt64() || v.isDouble()) || ! std::isfinite ((double) v) || (double) v < lo || (double) v > hi)
        {
            error = "'" + juce::String (key) + "' must be a number from " + juce::String (lo) + " to " + juce::String (hi) + ".";
            return false;
        }
        value = (double) v;
        return true;
    }
    static bool filePath (const juce::var& a, const char* key, juce::File& file, juce::String& error)
    {
        const auto p = a[key].toString().trim();
        if (! a[key].isString() || p.isEmpty()) { error = "'" + juce::String (key) + "' must be the path of an audio file."; return false; }
        file = juce::File::isAbsolutePath (p) ? juce::File (p) : juce::File::getCurrentWorkingDirectory().getChildFile (p);
        return true;
    }

    // Renders the song and hands over each stem (with its track's number), one at a time so a long song is never held as many times as it has
    // tracks, then the mix.
    bool render (bool stems, bool mix, const std::function<void (int, const Audio&)>& onStem, Audio& mixOut, double& rate, juce::String& error)
    {
        struct Folder { juce::File dir; ~Folder() { dir.deleteRecursively(); } };
        const Folder folder { juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("olympus-listen-" + juce::Uuid().toString()) };
        RenderOptions o;
        o.folder = folder.dir;
        o.writeStems = stems;
        o.writeMix = mix;
        RenderResult r;
        if (! session.renderStems (o, r, error)) return false;
        if (mix && ! readSoundFile (juce::File (r.mixFile), mixOut, rate, error)) return false;
        for (const auto& s : r.stems)
        {
            Audio b;
            if (! readSoundFile (juce::File (s.file), b, rate, error)) return false;
            if (onStem) onStem (juce::File (s.file).getFileName().upToFirstOccurrenceOf ("-", false, false).getIntValue() - 1, b);
        }
        return true;
    }

    // 'file', 'track' or neither (the mix).
    bool load (const juce::var& a, Sound& out, juce::String& error)
    {
        if (given (a, "file") && given (a, "track")) { error = "Give either 'file' or 'track', not both."; return false; }
        if (given (a, "file"))
        {
            juce::File f;
            if (! filePath (a, "file", f, error) || ! readSoundFile (f, out.audio, out.rate, error)) return false;
            out.name = f.getFileName();
            return true;
        }
        if (! given (a, "track")) { out.name = "Session mix"; return render (false, true, {}, out.audio, out.rate, error); }
        const int track = session.findTrack (a["track"], error);
        if (track < 0) return false;
        bool found = false;
        Audio none;
        if (! render (true, false, [&] (int index, const Audio& b) { if (index == track) { out.audio.makeCopyOf (b); found = true; } }, none, out.rate, error)) return false;
        const juce::ScopedLock sl (session.lock);
        out.name = session.tracks[(size_t) track]->name;
        if (! found) error = "Track '" + out.name + "' is muted or not soloed, so it produces no audio.";
        return found;
    }

    // The bar lines from the start to the end of the song (or of `length` samples), as samples: one more than there are bars.
    static std::vector<juce::int64> barEdges (const TempoMap& tempo, juce::int64 length)
    {
        std::vector<juce::int64> edges { 0 };
        for (int bar = 2; edges.back() < length && (int) edges.size() <= limits::kListenBars; ++bar)
            edges.push_back ((juce::int64) std::llround (tempo.sampleAtBar (bar)));
        // a bar of a few samples at the end is the rounding of the length, not a bar
        if (edges.size() > 2 && length - edges[edges.size() - 2] < (edges.back() - edges[edges.size() - 2]) / 16) edges.pop_back();
        return edges;
    }

    // The bars of a file: its tempo is given, or estimated from how its attacks repeat, and bar 1 starts with the first sound.
    static bool fileGrid (const juce::var& a, const Sound& s, TempoMap& tempo, juce::var& tempoSaid, juce::int64& origin, juce::String& error)
    {
        double bpm = 0.0, beats = 4.0, strength = 1.0;
        if (! number (a, "bpm", TempoMap::kMinBpm, TempoMap::kMaxBpm, bpm, error) || ! number (a, "beats_per_bar", 2.0, 12.0, beats, error)) return false;
        const bool estimated = bpm <= 0.0;
        if (estimated) bpm = estimateTempo (s.audio, s.rate, strength);
        const bool none = bpm <= 0.0;
        if (none) bpm = 120.0;
        tempo = {};
        tempo.sampleRate = s.rate;
        tempo.points = { TempoPoint { 0.0, bpm } };
        tempo.meters = { MeterPoint { 1, (int) beats, 4 } };
        origin = 0;
        const auto mono = monoOf (s.audio);
        while (origin < (juce::int64) mono.size() && std::abs (mono[(size_t) origin]) < 0.003f) ++origin;
        if (origin >= (juce::int64) mono.size()) origin = 0;
        tempoSaid = object ({ { "bpm", r2 (bpm) }, { "beats_per_bar", (int) beats },
                              { "from", ! estimated ? "given" : none ? "assumed: no steady pulse was found, so the bars are 2 s each" : strength > 0.25 ? "estimated from the attacks" : "estimated, weakly: check it, or give 'bpm'" },
                              { "bar_1_at_seconds", r2 ((double) origin / s.rate) } });
        return true;
    }
    static void shift (std::vector<juce::int64>& edges, juce::int64 by) { for (auto& e : edges) e += by; }

    juce::var describeArrangement (const juce::var& a, juce::String& error)
    {
        Sound mix;
        std::vector<TrackBars> tracks;
        std::vector<juce::int64> edges;
        bool cut = false; // the song goes on after the last bar described
        std::vector<Section> named;
        juce::var tempoSaid;
        juce::StringArray silent;
        if (given (a, "file"))
        {
            if (! load (a, mix, error)) return {};
            TempoMap tempo;
            juce::int64 origin = 0;
            if (! fileGrid (a, mix, tempo, tempoSaid, origin, error)) return {};
            edges = barEdges (tempo, mix.audio.getNumSamples() - origin);
            cut = edges.back() < mix.audio.getNumSamples() - origin && (int) edges.size() > limits::kListenBars;
            shift (edges, origin);
        }
        else
        {
            std::vector<juce::String> names;
            std::vector<bool> bus;
            std::vector<Marker> markers;
            {
                const juce::ScopedLock sl (session.lock);
                edges = barEdges (session.tempo, session.length());
                cut = edges.back() < session.length() && (int) edges.size() > limits::kListenBars;
                markers = session.markers;
                tempoSaid = juce::String (session.tempo.describe());
                for (const auto& t : session.tracks) { names.push_back (t->name); bus.push_back (t->isBus()); }
            }
            std::vector<bool> heard (names.size(), false);
            if (! render (true, true, [&] (int i, const Audio& b)
                {
                    if (! juce::isPositiveAndBelow (i, (int) names.size())) return;
                    heard[(size_t) i] = true;
                    if (! bus[(size_t) i]) tracks.push_back ({ names[(size_t) i], loudnessPerBar (b, session.sampleRate, edges), {} });   // a bus is its tracks again
                }, mix.audio, mix.rate, error)) return {};
            mix.name = "Session mix";
            for (size_t i = 0; i < names.size(); ++i) if (! heard[i]) silent.add (names[i]);
            // markers name the sections when there are at least two; what is before the first is its own section
            const int bars = (int) edges.size() - 1;
            std::vector<std::pair<int, juce::String>> starts;
            for (const auto& m : markers)
            {
                const auto it = std::min_element (edges.begin(), edges.end(), [&] (juce::int64 x, juce::int64 y) { return std::abs (x - m.start) < std::abs (y - m.start); });
                const int bar = (int) (it - edges.begin());
                if (bar < bars && (starts.empty() || starts.back().first != bar)) starts.push_back ({ bar, m.name });
            }
            if (starts.size() >= 2)
            {
                if (starts.front().first > 0) named.push_back ({ 0, starts.front().first - 1, "(before the first marker)" });
                for (size_t i = 0; i < starts.size(); ++i)
                    named.push_back ({ starts[i].first, i + 1 < starts.size() ? starts[i + 1].first - 1 : bars - 1, starts[i].second });
            }
        }
        if (edges.size() < 2) { error = "There is nothing on the timeline to describe."; return {}; }
        const auto bars = barFeatures (mix.audio, mix.rate, edges);
        auto out = arrangement (bars, std::move (tracks), named, [&] (int bar) { return (double) edges[(size_t) juce::jlimit (0, (int) edges.size() - 1, bar)] / mix.rate; });
        out.getDynamicObject()->setProperty ("source", mix.name);
        out.getDynamicObject()->setProperty ("tempo", tempoSaid);
        if (! silent.isEmpty()) out.getDynamicObject()->setProperty ("not_heard_muted_or_not_soloed", list (silent));
        if (cut) out.getDynamicObject()->setProperty ("truncated", "Only the first " + juce::String (limits::kListenBars) + " bars are described.");
        return out;
    }

    // A drum track's notes name drums, not pitches, so they are no part of a chord. Whole words, so that "Chatter" is not a hat.
    static bool looksLikeDrums (const juce::String& name)
    {
        for (const auto& word : juce::StringArray::fromTokens (name.toLowerCase().replaceCharacters ("-_0123456789", "            "), " ", {}))
            for (const char* w : { "drum", "kick", "snare", "hat", "hihat", "perc", "percussion", "clap", "cymbal", "beat", "tom", "shaker", "kit", "fx" })
                if (word == w || word == juce::String (w) + "s") return true;
        return false;
    }

    juce::var describeHarmony (const juce::var& a, juce::String& error)
    {
        int perBar = 1;
        const auto per = given (a, "per") ? a["per"].toString() : juce::String ("bar");
        if (per != "bar" && per != "half_bar" && per != "beat") { error = "'per' must be bar, half_bar or beat."; return {}; }

        struct Note { double start, end; int pitch, velocity, track; };
        std::vector<Note> notes;
        juce::StringArray used, skipped, muted;
        std::vector<Slice> slices;
        std::vector<juce::String> labels;   // where each slice starts: "5" or "5.3" (bar and beat)
        std::vector<juce::String> names;
        TempoMap tempo;
        juce::var tempoSaid;
        juce::String from;
        double songBeats = 0.0;
        juce::int64 origin = 0;
        Sound sound;
        const bool file = given (a, "file");
        if (! file && given (a, "track") && given (a, "tracks")) { error = "Give 'tracks' (MIDI tracks, read by their notes) or 'track' (one track, read by its sound)."; return {}; }
        if (! file)
        {
            std::vector<int> wanted;
            if (given (a, "tracks"))
            {
                const auto* arr = a["tracks"].getArray();
                if (arr == nullptr || arr->isEmpty()) { error = "'tracks' must be a list of track numbers or names."; return {}; }
                for (const auto& t : *arr)
                {
                    const int i = session.findTrack (t, error);
                    if (i < 0) return {};
                    wanted.push_back (i);
                }
            }
            const juce::ScopedLock sl (session.lock);
            tempo = session.tempo;
            tempoSaid = juce::String (tempo.describe());
            for (int i = 0; i < (int) session.tracks.size(); ++i)
            {
                const auto& t = *session.tracks[(size_t) i];
                names.push_back (t.name);
                if (given (a, "track") || ! t.isMidi || (! wanted.empty() && std::find (wanted.begin(), wanted.end(), i) == wanted.end())) continue;
                if (wanted.empty() && looksLikeDrums (t.name)) { skipped.add (t.name); continue; }
                if (wanted.empty() && ! session.audible (t)) { muted.add (t.name); continue; }   // what is not heard is no part of the harmony
                const size_t before = notes.size();
                for (const auto& mc : t.midiClips)
                {
                    if (mc.mute) continue;
                    const double at = tempo.samplesToBeats ((double) mc.start), end = tempo.samplesToBeats ((double) mc.end());
                    for (const auto& note : mc.notes)
                        if (at + note.startBeat < end)
                            notes.push_back ({ at + note.startBeat, std::min (end, at + note.startBeat + note.durationBeats), note.pitch, note.velocity, i });
                }
                if (notes.size() > before) used.add (t.name);
            }
            if (! wanted.empty() && notes.empty()) { error = "Those tracks hold no notes. Without 'tracks' the chords are read from the sound of the mix."; return {}; }
        }
        if (! notes.empty())
        {
            from = "the notes of the MIDI tracks";
            for (const auto& n : notes) songBeats = std::max (songBeats, n.end);
        }
        else
        {
            from = "the sound (chords read from audio are a good guess, not a transcription)";
            if (! load (a, sound, error)) return {};
            if (file && ! fileGrid (a, sound, tempo, tempoSaid, origin, error)) return {};
            songBeats = tempo.samplesToBeats ((double) (sound.audio.getNumSamples() - origin));
        }

        std::vector<double> edges;   // in beats
        std::vector<double> barAt;   // the same places in bars from the start, whatever the meter
        bool oneMeter = true;
        int bars = 0;
        for (int bar = 1; tempo.beatOfBar (bar) < songBeats - 0.02 && bar <= limits::kListenBars; ++bar)
        {
            const double start = tempo.beatOfBar (bar), length = tempo.beatOfBar (bar + 1) - start;
            const int parts = per == "bar" ? 1 : per == "half_bar" ? 2 : std::max (1, (int) std::lround (length));
            oneMeter = oneMeter && (bar == 1 || parts == perBar);
            perBar = parts;
            for (int k = 0; k < perBar; ++k)
            {
                edges.push_back (start + length * k / perBar);
                barAt.push_back (bar - 1 + (double) k / perBar);
                labels.push_back (k == 0 ? juce::String (bar) : juce::String (bar) + "." + juce::String (1 + (int) std::floor (length * k / perBar + 1e-6)));
            }
            bars = bar;
        }
        if (edges.empty()) { error = "There is nothing on the timeline to describe."; return {}; }
        edges.push_back (tempo.beatOfBar (bars + 1));
        barAt.push_back (bars);
        const bool cut = edges.back() < songBeats - 0.02;
        notes.erase (std::remove_if (notes.begin(), notes.end(), [&] (const Note& n) { return n.start >= edges.back(); }), notes.end());
        if (! notes.empty())
        {
            slices.resize (edges.size() - 1);
            std::vector<int> lowest (slices.size(), 128);
            for (const auto& n : notes)
                for (size_t s = 0; s < slices.size(); ++s)
                {
                    const double overlap = std::min (n.end, edges[s + 1]) - std::max (n.start, edges[s]);
                    if (overlap <= 0.01) continue;
                    slices[s].weight[(size_t) (n.pitch % 12)] += overlap * (0.3 + 0.7 * n.velocity / 127.0);
                    if (overlap >= 0.2 * (edges[s + 1] - edges[s]) && n.pitch < lowest[s]) { lowest[s] = n.pitch; slices[s].bass = n.pitch % 12; }
                }
        }
        else
        {
            std::vector<juce::int64> at;
            for (const double e : edges) at.push_back (origin + (juce::int64) std::llround (tempo.beatsToSamples (e)));
            slices = pitchesFromAudio (sound.audio, sound.rate, at);
        }

        Pitches all {};
        for (const auto& s : slices) for (size_t p = 0; p < 12; ++p) all[p] += s.weight[p];
        if (*std::max_element (all.begin(), all.end()) <= 0.0) { error = "No pitched sound was found."; return {}; }
        const auto keys = rankKeys (all);
        const auto key = keys[0];
        const bool flats = usesFlats (key);
        std::vector<Chord> chords;
        for (const auto& s : slices) chords.push_back (findChord (s));
        const auto same = [] (const Chord& x, const Chord& y) { return x.root == y.root && juce::String (x.suffix) == y.suffix; };

        juce::Array<juce::var> rows;
        size_t listed = 0;
        for (size_t i = 0; i < chords.size() && rows.size() < limits::kChordsListed; listed = i)
        {
            size_t e = i + 1;
            while (e < chords.size() && same (chords[e], chords[i]) && chords[e].bass == chords[i].bass) ++e;
            rows.add (object ({ { "at_bar", labels[i] }, { "chord", chordName (chords[i], flats) }, { "degree", degree (chords[i], key) }, { "lasts_bars", r2 (barAt[e] - barAt[i]) } }));
            i = e;
        }
        juce::StringArray said;
        for (const int loop : { 1, 2, 3, 4, 8, 16 })
        {
            const size_t n = (size_t) (loop * perBar);
            if (! oneMeter || chords.size() < 2 * n) break;
            size_t matches = 0;
            for (size_t i = n; i < chords.size(); ++i) if (same (chords[i], chords[i - n])) ++matches;
            if ((double) matches < 0.85 * (double) (chords.size() - n)) continue;
            juce::StringArray one;
            for (size_t i = 0; i < n; ++i)
                if (i == 0 || ! same (chords[i], chords[i - 1])) one.add (chordName (chords[i], flats) + " (" + degree (chords[i], key) + ")");
            if (one.size() == 1 && one[0].startsWith ("-")) break;   // no chord anywhere is not a loop
            said.add (one.size() == 1 ? "It stays on " + one[0] + "." : one.joinIntoString (", ") + " goes round every " + juce::String (loop) + " bars.");
            break;
        }
        auto out = object ({ { "read_from", from }, { "tempo", tempoSaid }, { "bars", bars },
                             { "key", object ({ { "name", keyName (key) }, { "fit", r2 (key.fit) }, { "next_best", keyName (keys[1]) }, { "next_best_fit", r2 (keys[1].fit) } }) },
                             { "chords", rows } });
        auto* o = out.getDynamicObject();
        juce::StringArray leftOut;
        if (cut) leftOut.add ("Only the first " + juce::String (limits::kListenBars) + " bars are described.");
        if (listed < chords.size()) leftOut.add ("Only the first " + juce::String (limits::kChordsListed) + " chords are listed.");
        if (! leftOut.isEmpty()) o->setProperty ("truncated", leftOut.joinIntoString (" "));
        juce::Array<juce::var> scale;
        for (int i = 0; i < 12; ++i) if (inKey (key, key.tonic + i)) scale.add (juce::String (pitchClass (key.tonic + i, flats)));
        o->setProperty ("scale", scale);
        if (key.fit - keys[1].fit < 0.05) said.add ("The key is close between " + keyName (key) + " and " + keyName (keys[1]) + ": the chord the song rests on decides.");
        if (! notes.empty())
        {
            o->setProperty ("tracks_read", list (used));
            if (! skipped.isEmpty()) o->setProperty ("tracks_left_out_as_drums", list (skipped));
            if (! muted.isEmpty()) o->setProperty ("tracks_left_out_as_muted", list (muted));
            noteFindings (notes, names, tempo, key, slices, chords, edges, out, said);
        }
        o->setProperty ("notes", list (said));
        return out;
    }

    template <typename Notes>
    static void noteFindings (Notes notes, const std::vector<juce::String>& names, const TempoMap& tempo, const Key& key, const std::vector<Slice>&, const std::vector<Chord>& chords,
                              const std::vector<double>& edges, juce::var& out, juce::StringArray& said)
    {
        std::sort (notes.begin(), notes.end(), [] (const auto& x, const auto& y) { return x.start < y.start; });
        const auto where = [&] (double beat)
        {
            const auto bb = tempo.barBeatAt (tempo.beatsToSamples (beat));
            return juce::String (bb.bar) + "." + juce::String (bb.beat) + (bb.fraction > 0.02 ? juce::String (bb.fraction, 2).substring (1) : juce::String());
        };
        auto* o = out.getDynamicObject();
        juce::Array<juce::var> parts, outside, clashes;
        for (int t = 0; t < (int) names.size(); ++t)
        {
            int lo = 128, hi = -1, count = 0;
            double sounding = 0.0;
            std::vector<std::pair<double, double>> spans;
            for (const auto& n : notes)
                if (n.track == t)
                {
                    lo = std::min (lo, n.pitch); hi = std::max (hi, n.pitch); ++count; sounding += n.end - n.start;
                    if (spans.empty() || n.start > spans.back().second) spans.push_back ({ n.start, n.end });
                    else spans.back().second = std::max (spans.back().second, n.end);
                }
            if (count == 0) continue;
            double covered = 0.0;
            for (const auto& [x, y] : spans) covered += y - x;
            parts.add (object ({ { "track", names[(size_t) t] }, { "lowest", miditools::pitchName (lo) }, { "highest", miditools::pitchName (hi) }, { "notes", count }, { "voices_at_once", r1 (sounding / std::max (0.01, covered)) } }));
        }
        o->setProperty ("parts", parts);

        int strange = 0, close = 0, muddy = 0;
        juce::String firstMud;
        for (const auto& n : notes)
        {
            if (inKey (key, n.pitch)) continue;
            const size_t s = (size_t) juce::jlimit (0, (int) chords.size() - 1, (int) (std::upper_bound (edges.begin(), edges.end(), n.start + 1e-6) - edges.begin()) - 1);
            ++strange;
            if (outside.size() < limits::kFindingsListed)
                outside.add (object ({ { "track", names[(size_t) n.track] }, { "at", where (n.start) }, { "note", juce::String (pitchClass (n.pitch, usesFlats (key))) + juce::String (n.pitch / 12 - 1) }, { "over_chord", chordName (chords[s], usesFlats (key)) } }));
        }
        for (size_t i = 0; i < notes.size(); ++i)
            for (size_t j = i + 1; j < notes.size() && notes[j].start < notes[i].end; ++j)
            {
                const auto& x = notes[i];
                const auto& y = notes[j];
                const double together = std::min (x.end, y.end) - y.start;
                const int apart = std::abs (x.pitch - y.pitch);
                if (x.track != y.track && (apart == 1 || apart == 13) && together >= 0.45)
                {
                    ++close;
                    if (clashes.size() < limits::kFindingsListed)
                        clashes.add (object ({ { "at", where (y.start) }, { "a", names[(size_t) x.track] + " " + miditools::pitchName (x.pitch) }, { "b", names[(size_t) y.track] + " " + miditools::pitchName (y.pitch) }, { "beats", r2 (together) } }));
                }
                if (apart > 0 && apart < 7 && x.pitch < 48 && y.pitch < 48 && together >= 0.45 && ++muddy == 1) firstMud = where (y.start);
            }
        o->setProperty ("outside_the_key", outside);
        o->setProperty ("semitone_clashes", clashes);
        said.add (strange == 0 ? juce::String ("Every note is in the key.") : juce::String (strange) + " notes are outside the key: colour if they are meant, wrong notes if they are not.");
        if (close > 0) said.add (juce::String (close) + " times two parts hold notes a semitone apart, which grates unless it is meant.");
        if (muddy > 0) said.add (juce::String (muddy) + " times notes less than a fifth apart sound together below C3, first at " + firstMud + ": they blur into mud. Spread them or move one up an octave.");
    }

    // A fresh copy of a plugin with the settings of the slot, ready to run offline.
    struct Copy
    {
        std::unique_ptr<Slot> slot;
        float wet = 1.0f;
        DelayLine dryDelay;   // the dry signal waits for the plugin, as Slot::dryDelay
        ~Copy() { if (slot != nullptr && slot->instance != nullptr) slot->instance->releaseResources(); }
        Copy() = default;
        Copy (Copy&&) = default;
        Copy& operator= (Copy&&) = default;
    };
    struct Spec { juce::String plugin; juce::MemoryBlock state; float wet = 1.0f; };

    // The transport a copy sees: playing from bar 1 at the session's tempo, so a synced delay or modulation runs as it does in the song.
    struct Head : juce::AudioPlayHead
    {
        double bpm = 120.0, rate = 48000.0;
        juce::int64 at = 0;
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo p;
            p.setIsPlaying (true);
            p.setBpm (bpm);
            p.setTimeInSamples (at);
            p.setTimeInSeconds ((double) at / rate);
            p.setPpqPosition ((double) at / rate * bpm / 60.0);
            p.setTimeSignature (TimeSignature { 4, 4 });
            return p;
        }
    };

    bool makeCopies (const std::vector<Spec>& specs, double rate, Head& head, std::vector<Copy>& out, juce::String& error)
    {
        for (const auto& s : specs)
        {
            Copy c;
            c.slot = session.makeSlot (s.plugin, s.state.getSize() > 0 ? &s.state : nullptr, error, rate, false);
            if (c.slot == nullptr) return false;
            c.wet = s.wet;
            c.slot->instance->setPlayHead (&head);
            c.slot->instance->releaseResources();
            c.slot->instance->setNonRealtime (true);
            c.slot->instance->prepareToPlay (rate, kBlockSize);
            c.dryDelay.setDelay (c.slot->instance->getLatencySamples());
            out.push_back (std::move (c));
        }
        return true;
    }
    static int latencyOf (const std::vector<Copy>& copies)
    {
        int l = 0;
        for (const auto& c : copies) l += juce::jmax (0, c.slot->instance->getLatencySamples());
        return l;
    }
    static void rest (std::vector<Copy>& copies, double rate)
    {
        for (auto& c : copies)
        {
            c.slot->instance->releaseResources();
            c.slot->instance->prepareToPlay (rate, kBlockSize);
            c.slot->instance->reset();
            c.dryDelay.setDelay (c.slot->instance->getLatencySamples());
            c.dryDelay.clear();
        }
    }

    // `buf` through the copies, in place; `source` (when given) fills each block first and `midi` is what the first copy hears. The latency is
    // taken out, so sample 0 of the output belongs to sample 0 of the input.
    static void runThrough (std::vector<Copy>& copies, Head& head, Audio& buf, const std::function<void (juce::AudioBuffer<float>&, juce::MidiBuffer&, int)>& source = {})
    {
        juce::ScopedNoDenormals noDenormals;
        const int n = buf.getNumSamples(), latency = latencyOf (copies);
        // a plugin that kept its side input, or has more channels than two for another reason, writes to all of them (as Session's own buffers allow)
        int channels = 2;
        for (const auto& c : copies) channels = juce::jmax (channels, c.slot->instance->getTotalNumInputChannels(), c.slot->instance->getTotalNumOutputChannels());
        Audio in, block (channels, kBlockSize), dry (channels, kBlockSize);
        in.makeCopyOf (buf);
        head.at = 0;
        juce::MidiBuffer midi;
        for (int pos = 0; pos < n + latency; pos += kBlockSize)
        {
            block.clear();
            midi.clear();
            for (int ch = 0; ch < 2; ++ch)
                if (const int m = std::min (kBlockSize, n - pos); m > 0) block.copyFrom (ch, 0, in, ch, pos, m);
            if (source) source (block, midi, pos);
            for (auto& c : copies)
            {
                for (int ch = 2; ch < channels; ++ch) block.clear (ch, 0, kBlockSize);
                dry.makeCopyOf (block, true);
                c.dryDelay.delayInPlace (dry, kBlockSize);
                c.slot->instance->processBlock (block, midi);
                midi.clear();
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < kBlockSize; ++i)
                        block.setSample (ch, i, finite (block.getSample (ch, i)) * c.wet + dry.getSample (ch, i) * (1.0f - c.wet));
            }
            for (int i = 0; i < kBlockSize; ++i)
                if (const int o = pos + i - latency; o >= 0 && o < n)
                    for (int ch = 0; ch < 2; ++ch) buf.setSample (ch, o, block.getSample (ch, i));
            head.at += kBlockSize;
        }
    }

    // Message thread: only it changes a chain, so the states are read without the lock (Session::StatePrefetch says why).
    bool specOf (const Slot& s, std::vector<Spec>& out, juce::String& error) const
    {
        if (s.instance == nullptr) { error = s.plugin + " is " + session.slotProblem (s) + ", so there is nothing to listen to."; return false; }
        out.push_back ({ s.plugin, session.stateOf (s), juce::jlimit (0.0f, 1.0f, s.wet) });
        return true;
    }
    double rateNow() const { return session.sampleRate > 0.0 ? session.sampleRate : 48000.0; }

    juce::var describeOneSound (const juce::var& a, juce::String& error)
    {
        if (given (a, "file") == given (a, "track")) { error = "Give 'track' (a MIDI track, to hear one note of it) or 'file' (a recording of one sound)."; return {}; }
        if (given (a, "file"))
        {
            double start = 0.0, length = limits::kSoundSeconds;
            if (! number (a, "start_seconds", 0.0, 7200.0, start, error) || ! number (a, "length_seconds", 0.05, limits::kSoundSeconds, length, error)) return {};
            Sound s;
            if (! load (a, s, error)) return {};
            const int from = (int) std::min<double> (s.audio.getNumSamples(), start * s.rate), count = std::min (s.audio.getNumSamples() - from, (int) (length * s.rate));
            if (count < 256) { error = "The file ends before 'start_seconds'."; return {}; }
            Audio part (s.audio.getNumChannels(), count);
            for (int c = 0; c < part.getNumChannels(); ++c) part.copyFrom (c, 0, s.audio, c, from, count);
            auto out = describeSound (part, s.rate, 0.0, 0.0);
            out.getDynamicObject()->setProperty ("source", s.name);
            return out;
        }
        const int track = session.findTrack (a["track"], error);
        if (track < 0) return {};
        const int note = given (a, "note") ? miditools::parsePitch (a["note"]) : 60;
        if (note < 0) { error = "'note' must be 0-127 or a name such as C4 (60) or F#2."; return {}; }
        double velocity = 100.0, hold = 1.0;
        if (! number (a, "velocity", 1.0, 127.0, velocity, error) || ! number (a, "hold_seconds", 0.02, 8.0, hold, error)) return {};
        bool withChain = true;
        if (given (a, "with_chain")) { if (! a["with_chain"].isBool()) { error = "'with_chain' must be true or false."; return {}; } withChain = (bool) a["with_chain"]; }
        const auto& t = *session.tracks[(size_t) track];
        if (! t.isMidi) { error = "Track '" + t.name + "' holds audio, not notes. Give 'file' for a recording, or view_audio and analyze_audio for the track."; return {}; }

        const double rate = rateNow();
        std::vector<Spec> specs;
        if (t.instrument != nullptr && ! specOf (*t.instrument, specs, error)) return {};
        const bool builtIn = t.instrument == nullptr;
        juce::StringArray chain;
        if (withChain)
            for (const auto& s : t.chain)
                if (! s->bypass)
                {
                    if (! specOf (*s, specs, error)) return {};
                    chain.add (s->plugin);
                }
        Head head;
        head.bpm = session.tempo.bpmAtBeat (0.0);
        head.rate = rate;
        std::vector<Copy> copies;
        if (! makeCopies (specs, rate, head, copies, error)) return {};
        BasicSynth synth;
        synth.prepare (rate);
        Audio out (2, (int) ((hold + 4.0) * rate));
        out.clear();
        const int off = (int) (hold * rate);
        runThrough (copies, head, out, [&] (juce::AudioBuffer<float>& block, juce::MidiBuffer& midi, int pos)
        {
            if (pos == 0) midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) velocity), 0);
            if (off >= pos && off < pos + kBlockSize) midi.addEvent (juce::MidiMessage::noteOff (1, note), off - pos);
            if (builtIn) { synth.process (block, midi); midi.clear(); }
        });
        auto said = describeSound (out, rate, 440.0 * std::pow (2.0, (note - 69) / 12.0), hold);
        auto* o = said.getDynamicObject();
        o->setProperty ("source", t.name + ": " + (builtIn ? juce::String ("the built-in synth") : t.instrument->plugin) + (chain.isEmpty() ? juce::String() : " through " + chain.joinIntoString (", ")));
        o->setProperty ("played", object ({ { "note", miditools::pitchName (note) }, { "velocity", (int) velocity }, { "hold_seconds", hold } }));
        return said;
    }

    juce::var measurePlugin (const juce::var& a, juce::String& error)
    {
        double level = -18.0;
        if (! number (a, "level_dbfs", -60.0, 0.0, level, error)) return {};
        std::vector<Spec> specs;
        juce::String preset;
        if (given (a, "track") == given (a, "plugin")) { error = "Give 'track' (with 'slot' for one plugin, without it for the whole chain), or 'plugin' for one that is not in the session."; return {}; }
        if (given (a, "plugin")) specs.push_back ({ a["plugin"].toString().trim(), {}, 1.0f });
        else
        {
            const bool master = a["track"].isString() && a["track"].toString().trim().equalsIgnoreCase ("master");
            const int track = master ? -1 : session.findTrack (a["track"], error);
            if (! master && track < 0) return {};
            const auto& chain = master ? session.masterChain : session.tracks[(size_t) track]->chain;
            int only = -1;
            if (given (a, "slot"))
            {
                const auto wanted = a["slot"].toString().trim();
                for (int i = 0; i < (int) chain.size() && only < 0; ++i)
                    if (wanted == juce::String (i) || (! wanted.containsOnly ("0123456789") && chain[(size_t) i]->plugin.startsWithIgnoreCase (wanted))) only = i;
                if (only < 0) { error = "No plugin '" + wanted + "' in that chain (it has " + juce::String ((int) chain.size()) + ")."; return {}; }
            }
            for (int i = 0; i < (int) chain.size(); ++i)
                if (only == i || (only < 0 && ! chain[(size_t) i]->bypass))
                    if (! specOf (*chain[(size_t) i], specs, error)) return {};
            if (specs.empty()) { error = "That chain has no plugin that is switched on."; return {}; }
        }
        Head head;
        const double rate = rateNow();
        head.bpm = session.tempo.bpmAtBeat (0.0);
        head.rate = rate;
        std::vector<Copy> copies;
        if (! makeCopies (specs, rate, head, copies, error)) return {};
        if (given (a, "preset"))
        {
            if (! given (a, "plugin")) { error = "'preset' goes with 'plugin'. A plugin in the session is measured as it is set: use load_preset first."; return {}; }
            auto& p = *copies[0].slot->instance;
            const auto wanted = a["preset"].toString().trim();
            int at = -1;
            juce::StringArray names;
            for (int i = 0; i < p.getNumPrograms(); ++i)
            {
                names.add (p.getProgramName (i));
                if (at < 0 && (names[i].equalsIgnoreCase (wanted) || wanted == juce::String (i))) at = i;
            }
            if (at < 0) { error = "No preset '" + wanted + "'. It has: " + names.joinIntoString (", ") + "."; return {}; }
            if (const auto why = session.catalog.presetProblem (specs[0].plugin, names[at]); why.isNotEmpty()) { error = why; return {}; }
            p.setCurrentProgram (at);
            preset = names[at];
        }
        if (copies[0].slot->instance->getTotalNumInputChannels() == 0) { error = specs[0].plugin + " is an instrument: put it on a MIDI track and use describe_sound."; return {}; }
        // a plugin may report a new latency once its settings have reached its engine
        Audio settle (2, kBlockSize);
        settle.clear();
        runThrough (copies, head, settle);
        rest (copies, rate);
        auto out = measureProcessor ({ [&] { rest (copies, rate); }, [&] (Audio& b) { runThrough (copies, head, b); }, rate, latencyOf (copies) }, level);
        juce::StringArray names;
        for (const auto& c : copies) names.add (c.slot->instance->getName() + (c.wet < 0.9999f ? " at " + num (100.0 * c.wet, 0) + " % wet" : juce::String()));
        auto* o = out.getDynamicObject();
        o->setProperty ("measured", names.joinIntoString (" > ") + (preset.isNotEmpty() ? " (preset " + preset + ")" : juce::String()));
        o->setProperty ("test_level_dbfs", level);
        return out;
    }

    juce::var compareAudio (const juce::var& a, juce::String& error)
    {
        Sound first, second;
        if (given (a, "snapshot") == given (a, "file_a")) { error = "Give 'file_a' (and 'file_b', or nothing for the session mix), or 'snapshot' to compare a snapshot with the session now."; return {}; }
        if (given (a, "file_a"))
        {
            juce::File fa, fb;
            if (given (a, "track")) { error = "'track' goes with 'snapshot'. To compare a track with a file, render it first."; return {}; }
            if (! filePath (a, "file_a", fa, error) || ! readSoundFile (fa, first.audio, first.rate, error)) return {};
            first.name = fa.getFileName();
            if (given (a, "file_b"))
            {
                if (! filePath (a, "file_b", fb, error) || ! readSoundFile (fb, second.audio, second.rate, error)) return {};
                second.name = fb.getFileName();
            }
            else if (! load (object ({}), second, error)) return {};
        }
        else
        {
            if (given (a, "file_b")) { error = "'file_b' goes with 'file_a'."; return {}; }
            store.syncFromDisk (session.projectFile);
            const int at = store.find (a["snapshot"].toString());
            if (at < 0) { error = "No snapshot called '" + a["snapshot"].toString() + "' (" + store.names() + "). Use a name from list_snapshots."; return {}; }
            const auto xml = store.all()[(size_t) at].xml;
            if (store.all()[(size_t) at].project != session.projectFile) { error = "That snapshot was taken in another project file, so its audio paths would point to the wrong folder."; return {}; }
            const auto what = given (a, "track") ? object ({ { "track", a["track"] } }) : object ({});
            if (! load (what, second, error)) return {};
            // the snapshot is put in place, rendered, and everything is put back, as a dry run does
            bool changed = false;
            if (! editor.runBatch ("Compare", [&] (juce::String& err)
                {
                    if (! session.restoreEditXml (*xml)) { err = "The snapshot could not be read."; return false; }
                    return load (what, first, err);
                }, true, changed, error)) return {};
            first.name = "snapshot '" + store.all()[(size_t) at].name + "'" + (given (a, "track") ? " (" + first.name + ")" : juce::String());
            second.name = "now" + (given (a, "track") ? " (" + second.name + ")" : juce::String());
        }
        auto out = compare (first.audio, first.rate, second.audio, second.rate);
        out.getDynamicObject()->setProperty ("a_is", first.name);
        out.getDynamicObject()->setProperty ("b_is", second.name);
        return out;
    }

    juce::var viewAudio (const juce::var& a, juce::String& error)
    {
        double start = 0.0, length = 0.0;
        if (! number (a, "start_seconds", 0.0, 7200.0, start, error) || ! number (a, "length_seconds", 0.05, 7200.0, length, error)) return {};
        Sound s;
        if (! load (a, s, error)) return {};
        const double total = (double) s.audio.getNumSamples() / s.rate;
        if (start >= total) { error = "The sound is only " + num (total) + " s long."; return {}; }
        length = length > 0.0 ? std::min (length, total - start) : total - start;
        std::vector<Mark> marks;
        if (! given (a, "file"))
        {
            const juce::ScopedLock sl (session.lock);
            for (const auto& m : session.markers) marks.push_back ({ (double) m.start / s.rate, m.name });
            if (marks.empty())   // bar numbers, as many as fit
            {
                int every = 1;
                const double bar = session.tempo.sampleAtBar (2) / s.rate;
                while (length / (bar * every) > 24.0) every *= 2;
                for (int b = 1; session.tempo.sampleAtBar (b) / s.rate < start + length && b <= limits::kListenBars; b += every)
                    marks.push_back ({ session.tempo.sampleAtBar (b) / s.rate, (marks.empty() ? "bar " : "") + juce::String (b) });
            }
        }
        const auto image = drawSound (s.audio, s.rate, start, length, s.name + ", " + num (start) + " to " + num (start + length) + " s", marks);
        juce::MemoryOutputStream png;
        juce::PNGImageFormat format;
        if (! format.writeImageToStream (image, png)) { error = "The picture could not be made."; return {}; }
        return object ({ { "source", s.name }, { "start_seconds", r2 (start) }, { "length_seconds", r2 (length) }, { "width", image.getWidth() }, { "height", image.getHeight() },
                         { "how_to_read", "Top: the waveform. Below: time runs right, pitch runs up (30 Hz to 20 kHz, each octave the same height), brighter is louder. "
                                          "Horizontal lines are held notes and their overtones, vertical lines are drum hits and attacks, a haze after them is reverb. Green lines are bars or markers." },
                         { kImageProperty, juce::Base64::toBase64 (png.getData(), png.getDataSize()) } });
    }

    // What is common to the tools that place things in time: a time of the sound as the reader counts it. For a session that is its bars.
    juce::String placeName (double seconds, bool inBars) const
    {
        if (! inBars) return num (seconds) + " s";
        const auto at = session.tempo.barBeatAt (seconds * session.sampleRate + 0.5);
        return "bar " + juce::String (at.bar) + (at.beat > 1 ? "." + juce::String (at.beat) : juce::String());
    }

    // The markers as sections, clipped to [from, to) and counted from `from`; none when there are fewer than two.
    std::vector<Span> sectionsOf (double from, double to) const
    {
        std::vector<Span> out;
        if (session.markers.size() < 2) return out;
        auto markers = session.markers;
        std::sort (markers.begin(), markers.end(), [] (const Marker& x, const Marker& y) { return x.start < y.start; });
        const auto add = [&] (double start, double end, const juce::String& name)
        {
            if (std::min (end, to) - std::max (start, from) > 0.2) out.push_back ({ std::max (start, from) - from, std::min (end, to) - from, name });
        };
        add (0.0, (double) markers.front().start / session.sampleRate, "(before the first marker)");
        for (size_t i = 0; i < markers.size(); ++i)
            add ((double) markers[i].start / session.sampleRate, i + 1 < markers.size() ? (double) markers[i + 1].start / session.sampleRate : 1e12, markers[i].name);
        return out;
    }

    // The plugins of a track, a bus or the master, each as the song goes through it.
    juce::var describeChain (const juce::var& a, juce::String& error)
    {
        Range range;
        if (! range.read (a, error)) return {};
        const bool master = ! given (a, "track") || (a["track"].isString() && a["track"].toString().trim().equalsIgnoreCase ("master"));
        const int track = master ? -1 : session.findTrack (a["track"], error);
        if (! master && track < 0) return {};
        const juce::ScopedLock sl (session.lock);   // recursive: the render takes it again, and no block may play while the taps are set
        auto& chain = master ? session.masterChain : session.tracks[(size_t) track]->chain;
        const juce::String owner = master ? juce::String ("The master") : session.tracks[(size_t) track]->name;
        if (chain.empty()) { error = owner + " has no plugins."; return {}; }
        if (! master && session.tracks[(size_t) track]->frozen) { error = owner + " is frozen, so its plugins do not run. Unfreeze it first."; return {}; }
        const auto from = (juce::int64) std::llround (range.start * session.sampleRate), length = session.length();
        const auto to = range.length > 0.0 ? juce::jmin (length, from + (juce::int64) std::llround (range.length * session.sampleRate)) : length;
        if (to - from < (juce::int64) (0.9 * limits::kShortestRange * session.sampleRate)) { error = "The song is " + num ((double) length / juce::jmax (1.0, session.sampleRate)) + " s long: 'start_seconds' leaves nothing to measure."; return {}; }
        struct Taps   // taken off on every way out
        {
            std::vector<std::pair<Slot*, std::unique_ptr<SlotHearing>>> all;
            ~Taps() { for (auto& t : all) t.first->tap = nullptr; }
        } taps;
        const auto latencies = [&] (const Slot* slot)
        {
            int before = 0;
            if (! master) before = session.inputLatencyLocked (track) + (session.tracks[(size_t) track]->instrument != nullptr ? session.tracks[(size_t) track]->instrument->latency() : 0);
            for (auto& s : chain)
            {
                before += s->audioDelay.delay();   // what it waits for a key (0 without one)
                if (s.get() == slot) break;
                if (! s->bypass && s->instance != nullptr) before += s->latency();
            }
            return std::pair<int, int> { before, slot->latency() };
        };
        for (auto& s : chain)
        {
            if (s->bypass || s->instance == nullptr) continue;
            taps.all.push_back ({ s.get(), std::make_unique<SlotHearing> (session.sampleRate, from, to, [&latencies, slot = s.get()] { return latencies (slot); }) });
            s->tap = taps.all.back().second.get();
        }
        if (taps.all.empty()) { error = owner + " has no plugin that is switched on and installed."; return {}; }
        Audio mix;
        double rate = 0.0;
        if (! render (false, true, {}, mix, rate, error)) return {};
        for (auto& t : taps.all) t.second->finish();
        if (taps.all.front().second->frames.empty()) { error = owner + " is not heard: it is muted, or others are soloed."; return {}; }
        juce::Array<juce::var> plugins;
        juce::StringArray words;
        for (size_t i = 0, next = 0; i < chain.size(); ++i)
        {
            const auto& s = *chain[i];
            juce::var one;
            if (next < taps.all.size() && taps.all[next].first == &s) one = describeSlot (s.plugin, *taps.all[next++].second, [&] (double t) { return placeName (t, true); });
            else one = object ({ { "plugin", s.plugin }, { "in_words", s.plugin + (s.bypass ? ": bypassed." : ": not installed, so it does nothing.") } });
            one.getDynamicObject()->setProperty ("slot", (int) i);
            words.add (one["in_words"].toString());
            plugins.add (one);
        }
        return object ({ { "chain_of", owner }, { "in_words", words.joinIntoString (" ") }, { "seconds", juce::Array<juce::var> { r2 ((double) from / session.sampleRate), r2 ((double) to / session.sampleRate) } }, { "plugins", plugins } });
    }

    juce::var describeBalance (const juce::var& a, juce::String& error)
    {
        Range range;
        if (! range.read (a, error)) return {};
        std::vector<juce::String> names;
        std::vector<bool> bus;
        {
            const juce::ScopedLock sl (session.lock);
            for (const auto& t : session.tracks) { names.push_back (t->name); bus.push_back (t->isBus()); }
        }
        std::vector<bool> heard (names.size(), false);
        std::unique_ptr<MixGrid> grid;
        std::vector<MixTrack> tracks;
        juce::String problem;
        Audio none;
        double rate = 0.0;
        if (! render (true, false, [&] (int i, const Audio& stem)
            {
                if (! juce::isPositiveAndBelow (i, (int) names.size()) || problem.isNotEmpty()) return;
                heard[(size_t) i] = true;
                if (bus[(size_t) i]) return;   // a bus is its tracks again
                Audio part;
                part.makeCopyOf (stem);
                if (! range.cut (part, session.sampleRate, problem)) return;
                if (grid == nullptr) grid = std::make_unique<MixGrid> (session.sampleRate, part.getNumSamples());
                tracks.push_back (readTrack (names[(size_t) i], part, *grid));
            }, none, rate, error)) return {};
        if (problem.isNotEmpty()) { error = problem; return {}; }
        if (tracks.empty()) { error = "No track is heard: all are muted, empty or not soloed."; return {}; }
        juce::var out;
        {
            const juce::ScopedLock sl (session.lock);
            const double end = range.start + (double) grid->samples / grid->rate;
            const double bar = juce::jlimit (0.5, 10.0, (session.tempo.sampleAtBar (2) - session.tempo.sampleAtBar (1)) / session.sampleRate);
            out = describeMix (tracks, *grid, sectionsOf (range.start, end), [&] (double s) { return placeName (range.start + s, true).upToFirstOccurrenceOf (".", false, false); }, bar);
        }
        juce::StringArray silent, buses;
        for (size_t i = 0; i < names.size(); ++i) { if (! heard[i]) silent.add (names[i]); else if (bus[i]) buses.add (names[i]); }
        auto* o = out.getDynamicObject();
        if (range.given) o->setProperty ("seconds", juce::Array<juce::var> { r2 (range.start), r2 (range.start + (double) grid->samples / grid->rate) });
        if (! silent.isEmpty()) o->setProperty ("not_heard_muted_or_not_soloed", list (silent));
        if (! buses.isEmpty()) o->setProperty ("buses_left_out", list (buses)), o->setProperty ("about_the_buses", "A track is heard as it leaves for its bus: what the bus's plugins and fader do to it is not in these numbers, nor is a reverb that returns on a bus. describe_chain reads a bus.");
        return out;
    }

    juce::var measureOverTime (const juce::var& a, juce::String& error)
    {
        Range range;
        double everySeconds = 0.0, everyBars = 1.0;
        if (! range.read (a, error) || ! number (a, "every_seconds", 0.1, 600.0, everySeconds, error) || ! number (a, "every_bars", 1.0, 64.0, everyBars, error)) return {};
        if (given (a, "every_seconds") && given (a, "every_bars")) { error = "Give 'every_seconds' or 'every_bars', not both."; return {}; }
        const bool file = given (a, "file");
        if (file && given (a, "every_bars")) { error = "'every_bars' needs the session's tempo. For a file give 'every_seconds'."; return {}; }
        if (std::abs (everyBars - std::round (everyBars)) > 1e-9) { error = "'every_bars' must be a whole number."; return {}; }
        Sound s;
        if (! load (a, s, error) || ! range.cut (s.audio, s.rate, error)) return {};
        const juce::int64 n = s.audio.getNumSamples(), from = (juce::int64) (range.start * s.rate);
        const bool inBars = ! file && everySeconds <= 0.0;
        if (file && everySeconds <= 0.0) everySeconds = 2.0;
        std::vector<juce::int64> edges;
        int step = std::max (1, (int) everyBars), widened = 0;
        for (;; ++widened)   // too many rows help nobody: the steps are made wider, and that is said
        {
            edges = { 0 };
            if (inBars)
            {
                const juce::ScopedLock sl (session.lock);
                int bar = session.tempo.barBeatAt ((double) from + 0.5).bar;
                while (edges.back() < n && (int) edges.size() <= limits::kTimeRows + 1)
                    if (const auto e = (juce::int64) std::llround (session.tempo.sampleAtBar (bar += step)) - from; e > edges.back()) edges.push_back (std::min (n, e));
            }
            else
                for (double at = everySeconds; edges.back() < n && (int) edges.size() <= limits::kTimeRows + 1; at += everySeconds)
                    edges.push_back (std::min (n, (juce::int64) std::llround (at * s.rate)));
            if ((int) edges.size() - 1 <= limits::kTimeRows) break;
            step *= 2;
            everySeconds *= 2.0;
        }
        // a sliver at the end is no step of its own
        if (edges.size() > 2 && edges.back() - edges[edges.size() - 2] < (juce::int64) (0.05 * s.rate)) edges.erase (edges.end() - 2);
        const juce::ScopedLock sl (session.lock);
        auto out = overTime (s.audio, s.rate, edges, [&] (juce::int64 at) { return placeName ((double) (at + from) / s.rate, ! file); });
        if (from > 0)   // the times are those of the whole sound
        {
            for (auto& row : *out["rows"].getArray()) row.getArray()->set (0, r2 ((double) row[0] + range.start));
            for (auto& peak : *out["moments"]["highest_true_peaks"].getArray()) peak.getDynamicObject()->setProperty ("seconds", r2 ((double) peak["seconds"] + range.start));
        }
        auto* o = out.getDynamicObject();
        o->setProperty ("source", s.name);
        o->setProperty ("step", inBars ? juce::String (step) + (step == 1 ? " bar" : " bars") : num (everySeconds, 2) + " s");
        if (widened > 0) o->setProperty ("widened", "The steps asked for made more than " + juce::String (limits::kTimeRows) + " rows, so they were made wider. Give a range for finer ones.");
        return out;
    }

    juce::var describeTiming (const juce::var& a, juce::String& error)
    {
        Range range;
        if (! range.read (a, error)) return {};
        const auto inRange = [&] (double seconds) { return seconds >= range.start - 1e-6 && (range.length <= 0.0 || seconds < range.start + range.length); };
        const auto keep = [&] (std::vector<Hit>& hits)
        {
            hits.erase (std::remove_if (hits.begin(), hits.end(), [&] (const Hit& h) { return ! inRange (h.seconds); }), hits.end());
        };
        std::vector<Part> parts;
        if (given (a, "file"))
        {
            if (given (a, "tracks")) { error = "Give either 'file' or 'tracks', not both."; return {}; }
            Sound s;
            if (! load (a, s, error)) return {};
            TempoMap tempo;
            juce::var tempoSaid;
            juce::int64 origin = 0;
            if (! fileGrid (a, s, tempo, tempoSaid, origin, error)) return {};
            Part part { s.name, false, hitsOf (s.audio, s.rate, tempo, 0) };
            keep (part.hits);
            if (part.hits.size() < 4) { error = "Fewer than four attacks were found, too few to speak of a rhythm."; return {}; }
            const bool known = given (a, "bpm");
            const auto fit = fitGrid (part.hits, tempo.points[0].bpm, known ? 0.0 : 0.01);
            tempo.points[0].bpm = fit.bpm;
            for (auto& h : part.hits) h.beat = tempo.samplesToBeats ((h.seconds - fit.startSeconds) * s.rate);
            parts.push_back (std::move (part));
            auto out = describeRhythm (parts, tempo);
            auto* o = out.getDynamicObject();
            o->setProperty ("tempo", object ({ { "bpm", r2 (fit.bpm) }, { "from", known ? "given" : "fitted to the attacks" }, { "fit", r2 (fit.fit) }, { "grid_starts_at_seconds", r2 (fit.startSeconds) } }));
            o->setProperty ("beware", "The grid was laid through the attacks of this file, so a file that is late as a whole reads as on time, and the bar is counted from its first attack.");
            return out;
        }
        if (given (a, "bpm") || given (a, "beats_per_bar")) { error = "'bpm' and 'beats_per_bar' go with 'file': the session has its own tempo."; return {}; }
        std::vector<int> wanted;
        if (given (a, "tracks"))
        {
            const auto* arr = a["tracks"].getArray();
            if (arr == nullptr || arr->isEmpty()) { error = "'tracks' must be a list of track numbers or names."; return {}; }
            for (const auto& t : *arr)
            {
                const int i = session.findTrack (t, error);
                if (i < 0) return {};
                wanted.push_back (i);
            }
        }
        TempoMap tempo;
        std::vector<Part> all;
        std::vector<bool> fromSound, skip;
        juce::StringArray silent;
        {
            const juce::ScopedLock sl (session.lock);
            tempo = session.tempo;
            for (int i = 0; i < (int) session.tracks.size(); ++i)
            {
                const auto& t = *session.tracks[(size_t) i];
                Part part { t.name, t.isMidi, {} };
                const bool no = t.isBus() || (wanted.empty() ? ! session.audible (t) : std::find (wanted.begin(), wanted.end(), i) == wanted.end());
                if (t.isMidi && ! no)
                {
                    for (const auto& mc : t.midiClips)
                    {
                        if (mc.mute) continue;
                        const double at = tempo.samplesToBeats ((double) mc.start), end = tempo.samplesToBeats ((double) mc.end());
                        for (const auto& note : mc.notes)
                            if (const double beat = at + note.startBeat; beat < end)
                                part.hits.push_back ({ beat, tempo.beatsToSamples (beat) / tempo.sampleRate, (double) note.velocity });
                    }
                    std::sort (part.hits.begin(), part.hits.end(), [] (const Hit& x, const Hit& y) { return x.beat < y.beat; });
                    std::vector<Hit> one;   // the notes of a chord are one attack, as loud as its loudest
                    for (const auto& h : part.hits)
                        if (! one.empty() && h.seconds - one.back().seconds < 0.015) one.back().strength = std::max (one.back().strength, h.strength);
                        else one.push_back (h);
                    part.hits = std::move (one);
                }
                if (no && ! t.isBus() && wanted.empty()) silent.add (t.name);
                fromSound.push_back (! no && ! t.isMidi);
                skip.push_back (no);
                all.push_back (std::move (part));
            }
        }
        if (std::find (fromSound.begin(), fromSound.end(), true) != fromSound.end())
        {
            Audio none;
            double rate = 0.0;
            std::vector<bool> heard (all.size(), false);
            if (! render (true, false, [&] (int i, const Audio& stem)
                {
                    if (! juce::isPositiveAndBelow (i, (int) all.size()) || ! fromSound[(size_t) i]) return;
                    heard[(size_t) i] = true;
                    all[(size_t) i].hits = hitsOf (stem, session.sampleRate, tempo, 0);
                }, none, rate, error)) return {};
            for (size_t i = 0; i < all.size(); ++i) if (fromSound[i] && ! heard[i]) { skip[i] = true; silent.add (all[i].name); }
        }
        for (size_t i = 0; i < all.size(); ++i)
            if (! skip[i]) { keep (all[i].hits); parts.push_back (std::move (all[i])); }
        if (parts.empty()) { error = "No track is heard: all are muted, empty or not soloed."; return {}; }
        auto out = describeRhythm (parts, tempo);
        out.getDynamicObject()->setProperty ("tempo", juce::String (tempo.describe()));
        if (! silent.isEmpty()) out.getDynamicObject()->setProperty ("not_heard_muted_or_not_soloed", list (silent));
        return out;
    }
};
} // namespace olympus::listen
