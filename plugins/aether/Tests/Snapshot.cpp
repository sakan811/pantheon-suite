// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Renders the plugin editor to a PNG while feeding it a snare-like hit every two and a half seconds, so the displays show real activity.
//
//   AetherSnapshot <out.png>
//   AetherSnapshot --frames <dir>

#include "PluginEditor.h"
#include <pantheon/ui/Scaled.h>
#include <string_view>

int main (int argc, char** argv)
{
    const bool framesMode = argc >= 2 && std::string_view (argv[1]) == "--frames";
    if (argc < (framesMode ? 3 : 2))
    {
        std::printf ("usage: AetherSnapshot <out.png> | --frames <dir>\n");
        return 2;
    }
    const juce::String path (argv[framesMode ? 2 : 1]);
    const auto target = juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File::getCurrentWorkingDirectory().getChildFile (path);
    juce::ScopedJuceInitialiser_GUI gui;
    struct Head : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override { PositionInfo i; i.setBpm (112.0); return i; }
    } head;
    AetherProcessor proc;
    proc.setPlayHead (&head);
    const auto set = [&] (const juce::String& id, float value) { aether::setValue (proc.apvts, id, value); };
    set (aether::id::decay, 2.4f);
    set (aether::id::lowRatio, 1.3f);
    set (aether::id::highRatio, 0.45f);
    set (aether::id::duck, 6.0f);
    set (aether::id::mix, 0.4f);
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
    editor->setVisible (true);
    auto& designed = ui::innerOf<AetherEditor> (*editor); // the editor at the size it is drawn, not as the window scales it

    juce::PNGImageFormat png;
    const auto write = [&] (const juce::File& f)
    {
        f.deleteFile();
        juce::FileOutputStream stream (f);
        return stream.openedOk() && png.writeImageToStream (designed.createComponentSnapshot (designed.getLocalBounds(), true, 1.5f), stream);
    };
    if (framesMode)
        target.createDirectory();
    int frame = 0;
    bool ok = true;
    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;
    for (int block = 0; block < 760; ++block)
    {
        for (int i = 0; i < 512; ++i)
        {
            const int at = block * 512 + i;
            static juce::Random random (7);
            const float t = (float) (at % 120000) / 48000.0f;
            const float x = 0.5f * std::exp (-22.0f * t) * (0.6f * (2.0f * random.nextFloat() - 1.0f) + 0.6f * std::sin (6.2831853f * 190.0f * t));
            buffer.setSample (0, i, x);
            buffer.setSample (1, i, x);
        }
        proc.processBlock (buffer, midi);
        if (block % 3 == 0)
            designed.tickDisplay(); // by the sound's own clock, so the picture is the same on every machine
        if (framesMode && block >= 580 && block % 6 == 0 && frame < 30)
            ok = ok && write (target.getChildFile (juce::String::formatted ("frame_%03d.png", frame++)));
    }
    if (! framesMode)
        ok = write (target);
    std::printf ("%s %s\n", ok ? "wrote" : "could not write", target.getFullPathName().toRawUTF8());
    proc.setPlayHead (nullptr);
    return ok && (! framesMode || frame == 30) ? 0 : 1;
}
