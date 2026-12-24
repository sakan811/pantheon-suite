// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Builds the editor on the real processor and checks what a host and a user would meet: the parameters, the name, the controls, the audio path,
// the state, and the notes.

#include "Advice.h"
#include "Check.h"
#include "PluginEditor.h"
#include "../../../shared/ui/Tests/PresetChecks.h"
#include <cmath>
#include <cstring>
#include <pantheon/ui/Aspect.h>
#include <pantheon/ui/Scaled.h>

using namespace aether;
using test::check;
using test::fmt;

namespace
{
void prepare (AetherProcessor& p, int in = 2, int out = 2)
{
    p.setPlayConfigDetails (in, out, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);
}
// A click through the processor: its first channel (or `channel`), `seconds` of it.
std::vector<float> click (AetherProcessor& p, double seconds, int channel = 0, int channels = 2)
{
    std::vector<float> heard;
    juce::AudioBuffer<float> buffer (channels, 512);
    juce::MidiBuffer midi;
    for (int block = 0; block < (int) (seconds * 48000.0 / 512.0); ++block)
    {
        buffer.clear();
        if (block == 0)
            for (int c = 0; c < p.getMainBusNumInputChannels(); ++c)
                buffer.setSample (c, 0, 1.0f);
        p.processBlock (buffer, midi);
        for (int i = 0; i < 512; ++i)
            heard.push_back (buffer.getSample (channel, i));
    }
    return heard;
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    const ui::checks::PresetSandbox presetSandbox; // the user's own presets are never read or written here
    std::printf ("Aether UI check\n");
    AetherProcessor proc;
    prepare (proc);

    check (proc.getName() == juce::String (gui::kProjectWord) + " " + gui::kPluginWord, "the reported name is the nameplate's two words");
    check (proc.getParameters().size() == 13, fmt ("%d parameters: type, pre-delay, size, decay, low and high decay, early, mod, two cuts, duck, width and mix", proc.getParameters().size()));
    check (proc.getLatencySamples() == 0, "no latency is reported");
    {
        // every setting's default is the engine's own, and its text reads back as the same value
        bool same = true, reads = true;
        for (auto* param : proc.getParameters())
        {
            auto* r = dynamic_cast<juce::RangedAudioParameter*> (param);
            same = same && std::fabs (r->getValue() - r->getDefaultValue()) < 1e-6f;
            for (const float v : { 0.0f, 0.35f, 0.8f, 1.0f })
            {
                r->setValueNotifyingHost (v);
                const auto text = r->getCurrentValueAsText();
                const float back = r->getValueForText (text);
                if (! r->isDiscrete() && std::fabs (back - r->getValue()) > 0.02f) // a switch or a list has steps of its own
                {
                    reads = false;
                    std::printf ("  %s: %s reads back as %.3f, not %.3f\n", r->paramID.toRawUTF8(), text.toRawUTF8(), back, r->getValue());
                }
            }
            r->setValueNotifyingHost (r->getDefaultValue());
        }
        check (same, "a new instance is at its defaults");
        check (reads, "what a knob shows can be typed back in (units, k, Off)");
    }

    // The audio path through the real processor.
    {
        AetherProcessor q;
        setValue (q.apvts, id::mix, 1.0f);
        setValue (q.apvts, id::decay, 0.5f);
        prepare (q);
        const auto heard = click (q, 1.5);
        const auto energy = [&] (double from, double to) { double e = 0.0; for (auto i = (size_t) (from * 48000.0); i < (size_t) (to * 48000.0); ++i) e += (double) heard[i] * heard[i]; return 10.0 * std::log10 (e + 1e-20); };
        const double fall = energy (0.15, 0.2) - energy (0.4, 0.45);
        check (heard[0] == 0.0f && std::fabs (fall - 30.0) < 6.0, fmt ("through the processor: DECAY 0.5 s falls %.0f dB in 250 ms (30)", fall));
        check (std::fabs (q.getTailLengthSeconds() - tailSeconds (readParams (q.apvts))) < 1e-9 && q.getTailLengthSeconds() >= 0.5, "the host is told how long the reverb rings");
        const auto right = [&] { AetherProcessor r; setValue (r.apvts, id::mix, 1.0f); prepare (r); return click (r, 0.5, 1); }();
        const auto left = [&] { AetherProcessor r; setValue (r.apvts, id::mix, 1.0f); prepare (r); return click (r, 0.5, 0); }();
        check (left != right, "the two sides of the reverb differ");
    }

    // The editor.
    {
        std::unique_ptr<juce::AudioProcessorEditor> holder (proc.createEditor());
        auto& editor = ui::innerOf<AetherEditor> (*holder);
        editor.setVisible (true);
        check (ui::hasEditorAspect (editor.getWidth(), editor.getHeight()), "the editor is drawn at 16:10, the shape of every plugin");
        std::vector<juce::Component*> all { &editor.presetBox, &editor.guideButton, &editor.undoButtons, &editor.abButtons, &editor.type };
        for (auto* k : editor.knobs())
            all.push_back (k);
        bool inside = true, apart = true;
        for (size_t a = 0; a < all.size(); ++a)
        {
            inside = inside && ! all[a]->getBounds().isEmpty() && editor.getLocalBounds().withTrimmedBottom (ui::kNoteStripHeight).contains (all[a]->getBounds());
            for (size_t b = a + 1; b < all.size(); ++b)
                apart = apart && ! all[a]->getBounds().intersects (all[b]->getBounds());
        }
        check (inside && apart, fmt ("all %d controls are inside the window, above the notes, and none covers another", (int) all.size()));
        setValue (proc.apvts, id::mix, 0.5f);
        click (proc, 0.6);
        editor.tickDisplay();
        check (editor.wetHistory().loudestDb() > -40.0f, fmt ("the level display follows the wet sound (%.1f dB)", editor.wetHistory().loudestDb()));
        proc.apvts.getParameter (id::mix)->setValueNotifyingHost (proc.apvts.getParameter (id::mix)->getDefaultValue());
    }

    // Presets: each applies, has a name and a one-line purpose, and the chosen one is kept with the session.
    {
        AetherProcessor q;
        prepare (q);
        bool all = q.getNumPrograms() == (int) presets().size() && q.getNumPrograms() >= 5;
        for (int i = 0; i < q.getNumPrograms(); ++i)
        {
            q.setCurrentProgram (i);
            const auto len = std::strlen (presets()[(size_t) i].purpose);
            all = all && q.getProgramName (i).isNotEmpty() && q.getCurrentProgram() == i && len > 20 && len <= 140;
            for (const auto& [pid, value] : presets()[(size_t) i].values)
            {
                auto* param = q.apvts.getParameter (pid);
                all = all && param != nullptr && std::fabs (param->convertFrom0to1 (param->getValue()) - value) <= 0.011f * std::max (1.0f, std::fabs (value));
            }
            // a preset made for a send says so, and only that one does
            all = all && (readParams (q.apvts).mix > 0.999f) == (std::strstr (presets()[(size_t) i].purpose, "For a send") != nullptr);
            const auto tail = click (q, 1.0);
            for (const float x : tail)
                all = all && std::isfinite (x) && std::fabs (x) < 4.0f;
        }
        check (all, fmt ("all %d presets apply with the values they name, sound, and say what they are for (and which are for a send)", q.getNumPrograms()));
        q.setCurrentProgram (2);
        juce::MemoryBlock saved;
        q.getStateInformation (saved);
        AetherProcessor other;
        other.setStateInformation (saved.getData(), (int) saved.getSize());
        check (other.getCurrentProgram() == 2 && ui::checks::same (ui::checks::settingsOf (q), ui::checks::settingsOf (other)), "the chosen preset and every setting are saved with the session");
    }

    // One channel in, two out; one in, one out; and what a bypass passes.
    {
        AetherProcessor m;
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (juce::AudioChannelSet::mono());
        layout.outputBuses.add (juce::AudioChannelSet::stereo());
        check (m.checkBusesLayoutSupported (layout) && m.setBusesLayout (layout), "a mono track can go in and a stereo one come out");
        m.prepareToPlay (48000.0, 512);
        setValue (m.apvts, id::mix, 0.0f);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        buffer.clear();
        buffer.setSample (0, 9, 0.5f);
        m.processBlock (buffer, midi);
        const bool both = buffer.getSample (0, 9) == 0.5f && buffer.getSample (1, 9) == 0.5f;
        buffer.clear();
        buffer.setSample (0, 9, 0.5f);
        m.processBlockBypassed (buffer, midi);
        check (both && buffer.getSample (0, 9) == 0.5f && buffer.getSample (1, 9) == 0.5f, "its dry sound is on both sides, playing or bypassed");
    }

    // The notes.
    {
        AdviceInput in;
        check (adviceFor (in).empty(), "a default instance has nothing to warn about");
        in.params.mix = 0.0f;
        check (ui::hasNote (adviceFor (in), "MIX is 0 %", ui::Severity::warning), "MIX 0 is flagged");
        in.params.mix = 0.5f;
        in.params.lowCutHz = 20.0f;
        in.params.decayS = 8.0f;
        in.params.type = Type::plate;
        in.params.preDelayMs = 150.0f;
        check (ui::hasNote (adviceFor (in), "Bass goes into the reverb", ui::Severity::warning) && ui::hasNote (adviceFor (in), "covers the gaps", ui::Severity::info) && ui::hasNote (adviceFor (in), "A plate has no early", ui::Severity::info) &&
                   ui::hasNote (adviceFor (in), "loud next to the sound", ui::Severity::info) && ui::hasNote (adviceFor (in), "heard as an echo", ui::Severity::info),
               "bass in the tail, a long decay, EARLY on a plate, a loud reverb and a long pre-delay are explained");
        bool fits = true;
        for (const auto& n : adviceFor (in))
            if ((int) n.text.size() > ui::kMaxNoteChars)
            {
                fits = false;
                std::printf ("  too long (%d): %s\n", (int) n.text.size(), n.text.c_str());
            }
        in.params.mix = 1.0f;
        check (fits && ui::hasNote (adviceFor (in), "Right on a send", ui::Severity::info), "every note fits a line of the strip, and MIX 100 % is explained");
    }

    std::printf ("\nThe user's own presets\n");
    {
        const auto say = [] (bool ok, const juce::String& what) { check (ok, what.toStdString()); };
        ui::checks::userPresets<AetherProcessor, AetherEditor> (say, [] (AetherProcessor& p) -> ui::UserPresets& { return p.programs.user; },
            [] (AetherEditor& e) -> ui::PresetBox& { return e.presetBox; }, "duck", "");
        std::printf ("\nUNDO / REDO and A / B\n");
        ui::checks::undoAndAb<AetherProcessor, AetherEditor> (say, "duck");
    }

    return test::finish ("AetherUiCheck");
}
