// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Writes the frames of the README animation: the editor while the demo programme plays.
#include "support.h"

int runFrames (const char* outDir)
{
    constexpr double fs = 48000.0;
    constexpr int kNumFrames = 30;
    ThemisProcessor proc;
    proc.setPlayConfigDetails (2, 2, fs, 512);
    proc.prepareToPlay (fs, 512);

    auto* target = proc.apvts.getParameter (params::target);
    target->setValueNotifyingHost (target->convertTo0to1 (static_cast<float> (params::kDefaultTarget)));
    auto* avg = proc.apvts.getParameter (params::avgTime);
    avg->setValueNotifyingHost (avg->convertTo0to1 (static_cast<float> (params::kDefaultAvgTime)));
    auto* deviceParam = proc.apvts.getParameter (params::device);
    deviceParam->setValueNotifyingHost (deviceParam->convertTo0to1 (1.0f));

    std::vector<float> l, r;
    buildDemoProgramme (45.0, fs, 0.0005, l, r);

    std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
    if (editor == nullptr)
        return 1;
    editor->setSize (kEditorWidth, kEditorHeight);

    const juce::String dirArg (outDir);
    const juce::File dir = juce::File::isAbsolutePath (dirArg)
                             ? juce::File (dirArg)
                             : juce::File::getCurrentWorkingDirectory().getChildFile (dirArg);
    dir.createDirectory();

    const size_t slice = l.size() / static_cast<size_t> (kNumFrames);
    bool ok = true;
    for (int f = 0; f < kNumFrames; ++f)
    {
        const size_t pos = static_cast<size_t> (f) * slice;
        const size_t n = (f + 1 == kNumFrames) ? (l.size() - pos) : slice;
        runBlocks (proc, l.data() + pos, r.data() + pos, n, 512);
        settle();
        pump (60);

        auto img = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        const auto path = dir.getChildFile (juce::String::formatted ("frame_%03d.png", f)).getFullPathName();
        ok = writePng (img, path.toRawUTF8()) && ok;
    }
    proc.releaseResources();
    return ok ? 0 : 1;
}
