// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Plays a real project through the window's own device path in real time, with the window's timer and paints running on the message
// thread beside it, and says where the sound is lost: blocks that took longer than their time, blocks the session's lock missed, blocks
// whose output is silent while the transport plays. It is the listening test the checks cannot be: no device, but the same callback
// (`DeviceCallback::deviceBlock`), the same lock and the same plugins.
//
//   OlympusPlaybackProbe <project.olympus> [pluginFolder] [seconds=20] [bufferFrames=1536] [rate=48000] [startSeconds=0] [soloTrack=-1] [capture.wav]
//
// The project is opened as given (nothing is saved). pluginFolder is a folder, or several joined with ";"; it defaults to the system's
// VST3 folder. `capture.wav` keeps what the device was given (32-bit float), to compare with a render.

#include "UI/Arrange.h"
#include "UI/MainComponent.h"
#include <algorithm>
#include <atomic>
#include <thread>

using namespace olympus;
using namespace olympus::gui;

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc < 2)
    {
        std::printf ("usage: OlympusPlaybackProbe <project.olympus> [pluginFolder] [seconds] [bufferFrames] [rate] [startSeconds] [soloTrack] [capture.wav]\n");
        return 2;
    }
    const juce::File project (argv[1]);
    const juce::String pluginFolder = argc > 2 ? juce::String (argv[2]) : juce::String ("/Library/Audio/Plug-Ins/VST3");
    const double seconds = argc > 3 ? std::atof (argv[3]) : 20.0;
    const int frames = argc > 4 ? std::atoi (argv[4]) : 1536;
    const double rate = argc > 5 ? std::atof (argv[5]) : 48000.0;
    const double startSeconds = argc > 6 ? std::atof (argv[6]) : 0.0;
    const int soloTrack = argc > 7 ? std::atoi (argv[7]) : -1;   // the one track that plays (to time a plugin alone), -1 for all

    const juce::File capture = argc > 8 ? juce::File::getCurrentWorkingDirectory().getChildFile (juce::String (argv[8])) : juce::File();

    const auto settings = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("olympus-probe-" + juce::String (juce::Time::currentTimeMillis()) + ".xml");
    MainComponent::Options options;
    options.audioDevice = false;
    options.scanPlugins = false;
    options.includeSystemPlugins = false;
    options.settingsFile = settings;
    options.recordings = settings.getSiblingFile ("probe-takes");
    options.fillCatalog = [&] (Catalog& catalog)
    {
        // one scan per folder (";" between them): a folder at a time is how the plugins load most safely. The folders before it are named
        // again: a scan forgets the plugins that are not in its path
        juce::FileSearchPath path;
        for (const auto& folder : juce::StringArray::fromTokens (pluginFolder, ";", ""))
        {
            ScanOptions scan;
            scan.includeSystem = false;
            path.add (juce::File (folder));
            catalog.scan (path, scan);
        }
    };
    auto w = std::make_unique<MainComponent> (options);
    w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
    w->arrange.headlessDialogs = true;
    w->reportError = [] (const juce::String& m) { std::printf ("ERROR: %s\n", m.toRawUTF8()); };
    w->notify = [] (const juce::String& m) { std::printf ("note: %s\n", m.toRawUTF8()); };
    w->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::cancel; };
    w->makeEditorWindow = [] (const juce::String&, juce::AudioProcessorEditor*, std::function<void()>) -> std::unique_ptr<juce::Component> { return nullptr; };

    MainComponent::DeviceState dev;
    dev.running = true;
    dev.outputName = "probe";
    dev.rate = rate;
    dev.bufferSize = frames;
    dev.outputs = 2;
    w->setDeviceForTest (dev);

    if (! w->openProject (project))
    {
        std::printf ("cannot open %s\n", project.getFullPathName().toRawUTF8());
        return 1;
    }
    w->setDeviceForTest (dev);   // the rate the window adopts is the device's
    for (int i = 0; i < 20; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    {
        std::printf ("opened: %d tracks at %.0f Hz\n", (int) w->session.tracks.size(), w->session.sampleRate);
        for (auto& t : w->session.tracks)
        {
            std::printf ("  %-22s instrument=%s chain=", t->name.toRawUTF8(), t->instrument != nullptr ? t->instrument->plugin.toRawUTF8() : "-");
            for (auto& s : t->chain)
                std::printf ("[%s%s] ", s->plugin.toRawUTF8(), s->instance == nullptr ? " MISSING" : "");
            std::printf ("latency=%d\n", t->latency());
        }
    }
    if (soloTrack >= 0)
    {
        juce::String err;
        if (! w->editor.setTrackSolo (soloTrack, true, err))
            std::printf ("cannot solo track %d: %s\n", soloTrack, err.toRawUTF8());
    }
    w->seek ((juce::int64) (startSeconds * w->session.sampleRate));
    w->togglePlay();
    if (! w->isPlaying())
    {
        std::printf ("the transport did not start\n");
        return 1;
    }

    struct Stat { double ms = 0.0; float peak = 0.0f; int missed = 0; };
    std::vector<Stat> stats;
    std::atomic<bool> stop { false };
    const int blocks = (int) (seconds * rate / frames);
    stats.reserve ((size_t) blocks + 8);
    juce::AudioBuffer<float> given (2, capture != juce::File() ? blocks * frames : 0);
    given.clear();
    std::thread audio ([&]
    {
        std::vector<float> l ((size_t) frames), r ((size_t) frames);
        float* out[2] = { l.data(), r.data() };
        const double period = 1000.0 * frames / rate;
        double next = juce::Time::getMillisecondCounterHiRes();
        for (int b = 0; b < blocks && ! stop.load(); ++b)
        {
            const int missedBefore = w->session.missedBlocks.load();
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            w->io.deviceBlock (nullptr, 0, out, 2, frames);
            const double t1 = juce::Time::getMillisecondCounterHiRes();
            for (int ch = 0; ch < 2 && given.getNumSamples() > 0; ++ch) given.copyFrom (ch, b * frames, out[ch], frames);
            float pk = 0.0f;
            for (int i = 0; i < frames; ++i) pk = std::max (pk, std::max (std::abs (l[(size_t) i]), std::abs (r[(size_t) i])));
            stats.push_back ({ t1 - t0, pk, w->session.missedBlocks.load() - missedBefore });
            next += period;
            const double wait = next - juce::Time::getMillisecondCounterHiRes();
            if (wait > 0.0) std::this_thread::sleep_for (std::chrono::microseconds ((long) (wait * 1000.0)));
        }
        stop = true;
    });

    // the message thread: the window's timer and its paints, as the app has them
    juce::Image image (juce::Image::ARGB, w->getWidth(), w->getHeight(), true);
    double longestPaint = 0.0;
    while (! stop.load())
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (15);
        const double p0 = juce::Time::getMillisecondCounterHiRes();
        juce::Graphics g (image);
        w->paintEntireComponent (g, false);
        longestPaint = std::max (longestPaint, juce::Time::getMillisecondCounterHiRes() - p0);
    }
    audio.join();
    if (given.getNumSamples() > 0)
    {
        capture.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream (capture.createOutputStream());
        auto writer = stream != nullptr ? wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (rate).withNumChannels (2).withBitsPerSample (32)) : nullptr;
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (given, 0, given.getNumSamples()))
        {
            std::printf ("cannot write %s\n", capture.getFullPathName().toRawUTF8());
            return 1;
        }
    }

    const double period = 1000.0 * frames / rate;
    int silent = 0, over = 0, missed = 0, firstSound = -1;
    double worst = 0.0, sum = 0.0;
    for (size_t i = 0; i < stats.size(); ++i)
    {
        const auto& s = stats[i];
        if (s.peak <= 1.0e-6f) ++silent; else if (firstSound < 0) firstSound = (int) i;
        if (s.ms > period) ++over;
        missed += s.missed;
        worst = std::max (worst, s.ms);
        sum += s.ms;
    }
    std::printf ("\n%d blocks of %d frames (%.1f ms each) at %.0f Hz, starting at %.1f s\n", (int) stats.size(), frames, period, rate, startSeconds);
    std::printf ("callback time: mean %.2f ms (%.0f%% of the block), worst %.2f ms; %d blocks over their time\n", sum / std::max<size_t> (1, stats.size()), 100.0 * sum / std::max<size_t> (1, stats.size()) / period, worst, over);
    std::printf ("blocks the session's lock missed: %d\n", missed);
    std::printf ("silent blocks: %d of %d (first sound at block %d)\n", silent, (int) stats.size(), firstSound);
    std::printf ("longest paint of the window: %.1f ms\n", longestPaint);
    for (auto& t : w->session.tracks)   // a plugin may say how late it is only once it runs
        std::printf ("after playing: %s latency=%d\n", t->name.toRawUTF8(), t->latency());
    std::printf ("transport position at the end: %.2f s\n", (double) w->position() / w->session.sampleRate);
    std::printf ("per second: ");
    const int perSec = std::max (1, (int) (rate / frames));
    for (size_t i = 0; i + (size_t) perSec <= stats.size(); i += (size_t) perSec)
    {
        float pk = 0.0f; double mx = 0.0;
        for (int k = 0; k < perSec; ++k) { pk = std::max (pk, stats[i + (size_t) k].peak); mx = std::max (mx, stats[i + (size_t) k].ms); }
        std::printf ("%.0f/%.0f ", 20.0 * std::log10 (std::max (pk, 1.0e-6f)), mx);
    }
    std::printf ("(peak dB / worst ms)\n");
    w.reset();
    return 0;
}
