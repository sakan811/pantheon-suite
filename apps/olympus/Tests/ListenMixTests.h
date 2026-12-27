// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "ListenTests.h"

// [134] The listening tools for a mix: who is buried and by whom, the numbers step by step, and timing against the grid, each against sounds whose
// answer is known because the test made them.
namespace listencheck
{
inline Audio noiseBand (double seconds, double hz, double gain, double from, double to, float left = 1.0f, float right = 1.0f)
{
    // a cluster of sines a few Hz apart around `hz`: it fills one critical band steadily
    auto b = make (seconds, [&] (double t)
    {
        if (t < from || t >= to) return 0.0;
        double s = 0.0;
        for (int k = -3; k <= 3; ++k) s += std::sin (kTau * (hz + k * 9.0) * t + k * k);
        return gain * s / std::sqrt (7.0);
    });
    b.applyGain (0, 0, b.getNumSamples(), left);
    b.applyGain (1, 0, b.getNumSamples(), right);
    return b;
}

inline juce::var mixOf (const std::vector<std::pair<juce::String, Audio>>& tracks, const std::vector<listen::Span>& spans = {})
{
    const listen::MixGrid grid (kRate, tracks[0].second.getNumSamples());
    std::vector<listen::MixTrack> read;
    for (const auto& [name, audio] : tracks) read.push_back (listen::readTrack (name, audio, grid));
    return listen::describeMix (read, grid, spans, [] (double s) { return "bar " + juce::String (1 + (int) (s / 2.0)); }, 2.0);
}

inline void balance()
{
    // a lead at 1 kHz; a pad over it that is 12 dB louder, but only from 4 to 8 s; a bass far away from both
    const auto lead = noiseBand (8.0, 1000.0, 0.05, 0.0, 8.0), pad = noiseBand (8.0, 1000.0, 0.2, 4.0, 8.0), bass = noiseBand (8.0, 60.0, 0.2, 0.0, 8.0);
    const auto m = mixOf ({ { "Lead", lead }, { "Pad", pad }, { "Bass", bass } }, { { 0.0, 4.0, "Verse" }, { 4.0, 8.0, "Chorus" } });
    const auto l = m["tracks"][0], b = m["tracks"][2];
    test::check (near (l["clear_percent"], 50.0, 5.0) && l["covered"].size() == 1 && l["covered"][0]["by"].toString() == "Pad", "a lead under a 12 dB louder pad in the same band for half the song is half clear, and the pad is named: " + juce::JSON::toString (l, true));
    const auto at = l["covered"][0]["worst_at"].toString();
    test::check ((at == "bar 3" || at == "bar 4") && l["covered"][0]["mostly_at"].toString() == "920-1080 Hz", "with the band and the bar where it is worst: " + at + ", " + l["covered"][0]["mostly_at"].toString());
    test::check ((double) b["clear_percent"] > 95.0 && ! b.hasProperty ("covered"), "a bass four octaves below is clear");
    test::check (near ((double) l["by_section"][0]["against_the_rest_db"] - (double) l["by_section"][1]["against_the_rest_db"], 10.0, 6.0) && near (l["by_section"][0]["lufs"], l["by_section"][1]["lufs"], 0.2), "the sections say that the lead is the same and the rest rose");
    test::check (near (m["tracks"][1]["plays_percent"], 50.0, 5.0) && m["loudest_first"][0].toString() == "Pad", "the pad plays half the time, and is the loudest while it does");

    // the same two parts, one after the other: nothing covers anything, though their averages are equal
    const auto turns = mixOf ({ { "A", noiseBand (8.0, 1000.0, 0.1, 0.0, 4.0) }, { "B", noiseBand (8.0, 1000.0, 0.1, 4.0, 8.0) } });
    test::check ((double) turns["tracks"][0]["clear_percent"] > 95.0 && (double) turns["tracks"][1]["clear_percent"] > 95.0, "two parts that take turns do not cover each other");
    // equal and together: half; panned apart: clear, and the pan is read
    const auto same = mixOf ({ { "A", noiseBand (8.0, 1000.0, 0.1, 0.0, 8.0) }, { "B", noiseBand (8.0, 1000.0, 0.1, 0.0, 8.0) } });
    const auto apart = mixOf ({ { "A", noiseBand (8.0, 1000.0, 0.1, 0.0, 8.0, 1.0f, 0.0f) }, { "B", noiseBand (8.0, 1000.0, 0.1, 0.0, 8.0, 0.0f, 1.0f) } });
    test::check (near (same["tracks"][0]["clear_percent"], 50.0, 5.0) && (double) apart["tracks"][0]["clear_percent"] > 95.0 && near (apart["tracks"][0]["pan"], -100.0, 1.0) && near (apart["tracks"][1]["pan"], 100.0, 1.0),
                 "equal parts leave each other half, panned apart they are clear, and the pan is read");
    test::check (near (same["tracks"][0]["against_the_rest_db"], 0.0, 0.05), "two equal parts are 0 dB against each other");
}

inline void overTheSteps()
{
    // 8 s at -20 dB, one second (5 to 6) 10 dB louder with its right side turned over, silence from 7 s
    auto a = make (8.0, [] (double t) { return t >= 7.0 ? 0.0 : (t >= 5.0 && t < 6.0 ? 0.316 : 0.1) * std::sin (kTau * 1000.0 * t); });
    for (int i = (int) (5.0 * kRate); i < (int) (6.0 * kRate); ++i) a.setSample (1, i, -a.getSample (1, i));
    std::vector<juce::int64> edges;
    for (int s = 0; s <= 8; ++s) edges.push_back ((juce::int64) (s * kRate));
    const auto o = listen::overTime (a, kRate, edges, [] (juce::int64 s) { return "s" + juce::String ((int) (s / (juce::int64) kRate)); });
    test::check (o["rows"].size() == 8 && o["columns"].size() == o["rows"][0].size(), "one row a step, and a name for every column");
    const auto r = o["rows"];
    test::check (near ((double) r[5][2] - (double) r[4][2], 10.0, 0.2) && near (r[0][3], -20.0, 0.1) && near (r[0][4], 3.0, 0.1), "the loud second is 10 dB over the one before, a sine peaks where it should and has 3 dB of crest");
    test::check (r[7][2].isVoid() && near (r[5][12], -1.0, 0.01) && near (r[4][12], 1.0, 0.01), "silence is null, not a number, and the turned-over second has a correlation of -1");
    const auto notes = juce::JSON::toString (o["notes"], true);
    test::check (o["moments"]["highest_true_peaks"][0]["at"].toString() == "s5" && notes.contains ("mono) at s5") && notes.contains ("Silent or nearly at s7") && notes.contains ("over almost everything else"), "the moments are named: " + notes);
    // a sine at a quarter of the rate, sampled 45 degrees off its peaks: the samples read 3 dB low
    const auto between = make (1.0, [] (double t) { return 0.5 * std::sin (kTau * 12000.0 * t + kTau / 8.0); });
    test::check (near (listen::stepsOf (between, { 0, (juce::int64) kRate })[0].truePeakDb, -6.02, 0.1), "the true peak is read between the samples");
}

inline void rhythmOfParts()
{
    TempoMap tempo;
    tempo.sampleRate = kRate;
    tempo.points = { TempoPoint { 0.0, 120.0 } };
    const auto part = [&] (const char* name, const std::vector<double>& beats, double lateMs, double perBar = 4.0)
    {
        listen::Part p { name, true, {} };
        for (int bar = 0; bar < 4; ++bar)
            for (const double b : beats) p.hits.push_back ({ bar * perBar + b + lateMs / 500.0, (bar * perBar + b) * 0.5 + lateMs / 1000.0, 100.0 + (bar % 2) * 6 });
        return p;
    };
    const auto o = listen::describeRhythm ({ part ("Kick", { 0, 1, 2, 3 }, 0.0), part ("Bass", { 0, 1, 2.75, 3 }, 14.0), part ("Hat", { 0, 0.62, 1, 1.62, 2, 2.62, 3, 3.62 }, 0.0) }, tempo);
    const auto t = o["tracks"];
    test::check (t[0]["pattern_of_a_bar"].toString() == "X... X... X... X..." && t[1]["pattern_of_a_bar"].toString() == "X... X... ...X X...", "the patterns: " + t[0]["pattern_of_a_bar"].toString() + " | " + t[1]["pattern_of_a_bar"].toString());
    test::check (near (t[1]["typical_offset_ms"], 14.0, 0.2) && near (t[1]["spread_ms"], 0.0, 0.1) && near (t[0]["typical_offset_ms"], 0.0, 0.1) && t[1]["grid"].toString() == "sixteenths", "a bass 14 ms behind the grid is 14 ms behind the grid");
    test::check (near (t[2]["swing_percent"], 62.0, 1.0) && ! t[0].hasProperty ("swing_percent"), "a hat with its off-beats at 62 % swings, a kick on the beat does not");
    const auto pair = o["together"];
    bool found = false;
    for (int i = 0; i < pair.size(); ++i) found = found || (pair[i]["a"].toString() == "Kick" && pair[i]["b"].toString() == "Bass" && near (pair[i]["b_after_a_ms"], 14.0, 0.2) && (int) pair[i]["hit_together"] == 12);
    test::check (found, "and it lands 14 ms after the kick on the 12 hits they share");

    // from sound: clicks on eighths at 121.3 bpm, bar 1 at 0.4 s; the tempo is given a little wrong, and fitted
    const double beat = 60.0 / 121.3;
    const auto clicks = make (20.0, [&] (double t) { const double x = t - 0.4; return x < 0.0 ? 0.0 : 0.5 * std::exp (-std::fmod (x, beat / 2.0) * 80.0) * std::sin (kTau * 2000.0 * std::fmod (x, beat / 2.0)); });
    TempoMap one = tempo;
    const auto hits = listen::hitsOf (clicks, kRate, one, 0);
    const auto fit = listen::fitGrid (hits, 120.6, 0.01);
    test::check (near (fit.bpm, 121.3, 0.02) && near (fit.startSeconds, 0.4, 0.006) && fit.fit > 0.98, "the tempo of clicks is fitted to a fiftieth of a bpm: " + juce::String (fit.bpm, 3) + ", from " + juce::String (fit.startSeconds, 3) + " s");
}

inline void mixThroughTheServer()
{
    juce::String err;
    Session s;
    insertcheck::prepare (s);
    Editor ed (s);
    const auto lead = save ("lead", noiseBand (8.0, 1000.0, 0.05, 0.0, 8.0)), pad = save ("pad", noiseBand (8.0, 1000.0, 0.2, 4.0, 8.0));
    ed.addTrack (lead, "Lead", err);
    ed.addTrack (pad, "Pad", err);
    McpServer server (s);
    toolCall (server, "add_track", "{\"kind\":\"midi\",\"name\":\"Keys\"}");
    toolCall (server, "add_midi_clip", "{\"track\":2,\"start_beats\":0,\"length_beats\":16}");
    juce::String notes;
    for (int b = 0; b < 16; ++b) for (const int p : { 60, 64 }) notes << (notes.isEmpty() ? "" : ",") << "{\"start_beats\":" << b << ",\"duration_beats\":0.5,\"pitch\":" << p << "}";
    toolCall (server, "add_notes", "{\"track\":2,\"clip\":0,\"notes\":[" + notes + "]}");
    toolCall (server, "set_track", "{\"track\":2,\"gain_db\":-40}");
    const auto xml = [&] { return s.toXml (juce::File())->toString(); };
    const auto before = xml();

    const auto m = toolJson (toolCall (server, "describe_mix", "{}"));
    test::check (m["tracks"].size() == 3 && m["tracks"][0]["covered"][0]["by"].toString() == "Pad" && m["tracks"][0]["covered"][0]["worst_at"].toString().startsWith ("bar "), "describe_mix hears the session: " + juce::JSON::toString (m["tracks"][0], true));
    const auto early = toolJson (toolCall (server, "describe_mix", "{\"start_seconds\":0,\"length_seconds\":3.5}"));
    test::check (near (early["tracks"][0]["clear_percent"], 100.0, 6.0) && ! (bool) early["tracks"][1]["heard"], "and only the part asked for: before the pad comes in, the lead is clear");
    const auto t = toolJson (toolCall (server, "measure_over_time", "{\"every_bars\":2}"));
    test::check (t["rows"].size() == 2 && t["rows"][1][1].toString() == "bar 3" && t["step"].toString() == "2 bars", "measure_over_time counts in bars: " + juce::JSON::toString (t["rows"], true));
    const auto late = toolJson (toolCall (server, "measure_over_time", "{\"file\":\"" + pad.getFullPathName() + "\",\"every_seconds\":1,\"start_seconds\":3}"));
    test::check (late["rows"].size() == 5 && near (late["rows"][0][0], 3.0, 0.001) && late["rows"][0][2].isVoid() && ! late["rows"][1][2].isVoid(), "a range of a file keeps the times of the file");
    const auto wide = toolJson (toolCall (server, "measure_over_time", "{\"every_seconds\":0.1,\"file\":\"" + save ("long", make (45.0, [] (double x) { return 0.1 * std::sin (kTau * 300.0 * x); })).getFullPathName() + "\"}"));
    test::check (wide["rows"].size() <= limits::kTimeRows && wide.hasProperty ("widened"), "too many rows are made wider, and that is said");
    const auto r = toolJson (toolCall (server, "describe_rhythm", "{\"tracks\":[\"Keys\"]}"));
    test::check ((int) r["tracks"][0]["attacks"] == 16 && r["tracks"][0]["pattern_of_a_bar"].toString() == "X... X... X... X...", "describe_rhythm reads a chord as one attack: " + juce::JSON::toString (r["tracks"], true));

    // analyze_audio over a stretch, and its curve
    const auto part = toolJson (toolCall (server, "analyze_audio", "{\"file\":\"" + pad.getFullPathName() + "\",\"start_seconds\":4,\"spectrum_curve\":true}"));
    const auto all = toolJson (toolCall (server, "analyze_audio", "{\"file\":\"" + pad.getFullPathName() + "\"}"));
    test::check (near (part["duration_seconds"], 4.0, 0.001) && part["spectrum"]["curve"].size() == 60 && (double) part["spectrum"]["curve"][59][0] <= 20000.0 && ! all["spectrum"].hasProperty ("curve") && near ((double) part["peaks"]["rms_db"] - (double) all["peaks"]["rms_db"], 3.0, 0.1),
                 "analyze_audio measures the stretch asked for and gives the curve when asked");
    test::check (xml() == before, "none of it changed the project");
    for (const char* bad : { "describe_mix|{\"start_seconds\":99}", "describe_mix|{\"length_seconds\":\"x\"}", "measure_over_time|{\"every_bars\":1,\"every_seconds\":1}", "measure_over_time|{\"every_bars\":1.5}", "measure_over_time|{\"every_seconds\":0}", "describe_mix|{\"length_seconds\":0.09}", "describe_chain|{\"length_seconds\":0.09}",
                             "describe_rhythm|{\"bpm\":120}", "describe_rhythm|{\"tracks\":[]}", "analyze_audio|{\"start_seconds\":-1}", "analyze_audio|{\"spectrum_curve\":1}" })
    {
        const auto parts = juce::StringArray::fromTokens (bad, "|", "");
        const auto answer = toolCall (server, parts[0], parts[1]);
        test::check ((bool) answer["isError"] && answer["content"][0]["text"].toString().length() > 15, juce::String (bad) + " is refused with a reason: " + answer["content"][0]["text"].toString());
    }
}
} // namespace listencheck

inline void listenMixChecks()
{
    std::printf ("[134] listening tools for a mix: who covers whom and where, the numbers step by step, timing against the grid and between parts; a stretch of analyze_audio\n");
    listencheck::balance();
    listencheck::overTheSteps();
    listencheck::rhythmOfParts();
    listencheck::mixThroughTheServer();
}
