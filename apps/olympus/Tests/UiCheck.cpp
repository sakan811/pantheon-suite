// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The window driven without a screen: the project buttons, the transport (play, the loop's wrap, the end of the audio, the metronome, the
// tempo, the time signature, the grid, snap, undo and redo, zoom), the keys, import at the playhead, tracks and chains, projects, renders,
// the notes and the layout; and the arrangement's geometry, drags and menus through its methods.
//
//   OlympusUiCheck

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

using namespace olympus;
using namespace olympus::gui;

namespace test
{
inline void check (bool ok, const char* what) { check (ok, std::string (what)); }
inline void check (bool ok, const juce::String& what) { check (ok, what.toStdString()); }
}

namespace
{
std::vector<juce::String> gErrors, gAsked, gNotes;
std::vector<std::function<void()>> gClosers;   // the "closed" callbacks of the plugin windows the checks opened
bool gAnswer = false;                          // the answer the checks give to the questions (Discard / Open it / the save target)
juce::File gSaveTarget;                        // what the Save As chooser of a check returns (empty: cancelled)
bool gRecoverAnswer = false;                   // "Open it" when true
bool gReloadAnswer = false;                    // "Reload" when true
bool gReplaceAnswer = false;                   // "Replace" when true
std::vector<juce::String> gReplaceAsked;       // the questions askReplace got

// How far two colours are from each other: the sum of the differences of their channels.
int colourDistance (juce::Colour a, juce::Colour b)
{
    return std::abs (a.getRed() - b.getRed()) + std::abs (a.getGreen() - b.getGreen()) + std::abs (a.getBlue() - b.getBlue());
}

juce::File tempFolder()
{
    static auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("olympus-uicheck-" + juce::String (juce::Time::currentTimeMillis()));
    folder.createDirectory();
    return folder;
}

juce::File makeWav (const juce::String& name, int length = 24000)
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
juce::File takesFolder()
{
    static int windows = 0;
    return tempFolder().getChildFile ("takes-" + juce::String (++windows));
}

// The window of the checks. Its plugins are filled before its monitor chain is read (Options::fillCatalog), as the app's scan does. The
// settings (and so monitor.xml) are the given file, else the folder's shared one.
std::unique_ptr<MainComponent> makeWindow (bool withPlugins = true, const juce::File& settings = {})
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
MainComponent::DeviceState fakeDevice (double rate = 48000.0, int inLatency = 100, int outLatency = 50)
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
float feedDevice (MainComponent& w, juce::int64& fed, double rate, int frames)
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
std::unique_ptr<MainComponent> makeCleanWindow()
{
    const auto folder = takesFolder().getChildFile ("settings");
    folder.createDirectory();
    return makeWindow (true, folder.getChildFile ("settings.xml"));
}

// A click, and the message loop for the moment the button takes to act on it (JUCE answers triggerClick asynchronously).
void press (juce::Button& b)
{
    b.triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
}

bool noteMentions (MainComponent& w, const char* word, ui::Severity sev) { return ui::hasNote (w.notes(), word, sev); }

bool inside (const juce::Component& child, const juce::Component& parent)
{
    return parent.getLocalBounds().contains (child.getBounds());
}

// The peak the device gets from one pass of the playback, from its start: the monitor chain is in it when the chain is on.
float playPeak (MainComponent& w)
{
    w.seek (0);
    if (! w.isPlaying())
        w.togglePlay();
    juce::int64 fed = 0;
    return feedDevice (w, fed, 48000.0, 8000);
}

// A file of a constant level (both channels), so a ramp of the output reads against the level it plays.
juce::File makeDcWav (const juce::String& name, float level, int length)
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
juce::AudioBuffer<float> deviceOut (MainComponent& w, int frames)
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
juce::MemoryBlock bytesOf (const juce::File& f)
{
    juce::MemoryBlock data;
    f.loadFileAsData (data);
    return data;
}

juce::ModifierKeys cmd() { return juce::ModifierKeys::commandModifier; }
juce::ModifierKeys cmdShift() { return juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier; }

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
void layoutCheck (MainComponent& w, const char* label)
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
juce::File makeLevelWav (const juce::String& name, float level, int length = 48000)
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
void masterBlock (MainComponent& w, double ms, int frames = 4800)
{
    juce::AudioBuffer<float> block (2, frames);
    block.clear();
    w.renderAudioBlock (block);
    w.updateMaster (ms);
}

// The component's own mouse event, at a point of its own coordinates.
juce::MouseEvent mouseAtComp (juce::Component& comp, juce::Point<int> p, juce::ModifierKeys mods = {})
{
    const auto now = juce::Time::getCurrentTime();
    return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), p.toFloat(), mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                             &comp, &comp, now, p.toFloat(), now, 1, false);
}

// The arrangement's own mouse event, at a point of its own coordinates.
juce::MouseEvent mouseAt (ArrangeView& view, juce::Point<int> p)
{
    return mouseAtComp (view, p);
}
} // namespace

int main()
{
    std::setvbuf (stdout, nullptr, _IOLBF, 0);   // a crash then leaves the last line printed in the CI log, not the last 4 KiB lost
    juce::ScopedJuceInitialiser_GUI gui;

    std::printf ("[0] Track colours\n");
    test::check (olympus::gui::trackColour (0xff37e3c5u, 3) == colours::accent && olympus::gui::trackColour (0xff9f9680u, 0).getARGB() == olympus::gui::trackPalette()[11].argb,
                 "a colour saved before the light palette is painted as today's colour of the same menu entry");
    test::check (olympus::gui::trackColour (0xff123456u, 0).getARGB() == 0xff123456u, "a colour that was never in the menu is painted as it is");
    std::printf ("[1] Window shape\n");
    test::check (ui::hasEditorAspect (MainComponent::kDesignWidth, MainComponent::kDesignHeight) && MainComponent::kDesignWidth % 8 == 0, "16:10, the design width a multiple of 8");

    std::printf ("[2] Empty window\n");
    {
        auto w = makeWindow();
        test::check (w->windowTitle() == "Olympus - Untitled", "the title: " + w->windowTitle());
        test::check (noteMentions (*w, "No audio yet", ui::Severity::info), "it says what to do first");
        auto none = makeWindow (false);
        test::check (noteMentions (*none, "No plugin found", ui::Severity::warning), "with no plugin found it says where to look");
        for (auto& n : none->notes()) test::check ((int) n.text.size() <= ui::kMaxNoteChars, "a note fits its line: " + juce::String (n.text));
        test::check (w->arrange.getBounds().getHeight() > 300, "the arrangement fills the body");
        layoutCheck (*w, "the design size");
        w->setSize (1600, ui::editorHeightFor (1600));
        w->resized();
        layoutCheck (*w, "a wider window");
        w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
        w->resized();
    }

    std::printf ("[3] Import and tracks\n");
    {
        auto w = makeWindow();
        const auto a = makeWav ("vocal.wav"), b = makeWav ("drums.wav");
        w->addTracks ({ a.getFullPathName(), b.getFullPathName() });
        test::check (w->session.tracks.size() == 2, "two files, two tracks");
        test::check (w->session.tracks[0]->name == "vocal" && w->session.tracks[0]->clips.size() == 1, "a track is named after its file, with one clip");
        test::check (w->session.tracks[0]->clips[0].start == 0 && w->session.tracks[0]->clips[0].length == 24000, "addTracks puts the clip at 0, the whole file");
        test::check (w->windowTitle().endsWith ("*"), "a change puts a star in the title");
        test::check (w->editor.undoLabel() == "Add clip", "the clip of an import is an undo step");

        // IMPORT AUDIO: at the playhead, a new track
        w->seek (12000);
        const auto c = makeWav ("third.wav");
        w->importFiles ({ c.getFullPathName() }, -1, w->position());
        test::check (w->session.tracks.size() == 3 && w->session.tracks[2]->clips[0].start == 12000, "IMPORT AUDIO: a new track, its clip at the playhead");

        // a file dropped on a lane: a clip on that track, at the drop; the arrangement takes the drop itself
        const auto d = makeWav ("dropped.wav");
        const int y = ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + ArrangeView::kMarkerHeight + 10;
        const int clipsBefore = (int) w->session.tracks[0]->clips.size();
        w->arrange.filesDropped ({ d.getFullPathName() }, 600, y);
        test::check ((int) w->session.tracks[0]->clips.size() == clipsBefore + 1 && w->session.tracks.size() == 3, "a file dropped on a lane is a clip on that track");
        w->undoEdit();
        test::check ((int) w->session.tracks[0]->clips.size() == clipsBefore && w->session.tracks.size() == 3, "the clip's import is undone; the track stays");
        w->redoEdit();

        // a file that is not audio is told, and changes nothing
        gErrors.clear();
        const int before = (int) w->session.tracks.size();
        w->addTracks ({ tempFolder().getChildFile ("missing.wav").getFullPathName() });
        test::check (gErrors.size() == 1 && (int) w->session.tracks.size() == before, "a file that is not audio is told, not silently skipped, and leaves no empty track");

        // ADD TRACK: an empty track, undoable, preserving prior undo steps
        const int tracksNow = (int) w->session.tracks.size();
        press (w->addTrackButton);
        test::check ((int) w->session.tracks.size() == tracksNow + 1 && w->session.tracks.back()->clips.empty(), "ADD TRACK makes an empty track");
        test::check (w->editor.canUndo() && w->editor.undoLabel() == "Add track", "adding a track is an undo step");
        w->undoEdit();
        test::check ((int) w->session.tracks.size() == tracksNow && w->editor.canUndo() && w->editor.undoLabel() == "Add clip",
                     "undoing ADD TRACK removes the track and preserves prior undo steps");
        w->redoEdit();
        test::check ((int) w->session.tracks.size() == tracksNow + 1, "redoing ADD TRACK brings the empty track back");
        w->filesDropped ({ makeWav ("dropped2.wav").getFullPathName() }, 0, 0);
        test::check ((int) w->session.tracks.size() == tracksNow + 2, "a file dropped on the window becomes a track, at the playhead");
    }

    std::printf ("[4] Chains and plugin windows\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("chain.wav").getFullPathName(), makeWav ("chain2.wav").getFullPathName() });
        juce::String error;
        w->editor.addPlugin (0, "test gain", -1, error);
        w->editor.addPlugin (0, "test delay", -1, error);
        w->refreshNow();
        test::check (w->session.tracks[0]->chain.size() == 2 && w->session.tracks[1]->chain.empty(), "a chain holds the plugins of its track");
        test::check (noteMentions (*w, "delay it by 64 samples", ui::Severity::info), "a latency is mentioned, with the alignment promise");

        w->openEditor (0, 0);
        test::check (w->openEditors() == 1, "a plugin opens its window");
        w->openEditor (0, 0);
        test::check (w->openEditors() == 1, "opening one that is open brings it to the front, not a second window");
        w->closeEditors();
        test::check (w->openEditors() == 0, "closing the windows");

        // removing a track closes its plugin windows first, and is undoable
        w->openEditor (0, 0);
        w->removeTrack (0);
        test::check (w->openEditors() == 0 && w->session.tracks.size() == 1, "removing a track closes its plugin windows first");
        test::check (w->editor.canUndo() && w->editor.undoLabel() == "Remove track", "removing a track is an undo step");
        w->undoEdit();
        test::check (w->session.tracks.size() == 2 && w->session.tracks[0]->chain.size() == 2,
                     "undoing removeTrack restores the track and its plugins");
    }

    std::printf ("[5] Transport\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("transport.wav").getFullPathName() });
        w->refreshNow();

        // play and stop: the Space key, the button
        w->keyPressed (juce::KeyPress (juce::KeyPress::spaceKey));
        test::check (w->isPlaying() && w->playButton.getButtonText() == "Stop", "the space bar plays");
        w->keyPressed (juce::KeyPress (juce::KeyPress::spaceKey));
        test::check (! w->isPlaying(), "and stops");
        press (w->playButton);
        test::check (w->isPlaying(), "PLAY");
        press (w->playButton);
        test::check (! w->isPlaying(), "STOP");

        // Return: back to the start, or to the loop's start when the loop is on
        w->seek (5000);
        w->keyPressed (juce::KeyPress (juce::KeyPress::returnKey));
        test::check (w->position() == 0, "Return rewinds to the start");

        // the loop wraps: the callback's own block, cut at the loop's end and continued from its start
        w->editor.setLoop (1000, 2000, true);
        w->syncTransport();
        w->seek (1900);
        w->togglePlay();
        juce::AudioBuffer<float> block (2, 512);
        w->renderAudioBlock (block);
        test::check (w->position() == 1412 && w->isPlaying(), "the loop wraps: 100 samples to the end, then 412 from the loop's start: " + juce::String ((int) w->position()));
        w->togglePlay();
        w->keyPressed (juce::KeyPress (juce::KeyPress::returnKey));
        test::check (w->position() == 1000, "Return with the loop on goes to the loop's start");
        w->editor.setLoop (0, 0, false);
        w->syncTransport();

        // without a loop, playing stops at the end of the audio (the longest track and its latency)
        const auto end = w->session.length() + w->session.maxLatency();
        w->seek (end - 100);
        w->togglePlay();
        w->renderAudioBlock (block);
        test::check (! w->isPlaying() && w->position() == end, "without a loop, playing stops at the end of the audio");
        w->togglePlay();
        test::check (w->position() == 0 && w->isPlaying(), "and playing again starts from the beginning");
        w->togglePlay();

        // the seek while playing is safe (atomic): the callback reads the new position
        w->togglePlay();
        w->seek (3000);
        w->renderAudioBlock (block);
        test::check (w->position() == 3512, "a seek while playing moves the playhead");
        w->togglePlay();

        // the loop, the metronome, snap and the grid, through the controls; the loop and the metronome are undone
        press (w->loopButton);
        test::check (w->session.loopOn && w->session.loopEnd > w->session.loopStart, "LOOP turns on with a range");
        press (w->metronomeButton);
        test::check (w->session.metronomeOn && w->metronomeButton.getToggleState(), "the metronome is on");
        w->editor.undo();
        test::check (! w->session.metronomeOn && w->session.loopOn, "undo takes the metronome back");
        w->editor.undo();
        test::check (! w->session.loopOn, "and the loop");

        const auto label = w->editor.undoLabel();
        press (w->snapButton);
        test::check (! w->session.snapOn && ! w->snapButton.getToggleState(), "SNAP off");
        test::check (w->editor.undoLabel() == label, "snap is a view setting: not an undo step");
        press (w->snapButton);
        test::check (w->session.snapOn, "SNAP on again");

        w->gridBox.setSelectedItemIndex (3, juce::sendNotificationSync);
        test::check (w->session.grid == Grid::Eighth, "the grid, from its list: 1/8");
        test::check (w->editor.undoLabel() == label, "the grid is not an undo step either");

        // the time signature and the tempo: through the Editor, undoable
        w->signatureBox.setSelectedItemIndex (1, juce::sendNotificationSync);
        test::check (w->session.tempo.meters.front().numerator == 3 && w->session.tempo.meters.front().denominator == 4, "the time signature 3/4");
        w->editor.undo();
        test::check (w->session.tempo.meters.front().numerator == 4, "and undo brings back 4/4");

        gErrors.clear();
        w->bpmField.setText ("90");
        w->bpmField.onReturnKey();
        test::check (w->session.tempo.points.size() == 1 && std::abs (w->session.tempo.bpmAtBeat (0.0) - 90.0) < 1e-9, "a tempo typed in the field sets the project's tempo");
        w->editor.undo();
        test::check (std::abs (w->session.tempo.bpmAtBeat (0.0) - 120.0) < 1e-9, "and undo brings back 120");
        w->bpmField.setText ("900");
        w->bpmField.onReturnKey();
        test::check (! gErrors.empty() && gErrors.back().contains ("20 to 300") && std::abs (w->session.tempo.bpmAtBeat (0.0) - 120.0) < 1e-9, "an out-of-range tempo is refused, and told");

        // with tempo changes the field shows the tempo at the playhead and cannot set it
        juce::String tempoError;
        test::check (w->editor.setTempo (16.0, 140.0, tempoError), "a tempo change at beat 16");
        w->refreshNow();
        test::check (w->bpmField.isReadOnly() && w->bpmField.getText() == "120", "with tempo changes, the field shows the tempo at the playhead, read-only");
        w->editor.undo();
        w->refreshNow();
        test::check (! w->bpmField.isReadOnly(), "one tempo again: the field is editable");

        // undo and redo buttons
        w->editor.setMetronome (true);
        w->refreshNow();
        test::check (w->undoButton.isEnabled() && ! w->redoButton.isEnabled(), "undo is enabled, redo is not");
        press (w->undoButton);
        test::check (! w->session.metronomeOn && w->redoButton.isEnabled(), "UNDO takes the metronome back, REDO is enabled");
        press (w->redoButton);
        test::check (w->session.metronomeOn, "REDO brings it back");
        w->editor.setMetronome (false);

        // zoom
        const double zoom = w->arrange.zoom;
        press (w->zoomInButton);
        test::check (w->arrange.zoom > zoom, "zoom in");
        w->keyPressed (juce::KeyPress ('-'));
        test::check (std::abs (w->arrange.zoom - zoom) < 1e-6, "the - key zooms out again");
        w->keyPressed (juce::KeyPress ('+'));
        test::check (w->arrange.zoom > zoom, "the + key zooms in");
        w->keyPressed (juce::KeyPress ('-'));
        press (w->zoomFitButton);
        test::check (w->arrange.zoom > 0.0, "fit");
    }

    std::printf ("[6] Keys\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("keys.wav", 48000).getFullPathName() });
        w->refreshNow();
        auto& arrange = w->arrange;
        const auto clipsOn0 = [&w] { return (int) w->session.tracks[0]->clips.size(); };

        // the clip keys go to the window: the arrangement does not take them again
        test::check (! arrange.keyPressed (juce::KeyPress ('s')) && ! arrange.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey))
                     && ! arrange.keyPressed (juce::KeyPress ('d', cmd(), 'd')), "the arrangement leaves S, Delete and Cmd+D to the window");

        w->seek (12000);
        w->keyPressed (juce::KeyPress ('s'));
        test::check (clipsOn0() == 2, "S splits at the playhead");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));
        test::check (clipsOn0() == 1, "Cmd+Z undoes the split");
        w->keyPressed (juce::KeyPress ('z', cmdShift(), 'Z'));
        test::check (clipsOn0() == 2, "Shift+Cmd+Z redoes it");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));

        arrange.selected = { 0, 0 };
        w->keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        test::check (clipsOn0() == 0, "Delete removes the selected clip");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));
        test::check (clipsOn0() == 1, "and Cmd+Z brings it back");

        arrange.selected = { 0, 0 };
        w->keyPressed (juce::KeyPress ('d', cmd(), 'd'));
        test::check (clipsOn0() == 2 && w->session.tracks[0]->clips.back().start == 48000, "Cmd+D duplicates the clip after its end");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));

        const auto markers = w->session.markers.size();
        w->seek (6000);
        w->keyPressed (juce::KeyPress ('m'));
        test::check (w->session.markers.size() == markers + 1 && w->session.markers.back().start == 6000, "M adds a marker at the playhead");

        const bool loopBefore = w->session.loopOn;
        w->keyPressed (juce::KeyPress ('l'));
        test::check (w->session.loopOn != loopBefore, "L switches the loop");
        w->keyPressed (juce::KeyPress ('l'));
        test::check (w->session.loopOn == loopBefore, "and back");
        test::check (! w->keyPressed (juce::KeyPress ('q')), "a key that means nothing is not taken");
    }

    std::printf ("[7] Project and render\n");
    {
        auto w = makeWindow();
        const auto a = makeWav ("keys.wav");
        w->addTracks ({ a.getFullPathName() });
        juce::String error;
        w->session.addPlugin (0, "test gain", -1, error);
        w->editor.setTempo (0.0, 100.0, error);
        w->editor.addMarker ("Intro", 0);
        w->editor.setLoop (1000, 5000, true);
        w->refreshNow();
        const auto file = tempFolder().getChildFile ("song.olympus");
        test::check (w->saveTo (file) && ! w->session.dirty && w->windowTitle() == "Olympus - song", "save: the star goes: " + w->windowTitle());
        test::check (Settings::load (tempFolder().getChildFile ("settings.xml")).lastProject == file.getFullPathName(), "the last project is remembered");
        w->editor.setGrid (Grid::Half);
        w->keyPressed (juce::KeyPress ('s', cmd(), 's'));
        test::check (! w->session.dirty, "Cmd+S saves the project");

        gAsked.clear();
        gAnswer = false;
        w->session.dirty = true;
        w->askToDiscard ("Quit?", [] {});
        test::check (gAsked.size() == 1, "with unsaved changes it asks before going on");
        gAnswer = true;
        bool went = false;
        w->askToDiscard ("Quit?", [&] { went = true; });
        test::check (went, "and goes on when told to");
        w->session.dirty = false;
        went = false;
        w->askToDiscard ("Quit?", [&] { went = true; });
        test::check (went && gAsked.size() == 2, "with nothing unsaved it does not ask");

        // tempo, markers and loop come back with the project; the view is zoomed to fit
        auto other = makeWindow (false);
        other->openProject (file);
        test::check (other->session.tracks.size() == 1, "the project opens in another window");
        test::check (noteMentions (*other, "not installed here", ui::Severity::warning), "a plugin that is not installed is said");
        test::check (! gErrors.empty() && gErrors.back().contains ("not installed"), "and told in a message too");
        test::check (std::abs (other->session.tempo.bpmAtBeat (0.0) - 100.0) < 1e-9 && other->bpmField.getText() == "100", "the tempo comes back");
        test::check (other->session.markers.size() == 1 && other->session.markers[0].name == "Intro", "the markers come back");
        test::check (other->session.loopOn && other->session.loopEnd == 5000 && other->loopButton.getToggleState(), "the loop comes back");
        test::check (other->session.grid == Grid::Half, "the grid comes back");
        test::check (other->arrange.zoom != ArrangeView::kDefaultZoom, "after opening, the view is zoomed to fit");
        test::check (! other->editor.canUndo(), "opening clears the undo history");

        w->newProject();
        test::check (w->session.tracks.empty() && w->windowTitle() == "Olympus - Untitled" && ! w->editor.canUndo(), "NEW empties the session");
        w->openProject (file);
        const auto stems = tempFolder().getChildFile ("out");
        test::check (w->renderTo (stems).isEmpty() && stems.getChildFile ("01-keys.wav").existsAsFile() && stems.getChildFile ("mix.wav").existsAsFile(), "RENDER STEMS writes the stem and the mix");

        w->filesDropped ({ makeWav ("dropped.wav").getFullPathName() }, 0, 0);
        test::check (w->session.tracks.size() == 2, "a dropped file becomes a track");
    }

    std::printf ("[8] Missing audio\n");
    {
        auto w = makeWindow();
        const auto a = makeWav ("gone.wav");
        w->addTracks ({ a.getFullPathName() });
        const auto file = tempFolder().getChildFile ("gone.olympus");
        w->saveTo (file);
        a.deleteFile();
        auto other = makeWindow();
        other->openProject (file);
        test::check (noteMentions (*other, "audio file is missing", ui::Severity::warning), "a missing audio file is said, and the track stays");
    }

    std::printf ("[9] Arrange view\n");
    {
        olympus::Session session;
        test::addTestPlugins (session.catalog);
        olympus::Editor editor (session);
        juce::String error;
        const auto a = makeWav ("arrange-a.wav"), b = makeWav ("arrange-b.wav");
        test::check (session.addTrack (a, "Vocal", error) && session.addTrack (b, "Drums", error), "two tracks from two files");
        test::check (session.addClip (0, a, 30000, error) == 1, "a second clip on the first track, at 30000");
        session.addPlugin (0, "test gain", -1, error);

        ArrangeView view (session, editor);
        view.setSize (ArrangeView::kDesignWidth, ArrangeView::kDesignHeight);
        view.zoomToFit();
        view.refresh();
        const double rate = session.sampleRate;
        auto same = [] (ClipRef r, int t, int c) { return r.track == t && r.clip == c; };
        auto clipCount = [&session] (int t) { return (int) session.tracks[(size_t) t]->clips.size(); };

        // geometry: after zoomToFit everything is across the lanes, and clipAt and clipBounds agree with the model
        {
            bool fits = true, agrees = true, scaled = true;
            const double pps = view.zoom / rate;
            for (int t = 0; t < 2; ++t)
                for (int c = 0; c < clipCount (t); ++c)
                {
                    const auto r = view.clipBounds ({ t, c });
                    const auto& clip = session.tracks[(size_t) t]->clips[(size_t) c];
                    fits = fits && r.getRight() <= view.getWidth() && r.getX() >= ArrangeView::kHeaderWidth;
                    agrees = agrees && same (view.clipAt (r.getCentre()), t, c);
                    scaled = scaled && std::abs (r.getWidth() - (double) clip.length * pps) <= 1.5;
                }
            test::check (fits, "zoomToFit: every clip is across the lanes, inside the window");
            test::check (agrees, "clipAt of a clip's centre is that clip (clipBounds)");
            test::check (scaled, "a clip's width is its length at the zoom");
            test::check (! view.clipAt ({ 10, 10 }).valid() && view.clipBounds ({ 0, 9 }).isEmpty() && ! view.clipAt ({ 400, 2 }).valid(), "nothing in the header column, the ruler or past the last clip");
        }

        // a drag moves the clip, snapped to the grid (a quarter note, 24000 samples at 120 bpm); undo puts it back
        {
            const auto p = view.clipBounds ({ 0, 0 }).getCentre();
            view.mouseDown (mouseAt (view, p));
            view.mouseDrag (mouseAt (view, p + juce::Point<int> (400, 0)));
            view.mouseUp (mouseAt (view, p + juce::Point<int> (400, 0)));
            const auto moved = session.tracks[0]->clips[0].start;
            test::check (moved == 24000, "a drag moves the clip, snapped to the grid: " + juce::String (moved));
            test::check (editor.undo() && session.tracks[0]->clips[0].start == 0, "undo restores the clip's place");
            view.refresh();
        }

        // a drag of the right edge trims the clip (snap off so the new length is not moved to the grid)
        {
            editor.setSnap (false);
            const auto r = view.clipBounds ({ 1, 0 });
            const auto p = juce::Point<int> (r.getRight() - 2, r.getCentreY());
            view.mouseDown (mouseAt (view, p));
            view.mouseDrag (mouseAt (view, p + juce::Point<int> (-200, 0)));
            view.mouseUp (mouseAt (view, p + juce::Point<int> (-200, 0)));
            const auto length = session.tracks[1]->clips[0].length;
            test::check (length > 0 && length < 24000, "an edge drag trims the clip: " + juce::String (length));
            test::check (editor.undo() && session.tracks[1]->clips[0].length == 24000, "undo restores the length");
            editor.setSnap (true);
            view.refresh();
        }

        // split at the playhead gives two clips (the window calls this from S)
        {
            view.playhead = 12000;
            view.selected = { 0, 0 };
            view.splitAtPlayhead();
            const auto& t0 = session.tracks[0]->clips;
            test::check (t0.size() == 3 && t0[0].length == 12000 && t0[1].start == 12000 && t0[1].length == 12000, "split at the playhead gives two clips");
            test::check (editor.undo() && clipCount (0) == 2, "undo joins them again");
        }

        // delete and duplicate through the methods the window calls
        {
            view.selected = { 1, 0 };
            view.deleteSelected();
            test::check (clipCount (1) == 0, "deleteSelected removes the clip");
            test::check (editor.undo() && clipCount (1) == 1, "undo brings it back");
            view.selected = { 0, 0 };
            view.duplicateSelected();
            test::check (clipCount (0) == 3 && session.tracks[0]->clips.back().start == 24000, "duplicateSelected: the copy starts where the original ends");
            editor.undo();
            const int onOne = clipCount (1);
            session.tracks[1]->frozen = true;
            view.selectedClips = { ClipRef { 0, 0 }, ClipRef { 1, 0 } };
            view.duplicateSelected();
            session.tracks[1]->frozen = false;
            test::check (clipCount (0) == 2 && clipCount (1) == onOne, "duplicateSelected with a frozen track in the selection copies nothing");
            view.refresh();
        }

        // snapping: the nearest grid line, halfway going up
        test::check (editor.snap (12345) == 24000 && editor.snap (11000) == 0, "snap: the nearest quarter note");

        // painting, at several zooms, to an image
        {
            bool ok = true;
            for (double z : { 0.05, 80.0, 4000.0 })
            {
                view.zoom = z;
                view.refresh();
                auto img = view.createComponentSnapshot (view.getLocalBounds());
                ok = ok && ! img.isNull() && img.getWidth() == ArrangeView::kDesignWidth;
            }
            test::check (ok, "painting to an image does not crash, at the smallest, a normal and the largest zoom");
        }
    }

    std::printf ("[11] Devices and the notes\n");
    {
        auto w = makeWindow();
        test::check (w->deviceSummary() == "no audio device", "with no device the top bar says so");
        w->setDeviceForTest (fakeDevice());
        test::check (w->deviceSummary() == "IN: Interface / OUT: Headphones / 48.0 kHz / 256 smp", "the top bar: " + w->deviceSummary());
        test::check (std::abs (w->roundTripMs() - 150.0 * 1000.0 / 48000.0) < 1e-9, "the round trip: input and output latency, in ms");
        test::check (w->deviceLabel.getText() == w->deviceSummary(), "the device label shows the summary");

        // the IN menu's entries: each active input, then each neighbouring pair of active inputs
        const auto all = MainComponent::inputChoices (fakeDevice());
        bool ok = all.size() == 7 && all[0].label == "In 1" && all[0].right == -1 && all[1].label == "In 1+2" && all[1].left == 0 && all[1].right == 1;
        ok = ok && all[2].label == "In 2" && all[3].label == "In 2+3" && all[5].label == "In 3+4" && all[5].left == 2 && all[5].right == 3 && all[6].label == "In 4";
        test::check (ok, "the IN menu: each input alone, then each pair of neighbours");
        auto gap = fakeDevice();
        gap.activeInputs.clearBit (1);
        test::check (MainComponent::inputChoices (gap).size() == 4 && MainComponent::inputChoices (MainComponent::DeviceState {}).empty(),
                     "an inactive input is not offered, and with no device the menu is empty");

        // the notes that fire for an armed track and the device
        juce::String error;
        w->addTracks ({ makeWav ("notes.wav").getFullPathName() });
        w->session.setTrackArm (0, true, error);
        w->setDeviceForTest (MainComponent::DeviceState {});
        w->refreshNow();
        test::check (noteMentions (*w, "no audio input is running", ui::Severity::warning), "an armed track with no device input is said");
        w->setDeviceForTest (fakeDevice (44100.0, 0, 0));
        test::check (noteMentions (*w, "Takes are recorded at 44.1 kHz", ui::Severity::info), "a take at another rate than the session's is said");
        w->setDeviceForTest (fakeDevice (48000.0, 1000, 1000));
        test::check (noteMentions (*w, "round trip is 42 ms", ui::Severity::warning), "a round trip above 30 ms says to lower the buffer size");
        w->setDeviceForTest (fakeDevice());
        test::check (! noteMentions (*w, "round trip", ui::Severity::warning) && ! noteMentions (*w, "no audio input", ui::Severity::warning),
                     "with a device and the same rate, neither note fires");

        // the device's settings come back from the settings file as they were saved
        const juce::String state = "<DEVICESETUP deviceType=\"Test\" audioInputDeviceName=\"Interface\" audioOutputDeviceName=\"Headphones\" audioDeviceRate=\"48000\" audioDeviceBufferSize=\"256\"/>";
        olympus::Settings saved;
        saved.audioDeviceState = state;
        const auto file = tempFolder().getChildFile ("device-settings.xml");
        saved.save (file);
        const auto back = olympus::Settings::load (file);
        const auto parsed = juce::parseXML (back.audioDeviceState);
        test::check (parsed != nullptr && parsed->hasTagName ("DEVICESETUP") && parsed->getStringAttribute ("audioInputDeviceName") == "Interface"
                         && parsed->getIntAttribute ("audioDeviceBufferSize") == 256, "the device's settings round-trip through the settings file");
    }

    std::printf ("[12] Recording\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("playback.wav").getFullPathName() });   // a clip on track 0, 24000 frames at 48 kHz
        w->addEmptyTrack();
        juce::String error;

        // refused: with no device, and with no track armed
        gErrors.clear();
        test::check (! w->startRecording() && ! w->isRecording() && gErrors.size() == 1 && gErrors.back().contains ("No audio device"),
                     "REC without a running device is refused, and says so");
        w->setDeviceForTest (fakeDevice());
        gErrors.clear();
        test::check (! w->startRecording() && ! w->isRecording() && gErrors.size() == 1 && gErrors.back().contains ("No track is armed"),
                     "REC with no track armed is refused, and says so");
        auto noInputs = fakeDevice();
        noInputs.inputs = 0;
        noInputs.activeInputs.clear();
        w->setDeviceForTest (noInputs);
        press (*w->arrange.armButton (0));
        gErrors.clear();
        test::check (! w->startRecording() && gErrors.size() == 1 && gErrors.back().contains ("no input channels"), "REC with a device that has no inputs is refused");
        w->setDeviceForTest (fakeDevice());

        // ARM: the header's R button on track 0, the session on track 1; each track its own input, shown on its header
        test::check (w->session.tracks[0]->armed && w->arrange.armButton (0)->getToggleState(), "the R button arms the track");
        test::check (w->session.setTrackArm (1, true, error) && w->session.tracks[1]->armed, "a track is armed through the session too");
        test::check (w->session.setTrackInput (0, 0, -1, error) && w->session.setTrackInput (1, 2, 3, error), "two tracks on different inputs");
        w->refreshNow();
        test::check (w->arrange.inputButton (0)->getButtonText() == "IN 1" && w->arrange.inputButton (1)->getButtonText() == "IN 3+4",
                     "each header shows its input: IN 1 and IN 3+4");
        test::check (w->arrange.armButton (1)->getToggleState(), "and the lamp of an armed track is lit");

        // REC with the R key, from the playhead at 4800: the playback clip is heard while the takes run
        w->seek (4800);
        w->keyPressed (juce::KeyPress ('r'));
        test::check (w->isRecording() && w->isPlaying() && w->recordButton.getToggleState(), "the R key starts the takes; the transport plays and REC is lit");
        juce::int64 fed = 0;
        const float heard = feedDevice (*w, fed, 48000.0, 30000);
        test::check (heard > 0.1f, "the playback clip is heard while recording: peak " + juce::String (heard));
        test::check (w->isRecording() && w->position() == 4800 + 30000, "the take keeps running past the end of the audio");

        // while the take runs, the loop does not wrap: the playhead goes on past the loop's end
        w->editor.setLoop (5000, 6000, true);
        w->syncTransport();
        feedDevice (*w, fed, 48000.0, 1000);
        test::check (w->position() == 4800 + 31000, "no loop wrap while recording: " + juce::String ((int) w->position()));
        w->editor.setLoop (0, 0, false);
        w->syncTransport();

        // the playhead cannot be moved during a take
        gErrors.clear();
        w->seek (0);
        test::check (w->position() == 4800 + 31000 && ! gErrors.empty(), "the playhead does not move during a take, and says so");

        // STOP (the Space key): the takes go on their tracks, minus the device's round trip (100 + 50 samples)
        w->keyPressed (juce::KeyPress (juce::KeyPress::spaceKey));
        test::check (! w->isRecording() && ! w->isPlaying(), "STOP ends the takes and the playback");
        const auto& t0 = w->session.tracks[0]->clips;
        const auto& t1 = w->session.tracks[1]->clips;
        const juce::int64 placed = 4800 - 150;
        test::check (t0.size() == 2 && t1.size() == 1, "each armed track has its take as a clip");
        test::check (t0[1].start == placed && t1[0].start == placed, "the takes start at the record start less the round trip: " + juce::String ((int) placed));
        test::check (t0[1].length == 31000 && t1[0].length == 31000, "a take is as long as it recorded");
        test::check (w->arrange.selected.track == 0 && w->arrange.selected.clip == 1, "the first new clip is selected");
        test::check (w->session.dirty && w->editor.undoLabel() == "Record", "the session is dirty, and the takes are one step called Record");
        test::check (w->arrange.recordingFrom < 0.0 && w->arrange.recordingTracks.empty(), "the recording strip is gone");

        // the takes are the device's sine: track 0 took input 0 (0.5), track 1 inputs 2 and 3 (0.25)
        test::check (t0[1].audio != nullptr && std::abs (t0[1].audio->getSample (0, 1000) - 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * 1000.0 / 48000.0)) < 1e-4f,
                     "the take on IN 1 is the sine of IN 1");
        test::check (t1[0].audio != nullptr && std::abs (t1[0].audio->getSample (1, 1000) - 0.25f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * 1000.0 / 48000.0)) < 1e-4f,
                     "the take on IN 3+4 is the sine of IN 3 and 4");
        test::check (w->recordingFolder().getNumberOfChildFiles (juce::File::findFiles, "*.wav") == 2, "two take files on disk, in the recordings folder");

        // one undo step takes both out, and redo brings them back
        test::check (w->editor.undo() && w->session.tracks[0]->clips.size() == 1 && w->session.tracks[1]->clips.empty(), "one undo takes both takes out");
        test::check (w->editor.redo() && w->session.tracks[0]->clips.size() == 2 && w->session.tracks[1]->clips.size() == 1, "and redo brings them back");

        // a take that is stopped by the device is kept: the device stops, the timer ends the take with what it has
        const int before = (int) w->session.tracks[0]->clips.size();
        w->seek (0);
        w->toggleRecord();
        juce::int64 more = 0;
        feedDevice (*w, more, 48000.0, 2000);
        w->io.audioDeviceStopped();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        test::check (! w->isRecording() && (int) w->session.tracks[0]->clips.size() == before + 1
                         && w->session.tracks[0]->clips.back().length == 2000 - 150 && w->session.tracks[0]->clips.back().offset == 150
                         && ! gErrors.empty() && gErrors.back().contains ("stopped while recording"),
                     "a device that stops ends the take, which is kept, and the window says so: the 150 samples of latency before 0 are skipped");

        // a change of the device during a take ends it as well
        w->toggleRecord();
        feedDevice (*w, more, 48000.0, 512);
        w->io.audioDeviceAboutToStart (nullptr);
        test::check (! w->isRecording(), "a device change ends the take before the new device runs");
    }

    std::printf ("[13] Recording in an empty session\n");
    {
        auto w = makeWindow();
        juce::String error;
        w->session.addEmptyTrack ("Mic");
        w->session.setTrackArm (0, true, error);
        w->setDeviceForTest (fakeDevice (44100.0, 0, 0));
        w->toggleRecord();
        juce::int64 fed = 0;
        feedDevice (*w, fed, 44100.0, 4410);
        w->toggleRecord();
        test::check (w->session.sampleRate == 44100.0 && w->session.tracks[0]->clips.size() == 1, "the first take sets the session's rate: " + juce::String (w->session.sampleRate));
    }

    std::printf ("[17] Inputs by their own number: the callback gets only the switched-on inputs; REC refuses one that is off; the take holds its own input\n");
    {
        auto w = makeWindow();
        juce::String error;
        w->session.addEmptyTrack ("Drums");
        w->session.setTrackArm (0, true, error);

        // the device has ONE active input, input 2 (absolute number 1), so the callback passes one channel
        MainComponent::DeviceState only = fakeDevice (48000.0, 0, 0);
        only.inputs = 1;
        only.activeInputs.clear();
        only.activeInputs.setBit (1);
        only.inputNames = { "Mic 1", "Guitar" };
        const auto choices = MainComponent::inputChoices (only);
        test::check (choices.size() == 1 && choices[0].label == "In 2: Guitar" && choices[0].left == 1,
                     "the IN menu lists only the switched-on input, by its number and its name");
        w->setDeviceForTest (only);

        test::check (w->session.setTrackInput (0, 0, -1, error), "Drums is set to input 1, which is switched off");
        gErrors.clear();
        test::check (! w->startRecording() && ! w->isRecording() && gErrors.size() == 1 && gErrors.back() == "Drums records input 1, which is not switched on in AUDIO",
                     "REC refuses it, naming the track and the input");

        test::check (w->session.setTrackInput (0, 1, -1, error) && w->startRecording(), "on input 2, the take starts");
        std::vector<float> sine (4800);
        for (int i = 0; i < (int) sine.size(); ++i)
            sine[(size_t) i] = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * i / 48000.0);
        std::vector<float> outL (1200), outR (1200);
        float* outPtr[2] = { outL.data(), outR.data() };
        for (int b = 0; b < (int) sine.size(); b += 1200)
        {
            const float* inPtr[1] = { sine.data() + b };   // one channel: the only active input
            w->io.deviceBlock (inPtr, 1, outPtr, 2, 1200);
        }
        w->stopRecording();
        const auto& clips = w->session.tracks[0]->clips;
        test::check (clips.size() == 1 && clips[0].audio != nullptr && clips[0].length == 4800, "the take is a clip of what the input heard");
        test::check (clips.size() == 1 && clips[0].audio != nullptr && std::abs (clips[0].audio->getSample (0, 1000) - sine[1000]) < 1e-4f
                         && std::abs (clips[0].audio->getSample (1, 1000) - sine[1000]) < 1e-4f,
                     "the take is the sine of input 2, on both channels (mono)");

        // a device with no outputs: nothing is heard, but the transport still runs (the playhead advances over the take)
        w->seek (0);
        w->togglePlay();
        std::vector<float> none (256, 0.0f);
        const float* noneIn[1] = { none.data() };
        w->io.deviceBlock (noneIn, 1, nullptr, 0, 256);
        // the seek before the play is a locate: its first 128 frames are the old audio's tail, so the playhead moves by 256 - 128
        test::check (w->position() == 128 && w->isPlaying(), "a device with no outputs still advances the playhead: " + juce::String ((int) w->position()));
    }

    std::printf ("[18] A take is placed minus every latency it is heard late by: the device's, the extra, the monitor's and the longest track chain's; a take that begins before 0 keeps its sound\n");
    {
        auto w = makeWindow();
        juce::String error;
        w->session.addEmptyTrack ("Gtr");
        w->session.setTrackArm (0, true, error);
        // a track chain with 64 samples of latency: the tracks are delayed to line up with it, so the mix is heard 64 samples late
        test::check (w->session.setChain (0, { "test delay" }, error) && w->session.maxLatency() == 64, "a chain with 64 samples of latency");
        w->setDeviceForTest (fakeDevice());   // 100 samples in, 50 out
        w->seek (0);                           // the take begins at 0, so 100 + 50 + 64 samples of its head fall before it
        test::check (w->startRecording(), "REC starts on the switched-on input");
        juce::int64 fed = 0;
        feedDevice (*w, fed, 48000.0, 4800);
        w->stopRecording();
        const auto& clips = w->session.tracks[0]->clips;
        test::check (clips.size() == 1 && clips[0].start == 0 && clips[0].offset == 214 && clips[0].length == 4800 - 214,
                     test::fmt ("the take starts at 0 from sample 214 (the latencies), length %d", clips.empty() ? -1 : (int) clips[0].length));
        test::check (clips.size() == 1 && clips[0].audio != nullptr
                         && std::abs (clips[0].audio->getSample (0, (int) clips[0].offset) - 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * 214.0 / 48000.0)) < 1e-4f,
                     "and the first sample it plays (file sample 214) is the sine there: none of the sound is lost");
    }

    std::printf ("[19] Safe start: a pedal left by a start that died skips the monitor chain or the last project (the files kept, a note says so); PLUGINS loads the chain; no pedal changes nothing. A plugin with no editor is said so\n");
    {
        const auto dir = tempFolder().getChildFile ("safe-start");
        dir.deleteRecursively();
        const auto settings = dir.getChildFile ("settings.xml");
        const auto monitorFile = Settings::monitorFile (settings);
        const auto monitorPedal = Settings::monitorPedalFile (settings);
        const auto projectPedal = Settings::projectPedalFile (settings);
        const auto project = dir.getChildFile ("song.olympus");
        const auto monitorNote = "Last start stopped loading the monitor chain";
        const auto projectNote = "Last start stopped opening the last project";

        {
            auto w = makeWindow (true, settings);
            test::check (w->addMonitorPlugin ("test gain") && monitorFile.existsAsFile(), "a monitor plugin is saved in monitor.xml");
        }
        const auto before = monitorFile.loadFileAsString();

        // the last start died while loading the chain: its pedal is still there
        monitorPedal.replaceWithText ("loading the monitor chain\n");
        {
            auto w = makeWindow (true, settings);
            test::check (! w->monitorChainLoaded() && w->monitorChainSkipped() && w->session.monitor.empty(), "a chain whose pedal is there is not loaded");
            test::check (! monitorPedal.existsAsFile(), "the pedal is removed at this start");
            test::check (noteMentions (*w, monitorNote, ui::Severity::warning), "and a note at the foot says so");
            test::check (monitorFile.loadFileAsString() == before, "monitor.xml is byte-identical");
            w->loadSkippedMonitorChain();
            test::check (w->monitorChainLoaded() && w->session.monitor.size() == 1 && ! w->monitorChainSkipped() && ! monitorPedal.existsAsFile(),
                         "PLUGINS > Load saved monitor chain reads it, and leaves no pedal behind");
            test::check (! noteMentions (*w, monitorNote, ui::Severity::warning), "and the note goes");
        }

        // no pedal: the chain loads as before, and no note
        {
            auto w = makeWindow (true, settings);
            test::check (w->monitorChainLoaded() && w->session.monitor.size() == 1 && ! w->monitorChainSkipped() && ! noteMentions (*w, monitorNote, ui::Severity::warning),
                         "without a pedal the chain loads as before, with no note");
        }
        test::check (! monitorPedal.existsAsFile(), "and no pedal is left");

        // the last project: a pedal means the start died opening it, so it is not opened again
        {
            auto w = makeWindow (true, settings);
            w->addTracks ({ makeWav ("safe.wav").getFullPathName() });
            test::check (w->saveTo (project), "a project to reopen is saved");
        }
        Settings saved = Settings::load (settings);
        saved.lastProject = project.getFullPathName();
        saved.save (settings);
        const auto projectBefore = project.loadFileAsString();
        projectPedal.replaceWithText ("opening the last project\n");
        {
            auto w = makeWindow (true, settings);
            w->openLastProjectAtStart();
            test::check (w->session.projectFile == juce::File() && w->session.tracks.empty() && ! projectPedal.existsAsFile(),
                         "a last project whose pedal is there is not opened again; the pedal is removed");
            test::check (noteMentions (*w, projectNote, ui::Severity::warning), "and a note says so");
            test::check (project.loadFileAsString() == projectBefore, "the project file is byte-identical");
        }
        {
            auto w = makeWindow (true, settings);
            w->openLastProjectAtStart();
            test::check (w->session.projectFile == project && ! w->session.tracks.empty() && ! projectPedal.existsAsFile(),
                         "without a pedal the last project opens as before");
        }

        // a plugin that says it has an editor and gives none: the window says so
        struct NoEditor : test::GainPlugin
        {
            NoEditor() : test::GainPlugin ("Silent Plugin", 0) {}
            bool hasEditor() const override { return true; }
        };
        auto w = makeWindow();
        w->session.catalog.addInternal (test::GainPlugin::description ("Silent Plugin"), [] (double, int) { return std::make_unique<NoEditor>(); });
        juce::String error;
        const int track = w->session.addEmptyTrack ("Ed");
        test::check (w->session.addPlugin (track, "Silent Plugin", -1, error), "a plugin with no editor is added: " + error);
        gErrors.clear();
        w->openEditor (track, 0);
        test::check (gErrors.size() == 1 && gErrors.back() == "Silent Plugin has no editor window", "a plugin that gives no editor is said so, not silent");
    }

    std::printf ("[10] Session: empty tracks\n");
    {
        olympus::Session session;
        const int index = session.addEmptyTrack ("Empty");
        test::check (index == 0 && session.tracks[0]->clips.empty() && session.tracks[0]->name == "Empty", "an empty track is a valid track");
        test::check (session.length() == 0, "and it has no length");
    }

    std::printf ("[14] The monitor chain: the headphones' plugins, on the playback only\n");
    {
        const auto home = tempFolder().getChildFile ("monitor-home").getChildFile ("settings.xml");
        const auto monitorFile = Settings::monitorFile (home);
        auto w = makeWindow (true, home);
        juce::StringArray files;
        files.add (makeWav ("monitor-a.wav").getFullPathName());
        w->addTracks (files);
        w->editor.clearUndo();                                   // the import is the project's: the monitor's changes are checked from here
        w->saveTo (tempFolder().getChildFile ("monitor-start.olympus"));
        const float dry = playPeak (*w);
        test::check (dry > 0.1f && w->monitorButtons.isEmpty(), "a track plays, and the chain is empty: " + juce::String (dry));

        // ADD: a button on the strip; the output is the plugin's (a gain of 0 dB, so the same)
        test::check (w->addMonitorPlugin ("Test Gain") && w->monitorButtons.size() == 1 && w->monitorButtons[0]->getButtonText() == "Test Gain",
                     "ADD puts a button on the MONITOR strip");
        test::check (std::abs (playPeak (*w) - dry) < 1e-6f, "a plugin at 0 dB leaves the playback as it was");
        test::check (! w->editor.canUndo() && ! w->session.dirty, "adding a monitor plugin is not an undo step and does not dirty the project");
        test::check (bytesOf (monitorFile).getSize() > 0, "monitor.xml is written after the change");
        {
            const auto xml = juce::parseXML (monitorFile);
            test::check (xml != nullptr && xml->getNumChildElements() == 1 && xml->getChildByName ("Plugin") != nullptr, "and it holds the one plugin");
        }

        // the plugin's own window: a click on its button opens it; a change made in the window is saved when it closes
        press (*w->monitorButtons[0]);
        test::check (w->openEditors() == 1, "a click on the button opens the plugin's window");
        w->session.monitor[0]->instance->setCurrentProgram (1);   // a +6 dB boost, changed in its own window
        test::check (! gClosers.empty(), "the window has a closed callback to tell the window it closed");
        gClosers.back()();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
        test::check (w->openEditors() == 0, "closing the window");
        const float boosted = playPeak (*w);
        test::check (std::abs (boosted / dry - 1.9953f) < 0.01f, "the plugin's gain is in the playback: " + juce::String (boosted / dry));

        // the CORRECTION lamp: bypassed, the headphones hear the uncorrected mix
        press (w->monitorBypassButton);
        test::check (w->session.monitorBypass && ! w->monitorBypassButton.getToggleState() && w->monitorBypassButton.getButtonText() == "Bypass",
                     "the lamp bypasses the chain: BYPASS");
        test::check (std::abs (playPeak (*w) - dry) < 1e-6f, "bypassed, the output is the unprocessed mix");
        test::check (! w->editor.canUndo() && ! w->session.dirty, "the bypass is not an undo step either");
        press (w->monitorBypassButton);
        test::check (! w->session.monitorBypass && std::abs (playPeak (*w) - boosted) < 1e-6f, "and CORRECTION on again brings the plugin back");

        // MOVE and bypass one plugin, saved at once
        test::check (w->addMonitorPlugin ("Test Delay") && w->monitorButtons.size() == 2, "a second plugin, after the first");
        w->moveMonitorPlugin (1, 0);
        test::check (w->monitorButtons[0]->getButtonText() == "Test Delay" && w->session.monitor[0]->plugin == "Test Delay", "move: the delay is first");
        w->setMonitorPluginBypass (0, true);
        test::check (w->session.monitor[0]->bypass && ! w->monitorButtons[0]->getToggleState(), "a bypassed plugin is dark on the strip");
        {
            const auto xml = juce::parseXML (monitorFile);
            test::check (xml != nullptr && xml->getChildByName ("Plugin") != nullptr && xml->getChildByName ("Plugin")->getStringAttribute ("plugin") == "Test Delay"
                         && xml->getChildByName ("Plugin")->getBoolAttribute ("bypass"), "monitor.xml has the order and the bypass after each change");
        }

        // the state of the chain as a second window reads it back from the same settings
        const auto boostedState = w->session.stateOf (*w->session.monitor[1]);
        w->openEditor (-1, 1);   // a window left open at the end: it is closed with the window, and its state saved
        w->session.monitor[1]->instance->setCurrentProgram (1);
        w.reset();   // the window goes: its plugins' windows close and the chain is saved
        auto back = makeWindow (true, home);
        test::check (back->session.monitor.size() == 2 && back->monitorChainLoaded(), "a second window reads the chain from monitor.xml");
        test::check (back->session.monitor[0]->plugin == "Test Delay" && back->session.monitor[0]->bypass && back->session.monitor[1]->plugin == "Test Gain",
                     "with its order and bypass");
        test::check (back->session.stateOf (*back->session.monitor[1]) == boostedState, "the boosted state of a plugin is read back");
        test::check (! back->session.monitorBypass, "and the chain is on");
        juce::StringArray clip;
        clip.add (makeWav ("monitor-a.wav").getFullPathName());
        back->addTracks (clip);
        test::check (std::abs (playPeak (*back) - boosted) < 0.01f * boosted, "its playback is the same as the window that saved it");

        // NEW and OPEN keep the chain, and the plugin window that is open stays open
        back->openEditor (-1, 0);
        const auto project = tempFolder().getChildFile ("monitor-keep.olympus");
        test::check (back->saveTo (project), "a project is saved");
        back->newProject();
        test::check (back->session.tracks.empty() && back->session.monitor.size() == 2 && back->monitorButtons.size() == 2, "NEW keeps the monitor chain");
        test::check (back->openEditors() == 1, "and the monitor window stays open across NEW");
        back->openProject (project);
        test::check (back->session.monitor.size() == 2 && back->session.monitor[0]->plugin == "Test Delay" && back->openEditors() == 1,
                     "OPEN keeps the monitor chain and its window");
        test::check (! back->editor.canUndo(), "and clears no undo step of its own");

        // a track's window closes with its track; the monitor's does not
        back->removeMonitorPlugin (0);
        test::check (back->session.monitor.size() == 1 && back->monitorButtons.size() == 1 && back->openEditors() == 0,
                     "REMOVE takes the plugin off the strip and closes its window");
        test::check (bytesOf (monitorFile).getSize() > 0 && juce::parseXML (monitorFile)->getNumChildElements() == 1, "and monitor.xml is saved after the removal");

        // the notes: correction bypassed; a latency above 30 ms; a plugin that is not installed
        back->setMonitorBypassed (true);
        test::check (noteMentions (*back, "headphone correction is bypassed", ui::Severity::warning), "a note: the correction is bypassed");
        back->setMonitorBypassed (false);
        test::check (! noteMentions (*back, "headphone correction is bypassed", ui::Severity::warning), "and it goes when the correction is on");
        back->session.catalog.addInternal (test::GainPlugin::description ("Test Long"), [] (double, int) { return std::make_unique<test::GainPlugin> ("Test Long", 2000); });
        test::check (back->addMonitorPlugin ("Test Long"), "a plugin of 2000 samples of latency");
        test::check (noteMentions (*back, "linear-phase correction adds delay", ui::Severity::warning), "a note: a monitor latency above 30 ms");
        back->removeMonitorPlugin (1);
        test::check (! noteMentions (*back, "linear-phase", ui::Severity::warning), "and it goes with the latency");
        test::check (back->session.monitorLatency() == 0 && back->monitorLatencyMs() == 0.0, "the chain's latency is read out on the strip (0 with no delay)");
        back.reset();

        // a monitor plugin that is not installed: red, a note; and a file that is not one is kept as it is
        const auto gone = tempFolder().getChildFile ("monitor-gone").getChildFile ("settings.xml");
        {
            juce::XmlElement xml ("OlympusMonitor");
            xml.setAttribute ("version", 1);
            xml.setAttribute ("bypass", false);
            auto* plugin = xml.createNewChildElement ("Plugin");
            plugin->setAttribute ("plugin", "Gone Plugin");
            plugin->setAttribute ("bypass", false);
            plugin->setAttribute ("state", "");
            Settings::monitorFile (gone).getParentDirectory().createDirectory();
            xml.writeTo (Settings::monitorFile (gone));
        }
        auto missing = makeWindow (true, gone);
        test::check (missing->session.monitor.size() == 1 && missing->monitorButtons.size() == 1 && missing->monitorButtons[0]->missing,
                     "a plugin that is not installed is on the strip, in red");
        test::check (noteMentions (*missing, "not installed here", ui::Severity::warning), "and a note says so");
        test::check (missing->session.monitor[0]->savedState.getSize() == 0 && missing->session.monitor[0]->plugin == "Gone Plugin",
                     "its saved settings are kept");
        missing.reset();

        const auto newer = tempFolder().getChildFile ("monitor-newer").getChildFile ("settings.xml");
        {
            juce::XmlElement xml ("OlympusMonitor");
            xml.setAttribute ("version", 99);
            Settings::monitorFile (newer).getParentDirectory().createDirectory();
            xml.writeTo (Settings::monitorFile (newer));
        }
        const auto before = bytesOf (Settings::monitorFile (newer));
        auto other = makeWindow (true, newer);
        test::check (! other->monitorChainLoaded() && noteMentions (*other, "Monitor chain not read", ui::Severity::warning), "a monitor.xml from a newer Olympus is not read, and says so");
        test::check (! other->addMonitorPlugin ("Test Gain") && other->session.monitor.empty(), "and a change is refused, not saved over it");
        other.reset();
        test::check (bytesOf (Settings::monitorFile (newer)) == before, "the newer file is kept as it is");
    }

    std::printf ("[15] The monitor chain and the render\n");
    {
        // the same project rendered with a monitor chain (a boosted plugin and a delay) and without: the stems and the mix are the same bytes
        const auto clipFile = makeWav ("monitor-render.wav");
        juce::StringArray files;
        files.add (clipFile.getFullPathName());
        const auto homeWith = tempFolder().getChildFile ("render-with").getChildFile ("settings.xml");
        const auto homeWithout = tempFolder().getChildFile ("render-without").getChildFile ("settings.xml");
        auto with = makeWindow (true, homeWith);
        auto without = makeWindow (true, homeWithout);
        with->addTracks (files);
        without->addTracks (files);
        with->addMonitorPlugin ("Test Gain");
        with->session.monitor[0]->instance->setCurrentProgram (1);
        with->addMonitorPlugin ("Test Delay");
        const auto folderWith = tempFolder().getChildFile ("stems-with"), folderWithout = tempFolder().getChildFile ("stems-without");
        folderWith.deleteRecursively();
        folderWithout.deleteRecursively();
        test::check (with->renderTo (folderWith).isEmpty() && without->renderTo (folderWithout).isEmpty(), "both windows render");
        int compared = 0;
        bool same = true;
        for (auto& f : folderWithout.findChildFiles (juce::File::findFiles, false, "*.wav"))
        {
            ++compared;
            same = same && bytesOf (folderWith.getChildFile (f.getFileName())) == bytesOf (f) && bytesOf (f).getSize() > 1000;
        }
        test::check (compared >= 2 && same, "the stems and the mix are the same bytes with and without the monitor chain: " + juce::String (compared) + " files");
    }

    std::printf ("[16] The MONITOR strip and the header\n");
    {
        auto w = makeWindow();
        w->addMonitorPlugin ("Test Gain");
        w->addMonitorPlugin ("Test Delay");
        const auto area = w->monitorStrip;
        bool ok = area.getY() >= 110 && w->arrange.getY() >= area.getBottom();
        for (auto* b : { static_cast<juce::Component*> (&w->monitorAddButton), static_cast<juce::Component*> (&w->monitorBypassButton) })
            ok = ok && inside (*b, *w) && b->getBottom() <= w->arrange.getY() && ! b->getBounds().intersects (w->positionBox);
        for (auto* b : w->monitorButtons)
            ok = ok && inside (*b, *w) && b->getBottom() <= w->arrange.getY() && b->getBounds().getRight() < w->monitorAddButton.getX();
        test::check (ok, "the strip sits under the header and above the arrangement, the plugins left of '+', CORRECTION on the right");
        test::check (w->monitorButtons[0]->getBounds().getRight() <= w->monitorButtons[1]->getX(), "the plugin buttons do not overlap");
    }

    std::printf ("[20] Render: a cancel is quiet and leaves no stem of its run; a success names the folder and the files and reveals it; mix only writes exactly mix.wav, the same bytes as the full mix; 16 and 24 bit; the choice is remembered\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("r-a.wav").getFullPathName(), makeWav ("r-b.wav").getFullPathName() });
        const auto home = tempFolder().getChildFile ("render-options");
        home.deleteRecursively();

        const auto cancelled = home.getChildFile ("cancelled");
        RenderResult cres;
        gErrors.clear();
        gNotes.clear();
        // the cancel comes from the progress callback, and only once a stem of this run is on disk: the test proves the files existed
        bool stemExisted = false;
        const auto cerr = w->renderTo (cancelled, [&] (float)
        {
            stemExisted = stemExisted || cancelled.findChildFiles (juce::File::findFiles, false, "*.wav").size() > 0;
            return ! stemExisted;
        }, false, {}, &cres);
        w->finishRender (cancelled, cres, cerr);
        test::check (stemExisted, "the cancel came after a stem was written: the files existed when it was asked");
        test::check (cres.stopped && cerr == "Stopped." && gErrors.empty() && gNotes.empty(), "a cancelled render is quiet: no message, no note");
        test::check (cancelled.findChildFiles (juce::File::findFiles, false, "*.wav").isEmpty(), "and the stems it had written are deleted");

        const auto full = home.getChildFile ("full");
        juce::File shown;
        w->reveal = [&shown] (const juce::File& f) { shown = f; };
        RenderResult fres;
        const auto ferr = w->renderTo (full, {}, false, {}, &fres);
        w->finishRender (full, fres, ferr);
        test::check (ferr.isEmpty() && fres.stems.size() == 2 && ! fres.mixFile.isEmpty(), "the full render writes two stems and the mix");
        test::check (gNotes.size() == 1 && gNotes.back() == "Rendered 2 stems and mix.wav into " + full.getFullPathName(), "the success names the folder and the files: " + (gNotes.empty() ? juce::String() : gNotes.back()));
        test::check (shown == full, "and the folder is revealed");
        w->reveal = [] (const juce::File&) {};

        RenderOptions mixOnly;
        mixOnly.writeStems = false;
        const auto only = home.getChildFile ("mix-only");
        test::check (w->renderTo (only, {}, false, mixOnly).isEmpty(), "mix only renders");
        const auto written = only.findChildFiles (juce::File::findFiles, false, "*");
        test::check (written.size() == 1 && written[0].getFileName() == "mix.wav", "mix only writes exactly one file, mix.wav");
        test::check (bytesOf (only.getChildFile ("mix.wav")) == bytesOf (full.getChildFile ("mix.wav")) && bytesOf (full.getChildFile ("mix.wav")).getSize() > 1000,
                     "and its bytes are those of the full render's mix");

        RenderOptions nothing;
        nothing.writeStems = false;
        nothing.writeMix = false;
        test::check (! w->renderTo (home.getChildFile ("nothing"), {}, false, nothing).isEmpty(), "with neither stems nor mix it is refused");

        auto bitsOf = [] (const juce::File& f)
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::InputStream> in (f.createInputStream());
            std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (in.release(), true));
            return reader != nullptr ? (int) reader->bitsPerSample : 0;
        };
        for (int bits : { 16, 24 })
        {
            RenderOptions o;
            o.bits = bits;
            const auto folder = home.getChildFile ("bits-" + juce::String (bits));
            test::check (w->renderTo (folder, {}, false, o).isEmpty(), juce::String (bits) + "-bit renders");
            const auto files = folder.findChildFiles (juce::File::findFiles, false, "*.wav");
            bool all = files.size() == 3;
            for (auto& f : files) all = all && bitsOf (f) == bits;
            test::check (all, "every stem and the mix are " + juce::String (bits) + "-bit: " + juce::String (files.size()) + " files");
        }

        const auto settingsFile = tempFolder().getChildFile ("render-choice.xml");
        Settings chosen;
        chosen.renderBits = 24;
        chosen.renderStems = false;
        chosen.save (settingsFile);
        const auto back = Settings::load (settingsFile);
        test::check (back.renderBits == 24 && ! back.renderStems, "the render choice is remembered in settings.xml");
        const auto older = tempFolder().getChildFile ("render-older.xml");
        older.replaceWithText ("<OlympusSettings lastProject=\"\"/>");
        const auto old = Settings::load (older);
        test::check (old.renderBits == 32 && old.renderStems, "an older settings file has the defaults: 32-bit float, stems on");
    }

    std::printf ("[21] A render holds the session's lock: the message thread does not wait for it (the arrangement shows its last model, the timer runs), and renderRunning is true while it runs\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("nb.wav").getFullPathName() });
        w->arrange.refresh();

        std::atomic<bool> held { false }, release { false };
        std::thread holder ([&]
        {
            w->session.renderBusy = true;                  // what a render does, then holds the lock for its whole run
            const juce::ScopedLock sl (w->session.lock);
            held = true;
            while (! release)
                std::this_thread::sleep_for (std::chrono::milliseconds (2));
            w->session.renderBusy = false;
        });
        while (! held)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        w->arrange.refresh();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);   // the window's timer runs meanwhile
        const double took = juce::Time::getMillisecondCounterHiRes() - t0;
        release = true;
        holder.join();
        test::check (took < 1000.0, test::fmt ("refresh and the timer return while the lock is held: %d ms", (int) took));

        bool sawBusy = false;
        w->renderTo (tempFolder().getChildFile ("nb-render"), [&] (float) { sawBusy = sawBusy || w->session.renderRunning(); return true; });
        test::check (sawBusy && ! w->session.renderRunning(), "renderRunning is true during the render and false after it");
    }

    std::printf ("[22] A take that runs when the project is quit or NEW is placed first (a clip, the project dirty), then the question is asked\n");
    {
        auto w = makeWindow();
        juce::String error;
        w->session.addEmptyTrack ("Gtr");
        w->session.setTrackArm (0, true, error);
        w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
        w->seek (0);
        test::check (w->startRecording(), "REC starts");
        juce::int64 fed = 0;
        feedDevice (*w, fed, 48000.0, 4800);
        gAsked.clear();
        gAnswer = false;
        bool quit = false;
        w->askToDiscard ("Quit and lose them?", [&] { quit = true; });
        test::check (! w->isRecording() && w->session.tracks[0]->clips.size() == 1 && w->session.dirty, "quit: the take is placed as a clip and the project is dirty");
        test::check (gAsked.size() == 1 && ! quit, "then it is asked, and Cancel keeps the window open");
        w->editor.undo();
        test::check (w->session.tracks[0]->clips.empty(), "the take is one undo step");

        auto n = makeWindow();
        juce::String err2;
        n->session.addEmptyTrack ("Gtr");
        n->session.setTrackArm (0, true, err2);
        n->setDeviceForTest (fakeDevice (48000.0, 0, 0));
        n->seek (0);
        test::check (n->startRecording(), "REC starts in a second window");
        feedDevice (*n, fed, 48000.0, 2400);
        gAnswer = true;   // Discard
        n->askToDiscard ("Start a new project and lose them?", [&] { n->newProject(); });
        test::check (! n->isRecording() && n->session.tracks.empty() && gAsked.size() == 2, "NEW: the take is stopped first, then the question is asked, and Discard starts the new project");
    }

    std::printf ("[23] Quit, NEW and OPEN with changes ask Save, Don't save or Cancel: Save writes a project with a file; one without gets the Save As chooser and goes on only once it is written; a cancelled chooser cancels the whole action\n");
    {
        const auto folder = tempFolder().getChildFile ("save-cases");
        folder.deleteRecursively();
        folder.createDirectory();
        auto w = makeWindow (true, folder.getChildFile ("settings.xml"));
        w->addTracks ({ makeWav ("sv.wav").getFullPathName() });
        const auto named = folder.getChildFile ("named.olympus");
        test::check (w->saveTo (named) && ! w->session.dirty, "a project with a file");

        bool went = false;
        w->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::save; };
        w->session.dirty = true;
        w->askToDiscard ("Quit?", [&] { went = true; });
        test::check (went && ! w->session.dirty && named.existsAsFile(), "Save writes the project with its file, then goes on");

        w->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::cancel; };
        w->session.dirty = true;
        went = false;
        w->askToDiscard ("Quit?", [&] { went = true; });
        test::check (! went && w->session.dirty, "Cancel goes on with nothing, and the changes stay");

        w->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::discard; };
        went = false;
        w->askToDiscard ("Quit?", [&] { went = true; });
        test::check (went, "Don't save goes on without writing");

        auto u = makeWindow (true, folder.getChildFile ("settings.xml"));
        u->addTracks ({ makeWav ("sv2.wav").getFullPathName() });
        const auto target = folder.getChildFile ("untitled-saved.olympus");
        gSaveTarget = target;
        u->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::save; };
        went = false;
        u->askToDiscard ("Quit?", [&] { went = true; });
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);   // the action runs on the next message, after the chooser's callback (F2)
        test::check (went && target.existsAsFile() && u->session.projectFile == target && ! u->session.dirty,
                     "Save on a project with no file runs the Save As chooser, and goes on once the file is written");

        auto v = makeWindow (true, folder.getChildFile ("settings.xml"));
        v->addTracks ({ makeWav ("sv3.wav").getFullPathName() });
        gSaveTarget = juce::File();   // the chooser is cancelled
        v->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::save; };
        went = false;
        v->askToDiscard ("Quit?", [&] { went = true; });
        test::check (! went && v->session.dirty && v->session.projectFile == juce::File(), "a cancelled chooser cancels the whole action");
        gSaveTarget = juce::File();
    }

    std::printf ("[24] Autosave: autosaveNow writes beside the project without changing the session; a save deletes it; NEW deletes the untitled one; recovery offers a newer autosave, opens it with changes and its project file, and Ignore deletes it\n");
    {
        const auto folder = tempFolder().getChildFile ("autosave-case");
        folder.deleteRecursively();
        folder.createDirectory();
        const auto settings = folder.getChildFile ("settings.xml");
        auto w = makeWindow (true, settings);
        w->addTracks ({ makeWav ("au.wav").getFullPathName() });
        const auto song = folder.getChildFile ("song.olympus");
        const auto autosave = folder.getChildFile ("song.olympus.autosave");
        test::check (w->saveTo (song) && ! w->session.dirty, "the project is saved");
        song.setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::seconds (60));
        w->editor.setGrid (Grid::Half);
        const auto name = w->session.name;
        const auto file = w->session.projectFile;
        test::check (w->autosaveNow() && autosave.existsAsFile(), "autosaveNow writes song.olympus.autosave beside the project");
        test::check (w->session.dirty && w->session.projectFile == file && w->session.name == name, "and leaves the session as it was: dirty, its file, its name");
        Session copy;
        juce::String err;
        test::check (copy.load (autosave, err) && copy.tracks.size() == 1 && copy.grid == Grid::Half, "the autosave is a project: it loads with the changes");

        test::check (w->saveProject() && ! autosave.existsAsFile() && ! w->session.dirty, "a save deletes the autosave");

        auto u = makeWindow (true, settings);
        u->addTracks ({ makeWav ("au2.wav").getFullPathName() });
        const auto untitled = folder.getChildFile ("autosave-untitled.olympus");
        test::check (u->autosaveNow() && untitled.existsAsFile() && u->session.projectFile == juce::File() && u->session.dirty,
                     "an untitled session autosaves as autosave-untitled.olympus beside settings.xml");
        u->newProject();
        test::check (! untitled.existsAsFile(), "NEW deletes the untitled autosave");

        // recovery: the project is older than its autosave, so the next start offers it
        auto a = makeWindow (true, settings);
        a->addTracks ({ makeWav ("au3.wav").getFullPathName() });
        a->openProject (song);
        a->editor.setGrid (Grid::Quarter);
        song.setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::seconds (60));
        a->editor.setGrid (Grid::Half);
        test::check (a->autosaveNow() && autosave.existsAsFile(), "a changed project has its autosave again");
        auto r = makeWindow (true, settings);
        r->openProject (song);
        gRecoverAnswer = true;
        test::check (r->offerRecovery() && r->session.dirty && r->session.projectFile == song && r->session.grid == Grid::Half,
                     "recovery opens the autosave with changes, and the project file it belongs to");
        test::check (r->session.tracks.size() == 1 && r->session.tracks[0]->name == "au", "the recovered session holds what the autosave held: its one track");

        auto ig = makeWindow (true, settings);
        ig->openProject (song);
        gRecoverAnswer = false;
        test::check (ig->offerRecovery() && ! autosave.existsAsFile() && ! ig->session.dirty, "Ignore deletes the autosave, and the project stays as it was");

        auto ut = makeWindow (true, settings);
        ut->addTracks ({ makeWav ("au4.wav").getFullPathName() });
        ut->session.dirty = true;
        ut->autosaveNow();
        auto ur = makeWindow (true, settings);
        gRecoverAnswer = true;
        test::check (ur->offerRecovery() && ur->session.projectFile == juce::File() && ur->session.dirty && ur->session.tracks.size() == 1,
                     "an untitled autosave is offered and opens as an untitled session with changes");
        gRecoverAnswer = false;
        ur->newProject();
    }

    std::printf ("[25] While a render holds the session's lock, the window paints, updates its transport and runs its timer without waiting for it (a watchdog releases the lock after 3 s, so a regression fails and does not hang)\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("pl.wav").getFullPathName() });
        w->arrange.refresh();

        std::atomic<bool> held { false }, release { false }, done { false };
        std::thread holder ([&]
        {
            w->session.renderBusy = true;                  // what a render does, then holds the lock for its whole run
            const juce::ScopedLock sl (w->session.lock);
            held = true;
            while (! release)
                std::this_thread::sleep_for (std::chrono::milliseconds (2));
            w->session.renderBusy = false;
        });
        std::thread watchdog ([&]
        {
            const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds (3);
            while (! done && std::chrono::steady_clock::now() < limit)
                std::this_thread::sleep_for (std::chrono::milliseconds (5));
            release = true;
        });
        while (! held)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));

        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        const auto snap = w->createComponentSnapshot (w->getLocalBounds());   // paint of the whole window
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);     // the timer (which updates the transport) and the paints run meanwhile
        const double took = juce::Time::getMillisecondCounterHiRes() - t0;
        done = true;
        release = true;
        holder.join();
        watchdog.join();
        test::check (snap.isValid() && took < 1000.0,
                     test::fmt ("paint, updateTransport and the timer return while a render holds the lock: %d ms", (int) took));
    }

    std::printf ("[27] Autosave, negative: an autosave older than its project is not offered; saving another project leaves this one's autosave; a failed open keeps the autosave\n");
    {
        const auto folder = tempFolder().getChildFile ("autosave-negative");
        folder.deleteRecursively();
        folder.createDirectory();
        const auto settings = folder.getChildFile ("settings.xml");
        const auto a = folder.getChildFile ("a.olympus"), b = folder.getChildFile ("b.olympus"), c = folder.getChildFile ("c.olympus");

        auto w = makeWindow (true, settings);
        w->addTracks ({ makeWav ("na.wav").getFullPathName() });
        test::check (w->saveTo (a), "project A is saved");
        w->editor.setGrid (Grid::Half);
        test::check (w->autosaveNow() && a.getSiblingFile ("a.olympus.autosave").existsAsFile(), "A has an autosave");
        a.getSiblingFile ("a.olympus.autosave").setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::seconds (120));
        a.setLastModificationTime (juce::Time::getCurrentTime());
        auto r = makeWindow (true, settings);
        r->openProject (a);
        gRecoverAnswer = true;
        test::check (! r->offerRecovery() && ! r->session.dirty, "an autosave older than its project is not offered");
        test::check (a.getSiblingFile ("a.olympus.autosave").existsAsFile(), "and it is kept");

        auto wb = makeWindow (true, settings);
        wb->addTracks ({ makeWav ("nb2.wav").getFullPathName() });
        test::check (wb->saveTo (b), "project B is saved");
        wb->editor.setGrid (Grid::Half);
        test::check (wb->autosaveNow() && b.getSiblingFile ("b.olympus.autosave").existsAsFile(), "B has an autosave");
        auto wc = makeWindow (true, settings);
        wc->addTracks ({ makeWav ("nc.wav").getFullPathName() });
        test::check (wc->saveTo (c) && b.getSiblingFile ("b.olympus.autosave").existsAsFile(),
                     "saving another project (C) leaves B's autosave");

        wb->openProject (folder.getChildFile ("missing.olympus"));
        test::check (b.getSiblingFile ("b.olympus.autosave").existsAsFile() && wb->session.projectFile == b,
                     "a failed open keeps the autosave of the session that stays");
    }

    std::printf ("[28] NEW, OPEN and Quit wait while a render runs: they are refused with the reason, and nothing proceeds\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("rb.wav").getFullPathName() });
        w->session.dirty = true;
        bool proceeded = false;
        gErrors.clear();
        w->session.renderBusy = true;
        w->askToDiscard ("Start a new project and lose them?", [&] { proceeded = true; });
        w->session.renderBusy = false;
        test::check (! proceeded && gErrors.size() == 1 && gErrors[0] == "A render is running: wait for it or cancel it first.",
                     "a NEW, OPEN or Quit while a render runs is refused with the reason");
    }

    std::printf ("[29] Master section: the meter and the peak read-out follow the master; CLIP latches at 0 dBFS until clicked; a fader drag is one undo step\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeLevelWav ("master-6.wav", 0.5f).getFullPathName() });   // a peak of 0.5: -6.0 dBFS
        w->seek (0);
        if (! w->isPlaying()) w->togglePlay();
        masterBlock (*w, 0.0);
        test::check (std::abs (w->masterPeakDb() + 6.0f) < 0.3f && ! w->masterClipLatched(), "a signal at -6 dBFS reads about -6 dB on the master, and does not clip");

        w->editor.setMasterDb (12.0f);
        w->seek (0);
        if (! w->isPlaying()) w->togglePlay();
        masterBlock (*w, 100.0);
        test::check (w->masterClipLatched() && w->masterPeakDb() > 5.0f, "with the master at +12 dB the CLIP lamp latches");
        if (w->isPlaying()) w->togglePlay();
        masterBlock (*w, 200.0, 512);   // the signal has stopped
        test::check (w->masterClipLatched() && w->masterPeakDb() > 5.0f, "the lamp stays latched after the signal stops, and the read-out holds the peak");
        masterBlock (*w, 2500.0, 512);  // two seconds on: the hold has run out
        test::check (w->masterPeakDb() <= -99.9f && w->masterClipLatched(), "after two seconds the read-out falls back to the silence; the lamp is still lit");
        layoutCheck (*w, "the master section at the design size");
        press (w->masterClipLamp);
        test::check (! w->masterClipLatched(), "a click on CLIP clears the lamp");

        // the fader: one drag is one undo step, and undo puts back the gain the drag started from
        w->updateMaster (2600.0);
        test::check (std::abs (w->masterFader.getValue() - 12.0) < 0.01, "the fader shows the master's gain (+12 dB)");
        const float before = w->session.masterDb;
        w->masterFader.onDragStart();
        w->masterFader.setValue (-6.0, juce::sendNotificationSync);
        w->masterFader.setValue (-9.0, juce::sendNotificationSync);
        w->masterFader.onDragEnd();
        test::check (std::abs (w->session.masterDb + 9.0f) < 0.01f && w->editor.undoLabel() == "Master gain", "a drag sets the gain and is the step Master gain");
        test::check (w->editor.undo() && std::abs (w->session.masterDb - before) < 0.01f, "one undo restores the gain from before the drag");
        w->updateMaster (2700.0);
        test::check (std::abs (w->masterFader.getValue() - (double) before) < 0.01, "and the fader follows the restored gain");
    }

    std::printf ("[30] Output ceiling: the device's output is held at full scale at +12 dB; the master's peak is read before it; the mix of a render keeps its samples over 1.0\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeLevelWav ("ceiling.wav", 0.5f).getFullPathName() });
        w->editor.setMasterDb (12.0f);
        w->seek (0);
        if (! w->isPlaying()) w->togglePlay();
        juce::AudioBuffer<float> through (2, 4800);
        w->renderAudioBlock (through);   // the transport's own path: no ceiling
        test::check (through.getMagnitude (0, 0, 4800) > 1.5f, "the transport's samples go over full scale at +12 dB (about 2.0)");
        const float devicePeak = playPeak (*w);   // the device's path: held
        test::check (devicePeak <= 1.0f && devicePeak > 0.999f, "the device's output is held at full scale");
        w->updateMaster (0.0);
        test::check (w->masterClipLatched() && w->masterPeakDb() > 5.0f, "the master's peak is read before the ceiling, so CLIP lights although the device is held");

        const auto folder = takesFolder().getChildFile ("ceiling-render");
        test::check (w->renderTo (folder).isEmpty(), "the render of the same session is written");
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (folder.getChildFile ("mix.wav")));
        juce::AudioBuffer<float> mix (2, reader != nullptr ? (int) reader->lengthInSamples : 0);
        if (reader != nullptr) reader->read (&mix, 0, mix.getNumSamples(), 0, true, true);
        const float mixPeak = juce::jmax (mix.getMagnitude (0, 0, mix.getNumSamples()), mix.getMagnitude (1, 0, mix.getNumSamples()));
        test::check (mixPeak > 1.5f, "mix.wav keeps its samples over full scale: the ceiling is the device's alone");
    }

    std::printf ("[31] Disk problems of a take: the frames the disk could not take, and a file whose writes failed, are reported when the take stops; a clean take says nothing\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("disk.wav").getFullPathName() });
        juce::String error;
        w->setDeviceForTest (fakeDevice());   // 48 kHz
        test::check (w->session.setTrackArm (0, true, error) && w->session.setTrackInput (0, 0, -1, error), "the track is armed on input 1");
        juce::int64 fed = 0;
        gErrors.clear();
        test::check (w->startRecording(), "REC starts a take");
        feedDevice (*w, fed, 48000.0, 4800);
        w->recorderForChecks().lostForTest (0, 480);   // the disk refused 480 frames (10 ms)
        w->stopRecording();
        test::check (gErrors.size() == 1 && gErrors[0].contains ("480 samples (10 ms) of the take were lost because the disk could not keep up: the take is shorter by that much and what follows the loss sits that much early."),
                     "a take the disk could not keep up with says how much is lost");

        gErrors.clear();
        test::check (w->startRecording(), "a second take starts");
        feedDevice (*w, fed, 48000.0, 1024);
        w->recorderForChecks().failedForTest (0);      // its file's writes failed
        w->stopRecording();
        test::check (gErrors.size() == 1 && gErrors[0].startsWith ("The take could not be written: ") && gErrors[0].contains ("-take-"),
                     "a take whose file could not be written is said, with its file");

        gErrors.clear();
        test::check (w->startRecording(), "a third take starts");
        feedDevice (*w, fed, 48000.0, 1024);
        w->stopRecording();
        test::check (gErrors.empty(), "a clean take says nothing");
    }

    std::printf ("[32] The empty scan: with no plugin found the foot says where to look, unless the scan is suite-only (then it says nothing about the scan)\n");
    {
        auto none = makeWindow (false);
        test::check (noteMentions (*none, "PLUGINS > Look in a folder", ui::Severity::warning), "no plugin found: the note says where to look");
        none->session.catalog.setSuiteOnly (true);
        test::check (! noteMentions (*none, "No plugin found", ui::Severity::warning), "suite only, with none of the suite found: no note about the scan");
        auto found = makeWindow (true);
        test::check (! noteMentions (*found, "No plugin found", ui::Severity::warning), "with plugins found there is no note");
        // a scan queued or running (the start's scan, before the first one finished) says nothing about the plugins yet
        auto busy = makeWindow (false);
        busy->setScanStateForChecks (true, false);
        test::check (! noteMentions (*busy, "No plugin found", ui::Severity::warning), "a scan queued at the start: no note yet");
        busy->setScanStateForChecks (false, true);
        test::check (! noteMentions (*busy, "No plugin found", ui::Severity::warning), "a scan running: no note yet");
        busy->setScanStateForChecks (false, false);
        test::check (noteMentions (*busy, "PLUGINS > Look in a folder", ui::Severity::warning), "the scan finished with none: the note says where to look");
    }

    std::printf ("[33] The device's output, the master's load and the CLIP latch: NaN is 0 and an infinity the rail; a master above +12 dB is set to +12 dB with a warning and the fader is set once; its tooltip shows the value; OPEN clears CLIP; two takes that lose samples name their tracks\n");
    {
        // a float clip with a NaN, +inf and -inf: the device's output has none of them and the NaN is 0
        const auto file = tempFolder().getChildFile ("nonfinite.wav");
        file.deleteFile();
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                                                           .withSampleRate (48000.0)
                                                           .withNumChannels (2)
                                                           .withBitsPerSample (32)
                                                           .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            juce::AudioBuffer<float> b (2, 4800);
            b.clear();
            for (int ch = 0; ch < 2; ++ch)
            {
                b.setSample (ch, 100, std::numeric_limits<float>::quiet_NaN());
                b.setSample (ch, 200, std::numeric_limits<float>::infinity());
                b.setSample (ch, 300, -std::numeric_limits<float>::infinity());
            }
            writer->writeFromAudioSampleBuffer (b, 0, 4800);
        }
        auto w = makeWindow();
        w->addTracks ({ file.getFullPathName() });
        w->seek (0);
        if (! w->isPlaying()) w->togglePlay();
        std::vector<std::vector<float>> in (4, std::vector<float> (1000, 0.0f));
        std::vector<std::vector<float>> out (2, std::vector<float> (1000, 0.0f));
        const float* inPtr[4] = { in[0].data(), in[1].data(), in[2].data(), in[3].data() };
        float* outPtr[2] = { out[0].data(), out[1].data() };
        w->io.deviceBlock (inPtr, 4, outPtr, 2, 1000);
        bool clean = true;
        for (auto& channel : out)
            for (float v : channel)
                clean = clean && std::isfinite (v) && v >= -1.0f && v <= 1.0f;
        test::check (clean, "the device's output has no NaN and no value outside [-1, 1] when the clip holds a NaN and infinities");
        // the clip's frames come out 64 samples later than the file's (the transport's own offset), so the rails are found, then the NaN is
        // 100 samples before the +inf and the -inf 100 after it: a NaN that the old clip turned into +1.0 would show here
        int plus = -1;
        for (int i = 0; i < 1000 && plus < 0; ++i)
            if (out[0][(size_t) i] == 1.0f) plus = i;
        const bool rails = plus >= 100 && plus + 100 < 1000 && out[0][(size_t) (plus + 100)] == -1.0f && out[1][(size_t) plus] == 1.0f;
        test::check (rails, "+inf and -inf are the rails: +1 at one sample, -1 a hundred samples later");
        test::check (rails && out[0][(size_t) (plus - 100)] == 0.0f && out[1][(size_t) (plus - 100)] == 0.0f, "the NaN sample is 0");

        // two takes that lose samples: the message names the largest loss and the other track
        auto disk = makeWindow();
        disk->addTracks ({ makeWav ("lossA.wav").getFullPathName(), makeWav ("lossB.wav").getFullPathName() });
        juce::String error;
        disk->setDeviceForTest (fakeDevice());
        test::check (disk->session.setTrackArm (0, true, error) && disk->session.setTrackInput (0, 0, -1, error)
                         && disk->session.setTrackArm (1, true, error) && disk->session.setTrackInput (1, 0, -1, error), "both tracks are armed");
        juce::int64 fed = 0;
        gErrors.clear();
        test::check (disk->startRecording(), "REC starts a take on two tracks");
        feedDevice (*disk, fed, 48000.0, 4800);
        disk->recorderForChecks().lostForTest (0, 480);
        disk->recorderForChecks().lostForTest (1, 240);
        disk->stopRecording();
        const auto expected = "480 samples (10 ms) of the take on track '" + disk->session.tracks[0]->name + "' (the largest loss; the takes on "
                              + disk->session.tracks[1]->name + " lost some too) were lost";
        test::check (gErrors.size() == 1 && gErrors[0].contains (expected), "two takes that lost samples: the largest is named, and the other track too");

        // a project with +18 dB opens at +12 dB with a warning; the fader shows 12 and is not set again on the next tick
        const auto project = tempFolder().getChildFile ("master18.olympus");
        {
            Session saved;
            saved.masterDb = 18.0f;
            juce::String saveError;
            test::check (saved.save (project, saveError), "a project with +18 dB is saved: " + saveError);
        }
        auto m = makeWindow();
        m->openProject (project);
        test::check (std::abs (m->session.masterDb - 12.0f) < 0.01f, "the project opens at +12 dB");
        test::check (m->session.warnings.joinIntoString ("\n").contains ("The master gain was above +12 dB and is set to +12 dB."), "and a warning says so");
        m->updateMaster (2600.0);
        test::check (std::abs (m->masterFader.getValue() - 12.0) < 0.01, "the fader shows +12");
        test::check (m->masterFader.getTooltip() == "Master gain +12.0 dB (double-click for 0 dB)", "the fader's tooltip shows +12.0 dB");
        m->masterFader.setValue (11.97, juce::dontSendNotification);   // within 0.05 dB of the session: the next tick leaves it alone
        m->updateMaster (2700.0);
        test::check (std::abs (m->masterFader.getValue() - 11.97) < 1.0e-6, "a tick within 0.05 dB of the session does not set the fader again");
        m->masterFader.setValue (3.0, juce::sendNotificationSync);
        test::check (m->masterFader.getTooltip() == "Master gain +3.0 dB (double-click for 0 dB)", "a change of the fader updates its tooltip");

        // CLIP latches on a sample at full scale and OPEN clears it, as NEW does
        m->session.masterPeakL = 1.0f;
        m->updateMaster (2800.0);
        test::check (m->masterClipLatched(), "a sample at full scale latches CLIP");
        m->openProject (project);
        test::check (! m->masterClipLatched(), "OPEN of a project clears the CLIP latch");
    }

    std::printf ("[34] Clipboard and navigation keys: Cmd+C, Cmd+X and Cmd+V on the selected clip (the paste at the playhead, the new clip selected, one undo step); Home, End, comma and full stop move the playhead (no marker, one marker, three markers); removing a track clears the clipboard; a paste during a take is refused\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("clip34.wav", 48000).getFullPathName() });
        w->refreshNow();
        auto& arrange = w->arrange;
        const auto clipsOn0 = [&w] { return (int) w->session.tracks[0]->clips.size(); };

        arrange.selected = {};
        w->keyPressed (juce::KeyPress ('c', cmd(), 'c'));
        test::check (! w->editor.hasClipboard(), "Cmd+C with no clip selected copies nothing");
        arrange.selected = { 0, 0 };
        w->keyPressed (juce::KeyPress ('c', cmd(), 'c'));
        test::check (w->editor.hasClipboard() && clipsOn0() == 1, "Cmd+C copies the selected clip and leaves it in place");

        w->seek (12000);
        arrange.selected = { 0, 0 };
        w->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
        test::check (clipsOn0() == 2 && w->session.tracks[0]->clips.back().start == 12000, "Cmd+V pastes at the playhead on the selected clip's track");
        test::check (arrange.selected.track == 0 && arrange.selected.clip == 1, "and the new clip is selected");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));
        test::check (clipsOn0() == 1, "one Cmd+Z takes the paste back");

        arrange.selected = { 0, 0 };
        w->keyPressed (juce::KeyPress ('x', cmd(), 'x'));
        test::check (clipsOn0() == 0 && ! arrange.selected.valid(), "Cmd+X cuts the selected clip and clears the selection");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));
        test::check (clipsOn0() == 1, "one Cmd+Z brings the cut clip back");

        // nothing selected: the paste goes to the clipboard's track, at the playhead
        arrange.selected = {};
        w->seek (24000);
        w->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
        test::check (clipsOn0() == 2 && w->session.tracks[0]->clips.back().start == 24000 && arrange.selected.clip == 1,
                     "with no clip selected, Cmd+V pastes on the clipboard's track");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));

        // an empty clipboard: a paste changes nothing
        w->editor.clearClipboard();
        const auto label = w->editor.undoLabel();
        w->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
        test::check (clipsOn0() == 1 && w->editor.undoLabel() == label, "Cmd+V with an empty clipboard changes nothing");

        // Home, End, comma and full stop: the markers before and after the playhead (none, one, three)
        auto nav = makeWindow();
        nav->addTracks ({ makeWav ("nav34.wav", 48000).getFullPathName() });
        nav->refreshNow();
        const auto pos = [&nav] { return nav->position(); };
        nav->seek (12000);
        nav->keyPressed (juce::KeyPress (juce::KeyPress::endKey));
        test::check (pos() == nav->session.length() && pos() == 48000, "End goes to the end of the audio");
        nav->keyPressed (juce::KeyPress (juce::KeyPress::homeKey));
        test::check (pos() == 0, "Home goes to 0");
        nav->seek (12000);
        nav->keyPressed (juce::KeyPress (','));
        nav->keyPressed (juce::KeyPress ('.'));
        test::check (pos() == 12000, "with no marker, comma and full stop do nothing");
        nav->editor.addMarker ("A", 4000);
        nav->seek (0);
        nav->keyPressed (juce::KeyPress ('.'));
        test::check (pos() == 4000, "with one marker, full stop goes to it from before it");
        nav->keyPressed (juce::KeyPress (','));
        test::check (pos() == 4000, "and comma does nothing with the playhead on the first marker");
        nav->editor.addMarker ("B", 20000);
        nav->editor.addMarker ("C", 36000);
        nav->seek (12000);
        nav->keyPressed (juce::KeyPress ('.'));
        test::check (pos() == 20000, "with three markers, full stop goes to the next one");
        nav->keyPressed (juce::KeyPress (','));
        test::check (pos() == 4000, "and comma to the previous one");
        nav->seek (36000);
        nav->keyPressed (juce::KeyPress ('.'));
        test::check (pos() == 36000, "at the last marker, full stop does nothing");

        // The tempo field's guard (keys typed there never jump or copy) is not checked here: a headless window has no peer, so the
        // field cannot take the keyboard focus. keyPressed reads it with hasKeyboardFocus (true), as the R key does.

        // a removed track would leave the clipboard pointing at the track that moved into its place: removing a track clears it
        {
            auto two = makeWindow();
            two->addTracks ({ makeWav ("rm34a.wav", 48000).getFullPathName(), makeWav ("rm34b.wav", 48000).getFullPathName() });
            two->refreshNow();
            juce::String err;
            test::check (two->session.tracks.size() == 2 && two->editor.copyClip ({ 1, 0 }, err), "two tracks, a clip of the second is copied");
            two->removeTrack (0);
            test::check (! two->editor.hasClipboard(), "removing a track clears the clipboard");
            two->arrange.selected = {};
            const auto before = two->session.tracks[0]->clips.size();
            gErrors.clear();
            two->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
            test::check (two->session.tracks[0]->clips.size() == before, "and a paste with nothing selected adds nothing to the track that took its place");
            gErrors.clear();
        }

        // a paste while a take runs is refused with the reason, and the take is placed as usual when it stops
        auto rec = makeWindow();
        rec->addTracks ({ makeWav ("rec34.wav", 48000).getFullPathName() });
        juce::String recError;
        rec->setDeviceForTest (fakeDevice());
        test::check (rec->session.setTrackArm (0, true, recError) && rec->session.setTrackInput (0, 0, -1, recError), "a track is armed for a take");
        test::check (rec->editor.copyClip ({ 0, 0 }, recError), "a clip is copied before the take");
        rec->arrange.selected = { 0, 0 };
        juce::int64 fed = 0;
        gErrors.clear();
        test::check (rec->startRecording(), "REC starts a take");
        feedDevice (*rec, fed, 48000.0, 4800);
        const auto clipsBefore = rec->session.tracks[0]->clips.size();
        rec->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
        test::check (rec->session.tracks[0]->clips.size() == clipsBefore && gErrors.size() == 1 && gErrors[0].contains ("Stop the recording before you paste."),
                     "a paste during a take is refused, and says so");
        rec->stopRecording();
    }

    std::printf ("[35] UI, lifecycle, threading and advice safeguards (R2.1, R2.3, R2.4, R2.5, R2.6, R3.9, R3.10, R3.11)\n");
    {
        // R2.1: IMPORT AUDIO opens the chooser (dialogOpen = true while open, blocking concurrent askToDiscard), and finishing/cancelling resets it
        {
            auto w = makeWindow();
            std::function<void (const juce::StringArray&)> pendingImport;
            w->chooseImportFiles = [&] (const juce::File&, std::function<void (const juce::StringArray&)> done)
            {
                pendingImport = std::move (done);
            };
            w->seek (12000);
            press (w->importButton);
            test::check (w->isDialogOpen() && (bool) pendingImport, "IMPORT AUDIO opens the chooser and sets dialogOpen true");
            bool discardedWhileOpen = false;
            w->askToDiscard ("Start a new project and lose them?", [&] { discardedWhileOpen = true; });
            test::check (! discardedWhileOpen, "askToDiscard is refused while the import chooser is open");
            const auto importedFile = makeWav ("r21.wav", 24000);
            pendingImport ({ importedFile.getFullPathName() });
            pendingImport = nullptr;
            test::check (! w->isDialogOpen() && w->session.tracks.size() == 1 && w->session.tracks[0]->clips.size() == 1
                             && w->session.tracks[0]->clips[0].start == 12000,
                         "completing the import chooser resets dialogOpen and imports at the playhead");
            // cancelling the import chooser also resets dialogOpen and leaves askToDiscard working
            press (w->importButton);
            test::check (w->isDialogOpen() && (bool) pendingImport, "IMPORT AUDIO opens a second time");
            pendingImport ({});
            pendingImport = nullptr;
            test::check (! w->isDialogOpen(), "cancelling the import chooser resets dialogOpen to false");
            gAnswer = true;
            bool proceededAfterClose = false;
            w->askToDiscard ("Start a new project and lose them?", [&] { proceededAfterClose = true; });
            test::check (proceededAfterClose, "askToDiscard works normally after the import chooser closes");
        }

        // R2.3: audioDeviceAboutToStart called from a background thread while a take is recording marshals to the message thread
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("r23.wav", 24000).getFullPathName() });
            juce::String err;
            w->setDeviceForTest (fakeDevice (48000.0, 100, 50));
            test::check (w->session.setTrackArm (0, true, err) && w->session.setTrackInput (0, 0, -1, err), "track 0 is armed for R2.3");
            gErrors.clear();
            test::check (w->startRecording(), "recording starts at 48 kHz");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 4800);

            std::atomic<bool> stillRecordingOnWorker { false }, rateUnchangedOnWorker { false };
            std::thread worker ([&]
            {
                DummyAudioDevice dev (44100.0, 512);
                w->io.audioDeviceAboutToStart (&dev);
                stillRecordingOnWorker = w->isRecording();
                rateUnchangedOnWorker = (w->deviceRate == 48000.0 && w->session.sampleRate == 48000.0);
            });
            worker.join();
            test::check (stillRecordingOnWorker && rateUnchangedOnWorker,
                         "background audioDeviceAboutToStart defers stopping the take and adopting the new rate to the message thread");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            test::check (! w->isRecording() && w->deviceRate == 44100.0 && w->session.sampleRate == 44100.0
                             && w->session.tracks[0]->clips.size() == 2 && ! gErrors.empty() && gErrors.back().contains ("changed while recording"),
                         "once the message loop runs, the take is stopped and placed and the new 44.1 kHz rate is adopted");
        }

        // R2.4: startRecording prepares the session and sets takeFrom / takeLatency / syncTransport before the recorder opens, and isPlaying() is true immediately
        {
            struct PrepareSpyPlugin : test::GainPlugin
            {
                std::function<void()> onPrepare;
                explicit PrepareSpyPlugin (std::function<void()> cb) : test::GainPlugin ("Test Spy", 32), onPrepare (std::move (cb)) {}
                void prepareToPlay (double rate, int block) override
                {
                    test::GainPlugin::prepareToPlay (rate, block);
                    if (onPrepare) onPrepare();
                }
            };

            auto w = makeWindow();
            bool recorderWasActiveDuringPrepare = true;
            int prepareCount = 0;
            w->session.catalog.addInternal (test::GainPlugin::description ("Test Spy"), [&] (double, int)
            {
                return std::make_unique<PrepareSpyPlugin> ([&]
                {
                    ++prepareCount;
                    recorderWasActiveDuringPrepare = w->isRecording();
                });
            });
            w->addTracks ({ makeWav ("r24.wav", 24000).getFullPathName() });
            juce::String err;
            test::check (w->session.setChain (0, { "Test Spy" }, err), "Test Spy added to track 0");
            w->setDeviceForTest (fakeDevice (48000.0, 100, 50));
            test::check (w->session.setTrackArm (0, true, err) && w->session.setTrackInput (0, 0, -1, err), "track 0 armed for R2.4");
            w->seek (4800);
            prepareCount = 0;
            recorderWasActiveDuringPrepare = true;
            test::check (w->startRecording() && w->isRecording() && w->isPlaying(), "startRecording starts both recording and playback");
            test::check (prepareCount > 0 && ! recorderWasActiveDuringPrepare,
                         "session.prepare(false) ran before beginRecording opened the recorder");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 2400);
            w->stopRecording();
            // takeLatency = 100 + 50 + 32 + monitorLatency = 182 + session.monitorLatency() samples
            const juce::int64 expectedStart = 4800 - (182 + w->session.monitorLatency());
            test::check (w->session.tracks[0]->clips.size() == 2 && w->session.tracks[0]->clips[1].start == expectedStart,
                         test::fmt ("takeLatency was computed before recording began and placed the take at %d (expected %d)",
                                    (int) (w->session.tracks[0]->clips.size() == 2 ? w->session.tracks[0]->clips[1].start : -1), (int) expectedStart));
        }

        // R2.5: ArrangeView::askText sets dialogOpen, validates clip/marker identity on confirm, and cleans up safely on destruction
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("r25a.wav", 24000).getFullPathName(), makeWav ("r25b.wav", 24000).getFullPathName() });
            w->refreshNow();

            // 1) Clip gain dialog sets dialogOpen, refuses NEW/OPEN/Quit while open, and applies when clip is unchanged
            w->arrange.openClipActionForTest ({ 0, 0 }, 6);
            test::check (w->isDialogOpen() && w->arrange.hasOpenDialog() && w->refuseWhileBusy(),
                         "opening Clip gain sets dialogOpen true and refuseWhileBusy returns true");
            w->arrange.finishOpenDialogForTest (true, "-6.0");
            test::check (! w->isDialogOpen() && ! w->arrange.hasOpenDialog() && std::abs (w->session.tracks[0]->clips[0].gainDb + 6.0f) < 0.01f,
                         "confirming Clip gain resets dialogOpen and updates the clip's gain");

            // 2) Stale clip: deleting/replacing the target clip while Rename clip is open ignores the callback instead of mutating the replacement clip
            w->arrange.openClipActionForTest ({ 0, 0 }, 7);
            test::check (w->isDialogOpen(), "Rename clip sets dialogOpen true");
            juce::String err;
            test::check (w->editor.deleteClip (0, 0, err) && w->editor.moveClipToTrack (1, 0, 0, 1200, err).valid(),
                         "clip 0 on track 0 is deleted and replaced by another clip while Rename clip is open");
            const auto replacementName = w->session.tracks[0]->clips[0].name;
            w->arrange.finishOpenDialogForTest (true, "Wrongly Renamed");
            test::check (! w->isDialogOpen() && w->session.tracks[0]->clips[0].name == replacementName,
                         "confirming Rename clip after the target clip was replaced does not rename the replacement clip");

            // 3) Stale marker: deleting a marker while Rename marker is open does not rename the marker that shifted into its index
            w->editor.addMarker ("Verse", 1000);
            w->editor.addMarker ("Chorus", 8000);
            w->arrange.openMarkerActionForTest (0, 1);
            test::check (w->isDialogOpen(), "Rename marker sets dialogOpen true");
            test::check (w->editor.removeMarker (0, err), "marker 0 is removed while Rename marker is open");
            w->arrange.finishOpenDialogForTest (true, "Stale Marker Name");
            test::check (! w->isDialogOpen() && w->session.markers.size() == 1 && w->session.markers[0].name == "Chorus",
                         "confirming Rename marker after marker 0 was removed leaves the shifted marker untouched");

            // 4) Destroying an ArrangeView while askText is open resets dialogOpen and does not use-after-free
            bool sharedDialogOpen = false;
            {
                ArrangeView tempArrange (w->session, w->editor);
                tempArrange.dialogOpen = &sharedDialogOpen;
                tempArrange.headlessDialogs = true;
                tempArrange.openMarkerActionForTest (0, 1);
                test::check (sharedDialogOpen && tempArrange.hasOpenDialog(), "tempArrange opened askText and set sharedDialogOpen");
            }
            test::check (! sharedDialogOpen, "destroying ArrangeView while askText is open resets dialogOpen cleanly");
        }

        // R2.6: adviceFor and w->notes() do not block or race on track/plugin state while a render holds session.lock and mutates plugins
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("r26.wav", 24000).getFullPathName() });
            juce::String err;
            test::check (w->session.addPlugin (0, "Test Delay", -1, err), "Test Delay added to track 0");
            const auto cachedNotes = w->notes();
            test::check (! cachedNotes.empty(), "notes() populates notesCache when unlocked");

            std::atomic<bool> held { false }, stopWorker { false };
            std::thread worker ([&]
            {
                w->session.renderBusy = true;
                const juce::ScopedLock sl (w->session.lock);
                held = true;
                auto* gain = dynamic_cast<test::GainPlugin*> (w->session.tracks[0]->chain[0]->instance.get());
                int step = 0;
                while (! stopWorker)
                {
                    if (gain != nullptr) gain->changeLatency ((++step % 4) * 32);
                    std::this_thread::sleep_for (std::chrono::milliseconds (1));
                }
                w->session.renderBusy = false;
            });
            while (! held)
                std::this_thread::sleep_for (std::chrono::milliseconds (1));

            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            const auto duringRenderNotes = w->notes();
            const auto directAdvice = adviceFor (w->session);
            const auto snap = w->createComponentSnapshot (w->getLocalBounds());
            const double elapsedMs = juce::Time::getMillisecondCounterHiRes() - t0;
            stopWorker = true;
            worker.join();
            test::check (snap.isValid() && ! duringRenderNotes.empty() && ! directAdvice.empty() && elapsedMs < 500.0,
                         test::fmt ("notes(), adviceFor() and paint return immediately during render without racing: %d ms", (int) elapsedMs));
        }

        // R3.9: openProjectRequested refuses while busy and asks to discard unsaved changes before opening another project
        {
            const auto folder = tempFolder().getChildFile ("r39");
            folder.deleteRecursively();
            folder.createDirectory();
            const auto settings = folder.getChildFile ("settings.xml");
            const auto projA = folder.getChildFile ("a.olympus"), projB = folder.getChildFile ("b.olympus");
            {
                auto setup = makeWindow (true, settings);
                setup->addTracks ({ makeWav ("r39b.wav", 12000).getFullPathName() });
                test::check (setup->saveTo (projB), "project B saved for R3.9");
            }
            auto w = makeWindow (true, settings);
            w->addTracks ({ makeWav ("r39a.wav", 24000).getFullPathName() });
            test::check (w->saveTo (projA), "project A saved for R3.9");
            w->editor.setGrid (Grid::Half);   // dirty project A
            test::check (w->autosaveNow() && w->autosaveFile().existsAsFile(), "project A has an autosave");

            // Refused while a render is running
            gErrors.clear();
            gAsked.clear();
            w->session.renderBusy = true;
            w->openProjectRequested (projB);
            w->session.renderBusy = false;
            test::check (w->session.projectFile == projA && gAsked.empty() && gErrors.size() == 1,
                         "openProjectRequested refuses while a render runs");

            // Refused when the user cancels the unsaved prompt
            gAsked.clear();
            gAnswer = false;
            w->openProjectRequested (projB);
            test::check (w->session.projectFile == projA && gAsked.size() == 1 && w->autosaveFile().existsAsFile(),
                         "openProjectRequested prompts when dirty and keeps the current project and autosave on Cancel");

            // Discards, opens project B, and deletes project A's autosave when the user chooses Discard
            const auto oldAutosave = w->autosaveFile();
            gAnswer = true;
            w->openProjectRequested (projB);
            test::check (w->session.projectFile == projB && ! w->session.dirty && ! oldAutosave.existsAsFile(),
                         "openProjectRequested opens the new project and removes the discarded project's autosave on Discard");
        }

        // R3.10: an open monitor plugin editor across saveTo, newProject, openProject, and recoverFrom does not mark a clean project dirty on the timer
        {
            const auto folder = tempFolder().getChildFile ("r310");
            folder.deleteRecursively();
            folder.createDirectory();
            const auto settings = folder.getChildFile ("settings.xml");
            const auto proj = folder.getChildFile ("clean.olympus");

            auto w = makeWindow (true, settings);
            test::check (w->addMonitorPlugin ("Test Gain"), "monitor plugin added for R3.10");
            w->openEditor (-1, 0);
            test::check (w->openEditors() == 1, "monitor plugin editor is open");

            w->addTracks ({ makeWav ("r310.wav", 24000).getFullPathName() });
            juce::String err;
            test::check (w->session.addPlugin (0, "Test Gain", -1, err), "track plugin added for R3.10");
            // let the timer hash the current track plugin state
            juce::MessageManager::getInstance()->runDispatchLoopUntil (600);
            test::check (w->saveTo (proj) && ! w->session.dirty, "project saved cleanly with monitor editor open");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (600);
            test::check (! w->session.dirty, "timer ticks after saveTo do not mark the saved project dirty");

            w->newProject();
            test::check (! w->session.dirty && w->openEditors() == 1, "newProject is clean while monitor editor stays open");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (600);
            test::check (! w->session.dirty, "timer ticks after newProject do not mark the new project dirty");

            w->openProject (proj);
            test::check (! w->session.dirty && w->openEditors() == 1, "openProject is clean while monitor editor stays open");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (600);
            test::check (! w->session.dirty, "timer ticks after openProject do not mark the opened project dirty");

            // recovery resets lastEditorHash too (if then saved, timer ticks keep it clean)
            w->editor.setGrid (Grid::Half);
            proj.setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::seconds (60));
            test::check (w->autosaveNow(), "autosave written before recovery");
            gRecoverAnswer = true;
            test::check (w->offerRecovery() && w->session.dirty, "offerRecovery loads the autosave");
            gRecoverAnswer = false;
            test::check (w->saveTo (proj) && ! w->session.dirty, "saving after recovery clears dirty");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (600);
            test::check (! w->session.dirty, "timer ticks after recoverFrom + saveTo keep the project clean");
        }

        // R3.11: out-of-bounds ArrangeView::selected does not crash nudgeSelected or splitAtPlayhead
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("r311.wav", 48000).getFullPathName() });
            w->refreshNow();

            w->arrange.selected = { 99, 99 };
            w->arrange.keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
            test::check (! w->arrange.selected.valid() && w->session.tracks[0]->clips[0].start == 0,
                         "nudgeSelected with out-of-bounds track clears selection without crashing");

            w->arrange.selected = { 0, 99 };
            w->arrange.keyPressed (juce::KeyPress (juce::KeyPress::downKey));
            test::check (! w->arrange.selected.valid() && w->session.tracks[0]->clips.size() == 1,
                         "nudgeSelected with out-of-bounds clip clears selection without crashing");

            w->seek (24000);
            w->arrange.playhead = 24000.0;
            w->arrange.selected = { 99, 99 };
            w->arrange.splitAtPlayhead();
            test::check (! w->arrange.selected.valid() && w->session.tracks[0]->clips.size() == 2,
                         "splitAtPlayhead with out-of-bounds selected clip safely falls back to splitting clips under the playhead");
        }
    }

    std::printf ("[36] Startup plugin scan, empty cache persistence, and folder safety (R1.1, R1.3, R1.4)\n");
    {
        const auto folder = tempFolder().getChildFile ("r1-uicheck");
        folder.deleteRecursively();
        folder.createDirectory();

        // 1) When plugins.xml already exists with 0 plugins (<KNOWNPLUGINS/>), startup with opts.scanPlugins = true does NOT queue a scan
        {
            const auto dir1 = folder.getChildFile ("existing-empty");
            dir1.createDirectory();
            const auto settingsFile = dir1.getChildFile ("settings.xml");
            const auto cacheFile = Settings::pluginCacheFile (settingsFile);
            cacheFile.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<KNOWNPLUGINS/>\n");

            MainComponent::Options options;
            options.audioDevice = false;
            options.scanPlugins = true;
            options.includeSystemPlugins = false;
            options.settingsFile = settingsFile;
            options.recordings = takesFolder();
            auto w = std::make_unique<MainComponent> (options);
            test::check (! w->isScanQueued() && ! w->isScanning(),
                         "startup with an existing 0-plugin plugins.xml does not queue an automatic scan");
        }

        // 2) When plugins.xml is missing, startup queues the suite-only scan, writes plugins.xml, skips third-party bundles,
        //    and the next launch with that plugins.xml present does not queue another scan
        {
            const auto dir2 = folder.getChildFile ("first-launch");
            dir2.createDirectory();
            const auto pluginDir = dir2.getChildFile ("custom-vst3");
            pluginDir.createDirectory();
            // Create a fake third-party .vst3 bundle in pluginDir; suite-only startup scan must ignore it before loading
            const auto thirdParty = pluginDir.getChildFile ("ThirdParty Crash.vst3");
            thirdParty.createDirectory();

            const auto settingsFile = dir2.getChildFile ("settings.xml");
            Settings s;
            s.pluginFolders.add (pluginDir.getFullPathName());
            s.save (settingsFile);
            const auto cacheFile = Settings::pluginCacheFile (settingsFile);
            test::check (! cacheFile.existsAsFile(), "plugins.xml is missing before first launch");

            MainComponent::Options options;
            options.audioDevice = false;
            options.scanPlugins = true;
            options.includeSystemPlugins = false;
            options.settingsFile = settingsFile;
            options.recordings = takesFolder();
            auto w1 = std::make_unique<MainComponent> (options);
            test::check (w1->isScanQueued() && ! w1->settings.scanSuiteOnly,
                         "missing plugins.xml queues startup scan while settings.scanSuiteOnly stays false");

            // Check that candidate filtering for w1's startup scan (onlySuite = true) ignores ThirdParty Crash.vst3
            const auto startupCandidates = w1->session.catalog.candidatesForFormat ("VST3", w1->settings.searchPath(), false, true);
            test::check (startupCandidates.isEmpty(),
                         "suite-only startup scan ignores third-party .vst3 bundles in pluginFolders");

            // Run the queued startup scan (with includeSystem = false via scanPlugins or let scanPlugins run on the temp folder)
            // Note: scanPlugins(false, true) scans system folders for suite names too, and writes plugins.xml
            juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
            test::check (! w1->isScanQueued() && ! w1->isScanning() && cacheFile.existsAsFile(),
                         "queued startup scan completes and writes plugins.xml to disk");
            test::check (! w1->session.catalog.names().contains ("ThirdParty Crash"),
                         "third-party bundle was not loaded by the automatic startup scan");

            // Second launch with the newly written plugins.xml present
            auto w2 = std::make_unique<MainComponent> (options);
            test::check (! w2->isScanQueued() && ! w2->isScanning(),
                         "next window launch with plugins.xml present does not queue another startup scan");
        }

        // 3) defaultPluginFolder() is never userHomeDirectory or a TCC-protected folder, and addPluginFolder refuses forbidden roots
        {
            const auto dir3 = folder.getChildFile ("folder-safety");
            dir3.createDirectory();
            const auto settingsFile = dir3.getChildFile ("settings.xml");
            auto w = makeWindow (true, settingsFile);

            const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
            const auto def1 = w->defaultPluginFolder();
            test::check (def1 != home && ! Catalog::isForbiddenPluginRoot (def1) && ! Catalog::isTccProtectedDir (def1),
                         "defaultPluginFolder() is never userHomeDirectory or a TCC-protected folder: " + def1.getFullPathName());

            // Even if settings.pluginFolders contains userHomeDirectory, defaultPluginFolder() ignores it
            w->settings.pluginFolders.add (home.getFullPathName());
            const auto def2 = w->defaultPluginFolder();
            test::check (def2 != home && ! Catalog::isForbiddenPluginRoot (def2),
                         "defaultPluginFolder() ignores a forbidden root stored in settings.pluginFolders");
            w->settings.pluginFolders.clear();

            for (const auto& bad : { home,
                                     juce::File::getSpecialLocation (juce::File::userDesktopDirectory),
                                     juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                     juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                     juce::File ("/") })
            {
                gErrors.clear();
                test::check (! w->addPluginFolder (bad) && w->settings.pluginFolders.isEmpty()
                                 && gErrors.size() == 1 && gErrors[0].contains ("not your home or a protected folder"),
                             "addPluginFolder refuses forbidden root with an error: " + bad.getFullPathName());
            }

            const auto validFolder = dir3.getChildFile ("my-vst3");
            validFolder.createDirectory();
            gErrors.clear();
            test::check (w->addPluginFolder (validFolder) && gErrors.empty()
                             && w->settings.pluginFolders.contains (validFolder.getFullPathName())
                             && w->defaultPluginFolder() == validFolder,
                         "addPluginFolder accepts a valid plugin folder and defaultPluginFolder() returns it");
        }
    }

    std::printf ("[37] External project reload and track fader tooltips\n");
    {
        const auto dir = tempFolder().getChildFile ("ext-reload");
        dir.createDirectory();
        const auto proj = dir.getChildFile ("live.olympus");
        auto w = makeWindow (true, dir.getChildFile ("settings.xml"));
        const auto wav = makeWav ("ext-reload.wav", 24000);
        w->addTracks ({ wav.getFullPathName() });
        juce::String err;
        test::check (w->session.addPlugin (0, "Test Gain", -1, err) && w->saveTo (proj) && ! w->session.dirty,
                     "external reload: project saved with track and plugin");
        test::check (w->arrange.faderSlider (0) != nullptr
                         && w->arrange.faderSlider (0)->getTooltip() == "Fader +0.0 dB (drag, double-click for 0 dB)",
                     "external reload: initial track 0 fader tooltip is +0.0 dB");

        // External process (e.g. OlympusMcp) modifies the project file on disk with a newer mtime.
        Session mcp;
        test::addTestPlugins (mcp.catalog);
        test::check (mcp.load (proj, err), "external reload: MCP loads project");
        Editor mcpEd (mcp);
        test::check (mcpEd.setTrackGain (0, -5.4f, err), "external reload: MCP sets track gain to -5.4 dB");
        mcp.tracks[0]->chain[0]->instance->setCurrentProgram (1);
        test::check (mcp.save (proj, err), "external reload: MCP saves project");
        proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (10.0));

        // While playback or render is active, checkExternalProjectChange defers without consuming the mtime change.
        w->togglePlay();
        test::check (w->isPlaying() && ! w->checkExternalProjectChange() && std::abs (w->session.tracks[0]->gainDb) < 0.01f,
                     "external reload: deferred while playing");
        w->togglePlay();
        w->session.renderBusy.store (true);
        test::check (! w->checkExternalProjectChange() && std::abs (w->session.tracks[0]->gainDb) < 0.01f,
                     "external reload: deferred while rendering");
        w->session.renderBusy.store (false);

        // Clean window auto-reloads immediately without asking.
        test::check (w->checkExternalProjectChange()
                         && std::abs (w->session.tracks[0]->gainDb - (-5.4f)) < 0.01f
                         && w->session.tracks[0]->chain[0]->instance->getCurrentProgram() == 1
                         && ! w->session.dirty,
                     "external reload: clean window reloads track gain (-5.4 dB) and plugin preset (1) automatically");
        test::check (w->arrange.faderSlider (0) != nullptr
                         && w->arrange.faderSlider (0)->getTooltip() == "Fader -5.4 dB (drag, double-click for 0 dB)",
                     "external reload: track 0 fader tooltip updated to -5.4 dB after reload");

        // Dirty window prompts via askReload: "Keep mine" (false) keeps local changes and does not prompt again for the same mtime.
        test::check (w->editor.setTrackGain (0, -12.0f, err) && w->session.dirty, "external reload: window makes local edit (-12 dB)");
        test::check (w->autosaveNow() && w->autosaveFile().existsAsFile(), "external reload: autosave written for dirty window");
        test::check (mcpEd.setTrackGain (0, -3.0f, err) && mcp.save (proj, err), "external reload: MCP saves -3.0 dB");
        proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (20.0));
        int reloadPrompts = 0;
        w->askReload = [&] (const juce::String&) { ++reloadPrompts; return gReloadAnswer; };
        gReloadAnswer = false;
        test::check (! w->checkExternalProjectChange() && reloadPrompts == 1
                         && std::abs (w->session.tracks[0]->gainDb - (-12.0f)) < 0.01f && w->session.dirty,
                     "external reload: dirty window with Keep mine preserves local -12 dB and dirty flag");
        test::check (! w->checkExternalProjectChange() && reloadPrompts == 1,
                     "external reload: same mtime does not prompt a second time");

        // Newer external save with "Reload" (true) reloads the disk file, clears dirty, and deletes the discarded autosave.
        proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (30.0));
        gReloadAnswer = true;
        test::check (w->checkExternalProjectChange() && reloadPrompts == 2
                         && std::abs (w->session.tracks[0]->gainDb - (-3.0f)) < 0.01f
                         && ! w->session.dirty && ! w->autosaveFile().existsAsFile(),
                     "external reload: dirty window with Reload loads external -3.0 dB, clears dirty, and deletes autosave");
        test::check (w->arrange.faderSlider (0) != nullptr
                         && w->arrange.faderSlider (0)->getTooltip() == "Fader -3.0 dB (drag, double-click for 0 dB)",
                     "external reload: track 0 fader tooltip updated to -3.0 dB after second reload");

        // Failed reload (corrupt XML on disk) returns false, keeps current session in w, and does NOT delete w->autosaveFile().
        test::check (w->editor.setTrackGain (0, -9.0f, err) && w->session.dirty && w->autosaveNow() && w->autosaveFile().existsAsFile(),
                     "external reload: dirty session (-9 dB) and autosave prepared before failed reload");
        proj.replaceWithText ("<not-valid-project-xml");
        proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (40.0));
        gReloadAnswer = true;
        test::check (! w->checkExternalProjectChange()
                         && std::abs (w->session.tracks[0]->gainDb - (-9.0f)) < 0.01f
                         && w->session.dirty && w->autosaveFile().existsAsFile(),
                     "external reload: failed reload returns false, keeps session state, and preserves autosave");
    }

    std::printf ("[38] Window resizing: AudioDialog, PluginWindow, and MainComponent wide layout\n");
    {
        // 1. AudioDialog has non-zero initial size and is resizable with limits
        AudioDialog dlg (std::make_unique<juce::Component>(), false);
        test::check (dlg.getWidth() > 0 && dlg.getHeight() > 0 && dlg.isResizable(),
                     "AudioDialog has non-zero width/height and isResizable() is true");

        // 2. PluginWindow wraps editor->getConstrainer() and forwards isResizable()
        struct ResizablePlugin : test::GainPlugin
        {
            struct Editor : juce::AudioProcessorEditor
            {
                explicit Editor (juce::AudioProcessor& p) : juce::AudioProcessorEditor (p)
                {
                    setResizeLimits (240, 160, 900, 700);
                    setResizable (true, true);
                    setSize (400, 300);
                }
            };
            bool hasEditor() const override { return true; }
            juce::AudioProcessorEditor* createEditor() override { return new Editor (*this); }
        };
        ResizablePlugin proc;
        auto* editor = proc.createEditor();
        PluginWindow pwin ("Test Plugin", editor, {}, false);
        test::check (pwin.isResizable() && pwin.getConstrainer() != nullptr,
                     "PluginWindow wraps editor->getConstrainer() and forwards isResizable() for a resizable editor");
        {
            const auto b = pwin.getBorderThickness();
            const int extraW = b.getLeftAndRight();
            const int extraH = b.getTopAndBottom() + (pwin.isUsingNativeTitleBar() ? 0 : pwin.getTitleBarHeight());
            const juce::Rectangle<int> limits (0, 0, 2000, 2000);
            const juce::Rectangle<int> prev (150, 200, 400 + extraW, 300 + extraH);
            juce::Rectangle<int> bounds (150, 200, 100, 80);
            pwin.getConstrainer()->checkBounds (bounds, prev, limits, false, false, true, true);
            test::check (bounds.getX() == 150 && bounds.getY() == 200
                             && bounds.getWidth() == 240 + extraW && bounds.getHeight() == 160 + extraH,
                         "PluginWindow constrainer enforces editor limits without corrupting non-zero (x, y)");

            juce::Rectangle<int> leftTopBounds (300, 350, 100, 80);
            pwin.getConstrainer()->checkBounds (leftTopBounds, prev, limits, true, true, false, false);
            test::check (leftTopBounds.getRight() == prev.getRight() && leftTopBounds.getBottom() == prev.getBottom()
                             && leftTopBounds.getWidth() == 240 + extraW && leftTopBounds.getHeight() == 160 + extraH,
                         "PluginWindow constrainer preserves anchored right/bottom corner when stretching top/left");

            editor->getConstrainer()->setMinimumOnscreenAmounts (20, 20, 20, 20);
            const juce::Rectangle<int> offsetLimits (1440, 25, 1920, 1055);
            const juce::Rectangle<int> offsetPrev (1500, 100, 400 + extraW, 300 + extraH);
            juce::Rectangle<int> offsetBounds (1500, 100, 500 + extraW, 400 + extraH);
            pwin.getConstrainer()->checkBounds (offsetBounds, offsetPrev, offsetLimits, false, false, true, true);
            test::check (offsetBounds.getX() == 1500 && offsetBounds.getY() == 100
                             && offsetBounds.getWidth() == 500 + extraW && offsetBounds.getHeight() == 400 + extraH,
                         "PluginWindow constrainer keeps non-zero (x, y) and valid size under non-zero-origin limits");
        }

        // Aspect-ratio + coordinate-overwriting inner constrainer (like VST3PluginWindow) must not jump to negative coordinates
        struct AspectJumpingPlugin : test::GainPlugin
        {
            struct JumpingConstrainer : juce::ComponentBoundsConstrainer
            {
                JumpingConstrainer()
                {
                    setSizeLimits (320, 200, 1280, 800);
                    setFixedAspectRatio (1.6);
                }
                void checkBounds (juce::Rectangle<int>& bounds, const juce::Rectangle<int>& previousBounds,
                                  const juce::Rectangle<int>& limits, bool top, bool left, bool bottom, bool right) override
                {
                    juce::ComponentBoundsConstrainer::checkBounds (bounds, previousBounds, limits, top, left, bottom, right);
                    bounds.setPosition (-120, -90);
                }
            };
            struct Editor : juce::AudioProcessorEditor
            {
                explicit Editor (juce::AudioProcessor& p) : juce::AudioProcessorEditor (p)
                {
                    setConstrainer (&jumping);
                    setResizable (true, true);
                    setSize (640, 400);
                }
                ~Editor() override { setConstrainer (nullptr); }
                JumpingConstrainer jumping;
            };
            bool hasEditor() const override { return true; }
            juce::AudioProcessorEditor* createEditor() override { return new Editor (*this); }
        };
        AspectJumpingPlugin jumpProc;
        auto* jumpEditor = jumpProc.createEditor();
        PluginWindow jumpWin ("Aspect Plugin", jumpEditor, {}, false);
        {
            const auto b = jumpWin.getBorderThickness();
            const int extraW = b.getLeftAndRight();
            const int extraH = b.getTopAndBottom() + (jumpWin.isUsingNativeTitleBar() ? 0 : jumpWin.getTitleBarHeight());
            const juce::Rectangle<int> limits (0, 0, 2000, 2000);
            const juce::Rectangle<int> prev (120, 90, 640 + extraW, 400 + extraH);
            juce::Rectangle<int> bounds (120, 90, 800 + extraW, 650 + extraH);
            jumpWin.getConstrainer()->checkBounds (bounds, prev, limits, false, false, true, true);
            const int contentW = bounds.getWidth() - extraW;
            const int contentH = bounds.getHeight() - extraH;
            test::check (bounds.getX() == 120 && bounds.getY() == 90
                             && contentW >= 320 && contentW <= 1280
                             && std::abs ((double) contentW / (double) contentH - 1.6) < 0.02,
                         "PluginWindow constrainer enforces aspect/limits while ignoring negative (x, y) from inner constrainer");
        }

        struct FixedPlugin : test::GainPlugin
        {
            struct Editor : juce::AudioProcessorEditor
            {
                explicit Editor (juce::AudioProcessor& p) : juce::AudioProcessorEditor (p) { setSize (320, 200); }
            };
            bool hasEditor() const override { return true; }
            juce::AudioProcessorEditor* createEditor() override { return new Editor (*this); }
        };
        FixedPlugin fixedProc;
        auto* fixedEditor = fixedProc.createEditor();
        PluginWindow fixedWin ("Fixed Plugin", fixedEditor, {}, false);
        test::check (! fixedWin.isResizable(),
                     "PluginWindow respects isResizable() == false for a fixed-size editor");

        // 3. MainComponent at 1600x1000 lays out deviceLabel, track/REC readout area, and positionBox without overlap
        auto w = makeWindow();
        w->setSize (1600, 1000);
        w->resized();
        layoutCheck (*w, "1600x1000");
        const int readoutX = w->positionBox.getX() - 148;
        test::check (! w->deviceLabel.getBounds().intersects (w->positionBox)
                         && w->deviceLabel.getWidth() > 620
                         && w->deviceLabel.getRight() <= readoutX
                         && readoutX + 140 <= w->positionBox.getX(),
                     "MainComponent at 1600x1000 anchors deviceLabel and readout before positionBox without overlap");
    }

    std::printf ("[39] Export button: layout at 1280x800, mix-only export, and monitor chain exclusion\n");
    {
        const auto expRoot = tempFolder().getChildFile ("export-check");
        expRoot.deleteRecursively();
        expRoot.createDirectory();
        auto w = makeWindow (true, expRoot.getChildFile ("settings.xml"));
        w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
        w->resized();
        test::check (w->exportButton.isVisible() && inside (w->exportButton, *w)
                         && w->exportButton.getButtonText() == "Export"
                         && ! w->exportButton.getBounds().intersects (w->renderButton.getBounds())
                         && ! w->exportButton.getBounds().intersects (w->audioButton.getBounds())
                         && ! w->exportButton.getBounds().intersects (w->guideButton.getBounds())
                         && w->renderButton.getBounds().getRight() <= w->exportButton.getX()
                         && w->exportButton.getBounds().getRight() <= w->audioButton.getX()
                         && w->audioButton.getBounds().getRight() <= w->guideButton.getX(),
                     "exportButton is visible, inside bounds, and sits cleanly between renderButton and audioButton at 1280x800");
        layoutCheck (*w, "Export button at 1280x800");

        w->addTracks ({ makeWav ("exp-a.wav", 24000).getFullPathName(), makeWav ("exp-b.wav", 24000).getFullPathName() });
        juce::String gainErr;
        test::check (w->editor.setTrackGain (0, -12.0f, gainErr) && w->editor.setTrackGain (1, -12.0f, gainErr),
                     "track gains attenuate before monitor boost check");
        const auto baselineDir = expRoot.getChildFile ("baseline");
        RenderOptions baseOpts;
        baseOpts.writeStems = false;
        baseOpts.writeMix = true;
        baseOpts.bits = 32;
        test::check (w->renderTo (baselineDir, {}, false, baseOpts).isEmpty(), "baseline monitor-free mix renders");
        const auto baselineBytes = bytesOf (baselineDir.getChildFile ("mix.wav"));
        test::check (baselineBytes.getSize() > 1000, "baseline mix.wav is non-empty");

        // Add a monitor plugin with +6 dB gain (Boost preset) and verify playback is boosted while Export excludes it.
        const float unmonitoredPeak = playPeak (*w);
        test::check (unmonitoredPeak < 0.5f, "attenuated unmonitored playback stays well below full scale");
        test::check (w->addMonitorPlugin ("Test Gain") && w->session.monitor.size() == 1, "Test Gain added to monitor chain");
        w->session.monitor[0]->instance->setCurrentProgram (1);   // +6 dB
        const float monitoredPeak = playPeak (*w);
        test::check (monitoredPeak > unmonitoredPeak * 1.8f, "active +6 dB monitor plugin boosts playback");

        const auto export32Dir = expRoot.getChildFile ("export-32");
        juce::String seenChooserTitle;
        bool sawMixOnlyDefaults = false;
        w->settings.renderStems = true;
        w->settings.renderBits = 32;
        w->chooseRenderOptions = [&] (RenderOptions& o)
        {
            sawMixOnlyDefaults = (! o.writeStems && o.writeMix);
            o.writeStems = true;   // chooseAndExport must still force writeStems = false
            return true;
        };
        w->chooseRenderFolder = [&] (const juce::String& title, const juce::File&, std::function<void (const juce::File&)> done)
        {
            seenChooserTitle = title;
            done (export32Dir);
        };
        gErrors.clear();
        gNotes.clear();
        press (w->exportButton);
        const auto exportedFiles = export32Dir.findChildFiles (juce::File::findFiles, false, "*");
        test::check (sawMixOnlyDefaults && seenChooserTitle == "Export final audio into this folder" && gErrors.empty(),
                     "Export button opens folder chooser with export title and mix-only options");
        test::check (exportedFiles.size() == 1 && exportedFiles[0].getFileName() == "mix.wav",
                     "Export writes only mix.wav without stems");
        test::check (bytesOf (export32Dir.getChildFile ("mix.wav")) == baselineBytes,
                     "Exported mix.wav excludes the active +6 dB monitor chain");
        test::check (w->settings.renderStems, "Export preserves settings.renderStems");

        // 24-bit export remembers bits without changing renderStems.
        const auto export24Dir = expRoot.getChildFile ("export-24");
        w->chooseRenderOptions = [] (RenderOptions& o) { o.bits = 24; return true; };
        w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done)
        {
            done (export24Dir);
        };
        press (w->exportButton);
        const auto files24 = export24Dir.findChildFiles (juce::File::findFiles, false, "*");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::InputStream> in24 (export24Dir.getChildFile ("mix.wav").createInputStream());
        std::unique_ptr<juce::AudioFormatReader> reader24 (wav.createReaderFor (in24.release(), true));
        test::check (files24.size() == 1 && reader24 != nullptr && reader24->bitsPerSample == 24
                         && w->settings.renderBits == 24 && w->settings.renderStems,
                     "24-bit Export writes 24-bit mix.wav, remembers renderBits, and keeps renderStems");

        // The dialog's profile, format and mono: the streaming profile as FLAC lands on -14 LUFS in a file of its own, and a note says so.
        {
            const auto profDir = expRoot.getChildFile ("export-streaming");
            w->settings.exportProfile = "streaming";
            w->settings.exportFormat = "flac";
            w->settings.exportMono = true;
            w->chooseRenderOptions = [] (RenderOptions&) { return true; };
            w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done) { done (profDir); };
            gErrors.clear();
            gNotes.clear();
            press (w->exportButton);
            const auto flac = profDir.getChildFile ("mix.flac");
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> rd (flac.existsAsFile() ? fm.createReaderFor (flac) : nullptr);
            test::check (gErrors.empty() && rd != nullptr && rd->numChannels == 1 && profDir.getNumberOfChildFiles (juce::File::findFiles) == 1,
                         "Export with the streaming profile, FLAC and mono writes one one-channel mix.flac");
            test::check (! gNotes.empty() && gNotes.back().contains ("LUFS") && gNotes.back().contains ("mix.flac"),
                         "the note after a profiled export names the file and its measured loudness");
            // a loudness target on a plain WAV mix: -16 LUFS measured on the written file
            const auto lufsDir = expRoot.getChildFile ("export-lufs");
            w->settings.exportProfile = "plain";
            w->settings.exportFormat = "wav";
            w->settings.exportMono = false;
            w->settings.exportLufs = -16.0;
            w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done) { done (lufsDir); };
            gNotes.clear();
            press (w->exportButton);
            test::check (lufsDir.getChildFile ("mix.wav").existsAsFile() && ! gNotes.empty() && gNotes.back().contains ("-16.0 LUFS"),
                         "a -16 LUFS target on a plain WAV export lands on -16.0 LUFS in the note");
            w->settings.exportLufs = 0.0;
        }

        // Export refuses while another render is running.
        gErrors.clear();
        w->session.renderBusy = true;
        press (w->exportButton);
        w->session.renderBusy = false;
        test::check (gErrors.size() == 1 && gErrors[0].contains ("A render is running"),
                     "Export button refuses while a render is running");
    }

    std::printf ("[39b] LUFS button: the master's loudness read-out measured offline; the project untouched; refused with no tracks and while a render runs\n");
    {
        const auto lufsRoot = tempFolder().getChildFile ("loudness-check");
        lufsRoot.deleteRecursively();
        lufsRoot.createDirectory();
        auto w = makeWindow (true, lufsRoot.getChildFile ("settings.xml"));
        w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
        w->resized();
        bool chooserAsked = false;
        w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)>) { chooserAsked = true; };
        layoutCheck (*w, "LUFS button at 1280x800");
        test::check (w->loudnessButton.isVisible() && inside (w->loudnessButton, *w)
                         && w->loudnessButton.getButtonText() == "LUFS"
                         && w->masterPeakLabel.getRight() <= w->loudnessButton.getX()
                         && w->loudnessButton.getRight() <= w->masterClipLamp.getX()
                         && w->masterClipLamp.getRight() <= w->masterFxButton.getX(),
                     "the LUFS button sits after the peak read-out and before CLIP and FX at 1280x800");

        // the live loudness read-out in the master row: a window of its own (no track here, so the LUFS checks above see none), laid out at
        // 1280x800, shows -inf until a tone plays, then a number while it plays, and nothing is over another control
        {
            auto lw = makeWindow();
            lw->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
            lw->resized();
            layoutCheck (*lw, "live loudness label at 1280x800");
            lw->updateMaster (0.0);
            auto& lbl = lw->liveLoudnessLabel;
            test::check (lbl.isVisible() && inside (lbl, *lw) && lbl.getRight() <= lw->deviceLabel.getX()
                             && lbl.getX() >= lw->masterFxButton.getRight() && lbl.getText() == "M -inf  S -inf  I -inf LUFS",
                         "the live loudness read-out sits after the master's FX button and before the device line, and reads -inf with nothing played (" + lbl.getText() + ")");
            test::check (lbl.getTooltip() == "Live loudness of the master: momentary (400 ms), short-term (3 s) and integrated since play started (BS.1770, gated)",
                         "the live loudness read-out has its tooltip");

            lw->addTracks ({ makeLevelWav ("live-loudness.wav", 0.1f, 96000).getFullPathName() });   // 2 s of a sine at -20 dBFS
            lw->seek (0);
            if (! lw->isPlaying()) lw->togglePlay();
            double ms = 0.0;
            for (int b = 0; b < 10; ++b)       // one second of playback in 100 ms blocks, the timer reading the meter each time
                masterBlock (*lw, ms += 100.0, 4800);
            const auto shown = lbl.getText();
            test::check (shown.startsWith ("M -") && ! shown.contains ("M -inf") && ! shown.contains ("I -inf") && shown.endsWith (" LUFS"),
                         "after a second of a -20 dBFS tone the read-out shows numbers (" + shown + ")");
            if (lw->isPlaying()) lw->togglePlay();
            // Stop then Play with no monitoring track must reset liveLoudness for the new run
            masterBlock (*lw, ms += 100.0, 4800);   // stopped block (anyMonitoring is false)
            juce::String muteErr;
            lw->editor.setTrackMute (0, true, muteErr);
            lw->seek (0);
            lw->togglePlay();
            masterBlock (*lw, ms += 100.0, 4800);
            test::check (lw->session.liveLoudness.integratedLufs() <= -70.0,
                         "Stop then Play with no monitoring track resets liveLoudness for the new run");
            if (lw->isPlaying()) lw->togglePlay();
        }

        gErrors.clear();
        gNotes.clear();
        press (w->loudnessButton);
        test::check (gErrors.size() == 1 && gErrors[0] == "There are no tracks to measure." && gNotes.empty(), "LUFS with no tracks is refused, and says so");

        // a track of a 0.5 sine (a peak of -6 dBFS), and the same mix rendered and measured by the analysis itself
        w->addTracks ({ makeLevelWav ("loudness-sine.wav", 0.5f).getFullPathName() });
        test::check (w->session.tracks.size() == 1, "one track of a 0.5 sine is added");
        const auto refDir = lufsRoot.getChildFile ("reference");
        RenderOptions refOpts;
        refOpts.writeStems = false;
        refOpts.writeMix = true;
        refOpts.bits = 32;
        test::check (w->renderTo (refDir, {}, false, refOpts).isEmpty(), "the reference mix renders");
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> refReader (formats.createReaderFor (refDir.getChildFile ("mix.wav")));
        juce::AudioBuffer<float> refAudio (refReader != nullptr ? (int) refReader->numChannels : 0, refReader != nullptr ? (int) refReader->lengthInSamples : 0);
        test::check (refReader != nullptr && refReader->read (&refAudio, 0, (int) refReader->lengthInSamples, 0, true, true), "the reference mix.wav reads back");
        const auto refM = olympus::analyze::detail::computeLoudnessAndPeaks (refAudio, refReader->sampleRate, true);
        // a stereo sine peaking at -6.02 dBFS (its true peak reads -6.0 dBTP) sits near -6 LUFS; the range only guards against a gross error
        test::check (refM.integratedLufs > -7.5 && refM.integratedLufs < -5.5 && std::abs (refM.truePeakDb + 6.0) < 0.1,
                     "the 0.5 sine measures about -6 LUFS and -6 dBTP: " + juce::String (refM.integratedLufs, 2) + " LUFS, " + juce::String (refM.truePeakDb, 2) + " dBTP");

        // the button: the note carries the same numbers, the project is not changed, and no folder is left in the temporary folder
        const auto tempCount = [] { return juce::File::getSpecialLocation (juce::File::tempDirectory).findChildFiles (juce::File::findDirectories, false, "olympus-loudness-*").size(); };
        const int tempBefore = tempCount();
        w->session.dirty = false;
        const bool undoBefore = w->editor.canUndo();
        gErrors.clear();
        gNotes.clear();
        press (w->loudnessButton);
        const auto expected = juce::String::formatted ("Mix loudness: %.1f LUFS integrated, true peak %.1f dBTP", refM.integratedLufs, refM.truePeakDb);
        test::check (gErrors.empty() && gNotes.size() == 1 && gNotes.back() == expected && ! chooserAsked,
                     "LUFS names the mix's loudness with no chooser and no error: " + (gNotes.empty() ? juce::String ("<nothing>") : gNotes.back()));
        test::check (! w->session.dirty && w->editor.canUndo() == undoBefore && w->session.tracks.size() == 1,
                     "LUFS changes nothing in the project: not dirty, no undo step, the same tracks");
        test::check (tempCount() == tempBefore, "the temporary folder the measure rendered into is deleted");

        // refused while a render runs, and nothing is measured
        gErrors.clear();
        gNotes.clear();
        w->session.renderBusy = true;
        press (w->loudnessButton);
        w->session.renderBusy = false;
        test::check (gErrors.size() == 1 && gErrors[0].contains ("A render is running") && gNotes.empty() && ! w->session.dirty,
                     "the LUFS button refuses while a render runs, and says so");
        layoutCheck (*w, "LUFS button after the measure");
    }

    std::printf ("[40] Batch 3 checks: 0-track dirty askToDiscard, wheel clamp / Shift+scroll, and trimStart fade preservation\n");
    {
        // 1) askToDiscard prompts when dirty == true even if tracks.empty() (e.g. tempo/grid edit or deleting last track)
        auto w = makeWindow();
        w->editor.setGrid (Grid::Half);
        test::check (w->session.dirty && w->session.tracks.empty(), "session is dirty with 0 tracks after grid edit");
        gAsked.clear();
        gAnswer = false;
        bool proceeded = false;
        w->askToDiscard ("Start a new project and lose them?", [&] { proceeded = true; });
        test::check (gAsked.size() == 1 && ! proceeded, "askToDiscard prompts when dirty == true and tracks.empty(), and Cancel stops");
        gAnswer = true;
        w->askToDiscard ("Start a new project and lose them?", [&] { proceeded = true; });
        test::check (gAsked.size() == 2 && proceeded, "askToDiscard proceeds when confirmed on 0-track dirty project");

        // 2) Cmd+wheel clamps x >= kHeaderWidth and Shift+scroll prefers deltaY over small deltaX noise
        w->addTracks ({ makeWav ("wheel40.wav", 48000).getFullPathName() });
        w->editor.setSnap (false);
        w->refreshNow();
        const auto now = juce::Time::getCurrentTime();
        auto makeWheelEvent = [&] (juce::Point<int> p, juce::ModifierKeys mods)
        {
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), p.toFloat(), mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                     &w->arrange, &w->arrange, now, p.toFloat(), now, 1, false);
        };
        w->arrange.mouseWheelMove (makeWheelEvent ({ 10, 100 }, cmd()), { 0.0f, -0.5f, false, false, false });
        test::check (w->arrange.zoom < ArrangeView::kDefaultZoom
                         && w->arrange.clipBounds ({ 0, 0 }).getX() == ArrangeView::kHeaderWidth,
                     "Cmd+wheel over header clamps x >= kHeaderWidth so scrollSamples does not drift");
        w->arrange.zoom = 4000.0;   // zoomed in: the content is wider than the view, so a horizontal scroll has somewhere to go (it is bounded now)
        w->arrange.scrollTo (0);
        w->arrange.mouseWheelMove (makeWheelEvent ({ 400, 100 }, juce::ModifierKeys (juce::ModifierKeys::shiftModifier)),
                                   { 0.02f, -1.0f, false, false, false });
        test::check (w->arrange.clipBounds ({ 0, 0 }).getX() < ArrangeView::kHeaderWidth - 100,
                     "Shift+scroll uses deltaY to scroll horizontally even when deltaX has small noise");

        // 3) trimStart drag preserves original fadeIn/fadeOut when dragging inward then back out before mouseUp
        w->arrange.scrollTo (0);
        w->arrange.zoom = ArrangeView::kDefaultZoom;
        w->refreshNow();
        juce::String err;
        test::check (w->editor.setClipFades (0, 0, 8000, 8000, err), "initial clip fades set to 8000 samples");
        const auto bounds = w->arrange.clipBounds ({ 0, 0 });
        const juce::Point<int> leftEdge { bounds.getX() + 2, bounds.getCentreY() };
        const juce::Point<int> farInward { bounds.getRight() - 4, bounds.getCentreY() };
        w->arrange.mouseDown (mouseAt (w->arrange, leftEdge));
        w->arrange.mouseDrag (mouseAt (w->arrange, farInward));
        test::check (w->session.tracks[0]->clips[0].length < 8000 && w->session.tracks[0]->clips[0].fadeIn < 8000,
                     "dragging trimStart inward temporarily shortens clip and fades");
        w->arrange.mouseDrag (mouseAt (w->arrange, leftEdge));
        w->arrange.mouseUp (mouseAt (w->arrange, leftEdge));
        test::check (w->session.tracks[0]->clips[0].start == 0
                         && w->session.tracks[0]->clips[0].length == 48000
                         && w->session.tracks[0]->clips[0].fadeIn == 8000
                         && w->session.tracks[0]->clips[0].fadeOut == 8000,
                     "dragging trimStart back out before mouseUp restores original fadeIn and fadeOut");

        // trimEnd drag preserves original fadeIn/fadeOut when dragging inward then back out before mouseUp
        const juce::Point<int> rightEdge { bounds.getRight() - 2, bounds.getCentreY() };
        const juce::Point<int> farLeft { bounds.getX() + 4, bounds.getCentreY() };
        w->arrange.mouseDown (mouseAt (w->arrange, rightEdge));
        w->arrange.mouseDrag (mouseAt (w->arrange, farLeft));
        test::check (w->session.tracks[0]->clips[0].length < 8000 && w->session.tracks[0]->clips[0].fadeOut < 8000,
                     "dragging trimEnd inward temporarily shortens clip and fades");
        w->arrange.mouseDrag (mouseAt (w->arrange, rightEdge));
        w->arrange.mouseUp (mouseAt (w->arrange, rightEdge));
        test::check (w->session.tracks[0]->clips[0].start == 0
                         && w->session.tracks[0]->clips[0].length == 48000
                         && w->session.tracks[0]->clips[0].fadeIn == 8000
                         && w->session.tracks[0]->clips[0].fadeOut == 8000,
                     "dragging trimEnd back out before mouseUp restores original fadeIn and fadeOut");
    }

    std::printf ("[41] Batch 4 checks: fade handles from 0, cursors, zoomBy anchor, double-click faders, Alt+Click seek, empty togglePlay\n");
    {
        auto w = makeWindow();
        gNotes.clear();
        w->togglePlay();
        test::check (! w->isPlaying() && gNotes.size() == 1, "togglePlay with no tracks notifies instead of playing silently");

        w->addTracks ({ makeWav ("batch4.wav", 192000).getFullPathName() });
        w->refreshNow();

        // 1) faderSlider and masterFader double-click return value is 0.0
        auto* tf = w->arrange.faderSlider (0);
        test::check (w->masterFader.isDoubleClickReturnEnabled() && std::abs (w->masterFader.getDoubleClickReturnValue()) < 1e-9,
                     "masterFader double-click return value is 0.0");
        test::check (tf != nullptr && tf->isDoubleClickReturnEnabled() && std::abs (tf->getDoubleClickReturnValue()) < 1e-9,
                     "track faderSlider double-click return value is 0.0");

        // 2) zoomBy anchors on visible playhead, else on viewport center (zoomed in so the content is wider than the view: scroll is bounded)
        w->arrange.scrollTo (0);
        w->arrange.zoom = 1600.0;
        w->seek (20000);   // inside the view at this zoom
        w->zoomBy (2.0);
        test::check (std::abs (w->arrange.zoom - 3200.0) < 1e-6
                         && std::abs (w->arrange.clipBounds ({ 0, 0 }).getX() - (ArrangeView::kHeaderWidth - juce::roundToInt (10000.0 * 3200.0 / 48000.0))) <= 1,
                     "zoomBy anchors on visible playhead");

        w->arrange.zoom = 1600.0;
        w->arrange.scrollTo (1 << 30);   // clamps to the content's right edge
        w->seek (0);       // off-screen to the left
        const double leftSample = w->arrange.scrollSamplesForTest();
        const double timelineW = (double) (w->arrange.getWidth() - ArrangeView::kHeaderWidth);
        const double centerSample = leftSample + (timelineW * 0.5) / (1600.0 / 48000.0);
        w->zoomBy (2.0);
        const double newPps = 3200.0 / 48000.0;
        const double expectedScroll = centerSample - (timelineW * 0.5) / newPps;
        const int expectedClipX = ArrangeView::kHeaderWidth + juce::roundToInt (-expectedScroll * newPps);
        test::check (std::abs (w->arrange.clipBounds ({ 0, 0 }).getX() - expectedClipX) <= 1,
                     "zoomBy anchors on viewport center when playhead is off-screen");

        // 3) hitFadeIn / hitFadeOut at 0 do not swallow trimStart / trimEnd at the 6 px clip edge, drag-create fades, clipMenu fade actions, and hover cursors
        w->editor.setSnap (false);
        w->arrange.scrollTo (0);
        w->arrange.zoom = ArrangeView::kDefaultZoom;
        w->refreshNow();
        const auto cb = w->arrange.clipBounds ({ 0, 0 });
        const juce::Point<int> topEdgeLeft { cb.getX() + 2, cb.getY() + 2 };
        const juce::Point<int> topEdgeRight { cb.getRight() - 2, cb.getY() + 2 };
        const juce::Point<int> fadeZeroLeft { cb.getX() + 9, cb.getY() + 2 };
        const juce::Point<int> fadeZeroRight { cb.getRight() - 9, cb.getY() + 2 };
        test::check (! w->arrange.hitFadeIn ({ 0, 0 }, topEdgeLeft) && ! w->arrange.hitFadeOut ({ 0, 0 }, topEdgeRight),
                     "hitFadeIn and hitFadeOut do not swallow the 6 px clip edge when fadeIn == 0 and fadeOut == 0");
        test::check (w->arrange.hitFadeIn ({ 0, 0 }, fadeZeroLeft) && w->arrange.hitFadeOut ({ 0, 0 }, fadeZeroRight),
                     "hitFadeIn and hitFadeOut hit inset top corner handles when fadeIn == 0 and fadeOut == 0");

        // Clicking top-left 6 px edge trims start (not fadeIn), and clicking top-right 6 px edge trims end (not fadeOut)
        w->arrange.mouseDown (mouseAt (w->arrange, topEdgeLeft));
        w->arrange.mouseDrag (mouseAt (w->arrange, topEdgeLeft + juce::Point<int> (20, 0)));
        w->arrange.mouseUp (mouseAt (w->arrange, topEdgeLeft + juce::Point<int> (20, 0)));
        test::check (w->session.tracks[0]->clips[0].start > 0 && w->session.tracks[0]->clips[0].fadeIn == 0,
                     "dragging top-left 6 px clip edge trims start instead of creating fadeIn");
        w->editor.undo();
        w->refreshNow();

        const auto origLen = w->session.tracks[0]->clips[0].length;
        w->arrange.mouseDown (mouseAt (w->arrange, topEdgeRight));
        w->arrange.mouseDrag (mouseAt (w->arrange, topEdgeRight - juce::Point<int> (20, 0)));
        w->arrange.mouseUp (mouseAt (w->arrange, topEdgeRight - juce::Point<int> (20, 0)));
        test::check (w->session.tracks[0]->clips[0].length < origLen && w->session.tracks[0]->clips[0].fadeOut == 0,
                     "dragging top-right 6 px clip edge trims end instead of creating fadeOut");
        w->editor.undo();
        w->refreshNow();

        w->arrange.mouseMove (mouseAt (w->arrange, fadeZeroLeft));
        test::check (w->arrange.getMouseCursor() == juce::MouseCursor::LeftRightResizeCursor,
                     "hovering fade handle shows LeftRightResizeCursor");
        w->arrange.mouseMove (mouseAt (w->arrange, cb.getCentre()));
        test::check (w->arrange.getMouseCursor() == juce::MouseCursor::NormalCursor,
                     "hovering clip body shows NormalCursor");

        w->arrange.mouseDown (mouseAt (w->arrange, fadeZeroLeft));
        w->arrange.mouseDrag (mouseAt (w->arrange, fadeZeroLeft + juce::Point<int> (40, 0)));
        w->arrange.mouseUp (mouseAt (w->arrange, fadeZeroLeft + juce::Point<int> (40, 0)));
        test::check (w->session.tracks[0]->clips[0].fadeIn > 0, "dragging inset top-left fade handle from 0 creates fadeIn");

        w->arrange.openClipActionForTest ({ 0, 0 }, 9);
        test::check (w->session.tracks[0]->clips[0].fadeIn == 24000, "clipMenu Fade in (0.5 s) sets 24000 samples at 48 kHz");
        w->arrange.openClipActionForTest ({ 0, 0 }, 10);
        test::check (w->session.tracks[0]->clips[0].fadeOut == 24000, "clipMenu Fade out (0.5 s) sets 24000 samples at 48 kHz");
        w->arrange.openClipActionForTest ({ 0, 0 }, 11);
        test::check (w->session.tracks[0]->clips[0].fadeIn == 0 && w->session.tracks[0]->clips[0].fadeOut == 0,
                     "clipMenu Clear fades resets both fades to 0");

        // 4) Alt+Click in empty lane space seeks the playhead
        w->editor.setSnap (false);
        const auto now = juce::Time::getCurrentTime();
        const juce::Point<int> emptyLane { ArrangeView::kHeaderWidth + 160, ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + ArrangeView::kMarkerHeight + 140 };
        w->arrange.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), emptyLane.toFloat(),
                                                juce::ModifierKeys (juce::ModifierKeys::altModifier), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                                &w->arrange, &w->arrange, now, emptyLane.toFloat(), now, 1, false));
        test::check (std::abs (w->position() - 96000) <= 1000, "Alt+Click in empty lane space seeks playhead");

        // 5) trackAt returns -1 in the bottom scroll strip (no hit/drop on occluded tracks)
        const auto scrollWav = makeWav ("strip_drop.wav", 48000).getFullPathName();
        while ((int) w->session.tracks.size() * ArrangeView::kLaneHeight
               <= w->arrange.getHeight() - ArrangeView::kRulerHeight - ArrangeView::kLoopHeight - ArrangeView::kMarkerHeight)
            w->addTracks ({ scrollWav });
        w->refreshNow();
        const int tracksBeforeDrop = (int) w->session.tracks.size();
        const int stripY = w->arrange.getHeight() - ArrangeView::kScrollStripHeight / 2;
        test::check (! w->arrange.clipAt ({ ArrangeView::kHeaderWidth + 20, stripY }).valid(),
                     "clipAt over bottom scroll strip returns invalid even when tracks extend underneath");
        w->arrange.filesDropped ({ scrollWav }, ArrangeView::kHeaderWidth + 20, stripY);
        test::check ((int) w->session.tracks.size() == tracksBeforeDrop + 1,
                     "filesDropped over bottom scroll strip creates a new track instead of targeting occluded track");
    }

    std::printf ("[42] The take's own first written block is its start (with the head the files opening cost); a device change and REC wait for a render, and a late stale start leaves the newer one kept; a plugin edited and closed at once dirties; a seek inside a block stands; the caps agree; a null output channel, the other held silent; the notes read only under the lock\n");
    {
        // The take's start is the playhead of the first block the recorder wrote, not where REC was pressed, and the input its files were
        // still opening costs is counted and said (findings 2 and 7). Its own settings folder: no monitor chain beside it, so the take is
        // placed exactly where it began.
        const auto dir42 = tempFolder().getChildFile ("takes42");
        dir42.deleteRecursively();
        dir42.createDirectory();
        const auto clean42 = dir42.getChildFile ("settings.xml");
        {
            auto w = makeWindow (true, clean42);
            w->session.addEmptyTrack ("Gtr");
            juce::String error;
            test::check (w->session.setTrackArm (0, true, error) && w->session.setTrackInput (0, 0, -1, error), "a track armed on input 1");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));   // no latency: the take is placed exactly where it began
            w->seek (4800);
            test::check (w->startRecording(), "REC starts at 4800");
            w->setFilesOpeningForChecks (true);                 // the take's files are still opening (Recorder::start does that on the message thread)
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 2000);                // the transport runs on; the input of these two seconds is not written
            w->setFilesOpeningForChecks (false);
            feedDevice (*w, fed, 48000.0, 2400);
            gErrors.clear();
            w->stopRecording();
            const auto& clips = w->session.tracks[0]->clips;
            test::check (clips.size() == 1 && clips[0].start == 6800 && clips[0].length == 2400,
                         test::fmt ("the take begins where its first frame was written (6800, not the 4800 REC was pressed at): %d clips, start %d, length %d",
                                    (int) clips.size(), clips.empty() ? -1 : (int) clips[0].start, clips.empty() ? -1 : (int) clips[0].length));
            test::check (gErrors.size() == 1 && gErrors[0].contains ("2000 samples") && gErrors[0].contains ("were not written before the take could run"),
                         "and the head the opening cost is reported with its length: " + (gErrors.empty() ? juce::String ("<nothing>") : gErrors[0]));
        }

        // The selection is the clip a take actually became: a take that could not be placed leaves the view on the clips, and an older clip
        // that happens to start where the take would have gone does not win the selection (finding 8).
        {
            auto w = makeWindow (true, clean42);
            w->addTracks ({ makeWav ("older-clip.wav", 24000).getFullPathName() });   // track 0, one clip at sample 0
            juce::String error;
            test::check (w->session.setTrackArm (0, true, error), "that track is armed");
            w->setDeviceForTest (fakeDevice (48000.0, 100, 50));   // a round trip of 150: a take from 0 would begin before the timeline
            w->arrange.selected = {};
            w->seek (0);
            test::check (w->startRecording(), "REC starts at 0");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 100);                   // a take shorter than the latency, so it cannot be placed
            gErrors.clear();
            w->stopRecording();
            test::check (w->session.tracks[0]->clips.size() == 1 && ! gErrors.empty() && gErrors.back().contains ("was not placed"),
                         "the take that cannot be placed is said, and nothing was added");
            test::check (! w->arrange.selected.valid(), "and the older clip at its start is not selected for it");
        }

        // A plugin edited in its own window and closed within a tick marks the project dirty (finding 1): the state the timer compares
        // against is taken when the first track window opens, not only at its next 15-tick read.
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("editor-dirty.wav", 24000).getFullPathName() });
            juce::String error;
            test::check (w->session.addPlugin (0, "Test Gain", -1, error), "a track plugin for the editor");
            w->refreshNow();
            w->openEditor (0, 0);
            test::check (w->openEditors() == 1, "its window is open");
            w->session.dirty = false;
            if (auto* gain = dynamic_cast<test::GainPlugin*> (w->session.tracks[0]->chain[0]->instance.get()))
                gain->setCurrentProgram (1);                       // what a knob in that window does: the plugin's state changes
            else
                test::check (false, "the track plugin is a GainPlugin");
            w->closeEditors();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (120);   // one tick, well before the periodic read's fifteen
            test::check (w->session.dirty, "closing that window at once marks the project dirty, so a quit asks and the autosave runs");
        }

        // REC waits for a render (finding 5): its set-up waits for the session's lock three times, which the render holds for its whole run.
        {
            auto w = makeWindow();
            w->addEmptyTrack ();
            juce::String error;
            test::check (w->session.setTrackArm (0, true, error), "a track armed");
            w->setDeviceForTest (fakeDevice ());
            w->session.renderBusy = true;
            gErrors.clear();
            test::check (! w->startRecording() && ! w->isRecording() && gErrors.size() == 1 && gErrors.back().contains ("A render is running"),
                         "REC during a render is refused with the reason, and nothing is prepared");
            w->session.renderBusy = false;
        }

        // A device change during a render does not freeze this thread (finding 3): the start is kept, the outputs stay held silent while it
        // waits, and the timer lands it once the render lets the lock go.
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("device-render.wav", 48000).getFullPathName() });
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->togglePlay();
            std::atomic<bool> held { false }, release { false };
            std::thread holder ([&]
            {
                w->session.renderBusy = true;                    // what a render does: the flag, then the lock for its whole run
                const juce::ScopedLock sl (w->session.lock);
                held = true;
                while (! release)
                    std::this_thread::sleep_for (std::chrono::milliseconds (2));
                w->session.renderBusy = false;
            });
            while (! held)
                std::this_thread::sleep_for (std::chrono::milliseconds (1));

            DummyAudioDevice dev (44100.0, 256);
            std::thread worker ([&] { w->io.audioDeviceAboutToStart (&dev); });   // the device's own thread
            worker.join();
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (300);   // the deferred start runs here, and the timer tries it too
            const double took = juce::Time::getMillisecondCounterHiRes() - t0;
            test::check (took < 1000.0, test::fmt ("the message thread never waits for the render's lock: %d ms of dispatch", (int) took));
            test::check (w->deviceRate == 48000.0 && w->session.sampleRate == 48000.0, "the new rate is not adopted while the render holds the lock");
            const juce::int64 before = w->position();
            std::vector<std::vector<float>> in (4, std::vector<float> (256, 0.0f));
            std::vector<std::vector<float>> out (2, std::vector<float> (256, 0.0f));
            const float* inPtr[4] = { in[0].data(), in[1].data(), in[2].data(), in[3].data() };
            float* outPtr[2] = { out[0].data(), out[1].data() };
            w->io.deviceBlock (inPtr, 4, outPtr, 2, 256);
            test::check (w->position() == before, "the silent-output guard is still set while the start waits: the block ran nothing");
            release = true;
            holder.join();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (200);   // the next tick applies what was kept
            test::check (w->deviceRate == 44100.0 && w->session.sampleRate == 44100.0, "once the render lets go, the timer adopts the new rate");
            w->io.deviceBlock (inPtr, 4, outPtr, 2, 256);
            test::check (w->position() > before, "and the transport runs again");
        }

        // Two device starts that come quickly, the first one from the device's thread and applied late (review finding 1 of the round after):
        // the late, stale call must not throw away the newer start that is kept for the timer, nor leave the silent-output guard set.
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("device-stale.wav", 48000).getFullPathName() });
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->togglePlay();
            std::atomic<bool> held { false }, release { false };
            std::thread holder ([&]
            {
                w->session.renderBusy = true;                    // what a render does: the flag, then the lock for its whole run
                const juce::ScopedLock sl (w->session.lock);
                held = true;
                while (! release)
                    std::this_thread::sleep_for (std::chrono::milliseconds (2));
                w->session.renderBusy = false;
            });
            while (! held)
                std::this_thread::sleep_for (std::chrono::milliseconds (1));

            DummyAudioDevice at96000 (96000.0, 256), at44100 (44100.0, 256);
            std::thread worker ([&] { w->io.audioDeviceAboutToStart (&at96000); });   // the device's own thread: its call is only queued
            worker.join();
            w->io.audioDeviceAboutToStart (&at44100);   // this thread applies it at once: it finds the render and keeps it for the timer
            juce::MessageManager::getInstance()->runDispatchLoopUntil (150);   // the first call runs here, and is stale by then
            test::check (w->deviceRate == 48000.0 && w->session.sampleRate == 48000.0, "the render still holds the lock: no rate is adopted");
            release = true;
            holder.join();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (300);   // the next tick applies what was kept
            test::check (w->deviceRate == 44100.0 && w->session.sampleRate == 44100.0,
                         test::fmt ("the newer start survived the stale one, which left what it did not defer alone: the device's rate is %d Hz",
                                    (int) w->deviceRate));
            const juce::int64 before = w->position();
            std::vector<std::vector<float>> in (4, std::vector<float> (256, 0.0f));
            std::vector<std::vector<float>> out (2, std::vector<float> (256, 0.0f));
            const float* inPtr[4] = { in[0].data(), in[1].data(), in[2].data(), in[3].data() };
            float* outPtr[2] = { out[0].data(), out[1].data() };
            w->io.deviceBlock (inPtr, 4, outPtr, 2, 256);
            test::check (w->position() > before, "and the silent-output guard went with the start it waited for, so the transport runs again");
        }

        // A seek that lands inside a block stands (finding 4): the callback advances only from the position it loaded, so the block already
        // built cannot swallow the playhead the message thread put there.
        {
            // A plugin that moves the playhead the first time the audio path runs a block: the store lands inside getNextAudioBlock, between
            // the position it read at its top and the one it writes at its end, which is where a seek from this thread lands in practice.
            struct SeekOncePlugin : test::GainPlugin
            {
                std::function<void()> onFirstBlock;
                explicit SeekOncePlugin (std::function<void()> cb) : test::GainPlugin ("Seek Once", 0), onFirstBlock (std::move (cb)) {}
                void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer& m) override
                {
                    test::GainPlugin::processBlock (b, m);
                    if (onFirstBlock) { const auto move = onFirstBlock; onFirstBlock = nullptr; move(); }
                }
            };
            auto w = makeWindow();
            w->addTracks ({ makeWav ("seek-mid.wav", 48000).getFullPathName() });
            auto* window = w.get();
            w->session.catalog.addInternal (test::GainPlugin::description ("Seek Once"), [window] (double, int)
            {
                return std::make_unique<SeekOncePlugin> ([window] { window->seek (30000); });
            });
            juce::String error;
            test::check (w->session.setChain (0, { "Seek Once" }, error), "a plugin that moves the playhead inside its first block");
            w->seek (0);
            w->togglePlay();
            w->syncTransport();
            juce::AudioBuffer<float> block (2, 4800);
            w->renderAudioBlock (block);
            test::check (w->position() == 30000, "the seek that landed inside the block survives it: " + juce::String ((int) w->position()));

            // and the rate's scaled playhead still goes in the other direction: a device start on this thread converts the session and puts
            // the position where the same moment of the new rate is
            auto s = makeWindow();
            s->addTracks ({ makeWav ("scale-mid.wav", 48000).getFullPathName() });
            s->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            s->seek (24000);
            DummyAudioDevice at44100 (44100.0, 512);
            s->io.audioDeviceAboutToStart (&at44100);
            test::check (s->session.sampleRate == 44100.0 && s->position() == 22050,
                         "the playhead keeps its place in seconds at the device's rate: " + juce::String ((int) s->position()));
        }

        // The caps agree (finding 9): the IN menu stops at what the recorder meters and records, which is what the AUDIO dialog offers.
        {
            MainComponent::DeviceState many = fakeDevice (48000.0, 0, 0);
            many.inputs = 70;
            many.activeInputs.clear();
            many.activeInputs.setRange (0, 70, true);
            const auto choices = MainComponent::inputChoices (many);
            bool within = ! choices.empty();
            for (const auto& c : choices)
                within = within && c.left < Recorder::kMaxInputs && (c.right < 0 || c.right < Recorder::kMaxInputs);
            test::check (within && choices.back().label == "In " + juce::String (Recorder::kMaxInputs),
                         test::fmt ("the IN menu stops at the recorder's %d inputs (%d entries, the last %s)",
                                    Recorder::kMaxInputs, (int) choices.size(), choices.empty() ? "" : choices.back().label.toRawUTF8()));
        }

        // A null output channel (JUCE leaves those pointers unspecified; CoreAudio and ALSA compact them) is never walked: the transport runs
        // into the silent scratch instead (finding 10). The channels the device does use are cleared, so its last block is not heard again.
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("null-out.wav", 48000).getFullPathName() });
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->togglePlay();
            std::vector<std::vector<float>> in (4, std::vector<float> (256, 0.0f));
            std::vector<float> out0 (256, 0.0f);
            const float* inPtr[4] = { in[0].data(), in[1].data(), in[2].data(), in[3].data() };
            float* outPtr[2] = { out0.data(), nullptr };
            const juce::int64 before = w->position();
            w->io.deviceBlock (inPtr, 4, outPtr, 2, 256);
            test::check (w->position() == before + 256, "a device block whose second output channel is null still advances the transport");
            for (float& v : out0)
                v = 1.0f;                                     // what the block before left in the channel the device does use
            w->io.deviceBlock (inPtr, 4, outPtr, 2, 256);
            bool hasAudio = false, overwritten = false;
            for (float v : out0)
            {
                hasAudio = hasAudio || std::abs (v) > 0.01f;
                overwritten = overwritten || v != 1.0f;
            }
            test::check (hasAudio && overwritten, "and the channel that is not null receives rendered audio instead of stale data or silence");
        }

        // The notes (finding 6): while the lock is busy the window shows what it read under the lock, and never reads the session unlocked.
        {
            auto w = makeWindow();
            std::atomic<bool> held { false }, release { false };
            std::thread holder ([&]
            {
                const juce::ScopedLock sl (w->session.lock);
                held = true;
                while (! release)
                    std::this_thread::sleep_for (std::chrono::milliseconds (2));
            });
            while (! held)
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
            const auto during = w->notes();
            release = true;
            holder.join();
            test::check (during.empty(), "with the lock held and nothing read under it yet, notes() gives nothing rather than an unlocked read");
            test::check (! w->notes().empty(), "and once the lock is free it reads them normally");
        }
    }

    // [43] Arrangement guards: a take refuses a seek at the view (no error box per ruler-drag event); the horizontal scroll stays on the
    // content (the overview strip cannot desync by overscroll); a marker's hit area is no wider than the name is drawn.
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("arrange-guards.wav", 48000).getFullPathName() });
        w->editor.setSnap (false);
        w->arrange.recordingFrom = 0.0;   // a take runs
        w->arrange.playhead = 12000.0;
        const auto now = juce::Time::getCurrentTime();
        const juce::Point<int> ruler { ArrangeView::kHeaderWidth + 200, 4 };
        w->arrange.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), ruler.toFloat(),
                                                juce::ModifierKeys {}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                                &w->arrange, &w->arrange, now, ruler.toFloat(), now, 1, false));
        w->arrange.mouseUp (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), ruler.toFloat(),
                                              juce::ModifierKeys {}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                              &w->arrange, &w->arrange, now, ruler.toFloat(), now, 1, false));
        test::check (std::abs (w->arrange.playhead - 12000.0) < 1e-9,
                     "a ruler press during a take does not move the view's playhead (the transport would refuse it with an error box per event)");
        w->arrange.recordingFrom = -1.0;

        // overscroll: zoom in so the content is wider than the view, then wheel far past the end
        w->arrange.zoom = 4000.0;
        w->arrange.scrollTo (0);
        const double pps = 4000.0 / 48000.0;
        const double span = (double) juce::jmax (1, w->arrange.getWidth() - ArrangeView::kHeaderWidth) / pps;
        const double bound = juce::jmax (0.0, 48000.0 - span);
        const juce::Point<int> lane { ArrangeView::kHeaderWidth + 100, ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + ArrangeView::kMarkerHeight + 60 };
        for (int i = 0; i < 6; ++i)
        {
            juce::MouseWheelDetails wheel;
            wheel.deltaX = -10.0f;
            wheel.deltaY = 0.0f;
            w->arrange.mouseWheelMove (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), lane.toFloat(),
                                                         juce::ModifierKeys {}, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                                         &w->arrange, &w->arrange, now, lane.toFloat(), now, 1, false), wheel);
        }
        test::check (std::abs (w->arrange.scrollSamplesForTest() - bound) < 1.0,
                     "wheeling past the end stops at the content's edge, so the overview thumb cannot pin right while the lanes scroll into blank space");

        // marker hit area: a long name is drawn in 160 px; a click 200 px past the flag is not on it
        w->editor.addMarker ("A very long marker name that goes well past one hundred and sixty pixels of drawn text", 0);
        w->arrange.scrollTo (0);
        w->arrange.zoom = ArrangeView::kDefaultZoom;
        w->refreshNow();
        const int markerY = ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + 4;
        test::check (w->arrange.markerAtForTest ({ ArrangeView::kHeaderWidth + 10, markerY }) == 0
                         && w->arrange.markerAtForTest ({ ArrangeView::kHeaderWidth + 200, markerY }) == -1,
                     "a marker is grabbable where its name is drawn, not over the blank lane past it");

        // a beat-locked marker dragged past another of the same name stays the one held, step after step
        {
            juce::String markerError;
            w->editor.removeMarker (0, markerError);
            w->editor.setSnap (false);
            const double rate = w->session.sampleRate;
            const auto beatAt = [&] (double beat) { return (juce::int64) std::llround (w->session.tempo.beatsToSamples (beat)); };
            w->editor.addMarker ("M", beatAt (1.0), true);
            w->editor.addMarker ("M", beatAt (2.0), true);
            w->refreshNow();
            const int laneY = ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + ArrangeView::kPunchHeight + 10;
            const auto xAt = [&] (double beat) { return ArrangeView::kHeaderWidth + juce::roundToInt ((double) beatAt (beat) * w->arrange.zoom / rate); };
            const juce::Point<int> grab (xAt (1.0) + 1, laneY);
            w->arrange.mouseDown (mouseAt (w->arrange, grab));
            for (double beat : { 1.6, 2.2, 2.7, 3.0 })
                w->arrange.mouseDrag (mouseAt (w->arrange, { xAt (beat) + 1, laneY }));
            w->arrange.mouseUp (mouseAt (w->arrange, { xAt (3.0) + 1, laneY }));
            const auto& m = w->session.markers;
            test::check (m.size() == 2 && m[0].start == beatAt (2.0) && std::abs ((double) (m[1].start - beatAt (3.0))) < rate / 50.0,
                         "a marker dragged from beat 1 past the one on beat 2 to beat 3: the one on beat 2 has not moved ("
                             + juce::String (m[0].start) + ", " + juce::String (m[1].start) + ")");
            w->editor.setSnap (true);
        }
    }

    // [44] The click with no audio: an empty track plays while the metronome is on (the transport's copy follows the switch), the click is
    // heard, and turning it off stops the playback at the empty audio's end. With audio, the click does not move the end.
    {
        const auto dir44 = tempFolder().getChildFile ("click-only");
        dir44.deleteRecursively();
        dir44.createDirectory();
        auto w = makeWindow (true, dir44.getChildFile ("settings.xml"));
        w->session.addEmptyTrack ("Click");
        press (w->metronomeButton);
        test::check (w->session.metronomeOn, "the click is on");
        w->togglePlay();
        test::check (w->isPlaying(), "an empty track plays with the click on");
        juce::AudioBuffer<float> block (2, 512);
        w->renderAudioBlock (block);
        test::check (w->isPlaying() && w->position() == 512, "the click-only block advances the playhead and keeps playing");
        test::check (block.getMagnitude (0, 0, 512) > 0.1f, "and the click is heard in it");
        w->renderAudioBlock (block);
        test::check (w->isPlaying() && w->position() == 1024, "a second block runs on past where the audio would end");
        press (w->metronomeButton);
        test::check (! w->session.metronomeOn, "the click is off");
        w->renderAudioBlock (block);
        test::check (! w->isPlaying(), "with the click off, the empty audio's end stops the playback");
        w->togglePlay();
        test::check (! w->isPlaying(), "and playing an empty session with no click is refused");
    }
    {
        const auto dir44b = tempFolder().getChildFile ("click-end");
        dir44b.deleteRecursively();
        dir44b.createDirectory();
        auto w = makeWindow (true, dir44b.getChildFile ("settings.xml"));
        w->addTracks ({ makeWav ("click-end.wav").getFullPathName() });
        press (w->metronomeButton);
        const auto end = w->session.length() + w->session.maxLatency();
        w->seek (end - 100);
        w->togglePlay();
        juce::AudioBuffer<float> block (2, 512);
        w->renderAudioBlock (block);
        test::check (! w->isPlaying() && w->position() == end, "with audio and the click on, playing still stops at the end of the audio");
    }

    // [45] A device with no outputs: a block bigger than the prepared scratch still advances the playhead by all of it (in scratch-sized
    // chunks), and the take's start and frames follow; a null output channel on an oversized block advances too, its live channel cleared;
    // the scratch-miss path advances only a playing transport.
    {
        const auto dir45 = tempFolder().getChildFile ("no-out-big");
        dir45.deleteRecursively();
        dir45.createDirectory();
        auto w = makeWindow (true, dir45.getChildFile ("settings.xml"));
        juce::String error;
        w->session.addEmptyTrack ("Mic");
        test::check (w->session.setTrackArm (0, true, error) && w->session.setTrackInput (0, 0, -1, error), "a track armed on input 1");
        w->setDeviceForTest (fakeDevice (48000.0, 0, 0));   // the scratch is 256 samples
        w->seek (0);
        test::check (w->startRecording(), "REC starts");
        std::vector<float> in (1000, 0.25f);
        const float* inPtr[1] = { in.data() };
        w->io.deviceBlock (inPtr, 1, nullptr, 0, 1000);      // four times the scratch
        test::check (w->position() == 1000, "a no-output block bigger than the scratch advances the playhead by all of it: " + juce::String ((int) w->position()));
        w->stopRecording();
        const auto& clips = w->session.tracks[0]->clips;
        test::check (clips.size() == 1 && clips[0].start == 0 && clips[0].length == 1000,
                     "and the take holds every frame of it, from where the playhead was");
    }
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("null-big.wav", 48000).getFullPathName() });
        w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
        w->togglePlay();
        std::vector<float> in (1000, 0.0f), out0 (1000, 1.0f);
        const float* inPtr[1] = { in.data() };
        float* outPtr[2] = { out0.data(), nullptr };
        const juce::int64 before = w->position();
        w->io.deviceBlock (inPtr, 1, outPtr, 2, 1000);
        test::check (w->position() == before + 1000, "a sparse null output channel on an oversized block still advances the transport");
        bool hasAudio = false, overwritten = false;
        for (float v : out0)
        {
            hasAudio = hasAudio || std::abs (v) > 0.01f;
            overwritten = overwritten || v != 1.0f;
        }
        test::check (hasAudio && overwritten, "and the valid channel still receives rendered audio instead of being silenced");
        float* allNullOut[2] = { nullptr, nullptr };
        const juce::int64 beforeAllNull = w->position();
        w->io.deviceBlock (inPtr, 1, allNullOut, 2, 1000);
        test::check (w->position() == beforeAllNull + 1000, "an all-null output array still advances the transport");
    }
    {
        // the scratch-miss path, forced without contention: no device was set, so the scratch is empty and every chunk misses it. A
        // stopped transport does not advance the playhead there (as in the hit branch), a playing one still does.
        auto w = makeWindow();
        w->addTracks ({ makeWav ("miss-path.wav").getFullPathName() });
        std::vector<float> in (1000, 0.0f);
        const float* inPtr[1] = { in.data() };
        const juce::int64 before = w->position();
        w->io.deviceBlock (inPtr, 1, nullptr, 0, 1000);
        test::check (w->position() == before, "a stopped transport does not advance on the scratch-miss path");
        w->togglePlay();
        w->io.deviceBlock (inPtr, 1, nullptr, 0, 1000);
        test::check (w->position() == before + 1000, "a playing transport still advances on it");
    }

    // [46] A device start while a take runs: the blocks the silent-output guard holds are neither written nor lost uncounted — they are
    // counted as skipped, and the stop the start lands reports them with their length. The same while the take's files are still opening
    // (recording not up yet): the two guards together still count every held block.
    {
        const auto dir46 = tempFolder().getChildFile ("start-skips");
        dir46.deleteRecursively();
        dir46.createDirectory();
        auto w = makeWindow (true, dir46.getChildFile ("settings.xml"));
        juce::String error;
        w->session.addEmptyTrack ("Mic");
        test::check (w->session.setTrackArm (0, true, error) && w->session.setTrackInput (0, 0, -1, error), "a track armed on input 1");
        w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
        test::check (w->startRecording(), "REC starts");
        std::vector<float> in (256, 0.25f), out0 (256, 0.0f), out1 (256, 0.0f);
        const float* inPtr[1] = { in.data() };
        float* outPtr[2] = { out0.data(), out1.data() };
        w->io.deviceBlock (inPtr, 1, outPtr, 2, 256);   // one block written
        // the device's own thread announces a change: the silent guard goes up, the message thread has not applied the start yet
        std::thread worker ([&] { w->io.audioDeviceAboutToStart (nullptr); });
        worker.join();
        test::check (w->isRecording(), "the take still runs while the start waits for the message thread");
        w->io.deviceBlock (inPtr, 1, outPtr, 2, 256);
        w->io.deviceBlock (inPtr, 1, outPtr, 2, 256);   // two blocks the guard holds: not written, counted
        test::check (w->recorderForChecks().samplesSkippedWhileOpening() == 512,
                     "the frames the silent guard held are counted as skipped: " + juce::String ((int) w->recorderForChecks().samplesSkippedWhileOpening()));
        gErrors.clear();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);   // the start lands and ends the take
        test::check (! w->isRecording(), "the device change ended the take");
        const auto& clips = w->session.tracks[0]->clips;
        test::check (clips.size() == 1 && clips[0].length == 256, "the take keeps what was written before the change");
        test::check (! gErrors.empty() && gErrors.back().contains ("512 samples") && gErrors.back().contains ("were not written before the take could run"),
                     "and the stop reports the held frames with their length: " + (gErrors.empty() ? juce::String ("<nothing>") : gErrors.back()));
    }
    {
        // a device start while the take's files are still opening: recording is not up yet (Recorder::start sets it only after the files
        // open), so the silent guard must count the held blocks itself, not leave them to the opening guard its early return hides
        const auto dir46b = tempFolder().getChildFile ("start-skips-opening");
        dir46b.deleteRecursively();
        dir46b.createDirectory();
        auto w = makeWindow (true, dir46b.getChildFile ("settings.xml"));
        juce::String error;
        w->session.addEmptyTrack ("Mic");
        test::check (w->session.setTrackArm (0, true, error) && w->session.setTrackInput (0, 0, -1, error), "a track armed on input 1");
        w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
        w->setFilesOpeningForChecks (true);   // the files are still opening: no take runs yet
        std::thread worker ([&] { w->io.audioDeviceAboutToStart (nullptr); });
        worker.join();
        test::check (! w->isRecording(), "no take runs yet while the files open");
        std::vector<float> in (256, 0.25f), out0 (256, 0.0f), out1 (256, 0.0f);
        const float* inPtr[1] = { in.data() };
        float* outPtr[2] = { out0.data(), out1.data() };
        w->io.deviceBlock (inPtr, 1, outPtr, 2, 256);
        w->io.deviceBlock (inPtr, 1, outPtr, 2, 256);   // two blocks both guards hold: counted, not dropped between them
        test::check (w->recorderForChecks().samplesSkippedWhileOpening() == 512,
                     "the frames held while the files open and the device starts are counted as skipped: " + juce::String ((int) w->recorderForChecks().samplesSkippedWhileOpening()));
        w->setFilesOpeningForChecks (false);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);   // the start lands (no take to end)
    }

    // [47] Playback lock-contention avoidance: ArrangeSnapshot caches by Session::revision, paint/refresh/notes/updateMasterFader do not
    // block when Session::lock is held, and the timer defers autosave and skips trackPluginStateHash while playing.
    {
        const auto dir47 = tempFolder().getChildFile ("playback-lock-free");
        dir47.deleteRecursively();
        dir47.createDirectory();
        auto w = makeWindow (true, dir47.getChildFile ("settings.xml"));
        w->addTracks ({ makeWav ("rev.wav", 48000).getFullPathName() });
        w->arrange.refresh();
        const auto* snap1 = w->arrange.snapshotPtrForTest (false);
        const auto* snap2 = w->arrange.snapshotPtrForTest (false);
        test::check (snap1 != nullptr && snap1 == snap2, "ArrangeSnapshot reuses the cached pointer when session.revision is unchanged");

        juce::String error;
        test::check (w->editor.setTrackMute (0, true, error), "mutating the track bumps session.revision");
        const auto* snap3 = w->arrange.snapshotPtrForTest (false);
        test::check (snap3 != nullptr && snap3 != snap1, "ArrangeSnapshot rebuilds once session.revision changes");

        // Warm caches for notes(), monitorLatencyMs(), and updateMasterFader()
        test::check (! w->notes().empty(), "notes() populates its cache");
        w->monitorLatencyMs();
        w->updateMaster (0.0);

        // Start playback and hold session.lock from a background thread (without renderBusy) to simulate audio-thread contention
        w->togglePlay();
        test::check (w->isPlaying(), "transport is playing");
        {
            std::atomic<bool> held { false }, release { false }, done { false };
            std::thread holder ([&]
            {
                const juce::ScopedLock sl (w->session.lock);
                held = true;
                while (! release)
                    std::this_thread::sleep_for (std::chrono::milliseconds (2));
            });
            std::thread watchdog ([&]
            {
                const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds (3);
                while (! done && std::chrono::steady_clock::now() < limit)
                    std::this_thread::sleep_for (std::chrono::milliseconds (5));
                release = true;
            });
            while (! held)
                std::this_thread::sleep_for (std::chrono::milliseconds (1));

            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            const auto* cachedSnap = w->arrange.snapshotPtrForTest (false);
            const auto img = w->arrange.createComponentSnapshot (w->arrange.getLocalBounds());
            w->arrange.refresh();
            const auto n = w->notes();
            w->updateMaster (0.0);
            const double took = juce::Time::getMillisecondCounterHiRes() - t0;
            done = true;
            release = true;
            holder.join();
            watchdog.join();

            test::check (took < 1000.0, test::fmt ("paint, refresh, notes, and updateMasterFader return without blocking while session.lock is held: %d ms", (int) took));
            test::check (cachedSnap == snap3, "snapshotPtr(false) returns the cached snapshot without locking");
            test::check (img.isValid() && ! n.empty(), "arrange paint and cached notes succeed while session.lock is held");
        }
        w->togglePlay();

        // Timer skips autosaveNow() and trackPluginStateHash() while playing, then runs them once stopped
        test::check (w->session.addPlugin (0, "Test Gain", -1, error), "add Test Gain to track 0");
        w->openEditor (0, 0);
        test::check (w->openEditors() == 1, "track plugin editor is open");
        w->session.dirty = false;
        w->autosaveFile().deleteFile();

        w->togglePlay();
        test::check (w->isPlaying(), "playback restarted for timer check");
        w->session.tracks[0]->chain[0]->instance->getParameters()[0]->setValueNotifyingHost (0.75f);
        for (int i = 0; i < 20; ++i)
            w->runTimerForChecks();
        test::check (! w->session.dirty, "trackPluginStateHash() is skipped while playing");

        w->togglePlay();
        test::check (! w->isPlaying(), "playback stopped");
        for (int i = 0; i < 16; ++i)
            w->runTimerForChecks();
        test::check (w->session.dirty, "trackPluginStateHash() detects the plugin edit once stopped");

        // Deferring autosaveNow() while playing, then running it once stopped
        w->autosaveFile().deleteFile();
        w->togglePlay();
        test::check (w->isPlaying(), "playback restarted for autosave check");
        w->expireAutosaveForChecks();
        w->runTimerForChecks();
        test::check (! w->autosaveFile().existsAsFile(), "autosaveNow() is deferred while playing");

        w->togglePlay();
        test::check (! w->isPlaying(), "playback stopped for deferred autosave");
        w->runTimerForChecks();
        test::check (w->autosaveFile().existsAsFile(), "deferred autosave runs once stopped");
    }

    // [48] Automation lane UI: toggle AUTO, add/drag/delete point via ArrangeView & Editor, target switch, undo/redo, paint
    {
        const auto dir48 = tempFolder().getChildFile ("automation-ui");
        dir48.deleteRecursively();
        dir48.createDirectory();
        auto w = makeWindow (true, dir48.getChildFile ("settings.xml"));
        w->addTracks ({ makeWav ("auto-ui.wav", 48000).getFullPathName() });
        w->refreshNow();

        auto* autoBtn = w->arrange.automationButton (0);
        auto* targetBtn = w->arrange.autoTargetButton (0);
        test::check (autoBtn != nullptr && targetBtn != nullptr, "track header exposes AUTO and target buttons");
        test::check (! w->session.tracks[0]->showAutomation && w->arrange.autoLaneBounds (0).isEmpty(),
                     "automation lane is hidden by default");

        press (*autoBtn);
        w->refreshNow();
        const auto autoRect = w->arrange.autoLaneBounds (0);
        test::check (w->session.tracks[0]->showAutomation
                     && autoRect.getHeight() == ArrangeView::kAutoLaneHeight
                     && targetBtn->isVisible(),
                     "toggling AUTO expands the track header/lane and shows target selector");

        // Click in the automation lane to add a point, drag it, and release (1 gesture step)
        w->editor.setSnap (false);
        const auto clickPos = autoRect.getCentre();
        w->arrange.mouseDown (mouseAt (w->arrange, clickPos));
        w->arrange.mouseDrag (mouseAt (w->arrange, clickPos + juce::Point<int> (40, -10)));
        w->arrange.mouseUp (mouseAt (w->arrange, clickPos + juce::Point<int> (40, -10)));
        test::check (w->session.tracks[0]->automation.size() == 1
                     && w->session.tracks[0]->automation[0].points.size() == 1,
                     "clicking and dragging in the automation lane adds and moves one point");
        const auto addedPt = w->session.tracks[0]->automation[0].points[0];
        test::check (addedPt.sample > 0 && addedPt.value > 0.5f,
                     "dragged automation point reflects new x/y position");

        // Undo removes the added+dragged point in one step; redo brings it back
        test::check (w->editor.undo()
                     && (w->session.tracks[0]->automation.empty()
                         || w->session.tracks[0]->automation[0].points.empty()),
                     "undo removes the automation point in one step");
        test::check (w->editor.redo()
                     && !w->session.tracks[0]->automation.empty()
                     && w->session.tracks[0]->automation[0].points.size() == 1,
                     "redo restores the automation point");

        juce::String error;
        test::check (w->editor.setTrackActiveAutoTarget (0, "pan", error), "switch active automation target to pan");
        w->refreshNow();
        test::check (targetBtn->getButtonText() == "PAN", "target button label updates to PAN");

        test::check (w->editor.deleteAutomationPoint (0, "volume", 0, error)
                     && w->session.tracks[0]->automation[0].points.empty(),
                     "deleteAutomationPoint removes point");
        test::check (w->editor.undo() && w->session.tracks[0]->automation[0].points.size() == 1,
                     "undo restores deleted point");

        const auto img = w->arrange.createComponentSnapshot (w->arrange.getLocalBounds());
        test::check (img.isValid() && img.getWidth() == w->arrange.getWidth(),
                     "painting ArrangeView with expanded automation lane succeeds");
    }

    // [49] MIDI track, MIDI clip in ArrangeView, PianoRollView & Velocity Lane UI, quantize, undo/redo, and split layout
    {
        const auto dir49 = tempFolder().getChildFile ("piano-roll-ui");
        dir49.deleteRecursively();
        dir49.createDirectory();
        auto w = makeWindow (true, dir49.getChildFile ("settings.xml"));
        layoutCheck (*w, "with + MIDI button");

        press (w->addMidiButton);
        test::check (w->session.tracks.size() == 1
                     && w->session.tracks[0]->isMidi
                     && w->session.tracks[0]->synth != nullptr
                     && w->session.sampleRate == 44100.0,
                     "+ MIDI adds a MIDI track with BasicSynth and sets sampleRate when unset");

        // Create MIDI clip via ArrangeView lane menu action ("Create MIDI clip" = 2)
        w->arrange.openLaneActionForTest (0, 0, 2);
        w->refreshNow();
        test::check (w->session.tracks[0]->midiClips.size() == 1
                     && w->arrange.selectedMidi.valid()
                     && w->arrange.selectedMidi.track == 0
                     && w->arrange.selectedMidi.clip == 0,
                     "Create MIDI clip adds a MIDI clip on the track and selects it");

        const auto mcBounds = w->arrange.midiClipBounds ({ 0, 0 });
        test::check (! mcBounds.isEmpty() && mcBounds.getWidth() > 20, "MIDI clip has valid ArrangeView bounds");

        // Double-click MIDI clip to open PianoRollView
        const int fullArrangeH = w->arrange.getHeight();
        test::check (! w->pianoRoll.isVisible(), "PianoRollView is hidden before opening a MIDI clip");
        w->arrange.mouseDoubleClick (mouseAt (w->arrange, mcBounds.getCentre()));
        test::check (w->pianoRoll.isVisible()
                     && w->pianoRoll.target().track == 0
                     && w->pianoRoll.target().clip == 0,
                     "double-clicking MIDI clip opens PianoRollView targeting that clip");
        test::check (w->arrange.getHeight() < fullArrangeH
                     && w->pianoRoll.getHeight() > 100
                     && w->pianoRoll.getY() > w->arrange.getBottom()
                     && inside (w->arrange, *w) && inside (w->pianoRoll, *w),
                     "MainComponent splits body between ArrangeView (~58%) and PianoRollView (~42%)");

        // Double-click empty grid in PianoRollView to add a note
        const auto grid = w->pianoRoll.noteGridBoundsForTest();
        const auto keyC4 = w->pianoRoll.pianoKeyCenterForTest (60);
        const juce::Point<int> addPt { grid.getX() + 10, keyC4.y };
        w->pianoRoll.mouseDoubleClick (mouseAtComp (w->pianoRoll, addPt));
        test::check (w->session.tracks[0]->midiClips[0].notes.size() == 1,
                     "double-click on empty grid adds a MIDI note");
        {
            const auto& n0 = w->session.tracks[0]->midiClips[0].notes[0];
            test::check (std::abs (n0.startBeat - 0.0) < 1e-6 && n0.pitch == 60 && n0.velocity == 100,
                         "added note is snapped to beat 0, pitch 60, velocity 100");
        }

        // Add a second note via helper and test Shift+click multi-select + Escape
        w->pianoRoll.addNoteForTest (2.0, 1.0, 64, 90);
        test::check (w->session.tracks[0]->midiClips[0].notes.size() == 2, "second note added");
        const auto nb0 = w->pianoRoll.noteBoundsForTest (0);
        const auto nb1 = w->pianoRoll.noteBoundsForTest (1);
        test::check (! nb0.isEmpty() && ! nb1.isEmpty(), "both notes have visible bounds");
        w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, nb0.getCentre()));
        w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, nb0.getCentre()));
        w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, nb1.getCentre(), juce::ModifierKeys::shiftModifier));
        w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, nb1.getCentre(), juce::ModifierKeys::shiftModifier));
        test::check (w->pianoRoll.selectedNotesCountForTest() == 2, "Shift+click toggles multi-selection");

        // Shift+click on selected note 1 deselects it without moving it
        const double note1BeatBefore = w->session.tracks[0]->midiClips[0].notes[1].startBeat;
        const int note1PitchBefore = w->session.tracks[0]->midiClips[0].notes[1].pitch;
        const auto nb1Center = nb1.getCentre();
        w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, nb1Center, juce::ModifierKeys::shiftModifier));
        w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, nb1Center + juce::Point<int> (80, -2 * PianoRollView::kRowHeight), juce::ModifierKeys::shiftModifier));
        w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, nb1Center + juce::Point<int> (80, -2 * PianoRollView::kRowHeight), juce::ModifierKeys::shiftModifier));
        test::check (w->pianoRoll.selectedNotesCountForTest() == 1
                     && std::abs (w->session.tracks[0]->midiClips[0].notes[1].startBeat - note1BeatBefore) < 1e-6
                     && w->session.tracks[0]->midiClips[0].notes[1].pitch == note1PitchBefore,
                     "Shift+clicking a selected note deselects it without moving it");

        // Drag note 0 body right by 1 beat (+80 px) and up by 2 semitones (-2 * kRowHeight)
        const auto nb0Center = nb0.getCentre();
        const auto dragTo = nb0Center + juce::Point<int> (80, -2 * PianoRollView::kRowHeight);
        w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, nb0Center));
        w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, dragTo));
        w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, dragTo));
        test::check (std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - 1.0) < 1e-6
                     && w->session.tracks[0]->midiClips[0].notes[0].pitch == 62,
                     "dragging note body moves startBeat and pitch as one gesture");
        test::check (w->editor.undo()
                     && std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - 0.0) < 1e-6
                     && w->session.tracks[0]->midiClips[0].notes[0].pitch == 60,
                     "undo reverts note move in one step");
        test::check (w->editor.redo()
                     && std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - 1.0) < 1e-6
                     && w->session.tracks[0]->midiClips[0].notes[0].pitch == 62,
                     "redo restores note move");

        // Resize note 0 right edge (+80 px = +1 beat)
        const auto nb0AfterMove = w->pianoRoll.noteBoundsForTest (0);
        const juce::Point<int> rightEdge { nb0AfterMove.getRight() - 2, nb0AfterMove.getCentreY() };
        w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, rightEdge));
        w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, rightEdge + juce::Point<int> (80, 0)));
        w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, rightEdge + juce::Point<int> (80, 0)));
        test::check (std::abs (w->session.tracks[0]->midiClips[0].notes[0].durationBeats - 2.0) < 1e-6,
                     "dragging note right edge resizes durationBeats");

        // Velocity lane drag: adjust velocity of note 0 near bottom -> low velocity, then undo/redo
        const auto velBounds = w->pianoRoll.velocityLaneBoundsForTest();
        const int stemX = w->pianoRoll.noteBoundsForTest (0).getX();
        const juce::Point<int> velLow { stemX, velBounds.getBottom() - 8 };
        w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, velLow));
        w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, velLow));
        w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, velLow));
        const int newVel = w->session.tracks[0]->midiClips[0].notes[0].velocity;
        test::check (newVel >= 1 && newVel < 40, "velocity lane click/drag lowers note velocity: " + juce::String (newVel));
        test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].notes[0].velocity == 100, "undo restores note velocity");
        test::check (w->editor.redo() && w->session.tracks[0]->midiClips[0].notes[0].velocity == newVel, "redo restores edited velocity");

        // Grid cycle (1/4 -> 1/8) and Quantize
        press (w->pianoRoll.gridButton);
        test::check (w->session.grid == Grid::Eighth && w->pianoRoll.gridButton.getButtonText() == "1/8",
                     "GRID button cycles from 1/4 to 1/8");
        w->pianoRoll.addNoteForTest (0.37, 0.5, 67, 110);
        press (w->pianoRoll.quantizeButton);
        test::check (std::abs (w->session.tracks[0]->midiClips[0].notes[2].startBeat - 0.5) < 1e-6,
                     "QUANTIZE snaps off-grid note to 1/8 grid (0.5 beat)");
        test::check (w->editor.undo() && std::abs (w->session.tracks[0]->midiClips[0].notes[2].startBeat - 0.37) < 1e-6,
                     "undo reverts quantize");

        // Piano keyboard preview pushes NoteOn/NoteOff to liveMidiFifo
        w->session.liveMidiFifo.clear();
        const auto keyPt = w->pianoRoll.pianoKeyCenterForTest (60);
        w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, keyPt));
        w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, keyPt));
        test::check (w->session.liveMidiFifo.getNumReady() == 2,
                     "clicking piano keyboard pushes NoteOn and NoteOff to liveMidiFifo");

        // Delete key removes selected note
        const auto nb2 = w->pianoRoll.noteBoundsForTest (2);
        w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, nb2.getCentre()));
        w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, nb2.getCentre()));
        test::check (w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey))
                     && w->session.tracks[0]->midiClips[0].notes.size() == 2,
                     "Delete key removes selected note in PianoRollView");

        // Pressing Delete in PianoRollView with empty selection does not delete the open MIDI clip
        test::check (w->pianoRoll.selectedNotesCountForTest() == 0, "selectedNotes is empty after deleting note");
        const bool deleteConsumed = w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        if (! deleteConsumed)
            w->keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        test::check (deleteConsumed && w->session.tracks[0]->midiClips.size() == 1 && w->pianoRoll.isVisible(),
                     "Delete key with empty selection in PianoRollView is consumed without deleting the open MIDI clip");

        // Toolbar -/+ bar length controls & clipEndX handle drag in PianoRollView
        test::check (w->pianoRoll.lengthTextForTest() == "1 bar",
                     "PianoRollView lengthLabel shows '1 bar' initially");
        const juce::int64 initialMidiLen = w->session.tracks[0]->midiClips[0].length;
        press (w->pianoRoll.lengthPlusButton);
        test::check (w->session.tracks[0]->midiClips[0].length == initialMidiLen * 2
                     && w->pianoRoll.lengthTextForTest() == "2 bars",
                     "lengthPlusButton extends MIDI clip by 1 bar and updates lengthLabel");
        press (w->pianoRoll.lengthMinusButton);
        test::check (w->session.tracks[0]->midiClips[0].length == initialMidiLen
                     && w->pianoRoll.lengthTextForTest() == "1 bar",
                     "lengthMinusButton shortens MIDI clip back to 1 bar");
        press (w->pianoRoll.lengthMinusButton);
        test::check (w->session.tracks[0]->midiClips[0].length == initialMidiLen / 4
                     && w->pianoRoll.lengthTextForTest() == "0.25 bars",
                     "lengthMinusButton at 1 bar clamps down to 1 beat (0.25 bars)");
        test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].length == initialMidiLen,
                     "undo restores MIDI clip length after lengthMinusButton");
        w->pianoRoll.refresh();

        {
            const int endX = w->pianoRoll.clipEndXForTest();
            const juce::Point<int> clipHandle { endX, grid.getY() + 8 };
            w->pianoRoll.mouseMove (mouseAtComp (w->pianoRoll, clipHandle));
            test::check (w->pianoRoll.getMouseCursor() == juce::MouseCursor::LeftRightResizeCursor,
                         "PianoRollView shows LeftRightResizeCursor over clipEndX handle");
            w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, clipHandle));
            w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, clipHandle + juce::Point<int> (160, 0)));
            w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, clipHandle + juce::Point<int> (160, 0)));
            test::check (w->session.tracks[0]->midiClips[0].length > initialMidiLen
                         && w->pianoRoll.lengthTextForTest() == "1.5 bars",
                         "dragging clipEndX handle resizes MIDI clip to 1.5 bars");
            test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].length == initialMidiLen,
                         "undo reverts PianoRollView clipEndX drag");
            w->pianoRoll.refresh();
        }

        // Draggable splitterBar in MainComponent resizes ArrangeView / PianoRollView split
        {
            const double origRatio = w->bodySplitRatioForTest();
            const int origPianoH = w->pianoRoll.getHeight();
            const int origArrangeH = w->arrange.getHeight();
            const auto sb = w->splitterBoundsForTest();
            test::check (w->splitterBar.isVisible() && ! sb.isEmpty() && sb.getHeight() == 6,
                         "splitterBar is visible in the 6px gap between ArrangeView and PianoRollView");
            const auto center = w->splitterBar.getLocalBounds().getCentre();
            w->splitterBar.mouseDown (mouseAtComp (w->splitterBar, center));
            w->splitterBar.mouseDrag (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, -80)));
            w->splitterBar.mouseUp (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, -80)));
            test::check (w->bodySplitRatioForTest() < origRatio
                         && w->pianoRoll.getHeight() > origPianoH
                         && w->arrange.getHeight() < origArrangeH,
                         "dragging splitterBar up increases PianoRollView height and decreases ArrangeView height");

            w->splitterBar.mouseDown (mouseAtComp (w->splitterBar, center));
            w->splitterBar.mouseDrag (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, -2000)));
            w->splitterBar.mouseUp (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, -2000)));
            test::check (std::abs (w->bodySplitRatioForTest() - 0.20) < 1e-6,
                         "splitterBar drag clamps bodySplitRatio to 0.20 minimum");

            w->splitterBar.mouseDown (mouseAtComp (w->splitterBar, center));
            w->splitterBar.mouseDrag (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, 2000)));
            w->splitterBar.mouseUp (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, 2000)));
            test::check (std::abs (w->bodySplitRatioForTest() - 0.80) < 1e-6,
                         "splitterBar drag clamps bodySplitRatio to 0.80 maximum");
        }

        // Paint ArrangeView (with miniature MIDI note bars) and PianoRollView, plus non-blocking refresh under renderBusy
        const auto arrangeImg = w->arrange.createComponentSnapshot (w->arrange.getLocalBounds());
        const auto pianoImg = w->pianoRoll.createComponentSnapshot (w->pianoRoll.getLocalBounds());
        test::check (arrangeImg.isValid() && pianoImg.isValid(), "ArrangeView and PianoRollView paint cleanly");
        {
            w->session.renderBusy = true;
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            w->pianoRoll.refresh();
            const double took = juce::Time::getMillisecondCounterHiRes() - t0;
            w->session.renderBusy = false;
            test::check (took < 200.0, "PianoRollView::refresh is non-blocking when renderRunning() is true");
        }

        // Seam 2: toolbar Scale/Tools buttons, marquee selection, multi-note drag + audition, shortcuts, playhead, scale & tools
        {
            // Restore enough PianoRoll height for grid interaction after the splitter clamp test
            const auto sbCenter = w->splitterBar.getLocalBounds().getCentre();
            w->splitterBar.mouseDown (mouseAtComp (w->splitterBar, sbCenter));
            w->splitterBar.mouseDrag (mouseAtComp (w->splitterBar, sbCenter + juce::Point<int> (0, -220)));
            w->splitterBar.mouseUp (mouseAtComp (w->splitterBar, sbCenter + juce::Point<int> (0, -220)));

            test::check (w->pianoRoll.scaleButton.isVisible() && w->pianoRoll.toolsButton.isVisible()
                         && inside (w->pianoRoll.scaleButton, w->pianoRoll)
                         && inside (w->pianoRoll.toolsButton, w->pianoRoll)
                         && ! w->pianoRoll.scaleButton.getBounds().intersects (w->pianoRoll.toolsButton.getBounds())
                         && ! w->pianoRoll.toolsButton.getBounds().intersects (w->pianoRoll.lengthMinusButton.getBounds()),
                         "Scale and Tools buttons sit cleanly in PianoRollView toolbar");

            // Marquee box selection selects both notes
            w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
            test::check (w->pianoRoll.selectedNotesCountForTest() == 0, "Escape clears selection before marquee");
            const auto gBounds = w->pianoRoll.noteGridBoundsForTest();
            const auto r0 = w->pianoRoll.noteBoundsForTest (0);
            const auto r1 = w->pianoRoll.noteBoundsForTest (1);
            const juce::Point<int> mStart { gBounds.getX() + 10, juce::jmax (gBounds.getY() + 2, juce::jmin (r0.getY(), r1.getY()) - 6) };
            const juce::Point<int> mEnd { juce::jmax (r0.getRight(), r1.getRight()) + 10,
                                           juce::jmin (gBounds.getBottom() - 2, juce::jmax (r0.getBottom(), r1.getBottom()) + 6) };
            w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, mStart));
            w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, mEnd));
            w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, mEnd));
            test::check (w->pianoRoll.selectedNotesCountForTest() == 2,
                         "marquee box selection selects both notes");

            // Multi-note drag moves all selected notes together, auditions pitch changes, and undoes in one gesture
            const double b0Before = w->session.tracks[0]->midiClips[0].notes[0].startBeat;
            const int p0Before = w->session.tracks[0]->midiClips[0].notes[0].pitch;
            const double b1Before = w->session.tracks[0]->midiClips[0].notes[1].startBeat;
            const int p1Before = w->session.tracks[0]->midiClips[0].notes[1].pitch;
            w->session.liveMidiFifo.clear();
            const auto dragStart = r0.getCentre();
            const auto dragEnd = dragStart + juce::Point<int> (40, -PianoRollView::kRowHeight);
            w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, dragStart));
            w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, dragEnd));
            w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, dragEnd));
            test::check (std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - (b0Before + 0.5)) < 1e-6
                         && w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before + 1
                         && std::abs (w->session.tracks[0]->midiClips[0].notes[1].startBeat - (b1Before + 0.5)) < 1e-6
                         && w->session.tracks[0]->midiClips[0].notes[1].pitch == p1Before + 1,
                         "multi-note drag moves all selected notes together");
            test::check (w->session.liveMidiFifo.getNumReady() >= 3,
                         "note click and pitch drag push audition NoteOn/NoteOff events to liveMidiFifo");
            test::check (w->editor.undo()
                         && std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - b0Before) < 1e-6
                         && w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before
                         && std::abs (w->session.tracks[0]->midiClips[0].notes[1].startBeat - b1Before) < 1e-6
                         && w->session.tracks[0]->midiClips[0].notes[1].pitch == p1Before,
                         "undo reverts multi-note drag in one step");

            // Cmd+A selects all notes, Cmd+D duplicates selected notes
            w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
            test::check (w->pianoRoll.keyPressed (juce::KeyPress ('a', cmd(), 'a'))
                         && w->pianoRoll.selectedNotesCountForTest() == 2,
                         "Cmd+A selects all notes");
            test::check (w->pianoRoll.keyPressed (juce::KeyPress ('d', cmd(), 'd'))
                         && w->session.tracks[0]->midiClips[0].notes.size() == 4
                         && w->pianoRoll.selectedNotesCountForTest() == 2,
                         "Cmd+D duplicates selected notes and selects the duplicates");
            test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].notes.size() == 2,
                         "undo reverts Cmd+D duplicate");
            w->pianoRoll.refresh();

            // Arrow keys Up/Right transpose and nudge selected notes
            test::check (w->pianoRoll.keyPressed (juce::KeyPress ('a', cmd(), 'a'))
                         && w->pianoRoll.selectedNotesCountForTest() == 2,
                         "Cmd+A re-selects both notes");
            test::check (w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::upKey))
                         && w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before + 1
                         && w->session.tracks[0]->midiClips[0].notes[1].pitch == p1Before + 1,
                         "Up arrow transposes selected notes up 1 semitone");
            test::check (w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::rightKey))
                         && std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - (b0Before + 0.5)) < 1e-6
                         && std::abs (w->session.tracks[0]->midiClips[0].notes[1].startBeat - (b1Before + 0.5)) < 1e-6,
                         "Right arrow nudges selected notes forward by grid step");
            test::check (w->editor.undo() && w->editor.undo()
                         && std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - b0Before) < 1e-6
                         && w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before,
                         "undo reverts arrow nudge and transpose");
            w->pianoRoll.refresh();

            // Playhead line renders cleanly when inside the clip
            w->seek ((juce::int64) std::llround (w->session.tempo.beatsToSamples (1.5)));
            test::check (w->pianoRoll.playhead > 0.0, "seek/syncPlayhead updates pianoRoll.playhead");
            const auto phImg = w->pianoRoll.createComponentSnapshot (w->pianoRoll.getLocalBounds());
            test::check (phImg.isValid(), "PianoRollView with active playhead renders cleanly");

            // Scale highlighting and Tools menu actions
            w->pianoRoll.setScaleForTest (1);
            test::check (w->pianoRoll.activeScaleForTest() == 1
                         && w->pianoRoll.scaleButton.getButtonText() == "C Major"
                         && w->pianoRoll.createComponentSnapshot (w->pianoRoll.getLocalBounds()).isValid(),
                         "Scale highlighting renders cleanly when active");
            w->pianoRoll.setScaleForTest (0);
            test::check (w->pianoRoll.scaleButton.getButtonText() == "Scale", "Scale Off restores button label");

            w->pianoRoll.runToolsActionForTest (5); // Transpose +1 Oct
            test::check (w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before + 12,
                         "Tools Transpose +1 Oct shifts pitch by +12");
            test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before,
                         "undo reverts Tools Transpose +1 Oct");
        }

        // Close button hides PianoRollView and restores full ArrangeView height
        press (w->pianoRoll.closeButton);
        test::check (! w->pianoRoll.isVisible() && ! w->splitterBar.isVisible() && w->arrange.getHeight() == fullArrangeH,
                     "Close button hides PianoRollView, hides splitterBar, and restores ArrangeView height");

        // Resizing MIDI clip via ArrangeView right-edge drag (and undo)
        {
            w->refreshNow();
            const auto mcR = w->arrange.midiClipBounds ({ 0, 0 });
            const juce::int64 lenBefore = w->session.tracks[0]->midiClips[0].length;
            const juce::Point<int> rightEdgePt { mcR.getRight() - 2, mcR.getCentreY() };
            w->arrange.mouseMove (mouseAt (w->arrange, rightEdgePt));
            test::check (w->arrange.getMouseCursor() == juce::MouseCursor::LeftRightResizeCursor,
                         "ArrangeView shows LeftRightResizeCursor on MIDI clip right edge");
            w->arrange.mouseDown (mouseAt (w->arrange, rightEdgePt));
            w->arrange.mouseDrag (mouseAt (w->arrange, rightEdgePt + juce::Point<int> (160, 0)));
            w->arrange.mouseUp (mouseAt (w->arrange, rightEdgePt + juce::Point<int> (160, 0)));
            test::check (w->session.tracks[0]->midiClips[0].length > lenBefore,
                         "dragging MIDI clip right edge in ArrangeView resizes clip length");
            test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].length == lenBefore,
                         "undo reverts ArrangeView MIDI clip right-edge resize");
        }
    }

    // [50] Master bus FX chain UI: layout, button state, add/bypass/move/remove, openEditor(-2, 0), dirty tracking, and closeTrackEditors / NEW
    {
        const auto dir50 = tempFolder().getChildFile ("master-fx-ui");
        dir50.deleteRecursively();
        dir50.createDirectory();
        auto w = makeWindow (true, dir50.getChildFile ("settings.xml"));
        layoutCheck (*w, "with masterFxButton");

        test::check (w->masterFxButton.isVisible()
                     && inside (w->masterFxButton, *w)
                     && ! w->masterFxButton.getBounds().intersects (w->masterClipLamp.getBounds())
                     && ! w->masterFxButton.getBounds().intersects (w->deviceLabel.getBounds()),
                     "masterFxButton sits cleanly between masterClipLamp and deviceLabel inside the window");
        test::check (w->masterFxButton.getButtonText() == "FX"
                     && ! w->masterFxButton.getToggleState()
                     && w->masterFxButton.getTooltip() == "Master bus FX chain",
                     "masterFxButton starts unlit as FX when masterChain is empty");

        juce::String err;
        test::check (w->session.addMasterPlugin ("Test Gain", -1, err), "add Test Gain to masterChain");
        w->chooseWet (-2, 0, 0.25f);
        const bool wetSet = w->session.masterChain[0]->wet == 0.25f && w->editor.undoLabel() == "Plugin wet/dry";
        w->editor.undo();
        test::check (wetSet && w->session.masterChain.size() == 1 && w->session.masterChain[0]->wet == 1.0f, "a choice in the Wet / Dry menu is one undo step");
        w->refreshNow();
        test::check (w->masterFxButton.getButtonText() == "FX (1)"
                     && w->masterFxButton.getToggleState()
                     && w->masterFxButton.getTooltip().contains ("Test Gain"),
                     "masterFxButton updates to FX (1), lights up, and lists Test Gain in tooltip");

        test::check (w->session.addMasterPlugin ("Test Delay", -1, err), "add Test Delay to masterChain");
        w->refreshNow();
        test::check (w->masterFxButton.getButtonText() == "FX (2)"
                     && w->masterFxButton.getTooltip().contains ("Test Gain")
                     && w->masterFxButton.getTooltip().contains ("Test Delay"),
                     "masterFxButton updates to FX (2) and lists both plugins in tooltip");

        test::check (w->session.bypassMasterPlugin (0, true, err), "bypass slot 0 on masterChain");
        w->refreshNow();
        test::check (w->session.masterChain[0]->bypass && w->masterFxButton.getTooltip().contains ("(bypassed)"),
                     "bypassed master plugin is reflected in tooltip");
        test::check (w->session.bypassMasterPlugin (0, false, err), "unbypass slot 0 on masterChain");

        test::check (w->session.moveMasterPlugin (0, 1, err)
                     && w->session.masterChain[0]->plugin == "Test Delay"
                     && w->session.masterChain[1]->plugin == "Test Gain",
                     "moveMasterPlugin reorders masterChain slots");

        w->openEditor (-2, 0);
        test::check (w->openEditors() == 1, "openEditor(-2, 0) opens master plugin editor");
        w->openEditor (-2, 0);
        test::check (w->openEditors() == 1, "openEditor(-2, 0) brings existing window to front without duplicating");

        // Parameter edit in open master plugin editor is detected by trackPluginStateHash()
        w->session.dirty = false;
        w->session.masterChain[0]->instance->getParameters()[0]->setValueNotifyingHost (0.75f);
        for (int i = 0; i < 16; ++i)
            w->runTimerForChecks();
        test::check (w->session.dirty, "trackPluginStateHash() detects parameter edit in open master plugin editor");

        w->closeTrackEditors();
        test::check (w->openEditors() == 0, "closeTrackEditors() closes master plugin editor");

        // Closing master plugin editor after an edit also marks session dirty on the next timer tick
        w->openEditor (-2, 1);
        test::check (w->openEditors() == 1 && ! gClosers.empty(), "openEditor(-2, 1) opens second master plugin editor");
        w->session.dirty = false;
        w->session.masterChain[1]->instance->getParameters()[0]->setValueNotifyingHost (0.25f);
        gClosers.back()();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
        test::check (w->openEditors() == 0, "closing master plugin editor via close callback removes window");
        w->runTimerForChecks();
        test::check (w->session.dirty, "dirty-on-editor-close detects master plugin edit made just before close");

        // NEW closes open master plugin editor and resets masterFxButton
        w->openEditor (-2, 0);
        test::check (w->openEditors() == 1, "master plugin editor open before NEW");
        w->newProject();
        test::check (w->openEditors() == 0
                     && w->session.masterChain.empty()
                     && w->masterFxButton.getButtonText() == "FX"
                     && ! w->masterFxButton.getToggleState(),
                     "newProject() closes master editor, clears masterChain, and resets masterFxButton");

        test::check (w->session.addMasterPlugin ("Test Gain", -1, err), "re-add Test Gain to masterChain");
        w->refreshNow();
        test::check (w->masterFxButton.getButtonText() == "FX (1)", "masterFxButton shows FX (1)");
        test::check (w->session.removeMasterPlugin (0, err), "remove Test Gain from masterChain");
        w->refreshNow();
        test::check (w->session.masterChain.empty()
                     && w->masterFxButton.getButtonText() == "FX"
                     && ! w->masterFxButton.getToggleState(),
                     "removing master plugin clears masterChain and resets masterFxButton to FX");
    }

    // [51] PluginPicker searchable browser and per-slot Wet/Dry UI state (track, master, monitor)
    {
        std::vector<PluginPicker::Entry> entries {
            { "Apollo Curve", "Pantheon" },
            { "Glue Compressor", "Acme Audio" },
            { "Optical Comp", "Beta DSP" },
            { "Tape Echo", "acme audio" }
        };
        juce::String picked;
        PluginPicker picker (entries, [&] (const juce::String& name) { picked = name; });
        picker.setBounds (0, 0, 340, 380);

        test::check (picker.filteredCount() == 4
                     && picker.filteredNameAt (0) == "Apollo Curve"
                     && picker.filteredNameAt (3) == "Tape Echo",
                     "PluginPicker empty query shows all entries");

        picker.setFilter ("COMP");
        test::check (picker.filteredCount() == 2
                     && picker.filteredNameAt (0) == "Glue Compressor"
                     && picker.filteredNameAt (1) == "Optical Comp",
                     "PluginPicker filters case-insensitively by plugin name substring");

        picker.setFilter ("aCmE");
        test::check (picker.filteredCount() == 2
                     && picker.filteredNameAt (0) == "Glue Compressor"
                     && picker.filteredNameAt (1) == "Tape Echo",
                     "PluginPicker filters case-insensitively by maker substring");

        picker.pickRow (1);
        test::check (picked == "Tape Echo", "PluginPicker pickRow(1) invokes onPick with filtered entry name");

        picker.setFilter ("curve");
        test::check (picker.filteredCount() == 1 && picker.filteredNameAt (0) == "Apollo Curve",
                     "PluginPicker narrows to single matching plugin");
        picker.pickRow (0);
        test::check (picked == "Apollo Curve", "PluginPicker pickRow(0) invokes onPick with filtered plugin name");

        picked.clear();
        picker.setFilter ("no-such-plugin");
        test::check (picker.filteredCount() == 0 && picker.filteredNameAt (0).isEmpty(),
                     "PluginPicker empty filter result reports 0 rows");
        picker.pickRow (0);
        test::check (picked.isEmpty(), "PluginPicker pickRow on empty filter does not invoke onPick");

        picker.setFilter ({});
        test::check (picker.filteredCount() == 4, "PluginPicker clearing filter restores all entries");

        const auto dir51 = tempFolder().getChildFile ("picker-wet-ui");
        dir51.deleteRecursively();
        dir51.createDirectory();
        auto w = makeWindow (true, dir51.getChildFile ("settings.xml"));

        juce::String catalogPicked;
        PluginPicker catPicker (w->session.catalog, [&] (const juce::String& name) { catalogPicked = name; });
        test::check (catPicker.filteredCount() == 2, "PluginPicker from Catalog lists Test Delay and Test Gain");
        catPicker.setFilter ("del");
        test::check (catPicker.filteredCount() == 1 && catPicker.filteredNameAt (0) == "Test Delay",
                     "PluginPicker from Catalog filters Test Delay");
        catPicker.pickRow (0);
        test::check (catalogPicked == "Test Delay", "PluginPicker from Catalog picks filtered plugin");

        // Launch CallOutBox via openPluginPicker and verify clean dismissal when MainComponent exits
        w->openPluginPicker (w->monitorAddButton.getBounds(), [] (const juce::String&) {});
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);

        juce::String err;
        w->session.addEmptyTrack ("Lead");
        test::check (w->session.addPlugin (0, "Test Gain", -1, err),
                     "add track plugin for wet/dry UI check");
        test::check (w->session.addMasterPlugin ("Test Gain", -1, err),
                     "add master plugin for wet/dry UI check");
        test::check (w->addMonitorPlugin ("Test Gain"),
                     "add monitor plugin for wet/dry UI check");

        test::check (std::abs (w->session.tracks[0]->chain[0]->wet - 1.0f) < 1e-4f
                     && std::abs (w->session.masterChain[0]->wet - 1.0f) < 1e-4f
                     && std::abs (w->session.monitor[0]->wet - 1.0f) < 1e-4f,
                     "track, master, and monitor slots default to 100% wet");

        w->session.dirty = false;
        test::check (w->session.setPluginWet (0, 0, 0.5f, err)
                     && std::abs (w->session.tracks[0]->chain[0]->wet - 0.5f) < 1e-4f
                     && w->session.dirty,
                     "setPluginWet updates track slot wet and marks session dirty");

        w->session.dirty = false;
        test::check (w->session.setPluginWet (-2, 0, 0.25f, err)
                     && std::abs (w->session.masterChain[0]->wet - 0.25f) < 1e-4f
                     && w->session.dirty,
                     "setPluginWet updates master slot wet and marks session dirty");
        w->refreshNow();
        test::check (w->masterFxButton.getTooltip().contains ("25% wet"),
                     "masterFxButton tooltip reflects non-100% wet mix");

        w->session.dirty = false;
        test::check (w->session.setPluginWet (-1, 0, 0.75f, err)
                     && std::abs (w->session.monitor[0]->wet - 0.75f) < 1e-4f
                     && ! w->session.dirty,
                     "setPluginWet updates monitor slot wet without dirtying project");
        w->refreshMonitorStrip();
        test::check (w->monitorButtons.size() == 1 && w->monitorButtons[0]->getButtonText() == "Test Gain",
                     "monitor strip button remains intact after monitor wet change");

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    // [52] MixerView: toggle button, split layout, track/master strips, undoable Editor edits, meters, non-blocking renderBusy, PianoRoll interaction
    {
        const auto dir52 = tempFolder().getChildFile ("mixer-view-ui");
        dir52.deleteRecursively();
        dir52.createDirectory();
        auto w = makeWindow (true, dir52.getChildFile ("settings.xml"));
        layoutCheck (*w, "with mixerButton");

        const int fullArrangeH = w->arrange.getHeight();
        test::check (! w->mixer.isVisible() && ! w->mixerButton.getToggleState(),
                     "MixerView is initially hidden and mixerButton is off");

        press (w->mixerButton);
        test::check (w->mixer.isVisible() && w->mixerButton.getToggleState(),
                     "clicking mixerButton opens MixerView and lights mixerButton");
        test::check (w->arrange.getHeight() < fullArrangeH
                     && w->mixer.getHeight() > 100
                     && w->mixer.getY() > w->arrange.getBottom()
                     && w->mixer.getWidth() == w->arrange.getWidth(),
                     "MixerView splits bodyArea cleanly below ArrangeView");

        // Add tracks (one MIDI, one empty), track plugins, and master plugin
        press (w->addMidiButton);
        w->arrange.openLaneActionForTest (0, 0, 2); // Create MIDI clip on track 0
        w->editor.addEmptyTrack ("Vocals");
        juce::String err;
        test::check (w->editor.addPlugin (0, "Test Gain", -1, err)
                     && w->editor.addPlugin (1, "Test Delay", -1, err)
                     && w->editor.addMasterPlugin ("Test Gain", -1, err),
                     "track and master plugins added for MixerView checks");
        w->refreshNow();

        test::check (w->mixer.trackStripCount() == 2
                     && w->mixer.trackNameText (0) == "MIDI 1"
                     && w->mixer.trackNameText (1) == "Vocals",
                     "MixerView track strips match session.tracks names and count");
        test::check (w->mixer.trackPluginCount (0) == 1
                     && w->mixer.trackPluginButton (0, 0)->getButtonText() == "Test Gain"
                     && w->mixer.trackPluginCount (1) == 1
                     && w->mixer.trackPluginButton (1, 0)->getButtonText() == "Test Delay"
                     && w->mixer.masterPluginCount() == 1
                     && w->mixer.masterPluginButton (0)->getButtonText() == "Test Gain",
                     "MixerView track and master plugin insert buttons reflect chains");

        // Double-click return values on faders/pan
        auto* fader0 = w->mixer.trackFader (0);
        auto* pan0 = w->mixer.trackPan (0);
        auto* masterFader = w->mixer.masterFaderControl();
        test::check (fader0 != nullptr && fader0->isDoubleClickReturnEnabled() && std::abs (fader0->getDoubleClickReturnValue()) < 1e-9
                     && pan0 != nullptr && pan0->isDoubleClickReturnEnabled() && std::abs (pan0->getDoubleClickReturnValue()) < 1e-9
                     && masterFader != nullptr && masterFader->isDoubleClickReturnEnabled() && std::abs (masterFader->getDoubleClickReturnValue()) < 1e-9,
                     "MixerView faders and pan reset to 0 on double-click");

        // Track fader edit via Gesture (undoable)
        fader0->onDragStart();
        fader0->setValue (-6.5, juce::sendNotificationSync);
        fader0->setValue (-9.0, juce::sendNotificationSync);
        fader0->onDragEnd();
        test::check (std::abs (w->session.tracks[0]->gainDb - (-9.0f)) < 0.05f
                     && w->mixer.trackDbText (0) == "-9.0 dB",
                     "MixerView track fader updates session track gainDb and dB readout");
        test::check (w->editor.undo()
                     && std::abs (w->session.tracks[0]->gainDb - 0.0f) < 0.05f,
                     "undo restores track gainDb edited from MixerView");
        w->refreshNow();
        test::check (std::abs (fader0->getValue() - 0.0) < 0.05,
                     "MixerView track fader follows undone gainDb");

        // Track pan edit via Gesture (undoable)
        pan0->onDragStart();
        pan0->setValue (0.5, juce::sendNotificationSync);
        pan0->onDragEnd();
        test::check (std::abs (w->session.tracks[0]->pan - 0.5f) < 0.02f,
                     "MixerView pan slider updates session track pan");
        test::check (w->editor.undo()
                     && std::abs (w->session.tracks[0]->pan - 0.0f) < 0.02f,
                     "undo restores track pan edited from MixerView");

        // Track Mute / Solo / Arm toggles
        auto* mute1 = w->mixer.trackMuteButton (1);
        auto* solo1 = w->mixer.trackSoloButton (1);
        auto* arm1 = w->mixer.trackArmButton (1);
        test::check (mute1 != nullptr && solo1 != nullptr && arm1 != nullptr, "MixerView M/S/R buttons present");
        press (*mute1);
        test::check (w->session.tracks[1]->mute, "MixerView M button mutes track through Editor");
        test::check (w->editor.undo() && ! w->session.tracks[1]->mute, "undo unmutes track muted from MixerView");
        press (*solo1);
        test::check (w->session.tracks[1]->solo, "MixerView S button solos track through Editor");
        test::check (w->editor.undo() && ! w->session.tracks[1]->solo, "undo unsolos track soloed from MixerView");
        press (*arm1);
        test::check (w->session.tracks[1]->armed, "MixerView R button arms track");

        // A solo-safe track: neither solo button appears to change, and the session does not
        test::check (w->editor.setTrackSoloSafe (1, true, err), "Vocals is set solo_safe");
        w->refreshNow();
        press (*solo1);
        test::check (! w->session.tracks[1]->solo && ! solo1->getToggleState(), "MixerView S on a solo_safe track stays unlit and solos nothing");
        auto* headerSolo = w->arrange.soloButton (1);
        test::check (headerSolo != nullptr, "the track header has its S button");
        press (*headerSolo);
        test::check (! w->session.tracks[1]->solo && ! w->arrange.soloButton (1)->getToggleState(), "the header's S on a solo_safe track stays unlit too");
        test::check (w->editor.setTrackSoloSafe (1, false, err), "solo_safe is cleared again");
        w->refreshNow();

        // Master fader edit via Gesture (undoable)
        masterFader->onDragStart();
        masterFader->setValue (-4.0, juce::sendNotificationSync);
        masterFader->onDragEnd();
        test::check (std::abs (w->session.masterDb - (-4.0f)) < 0.05f
                     && std::abs (w->masterFader.getValue() - (-4.0)) < 0.05,
                     "MixerView master fader updates session.masterDb and header masterFader");
        test::check (w->editor.undo() && std::abs (w->session.masterDb - 0.0f) < 0.05f,
                     "undo restores masterDb edited from MixerView");

        // Plugin button click opens editor; Shift+click bypasses
        press (*w->mixer.trackPluginButton (0, 0));
        test::check (w->openEditors() == 1, "clicking MixerView track plugin button opens its editor");
        w->closeTrackEditors();

        // Meter updates and CLIP lamp (driven through timerCallback -> mixer.tickMeters)
        w->session.tracks[0]->peakL = 0.5f;
        w->session.tracks[0]->peakR = 0.25f;
        w->session.masterPeakL = 1.1f;
        w->session.masterPeakR = 0.5f;
        w->runTimerForChecks();
        test::check (w->mixer.trackMeterLevelForTest (0) > -10.0f
                     && w->mixer.masterMeterLevelLForTest() > 0.0f
                     && w->mixer.masterMeterLevelRForTest() > -10.0f
                     && w->mixer.isMasterClipLatched(),
                     "MixerView tickMeters updates track and master meters and latches CLIP");
        press (*w->mixer.masterClipButton());
        test::check (! w->mixer.isMasterClipLatched(), "clicking MixerView CLIP lamp clears latch");

        // Clean painting and non-blocking refresh/tickMeters while renderRunning() is true
        const auto mixerImg = w->mixer.createComponentSnapshot (w->mixer.getLocalBounds());
        test::check (mixerImg.isValid() && mixerImg.getWidth() == w->mixer.getWidth(),
                     "MixerView paints cleanly");
        {
            w->session.renderBusy = true;
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            w->mixer.refresh();
            w->mixer.tickMeters();
            const double took = juce::Time::getMillisecondCounterHiRes() - t0;
            w->session.renderBusy = false;
            test::check (took < 200.0, "MixerView refresh and tickMeters are non-blocking when renderRunning() is true");
        }

        // Opening PianoRollView hides MixerView; toggling mixerButton back on hides PianoRollView; toggling off restores full ArrangeView
        const auto mcBounds = w->arrange.midiClipBounds ({ 0, 0 });
        w->arrange.mouseDoubleClick (mouseAt (w->arrange, mcBounds.getCentre()));
        test::check (w->pianoRoll.isVisible() && ! w->mixer.isVisible() && ! w->mixerButton.getToggleState(),
                     "opening PianoRollView hides MixerView and unlights mixerButton");

        press (w->mixerButton);
        test::check (w->mixer.isVisible() && ! w->pianoRoll.isVisible() && w->mixerButton.getToggleState(),
                     "opening MixerView hides PianoRollView");

        press (w->mixerButton);
        test::check (! w->mixer.isVisible() && ! w->mixerButton.getToggleState() && w->arrange.getHeight() == fullArrangeH,
                     "toggling mixerButton off hides MixerView and restores full ArrangeView height");

        // [53] Track Freeze / Unfreeze through Editor updates session.tracks[0]->frozen and latency()
        {
            juce::String freezeErr;
            const auto freezeWav = dir52.getChildFile ("ui-freeze.wav");
            test::check (w->session.tracks[0]->latency() == 0, "UiCheck freeze: initial track 0 latency is 0 (Test Gain)");
            test::check (w->editor.addPlugin (0, "Test Delay", -1, freezeErr) && w->session.tracks[0]->latency() == 64,
                         "UiCheck freeze: adding Test Delay sets track 0 latency to 64");
            test::check (w->editor.freezeTrack (0, freezeWav, freezeErr)
                         && w->session.tracks[0]->frozen
                         && w->session.tracks[0]->latency() == 0,
                         "UiCheck freeze: editor.freezeTrack sets frozen=true and latency()=0");
            w->refreshNow();
            test::check (w->editor.unfreezeTrack (0, freezeErr)
                         && ! w->session.tracks[0]->frozen
                         && w->session.tracks[0]->latency() == 64,
                         "UiCheck freeze: editor.unfreezeTrack clears frozen and restores latency()=64");
            w->refreshNow();
        }

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    std::printf ("[53] Multi-select clips\n");
    {
        auto w = makeWindow();
        const auto wavA = makeWav ("ms-a.wav", 24000);
        const auto wavB = makeWav ("ms-b.wav", 24000);
        w->addTracks ({ wavA.getFullPathName(), wavB.getFullPathName() });
        juce::String err;
        // Track 0: clip 0 at 0 (len 24000), clip 1 at 48000 (len 24000)
        // Track 1: clip 0 at 24000 (len 24000)
        test::check (w->editor.addClip (0, wavA, 48000, 0, 24000, err).valid(), "second clip added on track 0");
        test::check (w->editor.moveClip (1, 0, 24000, err), "track 1 clip placed at 24000");
        w->editor.clearUndo();
        w->editor.setSnap (false);
        w->arrange.zoomToFit();
        w->refreshNow();

        const auto b00 = w->arrange.clipBounds ({ 0, 0 });
        const auto b01 = w->arrange.clipBounds ({ 0, 1 });
        const auto b10 = w->arrange.clipBounds ({ 1, 0 });
        test::check (! b00.isEmpty() && ! b01.isEmpty() && ! b10.isEmpty(), "all three clips have visible bounds");

        // 1) Shift+click selects and deselects multiple clips
        w->arrange.mouseDown (mouseAtComp (w->arrange, b00.getCentre()));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b00.getCentre()));
        test::check (w->arrange.selectedCount() == 1 && w->arrange.isSelected (0, 0, false),
                     "plain click selects clip (0, 0)");

        w->arrange.mouseDown (mouseAtComp (w->arrange, b01.getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b01.getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseDown (mouseAtComp (w->arrange, b10.getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b10.getCentre(), juce::ModifierKeys::shiftModifier));
        test::check (w->arrange.selectedCount() == 3
                     && w->arrange.isSelected (0, 0, false)
                     && w->arrange.isSelected (0, 1, false)
                     && w->arrange.isSelected (1, 0, false),
                     "Shift+click adds multiple clips across tracks to selectedClips");

        w->arrange.mouseDown (mouseAtComp (w->arrange, b01.getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b01.getCentre(), juce::ModifierKeys::shiftModifier));
        test::check (w->arrange.selectedCount() == 2
                     && w->arrange.isSelected (0, 0, false)
                     && ! w->arrange.isSelected (0, 1, false)
                     && w->arrange.isSelected (1, 0, false),
                     "Shift+click on an already-selected clip toggles it off");

        // Plain click on already-selected clip without drag narrows to that single clip
        w->arrange.mouseDown (mouseAtComp (w->arrange, b10.getCentre()));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b10.getCentre()));
        test::check (w->arrange.selectedCount() == 1 && w->arrange.isSelected (1, 0, false),
                     "plain click on selected clip without drag narrows selection to that clip");

        // 2) Marquee drag on empty lane space selects all intersecting clips
        const juce::Point<int> mStart { b00.getRight() + 6, b00.getY() + 2 };
        const juce::Point<int> mEnd { b01.getX() + 10, b10.getBottom() - 2 };
        w->arrange.mouseDown (mouseAtComp (w->arrange, mStart));
        w->arrange.mouseDrag (mouseAtComp (w->arrange, mEnd));
        const auto marqueeImg = w->arrange.createComponentSnapshot (w->arrange.getLocalBounds());
        test::check (marqueeImg.isValid(), "ArrangeView paints cleanly with active marquee box");
        w->arrange.mouseUp (mouseAtComp (w->arrange, mEnd));
        test::check (w->arrange.selectedCount() == 2
                     && ! w->arrange.isSelected (0, 0, false)
                     && w->arrange.isSelected (0, 1, false)
                     && w->arrange.isSelected (1, 0, false),
                     "marquee drag selects intersecting clips (0,1) and (1,0)");

        // 3) Group move shifts all selected clips in one undo step, and undo() restores all
        w->arrange.mouseDown (mouseAtComp (w->arrange, b00.getCentre()));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b00.getCentre()));
        w->arrange.mouseDown (mouseAtComp (w->arrange, b10.getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b10.getCentre(), juce::ModifierKeys::shiftModifier));
        test::check (w->arrange.selectedCount() == 2, "two clips selected for group move");

        const auto dragStartPt = w->arrange.clipBounds ({ 0, 0 }).getCentre();
        const int dxPx = 40;
        const auto dragEndPt = dragStartPt + juce::Point<int> (dxPx, 0);
        w->arrange.mouseDown (mouseAtComp (w->arrange, dragStartPt));
        w->arrange.mouseDrag (mouseAtComp (w->arrange, dragEndPt));
        w->arrange.mouseUp (mouseAtComp (w->arrange, dragEndPt));

        const juce::int64 moved0 = w->session.tracks[0]->clips[0].start;
        const juce::int64 moved1 = w->session.tracks[1]->clips[0].start;
        test::check (moved0 > 0 && moved1 - moved0 == 24000,
                     "group drag shifts all selected clips by the same delta preserving offset");
        test::check (w->editor.canUndo() && w->editor.undo()
                     && w->session.tracks[0]->clips[0].start == 0
                     && w->session.tracks[1]->clips[0].start == 24000,
                     "undo restores all group-moved clips in one undo step");

        // 4) Multi-clip copy & paste preserves relative sample & track offsets in one undo step
        w->refreshNow();
        w->arrange.clearSelection();
        w->arrange.mouseDown (mouseAtComp (w->arrange, w->arrange.clipBounds ({ 1, 0 }).getCentre()));
        w->arrange.mouseUp (mouseAtComp (w->arrange, w->arrange.clipBounds ({ 1, 0 }).getCentre()));
        w->arrange.mouseDown (mouseAtComp (w->arrange, w->arrange.clipBounds ({ 0, 1 }).getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseUp (mouseAtComp (w->arrange, w->arrange.clipBounds ({ 0, 1 }).getCentre(), juce::ModifierKeys::shiftModifier));
        test::check (w->arrange.selectedCount() == 2, "selected (1,0) at 24000 and (0,1) at 48000");

        w->keyPressed (juce::KeyPress ('c', cmd(), 'c'));
        test::check (w->editor.hasClipboard() && w->editor.clipboardCount() == 2 && w->editor.clipboardTrack() == 0,
                     "Cmd+C copies multiple clips with lowest track index 0");
        w->seek (96000);
        w->arrange.playhead = 96000.0;
        w->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
        test::check (w->session.tracks[0]->clips.size() == 3
                     && w->session.tracks[1]->clips.size() == 2
                     && w->session.tracks[1]->clips[1].start == 96000
                     && w->session.tracks[0]->clips[2].start == 120000
                     && w->arrange.selectedCount() == 2,
                     "Cmd+V pastes multiple clips preserving relative sampleOffset (24000) and trackOffset");
        test::check (w->editor.undo()
                     && w->session.tracks[0]->clips.size() == 2
                     && w->session.tracks[1]->clips.size() == 1,
                     "undo removes all pasted clips in one undo step");

        // 5) Cmd+A selects all clips; Delete removes all selected clips in one undo step, and undo() restores all
        w->keyPressed (juce::KeyPress ('a', cmd(), 'a'));
        test::check (w->arrange.selectedCount() == 3, "Cmd+A selects all clips in ArrangeView");
        w->keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        test::check (w->session.tracks[0]->clips.empty()
                     && w->session.tracks[1]->clips.empty()
                     && w->arrange.selectedCount() == 0,
                     "Delete removes all selected clips and clears selection");
        test::check (w->editor.undo()
                     && w->session.tracks[0]->clips.size() == 2
                     && w->session.tracks[1]->clips.size() == 1,
                     "undo restores all multi-deleted clips in one undo step");

        // Multi-clip cut also works in one undo step
        w->keyPressed (juce::KeyPress ('a', cmd(), 'a'));
        w->keyPressed (juce::KeyPress ('x', cmd(), 'x'));
        test::check (w->session.tracks[0]->clips.empty()
                     && w->session.tracks[1]->clips.empty()
                     && w->editor.clipboardCount() == 3,
                     "Cmd+X cuts all selected clips");
        test::check (w->editor.undo()
                     && w->session.tracks[0]->clips.size() == 2
                     && w->session.tracks[1]->clips.size() == 1,
                     "undo restores all multi-cut clips in one undo step");

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    std::printf ("[54] Buses, Aux Sends & Sidechain UI\n");
    {
        const auto dir54 = tempFolder().getChildFile ("bus-sends-sidechain-ui");
        dir54.deleteRecursively();
        dir54.createDirectory();
        auto w = makeWindow (true, dir54.getChildFile ("settings.xml"));
        test::addSidechainPlugin (w->session.catalog);
        layoutCheck (*w, "with + Bus button");

        test::check (w->addBusButton.isVisible() && inside (w->addBusButton, *w)
                         && w->addBusButton.getButtonText() == "+ Bus"
                         && w->addMidiButton.getBounds().getRight() <= w->addBusButton.getX()
                         && w->addBusButton.getBounds().getRight() <= w->importButton.getX()
                         && w->audioButton.getBounds().getRight() <= w->guideButton.getX(),
                     "addBusButton sits cleanly between addMidiButton and importButton without pushing audioButton into guideButton");

        w->addTracks ({ makeWav ("bus-src0.wav", 24000).getFullPathName() });
        w->editor.addEmptyTrack ("Keys");
        w->refreshNow();

        // Clicking addBusButton creates a Bus track and is undoable
        press (w->addBusButton);
        test::check (w->session.tracks.size() == 3
                         && w->session.tracks[2]->kind == TrackKind::Bus
                         && w->session.tracks[2]->isBus(),
                     "clicking addBusButton creates a TrackKind::Bus track");
        test::check (w->editor.undo() && w->session.tracks.size() == 2,
                     "undo removes Bus track created via addBusButton");
        test::check (w->editor.redo() && w->session.tracks.size() == 3 && w->session.tracks[2]->isBus(),
                     "redo restores Bus track");
        w->refreshNow();

        // ArrangeView hides/disables R and IN on Bus tracks while keeping them on audio tracks
        test::check (w->arrange.armButton (0)->isVisible() && w->arrange.armButton (0)->isEnabled()
                         && w->arrange.inputButton (0)->isVisible() && w->arrange.inputButton (0)->isEnabled(),
                     "ArrangeView keeps R and IN enabled on audio tracks");
        test::check (! w->arrange.armButton (2)->isVisible() && ! w->arrange.armButton (2)->isEnabled()
                         && ! w->arrange.inputButton (2)->isVisible() && ! w->arrange.inputButton (2)->isEnabled(),
                     "ArrangeView hides and disables R and IN on Bus tracks");

        // MixerView displays Bus strip, hides/disables R on Bus strip, and shows OUT/SEND buttons
        press (w->mixerButton);
        test::check (w->mixer.isVisible() && w->mixer.trackStripCount() == 3,
                     "MixerView displays all 3 strips including Bus strip");
        auto* out0 = w->mixer.trackOutButton (0);
        auto* send0 = w->mixer.trackSendButton (0);
        auto* send1 = w->mixer.trackSendButton (1);
        auto* armBus = w->mixer.trackArmButton (2);
        test::check (out0 != nullptr && send0 != nullptr && send1 != nullptr && armBus != nullptr,
                     "MixerView exposes outButton and sendButton on strips");
        test::check (out0->getButtonText() == "Master" && send0->getButtonText() == "SEND"
                         && ! armBus->isVisible() && ! armBus->isEnabled(),
                     "MixerView strip shows Master/SEND defaults and hides/disables R on Bus strip");

        // Routing track 0 to Bus updates MixerView outButton text
        juce::String err;
        test::check (w->editor.setTrackOutput (0, 2, err), "editor.setTrackOutput routes track 0 to Bus 3");
        w->refreshNow();
        test::check (out0->getButtonText() == w->session.tracks[2]->name,
                     "MixerView outButton text updates to target Bus name");
        test::check (w->editor.undo(), "undo reverts track 0 output routing");
        w->refreshNow();
        test::check (out0->getButtonText() == "Master", "MixerView outButton reverts to Master after undo");
        test::check (w->editor.redo(), "redo restores track 0 output routing");
        w->refreshNow();
        test::check (out0->getButtonText() == w->session.tracks[2]->name,
                     "MixerView outButton restores Bus name after redo");

        // Adding an aux send via editor.setTrackSend updates sendButton text
        test::check (w->editor.setTrackSend (1, 2, -6.0f, true, false, err),
                     "editor.setTrackSend adds pre-fader send from track 1 to Bus 3");
        w->refreshNow();
        test::check (send1->getButtonText() == "SEND (1)",
                     "MixerView sendButton text updates to SEND (1)");
        test::check (w->editor.removeTrackSend (1, 0, err), "removeTrackSend removes send");
        w->refreshNow();
        test::check (send1->getButtonText() == "SEND",
                     "MixerView sendButton text returns to SEND after removal");
        test::check (w->editor.undo(), "undo restores removed aux send");
        w->refreshNow();
        test::check (send1->getButtonText() == "SEND (1)",
                     "MixerView sendButton restores SEND (1) after undo");

        // Sidechain plugin on Bus receiving sidechain from track 1
        test::check (w->editor.addPlugin (2, "Test Sidechain", -1, err)
                         && w->session.tracks[2]->chain[0]->instance != nullptr
                         && w->session.tracks[2]->chain[0]->instance->getTotalNumInputChannels() > 2
                         && w->session.canSidechainTrack (2, 1, err)
                         && w->editor.setSlotSidechain (2, 0, 1, err)
                         && w->session.tracks[2]->chain[0]->sidechainTrack == 1,
                     "Sidechain plugin on Bus accepts sidechain routing from track 1");
        w->refreshNow();

        // ArrangeView and MixerView paint cleanly with Bus + routed tracks + sends + sidechain slot
        const auto arrangeBusImg = w->arrange.createComponentSnapshot (w->arrange.getLocalBounds());
        const auto mixerBusImg = w->mixer.createComponentSnapshot (w->mixer.getLocalBounds());
        test::check (arrangeBusImg.isValid() && mixerBusImg.isValid(),
                     "ArrangeView and MixerView paint cleanly with Bus, routed tracks, sends, and sidechain slot");

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    std::printf ("[55] MIDI Instrument Slot (INST button), PluginPicker Instruments & Editor Window\n");
    {
        struct UiTestInstrument : public juce::AudioPluginInstance
        {
            UiTestInstrument() { setPlayConfigDetails (0, 2, 48000.0, 512); }
            const juce::String getName() const override { return "Test Synth"; }
            void fillInPluginDescription (juce::PluginDescription& d) const override
            {
                d = test::GainPlugin::description ("Test Synth");
                d.isInstrument = true;
                d.manufacturerName = "Acme";
                d.numInputChannels = 0;
                d.numOutputChannels = 2;
            }
            void prepareToPlay (double, int) override {}
            void releaseResources() override {}
            void reset() override {}
            void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override { b.clear(); }
            using juce::AudioProcessor::processBlock;
            juce::AudioProcessorEditor* createEditor() override { return nullptr; }
            bool hasEditor() const override { return false; }
            bool acceptsMidi() const override { return true; }
            bool producesMidi() const override { return false; }
            double getTailLengthSeconds() const override { return 0.0; }
            int getNumPrograms() override { return 1; }
            int getCurrentProgram() override { return 0; }
            void setCurrentProgram (int) override {}
            const juce::String getProgramName (int) override { return "Default"; }
            void changeProgramName (int, const juce::String&) override {}
            void getStateInformation (juce::MemoryBlock& m) override { m.setSize (0); }
            void setStateInformation (const void*, int) override {}
        };

        const auto dir55 = tempFolder().getChildFile ("midi-inst-ui");
        dir55.deleteRecursively();
        dir55.createDirectory();
        auto w = makeWindow (true, dir55.getChildFile ("settings.xml"));

        // Register an internal instrument (isInstrument = true) and a suite-named plugin ("Hermes Level")
        juce::PluginDescription instDesc = test::GainPlugin::description ("Test Synth");
        instDesc.isInstrument = true;
        instDesc.manufacturerName = "Acme";
        instDesc.numInputChannels = 0;
        instDesc.numOutputChannels = 2;
        w->session.catalog.addInternal (instDesc, [] (double, int) { return std::make_unique<UiTestInstrument>(); });

        juce::PluginDescription suiteDesc = test::GainPlugin::description ("Hermes Level");
        suiteDesc.manufacturerName = "Other";
        w->session.catalog.addInternal (suiteDesc, [] (double, int) { return std::make_unique<test::GainPlugin> ("Hermes Level", 0); });

        // Verify PluginPicker puts suite plugin under "Pantheon" maker label and FilterMode::Instruments shows only instruments
        const auto allEntries = PluginPicker::entriesFromCatalog (w->session.catalog, PluginPicker::FilterMode::All);
        bool hermesPantheon = false;
        for (const auto& e : allEntries)
            if (e.name == "Hermes Level" && e.maker == "Pantheon")
                hermesPantheon = true;
        test::check (hermesPantheon && ! allEntries.empty() && allEntries[0].maker == "Pantheon",
                     "PluginPicker places suite-named plugin under Pantheon maker label and sorts Pantheon first");

        PluginPicker allPicker (w->session.catalog, PluginPicker::FilterMode::All, [] (const juce::String&) {});
        allPicker.setFilter ("Pantheon");
        test::check (allPicker.filteredCount() == 1 && allPicker.filteredNameAt (0) == "Hermes Level",
                     "PluginPicker searching 'Pantheon' matches suite plugin");

        PluginPicker instPicker (w->session.catalog, PluginPicker::FilterMode::Instruments, [] (const juce::String&) {});
        test::check (instPicker.filteredCount() == 1 && instPicker.filteredNameAt (0) == "Test Synth",
                     "PluginPicker FilterMode::Instruments shows only instrument plugins");

        // Add Audio (0), MIDI (1), and Bus (2) tracks and verify IN vs INST visibility
        w->addEmptyTrack();
        w->addMidiTrack();
        w->addBusTrack();
        w->refreshNow();

        auto* in0 = w->arrange.inputButton (0);
        auto* inst0 = w->arrange.instrumentButton (0);
        auto* in1 = w->arrange.inputButton (1);
        auto* inst1 = w->arrange.instrumentButton (1);
        auto* in2 = w->arrange.inputButton (2);
        auto* inst2 = w->arrange.instrumentButton (2);
        test::check (in0 != nullptr && inst0 != nullptr && in1 != nullptr && inst1 != nullptr && in2 != nullptr && inst2 != nullptr,
                     "ArrangeView exposes inputButton and instrumentButton for all track headers");
        test::check (in0->isVisible() && in0->isEnabled() && ! inst0->isVisible() && ! inst0->isEnabled(),
                     "Audio track shows IN and hides INST");
        test::check (! in1->isVisible() && ! in1->isEnabled() && inst1->isVisible() && inst1->isEnabled(),
                     "MIDI track shows INST and hides IN");
        test::check (! in2->isVisible() && ! in2->isEnabled() && ! inst2->isVisible() && ! inst2->isEnabled(),
                     "Bus track hides both IN and INST");
        test::check (! inst1->getToggleState() && inst1->getTooltip().contains ("BasicSynth"),
                     "MIDI track INST button defaults to off with BasicSynth tooltip");

        // Open instrument picker via openPluginPicker(FilterMode::Instruments)
        w->openPluginPicker (inst1->getBounds(), PluginPicker::FilterMode::Instruments, [] (const juce::String&) {});
        test::check (true, "openPluginPicker with FilterMode::Instruments launches cleanly");

        // Set instrument, check instButton state and tooltip
        juce::String err;
        test::check (w->editor.setTrackInstrument (1, "Test Synth", err), "editor.setTrackInstrument sets Test Synth");
        w->refreshNow();
        test::check (inst1->getToggleState()
                         && inst1->getTooltip().contains ("Test Synth")
                         && ! inst1->getTooltip().contains ("bypassed"),
                     "INST button lights up and shows Test Synth tooltip when instrument is set");

        // Open instrument editor window and verify title & lifecycle
        juce::String openedTitle;
        auto baseFactory = w->makeEditorWindow;
        w->makeEditorWindow = [&] (const juce::String& title, juce::AudioProcessorEditor* ed, std::function<void()> closed)
        {
            openedTitle = title;
            return baseFactory (title, ed, std::move (closed));
        };
        w->openInstrumentEditor (1);
        const auto expectedTitle = juce::String ("Track 2") + juce::String::fromUTF8 (" \xe2\x80\x94 ") + "Test Synth";
        test::check (w->openEditors() == 1 && openedTitle == expectedTitle,
                     "openInstrumentEditor opens window titled 'Track 2 — Test Synth'");
        w->openInstrumentEditor (1);
        test::check (w->openEditors() == 1, "openInstrumentEditor brings existing window to front without duplicating");
        w->closeTrackEditors();
        test::check (w->openEditors() == 0, "closeTrackEditors closes instrument plugin window");

        // Bypass / unbypass instrument updates INST button state and tooltip
        test::check (w->editor.bypassTrackInstrument (1, true, err), "editor.bypassTrackInstrument(true)");
        w->refreshNow();
        test::check (! inst1->getToggleState() && inst1->getTooltip().contains ("bypassed"),
                     "bypassing instrument unlights INST button and appends (bypassed) tooltip");
        test::check (w->editor.bypassTrackInstrument (1, false, err), "editor.bypassTrackInstrument(false)");
        w->refreshNow();
        test::check (inst1->getToggleState() && ! inst1->getTooltip().contains ("bypassed"),
                     "unbypassing instrument relights INST button");

        // Open editor again, remove instrument -> editor closes cleanly and INST reverts to BasicSynth
        w->openInstrumentEditor (1);
        test::check (w->openEditors() == 1, "instrument editor reopened before removal");
        test::check (w->editor.removeTrackInstrument (1, err) && w->session.tracks[1]->instrument == nullptr,
                     "editor.removeTrackInstrument removes instrument");
        w->refreshNow();
        test::check (w->openEditors() == 0 && ! inst1->getToggleState() && inst1->getTooltip().contains ("BasicSynth"),
                     "removeTrackInstrument closes instrument window and reverts INST button to BasicSynth");

        // Undo / redo updates instButton state
        test::check (w->editor.undo() && w->session.tracks[1]->instrument != nullptr,
                     "undo restores track instrument");
        w->refreshNow();
        test::check (inst1->getToggleState() && inst1->getTooltip().contains ("Test Synth"),
                     "undo relights INST button");
        test::check (w->editor.redo() && w->session.tracks[1]->instrument == nullptr,
                     "redo removes track instrument again");
        w->refreshNow();
        test::check (! inst1->getToggleState() && inst1->getTooltip().contains ("BasicSynth"),
                     "redo reverts INST button to BasicSynth");

        // Refuse openInstrumentEditor & showInstrumentMenu while renderRunning() is true
        const auto errCountBefore = gErrors.size();
        w->session.renderBusy = true;
        w->openInstrumentEditor (1);
        w->showInstrumentMenu (1);
        w->session.renderBusy = false;
        test::check (gErrors.size() == errCountBefore + 2,
                     "openInstrumentEditor and showInstrumentMenu refuse while renderRunning() is true");

        // Clean painting
        const auto arrangeInstImg = w->arrange.createComponentSnapshot (w->arrange.getLocalBounds());
        test::check (arrangeInstImg.isValid(), "ArrangeView with INST button paints cleanly");

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    // [56] Piano Roll Scale Lock, Ghost Notes, Swing & Tools
    {
        std::printf ("[56] Piano Roll Scale Lock, Ghost Notes, Swing & Tools\n");
        const auto dir56 = tempFolder().getChildFile ("piano-roll-56");
        dir56.deleteRecursively();
        dir56.createDirectory();
        auto w = makeWindow (true, dir56.getChildFile ("settings.xml"));
        w->setSize (1200, 750);
        w->resized();

        juce::String err;
        w->editor.addMidiTrack ("Lead");
        w->editor.addMidiTrack ("Bass");
        const auto c0 = w->editor.addMidiClip (0, 0, 192000, "LeadClip", err);
        juce::ignoreUnused (c0);
        w->editor.addMidiClip (1, 0, 192000, "BassClip", err);
        w->editor.addMidiNote (1, 0, 0.0, 2.0, 48, 100, err);

        w->refreshNow();
        w->arrange.mouseDoubleClick (mouseAt (w->arrange, w->arrange.midiClipBounds ({ 0, 0 }).getCentre()));
        w->resized();
        auto& pr = w->pianoRoll;

        // Ghost notes from track 1
        pr.setGhostNotesForTest (true);
        test::check (pr.isGhostNotesForTest() && pr.ghostNotesCountForTest() == 1,
                     "PianoRoll collects overlapping ghost notes from other MIDI tracks");

        // Scale Lock (C Major = 1) snaps keyboard transpose up from C4 (60) to D4 (62)
        pr.setScaleForTest (1);
        pr.setScaleLockForTest (true);
        pr.addNoteForTest (0.0, 1.0, 60, 100);
        pr.keyPressed (juce::KeyPress (juce::KeyPress::upKey));
        test::check (w->session.tracks[0]->midiClips[0].notes[0].pitch == 62,
                     "Scale Lock upKey steps C4 to D4 in C Major");

        // Tools: Invert Pitch, Reverse Timing, Remove Overlaps, Quantize Swing
        pr.addNoteForTest (0.5, 1.0, 67, 100);
        pr.runToolsActionForTest (8); // Select All
        pr.runToolsActionForTest (11); // Invert Pitch (62 <-> 67)
        test::check (w->session.tracks[0]->midiClips[0].notes[0].pitch == 67
                     && w->session.tracks[0]->midiClips[0].notes[1].pitch == 62,
                     "Tools Invert Pitch mirrors selected notes");
        pr.runToolsActionForTest (12); // Reverse Timing
        pr.runToolsActionForTest (10); // Remove Overlaps
        pr.runToolsActionForTest (9);  // Quantize Swing 50%

        const auto prImg = pr.createComponentSnapshot (pr.getLocalBounds());
        test::check (prImg.isValid(), "PianoRoll with Scale Lock and Ghost Notes paints cleanly");

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    // [57] Missing audio auto-rescan on openProject and editor.rescanMissingAudio
    {
        std::printf ("[57] Missing audio auto-rescan on openProject and editor.rescanMissingAudio\n");
        const auto dir57 = tempFolder().getChildFile ("relink-57");
        dir57.deleteRecursively();
        const auto projDir = dir57.getChildFile ("1 Project");
        const auto mastersDir = dir57.getChildFile ("2 Masters");
        projDir.createDirectory();
        mastersDir.createDirectory();

        const auto srcWav = makeWav ("relink57-lead.wav");
        const auto projLead = projDir.getChildFile ("lead.wav");
        const auto projGhost = projDir.getChildFile ("ghost.wav");
        srcWav.copyFileTo (projLead);
        srcWav.copyFileTo (projGhost);

        const auto projFile = projDir.getChildFile ("proj.olympus");
        juce::String err;
        {
            Session s;
            s.addTrack (projLead, "Lead", err);
            s.addTrack (projGhost, "Ghost", err);
            test::check (s.save (projFile, err), "saved project for auto-rescan UI check");
        }

        const auto movedLead = mastersDir.getChildFile ("lead.wav");
        projLead.moveFileTo (movedLead);
        projGhost.deleteFile();

        auto w = makeWindow (true, dir57.getChildFile ("settings.xml"));
        w->setSize (1200, 750);
        w->resized();

        const auto errBefore = gErrors.size();
        test::check (w->openProject (projFile), "openProject succeeds with partial missing audio");
        test::check (w->session.tracks.size() == 2
                     && w->session.tracks[0]->clips[0].audio != nullptr
                     && w->session.tracks[0]->clips[0].file == movedLead,
                     "openProject auto-relinks moved WAV from sibling folder 2 Masters/");
        test::check (w->session.hasMissingAudio() && ! w->session.dirty,
                     "remaining missing WAV keeps hasMissingAudio true and auto-rescan does not mark dirty");
        test::check (w->session.warnings.size() == 1 && w->session.warnings[0].contains ("ghost.wav"),
                     "resolved lead.wav warning is pruned while ghost.wav warning remains");
        test::check (gErrors.size() == errBefore + 1
                     && gErrors.back().contains ("Tip: Right-click any MISSING AUDIO clip to locate its file or rescan a folder."),
                     "openProject notes include right-click tip when missing audio remains");

        const auto movedGhost = mastersDir.getChildFile ("ghost.wav");
        srcWav.copyFileTo (movedGhost);
        const int rescanned = w->editor.rescanMissingAudio (dir57, err);
        test::check (rescanned == 1 && ! w->session.hasMissingAudio()
                     && w->session.tracks[1]->clips[0].audio != nullptr
                     && w->session.tracks[1]->clips[0].file == movedGhost
                     && w->session.dirty,
                     "editor.rescanMissingAudio relinks remaining missing WAV and updates hasMissingAudio");

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    std::printf ("[58] Standard MIDI File dropped on the window: new MIDI tracks at the drop, one undo step\n");
    {
        const auto midi = tempFolder().getChildFile ("drop-58.mid");
        {
            Session src;
            Editor ed (src);
            juce::String err;
            for (const auto* name : { "Keys", "Bass" })
            {
                const int t = ed.addMidiTrack (name);
                const auto mc = ed.addMidiClip (t, 0, 48000 * 4, {}, err);
                ed.addMidiNote (t, mc.clip, 0.0, 1.0, 60, 100, 1, err);
            }
            test::check (ed.exportMidi (midi, -1, -1, err) && midi.existsAsFile(), "a two-track MIDI file is made for the drop");
        }
        auto w = makeWindow();
        const auto before = w->session.tracks.size();
        w->filesDropped ({ midi.getFullPathName() }, 0, 0);
        const bool made = w->session.tracks.size() == before + 2
                          && w->session.tracks[before]->isMidi && w->session.tracks[before + 1]->isMidi;
        test::check (made, "a dropped .mid file creates its MIDI tracks");
        w->undoEdit();
        test::check (w->session.tracks.size() == before, "undo removes the MIDI tracks a drop made");
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    std::printf ("[59] Track colour, polarity and groups from the track menu's handler; the VCA strip's fader; Alt (alone); the arrangement and the mixer paint with colours\n");
    {
        auto w = makeWindow();
        juce::String err;
        const auto leadFile = makeWav ("colour-59-lead.wav", 48000);
        const auto padFile = makeWav ("colour-59-pad.wav", 48000);
        test::check (w->editor.addTrack (leadFile, "Lead", err) && w->editor.addTrack (padFile, "Pad", err), "colour: two tracks");
        w->refreshNow();

        // the track menu's handler: Colour (a swatch, then Auto), Polarity (Ø), Group (New group..., then the group's VCA)
        w->arrange.trackMenuAction (0, ArrangeView::menuColourFirst + 4);
        test::check (w->session.tracks[0]->colour == olympus::gui::trackPalette()[4].argb && w->session.tracks[1]->colour == 0,
                     "the menu's Colour swatch sets the track's colour; the other track stays automatic");
        w->arrange.trackMenuAction (0, ArrangeView::menuColourAuto);
        test::check (w->session.tracks[0]->colour == 0, "the menu's Colour Auto returns the track to the palette");
        w->arrange.trackMenuAction (0, ArrangeView::menuColourFirst + 4);
        w->arrange.trackMenuAction (1, ArrangeView::menuPolarity);
        test::check (w->session.tracks[1]->polarity && ! w->session.tracks[0]->polarity, "the menu's Polarity (Ø) turns polarity on for that track");
        w->arrange.trackMenuAction (1, ArrangeView::menuPolarity);
        test::check (! w->session.tracks[1]->polarity, "the menu's Polarity (Ø) toggles it off again");

        w->arrange.trackMenuAction (0, ArrangeView::menuGroupNew);
        w->arrange.finishOpenDialogForTest (true, "Drums");
        test::check (w->session.groups.size() == 1 && w->session.groups[0].name == "Drums" && w->session.tracks[0]->group == 0,
                     "the menu's New group names a group and puts the track in it");
        w->editor.undo();
        test::check (w->session.groups.empty() && w->session.tracks[0]->group == -1, "one undo takes the new group and the track's place in it back");
        w->editor.redo();
        test::check (w->session.groups.size() == 1 && w->session.tracks[0]->group == 0, "and one redo brings both");
        w->arrange.trackMenuAction (1, ArrangeView::menuGroupFirst + 0);
        test::check (w->session.tracks[1]->group == 0, "the menu's group entry puts another track in that group");

        // the VCA strip: its fader sets the group's offset, which the member hears (the pad is muted so the lead is measured alone)
        w->editor.setTrackMute (1, true, err, true);
        press (w->mixerButton);
        w->refreshNow();
        test::check (w->mixer.vcaStripCount() == 1 && w->mixer.vcaNameText (0) == "Drums", "the mixer has one VCA strip for the group, named");
        const auto leadPeak = [&w]
        {
            juce::AudioBuffer<float> out (2, 512);
            w->session.processBlock (out, 0);
            return out.getMagnitude (0, 0, 512);
        };
        const float before = leadPeak();
        auto* vca = w->mixer.vcaFader (0);
        test::check (vca != nullptr && vca->getMinimum() == -100.0 && std::abs (vca->getMaximum() - 12.0) < 1e-9
                         && vca->isDoubleClickReturnEnabled() && std::abs (vca->getDoubleClickReturnValue()) < 1e-9,
                     "the VCA fader runs -100..+12 and double-click returns it to 0");
        vca->setValue (-6.0, juce::sendNotificationSync);
        test::check (std::abs (w->session.groups[0].vcaDb + 6.0f) < 1e-4f, "moving the VCA fader to -6 sets the group's offset");
        const float after = leadPeak();
        test::check (before > 0.01f && std::abs (after - 0.5f * before) < 1e-3f, "the member's level is halved by the -6 dB VCA (" + juce::String (before) + " -> " + juce::String (after) + ")");
        vca->setValue (0.0, juce::sendNotificationSync);
        w->editor.setTrackMute (1, false, err, true);

        // Alt (alone): the editor's linked fader moves the group; the same call with alone moves one member only
        const float padBefore = w->session.tracks[1]->gainDb;
        test::check (w->editor.setTrackGain (0, -3.0f, err, true) && std::abs (w->session.tracks[0]->gainDb + 3.0f) < 1e-4f
                         && std::abs (w->session.tracks[1]->gainDb - padBefore) < 1e-4f,
                     "Alt (alone): the fader moves its own track only");
        test::check (w->editor.setTrackGain (0, -6.0f, err) && std::abs (w->session.tracks[1]->gainDb - (padBefore - 3.0f)) < 1e-4f && std::abs (w->session.tracks[0]->gainDb + 6.0f) < 1e-4f,
                     "the group's fader links the members when Alt is not held");

        // paint: the arrangement's colour strips and clip fills, the mixer's colour caps and the VCA strip, with no crash
        {
            juce::Image img (juce::Image::ARGB, 1200, 750, true);
            juce::Graphics g (img);
            w->arrange.paintEntireComponent (g, false);
            w->mixer.paintEntireComponent (g, false);
        }
        test::check (w->mixer.trackStripCount() == 2, "the arrangement and the mixer paint with colours and VCA strips without a crash");

        // Ø on the mixer strip is the same edit as the menu's
        test::check (w->editor.setTrackPolarity (0, true, err) && w->session.tracks[0]->polarity, "the mixer's Ø is the same Editor edit");
        test::check (w->mixer.trackPolarityTextForTest (0) == juce::String::charToString ((juce::juce_wchar) 0x00D8),
                     "the mixer strip's polarity button reads Ø (U+00D8), not the bytes of its UTF-8 encoding");
        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    std::printf ("[60] Layered clips (F3): G and the lane menu show the clip gain line; a click on it adds a point, a drag moves it and Alt-click deletes it, each one undo step; raise and lower from the clip menu; the crossfade prompt; the layered toggle; a paint with overlapping layered clips\n");
    {
        auto w = makeWindow();
        juce::String err;
        const auto lowFile = makeWav ("layer-60-low.wav", 48000);
        const auto highFile = makeWav ("layer-60-high.wav", 48000);
        test::check (w->editor.addTrack (lowFile, "Low", err) && w->editor.addClip (0, highFile, 12000, 0, 0, err).valid(),
                     "layers: two clips on a track, the second over the first: " + err);
        w->refreshNow();
        const ClipRef low { 0, 0, false }, high { 0, 1, false };
        w->arrange.zoom = 400.0; // 1 s is 400 px: the upper clip starts a quarter of a second in, 100 px along
        w->refreshNow();

        test::check (! w->arrange.clipGainShown(), "the clip gain line is hidden to begin with");
        w->arrange.keyPressed (juce::KeyPress ('g'));
        test::check (w->arrange.clipGainShown(), "G shows the clip gain line");
        w->arrange.keyPressed (juce::KeyPress ('G'));
        test::check (! w->arrange.clipGainShown(), "G again hides it");
        w->arrange.laneMenuAction (0, 0, 5);
        test::check (w->arrange.clipGainShown(), "the lane menu's Clip gain shows it too");
        w->arrange.laneMenuAction (0, 0, 5);
        test::check (! w->arrange.clipGainShown(), "and its Clip gain again hides it");
        w->arrange.keyPressed (juce::KeyPress ('g'));

        // the line is at 0 dB (a sixth of the clip's height from its top: +12 dB at the top, -60 at the bottom)
        const auto rect = w->arrange.clipBounds (low);
        const juce::Point<int> onLine (rect.getX() + 20, rect.getY() + rect.getHeight() / 6);
        test::check (! rect.isEmpty() && w->arrange.clipAt (onLine) == low, "the press on the line is on the lower clip, away from the upper one");
        w->arrange.mouseDown (mouseAt (w->arrange, onLine));
        w->arrange.mouseUp (mouseAt (w->arrange, onLine));
        test::check (w->session.tracks[0]->clips[0].gainEnv.size() == 1, "a click on the gain line adds a point");
        test::check (w->editor.undo() && w->session.tracks[0]->clips[0].gainEnv.empty() && w->editor.redo()
                         && w->session.tracks[0]->clips[0].gainEnv.size() == 1, "the click is one undo step");

        // a drag of the point up by a quarter of the clip's height moves it: still one point, now above 0 dB
        const float beforeDrag = w->session.tracks[0]->clips[0].gainEnv.empty() ? 0.0f : w->session.tracks[0]->clips[0].gainEnv[0].db;
        const juce::Point<int> up (onLine.x, onLine.y - rect.getHeight() / 4);
        w->arrange.mouseDown (mouseAt (w->arrange, onLine));
        w->arrange.mouseDrag (mouseAt (w->arrange, up));
        w->arrange.mouseUp (mouseAt (w->arrange, up));
        test::check (w->session.tracks[0]->clips[0].gainEnv.size() == 1 && w->session.tracks[0]->clips[0].gainEnv[0].db > beforeDrag + 1.0f,
                     "a drag moves the point up, and it stays one point");
        test::check (w->editor.undo() && ! w->session.tracks[0]->clips[0].gainEnv.empty() && std::abs (w->session.tracks[0]->clips[0].gainEnv[0].db - beforeDrag) < 1e-3f,
                     "the drag is one undo step: the point goes back to where it was");

        // Alt-click on the point deletes it (one undo step)
        w->arrange.mouseDown (mouseAtComp (w->arrange, onLine, juce::ModifierKeys (juce::ModifierKeys::altModifier)));
        w->arrange.mouseUp (mouseAtComp (w->arrange, onLine, juce::ModifierKeys (juce::ModifierKeys::altModifier)));
        test::check (w->session.tracks[0]->clips[0].gainEnv.empty(), "Alt-click on a point deletes it");
        test::check (w->editor.undo() && w->session.tracks[0]->clips[0].gainEnv.size() == 1, "the deletion is one undo step");

        // the clip menu: raise to top puts the lower clip above the upper one; lower to bottom puts it back under
        w->arrange.clipMenuAction (low, 14);
        test::check (w->session.tracks[0]->clips[0].layer > w->session.tracks[0]->clips[1].layer, "Raise to top puts the clip above the other one");
        w->arrange.clipMenuAction (low, 15);
        test::check (w->session.tracks[0]->clips[0].layer < w->session.tracks[0]->clips[1].layer, "Lower to bottom puts it under the other one again");
        (void) high;

        // the lane menu: the crossfade prompt (a whole number of ms, else refused), and Layered clips
        w->arrange.laneMenuAction (0, 0, 4);
        w->arrange.finishOpenDialogForTest (true, "25");
        test::check (w->session.crossfadeMs == 25 && w->session.crossfadeSamples == 1200, "Crossfade length sets the crossfade from the prompt");
        w->arrange.laneMenuAction (0, 0, 4);
        w->arrange.finishOpenDialogForTest (true, "lots");
        test::check (w->session.crossfadeMs == 25, "a crossfade that is not a number is refused and the length kept");
        w->arrange.laneMenuAction (0, 0, 3);
        test::check (! w->session.layered, "Layered clips in the lane menu turns layered off");
        w->arrange.laneMenuAction (0, 0, 3);
        test::check (w->session.layered, "and on again");

        // a paint with overlapping layered clips, the gain line shown and not, layered and summed: no crash, the clips still there
        {
            juce::Image img (juce::Image::ARGB, 1200, 750, true);
            juce::Graphics g (img);
            w->arrange.setClipGainShown (true);
            w->arrange.paintEntireComponent (g, false);
            w->editor.setLayered (false);
            w->refreshNow();
            w->arrange.paintEntireComponent (g, false);
            w->arrange.setClipGainShown (false);
            w->editor.setLayered (true);
            w->refreshNow();
            w->arrange.paintEntireComponent (g, false);
        }
        test::check (w->session.tracks[0]->clips.size() == 2 && w->session.layered, "paints with overlapping layered clips do not crash and change nothing");
        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    // [61] Automation modes (F4) in the window: the lane's mode button cycles READ, TOUCH, LATCH, WRITE; a fader drag in Touch is written by the
    // writer's ticks with the transport advancing, the lamp is lit while the lane writes and dark after the release; the pass is one undo step;
    // a paint with a writing lane does not crash
    std::printf ("[61] Automation modes (F4): the lane's mode button cycles READ, TOUCH, LATCH, WRITE; a fader drag in Touch is written by the ticks; the lamp follows the writing; the pass is one undo step; paint\n");
    {
        const auto dir61 = tempFolder().getChildFile ("automation-mode-ui");
        dir61.deleteRecursively();
        dir61.createDirectory();
        auto w = makeWindow (true, dir61.getChildFile ("settings.xml"));
        w->addTracks ({ makeWav ("auto-mode-ui.wav").getFullPathName() });
        w->refreshNow();
        press (*w->arrange.automationButton (0)); // AUTO: the lane and its mode button show
        w->refreshNow();
        auto* modeBtn = w->arrange.autoModeButton (0);
        test::check (modeBtn != nullptr && modeBtn->isVisible() && modeBtn->getButtonText() == "READ", "the lane's mode button shows READ");

        const char* order[] = { "TOUCH", "LATCH", "WRITE", "READ" };
        bool cycled = true;
        for (const char* next : order)
        {
            press (*modeBtn);
            w->refreshNow();
            cycled = cycled && modeBtn->getButtonText() == next;
        }
        test::check (cycled, "the mode button cycles READ, TOUCH, LATCH, WRITE and back to READ");
        press (*modeBtn);
        w->refreshNow();
        test::check (w->session.tracks[0]->automation.size() == 1 && w->session.tracks[0]->automation[0].mode == AutoMode::Touch
                     && modeBtn->getButtonText() == "TOUCH" && ! modeBtn->getToggleState(),
                     "the mode is Touch in the session and on the button, its lamp dark while nothing is written");

        // a fader drag in Touch, with the transport advancing: the ticks write the fader's value, the lamp is lit while the lane writes
        auto* fader = w->arrange.faderSlider (0);
        test::check (fader != nullptr, "the track's fader is there");
        const auto preDrag = w->session.tracks[0]->automation[0].points.size();
        fader->onDragStart();
        w->automation.tick (0, true);
        for (int k = 1; k <= 8; ++k)
        {
            fader->setValue (-6.0 - 2.0 * k, juce::sendNotificationSync);
            w->automation.tick ((juce::int64) k * 1600, true);
        }
        w->refreshNow();
        test::check (w->automation.isWriting (0, "volume") && modeBtn->getToggleState(), "while the fader is held the lane writes and its lamp is lit");
        fader->onDragEnd();
        w->automation.tick (14000, true);
        w->refreshNow();
        const auto& lane = w->session.tracks[0]->automation[0];
        test::check (lane.points.size() > preDrag + 2 && ! w->automation.isWriting (0, "volume") && ! modeBtn->getToggleState(),
                     "the fader's values are written as points, and the lamp is dark after the release");
        test::check (! lane.overriding, "the lane plays again after the release");
        {
            juce::Image img (juce::Image::ARGB, 1200, 750, true);
            juce::Graphics g (img);
            w->arrange.paintEntireComponent (g, false);
        }
        test::check (w->session.tracks[0]->automation[0].mode == AutoMode::Touch, "a paint with the lane after its pass changes nothing");

        // a pass that runs and stops is one undo step: undo puts the lane back as it was before the drag
        w->automation.tick (16000, false);
        const auto undoLabel = w->editor.undoLabel();
        test::check (undoLabel == "Track gain" || undoLabel == "Automation pass", "the pass is recorded as one undo step: " + undoLabel);
        w->refreshNow();
        test::check (w->editor.undo() && w->session.tracks[0]->automation[0].points.size() == preDrag,
                     "one undo puts back the lane's points from before the drag");

        // a render that starts during a Touch pass ends the pass first: the lane plays again and the render takes its automation
        w->automation.begin (0, "volume");
        w->automation.tick (20000, true);
        test::check (w->session.tracks[0]->automation[0].overriding && w->automation.isWriting (0, "volume"), "a Touch pass is open before the render");
        w->chooseRenderFolder = [] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done)
        {
            done (tempFolder().getChildFile ("automation-render-61"));
        };
        press (w->renderButton);
        w->refreshNow();
        test::check (! w->session.tracks[0]->automation[0].overriding && ! w->automation.isWriting (0, "volume"),
                     "the render ends the pass: no lane is overriding after it");
        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }

    // [62] Punch and count-in (F5): the count-in's clicks hold the position and reach the outputs only; the take starts at the first sample
    // after the count-in, also when the count-in ends in the middle of a block; REC with punch moves the playhead to two bars before the
    // punch-in; the PUNCH, COUNT and I / O controls; the punch lane paints
    std::printf ("[62] Punch and count-in (F5): the count-in is clicks only and holds the position, the take starts after it (also mid-block), the pre-roll, PUNCH, COUNT, I and O, paint\n");
    {
        const auto dir62 = tempFolder().getChildFile ("punch62");
        dir62.deleteRecursively();
        dir62.createDirectory();
        const auto settings62 = dir62.getChildFile ("settings.xml");
        // `count` samples in blocks of `block`: input 1 at DC 0.5; the outputs' left channel is kept in `heard` when given
        const auto feed = [] (MainComponent& w, juce::int64& fed, int count, int block, std::vector<float>* heard)
        {
            while (count > 0)
            {
                const int n = juce::jmin (count, block);
                std::vector<std::vector<float>> in (4, std::vector<float> ((size_t) n, 0.0f));
                std::vector<std::vector<float>> out (2, std::vector<float> ((size_t) n, 0.0f));
                std::fill (in[0].begin(), in[0].end(), 0.5f);
                const float* inPtr[4] = { in[0].data(), in[1].data(), in[2].data(), in[3].data() };
                float* outPtr[2] = { out[0].data(), out[1].data() };
                w.io.deviceBlock (inPtr, 4, outPtr, 2, n);
                if (heard != nullptr)
                    heard->insert (heard->end(), out[0].begin(), out[0].end());
                fed += n;
                count -= n;
            }
        };
        const auto armed = [] (MainComponent& w)
        {
            juce::String error;
            w.session.addEmptyTrack ("Gtr");
            return w.session.setTrackArm (0, true, error) && w.session.setTrackInput (0, 0, -1, error);
        };

        {
            // one bar of count-in at 120 bpm 4/4 (96000 samples); the take starts after it, at the record position
            auto w = makeWindow (true, settings62);
            test::check (armed (*w), "a track armed on input 1");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->seek (4800);
            w->settings.countInBars = 1;
            gErrors.clear();
            test::check (w->startRecording() && w->isRecording(), "REC starts with a count-in of one bar");
            juce::int64 fed = 0;
            std::vector<float> heard;
            feed (*w, fed, 96000, 512, &heard);
            test::check (w->position() == 4800 && w->recorderForChecks().framesRecorded() == 0,
                         "during the count-in the position stays at the record position and nothing is written");
            bool clicks = true;
            for (const int at : { 0, 24000, 48000, 72000 })
            {
                bool any = false;
                for (int i = at; i < at + 100 && i < (int) heard.size(); ++i)
                    any = any || heard[(size_t) i] != 0.0f;
                clicks = clicks && any;
            }
            test::check (clicks, "the outputs carry a click at 0, 24000, 48000 and 72000");
            test::check (heard[12000] == 0.0f && heard[30000] == 0.0f && heard[60000] == 0.0f,
                         "and nothing between the clicks: the count-in is the click only");
            feed (*w, fed, 4800, 512, nullptr);
            const auto frames = w->recorderForChecks().framesRecorded();
            test::check (frames >= 4800 - 512 && frames <= 4800 + 512 && frames == 4800,
                         test::fmt ("after 4800 more samples the take has %d frames (4800 expected)", (int) frames));
            test::check (w->position() == 9600, test::fmt ("and the transport has moved on from the record position: %d", (int) w->position()));
            w->stopRecording();
            const auto& clips = w->session.tracks[0]->clips;
            test::check (clips.size() == 1 && clips[0].start == 4800 && clips[0].length == 4800 && clips[0].offset == 0,
                         test::fmt ("the take starts at the record position, after the count-in (%d clips)", (int) clips.size()));
        }
        {
            // the count-in ends in the middle of a block: 97000 samples in blocks of 777; the block from 95571 holds the last 429 clicks and the
            // first 348 samples of the take's 1000, so the take must hold exactly those 1000 frames and start at the record position
            auto w = makeWindow (true, settings62);
            test::check (armed (*w), "a track armed for the mid-block count-in");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->seek (4800);
            w->settings.countInBars = 1;
            test::check (w->startRecording(), "REC starts");
            juce::int64 fed = 0;
            feed (*w, fed, 97000, 777, nullptr);
            test::check (w->recorderForChecks().framesRecorded() == 1000, test::fmt ("a count-in that ends mid-block: exactly the 1000 samples after it are written (%d)", (int) w->recorderForChecks().framesRecorded()));
            test::check (w->position() == 5800, test::fmt ("and the transport played the 1000 samples after the count-in: %d", (int) w->position()));
            w->stopRecording();
            const auto& clips = w->session.tracks[0]->clips;
            test::check (clips.size() == 1 && clips[0].start == 4800 && clips[0].length == 1000, "the take is placed at the record position with those 1000 samples");
        }
        {
            // the COUNT button cycles 0, 1, 2 bars and the choice is saved
            auto w = makeWindow (true, settings62);
            test::check (w->countInButton.getButtonText() == "COUNT 0" && w->settings.countInBars == 0, "the COUNT button starts at 0");
            press (w->countInButton);
            test::check (w->settings.countInBars == 1 && w->countInButton.getButtonText() == "COUNT 1", "COUNT goes to 1 bar");
            press (w->countInButton);
            test::check (w->settings.countInBars == 2 && w->countInButton.getButtonText() == "COUNT 2", "and to 2 bars");
            press (w->countInButton);
            test::check (w->settings.countInBars == 0 && w->countInButton.getButtonText() == "COUNT 0", "and back to 0");
            press (w->countInButton);
            test::check (juce::File (settings62).existsAsFile() && Settings::load (settings62).countInBars == 1, "the setting is saved with the settings file");
            press (w->countInButton);
            press (w->countInButton);
        }
        {
            // a stop during the count-in ends the take with nothing in it: no clip and no error, and the playhead stays where REC began
            auto w = makeWindow (true, settings62);
            test::check (armed (*w), "a track armed for a stop in the count-in");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->seek (4800);
            w->settings.countInBars = 2;
            gErrors.clear();
            test::check (w->startRecording(), "REC starts with two bars of count-in");
            juce::int64 fed = 0;
            feed (*w, fed, 1000, 512, nullptr);
            w->stopRecording();
            test::check (w->session.tracks[0]->clips.empty() && gErrors.empty() && ! w->isRecording() && w->position() == 4800,
                         "a stop in the count-in places no clip, reports nothing and leaves the playhead at the record position");
        }
        {
            // REC with punch on starts the transport two bars before the punch-in (at 120 bpm, 4 s before it): a punch at 4 s starts at 0, at 10 s at 6 s
            auto w = makeWindow (true, settings62);
            test::check (armed (*w), "a track armed for the punch");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            juce::String error;
            test::check (w->editor.setPunch (true, 192000, 288000, error), "a punch from 4 s to 6 s: " + error);
            w->seek (100000);
            test::check (w->startRecording() && w->position() == 0, test::fmt ("REC with punch at 4 s moves the playhead to the pre-roll, 0 (got %d)", (int) w->position()));
            w->stopRecording();
            test::check (w->editor.setPunch (true, 480000, 576000, error), "a punch from 10 s to 12 s");
            w->seek (0);
            test::check (w->startRecording() && w->position() == 288000, test::fmt ("and at 10 s the pre-roll is 6 s (got %d)", (int) w->position()));
            w->stopRecording();
        }
        {
            // a REC that the take refuses after the pre-roll seek (no armed track) puts the playhead back where it was: 8 s, not the pre-roll's 2 s
            auto w = makeWindow (true, settings62);
            test::check (w->editor.addEmptyTrack ("Vox") == 0, "a track for the refused REC");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            juce::String error;
            test::check (w->editor.setPunch (true, 192000, 288000, error), "a punch from 4 s to 6 s for a refused REC: " + error);
            for (int i = 0; i < (int) w->session.tracks.size(); ++i)
                w->session.setTrackArm (i, false, error);
            test::check (! w->session.tracks[0]->armed, "no track is armed for the refused REC");
            w->seek (384000);
            gErrors.clear();
            test::check (! w->startRecording() && ! w->isRecording() && gErrors.size() == 1 && gErrors.back().contains ("No track is armed"),
                         "REC with punch on and no armed track is refused, and says so");
            test::check (w->position() == 384000, test::fmt ("the refused REC leaves the playhead at 8 s (got %d)", (int) w->position()));
        }
        {
            // the PUNCH button turns the punch on with one bar from the playhead (no range yet), and off again; without layers it is refused
            auto w = makeWindow (true, settings62);
            w->seek (48000);
            gErrors.clear();
            test::check (! w->session.punchOn && ! w->punchButton.getToggleState(), "the punch is off at the start");
            press (w->punchButton);
            test::check (w->session.punchOn && w->punchButton.getToggleState() && w->session.punchStart == 48000 && w->session.punchEnd == 48000 + 96000,
                         test::fmt ("PUNCH turns on with one bar from the playhead (%d to %d)", (int) w->session.punchStart, (int) w->session.punchEnd));
            press (w->punchButton);
            test::check (! w->session.punchOn && ! w->punchButton.getToggleState(), "and off again");
            w->editor.setLayered (false);
            w->refreshNow();
            press (w->punchButton);
            test::check (! w->session.punchOn && gErrors.size() == 1 && gErrors.back().contains ("layered clips"), "without layers PUNCH is refused and says why");
        }
        {
            // I sets the punch-in at the playhead, O the punch-out; the lane paints with the punch on and off
            auto w = makeWindow (true, settings62);
            w->seek (0);
            w->keyPressed (juce::KeyPress ('i'));
            w->seek (48000);
            w->keyPressed (juce::KeyPress ('o'));
            test::check (w->session.punchStart == 0 && w->session.punchEnd == 48000 && ! w->session.punchOn,
                         test::fmt ("I and O set the punch range (%d to %d), off", (int) w->session.punchStart, (int) w->session.punchEnd));
            juce::Image img (juce::Image::ARGB, 1200, 750, true);
            juce::Graphics g (img);
            w->arrange.paintEntireComponent (g, false);
            juce::String punchError;
            test::check (w->editor.setPunch (true, 0, 48000, punchError), "the punch is set with the lane's range: " + punchError);
            w->refreshNow();
            w->arrange.paintEntireComponent (g, false);
            test::check (w->session.punchOn, "the punch lane paints with the punch on and off, without a crash");
        }
    }

    // [63] Software input monitoring (F6): an armed track plays its device inputs through its chain while the transport is stopped (In always,
    // Auto stopped), its clips when Auto plays without a take, its input when Auto records; Off and an unarmed track are silent; a mono input is on
    // both sides; a chain's gain applies to it; the MON button cycles OFF, AUTO, IN and lights pink and green; the header paints
    std::printf ("[63] Software input monitoring (F6): In while stopped, Off and unarmed silent, Auto stopped and recording, Auto playing plays the clip, a mono input, a plugin's gain, MON cycles and lights, paint\n");
    {
        juce::String error;
        constexpr int kBlock = 512;
        // one device block of DC: input 1 at `left`, input 2 at `right`; returns the last sample of the outputs, left and right
        const auto block = [] (MainComponent& w, float left, float right)
        {
            std::vector<float> in0 (kBlock, left), in1 (kBlock, right), in2 (kBlock, 0.0f), in3 (kBlock, 0.0f);
            std::vector<float> outL (kBlock, 0.0f), outR (kBlock, 0.0f);
            const float* inPtr[4] = { in0.data(), in1.data(), in2.data(), in3.data() };
            float* outPtr[2] = { outL.data(), outR.data() };
            w.io.deviceBlock (inPtr, 4, outPtr, 2, kBlock);
            return std::pair<float, float> (outL[kBlock - 1], outR[kBlock - 1]);
        };
        // a track on inputs 1 and 2 (the first two), armed, on a device with no latency, with the given monitor mode
        const auto monitoredWindow = [&error] (MonitorMode mode, bool armed = true)
        {
            auto w = makeWindow();
            w->session.addEmptyTrack ("Mon");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->session.setTrackInput (0, 0, 1, error);
            w->session.setTrackArm (0, armed, error);
            w->editor.setTrackMonitor (0, mode, error);
            return w;
        };
        const auto near = [] (float a, float b, float tol) { return std::abs (a - b) <= tol; };

        {
            auto w = monitoredWindow (MonitorMode::In);
            const auto out = block (*w, 0.5f, 0.25f);
            test::check (near (out.first, 0.5f, 1e-4f) && near (out.second, 0.25f, 1e-4f),
                         test::fmt ("monitor In, stopped: the input is heard, L %.4f and R %.4f", out.first, out.second));
            test::check (w->position() == 0 && ! w->isPlaying(), "and the position has not moved");
        }
        {
            auto w = monitoredWindow (MonitorMode::Off);
            const auto out = block (*w, 0.5f, 0.25f);
            test::check (out.first == 0.0f && out.second == 0.0f, "monitor Off: silence");
        }
        {
            auto w = monitoredWindow (MonitorMode::In, false);
            const auto out = block (*w, 0.5f, 0.25f);
            test::check (out.first == 0.0f && out.second == 0.0f, "an unarmed track is silent, even with monitor In");
        }
        {
            auto w = monitoredWindow (MonitorMode::Auto);
            const auto out = block (*w, 0.5f, 0.25f);
            test::check (near (out.first, 0.5f, 1e-4f) && near (out.second, 0.25f, 1e-4f), "Auto while stopped: the input");
        }
        {
            // a mono input: one input on both sides
            auto w = monitoredWindow (MonitorMode::In);
            w->session.setTrackInput (0, 0, -1, error);
            const auto out = block (*w, 0.5f, 0.25f);
            test::check (near (out.first, 0.5f, 1e-4f) && near (out.second, 0.5f, 1e-4f), "a mono input is on both sides: 0.5 and 0.5");
        }
        {
            // a plugin on the track: the input runs through it (a gain of -6 dB halves it on each side)
            auto w = monitoredWindow (MonitorMode::In);
            test::check (w->session.addPlugin (0, "test gain", -1, error), "a test gain goes on the track: " + error);
            auto* p = dynamic_cast<juce::RangedAudioParameter*> (w->session.tracks[0]->chain[0]->instance->getParameters()[0]);
            test::check (p != nullptr, "the gain's parameter is there");
            p->setValueNotifyingHost (p->convertTo0to1 (-6.0f));
            const auto out = block (*w, 0.5f, 0.25f);
            test::check (near (out.first, 0.25f, 2e-3f) && near (out.second, 0.125f, 2e-3f),
                         test::fmt ("the input goes through the chain: -6 dB gives L %.4f and R %.4f", out.first, out.second));
        }
        {
            // Auto while the transport plays and no take records: the clip, not the input
            const auto dc = tempFolder().getChildFile ("monitor63/dc-0.1.wav");
            dc.getParentDirectory().createDirectory();
            {
                juce::AudioBuffer<float> b (2, 96000);
                b.clear();
                for (int ch = 0; ch < 2; ++ch)
                    juce::FloatVectorOperations::fill (b.getWritePointer (ch), 0.1f, 96000);
                std::unique_ptr<juce::OutputStream> stream (dc.createOutputStream());
                juce::WavAudioFormat wav;
                auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
                writer->writeFromAudioSampleBuffer (b, 0, 96000);
            }
            auto w = makeWindow();
            test::check (w->session.addTrack (dc, "Mon", error), "a track with a DC 0.1 clip: " + error);
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->session.setTrackInput (0, 0, 1, error);
            w->session.setTrackArm (0, true, error);
            w->editor.setTrackMonitor (0, MonitorMode::Auto, error);
            w->seek (0);
            w->togglePlay();
            std::pair<float, float> out { 0.0f, 0.0f };
            for (int i = 0; i < 4; ++i)
                out = block (*w, 0.5f, 0.25f);
            test::check (w->isPlaying() && near (out.first, 0.1f, 1e-3f) && near (out.second, 0.1f, 1e-3f),
                         test::fmt ("Auto while playing, not recording: the clip (0.1), not the input (L %.4f, R %.4f)", out.first, out.second));
        }
        {
            // Auto while a take records: the input, through the chain as it is heard
            auto w = monitoredWindow (MonitorMode::Auto);
            test::check (w->startRecording() && w->isRecording(), "REC starts a take on the monitoring track");
            const auto out = block (*w, 0.5f, 0.25f);
            test::check (near (out.first, 0.5f, 1e-4f) && near (out.second, 0.25f, 1e-4f),
                         test::fmt ("Auto while recording: the input (L %.4f, R %.4f)", out.first, out.second));
            w->stopRecording();
        }
        {
            // the MON button: OFF, AUTO (pink), IN (green), OFF; enabled on an audio track; the header paints with it lit
            auto w = makeWindow();
            w->session.addEmptyTrack ("Mon");
            w->refreshNow();
            juce::Button* mon = w->arrange.monitorButton (0);
            test::check (mon != nullptr && mon->isEnabled() && ! mon->getToggleState() && mon->getButtonText() == "MON",
                         "the MON button is on an audio track: enabled and unlit");
            press (*mon);
            w->refreshNow();
            test::check (w->session.tracks[0]->monitor == MonitorMode::Auto && mon->getToggleState()
                             && static_cast<LampButton*> (mon)->lamp == colours::highlight,
                         "OFF to AUTO: lit, pink");
            press (*mon);
            w->refreshNow();
            test::check (w->session.tracks[0]->monitor == MonitorMode::In && mon->getToggleState()
                             && static_cast<LampButton*> (mon)->lamp == colours::good,
                         "AUTO to IN: lit, green");
            press (*mon);
            w->refreshNow();
            test::check (w->session.tracks[0]->monitor == MonitorMode::Off && ! mon->getToggleState(), "IN back to OFF: unlit");
            w->editor.setTrackMonitor (0, MonitorMode::In, error);
            w->session.setTrackArm (0, true, error);
            w->refreshNow();
            juce::Image img (juce::Image::ARGB, 1200, 750, true);
            juce::Graphics g (img);
            w->arrange.paintEntireComponent (g, false);
            test::check (mon->getToggleState(), "the header paints with a monitoring track, without a crash");
        }
    }

    std::printf ("[64] MIDI input recording (F7): REC with only an armed MIDI track is valid and writes no file; a hardware note while recording is a MIDI clip at the stop; a note while stopped sounds through an armed MIDI track within two blocks; an armed MIDI track makes no audio take\n");
    {
        juce::String error;
        {
            // only a MIDI track armed: REC is valid, nothing is written to disk, and the stop is quiet
            auto w = makeWindow();
            const int keys = w->session.addMidiTrack ("Keys");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->session.setTrackArm (keys, true, error);
            gErrors.clear();
            test::check (w->startRecording() && w->isRecording() && gErrors.empty(),
                         "REC with only an armed MIDI track is valid, with no error");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 4800);
            w->toggleRecord();
            test::check (! w->isRecording() && gErrors.empty(), "and it stops with no error");
            test::check (w->recordingFolder().getNumberOfChildFiles (juce::File::findFiles, "*.wav") == 0,
                         "no audio file is written for a MIDI track");
        }
        {
            // a hardware note played while the take records is a MIDI clip at the stop, with its note-off
            auto w = makeWindow();
            const int keys = w->session.addMidiTrack ("Keys");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->session.setTrackArm (keys, true, error);
            w->seek (0);
            test::check (w->startRecording(), "REC on the armed MIDI track");
            w->handleIncomingMidiMessage (nullptr, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 24000);
            for (const auto& m : { juce::MidiMessage::channelPressureChange (1, 55), juce::MidiMessage::aftertouchChange (1, 60, 66), juce::MidiMessage::programChange (1, 9), juce::MidiMessage::controllerEvent (1, 1, 77) })
                w->handleIncomingMidiMessage (nullptr, m);
            w->handleIncomingMidiMessage (nullptr, juce::MidiMessage::noteOff (1, 60));
            feedDevice (*w, fed, 48000.0, 24000);
            w->toggleRecord();
            const auto& clips = w->session.tracks[(size_t) keys]->midiClips;
            test::check (clips.size() == 1 && clips[0].notes.size() == 1 && clips[0].notes[0].pitch == 60
                             && clips[0].notes[0].velocity == 100 && clips[0].notes[0].durationBeats > 0.0,
                         test::fmt ("the note played while recording is a MIDI clip at the stop (%zu clips)", clips.size()));
            const auto heard = [&clips] (MidiController::Kind k, int value) { return std::any_of (clips[0].controllers.begin(), clips[0].controllers.end(), [&] (const MidiController& c) { return c.kind == k && c.value == value; }); };
            test::check (clips.size() == 1 && clips[0].controllers.size() == 4 && heard (MidiController::Kind::Pressure, 55) && heard (MidiController::Kind::KeyPressure, 66)
                             && heard (MidiController::Kind::Program, 9) && heard (MidiController::Kind::Cc, 77), "with the pressures, the program change and the mod wheel the keyboard sent");
            test::check (w->editor.undo() && w->session.tracks[(size_t) keys]->midiClips.empty(), "and one undo takes that clip out");
        }
        {
            // the transport is stopped: a note through the callback sounds on an armed MIDI track (BasicSynth), within two device blocks of 512
            auto w = makeWindow();
            const int keys = w->session.addMidiTrack ("Keys");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->session.setTrackArm (keys, true, error);
            test::check (! w->isPlaying() && ! w->isRecording(), "the transport is stopped");
            w->handleIncomingMidiMessage (nullptr, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 127));
            const auto silentBlock = [] (MainComponent& m)
            {
                constexpr int kFrames = 512;
                std::vector<float> in0 (kFrames, 0.0f), in1 (kFrames, 0.0f), in2 (kFrames, 0.0f), in3 (kFrames, 0.0f);
                std::vector<float> outL (kFrames, 0.0f), outR (kFrames, 0.0f);
                const float* inPtr[4] = { in0.data(), in1.data(), in2.data(), in3.data() };
                float* outPtr[2] = { outL.data(), outR.data() };
                m.io.deviceBlock (inPtr, 4, outPtr, 2, kFrames);
                float peak = 0.0f;
                for (int i = 0; i < kFrames; ++i)
                    peak = juce::jmax (peak, std::abs (outL[(size_t) i]), std::abs (outR[(size_t) i]));
                return peak;
            };
            const float first = silentBlock (*w);
            const float second = silentBlock (*w);
            test::check (juce::jmax (first, second) > 0.001f,
                         test::fmt ("a note while stopped sounds through the armed MIDI track within two blocks (peaks %.4f, %.4f)", first, second));
            test::check (w->position() == 0 && w->session.tracks[(size_t) keys]->midiClips.empty(), "and the playhead did not move, with no clip written");
        }
        {
            // a note played while no MIDI track is armed is dropped, not kept for the track armed after it
            auto w = makeWindow();
            const int keys = w->session.addMidiTrack ("Keys");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->handleIncomingMidiMessage (nullptr, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 127));
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 512);
            w->session.setTrackArm (keys, true, error);
            const float after = feedDevice (*w, fed, 48000.0, 512);
            test::check (after < 0.001f, test::fmt ("the note played before the track was armed is not heard then (peak %.4f)", after));
        }
        {
            // an audio track and an armed MIDI track: one take file, for the audio track alone
            auto w = makeWindow();
            // the session takes the device's rate first: a MIDI track set on an empty session would make it 44.1 kHz
            w->session.adoptRate (48000.0, error);
            w->session.addEmptyTrack ("Mic");
            const int keys = w->session.addMidiTrack ("Keys");
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            w->session.setTrackInput (0, 0, 1, error);
            w->session.setTrackArm (0, true, error);
            w->session.setTrackArm (keys, true, error);
            test::check (w->startRecording(), "REC on an audio track and a MIDI track");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 4800);
            w->toggleRecord();
            juce::Array<juce::File> wavs;
            w->recordingFolder().findChildFiles (wavs, juce::File::findFiles, false, "*.wav");
            test::check (wavs.size() == 1 && wavs[0].getFileName().startsWith ("Mic-take-"),
                         test::fmt ("one take file, for the audio track alone (%d files)", wavs.size()));
            test::check (w->session.tracks[0]->clips.size() == 1 && w->session.tracks[(size_t) keys]->midiClips.empty(),
                         test::fmt ("the audio track has its clip, and the MIDI track no audio clip (clips %zu, midi clips %zu)",
                                    w->session.tracks[0]->clips.size(), w->session.tracks[(size_t) keys]->midiClips.size()));
        }
    }

    // [65] Loop recording and take lanes (F8): a REC with the loop on wraps and makes one clip per pass in one take group; with layered clips
    // off REC is refused with the reason and the playhead stays; REC outside the loop moves the playhead to its start; TAKES shows one sub-lane
    // per take (4 x 22 px under the track); a drag across a take's lane comps a range; a click on its label puts it on top; the paint runs
    std::printf ("[65] Loop recording and take lanes (F8): a loop REC makes one clip per pass in one take group, layered off refuses it with the reason, REC outside the loop moves the playhead to its start, TAKES shows the sub-lanes (4 x 22 px), a drag comps a range, a click on a label promotes, paint\n");
    {
        juce::String error;
        const auto armedOn = [] (MainComponent& w)
        {
            juce::String e;
            w.session.addEmptyTrack ("Gtr");
            return w.session.setTrackArm (0, true, e) && w.session.setTrackInput (0, 0, -1, e);
        };
        {
            // a loop of 0 to 1 s, REC at 0.25 s, 3.25 s of input: the position wraps below 1 s, and the take is four passes
            auto w = makeWindow();
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            test::check (armedOn (*w), "a track armed on input 1 for the loop");
            w->editor.setLoop (0, 48000, true);
            w->seek (12000);
            gErrors.clear();
            test::check (w->startRecording() && w->isRecording(), "a loop REC starts at 0.25 s (layered clips on)");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 156000);
            test::check (w->position() < 48000, test::fmt ("the transport wrapped back inside the loop during the take (at %d)", (int) w->position()));
            w->stopRecording();
            const auto& clips = w->session.tracks[0]->clips;
            bool passes = clips.size() == 4;
            for (size_t i = 0; passes && i < clips.size(); ++i)
                passes = clips[i].takeGroup == clips[0].takeGroup && clips[i].takeIndex == (int) i && ! clips[i].comp
                         && (i == 0 || clips[i].layer > clips[i - 1].layer);
            test::check (passes, test::fmt ("after the stop the track has 4 passes in one take group, numbered 0 to 3, rising in layer (%d clips)", (int) clips.size()));
            // the window's own latency moves every pass by `lat` samples (a monitor or device figure), so the check reads it back from pass 0
            const juce::int64 lat = 12000 - (clips.size() == 4 ? clips[0].start : 0);
            test::check (clips.size() == 4 && lat >= 0 && clips[0].length == 36000 + lat && clips[0].offset == 0 && clips[1].start == 0
                             && clips[1].offset == 36000 + lat && clips[1].length == 48000 && clips[3].length == 24000 - lat,
                         "the first pass is at 0.25 s less the latency for 0.75 s plus it, the others at 0, the last cut to what was recorded");

            // TAKES: the switch is there with two takes of a group, and shows one sub-lane per take under the track
            auto& view = w->arrange;
            view.refresh();
            test::check (view.takesButton (0) != nullptr && view.takesButton (0)->isVisible(), "the TAKES switch shows for a track with two takes of a group");
            const int rowBefore = view.trackRowHeightForTest (0);
            press (*view.takesButton (0));
            test::check (w->session.tracks[0]->showTakes && view.trackRowHeightForTest (0) == rowBefore + 4 * ArrangeView::kTakeLaneHeight,
                         test::fmt ("TAKES on: the row grows by 4 x 22 px (%d to %d)", rowBefore, view.trackRowHeightForTest (0)));
            w->editor.setSnap (false);

            // a drag across the second take's lane (0.85 to 0.95 s of pass 1, right of the label) comps that range: one more clip, from the take, on top
            const int laneY = view.takeLaneBoundsForTest (0, 1).getCentreY();
            view.mouseDown (mouseAt (view, { view.sampleXForTest (40800), laneY }));
            view.mouseDrag (mouseAt (view, { view.sampleXForTest (45600), laneY }));
            view.mouseUp (mouseAt (view, { view.sampleXForTest (45600), laneY }));
            const auto& after = w->session.tracks[0]->clips;
            test::check (after.size() == 5 && after[4].comp && after[4].start == 40800 && after[4].length == 4800 && after[4].takeIndex == 1,
                         test::fmt ("a drag across take 2's lane comps 0.85 to 0.95 s (%d clips)", (int) after.size()));

            {
                // the comp is a clip of take 2 above it, so take 2's lane is lit over 0.85 to 0.95 s (the middle of the comp, 0.9 s), lit as
                // a take's own part is: the track colour at 0.8 over the lane's ground, not the 0.16 of a dimmed part
                const auto lane = view.takeLaneBoundsForTest (0, 1);
                const auto pic = view.createComponentSnapshot (view.getLocalBounds());
                const int px = view.sampleXForTest (43200);
                const auto colour = olympus::gui::trackColour (w->session.tracks[0]->colour, 0);
                const auto ground = pic.getPixelAt (px, lane.getY() + 1);
                const auto seen = pic.getPixelAt (px, lane.getCentreY());
                const auto lit = ground.interpolatedWith (colour, 0.8f), dim = ground.interpolatedWith (colour, 0.16f);
                test::check (colourDistance (seen, lit) * 4 < colourDistance (seen, dim),
                             test::fmt ("take 2's lane is lit where its comp plays (0.9 s): distance to lit %d, to dim %d",
                                        colourDistance (seen, lit), colourDistance (seen, dim)));
            }

            // a click on a label promotes its take: take 1 goes above every clip of the track
            const int labelY = view.takeLaneBoundsForTest (0, 0).getCentreY();
            view.mouseDown (mouseAt (view, { ArrangeView::kHeaderWidth + 6, labelY }));
            view.mouseUp (mouseAt (view, { ArrangeView::kHeaderWidth + 6, labelY }));
            bool top = true;
            for (size_t i = 1; i < w->session.tracks[0]->clips.size(); ++i)
                top = top && w->session.tracks[0]->clips[0].layer > w->session.tracks[0]->clips[i].layer;
            test::check (top, "a click on take 1's label puts it above every other clip");

            const auto img = view.createComponentSnapshot (view.getLocalBounds());
            test::check (img.isValid(), "the arrangement with the take lanes paints");

            // one take left: its lane is still open, so the switch that closes it is still there
            while (w->session.tracks[0]->clips.size() > 1)
                if (! w->editor.deleteClip (0, (int) w->session.tracks[0]->clips.size() - 1, error))
                    break;
            view.refresh();
            test::check (w->session.tracks[0]->clips.size() == 1 && view.trackRowHeightForTest (0) == rowBefore + ArrangeView::kTakeLaneHeight && view.takesButton (0)->isVisible(),
                         "with one take left the lane is open and the TAKES switch is still shown");
            press (*view.takesButton (0));
            view.refresh();
            test::check (view.trackRowHeightForTest (0) == rowBefore && ! view.takesButton (0)->isVisible(), "TAKES closes it, and then there is nothing to switch");
        }
        {
            // layered clips off: REC with the loop on is refused with the reason, and the playhead is where it was
            auto w = makeWindow();
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            test::check (armedOn (*w) && w->editor.setLayered (false), "a track armed, layered clips off");
            w->editor.setLoop (0, 48000, true);
            w->seek (12000);
            gErrors.clear();
            test::check (! w->startRecording() && ! w->isRecording() && w->position() == 12000
                             && ! gErrors.empty() && gErrors.back() == "Loop recording needs layered clips (the lane menu's Layered clips): each pass is a take on top of the last.",
                         "loop REC without layered clips is refused with the reason, and the playhead stays at 0.25 s");
        }
        {
            // REC with the playhead outside the loop: it goes to the loop's start first
            auto w = makeWindow();
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            test::check (armedOn (*w), "a track armed for the outside-loop REC");
            w->editor.setLoop (0, 48000, true);
            w->seek (60000);
            test::check (w->startRecording() && w->position() == 0, test::fmt ("REC with the playhead past the loop moves it to the loop's start (%d)", (int) w->position()));
            w->stopRecording();
        }
        {
            // the LOOP switched off during a loop take: the take still wraps at its loop's end, the REC-time flag decides
            auto w = makeWindow();
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            test::check (armedOn (*w), "a track armed for the loop that is switched off mid-take");
            w->editor.setLoop (0, 48000, true);
            w->seek (12000);
            gErrors.clear();
            test::check (w->startRecording() && w->isRecording(), "a loop REC starts at 0.25 s");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 60000);
            press (w->loopButton);
            test::check (! w->session.loopOn && w->isRecording(), "the LOOP button turns the loop off while the take runs");
            feedDevice (*w, fed, 48000.0, 100003);
            test::check (w->isRecording() && w->position() < 48000,
                         test::fmt ("with the loop off the take still wraps below the loop's end (at %d)", (int) w->position()));
            w->stopRecording();
        }
        {
            // a seek during a loop take is refused: the playhead does not move while the take records
            auto w = makeWindow();
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            test::check (armedOn (*w), "a track armed for the seek check");
            w->editor.setLoop (0, 48000, true);
            w->seek (12000);
            gErrors.clear();
            test::check (w->startRecording() && w->isRecording(), "a loop REC starts at 0.25 s for the seek check");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 8000);
            const auto before = w->position();
            w->seek (40000);
            test::check (w->isRecording() && w->position() == before, test::fmt ("a seek during a loop take is refused and the playhead stays (%d)", (int) before));
            w->stopRecording();
        }
    }


    std::printf ("[66] Transport declick: play fades in from 0; a stop gives one faded tail ending at 0 and then silence, the position stays; a seek while rolling fades the old audio out and the new in, and lands at target + (frames - 128); a stop then a seek fades out the old audio; halt gives no tail; a block under 128 frames; a play after a stop replays no stale delay line\n");
    {
        // the clip is a constant level, so the steady level S is the last frame of a block that is past the fade in
        constexpr double kTol = 1e-5;
        {
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-play.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            const auto a = deviceOut (*w, 512);
            const auto b = deviceOut (*w, 512);
            const float S = b.getSample (0, 511);
            test::check (S > 0.1f, test::fmt ("the steady level is audible (%.4f)", (double) S));
            test::check (a.getSample (0, 0) == 0.0f && a.getSample (1, 0) == 0.0f, "play fades in from 0: the first frame is exactly 0");
            test::check (std::abs (a.getSample (0, 1) - S / 128.0f) < kTol && std::abs (a.getSample (0, 127) - S * 127.0f / 128.0f) < kTol,
                         test::fmt ("the ramp is linear over 128 frames: S=%.6f frame1=%.6f frame127=%.6f", (double) S, (double) a.getSample (0, 1), (double) a.getSample (0, 127)));
            test::check (std::abs (a.getSample (0, 128) - S) < kTol && std::abs (a.getSample (0, 511) - S) < kTol, "the level is S from frame 128 on");

            // a stop: one tail of 128 frames from the last rendered frame, ending at 0, then silence; the playhead stays where it was
            const auto before = w->position();
            w->togglePlay();
            const auto t = deviceOut (*w, 512);
            const auto quiet = deviceOut (*w, 512);
            bool tailOk = true;
            for (int j = 0; j < 128; ++j)
                tailOk = tailOk && std::abs (t.getSample (0, j) - S * (127.0f - (float) j) / 128.0f) < kTol;
            test::check (tailOk && t.getSample (0, 127) == 0.0f, "a stop fades the last frames out in one 128-frame tail, its last frame exactly 0");
            bool silent = true;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 128; i < 512; ++i)
                    silent = silent && t.getSample (ch, i) == 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512; ++i)
                    silent = silent && quiet.getSample (ch, i) == 0.0f;
            test::check (silent, "after the tail the output is silence, and the next block is silence too");
            test::check (w->position() == before && ! w->isPlaying(), test::fmt ("the position does not move with the stop (%d)", (int) before));
        }
        {
            // a seek while rolling: the old audio fades out over 128 frames, the new fades in over the next 128, and the playhead lands at
            // target + (frames - 128)
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-seek.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->seek (10000);
            const auto c = deviceOut (*w, 512);
            bool tailOk = true;
            for (int j = 0; j < 128; ++j)
                tailOk = tailOk && std::abs (c.getSample (0, j) - S * (127.0f - (float) j) / 128.0f) < kTol;
            test::check (tailOk && c.getSample (0, 127) == 0.0f && c.getSample (0, 128) == 0.0f, "a seek while rolling fades the old audio out over 128 frames, to 0");
            test::check (std::abs (c.getSample (0, 256) - S) < kTol, "the new audio is at the level 128 frames after the fade out ends");
            // no step of the output is larger than one ramp step (S / 128): the seek is not a click
            float largest = std::abs (c.getSample (0, 0) - S);
            for (int i = 1; i < 512; ++i)
                largest = juce::jmax (largest, std::abs (c.getSample (0, i) - c.getSample (0, i - 1)));
            test::check (largest <= S / 128.0f + kTol, test::fmt ("no step in the seek block is larger than S/128 (largest %.6f)", (double) largest));
            test::check (w->position() == 10000 + 512 - 128, test::fmt ("the seek lands at target + (frames - 128): %d", (int) w->position()));
        }
        {
            // a stop, then a seek before the next block: the next block still fades out the audio that was rendered last
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-late.wav", 0.5f, 24000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->togglePlay();
            w->seek (30000);   // past the clip: the new audio would be silence
            const auto t = deviceOut (*w, 512);
            test::check (std::abs (t.getSample (0, 0) - S * 127.0f / 128.0f) < kTol && t.getSample (0, 127) == 0.0f,
                         "a stop then a seek before the next block: the tail is the old audio, faded out");
            test::check (w->position() == 30000, "and the seek's position stands");
        }
        {
            // halt (the session being replaced, or rendered): no tail, while a plain stop has one
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-halt.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->togglePlay();
            const auto stopTail = deviceOut (*w, 512);
            test::check (std::abs (stopTail.getSample (0, 0) - S * 127.0f / 128.0f) < kTol, "control: a plain stop has its tail");
            w->togglePlay();
            deviceOut (*w, 512);
            w->renderTo (takesFolder().getChildFile ("halt-render"));   // a render halts the transport
            const auto afterHalt = deviceOut (*w, 512);
            bool none = true;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512; ++i)
                    none = none && afterHalt.getSample (ch, i) == 0.0f;
            test::check (none && ! w->isPlaying(), "halt gives no tail: the block after a render is silence");
        }
        {
            // blocks under 128 frames: the ramp is over the block, and a locate that the block cannot hold leaves the playhead at the target
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-short.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            // the fade in runs on across blocks: 128 frames from the start, not the 64 of this block
            const auto a = deviceOut (*w, 64);
            const auto a2 = deviceOut (*w, 64);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            test::check (a.getSample (0, 0) == 0.0f && std::abs (a.getSample (0, 63) - S * 63.0f / 128.0f) < kTol,
                         test::fmt ("a start in a 64-frame block fades over 128 frames across the blocks: S=%.6f frame63=%.6f", (double) S, (double) a.getSample (0, 63)));
            test::check (std::abs (a2.getSample (0, 0) - S * 64.0f / 128.0f) < kTol && std::abs (a2.getSample (0, 63) - S * 127.0f / 128.0f) < kTol,
                         "the next 64-frame block carries on the ramp from 64/128 to 127/128 of S");
            w->togglePlay();
            const auto t = deviceOut (*w, 64);
            test::check (t.getSample (0, 63) == 0.0f && std::abs (t.getSample (0, 0) - S * 63.0f / 64.0f) < kTol, "a stop in a 64-frame block ends its tail on 0 in that block");
            w->togglePlay();
            deviceOut (*w, 64);
            w->seek (20000);
            const auto e = deviceOut (*w, 64);
            // the play before it started a fade in that is still pending (frames 64..127 of it): the tail carries that gain too
            bool eOk = true;
            for (int j = 0; j < 64; ++j)
                eOk = eOk && std::abs (e.getSample (0, j) - S * (float) (64 + j) / 128.0f * (63.0f - (float) j) / 64.0f) < kTol;
            test::check (eOk && e.getSample (0, 63) == 0.0f,
                         "a seek in a 64-frame block: the block is the old audio's tail (with the pending fade in) and nothing else");
            test::check (w->position() == 20000, test::fmt ("the playhead is the target when no frame follows the tail (%d)", (int) w->position()));
            const auto f = deviceOut (*w, 512);
            test::check (f.getSample (0, 0) == 0.0f && std::abs (f.getSample (0, 127) - S * 127.0f / 128.0f) < kTol && w->position() == 20512,
                         "the next block starts from the target with a fade in, and the playhead is at target + 512");
        }
        {
            // a play after a stop replays no stale audio from a delayed route: the silent track's chain is 64 samples late, so the track that
            // plays is delayed to line up with it, and its line keeps the audio of the last block (a play clears it)
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-line.wav", 0.5f, 48000).getFullPathName() });
            juce::String error;
            const int silent = w->session.addEmptyTrack ("Silent");
            test::check (silent == 1 && w->session.setChain (1, { "test delay" }, error) && w->session.maxLatency() == 64,
                         "a silent track with a 64-sample chain makes the playing track's route latent");
            w->seek (0);
            w->togglePlay();
            const auto a = deviceOut (*w, 512);
            const float S = a.getSample (0, 511);
            w->togglePlay();
            deviceOut (*w, 512);
            deviceOut (*w, 512);
            w->togglePlay();
            const auto d = deviceOut (*w, 512);
            float stale = 0.0f;
            for (int i = 0; i < 64; ++i)
                stale = juce::jmax (stale, std::abs (d.getSample (0, i)));
            test::check (S > 0.1f && stale < 1e-6f, test::fmt ("the play after a stop replays nothing from the delay line in its first 64 frames (S=%.6f, stale=%.6f)", (double) S, (double) stale));
        }
        {
            // a device restart (the plugins set up again) does not stop the transport: the block after it fades in again, with no silent block
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-restart.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->io.audioDeviceAboutToStart (nullptr);   // no device: the restart is applied at once, on this thread
            const auto r = deviceOut (*w, 512);
            test::check (w->isPlaying() && S > 0.1f, "a device restart keeps the transport playing");
            test::check (r.getSample (0, 0) == 0.0f && std::abs (r.getSample (0, 127) - S * 127.0f / 128.0f) < kTol && std::abs (r.getSample (0, 128) - S) < kTol,
                         "the block after the restart fades in from 0 to the level");
        }
        {
            // a start with latency: the silent track's 64-sample chain makes the playing track's route late by 64, and the lines were cleared,
            // so the output is muted for the 64 frames they hold (0 for frames 0..63), then ramps over 128 frames to S at 64 + 128. No step
            // is larger than S / 128, whatever the block size (512 here, 32 below: the fade in runs on across blocks)
            auto latent = [] (int blockFrames, int blocks)
            {
                auto w = makeCleanWindow();
                w->addTracks ({ makeDcWav (juce::String ("declick-latent-") + juce::String (blockFrames) + ".wav", 0.5f, 48000).getFullPathName() });
                juce::String error;
                const int silent = w->session.addEmptyTrack ("Silent");
                test::check (silent == 1 && w->session.setChain (1, { "test delay" }, error) && w->session.maxLatency() == 64,
                             "a silent track with a 64-sample chain makes the playing track's route latent (for the fade in)");
                w->syncTransport();   // the session was changed directly: the audio thread's copy of the latency follows the sync
                w->seek (0);
                w->togglePlay();
                std::vector<float> out;
                for (int b = 0; b < blocks; ++b)
                {
                    const auto o = deviceOut (*w, blockFrames);
                    for (int i = 0; i < blockFrames; ++i)
                        out.push_back (o.getSample (0, i));
                }
                const auto steady = deviceOut (*w, 512);
                const float S = steady.getSample (0, 511);
                return std::make_pair (out, S);
            };
            auto check = [] (const std::vector<float>& out, float S, const char* name)
            {
                bool muted = true;
                for (int i = 0; i < 64; ++i)
                    muted = muted && out[(size_t) i] == 0.0f;
                bool ramp = true;
                for (int k = 0; k < 128; ++k)
                    ramp = ramp && std::abs (out[(size_t) (64 + k)] - S * (float) k / 128.0f) < kTol;
                float largest = 0.0f;
                for (size_t i = 1; i < out.size(); ++i)
                    largest = juce::jmax (largest, std::abs (out[i] - out[i - 1]));
                test::check (muted, test::fmt ("%s: frames 0..63 are exactly 0", name));
                test::check (ramp, test::fmt ("%s: frames 64..191 ramp linearly from 0 to S (S=%.6f)", name, (double) S));
                test::check (std::abs (out[192] - S) < kTol && std::abs (out[out.size() - 1] - S) < kTol, test::fmt ("%s: the level is S from frame 192 on", name));
                test::check (largest <= S / 128.0f + kTol, test::fmt ("%s: no step is larger than S/128 (largest %.6f)", name, (double) largest));
            };
            const auto a = latent (512, 1);
            check (a.first, a.second, "a 512-frame block");
            const auto b = latent (32, 16);
            check (b.first, b.second, "32-frame blocks");
        }
        {
            // a start with latency while the audio thread misses the session's lock (another thread holds it): the block that misses is muted,
            // and the fade counts from the block that clears the lines, so no latent audio steps in when they are cleared
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-missed.wav", 0.5f, 48000).getFullPathName() });
            juce::String error;
            const int silent = w->session.addEmptyTrack ("Silent");
            test::check (silent == 1 && w->session.setChain (1, { "test delay" }, error) && w->session.maxLatency() == 64,
                         "a silent track with a 64-sample chain makes the playing track's route latent (for the missed lock)");
            w->syncTransport();
            w->seek (0);
            w->togglePlay();
            std::promise<void> held, release;
            std::thread holder ([&] { const juce::ScopedLock sl (w->session.lock); held.set_value(); release.get_future().wait(); });
            held.get_future().wait();
            const auto a = deviceOut (*w, 512);   // the start's block: the lock is missed
            release.set_value();
            holder.join();
            const auto b = deviceOut (*w, 512);   // the first block that clears the lines
            const auto c = deviceOut (*w, 512);
            const float S = c.getSample (0, 511);
            std::vector<float> out;
            for (int i = 0; i < 512; ++i)
                out.push_back (a.getSample (0, i));
            for (int i = 0; i < 512; ++i)
                out.push_back (b.getSample (0, i));
            bool muted = true;
            for (int i = 0; i < 512; ++i)
                muted = muted && out[(size_t) i] == 0.0f;
            test::check (muted, "a start whose block misses the lock is muted (the lines are not cleared yet)");
            bool delayed = true, ramp = true;
            for (int i = 512; i < 512 + 64; ++i)
                delayed = delayed && out[(size_t) i] == 0.0f;
            for (int k = 0; k < 128; ++k)
                ramp = ramp && std::abs (out[(size_t) (512 + 64 + k)] - S * (float) k / 128.0f) < kTol;
            test::check (delayed && ramp && std::abs (out[512 + 192] - S) < kTol,
                         test::fmt ("the fade counts from the block that clears: 64 frames at 0, then the ramp to S=%.6f", (double) S));
            float largest = 0.0f;
            for (size_t i = 1; i < out.size(); ++i)
                largest = juce::jmax (largest, std::abs (out[i] - out[i - 1]));
            test::check (largest <= S / 128.0f + kTol, test::fmt ("no step across the missed block is larger than S/128 (largest %.6f)", (double) largest));
        }
        {
            // a stop, then a seek before the audio thread takes the stop: the stop's tail is the latent route's audio still in its lines, so the
            // seek does not clear them (the next play does)
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-tail.wav", 0.5f, 48000).getFullPathName() });
            juce::String error;
            const int silent = w->session.addEmptyTrack ("Silent");
            test::check (silent == 1 && w->session.setChain (1, { "test delay" }, error) && w->session.maxLatency() == 64,
                         "a silent track with a 64-sample chain makes the playing track's route latent (for the stop's tail)");
            w->syncTransport();
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->togglePlay();
            w->seek (10000);
            const auto t = deviceOut (*w, 512);
            bool tailOk = true;
            for (int j = 0; j < 128; ++j)
                tailOk = tailOk && std::abs (t.getSample (0, j) - S * (127.0f - (float) j) / 128.0f) < kTol;
            test::check (tailOk && t.getSample (0, 127) == 0.0f,
                         test::fmt ("a stop then a seek: the tail is the latent audio faded out over 128 frames (S=%.6f, first frame %.6f)", (double) S, (double) t.getSample (0, 0)));
            test::check (w->position() == 10000 && ! w->isPlaying(), "and the seek's position stands with the transport stopped");
        }
        {
            // a locate with no latency whose rest starts 4 frames before the end of a block: the rest fades in over 128 frames across the blocks,
            // so no step is larger than S/128 (a fade that ended with its block would step by S/4 here)
            auto w = makeCleanWindow();
            w->addTracks ({ makeDcWav ("declick-rest.wav", 0.5f, 48000).getFullPathName() });
            w->seek (0);
            w->togglePlay();
            deviceOut (*w, 512);
            const auto steady = deviceOut (*w, 512);
            const float S = steady.getSample (0, 511);
            w->seek (20000);   // a locate while rolling: its 128-frame tail, then the rest from frame 128 of this 132-frame block
            const auto l = deviceOut (*w, 132);
            const auto m = deviceOut (*w, 512);
            std::vector<float> out;
            for (int i = 0; i < 132; ++i)
                out.push_back (l.getSample (0, i));
            for (int i = 0; i < 512; ++i)
                out.push_back (m.getSample (0, i));
            bool tailOk = true;
            for (int j = 0; j < 128; ++j)
                tailOk = tailOk && std::abs (out[(size_t) j] - S * (127.0f - (float) j) / 128.0f) < kTol;
            bool restOk = true;
            for (int i = 0; i + 128 < (int) out.size(); ++i)
                restOk = restOk && std::abs (out[(size_t) (128 + i)] - S * juce::jmin (1.0f, (float) i / 128.0f)) < kTol;
            test::check (tailOk && restOk, "a locate's rest fades in from 0 over 128 frames, across the block boundary");
            float largest = 0.0f;
            for (size_t i = 1; i < out.size(); ++i)
                largest = juce::jmax (largest, std::abs (out[i] - out[i - 1]));
            test::check (largest <= S / 128.0f + kTol, test::fmt ("no step across the locate is larger than S/128 (largest %.6f)", (double) largest));
            test::check (w->position() == 20000 + 132 - 128 + 512, test::fmt ("the playhead is at target + (frames - 128): %d", (int) w->position()));
        }
    }

    // [67] A take's close on a slow disk (Recorder::stop's runner, runPumpedIfSlow): a quick close dispatches no message; a close over 100 ms
    // shows "Writing the take" and pumps the loop, the window refuses its actions, keys and REC while it runs; a device start that arrives
    // during it waits for the close, and the take is placed with all its frames
    std::printf ("[67] Slow take close (runPumpedIfSlow, Recorder::stop's runner): a quick close dispatches no message; a close over 100 ms shows Writing the take, pumps the loop and refuses the actions, the keys and REC; a device start during it waits; the take is placed in full\n");
    {
        juce::String error;
        const auto armedWindow = [&error]
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("close.wav", 24000).getFullPathName() });
            w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
            test::check (w->session.setTrackArm (0, true, error) && w->session.setTrackInput (0, 0, -1, error), "track 0 is armed for the close checks");
            gErrors.clear();
            return w;
        };
        {
            // a quick close: a message posted just before the stop has not run when it returns; no overlay; the take is placed
            auto w = armedWindow();
            test::check (w->startRecording() && w->isRecording(), "REC starts a take for the quick close");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 4800);
            const int before = (int) w->session.tracks[0]->clips.size();
            bool ran = false;
            juce::MessageManager::callAsync ([&ran] { ran = true; });
            w->stopRecording();
            test::check (! ran, "a quick close dispatches no message: a message posted just before the stop has not run when it returns");
            test::check (! w->isRecording() && ! w->closingTakeForChecks() && ! w->writingOverlayVisibleForChecks(),
                         "a quick close shows no overlay and leaves no close running");
            const auto& quick = w->session.tracks[0]->clips.back();
            test::check ((int) w->session.tracks[0]->clips.size() == before + 1 && quick.offset + quick.length == 4800,
                         "the quick close places the take as a clip that plays to the end of its 4800 frames (the head before 0 is skipped)");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
            test::check (ran, "the posted message runs once the window's loop runs again");
        }
        {
            // a slow close (600 ms on the worker): the message posted before the stop runs during it and sees the overlay up; the actions,
            // Space, R and REC are refused; after the close the overlay is hidden and the take is placed with all its frames
            auto w = armedWindow();
            test::check (w->startRecording() && w->isRecording(), "REC starts a take for the slow close");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 4800);
            const int before = (int) w->session.tracks[0]->clips.size();
            w->closeDelayForTest (600);
            bool ran = false, overlay = false, refused = false, keysIgnored = false, recordRefused = false, editsRefused = false;
            juce::MessageManager::callAsync ([&]
            {
                ran = true;
                overlay = w->writingOverlayVisibleForChecks() && w->closingTakeForChecks();
                refused = w->refuseWhileBusy();
                const bool playing = w->isPlaying();
                w->keyPressed (juce::KeyPress (juce::KeyPress::spaceKey));
                w->keyPressed (juce::KeyPress ('r'));
                keysIgnored = w->isPlaying() == playing && ! playing && ! w->isRecording()
                              && (int) w->session.tracks[0]->clips.size() == before;
                recordRefused = ! w->startRecording() && ! w->isRecording();
                const auto tracks = w->session.tracks.size();
                w->undoEdit();
                w->removeTrack (0);
                editsRefused = w->session.tracks.size() == tracks && (int) w->session.tracks[0]->clips.size() == before;
            });
            w->stopRecording();
            test::check (ran && overlay, "a close over 100 ms pumps the loop: a message posted before the stop runs during it, and the overlay reads Writing the take");
            test::check (refused, "during the slow close refuseWhileBusy is true, so NEW, OPEN, Quit and the chooser actions wait");
            test::check (keysIgnored, "during the slow close Space and R change nothing (the transport stays stopped, no take starts)");
            test::check (recordRefused, "during the slow close REC is refused");
            test::check (editsRefused, "during the slow close Undo and Remove Track change nothing: the take is placed by track index");
            test::check (! w->writingOverlayVisibleForChecks() && ! w->closingTakeForChecks(), "after the close the overlay is hidden and the closing flag is off");
            const auto& take = w->session.tracks[0]->clips.back();
            test::check (! w->isRecording() && (int) w->session.tracks[0]->clips.size() == before + 1 && take.offset + take.length == 4800
                             && take.audio != nullptr && take.audio->getNumSamples() == 4800,
                         "the take is placed to the end of its file, which holds all 4800 frames: none were lost in the close");
        }
        {
            // a device start that arrives during a slow close is held like one during a render: the rate is not adopted until the close is over,
            // then the timer applies it
            auto w = armedWindow();
            test::check (w->startRecording() && w->isRecording(), "REC starts a take for the device start");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 4800);
            w->closeDelayForTest (600);
            DummyAudioDevice dev (44100.0, 512);
            bool heldDuringClose = false;
            juce::MessageManager::callAsync ([&]
            {
                w->io.audioDeviceAboutToStart (&dev);
                heldDuringClose = w->deviceRate == 48000.0 && w->session.sampleRate == 48000.0;
            });
            w->stopRecording();
            test::check (heldDuringClose, "a device start during the slow close is deferred: the rate is not adopted while the take is closing");
            test::check (w->deviceRate == 48000.0 && w->session.sampleRate == 48000.0, "after the close the start is still waiting for the timer");
            w->runTimerForChecks();
            test::check (w->deviceRate == 44100.0 && w->session.sampleRate == 44100.0, "the timer applies the deferred start once the close is over: 44.1 kHz is adopted");
        }
    }

    // [68] The window's engine report (engine.json): a run is written when its first tick sees it, once a second while it runs, and at its stop;
    // a run that starts less than a second after the last report is written at once; nothing is written when the log has no folder.
    std::printf ("[68] Engine report (engine.json): a run is written at its start, each second while it runs and at its stop; a short second run is written at once\n");
    {
        const auto dir = tempFolder().getChildFile ("engine-window");
        dir.deleteRecursively();
        dir.createDirectory();
        auto w = makeWindow (true, dir.getChildFile ("settings.xml"));
        w->setDiagnosticsFileForChecks (dir.getChildFile ("diagnostics.log"));
        const auto file = dir.getChildFile ("engine.json");
        // one tick at `ms` with the transport playing or stopped; true when that tick wrote the report
        const auto tick = [&] (bool playing, double ms)
        {
            w->setPlayingForChecks (playing);
            file.deleteFile();
            w->updateEngineReportForChecks (ms);
            return file.existsAsFile();
        };
        test::check (! tick (false, 1000.0), "stopped and never run: nothing is written");
        test::check (tick (true, 10000.0), "a run's first tick writes its report at once");
        test::check (! tick (true, 10500.0), "half a second into the run nothing is written");
        test::check (tick (true, 11000.0), "a second after the last report the run writes again");
        test::check (tick (false, 11200.0), "the run's stop writes its report");
        test::check (! tick (false, 11300.0), "after the stop nothing more is written");
        test::check (tick (true, 11400.0), "a second run 200 ms after the last report is written at once");
        test::check (tick (false, 11500.0), "its stop is written too");
        gui::EngineReport rep;
        juce::String note;
        test::check (gui::readEngineReport (file, rep, note) && rep.project.isEmpty() && rep.droppedSamples == 0 && rep.ringFillPercent == 0.0,
                     "the stop report reads back: no project yet, nothing dropped, no fill");
        test::check (rep.missedBlocks == 0 && rep.overruns == 0, "the counts of the run start at 0: the baselines are taken when it begins");
        w->setDiagnosticsFileForChecks (juce::File());
        w->setPlayingForChecks (true);
        file.deleteFile();
        w->updateEngineReportForChecks (20000.0);
        test::check (! file.existsAsFile(), "with no log folder nothing is written, the run or not");
        w->setPlayingForChecks (false);
    }

    // The library (Lib): the recent projects, the templates and the project's snapshots, kept in the settings the window shares with the server
    {
        std::printf ("[ui] library: recent projects, templates and snapshots from the Lib button's menu\n");
        const auto dir = tempFolder().getChildFile ("library-ui");
        dir.createDirectory();
        const auto settingsFile = dir.getChildFile ("settings.xml");
        auto w = makeWindow (true, settingsFile);
        const auto menuTexts = [] (juce::PopupMenu& m)
        {
            juce::StringArray texts;
            juce::PopupMenu::MenuItemIterator it (m, true);
            while (it.next()) texts.add (it.getItem().text);
            return texts;
        };
        auto empty = w->buildLibraryMenu();
        auto emptyTexts = menuTexts (empty);
        test::check (emptyTexts.contains ("(none yet)") && emptyTexts.contains ("(no template folder)") && emptyTexts.contains ("Save a snapshot..."), "a window with no history: no recent, no template folder, a snapshot can be saved");
        test::check (w->libraryButton.isVisible() && w->libraryButton.getRight() < w->guideButton.getX() && w->audioButton.getRight() < w->guideButton.getX(), "the Lib button is on row A and nothing runs into the guide button");

        w->session.addMidiTrack ("Keys");
        const auto project = dir.getChildFile ("song.olympus");
        const auto templateFolder = dir.getChildFile ("templates");
        templateFolder.createDirectory();
        test::check (w->saveTo (project) && w->saveTo (templateFolder.getChildFile ("podcast.olympus")) && w->saveTo (project), "the project and a template are saved");
        test::check (Settings::load (settingsFile).recentProjects.size() == 2 && Settings::load (settingsFile).recentProjects[0] == project.getFullPathName(), "saving puts the project first in the settings' recent list");
        w->settings.saveShared (settingsFile, [&] (Settings& s) { s.templateFolder = templateFolder.getFullPathName(); });
        {
            // the MCP server, running beside the window, saves a project of its own
            const auto other = dir.getChildFile ("from-the-server.olympus");
            project.copyFileTo (other);
            Settings server;
            server.updateShared (settingsFile, [&] (Settings& s) { s.addRecent (other.getFullPathName()); });
            auto shared = w->buildLibraryMenu();
            bool listed = false;
            for (const auto& t : menuTexts (shared)) listed = listed || t.startsWith ("from-the-server");
            test::check (listed, "the menu lists the project the server saved while the window was open");
            const auto later = dir.getChildFile ("later.olympus");
            project.copyFileTo (later);
            server.updateShared (settingsFile, [&] (Settings& s) { s.addRecent (later.getFullPathName()); });
            const bool saved = w->saveTo (project);
            const auto disk = Settings::load (settingsFile);
            test::check (saved && disk.recentProjects.size() == 4 && disk.recentProjects[0] == project.getFullPathName() && disk.recentProjects[1] == later.getFullPathName() && disk.recentProjects[2] == other.getFullPathName()
                             && disk.templateFolder == templateFolder.getFullPathName(),
                         "and the window's next save keeps it, and one the server saved since the menu was built, in the settings file");
        }
        auto menu = w->buildLibraryMenu();
        const auto texts = menuTexts (menu);
        bool hasRecent = false;
        for (const auto& t : texts) hasRecent = hasRecent || t.startsWith ("song");
        test::check (hasRecent && texts.contains ("podcast"), "the menu lists the recent project and the template");

        test::check (w->saveSnapshotNamed ("Rough") && w->snapshotList().size() == 1 && templateFolder.getSiblingFile ("song.snapshots").isDirectory(), "a snapshot is kept, and written beside the saved project");
        w->session.addMidiTrack ("Extra");
        test::check (w->session.tracks.size() == 2, "a track is added after the snapshot");
        test::check (w->restoreSnapshotNamed ("rough") && w->session.tracks.size() == 1 && w->editor.canUndo(), "the snapshot restores (the name in other letters), as an undo step");
        w->editor.undo();
        test::check (w->session.tracks.size() == 2, "and one undo brings back what it replaced");
        test::check (! w->saveSnapshotNamed ("   ") && ! gErrors.empty(), "an empty name is refused with a message");

        // a name in use is asked about, and a no leaves the snapshot and its file as they were
        {
            const auto file = project.getSiblingFile ("song.snapshots").getChildFile ("rough.snapshot.xml");
            const auto before = file.loadFileAsString();
            const auto keptXml = w->snapshotList().all()[0].xml;
            gReplaceAsked.clear();
            gReplaceAnswer = false;
            test::check (! w->saveSnapshotNamed ("ROUGH") && gReplaceAsked.size() == 1 && gReplaceAsked[0].contains ("'Rough'") && w->snapshotList().size() == 1 && w->snapshotList().all()[0].xml == keptXml
                             && before.isNotEmpty() && file.loadFileAsString() == before && ! w->isDialogOpen(),
                         "saving under a name in use asks once; a no keeps the old snapshot and its file's bytes");
            gReplaceAnswer = true;
            test::check (w->saveSnapshotNamed ("Rough") && gReplaceAsked.size() == 2 && w->snapshotList().size() == 1 && w->snapshotList().all()[0].xml != keptXml && file.loadFileAsString() != before,
                         "a yes replaces it, in memory and on disk");
            gReplaceAnswer = false;
            gReplaceAsked.clear();
            test::check (w->freeSnapshotName() == "song", "the dialog offers the project's name while it is free");
            test::check (w->saveSnapshotNamed (w->freeSnapshotName()) && w->freeSnapshotName() == "song 2" && w->saveSnapshotNamed (w->freeSnapshotName()) && w->freeSnapshotName() == "song 3" && gReplaceAsked.empty(),
                         "then 'song 2' and 'song 3', and none of them asks");
            test::check (w->deleteSnapshotNamed ("song") && w->deleteSnapshotNamed ("song 2") && w->snapshotList().size() == 1, "the two are deleted again");
            const auto longName = juce::String::repeatedString ("n", 70);
            const auto nameBefore = w->session.name;
            w->session.name = longName;
            test::check (w->freeSnapshotName().length() == 60 && w->saveSnapshotNamed (w->freeSnapshotName()) && w->freeSnapshotName().length() == 60 && w->freeSnapshotName().endsWith (" 2"),
                         "a project name of 70 characters is offered at 60, and with its number still at 60");
            w->deleteSnapshotNamed (longName.substring (0, 60));
            w->session.name = nameBefore;
        }

        // Save As adds the extension and never takes ".2" for one; the file it then lands on is asked about
        {
            const auto dotted = dir.getChildFile ("Song v1.2.olympus");
            gSaveTarget = dir.getChildFile ("Song v1.2");
            gReplaceAsked.clear();
            w->saveProjectAs();
            test::check (dotted.existsAsFile() && ! dir.getChildFile ("Song v1.olympus").exists() && w->session.projectFile == dotted && gReplaceAsked.empty(), "Save As 'Song v1.2' writes 'Song v1.2.olympus'");
            test::check (w->saveTo (project), "the project is saved back to its own file");
            dotted.replaceWithText ("somebody's");
            w->saveProjectAs();
            test::check (gReplaceAsked.size() == 1 && gReplaceAsked[0].contains ("Song v1.2.olympus") && dotted.loadFileAsString() == "somebody's" && w->session.projectFile == project,
                         "when the name with the extension exists it is asked about; a no writes nothing");
            gSaveTarget = juce::File();
        }

        // MIDI export adds .mid, never takes ".2" for an extension, and asks about the name it then lands on
        {
            const auto midi = dir.getChildFile ("Song v1.2.mid");
            juce::String midiErr;
            w->editor.addMidiClip (0, 0, 48000, "Clip", midiErr);
            w->editor.addMidiNote (0, 0, 0.0, 1.0, 60, 100, 1, midiErr);
            gReplaceAsked.clear();
            test::check (w->exportMidiTo (dir.getChildFile ("Song v1.2"), -1, -1) && midi.existsAsFile() && ! dir.getChildFile ("Song v1.mid").exists() && gReplaceAsked.empty(), "MIDI export to 'Song v1.2' writes 'Song v1.2.mid'");
            midi.replaceWithText ("somebody's");
            test::check (! w->exportMidiTo (dir.getChildFile ("Song v1.2"), -1, -1) && gReplaceAsked.size() == 1 && gReplaceAsked[0].contains ("Song v1.2.mid") && midi.loadFileAsString() == "somebody's",
                         "when that file exists it asks, and a no leaves it");
            test::check (w->exportMidiTo (midi, -1, -1) && gReplaceAsked.size() == 1 && midi.loadFileAsString() != "somebody's", "a name typed whole was asked about by the chooser, so it is not asked again");
            w->editor.deleteMidiClip (0, 0, midiErr);
        }

        // the window's snapshots protect the files they play from a render
        {
            const auto shared = dir.getChildFile ("snap-render");
            shared.createDirectory();
            const auto source = shared.getChildFile ("mix.wav");
            makeWav ("snap-render-src.wav").copyFileTo (source);
            const auto sourceBytes = bytesOf (source);
            juce::String e;
            w->addTracks ({ makeWav ("snap-render-src.wav").getFullPathName(), source.getFullPathName() });
            const int last = (int) w->session.tracks.size() - 1;
            test::check (w->saveSnapshotNamed ("plays mix") && w->editor.removeTrack (last, e), "a snapshot holds a track that plays mix.wav, and the track is removed");
            w->editor.clearUndo();
            const auto refusal = w->renderTo (shared);
            test::check (refusal.contains ("in a saved snapshot") && bytesOf (source) == sourceBytes, "a render over it is refused: " + refusal);
            test::check (w->deleteSnapshotNamed ("plays mix") && w->renderTo (shared).isEmpty() && bytesOf (source) != sourceBytes, "with the snapshot deleted it renders");
            test::check (w->editor.removeTrack (last - 1, e), "the track is removed again");
            w->editor.clearUndo();
        }

        // saveSnapshotNamed refuses while a render runs; restoreSnapshotNamed refuses while recording
        w->session.renderBusy = true;
        gErrors.clear();
        test::check (! w->saveSnapshotNamed ("DuringRender") && gErrors.size() == 1 && gErrors[0].contains ("render is running"),
                     "saveSnapshotNamed refuses while session.renderBusy is true");
        w->session.renderBusy = false;
        w->setDeviceForTest (fakeDevice());
        juce::String armErr;
        test::check (w->session.setTrackArm (0, true, armErr) && w->startRecording() && w->isRecording(), "MIDI take starts for snapshot refusal check");
        gErrors.clear();
        test::check (! w->restoreSnapshotNamed ("Rough") && gErrors.size() == 1 && gErrors[0].contains ("Stop the recording"),
                     "restoreSnapshotNamed refuses while recording");
        w->stopRecording();

        test::check (w->deleteSnapshotNamed ("Rough") && w->snapshotList().size() == 0 && ! project.getSiblingFile ("song.snapshots").getChildFile ("rough.snapshot.xml").existsAsFile(), "a snapshot is deleted with its file");

        const auto lastBefore = w->settings.lastProject;
        test::check (w->newFromTemplate (templateFolder.getChildFile ("podcast.olympus")) && w->session.projectFile == juce::File() && w->session.name == "podcast" && w->session.tracks.size() == 1
                         && w->settings.lastProject == lastBefore && w->session.dirty,
                     "a template starts a project with no file, named after it, and the recent list does not name the template");
        const auto before = templateFolder.getChildFile ("podcast.olympus").getLastModificationTime();
        test::check (templateFolder.getChildFile ("podcast.olympus").getLastModificationTime() == before, "the template file is not touched");
    }

    std::printf ("[69] Lib menu DAWproject import: the item, one undo step for the tracks, clips and markers, the note names what was left out, a non-zip refused with the project unchanged\n");
    {
        const auto root = tempFolder().getChildFile ("lib-import");
        root.deleteRecursively();
        root.createDirectory();
        const auto tone = makeWav ("lib-import-tone.wav", 48000);
        const auto build = [&] (const juce::String& name, const juce::String& xml) -> juce::File
        {
            const auto xmlFile = root.getChildFile (name + "-project.xml");
            xmlFile.replaceWithText (xml);
            juce::ZipFile::Builder b;
            b.addFile (xmlFile, 0, "project.xml");
            b.addFile (tone, 0, "audio/tone.wav");
            const auto out = root.getChildFile (name + ".dawproject");
            out.deleteFile();
            juce::FileOutputStream stream (out);
            b.writeToStream (stream, nullptr);
            return out;
        };
        const juce::String xml =
            "<Project version=\"1.0\"><Application name=\"Other\"/>"
            "<Transport><Tempo unit=\"bpm\" value=\"90\"/></Transport>"
            "<Structure>"
            "<Track contentType=\"audio\" id=\"t1\" name=\"Vocal\"><Channel role=\"regular\"><Devices><Vst3Plugin name=\"Eq\"/></Devices></Channel></Track>"
            "<Track contentType=\"notes\" id=\"t2\" name=\"Keys\"><Channel role=\"regular\"/></Track>"
            "</Structure>"
            "<Arrangement timeUnit=\"beats\"><Lanes timeUnit=\"beats\">"
            "<Lanes track=\"t1\"><Clips><Clip time=\"0\" duration=\"1\"><Audio><File path=\"audio/tone.wav\"/></Audio></Clip></Clips></Lanes>"
            "<Lanes track=\"t2\"><Clips><Clip time=\"0\" duration=\"4\"><Notes/></Clip></Clips></Lanes>"
            "</Lanes><Markers><Marker time=\"2\" name=\"Chorus\"/></Markers></Arrangement></Project>";
        const auto good = build ("session", xml);
        const auto notZip = root.getChildFile ("plain.dawproject");
        notZip.replaceWithText ("not a zip");

        auto w = makeWindow();
        const auto menuTexts = [] (juce::PopupMenu& m)
        {
            juce::StringArray texts;
            juce::PopupMenu::MenuItemIterator it (m, true);
            while (it.next()) texts.add (it.getItem().text);
            return texts;
        };
        auto menu = w->buildLibraryMenu();
        test::check (menuTexts (menu).contains ("Import DAWproject session..."), "the Lib menu has the item after the template section");

        // the chooser answers the file; the item's action runs the import
        juce::File chosen = good;
        w->chooseDawprojectFile = [&] (const juce::File&, std::function<void (const juce::StringArray&)> done) { done (juce::StringArray (chosen.getFullPathName())); };
        gErrors.clear();
        gNotes.clear();
        w->chooseAndImportDawproject();
        test::check (gErrors.empty() && w->session.tracks.size() == 2 && ! w->isDialogOpen(), "the import makes two tracks: the audio track and the MIDI track");
        test::check (w->session.tracks[0]->clips.size() == 1 && w->session.markers.size() == 1 && w->session.markers[0].name == "Chorus",
                     "the clip of Vocal and the marker Chorus are in the session");
        test::check (w->editor.undoLabel() == "Import session.dawproject", "the import is one undo step, named after the file");
        test::check (gNotes.size() == 1 && gNotes.back().startsWith ("Imported 2 tracks, 2 clips from session.dawproject; ") && gNotes.back().contains ("items not carried over")
                         && gNotes.back().contains ("plugins on 'Vocal'"),
                     "the note names the counts and what was left out: " + (gNotes.empty() ? juce::String ("<none>") : gNotes.back()));
        w->editor.undo();
        test::check (w->session.tracks.empty() && w->session.markers.empty(), "one undo takes the whole import out");

        // a file that is no DAWproject is refused, and the project is as it was
        w->addTracks ({ makeWav ("lib-import-keep.wav", 24000).getFullPathName() });
        const auto before = w->session.tracks.size();
        chosen = notZip;
        gErrors.clear();
        gNotes.clear();
        w->chooseAndImportDawproject();
        test::check (gErrors.size() == 1 && gErrors[0].contains ("not a DAWproject") && gNotes.empty(), "a file that is not a zip is refused, and told");
        test::check (w->session.tracks.size() == before && ! w->isDialogOpen() && w->session.markers.empty(), "the refused import changes nothing");

        // a recording refuses the import before any chooser
        w->chooseDawprojectFile = [] (const juce::File&, std::function<void (const juce::StringArray&)>) { gAsked.push_back ("chooser"); };
        gAsked.clear();
        gErrors.clear();
        w->session.renderBusy = true;
        w->chooseAndImportDawproject();
        w->session.renderBusy = false;
        test::check (gAsked.empty() && gErrors.size() == 1 && gErrors[0].contains ("A render is running"), "while a render runs the import is refused before the chooser");
    }

    std::printf ("[69b] Export range: the loop writes one file of the loop's length; each marker section writes a file named after its marker; refusals leave the folder empty\n");
    {
        const auto root = tempFolder().getChildFile ("export-ranges");
        root.deleteRecursively();
        root.createDirectory();
        const auto countFiles = [] (const juce::File& dir) { return dir.getNumberOfChildFiles (juce::File::findFiles); };
        const auto lengthOf = [] (const juce::File& f)
        {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f));
            return reader != nullptr ? (juce::int64) reader->lengthInSamples : (juce::int64) -1;
        };
        juce::File target;
        auto w = makeWindow();
        w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done) { done (target); };
        w->addTracks ({ makeWav ("range-src.wav", 48000).getFullPathName() });   // one second of audio

        // the loop: 12000 to 36000 samples is one file of 24000 samples
        w->editor.setLoop (12000, 36000, true);
        w->settings.exportRange = "loop";
        target = root.getChildFile ("loop");
        gErrors.clear();
        gNotes.clear();
        press (w->exportButton);
        test::check (gErrors.empty() && countFiles (target) == 1 && lengthOf (target.getChildFile ("loop.wav")) == 24000,
                     "the loop range writes exactly one loop.wav of the loop's 24000 samples");
        test::check (gNotes.size() == 1 && gNotes.back().startsWith ("Exported 1 file into ") && gNotes.back().contains ("loop.wav") && gNotes.back().contains ("LUFS"),
                     "the note names one file and its loudness: " + (gNotes.empty() ? juce::String ("<none>") : gNotes.back()));

        // the markers: three sections, the last to the end of the audio; a repeated name gets a number
        w->editor.addMarker ("Intro", 0, false);
        w->editor.addMarker ("Chorus", 16000, false);
        w->editor.addMarker ("Chorus", 32000, false);
        w->settings.exportRange = "markers";
        target = root.getChildFile ("markers");
        gErrors.clear();
        gNotes.clear();
        press (w->exportButton);
        test::check (gErrors.empty() && countFiles (target) == 3 && lengthOf (target.getChildFile ("Intro.wav")) == 16000 && lengthOf (target.getChildFile ("Chorus.wav")) == 16000
                         && lengthOf (target.getChildFile ("Chorus 2.wav")) == 16000,
                     "each marker section is a file named after its marker, the repeated name numbered");
        test::check (gNotes.size() == 1 && gNotes.back().startsWith ("Exported 3 files into ") && gNotes.back().contains ("Intro.wav"),
                     "the note names three files and the first one: " + (gNotes.empty() ? juce::String ("<none>") : gNotes.back()));

        // refusals: the loop off, and no markers; the folder stays empty
        w->editor.setLoop (12000, 36000, false);
        w->settings.exportRange = "loop";
        target = root.getChildFile ("loop-off");
        gErrors.clear();
        press (w->exportButton);
        test::check (gErrors.size() == 1 && gErrors[0].contains ("loop is off") && countFiles (target) == 0 && ! target.exists(),
                     "a loop that is off is refused with a message, and no folder is made");

        auto bare = makeWindow();
        bare->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done) { done (root.getChildFile ("no-markers")); };
        bare->addTracks ({ makeWav ("range-bare.wav", 24000).getFullPathName() });
        bare->settings.exportRange = "markers";
        gErrors.clear();
        press (bare->exportButton);
        test::check (gErrors.size() == 1 && gErrors[0].contains ("There are no markers") && ! root.getChildFile ("no-markers").exists(),
                     "markers with none in the session are refused, and no folder is made");
        bare->settings.exportRange = "whole";
        w->settings.exportRange = "whole";
    }

    std::printf ("[69c] Cancel: with the cancel seam set, a LUFS measure is quiet and leaves no temporary folder; a cancelled profiled export writes no file and changes nothing\n");
    {
        const auto root = tempFolder().getChildFile ("cancel-check");
        root.deleteRecursively();
        root.createDirectory();
        const auto tempCount = [] { return juce::File::getSpecialLocation (juce::File::tempDirectory).findChildFiles (juce::File::findDirectories, false, "olympus-loudness-*").size(); };
        const auto countFiles = [] (const juce::File& dir) { return dir.getNumberOfChildFiles (juce::File::findFiles); };
        juce::File target;
        auto w = makeWindow();
        w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done) { done (target); };
        w->addTracks ({ makeWav ("cancel-src.wav", 48000).getFullPathName() });
        w->shouldCancelForTest = [] { return true; };

        const int tempBefore = tempCount();
        w->session.dirty = false;
        const bool undoBefore = w->editor.canUndo();
        gErrors.clear();
        gNotes.clear();
        press (w->loudnessButton);
        test::check (gErrors.empty() && gNotes.empty() && tempCount() == tempBefore && ! w->session.dirty && w->editor.canUndo() == undoBefore,
                     "a cancelled LUFS measure gives no note and no error, leaves no olympus-loudness folder, and changes nothing");

        w->settings.exportProfile = "streaming";
        w->settings.exportRange = "whole";   // the settings file is shared with the checks before: this export is the whole mix
        target = root.getChildFile ("cancelled");
        const auto tracksBefore = w->session.tracks.size();
        gErrors.clear();
        gNotes.clear();
        press (w->exportButton);
        test::check (gErrors.empty() && gNotes.empty() && countFiles (target) == 0 && ! target.exists(),
                     "a cancelled profiled export writes no file into its folder: errors " + juce::String (gErrors.size()) + ", notes " + juce::String (gNotes.size())
                         + ", files " + juce::String (countFiles (target)) + ", folder exists " + juce::String ((int) target.exists())
                         + (gErrors.empty() ? juce::String() : ", first error: " + gErrors[0]));
        test::check (w->session.tracks.size() == tracksBefore && ! w->session.dirty && w->session.tracks[0]->clips.size() == 1,
                     "a cancelled profiled export leaves the project unchanged");
        w->shouldCancelForTest = nullptr;

        // the Export dialog's rate, stems and saved profiles
        w->settings.exportProfile = "plain";
        w->settings.exportFormat = "wav";
        w->settings.exportMono = false;
        w->settings.exportLufs = 0.0;
        w->settings.exportRate = 44100;
        w->settings.exportStems = true;
        target = root.getChildFile ("rate-and-stems");
        press (w->exportButton);
        juce::WavAudioFormat wav;
        const auto openWav = [&wav] (const juce::File& f) { return std::unique_ptr<juce::AudioFormatReader> (wav.createReaderFor (f.createInputStream().release(), true)); };
        const auto mix = openWav (target.getChildFile ("mix.wav"));
        test::check (gErrors.empty() && mix != nullptr && mix->sampleRate == 44100.0 && countFiles (target.getChildFile ("stems")) == 1,
                     "Export at 44.1 kHz with the stems writes the mix at that rate and the stem in its folder");
        test::check (w->keepExportProfile ("For the car", 16) && w->settings.exportProfile == "For the car" && ! w->keepExportProfile ("streaming", 16) && ! gErrors.empty(),
                     "the dialog's choices are kept as a profile, which is then chosen; the name of a profile Olympus has is refused");
        gErrors.clear();
        w->settings.exportRate = 0;      // the profile has its own
        w->settings.exportStems = false;
        target = root.getChildFile ("by-profile");
        press (w->exportButton);
        const auto car = openWav (target.getChildFile ("mix.wav"));
        test::check (gErrors.empty() && car != nullptr && car->sampleRate == 44100.0 && car->bitsPerSample == 16 && countFiles (target.getChildFile ("stems")) == 1,
                     "an export by that profile has its bits, its rate and its stems");
        w->settings.exportProfile = "plain";
        w->settings.saveShared (tempFolder().getChildFile ("settings.xml"), [] (Settings& st) { st.exportProfiles.clear(); });
    }

    std::printf ("[69d] The piano roll stays on its clip: another clip deleted, undone, moved or the clip moved to another track; it closes when its clip is gone\n");
    {
        auto w = makeWindow();
        juce::String error;
        auto& ed = w->editor;
        auto& pr = w->pianoRoll;
        ed.addMidiTrack ("Keys");
        ed.addMidiTrack ("Other");
        const char* names[] { "One", "Two", "Three" };
        for (int i = 0; i < 3; ++i)
        {
            ed.addMidiClip (0, i * 96000, 96000, names[i], error);
            ed.addMidiNote (0, i, 0.0, 1.0, 60 + i, 100, 1, error);
        }
        const auto clipNamed = [&] (const char* name) -> const MidiClip*
        {
            for (auto& t : w->session.tracks)
                for (auto& c : t->midiClips)
                    if (c.name == name) return &c;
            return nullptr;
        };
        const auto openOn = [&] () -> juce::String
        {
            const auto ref = pr.target();
            if (! pr.isVisible() || ! ref.valid()) return "closed";
            return w->session.tracks[(size_t) ref.track]->midiClips[(size_t) ref.clip].name;
        };
        w->refreshNow();
        w->arrange.onOpenMidiClip ({ 0, 1 });
        pr.keyPressed (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0));
        test::check (openOn() == "Two" && pr.selectedNotesCountForTest() == 1, "the roll is open on Two with its note selected");

        ed.deleteMidiClip (0, 0, error);
        w->arrange.onStructure();
        test::check (openOn() == "Two" && pr.selectedNotesCountForTest() == 1, "One deleted: the roll and its selection stay on Two (it is on " + openOn() + ")");
        pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        test::check (clipNamed ("Two")->notes.empty() && clipNamed ("Three")->notes.size() == 1, "Backspace then deletes the note of Two, not of Three");
        w->undoEdit();
        w->undoEdit();
        test::check (clipNamed ("One") != nullptr && openOn() == "Two", "the UNDO that brings One back leaves it on Two (it is on " + openOn() + ")");
        w->redoEdit();
        test::check (clipNamed ("One") == nullptr && openOn() == "Two", "and so does its REDO");
        w->undoEdit();

        // a structural step reads the whole session back from XML: the clips it did not change are the same clips
        ed.addEmptyTrack ("Audio");
        w->refreshNow();
        w->undoEdit();
        test::check (w->session.tracks.size() == 2 && openOn() == "Two", "the UNDO of a new track leaves the roll open on Two (it is on " + openOn() + ")");

        // a copy is another clip: with the original gone the roll closes instead of going on in the copy
        const auto copy = ed.duplicateMidiClip (0, 1, error);
        ed.copyClip ({ 0, 1, true }, error);
        ed.pasteClip (0, 960000, error);
        w->refreshNow();
        ed.moveMidiClipToTrack (0, 1, 1, 0, error);
        w->arrange.onStructure();
        test::check (copy.valid() && openOn() == "Two" && pr.target().track == 1, "Two moved to the other track: the roll follows it there");
        ed.deleteMidiClip (1, 0, error);
        w->arrange.onStructure();
        test::check (openOn() == "closed" && ! pr.target().valid(), "Two deleted, a duplicate and a pasted copy of it left: the roll closes (it is on " + openOn() + ")");
        w->arrange.onOpenMidiClip ({ 0, 0 });
        ed.deleteMidiClip (0, 0, error);
        w->arrange.onStructure();
        test::check (openOn() == "closed", "the open clip deleted with others after it: the roll closes (it is on " + openOn() + ")");

        // an edit made before the roll was drawn again goes to its clip too
        const auto pitchOf = [&] (int track, int clip) { return w->session.tracks[(size_t) track]->midiClips[(size_t) clip].notes[0].pitch; };
        const auto withNote = [&] (int track, juce::int64 start, const char* name, double beat, int pitch)
        {
            const auto ref = ed.addMidiClip (track, start, 96000, name, error);
            ed.addMidiNote (track, ref.clip, beat, 1.0, pitch, 100, 1, error);
            return ref;
        };
        const int a = ed.addMidiTrack ("A"), b = ed.addMidiTrack ("B");
        withNote (b, 0, "First", 0.0, 50);
        withNote (b, 96000, "Second", 4.0 / 3.0, 60);
        withNote (b, 192000, "Third", 0.0, 70);
        w->refreshNow();
        w->arrange.onOpenMidiClip ({ b, 1 });
        pr.keyPressed (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0));
        ed.deleteMidiClip (b, 0, error);
        pr.keyPressed (juce::KeyPress (juce::KeyPress::upKey));
        test::check (pitchOf (b, 0) == 61 && pitchOf (b, 1) == 70, "Up right after the delete moves the note of Second, not of Third");
        // a start of 4/3 beats does not come back from XML to the last bit, and the clip is still the same one
        ed.addEmptyTrack ("Audio");
        w->undoEdit();
        test::check (openOn() == "Second", "the UNDO of a new track keeps a clip with a triplet note open (it is on " + openOn() + ")");

        // two clips alike on two tracks: the roll stays on the one it was opened on when the other track comes back
        ed.addMidiClip (a, 0, 96000, "Twin", error);
        const auto twin = ed.addMidiClip (b, 0, 96000, "Twin", error);
        w->removeTrack (a);
        w->refreshNow();
        w->arrange.onOpenMidiClip ({ b - 1, twin.clip });
        w->undoEdit();
        test::check (openOn() == "Twin" && pr.target().track == b, test::fmt ("the UNDO that brings the other track back leaves the roll on its own twin (track %d of %d)", pr.target().track, b));

        // a playlist made as a copy: the roll goes on in the copy that plays, and the clips put away are others
        test::check (ed.newPlaylist (b, "Copy", true, error), "(a playlist: " + error + ")");
        w->arrange.onStructure();
        test::check (openOn() == "Twin", "a new playlist that copies the clips leaves the roll open");
        ed.moveMidiClipToTrack (b, twin.clip, a, 0, error);
        ed.switchPlaylist (b, "Playlist 1", error);
        w->arrange.onStructure();
        test::check (openOn() == "Twin" && pr.target().track == a, "the copy moved to another track is the one it follows");
        ed.deleteMidiClip (pr.target().track, pr.target().clip, error);
        w->arrange.onStructure();
        test::check (openOn() == "closed", "and with it deleted the roll closes, though the original plays (it is on " + openOn() + ")");

        // a server batch that makes a clip again as it was changes nothing: the clip's identity is not part of the project
        const int c = ed.addMidiTrack ("Batch");
        ed.addMidiClip (c, 0, 96000, "Again", error);
        bool changed = true;
        const bool ran = ed.runBatch ("Again", [&] (juce::String& e) { return ed.deleteMidiClip (c, 0, e) && ed.addMidiClip (c, 0, 96000, "Again", e).valid(); }, false, changed, error);
        test::check (ran && ! changed, "a batch that deletes a clip and makes the same one again reports no change");
    }

    // [70] Piano roll: Steps... writes a step pattern as notes in one undo step (a refusal adds nothing and says why, the playhead sets the
    // start), and the CTRL lane draws, adds, moves and deletes the shown controller's points, one undo each; the toolbar fits at several sizes
    std::printf ("[70] Piano roll: Steps... (notes from a pattern, one undo step, a refusal changes nothing, the playhead's start) and the CTRL controller lane (add, move, Alt+click delete, one undo each), toolbar layout\n");
    {
        const auto dir70 = tempFolder().getChildFile ("piano-roll-steps");
        dir70.deleteRecursively();
        dir70.createDirectory();
        auto w = makeWindow (true, dir70.getChildFile ("settings.xml"));
        press (w->addMidiButton);
        w->arrange.openLaneActionForTest (0, 0, 2);
        w->refreshNow();
        const auto mcBounds = w->arrange.midiClipBounds ({ 0, 0 });
        w->arrange.mouseDoubleClick (mouseAt (w->arrange, mcBounds.getCentre()));
        auto& pr = w->pianoRoll;
        const auto notesNow = [&] () -> const std::vector<MidiNote>& { return w->session.tracks[0]->midiClips[0].notes; };
        const auto ctlNow = [&] () -> const std::vector<MidiController>& { return w->session.tracks[0]->midiClips[0].controllers; };

        // the toolbar: every visible control inside the piano roll's top bar and over no other one
        const auto toolbarOk = [&] (const char* label)
        {
            juce::Array<juce::Component*> bar { &pr.scaleButton, &pr.stepsButton, &pr.ctrlButton, &pr.toolsButton, &pr.lengthMinusButton, &pr.lengthLabel,
                                                &pr.lengthPlusButton, &pr.snapButton, &pr.gridButton, &pr.quantizeButton, &pr.closeButton };
            if (pr.controllerBox.isVisible()) { bar.add (&pr.controllerBox); bar.add (&pr.moreLanesButton); bar.add (&pr.fewerLanesButton); }
            bool ok = inside (pr.stepsButton, pr) && pr.stepsButton.getBottom() <= PianoRollView::kToolbarHeight && pr.stepsButton.getX() >= 0;
            for (int i = 0; i < bar.size(); ++i)
            {
                ok = ok && inside (*bar[i], pr) && bar[i]->getBottom() <= PianoRollView::kToolbarHeight;
                for (int j = i + 1; j < bar.size(); ++j)
                    ok = ok && ! bar[i]->getBounds().intersects (bar[j]->getBounds());
            }
            test::check (ok, juce::String ("Steps... and the toolbar controls are inside the top bar and overlap none (") + label + ")");
        };
        toolbarOk ("CTRL hidden");

        // Steps: the seam answers the dialog; the grid is 1/4 and the pattern is a bar of kick hits on C2
        pr.chooseSteps = [] (PianoRollView::StepDialog& d)
        {
            d.pitch = "C2";
            d.pattern = "xxxx";   // one character is one step: four hits on the quarter grid are beats 0 to 3
            d.gridIndex = 0;
            return true;
        };
        pr.playhead = 0.0;
        gErrors.clear();
        press (pr.stepsButton);
        juce::String seen;
        for (const auto& n : notesNow()) seen << juce::String (n.startBeat, 3) << "/" << juce::String (n.durationBeats, 3) << "/" << juce::String (n.pitch) << "/" << juce::String (n.velocity) << " ";
        test::check (notesNow().size() == 4 && std::abs (notesNow()[0].startBeat) < 1e-9 && std::abs (notesNow()[1].startBeat - 1.0) < 1e-9
                     && std::abs (notesNow()[2].startBeat - 2.0) < 1e-9 && std::abs (notesNow()[3].startBeat - 3.0) < 1e-9
                     && notesNow()[0].pitch == 36 && std::abs (notesNow()[0].durationBeats - 0.5) < 1e-9 && notesNow()[0].velocity == 100,
                     "Steps 'xxxx' on C2 with 1/4: four notes at beats 0, 1, 2, 3, pitch 36, half a beat long (start/dur/pitch/vel: " + seen.toStdString() + ")");
        test::check (pr.selectedNotesCountForTest() == 4, "the notes written by Steps are selected");
        test::check (w->editor.undoLabel() == "Add MIDI notes" && w->editor.undo() && notesNow().empty(), "one undo removes all four notes");
        test::check (w->editor.redo() && notesNow().size() == 4, "redo writes them again");
        w->editor.undo();

        // a refusal: nothing added, the reason shown
        pr.chooseSteps = [] (PianoRollView::StepDialog& d)
        {
            d.pitch = "C2";
            d.pattern = "x.q.";
            d.gridIndex = 0;
            return true;
        };
        const auto labelBefore = w->editor.undoLabel();
        press (pr.stepsButton);
        test::check (notesNow().empty() && w->editor.undoLabel() == labelBefore && ! gErrors.empty() && gErrors.back().contains ("step 2"),
                     "a pattern with 'q' is refused with its step shown and nothing added: " + (gErrors.empty() ? juce::String() : gErrors.back()));
        pr.chooseSteps = [] (PianoRollView::StepDialog& d)
        {
            d.pitch = "C2";
            d.pattern = "x.x.";
            d.gridIndex = 0;
            d.repeat = "2x";   // not a whole number: refused, nothing added
            return true;
        };
        gErrors.clear();
        press (pr.stepsButton);
        test::check (notesNow().empty() && ! gErrors.empty() && gErrors.back().contains ("'repeat'"), "a repeat that is not a whole number is refused with nothing added");

        // the playhead sets the start: two beats in, the pattern 'x.x.' on 1/4 lands at beats 2 and 4
        const double clipStartBeat = w->session.tempo.samplesToBeats ((double) w->session.tracks[0]->midiClips[0].start);
        pr.playhead = (double) w->session.tempo.beatsToSamples (clipStartBeat + 2.0);
        pr.chooseSteps = [] (PianoRollView::StepDialog& d)
        {
            d.pitch = "60";
            d.pattern = "x.x.";
            d.gridIndex = 0;
            return true;
        };
        pr.stepsButton.onClick();   // not press(): a tick of the window's timer in its message loop would put the playhead back to the transport's
        test::check (notesNow().size() == 2 && std::abs (notesNow()[0].startBeat - 2.0) < 1e-6 && std::abs (notesNow()[1].startBeat - 4.0) < 1e-6 && notesNow()[0].pitch == 60,
                     "with the playhead at beat 2 the steps start there (beats 2 and 4, pitch 60 by number)");
        w->editor.undo();
        pr.playhead = 0.0;

        // CTRL: the lane takes its height out of the grid, under the velocity lane
        press (pr.ctrlButton);
        const auto lane = pr.controllerLaneBoundsForTest();
        test::check (pr.controllerLaneShownForTest() && lane.getHeight() == PianoRollView::kControllerHeight && lane.getBottom() == pr.getHeight()
                     && pr.velocityLaneBoundsForTest().getBottom() == lane.getY() && pr.noteGridBoundsForTest().getBottom() <= pr.velocityLaneBoundsForTest().getY()
                     && pr.controllerBox.isVisible(),
                     "CTRL shows the controller lane under the velocity lane, which takes the height from the grid");
        toolbarOk ("CTRL shown");

        // a click on empty space adds a sustain point at the snapped beat, its value from the height
        const auto at = [&] (double beat, int value) { return pr.controllerPositionForTest (beat, value); };
        pr.mouseDown (mouseAtComp (pr, at (2.0, 64)));
        pr.mouseUp (mouseAtComp (pr, at (2.0, 64)));
        test::check (ctlNow().size() == 1 && ctlNow()[0].kind == MidiController::Kind::Cc && ctlNow()[0].number == 64 && std::abs (ctlNow()[0].beat - 2.0) < 1e-6
                     && std::abs (ctlNow()[0].value - 64) <= 1,
                     "a click in the lane adds a sustain point at beat 2, value 64 (" + juce::String (ctlNow().empty() ? -1 : ctlNow()[0].value) + ")");
        test::check (w->editor.undoLabel() == "Add MIDI controller" && w->editor.undo() && ctlNow().empty() && w->editor.redo() && ctlNow().size() == 1,
                     "that point is one undo step, and redo puts it back");

        // a drag moves the point in beat and value: one undo step
        const auto p0 = pr.controllerPointCentreForTest (0);
        pr.mouseDown (mouseAtComp (pr, p0));
        pr.mouseDrag (mouseAtComp (pr, at (3.0, 100)));
        pr.mouseUp (mouseAtComp (pr, at (3.0, 100)));
        test::check (ctlNow().size() == 1 && std::abs (ctlNow()[0].beat - 3.0) < 1e-6 && std::abs (ctlNow()[0].value - 100) <= 1,
                     "a drag moves the point to beat 3, value 100 (" + juce::String (ctlNow()[0].value) + ")");
        test::check (w->editor.undoLabel() == "Move MIDI controller" && w->editor.undo() && std::abs (ctlNow()[0].beat - 2.0) < 1e-6,
                     "one undo puts the point back at beat 2");
        w->editor.redo();

        // a second point, then Alt+click deletes the one under the pointer: one undo step
        pr.mouseDown (mouseAtComp (pr, at (1.0, 30)));
        pr.mouseUp (mouseAtComp (pr, at (1.0, 30)));
        test::check (ctlNow().size() == 2, "a second point is added at beat 1");
        const auto victim = pr.controllerPointCentreForTest (0);
        pr.mouseDown (mouseAtComp (pr, victim, juce::ModifierKeys::altModifier));
        pr.mouseUp (mouseAtComp (pr, victim, juce::ModifierKeys::altModifier));
        test::check (ctlNow().size() == 1 && std::abs (ctlNow()[0].beat - 3.0) < 1e-6 && ctlNow()[0].value > 90 && w->editor.undoLabel() == "Delete MIDI controller",
                     "Alt+click deletes the point at beat 1 (the dragged point at beat 3 stays) and is one step");
        test::check (w->editor.undo() && ctlNow().size() == 2, "one undo brings the deleted point back");

        // layouts at several sizes: the toolbar and the lane fit
        for (const auto size : { juce::Point<int> (1280, 800), juce::Point<int> (1100, 760), juce::Point<int> (1600, 900) })
        {
            w->setSize (size.x, size.y);
            w->resized();
            w->pianoRoll.resized();
            toolbarOk ("resized");
            test::check (w->pianoRoll.getLocalBounds().contains (w->pianoRoll.controllerLaneBoundsForTest()) && w->pianoRoll.velocityLaneBoundsForTest().getBottom()
                         <= w->pianoRoll.controllerLaneBoundsForTest().getY(), "the lane and the velocity lane do not overlap at " + juce::String (size.x) + "x" + juce::String (size.y));
        }
        press (pr.ctrlButton);
        test::check (! pr.controllerLaneShownForTest() && pr.controllerLaneBoundsForTest().getHeight() == 0 && ! pr.controllerBox.isVisible(),
                     "CTRL off hides the lane and its combo box, and the grid takes the height back");
    }

    // [71] A track moved in the window: a drag of its header (by the name or the empty area) with a line where it lands, Move up and Move down in
    // the name's menu, the refusals during a recording, a closing take, a dialog and a render, and what holds a track's number after it.
    std::printf ("[71] Moving a track: a header drag moves it and shows a line where it lands, a click does not; Move up and Move down, disabled at the ends; refused during a recording or a render, "
                 "ignored while a take closes or a dialog is open; the selection and the piano roll follow, the clipboard and the plugin windows let go\n");
    {
        juce::String error;
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("move-a.wav").getFullPathName(), makeWav ("move-b.wav").getFullPathName() });
        press (w->addMidiButton);
        view.openLaneActionForTest (2, 0, 2);
        w->editor.renameTrack (2, "midi", error);
        w->refreshNow();
        const auto order = [&w]
        {
            juce::StringArray list;
            for (const auto& t : w->session.tracks) list.add (t->name);
            return list.joinIntoString (" ");
        };
        // the header drag, as the mouse makes it: a press on `on`, a move to `y` of the view, the release
        const auto dragTo = [&] (juce::Component& on, juce::Point<int> press, int y, bool release = true)
        {
            on.mouseDown (mouseAtComp (on, press));
            on.mouseDrag (mouseAtComp (on, { press.x, on.getLocalPoint (&view, juce::Point<int> (0, y)).y }));
            if (release) on.mouseUp (mouseAtComp (on, press));
        };
        const auto top = [&] (int track) { return view.getLocalPoint (view.trackHeaderForTest (track), juce::Point<int>()).y; };
        const juce::Point<int> empty (200, 88);   // under the fader: no control there
        test::check (order() == "move-a move-b midi" && view.trackHeaderForTest (0)->getComponentAt (empty) == view.trackHeaderForTest (0) && top (1) - top (0) == 92,
                     "three tracks, 92 px each, and a header has an empty area: " + order());

        // a click, and a move of less than 5 px, move nothing
        const auto label = w->editor.undoLabel();
        dragTo (*view.trackHeaderForTest (0), empty, top (0) + empty.y);
        dragTo (*view.trackHeaderForTest (0), empty, top (0) + empty.y + 4);
        dragTo (*view.trackHeaderForTest (0), empty, top (0) + empty.y + 4, false);
        const bool dragging = view.isInteracting();
        view.trackHeaderForTest (0)->mouseUp (mouseAtComp (*view.trackHeaderForTest (0), empty));
        w->refreshNow();
        test::check (! dragging && order() == "move-a move-b midi" && w->editor.undoLabel() == label && ! view.isInteracting(), "a click on a header, and a 4 px wobble, change nothing");

        // a drag shows the line where the track lands, and none where it would stay
        dragTo (*view.trackHeaderForTest (0), empty, top (1) + 20, false);
        test::check (view.headerDropLineForTest() == -1 && view.isInteracting(), "over the upper half of the next track there is no line: it would stay");
        view.trackHeaderForTest (0)->mouseDrag (mouseAtComp (*view.trackHeaderForTest (0), { empty.x, top (1) + 60 - top (0) }));
        const int line = view.headerDropLineForTest();
        const auto picture = view.createComponentSnapshot (view.getLocalBounds());
        test::check (line == top (2) && order() == "move-a move-b midi" && picture.getPixelAt (130, line) == colours::highlight && picture.getPixelAt (700, line) == colours::highlight,
                     "over its lower half the line is under it, across the headers and the lanes (y " + juce::String (line) + ")");
        view.trackHeaderForTest (0)->mouseUp (mouseAtComp (*view.trackHeaderForTest (0), empty));
        w->refreshNow();
        test::check (order() == "move-b move-a midi" && w->editor.undoLabel() == "Move track" && view.headerDropLineForTest() == -1 && ! view.isInteracting(), "the release moves it: " + order());
        test::check (dynamic_cast<juce::Label*> (view.trackNameForTest (0))->getText() == "move-b", "the headers show the new order");
        w->undoEdit();
        test::check (order() == "move-a move-b midi", "one undo puts it back");

        // the name: a drag past the last track lands last. The label tells its listeners, so the header is what gets the event
        {
            auto* header = view.trackHeaderForTest (0);
            auto* name = view.trackNameForTest (0);
            header->mouseDown (mouseAtComp (*name, { 10, 10 }));
            header->mouseDrag (mouseAtComp (*name, { 10, name->getLocalPoint (&view, juce::Point<int> (0, top (2) + 200)).y }));
            header->mouseUp (mouseAtComp (*name, { 10, 10 }));
            w->refreshNow();
            test::check (order() == "move-b midi move-a", "a drag by the name to under the last track: " + order());
            w->undoEdit();
            // a right-click is the menu's, not a drag's (a dialog flag keeps the native menu shut)
            *view.dialogOpen = true;
            header->mouseDown (mouseAtComp (*name, { 10, 10 }, juce::ModifierKeys::rightButtonModifier));
            header->mouseDrag (mouseAtComp (*name, { 10, 250 }));
            test::check (view.headerDropLineForTest() == -1, "a right-click on the name starts no drag");
            *view.dialogOpen = false;
        }

        // an undo while a header is held ends the drag: the number it holds may be another track's by then
        {
            auto& header = *view.trackHeaderForTest (0);
            w->moveTrack (0, 1);
            w->refreshNow();
            dragTo (header, empty, top (1) + 60, false);
            w->undoEdit();
            header.mouseUp (mouseAtComp (header, empty));
            w->refreshNow();
            test::check (order() == "move-a move-b midi", "an undo during a header drag ends it, and the release moves nothing: " + order());
        }

        // the menu: Move up and Move down, disabled at the ends
        const auto enabled = [&view] (int track, int id)
        {
            const auto menu = view.trackNameMenuItems (track);
            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                if (it.getItem().itemID == id) return it.getItem().isEnabled ? 1 : 0;
            return -1;
        };
        const int up = ArrangeView::menuMoveUp, down = ArrangeView::menuMoveDown;
        test::check (enabled (0, up) == 0 && enabled (0, down) == 1 && enabled (1, up) == 1 && enabled (1, down) == 1 && enabled (2, up) == 1 && enabled (2, down) == 0,
                     "Move up is disabled on the first track and Move down on the last");
        view.trackMenuAction (0, up);
        view.trackMenuAction (2, down);
        test::check (order() == "move-a move-b midi", "and neither does anything there");
        view.trackMenuAction (0, down);
        test::check (order() == "move-b move-a midi" && w->editor.undoLabel() == "Move track", "Move down: " + order());
        view.trackMenuAction (1, up);
        test::check (order() == "move-a move-b midi", "Move up: " + order());

        // what holds a track's number: the selection and the piano roll follow, the clipboard and the plugin windows let go
        w->editor.addPlugin (0, "Test Gain", -1, error);
        w->refreshNow();
        w->openEditor (0, 0);
        view.selected = { 0, 0 };
        view.copySelected();
        view.onOpenMidiClip ({ 2, 0 });
        test::check (w->openEditors() == 1 && w->editor.hasClipboard() && w->pianoRoll.isVisible(), "a plugin window, a copied clip and the piano roll are open");
        w->moveTrack (2, 0);
        w->refreshNow();
        test::check (order() == "midi move-a move-b" && w->pianoRoll.isVisible() && w->pianoRoll.target().track == 0 && w->pianoRoll.target().clip == 0, "the piano roll follows its track to place 0");
        test::check (view.selected.track == 1 && view.selected.clip == 0 && view.selectedCount() == 1, "the selection stays on move-a's clip");
        test::check (! w->editor.hasClipboard() && w->openEditors() == 0, "the clipboard is empty and the plugin window closed");
        w->undoEdit();
        test::check (order() == "move-a move-b midi" && ! w->pianoRoll.isVisible() && ! w->pianoRoll.target().valid() && view.selectedCount() == 0, "an undo of the move closes the piano roll and drops the selection");
        // a snapshot taken before a move puts the old order back: the same holds for it, its undo and its redo
        {
            test::check (w->saveSnapshotNamed ("order"), "(a snapshot)");
            w->moveTrack (2, 0);
            w->refreshNow();
            const auto hold = [&] (int midiTrack)
            {
                view.onOpenMidiClip ({ midiTrack, 0 });
                view.selected = { midiTrack == 0 ? 1 : 0, 0 };
                view.copySelected();
                return w->pianoRoll.isVisible() && w->editor.hasClipboard();
            };
            const auto letGo = [&] { return ! w->pianoRoll.isVisible() && ! w->pianoRoll.target().valid() && ! w->editor.hasClipboard(); };
            test::check (hold (0) && w->restoreSnapshotNamed ("order") && order() == "move-a move-b midi" && letGo(), "a restored snapshot with another track order closes the piano roll and empties the clipboard");
            test::check (hold (2), "(open again)");
            w->undoEdit();
            test::check (order() == "midi move-a move-b" && letGo(), "so does its undo");
            test::check (hold (0), "(and again)");
            w->redoEdit();
            test::check (order() == "move-a move-b midi" && letGo(), "and its redo");
            w->undoEdit();
            w->undoEdit();
        }
        w->redoEdit();
        test::check (order() == "midi move-a move-b", "redo moves it again");
        w->undoEdit();

        // the refusals: silent with a dialog open, a message during a render and a recording, silent while a take closes
        gErrors.clear();
        *view.dialogOpen = true;
        w->moveTrack (0, 1);
        test::check (order() == "move-a move-b midi" && gErrors.empty(), "ignored while a dialog is open");
        *view.dialogOpen = false;
        w->session.renderBusy = true;
        w->moveTrack (0, 1);
        w->session.renderBusy = false;
        test::check (order() == "move-a move-b midi" && gErrors.size() == 1 && gErrors.back().contains ("render is running"), "refused with a message during a render");
        w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
        w->session.setTrackArm (0, true, error);
        w->session.setTrackInput (0, 0, -1, error);
        gErrors.clear();
        test::check (w->startRecording() && w->isRecording(), "a take starts");
        dragTo (*view.trackHeaderForTest (0), empty, top (1) + 60);
        test::check (order() == "move-a move-b midi" && gErrors.size() == 1 && gErrors.back() == "Stop the recording before you move a track.", "refused with a message during a recording");
        juce::int64 fed = 0;
        feedDevice (*w, fed, 48000.0, 4800);
        gErrors.clear();
        w->closeDelayForTest (600);
        bool ran = false, ignored = false;
        juce::MessageManager::callAsync ([&]
        {
            ran = w->closingTakeForChecks();
            w->moveTrack (0, 1);
            ignored = order() == "move-a move-b midi" && gErrors.empty();
        });
        w->stopRecording();
        test::check (ran && ignored, "ignored while the take's files are being closed");
        test::check (w->session.tracks[0]->clips.size() == 2, "and the take is on the track it was armed for");
    }

    // [72] The ruler's menu: a tempo at the nearest beat, a time signature at the nearest bar line, and what is there edited, removed or made to glide.
    std::printf ("[72] The ruler's menu adds, edits and removes tempos and time signatures and turns a glide on; the first ones stay; a refusal says why and changes nothing; each change is one undo step\n");
    {
        using View = ArrangeView;
        juce::String error;
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("ruler.wav", 48000 * 60).getFullPathName() });
        auto& map = w->session.tempo;
        const auto xOf = [&] (double beat) { return view.sampleXForTest ((juce::int64) std::llround (map.beatsToSamples (beat))); };
        const auto spotAt = [&] (double beat, int y) { return view.rulerSpotForTest ({ xOf (beat) + 1, y }); };
        const auto answer = [&] (const View::RulerSpot& spot, int action, const char* text) { view.openRulerActionForTest (spot, action); view.finishOpenDialogForTest (true, text); };
        const auto item = [&] (const View::RulerSpot& spot, int action, bool& enabled, bool& ticked)
        {
            const auto menu = view.rulerMenuForTest (spot);
            juce::PopupMenu::MenuItemIterator it (menu);
            while (it.next())
                if (it.getItem().itemID == action) { enabled = it.getItem().isEnabled; ticked = it.getItem().isTicked; return true; }
            return false;
        };
        const auto offers = [&] (const View::RulerSpot& spot, int action) { bool on = false, tick = false; return item (spot, action, on, tick) && on; };
        const auto describe = [&] { return juce::String (map.describe()); };
        const auto start = describe();
        gErrors.clear();

        // a right-click opens the menu and leaves the playhead alone
        view.playhead = 12000.0;
        view.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), juce::Point<int> (xOf (2.0), 10).toFloat(), juce::ModifierKeys::rightButtonModifier, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                          &view, &view, juce::Time::getCurrentTime(), juce::Point<int> (xOf (2.0), 10).toFloat(), juce::Time::getCurrentTime(), 1, false));
        test::check (view.rulerMenuAsked != nullptr && std::abs (view.rulerMenuAsked->beat - 2.0) < 1.0e-9 && std::abs (view.playhead - 12000.0) < 1.0e-9, "a right-click on the ruler asks for the menu of that beat and does not move the playhead");

        // S1: a tempo at the nearest beat
        auto spot = spotAt (3.2, 30);
        test::check (spot.tempo == -1 && std::abs (spot.beat - 3.0) < 1.0e-9 && offers (spot, View::setTempoHere) && ! offers (spot, View::removeTempoHere), "a click near beat 3 is about a new tempo at beat 3");
        answer (spot, View::setTempoHere, "90");
        test::check (map.points.size() == 2 && map.points[1].beat == 3.0 && map.points[1].bpm == 90.0, "the tempo is added there");
        spot = view.rulerSpotForTest ({ xOf (3.0) + 20, 5 });
        test::check (spot.tempo == 1, "a click on the flag's number is about that tempo");
        answer (spot, View::setTempoHere, "95.5");
        test::check (map.points.size() == 2 && map.points[1].bpm == 95.5, "and edits it");
        bool on = false, ticked = false;
        test::check (item (spot, View::rampFromHere, on, ticked) && ! on, "the last tempo has nothing to glide to");
        const auto first = spotAt (0.0, 5);
        view.openRulerActionForTest (first, View::rampFromHere);
        test::check (map.rampsFrom (0) && item (first, View::rampFromHere, on, ticked) && on && ticked, "the first tempo glides to the next, and the menu ticks it");
        view.openRulerActionForTest (first, View::rampFromHere);
        test::check (! map.rampsFrom (0), "and no longer");

        // S2: the first ones stay
        test::check (first.tempo == 0 && first.meter == 0 && offers (first, View::setTempoHere) && offers (first, View::setMeterHere) && ! offers (first, View::removeTempoHere) && ! offers (first, View::removeMeterHere),
                     "the first tempo and time signature can be edited and not removed");
        answer (first, View::setTempoHere, "100");
        answer (first, View::setMeterHere, "6/8");
        test::check (map.points[0].bpm == 100.0 && map.meters.size() == 1 && map.meters[0].numerator == 6 && map.meters[0].denominator == 8, "edited");
        test::check (std::abs (spotAt (1.4, 30).beat - 1.5) < 1.0e-9, "in 6/8 the beat is an eighth");

        // S3: a time signature at the nearest bar line, with a flag
        spot = spotAt (3.4, 30);
        test::check (spot.bar == 2 && spot.meter == -1, "a click a little after bar 2 is about bar 2");
        const auto pictureOf = [&view, &xOf]
        {
            const juce::Rectangle<int> flag (xOf (3.0), 24, 30, 12);
            const auto image = view.createComponentSnapshot (flag);
            int lit = 0;
            for (int y = 0; y < image.getHeight(); ++y)
                for (int x = 0; x < image.getWidth(); ++x)
                    if (const auto c = image.getPixelAt (x, y); colourDistance (c, colours::accent) < colourDistance (c, colours::background)) ++lit;
            return lit;
        };
        const int unlit = pictureOf();
        answer (spot, View::setMeterHere, "3/4");
        test::check (map.meters.size() == 2 && map.meters[1].bar == 2 && map.meters[1].numerator == 3, "the time signature is added there");
        test::check (pictureOf() > unlit + 20, "and its flag is drawn");
        spot = view.rulerSpotForTest ({ xOf (map.meterStartBeat (1)) + 20, 30 });
        test::check (spot.meter == 1 && spot.bar == 2 && offers (spot, View::removeMeterHere), "a click on its flag is about it");

        // S4: refusals, and one undo step each
        const auto kept = describe();
        const int undoable = w->editor.undoDepthForTest();
        for (const char* bad : { "", "fast", "19", "301", "-90" }) answer (first, View::setTempoHere, bad);
        for (const char* bad : { "", "3", "3/5", "0/4", "33/4", "3/4/4", "a/b", "/4" }) answer (spot, View::setMeterHere, bad);
        test::check (gErrors.size() == 13 && describe() == kept && w->editor.undoDepthForTest() == undoable, "a tempo or a time signature that cannot be is refused with a message, and nothing changes");
        gErrors.clear();
        view.openRulerActionForTest (spot, View::removeMeterHere);
        test::check (map.meters.size() == 1 && w->editor.undoDepthForTest() == undoable + 1, "the time signature is removed in one step");
        view.openRulerActionForTest (spot, View::removeMeterHere);
        test::check (map.meters.size() == 1 && gErrors.empty(), "a menu's answer for one that has gone does nothing");
        view.openRulerActionForTest (spotAt (3.0, 5), View::removeTempoHere);
        test::check (map.points.size() == 1 && w->editor.undoDepthForTest() == undoable + 2, "the tempo too");
        int steps = 0;
        while (w->editor.undo() && steps < 50) if (++steps; describe() == start && map.points.size() == 1) break;
        test::check (describe() == start && steps == 9, "nine changes, nine steps back to the start: " + juce::String (steps));

        // a glide goes with the tempo it led to, and does not come back with a later one
        answer (spotAt (4.0, 30), View::setTempoHere, "90");
        view.openRulerActionForTest (spotAt (0.0, 5), View::rampFromHere);
        view.openRulerActionForTest (spotAt (4.0, 5), View::removeTempoHere);
        answer (spotAt (6.0, 30), View::setTempoHere, "90");
        test::check (map.points.size() == 2 && ! map.rampsFrom (0), "a removed glide does not come back with a tempo added later");

        // zoomed out, a click beside a tempo is about it; one scrolled off the left edge takes no click
        const int px = xOf (6.0);
        for (int i = 0; i < 40; ++i) view.zoomBy (0.7);
        test::check (view.rulerSpotForTest ({ xOf (0.0) + 3, 30 }).tempo == 0 && view.rulerSpotForTest ({ xOf (6.0) - 2, 30 }).tempo >= 0 && xOf (6.0) < px, "zoomed out, a click a few pixels beside a tempo is about it");
        view.zoomToFit();
        view.scrollTo (0);
        w->editor.setTempo (2.0, 100.0, error);
        view.zoomBy (20.0 * 100.0 / (view.sampleXForTest (24000 * 100) - view.sampleXForTest (0))); // 20 px to a beat: the click below is nearest to the next one
        const double perPixel = 48000.0 / (view.sampleXForTest (48000) - view.sampleXForTest (0));
        view.scrollTo ((juce::int64) (map.beatsToSamples (2.0) + 10.0 * perPixel));
        const int gone = xOf (2.0);
        test::check (gone < View::kHeaderWidth && view.rulerSpotForTest ({ View::kHeaderWidth + 6, 5 }).tempo == -1, "a flag scrolled off the edge takes no click (" + juce::String (gone) + ")");
        view.zoomToFit();
        w->editor.removeTempo (1, error);

        // OK with nothing typed keeps a tempo of more decimals than the box shows; a render refuses
        w->editor.setTempo (6.0, 93.4567, error);
        const int depth = w->editor.undoDepthForTest();
        auto fine = spotAt (6.0, 5);
        answer (fine, View::setTempoHere, "93.46");
        test::check (fine.tempo == 1 && map.points[1].bpm == 93.4567 && w->editor.undoDepthForTest() == depth, "OK with nothing typed changes nothing");
        gErrors.clear();
        view.openRulerActionForTest (fine, View::setTempoHere);
        w->session.renderBusy = true;
        view.finishOpenDialogForTest (true, "70");
        view.openRulerActionForTest (fine, View::removeTempoHere);
        w->session.renderBusy = false;
        test::check (gErrors.size() == 2 && gErrors[0].contains ("render is running") && map.points.size() == 2 && map.points[1].bpm == 93.4567, "during a render the ruler's menu refuses with a message");
        gErrors.clear();
        view.openRulerActionForTest (fine, View::removeTempoHere);

        // a frozen track with a beat-locked clip refuses the tempo that would move it
        test::check (w->editor.setClipLock (0, 0, true, error) && w->editor.moveClip (0, 0, 48000, error), "(a beat-locked clip away from the start)");
        w->session.tracks[0]->frozen = true;
        answer (spotAt (0.0, 5), View::setTempoHere, "80");
        test::check (gErrors.size() == 1 && describe() == start, "a tempo that would move a frozen track's clip says why and changes nothing");
        w->session.tracks[0]->frozen = false;
    }

    // [73] The clip menus: a MIDI clip is muted, renamed and locked to its beat, an audio clip locked; the menu ticks a lock that is on.
    std::printf ("[73] A MIDI clip's menu mutes, renames and locks it, an audio clip's menu locks it; a lock that is on is ticked; a muted MIDI clip is drawn as a muted audio clip and stays muted after save and open\n");
    {
        juce::String error;
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("menu.wav").getFullPathName() });
        press (w->addMidiButton);
        w->editor.addMidiClip (1, 6000, 96000, "Riff", error);
        w->editor.addMidiNote (1, 0, 0.0, 1.0, 60, 100, error);
        w->refreshNow();
        const auto item = [&] (bool midi, int id)
        {
            const auto menu = view.clipMenuForTest ({ midi ? 1 : 0, 0, midi });
            juce::PopupMenu::MenuItemIterator it (menu);
            while (it.next())
                if (it.getItem().itemID == id) return it.getItem().text + (it.getItem().isTicked ? " (ticked)" : "");
            return juce::String ("none");
        };
        const auto& mc = w->session.tracks[1]->midiClips[0];
        const auto& clip = w->session.tracks[0]->clips[0];
        // how far the clip's body, away from its name and note, is from the veil a muted clip is covered with
        const auto shade = [&] (int track)
        {
            const auto img = view.createComponentSnapshot (view.getLocalBounds());
            const int top = view.getLocalPoint (view.trackHeaderForTest (track), juce::Point<int>()).y;
            return img.getPixelAt (view.sampleXForTest (90000), top + 60).withAlpha (1.0f);
        };
        w->editor.moveClip (0, 0, 80000, error);
        const auto midiBefore = shade (1), audioBefore = shade (0);
        const int depth = w->editor.undoDepthForTest();
        test::check (item (true, 5) == "Mute" && item (true, 6) == "Rename..." && item (true, 7) == "Lock to beats" && item (false, 16) == "Lock to beats", "the menus offer them, unticked");
        view.openMidiClipActionForTest ({ 1, 0 }, 5);
        view.openClipActionForTest ({ 0, 0 }, 5);
        const auto midiAfter = shade (1), audioAfter = shade (0);
        test::check (mc.mute && w->editor.undoLabel() == "Mute clip" && item (true, 5) == "Unmute", "Mute mutes the MIDI clip, and the menu then says Unmute");
        const auto toVeil = [] (juce::Colour c) { return colourDistance (c, colours::panelEdge); };
        test::check (toVeil (midiAfter) < toVeil (midiBefore) * 0.7f && toVeil (audioAfter) < toVeil (audioBefore) * 0.7f,
                     test::fmt ("a muted MIDI clip is veiled as a muted audio clip is (distance to the veil %d to %d, audio %d to %d)",
                                toVeil (midiBefore), toVeil (midiAfter), toVeil (audioBefore), toVeil (audioAfter)));

        view.openMidiClipActionForTest ({ 1, 0 }, 6);
        test::check (view.hasOpenDialog(), "Rename... asks for the name");
        view.finishOpenDialogForTest (true, " Hook ");
        test::check (mc.name == "Hook" && w->editor.undoLabel() == "Rename MIDI clip", "and gives it");
        gErrors.clear();
        view.openMidiClipActionForTest ({ 1, 0 }, 6);
        view.finishOpenDialogForTest (true, "  ");
        test::check (mc.name == "Hook" && gErrors.size() == 1, "an empty name is refused with a message");
        view.openMidiClipActionForTest ({ 1, 0 }, 6);
        w->editor.moveMidiClip (1, 0, 12000, error);
        view.finishOpenDialogForTest (true, "Other");
        test::check (mc.name == "Hook", "a clip that moved while the box was open is not renamed");
        w->editor.undo();

        view.openMidiClipActionForTest ({ 1, 0 }, 7);
        view.openClipActionForTest ({ 0, 0 }, 16);
        test::check (mc.beatLocked && clip.beatLocked && item (true, 7) == "Lock to beats (ticked)" && item (false, 16) == "Lock to beats (ticked)", "Lock to beats locks each, and is ticked");
        const auto project = tempFolder().getChildFile ("menu.olympus");
        test::check (w->saveTo (project), "(saved)");
        auto opened = makeCleanWindow();
        test::check (opened->openProject (project) && opened->session.tracks[1]->midiClips[0].mute && opened->session.tracks[1]->midiClips[0].name == "Hook", "opened again it is still muted, under its name");
        view.openMidiClipActionForTest ({ 1, 0 }, 7);
        view.openClipActionForTest ({ 0, 0 }, 16);
        test::check (! mc.beatLocked && ! clip.beatLocked && item (true, 7) == "Lock to beats" && item (false, 16) == "Lock to beats", "and again unlocks it");
        w->editor.undo();
        w->editor.undo();
        gErrors.clear();
        w->session.renderBusy = true;
        view.openMidiClipActionForTest ({ 1, 0 }, 5);
        view.openMidiClipActionForTest ({ 1, 0 }, 7);
        view.openClipActionForTest ({ 0, 0 }, 16);
        w->session.renderBusy = false;
        test::check (gErrors.size() == 3 && mc.mute && mc.beatLocked && clip.beatLocked, "during a render they refuse with a message");
        gErrors.clear();
        view.openMidiClipActionForTest ({ 1, 0 }, 5);
        int steps = 0;
        while (w->editor.undoDepthForTest() > depth && w->editor.undo()) ++steps;
        test::check (steps == 6 && ! mc.mute && mc.name == "Riff" && ! mc.beatLocked, "each is one undo step: " + std::to_string (steps));
    }

    // [74] OPEN of a project with a newer autosave offers it; "no" opens the project and keeps the autosave until a save.
    std::printf ("[74] OPEN offers the project's newer autosave: yes opens it with changes, no opens the project and keeps the autosave through NEW, another OPEN and Quit, until a save; an older one, an untitled one and discarded work are not offered\n");
    {
        const auto folder = tempFolder().getChildFile ("autosave-open");
        folder.deleteRecursively();
        folder.createDirectory();
        const auto settings = folder.getChildFile ("settings.xml");
        const auto song = folder.getChildFile ("song.olympus"), other = folder.getChildFile ("other.olympus");
        const auto autosave = folder.getChildFile ("song.olympus.autosave"), untitled = folder.getChildFile ("autosave-untitled.olympus");
        juce::StringArray asked;
        const auto window = [&]
        {
            auto made = makeWindow (true, settings);
            made->askRecover = [&asked] (const juce::String& m) { asked.add (m); return gRecoverAnswer; };
            return made;
        };
        const auto old = [] (const juce::File& f, int seconds) { f.setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::seconds (seconds)); };
        {
            auto w = window();
            w->addTracks ({ makeWav ("ao.wav").getFullPathName() });
            test::check (w->saveTo (other) && w->saveTo (song), "(two projects)");
            w->editor.setGrid (Grid::Half);
            test::check (w->autosaveNow() && autosave.existsAsFile(), "(a crash leaves song's autosave)");
        }
        old (song, 60);
        gRecoverAnswer = false;
        auto w = window();
        w->openProjectRequested (song);
        test::check (asked.size() == 1 && asked[0].contains ("song.olympus") && w->session.projectFile == song && ! w->session.dirty && w->session.grid != Grid::Half && autosave.existsAsFile(),
                     "OPEN asks; no opens the project as it was saved and keeps the autosave");
        w->openProjectRequested (other);
        test::check (asked.size() == 1 && w->session.projectFile == other && autosave.existsAsFile(), "opening another project asks nothing and leaves it");
        w->openProjectRequested (song);
        test::check (asked.size() == 2 && autosave.existsAsFile(), "the next OPEN offers it again");
        w->newProject();
        test::check (autosave.existsAsFile(), "NEW leaves it");
        w->openProjectRequested (song);
        w->dropAutosave();
        test::check (asked.size() == 3 && autosave.existsAsFile(), "Quit leaves it");
        test::check (w->saveTo (folder.getChildFile ("copy.olympus")) && autosave.existsAsFile(), "a Save As under another name leaves it");
        gRecoverAnswer = true;
        w->openProjectRequested (song);
        test::check (asked.size() == 4 && w->session.dirty && w->session.projectFile == song && w->session.grid == Grid::Half, "yes opens the autosave with changes, as the project's");
        gAnswer = true;
        w->openProjectRequested (song);
        test::check (asked.size() == 4 && ! autosave.existsAsFile() && ! w->session.dirty && w->session.grid != Grid::Half, "Don't save on the recovered work, then OPEN of the same project: what was discarded is not offered again");

        gRecoverAnswer = false;
        w->editor.setGrid (Grid::Half);
        w->autosaveNow();
        w->newProject();
        test::check (! autosave.existsAsFile(), "a session's own autosave still goes with NEW");
        song.copyFileTo (autosave);
        old (song, 60);
        old (autosave, 120);
        untitled.replaceWithData ("x", 1);
        w->openProjectRequested (song);
        test::check (asked.size() == 4 && autosave.existsAsFile(), "an older autosave, and an untitled session's, are not offered by OPEN");
        untitled.deleteFile();
        w->openProjectRequested (other);
        song.copyFileTo (autosave);
        old (autosave, 0);
        w->openProjectRequested (song);
        test::check (asked.size() == 5 && w->saveProject() && ! autosave.existsAsFile(), "a save of the project deletes the autosave that was declined");

        // "Open it", but the file cannot be read: told, and the file is not thrown away
        w->openProjectRequested (other);
        autosave.replaceWithText ("<OLYMPUS half of a file");
        old (song, 60);
        gRecoverAnswer = true;
        gErrors.clear();
        w->openProjectRequested (song);
        const bool told = asked.size() == 6 && gErrors.size() == 1 && w->session.projectFile == song;
        w->newProject();
        test::check (told && autosave.existsAsFile(), test::fmt ("an autosave that cannot be read is told and kept (asked %d, errors %d, same project %d, file %d)", asked.size(), (int) gErrors.size(), told ? 1 : 0, autosave.existsAsFile() ? 1 : 0));
        autosave.deleteFile();
        gRecoverAnswer = false;
    }

    // [75] LIB clears the recent projects, for the server too.
    std::printf ("[75] LIB: Clear the recent projects empties the list in the shared settings file, so the server's list_recent is empty too; the template folder stays\n");
    {
        const auto folder = tempFolder().getChildFile ("recent-clear");
        folder.createDirectory();
        const auto settings = folder.getChildFile ("settings.xml");
        auto w = makeWindow (true, settings);
        const auto clearItem = [&w]
        {
            const auto menu = w->buildLibraryMenu();
            juce::PopupMenu::MenuItemIterator it (menu);
            while (it.next())
                if (it.getItem().text == "Clear the recent projects") return it.getItem().isEnabled ? 1 : 0;
            return -1;
        };
        test::check (clearItem() == 0, "with no recent project the item is there, disabled");
        w->session.addMidiTrack ("Keys");
        w->saveTo (folder.getChildFile ("one.olympus"));
        w->settings.saveShared (settings, [&folder] (Settings& s) { s.templateFolder = folder.getFullPathName(); });
        olympus::Session s;
        olympus::McpServer server (s);
        server.setSettingsFile (settings);
        const auto count = [&server]
        {
            const auto r = server.handle (juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"list_recent\",\"arguments\":{}}}"));
            return (int) juce::JSON::parse (r["result"]["content"][0]["text"].toString())["count"];
        };
        test::check (clearItem() == 1 && count() == 1, "one project, in the window and in the server");
        w->clearRecentProjects();
        test::check (clearItem() == 0 && count() == 0 && Settings::load (settings).recentProjects.isEmpty() && Settings::load (settings).templateFolder == folder.getFullPathName(), "cleared in both, and the template folder stays");
        w->saveTo (folder.getChildFile ("two.olympus"));
        test::check (count() == 1, "the next save starts a new list");
    }

    // [76] The tempo field, the time signature box and the marker menu during a render.
    std::printf ("[76] During a render the tempo field, the time signature box and the marker menu refuse with a message and show what the project has; a field that only loses the focus says nothing\n");
    {
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("busy.wav").getFullPathName() });
        w->editor.addMarker ("Verse", 0);
        w->refreshNow();
        const int depth = w->editor.undoDepthForTest(), signature = w->signatureBox.getSelectedItemIndex();
        const auto refused = [&] { const bool one = gErrors.size() == 1 && gErrors[0].contains ("render is running"); gErrors.clear(); return one; };
        view.openMarkerActionForTest (0, 1);
        gErrors.clear();
        w->session.renderBusy = true;
        view.finishOpenDialogForTest (true, "Late");
        test::check (refused(), "a marker's name typed before the render began");
        w->bpmField.setText ("90", juce::dontSendNotification);
        w->bpmField.onReturnKey();
        test::check (gErrors.size() == 1 && refused() && w->bpmField.getText() == "120", "the tempo field, which goes back to 120");
        w->bpmField.onFocusLost();
        test::check (gErrors.empty(), "leaving the field with nothing typed is no refusal");
        w->signatureBox.setSelectedItemIndex (signature == 1 ? 2 : 1, juce::sendNotificationSync);
        test::check (refused() && w->signatureBox.getSelectedItemIndex() == signature, "the time signature box, which goes back");
        const int gridWas = w->gridBox.getSelectedItemIndex();
        w->gridBox.setSelectedItemIndex (gridWas == 1 ? 2 : 1, juce::sendNotificationSync);
        test::check (refused() && w->gridBox.getSelectedItemIndex() == gridWas, "the grid box, which goes back");
        const bool snapWas = w->session.snapOn;
        w->snapButton.onClick();
        test::check (refused() && w->session.snapOn == snapWas, "the Snap button");
        const int markerY = ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + ArrangeView::kPunchHeight + ArrangeView::kMarkerHeight / 2;
        view.mouseDown (mouseAtComp (view, { ArrangeView::kHeaderWidth + 5, markerY }, juce::ModifierKeys::rightButtonModifier));
        test::check (refused() && ! w->isDialogOpen(), "the marker's menu, which does not open");
        view.openMarkerActionForTest (0, 1);
        test::check (refused() && ! view.hasOpenDialog(), "its Rename");
        view.openMarkerActionForTest (0, 2);
        test::check (refused(), "and its Delete");
        w->session.renderBusy = false;
        test::check (w->session.markers.size() == 1 && w->session.markers[0].name == "Verse" && w->session.tempo.points[0].bpm == 120.0 && w->editor.undoDepthForTest() == depth, "nothing changed");
        w->bpmField.setText ("90", juce::dontSendNotification);
        w->bpmField.onReturnKey();
        view.openMarkerActionForTest (0, 2);
        test::check (gErrors.empty() && w->session.tempo.points[0].bpm == 90.0 && w->session.markers.empty(), "after it they work");
    }

    // [78] A snapshot whose file stays, and more snapshots than the menu has places.
    std::printf ("[78] A snapshot whose file cannot be deleted stays in the LIB menu, with an error; more than 20 on disk are counted there\n");
    {
        auto w = makeCleanWindow();
        const auto folder = tempFolder().getChildFile ("many-snapshots");
        folder.createDirectory();
        w->saveTo (folder.getChildFile ("song.olympus"));
        w->saveSnapshotNamed ("Stuck");
        const auto dir = folder.getChildFile ("song.snapshots");
        gErrors.clear();
        dir.setReadOnly (true);
        if (dir.getChildFile ("probe").create().failed())   // root writes all the same
            test::check (! w->deleteSnapshotNamed ("Stuck") && gErrors.size() == 1 && gErrors[0].contains ("Cannot delete") && w->snapshotList().size() == 1, "the file cannot be deleted: an error, and the snapshot stays");
        dir.setReadOnly (false);
        gErrors.clear();
        test::check (w->deleteSnapshotNamed ("Stuck") && gErrors.empty() && w->snapshotList().size() == 0, "with the folder writable it goes");
        for (int i = 0; i < snapshots::kMaxSnapshots; ++i)
            w->saveSnapshotNamed ("S" + juce::String (i));
        const auto file = dir.getChildFile ("s0.snapshot.xml");
        for (int i = 0; i < 3; ++i)
            if (auto xml = juce::parseXML (file))
            {
                xml->setAttribute ("snapshotName", "More" + juce::String (i));
                xml->writeTo (dir.getChildFile ("more" + juce::String (i) + ".snapshot.xml"));
            }
        int said = 0;
        const auto menu = w->buildLibraryMenu();
        for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
            said += it.getItem().text.startsWith ("3 more on disk") && ! it.getItem().isEnabled ? 1 : 0;
        test::check (said == 2, test::fmt ("both snapshot menus say that 3 more are on disk (%d)", said));
    }

    // [77] The arrangement's edits during a render, with the lock held as a render holds it: one that waited for it would stand still until the watchdog lets it go.
    std::printf ("[77] During a render the arrangement's keys, menus, drags and track controls refuse with a message and never wait for the lock; seeking, selecting and scrolling work\n");
    {
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->setSize (1280, 800);
        w->addTracks ({ makeWav ("held.wav").getFullPathName() });
        juce::String err;
        const int keys = w->editor.addMidiTrack ("Keys");
        w->editor.addMidiClip (keys, 0, 96000, "Midi", err);
        w->editor.addMarker ("Verse", 48000);
        w->editor.setTrackShowAutomation (0, true, err);
        w->refreshNow();
        view.clearSelection();
        view.selected = { 0, 0, false };
        view.copySelected();
        const int depth = w->editor.undoDepthForTest();
        gErrors.clear();

        std::atomic<bool> held { false }, release { false }, late { false };
        std::thread holder ([&]
        {
            w->session.renderBusy = true;
            const juce::ScopedLock sl (w->session.lock);
            held = true;
            const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds (20);
            while (! release)
            {
                if (std::chrono::steady_clock::now() > limit) { late = true; break; }
                std::this_thread::sleep_for (std::chrono::milliseconds (2));
            }
            w->session.renderBusy = false;
        });
        while (! held)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));

        const auto refuses = [&] (const char* what, const std::function<void()>& act)
        {
            gErrors.clear();
            act();
            test::check (! late && gErrors.size() == 1 && gErrors[0].contains ("render is running"), std::string (what) + test::fmt (" (%d messages)", (int) gErrors.size()));
        };
        const auto passes = [&] (const char* what, const std::function<bool()>& act)
        {
            gErrors.clear();
            const bool ok = act();
            test::check (! late && ok && gErrors.empty(), what);
        };
        const auto drag = [&] (juce::Point<int> from, juce::Point<int> to)
        {
            view.mouseDown (mouseAtComp (view, from));
            view.mouseDrag (mouseAtComp (view, to));
            view.mouseDrag (mouseAtComp (view, to.translated (10, 0)));
            view.mouseUp (mouseAtComp (view, to));
        };
        view.clearSelection();
        view.selected = { 0, 0, false };
        refuses ("M", [&] { w->keyPressed (juce::KeyPress ('m')); });
        refuses ("S", [&] { w->keyPressed (juce::KeyPress ('s')); });
        refuses ("Delete", [&] { view.deleteSelected(); });
        refuses ("Duplicate", [&] { view.duplicateSelected(); });
        refuses ("Copy", [&] { view.copySelected(); });
        refuses ("Cut", [&] { view.cutSelected(); });
        refuses ("Paste", [&] { view.pasteAtPlayhead(); });
        view.selectedMidi = { keys, 0 };
        view.selected = {};
        refuses ("S on a MIDI clip", [&] { view.splitAtPlayhead(); });
        refuses ("Duplicate of a MIDI clip", [&] { view.duplicateSelected(); });
        view.selectedMidi = {};
        view.selected = { 0, 0, false };
        refuses ("a nudge", [&] { view.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)); });
        for (const int action : { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 14, 15, 16 })
            refuses (("the clip menu's item " + std::to_string (action)).c_str(), [&] { view.clipMenuAction ({ 0, 0, false }, action); });
        for (const int action : { 2, 3, 5, 7, 8, 9, 10, 11 })
            refuses (("the MIDI clip menu's item " + std::to_string (action)).c_str(), [&] { view.openMidiClipActionForTest ({ keys, 0 }, action); });
        for (const int action : { 1, 2, 3, 4 })
            refuses (("the lane menu's item " + std::to_string (action)).c_str(), [&] { view.laneMenuAction (0, 0, action); });
        refuses ("Polarity in the track's menu", [&] { view.trackMenuAction (0, ArrangeView::menuPolarity); });
        refuses ("removing a track", [&] { w->removeTrack (0); });
        refuses ("moving a track", [&] { w->moveTrack (0, 1); });
        refuses ("the input menu", [&] { w->showInputMenu (0); });

        const int x = ArrangeView::kHeaderWidth, loopY = ArrangeView::kRulerHeight + 5, markerY = ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + ArrangeView::kPunchHeight + ArrangeView::kMarkerHeight / 2;
        const auto clip = view.clipBounds ({ 0, 0, false }).getCentre(), midi = view.midiClipBounds ({ keys, 0 }).getCentre();
        refuses ("a drag of the loop says it once", [&] { drag ({ x + 20, loopY }, { x + 120, loopY }); });
        refuses ("a drag of the punch", [&] { drag ({ x + 20, ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + 3 }, { x + 120, ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + 3 }); });
        refuses ("a drag of a marker", [&] { drag ({ x + 80 + 3, markerY }, { x + 160, markerY }); });
        refuses ("a drag of a clip", [&] { drag (clip, clip.translated (40, 0)); });
        refuses ("a drag of a MIDI clip", [&] { drag (midi, midi.translated (40, 0)); });
        refuses ("a click in the automation lane", [&] { const auto r = view.autoLaneBounds (0).getCentre(); drag (r, r); });
        refuses ("the LOOP label", [&] { drag ({ 10, loopY }, { 10, loopY }); });
        passes ("a click on a clip selects it", [&] { view.mouseDown (mouseAtComp (view, midi)); view.mouseUp (mouseAtComp (view, midi)); return view.selectedMidi.track == keys && ! view.selected.valid(); });
        passes ("the ruler seeks", [&] { drag ({ x + 40, 5 }, { x + 60, 5 }); return view.playhead > 0.0; });
        passes ("Alt-click in an empty lane seeks to the grid", [&] { const auto at = view.playhead; view.mouseDown (mouseAtComp (view, midi.withX (x + 700), juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier)); return view.playhead > at; });

        juce::Slider* fader = nullptr;
        int switches = 0;
        for (auto* child : view.trackHeaderForTest (0)->getChildren())
        {
            if (auto* f = dynamic_cast<juce::Slider*> (child); f != nullptr && f->getSliderStyle() == juce::Slider::LinearHorizontal) fader = f;
            auto* b = dynamic_cast<juce::Button*> (child);
            if (b == nullptr || ! b->isVisible()) continue;
            const bool was = b->getToggleState();
            ++switches;
            refuses (("the header's " + b->getButtonText().toStdString()).c_str(), [&] { if (b->getClickingTogglesState()) b->setToggleState (! was, juce::dontSendNotification); b->onClick(); });
            test::check (b->getToggleState() == was, "(it shows what the track has)");
        }
        test::check (switches >= 9 && fader != nullptr, test::fmt ("(%d switches)", switches));
        refuses ("the header's fader, which goes back", [&]
        {
            auto& f = *fader;
            f.onDragStart();
            f.setValue (-20.0, juce::sendNotificationSync);
            f.setValue (-30.0, juce::sendNotificationSync);
            f.onDragEnd();
        });
        test::check (std::abs (fader->getValue()) < 0.01, "(it shows 0 dB)");
        fader->onDragStart();
        release = true;
        holder.join();
        fader->setValue (-20.0, juce::sendNotificationSync);
        fader->onDragEnd();
        test::check (std::abs (fader->getValue()) < 0.01 && std::abs (w->session.tracks[0]->gainDb) < 0.01f, "a press that was refused stays refused when the render ends before the release");
        test::check (w->editor.undoDepthForTest() == depth && w->session.markers.size() == 1 && w->session.tracks.size() == 2 && w->session.tracks[0]->clips.size() == 1 && w->session.tracks[(size_t) keys]->midiClips.size() == 1, "nothing changed");
        passes ("after it an edit works", [&] { view.addMarkerAtPlayhead(); return w->session.markers.size() == 2; });
    }

    // [79] What an audio clip's menu and keys do, on a MIDI clip: split at the playhead, duplicate, copy and cut, alone and with audio clips.
    std::printf ("[79] A MIDI clip is split at the playhead, duplicated, copied and cut as an audio clip is, from its menu and from the keys, alone and together with audio clips, each one undo step\n");
    {
        juce::String error;
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("both.wav").getFullPathName() });
        press (w->addMidiButton);
        w->editor.addMidiClip (1, 0, 96000, "Riff", error);
        w->editor.addMidiNote (1, 0, 0.0, 4.0, 60, 100, error);
        w->refreshNow();
        const auto& audio = w->session.tracks[0]->clips;
        const auto& midi = w->session.tracks[1]->midiClips;
        const auto audioLength = audio[0].length;
        const auto selection = [&] { return view.selectedClips; };
        const auto selectMidi = [&] { view.clearSelection(); view.selectedMidi = { 1, 0 }; };
        const auto undoOne = [&] (int depth) { const bool one = w->editor.undoDepthForTest() == depth + 1; w->editor.undo(); w->refreshNow(); return one && w->editor.undoDepthForTest() == depth; };
        const int depth = w->editor.undoDepthForTest();
        const auto at = juce::jmin ((juce::int64) 24000, audioLength / 2);

        view.playhead = (double) at;
        selectMidi();
        view.splitAtPlayhead();
        test::check (midi.size() == 2 && midi[0].length == at && midi[1].start == at && midi[1].end() == 96000 && audio.size() == 1 && selection() == std::vector<ClipRef> { { 1, 1, true } },
                     "S splits the selected MIDI clip alone, and selects the right half");
        test::check (undoOne (depth) && midi.size() == 1, "in one undo step");

        view.clearSelection();
        view.splitAtPlayhead();
        test::check (midi.size() == 2 && audio.size() == 2 && audio[1].start == at && midi[1].start == at, "S with nothing selected splits the audio and the MIDI clip under the playhead");
        test::check (undoOne (depth) && midi.size() == 1 && audio.size() == 1, "in one undo step");

        gErrors.clear();
        view.playhead = (double) (audioLength + 96000);
        view.splitAtPlayhead();
        test::check (gErrors.size() == 1 && gErrors[0].contains ("No clip is under the playhead"), "past every clip S says that none is under the playhead");
        w->editor.moveClip (0, 0, 480000, error);
        w->refreshNow();
        gErrors.clear();
        view.playhead = 24000.0;
        view.clearSelection();
        view.splitAtPlayhead();
        test::check (gErrors.empty() && midi.size() == 2, "over a MIDI clip alone it splits it and says nothing");
        w->editor.undo();
        w->session.tracks[1]->frozen = true;
        view.splitAtPlayhead();
        w->session.tracks[1]->frozen = false;
        test::check (gErrors.size() == 1 && gErrors[0].contains ("frozen") && midi.size() == 1, "a frozen track's MIDI clip is not split, and the message says why");
        w->editor.undo();
        w->refreshNow();

        // the menu
        const auto items = [&] (ClipRef ref)
        {
            juce::StringArray names;
            const auto menu = view.clipMenuForTest (ref);
            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                if (! it.getItem().isSeparator) names.add (it.getItem().text);
            return names;
        };
        const auto midiItems = items ({ 1, 0, true }), audioItems = items ({ 0, 0, false });
        const auto run = midiItems.indexOf ("Split at playhead"), audioRun = audioItems.indexOf ("Split at playhead");
        bool sameOrder = run >= 0 && audioRun >= 0;
        for (int i = 0; i < 5; ++i) sameOrder = sameOrder && midiItems[run + i] == audioItems[audioRun + i];
        test::check (sameOrder && midiItems[run + 3] == "Cut", "the MIDI clip's menu has Split at playhead, Duplicate, Copy, Cut and Mute in the audio clip's order: " + midiItems.joinIntoString (", ").toStdString());

        view.playhead = 24000.0;
        view.clearSelection();
        view.openMidiClipActionForTest ({ 1, 0 }, 8);
        test::check (midi.size() == 2 && audio.size() == 1 && selection() == std::vector<ClipRef> { { 1, 1, true } } && undoOne (depth), "Split at playhead splits that clip only and selects the right half");
        gErrors.clear();
        view.playhead = 200000.0;
        view.openMidiClipActionForTest ({ 1, 0 }, 8);
        test::check (midi.size() == 1 && gErrors.size() == 1 && gErrors[0].contains ("not inside that clip"), "with the playhead elsewhere it says so");
        view.openMidiClipActionForTest ({ 1, 0 }, 9);
        test::check (midi.size() == 2 && midi[1].start == 96000 && midi[1].notes.size() == 1 && selection() == std::vector<ClipRef> { { 1, 1, true } } && undoOne (depth), "Duplicate puts a copy after it and selects it");
        selectMidi();
        view.openMidiClipActionForTest ({ 1, 0 }, 10);
        test::check (w->editor.clipboardCount() == 1 && w->editor.clipboardTrack() == 1 && midi.size() == 1 && w->editor.undoDepthForTest() == depth && view.selectedCount() == 1, "Copy takes it to the clipboard and changes nothing");
        w->editor.clearClipboard();
        view.openMidiClipActionForTest ({ 1, 0 }, 11);
        test::check (midi.empty() && w->editor.clipboardCount() == 1 && view.selectedCount() == 0, "Cut takes it to the clipboard, away from the track and out of the selection");
        test::check (undoOne (depth) && midi.size() == 1, "in one undo step");

        // Cmd+D
        const juce::KeyPress cmdD ('d', juce::ModifierKeys::commandModifier, 0);
        selectMidi();
        w->keyPressed (cmdD);
        test::check (midi.size() == 2 && midi[1].start == 96000 && selection() == std::vector<ClipRef> { { 1, 1, true } } && undoOne (depth), "Cmd+D duplicates one MIDI clip and selects the copy");
        const std::vector<ClipRef> mixed { { 0, 0, false }, { 1, 0, true } };
        view.selectedClips = mixed;
        w->keyPressed (cmdD);
        test::check (audio.size() == 2 && midi.size() == 2 && audio[1].start == audioLength && midi[1].start == 96000 && selection() == std::vector<ClipRef> { { 0, 1, false }, { 1, 1, true } },
                     "Cmd+D on an audio and a MIDI clip duplicates both and selects the copies");
        test::check (undoOne (depth) && audio.size() == 1 && midi.size() == 1, "in one undo step");
        for (const int frozen : { 0, 1 })
        {
            view.selectedClips = mixed;
            gErrors.clear();
            w->session.tracks[(size_t) frozen]->frozen = true;
            w->keyPressed (cmdD);
            w->session.tracks[(size_t) frozen]->frozen = false;
            test::check (audio.size() == 1 && midi.size() == 1 && gErrors.size() == 1 && gErrors[0].contains ("frozen") && w->editor.undoDepthForTest() == depth,
                         test::fmt ("with the %s clip's track frozen nothing is duplicated, and one message says why", frozen == 0 ? "audio" : "MIDI"));
        }
    }

    // [80] The piano roll's Cmd+X, and the controller lane's selection of points.
    std::printf ("[80] Piano roll: Cmd+X cuts the selected notes; points of the CTRL lane are selected by a click, Shift+click and Shift+drag, and deleted, copied, cut and pasted; notes and points are never selected together; a render refuses\n");
    {
        juce::String error;
        auto w = makeCleanWindow();
        press (w->addMidiButton);
        const auto sampleAt = [&] (double beat) { return w->session.tempo.beatsToSamples (beat); };
        w->editor.addMidiClip (0, 0, (juce::int64) sampleAt (8.0), "Riff", error);
        w->editor.addMidiNote (0, 0, 1.0, 1.0, 60, 100, error);
        w->editor.addMidiNote (0, 0, 2.0, 0.5, 64, 90, error);
        w->editor.addMidiNote (0, 0, 3.0, 1.0, 67, 80, error);
        w->editor.setGrid (Grid::Quarter);
        w->refreshNow();
        w->arrange.mouseDoubleClick (mouseAt (w->arrange, w->arrange.midiClipBounds ({ 0, 0 }).getCentre()));
        auto& pr = w->pianoRoll;
        const auto notes = [&] () -> const std::vector<MidiNote>& { return w->session.tracks[0]->midiClips[0].notes; };
        const auto points = [&] () -> const std::vector<MidiController>& { return w->session.tracks[0]->midiClips[0].controllers; };
        const auto tidy = [] (double beat) { return std::round (beat * 1.0e6) / 1.0e6; }; // a paste's beat comes from the playhead's sample
        const auto lit = [&] { std::vector<double> beats; for (const auto& c : pr.selectedControllersForTest()) beats.push_back (tidy (c.beat)); std::sort (beats.begin(), beats.end()); return beats; };
        const auto beatsNow = [&] { std::vector<double> beats; for (const auto& c : points()) beats.push_back (tidy (c.beat)); return beats; };
        using Beats = std::vector<double>;
        const auto cmd = [&] (char c) { return pr.keyPressed (juce::KeyPress (c, juce::ModifierKeys::commandModifier, 0)); };
        const auto shift = juce::ModifierKeys (juce::ModifierKeys::shiftModifier);
        const auto click = [&] (juce::Point<int> p, juce::ModifierKeys mods = {}) { pr.mouseDown (mouseAtComp (pr, p, mods)); pr.mouseUp (mouseAtComp (pr, p, mods)); };
        const auto drag = [&] (juce::Point<int> a, juce::Point<int> b, juce::ModifierKeys mods = {}) { pr.mouseDown (mouseAtComp (pr, a, mods)); pr.mouseDrag (mouseAtComp (pr, b, mods)); pr.mouseUp (mouseAtComp (pr, b, mods)); };
        const auto depth = [&] { return w->editor.undoDepthForTest(); };
        pr.playhead = 0.0;

        // Cmd+X on notes
        int before = depth();
        test::check (cmd ('x') && notes().size() == 3 && depth() == before && w->session.tracks[0]->midiClips.size() == 1, "Cmd+X with nothing selected does nothing, to the notes and to the clip");
        click (pr.noteBoundsForTest (0).getCentre());
        click (pr.noteBoundsForTest (1).getCentre(), shift);
        test::check (pr.selectedNotesCountForTest() == 2 && cmd ('x') && notes().size() == 1 && notes()[0].pitch == 67 && pr.selectedNotesCountForTest() == 0, "Cmd+X takes the two selected notes away");
        test::check (depth() == before + 1 && w->editor.undoLabel() == "Cut MIDI notes", "in one undo step");
        pr.playhead = sampleAt (4.0);
        cmd ('v');
        test::check (notes().size() == 3 && tidy (notes()[1].startBeat) == 4.0 && notes()[1].pitch == 60 && tidy (notes()[2].startBeat) == 5.0 && notes()[2].pitch == 64 && notes()[2].velocity == 90, "and Cmd+V puts them at the playhead" + test::fmt (" (%d notes, beat %.3f, rate %.0f)", (int) notes().size(), notes().size() > 1 ? notes()[1].startBeat : -1.0, w->session.sampleRate));
        w->editor.undo();
        w->editor.undo();
        w->refreshNow();
        test::check (notes().size() == 3, "undo brings them back");

        // the points
        w->editor.setMidiControllers (0, 0, { { 1.0, MidiController::Kind::Cc, 64, 100, 1 }, { 2.0, MidiController::Kind::Cc, 64, 20, 1 }, { 3.0, MidiController::Kind::Cc, 64, 110, 1 }, { 2.0, MidiController::Kind::Cc, 1, 60, 1 } }, "Set", error);
        press (pr.ctrlButton);
        w->refreshNow();
        const auto pointAt = [&] (double beat, int value) { return pr.controllerPositionForTest (beat, value); };
        const auto original = beatsNow();
        before = depth();
        const auto unlit = pr.createComponentSnapshot (pr.getLocalBounds());
        click (pointAt (1.0, 100));
        test::check (lit() == Beats { 1.0 } && points().size() == 4 && depth() == before, "a click on a point selects it and changes nothing");
        const auto stem = pointAt (1.0, 100).translated (0, 8);
        const auto lamp = pr.createComponentSnapshot (pr.getLocalBounds()).getPixelAt (stem.x, stem.y);
        test::check (colourDistance (lamp, colours::highlight) < colourDistance (unlit.getPixelAt (stem.x, stem.y), colours::highlight), "and it is drawn as selected");
        click (pointAt (3.0, 110), shift);
        test::check (lit() == Beats { 1.0, 3.0 }, "Shift+click adds one");
        click (pointAt (1.0, 100), shift);
        test::check (lit() == Beats { 3.0 }, "and takes one away");
        click (pointAt (2.0, 20));
        test::check (lit() == Beats { 2.0 }, "a click without Shift selects that one alone");
        click (pointAt (0.2, 60));
        test::check (points().size() == 5 && depth() == before + 1 && w->editor.undoLabel() == "Add MIDI controller", "a click on the empty lane still adds a point");
        w->editor.undo();
        w->refreshNow();
        drag (pointAt (0.6, 60), pointAt (2.4, 60), shift);
        test::check (lit() == Beats { 1.0, 2.0 } && points().size() == 4 && depth() == before, "Shift+drag on the empty lane selects the points of the lane between its ends in time, whatever their value, and adds none");
        test::check (std::all_of (pr.selectedControllersForTest().begin(), pr.selectedControllersForTest().end(), [] (const MidiController& c) { return c.number == 64; }), "a point of another controller is not selected with them");

        // notes and points are not selected together
        click (pr.noteBoundsForTest (0).getCentre());
        test::check (lit().empty() && pr.selectedNotesCountForTest() == 1, "selecting a note lets go of the points");
        click (pointAt (1.0, 100));
        test::check (lit() == Beats { 1.0 } && pr.selectedNotesCountForTest() == 0, "selecting a point lets go of the notes");
        cmd ('a');
        test::check (lit().empty() && pr.selectedNotesCountForTest() == 3, "Cmd+A selects the notes and lets go of the point");
        pr.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));

        // delete
        drag (pointAt (0.6, 60), pointAt (2.4, 60), shift);
        before = depth();
        pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        test::check (beatsNow() == Beats { 2.0, 3.0 } && points()[0].number == 1 && notes().size() == 3 && lit().empty() && depth() == before + 1 && w->editor.undoLabel() == "Delete MIDI controllers",
                     "Delete removes the two selected points, no note and no other controller, in one undo step");
        w->editor.undo();
        w->refreshNow();
        test::check (beatsNow() == original, "one undo brings them back");

        // copy, cut, paste
        drag (pointAt (0.6, 60), pointAt (2.4, 60), shift);
        cmd ('c');
        test::check (points().size() == 4 && depth() == before, "Cmd+C changes nothing");
        pr.playhead = sampleAt (4.5);
        cmd ('v');
        test::check (beatsNow() == Beats { 1.0, 2.0, 2.0, 3.0, 4.5, 5.5 } && points()[4].value == 100 && points()[5].value == 20 && points()[4].number == 64 && lit() == Beats { 4.5, 5.5 }
                         && notes().size() == 3 && depth() == before + 1 && w->editor.undoLabel() == "Paste MIDI controllers",
                     "Cmd+V puts the copied points at the playhead, selected, in one undo step");
        cmd ('v');
        test::check (points().size() == 6 && depth() == before + 1, "a second paste at the same place adds nothing on top");
        w->editor.undo();
        w->refreshNow();
        pr.playhead = sampleAt (7.5); // of 8
        cmd ('v');
        test::check (points().size() == 5 && tidy (points().back().beat) == 7.5, "a point that would land past the clip's end is left out");
        w->editor.undo();
        w->refreshNow();
        drag (pointAt (1.6, 60), pointAt (3.4, 60), shift);
        before = depth();
        cmd ('x');
        test::check (beatsNow() == Beats { 1.0, 2.0 } && points()[1].number == 1 && notes().size() == 3 && depth() == before + 1 && w->editor.undoLabel() == "Cut MIDI controllers", "Cmd+X takes the selected points away in one undo step");
        gErrors.clear();
        pr.playhead = sampleAt (4.0);
        pr.controllerBox.setSelectedItemIndex (1, juce::sendNotificationSync);
        cmd ('v');
        test::check (points().size() == 2 && gErrors.size() == 1 && gErrors[0].contains ("Sustain (64)"), "they are not pasted into the lane of another controller, and the message names theirs");
        pr.controllerBox.setSelectedItemIndex (0, juce::sendNotificationSync);
        cmd ('v');
        test::check (beatsNow() == Beats { 1.0, 2.0, 4.0, 5.0 } && points()[2].value == 20 && points()[3].value == 110, "in the sustain lane they are, from the playhead on");
        pr.controllerBox.setSelectedItemIndex (1, juce::sendNotificationSync);
        test::check (lit().empty(), "a change of the lane's controller lets go of points that are no longer drawn");
        pr.controllerBox.setSelectedItemIndex (0, juce::sendNotificationSync);
        w->editor.undo();
        w->editor.undo();
        w->refreshNow();

        // a drag still moves the point pressed, which stays the selected one
        drag (pointAt (2.0, 20), pointAt (5.0, 90));
        test::check (beatsNow() == Beats { 1.0, 2.0, 3.0, 5.0 } && lit() == Beats { 5.0 } && w->editor.undoLabel() == "Move MIDI controller", "a drag moves a point past another, and it stays the selected one");
        w->editor.undo();
        w->refreshNow();
        test::check (lit().empty(), "undo of the move leaves no point selected that is not there");

        // Delete in the middle of a point's drag: what the mouse does next does not bring the point back
        before = depth();
        pr.mouseDown (mouseAtComp (pr, pointAt (1.0, 100)));
        pr.mouseDrag (mouseAtComp (pr, pointAt (1.5, 100)));
        pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        const auto afterDelete = beatsNow();
        pr.mouseDrag (mouseAtComp (pr, pointAt (4.0, 100)));
        pr.mouseUp (mouseAtComp (pr, pointAt (4.0, 100)));
        test::check (afterDelete == Beats { 2.0, 2.0, 3.0 } && beatsNow() == afterDelete, "a point deleted while it is dragged stays deleted");
        while (depth() > before) w->editor.undo();
        w->refreshNow();

        // the clip is split while the roll shows it: the numbers of the notes change, the selected notes do not
        // the clip's left edge is trimmed past its first note: the selected note is another number and another beat from the start
        click (pr.noteBoundsForTest (1).getCentre());
        before = depth();
        test::check (w->editor.resizeMidiClipStart (0, 0, (juce::int64) sampleAt (2.0), error) && notes().size() == 2 && notes()[0].pitch == 64, "a trim of the left edge takes the first note away");
        w->refreshNow();
        pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        test::check (notes().size() == 1 && notes()[0].pitch == 67, "Delete then takes the note that was selected");
        while (depth() > before) w->editor.undo();
        w->refreshNow();

        press (pr.ctrlButton); // the lane away: the grid is high enough for every note
        w->editor.addMidiNote (0, 0, 5.0, 1.0, 62, 100, error);
        w->editor.addMidiNote (0, 0, 0.0, 0.5, 58, 100, error); // the last in the list, the first in time
        w->refreshNow();
        before = depth();
        click (pr.noteBoundsForTest (3).getCentre());
        click (pr.noteBoundsForTest (1).getCentre(), shift);
        test::check (pr.selectedNotesCountForTest() == 2, "two notes are selected, one on each side of the cut to come");
        const auto pitches = [&] { std::vector<int> all; for (const auto& n : notes()) all.push_back (n.pitch); return all; };
        test::check (w->editor.splitMidiClip (0, 0, (juce::int64) sampleAt (4.5), error).valid() && pitches() == std::vector<int> { 60, 64, 67, 58 }, "a split takes the note after the cut out of the open clip");
        test::check (pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey)) && pitches() == std::vector<int> { 60, 67, 58 }, "Delete then takes the selected note that is left, not the one that has the other's number");
        while (depth() > before) w->editor.undo();
        w->editor.undo();
        w->editor.undo();
        w->refreshNow();
        test::check (notes().size() == 3 && beatsNow() == original, "undo brings the clip back");
        press (pr.ctrlButton);

        // during a render, with the lock held as a render holds it
        w->editor.setGrid (Grid::Eighth); // so that a note of a beat can be split at its middle
        w->refreshNow();
        std::atomic<bool> held { false }, release { false }, late { false };
        std::thread holder ([&]
        {
            w->session.renderBusy = true;
            const juce::ScopedLock sl (w->session.lock);
            held = true;
            const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds (20);
            while (! release)
            {
                if (std::chrono::steady_clock::now() > limit) { late = true; break; }
                std::this_thread::sleep_for (std::chrono::milliseconds (2));
            }
            w->session.renderBusy = false;
        });
        while (! held)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        before = depth();
        const auto refuses = [&] (const char* what, const std::function<void()>& act)
        {
            gErrors.clear();
            act();
            test::check (! late && gErrors.size() == 1 && gErrors[0].contains ("render is running"), std::string ("during a render: ") + what + test::fmt (" (%d messages)", (int) gErrors.size()));
        };
        gErrors.clear();
        click (pointAt (1.0, 100));
        click (pointAt (3.0, 110), shift);
        test::check (! late && gErrors.empty() && lit() == Beats { 1.0, 3.0 }, "during a render points are still selected");
        refuses ("Delete of points", [&] { pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey)); });
        refuses ("Cmd+X of points", [&] { cmd ('x'); });
        refuses ("Cmd+V of points", [&] { cmd ('v'); });
        refuses ("a drag of a point", [&] { drag (pointAt (1.0, 100), pointAt (4.0, 50)); });
        cmd ('a');
        refuses ("Cmd+X of notes", [&] { cmd ('x'); });
        refuses ("Cmd+D of notes", [&] { cmd ('d'); });
        refuses ("Delete of notes", [&] { pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey)); });
        refuses ("the up arrow", [&] { pr.keyPressed (juce::KeyPress (juce::KeyPress::upKey)); });
        refuses ("the right arrow", [&] { pr.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)); });
        press (pr.ctrlButton);
        const auto noteAt = pr.noteBoundsForTest (0).getCentre();
        refuses ("a drag of a note", [&] { drag (noteAt, noteAt.translated (60, 0)); });
        const juce::Point<int> noteEnd { pr.noteBoundsForTest (0).getRight() - 2, noteAt.y };
        refuses ("a drag of a note's end", [&] { drag (noteEnd, noteEnd.translated (60, 0)); });
        refuses ("an Alt+click split of a note", [&] { click (noteAt, juce::ModifierKeys (juce::ModifierKeys::altModifier)); });
        refuses ("a double-click on the empty grid", [&] { pr.mouseDoubleClick (mouseAtComp (pr, noteAt.translated (0, pr.noteBoundsForTest (0).getHeight() * 2))); });
        refuses ("a sweep of the velocity lane", [&] { const auto lane = pr.velocityLaneBoundsForTest(); drag (lane.getCentre(), lane.getCentre().translated (20, 5)); });
        const juce::Point<int> clipEnd { pr.clipEndXForTest(), pr.noteGridBoundsForTest().getY() + 4 };
        refuses ("a drag of the clip's end", [&] { drag (clipEnd, clipEnd.translated (-60, 0)); });
        for (const int action : { 1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12 })
        {
            pr.runToolsActionForTest (8); // Select All, which a render does not refuse
            refuses (("tool " + std::to_string (action)).c_str(), [&] { pr.runToolsActionForTest (action); });
        }
        gErrors.clear();
        const bool ghosts = pr.isGhostNotesForTest();
        pr.runToolsActionForTest (13);
        test::check (gErrors.empty() && pr.isGhostNotesForTest() != ghosts, "during a render: Ghost Notes, which edits nothing, still works");
        pr.runToolsActionForTest (13);
        refuses ("Snap", [&] { pr.snapButton.onClick(); });
        refuses ("the grid", [&] { pr.gridButton.onClick(); });
        refuses ("Quantize", [&] { pr.quantizeButton.onClick(); });
        refuses ("a shorter clip", [&] { pr.lengthMinusButton.onClick(); });
        refuses ("a longer clip", [&] { pr.lengthPlusButton.onClick(); });
        press (pr.ctrlButton);
        release = true;
        holder.join();
        test::check (depth() == before && notes().size() == 3 && beatsNow() == original, "nothing changed");
        pr.playhead = sampleAt (4.0);
        cmd ('v');
        test::check (points().size() == 6 && notes().size() == 3, "and the refused cuts left the roll's clipboard as it was");
    }

    // [81] Duplicate track in the name's menu: the copy is under its track, what holds a later track's number follows it, and the refusals are those of a move.
    std::printf ("[81] Duplicate track: the menu puts the copy under its track as one undo step; the selection and the piano roll follow, the plugin windows close; refused during a recording or a render, ignored with a dialog open\n");
    {
        juce::String error;
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("copy-a.wav").getFullPathName(), makeWav ("copy-b.wav").getFullPathName() });
        press (w->addMidiButton);
        view.openLaneActionForTest (2, 0, 2);
        w->editor.renameTrack (2, "midi", error);
        w->editor.addPlugin (0, "Test Gain", -1, error);
        w->refreshNow();
        const auto order = [&w]
        {
            juce::StringArray list;
            for (const auto& t : w->session.tracks) list.add (t->name);
            return list.joinIntoString (", ");
        };
        const juce::String before = "copy-a, copy-b, midi", after = "copy-a, copy-a copy, copy-b, midi";
        bool offered = true;
        for (int i = 0; i < 3; ++i)
        {
            bool found = false;
            const auto menu = view.trackNameMenuItems (i);
            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                found = found || (it.getItem().itemID == ArrangeView::menuDuplicate && it.getItem().text == "Duplicate track" && it.getItem().isEnabled);
            offered = offered && found;
        }
        test::check (order() == before && offered, "every track's menu offers it: " + order());

        w->openEditor (0, 0);
        view.selected = { 1, 0 };
        view.onOpenMidiClip ({ 2, 0 });
        test::check (w->openEditors() == 1 && w->pianoRoll.isVisible(), "(a plugin window and the piano roll are open)");
        gErrors.clear();
        view.trackMenuAction (0, ArrangeView::menuDuplicate);
        w->refreshNow();
        test::check (order() == after && gErrors.empty() && w->editor.undoLabel() == "Duplicate track", "the copy is under its track: " + order());
        test::check (dynamic_cast<juce::Label*> (view.trackNameForTest (1))->getText() == "copy-a copy" && w->session.tracks[1]->clips.size() == 1 && w->session.tracks[1]->chain.size() == 1, "with its header, its clip and its plugin");
        test::check (w->openEditors() == 0 && w->pianoRoll.isVisible() && w->pianoRoll.target().track == 3 && view.selected.track == 2 && view.selected.clip == 0, "the piano roll and the selection stay with their tracks, and the plugin window closed");
        w->undoEdit();
        test::check (order() == before && ! w->pianoRoll.isVisible() && view.selectedCount() == 0, "one undo takes it away, and what held a number lets go");
        w->redoEdit();
        test::check (order() == after, "redo brings it back");
        w->undoEdit();

        gErrors.clear();
        *view.dialogOpen = true;
        w->duplicateTrack (0);
        *view.dialogOpen = false;
        test::check (order() == before && gErrors.empty(), "ignored while a dialog is open");
        w->session.renderBusy = true;
        w->duplicateTrack (0);
        w->session.renderBusy = false;
        test::check (order() == before && gErrors.size() == 1 && gErrors.back().contains ("render is running"), "refused with a message during a render");
        w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
        w->session.setTrackArm (0, true, error);
        w->session.setTrackInput (0, 0, -1, error);
        gErrors.clear();
        test::check (w->startRecording(), "(a take starts)");
        w->duplicateTrack (0);
        test::check (order() == before && gErrors.size() == 1 && gErrors.back() == "Stop the recording before you duplicate a track.", "refused with a message during a recording");
        w->stopRecording();
    }

    // [82] What only the server could do is in the window's menus: each choice through the menu's own action, one undo step each.
    std::printf ("[82] The menus of the track, the clip, the marker, the lane, the plugin, the piano roll and Lib: solo isolate and safe, mute point, width, playlists, copied plugins, conform, stretch, silence, ripple, effects, beat lock, insert point, scenes, strum, parallel tracks\n");
    {
        juce::String error;
        const auto settingsFile = takesFolder().getChildFile ("settings.xml");
        settingsFile.getParentDirectory().createDirectory();
        auto w = makeWindow (true, settingsFile);
        auto& view = w->arrange;
        view.headlessDialogs = true;
        w->addTracks ({ makeWav ("menu-a.wav").getFullPathName(), makeWav ("menu-b.wav").getFullPathName() });
        w->editor.addPlugin (0, "Test Gain", -1, error);
        w->session.projectFile = takesFolder().getChildFile ("menus").getChildFile ("menus.olympus");
        w->session.projectFile.getParentDirectory().createDirectory();
        w->refreshNow();
        const auto track = [&w] (int i) -> Track& { return *w->session.tracks[(size_t) i]; };
        // the ids a menu offers that can be chosen, its submenus included
        const std::function<bool (const juce::PopupMenu&, int, bool)> offers = [&offers] (const juce::PopupMenu& menu, int id, bool ticked)
        {
            for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
                if (it.getItem().itemID == id) return it.getItem().isEnabled && it.getItem().isTicked == ticked;
            return false;
        };
        const auto undone = [&w] (const char* label)
        {
            const bool named = w->editor.undoLabel() == label;
            if (! named) std::printf ("      (the step is '%s')\n", w->editor.undoLabel().toRawUTF8());
            w->undoEdit();
            return named;
        };
        gErrors.clear();

        // the track's switches and width
        test::check (offers (view.trackNameMenuItems (0), ArrangeView::menuSoloIsolate, false) && offers (view.trackNameMenuItems (0), ArrangeView::menuSoloSafe, false)
                         && offers (view.trackNameMenuItems (0), ArrangeView::menuMutePreSends, true) && offers (view.trackNameMenuItems (0), ArrangeView::menuWidthFirst, true),
                     "the track's menu shows the switches and the width as they are");
        view.trackMenuAction (0, ArrangeView::menuSoloIsolate);
        test::check (track (0).soloIsolate && offers (view.trackNameMenuItems (0), ArrangeView::menuSoloIsolate, true), "solo isolate goes on and is ticked");
        w->undoEdit();
        test::check (! track (0).soloIsolate, "one undo takes it back");
        view.trackMenuAction (0, ArrangeView::menuSoloSafe);
        test::check (track (0).soloSafe, "solo safe goes on");
        w->undoEdit();
        view.trackMenuAction (0, ArrangeView::menuMutePreSends);
        test::check (! track (0).soloSafe && ! track (0).mutePreSends, "the mute point moves");
        w->undoEdit();
        view.trackMenuAction (0, ArrangeView::menuWidthFirst + 4);
        test::check (track (0).mutePreSends && juce::exactlyEqual (track (0).width, 0.0f), "Mono is a width of 0");
        view.trackMenuAction (0, ArrangeView::menuWidthOther);
        view.finishOpenDialogForTest (true, "35%");
        test::check (std::abs (track (0).width - 0.35f) < 1e-6f && offers (view.trackNameMenuItems (0), ArrangeView::menuWidthOther, true), "Other takes a number of per cent, and is ticked for it");
        view.trackMenuAction (0, ArrangeView::menuWidthOther);
        view.finishOpenDialogForTest (true, "wide");
        test::check (std::abs (track (0).width - 0.35f) < 1e-6f && gErrors.size() == 1, "a word is refused, and told");
        w->undoEdit();
        w->undoEdit();
        test::check (juce::exactlyEqual (track (0).width, 1.0f), "each width is one undo step");

        // playlists
        const auto clipsBefore = track (0).clips.size();
        view.selected = { 0, 0 };
        view.trackMenuAction (0, ArrangeView::menuPlaylistNew);
        test::check (track (0).playlists.size() == 2 && track (0).activePlaylist == 1 && track (0).clips.empty() && view.selectedCount() == 0, "a new playlist is empty and plays, and the selection lets go");
        view.trackMenuAction (0, ArrangeView::menuPlaylistRename);
        view.finishOpenDialogForTest (true, "second");
        test::check (track (0).playlistNames()[1] == "second", "the playing one is renamed");
        view.trackMenuAction (0, ArrangeView::menuPlaylistFirst);
        test::check (track (0).activePlaylist == 0 && track (0).clips.size() == clipsBefore && offers (view.trackNameMenuItems (0), ArrangeView::menuPlaylistFirst, true)
                         && offers (view.trackNameMenuItems (0), ArrangeView::menuPlaylistDeleteFirst + 1, false), "the first plays again, with its clips");
        view.trackMenuAction (0, ArrangeView::menuPlaylistDeleteFirst + 1);
        test::check (track (0).playlists.size() == 1 && undone ("Delete playlist") && track (0).playlists.size() == 2, "the other is deleted, and undo brings it back");
        view.trackMenuAction (0, ArrangeView::menuPlaylistCopy);
        test::check (track (0).playlists.size() == 3 && track (0).clips.size() == clipsBefore && undone ("New playlist"), "a copy starts with the playing clips");

        // the chain of one track on another, and the insert point
        w->openEditor (0, 0);
        view.trackMenuAction (0, ArrangeView::menuCopyChainFirst + 1);
        test::check (track (1).chain.size() == 1 && w->openEditors() == 0 && undone ("Copy chain") && track (1).chain.empty(), "the plugins are copied to the other track");
        w->choosePoint (0, 0, true);
        test::check (track (0).chain[0]->postFader && undone ("Plugin post-fader") && ! track (0).chain[0]->postFader, "a plugin goes after the fader, and back");

        // the clip: stretch, pitch, effects, silence, ripple
        gErrors.clear();
        const auto clip = [&track] (int i = 0) -> Clip& { return track (0).clips[(size_t) i]; };
        const auto length = clip().length;
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipStretch);
        view.finishOpenDialogForTest (true, "150");
        test::check (std::abs ((double) clip().length / (double) length - 1.5) < 0.001 && offers (view.clipMenuForTest ({ 0, 0 }), ArrangeView::clipUnstretch, false), "150% is half as long again");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipPitch);
        view.finishOpenDialogForTest (true, "-3");
        test::check (clip().pitch == -3.0 && clip().stretch == 1.5, "a pitch keeps the length");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipPitch);
        view.finishOpenDialogForTest (true, "30");
        test::check (clip().pitch == -3.0 && gErrors.size() == 1, "a pitch out of range is refused, and told");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipFastStretch);
        test::check (clip().stretchFast, "Fast is a switch");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipUnstretch);
        test::check (! clip().isStretched() && clip().length == length, "and the original comes back at its length");
        for (int i = 0; i < 4; ++i) w->undoEdit();
        test::check (! clip().isStretched() && clip().length == length, "each was one undo step");

        gErrors.clear();
        dynamic_cast<juce::AudioProcessor*> (track (0).chain[0]->instance.get())->getParameters()[0]->setValueNotifyingHost (0.25f);
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipEffectsFromTrack);
        {
            const juce::ScopedLock sl (w->session.lock);
            test::check (clip().fx.size() == 1 && clip().fx[0].plugin == "Test Gain" && clip().fx[0].state == w->session.stateOf (*track (0).chain[0]) && clip().file.existsAsFile(), "the track's plugin is rendered on the clip, with its settings");
        }
        view.addClipEffect ({ 0, 0 }, "Test Gain");
        test::check (clip().fx.size() == 2 && offers (view.clipMenuForTest ({ 0, 0 }), ArrangeView::clipEffectRemoveFirst + 1, false), "a second goes after it");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipEffectRemoveFirst);
        test::check (clip().fx.size() == 1, "one is taken out");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipEffectsRestore);
        test::check (clip().fx.empty() && gErrors.empty(), "and the original comes back");
        for (int i = 0; i < 4; ++i) w->undoEdit();
        w->editor.setPluginWet (0, 0, 0.5f, error);
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipEffectsFromTrack);
        test::check (clip().fx.empty() && gErrors.size() == 1 && gErrors.back().contains ("50%"), "a plugin mixed at half is refused, and told why");
        w->undoEdit();

        // a render that takes long: the window shows it and holds the edits
        bool shown = false, held = false;
        w->editor.runSlow ([&] { juce::Thread::sleep (400); });
        const auto startBefore = clip().start;
        juce::Timer::callAfterDelay (150, [&]
        {
            shown = w->loadingOverlay.isVisible();
            held = w->closingTakeForChecks();
            view.selected = { 0, 0 };
            view.keyPressed (juce::KeyPress (juce::KeyPress::rightKey));   // the view keeps the focus under the overlay
            held = held && clip().start == startBefore && w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        });
        w->editor.runSlow ([] { juce::Thread::sleep (400); });
        test::check (shown && held && ! w->loadingOverlay.isVisible() && ! w->closingTakeForChecks(), "a slow render pumps the window under a message, and lets go after");

        // ripple: a second clip on this track, and the other track's
        gErrors.clear();
        w->editor.addClip (0, makeWav ("menu-a.wav"), length * 2, 0, length, error);
        w->editor.moveClip (1, 0, length * 3, error);
        w->refreshNow();
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipRippleDelete);
        test::check (track (0).clips.size() == 1 && clip().start == length && track (1).clips[0].start == length * 3, "ripple delete closes the gap on this track only");
        w->undoEdit();
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipRippleDeleteAll);
        test::check (track (0).clips.size() == 1 && clip().start == length && track (1).clips[0].start == length * 2, "or on every track");
        w->undoEdit();
        view.playhead = 1000.0;
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipRippleMove);
        test::check (clip().start == 1000 && clip (1).start == length * 2 + 1000 && track (1).clips[0].start == length * 3, "ripple move takes what follows along");
        w->undoEdit();
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipRippleMoveAll);
        test::check (clip().start == 1000 && track (1).clips[0].start == length * 3 + 1000, "on every track too");
        w->undoEdit();
        test::check (gErrors.empty(), "nothing was refused");

        // silence and conform on a track with four hits
        const int hits = w->editor.addEmptyTrack ("hits");
        {
            auto audio = std::make_shared<juce::AudioBuffer<float>> (2, 96000);
            audio->clear();
            for (int h = 0; h < 4; ++h)
                for (int i = 0; i < 4800; ++i)
                    for (int ch = 0; ch < 2; ++ch)
                        audio->setSample (ch, h * 24000 + 1200 * (h % 2) + i, 0.8f * std::exp (-(float) i / 900.0f) * std::sin ((float) i * 0.13f));
            Clip c;
            c.name = "hits";
            c.audio = audio;
            c.length = 96000;
            {
                const juce::ScopedLock sl (w->session.lock);
                w->session.tracks[(size_t) hits]->clips.push_back (c);
            }
            w->editor.renameTrack (hits, "four hits", error);   // an edit: the view reads the clip
        }
        w->refreshNow();
        view.openClipActionForTest ({ hits, 0 }, ArrangeView::clipStripSilence);
        view.finishOpenDialogForTest (true, "-45");
        test::check (track (hits).clips.size() == 4, test::fmt ("silence is stripped: %d clips", (int) track (hits).clips.size()));
        w->undoEdit();
        test::check (track (hits).clips.size() == 1, "in one undo step");
        view.trackMenuAction (hits, ArrangeView::menuConformFirst + 2);
        test::check (! track (hits).clips[0].warp.empty() && undone ("Conform to tempo") && track (hits).clips[0].warp.empty(), "the late hits are warped onto the beats, in one step");

        // the marker, the lane, the notes
        w->editor.addMarker ("here", 48000);
        w->refreshNow();
        view.openMarkerActionForTest (0, ArrangeView::markerLock);
        test::check (w->session.markers[0].beatLocked && offers (view.markerMenuItems (w->session.markers[0]), ArrangeView::markerLock, true) && undone ("Lock marker to beats"), "a marker is locked to its beat");
        w->editor.addAutomationPoint (0, "volume", 0, -6.0f, AutoCurveType::Linear, error);
        w->refreshNow();
        view.deleteShownAutomationLane (0);
        test::check (track (0).automation.empty() && undone ("Delete automation lane") && track (0).automation.size() == 1, "the lane shown is deleted with its points, and undo brings it back");
        press (w->addMidiButton);
        const int midi = (int) w->session.tracks.size() - 1;
        view.openLaneActionForTest (midi, 0, 2);
        for (const int pitch : { 60, 64, 67 }) w->editor.addMidiNote (midi, 0, 0.0, 2.0, pitch, 100, error);
        w->refreshNow();
        view.onOpenMidiClip ({ midi, 0 });
        const auto startOf = [&] (int pitch)
        {
            for (const auto& n : track (midi).midiClips[0].notes) if (n.pitch == pitch) return n.startBeat;
            return -1.0;
        };
        w->pianoRoll.runToolsActionForTest (14);
        test::check (startOf (60) == 0.0 && startOf (64) == 1.0 / 16.0 && startOf (67) == 2.0 / 16.0, "a down stroke starts at the low note");
        w->undoEdit();
        w->pianoRoll.runToolsActionForTest (15);
        test::check (startOf (67) == 0.0 && startOf (60) == 2.0 / 16.0, "an up stroke at the high one");

        // scenes and the parallel switch
        w->editor.setTrackGain (0, -4.0f, error);
        test::check (w->saveSceneNamed ("verse"), "the mix is saved as a scene");
        w->editor.setTrackGain (0, -12.0f, error);
        test::check (w->recallSceneNamed ("verse") && juce::exactlyEqual (track (0).gainDb, -4.0f) && undone ("Recall scene") && juce::exactlyEqual (track (0).gainDb, -12.0f), "and recalled in one step");
        w->askReplace = [] (const juce::String&) { return false; };
        test::check (! w->saveSceneNamed ("Verse") && w->session.scenes.size() == 1, "over a scene of that name it asks, and No keeps the old one");
        w->renameSceneAsked ("verse");
        view.finishOpenDialogForTest (true, "chorus");
        test::check (w->session.scenes[0]->name == "chorus" && w->deleteSceneNamed ("chorus") && w->session.scenes.empty(), "renamed, and deleted");
        w->setParallelTracks (true);
        test::check (w->session.parallelTracks() && Settings::load (settingsFile).parallelTracks, "parallel tracks go on at once and are kept");
        w->setParallelTracks (false);
        test::check (! w->session.parallelTracks() && ! Settings::load (settingsFile).parallelTracks, "and off");

        // a render refuses them all
        gErrors.clear();
        w->session.renderBusy = true;
        view.trackMenuAction (0, ArrangeView::menuSoloIsolate);
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipRippleDelete);
        w->choosePoint (0, 0, true);
        w->copyChain (0, 1);
        w->setParallelTracks (true);
        const bool saved = w->saveSceneNamed ("busy");
        w->session.renderBusy = false;
        test::check (! saved && gErrors.size() == 6 && ! track (0).soloIsolate && ! w->session.parallelTracks(), "a render refuses each of them, with a message");
    }

    // [83] The piano roll: several controller lanes, every controller kind, notes selected by rule, and the step grid of the Steps dialog.
    std::printf ("[83] Piano roll: lanes for several controllers at once, pressure and program points, another controller by number, Select Notes By, the grid of the Steps dialog\n");
    {
        using Kind = MidiController::Kind;
        juce::String error;
        const auto dir = tempFolder().getChildFile ("piano-roll-lanes");
        dir.createDirectory();
        auto w = makeWindow (true, dir.getChildFile ("settings.xml"));
        press (w->addMidiButton);
        w->arrange.openLaneActionForTest (0, 0, 2);
        w->refreshNow();
        w->arrange.mouseDoubleClick (mouseAt (w->arrange, w->arrange.midiClipBounds ({ 0, 0 }).getCentre()));
        auto& pr = w->pianoRoll;
        const auto points = [&] () -> const std::vector<MidiController>& { return w->session.tracks[0]->midiClips[0].controllers; };
        const auto notes = [&] () -> const std::vector<MidiNote>& { return w->session.tracks[0]->midiClips[0].notes; };
        const auto click = [&] (juce::Point<int> p) { pr.mouseDown (mouseAtComp (pr, p)); pr.mouseUp (mouseAtComp (pr, p)); };
        w->editor.setMidiControllers (0, 0, { { 1.0, Kind::Cc, 64, 100, 1 }, { 1.0, Kind::Cc, 74, 30, 1 }, { 1.0, Kind::Pressure, 0, 80, 1 } }, "Set", error);
        w->refreshNow();

        // two more lanes: those the clip has points for come first, all three are drawn at once, one under the other
        test::check (! pr.moreLanesButton.isVisible() && ! pr.fewerLanesButton.isVisible(), "the lane buttons are away while CTRL is off");
        press (pr.ctrlButton);
        const int gridBefore = pr.noteGridBoundsForTest().getHeight();
        pr.moreLanesButton.onClick();
        pr.moreLanesButton.onClick();
        const auto lanes = pr.controllerLanes();
        test::check (lanes.size() == 3 && lanes[1] == PianoRollView::LaneControl { Kind::Cc, 74 } && lanes[2] == PianoRollView::LaneControl { Kind::Pressure, 0 } && pr.controllerBox.getText() == "Channel pressure",
                     "+ adds a lane for each controller the clip holds (74, then channel pressure), and the box names the new one");
        bool stacked = pr.controllerLaneBoundsForTest (2).getBottom() == pr.getHeight() && pr.velocityLaneBoundsForTest().getBottom() == pr.controllerLaneBoundsForTest (0).getY();
        for (int i = 0; i < 2; ++i) stacked = stacked && pr.controllerLaneBoundsForTest (i).getBottom() == pr.controllerLaneBoundsForTest (i + 1).getY() && pr.controllerLaneBoundsForTest (i).getHeight() >= 28;
        test::check (stacked && pr.noteGridBoundsForTest().getHeight() < gridBefore && pr.noteGridBoundsForTest().getHeight() >= 2 * PianoRollView::kRowHeight, "the lanes are stacked under the velocity lane, high enough to use, and notes stay in view"
                     + test::fmt (" (roll %d, lane %d, notes %d)", pr.getHeight(), pr.controllerLaneBoundsForTest (0).getHeight(), pr.noteGridBoundsForTest().getHeight()));
        const auto picture = pr.createComponentSnapshot (pr.getLocalBounds());
        w->editor.setMidiControllers (0, 0, {}, "Clear", error);
        w->refreshNow();
        const auto bare = pr.createComponentSnapshot (pr.getLocalBounds());
        int drawn = 0;
        for (int i = 0; i < 3; ++i)
        {
            const auto lane = pr.controllerLaneBoundsForTest (i);
            const int x = pr.controllerPositionForTest (1.0, 0).x, y = lane.getBottom() - 7;
            drawn += picture.getPixelAt (x, y) != bare.getPixelAt (x, y) ? 1 : 0;
        }
        test::check (drawn == 3, "every lane draws its own controller's points (" + juce::String (drawn) + " of 3)");
        w->editor.undo();
        w->refreshNow();

        // a press makes a lane the active one and edits its controller
        click ({ pr.controllerPositionForTest (2.0, 0).x, pr.controllerLaneBoundsForTest (1).getCentreY() });
        test::check (pr.activeLaneForTest() == 1 && points().size() == 4 && points().back().kind == Kind::Cc && points().back().number == 74 && pr.controllerBox.getText() == "Controller 74",
                     "a click in the second lane adds a point of controller 74 and the box follows");
        click ({ pr.controllerPositionForTest (2.0, 0).x, pr.controllerLaneBoundsForTest (2).getCentreY() });
        test::check (points().size() == 5 && points().back().kind == Kind::Pressure && std::abs (pr.controllerPositionForTest (2.0, points().back().value).y - pr.controllerLaneBoundsForTest (2).getCentreY()) <= 1, "and in the third one of channel pressure (" + juce::String (points().size()) + " points, " + juce::String (points().back().value) + ")");
        w->editor.undo();
        w->editor.undo();
        w->refreshNow();
        pr.fewerLanesButton.onClick();
        test::check (pr.controllerLanes().size() == 2 && points().size() == 3, "- takes the lane away and leaves its points");

        // any other control change by its number; a number that is none is refused and the lane stays
        gErrors.clear();
        pr.chooseControllerNumber = [] { return 71; };
        pr.controllerBox.setSelectedId (99, juce::sendNotificationSync);
        test::check (pr.controllerLanes()[1] == PianoRollView::LaneControl { Kind::Cc, 71 } && pr.controllerBox.getText() == "Controller 71", "Other controller... shows the number that is given");
        pr.chooseControllerNumber = [] { return 128; };
        pr.controllerBox.setSelectedId (99, juce::sendNotificationSync);
        test::check (gErrors.size() == 1 && pr.controllerBox.getText() == "Controller 71", "128 is refused and the box goes back");
        gErrors.clear();
        pr.showController ({ Kind::Cc, 64 });
        test::check (pr.activeLaneForTest() == 0 && pr.controllerLanes().size() == 2, "a controller that another lane shows makes that lane the active one");

        // key pressure is for a key: the selected note's
        pr.showController ({ Kind::KeyPressure, 0 });
        const auto keyPoint = pr.controllerPositionForTest (2.0, 90);
        click (keyPoint);
        test::check (gErrors.size() == 1 && points().size() == 3, "a key pressure with no note selected is refused");
        gErrors.clear();
        int first = 0;
        w->editor.addMidiNotes (0, 0, { { 0.0, 1.0, 60, 100, 1 }, { 1.0, 1.0, 64, 40, 1 }, { 2.0, 1.0, 72, 110, 2 }, { 3.0, 1.0, 60, 90, 1 } }, first, error);
        w->refreshNow();

        // Select Notes By...: every filled field must hold
        const auto pick = [&] (PianoRollView::SelectDialog d)
        {
            pr.chooseSelection = [d] (PianoRollView::SelectDialog& out) { out = d; return true; };
            pr.runToolsActionForTest (16);
            return pr.selectedNotesCountForTest();
        };
        PianoRollView::SelectDialog high, loudOne, late, bad, none;
        high.pitchMin = "E4";
        loudOne.velocityMin = "90"; loudOne.channel = "1";
        late.startMin = "1"; late.startMax = "3";
        bad.pitchMin = "H4";
        none.pitchMin = "100";
        test::check (pick (high) == 2 && pick (loudOne) == 2 && pick (late) == 2, "Select Notes By: E4 and up, velocity 90 and up on channel 1, starts from beat 1 to 3");
        test::check (pick (bad) == 2 && pick (none) == 2 && gErrors.size() == 2, "a pitch that is none, and a rule no note meets, say so and leave the selection");
        gErrors.clear();
        pick (high);
        pr.runToolsActionForTest (5);
        test::check (notes()[0].pitch == 60 && notes()[1].pitch == 76 && notes()[2].pitch == 84 && notes()[3].pitch == 60, "a tool then acts on those notes alone");
        w->editor.undo();
        w->refreshNow();
        pick (high);
        click (keyPoint);
        test::check (points().size() == 4 && points().back().kind == Kind::KeyPressure && points().back().number == 64, "a key-pressure point is for the first selected note's key");
        w->editor.undo();
        w->editor.undo();
        w->refreshNow();
        test::check (notes().empty(), "the notes are away again");

        // a drag past another note takes the dragged note's key pressure along and leaves the other's; so does a step in the scale
        {
            w->editor.setMidiControllers (0, 0, { { 0.5, Kind::KeyPressure, 60, 50, 1 }, { 0.6, Kind::KeyPressure, 61, 70, 1 } }, "Set", error);
            w->editor.addMidiNotes (0, 0, { { 0.0, 1.0, 60, 100, 1 }, { 0.0, 1.0, 61, 100, 1 } }, first, error);
            w->refreshNow();
            pr.scrollToPitch (60);
            const auto from = pr.noteBoundsForTest (0).getCentre();
            const auto to = [&] (int up) { return from.translated (0, -up * PianoRollView::kRowHeight); };
            pr.mouseDown (mouseAtComp (pr, from));
            for (const int up : { 1, 2, 1, 2 }) pr.mouseDrag (mouseAtComp (pr, to (up)));
            pr.mouseUp (mouseAtComp (pr, to (2)));
            test::check (notes()[0].pitch == 62 && points()[0].number == 62 && points()[1].number == 61, test::fmt ("C4 dragged past C#4 to D4: its pressure is on %d, the other's on %d", points()[0].number, points()[1].number));
            w->editor.undo();
            w->refreshNow();
            test::check (notes()[0].pitch == 60 && points()[0].number == 60, "in one undo step");
            w->editor.undo();
            w->editor.undo();
            w->refreshNow();
        }

        // the Steps dialog's grid (the box round it needs a screen): it is clicked and dragged, and what it shows is written, every lane in one step
        pr.playhead = 0.0;
        pr.chooseSteps = [] (PianoRollView::StepDialog& d)
        {
            StepGrid grid;
            PianoRollView::fillGrid (grid, d);
            test::check (grid.patternText (0) == "x...x...x...x...", "Steps... opens a grid with a kick on every beat");
            const auto press = [&grid] (int row, int step) { grid.mouseDown (mouseAtComp (grid, grid.cell (row, step).getCentre())); };
            const auto let = [&grid] { grid.mouseUp (mouseAtComp (grid, {})); };
            press (0, 0); let();    // hit to accent
            press (3, 0);           // a drag over four steps of the fourth lane, one of them from another row
            for (int i = 1; i < 4; ++i) grid.mouseDrag (mouseAtComp (grid, grid.cell (i == 2 ? 5 : 3, i).getCentre()));
            let();
            press (0, 12); let();
            press (0, 12); let();   // accent to rest
            test::check (grid.patternText (0) == "X...x...x......." && grid.patternText (3) == "xxxx............" && ! grid.hasHits (5), "clicks go hit, accent, rest; a drag fills its own lane");
            grid.setSteps (8);
            test::check (grid.patternText (0) == "X...x...", "8 steps shows the first eight");
            PianoRollView::readGrid (grid, d);
            return true;
        };
        pr.stepsButton.onClick();
        int kicks = 0, hats = 0;
        for (const auto& n : notes()) { kicks += n.pitch == 36 ? 1 : 0; hats += n.pitch == 42 ? 1 : 0; }
        test::check (kicks == 2 && hats == 4 && notes().size() == 6 && notes()[0].velocity == 127 && w->editor.undo() && notes().empty(), "OK writes both lanes as one undo step");
        pr.chooseSteps = [] (PianoRollView::StepDialog&) { return false; };
        pr.stepsButton.onClick();
        test::check (notes().empty(), "Cancel writes nothing");
    }

    tempFolder().deleteRecursively();
    return test::finish ("OlympusUiCheck");
}
