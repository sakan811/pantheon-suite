// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "FileChecks.h"
#include "Protocol.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <thread>

// The MCP server of one plugin: its real processor, without a window or a host. An agent reads and sets its parameters by ID, loads its presets, runs a
// file through it and gets the sound before and after in numbers. It knows nothing of any one plugin: what is special comes in with Extras.
//
// Threads: the protocol runs on a thread of its own, which also plays the audio thread's part in a render. Parameters, presets and the making of a
// processor belong to the message thread, which only runs its loop (PluginMain.h) and is asked through onMessageThread.
namespace pmcp
{
struct Extras
{
    Extras() = default;
    explicit Extras (juce::String guideText) : guide (std::move (guideText)) {}

    juce::String guide;                                          // what the plugin is for and what it is not for (its GUIDE text)
    std::function<juce::var (juce::AudioProcessor&)> readings;   // what the plugin itself measured of a render, called on the message thread when it has ended
    const char* readingsAbout = nullptr;
    double fastest = 0.0; // times real time: for a plugin that measures on a thread of its own and drops what comes faster (0: no limit)
};

template <typename Function>
void onMessageThread (Function&& f)
{
    if (juce::MessageManager::existsAndIsCurrentThread()) f();
    else juce::MessageManager::callSync ([&f] { f(); });
}
// What the last change posted to the message thread (a new latency, say) has run when this returns: messages are run in order.
inline void settle() { for (int i = 0; i < 2; ++i) onMessageThread ([] {}); }

class PluginServer
{
public:
    explicit PluginServer (Extras e = {}) : extras (std::move (e))
    {
        onMessageThread ([this] { plugin.reset (createPluginFilter()); });
        name = plugin->getName();
        instrument = plugin->getTotalNumInputChannels() == 0;
    }
    ~PluginServer() { onMessageThread ([this] { plugin.reset(); }); }

    juce::AudioProcessor& processor() { return *plugin; }

    Protocol::Server server()
    {
        const auto shortName = name.upToFirstOccurrenceOf (" ", false, false).toLowerCase();
        return { shortName, instructions(), [this] { return tools(); }, [this] (const auto& tool, const auto& args, auto& error) { return call (tool, args, error); }, [this] { return state(); },
                 [] (const juce::String& tool, const juce::var&) { return tool == "measure_audio" || tool == "check_stems" || tool == "check_midi"; } };
    }

    juce::String instructions() const
    {
        return "This is the plugin " + name + " by itself, without a DAW. Work like this: describe_plugin says what it is for and what it is not for; list_parameters gives every setting with its real ID, range and value; "
               "set_parameters or load_preset changes it and answers with what the plugin really took; render runs " + (instrument ? "a MIDI file through it" : "an audio file through it")
               + " and measures the sound before and after, with new faults named. Change little, render again and compare. The settings live in this server only: to use them in a session, set the same IDs there"
                 " (list_parameters with changed_only lists them). Numbers do not tell whether it sounds good: say what you changed and ask the user to listen.";
    }

    juce::var tools() const
    {
        juce::Array<juce::var> list;
        list.add (tool ("describe_plugin", "What the plugin is for, how to use it and what it is not for, in its own words; what it takes and gives, its latency, and how many parameters and presets it has. Read it first."));
        list.add (tool ("list_parameters", "Every parameter as it is now: id, name, value (in its own unit), text (as the plugin shows it), default, and its range or its choices. These are all the settings there are: one that is not in the list does not exist.",
                        { { "query", prop ("string", "Only those with this in their id or name") }, { "changed_only", prop ("boolean", "true: only those that are not at their default") } }));
        list.add (tool ("set_parameters", "Sets parameters by id, all or none: one unknown id or value out of range and nothing is changed. Answers with each value before and after as the plugin reads it back, and with every other parameter that moved too.",
                        { { "values", object ({ { "type", "object" }, { "description", "id: value. A number in the parameter's own unit, a text as the plugin shows it (\"-3.0 dB\", a choice's name), or true/false for a switch" } }) } }, { "values" }, { false, false }));
        list.add (tool ("reset_parameters", "Puts parameters back to their defaults; without 'ids', all of them.", { { "ids", listOf ("string", "Only these") } }, {}, { false, true }));
        list.add (tool ("list_presets", "The factory presets, and those the user saved, by number and name."));
        list.add (tool ("load_preset", "Loads a preset by its name or number and answers with every parameter it changed.", { { "preset", prop ("string", "Its whole name, or its number from list_presets") } }, { "preset" }, { false, true }));
        juce::String render = instrument ? "Plays a MIDI file through the plugin as it is set now" : "Runs an audio file through the plugin as it is set now";
        render << ", from a fresh copy each time, with the latency taken out. Answers with the level" << (instrument ? "" : " before and after and the difference") << ", faults the output has"
               << (instrument ? "" : " that the input had not") << ", and the settings it was made with. With 'output' it also writes the result; without, nothing is written.";
        if (extras.readingsAbout != nullptr) render << " 'plugin_says' is " << juce::String::fromUTF8 (extras.readingsAbout) << ".";
        std::vector<Pair> properties;
        if (! instrument) properties.push_back ({ "file", prop ("string", "Path of the audio file, mono or stereo, up to 30 minutes") });
        if (plugin->acceptsMidi()) properties.push_back ({ "midi", prop ("string", instrument ? "Path of the .mid file; all its channels are played" : "Path of a .mid file to play into it at the same time") });
        for (const auto& p : { Pair { "output", prop ("string", "Path of the WAV file to write; never the input itself") }, Pair { "overwrite", prop ("boolean", "true: replace a file that is there") },
                               Pair { "bits", prop ("integer", "32 (float, the default: nothing is cut off) or 24") }, Pair { "bpm", prop ("number", "The song's tempo for what follows it, 20-400 (default 120)") },
                               Pair { "tail_seconds", prop ("number", "How long it rings on after the end, 0-30 (default: what the plugin says it needs, at most 10)") } })
            properties.push_back (p);
        if (instrument) properties.push_back ({ "sample_rate", prop ("integer", "44100, 48000 (default), 88200 or 96000") });
        auto t = tool ("render", render, {}, { instrument ? "midi" : "file" }, { false, false });
        for (const auto& [key, value] : properties) put (t["inputSchema"]["properties"], key, value);
        list.add (t);
        list.add (tool ("measure_audio", "The level of a file in numbers: peak, true peak, RMS, integrated loudness (LUFS, BS.1770), crest, correlation, first and last sound. null is silence, or a file too short to have a loudness.", { { "file", prop ("string", "Path of the audio file") } }, { "file" }));
        list.add (checkStemsTool());
        list.add (checkMidiTool());
        return list;
    }

    juce::var call (const juce::String& toolName, const juce::var& args, juce::String& error)
    {
        juce::StringArray names;
        const auto list = tools();
        for (const auto& t : *list.getArray())
        {
            names.add (t["name"].toString());
            if (names[names.size() - 1] == toolName)
                error = argumentProblem (t["inputSchema"], args);
        }
        if (! names.contains (toolName))
            error = "There is no tool '" + toolName + "'." + didYouMean (toolName, names) + " It has: " + names.joinIntoString (", ") + ".";
        if (error.isNotEmpty()) return {};
        if (toolName == "measure_audio") return measureVar (fileAt (args["file"].toString()), error);
        if (toolName == "check_stems") return checkStemFiles (args, error);
        if (toolName == "check_midi") return checkMidiFile (args, error);
        if (toolName == "render") return render (args, error);
        juce::var out;
        onMessageThread ([&]
        {
            if (toolName == "describe_plugin") out = describe();
            else if (toolName == "list_parameters") out = listParameters (args);
            else if (toolName == "set_parameters") out = setParameters (args["values"], error);
            else if (toolName == "reset_parameters") out = resetParameters (args["ids"], error);
            else if (toolName == "list_presets") out = listPresets();
            else out = loadPreset (args["preset"].toString(), error);
        });
        settle();
        return out;
    }

    // Two equal texts: the same settings.
    juce::String state()
    {
        juce::String s;
        onMessageThread ([&] { for (const auto* p : parameters()) s << p->paramID << '=' << juce::String (p->getValue(), 6) << ';'; });
        return s;
    }

private:
    using Parameter = juce::RangedAudioParameter;
    Extras extras;
    std::unique_ptr<juce::AudioProcessor> plugin;
    juce::String name;
    bool instrument = false;

    std::vector<Parameter*> parameters() const
    {
        std::vector<Parameter*> out;
        for (auto* p : plugin->getParameters())
            if (auto* r = dynamic_cast<Parameter*> (p)) out.push_back (r);
        return out;
    }
    juce::StringArray ids() const { juce::StringArray out; for (const auto* p : parameters()) out.add (p->paramID); return out; }
    Parameter* find (const juce::String& id) const
    {
        for (auto* p : parameters()) if (p->paramID == id) return p;
        return nullptr;
    }
    static juce::StringArray choicesOf (const Parameter& p)
    {
        if (const auto* c = dynamic_cast<const juce::AudioParameterChoice*> (&p)) return c->choices;
        return {};
    }
    static bool isSwitch (const Parameter& p) { return dynamic_cast<const juce::AudioParameterBool*> (&p) != nullptr; }
    static juce::String textAt (const Parameter& p, float normalised)
    {
        const auto text = p.getText (normalised, 64).trim(), unit = p.getLabel().trim();
        return unit.isEmpty() || text.endsWith (unit) ? text : text + " " + unit;
    }
    static juce::var plainAt (const Parameter& p, float normalised)
    {
        if (isSwitch (p)) return normalised >= 0.5f;
        return rounded (p.convertFrom0to1 (normalised), 4);
    }
    static juce::var toVar (const Parameter& p)
    {
        auto out = object ({ { "id", p.paramID }, { "name", p.getName (64) }, { "value", plainAt (p, p.getValue()) }, { "text", textAt (p, p.getValue()) }, { "default", textAt (p, p.getDefaultValue()) } });
        if (const auto choices = choicesOf (p); ! choices.isEmpty())
        {
            juce::Array<juce::var> list;
            for (const auto& c : choices) list.add (c);
            put (out, "choices", list); // the value is the place in the list, from 0
        }
        else if (! isSwitch (p))
        {
            const auto& r = p.getNormalisableRange();
            put (out, "min", rounded (r.start, 4));
            put (out, "max", rounded (r.end, 4));
        }
        return out;
    }

    // ---- reading ----
    juce::var describe() const
    {
        const auto count = (int) parameters().size();
        return object ({ { "name", name }, { "kind", instrument ? "instrument: MIDI in, stereo out" : "effect: audio in and out, stereo" }, { "takes_midi", plugin->acceptsMidi() }, { "parameters", count }, { "presets", plugin->getNumPrograms() },
                         { "changed_from_default", listParameters (object ({ { "changed_only", true } }))["parameters"].size() }, { "guide", extras.guide },
                         { "not_here", "The plugin's window, its display and live playback; a sidechain input is left empty. The notes the window shows about a setting are not in this answer: the guide holds the limits." } });
    }
    static bool changed (const Parameter& p) { return std::fabs (p.getValue() - p.getDefaultValue()) > 1e-5f; }
    juce::var listParameters (const juce::var& args) const
    {
        const auto query = args["query"].toString().trim();
        const bool changedOnly = args["changed_only"].isBool() && (bool) args["changed_only"];
        juce::Array<juce::var> list;
        for (const auto* p : parameters())
            if ((query.isEmpty() || p->paramID.containsIgnoreCase (query) || p->getName (64).containsIgnoreCase (query)) && (! changedOnly || changed (*p)))
                list.add (toVar (*p));
        return object ({ { "of", (int) parameters().size() }, { "parameters", list } });
    }
    juce::var listPresets() const
    {
        juce::Array<juce::var> list;
        for (int i = 0; i < plugin->getNumPrograms(); ++i) list.add (object ({ { "number", i }, { "name", plugin->getProgramName (i) } }));
        return object ({ { "presets", list } });
    }

    // ---- changing ----
    // The first number of a text, with a k after it counted as a thousand.
    static std::optional<double> numberIn (const juce::String& text)
    {
        const auto t = text.replace (juce::String::fromUTF8 ("\xe2\x88\x92"), "-");
        const int at = t.indexOfAnyOf ("0123456789");
        if (at < 0) return {};
        int end = at;
        while (end < t.length() && juce::String ("0123456789.").containsChar (t[end])) ++end;
        double v = t.substring (at, end).getDoubleValue();
        if (at > 0 && t[at - 1] == '.') v = ("0." + t.substring (at, end)).getDoubleValue();
        if (t.substring (0, at).containsChar ('-')) v = -v;
        if (t.substring (end).trimStart().startsWithIgnoreCase ("k")) v *= 1000.0;
        return v;
    }
    // The normalised value a given one stands for; `why` says what is wrong with it.
    static float normalisedFrom (const Parameter& p, const juce::var& v, juce::String& why)
    {
        const auto choices = choicesOf (p);
        const auto& range = p.getNormalisableRange();
        const auto rangeText = [&] { return textAt (p, 0.0f) + " to " + textAt (p, 1.0f) + " (" + juce::String (range.start) + " to " + juce::String (range.end) + ")"; };
        if (isSwitch (p))
        {
            const auto t = v.toString().trim().toLowerCase();
            if (v.isBool()) return (bool) v ? 1.0f : 0.0f;
            if (t == "1" || t == "on" || t == "true") return 1.0f;
            if (t == "0" || t == "off" || t == "false") return 0.0f;
            for (const float side : { 0.0f, 1.0f }) if (textAt (p, side).equalsIgnoreCase (t)) return side;
            why = "is a switch: true or false";
            return 0.0f;
        }
        if (v.isBool()) { why = "is not a switch"; return 0.0f; }
        if (! choices.isEmpty())
        {
            int index = choices.indexOf (v.toString().trim(), true);
            if (index < 0 && isNumber (v) && juce::exactlyEqual ((double) v, std::floor ((double) v)) && (double) v >= 0.0 && (double) v < choices.size()) index = (int) v;
            if (index < 0) { why = "has no choice '" + v.toString() + "'. Its choices: " + choices.joinIntoString (", "); return 0.0f; }
            return p.convertTo0to1 ((float) index);
        }
        if (isNumber (v))
        {
            const double plain = v, room = 1e-4 * std::fabs ((double) range.end - range.start);
            if (! std::isfinite (plain) || plain < range.start - room || plain > range.end + room) { why = "goes from " + rangeText(); return 0.0f; }
            return p.convertTo0to1 (juce::jlimit (range.start, range.end, (float) plain));
        }
        if (! v.isString()) { why = "needs a number or a text"; return 0.0f; }
        // A text is taken only when the plugin reads it back as the same: its parser makes 0 of a word it does not know, and clips a number that is too large.
        const auto text = v.toString().trim();
        for (const float end : { 0.0f, 1.0f }) if (textAt (p, end).equalsIgnoreCase (text) || p.getText (end, 64).trim().equalsIgnoreCase (text)) return end;
        const float value = juce::jlimit (0.0f, 1.0f, p.getValueForText (text));
        const auto back = textAt (p, value);
        if (back.equalsIgnoreCase (text)) return value;
        // some parsers do not read their own text ("L 38"): the place that shows it is looked for
        for (int i = 0; i <= 4000; ++i)
        {
            const float at = p.convertTo0to1 (p.convertFrom0to1 ((float) i / 4000.0f));
            if (textAt (p, at).equalsIgnoreCase (text)) return at;
        }
        const auto asked = numberIn (text), got = numberIn (back);
        const auto words = [] (const juce::String& t) { return t.toLowerCase().retainCharacters ("abcdefghijklmnopqrstuvwxyz"); };
        if (asked && got && words (back).contains (words (text)) && ( std::fabs (*asked - *got) <= 0.02 * std::fabs (*asked) + 0.051)) return value; // "3 dB" is "+3.0 dB", but "L 38" is not "R 38"
        why = "cannot be '" + text + "'" + (asked ? " (the plugin would make it " + back + ")" : juce::String()) + ". It goes from " + rangeText();
        return 0.0f;
    }

    juce::var changesSince (const std::vector<float>& before, const juce::StringArray& asked) const
    {
        juce::Array<juce::var> set, others;
        const auto all = parameters();
        for (size_t i = 0; i < all.size(); ++i)
        {
            const auto& p = *all[i];
            const bool wanted = asked.contains (p.paramID), moved = std::fabs (p.getValue() - before[i]) > 1e-6f;
            if (! wanted && ! moved) continue;
            (wanted ? set : others).add (object ({ { "id", p.paramID }, { "before", textAt (p, before[i]) }, { "after", textAt (p, p.getValue()) }, { "value", plainAt (p, p.getValue()) }, { "moved", moved } }));
        }
        return object ({ { "set", set }, { "also_moved", others } });
    }
    std::vector<float> values() const { std::vector<float> out; for (const auto* p : parameters()) out.push_back (p->getValue()); return out; }
    static void apply (Parameter& p, float normalised) { p.beginChangeGesture(); p.setValueNotifyingHost (normalised); p.endChangeGesture(); }

    juce::var setParameters (const juce::var& wanted, juce::String& error)
    {
        std::vector<std::pair<Parameter*, float>> plan;
        const auto names = propertyNames (wanted);
        for (const auto& id : names)
        {
            auto* p = find (id);
            juce::String why;
            if (p == nullptr) why = "'" + id + "' is not a parameter of " + name + "." + didYouMean (id, ids()) + " list_parameters names them all.";
            else
            {
                const float v = normalisedFrom (*p, wanted[juce::Identifier (id)], why);
                if (why.isNotEmpty()) why = "'" + id + "' " + why + ".";
                plan.push_back ({ p, v });
            }
            if (why.isNotEmpty()) error << (error.isEmpty() ? "" : " ") << why;
        }
        if (names.isEmpty()) error = "'values' is empty: give at least one id.";
        if (error.isNotEmpty()) { error << " Nothing was changed."; return {}; }
        const auto before = values();
        for (const auto& [p, v] : plan) apply (*p, v);
        return changesSince (before, names);
    }
    juce::var resetParameters (const juce::var& which, juce::String& error)
    {
        juce::StringArray names;
        if (const auto* list = which.getArray())
        {
            for (const auto& v : *list)
            {
                if (find (v.toString()) == nullptr) error = "'" + v.toString() + "' is not a parameter of " + name + "." + didYouMean (v.toString(), ids()) + " Nothing was changed.";
                names.add (v.toString());
            }
            if (names.isEmpty()) error = "'ids' is empty: name at least one, or leave it out for all. Nothing was changed.";
        }
        else names = ids();
        if (error.isNotEmpty()) return {};
        const auto before = values();
        for (auto* p : parameters()) if (names.contains (p->paramID)) apply (*p, p->getDefaultValue());
        return changesSince (before, which.isArray() ? names : juce::StringArray());
    }
    juce::var loadPreset (const juce::String& wanted, juce::String& error)
    {
        juce::StringArray names;
        for (int i = 0; i < plugin->getNumPrograms(); ++i) names.add (plugin->getProgramName (i));
        int index = names.indexOf (wanted.trim(), true);
        if (index < 0 && wanted.trim().containsOnly ("0123456789") && wanted.trim().isNotEmpty() && wanted.trim().length() < 6 && wanted.getIntValue() < names.size()) index = wanted.getIntValue();
        if (index < 0) { error = "There is no preset '" + wanted + "'." + didYouMean (wanted, names) + " list_presets names them all. Nothing was changed."; return {}; }
        const auto before = values();
        plugin->setCurrentProgram (index);
        auto out = changesSince (before, {});
        return object ({ { "preset", names[index] }, { "changed", out["also_moved"] } });
    }

    // ---- rendering ----
    struct Clock : juce::AudioPlayHead
    {
        double bpm = 120.0, rate = 48000.0;
        juce::int64 at = 0;
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo p;
            p.setBpm (bpm);
            p.setTimeSignature (TimeSignature { 4, 4 });
            p.setTimeInSamples (at);
            p.setTimeInSeconds ((double) at / rate);
            p.setPpqPosition ((double) at / rate * bpm / 60.0);
            p.setPpqPositionOfLastBarStart (4.0 * std::floor ((double) at / rate * bpm / 240.0));
            p.setIsPlaying (true);
            return p;
        }
    };

    static juce::String writeWav (const Audio& a, const juce::File& file, int bits)
    {
        juce::TemporaryFile temporary (file); // the old file stays whole until the new one is
        {
            auto stream = std::unique_ptr<juce::OutputStream> (temporary.getFile().createOutputStream());
            if (stream == nullptr) return "Cannot write to " + file.getFullPathName() + ".";
            juce::WavAudioFormat wav;
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}.withSampleRate (a.rate).withNumChannels ((int) a.channels.size()).withBitsPerSample (bits)
                                                           .withSampleFormat (bits == 32 ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint : juce::AudioFormatWriterOptions::SampleFormat::integral));
            std::vector<const float*> data;
            for (const auto& c : a.channels) data.push_back (c.data());
            if (writer == nullptr || ! writer->writeFromFloatArrays (data.data(), (int) data.size(), (int) a.size()) || ! writer->flush()) return "Writing " + file.getFullPathName() + " failed.";
        }
        return temporary.overwriteTargetFileWithTemporary() ? juce::String() : "Cannot replace " + file.getFullPathName() + ".";
    }

    juce::var render (const juce::var& args, juce::String& error)
    {
        const auto number = [&] (const char* key, double fallback, double lo, double hi)
        {
            const double v = args.hasProperty (key) ? (double) args[key] : fallback;
            if (v < lo || v > hi) error = "'" + juce::String (key) + "' goes from " + juce::String (lo) + " to " + juce::String (hi) + ".";
            return v;
        };
        const double bpm = number ("bpm", 120.0, 20.0, 400.0), askedTail = number ("tail_seconds", 0.0, 0.0, 30.0);
        const int bits = (int) number ("bits", 32, 24, 32);
        double rate = number ("sample_rate", 48000, 44100, 96000);
        if (bits != 24 && bits != 32) error = "'bits' is 24 or 32.";
        if (const int hz = (int) rate; hz != 44100 && hz != 48000 && hz != 88200 && hz != 96000) error = "'sample_rate' is 44100, 48000, 88200 or 96000.";
        const auto input = fileAt (args["file"].toString()), midiFile = fileAt (args["midi"].toString()), output = fileAt (args["output"].toString());
        const bool overwrite = args["overwrite"].isBool() && (bool) args["overwrite"];
        if (args.hasProperty ("output"))
        {
            if (! output.hasFileExtension ("wav")) error = "'output' has to be the path of a .wav file.";
            else if (output == input || output == midiFile || sameFile (output, input) || sameFile (output, midiFile)) error = "'output' is the input file: it is never written over.";
            else if (output.isDirectory()) error = "'output' is a folder.";
            else if (output.existsAsFile() && ! overwrite) error = output.getFullPathName() + " is there already: give another name, or overwrite: true.";
            else if (! output.getParentDirectory().isDirectory()) error = "There is no folder " + output.getParentDirectory().getFullPathName() + ".";
        }
        Audio in, out;
        juce::MidiMessageSequence events;
        if (error.isEmpty() && ! instrument) error = readAudio (input, in);
        if (error.isEmpty() && args.hasProperty ("midi"))
        {
            MidiPart part;
            error = readMidi (midiFile, part, &events);
            if (error.isEmpty() && instrument && part.notes.empty()) error = midiFile.getFileName() + " has no notes.";
            if (error.isEmpty() && events.getEndTime() > kLongestMinutes * 60.0) error = midiFile.getFileName() + " is longer than " + juce::String (kLongestMinutes, 1) + " minutes.";
        }
        if (error.isNotEmpty()) { error << " Nothing was rendered."; return {}; }

        if (! instrument) rate = in.rate;
        if (in.channels.size() == 1) in.channels.push_back (in.channels[0]); // a mono file goes into both sides, as on a track

        std::unique_ptr<juce::AudioProcessor> copy;
        Clock clock;
        clock.bpm = bpm;
        clock.rate = rate;
        constexpr int block = 512;
        onMessageThread ([&]
        {
            juce::MemoryBlock settings;
            plugin->getStateInformation (settings);
            copy.reset (createPluginFilter());
            copy->setStateInformation (settings.getData(), (int) settings.getSize());
            copy->setPlayHead (&clock);
            copy->setNonRealtime (true);
            copy->setRateAndBufferSizeDetails (rate, block);
            copy->prepareToPlay (rate, block);
        });
        settle();
        const int channels = std::max ({ copy->getTotalNumInputChannels(), copy->getTotalNumOutputChannels(), 2 });
        juce::AudioBuffer<float> buffer (channels, block);
        juce::MidiBuffer midi;
        for (int i = 0; i < 8; ++i) // some report their latency only once they run
        {
            buffer.clear();
            midi.clear();
            copy->processBlock (buffer, midi);
        }
        settle();
        const size_t latency = (size_t) std::max (0, copy->getLatencySamples());
        const double tail = args.hasProperty ("tail_seconds") ? askedTail : juce::jlimit (0.0, 10.0, copy->getTailLengthSeconds()); // asked now: a synced delay's follows the tempo it has just been given
        const size_t length = (instrument ? (size_t) std::ceil (events.getEndTime() * rate) : in.size()) + (size_t) (tail * rate);
        const size_t given = in.size();
        for (auto& c : in.channels) c.resize (length, 0.0f); // measured over the same length as the result, or the tail alone would change the level
        const auto wasWrong = instrument ? std::vector<Finding>() : checkStem (in); // with the tail too: a sound cut off is a click there. Also takes out what is not a number, which no plugin should get
        onMessageThread ([&] { copy->releaseResources(); copy->prepareToPlay (rate, block); copy->reset(); });
        settle();

        out.rate = rate;
        out.bits = 32;
        out.isFloat = true;
        out.channels.assign (2, std::vector<float> (length, 0.0f));
        const auto began = juce::Time::getMillisecondCounterHiRes();
        int next = 0;
        for (size_t at = 0; at < length + latency; at += block)
        {
            buffer.clear();
            midi.clear();
            for (int c = 0; c < 2 && ! instrument; ++c)
                for (size_t i = at; i < std::min (at + block, given); ++i) buffer.setSample (c, (int) (i - at), in.channels[(size_t) c][i]);
            for (; next < events.getNumEvents(); ++next)
            {
                const auto when = (size_t) std::llround (std::max (0.0, events.getEventTime (next)) * rate);
                if (when >= at + block) break;
                midi.addEvent (events.getEventPointer (next)->message, (int) (when > at ? when - at : 0));
            }
            clock.at = (juce::int64) at;
            copy->processBlock (buffer, midi);
            for (size_t c = 0; c < 2; ++c)
                for (size_t i = 0; i < block; ++i)
                    if (at + i >= latency && at + i - latency < length) out.channels[c][at + i - latency] = buffer.getSample ((int) c, (int) i);
            if (extras.fastest > 0.0)
            {
                const double due = 1000.0 * (double) (at + block) / rate / extras.fastest, spent = juce::Time::getMillisecondCounterHiRes() - began;
                if (due > spent + 5.0) juce::Thread::sleep ((int) (due - spent));
            }
        }
        juce::var says;
        if (extras.readings != nullptr)
        {
            juce::Thread::sleep (200); // its own thread measures the last of it
            onMessageThread ([&] { says = extras.readings (*copy); });
        }
        onMessageThread ([&] { copy->setPlayHead (nullptr); copy->releaseResources(); copy.reset(); });

        const bool untouched = ! instrument && out.channels == in.channels;
        const auto nowWrong = checkStem (out);
        if (args.hasProperty ("output") && bits == 24 && std::any_of (out.channels.begin(), out.channels.end(), [] (const auto& c) { return stem::peakOf (c) > 1.0; }))
        {
            error = "The result goes over full scale, and 24 bits would cut it off: write it with bits 32, or lower the output. Nothing was written.";
            return {};
        }
        if (args.hasProperty ("output"))
            if (error = writeWav (out, output, bits); error.isNotEmpty()) return {};

        juce::Array<juce::var> fresh;
        for (const auto& f : nowWrong)
            if (std::none_of (wasWrong.begin(), wasWrong.end(), [&f] (const Finding& g) { return g.kind == f.kind && f.count <= g.count; })) fresh.add (pmcp::toVar (f));
        const auto after = measure (out);
        auto result = object ({ { "seconds", rounded (out.seconds(), 3) }, { "sample_rate", rate }, { "latency_samples", (int) latency } });
        if (! instrument)
        {
            const auto before = measure (in);
            put (result, "before", pmcp::toVar (before, in));
            put (result, "after", pmcp::toVar (after, out));
            const auto difference = [] (double a, double b) { return a > -200.0 && b > -200.0 ? juce::var (rounded (a - b, 2)) : juce::var(); };
            put (result, "change", object ({ { "lufs", difference (after.lufs, before.lufs) }, { "true_peak_db", difference (after.truePeakDb, before.truePeakDb) }, { "rms_db", difference (after.rmsDb, before.rmsDb) },
                                             { "crest_db", difference (after.peakDb - after.rmsDb, before.peakDb - before.rmsDb) } }));
            put (result, "sound_unchanged", untouched);
        }
        else
            put (result, "after", pmcp::toVar (after, out));
        put (result, "new_findings", fresh);
        auto checks = stemChecks();
        checks.pop_back(); // the last one compares stems
        put (result, "looked_for", pmcp::toVar (checks));
        put (result, "not_looked_for", stemNotChecked());
        if (! says.isVoid()) put (result, "plugin_says", says);
        juce::var settings;
        onMessageThread ([&] { settings = listParameters (object ({ { "changed_only", true } }))["parameters"]; });
        juce::Array<juce::var> brief;
        for (const auto& p : *settings.getArray()) brief.add (object ({ { "id", p["id"] }, { "text", p["text"] } }));
        put (result, "settings_not_at_default", brief);
        if (args.hasProperty ("output")) put (result, "written", output.getFullPathName());
        return result;
    }
};
} // namespace pmcp
