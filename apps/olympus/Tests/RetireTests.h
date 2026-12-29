// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "InsertPointTests.h"

// [140] Freed after the lock: a plugin, a track or audio that is taken out of the session is destroyed when Session::lock is free, so the audio thread misses no block for it.
namespace retirecheck
{
struct Log
{
    Session* session = nullptr;
    int freed = 0, underLock = 0;
    // From another thread, as the audio thread would: the lock is recursive on this one.
    void note()
    {
        ++freed;
        bool got = false;
        std::thread ([&] { got = session->lock.tryEnter(); if (got) session->lock.exit(); }).join();
        if (! got) ++underLock;
    }
};

class NotingPlugin : public test::GainPlugin
{
public:
    explicit NotingPlugin (std::shared_ptr<Log> l) : test::GainPlugin ("Test Noting", 0), log (std::move (l)) {}
    ~NotingPlugin() override { log->note(); }
    bool acceptsMidi() const override { return true; }
    std::shared_ptr<Log> log;
};
} // namespace retirecheck

inline void retireChecks()
{
    using namespace retirecheck;
    std::printf ("[140] Freed after the lock: removing or replacing plugins, instruments, tracks, the monitor chain, the project and its audio destroys nothing while Session::lock is held\n");
    auto log = std::make_shared<Log>();
    juce::String err;
    {
        Session s;
        log->session = &s;
        test::addTestPlugins (s.catalog);
        auto d = test::GainPlugin::description ("Test Noting");
        d.isInstrument = true;
        s.catalog.addInternal (d, [log] (double, int) -> std::unique_ptr<juce::AudioPluginInstance> { return std::make_unique<NotingPlugin> (log); });
        const juce::StringArray one { "Test Noting" };
        for (const char* name : { "A", "B", "C" }) s.addEmptyTrack (name);
        const auto step = [&] (const char* what, int plugins, const std::function<bool()>& act)
        {
            log->freed = log->underLock = 0;
            const bool ok = act();
            test::check (ok && log->freed == plugins && log->underLock == 0, test::fmt ("%s: %d destroyed (expected %d), %d of them under the lock: ", what, log->freed, plugins, log->underLock) + err.toStdString());
        };
        s.setChain (0, one, err);
        step ("a plugin replaced with its chain", 1, [&] { return s.setChain (0, one, err); });
        step ("a plugin removed", 1, [&] { return s.removePlugin (0, 0, err); });
        s.setChain (0, one, err);
        s.setChain (1, one, err);
        step ("a chain copied over another", 1, [&] { return s.copyChain (0, { 1 }, err); });
        s.setMasterChain (one, err);
        step ("the master chain replaced", 1, [&] { return s.setMasterChain (one, err); });
        step ("a master plugin removed", 1, [&] { return s.removeMasterPlugin (0, err); });
        s.addMonitorPlugin ("Test Noting", -1, err);
        step ("a monitor plugin removed", 1, [&] { return s.removeMonitorPlugin (0, err); });
        s.addMonitorPlugin ("Test Noting", -1, err);
        juce::StringArray problems;
        step ("the monitor chain read again", 1, [&] { return s.loadMonitor (tempFolder().getChildFile ("no-monitor.xml"), problems); });
        s.setTrackInstrument (2, "Test Noting", err);
        step ("an instrument replaced", 1, [&] { return s.setTrackInstrument (2, "Test Noting", err); });
        step ("an instrument removed", 1, [&] { return s.removeTrackInstrument (2, err); });
        step ("a track removed", 1, [&] { return s.removeTrack (1, err); });
        s.setMasterChain (one, err);
        const auto xml = s.toXml (juce::File());
        step ("an undo's session", 2, [&] { return s.restoreEditXml (*xml); });
        const auto file = tempFolder().getChildFile ("retire.olympus");
        step ("a project opened", 2, [&] { return s.save (file, err) && s.load (file, err); });

        // audio that only an old snapshot still holds
        const auto audio = [&]
        {
            return std::shared_ptr<const juce::AudioBuffer<float>> (new juce::AudioBuffer<float> (2, 64), [log] (const juce::AudioBuffer<float>* b) { log->note(); delete b; });
        };
        step ("a removed clip's audio", 1, [&]
        {
            {
                const juce::ScopedLock sl (s.lock);
                Clip c;
                c.audio = c.source = audio();
                c.length = 64;
                s.tracks[0]->clips = { c, c };   // two clips of one buffer
                s.publishPlaybackSnapshotLocked();
            }
            for (int i = 0; i < 2; ++i)
            {
                const juce::ScopedLock sl (s.lock);
                s.tracks[0]->clips.clear();
                s.publishPlaybackSnapshotLocked();
            }
            const bool waits = log->freed == 0;
            s.dropRetired();
            return waits;
        });
        // a batch holds the lock from its first call to its last, and one that is refused puts the whole session back
        Editor ed (s);
        const auto held = [&] { int n = 0; for (auto& t : s.tracks) n += (int) t->chain.size() + (t->instrument != nullptr ? 1 : 0); return n + (int) s.masterChain.size(); };
        bool changed = false;
        const int before = held();
        step ("a batch that takes a plugin out", 1, [&] { return ed.runBatch ("Batch", [&] (juce::String& e) { return s.setChain (0, one, e); }, false, changed, err); });
        step ("a batch that is refused after it added two plugins and audio", before + 3, [&]
        {
            const bool ran = ed.runBatch ("Batch", [&] (juce::String& e)
            {
                s.setMasterChain ({ "Test Noting", "Test Noting" }, e);
                Clip c;
                c.audio = c.source = audio();
                c.length = 64;
                s.tracks[0]->clips = { c };
                e = "refused";
                return false;
            }, false, changed, err);
            return ! ran;
        });
        step ("a batch inside a batch", 1, [&]
        {
            return ed.runBatch ("Outer", [&] (juce::String&)
            {
                bool inner = false;
                juce::String e;
                return ed.runBatch ("Inner", [&] (juce::String& e2) { return s.setChain (0, one, e2); }, false, inner, e);
            }, false, changed, err);
        });
        test::check (FreeLater::current() == nullptr, "nothing is kept once the batch is over");
        step ("NEW", held(), [&] { s.newProject ("Next"); return true; });
    }
}
