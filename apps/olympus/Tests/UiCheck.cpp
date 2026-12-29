// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The window driven without a screen: the project buttons, the transport (play, the loop's wrap, the end of the audio, the metronome, the
// tempo, the time signature, the grid, snap, undo and redo, zoom), the keys, import at the playhead, tracks and chains, projects, renders,
// the notes and the layout; and the arrangement's geometry, drags and menus through its methods.
//
//   OlympusUiCheck

#include "WindowSupport.h"

// The sections of Window/*.cpp, one file per topic.
void section0();
void section1();
void section2();
void section3();
void section4();
void section5();
void section6();
void section7();
void section8();
void section9();
void section11();
void section12();
void section13();
void section17();
void section18();
void section19();
void section10();
void section14();
void section15();
void section16();
void section20();
void section21();
void section22();
void section23();
void section24();
void section25();
void section27();
void section28();
void section29();
void section30();
void section31();
void section32();
void section33();
void section34();
void section35();
void section36();
void section37();
void section38();
void section39();
void section39b();
void section40();
void section41();
void section42();
void section53();
void section54();
void section55();
void section58();
void section59();
void section60();
void section61();
void section62();
void section63();
void section64();
void section65();
void section66();
void section67();
void section68();
void section69();
void section69b();
void section69c();
void section69d();
void section70();
void section71();
void section72();
void section73();
void section74();
void section75();
void section76();
void section78();
void section77();
void section79();
void section80();
void section81();
void section82();
void section83();
void section84();

int main (int argc, char* argv[])
{
    std::setvbuf (stdout, nullptr, _IOLBF, 0);   // a crash then leaves the last line printed in the CI log, not the last 4 KiB lost
    juce::ScopedJuceInitialiser_GUI gui;
    const juce::String only = argc == 2 ? juce::String::fromUTF8 (argv[1]) : juce::String(); // "OlympusUiCheck 42" runs section [42]; 55 runs [56] and [57] too
    struct Section { const char* name; void (*run)(); };
    static constexpr Section kSections[] = {
        { "0", section0 },
        { "1", section1 },
        { "2", section2 },
        { "3", section3 },
        { "4", section4 },
        { "5", section5 },
        { "6", section6 },
        { "7", section7 },
        { "8", section8 },
        { "9", section9 },
        { "11", section11 },
        { "12", section12 },
        { "13", section13 },
        { "17", section17 },
        { "18", section18 },
        { "19", section19 },
        { "10", section10 },
        { "14", section14 },
        { "15", section15 },
        { "16", section16 },
        { "20", section20 },
        { "21", section21 },
        { "22", section22 },
        { "23", section23 },
        { "24", section24 },
        { "25", section25 },
        { "27", section27 },
        { "28", section28 },
        { "29", section29 },
        { "30", section30 },
        { "31", section31 },
        { "32", section32 },
        { "33", section33 },
        { "34", section34 },
        { "35", section35 },
        { "36", section36 },
        { "37", section37 },
        { "38", section38 },
        { "39", section39 },
        { "39b", section39b },
        { "40", section40 },
        { "41", section41 },
        { "42", section42 },
        { "53", section53 },
        { "54", section54 },
        { "55", section55 },
        { "58", section58 },
        { "59", section59 },
        { "60", section60 },
        { "61", section61 },
        { "62", section62 },
        { "63", section63 },
        { "64", section64 },
        { "65", section65 },
        { "66", section66 },
        { "67", section67 },
        { "68", section68 },
        { "69", section69 },
        { "69b", section69b },
        { "69c", section69c },
        { "69d", section69d },
        { "70", section70 },
        { "71", section71 },
        { "72", section72 },
        { "73", section73 },
        { "74", section74 },
        { "75", section75 },
        { "76", section76 },
        { "78", section78 },
        { "77", section77 },
        { "79", section79 },
        { "80", section80 },
        { "81", section81 },
        { "82", section82 },
        { "83", section83 },
        { "84", section84 },
    };
    int ran = 0;
    for (const auto& s : kSections)
        if (only.isEmpty() || only == s.name)
        {
            s.run();
            ++ran;
        }
    test::check (ran > 0, "a section was run");
    tempFolder().deleteRecursively();
    return test::finish ("OlympusUiCheck");
}
