// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Headless DSP verification for Hephaestus. Prints measured numbers (not only pass/fail) so the
// behaviour documented in the README can be checked against reality.
//
//   HephaestusTests      every group, in the order of the table
//   HephaestusTests 5g   the group with that number in its heading

#include "Check.h"

// The groups of Cases/*.cpp, one file per topic.
void testTransparency();
void testSampleRates();
void testLatencyAlignment();
void testAliasing();
void testEvenOdd();
void testBandsActOnTheirRange();
void testExtend();
void testExtendNoteOff();
void testCleanFill();
void testOctaveFill();
void testToneWeights();
void testNyquistGuard();
void testHarmonicSpan();
void testAdaptiveFill();
void testRestore();
void testBassStaysCentred();
void testMixDeltaMatch();
void testBandSwitching();
void testRobustness();
void testMetersRecover();
void testBandSolo();
void testBandSoloStrip();
void testSpectrumAnalyzer();
void benchmark();

int main (int argc, char** argv)
{
    const std::string only = argc > 1 ? argv[1] : "";
    struct Group { const char* name; void (*run)(); };
    static constexpr Group groups[] = {
        { "1", testTransparency },
        { "1b", testSampleRates },
        { "2", testLatencyAlignment },
        { "3", testAliasing },
        { "4", testEvenOdd },
        { "4b", testBandsActOnTheirRange },
        { "5", testExtend },
        { "5b", testExtendNoteOff },
        { "5g", testCleanFill },
        { "5h", testOctaveFill },
        { "5d", testToneWeights },
        { "5e", testNyquistGuard },
        { "5f", testHarmonicSpan },
        { "5c", testAdaptiveFill },
        { "6", testRestore },
        { "7", testBassStaysCentred },
        { "8", testMixDeltaMatch },
        { "8b", testBandSwitching },
        { "9", testRobustness },
        { "9b", testMetersRecover },
        { "12", testBandSolo },
        { "12b", testBandSoloStrip },
        { "10", testSpectrumAnalyzer },
        { "11", benchmark },
    };
    int ran = 0;
    for (const auto& g : groups)
        if (only.empty() || only == g.name)
        {
            g.run();
            ++ran;
        }
    if (ran == 0)
    {
        std::printf ("no group is called '%s'; the groups are:\n", only.c_str());
        for (const auto& g : groups)
            std::printf ("  %s\n", g.name);
        return 2;
    }
    return test::finish ("ALL TESTS");
}
