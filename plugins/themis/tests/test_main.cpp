// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Runs the self-contained tests of the Themis DSP core (no framework dependency, no JUCE), which are in cases/, one file per topic.
//   themis_tests [topic | test name]
// Without an argument every test runs, in the order of the table below.
#include "support.h"

#include <string_view>

const std::vector<TestCase>& loudnessTests();
const std::vector<TestCase>& processorsTests();
const std::vector<TestCase>& tonalAnalyzerTests();
const std::vector<TestCase>& crestTests();
const std::vector<TestCase>& targetEngineTests();
const std::vector<TestCase>& translationTests();
const std::vector<TestCase>& phaseTests();
const std::vector<TestCase>& historyTests();
const std::vector<TestCase>& clippingTests();
const std::vector<TestCase>& historyVerdictsTests();
const std::vector<TestCase>& auditionTests();
const std::vector<TestCase>& loudnessMonitorTests();
const std::vector<TestCase>& advisorTests();
const std::vector<TestCase>& eventLogTests();
const std::vector<TestCase>& advisorFindingsTests();
const std::vector<TestCase>& usageNotesTests();
const std::vector<TestCase>& deliveryTests();
const std::vector<TestCase>& resonanceTests();
const std::vector<TestCase>& planCopyTests();

struct TestTopic { const char* name; const std::vector<TestCase>& (*tests)(); };
static constexpr TestTopic kTopics[] = {
    { "loudness", loudnessTests },
    { "processors", processorsTests },
    { "tonal_analyzer", tonalAnalyzerTests },
    { "crest", crestTests },
    { "target_engine", targetEngineTests },
    { "translation", translationTests },
    { "phase", phaseTests },
    { "history", historyTests },
    { "clipping", clippingTests },
    { "history_verdicts", historyVerdictsTests },
    { "audition", auditionTests },
    { "loudness_monitor", loudnessMonitorTests },
    { "advisor", advisorTests },
    { "event_log", eventLogTests },
    { "advisor_findings", advisorFindingsTests },
    { "usage_notes", usageNotesTests },
    { "delivery", deliveryTests },
    { "resonance", resonanceTests },
    { "plan_copy", planCopyTests },
};

int main (int argc, char** argv)
{
    int listed = 0, ran = 0;
    for (const auto& topic : kTopics)
        for (const auto& t : topic.tests())
        {
            ++listed;
            if (argc > 1 && std::string_view (argv[1]) != topic.name && std::string_view (argv[1]) != t.name)
                continue;
            ++ran;
            const int before = g_failures;
            std::printf ("[ RUN  ] %s\n", t.name);
            t.fn();
            std::printf ("[ %s ] %s\n", g_failures == before ? " OK " : "FAIL", t.name);
        }
    if (listed != g_registered)
    {
        std::printf ("%d tests are registered but the table in test_main.cpp reaches %d: a file of cases/ is missing from it\n", g_registered, listed);
        return 1;
    }
    if (ran == 0)
    {
        std::printf ("no topic or test is called '%s'. The topics (a single test's name works too):\n", argv[1]);
        for (const auto& topic : kTopics)
            std::printf ("  %s\n", topic.name);
        return 2;
    }
    std::printf ("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
