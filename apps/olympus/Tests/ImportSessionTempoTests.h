// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "ImportSessionClipTests.h"

// [145] import_session, tempo and meter changes of a DAWproject: holds, glides and jumps come into an empty project with everything at its beat; a
// change Olympus cannot hold is named and never refuses the import; a project with tracks keeps its tempo, and a warped clip follows that one.
// A fader or pan line runs in beats under them.
inline void importSessionTempoChecks()
{
    using namespace importcheck;
    using olympus::Session;
    std::printf ("[145] import_session, tempo and meter changes of a DAWproject: holds, ramps, jumps and meters on bar lines come in, clips, notes and markers at their beats; what cannot be held is named; a project with tracks keeps its tempo; fader and pan lines run in beats\n");
    const auto root = tempFolder().getChildFile ("import-tempo");
    root.deleteRecursively();
    root.createDirectory();
    const auto near2 = [] (juce::int64 a, double b) { return std::abs ((double) a - b) <= 2.0; };
    const auto sounds = clickFile (root, "sounds.wav", 4 * 48000, { 0.5, 2.5 });
    const std::vector<ZipItem> items { { "audio/sounds.wav", sounds } };
    const auto curve = [] (const juce::String& points, const juce::String& attributes = "unit=\"bpm\"") { return "<TempoAutomation " + attributes + "><Target parameter=\"idTempo\"/>" + points + "</TempoAutomation>"; };
    const auto meters = [] (const juce::String& points) { return "<TimeSignatureAutomation><Target parameter=\"id1\"/>" + points + "</TimeSignatureAutomation>"; };
    const juce::String structure = audioTrack ("t1", "A") + "<Track contentType=\"notes\" id=\"t2\" name=\"Keys\"><Channel role=\"regular\"/></Track>" + audioTrack ("t3", "Seconds");
    const juce::String plain = "<Audio channels=\"2\" duration=\"4\" sampleRate=\"48000\"><File path=\"audio/sounds.wav\"/></Audio>";
    const auto isPoint = [] (const Session& s, size_t i, double beat, double bpm, bool ramp)
    { return i < s.tempo.points.size() && std::abs (s.tempo.points[i].beat - beat) < 1.0e-6 && std::abs (s.tempo.points[i].bpm - bpm) < 1.0e-6 && s.tempo.points[i].ramp == ramp; };

    // 1. a hold: 120 bpm for 8 beats (4 s), then 60; what comes after lies at its beat, and a clip in seconds keeps its seconds
    {
        const auto file = makeFile (root, "hold", tempo (120), structure,
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"12\" duration=\"2\">" + plain + "</Clip></Clips>")
                + lane ("t2", "<Clips><Clip time=\"12\" duration=\"4\"><Notes><Note time=\"1\" duration=\"1\" channel=\"0\" key=\"60\" vel=\"1\"/></Notes></Clip></Clips>")
                + "<Lanes track=\"t3\" timeUnit=\"seconds\"><Clips><Clip time=\"3\" duration=\"2\" playStart=\"0.25\">" + plain + "</Clip></Clips></Lanes></Lanes>"
                + "<Markers><Marker time=\"10\" name=\"Slow\"/></Markers>" + curve ("<RealPoint time=\"0\" value=\"120\" interpolation=\"hold\"/><RealPoint time=\"8\" value=\"60\"/>"),
            items);
        Session s;
        olympus::McpServer server (s);
        const auto dry = toolJson (toolCall (server, "import_session", importArgs (file, true)));
        const auto r = toolCall (server, "import_session", importArgs (file));
        const bool in = ! (bool) r["isError"] && s.tracks.size() == 3 && s.tracks[0]->clips.size() == 1 && s.tracks[1]->midiClips.size() == 1 && s.tracks[2]->clips.size() == 1 && s.markers.size() == 1;
        test::check (in && s.tempo.points.size() == 2 && isPoint (s, 0, 0, 120, false) && isPoint (s, 1, 8, 60, false), "a tempo that changes from 120 to 60 at beat 8 comes in: " + toolText (r).substring (0, 200));
        if (in)
        {
            test::check (near2 (s.tracks[0]->clips[0].start, 384000.0) && near2 (s.tracks[0]->clips[0].length, 96000.0), test::fmt ("a clip at beat 12, 2 beats long, is at 8 s for 2 s: %lld, %lld", (long long) s.tracks[0]->clips[0].start, (long long) s.tracks[0]->clips[0].length));
            const auto& m = s.tracks[1]->midiClips[0];
            test::check (near2 (m.start, 384000.0) && near2 (m.length, 192000.0) && m.notes.size() == 1 && std::abs (m.notes[0].startBeat - 1.0) < 1.0e-9, "a note clip at beat 12 is at 8 s for 4 s, its note on its beat");
            test::check (near2 (s.markers[0].start, 288000.0), "a marker at beat 10 is at 6 s");
            const auto& c = s.tracks[2]->clips[0];
            test::check (near2 (c.start, 144000.0) && near2 (c.length, 96000.0) && near2 (c.offset, 12000.0), test::fmt ("a clip in seconds, across the change, is at 3 s for 2 s from 0.25 s: %lld, %lld, %lld", (long long) c.start, (long long) c.length, (long long) c.offset));
        }
        test::check (! skippedText (toolJson (r)).contains ("tempo") && skippedText (dry) == skippedText (toolJson (r)) && std::abs ((double) dry["tempo_bpm"] - 120.0) < 1.0e-9, "and is not named as left out, in the dry run or the import: " + skippedText (toolJson (r)));
        test::check (! (bool) toolCall (server, "undo", "{}")["isError"] && s.tracks.empty() && s.tempo.points.size() == 1, "one undo takes the tempo out too");
    }

    // 2. a ramp, with a warped clip across it: the clicks of the file at their beats
    {
        const auto file = makeFile (root, "ramp", tempo (120), structure,
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"2\" duration=\"8\" contentTimeUnit=\"beats\">" + warps ("audio/sounds.wav", { { 0, 0 }, { 8, 4.0 } }) + "</Clip></Clips>") + "</Lanes>"
                + curve ("<RealPoint time=\"0\" value=\"120\" interpolation=\"linear\"/><RealPoint time=\"12\" value=\"60\" interpolation=\"hold\"/>"),
            items);
        Session s;
        olympus::McpServer server (s);
        const auto r = toolCall (server, "import_session", importArgs (file));
        test::check (! (bool) r["isError"] && s.tempo.points.size() == 2 && isPoint (s, 0, 0, 120, true) && isPoint (s, 1, 12, 60, false), "a glide from 120 to 60 over 12 beats comes in as a ramp");
        if (! s.tracks.empty() && s.tracks[0]->clips.size() == 1)
        {
            const auto& c = s.tracks[0]->clips[0];
            const double a = clickErrorMs (s, 0, s.tempo.beatsToSamples (3.0)), b = clickErrorMs (s, 0, s.tempo.beatsToSamples (7.0));
            test::check (c.isStretched() && near2 (c.start, s.tempo.beatsToSamples (2.0)) && near2 (c.start + c.length, s.tempo.beatsToSamples (10.0)) && std::abs (a) <= 5.0 && std::abs (b) <= 5.0,
                         test::fmt ("a warped clip over the glide follows it: its clicks at beats 3 and 7 within 5 ms: %.2f, %.2f ms", a, b));
        }
        else
            test::check (false, "a warped clip over the glide comes in");
    }

    // 3. a jump out of a ramp, a curve that starts after beat 0, and one whose times are seconds
    {
        const auto mapOf = [&] (const juce::String& name, const juce::String& extra, Session& s)
        {
            olympus::McpServer server (s);
            return toolCall (server, "import_session", importArgs (makeFile (root, name, tempo (120), structure, "<Lanes timeUnit=\"beats\"/>" + extra, {})));
        };
        Session jump, late, seconds;
        mapOf ("jump", curve ("<RealPoint time=\"0\" value=\"120\" interpolation=\"linear\"/><RealPoint time=\"4\" value=\"60\" interpolation=\"linear\"/><RealPoint time=\"4\" value=\"100\" interpolation=\"hold\"/>"), jump);
        test::check (jump.tempo.points.size() == 3 && isPoint (jump, 0, 0, 120, true) && isPoint (jump, 1, 4.0 - 1.0 / 1920.0, 60, false) && isPoint (jump, 2, 4, 100, false),
                     "a ramp that ends at 60 and jumps to 100 at beat 4 keeps both, the end one tick before");
        const auto lateNamed = skippedText (toolJson (mapOf ("late", curve ("<RealPoint time=\"4\" value=\"90\"/><RealPoint time=\"8\" value=\"100\"/>"), late)));
        test::check (late.tempo.points.size() == 3 && isPoint (late, 0, 0, 90, false) && isPoint (late, 1, 4, 90, false) && isPoint (late, 2, 8, 100, false), "before a first point at beat 4 its own tempo runs from beat 0");
        test::check (lateNamed.contains ("the transport's tempo 120 (the tempo curve starts with 90)"), "and the transport's 120, which it replaces, is named: " + lateNamed);
        Session same, early, twice;
        const auto sameNamed = skippedText (toolJson (mapOf ("latesame", curve ("<RealPoint time=\"4\" value=\"120\"/><RealPoint time=\"8\" value=\"100\"/>"), same)));
        const auto earlyNamed = skippedText (toolJson (mapOf ("early", curve ("<RealPoint time=\"0\" value=\"90\"/>"), early)));
        test::check (! sameNamed.contains ("transport") && ! earlyNamed.contains ("transport"), "it is not named when it is the curve's first value, nor when the curve starts at beat 0: " + sameNamed + "; " + earlyNamed);
        mapOf ("latejump", curve ("<RealPoint time=\"4\" value=\"120\"/><RealPoint time=\"4\" value=\"60\"/>"), twice);
        test::check (twice.tempo.points.size() == 2 && isPoint (twice, 0, 0, 120, false) && isPoint (twice, 1, 4, 60, false), "a curve that starts with a jump from 120 to 60 at beat 4 has 120 before it");
        mapOf ("seconds", curve ("<RealPoint time=\"0\" value=\"120\"/><RealPoint time=\"4\" value=\"60\"/><RealPoint time=\"6\" value=\"90\"/>", "unit=\"bpm\" timeUnit=\"seconds\""), seconds);
        test::check (seconds.tempo.points.size() == 3 && isPoint (seconds, 1, 8, 60, false) && isPoint (seconds, 2, 10, 90, false), "points at 4 s and 6 s are at beats 8 and 10");
    }

    // 4. meters, and what cannot be held
    {
        const auto run = [&] (const juce::String& name, const juce::String& extra, Session& s)
        {
            olympus::McpServer server (s);
            const auto r = toolCall (server, "import_session", importArgs (makeFile (root, name, tempo (110) + "<TimeSignature numerator=\"3\" denominator=\"4\"/>", structure, "<Lanes timeUnit=\"beats\"/>" + extra, {})));
            return (bool) r["isError"] ? "REFUSED: " + toolText (r) : skippedText (toolJson (r));
        };
        const auto isMeter = [] (const Session& s, size_t i, int bar, int num, int den) { return i < s.tempo.meters.size() && s.tempo.meters[i].bar == bar && s.tempo.meters[i].numerator == num && s.tempo.meters[i].denominator == den; };
        const auto point = [] (double t, int num, int den) { return "<TimeSignaturePoint time=\"" + juce::String (t) + "\" numerator=\"" + juce::String (num) + "\" denominator=\"" + juce::String (den) + "\"/>"; };
        Session good;
        auto named = run ("meters", meters (point (0, 3, 4) + point (6, 4, 4) + point (14, 6, 8)), good);
        test::check (good.tempo.meters.size() == 3 && isMeter (good, 0, 1, 3, 4) && isMeter (good, 1, 3, 4, 4) && isMeter (good, 2, 5, 6, 8) && ! named.contains ("meter"), "3/4, 4/4 from beat 6 and 6/8 from beat 14 come in at bars 1, 3 and 5: " + named);
        Session off;
        named = run ("offbar", meters (point (0, 3, 4) + point (7, 4, 4) + point (9, 5, 4) + point (14, 4, 3)), off);
        test::check (off.tempo.meters.size() == 2 && isMeter (off, 1, 4, 5, 4) && named.contains ("meter change to 4/4 at beat 7") && named.contains ("4/3") && ! named.contains ("5/4 at"),
                     "a change off the bar line and one to 4/3 are named and left out, the one on bar 4 comes in: " + named);
        Session wild;
        named = run ("wild", curve ("<RealPoint time=\"0\" value=\"110\"/><RealPoint time=\"4\" value=\"400\"/>"), wild);
        test::check (wild.tracks.size() == 3 && wild.tempo.points.size() == 1 && isPoint (wild, 0, 0, 110, false) && named.contains ("tempo changes") && named.contains ("400"), "a curve with 400 bpm is named, the transport's 110 stays and the import is accepted: " + named);
        Session unit;
        named = run ("unit", curve ("<RealPoint time=\"0\" value=\"110\"/><RealPoint time=\"4\" value=\"100\"/>", "unit=\"normalized\""), unit);
        test::check (unit.tracks.size() == 3 && unit.tempo.points.size() == 1 && named.contains ("tempo changes"), "a curve that is not in bpm is named: " + named);
        juce::String many;
        for (int i = 0; i < 1001; ++i) many << "<RealPoint time=\"" << i << "\" value=\"" << (100 + i % 2) << "\"/>";
        Session lots;
        named = run ("lots", curve (many), lots);
        test::check (lots.tracks.size() == 3 && lots.tempo.points.size() == 1 && named.contains ("tempo changes"), "a curve of 1001 points is named: " + named);
        Session badMeter;
        olympus::McpServer server (badMeter);
        const auto r = toolCall (server, "import_session", importArgs (makeFile (root, "badmeter", tempo (110) + "<TimeSignature numerator=\"4\" denominator=\"3\"/>", structure, "<Lanes timeUnit=\"beats\"/>", {})));
        test::check (! (bool) r["isError"] && badMeter.tracks.size() == 3 && isMeter (badMeter, 0, 1, 4, 4) && skippedText (toolJson (r)).contains ("4/3"), "a transport's meter of 4/3 is named, not a refusal: " + toolText (r).substring (0, 200));
    }

    // 5. a project with tracks keeps its tempo (and its own change at beat 8), and the warped clip follows that, not the file's 90 bpm
    {
        const auto file = makeFile (root, "kept", tempo (90), structure,
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"4\" duration=\"8\" contentTimeUnit=\"beats\">" + warps ("audio/sounds.wav", { { 0, 0 }, { 8, 4.0 } }) + "</Clip></Clips>") + "</Lanes>"
                + curve ("<RealPoint time=\"0\" value=\"90\"/><RealPoint time=\"6\" value=\"45\"/>"),
            items);
        Session s;
        olympus::Editor ed (s);
        juce::String err;
        ed.addTrack (sounds, "Own", err);
        ed.setTempo (8.0, 60.0, err);
        olympus::McpServer server (s, ed);
        const auto r = toolCall (server, "import_session", importArgs (file));
        const bool in = ! (bool) r["isError"] && s.tracks.size() == 4 && s.tracks[1]->clips.size() == 1;
        test::check (in && s.tempo.points.size() == 2 && isPoint (s, 0, 0, 120, false) && isPoint (s, 1, 8, 60, false) && skippedText (toolJson (r)).contains ("tempo and meter"), "a project with tracks keeps its own tempo, and that is named: " + toolText (r).substring (0, 200));
        if (in)
        {
            const auto& c = s.tracks[1]->clips[0];
            const double a = clickErrorMs (s, 1, s.tempo.beatsToSamples (5.0)), b = clickErrorMs (s, 1, s.tempo.beatsToSamples (9.0));
            test::check (near2 (c.start, 96000.0) && near2 (c.length, 4 * 24000.0 + 4 * 48000.0) && std::abs (a) <= 5.0 && std::abs (b) <= 5.0,
                         test::fmt ("the warped clip is 8 of the project's beats long, 4 at 120 and 4 at 60, its clicks at beats 5 and 9 within 5 ms: %lld, %lld, %.2f, %.2f ms", (long long) c.start, (long long) c.length, a, b));
        }
    }

    // 6. before the first meter point the transport's meter runs, when the file gives one Olympus holds; else the first point's
    {
        const auto isMeter = [] (const Session& s, size_t i, int bar, int num, int den) { return i < s.tempo.meters.size() && s.tempo.meters[i].bar == bar && s.tempo.meters[i].numerator == num && s.tempo.meters[i].denominator == den; };
        const auto run = [&] (const juce::String& name, const juce::String& signature, const juce::String& points, Session& s)
        {
            olympus::McpServer server (s);
            return skippedText (toolJson (toolCall (server, "import_session", importArgs (makeFile (root, name, tempo (110) + signature, structure, "<Lanes timeUnit=\"beats\"/>" + meters (points), {})))));
        };
        const juce::String common = "<TimeSignature numerator=\"4\" denominator=\"4\"/>", waltz = "\" numerator=\"3\" denominator=\"4\"/>";
        Session onBar, offBar, none, broken;
        auto named = run ("meterlate", common, "<TimeSignaturePoint time=\"8" + waltz, onBar);
        test::check (onBar.tempo.meters.size() == 2 && isMeter (onBar, 0, 1, 4, 4) && isMeter (onBar, 1, 3, 3, 4) && ! named.contains ("meter"), "4/4 in the transport and 3/4 from beat 8 is 4/4 for two bars, then 3/4: " + named);
        named = run ("meterlateoff", common, "<TimeSignaturePoint time=\"6" + waltz, offBar);
        test::check (offBar.tempo.meters.size() == 1 && isMeter (offBar, 0, 1, 4, 4) && named.contains ("meter change to 3/4 at beat 6 (not on a bar line of 4/4)"), "a first point off the transport's bar line is named, 4/4 stays: " + named);
        named = run ("meteronly", {}, "<TimeSignaturePoint time=\"8" + waltz, none);
        test::check (none.tempo.meters.size() == 1 && isMeter (none, 0, 1, 3, 4), "without a meter in the transport the first point's runs from bar 1: " + named);
        named = run ("meterbroken", "<TimeSignature numerator=\"4\" denominator=\"3\"/>", "<TimeSignaturePoint time=\"8" + waltz, broken);
        test::check (broken.tempo.meters.size() == 1 && isMeter (broken, 0, 1, 3, 4) && named.contains ("4/3"), "nor with one that cannot be held, which is named: " + named);
    }

    // 7. a file made to cost time: glides that need ten million places to follow, under one clip
    {
        constexpr int kPoints = 1000;
        juce::String glides;
        for (int i = 0; i < kPoints; ++i) glides << "<RealPoint time=\"" << i * 10000 << "\" value=\"" << (i % 2 == 0 ? 20 : 300) << "\" interpolation=\"linear\"/>";
        const auto file = makeFile (root, "glides", tempo (20), structure,
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"0\" duration=\"4\" name=\"Endless\" contentTimeUnit=\"beats\">" + warps ("audio/sounds.wav", { { 0, 0 }, { 1.0e7, 4.0 } }) + "</Clip></Clips>") + "</Lanes>" + curve (glides), items);
        Session s;
        olympus::McpServer server (s);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        const auto dry = toolJson (toolCall (server, "import_session", importArgs (file, true)));
        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        test::check (ms < 2000.0 && skippedText (dry).contains ("'Endless' on 'A'") && ! skippedText (dry).contains ("tempo changes") && (int) dry["clips"] == 0, test::fmt ("a clip over 999 long glides is left out and named within 2 s: %.0f ms, ", ms).c_str() + skippedText (dry));
    }

    // 8. a fader or pan line under tempo changes runs in beats, as the file has it, not evenly in time; a lane in seconds runs in seconds
    {
        const juce::String mixer = "<Track contentType=\"audio\" id=\"t1\" name=\"A\"><Channel role=\"regular\"><Pan id=\"pan1\" min=\"0\" max=\"1\" unit=\"normalized\" value=\"0.5\"/>"
                                   "<Volume id=\"vol1\" min=\"-90\" max=\"6\" unit=\"decibel\" value=\"0\"/></Channel></Track>";
        const auto points = [] (const juce::String& id, const juce::String& unit, const juce::String& inside, const juce::String& time = {})
        { return "<Points unit=\"" + unit + "\"" + time + "><Target parameter=\"" + id + "\"/>" + inside + "</Points>"; };
        const auto point = [] (double beat, double value, const char* between = "linear")
        { return "<RealPoint time=\"" + juce::String (beat) + "\" value=\"" + juce::String (value) + "\" interpolation=\"" + between + "\"/>"; };
        const auto arrangement = [&] (const juce::String& inside, const juce::String& tempoCurve) { return "<Lanes timeUnit=\"beats\">" + lane ("t1", inside) + "</Lanes>" + tempoCurve; };
        const auto bring = [&] (const juce::String& name, const juce::String& inside, const juce::String& tempoCurve, Session& s)
        {
            olympus::McpServer server (s);
            const auto file = makeFile (root, name, tempo (120), mixer, arrangement (inside, tempoCurve), {});
            const auto dry = skippedText (toolJson (toolCall (server, "import_session", importArgs (file, true))));
            const auto named = skippedText (toolJson (toolCall (server, "import_session", importArgs (file))));
            test::check (dry == named, "the dry run of " + name + " names what the import names: " + dry.substring (0, 200) + "; " + named.substring (0, 200));
            return named;
        };
        const auto laneOf = [] (const Session& s, const char* id) -> const olympus::AutomationLane*
        {
            if (! s.tracks.empty())
                for (const auto& l : s.tracks[0]->automation) if (l.targetId == id) return &l;
            return nullptr;
        };
        // the furthest the lane is, between two beats, from the line in beats from `a` to `b`
        const auto furthest = [] (const Session& s, const olympus::AutomationLane* l, double from, double to, double a, double b, bool decibels)
        {
            double most = l != nullptr ? 0.0 : 1000.0;
            for (int i = 0; l != nullptr && i <= 800; ++i)
            {
                const double x = i / 800.0, v = l->evaluateAt ((juce::int64) std::llround (s.tempo.beatsToSamples (from + (to - from) * x)));
                most = juce::jmax (most, std::abs ((decibels ? -100.0 + v * 112.0 : v) - (a + (b - a) * x)));
            }
            return most;
        };
        const auto glide = curve (point (0, 150) + point (32, 100, "hold")), step = curve (point (0, 150, "hold") + point (8, 60, "hold"));

        Session glided, stepped, seconds, own;
        const auto lines = points ("vol1", "decibel", point (0, -15) + point (32, 0) + point (40, -30, "hold") + point (44, 0)) + points ("pan1", "normalized", point (4, 0) + point (28, 1));
        bring ("lineglide", lines, glide, glided);
        const auto *v = laneOf (glided, "volume"), *p = laneOf (glided, "pan");
        const double volumeOff = furthest (glided, v, 0, 32, -15, 0, true), panOff = furthest (glided, p, 4, 28, 0, 1, false);
        test::check (volumeOff <= 0.2 && panOff <= 0.005, test::fmt ("a fader line of 15 dB and a pan line from side to side, while 150 bpm falls to 100, are within 0.2 dB and 0.005 of the ones in beats: %.3f dB, %.4f", volumeOff, panOff));
        test::check (v != nullptr && v->points.size() < 40 && furthest (glided, v, 32, 40, 0, -30, true) < 0.01 && furthest (glided, v, 40, 43.99, -30, -30, true) < 0.01, test::fmt ("with few points more (%d), a line after the glide and a hold as they were", v != nullptr ? (int) v->points.size() : 0));

        bring ("linestep", points ("vol1", "decibel", point (0, -20) + point (16, 0)), step, stepped);
        const double stepOff = furthest (stepped, laneOf (stepped, "volume"), 0, 16, -20, 0, true);
        test::check (stepOff <= 0.2, test::fmt ("a line over a tempo that changes at once bends there: %.3f dB off", stepOff));

        bring ("lineseconds", points ("vol1", "decibel", point (0, -15) + point (10, 0), " timeUnit=\"seconds\""), glide, seconds);
        const auto* inSeconds = laneOf (seconds, "volume");
        test::check (inSeconds != nullptr && inSeconds->points.size() == 2 && std::abs (-100.0 + 112.0 * inSeconds->evaluateAt ((juce::int64) (5.0 * seconds.sampleRate)) + 7.5) < 0.01, "a line whose times are seconds stays even in time");

        // a project with tracks keeps its tempo: the line runs in its beats
        {
            olympus::Editor ed (own);
            juce::String err;
            ed.addTrack (sounds, "Own", err);
            ed.setTempo (8.0, 60.0, err);
            olympus::McpServer server (own, ed);
            toolCall (server, "import_session", importArgs (makeFile (root, "lineown", tempo (120), mixer, arrangement (points ("vol1", "decibel", point (0, -20) + point (16, 0)), glide), {})));
            const auto* l = own.tracks.size() == 2 && ! own.tracks[1]->automation.empty() ? &own.tracks[1]->automation[0] : nullptr;
            const double off = furthest (own, l, 0, 16, -20, 0, true);
            test::check (off <= 0.2, test::fmt ("in a project that keeps its own tempo it runs in that project's beats: %.3f dB off", off));
        }

        // made to cost time: 200000 steep lines under 999 glides
        {
            juce::MemoryOutputStream glides, steep;
            for (int i = 0; i < 1000; ++i) glides << point (i * 200, i % 2 == 0 ? 20 : 300);
            for (int i = 0; i < 200000; ++i) steep << point (i, i % 2 == 0 ? -100 : 12);
            const auto file = makeFile (root, "linecost", tempo (120), mixer, arrangement (points ("vol1", "decibel", steep.toString()), curve (glides.toString())), {});
            Session s;
            olympus::McpServer server (s);
            const auto dry = skippedText (toolJson (toolCall (server, "import_session", importArgs (file, true))));
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            const auto named = skippedText (toolJson (toolCall (server, "import_session", importArgs (file))));
            const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
            const auto* l = laneOf (s, "volume");
            const int count = l != nullptr ? (int) l->points.size() : 0;
            test::check (ms < 3000.0 && count > 200000 && count <= 300000 && named.contains ("volume automation of 'A'") && named.contains ("evenly in time"),
                         test::fmt ("200000 steep lines under 999 glides come in within 3 s, those past the limit even in time and named: %.0f ms, %d points; ", ms, count).c_str() + named);
            test::check (dry == named, "and the dry run names the same: " + dry);
        }
    }
}
