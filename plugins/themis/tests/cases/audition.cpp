// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks Solo and Mute.
#include "../support.h"

TEST_FILE (audition)

// ---- audition (solo / mute) ---------------------------------------------------------------------------------------
namespace
{
// Runs `left` / `right` through an Audition with the given switches, in blocks, and returns the output.
struct Stereo
{
    std::vector<float> l, r;
};

Stereo audition (const Switches& sw, const std::vector<float>& l, const std::vector<float>& r, double fs = 48000.0, int block = 256)
{
    Audition a;
    a.prepare (fs);
    a.setSwitches (sw);
    Stereo out { l, r };
    for (size_t pos = 0; pos < l.size(); pos += static_cast<size_t> (block))
    {
        const int n = static_cast<int> (std::min<size_t> (static_cast<size_t> (block), l.size() - pos));
        a.process (out.l.data() + pos, out.r.data() + pos, n);
    }
    return out;
}

Switches solo (std::initializer_list<Source> s)
{
    Switches sw;
    for (auto x : s)
        sw.solo |= Switches::bit (x);
    return sw;
}
Switches mute (std::initializer_list<Source> s)
{
    Switches sw;
    for (auto x : s)
        sw.mute |= Switches::bit (x);
    return sw;
}

// Level of the second half of a signal (past the fade and the filters' settling) in dB.
double tailDb (const std::vector<float>& v) { return rmsDb (v, v.size() / 2, v.size()); }
} // namespace

TEST (audition_leaves_the_audio_bit_exact_when_nothing_is_engaged)
{
    const auto l = whiteNoise (20000, 1), r = whiteNoise (20000, 2);
    const auto out = audition ({}, l, r);
    CHECK (out.l == l && out.r == r);

    // ... and again after something was engaged and released.
    Audition a;
    a.prepare (48000.0);
    auto ll = l, rr = r;
    a.setSwitches (mute ({ Source::side, Source::bass }));
    a.process (ll.data(), rr.data(), 9000);
    a.setSwitches ({});
    a.process (ll.data() + 9000, rr.data() + 9000, 5000); // fades back
    ll = l;
    rr = r;
    a.process (ll.data(), rr.data(), 20000);
    CHECK (ll == l && rr == r);
}

TEST (audition_resolves_solo_and_mute_within_each_group)
{
    auto a = resolve ({});
    CHECK (a.untouched());
    a = resolve (mute ({ Source::side }));
    CHECK (a.mid && !a.side && a.left && a.right && a.bandsAll());
    a = resolve (solo ({ Source::side }));
    CHECK (!a.mid && a.side);
    a = resolve (solo ({ Source::mid, Source::side }));
    CHECK (a.mid && a.side);
    Switches both = solo ({ Source::mid });
    both.mute = Switches::bit (Source::mid);
    a = resolve (both);
    CHECK (!a.mid && !a.side); // soloed and muted: silent, and the solo still silences the rest of the group
    a = resolve (solo ({ Source::upperMid }));
    CHECK (!a.band[0] && !a.band[1] && !a.band[2] && !a.band[3] && a.band[4] && !a.band[5] && a.mid && a.left); // other groups are not touched
    a = resolve (mute ({ Source::sub, Source::high }));
    CHECK (!a.band[0] && a.band[1] && a.band[2] && a.band[3] && a.band[4] && !a.band[5]);
    CHECK (Switches::unpack (solo ({ Source::side, Source::high }).pack()) == solo ({ Source::side, Source::high }));
    CHECK (Switches::unpack (mute ({ Source::left }).pack()) == mute ({ Source::left }));
}

TEST (audition_plays_the_mid_and_side_signals)
{
    const double fs = 48000.0;
    const auto tone = sine (fs, 500, -12, 1.0), other = sine (fs, 1300, -12, 1.0);
    // L = M + S, R = M - S with M = a 500 Hz tone and S = a 1300 Hz tone.
    std::vector<float> l (tone.size()), r (tone.size());
    for (size_t i = 0; i < l.size(); ++i)
    {
        l[i] = tone[i] + other[i];
        r[i] = tone[i] - other[i];
    }
    const auto midOnly = audition (solo ({ Source::mid }), l, r);
    CHECK (midOnly.l.size() == l.size());
    for (size_t i = 24000; i < l.size(); i += 101)
    {
        CHECK_NEAR (midOnly.l[i], tone[i], 1.0e-5);
        CHECK_NEAR (midOnly.r[i], tone[i], 1.0e-5);
    }
    const auto sideOnly = audition (solo ({ Source::side }), l, r);
    const auto muteMid = audition (mute ({ Source::mid }), l, r);
    for (size_t i = 24000; i < l.size(); i += 997)
    {
        CHECK_NEAR (sideOnly.l[i], other[i], 1.0e-5);
        CHECK_NEAR (sideOnly.r[i], -other[i], 1.0e-5);
        CHECK_NEAR (muteMid.l[i], other[i], 1.0e-5);
    }
    const auto mono = audition (mute ({ Source::side }), l, r);
    for (size_t i = 24000; i < l.size(); i += 997)
    {
        CHECK_NEAR (mono.l[i], tone[i], 1.0e-5); // muting the side is the mono sum
        CHECK_NEAR (mono.r[i], tone[i], 1.0e-5);
    }
    // A mono signal has no side: soloing it is silence.
    const auto silent = audition (solo ({ Source::side }), tone, tone);
    CHECK (tailDb (silent.l) < -120.0 && tailDb (silent.r) < -120.0);
}

TEST (audition_solos_and_mutes_the_channels)
{
    const double fs = 48000.0;
    const auto a = sine (fs, 500, -12, 1.0), b = sine (fs, 1300, -12, 1.0);
    const auto soloL = audition (solo ({ Source::left }), a, b);
    const auto soloR = audition (solo ({ Source::right }), a, b);
    const auto muteL = audition (mute ({ Source::left }), a, b);
    const auto none = audition (mute ({ Source::left, Source::right }), a, b);
    const auto bothSoloed = audition (solo ({ Source::left, Source::right }), a, b);
    for (size_t i = 24000; i < a.size(); i += 997)
    {
        CHECK_NEAR (soloL.l[i], a[i], 1.0e-6); // a soloed channel is played on both sides
        CHECK_NEAR (soloL.r[i], a[i], 1.0e-6);
        CHECK_NEAR (soloR.l[i], b[i], 1.0e-6);
        CHECK_NEAR (soloR.r[i], b[i], 1.0e-6);
        CHECK_NEAR (muteL.l[i], 0.0, 1.0e-6); // a muted one is silent where it was
        CHECK_NEAR (muteL.r[i], b[i], 1.0e-6);
        CHECK_NEAR (bothSoloed.l[i], a[i], 1.0e-6);
        CHECK_NEAR (bothSoloed.r[i], b[i], 1.0e-6);
    }
    CHECK (tailDb (none.l) < -120.0 && tailDb (none.r) < -120.0);
    Switches soloAndMute = solo ({ Source::left });
    soloAndMute.mute = Switches::bit (Source::left);
    const auto silent = audition (soloAndMute, a, b);
    CHECK (tailDb (silent.l) < -120.0 && tailDb (silent.r) < -120.0);
}

TEST (audition_isolates_the_energy_ranges)
{
    const double fs = 48000.0;
    // A tone in the middle of each range, in octaves: 35 Hz, 122 Hz, 354 Hz, 1 kHz, 3.5 kHz, 11 kHz.
    double tones[kNumAuditionRanges];
    for (int b = 0; b < kNumAuditionRanges; ++b)
        tones[b] = std::sqrt (kAuditionRanges[b].loHz * kAuditionRanges[b].hiHz);
    for (int soloed = 0; soloed < kNumAuditionRanges; ++soloed)
        for (int t = 0; t < kNumAuditionRanges; ++t)
        {
            const auto x = sine (fs, tones[t], -12, 1.0);
            const auto out = audition (solo ({ static_cast<Source> (kFirstBandSource + soloed) }), x, x);
            const double dB = tailDb (out.l) - tailDb (x);
            if (t == soloed)
                CHECK_NEAR (dB, soloed == 2 ? -3.9 : -0.9, soloed == 2 ? 0.7 : 0.9); // the crossovers' skirts reach into each band (a 2-octave band's middle is about 1 dB down); LOW-MID is one octave wide, so its middle is 1.9 dB down at each crossover
            else
                CHECK (dB < (std::abs (t - soloed) == 1 ? -12.0 : -18.0)); // 4th-order crossovers: neighbours that are an octave apart are at least 12 dB down
        }
}

TEST (audition_muting_a_range_removes_only_that_range)
{
    const double fs = 48000.0;
    // Muting SUB and HIGH leaves the middle four ranges intact (flat magnitude through the crossovers and their all-passes).
    // (A 4th-order crossover is 0.5 dB down half an octave from its corner; the tones are at least that far in.)
    for (double hz : { 200.0, 300.0, 500.0, 2000.0, 3000.0 })
    {
        const auto x = sine (fs, hz, -12, 1.0);
        const auto out = audition (mute ({ Source::sub, Source::high }), x, x);
        CHECK_NEAR (tailDb (out.l) - tailDb (x), 0.0, 0.8);
    }
    // The six ranges add back up to a flat-magnitude signal: at each corner, where the neighbours overlap most.
    for (int corner = 0; corner < kNumAuditionRanges - 1; ++corner)
    {
        const double hz = Audition::crossoverHz (corner);
        const auto x = sine (fs, hz, -12, 1.0);
        std::vector<float> sum (x.size(), 0.0f);
        for (int r = 0; r < kNumAuditionRanges; ++r)
        {
            const auto part = audition (solo ({ static_cast<Source> (kFirstBandSource + r) }), x, x);
            for (size_t i = 0; i < sum.size(); ++i)
                sum[i] += part.l[i];
        }
        CHECK_NEAR (tailDb (sum) - tailDb (x), 0.0, 0.3);
    }
    // Muting one range leaves a noise signal's other ranges at the same level: the total loses just what that range held.
    const auto noise = whiteNoise (96000, 5);
    const auto out = audition (mute ({ Source::high }), noise, noise);
    // White noise is flat to 24 kHz, so what is left is the 4th-order low-pass at 6 kHz: 5 / 24 of the power (the integral of
    // 1 / (1 + x^4)^2 is 0.833 corner-frequencies wide), i.e. 6.8 dB down.
    const double lost = tailDb (noise) - tailDb (out.l);
    CHECK_NEAR (lost, 6.8, 0.4);
}

TEST (audition_fades_without_clicks)
{
    const double fs = 48000.0;
    const auto x = sine (fs, 100, -6, 1.0);
    for (const auto& sw : { mute ({ Source::mid, Source::side }), solo ({ Source::side }), mute ({ Source::bass }), mute ({ Source::left }) })
    {
        const auto out = audition (sw, x, x, fs, 480);
        double maxStep = 0.0;
        for (size_t i = 1; i < out.l.size(); ++i)
            maxStep = std::max (maxStep, static_cast<double> (std::abs (out.l[i] - out.l[i - 1])));
        // The input's own steepest step is 2 pi 100 / 48000 * 0.5 = 0.0065; the fade adds at most 1 / 480 of the level per sample.
        CHECK (maxStep < 0.012);
    }
}

TEST (audition_follows_the_switches_in_both_directions)
{
    const double fs = 48000.0;
    Audition a;
    a.prepare (fs);
    const auto x = sine (fs, 500, -12, 1.0);
    auto run = [&] (const Switches& sw) {
        a.setSwitches (sw);
        auto l = x, r = x;
        a.process (l.data(), r.data(), static_cast<int> (l.size()));
        return l;
    };
    CHECK (tailDb (run (solo ({ Source::side }))) < -120.0);
    CHECK_NEAR (tailDb (run ({})), tailDb (x), 1.0e-6);
    CHECK (tailDb (run (mute ({ Source::lowMid }))) < tailDb (x) - 0.5); // 500 Hz is the LOW-MID / MIDRANGE corner: half of it goes
    CHECK_NEAR (tailDb (run ({})), tailDb (x), 0.01);
    const auto k = sine (fs, 1000, -12, 1.0); // the middle of MIDRANGE
    a.setSwitches (mute ({ Source::midrange }));
    auto kl = k, kr = k;
    a.process (kl.data(), kr.data(), static_cast<int> (kl.size()));
    CHECK (tailDb (kl) < tailDb (k) - 18.0);
}
