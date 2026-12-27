// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// ThemisMcp: the plugin as an MCP server for an agent. The server is in shared/mcp; Themis adds its guide and its master plan, which a render hands to
// the agent as the window would show it.

#include "PluginProcessor.h"
#include <pantheon/mcp/PluginMain.h>
#include <themis/MasterAdvisor.h>

static juce::var planOf (juce::AudioProcessor& processor)
{
    const auto& themisProcessor = static_cast<ThemisProcessor&> (processor);
    const auto in = themisProcessor.masterInputs();
    const auto advice = themis::advise (in);
    const auto counts = themis::plan::countsOf (advice);
    const auto text = [] (const std::string& s) { return juce::String::fromUTF8 (s.c_str()); };
    juce::Array<juce::var> items;
    for (const auto& item : advice.items)
        items.add (pmcp::object ({ { "level", themis::plan::levelWord (item.level) }, { "headline", text (item.headline) }, { "why", text (item.why) } }));
    return pmcp::object ({ { "analysed_seconds", pmcp::rounded (in.analysedSeconds, 1) }, { "still_measuring", advice.measuring }, { "to_fix", counts.bad }, { "to_check", counts.warn },
                           { "checks", advice.checks }, { "plan", items }, { "report", text (themis::reportAsText (in, advice, themisProcessor.eventLogCopy())) } });
}

int main (int argc, char** argv)
{
    pmcp::Extras extras (juce::String::fromUTF8 (usage::guideText().c_str()));
    extras.readings = planOf;
    extras.readingsAbout = "Themis' master plan of the whole file: what to fix and to check, worst first, and every reading. It needs 20 seconds of sound (still_measuring: it had less), and runs at up to 12 times real time";
    extras.fastest = 12.0; // the analysis has a thread of its own, and skips what comes much faster
    return pmcp::pluginMain (argc, argv, extras);
}
