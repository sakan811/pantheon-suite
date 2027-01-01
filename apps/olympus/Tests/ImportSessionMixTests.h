// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "ImportSessionClipTests.h"

// [144] import_session, the mixer of a DAWproject: volume and pan automation that names its fader by the fader's id comes to the track that has the
// fader, with its holds and lines, in gain or in decibels; other parameters are named by their name and track; the master makes no track.
inline void importSessionMixChecks()
{
    using namespace importcheck;
    using olympus::Session;
    using olympus::AutoCurveType;
    std::printf ("[144] import_session, automation by id and the master of a DAWproject: right track, beat, value and curve; other parameters named once by name; the master makes no track; 5000 points in under 2 s; automation in clips, cut to them\n");
    const auto root = tempFolder().getChildFile ("import-mix");
    root.deleteRecursively();
    root.createDirectory();
    const auto laneOf = [] (Session& s, int track, const char* id) -> const olympus::AutomationLane*
    {
        if (track < (int) s.tracks.size())
            for (const auto& l : s.tracks[(size_t) track]->automation)
                if (l.targetId == id) return &l;
        return nullptr;
    };
    const auto at = [] (const olympus::AutomationLane* l, size_t i, double sample, double value, AutoCurveType curve)
    { return l != nullptr && i < l->points.size() && std::abs ((double) l->points[i].sample - sample) <= 1.0 && std::abs (l->points[i].value - value) < 1.0e-3 && l->points[i].curve == curve; };
    const auto fader = [] (double db) { return (db + 100.0) / 112.0; };

    const juce::String structure =
        "<Track contentType=\"audio\" id=\"t1\" name=\"Vocal\"><Channel role=\"regular\"><Devices><Vst3Plugin deviceName=\"Eq\" id=\"d1\"><Parameters><RealParameter id=\"p9\" name=\"Cutoff\" unit=\"hertz\"/></Parameters></Vst3Plugin></Devices>"
        "<Mute id=\"m1\" value=\"false\"/><Pan id=\"pan1\" min=\"-1\" max=\"1\" unit=\"linear\" value=\"0\"/><Volume id=\"vol1\" min=\"0\" max=\"2\" unit=\"linear\" value=\"1\"/></Channel></Track>"
        "<Track contentType=\"audio\" id=\"t2\" name=\"Drums\"><Channel role=\"regular\"><Pan id=\"pan2\" min=\"0\" max=\"1\" unit=\"normalized\" value=\"0.5\"/><Volume id=\"vol2\" min=\"-90\" max=\"6\" unit=\"decibel\" value=\"-3\"/></Channel></Track>"
        "<Track contentType=\"tracks\" id=\"g1\" name=\"Band\"><Channel role=\"submix\"><Volume id=\"volG\" unit=\"linear\" value=\"1\"/></Channel>" + audioTrack ("t3", "Bass") + "</Track>"
        "<Track contentType=\"audio notes\" id=\"tm\" name=\"Main Out\"><Channel role=\"master\"><Devices><Vst3Plugin deviceName=\"Limiter\"/></Devices><Volume id=\"volM\" unit=\"linear\" value=\"0.5\"/></Channel></Track>";
    const juce::String arrangement =
        "<Lanes timeUnit=\"beats\">"
        "<Lanes track=\"t1\"><Lanes>"                                                                      // a nested lane without a track of its own
        "<Points unit=\"linear\"><Target parameter=\"vol1\"/><RealPoint time=\"0\" value=\"1\" interpolation=\"linear\"/><RealPoint time=\"4\" value=\"0.5\"/><RealPoint time=\"8\" value=\"0.25\" interpolation=\"hold\"/></Points>"
        "<Points unit=\"linear\"><Target parameter=\"pan\"/><Point time=\"2\" value=\"-1\"/></Points></Lanes>"
        "<Points unit=\"decibel\"><Target parameter=\"vol2\"/><RealPoint time=\"0\" value=\"-6\" interpolation=\"linear\"/><RealPoint time=\"2\" value=\"-12\" interpolation=\"linear\"/></Points>"   // Drums' fader in Vocal's lane
        "<Points unit=\"hertz\"><Target parameter=\"p9\"/><RealPoint time=\"0\" value=\"500\"/></Points><Points unit=\"hertz\"><Target parameter=\"p9\"/><RealPoint time=\"9\" value=\"900\"/></Points>"
        "<Points><Target parameter=\"m1\"/><BoolPoint time=\"0\" value=\"true\"/></Points></Lanes>"
        "<Lanes track=\"t2\"><Points unit=\"linear\"><Target parameter=\"pan1\"/><RealPoint time=\"4\" value=\"0.5\" interpolation=\"linear\"/></Points>"                              // Vocal's pan, -1..1, in Drums' lane
        "<Points unit=\"normalized\"><Target parameter=\"pan2\"/><RealPoint time=\"4\" value=\"0.25\"/></Points></Lanes>"
        "<Lanes track=\"g1\"><Points unit=\"linear\"><Target parameter=\"volG\"/><RealPoint time=\"0\" value=\"0.5\"/></Points></Lanes>"
        "<Lanes track=\"tm\"><Clips/><Points unit=\"linear\"><Target parameter=\"volM\"/><RealPoint time=\"0\" value=\"0.5\"/></Points></Lanes>"
        "</Lanes>";
    {
        const auto file = makeFile (root, "mix", tempo (120), structure, arrangement, {});
        Session s;
        olympus::McpServer server (s);
        const auto dry = toolJson (toolCall (server, "import_session", importArgs (file, true)));
        const auto r = toolCall (server, "import_session", importArgs (file));
        const auto j = toolJson (r);
        const auto named = skippedText (j);
        test::check (! (bool) r["isError"] && s.tracks.size() == 3 && (int) j["tracks"] == 3 && (int) dry["tracks"] == 3 && s.tracks[2]->name == "Bass",
                     "the master makes no track and is not counted: " + juce::String ((int) s.tracks.size()) + " tracks, dry run " + juce::String ((int) dry["tracks"]));
        const double beat = s.tempo.beatsToSamples (1.0);
        const auto* v1 = laneOf (s, 0, "volume");
        test::check (at (v1, 0, 0.0, fader (0.0), AutoCurveType::Linear) && at (v1, 1, 4 * beat, fader (-6.0206), AutoCurveType::Step) && at (v1, 2, 8 * beat, fader (-12.0412), AutoCurveType::Step) && v1->points.size() == 3,
                     "volume named by the fader's id, in a nested lane without a track: a line from beat 0, then holds at 4 and 8, at 0, -6.02 and -12.04 dB");
        const auto* v2 = laneOf (s, 1, "volume");
        test::check (at (v2, 0, 0.0, fader (-6.0), AutoCurveType::Linear) && at (v2, 1, 2 * beat, fader (-12.0), AutoCurveType::Linear) && v2->points.size() == 2,
                     "volume in decibels, in another track's lane, comes to the track that has the fader");
        const auto* p1 = laneOf (s, 0, "pan");
        test::check (p1 != nullptr && p1->points.size() == 2 && at (p1, 0, 2 * beat, 0.0, AutoCurveType::Linear) && at (p1, 1, 4 * beat, 0.75, AutoCurveType::Linear),
                     "pan by id on a -1 to 1 knob, 0.5 to the right, joins the pan points that name it by name");
        test::check (at (laneOf (s, 1, "pan"), 0, 4 * beat, 0.25, AutoCurveType::Step), "pan by id on a 0 to 1 knob, a hold");
        const auto times = [&named] (const juce::String& what) { int n = 0; for (int i = named.indexOf (what); i >= 0; i = named.indexOf (i + 1, what)) ++n; return n; };
        test::check (times ("'Cutoff'") == 1 && times ("'Mute'") == 1 && named.contains ("on 'Vocal'") && ! named.contains ("p9") && ! named.contains ("m1"), "another parameter is named once, by its name and track and not its id: " + named);
        test::check (named.contains ("automation of 'Volume' on 'Band'") && ! named.contains ("volG"), "a folder's automation is named with the folder");
        test::check (named.contains ("fader of the master 'Main Out'") && named.contains ("-6.0 dB") && named.contains ("plugins on 'Main Out'") && named.contains ("automation of 'Volume' on 'Main Out'"),
                     "the master's fader, plugins and automation are named");
        test::check (skippedText (dry) == named && named.isNotEmpty(), "a dry run names the same");
        test::check (! (bool) toolCall (server, "undo", "{}")["isError"] && s.tracks.empty() && (bool) toolCall (server, "undo", "{}")["isError"], "one undo takes the import with its automation out");
    }

    // automation that stands in clips on the lane: each at its clip's beat, cut to it, and the line of one does not run on to the next
    {
        const auto points = [] (const char* target, const juce::String& p) { return "<Points unit=\"linear\"><Target parameter=\"" + juce::String (target) + "\"/>" + p + "</Points></Clip>"; };
        const auto point = [] (double time, double value) { return "<RealPoint time=\"" + juce::String (time) + "\" value=\"" + juce::String (value) + "\" interpolation=\"linear\"/>"; };
        const auto file = makeFile (root, "clips", tempo (120), structure,
            "<Lanes timeUnit=\"beats\"><Lanes track=\"t1\"><Clips>"
            "<Clip time=\"16\" duration=\"4\" playStart=\"2\">" + points ("pan1", point (0, -1) + point (4, 1) + point (8, 0)) +       // later in the file, earlier than none: from its beat 2
            "<Clip time=\"8\" duration=\"8\">" + points ("pan1", point (0, 0.5) + point (16, -0.5)) +                                    // its line is cut half way, where the clip above begins
            "<Clip time=\"4\" duration=\"2\" contentTimeUnit=\"seconds\">" + points ("vol1", point (0.5, 0.5)) +                         // half a second is a beat
            "<Clip time=\"30\" duration=\"2\" enable=\"false\">" + points ("vol1", point (0, 0.1)) +
            "<Clip time=\"32\" duration=\"8\" loopStart=\"0\" loopEnd=\"2\" name=\"Pump\">" + points ("vol1", point (0, 1)) +
            "<Clip time=\"0\" duration=\"4\">" + points ("p9", point (0, 500)) + "</Clips></Lanes>"
            "<Lanes track=\"tm\"><Clips><Clip time=\"0\" duration=\"4\">" + points ("volM", point (0, 0.5)) + "</Clips></Lanes></Lanes>", {});
        Session s;
        olympus::McpServer server (s);
        const auto r = toolCall (server, "import_session", importArgs (file));
        const auto named = skippedText (toolJson (r));
        const double beat = s.tempo.beatsToSamples (1.0);
        const auto* p = laneOf (s, 0, "pan");
        test::check (p != nullptr && p->points.size() == 5 && at (p, 0, 8 * beat, 0.75, AutoCurveType::Linear) && at (p, 1, 16 * beat, 0.5, AutoCurveType::Step)
                         && at (p, 2, 16 * beat, 0.5, AutoCurveType::Linear) && at (p, 3, 18 * beat, 1.0, AutoCurveType::Linear) && at (p, 4, 20 * beat, 0.75, AutoCurveType::Step),
                     "automation in clips: each clip's points at its beat from its start on, its lines cut at its ends: " + juce::String (p != nullptr ? (int) p->points.size() : 0) + " points");
        const auto* v = laneOf (s, 0, "volume");
        test::check (v != nullptr && v->points.size() == 3 && at (v, 0, 4 * beat, fader (-6.0206), AutoCurveType::Step) && at (v, 1, 5 * beat, fader (-6.0206), AutoCurveType::Step) && at (v, 2, 32 * beat, fader (0.0), AutoCurveType::Step),
                     "a clip with its points in seconds, which starts at its first value, and none of one that is switched off");
        test::check (named.contains ("loop of the automation clip 'Pump' on 'Vocal'") && named.contains ("switched off") && named.contains ("'Cutoff'") && named.contains ("automation of 'Volume' on 'Main Out'") && ! named.contains ("not an audio file"),
                     "what is left out of such clips is named for what it is: " + named);
    }

    // thirty clips that touch at tenths of a beat, which no binary fraction holds (one's end is not quite the next one's start), one without a duration, one without a length, and a time out of reach
    {
        const auto clip = [] (const juce::String& where, const juce::String& p) { return "<Clip " + where + "><Points unit=\"linear\"><Target parameter=\"vol1\"/>" + p + "</Points></Clip>"; };
        const auto point = [] (const juce::String& time, double value) { return "<RealPoint time=\"" + time + "\" value=\"" + juce::String (value) + "\" interpolation=\"linear\"/>"; };
        juce::String row;
        for (int i = 1; i <= 30; ++i) row += clip ("time=\"" + juce::String (i * 0.1, 1) + "\" duration=\"0.1\"", point ("0", i % 2 == 0 ? 0.5 : 0.25) + point ("0.4", 1));
        const auto file = makeFile (root, "touch", tempo (120), structure,
            "<Lanes timeUnit=\"beats\"><Lanes track=\"t1\"><Clips>" + row
                + clip ("time=\"4\" playStart=\"1\" playStop=\"3\"", point ("-1e308", 1) + point ("2", 0.25) + point ("9", 1)) + clip ("time=\"8\"", point ("0", 1)) + "</Clips></Lanes></Lanes>", {});
        Session s;
        olympus::McpServer server (s);
        const auto r = toolCall (server, "import_session", importArgs (file));
        const double beat = s.tempo.beatsToSamples (1.0);
        const auto* v = laneOf (s, 0, "volume");
        const auto last = [&] (double b) { double x = -1.0; if (v != nullptr) for (const auto& p : v->points) if ((double) p.sample <= b * beat + 1.0) x = p.value; return x; };
        int wrong = 0;
        for (int i = 1; i <= 30; ++i) wrong += std::abs (last (i * 0.1) - fader (i % 2 == 0 ? -6.0206 : -12.0412)) < 1.0e-3 ? 0 : 1;
        test::check (wrong == 0, "thirty clips, each beginning where the one before ends, have their own value from there: " + juce::String (wrong) + " have not");
        test::check (std::abs (last (5.0) - fader (-12.0412)) < 1.0e-3 && skippedText (toolJson (r)).contains ("it has no length"), "a clip that ends at its playStop, a time out of reach, and a clip with no length, which is named");
    }

    // a line in seconds, cut where the tempo has changed under it, is cut half way in seconds
    {
        const auto file = makeFile (root, "bend", tempo (120), structure,
            "<TempoAutomation timeUnit=\"beats\" unit=\"bpm\"><RealPoint time=\"0\" value=\"120\" interpolation=\"hold\"/><RealPoint time=\"2\" value=\"60\" interpolation=\"hold\"/></TempoAutomation>"
            "<Lanes timeUnit=\"beats\"><Lanes track=\"t2\"><Clips><Clip time=\"0\" duration=\"3\" contentTimeUnit=\"seconds\"><Points unit=\"normalized\"><Target parameter=\"pan2\"/>"
            "<RealPoint time=\"0\" value=\"0\" interpolation=\"linear\"/><RealPoint time=\"4\" value=\"1\" interpolation=\"linear\"/></Points></Clip></Clips></Lanes></Lanes>", {});
        Session s;
        olympus::McpServer server (s);
        toolCall (server, "import_session", importArgs (file));
        const auto* p = laneOf (s, 1, "pan");
        test::check (p != nullptr && p->points.size() == 2 && at (p, 1, s.tempo.beatsToSamples (3.0), 0.5, AutoCurveType::Step), "a line in seconds is cut at its value in seconds under a tempo change: " + juce::String (p != nullptr && p->points.size() > 1 ? p->points[1].value : -1.0, 3) + " (0.5)");
    }

    // a master with nothing on it is no loss
    {
        const auto file = makeFile (root, "quiet", tempo (120), audioTrack ("t1", "A") + "<Track contentType=\"audio notes\" id=\"tm\" name=\"Main Out\"><Channel role=\"master\"><Pan id=\"p\" min=\"0\" max=\"1\" unit=\"normalized\" value=\"0.5\"/><Volume id=\"v\" unit=\"linear\" value=\"1\"/></Channel></Track>",
                                    "<Lanes timeUnit=\"beats\"><Lanes track=\"tm\"><Clips/></Lanes></Lanes>", {});
        Session s;
        olympus::McpServer server (s);
        const auto r = toolCall (server, "import_session", importArgs (file));
        test::check (s.tracks.size() == 1 && ! toolText (r).contains ("Main Out"), "a master at 0 dB with nothing on it is not named: " + skippedText (toolJson (r)));
    }

    // a long curve is one change, not one for each point
    {
        juce::MemoryOutputStream points;
        for (int i = 0; i < 5000; ++i) points << "<RealPoint time=\"" << juce::String (i * 0.125, 3) << "\" value=\"" << juce::String (0.5 + 0.4 * std::sin (i * 0.1), 6) << "\" interpolation=\"linear\"/>";
        const auto file = makeFile (root, "long", tempo (120), "<Track contentType=\"audio\" id=\"t1\" name=\"A\"><Channel><Volume id=\"vol1\" unit=\"linear\" value=\"1\"/></Channel></Track>",
                                    "<Lanes timeUnit=\"beats\"><Lanes track=\"t1\"><Points unit=\"linear\"><Target parameter=\"vol1\"/>" + points.toString() + "</Points></Lanes></Lanes>", {});
        Session s;
        olympus::McpServer server (s);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        toolCall (server, "import_session", importArgs (file));
        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        const auto* v = laneOf (s, 0, "volume");
        test::check (v != nullptr && v->points.size() == 5000 && ms < 2000.0, test::fmt ("5000 points on one lane come in within 2 s: %d points, %.0f ms", v != nullptr ? (int) v->points.size() : 0, ms));
    }
}
