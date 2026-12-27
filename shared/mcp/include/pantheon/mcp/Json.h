// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <cmath>
#include <initializer_list>
#include <filesystem>
#include <juce_core/juce_core.h>
#include <utility>
#include <vector>

// The small JSON tools of every MCP server here: objects, tool descriptions, and the check of a call's arguments against the tool's own schema.
namespace pmcp
{
using Pair = std::pair<const char*, juce::var>;

inline juce::var object (std::initializer_list<Pair> items)
{
    auto* o = new juce::DynamicObject();
    for (const auto& [k, v] : items)
        o->setProperty (k, v);
    return juce::var (o);
}
inline void put (const juce::var& o, const char* name, const juce::var& v) { o.getDynamicObject()->setProperty (name, v); }

// Rounded where it is made, so that what an agent reads, what it quotes and what check_claims compares are one number.
inline double rounded (double v, int decimals)
{
    const double k = std::pow (10.0, decimals);
    return std::isfinite (v) ? std::round (v * k) / k : 0.0;
}

inline bool isNumber (const juce::var& v) { return v.isInt() || v.isInt64() || v.isDouble(); }

inline juce::var prop (const char* type, const char* about) { return object ({ { "type", type }, { "description", juce::String::fromUTF8 (about) } }); }
inline juce::var listOf (const char* type, const char* about) { return object ({ { "type", "array" }, { "items", object ({ { "type", type } }) }, { "description", juce::String::fromUTF8 (about) } }); }

struct Effect { bool readOnly = true, destructive = false; };
inline juce::var tool (const char* name, const juce::String& about, std::initializer_list<Pair> properties = {}, std::initializer_list<const char*> required = {}, Effect effect = {})
{
    juce::Array<juce::var> needs;
    for (const auto* r : required)
        needs.add (r);
    return object ({ { "name", name }, { "description", about },
                     { "inputSchema", object ({ { "type", "object" }, { "properties", object (properties) }, { "required", needs }, { "additionalProperties", false } }) },
                     { "annotations", object ({ { "readOnlyHint", effect.readOnly }, { "destructiveHint", effect.destructive } }) } });
}

// The names that look most like a wrong one: a refusal that shows them is a correction, and one that does not invites the next guess.
inline juce::StringArray nearest (const juce::String& wrong, const juce::StringArray& names, int most = 3)
{
    const auto w = wrong.toLowerCase();
    std::vector<std::pair<int, juce::String>> scored;
    for (const auto& name : names)
    {
        const auto n = name.toLowerCase();
        std::vector<int> row ((size_t) n.length() + 1);
        for (size_t j = 0; j < row.size(); ++j)
            row[j] = (int) j;
        for (int i = 1; i <= w.length(); ++i)
        {
            int diagonal = row[0];
            row[0] = i;
            for (int j = 1; j <= n.length(); ++j)
            {
                const int up = row[(size_t) j];
                row[(size_t) j] = std::min ({ up + 1, row[(size_t) j - 1] + 1, diagonal + (w[i - 1] == n[j - 1] ? 0 : 1) });
                diagonal = up;
            }
        }
        int score = row.back();
        if (w.length() > 1 && (n.contains (w) || (n.length() > 1 && w.contains (n))))
            score = std::min (score, 1);
        if (score <= std::max (2, w.length() / 2))
            scored.push_back ({ score, name });
    }
    std::stable_sort (scored.begin(), scored.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });
    juce::StringArray out;
    for (const auto& s : scored)
        if (out.size() < most)
            out.add (s.second);
    return out;
}
inline juce::String didYouMean (const juce::String& wrong, const juce::StringArray& names)
{
    const auto near = nearest (wrong, names);
    return near.isEmpty() ? juce::String() : " Did you mean " + near.joinIntoString (", ") + "?";
}

inline juce::StringArray propertyNames (const juce::var& o)
{
    juce::StringArray out;
    if (auto* d = o.getDynamicObject())
        for (const auto& p : d->getProperties())
            out.add (p.name.toString());
    return out;
}

// An argument the tool does not have. Ignored in silence, it would look like a setting that was made. Empty: all are known.
inline juce::String unknownArgument (const juce::var& schema, const juce::var& args)
{
    const auto known = propertyNames (schema["properties"]);
    for (const auto& name : propertyNames (args))
        if (! known.contains (name))
            return "There is no argument '" + name + "'." + didYouMean (name, known) + (known.isEmpty() ? " This tool takes none." : " It takes: " + known.joinIntoString (", ") + ".") + " Nothing was changed.";
    return {};
}
// Names, types and required ones. Empty: the call fits the schema.
inline juce::String argumentProblem (const juce::var& schema, const juce::var& args)
{
    if (auto unknown = unknownArgument (schema, args); unknown.isNotEmpty())
        return unknown;
    for (const auto& name : propertyNames (args))
    {
        const auto& v = args[juce::Identifier (name)];
        const auto type = schema["properties"][juce::Identifier (name)]["type"].toString();
        const bool ok = type == "number" ? isNumber (v) && std::isfinite ((double) v)
                      : type == "integer" ? isNumber (v) && juce::exactlyEqual ((double) v, std::floor ((double) v))
                      : type == "boolean" ? v.isBool()
                      : type == "string" ? v.isString()
                      : type == "array" ? v.isArray()
                      : type == "object" ? v.getDynamicObject() != nullptr
                      : true;
        if (! ok)
            return "'" + name + "' has to be of type " + type + ". Nothing was changed.";
    }
    if (const auto* required = schema["required"].getArray())
        for (const auto& r : *required)
            if (! args.hasProperty (juce::Identifier (r.toString())))
                return "'" + r.toString() + "' is needed: " + schema["properties"][juce::Identifier (r.toString())]["description"].toString() + ". Nothing was changed.";
    return {};
}

inline juce::File fileAt (const juce::String& path) { return path.trim().isEmpty() ? juce::File() : juce::File::getCurrentWorkingDirectory().getChildFile (path.trim()); }

// When a file was last written, as finely as the disk keeps it: juce::File's own time is in whole seconds here, and a file of
// the same length written again within one would look like the old one.
inline juce::int64 writtenAt (const juce::File& f)
{
    std::error_code problem;
    const auto t = std::filesystem::last_write_time (std::filesystem::u8path (f.getFullPathName().toStdString()), problem);
    return problem ? 0 : (juce::int64) t.time_since_epoch().count();
}

// One file under two names: a link in the path, a hard link, a second spelling. False when either is not there.
inline bool sameFile (const juce::File& a, const juce::File& b)
{
    std::error_code problem;
    const auto path = [] (const juce::File& f) { return std::filesystem::u8path (f.getFullPathName().toStdString()); };
    return a.exists() && b.exists() && (a == b || std::filesystem::equivalent (path (a), path (b), problem));
}
} // namespace pmcp
