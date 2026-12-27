// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Listen.h"

#include <pantheon/mcp/Protocol.h>

#include <istream>
#include <ostream>

// The MCP server: one Session without a window, spoken to with JSON-RPC (one message per line), so an agent that cannot hear can read a vocal
// as numbers, tune it and check the result. Server.cpp puts the tools behind shared/mcp's protocol and harness, ToolList.cpp what the agent is told, Tools.cpp what the tools do.
namespace orpheus
{
class McpServer
{
public:
    McpServer();

    juce::var handle (const juce::var& request); // void: a notification, which is not answered
    void run (std::istream& in, std::ostream& out);

    // One tool. `error` is set when it was refused, and then nothing has changed.
    juce::var call (const juce::String& name, const juce::var& args, juce::String& error);

    static juce::var tools(); // without the harness's two, which the protocol adds
    static juce::String instructions();

    Session& session() noexcept { return *open; }

    static constexpr const char* kImageProperty = pmcp::kImageProperty; // a picture in an answer: the protocol part sends it as an image of its own

private:
    class Arguments;

    juce::var openAudio (const Arguments&, juce::String& error);
    juce::var openProject (const Arguments&, juce::String& error);
    juce::var saveProject (const Arguments&, juce::String& error);
    juce::var exportWav (const Arguments&, juce::String& error);
    juce::var listNotes (const Arguments&, juce::String& error);
    juce::var setKey (const Arguments&, juce::String& error);
    juce::var correctNotes (const Arguments&, juce::String& error);
    juce::var setNotes (const Arguments&, juce::String& error);
    juce::var cutNotes (const juce::String& name, const Arguments&, juce::String& error);
    juce::var viewPitch (const Arguments&, juce::String& error);
    juce::var checkStems (juce::String& error);

    bool mayDiscard (const Arguments&, juce::String& error) const;
    std::unique_ptr<Session> analysed (const juce::File& audio, int range, juce::String& error) const;
    juce::var changedVar (const std::vector<size_t>& which) const;

    std::unique_ptr<Session> open; // replaced only by a session that is complete, so a file that fails leaves the open one alone
    juce::File projectFile;
    int opened = 0; // how many recordings so far: with the session's own version it says whether an answer still holds
    pmcp::Protocol protocol;
};
} // namespace orpheus
