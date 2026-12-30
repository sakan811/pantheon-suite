// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "ImportSessionClipTests.h"

#include <cstdio>

// [146] import_session, DAWproject files made to hold the window up: hundreds of thousands of points and notes in seconds under 1000
// tempo points, names of megabytes, thousands of long paths and of markers, and a zip of 60000 entries. Each is answered in seconds, with the right content.
inline void importSessionLimitChecks()
{
    constexpr int kNameLength = 5000000, kPathLength = 8000;
    using namespace importcheck;
    using olympus::Session;
    std::printf ("[146] import_session, large DAWproject files: 300000 points and 200000 notes in seconds under 1000 tempo points come in at their places; a name of 5 MB is cut, a path past 1000 characters and markers past the first 1000 are named; each in seconds\n");
    const auto root = tempFolder().getChildFile ("import-limits");
    root.deleteRecursively();
    root.createDirectory();
    juce::String steps;   // 120 and 60 bpm in turn, gliding: some 690 s, and what lies late in them is dear to place by walking
    for (int i = 0; i < 1000; ++i) steps << "<RealPoint time=\"" << i << "\" value=\"" << (i % 2 == 0 ? 120 : 60) << "\" interpolation=\"linear\"/>";
    steps = "<TempoAutomation unit=\"bpm\">" + steps + "</TempoAutomation>";
    const auto seconds = [] (double t0) { return (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0; };

    // 1. points
    {
        constexpr int kPoints = 300000;
        juce::MemoryOutputStream points;
        for (int i = 0; i < kPoints; ++i) points << "<RealPoint time=\"" << juce::String (650.0 + i * 0.0025, 4) << "\" value=\"" << (i % 2) << "\" interpolation=\"linear\"/>";
        const auto file = makeFile (root, "points", tempo (120), "<Track contentType=\"audio\" id=\"t1\" name=\"" + juce::String::repeatedString ("n", 300) + "\"><Channel role=\"regular\"><Pan id=\"p1\" unit=\"normalized\" min=\"0\" max=\"1\" value=\"0.5\"/></Channel></Track>",
            steps + "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Points timeUnit=\"seconds\" unit=\"normalized\"><Target parameter=\"p1\"/>" + points.toString() + "</Points>") + "</Lanes>", {});
        Session s;
        olympus::McpServer server (s);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        const auto r = toolCall (server, "import_session", importArgs (file));
        const double took = seconds (t0);
        const auto* l = s.tracks.empty() || s.tracks[0]->automation.empty() ? nullptr : &s.tracks[0]->automation[0];
        bool placed = l != nullptr && (int) l->points.size() == kPoints;
        for (int i = 0; placed && i < kPoints; ++i) placed = std::abs ((double) l->points[(size_t) i].sample - (650.0 + i * 0.0025) * s.sampleRate) <= 2.0;
        test::check (placed, test::fmt ("%d points in seconds come in, each at its second: %d, ", kPoints, l != nullptr ? (int) l->points.size() : 0).c_str() + toolText (r).substring (0, 160));
        test::check (took < 3.0, test::fmt ("in under 3 s: %.2f s", took));
        test::check (! s.tracks.empty() && s.tracks[0]->name == juce::String::repeatedString ("n", 200), "a track name of 300 characters is cut to 200");
        // the project keeps them in their order, and a save takes no longer
        const double t1 = juce::Time::getMillisecondCounterHiRes();
        const auto xml = s.toXml (juce::File(), false);
        const double wrote = seconds (t1);
        const auto* tr = xml->getChildByName ("Track");
        const auto* written = tr != nullptr ? tr->getChildByName ("AutomationLane") : nullptr;
        int n = 0;
        juce::int64 before = -1;
        if (written != nullptr)
            for (const auto* p : written->getChildIterator())
            {
                const auto at = p->getStringAttribute ("sample").getLargeIntValue();
                if (at <= before) break;
                before = at;
                ++n;
            }
        test::check (n == kPoints && wrote < 3.0, test::fmt ("and are written to the project in their order, in under 3 s: %d, %.2f s", n, wrote));
    }

    // 2. notes
    {
        constexpr int kNotes = 200000;
        juce::MemoryOutputStream notes;
        for (int i = 0; i < kNotes; ++i) notes << "<Note time=\"" << juce::String (i * 0.003, 3) << "\" duration=\"0.02\" key=\"" << (36 + i % 48) << "\" vel=\"0.5\"/>";
        const auto file = makeFile (root, "notes", tempo (120), "<Track contentType=\"notes\" id=\"t1\" name=\"Keys\"><Channel role=\"regular\"/></Track>",
            steps + "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"0\" duration=\"900\"><Notes timeUnit=\"seconds\">" + notes.toString() + "</Notes></Clip></Clips>") + "</Lanes>", {});
        Session s;
        olympus::McpServer server (s);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        const auto r = toolCall (server, "import_session", importArgs (file));
        const double took = seconds (t0);
        const auto* c = s.tracks.empty() || s.tracks[0]->midiClips.empty() ? nullptr : &s.tracks[0]->midiClips[0];
        bool placed = c != nullptr && (int) c->notes.size() == kNotes;
        for (int i = 0; placed && i < kNotes; ++i) placed = std::abs (s.tempo.beatsToSamples (c->notes[(size_t) i].startBeat) - i * 0.003 * s.sampleRate) <= 2.0 && c->notes[(size_t) i].pitch == 36 + i % 48;
        test::check (placed, test::fmt ("%d notes in seconds come in, each at its second: %d, ", kNotes, c != nullptr ? (int) c->notes.size() : 0).c_str() + toolText (r).substring (0, 160));
        test::check (took < 10.0, test::fmt ("in under 10 s: %.2f s", took));
    }

    // 3. a huge name, which 2000 clips take over
    const auto plain = [] (const juce::String& entry, int i) { return "<Clip time=\"" + juce::String (i) + "\" duration=\"1\"><Audio channels=\"2\" duration=\"2\" sampleRate=\"48000\"><File path=\"" + entry + "\"/></Audio></Clip>"; };
    {
        juce::MemoryOutputStream clips;
        for (int i = 0; i < 2000; ++i) clips << plain ("a.wav", i);
        const auto file = makeFile (root, "name", tempo (120), audioTrack ("t1", juce::String::repeatedString ("n", kNameLength)), "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips>" + clips.toString() + "</Clips>") + "</Lanes>", {});
        Session s;
        olympus::McpServer server (s);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        const auto dry = toolJson (toolCall (server, "import_session", importArgs (file, true)));
        const double took = seconds (t0);
        test::check ((int) dry["clips"] == 2000 && took < 3.0, test::fmt ("a track name of %d characters over 2000 clips is judged in under 3 s: %.2f s, %d clips", kNameLength, took, (int) dry["clips"]));
    }

    // 4. a huge unit, which each of 300 lanes names
    {
        juce::MemoryOutputStream lanes;
        for (int i = 0; i < 300; ++i) lanes << "<Points><Target parameter=\"v1\"/><RealPoint time=\"0\" value=\"1\"/></Points>";
        const auto file = makeFile (root, "unit", tempo (120), "<Track contentType=\"audio\" id=\"t1\" name=\"A\"><Channel role=\"regular\"><Volume id=\"v1\" unit=\"" + juce::String::repeatedString ("u", 100000) + "\" value=\"1\"/></Channel></Track>",
            "<Lanes timeUnit=\"beats\">" + lane ("t1", lanes.toString()) + "</Lanes>", {});
        Session s;
        olympus::McpServer server (s);
        const auto named = skippedText (toolJson (toolCall (server, "import_session", importArgs (file, true))));
        test::check (named.contains ("automation of volume in " + juce::String::repeatedString ("u", 200) + " units"), "a unit of 100000 characters is named by its first 200: " + named.substring (0, 60));
    }

    // 5. markers past the first 1000
    {
        juce::MemoryOutputStream markers;
        for (int i = 0; i < 20000; ++i) markers << "<Marker time=\"" << i << "\" name=\"m" << i << "\"/>";
        const auto file = makeFile (root, "markers", tempo (120), audioTrack ("t1", "A"), "<Markers timeUnit=\"beats\">" + markers.toString() + "</Markers>", {});
        Session s;
        olympus::McpServer server (s);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        const auto r = toolCall (server, "import_session", importArgs (file));
        const double took = seconds (t0);
        test::check (s.markers.size() == 1000 && s.markers.back().name == "m999" && skippedText (toolJson (r)).contains ("19000 markers after the first 1000"),
                     test::fmt ("of 20000 markers the first 1000 come in and the others are named: %d, ", (int) s.markers.size()).c_str() + skippedText (toolJson (r)).substring (0, 100));
        test::check (took < 10.0, test::fmt ("in under 10 s: %.2f s", took));
    }

    // 6. files of one name in many folders of a zip with 60000 other entries, each its own on the disk
    {
        constexpr int kFiles = 400;
        const auto wav = clickFile (root, "one.wav", 480, {});
        const auto none = root.getChildFile ("none.txt");
        none.replaceWithText ("x");
        std::vector<ZipItem> items;
        for (int i = 0; i < 60000; ++i) items.push_back ({ "other/" + juce::String (i) + ".txt", none });
        juce::MemoryOutputStream clips;
        for (int i = 0; i < kFiles; ++i)
        {
            items.push_back ({ "f" + juce::String (i) + "/a.wav", wav });
            clips << plain ("f" + juce::String (i) + "/a.wav", i);
        }
        const auto file = makeFile (root, "files", tempo (120), audioTrack ("t1", "A"), "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips>" + clips.toString() + "</Clips>") + "</Lanes>", items);
        Session s;
        olympus::McpServer server (s);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        const auto r = toolCall (server, "import_session", importArgs (file));
        const double took = seconds (t0);
        bool numbered = s.tracks.size() == 1 && (int) s.tracks[0]->clips.size() == kFiles;
        for (int i = 0; numbered && i < kFiles; ++i) numbered = s.tracks[0]->clips[(size_t) i].file.getFileName() == (i == 0 ? juce::String ("a.wav") : "a " + juce::String (i + 1) + ".wav");
        test::check (numbered && filesIn (audioFolderOf (file)) == kFiles, test::fmt ("%d files of one name in a zip of 60400 come in, each clip with its own, numbered: ", kFiles).c_str() + toolText (r).substring (0, 120));
        test::check (took < 10.0, test::fmt ("in under 10 s, the zip read once: %.2f s", took));
    }

    // 7. paths
    for (const int length : { 1000, kPathLength })
    {
        juce::MemoryOutputStream clips;
        const auto start = juce::String::repeatedString ("p", length - 9);
        for (int i = 0; i < 2000; ++i) clips << plain (start + juce::String (i).paddedLeft ('0', 5) + ".wav", i);
        const auto file = makeFile (root, "paths" + juce::String (length), tempo (120), audioTrack ("t1", "A"), "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips>" + clips.toString() + "</Clips>") + "</Lanes>", {});
        Session s;
        olympus::McpServer server (s);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        const auto dry = toolJson (toolCall (server, "import_session", importArgs (file, true)));
        const double took = seconds (t0);
        const int wanted = length <= 1000 ? 2000 : 0;
        test::check ((int) dry["clips"] == wanted && (int) dry["audio_files"] == wanted && skippedText (dry).contains ("a path of more than 1000 characters") == (wanted == 0) && took < 3.0,
                     test::fmt ("2000 paths of %d characters with one beginning are judged in under 3 s: %.2f s, %d clips, ", length, took, (int) dry["clips"]).c_str() + skippedText (dry).substring (0, 120));
    }
}
