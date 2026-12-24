// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"
#include "ExportTests.h"

#include <cmath>
#include <cstdio>

// [115] Export formats and channels (P6): export_mix writes WAV (default), FLAC or AIFF, stereo or mono; a file is read back and measured,
// FLAC and AIFF at 32 bits and unknown names are refused, and a refusal leaves the folder as it was.
inline void exportFormatChecks()
{
    using namespace exportcheck;
    using olympus::Session;
    std::printf ("[115] Export formats: wav, flac and aiff are written and read back, mono has one channel, 32-bit flac and unknown names are refused with the folder unchanged; 108 tools\n");
    const auto root = tempFolder().getChildFile ("export-formats");
    root.deleteRecursively();
    root.createDirectory();
    juce::String err;
    Session s;
    insertcheck::prepare (s);
    build (s, 0.2f, err);
    olympus::McpServer server (s);
    const auto path = [] (const juce::File& f) { return f.getFullPathName().replace ("\\", "\\\\"); };

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    const auto info = [&] (const juce::File& f, int& channels, juce::int64& length)
    {
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
        channels = r ? (int) r->numChannels : 0;
        length = r ? r->lengthInSamples : 0;
        return r != nullptr;
    };

    const auto wavOut = root.getChildFile ("wav");
    toolCall (server, "export_mix", "{\"folder\":\"" + path (wavOut) + "\",\"bits\":24}");
    int ch = 0;
    juce::int64 wavLen = 0;
    test::check (info (wavOut.getChildFile ("mix.wav"), ch, wavLen) && ch == 2, "the default export is still mix.wav, two channels");
    const auto wavLufs = measure (wavOut.getChildFile ("mix.wav")).integratedLufs;

    for (const char* fmt : { "flac", "aiff" })
    {
        const auto out = root.getChildFile (fmt);
        const auto r = toolCall (server, "export_mix", "{\"folder\":\"" + path (out) + "\",\"bits\":24,\"format\":\"" + fmt + "\"}");
        const auto f = out.getChildFile (juce::String ("mix.") + (juce::String (fmt) == "aiff" ? "aif" : fmt));
        const auto g = out.getChildFile (juce::String ("mix.") + fmt);
        const auto file = f.existsAsFile() ? f : g;
        juce::int64 len = 0;
        test::check (! (bool) r["isError"] && info (file, ch, len) && ch == 2 && len == wavLen && fileCount (out) == 1,
                     test::fmt ("%s: one readable two-channel file as long as the WAV", fmt));
        juce::AudioBuffer<float> b;
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (file));
        b.setSize (2, (int) rd->lengthInSamples);
        rd->read (&b, 0, b.getNumSamples(), 0, true, true);
        const auto m = olympus::analyze::detail::computeLoudnessAndPeaks (b, rd->sampleRate, true);
        test::check (std::abs (m.integratedLufs - wavLufs) < 0.05, test::fmt ("%s measures the WAV's loudness (%.2f vs %.2f LUFS)", fmt, m.integratedLufs, wavLufs));
    }

    {
        const auto out = root.getChildFile ("mono");
        const auto r = toolCall (server, "export_mix", "{\"folder\":\"" + path (out) + "\",\"bits\":16,\"channels\":\"mono\"}");
        juce::int64 len = 0;
        test::check (! (bool) r["isError"] && info (out.getChildFile ("mix.wav"), ch, len) && ch == 1 && len == wavLen, "mono: the file has one channel");
    }

    {
        Session asym;
        insertcheck::prepare (asym);
        build (asym, 0.2f, err);
        olympus::McpServer asymServer (asym);
        const auto panRes = toolCall (asymServer, "set_track", "{\"track\":0,\"pan\":-1}");
        test::check (! (bool) panRes["isError"], "hard-left pan makes asymmetric L/R audio");
        const auto out = root.getChildFile ("mono-norm");
        const auto r = toolCall (asymServer, "export_mix", "{\"folder\":\"" + path (out) + "\",\"bits\":24,\"channels\":\"mono\",\"normalise_to\":{\"lufs\":-14}}");
        juce::int64 len = 0;
        const auto f = out.getChildFile ("mix.wav");
        test::check (! (bool) r["isError"] && info (f, ch, len) && ch == 1, "mono -14 LUFS export on asymmetric L/R succeeds");
        juce::AudioBuffer<float> back;
        double backRate = 0.0;
        juce::String readErr;
        test::check (olympus::exportmix::detail::readFloatWav (f, back, backRate, readErr), "mono -14 LUFS file reads back");
        const double lufs = olympus::analyze::detail::computeLoudnessAndPeaks (back, backRate, true).integratedLufs;
        test::check (std::abs (lufs - (-14.0)) < 0.1, test::fmt ("mono -14 LUFS on asymmetric L/R measures -14 LUFS within 0.1 LU (%.2f LUFS)", lufs));
    }

    const auto refuse = [&] (const char* name, const juce::String& args, const char* why)
    {
        const auto out = root.getChildFile (name);
        const auto r = toolCall (server, "export_mix", "{\"folder\":\"" + path (out) + "\"," + args + "}");
        test::check ((bool) r["isError"] && toolText (r).contains (why) && fileCount (out) == 0, juce::String ("refused: ") + why);
    };
    refuse ("r1", "\"format\":\"flac\",\"bits\":32", "16 or 24");
    refuse ("r2", "\"format\":\"aiff\",\"profile\":\"float\"", "16 or 24");
    refuse ("r3", "\"format\":\"mp3\"", "'format'");
    refuse ("r4", "\"channels\":\"surround\"", "'channels'");
}
