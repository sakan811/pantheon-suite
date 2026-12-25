// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Analyze.h"
#include "ExportProfiles.h"
#include "Resample.h"
#include "Session.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <juce_audio_formats/juce_audio_formats.h>
#include <vector>

// Export you can name and measure (roadmap P6, slice 1). The mix is rendered once by `Session::renderStems` as 32-bit float (so the render
// path is untouched and its parity tests stay), then cut into ranges, set to a target level, quantised (with dither only when asked) and
// written; each file is measured again from the bytes on disk, so the numbers an agent quotes are those of the file it was given.
// Nothing is written into the folder until every file is made: a refusal, an error or a cancel leaves the folder as it was.
namespace olympus::exportmix
{
enum class Normalise { None, Loudness, TruePeak };

// A profile is a name for a set of choices; every one of them can be overridden by the call.
struct Profile
{
    juce::String name;
    juce::String about;
    int bits = 24;
    bool dither = false;
    Normalise normalise = Normalise::None;
    double target = 0.0;       // LUFS for Loudness, dBTP for TruePeak
    double ceilingDb = -1.0;   // the true-peak ceiling a loudness target may not pass
};

inline const std::vector<Profile>& profiles()
{
    static const std::vector<Profile> list {
        { "float", "32-bit float, the render as it is: cannot clip, for editing later", 32, false, Normalise::None, 0.0, -1.0 },
        { "master_24", "24-bit, no dither, no level change: a master to hand on", 24, false, Normalise::None, 0.0, -1.0 },
        { "cd_16", "16-bit with dither, no level change: the format of a disc", 16, true, Normalise::None, 0.0, -1.0 },
        { "streaming", "24-bit, set to -14 LUFS integrated with a true-peak ceiling of -1 dBTP", 24, false, Normalise::Loudness, -14.0, -1.0 },
    };
    return list;
}

inline const Profile* findProfile (const juce::String& name)
{
    for (const auto& p : profiles())
        if (p.name == name)
            return &p;
    return nullptr;
}

inline juce::String profileNames()
{
    juce::StringArray names;
    for (const auto& p : profiles())
        names.add (p.name);
    return names.joinIntoString (", ");
}

// What the caller asked for. Anything left unset (-1, false) comes from the profile.
struct Options
{
    juce::File folder;
    juce::String profile = "master_24";
    int bits = 0;                        // 0: the profile's
    int dither = -1;                     // -1: the profile's, 0 off, 1 on
    int normalise = -1;                  // -1: the profile's, otherwise a Normalise value
    double target = 0.0;                 // with `normalise`
    bool ceilingSet = false;
    double ceilingDb = -1.0;
    double tailSeconds = 0.0;
    juce::String format = "wav";         // "wav", "flac" or "aiff"
    int channels = 2;                    // 2 (stereo, as the session) or 1 (mono: left and right averaged)
    struct Range { juce::String name; double startSeconds = 0.0, endSeconds = 0.0; };
    std::vector<Range> ranges;           // none: the whole mix, as mix.wav
    int sampleRate = 0;                  // 0: the session's, otherwise one of kExportRates
    bool stems = false;                  // also every audible track's stem, whole, in "stems": no master gain and no level target
    juce::String savedName;              // the saved profile the choices came from (applySaved), for the answer
    bool dryRun = false;
};

// What is written, from one range: the file, its place in the mix and the numbers measured on it.
struct Item
{
    juce::String name, file;
    juce::int64 startSample = 0, endSample = 0;
    double startSeconds = 0.0, endSeconds = 0.0;
    double gainDb = 0.0;
    bool limitedByCeiling = false;       // the target would have passed the ceiling, so the gain stopped at it
    bool overwrites = false;
    bool stem = false;                   // a track's stem, in the folder "stems"
    analyze::detail::LoudnessAndPeaks measured;
};

struct Result
{
    Profile used;                        // the profile after the call's overrides
    juce::String profileName;
    std::vector<Item> items;
    double sampleRate = 0.0;
    double seconds = 0.0;
    bool dryRun = false;
    bool stopped = false;
    juce::String format = "wav";
    int channels = 2;
};

inline const char* normaliseName (Normalise n)
{
    return n == Normalise::Loudness ? "lufs" : n == Normalise::TruePeak ? "true_peak_db" : "none";
}

inline juce::var toVar (const Result& r)
{
    const auto number = [] (double v) { return juce::var (std::isfinite (v) ? v : -200.0); };
    auto* root = new juce::DynamicObject();
    auto* prof = new juce::DynamicObject();
    prof->setProperty ("profile", r.profileName);
    prof->setProperty ("bits", r.used.bits);
    prof->setProperty ("dither", r.used.dither);
    prof->setProperty ("normalise", normaliseName (r.used.normalise));
    if (r.used.normalise != Normalise::None)
    {
        prof->setProperty ("target", r.used.target);
        prof->setProperty ("ceiling_dbtp", r.used.ceilingDb);
    }
    root->setProperty ("settings", juce::var (prof));
    prof->setProperty ("format", r.format);
    prof->setProperty ("channels", r.channels);
    root->setProperty ("dry_run", r.dryRun);
    root->setProperty ("sample_rate_hz", r.sampleRate);
    root->setProperty ("seconds", r.seconds);
    root->setProperty ("stopped", r.stopped);
    juce::Array<juce::var> list;
    for (const auto& it : r.items)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("name", it.name);
        o->setProperty ("file", it.file);
        if (it.stem) o->setProperty ("stem", true);
        o->setProperty ("start_seconds", it.startSeconds);
        o->setProperty ("end_seconds", it.endSeconds);
        o->setProperty ("start_samples", (juce::int64) it.startSample);
        o->setProperty ("end_samples", (juce::int64) it.endSample);
        o->setProperty ("overwrites_existing_file", it.overwrites);
        if (! r.dryRun)
        {
            o->setProperty ("gain_db", number (it.gainDb));
            o->setProperty ("limited_by_ceiling", it.limitedByCeiling);
            auto* an = new juce::DynamicObject();
            an->setProperty ("integrated_lufs", number (it.measured.integratedLufs));
            an->setProperty ("short_term_max_lufs", number (it.measured.shortTermMaxLufs));
            an->setProperty ("loudness_range_lu", number (it.measured.lraLu));
            an->setProperty ("true_peak_dbtp", number (it.measured.truePeakDb));
            an->setProperty ("sample_peak_db", number (it.measured.samplePeakDb));
            an->setProperty ("clipped_samples", (juce::int64) it.measured.clippedSamples);
            an->setProperty ("rms_db", number (it.measured.rmsDb));
            o->setProperty ("analysis", juce::var (an));
        }
        list.add (juce::var (o));
    }
    root->setProperty ("files", juce::var (list));
    return juce::var (root);
}

namespace detail
{
// A small, fixed generator: the same file twice gives the same bytes. Two draws make the dither triangular.
struct Xorshift
{
    explicit Xorshift (juce::uint32 seed) : s (seed != 0 ? seed : 1u) {}
    float next01() noexcept
    {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return (float) (s >> 8) * (1.0f / 16777216.0f);
    }
    juce::uint32 s;
};

inline bool readFloatWav (const juce::File& f, juce::AudioBuffer<float>& out, double& rate, juce::String& error)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (f));
    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->numChannels < 1)
    {
        error = "Cannot read back " + f.getFullPathName();
        return false;
    }
    rate = reader->sampleRate;
    if (reader->lengthInSamples >= (juce::int64) std::numeric_limits<int>::max())
    {
        error = f.getFullPathName() + " is too long to hold in memory.";
        return false;
    }
    const int n = (int) reader->lengthInSamples;
    out.setSize (2, n);
    out.clear();
    if (! reader->read (&out, 0, n, 0, true, true))
    {
        error = "Cannot read back " + f.getFullPathName();
        return false;
    }
    return true;
}

// Rounds to the grid of `bits` with triangular dither of one step (peak to peak two): the quantisation error no longer follows the signal.
inline void quantiseWithDither (juce::AudioBuffer<float>& b, int bits, juce::uint32 seed)
{
    const float steps = (float) (1 << (bits - 1));
    const float top = (steps - 1.0f) / steps;
    for (int ch = 0; ch < b.getNumChannels(); ++ch)
    {
        Xorshift rng (seed + (juce::uint32) ch * 2654435761u);
        float* p = b.getWritePointer (ch);
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const float tpdf = rng.next01() + rng.next01() - 1.0f;
            const float q = std::floor (p[i] * steps + tpdf + 0.5f) / steps;
            p[i] = juce::jlimit (-1.0f, top, q);
        }
    }
}

// The file extension of a format name (lower case): wav, flac or aiff; empty when it is none of them.
inline juce::String extensionOf (const juce::String& format)
{
    return (format == "wav" || format == "flac" || format == "aiff") ? format : juce::String();
}

inline bool writeAudio (const juce::File& f, const juce::AudioBuffer<float>& b, double rate, int bits, const juce::String& format, juce::String& error)
{
    f.deleteFile();
    std::unique_ptr<juce::OutputStream> stream (f.createOutputStream());
    if (stream == nullptr) { error = "Cannot write " + f.getFullPathName(); return false; }
    juce::WavAudioFormat wav;
    juce::FlacAudioFormat flac;
    juce::AiffAudioFormat aiff;
    juce::AudioFormat& fmt = format == "flac" ? static_cast<juce::AudioFormat&> (flac) : format == "aiff" ? static_cast<juce::AudioFormat&> (aiff) : static_cast<juce::AudioFormat&> (wav);
    auto writer = fmt.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (rate).withNumChannels (b.getNumChannels()).withBitsPerSample (bits));
    if (writer == nullptr) { error = "Cannot create a " + format.toUpperCase() + " writer for " + f.getFileName(); return false; }
    if (! writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples()))
    {
        writer.reset();
        f.deleteFile();
        error = "Writing " + f.getFileName() + " failed (disk full?).";
        return false;
    }
    return true;
}
} // namespace detail

// A marker's name as the file name of its section: no path characters, no leading dot, at most 60 characters, and unique among `taken` (compared
// without case, as run() compares the names). A blank name is "Section N".
inline juce::String sectionName (const juce::String& marker, int number, const juce::StringArray& taken)
{
    auto base = juce::File::createLegalFileName (marker.trim().replaceCharacters ("/\\", "__").substring (0, 60))
                    .trimCharactersAtStart (". ").trimCharactersAtEnd (" ");
    if (base.isEmpty())
        base = "Section " + juce::String (number);
    auto name = base;
    for (int k = 2; taken.contains (name, true); ++k)
        name = base + " " + juce::String (k);
    return name;
}

// The ranges of the Export dialog's Range choice: "loop" is the loop; "markers" is each marker's section, from the marker to the next one, the last
// to the end of the audio. The ranges go to `out` (cleared first). False, with the reason, when there is nothing to write: the loop is off or empty,
// there are no markers, or no section has audio. Nothing in the session changes.
inline bool rangesFor (Session& session, const juce::String& choice, std::vector<Options::Range>& out, juce::String& error)
{
    out.clear();
    const juce::ScopedLock sl (session.lock);
    const double rate = session.sampleRate;
    if (rate <= 0.0) { error = "Nothing to export: no audio has been added."; return false; }
    if (choice == "loop")
    {
        if (! session.loopOn || session.loopEnd <= session.loopStart)
        {
            error = "The loop is off or empty: turn the loop on and set its end, or export the whole mix.";
            return false;
        }
        out.push_back ({ "loop", (double) session.loopStart / rate, (double) session.loopEnd / rate });
        return true;
    }
    if (session.markers.empty())
    {
        error = "There are no markers: add some, or export the whole mix.";
        return false;
    }
    const auto end = session.endOfAudio();
    juce::StringArray names;
    for (size_t i = 0; i < session.markers.size(); ++i)
    {
        const auto start = session.markers[i].start;
        const auto stop = juce::jmin (end, i + 1 < session.markers.size() ? session.markers[i + 1].start : end); // a section does not run past the audio
        if (stop <= start)
            continue;   // a marker on the next one, or past the audio, has no section of its own
        const auto name = sectionName (session.markers[i].name, (int) i + 1, names);
        names.add (name);
        out.push_back ({ name, (double) start / rate, (double) stop / rate });
    }
    if (out.empty())
    {
        error = "No marker has audio after it: move a marker into the audio, or export the whole mix.";
        return false;
    }
    if ((int) out.size() > limits::kExportRanges)
    {
        error = "At most 64 sections in one export; move some markers, or export the whole mix.";
        out.clear();
        return false;
    }
    return true;
}

// The profile with the call's overrides, or false and the reason when they do not go together.
inline bool settle (const Options& in, Profile& p, juce::String& error)
{
    const Profile* base = findProfile (in.profile);
    if (base == nullptr)
    {
        error = "Unknown profile '" + in.profile + "'. Profiles: " + profileNames() + ".";
        return false;
    }
    p = *base;
    if (in.bits != 0) p.bits = in.bits;
    if (in.dither >= 0) p.dither = in.dither == 1;
    if (in.normalise >= 0)
    {
        p.normalise = (Normalise) in.normalise;
        p.target = in.target;
    }
    if (in.ceilingSet) p.ceilingDb = in.ceilingDb;
    if (p.bits != 16 && p.bits != 24 && p.bits != 32)
    {
        error = "'bits' must be 16, 24 or 32.";
        return false;
    }
    if (detail::extensionOf (in.format).isEmpty())
    {
        error = "'format' must be \"wav\", \"flac\" or \"aiff\" (got '" + in.format + "').";
        return false;
    }
    if (in.format != "wav" && p.bits == 32)
    {
        error = juce::String (in.format == "flac" ? "FLAC" : "AIFF") + " holds 16 or 24 bits, not 32-bit float. Set bits to 16 or 24 (or use format wav for float).";
        return false;
    }
    if (in.channels != 1 && in.channels != 2)
    {
        error = "'channels' must be 2 (stereo) or 1 (mono).";
        return false;
    }
    if (p.dither && p.bits == 32)
    {
        error = "Dither is for 16 or 24 bits; a 32-bit float file has no step to hide. Set bits to 16 or 24, or dither to false.";
        return false;
    }
    if (p.normalise == Normalise::Loudness && (p.target < -60.0 || p.target > 0.0))
    {
        error = "The loudness target must be between -60 and 0 LUFS.";
        return false;
    }
    if (p.normalise == Normalise::TruePeak && (p.target < -60.0 || p.target > 0.0))
    {
        error = "The true-peak target must be between -60 and 0 dBTP.";
        return false;
    }
    if (! (p.ceilingDb >= -60.0 && p.ceilingDb <= 0.0))
    {
        error = "'ceiling_db' must be between -60 and 0 (dBTP).";
        return false;
    }
    if (! isExportRate (in.sampleRate))
    {
        error = "'sample_rate' must be 44100, 48000, 88200, 96000, 176400 or 192000 (leave it out for the session's).";
        return false;
    }
    return true;
}

// The choices of a saved profile as an export's options; what the caller sets after it overrides it.
inline void applySaved (const SavedExportProfile& s, Options& o)
{
    o.profile = "float";   // the one that adds nothing of its own
    o.savedName = s.name;
    o.bits = s.bits;
    o.dither = s.dither ? 1 : 0;
    o.normalise = s.normalise;
    o.target = s.target;
    o.ceilingSet = true;
    o.ceilingDb = s.ceilingDb;
    o.format = s.format;
    o.channels = s.mono ? 1 : 2;
    o.sampleRate = s.sampleRate;
    o.stems = s.stems;
}

// The other way: what an export with these options would do, to keep under `name`. False when the options do not go together.
inline bool toSaved (const juce::String& name, const Options& o, SavedExportProfile& s, juce::String& error)
{
    Profile p;
    if (! settle (o, p, error)) return false;
    s.name = name.trim();
    if (s.name.isEmpty() || s.name.length() > kMaxExportProfileName) { error = "A profile's name has 1 to " + juce::String (kMaxExportProfileName) + " characters."; return false; }
    if (findProfile (s.name.toLowerCase()) != nullptr || s.name.equalsIgnoreCase ("plain")) { error = "'" + s.name + "' is a profile Olympus has already: give another name."; return false; }
    s.bits = p.bits;
    s.dither = p.dither;
    s.normalise = (int) p.normalise;
    s.target = p.target;
    s.ceilingDb = p.ceilingDb;
    s.format = o.format;
    s.mono = o.channels == 1;
    s.sampleRate = o.sampleRate;
    s.stems = o.stems;
    return true;
}

// Keeps `s` in the list, over the one of that name. False, with the reason, when the list is full.
inline bool keepSaved (std::vector<SavedExportProfile>& list, const SavedExportProfile& s, juce::String& error)
{
    for (auto& p : list)
        if (p.name.equalsIgnoreCase (s.name)) { p = s; return true; }
    if ((int) list.size() >= kMaxExportProfiles) { error = "There are " + juce::String (kMaxExportProfiles) + " saved profiles: delete one first."; return false; }
    list.push_back (s);
    return true;
}

// Plans and, unless `dryRun`, writes the export. Returns false with a reason that says what would work. `progress` gets 0..1 and returns
// false to stop; a stop leaves the folder untouched and sets `result.stopped`.
inline bool run (Session& session, const Options& in, Result& result, juce::String& error, const std::function<bool (float)>& progress = {})
{
    Profile p;
    if (! settle (in, p, error))
        return false;
    if ((int) in.ranges.size() > limits::kExportRanges)
    {
        error = "At most 64 ranges in one export; split the list across two calls.";
        return false;
    }

    double rate = 0.0;
    juce::int64 total = 0;
    juce::StringArray stemNames;
    {
        const juce::ScopedLock sl (session.lock);
        if (session.tracks.empty()) { error = "There are no tracks."; return false; }
        rate = session.sampleRate;
        if (rate <= 0.0) { error = "Nothing to export: no audio has been added."; return false; }
        const double tail = std::isfinite (in.tailSeconds) ? juce::jlimit (0.0, limits::kTailSeconds, in.tailSeconds) : 0.0;
        total = session.length() + (juce::int64) std::llround (tail * rate);
        if (in.stems) stemNames = session.stemNamesLocked();
    }
    // from here on every position is a sample of the files; the render itself runs at the session's rate
    const double sessionRate = rate;
    if (in.sampleRate != 0)
    {
        rate = (double) in.sampleRate;
        total = (juce::int64) std::llround ((double) total * rate / sessionRate);
    }
    const bool convertRate = std::abs (rate - sessionRate) >= 0.5;
    const double mostSamples = (double) (std::numeric_limits<int>::max() / 2);
    if ((double) total <= rate * 3600.0 * limits::kExportHours && (double) total >= mostSamples)
    {
        error = "The mix is too long for " + juce::String (rate / 1000.0, 1) + " kHz (" + juce::String ((double) total / rate / 60.0, 1) + " min): an export holds at most "
                + juce::String ((int) (mostSamples / rate / 60.0)) + " min at that rate. Choose a lower sample rate, or split the session.";
        return false;
    }
    if ((double) total > rate * 3600.0 * limits::kExportHours)
    {
        error = "The mix is longer than two hours (" + juce::String ((double) total / rate / 60.0, 1) + " min), which an export holds in memory at most. "
                "Split the session into parts under two hours, or use render_stems, which writes the whole mix to disk without holding it.";
        return false;
    }
    if (total <= 0) { error = "Nothing to export: the session has no length."; return false; }

    // the ranges, checked against the length before anything is rendered
    result = {};
    result.used = p;
    result.profileName = in.savedName.isNotEmpty() ? in.savedName : in.profile;
    result.format = in.format;
    result.channels = in.channels;
    result.sampleRate = rate;
    result.seconds = (double) total / rate;
    result.dryRun = in.dryRun;
    juce::StringArray seen;
    const auto addItem = [&] (const juce::String& name, juce::int64 a, juce::int64 b)
    {
        const auto fileName = name + "." + in.format;
        Item it;
        it.name = name;
        it.startSample = a;
        it.endSample = b;
        it.startSeconds = (double) a / rate;
        it.endSeconds = (double) b / rate;
        it.file = in.folder.getChildFile (fileName).getFullPathName();
        it.overwrites = in.folder.getChildFile (fileName).existsAsFile();
        result.items.push_back (it);
    };
    if (in.ranges.empty())
        addItem ("mix", 0, total);
    for (size_t i = 0; i < in.ranges.size(); ++i)
    {
        const auto& r = in.ranges[i];
        const juce::String name = r.name.isEmpty() ? "range-" + juce::String ((int) i + 1) : r.name;
        if (name != juce::File::createLegalFileName (name) || name.contains ("/") || name.contains ("\\") || name.startsWith ("."))
        {
            error = "Range " + juce::String ((int) i + 1) + ": '" + name + "' is not a plain file name. Use letters, digits, spaces, '-' or '_'.";
            return false;
        }
        if (seen.contains (name, true))
        {
            error = "Range " + juce::String ((int) i + 1) + ": the name '" + name + "' is used twice; each range is a file, so each needs its own name.";
            return false;
        }
        seen.add (name);
        if (! std::isfinite (r.startSeconds) || ! std::isfinite (r.endSeconds) || r.startSeconds < 0.0 || r.endSeconds <= r.startSeconds)
        {
            error = "Range " + juce::String ((int) i + 1) + ": 'start_seconds' must be 0 or more and 'end_seconds' after it.";
            return false;
        }
        const auto a = (juce::int64) std::llround (r.startSeconds * rate);
        const auto b = (juce::int64) std::llround (r.endSeconds * rate);
        if (b > total || b <= a)
        {
            error = "Range " + juce::String ((int) i + 1) + " ('" + name + "') ends at " + juce::String (r.endSeconds, 3) + " s but the mix is "
                    + juce::String (result.seconds, 3) + " s long (with the tail). Shorten the range, or add tail_seconds.";
            return false;
        }
        addItem (name, a, b);
    }
    const auto stemFolder = in.folder.getChildFile ("stems");
    const size_t firstStem = result.items.size();
    for (const auto& name : stemNames)
    {
        addItem (name, 0, total);
        auto& it = result.items.back();
        it.stem = true;
        it.file = stemFolder.getChildFile (name + "." + in.format).getFullPathName();
        it.overwrites = juce::File (it.file).existsAsFile();
    }
    if (in.stems && stemFolder.existsAsFile())
    {
        error = "Cannot make the folder " + stemFolder.getFullPathName() + ": a file has that name.";
        return false;
    }
    std::vector<juce::File> targets;
    for (const auto& it : result.items) targets.push_back (juce::File (it.file));
    if (! session.canWriteOver (targets, error))
        return false;
    if (in.dryRun)
        return true;

    // render the mix once as float, in a private folder
    struct TempDir { juce::File dir; ~TempDir() { dir.deleteRecursively(); } };
    const TempDir work { juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("olympus-export-" + juce::Uuid().toString()) };
    RenderOptions ro;
    ro.folder = work.dir;
    ro.tailSeconds = in.tailSeconds;
    ro.writeMix = true;
    ro.writeStems = in.stems;
    ro.bits = 32;
    RenderResult rr;
    const auto renderShare = [&progress] (float f) { return progress ? progress (0.7f * f) : true; };
    if (! session.renderStems (ro, rr, error, renderShare))
    {
        if (! rr.stopped)
            return false;
        error.clear();   // renderStems answers a stop with false and "Stopped."; here a stop is an answer, not a failure
        result.stopped = true;
        result.items.clear();
        return true;
    }

    juce::AudioBuffer<float> mix;
    double fileRate = 0.0;
    // a rendered file, at the rate the export is written at; converting a long one takes a while, so it asks whether to go on
    float share = 0.7f;
    bool stopped = false;
    const auto readRendered = [&] (const juce::File& f, juce::AudioBuffer<float>& into)
    {
        if (! detail::readFloatWav (f, into, fileRate, error)) return false;
        if (convertRate)
        {
            into = resample::convert (into, juce::roundToInt (sessionRate), in.sampleRate, [&] { stopped = progress && ! progress (share); return ! stopped; });
            if (stopped) return false;
            into.setSize (into.getNumChannels(), (int) total, true, true, true);   // the length above, whatever a rounding made of it
            fileRate = rate;
        }
        return true;
    };
    if (! readRendered (juce::File (rr.mixFile), mix))
    {
        if (! stopped) return false;
        result.stopped = true;
        result.items.clear();
        return true;
    }
    if (in.stems && rr.stems.size() != (size_t) stemNames.size())
    {
        error = "The tracks changed while the export was rendered; nothing was written. Try again.";
        return false;
    }
    if (mix.getNumSamples() < total)
    {
        error = "The rendered mix is shorter than the session (" + juce::String (mix.getNumSamples()) + " of " + juce::String ((juce::int64) total) + " samples).";
        return false;
    }

    // every file is made under a temporary name in the target folder and moved into place at the end
    if (! in.folder.createDirectory().wasOk())
    {
        error = "Cannot make the folder " + in.folder.getFullPathName();
        return false;
    }
    const bool madeStemFolder = in.stems && ! stemFolder.isDirectory();
    if (in.stems && ! stemFolder.createDirectory().wasOk())
    {
        error = "Cannot make the folder " + stemFolder.getFullPathName();
        return false;
    }
    std::vector<juce::File> temps;
    const auto discard = [&]
    {
        for (auto& t : temps) t.deleteFile();
        if (madeStemFolder) stemFolder.deleteFile();   // an empty folder only
    };
    for (size_t i = 0; i < result.items.size(); ++i)
    {
        auto& it = result.items[i];
        share = 0.7f + 0.3f * (float) i / (float) result.items.size();
        if (progress && ! progress (share))
        {
            discard();
            result.stopped = true;
            result.items.clear();
            return true;
        }
        const int n = (int) (it.endSample - it.startSample);
        juce::AudioBuffer<float> cut (2, n);
        if (it.stem && ! readRendered (juce::File (rr.stems[i - firstStem].file), mix))   // the mix is written by now: its buffer is the stem's
        {
            discard();
            if (! stopped) return false;
            result.stopped = true;
            result.items.clear();
            return true;
        }
        for (int ch = 0; ch < 2; ++ch)
            cut.copyFrom (ch, 0, mix, ch, (int) it.startSample, n);

        if (in.channels == 1)
        {
            // mono: average L+R into both channels before measuring so loudness matches readFloatWav's 2-ch read-back
            for (int s = 0; s < n; ++s)
            {
                const float m = 0.5f * (cut.getSample (0, s) + cut.getSample (1, s));
                cut.setSample (0, s, m);
                cut.setSample (1, s, m);
            }
        }

        double gainDb = 0.0;
        if (p.normalise != Normalise::None && ! it.stem)
        {
            const auto before = analyze::detail::computeLoudnessAndPeaks (cut, fileRate, false);
            const double level = p.normalise == Normalise::Loudness ? before.integratedLufs : before.truePeakDb;
            if (before.truePeakDb <= -70.0)
            {
                discard();
                error = "'" + it.name + "' is silent (peak " + juce::String (before.truePeakDb, 1) + " dBTP), so there is nothing to bring to a target. "
                        "Pick a range that has sound, or export without normalise_to.";
                return false;
            }
            if (level <= -70.0)
            {
                discard();
                error = "'" + it.name + "' has sound but no loudness reading (" + juce::String (level, 1) + (p.normalise == Normalise::Loudness ? " LUFS" : " dBTP")
                        + "): a loudness reading needs at least 400 ms above -70 LUFS. Use a longer range, or normalise_to {true_peak_db}.";
                return false;
            }
            gainDb = p.target - level;
            if (p.normalise == Normalise::Loudness && before.truePeakDb + gainDb > p.ceilingDb)
            {
                gainDb = p.ceilingDb - before.truePeakDb;
                it.limitedByCeiling = true;
            }
            if (std::abs (gainDb) > 1.0e-9)
                cut.applyGain ((float) juce::Decibels::decibelsToGain (gainDb));
        }
        it.gainDb = gainDb;

        if (in.channels == 1)
            cut.setSize (1, n, true, false, true);

        if (p.dither)
            detail::quantiseWithDither (cut, p.bits, 0x9E3779B9u + (juce::uint32) i);
        const auto tmp = juce::File (it.file).getSiblingFile ("." + it.name + ".part." + in.format);
        temps.push_back (tmp);
        if (! detail::writeAudio (tmp, cut, fileRate, p.bits, in.format, error))
        {
            discard();
            return false;
        }
    }

    // measure each written file as it will be found, then put them all in place
    for (size_t i = 0; i < result.items.size(); ++i)
    {
        juce::AudioBuffer<float> back;
        double r2 = 0.0;
        if (! detail::readFloatWav (temps[i], back, r2, error))
        {
            discard();
            return false;
        }
        result.items[i].measured = analyze::detail::computeLoudnessAndPeaks (back, r2, true);
    }
    std::vector<PendingFile> pending;
    for (size_t i = 0; i < result.items.size(); ++i)
        pending.push_back ({ temps[i], juce::File (result.items[i].file) });
    if (! moveIntoPlace (pending, error))
        return false;
    if (progress)
        progress (1.0f);
    return true;
}
} // namespace olympus::exportmix
