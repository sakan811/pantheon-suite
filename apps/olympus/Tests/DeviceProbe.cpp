// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Plays a project through the machine's real output devices, with the window's own callback, while "Run tracks in parallel" is switched on and
// off and the device is changed, and says whether the sound broke. PlaybackProbe has no device: here the system's audio thread calls, and the
// worker threads join its workgroup.
//
//   OlympusDeviceProbe <project.olympus> <plugin folders joined with ";">
//
// The project must hold smooth low sounds only (sines): a break is then a sample far from where the ones before it point. What the plugins and
// the mix made is looked at and then muted, so nothing is heard. The devices keep the sample rate they have: another one would be changed for
// every application. Ends with 0 when nothing broke, 77 when there is no output device, 1 otherwise. The last line says how fast each way was.

#include "UI/Arrange.h"
#include "UI/MainComponent.h"
#include <atomic>
#include <cmath>
#include <vector>

using namespace olympus;
using namespace olympus::gui;

namespace
{
void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

// The window's callback, with a look at what it gives the device before that is muted.
struct Listener : juce::AudioIODeviceCallback
{
    explicit Listener (MainComponent& w) : window (w) {}

    void audioDeviceAboutToStart (juce::AudioIODevice* d) override { window.io.audioDeviceAboutToStart (d); settling = 0; }
    void audioDeviceStopped() override { window.io.audioDeviceStopped(); }
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int n, const juce::AudioIODeviceCallbackContext&) override
    {
        const double begin = juce::Time::getMillisecondCounterHiRes();
        window.io.deviceBlock (nullptr, 0, out, numOut, n);
        const double took = juce::Time::getMillisecondCounterHiRes() - begin;
        spent = spent + took;
        worst = std::max (worst.load(), took);
        ++blocks;
        if (numOut > 0 && out[0] != nullptr)
            for (int i = 0; i < n; ++i)
            {
                const float x = out[0][i];
                // three samples of a low sine lie on a line, nearly; one that is far off it is a click, and a run of zeros is a gap
                if (++settling > 16 && std::abs (x - 2.0f * last + before) > 0.004f) ++clicks;
                zeros = x == 0.0f ? zeros + 1 : 0;
                if (zeros == 32) ++gaps;
                before = last;
                last = x;
                peak = std::max (peak.load(), std::abs (x));
            }
        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr) juce::FloatVectorOperations::clear (out[c], n);
    }

    struct Seen { int blocks, clicks, gaps; double mean, worst; float peak; };
    Seen take()
    {
        const int b = blocks.exchange (0);
        return { b, clicks.exchange (0), gaps.exchange (0), b > 0 ? spent.exchange (0.0) / b : 0.0, worst.exchange (0.0), peak.exchange (0.0f) };
    }

    MainComponent& window;
    std::atomic<int> blocks { 0 }, clicks { 0 }, gaps { 0 };
    std::atomic<double> spent { 0.0 }, worst { 0.0 };
    std::atomic<float> peak { 0.0f };
    float last = 0.0f, before = 0.0f;   // the audio thread's
    int zeros = 0;
    std::atomic<int> settling { 0 };
};
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc < 3)
    {
        std::printf ("usage: OlympusDeviceProbe <project.olympus> <plugin folders>\n");
        return 2;
    }
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    const auto settings = juce::File (argv[1]).getSiblingFile ("device-settings.xml");
    MainComponent::Options options;
    options.audioDevice = false;   // the device is this program's, so that it can listen and mute
    options.scanPlugins = false;
    options.includeSystemPlugins = false;
    options.settingsFile = settings;
    options.recordings = settings.getSiblingFile ("device-takes");
    options.fillCatalog = [&] (Catalog& catalog)
    {
        juce::FileSearchPath path;
        for (const auto& folder : juce::StringArray::fromTokens (juce::String (argv[2]), ";", ""))
        {
            ScanOptions scan;
            scan.includeSystem = false;
            path.add (juce::File (folder));
            catalog.scan (path, scan);
        }
    };
    MainComponent w (options);
    w.setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
    w.arrange.headlessDialogs = true;
    w.reportError = [] (const juce::String& m) { std::printf ("ERROR: %s\n", m.toRawUTF8()); };
    w.notify = [] (const juce::String&) {};
    w.askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::discard; };
    if (! w.openProject (juce::File (argv[1])))
    {
        std::printf ("cannot open %s\n", argv[1]);
        return 1;
    }

    juce::AudioDeviceManager manager;
    Listener listener (w);
    manager.addAudioCallback (&listener);
    auto* type = manager.getAvailableDeviceTypes().isEmpty() ? nullptr : manager.getAvailableDeviceTypes()[0];
    if (type == nullptr) { std::printf ("no audio system on this machine\n"); return 77; }
    type->scanForDevices();
    const auto names = type->getDeviceNames (false);
    const int first = type->getDefaultDeviceIndex (false);

    // Opens the output at the rate it has now. False when it does not start.
    const auto open = [&] (const juce::String& name, int frames)
    {
        const std::unique_ptr<juce::AudioIODevice> device (type->createDevice (name, {}));
        if (device == nullptr || device->getOutputChannelNames().size() < 2) return false;
        juce::AudioDeviceManager::AudioDeviceSetup setup;
        setup.outputDeviceName = name;
        setup.sampleRate = device->getCurrentSampleRate();
        setup.bufferSize = frames;
        setup.useDefaultInputChannels = false;
        setup.useDefaultOutputChannels = false;
        setup.outputChannels.setRange (0, 2, true);
        const auto error = manager.getCurrentAudioDevice() == nullptr ? manager.initialise (0, 2, nullptr, false, {}, &setup) : manager.setAudioDeviceSetup (setup, true);
        auto* now = manager.getCurrentAudioDevice();
        if (error.isNotEmpty() || now == nullptr || now->getName() != name) return false;
        w.session.setDeviceWorkgroup (now->getWorkgroup());   // as applyDeviceStart does with the window's own manager
        listener.take();
        pump (300);
        return listener.take().blocks > 0;
    };

    const double begun = juce::Time::getMillisecondCounterHiRes();
    int failures = 0, opened = 0;
    double serial = 0.0, parallel = 0.0;
    juce::StringArray used;
    // One stretch of playing: it must be sound without a break.
    const auto stretch = [&] (const juce::String& what, int ms, bool judged)
    {
        listener.take();
        const int missed = w.session.missedBlocks.load();
        for (int waited = 0, seen = missed; waited < ms; waited += 50)
        {
            pump (50);
            if (const int now = w.session.missedBlocks.load(); now != seen)
                std::printf ("    (missed %d within 50 ms, %.1f s after the start)\n", now - std::exchange (seen, now), (juce::Time::getMillisecondCounterHiRes() - begun) / 1000.0);
        }
        const auto s = listener.take();
        const int lost = w.session.missedBlocks.load() - missed;
        const bool ok = s.blocks > 0 && s.peak > 0.01f && s.clicks == 0 && s.gaps == 0 && lost == 0;
        std::printf ("  [%s] %s: %d blocks, %d clicks, %d gaps, %d missed, mean %.2f ms, worst %.2f ms, peak %.2f\n", ok ? "PASS" : judged ? "FAIL" : "note", what.toRawUTF8(), s.blocks, s.clicks, s.gaps, lost, s.mean, s.worst, s.peak);
        if (judged && ! ok) ++failures;
        return s.mean;
    };

    w.setParallelTracks (false);
    juce::StringArray order { first >= 0 ? names[first] : juce::String() };
    order.addArray (names);
    order.removeEmptyStrings();
    order.removeDuplicates (false);
    for (const auto& name : order)
    {
        if (opened == 2) break;   // the one the user hears, and another to change to
        if (! open (name, 512)) { std::printf ("(%s does not open as a stereo output: not used)\n", name.toRawUTF8()); continue; }
        ++opened;
        used.add (name);
        std::printf ("%s, %.0f Hz\n", name.toRawUTF8(), w.session.sampleRate);
        if (! w.isPlaying()) { w.seek (0); w.togglePlay(); }
        pump (500);
        for (int turn = 0; turn < 2; ++turn)
        {
            w.setParallelTracks (true);
            pump (100);   // the switch itself makes the workers again
            if (w.session.trackWorkers() < 1) { std::printf ("  [FAIL] parallel tracks have no workers\n"); ++failures; }
            parallel += stretch ("parallel on", 2500, true);
            w.setParallelTracks (false);
            pump (100);
            serial += stretch ("parallel off", 2500, true);
        }
        w.setParallelTracks (true);   // the device changes under the workers
    }
    if (opened == 0) { std::printf ("no stereo output device opens on this machine\n"); return 77; }
    if (open (used[0], 256))
    {
        if (! w.isPlaying()) w.togglePlay();
        pump (500);
        stretch ("back to " + used[0] + " with blocks of 256, parallel on", 2500, true);
    }
    else { std::printf ("  [FAIL] %s does not open again\n", used[0].toRawUTF8()); ++failures; }
    manager.removeAudioCallback (&listener);
    manager.closeAudioDevice();
    w.session.setDeviceWorkgroup (juce::AudioWorkgroup {});
    serial /= opened * 2;
    parallel /= opened * 2;
    std::printf ("%s on %s: a block of 512 takes %.2f ms with parallel tracks and %.2f ms without (%.1f times as fast)\n", failures == 0 ? "no break" : "the sound BROKE", used.joinIntoString (" and ").toRawUTF8(), parallel, serial, serial / std::max (parallel, 1.0e-6));
    return failures == 0 ? 0 : 1;
}
