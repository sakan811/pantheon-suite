// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>
#include <functional>

// [128] The listening tools, against sounds whose answer is known because the test made them: a song whose parts enter at given bars, chords spelled
// out as sine waves and as notes, a note with a set vibrato, a compressor with a set ratio, echoes and a decay with set times.
namespace listencheck
{
using namespace olympus;
using Audio = juce::AudioBuffer<float>;
constexpr double kRate = 48000.0;
constexpr double kTau = juce::MathConstants<double>::twoPi;

inline bool near (double a, double b, double by) { return std::abs (a - b) <= by; }
inline double hzOf (int pitch) { return 440.0 * std::pow (2.0, (pitch - 69) / 12.0); }

inline Audio make (double seconds, const std::function<double (double)>& f)
{
    Audio b (2, (int) (seconds * kRate));
    for (int i = 0; i < b.getNumSamples(); ++i)
        for (int c = 0; c < 2; ++c) b.setSample (c, i, (float) f (i / kRate));
    return b;
}

inline juce::File save (const char* name, const Audio& b)
{
    auto file = tempFolder().getChildFile (juce::String ("listen-") + name + ".wav");
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (kRate).withNumChannels (2).withBitsPerSample (24));
    writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return file;
}

inline void arrangementOfBars()
{
    // 16 bars of 2 s: a bass throughout, a bright click on every beat from bar 5, a loud pad from bar 9 to 12
    const auto bass = [] (double t) { return 0.1 * std::sin (kTau * 80.0 * t); };
    const auto click = [] (double t) { const double b = std::fmod (t, 0.5); return t >= 8.0 ? 0.25 * std::exp (-b * 60.0) * std::sin (kTau * 7000.0 * t) : 0.0; };
    const auto pad = [] (double t) { return t >= 16.0 && t < 24.0 ? 0.35 * std::sin (kTau * 400.0 * t) : 0.0; };
    const auto mix = make (32.0, [&] (double t) { return bass (t) + click (t) + pad (t); });
    std::vector<juce::int64> edges;
    for (int b = 0; b <= 16; ++b) edges.push_back ((juce::int64) (b * 2.0 * kRate));
    {
        // the second of two seconds, when the filter has settled: BS.1770 gives this tone as -20.0 LUFS on both sides
        const auto tone = make (2.0, [] (double t) { return 0.1 * std::sin (kTau * 997.0 * t); });
        const double lufs = listen::loudnessPerBar (tone, kRate, { 0, (juce::int64) kRate, (juce::int64) (2.0 * kRate) })[1];
        test::check (near (lufs, -20.0, 0.02), "a bar of the standard's tone reads as the standard says: " + juce::String (lufs, 3) + " LUFS");
    }
    std::vector<listen::TrackBars> tracks;
    tracks.push_back ({ "Bass", listen::loudnessPerBar (make (32.0, bass), kRate, edges), {} });
    tracks.push_back ({ "Click", listen::loudnessPerBar (make (32.0, click), kRate, edges), {} });
    tracks.push_back ({ "Pad", listen::loudnessPerBar (make (32.0, pad), kRate, edges), {} });
    const auto bars = listen::barFeatures (mix, kRate, edges);
    test::check (near (bars[0].lufs, listen::loudnessPerBar (make (2.0, bass), kRate, { 0, (juce::int64) (2.0 * kRate) })[0], 0.05) && bars[0].onsets <= 1.0 && near (bars[6].onsets, 4.0, 0.0),
                 "a bar's loudness is its own, and four clicks in a bar are four attacks: " + juce::String (bars[6].onsets));
    const auto said = listen::arrangement (bars, tracks, {}, [] (int b) { return b * 2.0; });
    test::check (juce::JSON::toString (said["changes_at_bars"], true) == "[5, 9, 13]", "the changes are found at the bars they happen: " + juce::JSON::toString (said["changes_at_bars"], true));
    test::check (said["sections"].size() == 4 && said["sections"][1]["change"].toString().contains ("Click enters") && said["sections"][1]["change"].toString().contains ("brighter")
                     && said["sections"][2]["change"].toString().contains ("Pad enters") && said["sections"][2]["change"].toString().contains ("dB louder") && said["sections"][3]["change"].toString().contains ("Pad drops out"),
                 "each section says what changed: " + said["sections"][2]["change"].toString());
    test::check (said["tracks"][2]["map"].toString() == ".... .... #### ....", "the pad's map is the bars it plays: " + said["tracks"][2]["map"].toString());
    test::check (juce::JSON::toString (said["notes"]).contains ("The high point is bars 9-12"), "the high point is named");

    const auto flat = make (32.0, bass);
    const auto still = listen::arrangement (listen::barFeatures (flat, kRate, edges), { { "Bass", listen::loudnessPerBar (flat, kRate, edges), {} } }, {}, [] (int b) { return b * 2.0; });
    test::check (still["sections"].size() == 1 && juce::JSON::toString (still["notes"]).contains ("Nothing changes over 16 bars"), "a song that never changes is told so");

    double strength = 0.0;
    const auto beat = make (20.0, [] (double t) { const double b = std::fmod (t, 60.0 / 96.0); return 0.5 * std::exp (-b * 40.0) * std::sin (kTau * 180.0 * b); });
    const double bpm = listen::estimateTempo (beat, kRate, strength);
    test::check (near (bpm, 96.0, 0.3), "the tempo of a click at 96 bpm is found: " + juce::String (bpm, 2));
    test::check (listen::estimateTempo (make (10.0, [] (double t) { return 0.3 * std::sin (kTau * 220.0 * t); }), kRate, strength) < 1.0, "a held tone has no tempo");
}

inline void chordsAndKeys()
{
    const auto slice = [] (std::vector<int> pitches)
    {
        listen::Slice s;
        for (const int p : pitches) s.weight[(size_t) (p % 12)] += 1.0;
        s.bass = *std::min_element (pitches.begin(), pitches.end()) % 12;
        return s;
    };
    const auto name = [&] (std::vector<int> p) { return listen::chordName (listen::findChord (slice (p)), false); };
    const juce::String got = name ({ 48, 64, 67 }) + " " + name ({ 45, 60, 64 }) + " " + name ({ 45, 60, 64, 67 }) + " " + name ({ 43, 59, 62, 65 }) + " " + name ({ 41, 57, 60, 64 }) + " " + name ({ 47, 62, 65 }) + " "
                             + name ({ 50, 55, 57 }) + " " + name ({ 52, 60, 67 }) + " " + name ({ 40, 47, 52 }) + " " + name ({ 60 });
    test::check (got == "C Am Am7 G7 Fmaj7 Bdim Dsus4 C/E E5 -", "chords are named with their inversions, and one note is no chord: " + got);
    listen::Pitches scale {};
    for (const auto& chord : std::vector<std::vector<int>> { { 57, 60, 64 }, { 57, 60, 64 }, { 50, 53, 57 }, { 52, 56, 59 }, { 57, 60, 64 } })
        for (const int p : chord) scale[(size_t) (p % 12)] += 1.0;
    const auto keys = listen::rankKeys (scale);
    test::check (listen::keyName (keys[0]) == "A minor", "Am Am Dm E Am is A minor, not C major: " + listen::keyName (keys[0]));
    test::check (listen::degree (listen::findChord (slice ({ 52, 56, 59 })), keys[0]) == "V" && listen::degree (listen::findChord (slice ({ 50, 53, 57 })), keys[0]) == "iv", "degrees follow the key: V and iv");

    // the same progression as sound: eight harmonics a note, 2 s a bar
    const std::vector<std::vector<int>> song { { 45, 57, 60, 64 }, { 41, 57, 60, 65 }, { 48, 55, 60, 64 }, { 43, 55, 59, 62 } };
    const auto audio = make (8.0, [&] (double t)
    {
        double s = 0.0;
        for (const int p : song[(size_t) std::min (3, (int) (t / 2.0))])
            for (int h = 1; h <= 8; ++h) s += 0.05 / h * std::sin (kTau * hzOf (p) * h * t + h);
        return s;
    });
    juce::StringArray heard;
    for (const auto& s : listen::pitchesFromAudio (audio, kRate, { 0, 96000, 192000, 288000, 384000 })) heard.add (listen::chordName (listen::findChord (s), false));
    test::check (heard.joinIntoString (" ") == "Am F C G", "the chords are read from the sound, overtones and all: " + heard.joinIntoString (" "));
}

inline void oneSound()
{
    // an organ-like tone at A3, 10 cents sharp, vibrato 20 cents at 5 Hz, 100 ms fade in, held 1.5 s, gone 200 ms after
    const double f = 220.0 * std::pow (2.0, 10.0 / 1200.0);
    const auto env = [] (double t) { return t < 0.1 ? t / 0.1 : t < 1.5 ? 1.0 : std::max (0.0, 1.0 - (t - 1.5) / 0.2); };
    const auto held = make (3.0, [&] (double t)
    {
        const double phase = kTau * f * t - 20.0 / 1200.0 * std::log (2.0) * f / 5.0 * std::cos (kTau * 5.0 * t);
        return 0.3 * env (t) * (std::sin (phase) + 0.5 * std::sin (2.0 * phase));
    });
    const auto a = listen::describeSound (held, kRate, 220.0, 1.5);
    test::check (a["pitch"]["note"].toString() == "A3" && near (a["pitch"]["cents_off_that_note"], 10.0, 4.0), "the tuning is read: A3 and 10 cents sharp, got " + a["pitch"]["cents_off_that_note"].toString());
    test::check (near (a["vibrato"]["rate_hz"], 5.0, 0.3) && near (a["vibrato"]["depth_cents"], 20.0, 4.0), "the vibrato is read: 5 Hz, 20 cents, got " + juce::JSON::toString (a["vibrato"], true));
    test::check (near (a["envelope"]["attack_ms"], 90.0, 12.0) && near (a["envelope"]["level_end_of_note_db"], 0.0, 0.5) && near (a["envelope"]["release_40db_ms"], 200.0, 20.0),
                 "the envelope is read: 90 ms to nine tenths, held, 200 ms release, got " + juce::JSON::toString (a["envelope"], true));
    test::check (near (a["harmonics_db"][1], -6.0, 1.0) && (double) a["harmonics_db"][2] < -40.0 && a["in_words"].toString().contains ("mono"), "the second harmonic is 6 dB down and there is no third");

    const auto square = make (1.0, [] (double t) { double s = 0.0; for (int h = 1; h < 40; h += 2) s += 0.3 / h * std::sin (kTau * 220.0 * h * t); return s; });
    test::check (listen::describeSound (square, kRate, 220.0, 1.0)["in_words"].toString().contains ("odd harmonics only"), "a square wave is called hollow");
    const auto pluck = make (2.0, [] (double t) { return 0.5 * std::exp (-t * 6.0) * std::sin (kTau * 330.0 * t); });
    const auto p = listen::describeSound (pluck, kRate, 330.0, 1.5);
    test::check (p["in_words"].toString().contains ("dies away") && near (p["envelope"]["fall_20db_ms"], 384.0, 15.0), "a pluck dies away, 20 dB in 384 ms, got " + p["envelope"]["fall_20db_ms"].toString());
    juce::Random random (3);
    const auto noise = listen::describeSound (make (1.0, [&] (double) { return 0.4 * random.nextDouble() - 0.2; }), kRate, 0.0, 0.0);
    const auto late = listen::describeSound (make (1.3, [] (double t) { return t < 1.0 ? 0.0 : 0.3 * std::sin (kTau * 330.0 * t); }), kRate, 0.0, 0.0);
    test::check (near (late["pitch"]["hz"], 330.0, 1.0), "a note after a second of silence is still read: " + juce::JSON::toString (late["pitch"], true));
    test::check (noise["pitch"].isVoid() && noise["in_words"].toString().contains ("no clear pitch"), "noise has no pitch");
    test::check ((bool) listen::describeSound (make (1.0, [] (double) { return 0.0; }), kRate, 0.0, 0.0)["silent"], "silence is called silent");
}

inline listen::Processor processor (std::function<void()> reset, std::function<void (Audio&)> run) { return { std::move (reset), std::move (run), kRate, 0 }; }

inline void processors()
{
    const auto still = listen::measureProcessor (processor ([] {}, [] (Audio&) {}));
    test::check (still["in_words"].toString() == "leaves the sound as it is with these settings", "a wire is called a wire: " + still["in_words"].toString());

    // a compressor: 4:1 over -20 dBFS, its gain settling with 3 ms down and 300 ms up
    double level = 0.0;
    const auto comp = listen::measureProcessor (processor ([&] { level = 0.0; }, [&] (Audio& b)
    {
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const double x = std::max (std::abs (b.getSample (0, i)), std::abs (b.getSample (1, i)));
            const double over = std::max (0.0, 20.0 * std::log10 (std::max (x, 1e-9)) + 20.0) * 0.75;
            level += (over - level) * (over > level ? 1.0 - std::exp (-1.0 / (0.003 * kRate)) : 1.0 - std::exp (-1.0 / (0.3 * kRate)));
            for (int c = 0; c < 2; ++c) b.setSample (c, i, b.getSample (c, i) * (float) std::pow (10.0, -level / 20.0));
        }
    }));
    const double at0 = comp["gain_reduction"]["at_0_dbfs_db"], release = comp["gain_reduction"]["release_ms"];
    test::check (near (at0, 14.5, 1.0) && near (release, 300.0, 30.0) && comp["in_words"].toString().contains ("turns loud sound down from about -20 dBFS up, about ")
                     && near (comp["in_words"].toString().fromFirstOccurrenceOf ("dBFS up, about ", false, false).getDoubleValue(), 4.0, 0.3),
                 "a compressor's threshold, depth and release are read: " + comp["in_words"].toString() + " / " + juce::JSON::toString (comp["gain_reduction"], true));

    // three echoes 300 ms apart, each half the one before
    std::vector<float> line;
    const auto echo = listen::measureProcessor (processor ([&] { line.clear(); }, [&] (Audio& b)
    {
        const Audio dry (b);
        for (int k = 1; k <= 3; ++k)
            for (int c = 0; c < 2; ++c)
                if (const int d = k * 14400; d < b.getNumSamples()) b.addFrom (c, d, dry, c, 0, b.getNumSamples() - d, (float) std::pow (0.5, k));
    }));
    test::check (echo["echoes"].size() == 3 && near (echo["echoes"][0]["ms"], 300.0, 1.0) && near (echo["echoes"][1]["ms"], 600.0, 1.0) && near (echo["echoes"][0]["db"], -6.0, 0.3) && near (echo["echoes"][2]["db"], -18.1, 0.3) && echo["reverb"].isVoid(),
                 "echoes are timed and levelled: " + juce::JSON::toString (echo["echoes"], true));
    test::check (! echo["in_words"].toString().contains ("expan") && ! echo["in_words"].toString().contains ("gate") && ! echo["in_words"].toString().contains ("turns loud"), "and are not mistaken for dynamics: " + echo["in_words"].toString());

    // a tail of noise that falls 60 dB in 1.5 s, by convolving with a sparse noise response (the click is all it needs)
    const auto reverb = listen::measureProcessor (processor ([] {}, [] (Audio& b)
    {
        const Audio dry (b);
        juce::Random random (9);
        for (int i = 0; i < 700; ++i)
        {
            const double t = 0.02 + 1.6 * i / 700.0 + 0.002 * random.nextDouble();
            const int d = (int) (t * kRate);
            const float g = (random.nextBool() ? 1.0f : -1.0f) * 0.1f * (float) std::pow (10.0, -3.0 * t / 1.5);
            for (int c = 0; c < 2; ++c) if (d < b.getNumSamples()) b.addFrom (c, d, dry, c, 0, b.getNumSamples() - d, g);
        }
    }));
    test::check (near (reverb["reverb"]["decay_60db_seconds"], 1.5, 0.12) && reverb["echoes"].isVoid(), "a reverb is called a reverb and its decay is read: " + juce::JSON::toString (reverb["reverb"], true) + " " + reverb["in_words"].toString());

    const auto drive = listen::measureProcessor (processor ([] {}, [] (Audio& b) { for (int c = 0; c < 2; ++c) for (int i = 0; i < b.getNumSamples(); ++i) { const float x = b.getSample (c, i); b.setSample (c, i, x + 0.1f * x * x); } }));
    // x + 0.1 x^2 at 0.5: the second harmonic is 0.1 * 0.25 / 2 = 0.0125 against 0.5, 2.5 %
    test::check (near (drive["harmonics"][1]["thd_percent"], 2.5, 0.1) && (int) drive["harmonics"][1]["strongest_harmonic"] == 2, "distortion is read: 2.5 %, 2nd harmonic, got " + juce::JSON::toString (drive["harmonics"], true));
}

inline void comparing()
{
    const auto song = make (12.0, [] (double t) { return 0.1 * std::sin (kTau * 100.0 * t) + 0.05 * std::sin (kTau * 1000.0 * t) + 0.02 * std::sin (kTau * 9000.0 * t); });
    Audio louder (song);
    louder.applyGain (2.0f);
    const auto same = listen::compare (song, kRate, louder, kRate);
    test::check (near (same["b_minus_a_loudness_lu"], 6.0, 0.1) && same["in_words"].toString().contains ("the same to the ear"), "the same song 6 dB up is only louder: " + same["in_words"].toString());
    Audio mono (1, song.getNumSamples());
    mono.copyFrom (0, 0, song, 0, 0, song.getNumSamples());
    const auto folded = listen::compare (song, kRate, mono, kRate);
    test::check (near (folded["band_change_db_level_matched"]["Bass"], 0.0, 0.1) && near (folded["band_change_db_level_matched"]["High"], 0.0, 0.1), "a mono file of the same sound has the same balance: " + folded["in_words"].toString());
    const auto bright = make (12.0, [] (double t) { return 0.2 * std::sin (kTau * 100.0 * t) + 0.1 * std::sin (kTau * 1000.0 * t) + 0.08 * std::sin (kTau * 9000.0 * t); });
    const auto diff = listen::compare (song, kRate, bright, kRate);
    const double air = diff["band_change_db_level_matched"]["High"], mid = diff["band_change_db_level_matched"]["Midrange"];
    test::check (near (air - mid, 6.0, 0.2) && diff["in_words"].toString().contains ("more air"), "6 dB more top is heard as air with the level taken out: " + diff["in_words"].toString());
}

// The tools through the server: what they answer, that they change nothing, and what they refuse.
inline void throughTheServer()
{
    juce::String err;
    Session s;
    insertcheck::prepare (s);
    Editor ed (s);
    ed.addTrack (exportcheck::tone ("listen", 0.2f), "Tone", err);
    McpServer server (s);
    const auto song = save ("song", make (8.0, [] (double t) { return 0.2 * std::exp (-std::fmod (t, 0.5) * 30.0) * std::sin (kTau * 300.0 * t); }));
    const auto path = song.getFullPathName();
    toolCall (server, "add_track", "{\"kind\":\"midi\",\"name\":\"Keys\"}");
    toolCall (server, "add_midi_clip", "{\"track\":1,\"start_beats\":0,\"length_beats\":16}");
    juce::String notes;
    const int chords[4][3] = { { 57, 60, 64 }, { 53, 57, 60 }, { 48, 52, 55 }, { 55, 59, 62 } };
    for (int bar = 0; bar < 4; ++bar)
        for (const int p : chords[bar]) notes << (notes.isEmpty() ? "" : ",") << "{\"start_beats\":" << bar * 4 << ",\"duration_beats\":4,\"pitch\":" << p << "}";
    notes << ",{\"start_beats\":5,\"duration_beats\":1,\"pitch\":66}";
    test::check (! (bool) toolCall (server, "add_notes", "{\"track\":1,\"clip\":0,\"notes\":[" + notes + "]}")["isError"], "the notes are in");
    toolCall (server, "add_plugin", "{\"track\":0,\"plugin\":\"Test Gain\"}");
    toolCall (server, "set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"Gain\",\"text\":\"-6\"}");
    toolCall (server, "save_snapshot", "{\"name\":\"start\"}");
    const auto xml = [&] { return s.toXml (juce::File())->toString(); };
    const auto before = xml();
    const auto gainNow = s.tracks[0]->chain[0]->instance->getParameters()[0]->getValue();

    const auto h = toolJson (toolCall (server, "describe_harmony", "{}"));
    test::check (h["key"]["name"].toString() == "C major" && h["chords"].size() == 4 && h["chords"][0]["chord"].toString() == "Am" && h["chords"][1]["chord"].toString() == "F" && h["chords"][3]["degree"].toString() == "V",
                 "describe_harmony reads the notes: " + juce::JSON::toString (h["chords"], true));
    test::check (h["outside_the_key"].size() == 1 && h["outside_the_key"][0]["at"].toString() == "2.2" && h["outside_the_key"][0]["note"].toString() == "F#4", "and points at the note outside the key: bar 2 beat 2, F#4");
    // read by its sound, the track in the call and not the notes; a muted part is no part of the harmony
    test::check (toolJson (toolCall (server, "describe_harmony", "{\"track\":1}"))["read_from"].toString().startsWith ("the sound"), "'track' reads that track by its sound, though there are notes");
    test::check ((bool) toolCall (server, "describe_harmony", "{\"track\":1,\"tracks\":[1]}")["isError"], "'track' and 'tracks' together are refused");
    toolCall (server, "add_track", "{\"kind\":\"midi\",\"name\":\"Other\"}");
    toolCall (server, "add_midi_clip", "{\"track\":2,\"start_beats\":0,\"length_beats\":16}");
    toolCall (server, "add_notes", "{\"track\":2,\"clip\":0,\"notes\":[{\"start_beats\":0,\"duration_beats\":16,\"pitch\":61}]}");
    test::check (toolJson (toolCall (server, "describe_harmony", "{}"))["outside_the_key"].size() == 2, "a second part with a C# is read");
    toolCall (server, "set_track", "{\"track\":2,\"mute\":true}");
    const auto quiet = toolJson (toolCall (server, "describe_harmony", "{}"));
    test::check (quiet["outside_the_key"].size() == 1 && quiet["tracks_left_out_as_muted"][0].toString() == "Other", "muted, it is left out, and that is said");
    for (int i = 0; i < 4; ++i) toolCall (server, "undo", "{}");
    test::check (xml() == before, "(the second part is gone again)");
    const auto arr = toolJson (toolCall (server, "describe_arrangement", "{}"));
    test::check ((int) arr["bars"] == 4 && arr["tracks"].size() == 2 && arr["tracks"][0]["plays_bars"].toString() == "1" && arr["tracks"][1]["plays_bars"].toString() == "1-4", "describe_arrangement knows who plays when: " + juce::JSON::toString (arr["tracks"], true));
    toolCall (server, "add_marker", "{\"name\":\"Verse\",\"at_seconds\":0}");
    toolCall (server, "add_marker", "{\"name\":\"Chorus\",\"at_seconds\":4}");
    const auto named = toolJson (toolCall (server, "describe_arrangement", "{}"));
    test::check (named["sections_from"].toString() == "markers" && named["sections"].size() == 2 && named["sections"][1]["name"].toString() == "Chorus" && named["sections"][1]["bars"].toString() == "3-4", "two markers name the sections");
    toolCall (server, "undo", "{}");
    toolCall (server, "undo", "{}");
    const auto fileArr = toolJson (toolCall (server, "describe_arrangement", "{\"file\":\"" + path + "\"}"));
    test::check (near (fileArr["tempo"]["bpm"], 120.0, 0.5) && (int) fileArr["bars"] == 4, "a file's tempo is estimated and its bars counted: " + juce::JSON::toString (fileArr["tempo"], true));

    const auto sound = toolJson (toolCall (server, "describe_sound", "{\"track\":\"Keys\",\"note\":\"A4\"}"));
    test::check (near (sound["pitch"]["semitones_from_played_note"], 0.0, 0.05) && sound["source"].toString().contains ("built-in synth"), "describe_sound plays the note asked for: " + juce::JSON::toString (sound["pitch"], true));
    const auto gain = toolJson (toolCall (server, "measure_plugin", "{\"track\":0,\"slot\":0}"));
    test::check (near (gain["level_change_db"], -6.0, 0.05) && ! gain["in_words"].toString().contains ("takes most"), "measure_plugin measures the slot with its own settings, and plain gain is not called tone: " + gain["in_words"].toString());
    test::check (near (toolJson (toolCall (server, "measure_plugin", "{\"plugin\":\"Test Gain\",\"preset\":\"Boost\"}"))["level_change_db"], 6.0, 0.05), "and a plugin that is not in the session, with a preset");
    {
        Session w;
        test::addTestPlugins (w.catalog);
        Editor we (w);
        juce::String e;
        w.addEmptyTrack ("Half");
        w.setChain (0, { "Test Delay" }, e);
        w.setPluginWet (0, 0, 0.5f, e);
        McpServer ws (w, we);
        const auto half = toolJson (toolCall (ws, "measure_plugin", "{\"track\":0,\"slot\":0}"));
        test::check (half["measured"].toString().contains ("50 % wet") && near (half["level_change_db"], 0.0, 0.05), "a late plugin at half wet is measured with its dry in time, so nothing is combed away: " + half["in_words"].toString() + e);
    }
    toolCall (server, "bypass_plugin", "{\"track\":0,\"slot\":0,\"bypass\":true}");
    test::check ((bool) toolCall (server, "measure_plugin", "{\"track\":0}")["isError"], "a chain with nothing switched on is refused");
    toolCall (server, "undo", "{}");
    test::check (xml() == before && near (s.tracks[0]->chain[0]->instance->getParameters()[0]->getValue(), gainNow, 1e-6), "none of it changed the project or the plugin");

    toolCall (server, "set_track", "{\"track\":0,\"gain_db\":-12}");
    const auto edited = xml();
    const auto cmp = toolJson (toolCall (server, "compare_audio", "{\"snapshot\":\"start\",\"track\":0}"));
    test::check (near (cmp["b_minus_a_loudness_lu"], -12.0, 0.1) && cmp["in_words"].toString().contains ("the same to the ear") && xml() == edited && s.tracks[0]->gainDb < -11.9f,
                 "compare_audio renders the snapshot and puts the session back: " + cmp["in_words"].toString());

    const auto view = toolCall (server, "view_audio", "{\"file\":\"" + path + "\",\"start_seconds\":1,\"length_seconds\":2}");
    juce::MemoryOutputStream png;
    const bool decoded = view["content"].size() == 3 && view["content"][1]["type"].toString() == "image" && view["content"][1]["mimeType"].toString() == "image/png" && juce::Base64::convertFromBase64 (png, view["content"][1]["data"].toString());
    const auto image = decoded ? juce::ImageFileFormat::loadFrom (png.getData(), png.getDataSize()) : juce::Image();
    test::check (image.getWidth() == 1100 && image.getHeight() == 640 && ! view["content"][0]["text"].toString().contains ("png_base64"), "view_audio answers with a PNG as an image, not in the text");
    // the tone is at 300 Hz: that row is brighter than the row at 5 kHz, just after an attack
    if (image.isValid())
    {
        const auto rowOf = [] (double hz) { return 162 + (int) (452.0 * (1.0 - std::log (hz / 30.0) / std::log (20000.0 / 30.0))); };
        const int x = 52 + (int) (1036.0 * 0.03 / 2.0);
        test::check (image.getPixelAt (x, rowOf (300.0)).getPerceivedBrightness() > 0.5f && image.getPixelAt (x, rowOf (12000.0)).getPerceivedBrightness() < 0.4f, "the picture is bright where the sound is");
    }

    // a header that claims one sample a second: the transforms are sized by the rate
    juce::MemoryBlock bytes;
    song.loadFileAsData (bytes);
    auto* header = static_cast<char*> (bytes.getData());
    int fmt = 12;
    while (fmt < 4096 && std::memcmp (header + fmt, "fmt ", 4) != 0) ++fmt;
    for (int i = 12; i < 16; ++i) header[fmt + i] = i == 12 ? 1 : 0;
    const auto odd = tempFolder().getChildFile ("listen-odd-rate.wav");
    odd.replaceWithData (bytes.getData(), bytes.getSize());
    const auto refused = toolCall (server, "describe_harmony", "{\"file\":\"" + odd.getFullPathName() + "\"}");
    test::check ((bool) refused["isError"] && refused["content"][0]["text"].toString().contains ("sample rate"), "a file at 1 Hz is refused: " + refused["content"][0]["text"].toString());

    for (const char* bad : { "describe_arrangement|{\"file\":\"/nowhere.wav\"}", "describe_harmony|{\"per\":\"minute\"}", "describe_harmony|{\"tracks\":[0]}", "describe_sound|{}", "describe_sound|{\"track\":0}", "describe_sound|{\"track\":1,\"note\":\"H9\"}",
                             "measure_plugin|{}", "measure_plugin|{\"track\":0,\"slot\":7}", "measure_plugin|{\"plugin\":\"Nope\"}", "compare_audio|{}", "compare_audio|{\"snapshot\":\"none\"}", "view_audio|{\"start_seconds\":9999}", "view_audio|{\"length_seconds\":\"x\"}" })
    {
        const auto parts = juce::StringArray::fromTokens (bad, "|", "");
        const auto r = toolCall (server, parts[0], parts[1]);
        test::check ((bool) r["isError"] && r["content"][0]["text"].toString().length() > 15, juce::String (bad) + " is refused with a reason: " + r["content"][0]["text"].toString());
    }
    test::check ((bool) toolCall (server, "batch", "{\"calls\":[{\"tool\":\"view_audio\",\"arguments\":{}}]}")["isError"], "a batch refuses the listening tools");
    test::check (xml() == edited, "and a refusal changes nothing");

    // analyze_audio: a band that misses the target still says by how much, and never asks an equaliser for more than 4 dB
    const auto an = toolJson (toolCall (server, "analyze_audio", "{\"file\":\"" + path + "\"}"));
    bool every = an["spectrum"]["bands"].size() > 0, missed = false;
    for (int i = 0; i < an["spectrum"]["bands"].size(); ++i)
    {
        const auto band = an["spectrum"]["bands"][i];
        every = every && ! band["measured_db"].isVoid() && ! band["delta_db"].isVoid();
        missed = missed || band["status"].toString() != "ok";
    }
    test::check (every && missed, "a band that is off the target has its numbers");
    juce::StringArray advice;
    for (int i = 0; i < an["recommendations"].size(); ++i)
        if (an["recommendations"][i]["category"].toString() == "tonal_balance") advice.add (an["recommendations"][i]["action"].toString());
    const auto all = advice.joinIntoString (" ");
    double most = 0.0; // the largest move any line asks for
    for (const auto& line : advice)
        most = std::max (most, std::abs (line.fromFirstOccurrenceOf (line.contains ("at most ") ? "at most " : "Apply ", false, false).getDoubleValue()));
    test::check (all.contains ("more than EQ should mend") && most > 0.5 && most <= 4.0, "a band far off the target is an arrangement matter, not a 13 dB boost: " + juce::String (most, 1) + " dB at most, " + all.substring (0, 120));
    test::check (! toolText (toolCall (server, "analyze_audio", "{\"file\":\"" + path + "\"}")).contains ("99999"), "numbers are short");
}
} // namespace listencheck

inline void listenChecks()
{
    std::printf ("[128] listening tools: sections, chords, a note, a plugin and a comparison against signals with known answers; nothing in the session changes\n");
    listencheck::arrangementOfBars();
    listencheck::chordsAndKeys();
    listencheck::oneSound();
    listencheck::processors();
    listencheck::comparing();
    listencheck::throughTheServer();
}
