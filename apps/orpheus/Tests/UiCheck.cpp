// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The session (undo, partial rendering, project files, export), the player, and the real window driven with synthetic mouse
// events and key presses. Headless: no window is shown and no audio device is opened.
//
//   OrpheusUiCheck     every section, in the order of the table
//   OrpheusUiCheck 3   the section with that number in its heading (0, which prints none: the shape of the window)

#include "Check.h"

#include <juce_gui_basics/juce_gui_basics.h>

// The sections of Window/*.cpp, one file per topic.
void section0();
void section1();
void section2();
void section3();
void section4();
void section5();

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    const std::string only = argc > 1 ? argv[1] : "";
    std::printf ("Orpheus UI check\n");
    struct Section { const char* name; void (*run)(); };
    static constexpr Section sections[] = {
        { "0", section0 },
        { "1", section1 },
        { "2", section2 },
        { "3", section3 },
        { "4", section4 },
        { "5", section5 },
    };
    int ran = 0;
    for (const auto& s : sections)
        if (only.empty() || only == s.name)
        {
            s.run();
            ++ran;
        }
    if (ran == 0)
    {
        std::printf ("no section is called '%s'; the sections are:\n", only.c_str());
        for (const auto& s : sections)
            std::printf ("  %s\n", s.name);
        return 2;
    }
    return test::finish ("OrpheusUiCheck");
}
