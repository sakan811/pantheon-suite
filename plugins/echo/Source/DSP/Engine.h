// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <pantheon/dsp/Biquad.h>
#include <pantheon/dsp/TimeEffects.h>

// The delay: two tapes whose output goes back into them through two filters and a soft drive. Plain C++, no JUCE.
namespace echo
{
enum class Mode { stereo = 0, pingPong = 1, mono = 2 };
inline constexpr int kNumModes = 3;

// SYNC's note lengths in quarter notes, shortest first; Parameters.h names them in this order.
inline constexpr std::array<double, 14> kDivisionBeats { 0.125, 1.0 / 6.0, 0.25, 1.0 / 3.0, 0.375, 0.5, 2.0 / 3.0, 0.75, 1.0, 4.0 / 3.0, 1.5, 2.0, 3.0, 4.0 };
inline constexpr int kNumDivisions = (int) kDivisionBeats.size();
inline constexpr int kDefaultDivision = 7; // the dotted eighth

inline constexpr double kMinTimeMs = 1.0, kMaxTimeMs = 2000.0; // the TIME knob
inline constexpr double kMaxTapeMs = 4000.0;                   // the longest echo SYNC gives: a longer note is halved until it fits
inline constexpr double kDefaultBpm = 120.0;                   // a host that says no tempo
inline constexpr double kLowCutOff = 20.0, kHighCutOff = 20000.0; // the ends of the knobs: the filter is out of the loop
inline constexpr double kModDepthMs = 4.0;                     // MOD 100 %: the time swings this far either way
inline constexpr double kFadeMs = 40.0;                        // a new time comes in over this crossfade

struct EngineParams
{
    bool sync = false;
    float timeMs = 350.0f;
    int division = kDefaultDivision;
    float offsetMs = 0.0f;     // the right side later (+) or earlier (-) than the left
    Mode mode = Mode::stereo;
    float feedback = 0.35f;    // 0..1
    float lowCutHz = 120.0f, highCutHz = 6000.0f;
    float drive = 0.0f;        // 0..1
    float modDepth = 0.0f;     // 0..1
    float modRateHz = 0.5f;
    float duckDb = 0.0f;
    float width = 1.0f;        // 0..2
    float mix = 0.3f;          // pdsp::mixGains
};

// The time between two repeats, in ms: TIME, or the note at the tempo. The engine, the display and the tests read this one function.
inline double repeatMs (const EngineParams& p, double bpm) noexcept
{
    if (! p.sync)
        return std::clamp ((double) p.timeMs, kMinTimeMs, kMaxTimeMs);
    const double tempo = std::isfinite (bpm) && bpm > 1.0 ? bpm : kDefaultBpm;
    double ms = 60000.0 / tempo * kDivisionBeats[(size_t) std::clamp (p.division, 0, kNumDivisions - 1)];
    while (ms > kMaxTapeMs)
        ms *= 0.5;
    return std::max (ms, kMinTimeMs);
}
// The same for the right side, OFFSET included (MONO has none).
inline double rightMs (const EngineParams& p, double bpm) noexcept
{
    return std::clamp (repeatMs (p, bpm) + (p.mode == Mode::mono ? 0.0 : (double) p.offsetMs), kMinTimeMs, kMaxTapeMs);
}

// Echo `n` (1 = the first) of a click in the middle, without filters, drive or width: when it comes and how loud it is on each side.
struct Repeat { double msLeft = 0.0, msRight = 0.0, left = 0.0, right = 0.0; };
inline Repeat repeatAt (const EngineParams& p, double bpm, int n) noexcept
{
    const double l = repeatMs (p, bpm), r = rightMs (p, bpm);
    const double level = std::pow ((double) std::clamp (p.feedback, 0.0f, 1.0f), n - 1);
    if (p.mode == Mode::pingPong) // the sides take turns, one step each
    {
        const double at = l * ((n + 1) / 2) + r * (n / 2);
        return { at, at, n % 2 == 1 ? level : 0.0, n % 2 == 0 ? level : 0.0 };
    }
    return { l * n, r * n, level, level };
}

// How long the echoes are heard after the sound stops: until they are 60 dB down, at most a minute.
inline double tailSeconds (const EngineParams& p, double bpm) noexcept
{
    const double step = std::max (repeatMs (p, bpm), rightMs (p, bpm)) / 1000.0, fb = std::clamp ((double) p.feedback, 0.0, 0.9999);
    return std::min (60.0, step * (1.0 + (fb > 0.001 ? std::log (0.001) / std::log (fb) : 0.0)));
}

class Engine
{
public:
    // Allocates: not for the audio thread.
    void prepare (double sampleRate)
    {
        fs = sampleRate;
        for (auto& t : tape)
            t.prepare ((int) std::ceil ((kMaxTapeMs + kModDepthMs + 1.0) * 0.001 * fs) + 4);
        ducker.prepare (fs);
        smooth = 1.0 - std::exp (-1.0 / (0.02 * fs));
        fadeStep = 1.0 / std::max (1.0, 0.001 * kFadeMs * fs);
        reset();
    }

    void reset() noexcept
    {
        for (auto& t : tape) t.reset();
        for (auto& f : lowCut) f.reset();
        for (auto& f : highCut) f.reset();
        ducker.reset();
        phase = 0.0;
        fresh = true;
        wetMeter = 0.0f;
        duckMeter = 0.0f;
    }

    std::atomic<float> wetMeter { 0.0f };  // the loudest echo sample since it was read (linear)
    std::atomic<float> duckMeter { 0.0f }; // the most DUCK took off since it was read (dB)

    void process (float* left, float* right, int n, const EngineParams& p, double bpm) noexcept
    {
        if (tape[0].maxDelay() < 16)
            return; // not prepared
        const std::array<double, 2> want { std::round (0.001 * fs * repeatMs (p, bpm)), std::round (0.001 * fs * rightMs (p, bpm)) };
        const auto mg = pdsp::mixGains (p.mix);
        const std::array<double, kNumSmoothed> goal { std::clamp ((double) p.feedback, 0.0, 1.0), std::clamp ((double) p.drive, 0.0, 1.0), std::clamp ((double) p.modDepth, 0.0, 1.0),
                                                      std::clamp ((double) p.width, 0.0, 2.0), mg.dry, mg.wet, std::clamp ((double) p.duckDb, 0.0, 48.0) };
        if (fresh)
        {
            now = goal;
            oldTime = newTime = want;
            fade = 1.0;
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
            // Q 0.707: no peak anywhere, so the loop can never gain at some frequency
            if (useLow) lowCut[c].setHighpass (fs, low, 0.70710678);
            if (useHigh) highCut[c].setLowpass (fs, high, 0.70710678);
        }
        const double phaseStep = std::clamp ((double) p.modRateHz, 0.0, 20.0) / fs;
        double wetPeak = 0.0, duckMost = 0.0;

        for (int i = 0; i < n; ++i)
        {
            for (size_t k = 0; k < now.size(); ++k)
                now[k] = std::abs (goal[k] - now[k]) < 1.0e-6 ? goal[k] : now[k] + smooth * (goal[k] - now[k]);
            const double dryL = std::isfinite (left[i]) ? left[i] : 0.0, dryR = std::isfinite (right[i]) ? right[i] : 0.0;

            if (fade >= 1.0 && want != newTime)
            {
                oldTime = newTime;
                newTime = want;
                fade = 0.0;
            }
            const double swing = now[modDepthNow] * kModDepthMs * 0.001 * fs;
            std::array<double, 2> out {}, back {};
            for (size_t c = 0; c < 2; ++c)
            {
                // the two sides swing a quarter turn apart; the tape was last written one sample ago
                const double wobble = swing > 0.0 ? swing * std::sin (6.283185307179586 * (phase + 0.25 * (double) c)) : 0.0;
                const auto heard = [&] (double t) { return (double) tape[c].read (t - 1.0 + wobble); };
                double x = fade >= 1.0 ? heard (newTime[c]) : (1.0 - fade) * heard (oldTime[c]) + fade * heard (newTime[c]);
                // What is heard is what goes back: filtered, driven and never louder than it came, so 100 % feedback holds and does not run away.
                if (useLow) x = lowCut[c].process (x);
                if (useHigh) x = highCut[c].process (x);
                out[c] = driven (x, now[driveNow]);
                back[c] = now[feedbackNow] * out[c];
            }
            fade = std::min (1.0, fade + fadeStep);
            phase += phaseStep;
            phase -= std::floor (phase);

            const double mono = 0.5 * (dryL + dryR);
            if (p.mode == Mode::pingPong)
            {
                tape[0].write (flushed (mono + back[1]));
                tape[1].write (flushed (back[0]));
            }
            else
            {
                tape[0].write (flushed ((p.mode == Mode::mono ? mono : dryL) + back[0]));
                tape[1].write (flushed ((p.mode == Mode::mono ? mono : dryR) + back[1]));
            }

            double wetL = out[0], wetR = out[1];
            if (now[widthNow] != 1.0)
                pdsp::applyWidth (wetL, wetR, now[widthNow]);
            const double duck = ducker.next (std::max (std::abs (dryL), std::abs (dryR)), now[duckNow]);
            wetL *= now[wetNow] * duck;
            wetR *= now[wetNow] * duck;
            wetPeak = std::max ({ wetPeak, std::abs (wetL), std::abs (wetR) });
            duckMost = std::max (duckMost, 1.0 - duck);
            left[i] = (float) (now[dryNow] * dryL + wetL);
            right[i] = (float) (now[dryNow] * dryR + wetR);
        }
        if ((float) wetPeak > wetMeter.load (std::memory_order_relaxed)) wetMeter.store ((float) wetPeak, std::memory_order_relaxed);
        const float off = (float) (-20.0 * std::log10 (std::max (1.0 - duckMost, 1.0e-6)));
        if (off > duckMeter.load (std::memory_order_relaxed)) duckMeter.store (off, std::memory_order_relaxed);
    }

    // The drive's curve: no change for a quiet echo, never louder than it came for a loud one. 0 is a straight wire.
    static double driven (double x, double amount) noexcept
    {
        if (amount <= 0.0)
            return x;
        const double k = 4.0 * amount;
        return std::tanh (k * x) / k;
    }

private:
    enum Smoothed { feedbackNow, driveNow, modDepthNow, widthNow, dryNow, wetNow, duckNow, kNumSmoothed };
    static float flushed (double x) noexcept { return std::abs (x) < 1.0e-15 ? 0.0f : (float) x; }

    double fs = 48000.0;
    std::array<pdsp::DelayTape, 2> tape;
    std::array<pdsp::Biquad, 2> lowCut, highCut;
    pdsp::WetDucker ducker;
    std::array<double, kNumSmoothed> now {};
    std::array<double, 2> oldTime {}, newTime {};
    double fade = 1.0, fadeStep = 1.0, smooth = 1.0, phase = 0.0;
    bool lowWasOn = false, highWasOn = false;
    bool fresh = true; // the next block starts on its settings, without a glide from the last ones
};
} // namespace echo
