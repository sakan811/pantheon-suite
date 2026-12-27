// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// What the MCP tools do. Each one checks everything it was given before it changes anything, so a refusal leaves the session as it was.

#include "../Mcp.h"

#include <pantheon/mcp/FileChecks.h>

#include <filesystem>
#include <numeric>

namespace orpheus
{
using listen::object;

// The arguments of a call, checked against the tool's own schema (check), then read with their limits. The first mistake is kept in `error`.
class McpServer::Arguments
{
public:
    Arguments (const juce::var& given, juce::String& problem) : args (given), error (problem) {}

    // Names, required ones and types: a misspelt argument that is silently ignored would look like an edit that did nothing.
    void check (const juce::var& schema) const
    {
        for (const auto& p : args.getDynamicObject()->getProperties())
        {
            const auto wanted = schema["properties"][p.name]["type"].toString();
            const bool number = p.value.isInt() || p.value.isInt64() || p.value.isDouble();
            if (wanted.isEmpty())
                return refuse ("There is no argument '" + p.name.toString() + "'. tools/list names them.");
            if ((wanted == "number" && ! number) || (wanted == "integer" && ! (number && juce::exactlyEqual ((double) p.value, std::floor ((double) p.value)))) || (wanted == "boolean" && ! p.value.isBool())
                || (wanted == "array" && ! p.value.isArray()) || (wanted == "string" && ! p.value.isString() && ! (p.name.toString() == "pitch" && number)))
                return refuse ("'" + p.name.toString() + "' has to be of type " + wanted + ".");
        }
        for (const auto& r : *schema["required"].getArray())
            if (! has (r.toString().toRawUTF8()))
                return refuse ("'" + r.toString() + "' is needed.");
    }

    bool has (const char* name) const { return args.hasProperty (name); }
    bool flag (const char* name) const { return (bool) args[name]; }
    juce::String text (const char* name) const { return args[name].toString().trim(); }
    double number (const char* name, double fallback, double lo, double hi) const
    {
        if (! has (name))
            return fallback;
        const double v = args[name];
        if (std::isfinite (v) && v >= lo && v <= hi)
            return v;
        refuse ("'" + juce::String (name) + "' has to be from " + juce::String (lo) + " to " + juce::String (hi) + ".");
        return fallback;
    }
    juce::File file (const char* name) const
    {
        const auto p = text (name);
        if (p.isEmpty())
        {
            refuse ("'" + juce::String (name) + "' has to be a path.");
            return {};
        }
        return juce::File::getCurrentWorkingDirectory().getChildFile (p); // an absolute path stays itself
    }
    // 'notes': in order and each once. Empty when it was left out; an empty list is refused, because elsewhere none means all.
    std::vector<size_t> notes (const Session& s) const
    {
        std::vector<size_t> out;
        if (! has ("notes"))
            return out;
        for (const auto& v : *args["notes"].getArray())
        {
            if (! (v.isInt() || v.isInt64()) || (juce::int64) v < 0 || (juce::int64) v >= (juce::int64) s.notes.size())
            {
                refuse ("There is no note " + v.toString() + ": they are numbered 0 to " + juce::String ((int) s.notes.size() - 1) + ".");
                return {};
            }
            out.push_back ((size_t) (juce::int64) v);
        }
        if (out.empty())
            refuse ("'notes' is empty: name at least one.");
        std::sort (out.begin(), out.end());
        out.erase (std::unique (out.begin(), out.end()), out.end());
        return out;
    }
    // start_seconds and length_seconds, inside the recording.
    std::pair<double, double> range (const Session& s) const
    {
        const double from = number ("start_seconds", 0.0, 0.0, 1.0e6);
        if (error.isEmpty() && from >= s.seconds())
            refuse ("'start_seconds' is after the end of the recording (" + juce::String (s.seconds(), 2) + " s).");
        return { from, std::min (number ("length_seconds", 1.0e6, 0.02, 1.0e6), std::max (0.02, s.seconds() - from)) };
    }

    void refuse (const juce::String& why) const { if (error.isEmpty()) error = why; }
    bool ok() const { return error.isEmpty(); }

private:
    const juce::var& args;
    juce::String& error;
};

namespace
{
// "A3", "c#4", "Bb3" (an octave is needed), or without `withOctave` the pitch class of a name alone.
std::optional<int> readNote (const juce::String& given, bool withOctave)
{
    const auto t = given.trim();
    static constexpr int steps[7] = { 9, 11, 0, 2, 4, 5, 7 }; // A..G
    const auto letter = juce::CharacterFunctions::toUpperCase (t[0]);
    if (letter < 'A' || letter > 'G')
        return {};
    int note = steps[letter - 'A'], at = 1;
    for (; t[at] == '#' || t[at] == 'b'; ++at) note += t[at] == '#' ? 1 : -1;
    const auto rest = t.substring (at);
    if (! withOctave)
        return rest.isEmpty() ? std::optional<int> (((note % 12) + 12) % 12) : std::nullopt;
    if (rest.isEmpty() || ! rest.containsOnly ("-0123456789") || rest.lastIndexOfChar ('-') > 0 || rest == "-" || rest.length() > 2)
        return {};
    note += 12 * (rest.getIntValue() + 1);
    return note >= 0 && note <= 127 ? std::optional<int> (note) : std::nullopt;
}

bool sameFile (const juce::File& a, const juce::File& b)
{
    std::error_code ignored; // a link or another spelling of the path is the same file
    return a == b || std::filesystem::equivalent (a.getFullPathName().toStdString(), b.getFullPathName().toStdString(), ignored);
}
} // namespace

bool McpServer::mayDiscard (const Arguments& a, juce::String& error) const
{
    if (! open->dirty() || a.flag ("discard"))
        return true;
    error = "The open session has edits that are not saved. save_project first, or pass discard: true to lose them.";
    return false;
}

std::unique_ptr<Session> McpServer::analysed (const juce::File& audio, int range, juce::String& error) const
{
    auto next = std::make_unique<Session>();
    if (! next->load (audio, error))
        return nullptr;
    auto found = Session::analyse (next->mono, next->sampleRate, {}, range);
    if (found.contour.numFrames() == 0)
    {
        error = "Nothing could be analysed in " + audio.getFileName() + ".";
        return nullptr;
    }
    next->voiceRange = range;
    next->adopt (std::move (found));
    return next;
}

// What an edit answers: the notes it touched as they are now (the first 50), and the peak, so a clip is seen at once.
juce::var McpServer::changedVar (const std::vector<size_t>& which) const
{
    juce::Array<juce::var> notes;
    for (size_t i = 0; i < std::min<size_t> (50, which.size()); ++i)
        if (which[i] < open->notes.size()) notes.add (listen::noteVar (*open, which[i]));
    return object ({ { "changed", (int) which.size() }, { "notes_in_all", (int) open->notes.size() }, { "output_peak_db", listen::r1 (juce::Decibels::gainToDecibels ((double) open->outputPeak(), -120.0)) }, { "notes", notes } });
}

juce::var McpServer::openAudio (const Arguments& a, juce::String& error)
{
    const auto file = a.file ("file");
    int range = 0;
    if (a.has ("voice"))
    {
        range = -1;
        for (int i = 0; i < kNumVoiceRanges; ++i)
            if (a.text ("voice").equalsIgnoreCase (kVoiceRangeNames[i])) range = i;
        if (range < 0) a.refuse ("'voice' is wide, low, mid or high.");
    }
    if (! a.ok() || ! mayDiscard (a, error))
        return {};
    auto next = analysed (file, range, error);
    if (next == nullptr)
        return {};
    open = std::move (next);
    projectFile = juce::File();
    return listen::describe (*open);
}

juce::var McpServer::openProject (const Arguments& a, juce::String& error)
{
    const auto file = a.file ("file");
    if (! a.ok() || ! mayDiscard (a, error))
        return {};
    const auto xml = juce::parseXML (file);
    if (xml == nullptr || ! xml->hasTagName ("Orpheus"))
    {
        error = file.getFileName() + " is not an Orpheus project.";
        return {};
    }
    const bool moved = a.has ("audio");
    const auto audio = moved ? a.file ("audio") : Session::sourceOf (*xml, file);
    if (! a.ok())
        return {};
    if (! audio.existsAsFile())
    {
        error = "The recording is not at " + audio.getFullPathName() + ". Say where it is with 'audio'.";
        return {};
    }
    auto next = analysed (audio, juce::jlimit (0, kNumVoiceRanges - 1, xml->getIntAttribute ("range")), error);
    if (next == nullptr)
        return {};
    if (! next->applyXml (*xml))
    {
        error = audio.getFileName() + " is not the recording this project was made for.";
        return {};
    }
    if (moved)
        next->markUnsaved(); // the project file still names the old place
    open = std::move (next);
    projectFile = file;
    return listen::describe (*open);
}

juce::var McpServer::saveProject (const Arguments& a, juce::String& error)
{
    if (! a.has ("file") && projectFile == juce::File())
        a.refuse ("Nothing was saved before: say where to with 'file'.");
    auto to = a.has ("file") ? a.file ("file") : projectFile;
    if (! a.ok())
        return {};
    if (! to.hasFileExtension ("orpheus")) to = to.getSiblingFile (to.getFileName() + ".orpheus");
    if (to.isDirectory())
        a.refuse (to.getFullPathName() + " is a folder. Give the name of a file.");
    else if (to.existsAsFile() && ! (projectFile != juce::File() && sameFile (to, projectFile)) && ! a.flag ("overwrite"))
        a.refuse (to.getFullPathName() + " exists. Pass overwrite: true to replace it.");
    if (! a.ok())
        return {};
    juce::TemporaryFile temp (to); // a failure leaves the file that was there
    if (! open->toXml (to)->writeTo (temp.getFile()) || ! temp.overwriteTargetFileWithTemporary())
    {
        error = "Cannot write " + to.getFullPathName();
        return {};
    }
    projectFile = to;
    open->markSaved();
    return object ({ { "saved", to.getFullPathName() } });
}

juce::var McpServer::exportWav (const Arguments& a, juce::String& error)
{
    auto to = a.file ("file");
    if (! a.ok())
        return {};
    if (! to.hasFileExtension ("wav")) to = to.getSiblingFile (to.getFileName() + ".wav");
    if (sameFile (to, open->file))
        a.refuse ("That is the recording itself, which is never written over. Give another name.");
    else if (to.isDirectory())
        a.refuse (to.getFullPathName() + " is a folder. Give the name of a file.");
    else if (to.existsAsFile() && ! a.flag ("overwrite"))
        a.refuse (to.getFullPathName() + " exists. Pass overwrite: true to replace it.");
    if (! a.ok() || ! open->exportWav (to, error))
        return {};
    const double peak = juce::Decibels::gainToDecibels ((double) open->outputPeak(), -120.0);
    auto out = object ({ { "exported", to.getFullPathName() }, { "seconds", listen::r2 (open->seconds()) }, { "sample_rate", open->sampleRate }, { "bits", 24 }, { "peak_db", listen::r1 (peak) } });
    if (peak > 0.0) out.getDynamicObject()->setProperty ("warning", "It peaks above full scale and is clipped in the file. Turn gain_db down on the loud notes and export again.");
    return out;
}

juce::var McpServer::listNotes (const Arguments& a, juce::String&)
{
    const auto [from, length] = a.range (*open);
    const double off = a.number ("off_by_cents", 0.0, 0.0, 600.0);
    const listen::Beat beat { a.number ("bpm", 0.0, 20.0, 400.0), a.number ("first_beat_seconds", 0.0, -1.0e5, 1.0e5) };
    if (a.has ("first_beat_seconds") && ! a.has ("bpm")) a.refuse ("'first_beat_seconds' needs 'bpm'.");
    if (! a.ok())
        return {};
    juce::Array<juce::var> notes;
    constexpr int most = 500;
    int more = 0;
    for (size_t i = 0; i < open->notes.size(); ++i)
    {
        const auto& n = open->notes[i];
        if (open->contour.frameSeconds (n.end) <= from || open->contour.frameSeconds (n.start) >= from + length || std::fabs (listen::offBy (n.target, open->key)) < off)
            continue;
        if (notes.size() < most) notes.add (listen::noteVar (*open, i, beat)); else ++more;
    }
    auto out = object ({ { "key", listen::keyText (open->key) }, { "a4_hz", listen::r1 (open->key.a4Hz) }, { "count", notes.size() }, { "notes", notes } });
    if (more > 0) out.getDynamicObject()->setProperty ("left_out", juce::String (more) + " more: ask for a part with start_seconds and length_seconds.");
    return out;
}

juce::var McpServer::setKey (const Arguments& a, juce::String&)
{
    auto key = open->key;
    if (a.has ("root"))
    {
        const auto root = readNote (a.text ("root"), false);
        if (root) key.root = *root; else a.refuse ("'root' is a note name such as C, F# or Bb.");
    }
    if (a.has ("scale"))
    {
        int found = -1;
        for (int i = 0; i < kNumScales; ++i)
            if (a.text ("scale").equalsIgnoreCase (kScales[i].name)) found = i;
        if (found >= 0) key.scale = found; else a.refuse ("There is no scale '" + a.text ("scale") + "'. The tool's description names them.");
    }
    key.a4Hz = a.number ("a4_hz", key.a4Hz, kMinA4Hz, kMaxA4Hz);
    const double glide = a.number ("glide_ms", open->glideMs, 0.0, 200.0);
    if (! a.ok())
        return {};
    open->holdUndo();
    open->key = key;
    open->glideMs = glide;
    open->changedAll();
    open->endHold(); // no undo step when nothing differs
    return listen::describe (*open);
}

juce::var McpServer::correctNotes (const Arguments& a, juce::String&)
{
    const auto amount = (float) a.number ("amount", 1.0, 0.0, 1.0);
    const double off = a.number ("off_by_cents", 0.0, 0.0, 600.0);
    auto which = a.notes (*open);
    if (! a.ok())
        return {};
    const bool all = which.empty() && ! a.has ("off_by_cents");
    if (which.empty())
    {
        which.resize (open->notes.size());
        std::iota (which.begin(), which.end(), (size_t) 0);
    }
    which.erase (std::remove_if (which.begin(), which.end(), [&] (size_t i) { return std::fabs (listen::offBy (open->notes[i].centre, open->key)) < off; }), which.end());
    if (! which.empty()) // correct() takes none as all
        open->correct (amount, all ? std::vector<size_t> {} : which);
    return changedVar (which);
}

juce::var McpServer::setNotes (const Arguments& a, juce::String&)
{
    const auto which = a.notes (*open);
    std::optional<double> pitch;
    if (a.has ("pitch"))
    {
        const auto text = a.text ("pitch");
        if (const auto note = readNote (text, true))
            pitch = *note + open->key.gridOffset();
        else if (text.isNotEmpty() && text.containsOnly ("0123456789.") && text.getDoubleValue() <= 127.0)
            pitch = text.getDoubleValue();
        else
            a.refuse ("'pitch' is a note with its octave (A3, C#4) or a MIDI number from 0 to 127.");
        if (a.has ("shift_cents")) a.refuse ("Give 'pitch' or 'shift_cents', not both.");
    }
    const double shift = a.number ("shift_cents", 0.0, -100.0 * kMaxShiftSemitones, 100.0 * kMaxShiftSemitones), drift = a.number ("drift", 0.0, 0.0, 1.0), vibrato = a.number ("vibrato", 1.0, 0.0, 2.0),
                 formant = a.number ("formant", 0.0, -12.0, 12.0), gain = a.number ("gain_db", 0.0, -12.0, 12.0), transition = a.number ("transition", 0.0, 0.0, 1.0);
    bool any = pitch.has_value();
    for (const char* name : { "shift_cents", "drift", "vibrato", "formant", "gain_db", "transition" }) any = any || a.has (name);
    if (! any) a.refuse ("Nothing to set: give pitch, shift_cents, drift, vibrato, formant, gain_db or transition.");
    if (a.ok() && pitch.has_value())
        for (const auto i : which)
            if (std::fabs (*pitch - open->notes[i].centre) > kMaxShiftSemitones)
                a.refuse ("Note " + juce::String ((int) i) + " was sung at " + listen::pitchText (open->notes[i].centre, open->key) + ": a note can move two octaves at most.");
    if (! a.ok())
        return {};
    open->holdUndo();
    for (const auto i : which)
    {
        auto& n = open->notes[i];
        if (pitch) n.target = (float) *pitch;
        if (a.has ("shift_cents")) n.target = n.centre + (float) (shift / 100.0);
        n.clampTarget();
        if (a.has ("drift")) n.drift = (float) drift;
        if (a.has ("vibrato")) n.vibrato = (float) vibrato;
        if (a.has ("formant")) n.formant = (float) formant;
        if (a.has ("gain_db")) n.gainDb = (float) gain;
        if (a.has ("transition")) n.transition = (float) transition;
    }
    open->changed (open->notes[which.front()].start, open->notes[which.back()].end);
    open->endHold();
    return changedVar (which);
}

// split_note, merge_notes, add_missed_note, remove_added_notes: the edits that change which notes there are, and so their numbers.
juce::var McpServer::cutNotes (const juce::String& name, const Arguments& a, juce::String& error)
{
    auto& s = *open;
    const double at = a.number ("at_seconds", 0.0, 0.0, s.seconds());
    const int frame = s.contour.frameAtSample (at * s.sampleRate);
    if (! a.ok())
        return {};
    if (name == "split_note")
    {
        if (edit::splitIndex (s.notes, frame) < 0)
        {
            error = "No note can be cut at " + juce::String (at, 3) + " s: a note has to go on for 20 ms on both sides.";
            return {};
        }
        s.pushUndo();
        const auto i = (size_t) edit::splitAt (s.notes, s.contour, frame);
        s.changed (s.notes[i].start, s.notes[i + 1].end);
        return changedVar ({ i, i + 1 });
    }
    if (name == "merge_notes")
    {
        const auto i = (int) a.number ("note", 0, 0, 1.0e9);
        if (i + 1 >= (int) s.notes.size())
        {
            error = "There is no note after note " + juce::String (i) + " to join it with.";
            return {};
        }
        s.pushUndo();
        edit::mergeWithNext (s.notes, s.contour, i);
        s.changedNote ((size_t) i);
        return changedVar ({ (size_t) i });
    }
    if (name == "add_missed_note")
    {
        if (const int there = edit::noteAt (s.notes, frame); there >= 0)
        {
            error = "Note " + juce::String (there) + " is there already.";
            return {};
        }
        const int i = s.addMissedNote (frame);
        if (i < 0)
        {
            error = "No pitch was found around " + juce::String (at, 3) + " s: it is silence, breath or a consonant.";
            return {};
        }
        return changedVar ({ (size_t) i });
    }
    const auto which = a.notes (s);
    if (! a.ok())
        return {};
    for (const auto i : which)
        if (! s.isAddedNote (i))
        {
            error = "Note " + juce::String ((int) i) + " was found by the analysis, not added: it stays. reset_notes puts it back to how it was sung.";
            return {};
        }
    s.removeAddedNotes (which);
    return object ({ { "removed", (int) which.size() }, { "notes_in_all", (int) s.notes.size() } });
}

juce::var McpServer::viewPitch (const Arguments& a, juce::String& error)
{
    const auto [from, length] = a.range (*open);
    if (! a.ok())
        return {};
    juce::MemoryOutputStream png;
    if (! juce::PNGImageFormat().writeImageToStream (listen::picture (*open, from, length), png))
    {
        error = "The picture could not be made.";
        return {};
    }
    return object ({ { "start_seconds", listen::r2 (from) }, { "length_seconds", listen::r2 (length) }, { kImageProperty, juce::Base64::toBase64 (png.getData(), png.getDataSize()) } });
}

juce::var McpServer::checkStems (juce::String& error)
{
    return pmcp::checkStems ({ { "the corrected audio", [this] (pmcp::Audio& out)
    {
        for (int c = 0; c < open->output.getNumChannels(); ++c)
            out.channels.emplace_back (open->output.getReadPointer (c), open->output.getReadPointer (c) + open->output.getNumSamples());
        for (auto& channel : out.channels) // as Session::exportWav's file has it: 24 bits, cut off at full scale
            for (auto& v : channel) v = juce::jlimit (-1.0f, 1.0f, v);
        out.rate = open->sampleRate;
        out.bits = 24;
        out.isFloat = false;
        return juce::String();
    } } }, error);
}

juce::var McpServer::call (const juce::String& name, const juce::var& given, juce::String& error)
{
    error.clear();
    static const auto known = tools();
    const juce::var* schema = nullptr;
    for (const auto& t : *known.getArray())
        if (t["name"].toString() == name) schema = &t;
    if (schema == nullptr)
    {
        error = "Unknown tool: " + name + " (tools/list names them)";
        return {};
    }
    const Arguments a (given, error);
    a.check ((*schema)["inputSchema"]);
    if (! a.ok())
        return {};
    if (name == "open_audio") return openAudio (a, error);
    if (name == "open_project") return openProject (a, error);
    if (name == "check_stems" && given.hasProperty ("files")) return pmcp::checkStemFiles (given, error);
    if (! open->isAnalysed())
    {
        error = "No recording is open. Use open_audio or open_project first.";
        return {};
    }
    if (name == "check_stems") return checkStems (error);
    if (name == "save_project") return saveProject (a, error);
    if (name == "export_wav") return exportWav (a, error);
    if (name == "describe_vocal") return listen::describe (*open);
    if (name == "list_notes") return listNotes (a, error);
    if (name == "get_pitch_curve")
    {
        const auto [from, length] = a.range (*open);
        return a.ok() ? listen::curve (*open, from, length) : juce::var();
    }
    if (name == "view_pitch") return viewPitch (a, error);
    if (name == "set_key") return setKey (a, error);
    if (name == "correct_notes") return correctNotes (a, error);
    if (name == "set_notes") return setNotes (a, error);
    if (name == "measure_output") return listen::measureOutput (*open);
    if (name == "reset_notes")
    {
        auto which = a.notes (*open);
        if (! a.ok())
            return {};
        open->resetNotes (which);
        if (which.empty())
        {
            which.resize (open->notes.size());
            std::iota (which.begin(), which.end(), (size_t) 0);
        }
        return changedVar (which);
    }
    if (name == "undo" || name == "redo")
    {
        if (! (name == "undo" ? open->undo() : open->redo()))
        {
            error = "Nothing to " + name + ".";
            return {};
        }
        return object ({ { "done", name }, { "can_undo", open->canUndo() }, { "can_redo", open->canRedo() } });
    }
    return cutNotes (name, a, error);
}
} // namespace orpheus
