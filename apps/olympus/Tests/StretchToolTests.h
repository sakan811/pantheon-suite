// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [94] The time-stretch tools (P3 slice 3): stretch_clip (ratio, length, bpm, pitch, quality), detect_transients, strip_silence and
// conform_to_tempo, each with its result, a refusal, dry_run (no change, no undo step, no dirty flag) and one undo step.
namespace stretchtooltest
{
// Clicks at 120 bpm: the k-th click's onset is (k+1) beats (0.5 s each) plus its own offset in ms; a 15 ms decaying 1 kHz burst.
inline const double kClickOffsetsMs[10] = { 40, -40, 25, -30, 10, -15, 35, -25, 5, -38 };

inline juce::File makeClickFile (const juce::String& name, double rate, double seconds)
{
    const int length = (int) std::llround (rate * seconds);
    juce::AudioBuffer<float> b (2, length);
    b.clear();
    for (int k = 0; k < 10; ++k)
    {
        const int first = (int) std::llround (((k + 1) * 0.5 + kClickOffsetsMs[k] * 0.001) * rate);
        for (int i = 0; i < (int) (0.015 * rate); ++i)
        {
            const int at = first + i;
            if (at < 0 || at >= length)
                break;
            const float v = (float) (0.8 * std::exp (-i / (0.004 * rate)) * std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / rate));
            b.setSample (0, at, v);
            b.setSample (1, at, v);
        }
    }
    auto file = tempFolder().getChildFile (name);
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (rate).withNumChannels (2).withBitsPerSample (24));
    writer->writeFromAudioSampleBuffer (b, 0, length);
    return file;
}

// The first sample within `radius` of `centre` whose level reaches 0.08 on either channel, or -1.
inline juce::int64 onsetNear (const juce::AudioBuffer<float>& b, juce::int64 centre, juce::int64 radius)
{
    for (juce::int64 i = juce::jmax ((juce::int64) 0, centre - radius); i < juce::jmin ((juce::int64) b.getNumSamples(), centre + radius); ++i)
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            if (std::abs (b.getSample (ch, (int) i)) >= 0.08f)
                return i;
    return -1;
}

inline juce::var call_undo (McpServer& server)
{
    return toolCall (server, "undo", "{}");
}

inline bool silentFrom (const juce::AudioBuffer<float>& b, int from, int to)
{
    for (int i = from; i < to; ++i)
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            if (std::abs (b.getSample (ch, i)) > 1.0e-6f)
                return false;
    return true;
}
} // namespace stretchtooltest

inline void stretchToolChecks()
{
    using namespace stretchtooltest;
    std::printf ("[94] Time-stretch tools: stretch_clip gives the lengths for ratio, length_seconds and from/to bpm, refuses two lengths and a lone bpm, and dry_run changes nothing; detect_transients finds the ten clicks within 1 ms; strip_silence cuts tone/silence/tone into two clips and keeps the render outside the gap, and refuses a silent clip; conform_to_tempo puts every click within 1 ms of its grid line and one undo restores the render bytes\n");
    tempFolder().getChildFile ("tools").createDirectory();
    juce::String err;
    const auto failed = [] (const juce::var& r) { return (bool) r["isError"]; };
    const auto said = [] (const juce::var& r, const char* text) { return r["content"][0]["text"].toString().contains (text); };
    const double rate = 48000.0;

    // 1. stretch_clip: ratio, length_seconds and from/to bpm give the lengths; refusals; dry_run changes nothing
    {
        Session s;
        s.addTrack (makeClickFile ("tools/clicks-a.wav", rate, 6.0), "A", err);
        McpServer server (s);
        s.dirty = false;
        const auto before = mixOf (s, 0, 0, 288000);
        const auto dry = toolCall (server, "stretch_clip", "{\"track\":\"0\",\"clip\":0,\"ratio\":1.5,\"pitch_semitones\":2,\"dry_run\":true}");
        const auto dryJson = toolJson (dry);
        test::check (! failed (dry) && dryJson["length_before_samples"].toString() == "288000" && dryJson["length_after_samples"].toString() == "432000"
                         && std::abs ((double) dryJson["length_after_seconds"] - 9.0) < 1e-6 && (bool) dryJson["dry_run"],
                     "stretch_clip dry run: 288000 samples (6 s) would become 432000 (9 s), ratio 1.5");
        test::check (! s.dirty && sameSamples (before, mixOf (s, 0, 0, 288000), 0, 288000) && failed (call_undo (server)),
                     "stretch_clip dry run changes no render bytes, makes no undo step and leaves the session clean");
        test::check (failed (toolCall (server, "stretch_clip", "{\"track\":\"0\",\"clip\":0,\"ratio\":1.5,\"length_seconds\":4}")) && said (toolCall (server, "stretch_clip", "{\"track\":\"0\",\"clip\":0,\"ratio\":1.5,\"length_seconds\":4}"), "one length"),
                     "stretch_clip refuses two length forms and says so");
        test::check (failed (toolCall (server, "stretch_clip", "{\"track\":\"0\",\"clip\":0,\"from_bpm\":120}")), "stretch_clip refuses a lone from_bpm");
        test::check (failed (toolCall (server, "stretch_clip", "{\"track\":\"0\",\"clip\":0}")), "stretch_clip with nothing to change is refused");

        const auto applied = toolJson (toolCall (server, "stretch_clip", "{\"track\":\"0\",\"clip\":0,\"length_seconds\":9}"));
        test::check (applied["length_after_samples"].toString() == "432000" && std::abs ((double) applied["ratio"] - 1.5) < 1e-9,
                     "length_seconds 9 on a 6 s clip: 432000 samples, ratio 1.5");
        test::check (s.tracks[0]->clips[0].length == 432000 && s.dirty, "the length_seconds stretch is in the session");
        test::check (! failed (call_undo (server)) && s.tracks[0]->clips[0].length == 288000 && sameSamples (before, mixOf (s, 0, 0, 288000), 0, 288000),
                     "one undo restores the clip's length and its render bytes");
    }
    {
        Session s;
        s.addTrack (makeClickFile ("tools/clicks-b.wav", rate, 6.0), "B", err);
        McpServer server (s);
        const auto r = toolJson (toolCall (server, "stretch_clip", "{\"track\":\"0\",\"clip\":0,\"from_bpm\":120,\"to_bpm\":80}"));
        test::check (r["length_after_samples"].toString() == "432000" && std::abs ((double) r["ratio"] - 1.5) < 1e-9,
                     "from_bpm 120 to_bpm 80: the ratio is 120 / 80 = 1.5, so 432000 samples");
        const auto q = toolJson (toolCall (server, "stretch_clip", "{\"track\":\"0\",\"clip\":0,\"pitch_semitones\":-3,\"quality\":\"fast\"}"));
        test::check (std::abs ((double) q["pitch_semitones"] + 3.0) < 1e-9 && q["quality"].toString() == "fast" && q["length_after_samples"].toString() == "432000",
                     "pitch and quality alone keep the length and report the pitch and quality");
        test::check (failed (toolCall (server, "stretch_clip", "{\"track\":\"0\",\"clip\":0,\"quality\":\"best\"}")), "stretch_clip refuses an unknown quality");
    }

    // 2. detect_transients: the ten clicks, each within 1 ms of its onset; sensitivity is checked
    {
        Session s;
        s.addTrack (makeClickFile ("tools/clicks-c.wav", rate, 6.0), "C", err);
        McpServer server (s);
        const auto r = toolJson (toolCall (server, "detect_transients", "{\"track\":\"0\",\"clip\":0}"));
        bool near = (int) r["count"] == 10;
        for (int k = 0; near && k < 10 && k < (int) r["transients"].size(); ++k)
            near = std::abs ((double) r["transients"][k]["samples"] - ((k + 1) * 24000.0 + kClickOffsetsMs[k] * 48.0)) <= 48.0;
        test::check (near, "detect_transients finds the ten clicks, each within 48 samples (1 ms) of its onset");
        test::check (near && std::abs ((double) r["transients"][0]["seconds"] - (0.5 + kClickOffsetsMs[0] * 0.001)) < 0.001 && (int) r["transients"][0]["bar"] == 1,
                     "a transient is reported in seconds, with its bar and beat");
        test::check (failed (toolCall (server, "detect_transients", "{\"track\":\"0\",\"clip\":0,\"sensitivity\":2}")), "detect_transients refuses a sensitivity above 1");
    }

    // 3. strip_silence: tone, silence, tone; the render outside the removed gap is unchanged; refusals; nothing to cut
    {
        Session s;
        juce::AudioBuffer<float> b (2, 144000);
        b.clear();
        for (int i = 0; i < 48000; ++i)
            for (int ch = 0; ch < 2; ++ch)
                b.setSample (ch, i, 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * i / rate));
        for (int i = 96000; i < 144000; ++i)
            for (int ch = 0; ch < 2; ++ch)
                b.setSample (ch, i, 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * i / rate));
        auto file = tempFolder().getChildFile ("tools/tone-gap.wav");
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
        wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (rate).withNumChannels (2).withBitsPerSample (24))->writeFromAudioSampleBuffer (b, 0, 144000);
        s.addTrack (file, "Gap", err);
        McpServer server (s);
        const auto original = mixOf (s, 0, 0, 144000);
        const auto dry = toolJson (toolCall (server, "strip_silence", "{\"track\":\"0\",\"clip\":0,\"dry_run\":true}"));
        test::check (dry["regions"].size() == 2 && (int) dry["clips"] == 1 && ! (bool) dry["nothing_to_cut"], "strip_silence dry run lists two regions and changes no clip");
        test::check (failed (call_undo (server)) && sameSamples (original, mixOf (s, 0, 0, 144000), 0, 144000), "strip_silence dry run makes no undo step and changes no render");

        const auto r = toolJson (toolCall (server, "strip_silence", "{\"track\":\"0\",\"clip\":0}"));
        const auto& clips = s.tracks[0]->clips;
        test::check (clips.size() == 2 && (int) r["clips"] == 2, "strip_silence leaves two clips for tone, silence, tone");
        // the regions: 0 to 1 s and 2 s to 3 s, each padded by 10 ms (the 10 ms window is the granularity)
        test::check (clips.size() == 2 && clips[0].start == 0 && std::abs (clips[0].length - 48000) <= 480 && std::abs (clips[1].start - 95520) <= 480
                         && std::abs (clips[1].length - 48480) <= 480,
                     "the first piece starts at 0 and the second at 2 s less the 10 ms pad, each about a second long");
        test::check (sameSamples (original, mixOf (s, 0, 0, 48000), 0, 48000) && sameSamples (original, mixOf (s, 0, 0, 144000), 96000, 144000),
                     "the render equals the original outside the removed gap");
        test::check (silentFrom (mixOf (s, 0, 0, 144000), 48480, 95520), "the removed gap is silent");

        test::check (! failed (call_undo (server)) && s.tracks[0]->clips.size() == 1 && sameSamples (original, mixOf (s, 0, 0, 144000), 0, 144000),
                     "one undo restores the clip and the render bytes");

        juce::AudioBuffer<float> loud (2, 48000);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 48000; ++i)
                loud.setSample (ch, i, 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * i / rate));
        auto whole = tempFolder().getChildFile ("tools/tone-only.wav");
        whole.deleteFile();
        std::unique_ptr<juce::OutputStream> ws (whole.createOutputStream());
        wav.createWriterFor (ws, juce::AudioFormatWriter::Options {}.withSampleRate (rate).withNumChannels (2).withBitsPerSample (24))->writeFromAudioSampleBuffer (loud, 0, 48000);
        Session t;
        t.addTrack (whole, "Tone", err);
        McpServer tserver (t);
        t.dirty = false;
        const auto nothing = toolJson (toolCall (tserver, "strip_silence", "{\"track\":\"0\",\"clip\":0}"));
        test::check (! failed (toolCall (tserver, "strip_silence", "{\"track\":\"0\",\"clip\":0}")) && (bool) nothing["nothing_to_cut"] && t.tracks[0]->clips.size() == 1 && ! t.dirty,
                     "a clip with nothing to cut is ok, says so, and makes no undo step");

        Session u;
        juce::AudioBuffer<float> quiet (2, 48000);
        quiet.clear();
        auto silent = tempFolder().getChildFile ("tools/silent.wav");
        silent.deleteFile();
        std::unique_ptr<juce::OutputStream> ss (silent.createOutputStream());
        wav.createWriterFor (ss, juce::AudioFormatWriter::Options {}.withSampleRate (rate).withNumChannels (2).withBitsPerSample (24))->writeFromAudioSampleBuffer (quiet, 0, 48000);
        u.addTrack (silent, "Silent", err);
        McpServer userver (u);
        test::check (failed (toolCall (userver, "strip_silence", "{\"track\":\"0\",\"clip\":0}")) && said (toolCall (userver, "strip_silence", "{\"track\":\"0\",\"clip\":0}"), "delete_clip"),
                     "a silent clip is refused and the reason names delete_clip");
    }

    // 4. conform_to_tempo: every click within 1 ms of its grid line; dry_run; one undo restores the render
    {
        Session s;
        s.addTrack (makeClickFile ("tools/clicks-d.wav", rate, 6.0), "D", err);
        McpServer server (s);
        s.dirty = false;
        const auto before = mixOf (s, 0, 0, 288000);
        const auto dry = toolJson (toolCall (server, "conform_to_tempo", "{\"track\":\"0\",\"grid\":\"1/4\",\"dry_run\":true}"));
        test::check (dry["clips"].size() == 1 && (int) dry["clips"][0]["moves"].size() == 10 && dry["clips"][0]["moved"].isVoid() && ! s.dirty
                         && sameSamples (before, mixOf (s, 0, 0, 288000), 0, 288000) && failed (call_undo (server)),
                     "conform_to_tempo dry run lists ten moves, changes no render and makes no undo step");

        const auto r = toolJson (toolCall (server, "conform_to_tempo", "{\"track\":\"0\",\"grid\":\"1/4\"}"));
        test::check (r["clips"].size() == 1 && (int) r["clips"][0]["skipped"].size() == 0 && std::abs ((double) r["clips"][0]["ratio"] - 1.0) > 1e-6,
                     "conform_to_tempo reports one clip, no skips, and a ratio other than 1");
        const auto after = mixOf (s, 0, 0, 288000);
        juce::String offBy;
        bool onGrid = true;
        for (int k = 0; k < 10; ++k)
        {
            const juce::int64 grid = (k + 1) * 24000;
            const juce::int64 on = onsetNear (after, grid, 2400);
            if (on < 0 || std::abs (on - grid) > 48)
            {
                onGrid = false;
                offBy += juce::String (test::fmt (" click %d at %lld (grid %lld);", k, (long long) on, (long long) grid));
            }
        }
        test::check (onGrid, "every click plays within 48 samples (1 ms at 48 kHz) of its grid line:" + offBy);

        test::check (! failed (call_undo (server)) && sameSamples (before, mixOf (s, 0, 0, 288000), 0, 288000),
                     "one undo restores the render bytes of every clip");
    }
    {
        Session s;
        s.addMidiTrack ("Keys");
        McpServer server (s);
        test::check (failed (toolCall (server, "conform_to_tempo", "{\"track\":\"0\"}")) && failed (toolCall (server, "strip_silence", "{\"track\":\"0\",\"clip\":0}")),
                     "the tools refuse a MIDI track");
    }
}
