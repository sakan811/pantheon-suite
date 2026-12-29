// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// OlympusMcp [--plugins <folder>] [--project <file.olympus>]
//
// The session without a window, speaking MCP (JSON-RPC, one message per line) on stdin and stdout. Anything else it says goes to stderr,
// and so does whatever a hosted plugin prints to stdout (ProtocolOut.h).
// Plugins are looked for in the system's VST3 folders (and Audio Units on macOS), in `--plugins` (repeatable), in the folders of OLYMPUS_PLUGIN_PATH
// and in the folders chosen in the window (PLUGINS). The last scan is loaded from the settings folder; the folders are read again for what is new.

#include "Mcp.h"
#include "ProtocolOut.h"
#include "Settings.h"

#include <iostream>

int main (int argc, char** argv)
{
    const int protocol = olympus::claimStdout(); // first: before any plugin code can print
    if (protocol < 0)
    {
        std::fprintf (stderr, "OlympusMcp: could not set up stdout for the protocol\n");
        return 1;
    }
    olympus::FdBuffer protocolBuffer (protocol);
    std::ostream protocolOut (&protocolBuffer);
    juce::ScopedJuceInitialiser_GUI gui;
    olympus::Session session;
    const auto settings = olympus::Settings::load();
    juce::FileSearchPath extra = settings.searchPath(); // the folders chosen in the window, and OLYMPUS_PLUGIN_PATH
    juce::String project;
    for (int i = 1; i < argc; ++i)
    {
        const juce::String arg (argv[i]);
        if (arg == "--plugins" && i + 1 < argc) extra.add (juce::File (argv[++i]));
        else if (arg == "--project" && i + 1 < argc) project = argv[++i];
        else { std::fprintf (stderr, "usage: OlympusMcp [--plugins <folder>] [--project <file.olympus>]\n"); return 2; }
    }
    session.catalog.setUnlicensed (settings.unlicensedPlugins);
    session.catalog.setLibraries (settings.libraries);
    session.catalog.setSuiteOnly (settings.scanSuiteOnly);
    session.setParallelTracks (settings.parallelTracks);   // the scheduler's workers, as the window starts them
    const auto cache = olympus::Settings::pluginCacheFile();
    session.catalog.loadCache (cache);
    // the first scan (no cache yet) reads only the suite's own plugins, as the window's first scan does: this process has no window and
    // no way to recover from a plugin that crashes its read, so it must not open third-party code before the user has asked for it
    olympus::ScanOptions options;
    options.suiteOnly = settings.scanSuiteOnly || ! cache.existsAsFile();
    session.catalog.scan (extra, options);
    session.catalog.saveCache (cache);
    std::fprintf (stderr, "OlympusMcp: %d plugins found\n", session.catalog.names().size());
    olympus::McpServer server (session);
    if (project.isNotEmpty())
    {
        juce::String error;
        if (! server.loadProject (juce::File (project), error))
        {
            std::fprintf (stderr, "OlympusMcp: %s\n", error.toRawUTF8());
            return 1;
        }
    }
    server.setSettingsFile (olympus::Settings::defaultFile());
    // the window's engine report (written by the window while it plays or records): the same folder as its diagnostics log
    server.setWindowReport (juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Logs/Olympus/engine.json"));
    server.run (std::cin, protocolOut);
    return 0;
}
