// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// What the files in smoke/ share: CHECK, the processor most groups use one after another, the test signals and the demo programme.
#pragma once

#include "../../plugin/Source/PluginEditor.h"
#include "../../plugin/Source/PluginProcessor.h"
#include "../../../../shared/ui/Tests/PresetChecks.h"

#include <cstdio>
#include <random>
#include <set>
#include <string_view>
#include <thread>

inline int failures = 0, checks = 0;
#define CHECK(cond, ...)                                       \
    do                                                         \
    {                                                          \
        ++checks;                                              \
        if (!(cond))                                           \
        {                                                      \
            ++failures;                                        \
            std::printf ("  FAIL %s:%d: %s  ", __FILE__, __LINE__, #cond); \
            std::printf ("" __VA_ARGS__);                      \
            std::printf ("\n");                                \
        }                                                      \
    } while (0)

// The state the numbered groups share. They run in order on one processor, as in a session, and each starts from what the one before left.
struct Smoke
{
    ThemisProcessor& proc;
    const double fs;
    const int argc;     // the image paths, as main() was given them: argv[1] the editor, argv[2] the graphs, argv[3] the held curve
    char** const argv;
};

inline std::vector<float> pinkNoise (size_t n, unsigned seed, float amp)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-1.0f, 1.0f);
    std::vector<float> v (n);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (auto& x : v)
    {
        const double white = d (rng);
        b0 = 0.99886 * b0 + white * 0.0555179;
        b1 = 0.99332 * b1 + white * 0.0750759;
        b2 = 0.96900 * b2 + white * 0.1538520;
        b3 = 0.86650 * b3 + white * 0.3104856;
        b4 = 0.55000 * b4 + white * 0.5329522;
        b5 = -0.7616 * b5 - white * 0.0168980;
        x = static_cast<float> ((b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.11 * amp);
        b6 = white * 0.115926;
    }
    return v;
}

// The analysis runs on a worker thread that polls every ~15 ms; give it time to drain what runAudio() queued.
inline void settle() { juce::Thread::sleep (150); }

// Feeds a stereo signal through the processor in blocks, as a host would.
inline void runBlocks (ThemisProcessor& proc, const float* l, const float* r, size_t total, int block)
{
    juce::AudioBuffer<float> buf (2, block);
    juce::MidiBuffer midi;
    for (size_t pos = 0; pos < total; pos += static_cast<size_t> (block))
    {
        const int n = static_cast<int> (std::min<size_t> (static_cast<size_t> (block), total - pos));
        buf.setSize (2, n, false, false, true);
        buf.copyFrom (0, 0, l + pos, n);
        buf.copyFrom (1, 0, r + pos, n);
        proc.processBlock (buf, midi);
    }
}

// `coherence` mixes the left channel into the right one: 0 = independent channels, 1 = mono.
inline void runAudio (ThemisProcessor& proc, double seconds, double fs, int block, float amp, unsigned seed, float coherence = 0.0f)
{
    const size_t total = static_cast<size_t> (seconds * fs);
    const auto l = pinkNoise (total, seed, amp);
    auto r = pinkNoise (total, seed + 1, amp);
    for (size_t i = 0; i < total; ++i)
        r[i] += coherence * (l[i] - r[i]);
    runBlocks (proc, l.data(), r.data(), total, block);
}

// A short programme for the screenshot: a four-note bass line (fundamental + two harmonics, centred, with gaps)
// over pink noise whose right channel is `delaySeconds` late and 1 dB quieter, with a loud "chorus" driven into a hard
// clipper at -1 dBFS, so the phase check, the mono fold, the fundamental, the left/right balance, the clipping check
// and the level graph all have something to show.
inline constexpr float kAirGain = 0.02f; // the widened top of the demo programme
// Sibilance-like bursts for the spectrogram and the top range: every second, a quarter of a second of the widened top swells (the same
// signal, so it sits in 4 - 10 kHz and up).
inline constexpr double kSibilanceEverySeconds = 1.0, kSibilanceSeconds = 0.15;
inline constexpr float kSibilanceGain = 4.0f; // +12 dB while a burst lasts (more clips against the demo's ceiling)
inline void buildDemoProgramme (double seconds, double fs, double delaySeconds, std::vector<float>& l, std::vector<float>& r)
{
    const size_t total = static_cast<size_t> (seconds * fs), delay = static_cast<size_t> (delaySeconds * fs);
    const auto noise = pinkNoise (total, 9, 0.05f);
    const auto air = pinkNoise (total, 21, kAirGain); // differenced twice below, so it sits in the top ranges; opposite on the two sides, so it is all side
    constexpr double notes[] = { 49.0, 55.0, 41.2, 61.7 }, kNoteSeconds = 5.0, kSoundingSeconds = 4.2;
    constexpr double kChorusStart = 33.0, kChorusEnd = 39.0;
    constexpr float kChorusGain = 2.6f, kCeiling = 0.891f /* -1 dBFS */, kRightTrim = 0.891f /* -1 dB */;
    l.resize (total);
    r.resize (total);
    for (size_t i = 0; i < total; ++i)
    {
        const double t = static_cast<double> (i) / fs, phase = 2.0 * juce::MathConstants<double>::pi * notes[static_cast<size_t> (t / kNoteSeconds) % 4] * t;
        const bool sounding = std::fmod (t, kNoteSeconds) < kSoundingSeconds;
        const float bass = sounding ? static_cast<float> (0.30 * std::sin (phase) + 0.12 * std::sin (2.0 * phase) + 0.05 * std::sin (3.0 * phase)) : 0.0f;
        const float gain = t >= kChorusStart && t < kChorusEnd ? kChorusGain : 1.0f;
        const bool sibilant = std::fmod (t, kSibilanceEverySeconds) < kSibilanceSeconds;
        const float wide = (i > 1 ? air[i] - 2.0f * air[i - 1] + air[i - 2] : 0.0f) * (sibilant ? kSibilanceGain : 1.0f);
        l[i] = std::clamp (gain * (bass + noise[i] + wide), -kCeiling, kCeiling);
        r[i] = std::clamp (gain * kRightTrim * (bass + noise[i >= delay ? i - delay : 0] - wide), -kCeiling, kCeiling);
    }
}

inline void runDemoProgramme (ThemisProcessor& proc, double seconds, double fs, int block, double delaySeconds)
{
    std::vector<float> l, r;
    buildDemoProgramme (seconds, fs, delaySeconds, l, r);
    const size_t total = l.size();
    // Fed in slices with a pause after each, so the analysis thread keeps up and the history graphs fill like in a host
    // (it skips frames when audio arrives much faster than real time).
    const size_t slice = static_cast<size_t> (2.0 * fs);
    for (size_t pos = 0; pos < total; pos += slice)
    {
        runBlocks (proc, l.data() + pos, r.data() + pos, std::min (slice, total - pos), block);
        settle();
    }
}

inline constexpr int kEditorWidth = 1440, kEditorHeight = 900; // the editor's default size, and the size of the README screenshot

inline void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

inline bool writePng (const juce::Image& img, const char* path)
{
    juce::File png (path);
    png.deleteFile();
    juce::PNGImageFormat fmt;
    if (auto out = png.createOutputStream())
        fmt.writeImageToStream (img, *out);
    std::printf ("    snapshot -> %s\n", png.getFullPathName().toRawUTF8());
    return png.existsAsFile();
}

// The newest `n` frames of the history, oldest first.
inline std::vector<themis::FrameStats> recentFrames (const ThemisProcessor& proc)
{
    std::vector<themis::FrameStats> frames (themis::FrameHistory::kCapacity);
    frames.resize (static_cast<size_t> (proc.frameHistory().copyRecent (frames.data(), themis::FrameHistory::kCapacity)));
    return frames;
}

int runFrames (const char* outDir); // frames.cpp
