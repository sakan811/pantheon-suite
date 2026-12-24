// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Renders the plugin editor to a PNG while feeding it a phrase of short plucked notes with gaps, so the displays show real activity.
//
//   EchoSnapshot <out.png>
//   EchoSnapshot --frames <dir>

#include "PluginEditor.h"
#include <pantheon/ui/Scaled.h>
#include <string_view>

int main (int argc, char** argv)
{
    const bool framesMode = argc >= 2 && std::string_view (argv[1]) == "--frames";
    if (argc < (framesMode ? 3 : 2))
    {
        std::printf ("usage: EchoSnapshot <out.png> | --frames <dir>\n");
        return 2;
    }
    const juce::String path (argv[framesMode ? 2 : 1]);
    const auto target = juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File::getCurrentWorkingDirectory().getChildFile (path);
    juce::ScopedJuceInitialiser_GUI gui;
    struct Head : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override { PositionInfo i; i.setBpm (112.0); return i; }
    } head;
    EchoProcessor proc;
    proc.setPlayHead (&head);
    const auto set = [&] (const juce::String& id, float value) { echo::setValue (proc.apvts, id, value); };
    set (echo::id::sync, 1.0f);
    set (echo::id::division, 7.0f);
    set (echo::id::mode, 1.0f);
    set (echo::id::feedback, 0.62f);
    set (echo::id::duck, 9.0f);
    set (echo::id::mix, 0.42f);
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
    editor->setVisible (true);
    auto& designed = ui::innerOf<EchoEditor> (*editor); // the editor at the size it is drawn, not as the window scales it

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
            // three notes, then a rest long enough to read the echoes die away
            const int bar = at % 144000, note = bar / 12800;
            const float t = (float) (bar % 12800) / 48000.0f, hz = note == 0 ? 330.0f : (note == 1 ? 440.0f : 523.0f);
            const float x = note < 3 ? 0.4f * std::exp (-14.0f * t) * std::sin (6.2831853f * hz * t) : 0.0f;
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
