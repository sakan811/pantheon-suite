// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Recording, punch, loop takes and monitoring.

#include "../WindowSupport.h"

void section12()
{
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
}

void section13()
{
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
}

void section17()
{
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
}

void section18()
{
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
}

void section42()
{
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
}

void section62()
{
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
}

void section63()
{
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
}

void section64()
{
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
}

void section65()
{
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
}

void section67()
{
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
}
