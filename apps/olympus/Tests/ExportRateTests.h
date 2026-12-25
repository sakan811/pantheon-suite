// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"
#include "ExportTests.h"

#include <cmath>
#include <cstdio>

// [132] The rest of the export: another sample rate (Resample.h), the stems in the same call, and profiles the user saved.
inline void exportRateChecks()
{
    using namespace exportcheck;
    using olympus::Session;
    std::printf ("[132] Export at another rate, with the stems, by a saved profile: the converter's pitch, level, place and what it shuts out; the files' rate and length; the stems beside the mix; profiles kept in the settings file, used, overridden and deleted; refusals\n");
    const double pi = juce::MathConstants<double>::pi;

    // 1. the converter by itself: a sine keeps its phase and level to 0.46 of the lower rate, and what the new rate cannot hold is gone
    const auto sine = [pi] (double hz, int rate, int n)
    {
        juce::AudioBuffer<float> b (2, n);
        for (int i = 0; i < n; ++i)
            for (int ch = 0; ch < 2; ++ch) b.setSample (ch, i, 0.5f * (float) std::sin (2.0 * pi * hz * i / rate));
        return b;
    };
    struct Case { int from, to; double hz; };
    for (const auto& c : { Case { 48000, 44100, 1000.0 }, Case { 48000, 44100, 20000.0 }, Case { 44100, 48000, 20000.0 }, Case { 96000, 44100, 15000.0 }, Case { 44100, 192000, 10000.0 }, Case { 48000, 88200, 5000.0 } })
    {
        const auto out = olympus::resample::convert (sine (c.hz, c.from, c.from / 4), c.from, c.to);
        double worst = 0.0;
        for (int i = c.to / 20; i < out.getNumSamples() - c.to / 20; ++i)   // away from the ends, where the sine starts and stops
            worst = juce::jmax (worst, std::abs ((double) out.getSample (0, i) - 0.5 * std::sin (2.0 * pi * c.hz * i / c.to)));
        test::check (out.getNumSamples() == c.to / 4 && worst < 5.0e-5, test::fmt ("%d to %d Hz: a %.0f Hz sine is the same sine (off by %.1e at most)", c.from, c.to, c.hz, worst));
    }
    for (const double hz : { 23000.0, 30000.0, 43000.0 })
    {
        const auto out = olympus::resample::convert (sine (hz, 96000, 24000), 96000, 44100);
        const double left = juce::Decibels::gainToDecibels ((double) out.getMagnitude (0, 2205, out.getNumSamples() - 4410) / 0.5, -200.0);
        test::check (left < -100.0, test::fmt ("%.0f Hz does not fold into a 44.1 kHz file (%.0f dB)", hz, left));
    }

    {
        int asked = 0;
        const auto out = olympus::resample::convert (sine (1000.0, 48000, 48000), 48000, 96000, [&asked] { return ++asked < 3; });
        test::check (asked == 3 && out.getNumSamples() == 0, "a conversion that is told to stop does so within a few thousand samples");
    }

    const auto root = tempFolder().getChildFile ("export-rate");
    root.deleteRecursively();
    root.createDirectory();
    juce::String err;
    Session s;
    insertcheck::prepare (s);
    build (s, 0.2f, err);
    {
        olympus::Editor ed (s);
        ed.addTrack (tone ("second", 0.1f), "Second", err);
        ed.addTrack (tone ("muted", 0.1f), "Muted", err);
        ed.setTrackMute (2, true, err);
    }
    olympus::McpServer server (s);
    const auto settings = root.getChildFile ("settings.xml");
    olympus::Settings().save (settings);
    server.setSettingsFile (settings);
    const auto args = [] (const juce::File& f, const juce::String& more) { return "{\"folder\":\"" + f.getFullPathName().replace ("\\", "\\\\") + "\"" + more + "}"; };
    const auto rateOf = [] (const juce::File& f, juce::int64& length, int& bits)
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
        length = r != nullptr ? r->lengthInSamples : 0;
        bits = r != nullptr ? (int) r->bitsPerSample : 0;
        return r != nullptr ? r->sampleRate : 0.0;
    };
    juce::int64 length = 0;
    int bits = 0;

    // 2. another rate: the file says so, is as long in seconds, as loud, and a range is cut at the same second
    const auto plain = root.getChildFile ("plain"), cd = root.getChildFile ("cd");
    toolCall (server, "export_mix", args (plain, ""));
    const auto r = toolJson (toolCall (server, "export_mix", args (cd, ",\"sample_rate\":44100")));
    test::check (rateOf (cd.getChildFile ("mix.wav"), length, bits) == 44100.0 && length == 88200 && (double) r["sample_rate_hz"] == 44100.0 && (double) r["seconds"] == 2.0, "two seconds at 44.1 kHz are 88200 samples");
    test::check (std::abs (measure (cd.getChildFile ("mix.wav")).integratedLufs - measure (plain.getChildFile ("mix.wav")).integratedLufs) < 0.02, "as loud as the mix at the session's rate");
    const auto cut = toolJson (toolCall (server, "export_mix", args (cd, ",\"sample_rate\":96000,\"ranges\":[{\"name\":\"a\",\"start_seconds\":0.5,\"end_seconds\":1.25}]")));
    test::check (rateOf (cd.getChildFile ("a.wav"), length, bits) == 96000.0 && length == 72000 && (int) cut["files"][0]["start_samples"] == 48000, "a range is cut at its seconds");

    // 3. the stems with the mix: the audible tracks, in their folder, and the mix is the same bytes as without them
    const auto both = root.getChildFile ("both");
    const auto planned = toolJson (toolCall (server, "export_mix", args (both, ",\"stems\":true,\"dry_run\":true")));
    test::check (planned["files"].size() == 3 && (bool) planned["files"][1]["stem"] && ! both.exists(), "a dry run lists the mix and two stems, and writes nothing");
    const auto done = toolJson (toolCall (server, "export_mix", args (both, ",\"stems\":true")));
    const auto stem = both.getChildFile ("stems").getChildFile ("01-Tone.wav");
    test::check (done["files"].size() == 3 && fileCount (both) == 1 && fileCount (both.getChildFile ("stems")) == 2 && stem.existsAsFile(), "the mix and the stems of the two tracks that sound");
    test::check (bytesOf (both.getChildFile ("mix.wav")) == bytesOf (plain.getChildFile ("mix.wav")), "the mix is the same bytes with the stems as without");
    const auto direct = root.getChildFile ("direct");
    toolCall (server, "render_stems", args (direct, ",\"bits\":24"));
    test::check (bytesOf (stem) == bytesOf (direct.getChildFile ("01-Tone.wav")), "a stem is the bytes render_stems writes at that depth");
    const auto loud = toolJson (toolCall (server, "export_mix", args (root.getChildFile ("loud"), ",\"stems\":true,\"sample_rate\":44100,\"format\":\"flac\",\"normalise_to\":{\"lufs\":-20}")));
    test::check (std::abs ((double) loud["files"][0]["analysis"]["integrated_lufs"] + 20.0) < 0.1 && (double) loud["files"][1]["gain_db"] == 0.0
                     && rateOf (root.getChildFile ("loud").getChildFile ("stems").getChildFile ("02-Second.flac"), length, bits) == 44100.0 && length == 88200,
                 "a level target is the mix's alone; the rate and the format are the stems' too");
    root.getChildFile ("blocked").createDirectory();
    root.getChildFile ("blocked").getChildFile ("stems").replaceWithText ("mine");
    test::check ((bool) toolCall (server, "export_mix", args (root.getChildFile ("blocked"), ",\"stems\":true"))["isError"] && fileCount (root.getChildFile ("blocked")) == 1, "a file called stems is refused, and stays alone");

    // 3b. a cancel while a file is converted leaves the folder as it was; a length that only the rate makes too long is told so
    {
        olympus::exportmix::Options o;
        olympus::exportmix::Result out;
        o.folder = root.getChildFile ("cancelled");
        o.sampleRate = 192000;
        int atShare = 0;
        const bool ok = olympus::exportmix::run (s, o, out, err, [&atShare] (float p) { return p < 0.7f || ++atShare < 3; });
        test::check (ok && out.stopped && out.items.empty() && atShare == 3 && fileCount (o.folder) == 0, "a cancel while the mix is converted stops it there and writes nothing");
        Session longOne;
        longOne.sampleRate = 48000.0;
        olympus::Editor longEd (longOne);
        longEd.addMidiClip (longOne.addMidiTrack ("Long"), 0, (juce::int64) (longOne.sampleRate * 60.0 * 100.0), "L", err);
        o.dryRun = true;
        test::check (! olympus::exportmix::run (longOne, o, out, err) && err.contains ("192.0 kHz") && err.contains ("93 min") && ! err.contains ("two hours"), "100 minutes at 192 kHz: " + err);
        o.sampleRate = 96000;
        test::check (olympus::exportmix::run (longOne, o, out, err), "and at 96 kHz they are planned: " + err);
    }

    // 4. saved profiles: kept in the settings file, read by another server, overridden by the call, deleted
    const auto kept = toolJson (toolCall (server, "set_export_profile", "{\"name\":\"Radio\",\"profile\":\"cd_16\",\"sample_rate\":44100,\"stems\":true,\"normalise_to\":{\"lufs\":-23}}"));
    test::check (kept["saved_profiles"].size() == 1 && olympus::Settings::load (settings).exportProfiles.size() == 1, "a profile is kept in the settings file");
    Session s2;
    insertcheck::prepare (s2);
    build (s2, 0.2f, err);
    olympus::McpServer other (s2);
    other.setSettingsFile (settings);
    const auto radio = root.getChildFile ("radio");
    const auto used = toolJson (toolCall (other, "export_mix", args (radio, ",\"profile\":\"radio\"")));
    test::check (used["settings"]["profile"].toString() == "Radio" && rateOf (radio.getChildFile ("mix.wav"), length, bits) == 44100.0 && bits == 16
                     && std::abs ((double) used["files"][0]["analysis"]["integrated_lufs"] + 23.0) < 0.1 && fileCount (radio.getChildFile ("stems")) == 1,
                 "another program uses it by name: 16 bits, 44.1 kHz, -23 LUFS, with the stem");
    const auto over = toolJson (toolCall (other, "export_mix", args (root.getChildFile ("over"), ",\"profile\":\"Radio\",\"bits\":24,\"stems\":false,\"sample_rate\":48000")));
    test::check (over["files"].size() == 1 && rateOf (root.getChildFile ("over").getChildFile ("mix.wav"), length, bits) == 48000.0 && bits == 24, "what the call names overrides it");
    const auto caps = toolJson (toolCall (other, "get_capabilities", "{}"));
    test::check (caps["export"]["saved_profiles"].size() == 1 && caps["export"]["sample_rates"].size() == 6, "get_capabilities lists it, and the rates");
    olympus::Settings window = olympus::Settings::load (settings);
    window.renderBits = 16;
    toolCall (other, "set_export_profile", "{\"name\":\"Second\"}");
    window.saveShared (settings);
    test::check (olympus::Settings::load (settings).exportProfiles.size() == 2, "a save by the window keeps what the server added meanwhile");
    toolCall (server, "set_export_profile", "{\"name\":\"radio\",\"delete\":true}");
    test::check (olympus::Settings::load (settings).exportProfiles.size() == 1 && (bool) toolCall (other, "export_mix", args (radio, ",\"profile\":\"Radio\""))["isError"], "a deleted one is gone for both");

    // 5. refusals keep nothing
    int refused = 0;
    for (const char* bad : { "{\"name\":\"\"}", "{\"name\":\"streaming\"}", "{\"name\":\"x\",\"sample_rate\":12345}", "{\"name\":\"x\",\"format\":\"flac\",\"bits\":32}", "{\"name\":\"none\",\"delete\":true}", "{\"name\":\"x\",\"stems\":1}" })
        refused += (bool) toolCall (server, "set_export_profile", bad)["isError"] ? 1 : 0;
    test::check (refused == 6 && olympus::Settings::load (settings).exportProfiles.size() == 1, test::fmt ("%d of 6 bad profiles refused, and nothing kept", refused));
}
