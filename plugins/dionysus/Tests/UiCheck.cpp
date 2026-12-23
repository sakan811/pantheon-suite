// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Builds the editor on the real processor and checks what a host and a user would meet: the parameters, the name, the controls, the latency the host is told,
// the audio path, the state, and the notes.

#include "Advice.h"
#include "Check.h"
#include "PluginEditor.h"
#include "../../../shared/ui/Tests/PresetChecks.h"
#include <pantheon/ui/Scaled.h>

using namespace dionysus;
using test::check;
using test::fmt;

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    const ui::checks::PresetSandbox presetSandbox; // the user's own presets are never read or written here
    std::printf ("Dionysus UI check\n");
    DionysusProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);

    check (proc.getName() == juce::String (gui::kProjectWord) + " " + gui::kPluginWord, "the reported name is the nameplate's two words");
    check (proc.getParameters().size() == 10, fmt ("%d parameters: drive, curve, bias, tone, mix, output, auto gain, oversampling, low cut and ADAA", proc.getParameters().size()));
    check (shapeNames.size() == kNumShapes && oversamplingNames.size() == kNumOversampling, "the choice lists match the engine's");
    const auto d = readParams (proc.apvts);
    check (std::fabs (d.driveDb - 12.0f) < 0.01f && d.shape == Shape::tape && std::fabs (d.bias) < 1e-4f && std::fabs (d.tone) < 1e-4f && d.mix > 0.999f && d.autoGain && d.oversampling == 1 && d.lowCutHz <= 20.5f,
           "a new instance: 12 dB of drive, tape, no bias or tone, MIX 100%, AUTO GAIN on, 2x, no low cut");
    check (proc.getLatencySamples() == oversamplingLatency (1), fmt ("the host is told %d samples of latency", proc.getLatencySamples()));
    {
        setValue (proc.apvts, id::oversampling, 3.0f);
        juce::AudioBuffer<float> buffer (2, 512);
        buffer.clear();
        juce::MidiBuffer midi;
        proc.processBlock (buffer, midi);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        check (proc.getLatencySamples() == oversamplingLatency (3), fmt ("after OVERSAMPLING is set to 8x the host is told %d samples", proc.getLatencySamples()));
        setValue (proc.apvts, id::oversampling, 1.0f);
    }

    // The audio path through the real processor: MIX 0% is the input, delayed.
    {
        DionysusProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        setValue (q.apvts, id::mix, 0.0f);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        std::vector<float> in, out;
        for (int block = 0; block < 8; ++block)
        {
            for (int i = 0; i < 512; ++i)
                for (int c = 0; c < 2; ++c)
                    buffer.setSample (c, i, 0.3f * std::sin (0.05f * (float) (block * 512 + i) * (float) (c + 1)));
            for (int i = 0; i < 512; ++i)
                in.push_back (buffer.getSample (0, i));
            q.processBlock (buffer, midi);
            for (int i = 0; i < 512; ++i)
                out.push_back (buffer.getSample (0, i));
        }
        const size_t latency = (size_t) q.getLatencySamples();
        bool same = true;
        for (size_t i = latency; i < in.size(); ++i)
            same = same && out[i] == in[i - latency];
        check (same, fmt ("MIX 0%% through the processor is the input delayed by %d samples, bit for bit", (int) latency));
    }

    {
        std::unique_ptr<juce::AudioProcessorEditor> holder (proc.createEditor());
        auto& editor = ui::innerOf<DionysusEditor> (*holder);
        check (ui::hasEditorAspect (editor.getWidth(), editor.getHeight()), "the editor is drawn at 16:10, the shape of every plugin");
        editor.setVisible (true);
        check (editor.shape.getNumItems() == kNumShapes && editor.oversampling.getNumItems() == kNumOversampling, "the selectors have the parameters' items");
        check (editor.getWidth() > 700 && editor.out.getRight() < editor.shape.getX() && editor.autoGain.getRight() <= editor.getWidth() && editor.autoGain.getBottom() < editor.getHeight(), "the controls fit the window");
        editor.autoGain.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        check (! readParams (proc.apvts).autoGain && ui::hasNote (editor.notes(), "AUTO GAIN is off", ui::Severity::info), "AUTO GAIN sets the parameter, and with it off a note says louder sounds better");
        editor.autoGain.triggerClick();
    }

    // The state survives a round trip.
    {
        setValue (proc.apvts, id::drive, 22.5f);
        setValue (proc.apvts, id::shape, (float) (int) Shape::diode);
        setValue (proc.apvts, id::bias, -40.0f);
        juce::MemoryBlock saved;
        proc.getStateInformation (saved);
        DionysusProcessor other;
        other.setStateInformation (saved.getData(), (int) saved.getSize());
        const auto o = readParams (other.apvts);
        check (std::fabs (o.driveDb - 22.5f) < 0.01f && o.shape == Shape::diode && std::fabs (o.bias + 0.4f) < 0.01f, "the state of a session comes back as it was saved");
    }

    // The notes.
    {
        AdviceInput in;
        check (ui::hasNote (adviceFor (in), "BIAS", ui::Severity::info) == false && adviceFor (in).size() <= 2, "a default instance has little to say");
        in.params.mix = 0.0f;
        in.params.oversampling = 0;
        in.params.shape = Shape::clip;
        in.params.driveDb = 26.0f;
        check (ui::hasNote (adviceFor (in), "MIX is 0%", ui::Severity::warning) && ui::hasNote (adviceFor (in), "aliases harshly", ui::Severity::warning) && ui::hasNote (adviceFor (in), "A DRIVE of 26 dB", ui::Severity::info),
               "MIX 0%, a hard curve without oversampling and a heavy drive are flagged");
        in.params.mix = 0.5f;
        in.params.oversampling = 3;
        in.params.bias = 0.4f;
        in.latencyMs = 0.9;
        check (ui::hasNote (adviceFor (in), "BIAS makes even harmonics", ui::Severity::info) && ui::hasNote (adviceFor (in), "dry sound is delayed to match", ui::Severity::info) && ui::hasNote (adviceFor (in), "delays the sound by 1 ms", ui::Severity::info),
               "bias, a parallel mix and the oversampler's delay are explained");
        bool tooLong = false;
        for (const auto& n : adviceFor (in))
            if ((int) n.text.size() > ui::kMaxNoteChars)
            {
                tooLong = true;
                std::printf ("  too long (%d): %s\n", (int) n.text.size(), n.text.c_str());
            }
        in.params.mix = 0.0f;
        in.params.oversampling = 0;
        in.params.autoGain = false;
        in.params.lowCutHz = 120.0f;
        in.delta = true;
        for (const auto& n : adviceFor (in))
            if ((int) n.text.size() > ui::kMaxNoteChars)
            {
                tooLong = true;
                std::printf ("  too long (%d): %s\n", (int) n.text.size(), n.text.c_str());
            }
        check (! tooLong, "every note fits a line of the strip");
    }

    // Bypassed by the host: the sound is still delayed by the oversampler's latency, or the track would jump early.
    {
        DionysusProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        setValue (q.apvts, id::oversampling, 3.0f); // 8x
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        buffer.clear();
        q.processBlock (buffer, midi);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        const int latency = q.getLatencySamples();
        int at = -1, seen = 0;
        for (int block = 0; block < 2; ++block)
        {
            buffer.clear();
            if (block == 0)
                buffer.setSample (0, 0, 1.0f), buffer.setSample (1, 0, 0.5f);
            q.processBlockBypassed (buffer, midi);
            for (int i = 0; i < 512; ++i)
                if (buffer.getSample (0, i) != 0.0f)
                    at = block * 512 + i, ++seen;
        }
        check (latency == oversamplingLatency (3) && at == latency && seen == 1, fmt ("bypassed at 8x, an impulse comes out %d samples late (the reported latency, %d)", at, latency));
    }

    // DELTA, the drive meter and the clip lamp.
    {
        DionysusProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        {
            std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
            auto& editor = ui::innerOf<DionysusEditor> (*holder);
            editor.setVisible (true);
            check (editor.getWidth() == 1000 && editor.lowCut.getRight() <= editor.mix.getX() && editor.deltaButton.getBottom() <= editor.getHeight() && ! editor.deltaButton.getBounds().intersects (editor.autoGain.getBounds())
                       && editor.autoGain.getRight() <= editor.getWidth(),
                   "LOW CUT sits beside TONE and DELTA under AUTO GAIN, overlapping nothing");
            editor.deltaButton.triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            check (q.engine.delta.load() && ui::hasNote (editor.notes(), "DELTA is on", ui::Severity::warning), "DELTA turns the engine's monitor on, and a warning says you do not hear your track");
            check (q.getParameters().size() == 10 && ! (bool) q.apvts.state.getProperty ("delta", false), "DELTA is not a parameter and not in the state: it is never saved or automated");
            q.engine.delta = false;
        }
        check (! q.engine.delta.load(), "closing the editor ends DELTA: monitoring never outlives its window");
        // A loud tone through the processor (the editor is closed, so nothing else reads the meters): the level that reached the curve and the output's peak.
        setValue (q.apvts, id::drive, 24.0f);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        for (int block = 0; block < 20; ++block)
        {
            for (int i = 0; i < 512; ++i)
                for (int c = 0; c < 2; ++c)
                    buffer.setSample (c, i, 0.5f * std::sin (6.2831853f * 220.0f * (float) (block * 512 + i) / 48000.0f));
            q.processBlock (buffer, midi);
        }
        check (std::fabs (q.engine.drivePeak.load() - 0.5f * 15.85f) < 0.5f && q.engine.outPeak.load() > 0.05f,
               fmt ("a 0.5 tone at +24 dB of drive reaches the curve at %.2f (7.9) and the output peaks at %.2f", q.engine.drivePeak.load(), q.engine.outPeak.load()));
        AdviceInput in;
        in.params.lowCutHz = 120.0f;
        check (ui::hasNote (adviceFor (in), "LOW CUT filters the saturated path only", ui::Severity::info), "a low cut at MIX 100% says it is the whole sound");
        in.params.mix = 0.5f;
        check (! ui::hasNote (adviceFor (in), "LOW CUT filters", ui::Severity::info), "... and not under 100%");
    }

    // SET DRIVE: a second of programme while it plays sets DRIVE from its peak; with no sound DRIVE is left alone and the button says so.
    {
        DionysusProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<DionysusEditor> (*holder);
        editor.setVisible (true);
        check (editor.setDriveButton.getRight() <= editor.getWidth() && editor.setDriveButton.getBottom() <= editor.getHeight()
                   && ! editor.setDriveButton.getBounds().intersects (editor.autoGain.getBounds()) && ! editor.setDriveButton.getBounds().intersects (editor.deltaButton.getBounds())
                   && ! editor.setDriveButton.getBounds().intersects (editor.out.getBounds()),
               "SET DRIVE sits under DELTA in the toggle column, overlapping nothing");
        setValue (q.apvts, id::drive, 24.0f);
        editor.setDriveButton.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (1500); // no audio: the second passes, nothing is measured
        check (std::fabs (readParams (q.apvts).driveDb - 24.0f) < 0.01f && editor.setDriveButton.getButtonText() == "NO AUDIO",
               fmt ("SET DRIVE with no sound leaves DRIVE at %.1f dB and says NO AUDIO (button: %s)", readParams (q.apvts).driveDb, editor.setDriveButton.getButtonText().toRawUTF8()));

        // A -12 dBFS sine through the processor at +24 dB: its peak reaches the curve at +12 dB, so SET DRIVE sets DRIVE to 12 dB.
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        editor.setDriveButton.triggerClick();
        for (int block = 0; block < 100 && editor.setDriveButton.getButtonText() != "DRIVE SET"; ++block)
        {
            for (int i = 0; i < 512; ++i)
                for (int c = 0; c < 2; ++c)
                    buffer.setSample (c, i, 0.25f * std::sin (6.2831853f * 1000.0f * (float) (block * 512 + i) / 48000.0f));
            q.processBlock (buffer, midi);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (25);
        }
        check (std::fabs (readParams (q.apvts).driveDb - 12.0f) < 0.15f && editor.setDriveButton.getButtonText() == "DRIVE SET",
               fmt ("SET DRIVE on a -12 dBFS sine at +24 dB sets DRIVE to %.1f dB (12.0) and says DRIVE SET", readParams (q.apvts).driveDb));
        editor.undoControls().undo();
        check (std::fabs (readParams (q.apvts).driveDb - 24.0f) < 0.01f, fmt ("one UNDO takes SET DRIVE back (%.1f dB)", readParams (q.apvts).driveDb));
        editor.undoControls().redo();
    }

    // ADAA: a toggle in the toggle column, off in a new instance, a note while it is set above 1x, and it is kept with the session.
    {
        DionysusProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        check (! readParams (q.apvts).adaa, "ADAA is off in a new instance: the curve as it was");
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<DionysusEditor> (*holder);
        editor.setVisible (true);
        const auto overlaps = [&] (const juce::Component& c) { return c.getBounds().intersects (editor.adaa.getBounds()); };
        check (editor.adaa.getRight() <= editor.getWidth() && editor.adaa.getBottom() <= editor.getHeight() && ! overlaps (editor.autoGain) && ! overlaps (editor.deltaButton)
                   && ! overlaps (editor.setDriveButton) && ! overlaps (editor.oversampling) && editor.adaa.getTooltip().isNotEmpty(),
               "the ADAA toggle sits in the toggle column with a tooltip, overlapping nothing");
        editor.adaa.triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        check (readParams (q.apvts).adaa, "the ADAA toggle sets the parameter");
        check (ui::hasNote (editor.notes(), "ADAA acts at 1x only", ui::Severity::info), "at the default 2x a note says ADAA acts at 1x only");
        setValue (q.apvts, id::oversampling, 0.0f);
        check (! ui::hasNote (editor.notes(), "ADAA acts at 1x only", ui::Severity::info), "at 1x there is no such note");
        for (const auto& n : editor.notes())
            check ((int) n.text.size() <= ui::kMaxNoteChars, fmt ("a note fits the strip (%d characters)", (int) n.text.size()));
        juce::MemoryBlock saved;
        q.getStateInformation (saved);
        DionysusProcessor other;
        other.setStateInformation (saved.getData(), (int) saved.getSize());
        check (readParams (other.apvts).adaa && readParams (other.apvts).oversampling == 0, "ADAA on at 1x is saved with the session");
    }

    // Presets: each applies, has a name and a one-line purpose, the chosen one is kept with the session, and the box is in the header.
    {
        DionysusProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        bool all = q.getNumPrograms() == (int) presets().size() && q.getNumPrograms() >= 6;
        for (int i = 0; i < q.getNumPrograms(); ++i)
        {
            q.setCurrentProgram (i);
            const auto len = std::strlen (presets()[(size_t) i].purpose);
            all = all && q.getProgramName (i).isNotEmpty() && q.getCurrentProgram() == i && len > 20 && len <= 140;
        }
        check (all, fmt ("all %d presets apply, have a name and a one-line purpose", q.getNumPrograms()));
        const auto indexOf = [&] (const char* name)
        {
            for (int i = 0; i < q.getNumPrograms(); ++i)
                if (q.getProgramName (i) == name)
                    return i;
            check (false, std::string ("a preset called ") + name);
            return 0;
        };
        const auto raw = [&] (const juce::String& pid) { return q.apvts.getRawParameterValue (pid)->load(); };
        q.setCurrentProgram (indexOf ("Fold Fuzz"));
        check ((int) raw (id::shape) == 4 && (int) raw (id::oversampling) == 3 && std::fabs (raw (id::mix) - 60.0f) < 0.5f, "Fold Fuzz: the fold curve, 8x oversampling, 60% mix");
        q.setCurrentProgram (0);
        check ((int) raw (id::shape) == 0 && (int) raw (id::oversampling) == 1 && std::fabs (raw (id::mix) - 100.0f) < 0.5f && std::fabs (raw (id::drive) - 12.0f) < 0.1f, "Init is the defaults");
        const int chosen = indexOf ("Parallel Grit");
        q.setCurrentProgram (chosen);
        check ((int) raw (id::shape) == 3 && std::fabs (raw (id::mix) - 30.0f) < 0.5f && std::fabs (raw (id::lowCut) - 120.0f) < 1.0f, "Parallel Grit: the diode curve under the dry sound, with the bass kept out of it (LOW CUT 120 Hz)");
        q.setCurrentProgram (0);
        check (raw (id::lowCut) <= 20.5f, "a preset that does not list LOW CUT leaves it Off");
        q.setCurrentProgram (chosen);
        juce::MemoryBlock saved;
        q.getStateInformation (saved);
        DionysusProcessor other;
        other.setStateInformation (saved.getData(), (int) saved.getSize());
        check (other.getCurrentProgram() == chosen, "the chosen preset is saved with the session");
        std::unique_ptr<juce::AudioProcessorEditor> holder (q.createEditor());
        auto& editor = ui::innerOf<DionysusEditor> (*holder);
        editor.setVisible (true);
        check (editor.presetBox.getNumItems() == q.getNumPrograms() + 1 && editor.presetBox.getSelectedId() == chosen + 1, "the editor's preset box lists the presets and shows the current one");
        check (editor.presetBox.getRight() < editor.getWidth() && ! editor.presetBox.getBounds().intersects (editor.guideButton.getBounds()), "the preset box fits the header beside the GUIDE button");
    }

    std::printf ("\nThe user's own presets\n");
    {
        const auto say = [] (bool ok, const juce::String& what) { check (ok, what.toStdString()); };
        ui::checks::userPresets<DionysusProcessor, DionysusEditor> (say, [] (DionysusProcessor& p) -> ui::UserPresets& { return p.programs.user; },
            [] (DionysusEditor& e) -> ui::PresetBox& { return e.presetBox; }, "drive", "");
        std::printf ("\nUNDO / REDO and A / B\n");
        ui::checks::undoAndAb<DionysusProcessor, DionysusEditor> (say, "drive");
    }

    return test::finish ("DionysusUiCheck");
}
