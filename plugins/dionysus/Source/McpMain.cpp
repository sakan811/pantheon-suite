// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// DionysusMcp: the plugin as an MCP server for an agent. All of it is in shared/mcp; here is what only Dionysus knows, its guide.

#include "Advice.h"
#include <pantheon/mcp/PluginMain.h>

int main (int argc, char** argv)
{
    return pmcp::pluginMain (argc, argv, pmcp::Extras (juce::String::fromUTF8 (dionysus::guideText())));
}
