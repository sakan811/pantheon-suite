// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "PluginSelfTest.h"

#include <cstdio>
#include <iostream>

// The main of every <Name>Mcp program. A plugin's Source/McpMain.cpp gives it the plugin's own words and calls it.
//   <Name>Mcp              speaks MCP on stdin and stdout until stdin ends
//   <Name>Mcp --selftest   checks the server on this plugin's real processor (scripts/build.sh <name> mcp)
#if JUCE_MAC
namespace juce { extern void initialiseNSApplication(); } // in juce_events; its own main for an application calls it, a console program's does not
#endif

namespace pmcp
{
inline int pluginMain (int argc, char** argv, Extras extras)
{
    const bool test = argc == 2 && juce::String (argv[1]) == "--selftest";
    if (argc > 1 && ! test)
    {
        std::fprintf (stderr, "usage: %s [--selftest]   (without: MCP on stdin and stdout)\n", argv[0]);
        return 2;
    }
   #if JUCE_MAC
    juce::initialiseNSApplication(); // without it the message loop below returns at once, and the worker waits for it for ever
   #endif
    juce::ScopedJuceInitialiser_GUI gui;
    int status = 0;
    std::thread worker ([&]
    {
        if (test)
            status = selfTest (extras);
        else
        {
            PluginServer server (extras);
            Protocol (server.server()).run (std::cin, std::cout);
        }
        // from the loop itself, so that it cannot be stopped before it has begun
        juce::MessageManager::callAsync ([] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
    });
    juce::MessageManager::getInstance()->runDispatchLoop();
    worker.join();
    return status;
}
} // namespace pmcp
