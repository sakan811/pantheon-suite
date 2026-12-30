// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Loads a plugin's built VST3 the way a host does and checks what every plugin of the suite has to do there: process at any rate and block
// size with its parameters moving, zero bad input, keep its state, load its presets, run in mono if it says it can, and open its editor.
// `pantheon_add_host_check` (../CMakeLists.txt) makes <Name>HostCheck of it. It knows no plugin; one with more to
// check (a latency that changes, say) has a HostCheck.cpp of its own.
//
//   <Name>HostCheck <path/to/the plugin.vst3>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <limits>
#include <random>
#include <vector>

namespace
{
int failures = 0;

void check (bool ok, const juce::String& what)
{
    std::printf ("  [%s] %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}

void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

bool allFinite (const juce::AudioBuffer<float>& b)
{
    for (int c = 0; c < b.getNumChannels(); ++c)
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (! std::isfinite (b.getSample (c, i)) || std::fabs (b.getSample (c, i)) > 10000.0f)
                return false;
    return true;
}

// The parameters of the plugin itself. The VST3 wrapper adds its own: 2080 "MIDI CC" ones for a plugin that takes
// MIDI, which are not saved, and "Program", which would put a preset in place of the random values (the presets are checked by themselves).
std::vector<juce::AudioProcessorParameter*> settingsOf (juce::AudioPluginInstance& plugin)
{
    std::vector<juce::AudioProcessorParameter*> list;
    for (auto* p : plugin.getParameters())
        if (! p->getName (100).startsWith ("MIDI CC ") && p->getName (100) != "Program")
            list.push_back (p);
    return list;
}

class Rig
{
public:
    explicit Rig (juce::AudioPluginInstance& p) : plugin (p), settings (settingsOf (p)) {}

    float unit() { return uniform (rng); }

    // A value a host could really send: a stepped parameter gets one of its own steps, so that it reads back as it was given.
    void scramble()
    {
        for (auto* p : settings)
        {
            const int steps = p->getNumSteps();
            p->setValue (p->isDiscrete() && steps > 1 ? (float) std::min ((int) (unit() * (float) steps), steps - 1) / (float) (steps - 1) : unit());
        }
        // The host's own Bypass is one of them, and a bypassed plugin checks nothing.
        if (auto* bypass = plugin.getBypassParameter())
            bypass->setValue (0.0f);
    }

    void prepare (double rate, int size)
    {
        plugin.setRateAndBufferSizeDetails (rate, size);
        plugin.prepareToPlay (rate, size);
        // As many channels as the buses really have (a sidechain included), never a number of our own: the wrapper trusts the buffer.
        buffer.setSize (std::max (plugin.getTotalNumInputChannels(), plugin.getTotalNumOutputChannels()), size);
    }

    // One block of noise, with a note held over every other block for a plugin that plays them. False when the output is not sound.
    bool run (float level = 0.7f, float poison = 0.0f)
    {
        for (int c = 0; c < buffer.getNumChannels(); ++c)
            for (int i = 0; i < buffer.getNumSamples(); ++i)
                buffer.setSample (c, i, poison != 0.0f && i % 7 == 3 ? poison : level * (2.0f * unit() - 1.0f));
        given.makeCopyOf (buffer);
        midi.clear();
        if (plugin.acceptsMidi())
            midi.addEvent (count++ % 2 == 0 ? juce::MidiMessage::noteOn (1, 60, 0.8f) : juce::MidiMessage::noteOff (1, 60), 0);
        plugin.processBlock (buffer, midi);
        return allFinite (buffer);
    }

    // Whether the last block came out as it went in, every bit of it (NaN is not equal to itself, so the bits are compared).
    bool untouched() const
    {
        for (int c = 0; c < buffer.getNumChannels(); ++c)
            if (std::memcmp (buffer.getReadPointer (c), given.getReadPointer (c), sizeof (float) * (size_t) buffer.getNumSamples()) != 0)
                return false;
        return true;
    }

private:
    juce::AudioPluginInstance& plugin;
    std::vector<juce::AudioProcessorParameter*> settings;
    juce::AudioBuffer<float> buffer, given;
    juce::MidiBuffer midi;
    std::mt19937 rng { 7 };
    std::uniform_real_distribution<float> uniform { 0.0f, 1.0f };
    int count = 0;
};

void checkProcessing (juce::AudioPluginInstance& plugin, Rig& rig)
{
    std::printf ("\nProcessing\n");
    bool all = true;
    for (double rate : { 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
        for (int size : { 1, 32, 480, 1024, 4096 })
        {
            rig.prepare (rate, size);
            bool ok = true;
            for (int block = 0; block < std::max (4, 6000 / size) && ok; ++block)
            {
                if (block % 2 == 0)
                    rig.scramble();
                ok = rig.run();
            }
            plugin.releaseResources();
            if (! ok)
                check (false, juce::String (rate) + " Hz, block " + juce::String (size) + ": non-finite or runaway output");
            all = all && ok;
        }
    check (all, "5 sample rates x 5 block sizes with the parameters moving: the output is always finite");

    rig.prepare (48000.0, 512);
    bool ok = true;
    for (float poison : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
    {
        const bool clean = rig.run (0.5f, poison);
       #if PANTHEON_HOST_CHECK_PASS_THROUGH
        juce::ignoreUnused (clean);
        ok = rig.untouched() && ok; // it promises to change nothing, so the bad sample goes on; what counts is that none stays behind
       #else
        ok = clean && ok;
       #endif
        for (int block = 0; block < 20; ++block) // what got into a filter or a delay line comes out later
            ok = rig.run (0.5f) && ok;
    }
   #if PANTHEON_HOST_CHECK_PASS_THROUGH
    check (ok, "a block with NaN and infinity passes bit for bit, and the ones after it are clean");
   #else
    check (ok, "NaN and infinity on the input never reach the output, in that block or later");
   #endif
    plugin.releaseResources();
}

void checkMono (juce::AudioPluginInstance& plugin, Rig& rig)
{
    // Changed with setBusesLayout, as a host does; the play config alone would leave the plugin's buses stereo.
    const auto original = plugin.getBusesLayout();
    auto mono = original;
    if (! mono.inputBuses.isEmpty()) mono.inputBuses.getReference (0) = juce::AudioChannelSet::mono();
    if (! mono.outputBuses.isEmpty()) mono.outputBuses.getReference (0) = juce::AudioChannelSet::mono();
    if (! plugin.checkBusesLayoutSupported (mono) || ! plugin.setBusesLayout (mono))
    {
        std::printf ("  (no mono layout: not run)\n");
        return;
    }
    rig.prepare (48000.0, 256);
    bool ok = true;
    for (int block = 0; block < 20; ++block)
    {
        if (block % 4 == 0)
            rig.scramble();
        ok = rig.run() && ok;
    }
    check (ok, "a mono track works with the parameters moving");
    plugin.releaseResources();
    check (plugin.setBusesLayout (original), "and the first layout comes back");
}

void checkState (juce::AudioPluginInstance& plugin, Rig& rig)
{
    std::printf ("\nState and presets\n");
    rig.prepare (48000.0, 512);
    rig.scramble();
    const auto settings = settingsOf (plugin);
    std::vector<juce::String> before; // as shown: a stepped parameter rounds its normalised value
    for (auto* p : settings)
        before.push_back (p->getCurrentValueAsText());
    juce::MemoryBlock state;
    plugin.getStateInformation (state);
    rig.scramble();
    plugin.setStateInformation (state.getData(), (int) state.getSize());
    int wrong = 0;
    size_t index = 0;
    for (auto* p : settings)
    {
        const auto now = p->getCurrentValueAsText();
        if (now != before[index])
        {
            ++wrong;
            std::printf ("    %s was '%s', is '%s'\n", p->getName (50).toRawUTF8(), before[index].toRawUTF8(), now.toRawUTF8());
        }
        ++index;
    }
    check (wrong == 0, "a saved state brings back all " + juce::String ((int) before.size()) + " parameters (" + juce::String ((int) state.getSize()) + " bytes)");

    // A host may write any number to a switch, and shows it: after a session is loaded it is the 0 or 1 that was saved, not the 0.8 that only means the same.
    std::vector<std::pair<juce::AudioProcessorParameter*, float>> switches; // two steps: over VST3 a parameter does not say that it is a switch
    for (auto* p : settings)
        if (p->isDiscrete() && p->getNumSteps() == 2 && p != plugin.getBypassParameter())
            switches.push_back ({ p, p->getValue() });
    plugin.getStateInformation (state);
    for (auto& [p, saved] : switches)
        p->setValue (saved >= 0.5f ? 0.8f : 0.2f);
    rig.run(); // hands them to the plugin
    plugin.setStateInformation (state.getData(), (int) state.getSize());
    pump (50);
    juce::StringArray left;
    for (auto& [p, saved] : switches)
        if (std::fabs (p->getValue() - saved) > 1.0e-6f)
            left.add (p->getName (40) + " " + juce::String (p->getValue(), 2) + ", was " + juce::String (saved, 2));
    check (left.isEmpty(), "and its " + juce::String ((int) switches.size()) + " switches come back as the 0 or 1 that was saved" + (left.isEmpty() ? juce::String() : ": " + left.joinIntoString (", ")));

    if (plugin.getNumPrograms() < 1)
    {
        std::printf ("  (no presets offered to the host: not run)\n"); // the wrapper offers none when there is only one
        return;
    }
    bool ok = true;
    for (int i = 0; i < plugin.getNumPrograms(); ++i)
    {
        plugin.setCurrentProgram (i);
        ok = plugin.getProgramName (i).isNotEmpty() && rig.run (0.3f) && ok;
    }
    check (ok, "all " + juce::String (plugin.getNumPrograms()) + " presets have a name, load and process");
}
}

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0); // a crash in the plugin must not take the report with it
    if (argc < 2)
    {
        std::printf ("usage: %s <plugin.vst3>\n", argv[0]);
        return 2;
    }

    juce::ScopedJuceInitialiser_GUI gui;
    juce::AudioPluginFormatManager formats;
    formats.addFormat (std::make_unique<juce::VST3PluginFormat>());
    juce::OwnedArray<juce::PluginDescription> found;
    formats.getFormat (0)->findAllTypesForFile (found, juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[1])).getFullPathName());
    if (found.isEmpty())
    {
        std::printf ("no plugin found at %s\n", argv[1]);
        return 2;
    }

    juce::String error;
    auto plugin = formats.createPluginInstance (*found[0], 48000.0, 512, error);
    if (plugin == nullptr)
    {
        std::printf ("instantiate failed: %s\n", error.toRawUTF8());
        return 2;
    }
    std::printf ("%s %s\n", found[0]->name.toRawUTF8(), found[0]->version.toRawUTF8());
    check (! settingsOf (*plugin).empty(), "loaded, with " + juce::String ((int) settingsOf (*plugin).size()) + " parameters");

    {
        Rig rig (*plugin);
        checkProcessing (*plugin, rig);
        checkMono (*plugin, rig);
        checkState (*plugin, rig);

        std::printf ("\nEditor\n");
        const std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
        check (editor != nullptr && editor->getWidth() > 0, "the editor opens");
        pump (100);
    }
    plugin->releaseResources();
    plugin.reset();

    std::printf ("\nHOST CHECK %s (%d failure%s)\n", failures == 0 ? "PASSED" : "FAILED", failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}
