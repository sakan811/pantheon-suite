// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The settings and gain computer of one band.

#include <algorithm>
#include <cmath>
#include <pantheon/dsp/MusicBands.h>

namespace atlas
{
inline constexpr int kBands = pdsp::bands::kCount;
inline constexpr int kCrossovers = pdsp::bands::kNumCrossovers;

// What a band's compressor works on. Stereo: left and right with one gain (the louder decides), so the image does not move.
// L/R and M/S: the two signals each with their own gain. Left, Right, Mid, Side: that one signal only; the other is untouched.
enum class Channels { stereo, dual, midSide, left, right, mid, side };
inline constexpr int kNumChannelModes = 7;

inline constexpr bool usesMidSide (Channels c) noexcept { return c == Channels::midSide || c == Channels::mid || c == Channels::side; }
inline constexpr bool runsFirst (Channels c) noexcept { return c != Channels::right && c != Channels::side; }   // left, or mid
inline constexpr bool runsSecond (Channels c) noexcept { return c != Channels::left && c != Channels::mid; }    // right, or side
inline constexpr bool isLinked (Channels c) noexcept { return c == Channels::stereo; }

struct BandParams
{
    bool on = true;
    Channels channels = Channels::stereo;
    double thresholdDb = 0.0, ratio = 2.0;
    double attackMs = 10.0, releaseMs = 120.0;
    double makeupDb = 0.0;
    bool match = false; // the band's output is brought back to the loudness of its input
    bool upward = false;    // it lifts what is under the threshold instead of turning down what is over it (up to kUpwardMaxBoostDb, and not what is far under it)
    bool sidechain = false; // its compressor listens to the same band of the sidechain input instead of its own (itself again when none is connected)
    bool autoThreshold = false; // THRESH is how far under the band's own slow level the threshold sits, not an absolute level (the engine follows the level)
    bool autoRelease = false;   // RELEASE is the middle of a range: a hit is let go faster, a held stretch slower (see GainFollower::stepAuto)
    double kneeDb = 6.0;        // KNEE: the width of the soft knee around THRESH, 0 is a hard knee (the default is the 6 dB the compressor always had)
};

// AUTO THRESH: the level the threshold follows is the band's mean square over this long, counted only while the band is not silent.
inline constexpr double kAutoThresholdSeconds = 3.0, kAutoSilenceDb = -75.0;
// AUTO RELEASE: the release is RELEASE x kAutoFast for a gain that has just come on and RELEASE x kAutoSlow for one that has been down a while
// (a memory of how far down it was, over kAutoMemorySeconds, in units of kAutoFullDb).
inline constexpr double kAutoFast = 0.25, kAutoSlow = 2.5, kAutoMemorySeconds = 0.4, kAutoFullDb = 6.0;

inline constexpr double kKneeDb = 6.0;

// Upward compression lifts a level that is under the threshold towards it, by (1 - 1 / ratio) dB for every dB it is under, through the
// same 6 dB knee, never by more than kUpwardMaxBoostDb, and not at all for a level more than kUpwardGateDb + kUpwardFadeDb under
// the threshold: that is noise and silence, and lifting them is what makes an upward compressor hiss. Between the two it fades out.
inline constexpr double kUpwardMaxBoostDb = 12.0, kUpwardGateDb = 30.0, kUpwardFadeDb = 10.0;

// The gain computer: how many dB are taken off at a level (peak, dB). Past the threshold the level rises by 1 / ratio dB per dB,
// through a soft knee `kneeDb` wide (Giannoulis, Massberg, Reiss, JAES 2012: the knee width W, centred on the threshold). `slope` is 1 - 1 / ratio.
// A knee of 0 is a hard knee: the explicit branch, so nothing divides by the width.
inline double reductionDb (double levelDb, double thresholdDb, double slope, double kneeDb = kKneeDb) noexcept
{
    const double over = levelDb - thresholdDb;
    if (kneeDb <= 0.0)
        return over >= 0.0 ? slope * over : 0.0;
    if (over >= kneeDb * 0.5)
        return slope * over;
    if (over > -kneeDb * 0.5)
        return slope * (over + kneeDb * 0.5) * (over + kneeDb * 0.5) / (2.0 * kneeDb);
    return 0.0;
}

// How many dB an upward compressor adds at a level (peak, dB): the mirror of reductionDb.
inline double boostDb (double levelDb, double thresholdDb, double slope, double kneeDb = kKneeDb) noexcept
{
    const double under = thresholdDb - levelDb;
    double boost = 0.0;
    if (kneeDb <= 0.0)
        boost = under >= 0.0 ? slope * under : 0.0;
    else if (under >= kneeDb * 0.5)
        boost = slope * under;
    else if (under > -kneeDb * 0.5)
        boost = slope * (under + kneeDb * 0.5) * (under + kneeDb * 0.5) / (2.0 * kneeDb);
    boost = std::min (boost, kUpwardMaxBoostDb);
    return boost * std::clamp ((kUpwardGateDb + kUpwardFadeDb - under) / kUpwardFadeDb, 0.0, 1.0);
}

// How loud one signal of a band is: its mean square, smoothed by two one-pole stages of half a cycle of the band's lowest
// frequency each (which takes the ripple at twice the signal's frequency out), read as the peak of a sine of the same power.
// So the threshold means the same for any attack, and the gain does not move inside a cycle of the lowest note in the band.
struct Level
{
    double stage1 = 0.0, stage2 = 0.0;
    void reset() noexcept { stage1 = stage2 = 0.0; }
    // Returns the square of the level (peak of the equivalent sine).
    inline double push (double x, double k) noexcept
    {
        stage1 += k * (x * x - stage1);
        stage2 += k * (stage1 - stage2);
        return 2.0 * stage2;
    }
};

// One compressor gain: the reduction in dB follows what the gain computer asks for, with the attack while it grows and the
// release while it comes back. The times act on the gain in dB, after the level is measured, so they are the times it takes.
struct GainFollower
{
    double thresholdDb = 0.0, slope = 0.0, attack = 1.0, release = 1.0;
    double floorSq = 1.0; // the squared level under which the gain computer asks for nothing (the bottom of the knee): no logarithm below it
    double ceilSq = 1.0, gateSq = 0.0; // upward: the squared level over which it asks for nothing (the top of the knee), and under which (the gate)
    double kneeDb = kKneeDb; // the soft knee's width (BandParams::kneeDb)
    bool upward = false;
    double detector = 1.0; // the level's smoothing coefficient
    bool on = false;
    bool autoRelease = false;
    double releaseFast = 1.0, releaseSlow = 1.0, memoryCoef = 1.0; // AUTO RELEASE: the two release coefficients, and the memory's

    void set (const BandParams& p, double sampleRate, double lowestHz) noexcept
    {
        detector = 1.0 - std::exp (-2.0 * std::max (lowestHz, 10.0) / sampleRate);
        on = p.on;
        thresholdDb = p.thresholdDb;
        slope = 1.0 - 1.0 / std::max (p.ratio, 1.0);
        attack = 1.0 - std::exp (-1.0 / (std::max (p.attackMs, 0.01) * 0.001 * sampleRate));
        release = 1.0 - std::exp (-1.0 / (std::max (p.releaseMs, 0.01) * 0.001 * sampleRate));
        autoRelease = p.autoRelease;
        releaseFast = 1.0 - std::exp (-1.0 / (std::max (p.releaseMs * kAutoFast, 0.01) * 0.001 * sampleRate));
        releaseSlow = 1.0 - std::exp (-1.0 / (std::max (p.releaseMs * kAutoSlow, 0.01) * 0.001 * sampleRate));
        memoryCoef = 1.0 - std::exp (-1.0 / (kAutoMemorySeconds * sampleRate));
        kneeDb = std::max (p.kneeDb, 0.0);
        floorSq = std::pow (10.0, (p.thresholdDb - kneeDb * 0.5) / 10.0);
        upward = p.upward;
        ceilSq = std::pow (10.0, (p.thresholdDb + kneeDb * 0.5) / 10.0);
        gateSq = std::pow (10.0, (p.thresholdDb - kUpwardGateDb - kUpwardFadeDb) / 10.0);
    }

    // What the gain computer asks for at a squared level: dB to take off (negative: to add).
    inline double wantedFor (double levelSq) const noexcept
    {
        double wanted = 0.0;
        if (on)
        {
            if (! upward)
                wanted = levelSq > floorSq ? reductionDb (10.0 * std::log10 (levelSq), thresholdDb, slope, kneeDb) : 0.0;
            else if (levelSq < ceilSq && levelSq > gateSq)
                wanted = -boostDb (10.0 * std::log10 (levelSq), thresholdDb, slope, kneeDb);
        }
        return wanted;
    }

    // Moves the reduction `gr` (dB: positive takes off, negative lifts, which only an upward band does) towards `wanted` and returns the gain to apply.
    // The attack is the time the gain takes to give way to a louder level (a downward band turns down, an upward one stops lifting), the release
    // the time it takes to come back (`releaseCoef`).
    inline double apply (double& gr, double wanted, double releaseCoef) const noexcept
    {
        gr += (wanted > gr ? attack : releaseCoef) * (wanted - gr);
        if (std::fabs (gr) < 1.0e-7)
        {
            if (upward ? wanted >= 0.0 : wanted <= 0.0)
                gr = 0.0; // lets a band that is switched off come to rest, and keeps denormals out
            return 1.0;
        }
        return std::exp (gr * -0.11512925464970229); // 10 ^ (-gr / 20)
    }

    // The ordinary step, for a sample at the squared level `levelSq`.
    inline double step (double& gr, double levelSq) const noexcept { return apply (gr, wantedFor (levelSq), release); }

    // AUTO RELEASE. `memory` (0 to 1) is how far down the gain has been lately: it rises while the gain is down, over kAutoMemorySeconds, and falls
    // when it is not. The release goes from RELEASE x kAutoFast (a hit that has just come on: no memory) to RELEASE x kAutoSlow (a held or dense
    // stretch), so a single hit is let go quickly and a passage that keeps the gain down is let go slowly, and the gain does not pump between peaks.
    inline double stepAuto (double& gr, double& memory, double levelSq) const noexcept
    {
        memory += memoryCoef * (std::min (std::fabs (gr) / kAutoFullDb, 1.0) - memory);
        if (memory < 1.0e-9)
            memory = 0.0; // no denormals
        return apply (gr, wantedFor (levelSq), releaseFast + memory * (releaseSlow - releaseFast));
    }
};
} // namespace atlas
