// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The protocol of the MCP server: JSON-RPC 2.0, one message per line, and the few MCP methods a tool server needs.

#include "../Mcp.h"

namespace orpheus
{
using listen::object;

namespace
{
juce::var reply (const juce::var& id, const juce::var& result) { return object ({ { "jsonrpc", "2.0" }, { "id", id }, { "result", result } }); }
juce::var failure (const juce::var& id, int code, const juce::String& message)
{
    return object ({ { "jsonrpc", "2.0" }, { "id", id }, { "error", object ({ { "code", code }, { "message", message } }) } });
}
} // namespace

McpServer::McpServer() : open (std::make_unique<Session>()) {}

juce::var McpServer::handle (const juce::var& request)
{
    if (! request.isObject() || ! request["method"].isString())
        return failure (request.isObject() ? request.getProperty ("id", {}) : juce::var(), -32600, "Invalid Request");
    const auto method = request["method"].toString();
    const auto id = request["id"];
    if (! request.hasProperty ("id"))
        return {}; // a notification is never answered
    if (method == "initialize")
    {
        // the client's version is echoed only when it is one this server speaks
        const auto wanted = request["params"]["protocolVersion"].toString();
        const bool known = wanted == "2024-11-05" || wanted == "2025-03-26" || wanted == "2025-06-18";
        return reply (id, object ({ { "protocolVersion", known ? wanted : juce::String ("2025-06-18") }, { "capabilities", object ({ { "tools", object ({}) } }) },
                                    { "serverInfo", object ({ { "name", "orpheus" }, { "version", "1.0.0" } }) }, { "instructions", instructions() } }));
    }
    if (method == "ping")
        return reply (id, object ({}));
    if (method == "tools/list")
        return reply (id, object ({ { "tools", tools() } }));
    if (method == "tools/call")
    {
        const auto given = request["params"]["arguments"];
        juce::String error, png;
        juce::var out;
        if (given.isVoid() || given.getDynamicObject() != nullptr)
            out = call (request["params"]["name"].toString(), given.isVoid() ? object ({}) : given, error);
        else
            error = "'arguments' must be an object. Nothing was changed."; // read as none, reset_notes would reset every note
        const bool failed = error.isNotEmpty();
        if (! failed && out.hasProperty (kImageProperty))
        {
            png = out[kImageProperty].toString();
            out.getDynamicObject()->removeProperty (kImageProperty);
        }
        juce::Array<juce::var> content;
        // the numbers are rounded already: written with fifteen decimals, 18.9 would read 18.899999999999999
        content.add (object ({ { "type", "text" }, { "text", failed ? error : juce::JSON::toString (out, true, 3) } }));
        if (png.isNotEmpty())
            content.add (object ({ { "type", "image" }, { "data", png }, { "mimeType", "image/png" } }));
        return reply (id, object ({ { "content", content }, { "isError", failed } }));
    }
    return failure (id, -32601, "Method not found: " + method);
}

// The parser calls itself for each level, so a line of a hundred thousand brackets would run it out of stack, and the unsaved edits with it.
static bool tooDeep (const std::string& line)
{
    int depth = 0;
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i)
    {
        const char c = line[i];
        if (quoted) { if (c == '\\') ++i; else if (c == '"') quoted = false; }
        else if (c == '"') quoted = true;
        else if (c == '[' || c == '{') { if (++depth > 64) return true; }
        else if (c == ']' || c == '}') --depth;
    }
    return false;
}

void McpServer::run (std::istream& in, std::ostream& out)
{
    std::string line;
    while (std::getline (in, line))
    {
        const auto text = juce::String::fromUTF8 (line.data(), (int) line.size());
        if (text.trim().isEmpty())
            continue;
        juce::var request;
        const auto response = ! tooDeep (line) && juce::JSON::parse (text, request).wasOk() ? handle (request) : failure ({}, -32700, "Parse error");
        if (! response.isVoid())
            out << juce::JSON::toString (response, true).toStdString() << "\n" << std::flush;
    }
}
} // namespace orpheus
