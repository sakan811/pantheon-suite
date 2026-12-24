// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <pantheon/dsp/Biquad.h>
#include <pantheon/dsp/TimeEffects.h>

// The reverb: early reflections from the pre-delay tape, and a tail of sixteen delay lines fed back through an orthogonal matrix, each line losing exactly
// what its length asks for (so DECAY is a time that can be measured, not a knob position). Plain C++, no JUCE.
namespace aether
{
enum class Type { room = 0, chamber = 1, hall = 2, plate = 3 };
inline constexpr int kNumTypes = 4;
inline constexpr int kLines = 16;

// What makes one kind of space: its shortest and longest line and how far its early reflections reach (at SIZE 50 %), and how loud those are.
struct TypeInfo { double minMs, maxMs, earlyMs, earlyLevel; };
inline constexpr std::array<TypeInfo, kNumTypes> kTypes { { { 9.0, 37.0, 32.0, 1.0 }, { 15.0, 53.0, 24.0, 0.8 }, { 29.0, 97.0, 78.0, 0.8 }, { 11.0, 43.0, 10.0, 0.0 } } };

inline constexpr double kMaxPreDelayMs = 250.0;
inline constexpr double kLowCrossHz = 250.0, kHighCrossHz = 4000.0; // LOW x acts under the first, HIGH x above the second
inline constexpr double kModDepthMs = 0.6;                          // MOD 100 %: each line swings this far either way
inline constexpr double kLowCutOff = 20.0, kHighCutOff = 20000.0;   // the ends of the knobs: the filter is out
inline constexpr double kMinDecayS = 0.1, kMaxDecayS = 20.0;

struct EngineParams
{
    Type type = Type::hall;
    float preDelayMs = 20.0f;
    float size = 0.5f;       // 0..1
    float decayS = 2.0f;     // the time to -60 dB between 250 Hz and 4 kHz
    float lowRatio = 1.0f;   // the decay under 250 Hz, as a multiple
    float highRatio = 0.5f;  // the decay above 4 kHz, as a multiple
    float early = 0.5f;      // 0..1
    float mod = 0.3f;        // 0..1
    float lowCutHz = 150.0f, highCutHz = 12000.0f;
    float duckDb = 0.0f;
    float width = 1.0f;      // 0..2
    float mix = 0.25f;       // pdsp::mixGains
};

// SIZE as a factor on every length: 0.4 to 1.6, 1 in the middle.
inline double sizeFactor (float size) noexcept { return 0.4 + 1.2 * (double) std::clamp (size, 0.0f, 1.0f); }

// The decay times the settings ask for, in seconds to -60 dB. The engine, the display and the tests read this one function.
struct DecayTimes { double low = 0.0, mid = 0.0, high = 0.0; };
inline DecayTimes decayTimes (const EngineParams& p) noexcept
{
    const double mid = std::clamp ((double) p.decayS, kMinDecayS, kMaxDecayS);
    return { mid * std::clamp ((double) p.lowRatio, 0.25, 2.0), mid, mid * std::clamp ((double) p.highRatio, 0.1, 1.0) };
}
inline double tailSeconds (const EngineParams& p) noexcept
{
    const auto d = decayTimes (p);
    return std::max (d.low, d.mid) + 0.001 * (double) p.preDelayMs + 0.2;
}

// The length of a line in ms: evenly spread in ratio, each moved off the grid by its own amount so that no two lines keep time with each other.
inline double lineMs (const EngineParams& p, int line) noexcept
{
    static constexpr std::array<double, kLines> offGrid { 0.00, 0.31, -0.22, 0.17, 0.41, -0.35, 0.08, -0.13, 0.27, -0.41, 0.36, 0.05, -0.28, 0.22, -0.09, 0.00 };
    const auto& t = kTypes[(size_t) p.type];
    const double at = ((double) line + offGrid[(size_t) line]) / (kLines - 1);
    return t.minMs * std::pow (t.maxMs / t.minMs, at) * sizeFactor (p.size);
}

inline constexpr int kTaps = 9; // early reflections per side: where (as a part of the reach) and how loud, left and right of their own
inline constexpr std::array<std::array<double, kTaps>, 2> kTapAt { { { 0.071, 0.163, 0.257, 0.338, 0.451, 0.562, 0.687, 0.829, 0.973 }, { 0.093, 0.139, 0.281, 0.372, 0.419, 0.603, 0.731, 0.797, 1.0 } } };
inline constexpr std::array<std::array<double, kTaps>, 2> kTapGain { { { 1.0, -0.82, 0.74, 0.66, -0.58, 0.49, -0.41, 0.33, 0.27 }, { 0.95, 0.86, -0.71, 0.64, 0.6, -0.47, 0.39, -0.35, 0.25 } } };

class Engine
{
public:
    // Allocates: not for the audio thread.
    void prepare (double sampleRate)
    {
        fs = sampleRate;
        double longest = 0.0, reach = 0.0;
        for (const auto& t : kTypes) { longest = std::max (longest, t.maxMs); reach = std::max (reach, t.earlyMs); }
        for (auto& l : lines) l.prepare (ms (longest * sizeFactor (1.0f) + kModDepthMs + 1.0));
        for (auto& t : input) t.prepare (ms (kMaxPreDelayMs + reach * sizeFactor (1.0f) + 1.0));
        for (size_t c = 0; c < 2; ++c)
            for (size_t k = 0; k < kDiffusers; ++k)
            {
                diffuserLength[c][k] = ms (kDiffuserMs[c][k]);
                diffuser[c][k].prepare (diffuserLength[c][k]);
            }
        for (size_t c = 0; c < 2; ++c)
        {
            double sum = 0.0;
            for (const double g : kTapGain[c]) sum += g * g;
            tapNorm[c] = 1.0 / std::sqrt (sum);
        }
        for (size_t k = 0; k < kLines; ++k)
        {
            const double turn = 6.283185307179586 * (0.21 + 0.067 * (double) k) / fs; // 0.2 to 1.2 Hz, no two alike
            turnCos[k] = std::cos (turn);
            turnSin[k] = std::sin (turn);
        }
        lowSplit = 1.0 - std::exp (-6.283185307179586 * kLowCrossHz / fs);
        highSplit = 1.0 - std::exp (-6.283185307179586 * std::min (kHighCrossHz, 0.4 * fs) / fs);
        ducker.prepare (fs);
        smooth = 1.0 - std::exp (-1.0 / (0.02 * fs));
        glide = 1.0 - std::exp (-1.0 / (0.06 * fs));
        reset();
    }

    void reset() noexcept
    {
        for (auto& l : lines) l.reset();
        for (auto& t : input) t.reset();
        for (auto& side : diffuser) for (auto& d : side) d.reset();
        for (auto& f : lowCut) f.reset();
        for (auto& f : highCut) f.reset();
        lowState.fill (0.0);
        highState.fill (0.0);
        for (size_t k = 0; k < kLines; ++k)
        {
            oscSin[k] = std::sin (0.7 * (double) (k * k));
            oscCos[k] = std::cos (0.7 * (double) (k * k));
        }
        ducker.reset();
        fresh = true;
        wetMeter = 0.0f;
        duckMeter = 0.0f;
    }

    std::atomic<float> wetMeter { 0.0f };  // the loudest wet sample since it was read (linear)
    std::atomic<float> duckMeter { 0.0f }; // the most DUCK took off since it was read (dB)

    void process (float* left, float* right, int n, const EngineParams& p) noexcept
    {
        if (lines[0].maxDelay() < 16)
            return; // not prepared
        const auto mg = pdsp::mixGains (p.mix);
        const auto& type = kTypes[(size_t) p.type];
        const auto times = decayTimes (p);

        // What each line loses on one trip, per band, so that every line is 60 dB down after the same time.
        std::array<double, kNumSmoothed> goal {};
        double power = 0.0;
        for (size_t k = 0; k < kLines; ++k)
        {
            const double samples = std::round (0.001 * fs * lineMs (p, (int) k));
            const auto loss = [&] (double seconds) { return std::pow (10.0, -3.0 * samples / (seconds * fs)); };
            const double mid = loss (times.mid);
            lengthGoal[k] = samples;
            goal[midGain + k] = mid;
            goal[lowGain + k] = loss (times.low);
            goal[highGain + k] = loss (times.high);
            power += mid * mid / kLines;
        }
        lengthGoal[preDelay] = std::round (0.001 * fs * std::clamp ((double) p.preDelayMs, 0.0, kMaxPreDelayMs));
        lengthGoal[earlyReach] = 0.001 * fs * type.earlyMs * sizeFactor (p.size);
        goal[tailLevel] = std::sqrt (1.0 - power); // a steady sound comes out as loud as it went in, whatever DECAY is
        goal[earlyLevel] = std::clamp ((double) p.early, 0.0, 1.0) * type.earlyLevel;
        goal[modDepth] = std::clamp ((double) p.mod, 0.0, 1.0) * kModDepthMs * 0.001 * fs;
        goal[widthNow] = std::clamp ((double) p.width, 0.0, 2.0);
        goal[dryNow] = mg.dry;
        goal[wetNow] = mg.wet;
        goal[duckNow] = std::clamp ((double) p.duckDb, 0.0, 48.0);
        if (fresh)
        {
            now = goal;
            length = lengthGoal;
            fresh = false;
        }
        const double low = std::clamp ((double) p.lowCutHz, kLowCutOff, 0.4 * fs), high = std::clamp ((double) p.highCutHz, 200.0, 0.45 * fs);
        const bool useLow = low > kLowCutOff + 0.5, useHigh = p.highCutHz < (float) kHighCutOff - 1.0f;
        // a filter that was out of the sound holds what it heard before that: it starts empty
        if (useLow && ! lowWasOn) for (auto& f : lowCut) f.reset();
        if (useHigh && ! highWasOn) for (auto& f : highCut) f.reset();
        lowWasOn = useLow;
        highWasOn = useHigh;
        for (size_t c = 0; c < 2; ++c)
        {
            if (useLow) lowCut[c].setHighpass (fs, low, 0.70710678);
            if (useHigh) highCut[c].setLowpass (fs, high, 0.70710678);
        }
        double wetPeak = 0.0, duckMost = 0.0;

        for (int i = 0; i < n; ++i)
        {
            for (size_t k = 0; k < now.size(); ++k)
                now[k] = std::abs (goal[k] - now[k]) < 1.0e-6 ? goal[k] : now[k] + smooth * (goal[k] - now[k]);
            for (size_t k = 0; k < length.size(); ++k)
                length[k] = std::abs (lengthGoal[k] - length[k]) < 0.01 ? lengthGoal[k] : length[k] + glide * (lengthGoal[k] - length[k]);
            const std::array<double, 2> dry { std::isfinite (left[i]) ? left[i] : 0.0, std::isfinite (right[i]) ? right[i] : 0.0 };

            std::array<double, 2> wet {}, feed {};
            for (size_t c = 0; c < 2; ++c)
            {
                input[c].write ((float) dry[c]);
                const auto& tape = input[c];
                double x = length[preDelay] < 1.0 ? tape.at (0) : tape.read (length[preDelay]);
                if (now[earlyLevel] > 1.0e-6)
                {
                    double sum = 0.0;
                    for (size_t t = 0; t < kTaps; ++t)
                        sum += kTapGain[c][t] * tape.read (length[preDelay] + kTapAt[c][t] * length[earlyReach]);
                    wet[c] = sum * tapNorm[c] * now[earlyLevel];
                }
                // short all-passes smear the attack, so the tail starts dense and has no colour of its own
                for (size_t k = 0; k < kDiffusers; ++k)
                {
                    const double old = diffuser[c][k].at (diffuserLength[c][k] - 1);
                    const double in = x - kDiffusion * old;
                    diffuser[c][k].write (flushed (in));
                    x = old + kDiffusion * in;
                }
                feed[c] = x * kFeed;
            }

            std::array<double, kLines> v {};
            for (size_t k = 0; k < kLines; ++k)
            {
                const double s = oscSin[k] * turnCos[k] + oscCos[k] * turnSin[k];
                oscCos[k] = oscCos[k] * turnCos[k] - oscSin[k] * turnSin[k];
                oscSin[k] = s;
                const double swing = now[modDepth] > 1.0e-3 ? now[modDepth] * s : 0.0;
                v[k] = lines[k].read (length[k] - 1.0 + swing); // the line was last written one sample ago
            }
            // Even lines carry the left side, odd ones the right; the signs keep the two apart.
            double tailL = 0.0, tailR = 0.0;
            for (size_t k = 0; k < kLines; k += 2)
            {
                const double sign = (k & 4) == 0 ? 1.0 : -1.0;
                tailL += sign * v[k];
                tailR += sign * v[k + 1];
            }
            wet[0] += tailL * now[tailLevel];
            wet[1] += tailR * now[tailLevel];

            for (size_t k = 0; k < kLines; ++k)
            {
                // each band's gain is smoothed as it is, not as a multiple of the middle's: the product of the two would pass 1 while DECAY moves
                const double mid = now[midGain + k], toMid = 1.0 / mid;
                double x = v[k];
                lowState[k] += lowSplit * (x - lowState[k]);
                x += (now[lowGain + k] * toMid - 1.0) * lowState[k];
                highState[k] += highSplit * (x - highState[k]);
                x = highState[k] + now[highGain + k] * toMid * (x - highState[k]);
                v[k] = x * mid;
            }
            // The matrix: a Hadamard transform, which moves energy between the lines and neither adds nor takes any.
            for (size_t step = 1; step < kLines; step *= 2)
                for (size_t a = 0; a < kLines; a += 2 * step)
                    for (size_t b = a; b < a + step; ++b)
                    {
                        const double x = v[b], y = v[b + step];
                        v[b] = x + y;
                        v[b + step] = x - y;
                    }
            for (size_t k = 0; k < kLines; ++k)
                lines[k].write (flushed (0.25 * v[k] + ((k & 2) == 0 ? feed[k & 1] : -feed[k & 1])));

            for (size_t c = 0; c < 2; ++c)
            {
                if (useLow) wet[c] = lowCut[c].process (wet[c]);
                if (useHigh) wet[c] = highCut[c].process (wet[c]);
            }
            pdsp::applyWidth (wet[0], wet[1], now[widthNow]);
            const double duck = ducker.next (std::max (std::abs (dry[0]), std::abs (dry[1])), now[duckNow]);
            duckMost = std::max (duckMost, 1.0 - duck);
            wet[0] *= now[wetNow] * duck;
            wet[1] *= now[wetNow] * duck;
            wetPeak = std::max ({ wetPeak, std::abs (wet[0]), std::abs (wet[1]) });
            left[i] = (float) (now[dryNow] * dry[0] + wet[0]);
            right[i] = (float) (now[dryNow] * dry[1] + wet[1]);
        }
        // the oscillators turn by multiplication: put them back on the circle before rounding can carry them off it
        for (size_t k = 0; k < kLines; ++k)
        {
            const double r = 1.0 / std::sqrt (oscSin[k] * oscSin[k] + oscCos[k] * oscCos[k]);
            oscSin[k] *= r;
            oscCos[k] *= r;
        }
        if ((float) wetPeak > wetMeter.load (std::memory_order_relaxed)) wetMeter.store ((float) wetPeak, std::memory_order_relaxed);
        const float off = (float) (-20.0 * std::log10 (std::max (1.0 - duckMost, 1.0e-6)));
        if (off > duckMeter.load (std::memory_order_relaxed)) duckMeter.store (off, std::memory_order_relaxed);
    }

private:
    static constexpr size_t kDiffusers = 4;
    static constexpr double kDiffusion = 0.6;
    static constexpr double kFeed = 0.35355339059327373; // one side goes into eight lines: 1 / sqrt (8)
    static constexpr std::array<std::array<double, kDiffusers>, 2> kDiffuserMs { { { 1.31, 2.27, 3.83, 6.11 }, { 1.43, 2.09, 4.07, 5.87 } } };

    // Smoothed per sample. The three gains are per line.
    enum Smoothed : size_t { midGain = 0, lowGain = kLines, highGain = 2 * kLines, tailLevel = 3 * kLines, earlyLevel, modDepth, widthNow, dryNow, wetNow, duckNow, kNumSmoothed };
    enum Lengths : size_t { preDelay = kLines, earlyReach, kNumLengths };

    int ms (double x) const { return std::max (2, (int) std::ceil (0.001 * fs * x)); }
    static float flushed (double x) noexcept { return std::abs (x) < 1.0e-15 ? 0.0f : (float) x; }

    double fs = 48000.0;
    std::array<pdsp::DelayTape, kLines> lines;
    std::array<pdsp::DelayTape, 2> input;
    std::array<std::array<pdsp::DelayTape, kDiffusers>, 2> diffuser;
    std::array<std::array<int, kDiffusers>, 2> diffuserLength {};
    std::array<double, 2> tapNorm { 1.0, 1.0 };
    std::array<double, kLines> lowState {}, highState {}, oscSin {}, oscCos {}, turnCos {}, turnSin {};
    std::array<double, kNumSmoothed> now {};
    std::array<double, kNumLengths> length {}, lengthGoal {}; // samples
    std::array<pdsp::Biquad, 2> lowCut, highCut;
    pdsp::WetDucker ducker;
    double lowSplit = 0.0, highSplit = 1.0, smooth = 1.0, glide = 1.0;
    bool lowWasOn = false, highWasOn = false;
    bool fresh = true;
};
} // namespace aether
