// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>

// [118] The master's live loudness (LiveLoudness.h): momentary, short-term and integrated values agree with the offline BS.1770 measure on the
// same samples (a tone, noise), the gate leaves the silence out, a reset clears to -120, push makes no allocation, non-finite samples do not
// poison the state, and a session's master output feeds it (a tone track rendered for 3 s).
namespace liveLoudnessTests
{
    using olympus::LiveLoudness;
    namespace offline = olympus::analyze::detail;

    inline juce::AudioBuffer<float> sine (double rate, int samples, float amplitude, double freq)
    {
        juce::AudioBuffer<float> b (2, samples);
        for (int i = 0; i < samples; ++i)
        {
            const float x = amplitude * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * i / rate);
            b.setSample (0, i, x);
            b.setSample (1, i, x);
        }
        return b;
    }

    // Pink-ish noise: a one-pole low-pass of white noise, deterministic (a fixed seed), independent in the two channels
    inline juce::AudioBuffer<float> pinkish (int samples, float amplitude, juce::int64 seed)
    {
        juce::AudioBuffer<float> b (2, samples);
        juce::Random random (seed);
        for (int ch = 0; ch < 2; ++ch)
        {
            float y = 0.0f;
            for (int i = 0; i < samples; ++i)
            {
                y = 0.98f * y + 0.2f * (2.0f * random.nextFloat() - 1.0f);
                b.setSample (ch, i, amplitude * 1.7f * y);
            }
        }
        return b;
    }

    // The samples [from, from + count) of a buffer, as a buffer of their own
    inline juce::AudioBuffer<float> slice (const juce::AudioBuffer<float>& b, int from, int count)
    {
        juce::AudioBuffer<float> out (b.getNumChannels(), count);
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
            out.copyFrom (ch, 0, b, ch, from, count);
        return out;
    }

    // Feeds a buffer to the meter in blocks of `block` samples, as the callback does
    inline void feed (LiveLoudness& meter, const juce::AudioBuffer<float>& b, int block = 480)
    {
        for (int start = 0; start < b.getNumSamples(); start += block)
        {
            const int count = juce::jmin (block, b.getNumSamples() - start);
            meter.push (b.getReadPointer (0, start), b.getReadPointer (1, start), count);
        }
    }

    inline double offlineIntegrated (const juce::AudioBuffer<float>& b, double rate)
    {
        return offline::computeLoudnessAndPeaks (b, rate, true).integratedLufs;
    }

    // (a) and (b): the three values against the offline measure on the same samples
    inline void compareWithOffline (const char* label, const juce::AudioBuffer<float>& b, double rate, double tolerance)
    {
        LiveLoudness meter;
        meter.prepare (rate);
        feed (meter, b);

        const int total = b.getNumSamples();
        const int momentarySamples = (int) std::llround (0.4 * rate);
        const int shortSamples = (int) std::llround (3.0 * rate);
        const double refMomentary = offlineIntegrated (slice (b, total - momentarySamples, momentarySamples), rate);
        const double refShort = offlineIntegrated (slice (b, total - shortSamples, shortSamples), rate);
        const double refIntegrated = offlineIntegrated (b, rate);

        const double m = meter.momentaryLufs(), s = meter.shortTermLufs(), i = meter.integratedLufs();
        test::check (std::abs (m - refMomentary) <= tolerance,
                     test::fmt ("%s: momentary %.3f LUFS against %.3f (the last 400 ms, offline), within %.1f LU", label, m, refMomentary, tolerance));
        test::check (std::abs (s - refShort) <= tolerance,
                     test::fmt ("%s: short-term %.3f LUFS against %.3f (the last 3 s, offline), within %.1f LU", label, s, refShort, tolerance));
        test::check (std::abs (i - refIntegrated) <= tolerance,
                     test::fmt ("%s: integrated %.3f LUFS against %.3f (offline, whole buffer), within %.1f LU", label, i, refIntegrated, tolerance));
    }

    // (e) push makes no allocation: after one warm-up block, 50 blocks of 480 samples with a reset requested in the middle
    inline void allocationCheck()
    {
        LiveLoudness meter;
        meter.prepare (48000.0);
        const auto tone = sine (48000.0, 480 * 60, 0.1f, 1000.0);
        feed (meter, slice (tone, 0, 480));

        allocationProbe::allocations = 0;
        allocationProbe::counting = true;
        for (int b = 1; b < 50; ++b)
        {
            if (b == 25)
                meter.requestReset();
            meter.push (tone.getReadPointer (0, b * 480), tone.getReadPointer (1, b * 480), 480);
        }
        allocationProbe::counting = false;
        const auto made = allocationProbe::allocations;
        test::check (made == 0, test::fmt ("push made %d allocations in 50 blocks of 480 samples, with a reset (expected none)", (int) made));
    }

    inline void checks()
    {
        std::printf ("[118] Live loudness: momentary, short-term and integrated against the offline BS.1770 measure (tone, noise), the gate, reset, no allocation, non-finite input, the session's master\n");
        const double rate = 48000.0;

        // (a) a 1 kHz stereo sine at -20 dBFS for 5 s: a steady tone, -20.7 LUFS (K-weighting is flat at 1 kHz)
        const auto tone = sine (rate, (int) (5.0 * rate), 0.1f, 1000.0);
        compareWithOffline ("the 1 kHz tone", tone, rate, 0.1);
        {
            LiveLoudness meter;
            meter.prepare (rate);
            feed (meter, tone);
            // -20.69 LUFS before K-weighting; the K curve adds about 0.65 dB at 1 kHz, so the tone reads -20.04
            test::check (std::abs (meter.integratedLufs() - (-20.04)) < 0.1,
                         test::fmt ("the tone at -20 dBFS reads %.2f LUFS integrated (-20.04 expected: -20.69 plus the K curve at 1 kHz)", meter.integratedLufs()));
        }

        // (b) a pink-ish noise at about -20 dB: the statistics of the blocks differ from the tone's, the same tolerance
        const auto noise = pinkish ((int) (5.0 * rate), 0.1f, 7);
        compareWithOffline ("the pink-ish noise", noise, rate, 0.1);

        // (c) two seconds of silence, then the tone: the gate leaves the silence out, so integrated is the tone's own
        {
            const auto silenceThenTone = [&]
            {
                juce::AudioBuffer<float> b (2, (int) (5.0 * rate));
                b.clear();
                b.copyFrom (0, (int) (2.0 * rate), tone, 0, 0, (int) (3.0 * rate));
                b.copyFrom (1, (int) (2.0 * rate), tone, 1, 0, (int) (3.0 * rate));
                return b;
            }();
            LiveLoudness meter;
            meter.prepare (rate);
            feed (meter, silenceThenTone);
            const double whole = offlineIntegrated (silenceThenTone, rate);   // with the 400 ms blocks that begin in the silence
            const double toneOnly = offlineIntegrated (slice (tone, 0, (int) (3.0 * rate)), rate);
            test::check (std::abs (meter.integratedLufs() - whole) <= 0.02 && std::abs (whole - toneOnly) < 0.3,
                         test::fmt ("silence then tone: integrated %.3f LUFS against %.3f offline (the gate leaves the silence out: the tone alone is %.3f)",
                                    meter.integratedLufs(), whole, toneOnly));
            test::check (std::abs (meter.momentaryLufs() - toneOnly) <= 0.1,
                         test::fmt ("silence then tone: momentary %.3f LUFS reads the tone (%.3f)", meter.momentaryLufs(), toneOnly));
        }

        // (h) bursts of 150 ms every 850 ms: the blocks of 400 ms overlap, so a burst is in several of them, as in the offline measure
        {
            auto bursts = sine (rate, (int) (10.0 * rate), 0.1f, 1000.0);
            for (int i = 0; i < bursts.getNumSamples(); ++i)
                if (i % (int) (0.85 * rate) >= (int) (0.15 * rate))
                    for (int ch = 0; ch < 2; ++ch) bursts.setSample (ch, i, 0.0f);
            LiveLoudness meter;
            meter.prepare (rate);
            feed (meter, bursts);
            const double offlineBursts = offlineIntegrated (bursts, rate);
            test::check (std::abs (meter.integratedLufs() - offlineBursts) <= 0.1, test::fmt ("bursts: integrated %.3f LUFS against %.3f offline, within 0.1 LU", meter.integratedLufs(), offlineBursts));
        }

        // (i) blocks kept for later are measured by the next push, in order; a reset before them drops what came before
        {
            const auto level = sine (rate, (int) (2.0 * rate), 0.1f, 1000.0);
            LiveLoudness a, b;
            a.prepare (rate);
            b.prepare (rate);
            feed (a, level);
            for (int start = 0; start < level.getNumSamples(); start += 480)
                if ((start / 480) % 3 == 2) b.pushLater (level.getReadPointer (0, start), level.getReadPointer (1, start), 480);
                else b.push (level.getReadPointer (0, start), level.getReadPointer (1, start), 480);
            b.push (level.getReadPointer (0), level.getReadPointer (1), 0);
            test::check (a.integratedLufs() == b.integratedLufs() && a.momentaryLufs() == b.momentaryLufs(), test::fmt ("missed blocks change nothing: %.4f against %.4f", b.integratedLufs(), a.integratedLufs()));
            b.requestReset();
            b.pushLater (level.getReadPointer (0), level.getReadPointer (1), 480);
            b.push (level.getReadPointer (0), level.getReadPointer (1), 480);
            test::check (b.integratedLufs() == -120.0, "a reset asked for before a missed block clears what was measured");
        }

        // (d) a reset clears all three to -120 (the next block starts the measure again)
        {
            LiveLoudness meter;
            meter.prepare (rate);
            feed (meter, tone, 480);
            meter.requestReset();
            meter.push (tone.getReadPointer (0), tone.getReadPointer (1), 1);
            test::check (meter.momentaryLufs() == -120.0 && meter.shortTermLufs() == -120.0 && meter.integratedLufs() == -120.0,
                         test::fmt ("after a reset the three read -120 (%.1f, %.1f, %.1f)", meter.momentaryLufs(), meter.shortTermLufs(), meter.integratedLufs()));
            LiveLoudness fresh;
            fresh.prepare (rate);
            test::check (fresh.integratedLufs() == -120.0 && fresh.momentaryLufs() == -120.0, "a meter that has measured nothing reads -120");
        }

        // (e) no allocation
        allocationCheck();

        // (f) non-finite samples count as 0: the same signal with NaN and Inf where the other has 0 gives the same numbers, and they are finite
        {
            auto dirty = sine (rate, (int) (2.0 * rate), 0.1f, 1000.0);
            auto clean = sine (rate, (int) (2.0 * rate), 0.1f, 1000.0);
            for (int i = 0; i < dirty.getNumSamples(); i += 777)
            {
                const float bad = (i / 777) % 2 == 0 ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
                dirty.setSample (0, i, bad);
                dirty.setSample (1, i, -bad);
                clean.setSample (0, i, 0.0f);
                clean.setSample (1, i, 0.0f);
            }
            LiveLoudness a, b;
            a.prepare (rate);
            b.prepare (rate);
            feed (a, dirty);
            feed (b, clean);
            test::check (std::isfinite (a.momentaryLufs()) && std::isfinite (a.shortTermLufs()) && std::isfinite (a.integratedLufs())
                             && a.integratedLufs() == b.integratedLufs() && a.shortTermLufs() == b.shortTermLufs(),
                         test::fmt ("NaN and Inf read as 0: integrated %.4f against %.4f, all finite", a.integratedLufs(), b.integratedLufs()));
        }

        // (g) the session's master output feeds the meter: a tone track rendered for 3 s through processBlock
        {
            using olympus::Session;
            Session s;
            test::addTestPlugins (s.catalog);
            juce::String err;
            const auto file = makeWav ("live-loudness-tone.wav", rate, 2, (int) (4.0 * rate), 0.1f, 1000.0);
            test::check (s.addTrack (file, "Tone", err), "the tone track is added at 48 kHz");
            s.prepare (false);
            const int block = 480;
            const int total = (int) (3.0 * rate);
            juce::AudioBuffer<float> rendered (2, total);
            juce::AudioBuffer<float> out (2, block);
            for (int start = 0; start < total; start += block)
            {
                out.setSize (2, block, false, false, true);
                s.processBlock (out, start);
                rendered.copyFrom (0, start, out, 0, 0, block);
                rendered.copyFrom (1, start, out, 1, 0, block);
            }
            const auto live = s.liveLoudness.shortTermLufs();
            const double offlineShort = offlineIntegrated (rendered, rate);
            test::check (std::abs (live - offlineShort) <= 0.2,
                         test::fmt ("the session's master feeds the meter: short-term %.3f LUFS against %.3f of the mix (within 0.2 LU)", live, offlineShort));
            test::check (s.liveLoudness.integratedLufs() > -70.0 && s.liveLoudness.momentaryLufs() > -70.0,
                         test::fmt ("the session's momentary (%.2f) and integrated (%.2f) read the tone", s.liveLoudness.momentaryLufs(), s.liveLoudness.integratedLufs()));

            // blocks the lock missed play from the snapshot, and are measured: the tone begins at 1 s, and its first half second is missed whole
            {
                Session m;
                test::addTestPlugins (m.catalog);
                test::check (m.addTrack (file, "Tone", err), "the tone again");
                m.prepare (false);
                {
                    const juce::ScopedLock sl (m.lock);
                    m.tracks[0]->clips[0].start = (juce::int64) rate;
                    m.publishPlaybackSnapshotLocked();
                }
                const int from = (int) rate, to = (int) (1.5 * rate);
                for (int start = 0; start < from; start += block) m.processBlock (out, start);
                const double silent = m.liveLoudness.momentaryLufs();
                {
                    juce::WaitableEvent held, done;
                    std::thread other ([&] { const juce::ScopedLock sl (m.lock); held.signal(); done.wait(); });
                    held.wait();
                    for (int start = from; start < to; start += block) m.processBlock (out, start);
                    done.signal();
                    other.join();
                }
                m.processBlock (out, to);
                test::check (silent == -120.0 && m.missedBlocks.load() == (to - from) / block && std::abs (m.liveLoudness.momentaryLufs() + 20.04) < 0.05,
                             test::fmt ("%d blocks missed the lock and are measured by the next: momentary %.3f LUFS (-20.04 expected, %.0f before)", (int) m.missedBlocks.load(), m.liveLoudness.momentaryLufs(), silent));
            }

            // a stopped pass does not feed it: the same session, stopped for a second, keeps its numbers
            const double before = s.liveLoudness.integratedLufs();
            out.setSize (2, block, false, false, true);
            for (int start = total; start < total + rate; start += block)
                s.processMonitoringOnly (out, start);
            test::check (s.liveLoudness.integratedLufs() == before,
                         test::fmt ("a stopped pass leaves the integrated value alone (%.3f, was %.3f)", s.liveLoudness.integratedLufs(), before));
            tempFolder().getChildFile ("live-loudness-tone.wav").deleteFile();
        }
    }
} // namespace liveLoudnessTests

inline void liveLoudnessChecks()
{
    liveLoudnessTests::checks();
}
