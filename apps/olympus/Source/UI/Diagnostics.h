// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#if JUCE_MAC
 #include <unistd.h>
#endif

namespace olympus::gui
{
// What the app says about its own playback, so a stutter or a silence can be read afterwards instead of guessed: the audio callback counts
// (atomics only, nothing allocated, no lock), the window's timer writes a line to `file` once a second when a count moved, and the
// FreezeWatchdog captures where the window thread is stuck. The file is ~/Library/Logs/Olympus/diagnostics.log (the app only: the checks
// and the probe leave `file` empty and print the counts themselves).
class AudioDiagnostics
{
public:
    std::atomic<juce::int64> blocks { 0 };            // callbacks that ran
    std::atomic<juce::int64> overruns { 0 };          // callbacks that took longer than their block lasts
    std::atomic<juce::int64> silentWhilePlaying { 0 };// callbacks of a playing transport whose first output channel is all zero
    std::atomic<juce::int64> noOutput { 0 };          // callbacks the device gave no usable output channel (the transport runs into a scratch)
    std::atomic<double> worstMs { 0.0 };              // the longest callback since the last line
    std::atomic<double> heartbeatMs { 0.0 };          // the window's timer, last tick (FreezeWatchdog reads it)
    std::atomic<bool> loading { false };              // a project is being opened: making its plugins may stall the thread on purpose (FreezeWatchdog waits)
    juce::File file;                                  // empty: nothing is written

    // One callback, timed from its construction to its end.
    struct Scope
    {
        Scope (AudioDiagnostics& d, int frames, double rate, float* const* output, int channels, bool playing)
            : diag (d), n (frames), sampleRate (rate), out (output), numOut (channels), wasPlaying (playing),
              start (juce::Time::getMillisecondCounterHiRes()) {}
        ~Scope()
        {
            const double ms = juce::Time::getMillisecondCounterHiRes() - start;
            diag.blocks.fetch_add (1, std::memory_order_relaxed);
            if (sampleRate > 0.0 && ms > 1000.0 * n / sampleRate)
                diag.overruns.fetch_add (1, std::memory_order_relaxed);
            double worst = diag.worstMs.load (std::memory_order_relaxed);
            while (ms > worst && ! diag.worstMs.compare_exchange_weak (worst, ms, std::memory_order_relaxed)) {}
            if (wasPlaying && out != nullptr && numOut > 0 && out[0] != nullptr)
            {
                bool silent = true;
                for (int i = 0; i < n && silent; ++i)
                    silent = out[0][i] == 0.0f;
                if (silent)
                    diag.silentWhilePlaying.fetch_add (1, std::memory_order_relaxed);
            }
        }
        AudioDiagnostics& diag;
        int n;
        double sampleRate;
        float* const* out;
        int numOut;
        bool wasPlaying;
        double start;
    };

    // Message thread, about once a second: one line when a count moved since the last line (and always `force`). `extra` is what the caller adds
    // (the lock's missed blocks, the position, the device).
    void flush (const juce::String& extra, bool force = false)
    {
        const auto o = overruns.load(), s = silentWhilePlaying.load(), z = noOutput.load();
        const auto w = worstMs.exchange (0.0);
        if (! force && o == lastOverruns && s == lastSilent && z == lastNoOutput)
            return;
        lastOverruns = o; lastSilent = s; lastNoOutput = z;
        write ("blocks=" + juce::String (blocks.load()) + " overruns=" + juce::String (o) + " silentWhilePlaying=" + juce::String (s)
               + " noOutput=" + juce::String (z) + " worstMs=" + juce::String (w, 1) + " " + extra);
    }

    void write (const juce::String& line)
    {
        if (file == juce::File())
            return;
        file.getParentDirectory().createDirectory();
        if (file.getSize() > 1000000)
            file.deleteFile();   // a log that is not read does not grow for ever
        file.appendText (juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H:%M:%S ") + line + "\n");
    }

private:
    juce::int64 lastOverruns = 0, lastSilent = 0, lastNoOutput = 0;
};

#if JUCE_MAC
// Watches the window's timer. When it has not ticked for three seconds the window thread is stuck (a plugin, a lock, a dialog): the thread
// runs /usr/bin/sample on this process for three seconds and keeps its answer beside the log, so where it was stuck can be read. One capture
// per freeze; the next waits for the timer to tick again.
class FreezeWatchdog : public juce::Thread
{
public:
    explicit FreezeWatchdog (AudioDiagnostics& d) : juce::Thread ("Olympus freeze watchdog"), diag (d) {}
    ~FreezeWatchdog() override { stopThread (10000); }

    void run() override
    {
        bool captured = false;
        while (! threadShouldExit())
        {
            wait (500);
            const double beat = diag.heartbeatMs.load();
            if (beat <= 0.0)
                continue;
            // a project's plugins are made on this thread and may take a long time (a sample library's scan): that is not a freeze, and
            // nothing is captured or logged as one; openProject stamps the heartbeat when it ends, so the first tick after it is not stale
            if (diag.loading.load())
            {
                captured = false;
                continue;
            }
            const double stale = juce::Time::getMillisecondCounterHiRes() - beat;
            if (stale < 3000.0)
            {
                captured = false;
                continue;
            }
            if (captured)
                continue;
            captured = true;
            const auto out = diag.file.getSiblingFile ("freeze-" + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S") + ".txt");
            diag.write ("window thread silent for " + juce::String (stale / 1000.0, 1) + " s: sampling to " + out.getFileName());
            juce::ChildProcess child;
            if (child.start (juce::StringArray { "/usr/bin/sample", juce::String ((int) ::getpid()), "3", "-file", out.getFullPathName() }))
                child.waitForProcessToFinish (15000);
        }
    }

private:
    AudioDiagnostics& diag;
};
#endif
}
