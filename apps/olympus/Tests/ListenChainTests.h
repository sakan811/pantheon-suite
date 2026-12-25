// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "ListenMixTests.h"

// [135] describe_chain: what a plugin did to the song, heard from its two sides, against plugins that do a known thing at a known time.
namespace chaincheck
{
using namespace listencheck;

// Cuts by `cut` dB from second 2 to second 3 of the song, everything or only what is above 3 kHz, and reports the latency it has.
class CutPlugin : public test::GainPlugin
{
public:
    CutPlugin (const juce::String& name, int late, double cutDb, bool highOnly) : test::GainPlugin (name, late), delay (late), cut (cutDb), high (highOnly) {}
    void prepareToPlay (double rate, int block) override { test::GainPlugin::prepareToPlay (rate, block); hz = rate; clear(); }
    void reset() override { test::GainPlugin::reset(); clear(); }
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        const float g = (float) juce::Decibels::decibelsToGain (cut);
        for (int i = 0; i < b.getNumSamples(); ++i, ++at)
        {
            const double t = (double) at / hz;
            const float now = t >= 2.0 && t < 3.0 ? g : 1.0f;
            for (int ch = 0; ch < 2; ++ch)
            {
                float x = b.getSample (ch, i);
                if (high)
                {
                    low[ch] += 0.12f * (x - low[ch]); // the two parts add up to the input; at 9 kHz the low one still holds a tenth, so -9 dB makes -7.8 dB
                    x = low[ch] + now * (x - low[ch]);
                }
                else x *= now;
                if (delay > 0) std::swap (x, line[ch][(size_t) (at % delay)]);
                b.setSample (ch, i, x);
            }
        }
    }
    using juce::AudioProcessor::processBlock;

private:
    void clear() { at = 0; for (auto& l : line) l.assign ((size_t) juce::jmax (1, delay), 0.0f); low[0] = low[1] = 0.0f; }
    int delay;
    double cut, hz = 48000.0;
    bool high;
    juce::int64 at = 0;
    std::vector<float> line[2];
    float low[2] { 0.0f, 0.0f };
};

// 4:1 above -20 dBFS (peak, 20 ms release), so a sine that is 12 dB over comes down by 9 dB.
class SqueezePlugin : public test::GainPlugin
{
public:
    SqueezePlugin() : test::GainPlugin ("Test Squeeze", 0) {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            env = std::max (std::abs (b.getSample (0, i)), env * 0.999f);
            const float over = std::max (0.0f, juce::Decibels::gainToDecibels (env) + 20.0f), g = juce::Decibels::decibelsToGain (-0.75f * over);
            for (int ch = 0; ch < 2; ++ch) b.setSample (ch, i, b.getSample (ch, i) * g);
        }
    }
    using juce::AudioProcessor::processBlock;

private:
    float env = 0.0f;
};

inline void prepare (Session& s)
{
    insertcheck::prepare (s);
    const auto add = [&] (const char* name, auto make) { s.catalog.addInternal (test::GainPlugin::description (name), make); };
    add ("Test Dip", [] (double, int) { return std::make_unique<CutPlugin> ("Test Dip", 960, -6.0, false); });
    add ("Test Shine", [] (double, int) { return std::make_unique<CutPlugin> ("Test Shine", 0, -9.0, true); });
    add ("Test Squeeze", [] (double, int) { return std::make_unique<SqueezePlugin>(); });
}

inline juce::var slotOf (const juce::var& answer, int i) { return answer["plugins"][i]; }
} // namespace chaincheck

inline void listenChainChecks()
{
    using namespace chaincheck;
    std::printf ("[135] describe_chain: how far each plugin turns the song down, when, in which band, and what leaves it; one that does nothing is named\n");
    juce::String err;
    Session s;
    prepare (s);
    Editor ed (s);
    // a low and a high tone for 6 s at 120 bpm (a bar is 2 s), and one that is 12 dB louder in every second half-second
    const auto two = save ("two-tones", make (6.0, [] (double t) { return 0.1 * std::sin (kTau * 300.0 * t) + 0.05 * std::sin (kTau * 9000.0 * t); }));
    const auto steps = save ("steps", make (6.0, [] (double t) { return (std::fmod (t, 1.0) < 0.5 ? 0.1 : 0.4) * std::sin (kTau * 500.0 * t); }));
    ed.addTrack (two, "Tones", err);
    ed.addTrack (steps, "Steps", err);
    for (const char* p : { "Test Gain", "Test Dip", "Test Shine", "Test Gain" }) ed.addPlugin (0, p, -1, err);
    insertcheck::boost (s, 0, 3); // the last one adds 6 dB
    ed.addPlugin (1, "Test Squeeze", -1, err);
    ed.addPlugin (1, "Test Gain", -1, err);
    ed.bypassPlugin (1, 1, true, err);
    ed.addMasterPlugin ("Test Clip", -1, err);
    McpServer server (s);
    const auto before = s.toXml (juce::File())->toString();

    const auto tones = toolJson (toolCall (server, "describe_chain", "{\"track\":\"Tones\"}"));
    test::check (tones["plugins"].size() == 4 && slotOf (tones, 0)["in_words"].toString().contains ("changes nothing here"), "a plugin at 0 dB is said to change nothing: " + slotOf (tones, 0)["in_words"].toString());
    const auto dip = slotOf (tones, 1);
    test::check (near (dip["turns_down"]["deepest_db"], 6.0, 0.3) && near (dip["turns_down"]["typical_db"], 0.0, 0.2) && near (dip["turns_down"]["percent_of_time_over_1_db"], 100.0 / 6.0, 1.5) && dip["turns_down"]["deepest_at"][0].toString().startsWith ("bar 2"),
                 "6 dB for one second in six is read as that, in its bar, behind 20 ms of latency: " + juce::JSON::toString (dip, true));
    const auto shine = slotOf (tones, 2);
    test::check (shine["bands_that_move"].size() == 1 && shine["bands_that_move"][0]["band"].toString() == "8.5k-12k Hz" && near (shine["bands_that_move"][0]["deepest_db"], 7.8, 0.3),
                 "a cut of the highs alone is found in the band it is in: " + juce::JSON::toString (shine["bands_that_move"], true));
    const auto louder = slotOf (tones, 3);
    test::check (louder["in_words"].toString().contains ("only changes the level, by +6.0 dB") && ! louder.hasProperty ("turns_down"), "a plugin that only adds 6 dB is said to: " + louder["in_words"].toString());

    const auto squeezed = toolJson (toolCall (server, "describe_chain", "{\"track\":1}"));
    const auto squeeze = slotOf (squeezed, 0);
    test::check (near (squeeze["turns_down"]["deepest_db"], 9.0, 0.7) && squeeze["in_words"].toString().contains ("turns the loud moments down") && near (squeeze["peak_in_dbfs"], -8.0, 0.1), "a 4:1 compressor 12 dB over its threshold turns down by 9 dB, the loud moments: " + squeeze["in_words"].toString());
    test::check (slotOf (squeezed, 1)["in_words"].toString().contains ("bypassed"), "a bypassed plugin is named as that");
    const auto quiet = toolJson (toolCall (server, "describe_chain", "{\"track\":0,\"start_seconds\":3.2,\"length_seconds\":2}"));
    test::check (slotOf (quiet, 1)["in_words"].toString().contains ("changes nothing here"), "only the part asked for is heard: after the dip, the same plugin changes nothing");
    const auto clip = toolJson (toolCall (server, "describe_chain", "{}"));
    test::check (clip["chain_of"].toString() == "The master" && near (slotOf (clip, 0)["peak_out_dbfs"], -20.0, 0.1) && (double) slotOf (clip, 0)["crest_change_db"] < -2.0, "the master is the default, and its clipper leaves at -20 dBFS with less crest");

    // the side input: the plugin on one track follows another
    Session sc;
    prepare (sc);
    Editor scEd (sc);
    scEd.addTrack (save ("steady", make (6.0, [] (double t) { return 0.1 * std::sin (kTau * 300.0 * t); })), "Bass", err);
    scEd.addTrack (steps, "Kick", err);
    scEd.addPlugin (0, "Test Sidechain", -1, err, false, 1);
    McpServer scServer (sc);
    const auto ducked = slotOf (toolJson (toolCall (scServer, "describe_chain", "{\"track\":\"Bass\"}")), 0);
    test::check ((double) ducked["turns_down"]["deepest_db"] > 4.0 && ducked["in_words"].toString().contains ("side input"), "ducking under a side-chain is seen, and that it does not follow the track itself: " + ducked["in_words"].toString());

    // a bus fed through a plugin that is 20 ms late hears the song 20 ms late: the times are still the song's, up to its last sample
    Session bs;
    prepare (bs);
    Editor bsEd (bs);
    bsEd.addTrack (save ("late-hit", make (6.0, [] (double t) { return t < 3.0 || (t > 3.95 && t < 5.97) ? 0.0 : 0.3 * std::sin (kTau * 300.0 * t); })), "Hits", err);
    bs.catalog.addInternal (test::GainPlugin::description ("Test Late"), [] (double, int) { return std::make_unique<CutPlugin> ("Test Late", 24000, 0.0, false); });
    bsEd.addPlugin (0, "Test Late", -1, err);
    bsEd.addBusTrack ("Bus", err);
    bsEd.setTrackOutput (0, 1, err);
    bsEd.addPlugin (1, "Test Gain", -1, err);
    McpServer bsServer (bs);
    const auto busPeak = [&] (const char* range) { return (double) slotOf (toolJson (toolCall (bsServer, "describe_chain", range)), 0)["peak_in_dbfs"]; };
    test::check (slotOf (toolJson (toolCall (bsServer, "describe_chain", "{\"track\":\"Bus\",\"start_seconds\":2.2,\"length_seconds\":0.7}")), 0)["in_words"].toString().contains ("nothing goes in") && near (busPeak ("{\"track\":\"Bus\",\"start_seconds\":3.05,\"length_seconds\":0.3}"), -10.5, 0.2),
                 "a bus behind a plugin half a second late is heard at the song's times");
    test::check (near (busPeak ("{\"track\":\"Bus\",\"start_seconds\":5.9}"), -10.5, 0.2), "the last 30 ms of the song are heard, and a tenth of a second at its end is enough");

    bool tapped = false;
    for (const auto& t : s.tracks) for (const auto& p : t->chain) tapped = tapped || p->tap != nullptr;
    test::check (! tapped && s.masterChain[0]->tap == nullptr && s.toXml (juce::File())->toString() == before, "nothing listens afterwards, and the project is as it was");
    ed.addTrack (steps, "Bare", err);
    ed.setTrackMute (1, true, err);
    for (const char* bad : { "{\"track\":\"Bare\"}|no plugins", "{\"track\":1}|not heard", "{\"track\":0,\"start_seconds\":99}|nothing to measure", "{\"track\":\"Nobody\"}|track" })
    {
        const auto parts = juce::StringArray::fromTokens (bad, "|", "");
        const auto answer = toolCall (server, "describe_chain", parts[0]);
        test::check ((bool) answer["isError"] && toolText (answer).containsIgnoreCase (parts[1]), parts[0] + " is refused with the reason: " + toolText (answer));
    }
}
