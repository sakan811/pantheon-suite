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
    std::printf ("[144] import_session, automation by id and the master of a DAWproject: right track, beat, value and curve; other parameters named once by name; the master makes no track; 5000 points in under 2 s\n");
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
