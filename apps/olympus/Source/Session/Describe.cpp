// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: what the session says of itself (the server's project_info), and making a plugin.

#include "../Session.h"

namespace olympus
{
juce::var Session::describe() const
{
    const auto seconds = [this] (juce::int64 samples) { return sampleRate > 0.0 ? (double) samples / sampleRate : 0.0; };
    auto* root = new juce::DynamicObject();
    root->setProperty ("name", name);
    root->setProperty ("project_file", projectFile.getFullPathName());
    root->setProperty ("sample_rate", sampleRate);
    root->setProperty ("unsaved_changes", dirty);
    root->setProperty ("master_db", (double) masterDb);

    juce::Array<juce::var> tempoList;
    for (std::size_t i = 0; i < tempo.points.size(); ++i)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("beat", tempo.points[i].beat);
        o->setProperty ("bpm", tempo.points[i].bpm);
        o->setProperty ("ramp", tempo.rampsFrom (i));
        tempoList.add (juce::var (o));
    }
    root->setProperty ("tempo", tempoList);
    root->setProperty ("time_signature", juce::String (tempo.meters.front().numerator) + "/" + juce::String (tempo.meters.front().denominator));
    juce::Array<juce::var> meterList;
    for (const auto& m : tempo.meters)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("bar", m.bar);
        o->setProperty ("numerator", m.numerator);
        o->setProperty ("denominator", m.denominator);
        meterList.add (juce::var (o));
    }
    root->setProperty ("meters", meterList);

    juce::Array<juce::var> markerList;
    int m = 0;
    for (auto& mk : markers)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("index", m++);
        o->setProperty ("name", mk.name);
        o->setProperty ("sample", juce::String (mk.start));
        o->setProperty ("seconds", seconds (mk.start));
        o->setProperty ("lock", mk.beatLocked ? "beats" : "samples");
        markerList.add (juce::var (o));
    }
    root->setProperty ("markers", markerList);

    auto* loop = new juce::DynamicObject();
    loop->setProperty ("start_seconds", seconds (loopStart));
    loop->setProperty ("end_seconds", seconds (loopEnd));
    loop->setProperty ("on", loopOn);
    root->setProperty ("loop", juce::var (loop));
    auto* punch = new juce::DynamicObject();
    punch->setProperty ("on", punchOn);
    punch->setProperty ("start_seconds", seconds (punchStart));
    punch->setProperty ("end_seconds", seconds (punchEnd));
    root->setProperty ("punch", juce::var (punch));
    root->setProperty ("metronome", metronomeOn);
    root->setProperty ("snap", snapOn);
    root->setProperty ("grid", juce::String (gridName (grid)));
    root->setProperty ("layered", layered);
    root->setProperty ("crossfade_ms", crossfadeMs);
    // what the playback has counted: the lock's misses, the timed blocks and those over budget (the engine stats, measureEngine)
    auto* diagnostics = new juce::DynamicObject();
    diagnostics->setProperty ("missed_blocks", (juce::int64) missedBlocks.load());
    const auto engine = engineFigures();
    diagnostics->setProperty ("blocks_timed", engine.blocks);
    diagnostics->setProperty ("over_budget_blocks", engine.overBudget);
    diagnostics->setProperty ("parallel_tracks", parallelTracks());
    diagnostics->setProperty ("track_workers", trackWorkers());
    root->setProperty ("playback_diagnostics", juce::var (diagnostics));

    juce::Array<juce::var> groupList;
    int gi = 0;
    for (const auto& g : groups)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("index", gi++);
        o->setProperty ("name", g.name);
        o->setProperty ("colour", g.colour != 0 ? juce::String ("#") + juce::String::toHexString ((juce::int64) (g.colour & 0xFFFFFFu)).paddedLeft ('0', 6).toUpperCase() : juce::String ("auto"));
        o->setProperty ("active", g.active);
        o->setProperty ("gain", g.gain);
        o->setProperty ("mute", g.mute);
        o->setProperty ("solo", g.solo);
        o->setProperty ("arm", g.arm);
        o->setProperty ("vca_db", (double) g.vcaDb);
        groupList.add (juce::var (o));
    }
    root->setProperty ("groups", groupList);

    juce::Array<juce::var> list;
    int i = 0;
    for (auto& t : tracks)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("index", i++);
        o->setProperty ("name", t->name);
        o->setProperty ("kind", t->isBus() ? "bus" : (t->kind == TrackKind::Midi ? "midi" : "audio"));
        o->setProperty ("outputTrack", t->outputTrack);
        o->setProperty ("is_midi", t->isMidi);
        o->setProperty ("audio_found", ! t->clips.empty() && std::all_of (t->clips.begin(), t->clips.end(), [] (const Clip& c) { return c.audio != nullptr; }));
        o->setProperty ("playlist", t->playingPlaylistName());
        {
            juce::Array<juce::var> names;
            for (const auto& n : t->playlistNames()) names.add (juce::var (n));
            o->setProperty ("playlists", names);
        }
        o->setProperty ("seconds", seconds (t->length()));
        o->setProperty ("pan", (double) t->pan);
        o->setProperty ("width", (double) t->width);
        o->setProperty ("gain_db", (double) t->gainDb);
        o->setProperty ("mute", t->mute);
        o->setProperty ("solo", t->solo);
        o->setProperty ("solo_isolate", t->soloIsolate);
        o->setProperty ("solo_safe", t->soloSafe);
        o->setProperty ("mute_pre_sends", t->mutePreSends);
        o->setProperty ("latency_samples", t->delayWithKeys());
        o->setProperty ("frozen", t->frozen);
        o->setProperty ("armed", t->armed);
        o->setProperty ("colour", t->colour != 0 ? juce::String ("#") + juce::String::toHexString ((juce::int64) (t->colour & 0xFFFFFFu)).paddedLeft ('0', 6).toUpperCase() : juce::String ("auto"));
        o->setProperty ("polarity", t->polarity);
        o->setProperty ("monitor", juce::String (monitorName (t->monitor)));
        o->setProperty ("group", t->group);
        o->setProperty ("input_left", t->inputLeft);
        o->setProperty ("input_right", t->inputRight);

        juce::Array<juce::var> sendsList;
        for (int sIdx = 0; sIdx < (int) t->sends.size(); ++sIdx)
        {
            const auto& snd = t->sends[(size_t) sIdx];
            auto* so = new juce::DynamicObject();
            so->setProperty ("index", sIdx);
            so->setProperty ("targetTrack", snd.targetTrack);
            so->setProperty ("levelDb", (double) snd.levelDb);
            so->setProperty ("preFader", snd.preFader);
            so->setProperty ("mute", snd.mute);
            sendsList.add (juce::var (so));
        }
        o->setProperty ("sends", sendsList);

        juce::Array<juce::var> clips;
        int k = 0;
        for (auto& c : t->clips)
        {
            auto* co = new juce::DynamicObject();
            co->setProperty ("index", k++);
            co->setProperty ("name", c.name);
            co->setProperty ("file", c.file.getFullPathName());
            co->setProperty ("start_seconds", seconds (c.start));
            co->setProperty ("offset_seconds", seconds (c.offset));
            co->setProperty ("length_seconds", seconds (c.length));
            co->setProperty ("gain_db", (double) c.gainDb);
            co->setProperty ("fade_in_seconds", seconds (c.fadeIn));
            co->setProperty ("fade_out_seconds", seconds (c.fadeOut));
            co->setProperty ("mute", c.mute);
            co->setProperty ("layer", c.layer);
            co->setProperty ("lock", c.beatLocked ? "beats" : "samples");
            co->setProperty ("take_group", c.takeGroup);
            co->setProperty ("take_index", c.takeIndex);
            co->setProperty ("comp", c.comp);
            if (c.isStretched())
            {
                co->setProperty ("stretch", c.stretch);
                co->setProperty ("pitch_semitones", c.pitch);
                co->setProperty ("warp_points", (juce::int64) c.warp.size());
                co->setProperty ("source_length_seconds", c.source != nullptr ? seconds (c.source->getNumSamples()) : 0.0);
            }
            if (! c.fx.empty())
            {
                juce::Array<juce::var> names;
                for (const auto& fx : c.fx)
                    names.add (fx.plugin);
                co->setProperty ("effects", names);
                co->setProperty ("original_file", c.fxOriginal.getFullPathName());
            }
            juce::Array<juce::var> envList;
            for (const auto& p : c.gainEnv)
            {
                juce::Array<juce::var> pair;
                pair.add ((double) (p.at - c.offset) / (sampleRate > 0.0 ? sampleRate : 1.0)); // seconds from the clip's start
                pair.add ((double) p.db);
                envList.add (juce::var (pair));
            }
            co->setProperty ("gain_envelope", envList);
            clips.add (juce::var (co));
        }
        o->setProperty ("clips", clips);

        juce::Array<juce::var> midiClips;
        int mkIdx = 0;
        for (auto& mc : t->midiClips)
        {
            auto* mco = new juce::DynamicObject();
            mco->setProperty ("index", mkIdx++);
            mco->setProperty ("name", mc.name);
            mco->setProperty ("start_seconds", seconds (mc.start));
            mco->setProperty ("length_seconds", seconds (mc.length));
            mco->setProperty ("mute", mc.mute);
            mco->setProperty ("lock", mc.beatLocked ? "beats" : "samples");
            mco->setProperty ("note_count", (int) mc.notes.size());
            midiClips.add (juce::var (mco));
        }
        o->setProperty ("midi_clips", midiClips);

        if (t->instrument != nullptr)
        {
            auto* inst = new juce::DynamicObject();
            inst->setProperty ("plugin", t->instrument->plugin);
            inst->setProperty ("bypass", t->instrument->bypass);
            inst->setProperty ("missing", t->instrument->instance == nullptr);
            addLicence (*inst, *t->instrument);
            inst->setProperty ("latencySamples", t->instrument->latency());
            inst->setProperty ("maker", t->instrument->instance != nullptr
                                            ? t->instrument->instance->getPluginDescription().manufacturerName
                                            : juce::String());
            if (t->instrument->instance == nullptr)
                inst->setProperty ("reason", slotProblem (*t->instrument));
            o->setProperty ("instrument", juce::var (inst));
        }

        juce::Array<juce::var> chain;
        int j = 0;
        for (auto& s : t->chain)
        {
            auto* c = new juce::DynamicObject();
            c->setProperty ("index", j++);
            c->setProperty ("plugin", s->plugin);
            c->setProperty ("installed", s->instance != nullptr);
            addLicence (*c, *s);
            if (s->instance == nullptr) c->setProperty ("reason", slotProblem (*s));
            c->setProperty ("bypass", s->bypass);
            c->setProperty ("wet", (double) s->wet);
            c->setProperty ("sidechainTrack", s->sidechainTrack);
            c->setProperty ("sidechain_input", s->instance != nullptr && s->instance->getTotalNumInputChannels() >= 4);
            c->setProperty ("point", s->postFader ? "post" : "pre");
            chain.add (juce::var (c));
        }
        o->setProperty ("chain", chain);
        list.add (juce::var (o));
    }
    root->setProperty ("tracks", list);

    juce::Array<juce::var> masterList;
    int masterIdx = 0;
    for (auto& s : masterChain)
    {
        auto* entry = new juce::DynamicObject();
        entry->setProperty ("index", masterIdx++);
        entry->setProperty ("name", s->plugin);
        entry->setProperty ("maker", s->instance != nullptr ? s->instance->getPluginDescription().manufacturerName : juce::String());
        entry->setProperty ("bypass", s->bypass);
        entry->setProperty ("wet", (double) s->wet);
        entry->setProperty ("latencySamples", s->latency());
        entry->setProperty ("loaded", s->instance != nullptr);
        addLicence (*entry, *s);
        if (s->instance == nullptr) entry->setProperty ("reason", slotProblem (*s));
        masterList.add (juce::var (entry));
    }
    root->setProperty ("masterChain", masterList);

    // the monitor chain: what the headphones hear, not part of the project
    juce::Array<juce::var> monitorList;
    for (auto& s : monitor)
    {
        auto* entry = new juce::DynamicObject();
        entry->setProperty ("plugin", s->plugin);
        entry->setProperty ("bypass", s->bypass);
        entry->setProperty ("wet", (double) s->wet);
        entry->setProperty ("latency_samples", s->latency());
        entry->setProperty ("installed", s->instance != nullptr);
        addLicence (*entry, *s);
        if (s->instance == nullptr) entry->setProperty ("reason", slotProblem (*s));
        monitorList.add (juce::var (entry));
    }
    root->setProperty ("monitor", monitorList);
    root->setProperty ("monitor_bypass", monitorBypass.load());
    return juce::var (root);
}

void Session::addLicence (juce::DynamicObject& o, const Slot& s) const
{
    const bool unlicensed = catalog.isUnlicensed (s.plugin);
    o.setProperty ("licensed", ! unlicensed);
    o.setProperty ("usable", s.instance != nullptr && ! unlicensed);
    if (unlicensed)
        o.setProperty ("licence_warning", s.plugin + " is not licensed on this machine: it may pass audio unchanged, output silence or run as a demo. "
                                          "Do not count on its effect; use a licensed alternative.");
    if (const auto sounds = catalog.librarySummary (s.plugin); sounds.isNotEmpty())
        o.setProperty ("sounds_owned", sounds);
}

std::unique_ptr<Slot> Session::makeSlot (const juce::String& pluginName, const juce::MemoryBlock* state, juce::String& error, double rate, bool allowSidechain)
{
    const double instanceRate = rate > 0.0 ? rate : (sampleRate > 0.0 ? sampleRate : 48000.0);
    std::unique_ptr<juce::AudioPluginInstance> instance;
    try
    {
        // While a project opens (onLoadProgress is set, MainComponent::openProject), a format that must have the message loop running
        // while it makes the instance is asked for it and the loop is pumped until it answers, so the window keeps painting. Any other
        // plugin is made as before, here and on the calling thread; a plugin that throws becomes the reason, not a crash of the load.
        if (onLoadProgress && juce::MessageManager::getInstance()->isThisTheMessageThread() && catalog.needsMessageLoop (pluginName))
        {
            struct Made { std::unique_ptr<juce::AudioPluginInstance> instance; juce::String error; };
            auto made = std::make_shared<Made>();
            olympus::awaitPumped ([this, &pluginName, instanceRate, made] (std::function<void()> done)
            {
                catalog.createAsync (pluginName, instanceRate, kBlockSize,
                                     [made, done] (std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& problem)
                                     { made->instance = std::move (p); made->error = problem; done(); });
            });
            instance = std::move (made->instance);
            error = made->error;
        }
        else
        {
            instance = catalog.create (pluginName, instanceRate, kBlockSize, error);
        }
    }
    catch (const std::exception& e)
    {
        error = "Cannot create " + pluginName + ": " + e.what();
        return nullptr;
    }
    if (instance == nullptr)
    {
        if (error.isEmpty()) error = "Cannot create " + pluginName;
        return nullptr;
    }
    const double useRate = rate > 0.0 ? rate : (sampleRate > 0.0 ? sampleRate : 48000.0);
    const auto profile = catalog.profileOf (pluginName);
    const bool hasState = state != nullptr && state->getSize() > 0;
    juce::String supports;
    bool runs = false;
    if (profile.prepareBeforeState)
    {
        // A sample player or modeller loads what its state names against the rate and block it was prepared with, so it is set up first;
        // a state that then changes its buses is checked again by a second configure.
        runs = configure (*instance, useRate, false, allowSidechain);
        if (hasState)
        {
            instance->setStateInformation (state->getData(), (int) state->getSize());
            if (! runsStereo (*instance))
            {
                instance->releaseResources();
                runs = configure (*instance, useRate, false, allowSidechain);
            }
            // a library loads on the plugin's own thread: while a project opens the loop is pumped (the window keeps painting) until it had its time
            if (profile.settleMs > 0 && onLoadProgress && juce::MessageManager::getInstance()->isThisTheMessageThread())
            {
                const double until = juce::Time::getMillisecondCounterHiRes() + profile.settleMs;
                while (juce::Time::getMillisecondCounterHiRes() < until)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            }
        }
        supports = layoutWords (*instance);
    }
    else
    {
        // the state goes on before the plugin is set up: a state that changes its buses must be there when the stereo check runs
        if (hasState)
            instance->setStateInformation (state->getData(), (int) state->getSize());
        supports = layoutWords (*instance); // before configure: a refused layout leaves the buses empty
        runs = configure (*instance, useRate, false, allowSidechain);
    }
    if (! runs)
    {
        instance->releaseResources(); // configure set it up and this drops it: as everywhere else, a prepared instance goes released, not straight destroyed
        error = pluginName + " cannot run on a stereo track (it supports " + supports + ")";
        return nullptr;
    }
    auto slot = std::make_unique<Slot>();
    slot->plugin = pluginName;
    slot->dryScratch.setSize (2, kBlockSize, false, true, false);
    instance->setPlayHead (&head);
    slot->instance = std::move (instance);
    slot->watch = &latencyWatch;
    slot->instance->addListener (&latencyWatch);
    slot->listenToParameters();
    slot->cacheParamNames();
    return slot;
}
} // namespace olympus
