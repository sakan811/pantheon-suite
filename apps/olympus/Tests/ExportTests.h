// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [105] Export you can name and measure (P6 slice 1): `export_mix` writes the float mix as named files. With no level change, no dither and
// no ranges it is the render's own bytes at that depth; a loudness target measures on target on the file that was written, and stops at the
// true-peak ceiling; ranges are cut sample-exactly; dither is off unless asked, triangular and repeatable; every refusal says why and leaves
// the folder as it was; a cancel leaves no file and keeps the old ones; dry_run renders nothing.
namespace exportcheck
{
inline juce::File tone (const char* name, float level, int frames = 96000)
{
    juce::AudioBuffer<float> b (2, frames);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < frames; ++i)
            b.setSample (ch, i, level * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * (double) i / 48000.0));
    auto file = tempFolder().getChildFile (juce::String ("export-") + name + ".wav");
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
    writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return file;
}

inline void build (olympus::Session& s, float level, juce::String& err)
{
    olympus::Editor ed (s);
    ed.addTrack (tone ("tone", level), "Tone", err);
}

inline int fileCount (const juce::File& dir)
{
    return dir.isDirectory() ? dir.getNumberOfChildFiles (juce::File::findFiles, "*") : 0;
}

inline juce::MemoryBlock bytesOf (const juce::File& f)
{
    juce::MemoryBlock b;
    f.loadFileAsData (b);
    return b;
}

// the LUFS and true peak of a file, measured here, not read from the tool's answer
inline olympus::analyze::detail::LoudnessAndPeaks measure (const juce::File& f)
{
    if (! f.existsAsFile())
        return {};
    double rate = 0.0;
    const auto b = readWav (f, &rate);
    return olympus::analyze::detail::computeLoudnessAndPeaks (b, rate, true);
}
} // namespace exportcheck

inline void exportChecks()
{
    using namespace exportcheck;
    using olympus::Session;
    namespace ex = olympus::exportmix;
    std::printf ("[105] Export: no level change is the render's own bytes at 16 and 24 bits; a target of -14 LUFS measures -14 +-0.1 on the file; "
                 "a hot target stops at the ceiling; a true-peak target; ranges are sample-exact; dither is off by default, triangular and repeatable; "
                 "refusals name the reason and change nothing; a cancel leaves no file; dry_run renders nothing; 89 tools\n");
    const auto root = tempFolder().getChildFile ("export");
    root.deleteRecursively();
    root.createDirectory();
    juce::String err;

    // 1. the render's own bytes: master_24 / bits 16 without dither or a target equals render_stems' mix at that depth
    {
        Session s;
        insertcheck::prepare (s);
        build (s, 0.2f, err);
        olympus::McpServer server (s);
        for (const int bits : { 16, 24 })
        {
            const auto direct = root.getChildFile ("direct" + juce::String (bits));
            const auto out = root.getChildFile ("parity" + juce::String (bits));
            const auto render = toolJson (toolCall (server, "render_stems", "{\"folder\":\"" + direct.getFullPathName().replace ("\\", "\\\\") + "\",\"bits\":" + juce::String (bits) + "}"));
            const auto ex1 = toolCall (server, "export_mix", "{\"folder\":\"" + out.getFullPathName().replace ("\\", "\\\\") + "\",\"bits\":" + juce::String (bits) + "}");
            test::check (! (bool) ex1["isError"] && bytesOf (out.getChildFile ("mix.wav")) == bytesOf (juce::File (render["mix"].toString())) && fileCount (out) == 1,
                         test::fmt ("%d bits, no dither, no target, no ranges: mix.wav has the render's bytes and is the only file", bits));
        }
    }

    // 2. a loudness target: -14 LUFS on the file that was written, and the answer says the same
    {
        Session s;
        insertcheck::prepare (s);
        build (s, 0.1f, err);
        olympus::McpServer server (s);
        const auto out = root.getChildFile ("lufs");
        const auto r = toolJson (toolCall (server, "export_mix", "{\"folder\":\"" + out.getFullPathName() + "\",\"profile\":\"streaming\"}"));
        const auto m = measure (out.getChildFile ("mix.wav"));
        const double said = (double) r["files"][0]["analysis"]["integrated_lufs"];
        test::check (std::abs (m.integratedLufs - -14.0) <= 0.1, test::fmt ("streaming: the file measures %.2f LUFS (want -14 +-0.1)", m.integratedLufs));
        test::check (std::abs (said - m.integratedLufs) < 0.05 && ! (bool) r["files"][0]["limited_by_ceiling"] && (int) r["settings"]["bits"] == 24,
                     test::fmt ("the answer says %.2f LUFS, 24 bits, not limited", said));
    }

    // 3. a hot target stops at the ceiling and says so; a true-peak target lands on it
    {
        Session s;
        insertcheck::prepare (s);
        build (s, 0.5f, err);
        olympus::McpServer server (s);
        const auto out = root.getChildFile ("hot");
        const auto r = toolJson (toolCall (server, "export_mix", "{\"folder\":\"" + out.getFullPathName() + "\",\"normalise_to\":{\"lufs\":-1},\"ceiling_db\":-2}"));
        const auto m = measure (out.getChildFile ("mix.wav"));
        test::check ((bool) r["files"][0]["limited_by_ceiling"] && std::abs (m.truePeakDb - -2.0) <= 0.1 && m.integratedLufs < -1.5,
                     test::fmt ("-1 LUFS with a -2 dBTP ceiling: limited, the peak is %.2f dBTP and the loudness %.2f LUFS", m.truePeakDb, m.integratedLufs));
        const auto out2 = root.getChildFile ("peak");
        toolCall (server, "export_mix", "{\"folder\":\"" + out2.getFullPathName() + "\",\"normalise_to\":{\"true_peak_db\":-6}}");
        const auto m2 = measure (out2.getChildFile ("mix.wav"));
        test::check (std::abs (m2.truePeakDb - -6.0) <= 0.1, test::fmt ("a true-peak target of -6 dBTP measures %.2f", m2.truePeakDb));
    }

    // 4. ranges: named files, sample-exact cuts of the float mix
    {
        Session s;
        insertcheck::prepare (s);
        build (s, 0.2f, err);
        olympus::McpServer server (s);
        const auto whole = root.getChildFile ("whole");
        toolCall (server, "export_mix", "{\"folder\":\"" + whole.getFullPathName() + "\",\"profile\":\"float\"}");
        const auto full = readWav (whole.getChildFile ("mix.wav"));
        const auto out = root.getChildFile ("ranges");
        const auto r = toolJson (toolCall (server, "export_mix", "{\"folder\":\"" + out.getFullPathName() + "\",\"profile\":\"float\",\"ranges\":"
                                           "[{\"name\":\"verse\",\"start_seconds\":0.25,\"end_seconds\":0.75},{\"start_seconds\":1.0,\"end_seconds\":1.5}]}"));
        const auto verse = readWav (out.getChildFile ("verse.wav"));
        const auto second = readWav (out.getChildFile ("range-2.wav"));
        bool same = verse.getNumSamples() == 24000 && second.getNumSamples() == 24000 && full.getNumSamples() >= 72000;
        for (int i = 0; same && i < 24000; ++i)
            same = verse.getSample (0, i) == full.getSample (0, 12000 + i) && second.getSample (1, i) == full.getSample (1, 48000 + i);
        test::check (same && fileCount (out) == 2 && (int) r["files"][0]["start_samples"] == 12000 && (int) r["files"][1]["end_samples"] == 72000,
                     "two ranges: verse.wav and range-2.wav are 24000 samples each and equal the mix's samples 12000 and 48000 on, and only they are written");
    }

    // 5. dither: off is the undithered file; on stays within 1.5 steps of it, has no bias, and is the same twice
    {
        Session s;
        insertcheck::prepare (s);
        build (s, 0.2f, err);
        olympus::McpServer server (s);
        const auto plain = root.getChildFile ("plain");
        const auto exact = root.getChildFile ("exact");
        const auto d1 = root.getChildFile ("dither1");
        const auto d2 = root.getChildFile ("dither2");
        const auto base = [&] (const juce::File& f, const char* extra) { return "{\"folder\":\"" + f.getFullPathName() + "\",\"profile\":\"float\",\"bits\":" + extra + "}"; };
        toolCall (server, "export_mix", base (plain, "16,\"dither\":false"));
        toolCall (server, "export_mix", base (exact, "32"));
        toolCall (server, "export_mix", base (d1, "16,\"dither\":true"));
        toolCall (server, "export_mix", base (d2, "16,\"dither\":true"));
        // against the float mix itself: the dithered file is within 1.5 steps (one of dither, half of rounding) and has no bias
        const auto a = readWav (exact.getChildFile ("mix.wav"));
        const auto b = readWav (d1.getChildFile ("mix.wav"));
        double worst = 0.0, sum = 0.0;
        int differing = 0;
        const int n = juce::jmin (a.getNumSamples(), b.getNumSamples());
        const auto u = readWav (plain.getChildFile ("mix.wav"));
        for (int i = 0; i < n; ++i)
        {
            const double e = (double) (b.getSample (0, i) - a.getSample (0, i)) * 32768.0;
            worst = juce::jmax (worst, std::abs (e));
            sum += e;
            differing += b.getSample (0, i) != u.getSample (0, i);
        }
        test::check (n > 0 && worst <= 1.51 && std::abs (sum / n) < 0.1 && differing > n / 4,
                     test::fmt ("dither on: worst %.2f steps from the float mix, mean %.3f, %d of %d samples differ from the undithered file", worst, sum / juce::jmax (1, n), differing, n));
        test::check (bytesOf (d1.getChildFile ("mix.wav")) == bytesOf (d2.getChildFile ("mix.wav")) && bytesOf (d1.getChildFile ("mix.wav")) != bytesOf (plain.getChildFile ("mix.wav")),
                     "two dithered exports are the same bytes, and differ from the undithered one");
        const auto cd = root.getChildFile ("cd");
        toolCall (server, "export_mix", "{\"folder\":\"" + cd.getFullPathName() + "\",\"profile\":\"cd_16\"}");
        test::check (bytesOf (cd.getChildFile ("mix.wav")) == bytesOf (d1.getChildFile ("mix.wav")), "the cd_16 profile is 16 bits with dither");
    }

    // 6. refusals: each names the reason, and the folder stays as it was (nothing is made)
    {
        Session s;
        insertcheck::prepare (s);
        build (s, 0.2f, err);
        olympus::McpServer server (s);
        const auto out = root.getChildFile ("refused");
        const auto path = out.getFullPathName();
        const auto refused = [&] (const juce::String& args, const juce::String& needle)
        {
            const auto r = toolCall (server, "export_mix", "{\"folder\":\"" + path + "\"," + args + "}");
            return (bool) r["isError"] && toolText (r).contains (needle);
        };
        test::check (refused ("\"profile\":\"vinyl\"", "float, master_24, cd_16, streaming"), "an unknown profile lists the profiles");
        test::check (refused ("\"bits\":32,\"dither\":true", "Dither is for 16 or 24 bits"), "dither at 32 bits is refused with the fix");
        test::check (refused ("\"normalise_to\":{\"lufs\":-14,\"true_peak_db\":-1}", "exactly one of"), "two targets are refused");
        test::check (refused ("\"normalise_to\":{\"lufs\":6}", "from -60 to 0"), "a target above 0 is refused");
        test::check (refused ("\"ranges\":[{\"start_seconds\":0,\"end_seconds\":99}]", "the mix is 2.000 s long"), "a range past the end names the mix's length");
        test::check (refused ("\"ranges\":[{\"start_seconds\":1,\"end_seconds\":1}]", "'end_seconds' after it"), "an empty range is refused");
        test::check (refused ("\"ranges\":[{\"name\":\"a\",\"start_seconds\":0,\"end_seconds\":1},{\"name\":\"a\",\"start_seconds\":1,\"end_seconds\":2}]", "used twice"), "a repeated name is refused");
        test::check (refused ("\"ranges\":[{\"name\":\"../x\",\"start_seconds\":0,\"end_seconds\":1}]", "not a plain file name"), "a name that is a path is refused");
        test::check (refused ("\"tail_seconds\":2,\"normalise_to\":{\"lufs\":-14},\"ranges\":[{\"name\":\"quiet\",\"start_seconds\":2.5,\"end_seconds\":3.5}]", "is silent"),
                     "a range in the silent tail cannot be normalised: refused, and says so");
        test::check (refused ("\"tail_seconds\":61", "'tail_seconds' must be a number from 0 to 60"), "a tail over 60 s is refused");
        juce::String many = "\"ranges\":[";
        for (int i = 0; i < 65; ++i)
            many << (i > 0 ? "," : "") << "{\"start_seconds\":0,\"end_seconds\":1}";
        many << "]";
        test::check (refused (many, "At most 64 ranges"), "65 ranges are refused");
        {
            // a mix over two hours (the clip is stretched in place; nothing is rendered): refused with the way out
            Session longSession;
            insertcheck::prepare (longSession);
            build (longSession, 0.2f, err);
            longSession.tracks[0]->clips[0].length = (juce::int64) 48000 * 7300;
            ex::Options lo;
            lo.folder = root.getChildFile ("long");
            ex::Result lr;
            juce::String lerr;
            const bool lok = ex::run (longSession, lo, lr, lerr);
            test::check (! lok && lerr.contains ("longer than two hours") && ! lo.folder.exists(), "a mix over two hours is refused before anything is rendered: " + lerr.toStdString());
        }
        test::check (! out.exists() || fileCount (out) == 0, "no refusal wrote a file");
    }

    // 6b. a range shorter than a loudness block (200 ms) still gets a reading and lands on the target
    {
        Session s;
        insertcheck::prepare (s);
        build (s, 0.1f, err);
        olympus::McpServer server (s);
        const auto out = root.getChildFile ("blip");
        const auto r = toolCall (server, "export_mix", "{\"folder\":\"" + out.getFullPathName() + "\",\"normalise_to\":{\"lufs\":-14},\"ranges\":[{\"name\":\"blip\",\"start_seconds\":0.5,\"end_seconds\":0.7}]}");
        const auto m = measure (out.getChildFile ("blip.wav"));
        test::check (! (bool) r["isError"] && std::abs (m.integratedLufs - -14.0) <= 0.5,
                     test::fmt ("a 200 ms range with a -14 LUFS target: %s, measures %.2f LUFS", (bool) r["isError"] ? toolText (r).substring (0, 120).toRawUTF8() : "written", m.integratedLufs));
    }

    // 7. a cancel leaves no file and keeps the files that were there; a late cancel too
    {
        Session s;
        insertcheck::prepare (s);
        build (s, 0.2f, err);
        const auto out = root.getChildFile ("cancel");
        out.createDirectory();
        out.getChildFile ("mix.wav").replaceWithText ("old");
        ex::Options o;
        o.folder = out;
        o.profile = "streaming";
        ex::Result r;
        bool ok = ex::run (s, o, r, err, [] (float) { return false; });
        test::check (ok && r.stopped && fileCount (out) == 1 && out.getChildFile ("mix.wav").loadFileAsString() == "old", "a cancel at the start: stopped, the old mix.wav is untouched, no other file");
        o.ranges = { { "a", 0.0, 1.0 }, { "b", 1.0, 2.0 } };
        ok = ex::run (s, o, r, err, [] (float f) { return f < 0.75f; });
        test::check (ok && r.stopped && fileCount (out) == 1 && out.getChildFile ("mix.wav").loadFileAsString() == "old", "a cancel after the render: stopped, the old mix.wav is untouched, no .part file left");
        o.ranges.clear();
        ok = ex::run (s, o, r, err);
        test::check (ok && ! r.stopped && fileCount (out) == 1 && out.getChildFile ("mix.wav").getSize() > 1000, "without a cancel it replaces mix.wav with the export");
    }

    // 8. dry_run: the plan, rendering nothing, writing nothing, and which files it would replace
    {
        Session s;
        insertcheck::prepare (s);
        build (s, 0.2f, err);
        olympus::McpServer server (s);
        const auto out = root.getChildFile ("dry");
        out.createDirectory();
        out.getChildFile ("verse.wav").replaceWithText ("old");
        const auto r = toolJson (toolCall (server, "export_mix", "{\"folder\":\"" + out.getFullPathName() + "\",\"profile\":\"streaming\",\"dry_run\":true,\"ranges\":"
                                           "[{\"name\":\"verse\",\"start_seconds\":0,\"end_seconds\":1},{\"name\":\"chorus\",\"start_seconds\":1,\"end_seconds\":2}]}"));
        test::check ((bool) r["dry_run"] && r["files"].size() == 2 && (bool) r["files"][0]["overwrites_existing_file"] && ! (bool) r["files"][1]["overwrites_existing_file"]
                         && ! r["files"][0].hasProperty ("analysis") && fileCount (out) == 1 && out.getChildFile ("verse.wav").loadFileAsString() == "old",
                     "dry_run lists verse.wav (replaced) and chorus.wav (new) without an analysis and writes nothing");
    }

    // 9. the server lists 89 tools, export_mix among them
    {
        Session s;
        olympus::McpServer server (s);
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":105,\"method\":\"tools/list\"}", req);
        const auto tools = server.handle (req)["result"]["tools"];
        bool named = false;
        if (tools.getArray() != nullptr)
            for (const auto& t : *tools.getArray())
                named = named || t["name"].toString() == "export_mix";
        test::check (tools.getArray() != nullptr && tools.getArray()->size() == 89 && named, "the server lists 89 tools, export_mix among them");
    }
}
