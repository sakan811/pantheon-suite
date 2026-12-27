// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Harness.h"

#include <functional>
#include <istream>
#include <ostream>

// The protocol of an MCP server: JSON-RPC 2.0, one message per line, the few MCP methods a tool server needs, and the harness (Harness.h) around every call.
namespace pmcp
{
inline constexpr const char* kImageProperty = "png_base64"; // a picture in an answer: it is sent as an image of its own

class Protocol
{
public:
    // What a server brings. `call` sets the error when it refuses, and then nothing has changed. `state` describes the settings now: two equal texts mean equal settings.
    struct Server
    {
        juce::String name, instructions;
        std::function<juce::var()> tools;
        std::function<juce::var (const juce::String& name, const juce::var& args, juce::String& error)> call;
        std::function<juce::String()> state;
        std::function<bool (const juce::String& name, const juce::var& args)> aboutFilesOnly; // its answer does not depend on the settings
    };

    explicit Protocol (Server s) : server (std::move (s)) {}

    juce::var tools() const
    {
        auto list = server.tools();
        for (const auto& t : Harness::tools()) list.append (t);
        return list;
    }

    juce::var handle (const juce::var& request) // void: a notification, which is not answered
    {
        if (! request.isObject() || ! request["method"].isString())
            return failure (request.isObject() ? request.getProperty ("id", {}) : juce::var(), -32600, "Invalid Request");
        const auto method = request["method"].toString();
        const auto id = request["id"];
        if (! request.hasProperty ("id"))
            return {};
        if (method == "initialize")
        {
            // the client's version is echoed only when it is one this server speaks
            const auto wanted = request["params"]["protocolVersion"].toString();
            const bool known = wanted == "2024-11-05" || wanted == "2025-03-26" || wanted == "2025-06-18";
            return reply (id, object ({ { "protocolVersion", known ? wanted : juce::String ("2025-06-18") }, { "capabilities", object ({ { "tools", object ({}) } }) },
                                        { "serverInfo", object ({ { "name", server.name }, { "version", "1.0.0" } }) }, { "instructions", server.instructions + Harness::instructions() } }));
        }
        if (method == "ping")
            return reply (id, object ({}));
        if (method == "tools/list")
            return reply (id, object ({ { "tools", tools() } }));
        if (method == "tools/call")
            return reply (id, callTool (request["params"]["name"].toString(), request["params"]["arguments"]));
        return failure (id, -32601, "Method not found: " + method);
    }

    void run (std::istream& in, std::ostream& out)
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

private:
    Server server;
    Harness harness;

    static juce::var reply (const juce::var& id, const juce::var& result) { return object ({ { "jsonrpc", "2.0" }, { "id", id }, { "result", result } }); }
    static juce::var failure (const juce::var& id, int code, const juce::String& message)
    {
        return object ({ { "jsonrpc", "2.0" }, { "id", id }, { "error", object ({ { "code", code }, { "message", message } }) } });
    }
    static juce::var textItem (const juce::String& text) { return object ({ { "type", "text" }, { "text", text } }); }

    juce::var callTool (const juce::String& name, const juce::var& given)
    {
        juce::String error, png, evidence;
        juce::var out;
        const auto args = given.isVoid() ? object ({}) : given;
        if (args.getDynamicObject() == nullptr)
            error = "'arguments' must be an object. Nothing was changed."; // read as none, a reset would reset everything
        else if (Harness::handles (name))
            out = harness.call (name, args, server.state(), error);
        else
        {
            out = server.call (name, args, error);
            if (error.isEmpty() && out.hasProperty (kImageProperty))
            {
                png = out[kImageProperty].toString();
                out.getDynamicObject()->removeProperty (kImageProperty);
            }
            if (error.isEmpty())
                evidence = harness.record (name, args, out, server.aboutFilesOnly != nullptr && server.aboutFilesOnly (name, args) ? juce::String() : server.state());
        }
        const bool failed = error.isNotEmpty();
        juce::Array<juce::var> content;
        // the numbers are rounded already: written with fifteen decimals, 18.9 would read 18.899999999999999
        content.add (textItem (failed ? error : juce::JSON::toString (out, true, 4)));
        if (png.isNotEmpty())
            content.add (object ({ { "type", "image" }, { "data", png }, { "mimeType", "image/png" } }));
        if (evidence.isNotEmpty())
            content.add (textItem (Harness::label (evidence)));
        return object ({ { "content", content }, { "isError", failed } });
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
};
} // namespace pmcp
