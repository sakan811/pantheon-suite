// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Puts the tools behind the protocol and the harness of shared/mcp: every answer gets an evidence number, which goes stale with the next edit.

#include "../Mcp.h"

namespace orpheus
{
McpServer::McpServer()
    : open (std::make_unique<Session>()),
      protocol ({ "orpheus", instructions(), [] { return tools(); },
                  [this] (const juce::String& name, const juce::var& args, juce::String& error)
                  {
                      auto out = call (name, args, error);
                      if (error.isEmpty() && name.startsWith ("open_")) ++opened;
                      return out;
                  },
                  [this] { return "recording " + juce::String (opened) + ", edit " + juce::String (open->version.load()); },
                  [] (const juce::String& name, const juce::var& args) { return name == "check_stems" && args.hasProperty ("files"); } })
{
}

juce::var McpServer::handle (const juce::var& request) { return protocol.handle (request); }
void McpServer::run (std::istream& in, std::ostream& out) { protocol.run (in, out); }
} // namespace orpheus
