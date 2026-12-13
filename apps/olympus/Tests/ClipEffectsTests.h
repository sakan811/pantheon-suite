// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>

// [98] Region effects (P4): a plugin chain rendered onto one clip, offline, from its original file. The gain is sample-exact; a chain's latency is
// taken off so the output lines up; applying again renders from the original (no stacking); [] restores the original's render byte for byte; one
// undo step; a stretched clip keeps its stretch; the project is version 8 with the original and the chain, and a project with no effect is not;
// a missing WAV is a warning (the chain can be rendered again or removed) and a missing original a refusal; playlists carry the chain; a rate change resamples the
// rendered audio; a plugin's NaN is replaced; every refusal changes nothing; a dry run writes nothing; the MCP tool's arguments.
namespace fxcheck
{
// A gain of `db` for a stand-in plugin: its state is the float gain and the program index it reads back (TestPlugin.h).
inline olympus::Editor::ClipEffectSpec gainSpec (float db, const juce::String& name = "Test Gain")
{
    olympus::Editor::ClipEffectSpec sp;
    sp.plugin = name;
    {
        juce::MemoryOutputStream o (sp.state, false);
        o.writeFloat (db);
        o.writeInt (0);
    }
    return sp;
}

inline olympus::Editor::ClipEffectSpec plainSpec (const juce::String& name)
{
    olympus::Editor::ClipEffectSpec sp;
    sp.plugin = name;
    return sp;
}

// Everything a refusal must leave as it was: the undo label and every clip's chain size and file, on every playlist.
inline juce::String stateOf (const olympus::Session& s, const olympus::Editor& ed)
{
    juce::String out = ed.undoLabel() + "|";
    for (const auto& t : s.tracks)
        for (const auto* list : t->clipLists())
            for (const auto& c : *list)
                out += juce::String ((int) c.fx.size()) + c.file.getFullPathName() + ";";
    return out;
}

inline int effectClips (const olympus::Session& s)
{
    int n = 0;
    for (const auto& t : s.tracks)
        for (const auto* list : t->clipLists())
            for (const auto& c : *list)
                if (! c.fx.empty()) ++n;
    return n;
}

// Whether every sample of `a` is the sample of `b` times `scale` exactly (the same float operation the plugin does).
inline bool sameScaled (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, float scale)
{
    if (a.getNumSamples() != b.getNumSamples() || a.getNumChannels() != b.getNumChannels()) return false;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            if (a.getSample (ch, i) != b.getSample (ch, i) * scale) return false;
    return true;
}

inline bool sameSamples (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    return sameScaled (a, b, 1.0f);
}

inline int filesIn (const juce::File& folder)
{
    juce::Array<juce::File> kids;
    if (folder.isDirectory()) folder.findChildFiles (kids, juce::File::findFiles, false);
    return kids.size();
}
} // namespace fxcheck

inline void clipEffectsChecks()
{
    using namespace fxcheck;
    using olympus::Editor;
    using olympus::Session;
    std::printf ("[98] Region effects: the gain is sample-exact; a chain's latency is taken off (an impulse stays where it was); a re-apply renders from the original (no stacking); [] restores the original's render byte for byte; one undo and redo step; a stretched clip keeps its stretch; the project is version 8 with the original and the chain, and a project with no effect is not; a missing WAV warns, keeps the fields and can be rendered again or removed, a missing original refuses; playlists carry the chain; a rate change resamples the rendered audio; a plugin's NaN is replaced; every refusal changes nothing; a dry run writes nothing; the MCP arguments\n");
    tempFolder().getChildFile ("fx").createDirectory();
    juce::String err;
    const auto sine = makeWav ("fx/sine.wav", 48000.0, 2, 48000, 0.5f, 440.0);
    const auto impulse = makeWav ("fx/impulse.wav", 48000.0, 2, 4800, 0.5f, 0.0, 100);
    const auto out = tempFolder().getChildFile ("fx-out");

    // 1. the gain is sample-exact, the clip plays the rendered WAV, the original stays, and the chain is recorded
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (sine, "Sine", err);
        Editor ed (s);
        const auto original = s.loadPooled (sine, err);
        Editor::ClipEffectsResult res;
        const float g = juce::Decibels::decibelsToGain (-6.0f);
        test::check (ed.setClipEffects (0, 0, { gainSpec (-6.0f) }, out, false, res, err) && res.file.existsAsFile(), "a gain of -6 dB is rendered to a WAV: " + err);
        const auto& c = s.tracks[0]->clips[0];
        test::check (c.fx.size() == 1 && c.fx[0].plugin == "Test Gain" && c.fxOriginal == sine && c.file == res.file && res.file.getParentDirectory() == out,
                     "the clip keeps the original and its chain, and plays the WAV beside them");
        test::check (c.audio != nullptr && original != nullptr && c.audio->getNumSamples() == 48000 && sameScaled (*c.audio, *original, g),
                     "the gain is applied sample for sample: every sample of the original times the gain");
        test::check (res.samples == 48000 && res.names.size() == 1 && res.names[0] == "Test Gain", "the result reports the output length and the plugin");
    }

    // 2. a plugin with latency: the impulse stays at its place, the latency is cut off the front, the output is as long as the input
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (impulse, "Impulse", err);
        Editor ed (s);
        Editor::ClipEffectsResult res;
        test::check (ed.setClipEffects (0, 0, { plainSpec ("Test Delay") }, out, false, res, err), "a 64-sample delay is put on the clip: " + err);
        const auto& audio = *s.tracks[0]->clips[0].audio;
        test::check (std::abs (audio.getSample (0, 100) - 0.5f) < 1e-6f && audio.getSample (0, 164) == 0.0f && audio.getSample (0, 99) == 0.0f,
                     "the latency is taken off: the impulse is at sample 100 as in the original, not at 164");
        test::check (audio.getNumSamples() == 4800, "the output is exactly as long as the original (the 64-sample tail is cut)");
    }

    // 3. a second apply renders from the original: no stacking
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (sine, "Sine2", err);
        Editor ed (s);
        const auto original = s.loadPooled (sine, err);
        Editor::ClipEffectsResult res;
        const float g = juce::Decibels::decibelsToGain (-6.0f);
        const bool first = ed.setClipEffects (0, 0, { gainSpec (-6.0f) }, out, false, res, err);
        const bool second = ed.setClipEffects (0, 0, { gainSpec (-6.0f) }, out, false, res, err);
        test::check (first && second, "the same chain is applied twice: " + err);
        test::check (sameScaled (*s.tracks[0]->clips[0].audio, *original, g) && s.tracks[0]->clips[0].fx.size() == 1,
                     "the second render is the original times the gain once (-6 dB, not -12), and the chain has one plugin");
    }

    // 4. [] restores the original byte for byte; the apply and the restore are one undo step each
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (sine, "Sine3", err);
        Editor ed (s);
        const juce::AudioBuffer<float> beforeCopy (*s.tracks[0]->clips[0].audio);
        Editor::ClipEffectsResult res;
        test::check (ed.setClipEffects (0, 0, { gainSpec (-6.0f) }, out, false, res, err), "a chain is on the clip before it is removed");
        test::check (ed.undoLabel() == "Clip effects", "the apply is one undo step labelled 'Clip effects'");
        test::check (ed.setClipEffects (0, 0, {}, out, false, res, err), "[] restores the original: " + err);
        const auto& c = s.tracks[0]->clips[0];
        test::check (c.fx.empty() && c.fxOriginal == juce::File() && c.file == sine && c.audio != nullptr && sameSamples (*c.audio, beforeCopy),
                     "after [] the clip plays the original file, and its render is the same bytes as before the chain");
        test::check (ed.undoLabel() == "Restore clip", "the restore is an undo step of its own");
        test::check (ed.undo() && s.tracks[0]->clips[0].fx.size() == 1, "undo brings the chain back");
        test::check (ed.undo() && s.tracks[0]->clips[0].fx.empty() && s.tracks[0]->clips[0].file == sine, "a second undo removes the chain again: the original is back");
        test::check (ed.redo() && s.tracks[0]->clips[0].fx.size() == 1, "redo makes the chain again");
        test::check (ed.redo() && s.tracks[0]->clips[0].fx.empty(), "a second redo restores the original");
    }

    // 5. a plugin's NaN is replaced by 0, so the render stays finite
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.catalog.addInternal (test::GainPlugin::description ("Test Noisy"), [] (double, int) -> std::unique_ptr<juce::AudioPluginInstance>
        {
            auto p = std::make_unique<test::GainPlugin> ("Test Noisy", 0);
            p->emitNan = true;
            return p;
        });
        s.addTrack (sine, "Noisy", err);
        Editor ed (s);
        Editor::ClipEffectsResult res;
        test::check (ed.setClipEffects (0, 0, { plainSpec ("Test Noisy") }, out, false, res, err), "a plugin that emits a NaN is put on a clip: " + err);
        bool finite = true;
        const auto& audio = *s.tracks[0]->clips[0].audio;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < audio.getNumSamples(); ++i)
                finite = finite && std::isfinite (audio.getSample (ch, i));
        test::check (finite, "the NaN is replaced with 0: every sample of the rendered clip is finite");
    }

    // 6. a stretched clip keeps its stretch: rendered from the original, then stretched again; [] gives back the same stretched audio
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (sine, "Stretch", err);
        Editor ed (s);
        olympus::StretchParams p;
        p.ratio = 2.0;
        olympus::StretchResult sr;
        test::check (ed.stretchClip (0, 0, p, false, sr, err), "the clip is stretched to twice its length: " + err);
        const juce::AudioBuffer<float> stretchedBefore (*s.tracks[0]->clips[0].audio);
        Editor::ClipEffectsResult res;
        test::check (ed.setClipEffects (0, 0, { gainSpec (-6.0f) }, out, false, res, err), "a gain on the stretched clip: " + err);
        const auto& c = s.tracks[0]->clips[0];
        test::check (c.isStretched() && c.stretch == 2.0 && c.source != nullptr && c.source->getNumSamples() == 48000
                         && sameScaled (*c.source, *s.loadPooled (sine, err), juce::Decibels::decibelsToGain (-6.0f)),
                     "the stretch is kept (ratio 2) and its source is the gained original");
        test::check (c.audio->getNumSamples() == 96000, "the stretched audio is twice as long as the source");
        test::check (ed.setClipEffects (0, 0, {}, out, false, res, err) && s.tracks[0]->clips[0].isStretched()
                         && sameSamples (*s.tracks[0]->clips[0].audio, stretchedBefore),
                     "[] on the stretched clip gives back the same stretched audio, byte for byte");
    }

    // 7. the project: version 8 with the original and the chain; a load plays the WAV and keeps the chain; a project with no effect is not version 8
    {
        const auto dir = tempFolder().getChildFile ("fx-proj");
        dir.createDirectory();
        Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (sine, "Saved", err);
        Editor ed (s);
        Editor::ClipEffectsResult res;
        test::check (ed.setClipEffects (0, 0, { gainSpec (-6.0f), plainSpec ("Test Delay") }, dir.getChildFile ("Saved Effects"), false, res, err),
                     "two plugins are put on a clip beside the project: " + err);
        const auto proj = dir.getChildFile ("fx.olympus");
        test::check (s.save (proj, err), "the project is saved: " + err);
        const auto xmlText = proj.loadFileAsString();
        test::check (xmlText.contains ("version=\"8\"") && xmlText.contains ("originalFile=") && xmlText.contains ("<Effect"), "the project is version 8 and holds the original and the Effect children");
        Session back;
        test::addTestPlugins (back.catalog);
        test::check (back.load (proj, err) && back.tracks[0]->clips[0].fx.size() == 2 && back.tracks[0]->clips[0].fx[0].plugin == "Test Gain"
                         && back.tracks[0]->clips[0].fx[1].plugin == "Test Delay" && back.tracks[0]->clips[0].fxOriginal == sine,
                     "the project loads: both effects in order, the original kept: " + err);
        test::check (back.tracks[0]->clips[0].audio != nullptr && back.tracks[0]->clips[0].file == res.file, "the clip plays the rendered WAV (no plugin was made to load it)");
        Session plain;
        test::addTestPlugins (plain.catalog);
        plain.addTrack (sine, "Plain", err);
        const auto plainProj = dir.getChildFile ("plain.olympus");
        test::check (plain.save (plainProj, err), "a session with no effects is saved");
        const auto plainText = plainProj.loadFileAsString();
        test::check (! plainText.contains ("version=\"8\"") && ! plainText.contains ("<Effect") && ! plainText.contains ("originalFile"),
                     "a session with no effect is not version 8, and its clips carry no effect fields");
    }

    // 8. a missing WAV is a warning that keeps the chain and the original; the chain can be rendered again or removed; a missing original refuses
    {
        const auto dir = tempFolder().getChildFile ("fx-missing");
        dir.createDirectory();
        const auto own = makeWav ("fx-missing/own.wav", 48000.0, 2, 4800, 0.5f, 330.0);
        Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (own, "Own", err);
        Editor ed (s);
        Editor::ClipEffectsResult res;
        test::check (ed.setClipEffects (0, 0, { gainSpec (-6.0f) }, dir.getChildFile ("out"), false, res, err), "a chain is on a clip for the missing-WAV check");
        const auto proj = dir.getChildFile ("m.olympus");
        test::check (s.save (proj, err), "the project is saved");
        const auto wav = res.file;
        wav.deleteFile();
        Session back;
        test::addTestPlugins (back.catalog);
        test::check (back.load (proj, err) && back.tracks[0]->clips[0].audio == nullptr && back.tracks[0]->clips[0].fx.size() == 1
                         && back.tracks[0]->clips[0].fxOriginal == own && ! back.warnings.isEmpty(),
                     "a missing WAV warns and keeps the chain and the original");
        Editor bed (back);
        test::check (bed.setClipEffects (0, 0, { gainSpec (-6.0f) }, dir.getChildFile ("out"), false, res, err) && back.tracks[0]->clips[0].audio != nullptr
                         && res.file.existsAsFile(),
                     "a lost render is made again from the original: " + err);
        // relinking the lost render: the same file name keeps the chain, another file is played as it is, with no effects claimed
        const auto moved = dir.getChildFile ("moved").getChildFile (res.file.getFileName());
        moved.getParentDirectory().createDirectory();
        res.file.copyFileTo (moved);
        olympus::Clip relinked = back.tracks[0]->clips[0];
        const auto pooled = back.loadPooled (moved, err);
        Session::relinkClipLocked (relinked, moved, pooled);
        test::check (relinked.file == moved && relinked.fx.size() == 1, "a render found elsewhere under its own name keeps the chain");
        Session::relinkClipLocked (relinked, own, pooled);
        test::check (relinked.fx.empty() && relinked.fxOriginal == juce::File(), "relinked to another file, the clip claims no effects");
        res.file.deleteFile();
        Session again;
        test::addTestPlugins (again.catalog);
        const bool reloaded = again.load (proj, err); // the saved project still names the first, deleted render
        Editor aed (again);
        test::check (reloaded && aed.setClipEffects (0, 0, {}, dir.getChildFile ("out"), false, res, err) && again.tracks[0]->clips[0].audio != nullptr
                         && again.tracks[0]->clips[0].file == own && again.tracks[0]->clips[0].fx.empty(),
                     "with the render missing, [] still restores the original: " + err);

        // a missing original: saved with its chain and loaded again (so the original is only on disk), the original is deleted, and the
        // next apply is refused with the reason and changes nothing
        const auto source = makeWav ("fx-missing/orig2.wav", 48000.0, 2, 4800, 0.5f, 330.0);
        Session gone;
        test::addTestPlugins (gone.catalog);
        gone.addTrack (source, "Gone", err);
        Editor ged (gone);
        test::check (ged.setClipEffects (0, 0, { gainSpec (-6.0f) }, dir.getChildFile ("out"), false, res, err), "a chain for the missing-original check");
        const auto goneProj = dir.getChildFile ("gone.olympus");
        test::check (gone.save (goneProj, err), "the chain is saved with its original");
        Session loaded;
        test::addTestPlugins (loaded.catalog);
        test::check (loaded.load (goneProj, err) && loaded.tracks[0]->clips[0].fx.size() == 1, "and loaded, so the original is only on disk: " + err);
        Editor led (loaded);
        const auto before = stateOf (loaded, led);
        const auto keptOriginal = loaded.tracks[0]->clips[0].fxOriginal;
        test::check (keptOriginal.deleteFile(), "the original is deleted");
        err = {};
        test::check (! led.setClipEffects (0, 0, { gainSpec (-3.0f) }, dir.getChildFile ("out"), false, res, err) && err.contains ("original")
                         && stateOf (loaded, led) == before && loaded.tracks[0]->clips[0].fxOriginal == keptOriginal,
                     "an apply whose original is gone is refused with the reason, and nothing changes: " + err);
        Session later;
        test::addTestPlugins (later.catalog);
        test::check (later.load (goneProj, err) && later.tracks[0]->clips[0].audio != nullptr && later.warnings.joinIntoString ("\n").contains ("original file"),
                     "opening it warns that the original is missing, and the render still plays");
        auto text = goneProj.loadFileAsString();
        const auto from = text.indexOf ("state=\"");
        text = text.substring (0, from + 7) + "not base64" + text.substring (text.indexOfChar (from + 7, '"'));
        goneProj.replaceWithText (text);
        Session bad;
        test::addTestPlugins (bad.catalog);
        test::check (bad.load (goneProj, err) && bad.tracks[0]->clips[0].fx.size() == 1 && bad.tracks[0]->clips[0].fx[0].state.getSize() == 0
                         && bad.warnings.joinIntoString ("\n").contains ("saved settings"),
                     "a corrupt saved state is a warning, and the chain is kept");
    }

    // 9. playlists: a clip with a chain on a playlist is copied with it, saved with both, and comes back with both
    {
        const auto dir = tempFolder().getChildFile ("fx-playlists");
        dir.createDirectory();
        Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (sine, "PL", err);
        Editor ed (s);
        Editor::ClipEffectsResult res;
        test::check (ed.setClipEffects (0, 0, { gainSpec (-6.0f) }, dir.getChildFile ("PL Effects"), false, res, err), "a chain on the playing playlist: " + err);
        test::check (ed.newPlaylist (0, "Second", true, err), "a second playlist copies the clips: " + err);
        test::check (effectClips (s) == 2, "both playlists hold the clip with its chain");
        const auto proj = dir.getChildFile ("pl.olympus");
        test::check (s.save (proj, err), "saved with two playlists");
        Session back;
        test::addTestPlugins (back.catalog);
        test::check (back.load (proj, err) && effectClips (back) == 2, "the playlist clips come back with their chains: " + err);
    }

    // 10. a rate change resamples the rendered audio; a later restore renders the original at the new rate
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (sine, "Rate", err);
        Editor ed (s);
        Editor::ClipEffectsResult res;
        test::check (ed.setClipEffects (0, 0, { gainSpec (-6.0f) }, out, false, res, err), "a chain before the rate change");
        test::check (s.adoptRate (96000.0, err), "the session adopts 96 kHz: " + err);
        test::check (std::abs (s.tracks[0]->clips[0].audio->getNumSamples() - 96000) <= 2, "the rendered audio is resampled with the session (about 96000 samples)");
        test::check (ed.setClipEffects (0, 0, {}, out, false, res, err) && std::abs (s.tracks[0]->clips[0].audio->getNumSamples() - 96000) <= 2,
                     "a restore after the rate change renders the original at 96 kHz: " + err);
    }

    // 11. the refusals: each changes nothing and gives its reason
    {
        Session s;
        test::addTestPlugins (s.catalog);
        test::addBusPlugins (s.catalog);
        s.addTrack (sine, "Ref", err);                  // track 0
        Editor ed (s);
        ed.addMidiTrack ("Midi");                       // track 1
        ed.addBusTrack ("Bus", err);                    // track 2
        s.addTrack (sine, "Frozen", err);               // track 3
        test::check (ed.freezeTrack (3, tempFolder().getChildFile ("fx/frozen.wav"), err), "track 3 is frozen for the refusal checks: " + err);
        Editor::ClipEffectsResult res;
        const auto refuse = [&] (auto call, const char* why)
        {
            err = {};
            const auto before = stateOf (s, ed);
            const bool ok = call();
            return ! ok && err.contains (why) && stateOf (s, ed) == before;
        };
        const auto gain = gainSpec (-6.0f);
        test::check (refuse ([&] { return ed.setClipEffects (7, 0, { gain }, out, false, res, err); }, "No track 7"), "a track that is not there is refused");
        test::check (refuse ([&] { return ed.setClipEffects (0, 9, { gain }, out, false, res, err); }, "No clip 9"), "a clip that is not there is refused");
        test::check (refuse ([&] { return ed.setClipEffects (1, 0, { gain }, out, false, res, err); }, "MIDI track"), "a MIDI track is refused");
        test::check (refuse ([&] { return ed.setClipEffects (2, 0, { gain }, out, false, res, err); }, "bus"), "a bus is refused");
        test::check (refuse ([&] { return ed.setClipEffects (3, 0, { gain }, out, false, res, err); }, "frozen"), "a frozen track is refused");
        test::check (refuse ([&] { return ed.setClipEffects (0, 0, { plainSpec ("Nope") }, out, false, res, err); }, "No plugin named 'Nope'"),
                     "an unknown plugin is refused by name");
        test::check (refuse ([&] { return ed.setClipEffects (0, 0, { plainSpec ("Test Mono") }, out, false, res, err); }, "stereo"),
                     "a plugin that cannot run stereo is refused with the reason");
        s.renderBusy = true;
        test::check (refuse ([&] { return ed.setClipEffects (0, 0, { gain }, out, false, res, err); }, "A render is running"), "a render running is refused");
        s.renderBusy = false;
        s.recording = true;
        test::check (refuse ([&] { return ed.setClipEffects (0, 0, { gain }, out, false, res, err); }, "recording"), "a take recording is refused");
        s.recording = false;
    }

    // 12. a dry run resolves the plugins and reports the output; it writes no file and makes no undo step
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (sine, "Dry", err);
        Editor ed (s);
        const auto dryFolder = tempFolder().getChildFile ("fx-dry");
        const auto before = stateOf (s, ed);
        Editor::ClipEffectsResult res;
        test::check (ed.setClipEffects (0, 0, { gainSpec (-6.0f), plainSpec ("Test Delay") }, dryFolder, true, res, err)
                         && res.names.size() == 2 && res.samples == 48000 && ! res.file.existsAsFile(),
                     "a dry run reports the two plugins and the output length, and no file");
        test::check (stateOf (s, ed) == before && filesIn (dryFolder) == 0 && ! dryFolder.isDirectory() && s.tracks[0]->clips[0].fx.empty(),
                     "a dry run changes nothing: no chain, no undo step, no file in the folder");
    }

    // 13. the MCP tool: names and objects with a state, the dry run, the real apply beside the project, and its refusals
    {
        Session s;
        test::addTestPlugins (s.catalog);
        const auto dir = tempFolder().getChildFile ("fx-mcp");
        dir.createDirectory();
        s.addTrack (sine, "Mcp", err);
        olympus::McpServer server (s);
        const auto dry = toolJson (toolCall (server, "set_clip_effects", "{\"track\":0,\"clip\":0,\"plugins\":[\"Test Gain\",\"Test Delay\"],\"dry_run\":true}"));
        test::check (! (bool) dry["isError"] && (bool) dry["dry_run"] && (int) dry["output_samples"] == 48000 && dry["plugins"].getArray() != nullptr
                         && dry["plugins"].getArray()->size() == 2 && s.tracks[0]->clips[0].fx.empty(),
                     "set_clip_effects with a dry run lists the two plugins and the output, and changes nothing");
        test::check ((bool) toolCall (server, "set_clip_effects", "{\"track\":0,\"clip\":0,\"plugins\":[\"Nope\"]}")["isError"] && s.tracks[0]->clips[0].fx.empty(),
                     "an unknown plugin in the tool is isError and changes nothing");
        test::check ((bool) toolCall (server, "set_clip_effects", "{\"track\":0,\"clip\":0,\"plugins\":[{\"state\":\"AAAA\"}]}")["isError"]
                         && (bool) toolCall (server, "set_clip_effects", "{\"track\":0,\"clip\":0,\"plugins\":[{\"plugin\":\"Test Gain\",\"state\":\"!!not base64!!\"}]}")["isError"],
                     "an object without a plugin name, and a state that is not base64, are isError");
        test::check ((bool) toolCall (server, "set_clip_effects", "{\"track\":0,\"clip\":0}")["isError"] && (bool) toolCall (server, "set_clip_effects", "{\"track\":0,\"clip\":0,\"plugins\":\"Test Gain\"}")["isError"],
                     "a missing or non-array 'plugins' is isError");
        juce::String many = "[";
        for (int i = 0; i < 65; ++i) many += (i ? ",\"Test Gain\"" : "\"Test Gain\"");
        many += "]";
        test::check ((bool) toolCall (server, "set_clip_effects", "{\"track\":0,\"clip\":0,\"plugins\":" + many + "}")["isError"] && s.tracks[0]->clips[0].fx.empty(),
                     "more plugins than a chain takes is isError and changes nothing");
        s.save (dir.getChildFile ("mcp.olympus"), err);
        const auto real = toolJson (toolCall (server, "set_clip_effects", "{\"track\":0,\"clip\":0,\"plugins\":[\"Test Gain\"]}"));
        test::check (! (bool) real["isError"] && s.tracks[0]->clips[0].fx.size() == 1 && s.tracks[0]->clips[0].file.getParentDirectory().getFileName() == "mcp Effects",
                     "set_clip_effects with a project beside it writes the WAV into '<project> Effects' and the clip plays it");
        test::check (! (bool) toolCall (server, "set_clip_effects", "{\"track\":0,\"clip\":0,\"plugins\":[]}")["isError"] && s.tracks[0]->clips[0].fx.empty(),
                     "set_clip_effects with [] restores the original");
    }
}
