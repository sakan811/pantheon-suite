// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Headless smoke test for the JUCE layer: runs the real processor + editor without a host or a display; the groups are in smoke/.
//   ThemisSmoke [--group <name>] [snapshot.png [graphs.png [hold.png]]]
//   ThemisSmoke --frames <dir>
// The optional second image shows every tab of the two history graphs. --group runs one group of the table below, by its number
// (as printed, without the brackets) or its name; the pictures are written by group 6. Without it every group runs, in this order.
#include "smoke/support.h"

#include <string_view>

void passThrough (Smoke&);
void audition (Smoke&);
void previewAndHandOff (Smoke&);
void stereoScope (Smoke&);
void monoFold (Smoke&);
void phaseAndHistory (Smoke&);
void clipping (Smoke&);
void averaging (Smoke&);
void stateRoundTrip (Smoke&);
void learnTarget (Smoke&);
void referencePlayer (Smoke&);
void hostRestart (Smoke&);
void autoReset (Smoke&);
void heldCurveAndTargets (Smoke&);
void editorChecks (Smoke&);

struct Group { const char* number; const char* name; void (*run) (Smoke&); };
static constexpr Group kGroups[] = {
    { "1", "passthrough", passThrough },
    { "1a", "audition", audition },
    { "1a'", "preview", previewAndHandOff },
    { "1b", "scope", stereoScope },
    { "1c", "fold", monoFold },
    { "1d", "phase", phaseAndHistory },
    { "1e", "clipping", clipping },
    { "2", "averaging", averaging },
    { "4", "state", stateRoundTrip },
    { "5", "learn", learnTarget },
    { "5b", "reference", referencePlayer },
    { "5b2", "restart", hostRestart },
    { "5c", "auto-reset", autoReset },
    { "5d", "hold", heldCurveAndTargets },
    { "6", "editor", editorChecks },
};

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    const ui::checks::PresetSandbox sandbox; // no check and no picture reads or writes the user's own presets
    if (argc >= 2 && std::string_view (argv[1]) == "--frames")
    {
        if (argc < 3)
        {
            std::printf ("usage: ThemisSmoke [--group <name>] [snapshot.png [graphs.png [hold.png]]] | --frames <dir>\n");
            return 2;
        }
        return runFrames (argv[2]);
    }
    std::string_view only;
    if (argc >= 2 && std::string_view (argv[1]) == "--group")
    {
        only = argc > 2 ? argv[2] : "";
        if (std::none_of (std::begin (kGroups), std::end (kGroups), [&] (const Group& g) { return only == g.number || only == g.name; }))
        {
            std::printf ("no group is called '%s'. The groups (number, name):\n", argc > 2 ? argv[2] : "");
            for (const auto& g : kGroups)
                std::printf ("  %-4s %s\n", g.number, g.name);
            return 2;
        }
        argc -= 2; // what follows are the image paths, where they are without --group
        argv += 2;
    }
    const double fs = 48000.0;

    ThemisProcessor proc;
    proc.setPlayConfigDetails (2, 2, fs, 512);
    proc.prepareToPlay (fs, 512);

    Smoke smoke { proc, fs, argc, argv };
    for (const auto& g : kGroups)
        if (only.empty() || only == g.number || only == g.name)
            g.run (smoke);

    proc.releaseResources();
    std::printf ("\n%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
