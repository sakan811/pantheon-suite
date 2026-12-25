// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// OrpheusMcp: the pitch editor without a window, speaking MCP on stdin and stdout. Only protocol goes to stdout.

#include "Mcp.h"

#include <iostream>

int main (int argc, char**)
{
    if (argc > 1)
    {
        std::fprintf (stderr, "usage: OrpheusMcp   (it takes no arguments: open_audio and open_project open the files)\n");
        return 2;
    }
    juce::ScopedJuceInitialiser_GUI gui; // view_pitch draws text
    orpheus::McpServer server;
    server.run (std::cin, std::cout);
    return 0;
}
