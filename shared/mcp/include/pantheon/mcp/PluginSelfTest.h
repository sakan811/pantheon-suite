// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "PluginServer.h"

#include <cstdio>

// `<Name>Mcp --selftest`: the server spoken to as an agent does, over this plugin's real processor. It proves what an agent relies on: what is
// read back is what the plugin took, a wrong name or value changes nothing, a render repeats and lands in time, and a claim is held to the answer.
namespace pmcp
{
class SelfTest
{
public:
    explicit SelfTest (const Extras& e) : extras (e), server (e), protocol (server.server()) {}

    int run()
    {
        folder.createDirectory();
        describes();
        parameters();
        refusals();
        presets();
        renders();
        claims();
        folder.deleteRecursively();
        std::printf ("%d passed, %d failed\n", passed, failed);
        return failed == 0 ? 0 : 1;
    }

private:
    const Extras& extras;
    PluginServer server;
    Protocol protocol;
    int passed = 0, failed = 0;
    juce::String said, evidence; // of the last call
    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("pantheon-mcp-selftest", {});

    void check (bool ok, const juce::String& what)
    {
        ++(ok ? passed : failed);
        std::printf ("  [%s] %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    }
    juce::var request (const char* method, const juce::var& params)
    {
        // through text, as it travels: a number that does not survive the trip is found here
        return juce::JSON::parse (juce::JSON::toString (protocol.handle (object ({ { "jsonrpc", "2.0" }, { "id", 1 }, { "method", method }, { "params", params } })), true))["result"];
    }
    // The answer, or void when it was refused; `said` is its text.
    juce::var call (const char* tool, const juce::var& args = object ({}))
    {
        const auto r = request ("tools/call", object ({ { "name", tool }, { "arguments", args } }));
        said = r["content"][0]["text"].toString();
        evidence = r["content"].size() > 1 ? r["content"][r["content"].size() - 1]["text"].toString().fromFirstOccurrenceOf ("evidence: ", false, false).upToFirstOccurrenceOf (" ", false, false) : juce::String();
        return (bool) r["isError"] ? juce::var() : juce::JSON::parse (said);
    }
    juce::var one (const juce::String& id, const juce::var& value) { auto v = object ({}); v.getDynamicObject()->setProperty (juce::Identifier (id), value); return object ({ { "values", v } }); }
    juce::String verdict (const juce::String& claim, const juce::String& from, const char* path, const char* op, const juce::var& value)
    {
        juce::Array<juce::var> list { object ({ { "claim", claim }, { "evidence", from }, { "path", path }, { "op", op }, { "value", value } }) };
        return call ("check_claims", object ({ { "claims", list } }))["claims"][0]["verdict"].toString();
    }

    void describes()
    {
        std::printf ("[1] what the server says of the plugin\n");
        const auto hello = request ("initialize", object ({ { "protocolVersion", "2025-06-18" } }));
        const auto about = call ("describe_plugin");
        check (hello["serverInfo"]["name"].toString().isNotEmpty() && hello["instructions"].toString().contains ("check_claims"), "it introduces itself and names check_claims");
        check (about["name"].toString() == server.processor().getName() && about["guide"].toString().length() > 200, "describe_plugin gives the name and the guide");
        check (request ("tools/list", {})["tools"].size() == 12, "it has 12 tools");
    }

    void parameters()
    {
        std::printf ("[2] every parameter, set as an agent sets it\n");
        call ("reset_parameters");
        const auto list = call ("list_parameters")["parameters"];
        check (list.size() == server.processor().getParameters().size() && list.size() > 0, "list_parameters has all " + juce::String (list.size()));
        juce::StringArray wrongNumber, wrongText, notReset;
        const auto start = server.state();
        for (const auto& p : *list.getArray())
        {
            const auto id = p["id"].toString();
            auto* real = dynamic_cast<juce::RangedAudioParameter*> (parameterOf (id));
            for (const float place : { 0.0f, 0.31f, 0.77f, 1.0f })
            {
                float target = 0.0f;
                juce::String text;
                juce::var plain;
                onMessageThread ([&]
                {
                    target = real->convertTo0to1 (real->convertFrom0to1 (place)); // on a step the parameter has
                    text = real->getText (target, 64).trim();
                    plain = p["choices"].isArray() ? juce::var ((int) std::lround (real->convertFrom0to1 (target))) : p["value"].isBool() ? juce::var (target >= 0.5f) : juce::var ((double) real->convertFrom0to1 (target));
                });
                const auto byNumber = call ("set_parameters", one (id, plain));
                if (byNumber.isVoid() || std::fabs (real->getValue() - target) > 2e-3f) wrongNumber.addIfNotAlreadyThere (id + " " + plain.toString() + (byNumber.isVoid() ? ": " + said : juce::String()));
                const auto byText = call ("set_parameters", one (id, text));
                juce::String back;
                onMessageThread ([&] { back = real->getText (real->getValue(), 64).trim(); });
                if (byText.isVoid() || back != text) wrongText.addIfNotAlreadyThere (id + " '" + text + "'" + (byText.isVoid() ? " refused" : " became '" + back + "'"));
            }
            call ("reset_parameters");
            if (server.state() != start) notReset.addIfNotAlreadyThere (id);
        }
        check (wrongNumber.isEmpty(), "each takes a number in its own unit" + (wrongNumber.isEmpty() ? juce::String() : ": not " + wrongNumber.joinIntoString ("; ").substring (0, 300)));
        check (wrongText.isEmpty(), "each takes the text it shows, or its choice's name" + (wrongText.isEmpty() ? juce::String() : ": not " + wrongText.joinIntoString ("; ").substring (0, 300)));
        check (notReset.isEmpty(), "reset_parameters puts each back" + (notReset.isEmpty() ? juce::String() : ": not " + notReset.joinIntoString (", ").substring (0, 300)));
    }

    void refusals()
    {
        std::printf ("[3] a wrong name or value changes nothing\n");
        const auto start = server.state();
        const auto first = call ("list_parameters")["parameters"][0]["id"].toString();
        auto mixed = one (first, "no such value 12345678");
        const bool refused = call ("set_parameters", mixed).isVoid();
        check (refused && server.state() == start, "a value it cannot take is refused: " + said.substring (0, 90));
        check (call ("set_parameters", one (first + "x", 0.0)).isVoid() && said.contains ("Did you mean") && said.contains (first), "an invented id is refused with the real one");
        auto both = call ("list_parameters")["parameters"];
        auto pair = object ({});
        put (pair, "invented_setting", 1);
        for (const auto& p : *both.getArray())
            if (! p["choices"].isArray() && ! p["value"].isBool()) { pair.getDynamicObject()->setProperty (juce::Identifier (p["id"].toString()), p["max"]); break; }
        check (call ("set_parameters", object ({ { "values", pair } })).isVoid() && server.state() == start, "one wrong id in a list: none is set");
        check (call ("load_preset", object ({ { "preset", "no such preset" } })).isVoid() && server.state() == start, "an invented preset is refused");
        check (call ("list_parameters", object ({ { "filter", "a" } })).isVoid() && said.contains ("no argument 'filter'"), "an argument the tool has not is refused, not ignored");
        check (call ("render_audio").isVoid() && said.contains ("render"), "an invented tool is refused with the real ones");
    }

    void presets()
    {
        std::printf ("[4] presets\n");
        const auto list = call ("list_presets")["presets"];
        juce::StringArray wrong;
        for (const auto& p : *list.getArray())
        {
            const auto before = server.state();
            const auto r = call ("load_preset", object ({ { "preset", p["name"] } }));
            if (r["preset"].toString() != p["name"].toString() || (r["changed"].size() > 0) != (server.state() != before)) wrong.add (p["name"].toString());
        }
        check (list.size() > 0 && wrong.isEmpty(), "each of " + juce::String (list.size()) + " loads by its name and says what it changed" + (wrong.isEmpty() ? juce::String() : ": not " + wrong.joinIntoString (", ")));
        call ("reset_parameters");
    }

    juce::File source() { return folder.getChildFile (server.processor().getTotalNumInputChannels() == 0 ? "in.mid" : "in.wav"); }
    void makeSource()
    {
        if (source().hasFileExtension ("wav"))
        {
            Audio a;
            a.rate = 48000.0;
            a.channels.assign (2, std::vector<float> (96000, 0.0f));
            for (size_t i = 0; i < 96000; ++i)
            {
                const double t = (double) i / 48000.0, fade = std::min ({ 1.0, t / 0.05, (2.0 - t) / 0.05 });
                a.channels[0][i] = (float) (fade * (0.2 * std::sin (2.0 * M_PI * (150.0 + 400.0 * t) * t) + 0.05 * std::sin (2.0 * M_PI * 3000.0 * t))); // a sweep: it is like itself at one shift only
                a.channels[1][i] = (float) (fade * (0.2 * std::sin (2.0 * M_PI * (150.0 + 400.0 * t) * t) + 0.05 * std::sin (2.0 * M_PI * 4100.0 * t)));
            }
            write (a, source());
        }
        else
        {
            juce::MidiMessageSequence s;
            for (int i = 0; i < 4; ++i)
            {
                s.addEvent (juce::MidiMessage::noteOn (1, 57 + 3 * i, (juce::uint8) 100), 480.0 * i);
                s.addEvent (juce::MidiMessage::noteOff (1, 57 + 3 * i), 480.0 * i + 400.0);
            }
            juce::MidiFile m;
            m.setTicksPerQuarterNote (480);
            m.addTrack (s);
            juce::FileOutputStream out (source());
            m.writeTo (out);
        }
    }
    static void write (const Audio& a, const juce::File& f, int channels = 2)
    {
        std::unique_ptr<juce::OutputStream> stream (f.createOutputStream());
        auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions {}.withSampleRate (a.rate).withNumChannels (channels).withBitsPerSample (32));
        const float* data[] { a.channels[0].data(), a.channels[1].data() };
        writer->writeFromFloatArrays (data, channels, (int) a.size());
    }

    void renders()
    {
        std::printf ("[5] a render\n");
        makeSource();
        const bool synth = source().hasFileExtension ("mid");
        const char* key = synth ? "midi" : "file";
        const auto first = folder.getChildFile ("a.wav"), second = folder.getChildFile ("b.wav");
        const auto start = server.state();
        const auto r = call ("render", object ({ { key, source().getFullPathName() }, { "output", first.getFullPathName() } }));
        check (! r.isVoid() && isNumber (r["after"]["peak_dbfs"]) && isNumber (r["after"]["lufs"]), "it runs and is measured: " + (r.isVoid() ? said : r["after"]["lufs"].toString() + " LUFS, latency " + r["latency_samples"].toString()));
        call ("render", object ({ { key, source().getFullPathName() }, { "output", second.getFullPathName() } }));
        Audio a, b, in;
        const auto problem = readAudio (first, a) + readAudio (second, b);
        check (problem.isEmpty() && a.channels == b.channels, "made twice, it is the same sample for sample" + problem);
        check (server.state() == start, "it leaves the settings as they were");
        if (! synth && readAudio (source(), in).isEmpty())
        {
            // where the output matches the input best, in the 100 ms around no shift at all
            double best = 0.0;
            int shift = 0;
            for (int d = -2400; d <= 2400; ++d)
            {
                double sum = 0.0;
                for (size_t i = 24000; i < 48000; i += 3) sum += (double) in.channels[0][i] * a.channels[0][(size_t) ((int) i + d)];
                if (sum > best + 1e-9) { best = sum; shift = d; }
            }
            // a band split or a pitch corrector moves the sound a little by itself, so with a long latency the rest is measured against it
            const int latency = r["latency_samples"];
            check (best > 0.0 && (latency == 0 || std::abs (shift) <= std::max (24, latency / 4)), "its latency is taken out: the output is " + juce::String (shift) + " samples off, of " + juce::String (latency));
        }
        const auto size = source().getSize();
        check (call ("render", object ({ { key, source().getFullPathName() }, { "output", first.getFullPathName() } })).isVoid() && said.contains ("overwrite"), "a file that is there is not replaced unasked");
        if (! synth)
            check (call ("render", object ({ { key, source().getFullPathName() }, { "output", source().getFullPathName() }, { "overwrite", true } })).isVoid() && source().getSize() == size, "the input is never written over");
        if (const auto link = folder.getChildFile ("link"); folder.createSymbolicLink (link, true))
        {
            check (call ("render", object ({ { key, link.getChildFile (source().getFileName()).getFullPathName() }, { "output", (synth ? link.getChildFile (first.getFileName()) : source()).getFullPathName() }, { "overwrite", ! synth } })).isVoid() && source().getSize() == size, "nor through a linked folder");
            link.deleteFile();
        }
        if (! synth)
        {
            const auto level = [&] (double tail) { return (double) call ("render", object ({ { key, source().getFullPathName() }, { "tail_seconds", tail } }))["before"]["rms_dbfs"]; };
            const double drop = level (0.0) - level (6.0);
            check (std::fabs (drop - 6.02) < 0.05, "before is measured over the same length as after: 2 s of sound in 8 s are " + juce::String (drop, 2) + " dB lower");
            const auto mono = folder.getChildFile ("mono.wav");
            Audio one = in;
            one.channels[1] = one.channels[0];
            write (one, mono, 1);
            const auto m = call ("render", object ({ { key, mono.getFullPathName() } }));
            check (! m.isVoid() && ! juce::JSON::toString (m["new_findings"]).contains ("dual_mono") && m["looked_for"].size() > 5, "a mono file is not given a fault for being mono");
        }
        if (! synth)
        {
            const auto cut = folder.getChildFile ("cut.wav");
            Audio half = in;
            for (auto& c : half.channels) { c.resize (48000); c.back() = 0.3f; }
            write (half, cut);
            const auto c = call ("render", object ({ { key, cut.getFullPathName() }, { "tail_seconds", 1.0 } }));
            // a plugin that changes the sound may well add a click of its own, an echo of this one say
            check (! c.isVoid() && (! (bool) c["sound_unchanged"] || c["new_findings"].size() == 0), (bool) c["sound_unchanged"] ? "a file cut off mid-sound that comes out as it was has no new fault" : "a file cut off mid-sound renders (the sound is changed, so its faults are not compared)");
        }
        const auto some = call ("list_parameters")["parameters"][0]["id"].toString();
        onMessageThread ([&] { auto* p = parameterOf (some); p->setValueNotifyingHost (p->getValue() > 0.5f ? 0.0f : 1.0f); });
        const auto back = call ("reset_parameters", object ({ { "ids", juce::Array<juce::var> { some } } }));
        check (back["set"].size() == 1 && ! juce::JSON::toString (back["also_moved"]).contains ("\"" + some + "\""), "reset_parameters reports the one it was asked for as set");
        if (extras.readings != nullptr) check (! r["plugin_says"].isVoid(), "the plugin's own reading comes with it");
        const auto stems = call ("check_stems", object ({ { "files", juce::Array<juce::var> { first.getFullPathName() } } }));
        check (! stems.isVoid() && stems["looked_for"].size() > 5 && stems["not_looked_for"].toString().isNotEmpty(), "check_stems reads the result and says what it looked for");
    }

    void claims()
    {
        std::printf ("[6] a claim is held to the answer\n");
        const char* key = source().hasFileExtension ("mid") ? "midi" : "file";
        const auto r = call ("render", object ({ { key, source().getFullPathName() } }));
        const auto from = evidence;
        const double peak = r["after"]["peak_dbfs"];
        const auto text = "It peaks at " + juce::String (peak, 2) + " dBFS";
        check (from.startsWith ("E") && verdict (text, from, "after.peak_dbfs", "=", peak) == "confirmed", "the measured number is confirmed");
        check (verdict ("It peaks at " + juce::String (peak + 3.0, 2) + " dBFS", from, "after.peak_dbfs", "=", peak + 3.0) == "contradicted", "a wrong one is contradicted");
        check (verdict ("It peaks at " + juce::String (peak + 3.0, 2) + " dBFS", from, "after.peak_dbfs", "=", peak) == "unsupported", "a sentence with another number than the one checked is not let through");
        const auto two = call ("check_claims", object ({ { "claims", juce::Array<juce::var> { object ({ { "claim", text + " and was 77.7 dB louder before" }, { "evidence", from }, { "path", "after.peak_dbfs" }, { "value", peak } }) } } }));
        check (two["claims"][0]["numbers_not_checked"].size() == 1 && ! (bool) two["all_confirmed"], "a second number that nobody checked is named");
        check (verdict (text, "E9999", "after.peak_dbfs", "=", peak) == "unsupported" && verdict (text, from, "after.sparkle", "=", peak) == "unsupported", "invented evidence and invented fields support nothing");
        const auto id = call ("list_parameters")["parameters"][0];
        onMessageThread ([&] { auto* p = parameterOf (id["id"].toString()); p->setValueNotifyingHost (p->getValue() > 0.5f ? 0.0f : 1.0f); });
        check (verdict (text, from, "after.peak_dbfs", "=", peak) == "stale", "after a setting has moved it is stale");
        call ("reset_parameters");
        check (verdict (text, from, "after.peak_dbfs", "=", peak) == "confirmed", "and holds again once the setting is back");
        source().appendText ("x");
        check (verdict (text, from, "after.peak_dbfs", "=", peak) == "stale", "a file that has changed makes it stale too");
    }
    juce::AudioProcessorParameter* parameterOf (const juce::String& id)
    {
        for (auto* p : server.processor().getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (p); r != nullptr && r->paramID == id) return p;
        return nullptr;
    }
};
inline int selfTest (const Extras& extras) { return SelfTest (extras).run(); }
} // namespace pmcp
