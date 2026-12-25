// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

// [122] Plugin profiles (PluginProfiles.h): sample players and modellers are recognised by name or maker, a plugin that matches nothing keeps the
// default; a plugin with a profile is set up before its state is applied and keeps that state; list_plugins searches by name or kind; the undo
// history is bounded by memory as well as by count. The tool count stays at 109.
namespace profileTests
{
    inline void checks()
    {
        namespace pr = olympus::profiles;
        std::printf ("[122] Plugin profiles: recognition, load order, search, undo memory; 109 tools\n");

        test::check (pr::profileFor ("Kontakt").kind == pr::Kind::sampler && pr::profileFor ("Kontakt").serialOnly, "Kontakt is a sampler that runs on the audio thread only");
        test::check (pr::profileFor ("Kontakt").prepareBeforeState, "Kontakt is prepared before its state is applied");
        test::check (pr::profileFor ("SampleTank 4").kind == pr::Kind::sampler, "SampleTank is a sampler");
        test::check (pr::profileFor ("AmpliTube 5").kind == pr::Kind::ampModeller, "AmpliTube is an amp modeller");
        test::check (pr::profileFor ("Helix Native").kind == pr::Kind::ampModeller, "Helix Native is an amp modeller");
        test::check (pr::profileFor ("Plain Compressor", "Someone").kind == pr::Kind::generic && ! pr::profileFor ("Plain Compressor").prepareBeforeState, "an unknown plugin keeps the default profile");
        test::check (pr::profileFor ("Playground EQ").kind == pr::Kind::generic, "a name that only contains 'play' is not a sampler");
        test::check (pr::matches ("sampler", "Kontakt", "Native Instruments", pr::profileFor ("Kontakt")) && ! pr::matches ("amp", "Kontakt", "", pr::profileFor ("Kontakt")), "the search by kind");
        test::check (pr::matches ("native", "Kontakt", "Native Instruments", pr::profileFor ("Kontakt")), "and by maker");

        const auto folder = tempFolder().getChildFile ("profiles");
        folder.createDirectory();
        const auto wav = folder.getChildFile ("tone.wav");
        {
            juce::WavAudioFormat fmt;
            std::unique_ptr<juce::FileOutputStream> out (wav.createOutputStream());
            std::unique_ptr<juce::AudioFormatWriter> w (fmt.createWriterFor (out.get(), 48000.0, 2, 24, {}, 0));
            if (w != nullptr) { out.release(); juce::AudioBuffer<float> b (2, 4800); b.clear(); w->writeFromAudioSampleBuffer (b, 0, 4800); }
        }
        olympus::Session s;
        test::addTestPlugins (s.catalog);
        s.catalog.addInternal (test::GainPlugin::description ("Kontakt Test"), [] (double, int) -> std::unique_ptr<juce::AudioPluginInstance> { return std::make_unique<test::GainPlugin>(); });
        juce::String err;
        s.addTrack (wav, "A", err);
        test::check (s.addPlugin (0, "Kontakt Test", -1, err), "a plugin with a profile goes on a track: " + err);
        test::check (s.catalog.profileOf ("Kontakt Test").prepareBeforeState, "the catalog gives the profile of a plugin by name");

        {
            // the states are read before the lock: the file is the same, the map is empty again afterwards, and a state is read while another
            // thread holds the lock (a read under it would wait for that thread)
            const auto plain = s.toXml (juce::File())->toString();
            bool readWhileLocked = false;
            std::atomic<bool> held { false }, release { false };
            std::thread other ([&] { const juce::ScopedLock sl (s.lock); held = true; while (! release) juce::Thread::sleep (1); });
            while (! held) juce::Thread::sleep (1);
            {
                olympus::Session::StatePrefetch states (s);
                readWhileLocked = ! s.prefetched.empty();
            }
            release = true;
            other.join();
            test::check (readWhileLocked, "the plugins' states are read without taking the session lock");
            test::check (s.prefetched.empty(), "and the map is empty again once the guard ends");
            const olympus::Session::StatePrefetch states (s);
            test::check (s.toXml (juce::File())->toString() == plain, "a project made from the prefetched states is the same bytes");
        }

        olympus::McpServer server (s);
        int id = 0;
        const auto call = [&] (const juce::String& tool, const juce::String& args) -> juce::var
        {
            juce::var req;
            juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":" + juce::String (++id) + ",\"method\":\"tools/call\",\"params\":{\"name\":\"" + tool + "\",\"arguments\":" + args + "}}", req);
            auto r = server.handle (req)["result"];
            juce::var v;
            juce::JSON::parse (r["content"][0]["text"].toString(), v);
            return v;
        };
        const auto found = call ("list_plugins", "{\"query\":\"kontakt\"}");
        test::check (found["matches"].size() == 1 && found["matches"][0]["plugin"].toString() == "Kontakt Test" && found["matches"][0]["kind"].toString() == "sampler",
                     "list_plugins with a query finds it with its kind");
        test::check (call ("list_plugins", "{\"query\":\"nothing-like-this\"}")["matches"].size() == 0, "and a query that matches nothing says so");
        test::check (call ("list_plugins", "{}")["installed"].size() > 0, "without a query the list is as before");

        // the history is bounded by memory: each step holds a snapshot of ~8 MB of plugin state, so 100 steps (1.6 GB) must not be kept
        olympus::Session big;
        test::addTestPlugins (big.catalog);
        olympus::Editor editor (big);
        big.addTrack (wav, "B", err);
        for (int i = 0; i < 40; ++i)
        {
            auto before = std::make_shared<juce::XmlElement> ("P");
            before->setAttribute ("state", juce::String::repeatedString ("A", 8 * 1024 * 1024));
            editor.pushStructuralForTest (before, before, "step");
        }
        test::check (editor.undoDepthForTest() < 40 && editor.undoDepthForTest() >= 1, test::fmt ("40 steps of 16 MB are trimmed to fit the memory bound (%d kept)", editor.undoDepthForTest()));
    }
}

inline void profileChecks() { profileTests::checks(); }
