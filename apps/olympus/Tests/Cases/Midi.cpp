// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// MIDI clips, files, live input and the playback snapshot.

#include "../Support.h"

void midiAndSnapshotChecks()
{
    std::printf ("[59] MIDI: BasicSynth, MidiFifo, Editor MIDI CRUD + undo, processBlock/renderStems, XML v3 round-trip, and lock-free snapshot fallback\n");
    juce::String err;
    const auto dir = tempFolder().getChildFile ("midi");
    dir.deleteRecursively();
    dir.createDirectory();

    // 1. BasicSynth: polyphony, velocity scaling, ADSR release, sample-rate awareness, reset/allNotesOff
    {
        BasicSynth synth;
        synth.prepare (48000.0);
        juce::AudioBuffer<float> lo (2, 512), hi (2, 512);
        lo.clear();
        hi.clear();
        juce::MidiBuffer mLo, mHi;
        mLo.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 32), 0);
        mHi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 127), 0);
        synth.process (lo, mLo);
        const float magLo = lo.getMagnitude (0, 0, 512);
        synth.reset();
        test::check (synth.activeVoiceCount() == 0, "reset() clears all synth voices");
        synth.process (hi, mHi);
        const float magHi = hi.getMagnitude (0, 0, 512);
        test::check (magLo > 0.001f && magHi > magLo * 2.5f, "BasicSynth velocity scales output amplitude");
        test::check (synth.activeVoiceCount() == 1, "one active voice after NoteOn");

        // Polyphony & voice stealing past 16 voices
        juce::MidiBuffer chord;
        for (int n = 48; n < 66; ++n)
            chord.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100), 0);
        juce::AudioBuffer<float> chBuf (2, 256);
        chBuf.clear();
        synth.reset();
        synth.process (chBuf, chord);
        test::check (synth.activeVoiceCount() == BasicSynth::kMaxVoices, "BasicSynth caps active voices at 16 with voice stealing");

        // NoteOff and release decay to 0 voices
        synth.allNotesOff();
        juce::AudioBuffer<float> tail (2, 4096);
        juce::MidiBuffer empty;
        for (int i = 0; i < 4; ++i)
        {
            tail.clear();
            synth.process (tail, empty);
        }
        test::check (synth.activeVoiceCount() == 0, "allNotesOff lets voices decay cleanly to 0");

        // Sample-rate awareness: 96 kHz has half the phase increment per sample of 48 kHz
        BasicSynth s48, s96;
        s48.prepare (48000.0);
        s96.prepare (96000.0);
        juce::AudioBuffer<float> b48 (2, 4800), b96 (2, 4800);
        b48.clear();
        b96.clear();
        s48.process (b48, mHi);
        s96.process (b96, mHi);
        auto countZeroCrossings = [] (const juce::AudioBuffer<float>& b)
        {
            int zc = 0;
            const float* d = b.getReadPointer (0);
            for (int i = 1; i < b.getNumSamples(); ++i)
                if (d[i - 1] <= 0.0f && d[i] > 0.0f) ++zc;
            return zc;
        };
        const int z48 = countZeroCrossings (b48), z96 = countZeroCrossings (b96);
        test::check (z48 >= 20 && std::abs (z48 - 2 * z96) <= 2,
                     test::fmt ("BasicSynth is sample-rate aware (48k=%d cycles, 96k=%d cycles in 4800 samples)", z48, z96));
    }

    // 2. MidiFifo: push/pop/drain/capacity & live MIDI input into Session::processBlock
    {
        MidiFifo fifo;
        test::check (fifo.push (0x90, 64, 110, 12), "MidiFifo push succeeds");
        MidiFifo::MidiEvent ev;
        test::check (fifo.pop (ev) && ev.status == 0x90 && ev.data1 == 64 && ev.data2 == 110 && ev.sampleOffset == 12,
                     "MidiFifo pop returns exact event");
        test::check (! fifo.pop (ev), "empty MidiFifo pop returns false");

        for (int i = 0; i < MidiFifo::kCapacity - 1; ++i)
            fifo.push (0x90, (std::uint8_t) (i & 0x7F), 100, i);
        test::check (! fifo.push (0x90, 60, 100, 0), "full MidiFifo refuses extra event without corrupting ring");
        juce::MidiBuffer drained;
        const int got = fifo.drain (drained, 512);
        test::check (got == MidiFifo::kCapacity - 1 && ! drained.isEmpty(), "MidiFifo drain reads all queued events");

        Session s;
        const int t = s.addMidiTrack ("Live");
        test::check (s.setTrackArm (t, true, err), "arm MIDI track");
        s.liveMidiFifo.push (0x90, 60, 120, 4);
        juce::AudioBuffer<float> liveOut (2, 512);
        s.processBlock (liveOut, 0);
        test::check (liveOut.getMagnitude (0, 0, 512) > 0.001f, "liveMidiFifo triggers armed MIDI track in processBlock");
    }

    // 3. Editor MIDI clip/note CRUD + undo/redo + quantize + bounds validation
    {
        Session s;
        Editor ed (s);
        const int t = s.addMidiTrack ("Lead");
        test::check (t == 0 && s.tracks[0]->isMidi && std::abs (s.sampleRate - 44100.0) < 0.5
                     && std::abs (s.tempo.sampleRate - 44100.0) < 0.5 && s.tracks[0]->synth != nullptr,
                     "addMidiTrack sets isMidi, default 44100 Hz rate, tempo.sampleRate, and prepares synth");

        test::check (! ed.addMidiClip (0, 0, 0, "bad", err).valid(), "addMidiClip rejects zero length");
        err.clear();
        const auto ref = ed.addMidiClip (0, 0, 88200, "Melody", err);
        test::check (ref.valid() && s.tracks[0]->midiClips.size() == 1, "addMidiClip creates clip");
        test::check (ed.moveMidiClip (0, 0, 4410, err) && s.tracks[0]->midiClips[0].start == 4410, "moveMidiClip updates start");
        test::check (ed.resizeMidiClip (0, 0, 44100, err) && s.tracks[0]->midiClips[0].length == 44100, "resizeMidiClip updates length");

        test::check (ed.addMidiNote (0, 0, 0.0, 1.0, 128, 100, err) < 0, "addMidiNote rejects pitch > 127");
        err.clear();
        test::check (ed.addMidiNote (0, 0, 0.0, 1.0, 60, 0, err) < 0, "addMidiNote rejects velocity < 1");
        err.clear();
        const int n0 = ed.addMidiNote (0, 0, 0.12, 0.5, 60, 100, err);
        const int n1 = ed.addMidiNote (0, 0, 0.88, 0.5, 64, 90, err);
        test::check (n0 == 0 && n1 == 1 && s.tracks[0]->midiClips[0].notes.size() == 2, "addMidiNote adds notes");
        test::check (ed.moveMidiNote (0, 0, 0, 0.14, 62, err) && s.tracks[0]->midiClips[0].notes[0].pitch == 62, "moveMidiNote updates beat and pitch");
        test::check (ed.resizeMidiNote (0, 0, 0, 0.75, err) && close (s.tracks[0]->midiClips[0].notes[0].durationBeats, 0.75), "resizeMidiNote updates duration");
        test::check (ed.setMidiNoteVelocity (0, 0, 0, 110, err) && s.tracks[0]->midiClips[0].notes[0].velocity == 110, "setMidiNoteVelocity updates velocity");
        test::check (ed.quantizeMidiClip (0, 0, Grid::Quarter, err), "quantizeMidiClip snaps notes to quarter grid");
        test::check (close (s.tracks[0]->midiClips[0].notes[0].startBeat, 0.0)
                     && close (s.tracks[0]->midiClips[0].notes[1].startBeat, 0.8),
                     "quantizeMidiClip moved 0.14->0.0 and 0.88->0.8 (timeline beat 1.0 from clip start 0.2)");
        test::check (ed.undo() && close (s.tracks[0]->midiClips[0].notes[0].startBeat, 0.14), "undo restores pre-quantize note position");
        test::check (ed.redo() && close (s.tracks[0]->midiClips[0].notes[0].startBeat, 0.0), "redo re-applies quantize");
        test::check (ed.deleteMidiNote (0, 0, 1, err) && s.tracks[0]->midiClips[0].notes.size() == 1, "deleteMidiNote removes note");
        test::check (ed.deleteMidiClip (0, 0, err) && s.tracks[0]->midiClips.empty(), "deleteMidiClip removes clip");
        test::check (ed.undo() && s.tracks[0]->midiClips.size() == 1, "undo restores deleted MIDI clip");

        // resizeMidiClipStart: shifts notes, trims crossing notes, erases notes before 0, undo/redo, and clamps bounds
        {
            Session rs;
            Editor red (rs);
            red.addMidiTrack ("Lead");
            // 44100 Hz, 120 bpm -> 22050 samples/beat. Clip from beat 1 (22050) to beat 5 (110250).
            const auto rref = red.addMidiClip (0, 22050, 88200, "Pattern", err);
            test::check (rref.valid(), "add clip for resizeMidiClipStart test");
            red.addMidiNote (0, 0, 0.25, 0.5, 60, 100, err);  // ends at 0.75 (before 1.0)
            red.addMidiNote (0, 0, 0.75, 0.75, 62, 100, err); // crosses 1.0 (ends at 1.5)
            red.addMidiNote (0, 0, 1.5, 0.5, 64, 100, err);   // starts after 1.0

            // Trim start forward by 1 beat to sample 44100 (deltaBeats = +1.0)
            test::check (red.resizeMidiClipStart (0, 0, 44100, err), "resizeMidiClipStart trims forward");
            const auto& mc = rs.tracks[0]->midiClips[0];
            test::check (mc.start == 44100 && mc.length == 66150 && mc.end() == 110250,
                         "resizeMidiClipStart keeps clip end fixed and updates start and length");
            test::check (mc.notes.size() == 2
                         && mc.notes[0].pitch == 62 && close (mc.notes[0].startBeat, 0.0) && close (mc.notes[0].durationBeats, 0.5)
                         && mc.notes[1].pitch == 64 && close (mc.notes[1].startBeat, 0.5) && close (mc.notes[1].durationBeats, 0.5),
                         "resizeMidiClipStart erases earlier notes, trims crossing note, and shifts remaining notes");

            // Extend start earlier by 1 beat back to sample 22050 (deltaBeats = -1.0)
            test::check (red.resizeMidiClipStart (0, 0, 22050, err), "resizeMidiClipStart extends earlier");
            test::check (mc.start == 22050 && mc.length == 88200
                         && close (mc.notes[0].startBeat, 1.0) && close (mc.notes[1].startBeat, 1.5),
                         "resizeMidiClipStart extending earlier shifts notes forward");

            test::check (red.undo() && mc.start == 44100 && mc.length == 66150 && mc.notes.size() == 2 && close (mc.notes[0].startBeat, 0.0),
                         "undo reverts resizeMidiClipStart extend");
            test::check (red.undo() && mc.start == 22050 && mc.length == 88200 && mc.notes.size() == 3 && close (mc.notes[0].startBeat, 0.25),
                         "undo restores erased and trimmed notes");
            test::check (red.redo() && mc.start == 44100 && mc.length == 66150 && mc.notes.size() == 2 && close (mc.notes[0].startBeat, 0.0),
                         "redo re-applies resizeMidiClipStart");

            // Clamp to [0, end - 1]
            test::check (red.resizeMidiClipStart (0, 0, -500, err) && mc.start == 0 && mc.end() == 110250,
                         "resizeMidiClipStart clamps negative start to 0");
            test::check (red.resizeMidiClipStart (0, 0, 999999, err) && mc.start == 110249 && mc.length == 1,
                         "resizeMidiClipStart clamps start to end - 1");
        }
    }

    // 4. processBlock + chain plugin + instrument plugin override + renderStems on MIDI track
    {
        struct MidiInstrumentPlugin : test::PassPlugin
        {
            MidiInstrumentPlugin() : test::PassPlugin ("Test Synth", juce::AudioChannelSet::stereo()) {}
            bool acceptsMidi() const override { return true; }
            void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer& m) override
            {
                test::PassPlugin::processBlock (b, m);
                sawEvents += m.getNumEvents();
                for (const auto meta : m)
                    if (meta.numBytes >= 1 && (meta.data[0] & 0xF0) == 0x90)
                        sawNoteOn = true;
                for (int ch = 0; ch < b.getNumChannels(); ++ch)
                    for (int i = 0; i < b.getNumSamples(); ++i)
                        b.setSample (ch, i, b.getSample (ch, i) + 0.25f);
            }
            using test::PassPlugin::processBlock;
            int sawEvents = 0;
            bool sawNoteOn = false;
        };

        Session s;
        test::addTestPlugins (s.catalog);
        s.catalog.addInternal (test::GainPlugin::description ("Test Synth"),
                               [] (double, int) { return std::make_unique<MidiInstrumentPlugin>(); });
        Editor ed (s);
        s.addMidiTrack ("Keys");
        s.adoptRate (48000.0, err);
        ed.addMidiClip (0, 0, 24000, "Chord", err);
        ed.addMidiNote (0, 0, 0.0, 1.0, 60, 100, err);

        test::check (s.addPlugin (0, "Test Gain", -1, err), "add non-MIDI effect plugin to MIDI track");
        juce::AudioBuffer<float> block (2, 512);
        s.processBlock (block, 0);
        test::check (block.getMagnitude (0, 0, 512) > 0.01f, "MIDI track runs BasicSynth through non-MIDI effect plugin");

        RenderOptions opts;
        opts.folder = dir.getChildFile ("stems");
        RenderResult res;
        test::check (s.renderStems (opts, res, err) && res.stems.size() == 1, "renderStems renders MIDI-only session: " + err);
        const auto stem = readWav (opts.folder.getChildFile ("01-Keys.wav"));
        test::check (stem.getNumSamples() == 24000 && stem.getMagnitude (0, 0, 24000) > 0.01f,
                     "rendered MIDI stem has expected length and non-zero audio");

        // Replace with MIDI-accepting instrument plugin: BasicSynth is skipped and plugin receives MIDI events
        s.removePlugin (0, 0, err);
        test::check (s.addPlugin (0, "Test Synth", -1, err), "add MIDI-accepting plugin to MIDI track");
        auto* inst = dynamic_cast<MidiInstrumentPlugin*> (s.tracks[0]->chain[0]->instance.get());
        s.processBlock (block, 0);
        test::check (inst != nullptr && inst->sawNoteOn && close (block.getSample (0, 0), 0.25f),
                     "MIDI-accepting plugin receives midiScratch and skips BasicSynth");
    }

    // 5. XML v3 save/load round-trip
    {
        const auto projFile = dir.getChildFile ("midi.olympus");
        {
            Session s;
            Editor ed (s);
            s.addMidiTrack ("Bass");
            ed.addMidiClip (0, 1000, 44100, "Line", err);
            ed.addMidiNote (0, 0, 0.25, 0.75, 45, 115, 2, err);
            s.tracks[0]->midiClips[0].mute = true;
            test::check (s.save (projFile, err), "save project v3: " + err);
        }
        const auto xml = juce::parseXML (projFile);
        test::check (xml != nullptr && xml->getIntAttribute ("version") == 4, "saved XML has version=4");

        Session loaded;
        test::check (loaded.load (projFile, err), "load project v3: " + err);
        test::check (loaded.tracks.size() == 1 && loaded.tracks[0]->isMidi && loaded.tracks[0]->synth != nullptr
                     && loaded.tracks[0]->midiClips.size() == 1 && loaded.tracks[0]->midiClips[0].mute
                     && loaded.tracks[0]->midiClips[0].start == 1000 && loaded.tracks[0]->midiClips[0].length == 44100
                     && loaded.tracks[0]->midiClips[0].notes.size() == 1,
                     "loaded v3 project restores MIDI track, clip, and note count");
        const auto& note = loaded.tracks[0]->midiClips[0].notes[0];
        test::check (close (note.startBeat, 0.25) && close (note.durationBeats, 0.75)
                     && note.pitch == 45 && note.velocity == 115 && note.channel == 2,
                     "loaded note attributes match saved values");
    }

    // 6. Lock-free PlaybackSnapshot fallback when Session::lock is held
    {
        Session s;
        const auto wav = makeWav ("midi/audio.wav", 48000.0, 2, 48000, 0.4f, 440.0);
        test::check (s.addTrack (wav, "Audio", err), "add audio track");
        const int midiTrack = s.addMidiTrack ("Synth");
        Editor ed (s);
        ed.addMidiClip (midiTrack, 0, 48000, "Pad", err);
        ed.addMidiNote (midiTrack, 0, 0.0, 2.0, 60, 120, err);
        test::check (s.snapshotValid.load(), "snapshotValid is true after edits");

        std::atomic<bool> held { false }, release { false };
        std::thread holder ([&s, &held, &release]
        {
            const juce::ScopedLock sl (s.lock);
            held = true;
            while (! release.load())
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
        });
        while (! held.load())
            std::this_thread::sleep_for (std::chrono::milliseconds (1));

        juce::AudioBuffer<float> snapBlock0 (2, 512), snapBlock1 (2, 512);
        s.processBlock (snapBlock0, 0);
        s.processBlock (snapBlock1, 1024);
        release = true;
        holder.join();

        test::check (snapBlock0.getMagnitude (0, 0, 512) > 0.05f && snapBlock1.getMagnitude (0, 0, 512) > 0.05f,
                     "processBlock renders from PlaybackSnapshot instead of silence when Session::lock is held");

        // Also verify MIDI-only snapshot fallback renders non-zero audio mid-note
        test::check (ed.setTrackMute (0, true, err), "mute audio track to isolate MIDI in snapshot");
        held = false;
        release = false;
        std::thread holder2 ([&s, &held, &release]
        {
            const juce::ScopedLock sl (s.lock);
            held = true;
            while (! release.load())
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
        });
        while (! held.load())
            std::this_thread::sleep_for (std::chrono::milliseconds (1));

        juce::AudioBuffer<float> midiSnap (2, 512);
        s.processBlock (midiSnap, 2048);
        release = true;
        holder2.join();
        test::check (midiSnap.getMagnitude (0, 0, 512) > 0.005f,
                     "snapshot fallback renders BasicSynth MIDI mid-note while Session::lock is held");
    }

    // 7. Muting a sounding MIDI track & processBlock discontinuity reset synth cleanly (no stuck notes)
    {
        Session s;
        Editor ed (s);
        const int t = s.addMidiTrack ("Synth");
        ed.addMidiClip (t, 0, 88200, "Long", err);
        ed.addMidiNote (t, 0, 0.0, 4.0, 60, 120, err);

        juce::AudioBuffer<float> blk (2, 512);
        s.processBlock (blk, 0);
        test::check (blk.getMagnitude (0, 0, 512) > 0.01f && s.tracks[0]->synth->activeVoiceCount() == 1,
                     "sounding MIDI track has active synth voice");

        test::check (ed.setTrackMute (t, true, err), "mute sounding MIDI track");
        s.processBlock (blk, 512);
        test::check (blk.getMagnitude (0, 0, 512) == 0.0f && s.tracks[0]->synth->activeVoiceCount() == 0,
                     "muting sounding MIDI track silences and resets its synth");

        test::check (ed.setTrackMute (t, false, err), "unmute MIDI track");
        s.processBlock (blk, 1024);
        test::check (blk.getMagnitude (0, 0, 512) < 1e-6f && s.tracks[0]->synth->activeVoiceCount() == 0,
                     "unmuting mid-note does not leave stuck voice");

        // Discontinuity (seek / loop wrap) resets synth voices so notes don't hang
        s.processBlock (blk, 0);
        test::check (s.tracks[0]->synth->activeVoiceCount() == 1, "retrigger note at sample 0");
        s.processBlock (blk, 10000);
        test::check (blk.getMagnitude (0, 0, 512) < 1e-6f && s.tracks[0]->synth->activeVoiceCount() == 0,
                     "processBlock discontinuity resets synth cleanly without stuck notes");
    }

    // 8. collectMidiEvents puts noteOff before noteOn at identical sample offset for back-to-back same-pitch notes
    {
        TempoMap map;
        map.sampleRate = 44100.0;
        map.points = { { 0.0, 120.0 } }; // 22050 samples per beat

        MidiClip mc;
        mc.start = 0;
        mc.length = 88200;
        // Put the later note first in mc.notes to ensure ordering doesn't rely on note vector order.
        mc.notes.push_back ({ 1.0, 1.0, 60, 110, 1 });
        mc.notes.push_back ({ 0.0, 1.0, 60, 100, 1 });

        juce::MidiBuffer buf;
        Session::collectMidiEvents ({ mc }, map, 22000, 512, buf);

        std::vector<std::pair<bool, bool>> atBoundary; // (isNoteOff, isNoteOn)
        for (const auto meta : buf)
        {
            if (meta.samplePosition == 50)
            {
                const auto msg = meta.getMessage();
                if (msg.getNoteNumber() == 60)
                    atBoundary.emplace_back (msg.isNoteOff(), msg.isNoteOn());
            }
        }
        test::check (atBoundary.size() == 2 && atBoundary[0].first && ! atBoundary[0].second
                     && ! atBoundary[1].first && atBoundary[1].second,
                     "collectMidiEvents emits noteOff before noteOn at identical sample offset");

        BasicSynth synth;
        synth.prepare (44100.0);
        juce::MidiBuffer initBuf;
        initBuf.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        juce::AudioBuffer<float> tmp (2, 512);
        tmp.clear();
        synth.process (tmp, initBuf);
        tmp.clear();
        synth.process (tmp, buf);
        test::check (synth.isNoteActive (1, 60),
                     "BasicSynth remains active when noteOff precedes noteOn at same sample offset");
    }

    // 9. Editor batch & DAW-logic MIDI note methods + undo/redo
    {
        Session s;
        Editor ed (s);
        const int t = s.addMidiTrack ("Lead");
        const auto ref = ed.addMidiClip (t, 0, 176400, "Batch", err);
        test::check (ref.valid(), "addMidiClip for batch MIDI note tests");

        const int n0 = ed.addMidiNote (t, 0, 0.10, 0.50, 60, 100, err);
        const int n1 = ed.addMidiNote (t, 0, 0.90, 0.50, 64, 90, err);
        const int n2 = ed.addMidiNote (t, 0, 2.20, 0.50, 67, 80, err);
        test::check (n0 == 0 && n1 == 1 && n2 == 2, "initial notes added");

        // moveMidiNotes (with duplicates and out-of-range indices ignored, and no-op check)
        const int prevUndoDepth = [&] { int d = 0; while (ed.undo()) ++d; for (int i = 0; i < d; ++i) ed.redo(); return d; }();
        test::check (ed.moveMidiNotes (t, 0, { 0, 0, 99, 1 }, 0.0, 0, err), "moveMidiNotes no-op succeeds");
        const int afterNoOpDepth = [&] { int d = 0; while (ed.undo()) ++d; for (int i = 0; i < d; ++i) ed.redo(); return d; }();
        test::check (afterNoOpDepth == prevUndoDepth, "moveMidiNotes no-op does not record undo step");

        test::check (ed.moveMidiNotes (t, 0, { 0, 0, -1, 1 }, 0.5, 2, err), "moveMidiNotes shifts selected unique notes");
        const auto& notes = s.tracks[0]->midiClips[0].notes;
        test::check (close (notes[0].startBeat, 0.60) && notes[0].pitch == 62
                     && close (notes[1].startBeat, 1.40) && notes[1].pitch == 66
                     && close (notes[2].startBeat, 2.20) && notes[2].pitch == 67,
                     "moveMidiNotes updates only selected notes with deduplication");
        test::check (ed.undo() && close (notes[0].startBeat, 0.10) && notes[0].pitch == 60, "undo restores moveMidiNotes");
        test::check (ed.redo() && close (notes[0].startBeat, 0.60) && notes[0].pitch == 62, "redo re-applies moveMidiNotes");
        test::check (ed.undo(), "undo back to initial positions");

        // resizeMidiNotes (clamped [0.05, 1e6])
        test::check (ed.resizeMidiNotes (t, 0, { 0, 2 }, -0.60, err), "resizeMidiNotes shrinks and clamps to 0.05");
        test::check (close (notes[0].durationBeats, 0.05) && close (notes[1].durationBeats, 0.50)
                     && close (notes[2].durationBeats, 0.05),
                     "resizeMidiNotes clamps minimum duration to 0.05");
        test::check (ed.undo() && close (notes[0].durationBeats, 0.50), "undo restores resizeMidiNotes");

        // quantizeMidiNotes: partial selection + 0.5 strength (n0 at 0.10 -> 0.05, n1 at 0.90 -> 0.95, n2 untouched at 2.20)
        test::check (ed.quantizeMidiNotes (t, 0, { 0, 1 }, Grid::Quarter, 0.5, err),
                     "quantizeMidiNotes partial selection with 0.5 strength");
        test::check (close (notes[0].startBeat, 0.05) && close (notes[1].startBeat, 0.95)
                     && close (notes[2].startBeat, 2.20),
                     "quantizeMidiNotes moves selected notes halfway to quarter grid and leaves unselected untouched");
        test::check (ed.undo() && close (notes[0].startBeat, 0.10) && close (notes[1].startBeat, 0.90),
                     "undo restores quantizeMidiNotes");

        // duplicateMidiNotes
        const auto dupIdx = ed.duplicateMidiNotes (t, 0, { 0, 2, 0 }, 1.0, err);
        test::check (dupIdx.size() == 2 && dupIdx[0] == 3 && dupIdx[1] == 4 && notes.size() == 5,
                     "duplicateMidiNotes deduplicates, shifts by offsetBeats, and returns new indices");
        test::check (close (notes[3].startBeat, 1.10) && notes[3].pitch == 60
                     && close (notes[4].startBeat, 3.20) && notes[4].pitch == 67,
                     "duplicated notes have shifted startBeat and matching properties");
        test::check (ed.undo() && notes.size() == 3, "undo removes duplicated notes");

        // transposeMidiNotes (all if empty, clamped [0, 127])
        test::check (ed.transposeMidiNotes (t, 0, {}, 70, err), "transposeMidiNotes clamps to 127");
        test::check (notes[0].pitch == 127 && notes[1].pitch == 127 && notes[2].pitch == 127,
                     "transposeMidiNotes clamps pitches at 127");
        test::check (ed.undo() && notes[0].pitch == 60 && notes[1].pitch == 64 && notes[2].pitch == 67,
                     "undo restores transposeMidiNotes");

        // legatoMidiNotes: overlap trim on same pitch + legato extend to next startBeat
        Session ls;
        Editor led (ls);
        led.addMidiTrack ("Legato");
        led.addMidiClip (0, 0, 176400, "Leg", err);
        led.addMidiNote (0, 0, 0.0, 2.0, 60, 100, err);  // overlaps next C4 (note 1) at 1.0 -> trims to 1.0
        led.addMidiNote (0, 0, 1.0, 0.25, 60, 100, err); // extends to E4 (note 2) at 2.5 -> duration 1.5
        led.addMidiNote (0, 0, 2.5, 0.50, 64, 100, err); // last note -> remains 0.50
        test::check (led.legatoMidiNotes (0, 0, {}, err), "legatoMidiNotes succeeds");
        const auto& lnotes = ls.tracks[0]->midiClips[0].notes;
        test::check (close (lnotes[0].durationBeats, 1.0) && close (lnotes[1].durationBeats, 1.5)
                     && close (lnotes[2].durationBeats, 0.5),
                     "legatoMidiNotes trims overlapping same-pitch note and extends note to next startBeat");
        test::check (led.undo() && close (lnotes[0].durationBeats, 2.0) && close (lnotes[1].durationBeats, 0.25),
                     "undo restores legatoMidiNotes");
        test::check (led.redo() && close (lnotes[0].durationBeats, 1.0) && close (lnotes[1].durationBeats, 1.5),
                     "redo re-applies legatoMidiNotes");

        // humanizeMidiNotes: deterministic, bounded, and undoable
        Session hs1, hs2;
        Editor hed1 (hs1), hed2 (hs2);
        auto setupHumanize = [&] (Editor& he)
        {
            he.addMidiTrack ("Hum");
            he.addMidiClip (0, 0, 176400, "H", err);
            he.addMidiNote (0, 0, 1.0, 0.5, 60, 100, err);
            he.addMidiNote (0, 0, 2.0, 0.5, 64, 80, err);
        };
        setupHumanize (hed1);
        setupHumanize (hed2);
        test::check (hed1.humanizeMidiNotes (0, 0, {}, 0.05, 10, err)
                     && hed2.humanizeMidiNotes (0, 0, {}, 0.05, 10, err),
                     "humanizeMidiNotes succeeds");
        const auto& hn1 = hs1.tracks[0]->midiClips[0].notes;
        const auto& hn2 = hs2.tracks[0]->midiClips[0].notes;
        test::check (close (hn1[0].startBeat, hn2[0].startBeat) && hn1[0].velocity == hn2[0].velocity
                     && close (hn1[1].startBeat, hn2[1].startBeat) && hn1[1].velocity == hn2[1].velocity,
                     "humanizeMidiNotes is deterministic");
        test::check (std::abs (hn1[0].startBeat - 1.0) <= 0.05 + 1e-9 && std::abs (hn1[0].velocity - 100) <= 10
                     && std::abs (hn1[1].startBeat - 2.0) <= 0.05 + 1e-9 && std::abs (hn1[1].velocity - 80) <= 10,
                     "humanizeMidiNotes stays within timing and velocity bounds");
        test::check (hed1.undo() && close (hn1[0].startBeat, 1.0) && hn1[0].velocity == 100,
                     "undo restores humanizeMidiNotes");
        test::check (hed1.redo() && close (hn1[0].startBeat, hn2[0].startBeat) && hn1[0].velocity == hn2[0].velocity,
                     "redo re-applies humanizeMidiNotes");

        // 10. Swing quantize, removeOverlapsMidiNotes, invertMidiNotes, reverseMidiNotes
        {
            Session ds;
            Editor ded (ds);
            ded.addMidiTrack ("DAW");
            ded.addMidiClip (0, 0, 192000, "D", err);
            ded.addMidiNote (0, 0, 0.05, 1.5, 60, 100, err); // 0: C4, overlaps note 1
            ded.addMidiNote (0, 0, 1.02, 0.5, 60, 100, err); // 1: C4, off-beat (gridIdx 1)
            ded.addMidiNote (0, 0, 2.00, 1.0, 67, 100, err); // 2: G4

            // Swing quantize (Grid::Quarter, strength 1.0, swing 0.5): index 0 -> 0.0, index 1 -> 1.25, index 2 -> 2.0
            test::check (ded.quantizeMidiNotes (0, 0, { 0, 1, 2 }, Grid::Quarter, 1.0, 0.5, err),
                         "quantizeMidiNotes with swing succeeds");
            const auto& dn = ds.tracks[0]->midiClips[0].notes;
            test::check (close (dn[0].startBeat, 0.0) && close (dn[1].startBeat, 1.25) && close (dn[2].startBeat, 2.0),
                         "swing quantize shifts odd subdivisions by swing * 0.5 * step");
            test::check (ded.undo() && close (dn[1].startBeat, 1.02), "undo restores swing quantize");

            // removeOverlapsMidiNotes: trims note 0 (0.05..1.55) to end at note 1 (1.02) without extending note 1
            test::check (ded.removeOverlapsMidiNotes (0, 0, {}, err), "removeOverlapsMidiNotes succeeds");
            test::check (close (dn[0].durationBeats, 0.97) && close (dn[1].durationBeats, 0.5),
                         "removeOverlapsMidiNotes trims same-pitch overlap without extending short notes");
            test::check (ded.undo() && close (dn[0].durationBeats, 1.5), "undo restores removeOverlapsMidiNotes");

            // invertMidiNotes: min=60, max=67 -> 60->67, 60->67, 67->60
            test::check (ded.invertMidiNotes (0, 0, {}, err), "invertMidiNotes succeeds");
            test::check (dn[0].pitch == 67 && dn[1].pitch == 67 && dn[2].pitch == 60,
                         "invertMidiNotes mirrors pitches around selection midpoint");
            test::check (ded.undo() && dn[0].pitch == 60 && dn[2].pitch == 67, "undo restores invertMidiNotes");

            // reverseMidiNotes: span [0.05, 3.00] -> note 2 (2.0..3.0) moves to 0.05..1.05
            test::check (ded.reverseMidiNotes (0, 0, {}, err), "reverseMidiNotes succeeds");
            test::check (close (dn[2].startBeat, 0.05) && close (dn[0].startBeat, 1.50),
                         "reverseMidiNotes reverses note positions within selection span");
            test::check (ded.undo() && close (dn[2].startBeat, 2.00), "undo restores reverseMidiNotes");
        }

        // 11. ActiveNoteMask & hanging-note prevention on mute and seek
        {
            ActiveNoteMask mask;
            test::check (! mask.any(), "ActiveNoteMask starts empty");
            mask.set (1, 60);
            mask.set (2, 64);
            test::check (mask.any() && mask.isActive (1, 60) && mask.isActive (2, 64) && ! mask.isActive (1, 61),
                         "ActiveNoteMask tracks channel and pitch");
            juce::MidiBuffer offBuf;
            mask.appendNoteOffs (offBuf, 0);
            int offCount = 0;
            for (const auto meta : offBuf)
                if (meta.getMessage().isNoteOff())
                    ++offCount;
            test::check (offCount == 2, "ActiveNoteMask::appendNoteOffs emits NoteOff for every active note");
            mask.clear (1, 60);
            test::check (! mask.isActive (1, 60) && mask.isActive (2, 64), "ActiveNoteMask::clear clears single note");

            Session ps;
            Editor ped (ps);
            ped.addMidiTrack ("HangGuard");
            ped.addMidiClip (0, 0, 96000, "Long", err);
            ped.addMidiNote (0, 0, 0.0, 4.0, 60, 100, err);
            ps.prepare (false);
            juce::AudioBuffer<float> buf (2, 512);
            ps.processBlock (buf, 0);
            test::check (ps.tracks[0]->activeNotes.isActive (1, 60),
                         "processBlock records active note in track ActiveNoteMask");
            ped.setTrackMute (0, true, err);
            ps.processBlock (buf, 512);
            test::check (! ps.tracks[0]->activeNotes.any(),
                         "muting track clears activeNotes and prevents hanging notes");
        }
    }

    dir.deleteRecursively();
}

// [69] Standard MIDI Files (F1): the round trip, the type 1 layout, the file's tempo, SMPTE and missing-file refusals, the undo of an
// import, and the MCP tools import_midi and export_midi.
void midiFileChecks()
{
    std::printf ("[69] Standard MIDI Files: round trip, a clip's notes cut at its end, type 1 layout, use_file_tempo, SMPTE and missing-file refusals, undo and redo of an import, MCP import_midi and export_midi\n");
    const auto dir = tempFolder().getChildFile ("midi-69");
    dir.deleteRecursively();
    dir.createDirectory();
    juce::String err;

    // round trip: pitches, velocities, channels and beats (to 1/960) survive export and import
    const auto roundTrip = dir.getChildFile ("roundtrip.mid");
    {
        Session s;
        Editor ed (s);
        const int t = ed.addMidiTrack ("Lead");
        const auto mc = ed.addMidiClip (t, 0, 48000 * 8, "Clip", err);
        ed.addMidiNote (t, mc.clip, 0.0, 1.0, 60, 100, 1, err);
        ed.addMidiNote (t, mc.clip, 1.5, 0.25, 64, 64, 2, err);
        ed.addMidiNote (t, mc.clip, 3.0, 2.0, 67, 127, 1, err);
        test::check (ed.exportMidi (roundTrip, t, -1, err) && roundTrip.existsAsFile(), "export_midi writes the MIDI clip's file");

        Session s2;
        Editor ed2 (s2);
        std::vector<int> made;
        test::check (ed2.importMidiFile (roundTrip, 0, -1, false, err, &made) && made.size() == 1, "importMidiFile makes one track for the one file track");
        const auto& notes = s2.tracks[(size_t) made[0]]->midiClips[0].notes;
        const double tol = 1.0 / 960.0 + 1e-9;
        const bool same = notes.size() == 3
                          && std::abs (notes[0].startBeat - 0.0) <= tol && std::abs (notes[0].durationBeats - 1.0) <= tol
                          && notes[0].pitch == 60 && notes[0].velocity == 100 && notes[0].channel == 1
                          && std::abs (notes[1].startBeat - 1.5) <= tol && std::abs (notes[1].durationBeats - 0.25) <= tol
                          && notes[1].pitch == 64 && notes[1].velocity == 64 && notes[1].channel == 2
                          && std::abs (notes[2].startBeat - 3.0) <= tol && std::abs (notes[2].durationBeats - 2.0) <= tol
                          && notes[2].pitch == 67 && notes[2].velocity == 127 && notes[2].channel == 1;
        test::check (same, "round trip keeps beats (to 1/960), pitches, velocities and channels");
    }

    // a clip that starts after bar 1: its notes are cut at the clip's end in absolute beats, and a note after the end is dropped
    {
        Session s;
        Editor ed (s);
        const int t = ed.addMidiTrack ("Late");
        // beat 16 at 120 bpm, 4 beats long, in the session's own rate (a MIDI track sets 44.1 kHz)
        const auto start = (juce::int64) std::llround (s.tempo.beatsToSamples (16.0));
        const auto length = (juce::int64) std::llround (s.tempo.beatsToSamples (20.0)) - start;
        const auto mc = ed.addMidiClip (t, start, length, {}, err);
        ed.addMidiNote (t, mc.clip, 3.0, 2.0, 60, 100, 1, err);      // absolute 19 to 21: cut at the clip's end (20)
        ed.addMidiNote (t, mc.clip, 4.5, 0.5, 62, 100, 1, err);      // absolute 20.5: after the end, dropped
        const auto clipFile = dir.getChildFile ("clip-offset.mid");
        test::check (ed.exportMidi (clipFile, -1, -1, err) && clipFile.existsAsFile(), "export of the song writes the offset clip's notes");
        std::vector<ImportedMidiTrack> tracks;
        double bpm = 0.0;
        int num = 0, den = 0;
        juce::String reason;
        const double tolBeat = 1.0 / 960.0 + 1e-9;
        const bool cut = readMidiFile (clipFile, tracks, bpm, num, den, reason) && tracks.size() == 1 && tracks[0].notes.size() == 1
                         && std::abs (tracks[0].notes[0].startBeat - 19.0) <= tolBeat
                         && std::abs (tracks[0].notes[0].durationBeats - 1.0) <= tolBeat;
        test::check (cut, "a note crossing a clip's end is cut there (absolute beat 19, 1 beat) and the note after it is dropped");
    }

    // a note of no length, as a score's grace notes are: note-on and note-off at one tick, the off behind the on in the file. It is a very short note,
    // not one that is held until the next of its pitch, and the next one keeps its own length. A lone note-off before a note-on ends nothing.
    {
        const auto file = dir.getChildFile ("grace.mid");
        const juce::uint8 bytes[] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k', 0, 0, 0, 40,
                                      0, 0x90, 62, 90, 0, 0x80, 62, 0, 96, 0x90, 62, 80, 96, 0x80, 62, 0,   // D4 with no length at beat 0, D4 for a beat at beat 1
                                      0, 0x80, 64, 0, 0, 0x90, 64, 70, 96, 0x80, 64, 0,                     // a lone off, then E4 for a beat at beat 2
                                      0, 0x90, 65, 90, 0, 0x80, 65, 0, 0, 0xff, 0x2f, 0 };      // F4 with no length, last
        file.replaceWithData (bytes, sizeof (bytes));
        std::vector<ImportedMidiTrack> tracks;
        MidiTimeInfo time;
        const bool read = readMidiFile (file, tracks, time, err) && tracks.size() == 1 && tracks[0].notes.size() == 4;
        juce::String lengths;
        if (read)
            for (const auto& n : tracks[0].notes) lengths << n.pitch << ":" << juce::String (n.durationBeats, 3) << " ";
        test::check (read && lengths.trim() == "62:0.010 62:1.000 64:1.000 65:0.010", "a note of no length is read as one tick, and the notes after it as they are: " + lengths + err);
    }

    // type 1 with a tempo track first: two MIDI tracks write 3 tracks
    const auto two = dir.getChildFile ("two.mid");
    {
        Session s;
        Editor ed (s);
        for (const auto* name : { "A", "B" })
        {
            const int t = ed.addMidiTrack (name);
            const auto mc = ed.addMidiClip (t, 0, 48000 * 4, {}, err);
            ed.addMidiNote (t, mc.clip, 0.0, 1.0, 48, 90, 1, err);
        }
        test::check (ed.exportMidi (two, -1, -1, err), "export_midi of every MIDI track writes one file");
        juce::MidiFile mf;
        juce::FileInputStream in (two);
        int type = -1;
        test::check (in.openedOk() && mf.readFrom (in, false, &type) && type == 1 && mf.getNumTracks() == 3,
                     "two tracks export as a type 1 file with 3 tracks (tempo track + 2)");
    }

    // use_file_tempo: the file's first tempo and time signature become the session's, in the same step
    const auto tempoFile = dir.getChildFile ("tempo.mid");
    {
        Session s;
        Editor ed (s);
        const int t = ed.addMidiTrack ("T");
        ed.setTempo (0.0, 90.0, err);
        ed.setSignature (3, 4);
        const auto mc = ed.addMidiClip (t, 0, 48000 * 4, {}, err);
        ed.addMidiNote (t, mc.clip, 0.0, 1.0, 60, 100, 1, err);
        test::check (ed.exportMidi (tempoFile, t, -1, err), "export_midi writes a file at 90 bpm, 3/4");
    }
    {
        Session s;
        Editor ed (s);
        test::check (ed.importMidiFile (tempoFile, 0, -1, true, err), "importMidiFile with use_file_tempo succeeds");
        test::check (std::abs (s.tempo.bpmAtBeat (0.0) - 90.0) < 0.001 && s.tempo.meters.front().numerator == 3 && s.tempo.meters.front().denominator == 4,
                     "use_file_tempo sets the session to 90 bpm and 3/4");
        test::check (ed.undo() && std::abs (s.tempo.bpmAtBeat (0.0) - 120.0) < 1e-9 && s.tempo.meters.front().numerator == 4 && s.tempo.meters.front().denominator == 4,
                     "undo of the import also restores the tempo and the time signature");
    }

    // an SMPTE file is refused with the reason; a missing file is refused
    const auto smpte = dir.getChildFile ("smpte.mid");
    {
        juce::MidiFile mf;
        mf.setSmpteTimeFormat (25, 40);
        juce::MidiMessageSequence seq;
        seq.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0.0);
        seq.addEvent (juce::MidiMessage::noteOff (1, 60), 40.0);
        mf.addTrack (seq);
        juce::FileOutputStream out (smpte);
        const bool written = mf.writeTo (out);
        out.flush();
        test::check (out.openedOk() && written, "an SMPTE test file is written");
    }
    {
        std::vector<ImportedMidiTrack> tracks;
        double bpm = 0.0;
        int num = 0, den = 0;
        juce::String reason;
        test::check (! readMidiFile (smpte, tracks, bpm, num, den, reason) && reason == juce::String (kSmpteRefusal) && tracks.empty(),
                     "an SMPTE file is refused with the exact reason");
        Session s;
        Editor ed (s);
        test::check (! ed.importMidiFile (smpte, 0, -1, false, err) && err == juce::String (kSmpteRefusal) && s.tracks.empty(),
                     "importMidiFile refuses an SMPTE file and changes nothing");
        test::check (! ed.importMidiFile (dir.getChildFile ("missing.mid"), 0, -1, false, err) && err.isNotEmpty() && s.tracks.empty(),
                     "importMidiFile refuses a missing file and changes nothing");
    }

    // one undo step per import: undo removes the new tracks, redo brings them back
    {
        Session s;
        Editor ed (s);
        test::check (ed.importMidiFile (two, 0, -1, false, err) && s.tracks.size() == 2 && s.tracks[0]->isMidi,
                     "importMidiFile of the 2-track file makes its two MIDI tracks");
        test::check (ed.undo() && s.tracks.empty(), "undo removes the imported tracks");
        test::check (ed.redo() && s.tracks.size() == 2, "redo brings the imported tracks back");
    }

    // the MCP tools
    {
        Session s;
        McpServer server (s);
        const auto wav = makeWav ("midi-69/audio.wav", 48000.0, 2, 4800, 0.5f, 440.0);
        test::check (s.addTrack (wav, "Audio", err), "an audio track to refuse MIDI on");
        const auto path = two.getFullPathName().replace ("\\", "\\\\");
        const auto ok = toolCall (server, "import_midi", "{\"path\":\"" + path + "\"}");
        test::check (! ok["isError"], "import_midi succeeds on a MIDI file");
        const auto bad = toolCall (server, "import_midi", "{\"path\":\"" + path + "\",\"track\":\"9\"}");
        test::check (bool (bad["isError"]) && toolText (bad).isNotEmpty(), "import_midi refuses a track that does not exist");
        const auto audioTrack = toolCall (server, "import_midi", "{\"path\":\"" + path + "\",\"track\":\"0\"}");
        test::check (bool (audioTrack["isError"]), "import_midi refuses a track that is not a MIDI track");
        const auto exportBad = toolCall (server, "export_midi", "{\"path\":\"" + dir.getChildFile ("bad.mid").getFullPathName().replace ("\\", "\\\\") + "\",\"track\":\"0\"}");
        test::check (bool (exportBad["isError"]), "export_midi refuses a non-MIDI track");
        const auto dottedMidi = toolJson (toolCall (server, "export_midi", "{\"path\":\"" + dir.getChildFile ("Song v1.2").getFullPathName().replace ("\\", "\\\\") + "\"}"));
        test::check (dottedMidi["exported"].toString() == dir.getChildFile ("Song v1.2.mid").getFullPathName() && dir.getChildFile ("Song v1.2.mid").existsAsFile() && ! dir.getChildFile ("Song v1.mid").exists(),
                     "export_midi to 'Song v1.2' writes 'Song v1.2.mid', not 'Song v1.mid'");
        const auto exportOk = toolCall (server, "export_midi", "{\"path\":\"" + dir.getChildFile ("mcp.mid").getFullPathName().replace ("\\", "\\\\") + "\"}");
        test::check (! exportOk["isError"] && dir.getChildFile ("mcp.mid").existsAsFile(), "export_midi writes every MIDI track");
        const auto mcpMid = dir.getChildFile ("mcp.mid");
        mcpMid.replaceWithText ("somebody's file");
        const auto mcpPath = mcpMid.getFullPathName().replace ("\\", "\\\\");
        const auto exportOver = toolCall (server, "export_midi", "{\"path\":\"" + mcpPath + "\"}");
        test::check (bool (exportOver["isError"]) && toolText (exportOver).contains ("overwrite") && mcpMid.loadFileAsString() == "somebody's file", "export_midi refuses a file that is there, and leaves it");
        const auto exportReplace = toolCall (server, "export_midi", "{\"path\":\"" + mcpPath + "\",\"overwrite\":true}");
        test::check (! exportReplace["isError"] && mcpMid.getSize() > 0 && mcpMid.loadFileAsString() != "somebody's file", "... and replaces it with overwrite");
    }

    dir.deleteRecursively();
}

// [75] MIDI input recording (F7): MidiFifo's timestamps become offsets; MidiRecorder keeps kCapacity events and counts the rest; a hardware note
// played through the input FIFO while a take records becomes a clip at the stop (120 bpm, 48 kHz: a note at beat 1 lasting one beat), a held
// note ends at the stop, the playback latency moves it, undo takes the clip out, and the piano roll's preview is not recorded
void midiInputChecks()
{
    std::printf ("[75] MIDI input recording (F7): MidiFifo's timestamp to offset, MidiRecorder's ring and overflow, a note through the input FIFO while a take records is one clip at the stop, a held note ends at the stop, the playback latency, undo, the piano roll preview is not recorded, the punch range keeps and cuts the notes, a note before the latency is dropped, and the sustain pedal holds a note\n");
    juce::String err;

    // 1. MidiFifo: an event with a time is placed by its age in the block; without a time its offset is kept; the old drain is the same as before
    {
        MidiFifo f;
        const double now = 5000.0;
        f.push (MidiFifo::MidiEvent { 0x90, 60, 100, 0, 4990.0 });   // 10 ms old: 480 samples before the block's end at 48 kHz
        f.push (MidiFifo::MidiEvent { 0x90, 61, 100, 7, 0.0 });      // no time: its offset
        f.push (MidiFifo::MidiEvent { 0x90, 62, 100, 0, 1000.0 });   // far too old: the start of the block
        f.push (MidiFifo::MidiEvent { 0x90, 63, 100, 0, 5005.0 });   // from after the block's end: the last sample
        juce::MidiBuffer b;
        test::check (f.drain (b, 512, 48000.0, now) == 4, "drain with a time hands over all four events");
        std::map<int, int> at;
        for (const auto m : b)
            at[m.data[1]] = m.samplePosition;
        test::check (at[60] == 32 && at[61] == 7 && at[62] == 0 && at[63] == 511,
                     test::fmt ("timed events are placed by age: 60 at %d (32), 61 at %d (7), 62 at %d (0), 63 at %d (511)",
                                at[60], at[61], at[62], at[63]));

        MidiFifo g;
        g.push (0x90, 64, 100, 12);
        juce::MidiBuffer old;
        test::check (g.drain (old, 512) == 1 && old.getFirstEventTime() == 12, "the old drain keeps an event's offset");
    }

    // 2. MidiRecorder: the ring keeps what is pushed while it records, counts what it has no room for, and nothing when stopped
    {
        MidiRecorder r;
        r.push (0, (const std::uint8_t*) "\x90\x40\x64", 3);
        std::vector<MidiRecorder::Event> none;
        r.start();
        r.stop();
        r.drainAll (none);
        test::check (none.empty(), "a push while the recorder is stopped keeps nothing");

        r.start();
        for (int i = 0; i < MidiRecorder::kCapacity + 1; ++i)
        {
            const std::uint8_t msg[3] = { 0x90, (std::uint8_t) (i & 0x7F), 100 };
            r.push (i, msg, 3);
        }
        test::check (r.lostEvents() == 1, test::fmt ("one event more than the ring holds: 1 lost (got %d)", (int) r.lostEvents()));
        r.stop();
        std::vector<MidiRecorder::Event> out;
        r.drainAll (out);
        test::check (out.size() == (size_t) MidiRecorder::kCapacity && out.front().position == 0
                         && out.back().position == MidiRecorder::kCapacity - 1 && out.front().size == 3 && out.front().bytes[0] == 0x90,
                     "the ring hands back all the others in order, with their bytes");
    }

    // 3. The spec's note: 120 bpm, 48 kHz, no latency. C4 on at sample 24000 and off at 48000 is one clip with one note at beat 1 lasting one
    // beat, velocity kept; the clip is in one undo step with the take (the Editor gesture) and undo takes it out
    {
        Session s;
        s.adoptRate (48000.0, err);
        const int t = s.addMidiTrack ("Keys");
        test::check (s.setTrackArm (t, true, err), "the MIDI track is armed");
        s.midiRecorder.start();
        playInputBlocks (s, { { 24000, 0x90, 60, 100 }, { 48000, 0x80, 60, 0 } }, 49152);
        s.midiRecorder.stop();
        std::vector<MidiRecorder::Event> events;
        s.midiRecorder.drainAll (events);
        test::check (events.size() == 2 && events[0].position == 24000 && events[1].position == 48000,
                     test::fmt ("the input's note on and off are captured at their samples (%d events)", (int) events.size()));

        Editor ed (s);
        {
            Editor::Gesture take (ed, "Record");
            test::check (finishMidiRecording (events, 49152, 0, { t }, s.tempo, ed, err) && err.isEmpty(), "the take becomes its MIDI clip: " + err);
        }
        const auto& clips = s.tracks[(size_t) t]->midiClips;
        test::check (clips.size() == 1, "one MIDI clip on the track");
        if (clips.size() == 1)
        {
            const auto& n = clips[0].notes;
            test::check (n.size() == 1 && std::abs (n[0].startBeat - 1.0) < 1e-4 && std::abs (n[0].durationBeats - 1.0) < 1e-4
                             && n[0].pitch == 60 && n[0].velocity == 100,
                         test::fmt ("one note at beat 1.0 lasting 1.0 beat, velocity 100 (got %zu notes)", n.size()));
            test::check (clips[0].start == 0 && clips[0].length == 96000, "the clip starts at 0 and runs to the bar after the note-off's bar (96000 samples)");
        }
        test::check (ed.undo() && s.tracks[(size_t) t]->midiClips.empty(), "one undo takes the MIDI clip out");
        test::check (ed.redo() && s.tracks[(size_t) t]->midiClips.size() == 1, "and redo brings it back");
    }

    // 4. A note still held at the stop ends there (the transport's position), and the latency moves the note earlier by its samples
    {
        Session s;
        s.adoptRate (48000.0, err);
        const int t = s.addMidiTrack ("Keys");
        s.setTrackArm (t, true, err);
        s.midiRecorder.start();
        playInputBlocks (s, { { 24000, 0x90, 60, 100 } }, 36864);
        s.midiRecorder.stop();
        std::vector<MidiRecorder::Event> events;
        s.midiRecorder.drainAll (events);
        const auto held = buildRecordedMidi (events, 36000, 0, s.tempo);
        test::check (held.notes.size() == 1 && std::abs (held.notes[0].durationBeats - 0.5) < 1e-4,
                     test::fmt ("a held note ends at the stop (36000): 0.5 beats (got %.4f)", held.notes.empty() ? -1.0 : held.notes[0].durationBeats));

        const auto late = buildRecordedMidi (events, 49152, 480, s.tempo);
        test::check (late.notes.size() == 1 && std::abs (late.notes[0].startBeat - 0.98) < 1e-4,
                     test::fmt ("a latency of 480 samples moves the note 480 samples earlier: beat 0.98 (got %.5f)", late.notes.empty() ? -1.0 : late.notes[0].startBeat));
    }

    // 5. The piano roll's preview is not a hardware note: it plays, and the take keeps nothing of it
    {
        Session s;
        s.adoptRate (48000.0, err);
        const int t = s.addMidiTrack ("Keys");
        s.setTrackArm (t, true, err);
        s.midiRecorder.start();
        s.liveMidiFifo.push (0x90, 60, 110, 0);
        juce::AudioBuffer<float> out (2, 512);
        s.processBlock (out, 0);
        s.midiRecorder.stop();
        std::vector<MidiRecorder::Event> events;
        s.midiRecorder.drainAll (events);
        test::check (events.empty(), "the piano roll's preview is not recorded");
        test::check (out.getMagnitude (0, 0, 512) > 0.001f, "and it still plays through the armed track");
    }

    // 6. Punch: a MIDI take keeps only the notes that start inside the punch range, and a note running past the punch-out is cut there
    {
        Session s;
        s.adoptRate (48000.0, err);
        const auto ev = [] (juce::int64 at, int a, int b, int c, int size)
        {
            MidiRecorder::Event e;
            e.position = at;
            e.bytes[0] = (std::uint8_t) a;
            e.bytes[1] = (std::uint8_t) b;
            e.bytes[2] = (std::uint8_t) c;
            e.size = (std::uint8_t) size;
            return e;
        };
        const std::vector<MidiRecorder::Event> notes3 { ev (24000, 0x90, 60, 100, 3), ev (36000, 0x80, 60, 0, 3),
                                                        ev (72000, 0x90, 62, 100, 3), ev (84000, 0x80, 62, 0, 3),
                                                        ev (120000, 0x90, 64, 100, 3), ev (132000, 0x80, 64, 0, 3) };
        const std::pair<juce::int64, juce::int64> punch { 48000, 96000 };
        const auto kept = buildRecordedMidi (notes3, 150000, 0, s.tempo, &punch);
        test::check (kept.notes.size() == 1 && kept.notes[0].pitch == 62 && std::abs (kept.notes[0].startBeat - 3.0) < 1e-4,
                     test::fmt ("punch 1 s to 2 s keeps only the 1.5 s note (got %zu notes)", kept.notes.size()));
        test::check (kept.notes.size() == 1 && kept.length > 0 && kept.start <= 72000 && kept.start + kept.length >= 84000,
                     "the clip's bounds come from the kept note");

        const std::vector<MidiRecorder::Event> cut { ev (91200, 0x90, 60, 100, 3), ev (115200, 0x80, 60, 0, 3) };
        const auto cutNotes = buildRecordedMidi (cut, 150000, 0, s.tempo, &punch);
        test::check (cutNotes.notes.size() == 1 && std::abs (cutNotes.notes[0].durationBeats - 0.2) < 1e-4,
                     test::fmt ("a note at 1.9 s lasting 0.5 s is cut to end at 2.0 s: 0.2 beats (got %.4f)", cutNotes.notes.empty() ? -1.0 : cutNotes.notes[0].durationBeats));
    }

    // 7. Latency: a note that starts before the latency is dropped, not moved to 0; the others keep their shift
    {
        Session s;
        s.adoptRate (48000.0, err);
        const std::vector<MidiRecorder::Event> early { ev7 (100, 0x90, 60, 100), ev7 (3000, 0x80, 60, 0), ev7 (2000, 0x90, 62, 100), ev7 (4000, 0x80, 62, 0) };
        const auto shifted = buildRecordedMidi (early, 49152, 480, s.tempo);
        test::check (shifted.notes.size() == 1 && shifted.notes[0].pitch == 62 && std::abs (shifted.notes[0].startBeat - 1520.0 / 24000.0) < 1e-4,
                     test::fmt ("a note before the latency (sample 100, latency 480) is dropped and the next moves to 1520 (got %zu notes)", shifted.notes.size()));
    }

    // 8. Sustain pedal: a note released while CC 64 is down ends at the pedal up
    {
        Session s;
        s.adoptRate (48000.0, err);
        const std::vector<MidiRecorder::Event> pedalled { ev7 (0, 0x90, 60, 100), ev7 (12000, 0x80, 60, 0), ev7c (6000, 64, 127), ev7c (36000, 64, 0) };
        const auto held = buildRecordedMidi (pedalled, 49152, 0, s.tempo);
        test::check (held.notes.size() == 1 && std::abs (held.notes[0].durationBeats - 1.5) < 1e-4,
                     test::fmt ("a note held by the pedal lasts to the pedal up (36000): 1.5 beats (got %.4f)", held.notes.empty() ? -1.0 : held.notes[0].durationBeats));

        const std::vector<MidiRecorder::Event> replayed { ev7 (0, 0x90, 60, 100), ev7 (12000, 0x80, 60, 0), ev7c (6000, 64, 127), ev7 (24000, 0x90, 60, 100),
                                                          ev7 (30000, 0x80, 60, 0), ev7c (36000, 64, 0) };
        const auto again = buildRecordedMidi (replayed, 49152, 0, s.tempo);
        test::check (again.notes.size() == 2 && std::abs (again.notes[0].durationBeats - 1.0) < 1e-4 && std::abs (again.notes[1].durationBeats - 0.5) < 1e-4,
                     test::fmt ("the same key played again ends the held note (1.0 beat), the next lasts to the pedal up (0.5 beat) (got %zu notes)", again.notes.size()));
    }
}
