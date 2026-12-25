// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"
#include "TestPlugin.h"
#include <thread>
#include <future>
#include "UI/Arrange.h"
#include "UI/MainComponent.h"
#include "UI/TrackColours.h"
#include "UI/LampButton.h"
#include "UI/StepGrid.h"
#include "Analyze.h"
#include "Mcp.h"
#include <atomic>

// What the window's checks share: a window with no native dialog, a device that is not there, and the mouse.
using namespace olympus;
using namespace olympus::gui;

namespace test
{
inline void check (bool ok, const char* what) { check (ok, std::string (what)); }
inline void check (bool ok, const juce::String& what) { check (ok, what.toStdString()); }
}

inline std::vector<juce::String> gErrors, gAsked, gNotes;
inline std::vector<std::function<void()>> gClosers;   // the "closed" callbacks of the plugin windows the checks opened
inline bool gAnswer = false;                          // the answer the checks give to the questions (Discard / Open it / the save target)
inline juce::File gSaveTarget;                        // what the Save As chooser of a check returns (empty: cancelled)
inline bool gRecoverAnswer = false;                   // "Open it" when true
inline bool gReloadAnswer = false;                    // "Reload" when true
inline bool gReplaceAnswer = false;                   // "Replace" when true
inline std::vector<juce::String> gReplaceAsked;       // the questions askReplace got

// How far two colours are from each other: the sum of the differences of their channels.
inline int colourDistance (juce::Colour a, juce::Colour b)
{
    return std::abs (a.getRed() - b.getRed()) + std::abs (a.getGreen() - b.getGreen()) + std::abs (a.getBlue() - b.getBlue());
}

inline juce::File tempFolder()
{
    static auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("olympus-uicheck-" + juce::String (juce::Time::currentTimeMillis()));
    folder.createDirectory();
    return folder;
}

inline juce::File makeWav (const juce::String& name, int length = 24000)
{
    juce::AudioBuffer<float> b (2, length);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < length; ++i)
            b.setSample (ch, i, 0.4f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 330.0 * i / 48000.0));
    auto file = tempFolder().getChildFile (name);
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
    writer->writeFromAudioSampleBuffer (b, 0, length);
    return file;
}

// Each window's takes go to a folder of their own, so the files a check finds are the ones it made.
inline juce::File takesFolder()
{
    static int windows = 0;
    return tempFolder().getChildFile ("takes-" + juce::String (++windows));
}

// The window of the checks. Its plugins are filled before its monitor chain is read (Options::fillCatalog), as the app's scan does. The
// settings (and so monitor.xml) are the given file, else the folder's shared one.
inline std::unique_ptr<MainComponent> makeWindow (bool withPlugins = true, const juce::File& settings = {})
{
    MainComponent::Options options;
    options.audioDevice = false;
    options.scanPlugins = false;
    options.includeSystemPlugins = false;
    options.settingsFile = settings != juce::File() ? settings : tempFolder().getChildFile ("settings.xml");
    options.recordings = takesFolder();
    if (withPlugins)
        options.fillCatalog = [] (olympus::Catalog& catalog) { test::addTestPlugins (catalog); };
    auto w = std::make_unique<MainComponent> (options);
    w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
    w->arrange.headlessDialogs = true;   // no native AlertWindow: CI has no display
    w->reportError =[] (const juce::String& m) { gErrors.push_back (m); };
    w->makeEditorWindow = [] (const juce::String&, juce::AudioProcessorEditor* editor, std::function<void()> closed) -> std::unique_ptr<juce::Component>
    {
        gClosers.push_back (closed);
        struct Holder : juce::Component
        {
            explicit Holder (juce::AudioProcessorEditor* e) : ed (e)
            {
                addAndMakeVisible (ed.get());
                setSize (ed->getWidth(), ed->getHeight());
            }
            std::unique_ptr<juce::AudioProcessorEditor> ed;
        };
        return std::make_unique<Holder> (editor); // no native window under test
    };
    // the questions: Discard when gAnswer, else Cancel (the checks of the unsaved changes); the save chooser returns gSaveTarget
    w->askUnsaved = [] (const juce::String& message)
    {
        gAsked.push_back (message);
        return gAnswer ? MainComponent::Unsaved::discard : MainComponent::Unsaved::cancel;
    };
    w->chooseSaveFile = [] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done) { done (gSaveTarget); };
    w->chooseRenderOptions = [] (RenderOptions&) { return true; };   // the dialog is answered by the checks: the options as they are
    w->askRecover = [] (const juce::String&) { return gRecoverAnswer; };
    w->askReload = [] (const juce::String&) { return gReloadAnswer; };
    w->askReplace = [] (const juce::String& message) { gReplaceAsked.push_back (message); return gReplaceAnswer; };
    w->notify = [] (const juce::String& message) { gNotes.push_back (message); };
    w->reveal = [] (const juce::File&) {};
    return w;
}

// A running device the checks describe: four inputs (the tests record on the first and the second pair), the given rate and latencies.
inline MainComponent::DeviceState fakeDevice (double rate = 48000.0, int inLatency = 100, int outLatency = 50)
{
    MainComponent::DeviceState d;
    d.running = true;
    d.inputName = "Interface";
    d.outputName = "Headphones";
    d.rate = rate;
    d.bufferSize = 256;
    d.inputs = 4;
    d.outputs = 2;
    d.inputLatency = inLatency;
    d.outputLatency = outLatency;
    d.activeInputs.setRange (0, 4, true);
    return d;
}

// What the device does for `frames` frames, in odd block sizes: input 0 carries a 440 Hz sine at 0.5, inputs 2 and 3 the same tone at 0.25.
// `fed` counts the frames the device has run (the sine's phase). Returns the peak of the outputs.
inline float feedDevice (MainComponent& w, juce::int64& fed, double rate, int frames)
{
    constexpr int kSizes[] = { 100, 512, 37, 1100, 256, 999, 3, 2048, 777 };
    float peak = 0.0f;
    for (int block = 0; frames > 0; ++block)
    {
        const int n = juce::jmin (frames, kSizes[block % 9]);
        std::vector<std::vector<float>> in (4, std::vector<float> ((size_t) n, 0.0f));
        std::vector<std::vector<float>> out (2, std::vector<float> ((size_t) n, 0.0f));
        for (int i = 0; i < n; ++i)
        {
            const double phase = 2.0 * juce::MathConstants<double>::pi * 440.0 * (double) (fed + i) / rate;
            in[0][(size_t) i] = 0.5f * (float) std::sin (phase);
            in[2][(size_t) i] = 0.25f * (float) std::sin (phase);
            in[3][(size_t) i] = in[2][(size_t) i];
        }
        const float* inPtr[4] = { in[0].data(), in[1].data(), in[2].data(), in[3].data() };
        float* outPtr[2] = { out[0].data(), out[1].data() };
        w.io.deviceBlock (inPtr, 4, outPtr, 2, n);
        for (auto& channel : out)
            for (float v : channel)
                peak = juce::jmax (peak, std::abs (v));
        fed += n;
        frames -= n;
    }
    return peak;
}

// A window with a settings file of its own: the monitor chain the checks above leave in the shared folder would delay the playback.
inline std::unique_ptr<MainComponent> makeCleanWindow()
{
    const auto folder = takesFolder().getChildFile ("settings");
    folder.createDirectory();
    return makeWindow (true, folder.getChildFile ("settings.xml"));
}

// A click, and the message loop for the moment the button takes to act on it (JUCE answers triggerClick asynchronously).
inline void press (juce::Button& b)
{
    b.triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
}

inline bool noteMentions (MainComponent& w, const char* word, ui::Severity sev) { return ui::hasNote (w.notes(), word, sev); }

inline bool inside (const juce::Component& child, const juce::Component& parent)
{
    return parent.getLocalBounds().contains (child.getBounds());
}

// The peak the device gets from one pass of the playback, from its start: the monitor chain is in it when the chain is on.
inline float playPeak (MainComponent& w)
{
    w.seek (0);
    if (! w.isPlaying())
        w.togglePlay();
    juce::int64 fed = 0;
    return feedDevice (w, fed, 48000.0, 8000);
}

// A file of a constant level (both channels), so a ramp of the output reads against the level it plays.
inline juce::File makeDcWav (const juce::String& name, float level, int length)
{
    juce::AudioBuffer<float> b (2, length);
    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill (b.getWritePointer (ch), level, length);
    auto file = tempFolder().getChildFile (name);
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
    writer->writeFromAudioSampleBuffer (b, 0, length);
    return file;
}

// One device block of `frames` frames with silence on the inputs: the output the device gets from the transport (the callback's own code).
inline juce::AudioBuffer<float> deviceOut (MainComponent& w, int frames)
{
    std::vector<float> silence ((size_t) frames, 0.0f);
    const float* inPtr[1] = { silence.data() };
    juce::AudioBuffer<float> out (2, frames);
    out.clear();
    float* outPtr[2] = { out.getWritePointer (0), out.getWritePointer (1) };
    w.io.deviceBlock (inPtr, 1, outPtr, 2, frames);
    return out;
}

// What a file holds, byte for byte (an empty result when there is no file).
inline juce::MemoryBlock bytesOf (const juce::File& f)
{
    juce::MemoryBlock data;
    f.loadFileAsData (data);
    return data;
}

inline juce::ModifierKeys cmd() { return juce::ModifierKeys::commandModifier; }
inline juce::ModifierKeys cmdShift() { return juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier; }

// A device the checks hand to audioDeviceAboutToStart: the given rate and block size, four active inputs and two active outputs, with the
// test window's latencies. Nothing is opened or started: the callback only reads what the device says it is.
struct DummyAudioDevice : juce::AudioIODevice
{
    DummyAudioDevice (double r, int b) : juce::AudioIODevice ("Dummy", "Test"), rate (r), buf (b) {}
    juce::StringArray getOutputChannelNames() override { return { "Out L", "Out R" }; }
    juce::StringArray getInputChannelNames() override { return { "In 1", "In 2", "In 3", "In 4" }; }
    juce::Array<double> getAvailableSampleRates() override { return { rate }; }
    juce::Array<int> getAvailableBufferSizes() override { return { buf }; }
    int getDefaultBufferSize() override { return buf; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start (juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return true; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return buf; }
    double getCurrentSampleRate() override { return rate; }
    int getCurrentBitDepth() override { return 24; }
    juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger ch; ch.setRange (0, 2, true); return ch; }
    juce::BigInteger getActiveInputChannels() const override { juce::BigInteger ch; ch.setRange (0, 4, true); return ch; }
    int getOutputLatencyInSamples() override { return 50; }
    int getInputLatencyInSamples() override { return 100; }
    double rate;
    int buf;
};

// Every control of the window inside it, below the arrangement's top, and no two of them (or the position read-out) over each other.
inline void layoutCheck (MainComponent& w, const char* label)
{
    std::vector<juce::Component*> controls { &w.newButton, &w.openButton, &w.saveButton, &w.saveAsButton, &w.addTrackButton, &w.addMidiButton, &w.addBusButton, &w.importButton,
                                             &w.pluginsButton, &w.renderButton, &w.exportButton, &w.guideButton, &w.rewindButton, &w.playButton, &w.loopButton,
                                             &w.metronomeButton, &w.bpmField, &w.signatureBox, &w.snapButton, &w.gridBox, &w.undoButton, &w.redoButton,
                                             &w.zoomOutButton, &w.zoomInButton, &w.zoomFitButton, &w.mixerButton, &w.audioButton, &w.recordButton, &w.deviceLabel };
    bool ok = inside (w.arrange, w) && w.arrange.getBounds().getWidth() > 0;
    for (size_t i = 0; i < controls.size(); ++i)
    {
        ok = ok && inside (*controls[i], w) && controls[i]->getBottom() <= w.arrange.getY();
        ok = ok && ! controls[i]->getBounds().intersects (w.positionBox);
        for (size_t j = i + 1; j < controls.size(); ++j)
            ok = ok && ! controls[i]->getBounds().intersects (controls[j]->getBounds());
    }
    ok = ok && w.positionBox.getRight() <= w.getWidth() - 16 && w.positionBox.getY() >= 0;
    // the master section (row C, left of the device line): its controls and its meter inside the window, over no other control
    const std::vector<juce::Component*> master { &w.masterFader, &w.masterPeakLabel, &w.loudnessButton, &w.masterClipLamp, &w.masterFxButton,
                                                  &w.liveLoudnessLabel };
    for (size_t i = 0; i < master.size(); ++i)
    {
        auto* m = master[i];
        ok = ok && inside (*m, w) && m->getBottom() <= w.arrange.getY() && ! m->getBounds().intersects (w.deviceLabel.getBounds());
        for (size_t j = i + 1; j < master.size(); ++j)
            ok = ok && ! m->getBounds().intersects (master[j]->getBounds());
        for (auto* c : controls)
            ok = ok && ! m->getBounds().intersects (c->getBounds());
    }
    ok = ok && w.masterMeterArea().getRight() <= (float) w.deviceLabel.getX() && w.masterMeterArea().getBottom() <= (float) w.arrange.getY()
         && w.masterMeterArea().getY() >= 0.0f;
    test::check (ok, juce::String ("layout at ") + label + ": every control inside the window and above the arrangement, none over another");
}

// A one-second stereo WAV of a 330 Hz sine at `level` (its peak is `level`): a clip at a known level for the master's meter.
inline juce::File makeLevelWav (const juce::String& name, float level, int length = 48000)
{
    juce::AudioBuffer<float> b (2, length);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < length; ++i)
            b.setSample (ch, i, level * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 330.0 * i / 48000.0));
    auto file = tempFolder().getChildFile (name);
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
    writer->writeFromAudioSampleBuffer (b, 0, length);
    return file;
}

// One block of playback through the transport's own path (renderAudioBlock, the code the device's callback runs), then the master's meter
// read at `ms`. The transport must be playing for the block to carry sound.
inline void masterBlock (MainComponent& w, double ms, int frames = 4800)
{
    juce::AudioBuffer<float> block (2, frames);
    block.clear();
    w.renderAudioBlock (block);
    w.updateMaster (ms);
}

// The component's own mouse event, at a point of its own coordinates.
inline juce::MouseEvent mouseAtComp (juce::Component& comp, juce::Point<int> p, juce::ModifierKeys mods = {})
{
    const auto now = juce::Time::getCurrentTime();
    return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), p.toFloat(), mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                             &comp, &comp, now, p.toFloat(), now, 1, false);
}

// The arrangement's own mouse event, at a point of its own coordinates.
inline juce::MouseEvent mouseAt (ArrangeView& view, juce::Point<int> p)
{
    return mouseAtComp (view, p);
}
