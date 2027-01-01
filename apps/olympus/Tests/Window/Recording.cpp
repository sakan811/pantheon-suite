// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Takes: recording, input numbers, latency placement, punch, monitoring, MIDI input, loop takes and a slow close.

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
        noInputs.inputName = {};
        noInputs.activeInputs.clear();
        w->setDeviceForTest (noInputs);
        press (*w->arrange.armButton (0));
        gErrors.clear();
        test::check (! w->startRecording() && gErrors.size() == 1 && gErrors.back().contains ("no input channels"), "REC with a device that has no inputs is refused");
        auto allOff = noInputs;
        allOff.inputName = "Desk";
        w->setDeviceForTest (allOff);
        gErrors.clear();
        test::check (! w->startRecording() && gErrors.size() == 1 && gErrors.back().contains ("All input channels of 'Desk' are off"), "... and with an input device whose channels are all off, REC says that");
        w->setDeviceForTest (noInputs);
        {
            juce::AudioDeviceManager::AudioDeviceSetup chosen;
            chosen.inputDeviceName = "Desk";
            const auto on = MainComponent::inputsSwitchedOn (chosen, "", 8), mono = MainComponent::inputsSwitchedOn (chosen, "Other", 1);
            test::check (on && on->inputChannels.toInteger() == 3 && ! on->useDefaultInputChannels && mono && mono->inputChannels.toInteger() == 1,
                         "an input device that is newly chosen has its first two inputs on, a mono one its only one");
            auto afterMono = chosen, allSwitchedOff = chosen;
            afterMono.inputChannels.setBit (0);   // the device manager's default after a mono device
            test::check (MainComponent::inputsSwitchedOn (afterMono, "Mono", 8).has_value() && ! MainComponent::inputsSwitchedOn (afterMono, "Other", 1), "after a mono device too");
            allSwitchedOff.useDefaultInputChannels = false;
            test::check (! MainComponent::inputsSwitchedOn (allSwitchedOff, "Desk", 8), "a device with all its inputs switched off by hand is left so");
            auto third = chosen;
            third.useDefaultInputChannels = false;
            third.inputChannels.setBit (2);
            test::check (! MainComponent::inputsSwitchedOn (chosen, "Desk", 8) && ! MainComponent::inputsSwitchedOn (third, "", 8) && ! MainComponent::inputsSwitchedOn ({}, "Desk", 8),
                         "inputs the user switched off stay off, and a choice that is there stays");
        }
        {
            // no inputs: only an armed audio track needs one, a MIDI keyboard alone records
            auto m = makeCleanWindow();
            m->setDeviceForTest (noInputs);
            const int keys = m->session.addMidiTrack ("Keys");
            m->addEmptyTrack();
            const int voice = (int) m->session.tracks.size() - 1;
            m->seek (4800);
            gErrors.clear();
            test::check (! m->startRecording() && gErrors.size() == 1 && gErrors.back().contains ("No track is armed") && m->position() == 4800,
                         "with no inputs and nothing armed, REC says no track is armed, and the playhead stays");
            m->session.setTrackArm (keys, true, error);
            m->session.setTrackArm (voice, true, error);
            gErrors.clear();
            test::check (! m->startRecording() && ! m->isRecording() && gErrors.size() == 1 && gErrors.back().contains ("no input channels"),
                         "with audio and MIDI armed and no inputs, REC is refused");
            m->session.setTrackArm (voice, false, error);
            gErrors.clear();
            test::check (m->startRecording() && m->isRecording() && gErrors.empty(), "with only a MIDI track armed and no inputs, REC starts");
            // the blocks of a device with no input channels
            const auto run = [&m] (int blocks)
            {
                std::vector<float> outL (64, 0.0f), outR (64, 0.0f);
                float* out[2] = { outL.data(), outR.data() };
                for (int i = 0; i < blocks; ++i)
                    m->io.deviceBlock (nullptr, 0, out, 2, 64);
            };
            m->handleIncomingMidiMessage (nullptr, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
            run (160);
            m->handleIncomingMidiMessage (nullptr, juce::MidiMessage::noteOff (1, 60));
            run (160);
            // a block while the start is under way: it is counted, but a take without audio lost no samples by it
            m->setFilesOpeningForChecks (true);
            std::vector<float> outL (64, 0.0f), outR (64, 0.0f);
            const float* none[1] = { nullptr };
            float* out[2] = { outL.data(), outR.data() };
            m->io.deviceBlock (none, 0, out, 2, 64);
            m->setFilesOpeningForChecks (false);
            test::check (m->recorderForChecks().samplesSkippedWhileOpening() == 64, "a block during the start is counted");
            if (m->isRecording())
                m->toggleRecord();
            const auto& clips = m->session.tracks[(size_t) keys]->midiClips;
            test::check (gErrors.empty() && clips.size() == 1 && clips[0].notes.size() == 1 && clips[0].notes[0].pitch == 60,
                         test::fmt ("and the stop places the note played as a MIDI clip (%zu clips)", clips.size()));
            // somewhere in the first block after the playhead's 4800, and earlier by the output's latency of 50: the input's 100 is no part of it
            const double at = clips.empty() || clips[0].notes.empty() ? -1.0
                            : m->session.tempo.beatsToSamples (m->session.tempo.samplesToBeats ((double) clips[0].start) + clips[0].notes[0].startBeat);
            test::check (at >= 4749.0 && at <= 4750.0 + 64.0, test::fmt ("where it was heard: in the 64 samples from 4750 (%.1f)", at));
        }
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

    // The loop is closed: what the device plays comes back on input 1 after the latencies it reports, as from a player who is exactly in time. So
    // whatever is played at a beat must be recorded at that beat, wherever in the session a plugin is late.
    std::printf ("     A closed loop: the metronome, the music and a take of either are on the beat, whichever chain is late\n");
    {
        const auto settings18 = tempFolder().getChildFile ("loop18.xml");
        constexpr int kBeat = 24000, kIn = 100, kOut = 50;
        const auto music = []
        {
            juce::AudioBuffer<float> b (2, 60000);
            b.clear();
            for (int ch = 0; ch < 2; ++ch)
                juce::FloatVectorOperations::fill (b.getWritePointer (ch, kBeat), 0.4f, 60000 - kBeat);
            auto file = tempFolder().getChildFile ("music18.wav");
            file.deleteFile();
            std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
            auto writer = juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
            writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            return file;
        }();
        // runs the device for `frames` frames with its output fed back; returns what was heard (the left output)
        const auto closedLoop = [] (MainComponent& w, int frames)
        {
            constexpr int kBlock = 128;   // shorter than the way back, so a block's input is already played
            std::vector<float> heard ((size_t) (kIn + kOut), 0.0f);
            for (int at = 0; at < frames; at += kBlock)
            {
                float left[kBlock] {}, right[kBlock] {};
                std::vector<float> in (heard.end() - (kIn + kOut), heard.end() - (kIn + kOut) + kBlock), silent ((size_t) kBlock, 0.0f);
                const float* inPtr[4] = { in.data(), silent.data(), silent.data(), silent.data() };
                float* outPtr[2] = { left, right };
                w.io.deviceBlock (inPtr, 4, outPtr, 2, kBlock);
                heard.insert (heard.end(), left, left + kBlock);
            }
            heard.erase (heard.begin(), heard.begin() + kIn + kOut);
            return heard;
        };
        const auto onset = [] (const float* data, int from, int to)
        {
            for (int i = from; i < to; ++i)
                if (std::abs (data[i]) > 0.01f)
                    return i;
            return -1;
        };
        struct Late { const char* where; bool track, master, monitor; int total; };
        for (const auto& late : { Late { "no chain", false, false, false, 0 }, Late { "a track's chain", true, false, false, 64 }, Late { "the master chain", false, true, false, 64 },
                                  Late { "the monitor chain", false, false, true, 64 }, Late { "all three", true, true, true, 192 } })
            for (const bool click : { false, true })
            {
                settings18.deleteFile();
                settings18.getSiblingFile ("monitor.xml").deleteFile();
                auto w = makeWindow (true, settings18);
                juce::String error;
                bool built = true;
                w->session.addEmptyTrack ("Take");
                built = built && w->session.setTrackArm (0, true, error) && w->session.setTrackInput (0, 0, -1, error);
                w->session.tracks[0]->monitor = MonitorMode::Off;   // else the loop feeds itself
                if (! click)
                    w->addTracks ({ music.getFullPathName() });
                w->session.addEmptyTrack ("Late");
                if (late.track) built = built && w->session.addPlugin ((int) w->session.tracks.size() - 1, "test delay", -1, error);
                if (late.master) built = built && w->session.addMasterPlugin ("test delay", -1, error);
                if (late.monitor) built = built && w->session.addMonitorPlugin ("test delay", -1, error);
                w->session.metronomeOn = click;
                w->setDeviceForTest (fakeDevice (48000.0, kIn, kOut));
                w->seek (0);
                built = built && w->startRecording();
                test::check (built, juce::String ("a take with latency in ") + late.where + ": " + error);
                const auto heard = closedLoop (*w, 384 * 128);
                w->stopRecording();
                const char* what = click ? "the metronome" : "the music";
                const int at = onset (heard.data(), kBeat / 2, (int) heard.size());
                test::check (std::abs (at - kBeat - late.total) <= 1, test::fmt ("%s's beat 2 is heard %d samples late with latency in %s (wanted %d)", what, at - kBeat, late.where, late.total));
                const auto& clips = w->session.tracks[0]->clips;
                const int file = clips.empty() || clips[0].audio == nullptr ? -1 : onset (clips[0].audio->getReadPointer (0), kBeat / 2, clips[0].audio->getNumSamples());
                const int placed = file < 0 ? -1 : (int) (clips[0].start + file - clips[0].offset);
                test::check (std::abs (placed - kBeat) <= 1, test::fmt ("and a take of %s has it at sample %d, on the beat (latency in %s)", what, placed, late.where));
            }

        // the count-in is as late as the music that follows it, and its last click is not lost when that is later than the click itself (300 bpm)
        for (const int samples : { 64, 12000 })
        {
            settings18.deleteFile();
            settings18.getSiblingFile ("monitor.xml").deleteFile();
            auto w = makeWindow (true, settings18);
            juce::String error;
            w->session.addEmptyTrack ("Take");
            bool built = w->session.setTrackArm (0, true, error) && w->session.setTrackInput (0, 0, -1, error) && w->editor.setTempo (0.0, 300.0, error);
            constexpr int kFast = 9600;
            test::addStandIn (w->session.catalog, "Late Track", samples);
            built = built && w->session.addPlugin (0, "Late Track", -1, error) && w->session.addMonitorPlugin ("test delay", -1, error);
            w->session.metronomeOn = true;
            w->settings.countInBars = 1;
            w->setDeviceForTest (fakeDevice (48000.0, kIn, kOut));
            w->seek (4 * kFast);
            test::check (built && w->startRecording(), "a take with a count-in and a late chain: " + error);
            const auto heard = closedLoop (*w, 512 * 128);
            w->stopRecording();
            juce::String wrong;
            for (int beat = 0; beat < 5; ++beat)   // four of the count-in, then the first of the take
            {
                const int wanted = beat * kFast + samples + 64;
                const int from = juce::jmax (0, wanted - 1000), at = onset (heard.data(), from, juce::jmin (wanted + 1000, (int) heard.size()));
                // the take's first beat fades in with the transport's start, so it is heard some samples later
                if (at < 0 || at - wanted < -1 || at - wanted > (beat == 4 ? 60 : 1))
                    wrong << " beat " << beat << " at " << at << " not " << wanted;
            }
            test::check (wrong.isEmpty(), "the count-in and the metronome after it keep one beat with " + juce::String (samples) + " samples of latency" + wrong);
        }

        // over a loop's wrap in the middle of a click, and after a locate, the click stays where it is with no latency, only later
        std::vector<float> heardBy[2];
        for (const bool isLate : { false, true })
        {
            settings18.deleteFile();
            settings18.getSiblingFile ("monitor.xml").deleteFile();
            auto w = makeWindow (true, settings18);
            juce::String error;
            w->session.addEmptyTrack ("Empty");
            test::check (! isLate || (w->session.addPlugin (0, "test delay", -1, error) && w->session.addMasterPlugin ("test delay", -1, error)), "a late track and master " + error);
            w->session.metronomeOn = true;
            w->session.loopOn = true;
            w->session.loopStart = 0;
            w->session.loopEnd = kBeat + 300;
            w->setDeviceForTest (fakeDevice());
            w->seek (0);
            w->togglePlay();
            auto& heard = heardBy[isLate ? 1 : 0];
            heard = closedLoop (*w, 300 * 128);
            w->seek (12000);
            const auto after = closedLoop (*w, 200 * 128);
            heard.insert (heard.end(), after.begin(), after.end());

            // a locate in the middle of a click: what of it is still on its way is dropped with the tracks' own delayed audio
            w->seek (kBeat - 100);
            const auto click = closedLoop (*w, 3 * 128);
            w->seek (12000);
            const auto quiet = closedLoop (*w, 80 * 128);
            const auto loud = [] (const std::vector<float>& x, size_t from) { float most = 0.0f; for (size_t i = from; i < x.size(); ++i) most = juce::jmax (most, std::abs (x[i])); return most; };
            test::check (loud (click, 0) > 0.05f && loud (quiet, 128) == 0.0f, test::fmt ("after a locate out of a click there is no rest of it (%.4f)", loud (quiet, 128)));
        }
        const auto differs = [&heardBy] (int from, int to)
        {
            float most = 0.0f;
            for (int i = from; i < to; ++i)
                most = juce::jmax (most, std::abs (heardBy[1][(size_t) (i + 128)] - heardBy[0][(size_t) i]));
            return most;
        };
        const auto loudest = [&heardBy] (int from, int to)
        {
            float most = 0.0f;
            for (int i = from; i < to; ++i) most = juce::jmax (most, std::abs (heardBy[0][(size_t) i]));
            return most;
        };
        test::check (loudest (kBeat, kBeat + 1000) > 0.2f && differs (1000, 38000) < 1.0e-5f, test::fmt ("a click that the loop's wrap cuts is the same with a late chain, only later (%.6f apart)", differs (1000, 38000)));
        test::check (loudest (50000, 51000) > 0.1f && differs (39500, 63000) < 1.0e-5f, test::fmt ("and so are the clicks after a locate (%.6f apart)", differs (39500, 63000)));

        // playing goes on until the last sample has come out of the master chain and the monitor chain
        for (const bool monitor : { false, true })
        {
            settings18.deleteFile();
            settings18.getSiblingFile ("monitor.xml").deleteFile();
            auto w = makeWindow (true, settings18);
            juce::String error;
            w->addTracks ({ makeDcWav ("end18.wav", 0.5f, 4800).getFullPathName() });
            const bool built = monitor ? w->session.addMonitorPlugin ("test delay", -1, error) : w->session.addMasterPlugin ("test delay", -1, error);
            w->setDeviceForTest (fakeDevice());
            w->seek (0);
            w->togglePlay();
            const auto heard = closedLoop (*w, 64 * 128);
            test::check (built && ! w->isPlaying() && w->position() == 4864 && std::abs (heard[4800 + 32]) > 0.1f,
                         test::fmt ("the end of the audio waits for the %s chain: stopped at %d, and sample 4832 is %.2f", monitor ? "monitor" : "master", (int) w->position(), heard[4800 + 32]));
        }
        {
            settings18.deleteFile();
            settings18.getSiblingFile ("monitor.xml").deleteFile();
            auto w = makeWindow (true, settings18);
            w->addTracks ({ makeDcWav ("end18.wav", 0.5f, 4800).getFullPathName() });
            w->addMonitorPlugin ("test delay");
            w->setMonitorBypassed (true);
            w->setDeviceForTest (fakeDevice());
            w->seek (0);
            w->togglePlay();
            closedLoop (*w, 8 * 128);
            w->setMonitorBypassed (false);
            closedLoop (*w, 64 * 128);
            test::check (! w->isPlaying() && w->position() == 4864, test::fmt ("and for a monitor chain that is switched on while it plays: stopped at %d", (int) w->position()));
            // the timer refreshes the strip 30 times a second: with nothing changed it must not take the lock, or the callback misses blocks
            juce::WaitableEvent held, release;
            bool waited = true;
            std::thread holder ([&]
            {
                const juce::ScopedLock sl (w->session.lock);
                held.signal();
                waited = ! release.wait (2000);
            });
            held.wait();
            w->refreshMonitorStrip();
            release.signal();
            holder.join();
            test::check (! waited, "a refresh of an unchanged monitor strip does not wait for the session's lock");
        }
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
            // a clean window: a monitor chain that an earlier check left would place the note before 0, where it is dropped, if the clock moves on by a millisecond
            auto w = makeCleanWindow();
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
            // a quick close, one that ends within the grace: a message posted just before the stop has not run when it returns; no overlay;
            // the take is placed. The grace is a minute and the close 300 ms, so what is tested is the rule and not how fast the disk is
            auto w = armedWindow();
            w->closeDelayForTest (300);
            test::check (w->slowAfterForChecks() == 100, "a close is slow after 100 ms");
            w->slowAfterForTest (60000);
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
