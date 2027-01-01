// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The audio device and recording.

#include "MainComponentShared.h"

namespace olympus::gui
{
// ---- the audio device ----------------------------------------------------------------------------------------------------------
std::vector<MainComponent::InputChoice> MainComponent::inputChoices (const DeviceState& state)
{
    std::vector<InputChoice> out;
    // The recorder meters and records the first Recorder::kMaxInputs device inputs, so the menu stops there too (an input past them is
    // refused by the recorder with its own reason, and the AUDIO dialog offers no more than this).
    const int highest = juce::jmin (state.activeInputs.getHighestBit(), Recorder::kMaxInputs - 1);
    for (int i = 0; i <= highest; ++i)
    {
        if (! state.activeInputs[i])
            continue;
        // the device's own name for the input, when it has one ("In 3: Guitar"); the number is the device's, as the take records it
        const auto name = i < state.inputNames.size() ? state.inputNames[i].trim() : juce::String();
        out.push_back ({ "In " + juce::String (i + 1) + (name.isNotEmpty() ? ": " + name : juce::String()), i, -1 });
        if (i + 1 < Recorder::kMaxInputs && state.activeInputs[i + 1])
            out.push_back ({ "In " + juce::String (i + 1) + "+" + juce::String (i + 2), i, i + 1 });
    }
    return out;
}

juce::String MainComponent::deviceSummary() const
{
    if (! device.running)
        return "no audio device";
    return "IN: " + (device.inputs > 0 && device.inputName.isNotEmpty() ? device.inputName : juce::String ("none"))
           + " / OUT: " + (device.outputs > 0 && device.outputName.isNotEmpty() ? device.outputName : juce::String ("none"))
           + " / " + juce::String (device.rate / 1000.0, 1) + " kHz / " + juce::String (device.bufferSize) + " smp";
}

double MainComponent::roundTripMs() const
{
    if (! device.running || device.rate <= 0.0)
        return 0.0;
    return 1000.0 * (double) (device.inputLatency + device.outputLatency) / device.rate;
}

// The device as the device manager has it now: running, its names, rate, buffer and active channels, and its latencies.
void MainComponent::readDevice()
{
    if (! opts.audioDevice)
        return; // the checks set their device (setDeviceForTest); there is no device manager to read
    DeviceState state;
    if (auto* current = deviceManager.getCurrentAudioDevice())
    {
        const auto setup = deviceManager.getAudioDeviceSetup();
        state.running = current->isPlaying();
        state.inputName = setup.inputDeviceName;
        state.outputName = setup.outputDeviceName;
        state.rate = current->getCurrentSampleRate();
        state.bufferSize = current->getCurrentBufferSizeSamples();
        state.activeInputs = current->getActiveInputChannels();
        state.inputNames = current->getInputChannelNames();
        state.inputs = state.activeInputs.countNumberOfSetBits();
        state.outputs = current->getActiveOutputChannels().countNumberOfSetBits();
        state.inputLatency = current->getInputLatencyInSamples();
        state.outputLatency = current->getOutputLatencyInSamples();
    }
    device = state;
    deviceRate = state.running ? state.rate : 0.0;
    // always in the log: a silent session is read from here (was a device opened, at which rate, with how many outputs)
    diag.write ("device: " + (deviceManager.getCurrentAudioDevice() == nullptr ? juce::String ("NONE") : state.outputName + " / in " + state.inputName)
                + " running=" + juce::String (state.running ? 1 : 0) + " rate=" + juce::String (state.rate) + " buffer=" + juce::String (state.bufferSize)
                + " outs=" + juce::String (state.outputs) + " ins=" + juce::String (state.inputs));
}

// A change of the device (the AUDIO dialog, or the device going away): the new state is read and kept, and a take that cannot go on ends.
// Message thread. The session takes the device's rate (Session::adoptRate): nothing when no device runs. A project's audio is converted once
// and the playhead keeps its place in seconds; the undo steps are cleared, since they hold the old rate.
void MainComponent::adoptDeviceRate()
{
    if (deviceRate <= 0.0)
        return;
    const double before = session.sampleRate;
    juce::String error;
    if (! session.adoptRate (deviceRate, error))
    {
        showError (error);
        return;
    }
    if (session.sampleRate == before)
        return;
    editor.clearUndo();
    // The playhead goes to the same moment in seconds at the new rate, read again now rather than before the (slow) conversion, which may
    // have left the transport further on. It is put in with a compare-exchange and retried while a block still being built moves it: that
    // advance only takes effect from the value the block loaded, so this store is not swallowed by it, and the scale is never taken from a
    // position that is already past. Message thread only; the callback never waits here.
    if (before > 0.0)
    {
        const auto scaledFrom = [this, before] (juce::int64 from)
        { return (juce::int64) std::llround ((double) from * session.sampleRate / before); };
        bool landed = false;
        for (int attempt = 0; attempt < 16 && ! landed; ++attempt)
        {
            const juce::int64 current = source.position.load();
            juce::int64 expected = current;
            landed = source.position.compare_exchange_strong (expected, scaledFrom (current));
        }
        if (! landed)   // a block kept moving the playhead while the retries ran out: the store goes in regardless. The device's rate wins
                        // over a seek that lands in the same moment here — a start redefines where the playhead is (the same second at the
                        // new rate), so the position it overtakes is not one anyone meant to keep. Nothing else puts it right.
            source.position.store (scaledFrom (source.position.load ()));
    }
    refreshNow();
}

void MainComponent::deviceChanged()
{
    readDevice();
    saveAudioState();
    updateTransport();
    repaint();
}

std::optional<juce::AudioDeviceManager::AudioDeviceSetup> MainComponent::inputsSwitchedOn (const juce::AudioDeviceManager::AudioDeviceSetup& now, const juce::String& last, int deviceInputs)
{
    if (now.inputDeviceName.isEmpty() || now.inputDeviceName == last || deviceInputs <= 0) return std::nullopt;
    // channels the user chose stay; the device manager's own default is as many as the device before had (none at first, one after a mono one)
    const int wanted = juce::jmin (2, deviceInputs), have = now.inputChannels.countNumberOfSetBits();
    if (now.useDefaultInputChannels ? have >= wanted : have > 0) return std::nullopt;
    auto on = now;
    on.useDefaultInputChannels = false;
    on.inputChannels.setRange (0, wanted, true);
    return on;
}

void MainComponent::switchOnInputs()
{
    if (auto* current = opts.audioDevice ? deviceManager.getCurrentAudioDevice() : nullptr)
    {
        const auto setup = deviceManager.getAudioDeviceSetup();
        const auto on = inputsSwitchedOn (setup, std::exchange (lastInputDevice, setup.inputDeviceName), current->getInputChannelNames().size());
        if (on)
            if (const auto error = deviceManager.setAudioDeviceSetup (*on, true); error.isNotEmpty()) showError ("The inputs of '" + on->inputDeviceName + "' could not be switched on: " + error);
    }
}

void MainComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    switchOnInputs();
    deviceChanged();
    if (opts.audioDevice)
        enableMidiInputs();   // the device list may have changed: a new MIDI input is switched on too
}

// Every MIDI input the device manager lists is switched on, so a keyboard plugged in later is heard after the list changes (changeListenerCallback).
void MainComponent::enableMidiInputs()
{
    for (const auto& info : juce::MidiInput::getAvailableDevices())
        deviceManager.setMidiInputDeviceEnabled (info.identifier, true);
}

// MIDI thread. A channel message (two or three bytes) goes into the input FIFO with its arrival time: the
// producers are the MIDI threads (several devices at once), so they take the FIFO's producer lock; the audio thread takes none. Nothing is
// allocated here.
void MainComponent::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message)
{
    const auto* d = message.getRawData();
    const int size = message.getRawDataSize();
    if (d == nullptr || size < 2 || size > 3)
        return;
    const int kind = d[0] & 0xF0;
    if (kind < 0x80 || kind > 0xE0)   // notes, controllers, both pressures, program changes and bends; no system message
        return;
    const std::uint8_t data2 = size == 3 ? d[2] : 0;
    const juce::SpinLock::ScopedLockType producer (session.inputMidiLock);
    session.inputMidiFifo.push (MidiFifo::MidiEvent { d[0], d[1], data2, 0, juce::Time::getMillisecondCounterHiRes() });
}

// The device's settings as XML text, saved with the other settings, so the device comes back as it was chosen.
void MainComponent::saveAudioState()
{
    if (auto xml = deviceManager.createStateXml())
        settings.audioDeviceState = xml->toString();
    settings.saveShared (opts.settingsFile);
}

void MainComponent::setDeviceForTest (const DeviceState& state)
{
    device = state;
    deviceRate = state.running ? state.rate : 0.0;
    io.prepareScratch (state.bufferSize);
    if (state.running && state.rate > 0.0)
        recorder.prepare (state.rate, state.bufferSize, state.activeInputs);
    updateTransport();
}

void MainComponent::showAudioSettings()
{
    if (! audioDialog)
    {
        // the inputs the dialog may switch on are exactly the ones the recorder meters and the IN menu offers (Recorder::kMaxInputs), so no
        // input can be chosen that a take then refuses
        // the MIDI input switches are shown too (showMidiInputOptions): the keyboards a MIDI track records from are chosen here
        audioDialog = std::make_unique<AudioDialog> (std::make_unique<juce::AudioDeviceSelectorComponent> (deviceManager, 0, Recorder::kMaxInputs, 0, 2, true, false, false, false));
        audioDialog->setLookAndFeel (&look);
        audioDialog->centreAroundComponent (this, audioDialog->getWidth(), audioDialog->getHeight());
    }
    audioDialog->setVisible (true);
    audioDialog->toFront (true);
}

// The IN menu of a track: the device's inputs, one at a time or in pairs, and the choice goes to the track (not an undo step).
void MainComponent::showInputMenu (int track)
{
    if (refusedByRender()) return;
    if (! juce::isPositiveAndBelow (track, (int) session.tracks.size())) return;
    const auto& current = *session.tracks[(size_t) track];
    juce::PopupMenu menu;
    const auto choices = inputChoices (device);
    if (! device.running)
        menu.addItem ("No audio device: choose the input with Audio", false, false, nullptr);
    else if (choices.empty())
        menu.addItem ("The device has no active input", false, false, nullptr);
    for (const auto& c : choices)
        menu.addItem (c.label, true, c.left == current.inputLeft && c.right == current.inputRight,
                      [safe = juce::Component::SafePointer<MainComponent> (this), track, c]
        {
            if (safe == nullptr) return;
            juce::String error;
            if (! safe->session.setTrackInput (track, c.left, c.right, error)) safe->showError (error);
            safe->requestRefresh();
        });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&arrange));
}

// ---- recording ------------------------------------------------------------------------------------------------------------------
juce::File MainComponent::recordingFolder() const
{
    if (opts.recordings != juce::File())
        return opts.recordings;
    const auto name = juce::File::createLegalFileName (session.name);
    if (session.projectFile != juce::File())
        return session.projectFile.getParentDirectory().getChildFile (name + " Recordings");
    const auto stamp = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M.%S");
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Olympus Recordings").getChildFile (name + " " + stamp);
}

// The latency the takes are placed earlier by: the device's input and output latency, the extra latency in the settings, the monitor
// chain's (what is heard late) and the mix's: the longest track chain's (the tracks are delayed to line up with it,
// Session::updateLatenciesLocked) and the master chain's. Fixed at REC, so the take lines up with what was heard then.
void MainComponent::setTakeLatency()
{
    const int chains = session.mixLatency();
    takeLatency = (juce::int64) device.inputLatency + device.outputLatency + settings.extraLatencySamples + session.monitorLatency() + chains;
    // a MIDI take is heard through the outputs, not the audio inputs: the input latency is not in its placement
    takeMidiLatency = (juce::int64) device.outputLatency + settings.extraLatencySamples + session.monitorLatency() + chains;
}

bool MainComponent::startRecording()
{
    if (recorder.isRecording())
        return true;
    // the last take's files are still being closed (a slow disk): the next take waits for them, as Recorder::start refuses it
    if (closingTake)
    {
        showError ("The last take is still being written: wait for it to be placed.");
        return false;
    }
    // A render holds the session's lock for its whole run, and the set-up below waits for it three times (the take's latency, the session's
    // prepare, the transport's copy): refused like every other action that runs while a render does (refuseWhileBusy).
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return false;
    }
    juce::String error;
    // only an armed audio track needs inputs: a MIDI track records a keyboard (beginRecording)
    bool audioArmed = false;
    {
        const juce::ScopedLock sl (session.lock);
        for (const auto& t : session.tracks)
            audioArmed = audioArmed || (t->armed && ! t->isMidi && ! t->isBus());
    }
    if (! device.running)
        error = "No audio device is running: choose the input and output device with Audio.";
    else if (device.inputs == 0 && audioArmed)
        error = device.inputName.isEmpty() ? juce::String ("The audio device has no input channels: choose an input device with Audio.")
                                           : "All input channels of '" + device.inputName + "' are off: switch one on with Audio.";
    if (error.isNotEmpty())
    {
        showError (error);
        return false;
    }
    // Punch (F5): the range is fixed now and the transport is moved to two bars before its start (at the tempo there), so the take has a head
    // to hear; the take records from there, and the stop trims it to the range. The seek comes before the take starts (a take refuses it).
    takePunch.reset();
    {
        const juce::ScopedLock sl (session.lock);
        if (session.punchOn && session.punchEnd > session.punchStart)
            takePunch = std::make_pair (session.punchStart, session.punchEnd);
    }
    // Loop recording (F8): decided now and fixed for the take. Each pass of the loop becomes a take, so it needs layers, and the loop is not
    // recorded with a punch (the punch trims a take to its range; a loop has no such range). Its loop points are the take's own.
    takeLoop.reset();
    juce::int64 loopStartAtRec = 0, loopEndAtRec = 0;
    bool loopRec = false, layeredAtRec = false;
    {
        const juce::ScopedLock sl (session.lock);
        loopRec = session.loopOn && session.loopEnd > session.loopStart && ! takePunch.has_value();
        loopStartAtRec = session.loopStart;
        loopEndAtRec = session.loopEnd;
        layeredAtRec = session.layered;
    }
    if (loopRec && ! layeredAtRec)
    {
        // refused before the playhead moves, so it is where it was
        takePunch.reset();
        showError ("Loop recording needs layered clips (the lane menu's Layered clips): each pass is a take on top of the last.");
        return false;
    }
    // where the playhead was before the pre-roll seek: a refusal after the seek puts it back there
    const auto heldPosition = position();
    if (takePunch.has_value())
    {
        // two bars of the meter in force at the punch-in, before it
        const double punchBeat = session.tempo.samplesToBeats ((double) takePunch->first);
        const double preRollBeats = std::max (0.0, punchBeat - 2.0 * session.tempo.beatsPerBarAt (punchBeat));
        seek ((juce::int64) std::llround (session.tempo.beatsToSamples (preRollBeats)));
    }
    else if (loopRec && (heldPosition < loopStartAtRec || heldPosition >= loopEndAtRec))
    {
        // the take begins inside the loop: the playhead is moved to its start first, as the punch's pre-roll does
        seek (loopStartAtRec);
    }
    if (loopRec)
        takeLoop = std::make_pair (loopStartAtRec, loopEndAtRec);
    takeFrom = position();
    setTakeLatency();
    syncTransport();
    session.prepare (false);
    // the audio thread reads the take's loop points with loopRecording: they are stored before the recorder starts (beginRecording)
    source.takeLoopStart.store (loopStartAtRec);
    source.takeLoopEnd.store (loopEndAtRec);
    source.loopRecording.store (loopRec);
    // recordStarting: the blocks that arrive until the files are open are counted as skipped, not written. Recorder::start clears this
    // take's start and its counters and raises the flag itself, after the clear and before it opens the files, so a block counted in the
    // window is not erased by the count; it is let go of here, once the take began or was refused.
    if (! beginRecording (recorder, session, recordingFolder(), device.rate, error, &recordStarting))
    {
        recordStarting = false;
        takePunch.reset();
        takeLoop.reset();
        source.loopRecording.store (false);
        seek (heldPosition);
        showError (error);
        return false;
    }
    if (settings.countInBars > 0)
    {
        // The count-in (F5): a copy of the session's tempo reduced to the tempo at the record position, from beat 0. The map is written
        // before countInLeft is stored (which the audio thread reads first), and not while the audio thread is inside the click.
        const int bars = juce::jlimit (1, 2, settings.countInBars);
        TempoMap clickMap;
        {
            const juce::ScopedLock sl (session.lock);
            clickMap = session.tempo;
        }
        const double bpm = clickMap.bpmAtBeat (clickMap.samplesToBeats ((double) takeFrom));
        clickMap.points.assign (1, TempoPoint { 0.0, bpm });
        // and the metre in force there, from bar 1: the clicks count its beats and accent its bar
        const MeterPoint meter = clickMap.meterAtBeat (clickMap.samplesToBeats ((double) takeFrom));
        clickMap.meters.assign (1, MeterPoint { 1, meter.numerator, meter.denominator });
        const double beatsPerBar = TempoMap::beatsPerBarOf (meter);
        const auto total = (juce::int64) std::llround (clickMap.beatsToSamples (bars * beatsPerBar));
        // The wait is bounded (500 ms of one-millisecond sleeps). The audio thread sets countInReading only inside the one callback that
        // reads the map, so an expiry cannot normally happen; if it does, the take is stopped and REC is refused.
        int waited = 0;
        while (source.countInReading.load() && waited < 500)
        {
            juce::Thread::sleep (1);
            ++waited;
        }
        if (source.countInReading.load())
        {
            recordStarting = false;
            stopRecording();
            takePunch.reset();
            seek (heldPosition);
            showError ("The audio device did not answer: try REC again.");
            return false;
        }
        source.countInMap = clickMap;
        source.countInDelay = (juce::int64) session.mixLatency() + session.monitorLatency();
        source.countInTotal = total;
        source.countInLeft.store (total);
        source.countInTail.store (source.countInDelay);
    }
    source.playing = true;
    session.recording = true;
    recordStarting = false;
    session.dirty = true;   // a take's WAV is on disk from its first block: the project is dirty now, so a quit asks and the autosave runs
    {
        const juce::ScopedLock sl (session.lock);
        arrange.recordingTracks.clear();
        takeMidiTracks.clear();
        for (int i = 0; i < (int) session.tracks.size(); ++i)
            if (session.tracks[(size_t) i]->armed)
            {
                arrange.recordingTracks.push_back (i);
                if (session.tracks[(size_t) i]->isMidi && ! session.tracks[(size_t) i]->isBus())
                    takeMidiTracks.push_back (i);
            }
    }
    arrange.recordingFrom = arrange.recordingTo = (double) takeFrom;
    updateTransport();
    return true;
}

void MainComponent::toggleRecord()
{
    if (recorder.isRecording()) stopRecording();
    else startRecording();
    updateTransport();
}

void MainComponent::runBehindOverlay (const std::function<void()>& job, const juce::String& text)
{
    struct Released
    {
        MainComponent& m;
        ~Released()
        {
            m.closingTake = false;
            m.loadingOverlay.setVisible (false);
            m.diag.loading.store (false);
            m.diag.heartbeatMs.store (juce::Time::getMillisecondCounterHiRes());   // the window answered: the watchdog's clock starts now
        }
    } released { *this };
    runPumpedIfSlow (job, slowAfterMs, [this, &text]
    {
        closingTake = true;
        juce::PopupMenu::dismissAllActiveMenus();   // the overlay cannot cover a menu, and its action would edit the session
        diag.loading.store (true);   // the freeze watchdog does not sample this wait (as for a load, Diagnostics.h)
        loadingOverlay.text = text;
        loadingOverlay.toFront (false);
        loadingOverlay.setVisible (true);
    });
}

// Ends the takes, waits for their files to be written, and places them: one undo step, the first clip selected and the view on it. A take
// that stopped with the device is kept as it is; `problem` is shown after.
void MainComponent::stopRecording (const juce::String& problem)
{
    if (! recorder.isRecording())
        return;
    source.countInTail.store (0);
    source.countInLeft.store (0);   // a stop during the count-in: the take has no frames, so it is no clip and no error
    source.playing = false;
    // the transport's position at the stop: a note still held ends there (finishRecordingTakes)
    const juce::int64 stopAt = position();
    // the MIDI take ends now, before the files close: what is played while a slow disk is written is not part of the take
    session.midiRecorder.stop();
    // Closing the files flushes the writers' FIFOs, which on a slow disk takes seconds: it runs on a worker, and if it is still running after
    // 100 ms the window shows that it is writing and keeps answering (closingTake holds the actions a project load holds). The takes are placed
    // after it returns, as before, so the caller sees a synchronous stop.
    const auto takes = recorder.stop ([this] (const std::function<void()>& job) { runBehindOverlay (job, "Writing the take"); });
    source.loopRecording.store (false);   // the take is over: the transport's wrap is its loop again, which is off while not recording
    session.recording = false;
    // the MIDI take's events are read here, on the message thread (MidiRecorder::stop, above, waited for a push in flight)
    std::vector<MidiRecorder::Event> midi;
    session.midiRecorder.drainAll (midi);
    const juce::int64 midiLost = session.midiRecorder.lostEvents();
    // where the take really began (the playhead of its first block, which stop() waited for) and how much of its head never got written
    // because the files were still opening. The first is -1 when no block with an input buffer ran, the second 0 when the window cost nothing.
    const juce::int64 heard = recorder.takeStartSample();
    const juce::int64 headSkipped = recorder.samplesSkippedWhileOpening();
    finishRecordingTakes (takes, heard, headSkipped, problem, midi, midiLost, stopAt);
}

void MainComponent::finishRecordingTakes (const std::vector<Recorder::Finished>& takes, juce::int64 heard, juce::int64 headSkipped,
                                          const juce::String& problem, const std::vector<MidiRecorder::Event>& midi, juce::int64 midiLost,
                                          juce::int64 stopAt)
{
    const juce::int64 start = heard >= 0 ? heard : takeFrom;
    const juce::int64 begin = juce::jmax ((juce::int64) 0, start - takeLatency);

    juce::String error;
    std::vector<ClipRef> placed;
    std::vector<MidiClipRef> placedMidi;
    // the audio takes and the MIDI clips are one undo step: the gesture is open over both
    {
        Editor::Gesture gesture (editor, "Record");
        // a loop take's passes are 100 ms at the least: a shorter pass is too little to hear (loopPasses drops it)
        const auto minPass = (juce::int64) std::llround (device.rate * 0.1);
        if (! finishRecording (takes, start, (int) takeLatency, editor, error, &placed, takePunch ? &*takePunch : nullptr,
                               takeLoop ? &*takeLoop : nullptr, minPass) && error.isEmpty())
            error = "A take could not be placed on its track.";
        if (! midi.empty())
        {
            TempoMap map;
            {
                const juce::ScopedLock sl (session.lock);
                map = session.tempo;
            }
            juce::String midiError;
            const juce::int64 wrapAt = takeLoop ? takeLoop->second : -1;
            if (! finishMidiRecording (midi, stopAt, takeMidiLatency, takeMidiTracks, map, editor, midiError, &placedMidi, takePunch ? &*takePunch : nullptr, wrapAt) && error.isEmpty())
                error = midiError;
        }
    }
    takePunch.reset();
    takeLoop.reset();
    takeMidiTracks.clear();
    for (const auto& take : takes)
        if (take.frames > 0) { session.dirty = true; break; }   // a take that placed nothing changes nothing
    if (! placedMidi.empty())
        session.dirty = true;

    // the clips the takes actually became, in the order of the takes: not any clip that happens to start at the same sample, which would
    // win the selection when a take was skipped and scroll the view to a clip the user never recorded
    ClipRef first;
    {
        const juce::ScopedLock sl (session.lock);
        for (const auto& ref : placed)
            if (ref.valid() && juce::isPositiveAndBelow (ref.track, (int) session.tracks.size())
                && juce::isPositiveAndBelow (ref.clip, (int) session.tracks[(size_t) ref.track]->clips.size()))
            {
                first = ref;
                break;
            }
    }
    arrange.recordingFrom = arrange.recordingTo = -1.0;
    arrange.recordingTracks.clear();
    if (first.valid())
        arrange.selected = first;
    else if (! placedMidi.empty())
    {
        arrange.selectedMidi = placedMidi.front();   // a MIDI take: its clip is the one selected
    }
    arrange.scrollTo (begin);
    syncTransport();
    refreshNow();

    juce::StringArray problems;
    if (error.isNotEmpty()) problems.add (error);
    // the disk problems of the takes: the samples lost where the disk could not keep up (the largest of the takes, which hear the same blocks), and a file
    // whose writes failed (it keeps what was written)
    // Dropped frames are not written, so a lossy take is shorter by that much and what follows the loss sits that much early: no silence is
    // padded in. Several takes that lost samples name their tracks; the largest loss is the one reported by number.
    juce::int64 lost = 0;
    juce::StringArray lossTracks;
    juce::String largestTrack;
    for (const auto& take : takes)
    {
        const bool validTrack = juce::isPositiveAndBelow (take.track, (int) session.tracks.size());
        const juce::String trackName = validTrack ? session.tracks[(size_t) take.track]->name : ("Track " + juce::String (take.track + 1));
        if (take.lost > lost) { lost = take.lost; largestTrack = trackName; }
        if (take.lost > 0 && validTrack) lossTracks.add (trackName);
        if (take.failed) problems.add ("The take could not be written: " + take.file.getFullPathName());
    }
    // the MIDI events the take had no room for (MidiRecorder's ring): the notes after them are missing
    if (midiLost > 0)
        problems.add (juce::String (midiLost) + " MIDI events were lost because the take had no room for them: the notes they made are missing.");
    if (lost > 0)
    {
        const double ms = device.rate > 0.0 ? 1000.0 * (double) lost / device.rate : 0.0;
        const juce::String amount = juce::String (lost) + " samples (" + juce::String (ms, 0) + " ms) of the take";
        lossTracks.removeString (largestTrack);
        const juce::String where = lossTracks.size() > 0
            ? " on track '" + largestTrack + "' (the largest loss; the takes on " + lossTracks.joinIntoString (", ") + " lost some too)"
            : juce::String();
        problems.add (amount + where + " were lost because the disk could not keep up: the take is shorter by that much and what follows the loss sits that much early.");
    }
    // the head the start cost (the files opening, or the device's start guard): those frames of input were never pushed to the takes, so
    // the take begins where its first frame was written (named as a loss is, because it is one; nothing is padded in). A take of notes alone has no such frames: each note is placed by its own block.
    if (headSkipped > 0 && ! takes.empty())
    {
        const double ms = device.rate > 0.0 ? 1000.0 * (double) headSkipped / device.rate : 0.0;
        problems.add (juce::String (headSkipped) + " samples (" + juce::String (ms, 0) + " ms) at the head of the take were not written before the take could run: the take begins where its first frame was written.");
    }
    if (problem.isNotEmpty()) problems.add (problem);
    if (problems.size() > 0)
        showError (problems.joinIntoString ("\n"));
}

// The timer's part of a take: the strip grows from where it began to the playhead, and a device that stopped ends it. Also what the
// arrangement's meters show (the inputs of an armed track while the transport is stopped or recording).
void MainComponent::updateRecording()
{
    if (deviceStopped.exchange (false))
    {
        if (recorder.isRecording())
            stopRecording ("The audio device stopped while recording: the take was kept up to where it stopped.");
        readDevice();
        updateTransport();
    }
    if (! recorder.isRecording())
        return;
    const juce::int64 heard = recorder.takeStartSample();
    arrange.recordingFrom = (double) (heard >= 0 ? heard : takeFrom);
    arrange.recordingTo = (double) position();
    repaint ({ positionBox.getX() - 148, kRowC, 140, 28 });
}

// The engine report, on the timer (Diagnostics.h). It takes no lock: the callback's try-lock would miss a block now and then, the fault the
// report is there to count. A run is a play or record: the tick that first sees it asks for fresh engine stats and takes the baselines of
// the lock's misses and the callback's overruns (those counters are not zeroed: the log and the probe read them), and every figure of its
// report is what happened since. The worst FIFO fill is sampled on every tick of the run, so the stop report keeps it.
void MainComponent::updateEngineReport (double nowMs)
{
    const bool active = isPlaying() || recorder.isRecording();
    if (! active && ! engineRunning)
        return;
    if (diag.file == juce::File() || session.renderRunning())
        return;   // the checks and the probe keep no log; a render is not a run of the device's callback, so nothing is reported while it runs
    const bool starting = active && ! engineRunning;
    const bool stopping = ! active && engineRunning;
    const bool due = active && nowMs - engineReportAt >= 1000.0;
    if (! starting && ! stopping && ! due)
    {
        engineRunWorstFill = juce::jmax (engineRunWorstFill, recorder.ringFillPercent());
        return;
    }
    if (starting)
    {
        session.requestEngineStatsReset();
        engineRunMissed = session.missedBlocks.load();
        engineRunOverruns = diag.overruns.load();
        engineRunWorstFill = 0.0;
        engineRunning = true;
    }
    engineRunWorstFill = juce::jmax (engineRunWorstFill, recorder.ringFillPercent());
    EngineReport r;
    const auto figures = session.engineFigures();
    r.blocksTimed = figures.blocks;
    r.loadPercentAverage = 100.0 * figures.loadAverage;
    r.loadPercentPeak = 100.0 * figures.loadPeak;
    r.overBudgetBlocks = figures.overBudget;
    r.slowestNode = figures.slowestNode;
    const auto missedNow = session.missedBlocks.load();
    if (missedNow < engineRunMissed) engineRunMissed = missedNow;   // a reset under the run (a new project): count from there
    r.missedBlocks = missedNow - engineRunMissed;
    r.writtenAt = juce::Time::currentTimeMillis();
    r.project = session.projectFile.getFullPathName();
    const auto overrunsNow = diag.overruns.load();
    if (overrunsNow < engineRunOverruns) engineRunOverruns = overrunsNow;
    r.overruns = overrunsNow - engineRunOverruns;
    r.droppedSamples = recorder.samplesDropped();
    r.ringFillPercent = engineRunWorstFill;
    const auto file = diag.file.getSiblingFile ("engine.json");
    if (! writeEngineReport (file, r))
        diag.write ("engine report: cannot write " + file.getFullPathName());
    engineReportAt = nowMs;
    if (stopping)
        engineRunning = false;
}

// The master section, on the timer. The session's peaks are read here and only here (exchange resets them). They are read before the device's
// output ceiling, so an over shows on CLIP although the device is held at full scale.
void MainComponent::updateMaster (double nowMs)
{
    const float left = session.masterPeakL.exchange (0.0f), right = session.masterPeakR.exchange (0.0f);
    const float peak = juce::jmax (left, right);
    const float prevL = masterLeft.level, prevLH = masterLeft.hold;
    const float prevR = masterRight.level, prevRH = masterRight.hold;
    masterLeft.add ((float) dbOf (left));
    masterRight.add ((float) dbOf (right));
    if (peak >= 1.0f)
        clipLatched = true;             // a sample at or over full scale (0 dBFS): latched until clicked or a new project
    if (masterClipLamp.lit != clipLatched)
    {
        masterClipLamp.lit = clipLatched;
        masterClipLamp.repaint();
    }
    // the peak read-out: the highest peak of the last kMasterHoldMs, then the current one
    const float db = (float) dbOf (peak);
    if (db >= masterHoldDb || nowMs - masterHoldMs >= kMasterHoldMs)
    {
        masterHoldDb = db;
        masterHoldMs = nowMs;
    }
    const auto peakText = masterHoldDb <= -100.0f ? juce::String ("-inf dB") : juce::String (masterHoldDb, 1) + " dB";
    if (masterPeakLabel.getText() != peakText)
        masterPeakLabel.setText (peakText, juce::dontSendNotification);
    // the live loudness: atomics only, written by the audio thread, so no lock here
    const auto lufsText = [] (double lufs)
    {
        return lufs <= -119.5 ? juce::String ("-inf") : juce::String (lufs, 1);
    };
    const auto liveText = "M " + lufsText (session.liveLoudness.momentaryLufs()) + "  S " + lufsText (session.liveLoudness.shortTermLufs())
                          + "  I " + lufsText (session.liveLoudness.integratedLufs()) + " LUFS";
    if (liveLoudnessLabel.getText() != liveText)
        liveLoudnessLabel.setText (liveText, juce::dontSendNotification);
    updateMasterFader();
    if (std::abs (masterLeft.level - prevL) > 1e-4f || std::abs (masterLeft.hold - prevLH) > 1e-4f
        || std::abs (masterRight.level - prevR) > 1e-4f || std::abs (masterRight.hold - prevRH) > 1e-4f)
        repaint (masterBarLeft.getUnion (masterBarRight).expanded (2.0f, 2.0f).toNearestInt()); // the meter's bars
}

void MainComponent::clearMasterClip()
{
    clipLatched = false;
    masterClipLamp.lit = false;
    masterClipLamp.repaint();
    mixer.clearMasterClip();
}

// The fader shows the session's gain (undo, a project, the server): it is not moved while the user drags it, and not while a block or a render
// holds the lock (the next tick looks again).
void MainComponent::updateMasterFader()
{
    if (masterFader.isMouseButtonDown())
        return;
    const auto rev = session.revision.load (std::memory_order_acquire);
    if (rev == lastMasterRevision)
        return;
    const juce::ScopedTryLock sl (session.lock);
    if (! sl.isLocked())
        return;
    lastMasterRevision = rev;
    // within 0.05 dB is the same gain: the slider snaps to its interval (0.01), and a tighter test would set it again on every tick
    if (std::abs (masterFader.getValue() - (double) session.masterDb) > 0.05)
    {
        masterFader.setValue (session.masterDb, juce::dontSendNotification);
        masterFader.setTooltip (masterTooltip (masterFader.getValue()));
    }
}

void MainComponent::refreshMasterFxButton()
{
    if (session.renderRunning())
        return;
    const auto rev = session.revision.load (std::memory_order_acquire);
    if (rev == lastMasterFxRevision)
        return;
    const juce::ScopedTryLock sl (session.lock);
    if (! sl.isLocked())
        return;
    lastMasterFxRevision = rev;
    const int n = (int) session.masterChain.size();
    const auto text = n > 0 ? ("FX (" + juce::String (n) + ")") : juce::String ("FX");
    if (masterFxButton.getButtonText() != text)
        masterFxButton.setButtonText (text);
    const bool lit = n > 0;
    if (masterFxButton.getToggleState() != lit)
        masterFxButton.setToggleState (lit, juce::dontSendNotification);
    juce::String tip;
    if (n == 0)
    {
        tip = "Master bus FX chain";
    }
    else
    {
        juce::StringArray names;
        for (const auto& s : session.masterChain)
            names.add (s->plugin + (s->instance == nullptr ? " (not installed)" : s->bypass ? " (bypassed)" : "") + slotWetSuffix (s->wet));
        tip = "Master bus FX chain: " + names.joinIntoString (", ");
    }
    if (masterFxButton.getTooltip() != tip)
        masterFxButton.setTooltip (tip);
}
} // namespace olympus::gui
