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

// The window's engine report, engine.json beside the diagnostics log: what its playback measured, for the server (get_engine_stats reads it
// as "window") and for an agent asking why a session stutters. The window writes it at most once a second while it plays or records, and
// once when it stops; the server only reads it, so the report says which project it is and how old it is.
struct EngineReport
{
    juce::int64 writtenAt = 0;                  // juce::Time::currentTimeMillis() when it was written
    juce::String project;                       // the session's project file (empty for an untitled session)
    juce::int64 blocksTimed = 0;
    double loadPercentAverage = 0.0, loadPercentPeak = 0.0;
    juce::int64 overBudgetBlocks = 0, missedBlocks = 0, overruns = 0, droppedSamples = 0;
    double ringFillPercent = 0.0;               // the fullest writer FIFO of the take (0 when no take runs)
    juce::String slowestNode;                   // the slowest node's name (empty when there is none)
};

// The report as the JSON object the file holds and the server's "window" holds (the same names).
inline juce::var engineReportToVar (const EngineReport& r)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("written_at", r.writtenAt);
    o->setProperty ("project", r.project);
    o->setProperty ("blocks_timed", r.blocksTimed);
    o->setProperty ("load_percent_average", r.loadPercentAverage);
    o->setProperty ("load_percent_peak", r.loadPercentPeak);
    o->setProperty ("over_budget_blocks", r.overBudgetBlocks);
    o->setProperty ("missed_blocks", r.missedBlocks);
    o->setProperty ("overruns", r.overruns);
    o->setProperty ("dropped_samples", r.droppedSamples);
    o->setProperty ("ring_fill_percent", r.ringFillPercent);
    o->setProperty ("slowest_node", r.slowestNode);
    return juce::var (o);
}

// The report from its JSON object. False when the value is not an object or has no time it was written; a field that is missing reads as 0 or empty.
inline bool engineReportFromVar (const juce::var& v, EngineReport& r)
{
    if (! v.isObject())
        return false;
    const auto& written = v["written_at"];
    if (! (written.isInt() || written.isInt64() || written.isDouble()))
        return false;
    const auto number = [] (const juce::var& x) { return x.isInt() || x.isInt64() || x.isDouble() ? (double) x : 0.0; };
    r.writtenAt = (juce::int64) number (written);
    r.project = v["project"].isString() ? v["project"].toString() : juce::String();
    r.blocksTimed = (juce::int64) number (v["blocks_timed"]);
    r.loadPercentAverage = number (v["load_percent_average"]);
    r.loadPercentPeak = number (v["load_percent_peak"]);
    r.overBudgetBlocks = (juce::int64) number (v["over_budget_blocks"]);
    r.missedBlocks = (juce::int64) number (v["missed_blocks"]);
    r.overruns = (juce::int64) number (v["overruns"]);
    r.droppedSamples = (juce::int64) number (v["dropped_samples"]);
    r.ringFillPercent = number (v["ring_fill_percent"]);
    r.slowestNode = v["slowest_node"].isString() ? v["slowest_node"].toString() : juce::String();
    return true;
}

// Writes the report to `file` through a temporary file that is then moved over the old one, so a reader never sees half of it. False when
// the folder or the file cannot be written.
inline bool writeEngineReport (const juce::File& file, const EngineReport& r)
{
    if (! file.getParentDirectory().createDirectory().wasOk())
        return false;
    const auto temporary = file.getSiblingFile (file.getFileNameWithoutExtension() + ".tmp");
    if (! temporary.replaceWithText (juce::JSON::toString (engineReportToVar (r), true)))
        return false;
    return temporary.moveFileTo (file);
}

// Reads the report at `file`. A file that is missing, or does not hold a report, is not an error: `note` says what is there and it returns false.
inline bool readEngineReport (const juce::File& file, EngineReport& r, juce::String& note)
{
    if (! file.existsAsFile())
    {
        note = "no engine report yet: the window writes " + file.getFullPathName() + " while it plays or records";
        return false;
    }
    juce::var parsed;
    if (! juce::JSON::parse (file.loadFileAsString(), parsed).wasOk() || ! engineReportFromVar (parsed, r))
    {
        note = "the engine report at " + file.getFullPathName() + " is unreadable; the window rewrites it at its next play or record";
        return false;
    }
    return true;
}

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
