// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Headless tests of everything under Source/DSP: no plugin, no GUI. Every number the README quotes comes from here.
// The groups are in Cases/*.cpp, one file per topic; this file has the table of them and main.
//
//   IrisTests          every group, in the order of the table
//   IrisTests masking  the groups with that in their name (capitals do not matter)

#include "Check.h"

#include <cctype>
#include <string>

void testTransparent();
void testBell();
void testCuts();
void testPlacement();
void testDynamics();
void testSaturation();
void testDelta();
void testSolo();
void testRobust();
void testLiveChanges();
void testDynamicsUsage();
void testResonances();
void testMasking();
void testReferenceMatch();
void testLinearPhase();
void testSidechain();
void testPeers();

namespace
{
std::string lowerCase (std::string s)
{
    for (auto& c : s)
        c = (char) std::tolower ((unsigned char) c);
    return s;
}
} // namespace

int main (int argc, char** argv)
{
    struct Group { const char* name; void (*run)(); };
    static constexpr Group groups[] = {
        { "transparent", testTransparent },
        { "bell", testBell },
        { "cuts", testCuts },
        { "placement", testPlacement },
        { "dynamics", testDynamics },
        { "saturation", testSaturation },
        { "delta", testDelta },
        { "solo", testSolo },
        { "robust", testRobust },
        { "liveChanges", testLiveChanges },
        { "dynamicsUsage", testDynamicsUsage },
        { "resonances", testResonances },
        { "masking", testMasking },
        { "referenceMatch", testReferenceMatch },
        { "linearPhase", testLinearPhase },
        { "sidechain", testSidechain },
        { "peers", testPeers },
    };
    const std::string only = argc > 1 ? lowerCase (argv[1]) : std::string();
    int ran = 0;
    for (const auto& g : groups)
        if (lowerCase (g.name).find (only) != std::string::npos)
        {
            g.run();
            ++ran;
        }
    if (ran == 0)
    {
        std::printf ("no group is called '%s'; the groups are:\n", argv[1]);
        for (const auto& g : groups)
            std::printf ("  %s\n", g.name);
        return 2;
    }
    return test::finish ("IrisTests");
}
