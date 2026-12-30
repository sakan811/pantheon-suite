// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// What a take, a render, a device change and the playback do when they meet, and section 42 that runs [42] to [52] in order.

#include "../WindowSupport.h"

// The groups of section 42 that are in PianoRollBasics.cpp and Mixer.cpp.
void checkAutomationLane();
void checkMidiClipAndPianoRoll();
void checkMasterFxChain();
void checkPluginPickerAndWetDry();
void checkMixerView();

// The take's start is the playhead of the first block the recorder wrote, not where REC was pressed, and the input its files were
// still opening costs is counted and said (findings 2 and 7). Its own settings folder: no monitor chain beside it, so the take is
// placed exactly where it began.
static void takeStartsAtItsFirstWrittenBlock (const juce::File& clean42)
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
static void unplacedTakeLeavesTheSelection (const juce::File& clean42)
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
static void pluginClosedAtOnceMarksTheProjectDirty()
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
static void recWaitsForARender()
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
static void deviceChangeWaitsForARender()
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
static void lateStaleDeviceStartKeepsTheNewerOne()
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
static void seekInsideABlockStands()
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
static void inputCapsAgree()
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
static void nullOutputChannelIsNotWalked()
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
static void notesReadOnlyUnderTheLock()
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

static void checkTakesDevicesAndRenders()
{
    const auto dir42 = tempFolder().getChildFile ("takes42");
    dir42.deleteRecursively();
    dir42.createDirectory();
    const auto clean42 = dir42.getChildFile ("settings.xml");

    takeStartsAtItsFirstWrittenBlock (clean42);
    unplacedTakeLeavesTheSelection (clean42);
    pluginClosedAtOnceMarksTheProjectDirty();
    recWaitsForARender();
    deviceChangeWaitsForARender();
    lateStaleDeviceStartKeepsTheNewerOne();
    seekInsideABlockStands();
    inputCapsAgree();
    nullOutputChannelIsNotWalked();
    notesReadOnlyUnderTheLock();
}

// [43] Arrangement guards: a take refuses a seek at the view (no error box per ruler-drag event); the horizontal scroll stays on the
// content (the overview strip cannot desync by overscroll); a marker's hit area is no wider than the name is drawn.
static void checkArrangementGuardsWhileATakeRuns()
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
static void checkClickPlaysWithNoAudio()
{
    for (const bool late : { false, true })   // a late plugin on the empty track and on the master moves no end, as there is none
    {
        const auto dir44 = tempFolder().getChildFile ("click-only");
        dir44.deleteRecursively();
        dir44.createDirectory();
        auto w = makeWindow (true, dir44.getChildFile ("settings.xml"));
        w->session.addEmptyTrack ("Click");
        juce::String error;
        if (late)
            test::check (w->session.addPlugin (0, "test delay", -1, error) && w->session.addMasterPlugin ("test delay", -1, error), "with late plugins: " + error);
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
}

// [42] The loop's join and the end of the audio: a jump in level is smoothed, also when the chains delay it, and a loop whose sides meet is left as it is.
static void checkTheLoopsJoin()
{
    const auto worstStep = [] (const juce::AudioBuffer<float>& b, int from)
    {
        float worst = 0.0f;
        for (int i = juce::jmax (1, from); i < b.getNumSamples(); ++i)
            worst = juce::jmax (worst, std::abs (b.getSample (0, i) - b.getSample (0, i - 1)));
        return worst;
    };
    const auto play = [] (MainComponent& w, juce::int64 from, int length, int size)
    {
        w.syncTransport();
        w.runTimerForChecks();   // the monitor chain's latency
        w.seek (from);
        w.togglePlay();
        juce::AudioBuffer<float> all (2, length), block (2, size);
        for (int at = 0; at < length; at += size)
        {
            const int n = juce::jmin (size, length - at);
            block.setSize (2, n, false, false, true);
            w.renderAudioBlock (block);
            for (int ch = 0; ch < 2; ++ch) all.copyFrom (ch, at, block, ch, 0, n);
        }
        if (w.isPlaying()) w.togglePlay();
        juce::AudioBuffer<float> rest (2, 512);
        w.renderAudioBlock (rest);
        return all;
    };
    // each window has settings of its own: they hold the monitor chain, whose latency would move what is compared here (and the later sections' takes)
    int windows = 0;
    const auto window = [&]
    {
        const auto dir = tempFolder().getChildFile ("join-" + juce::String (windows++));
        dir.createDirectory();
        return makeWindow (true, dir.getChildFile ("settings.xml"));
    };
    // a 330 Hz sine of 0.4: its own steps are at most 0.0173. From the start of a period to the top of one, the wrap jumps by 0.4
    for (const int chains : { 0, 1, 2, 3 })
    {
        auto w = window();
        juce::String err;
        w->addTracks ({ makeWav ("join-sine.wav").getFullPathName() });
        if (chains >= 1) w->editor.addPlugin (0, "Test Delay", -1, err);
        if (chains >= 2) w->editor.addMasterPlugin ("Test Delay", -1, err);
        if (chains >= 3) w->session.addMonitorPlugin ("Test Delay", -1, err);
        w->editor.setLoop (1455, 2509, true);
        const float worst = worstStep (play (*w, 1455, 4000, 300), 0);
        test::check (worst < 0.022f, test::fmt ("the loop's join with %d samples of latency: the largest step is %.4f (the sine's own is 0.0173, the jump 0.4)", 64 * chains, worst));
    }
    // 4800 samples are whole periods of each: the sides meet, and the loop is the sine running on, dark or bright, wherever in the period it is cut
    const auto tone = [] (double freq, int length)
    {
        juce::AudioBuffer<float> b (2, length);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < length; ++i)
                b.setSample (ch, i, 0.4f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * i / 48000.0));
        const auto file = tempFolder().getChildFile ("join-" + juce::String (freq) + "-" + juce::String (length) + ".wav");
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
        writer->writeFromAudioSampleBuffer (b, 0, length);
        return file;
    };
    const auto offTheSine = [] (const juce::AudioBuffer<float>& out, double freq, juce::int64 start, int from, int to)
    {
        float worst = 0.0f;
        for (int i = from; i < to; ++i)
            worst = juce::jmax (worst, std::abs (out.getSample (0, i) - 0.4f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * (double) (start + i) / 48000.0)));
        return worst;
    };
    for (const double freq : { 50.0, 330.0, 1000.0, 5000.0, 10000.0 })
    {
        float worst = 0.0f;
        for (const int start : { 1600, 1603, 1607, 1622 })
        {
            auto w = window();
            w->addTracks ({ tone (freq, 24000).getFullPathName() });
            w->editor.setLoop (start, start + 4800, true);
            worst = juce::jmax (worst, offTheSine (play (*w, start, 6000, 300), freq, start, 128, 6000));
        }
        test::check (worst < 1e-5f, test::fmt ("a %.0f Hz loop whose sides meet is left as it is (%.2e off the sine)", freq, worst));
    }
    {
        // a sound that begins on the loop's first sample, after silence: every sample of its beginning is there
        auto w = window();
        w->addTracks ({ tone (1000.0, 2400).getFullPathName() });
        w->editor.setLoop (0, 4800, true);
        juce::AudioBuffer<float> second (2, 1000);
        const auto out = play (*w, 0, 6000, 300);
        for (int ch = 0; ch < 2; ++ch) second.copyFrom (ch, 0, out, ch, 4800, 1000);
        const float off = offTheSine (second, 1000.0, 0, 0, 1000);
        test::check (off < 1e-5f, test::fmt ("a sound that rises from silence on the loop's first beat is not softened (%.2e off)", off));
    }
    {
        // a stop 40 frames before the wrap: the jump is inside the stop's tail
        auto w = window();
        w->addTracks ({ makeWav ("join-sine.wav").getFullPathName() });
        w->editor.setLoop (1455, 2509, true);
        w->syncTransport();
        w->seek (1455);
        w->togglePlay();
        juce::AudioBuffer<float> all (2, 1014 + 512), first (2, 1014), tail (2, 512);
        w->renderAudioBlock (first);
        w->togglePlay();
        w->renderAudioBlock (tail);
        for (int ch = 0; ch < 2; ++ch) { all.copyFrom (ch, 0, first, ch, 0, 1014); all.copyFrom (ch, 1014, tail, ch, 0, 512); }
        test::check (worstStep (all, 0) < 0.025f && tail.getMagnitude (0, 256, 256) == 0.0f, test::fmt ("a wrap inside a stop's tail is smoothed (largest step %.4f)", worstStep (all, 0)));
    }
    for (const int size : { 512, 211 })
    {
        // a file that ends on the top of the sine, inside a block and at the edge of one
        auto w = window();
        w->addTracks ({ makeWav ("join-end.wav", 1055).getFullPathName() });
        const auto out = play (*w, 0, 2000, size);
        test::check (std::abs (out.getSample (0, 1054) - 0.4f) < 0.001f && worstStep (out, 0) < 0.022f && out.getMagnitude (0, 1055 + 128, 2000 - 1183) == 0.0f,
                     test::fmt ("the end of the audio fades out from its last sample, in blocks of %d (largest step %.4f)", size, worstStep (out, 0)));
    }
}

// [45] A device with no outputs: a block bigger than the prepared scratch still advances the playhead by all of it (in scratch-sized
// chunks), and the take's start and frames follow; a null output channel on an oversized block advances too, its live channel cleared;
// the scratch-miss path advances only a playing transport.
static void checkDeviceWithoutOutputsAdvances()
{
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
}

// [46] A device start while a take runs: the blocks the silent-output guard holds are neither written nor lost uncounted — they are
// counted as skipped, and the stop the start lands reports them with their length. The same while the take's files are still opening
// (recording not up yet): the two guards together still count every held block.
static void checkDeviceStartDuringATakeCountsItsBlocks()
{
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
}

// [47] Playback lock-contention avoidance: ArrangeSnapshot caches by Session::revision, paint/refresh/notes/updateMasterFader do not
// block when Session::lock is held, and the timer defers autosave and skips trackPluginStateHash while playing.
static void checkPlaybackAvoidsTheSessionLock()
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
    w->arrange.refresh();   // the start changed the session: from here on nothing does, as while a song plays
    w->mixer.refresh();     // its strips, though it is hidden
    const auto* playing = w->arrange.snapshotPtrForTest (false);
    const std::vector<float> loud (256, 0.5f);
    const float* input[] { loud.data() };
    w->recorderForChecks().prepare (48000.0, 256);
    w->recorderForChecks().push (input, 1, 256);   // no take runs: only the input's meter hears it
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
        w->session.tracks[0]->peakL = 0.5f;
        w->arrange.refresh();
        const bool metered = juce::exactlyEqual (w->session.tracks[0]->peakL.load(), 0.0f);   // read, and set back for the next look
        w->session.tracks[0]->peakL = 0.5f;
        w->mixer.tickMeters();
        w->session.tracks[0]->peakL = 0.0f;
        const float inputLevel = w->arrange.inputLevel (0);
        const auto n = w->notes();
        w->updateMaster (0.0);
        const double took = juce::Time::getMillisecondCounterHiRes() - t0;
        done = true;
        release = true;
        holder.join();
        watchdog.join();

        test::check (took < 1000.0, test::fmt ("paint, refresh, notes, and updateMasterFader return without blocking while session.lock is held: %d ms", (int) took));
        test::check (metered, "the timer reads a track's level without the lock: taking it 30 times a second would make the audio callback miss a block now and then");
        test::check (w->mixer.trackMeterLevelForTest (0) > -10.0f, "... and so does the mixer");
        test::check (juce::exactlyEqual (inputLevel, 0.5f), "... and an armed track's input level");
        test::check (cachedSnap == playing, "snapshotPtr(false) returns the cached snapshot without locking");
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

void section42()
{
    std::printf ("[42] The take's own first written block is its start (with the head the files opening cost); a device change and REC wait for a render, and a late stale start leaves the newer one kept; a plugin edited and closed at once dirties; a seek inside a block stands; the caps agree; a null output channel, the other held silent; the notes read only under the lock\n");
    checkTakesDevicesAndRenders();
    checkArrangementGuardsWhileATakeRuns();
    checkClickPlaysWithNoAudio();
    checkTheLoopsJoin();
    checkDeviceWithoutOutputsAdvances();
    checkDeviceStartDuringATakeCountsItsBlocks();
    checkPlaybackAvoidsTheSessionLock();
    checkAutomationLane();
    checkMidiClipAndPianoRoll();
    checkMasterFxChain();
    checkPluginPickerAndWetDry();
    checkMixerView();
}
