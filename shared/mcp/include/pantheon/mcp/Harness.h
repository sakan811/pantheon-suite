// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Json.h"

#include <deque>
#include <optional>

// Keeps an agent to what was measured. Every answer of a server gets an evidence number; check_claims takes the sentences an agent is about to say,
// each with the evidence it rests on, and compares them with the kept answer: confirmed, contradicted, stale (the session or the file has changed since)
// or unsupported. Nothing here judges by words: a claim is a place in an answer, a comparison and a value.
namespace pmcp
{
class Harness
{
public:
    static constexpr size_t kKept = 500;        // answers
    static constexpr int kClaimsPerCall = 50;
    static constexpr size_t kKeptCharacters = 32u << 20; // of all kept answers together
    static constexpr double kTolerance = 0.05;  // for "=" on a number that is not whole

    static juce::Array<juce::var> tools()
    {
        juce::Array<juce::var> list;
        const auto claim = object ({ { "type", "object" },
                                     { "properties", object ({ { "claim", prop ("string", "The sentence you want to say") },
                                                               { "evidence", prop ("string", "The evidence number of the answer it rests on (\"E7\")") },
                                                               { "path", prop ("string", "Where in that answer the value is: after.lufs, files[0].findings.size, parameters[2].value. '.size' is the length of a list") },
                                                               { "op", prop ("string", "=, !=, <, <=, >, >= or contains (default =)") },
                                                               { "value", object ({ { "description", "What the sentence says it is: a number, a text, true or false" } }) },
                                                               { "tolerance", prop ("number", "For = and !=: how far off still counts (default 0.05, and 0 for whole numbers; at most 5 % of the value up to 0.5, or 1 % of a large one)") } }) },
                                     { "required", juce::Array<juce::var> { "claim", "evidence", "path", "value" } } });
        list.add (tool ("check_claims", juce::String::fromUTF8 ("Compares what you are about to tell the user with what this server really answered. Call it before every report that has a number, a setting or a \"no problem found\" in it. "
                                        "Each claim is confirmed, contradicted (with the real value), stale (the settings or the file have changed since that answer: measure again) or unsupported (no such evidence, or the sentence names another number than the value). "
                                        "Say only what is confirmed; correct or leave out the rest, or say plainly that it was not measured."),
                        { { "claims", object ({ { "type", "array" }, { "description", "1 to 50 claims" }, { "items", claim } }) } }, { "claims" }));
        list.add (tool ("list_evidence", "The answers of this server that claims can rest on, newest last: number, tool, arguments, and whether each still holds now. The last 500 are kept, fewer when they are very long.",
                        { { "limit", prop ("integer", "Only the newest so many (1-500, default 30)") } }));
        return list;
    }
    static bool handles (const juce::String& name) { return name == "check_claims" || name == "list_evidence"; }

    static juce::String instructions()
    {
        return juce::String::fromUTF8 (" Every answer ends with its evidence number. Never state a number, a setting or a result from memory or by guess: before you report, give your sentences to check_claims with their evidence and say only what it confirms. "
                                       "A finding marked suspected is a lead, not a fact: say so. What a check lists as not looked for has not been checked.");
    }

    // Keeps an answer and gives its number. `state` describes the settings the answer is about, and is empty when it depends on files only.
    // It may be the first lines of what call() is given later: the lines after it are then no concern of this answer.
    // `wrote`: the answer names files this call made, and it goes stale with them.
    juce::String record (const juce::String& name, const juce::var& args, const juce::var& answer, const juce::String& state, bool wrote = false)
    {
        Entry e;
        e.id = "E" + juce::String (++counter);
        e.tool = name;
        e.args = args.clone();
        e.answer = answer.clone();
        e.state = state;
        stampFiles (args, e.files);
        if (wrote) stampFiles (answer, e.files);
        e.characters = (size_t) (juce::JSON::toString (args, true).length() + juce::JSON::toString (answer, true).length());
        characters += e.characters;
        entries.push_back (std::move (e));
        while (entries.size() > 1 && (entries.size() > kKept || characters > kKeptCharacters))
        {
            characters -= entries.front().characters;
            entries.pop_front();
        }
        return entries.back().id;
    }
    static juce::String label (const juce::String& id) { return "evidence: " + id + " (cite it in check_claims)"; }

    juce::var call (const juce::String& name, const juce::var& args, const juce::String& stateNow, juce::String& error) const
    {
        for (const auto& t : tools())
            if (t["name"].toString() == name)
                error = argumentProblem (t["inputSchema"], args);
        if (error.isNotEmpty())
            return {};
        return name == "check_claims" ? checkClaims (*args["claims"].getArray(), stateNow, error) : listEvidence (args, stateNow, error);
    }

    // A place in an answer: names and [numbers], and ".size" for the length of a list. nullopt: it is not there.
    static std::optional<juce::var> at (const juce::var& answer, const juce::String& path)
    {
        juce::var v = answer;
        auto parts = juce::StringArray::fromTokens (path.trim().replace ("[", ".[").trimCharactersAtStart ("."), ".", "");
        for (const auto& part : parts)
        {
            if (part.startsWithChar ('['))
            {
                const auto index = part.substring (1).upToFirstOccurrenceOf ("]", false, false);
                if (! v.isArray() || ! part.endsWithChar (']') || index.isEmpty() || ! index.containsOnly ("0123456789") || index.length() > 6 || index.getIntValue() >= v.size())
                    return {};
                v = juce::var (v[index.getIntValue()]);
            }
            else if (part == "size" && v.isArray())
                v = v.size();
            else if (v.getDynamicObject() != nullptr && v.hasProperty (juce::Identifier (part.isEmpty() ? juce::String ("?") : part)))
                v = juce::var (v[juce::Identifier (part)]);
            else
                return {};
        }
        return v;
    }

private:
    struct Stamp { juce::File file; juce::int64 size = 0, time = 0; };
    struct Entry
    {
        juce::String id, tool, state;
        juce::var args, answer;
        std::vector<Stamp> files;
        size_t characters = 0;
    };
    std::deque<Entry> entries;
    int counter = 0;
    size_t characters = 0;

    static void stampFiles (const juce::var& v, std::vector<Stamp>& out)
    {
        if (v.isString() && v.toString().containsAnyOf ("./\\") && v.toString().length() < 4096)
        {
            if (const auto f = fileAt (v.toString()); f.existsAsFile())
                out.push_back ({ f, f.getSize(), writtenAt (f) });
        }
        else if (const auto* list = v.getArray())
            for (const auto& item : *list) stampFiles (item, out);
        else if (auto* o = v.getDynamicObject())
            for (const auto& p : o->getProperties()) stampFiles (p.value, out);
    }

    // Why the answer no longer holds; empty: it does.
    static juce::String staleBecause (const Entry& e, const juce::String& stateNow)
    {
        if (e.state.isNotEmpty() && e.state != stateNow && ! stateNow.startsWith (e.state + "\n"))
            return "the settings or the session have changed since " + e.id;
        for (const auto& s : e.files)
            if (! s.file.existsAsFile() || s.file.getSize() != s.size || writtenAt (s.file) != s.time)
                return s.file.getFileName() + " has changed since " + e.id;
        return {};
    }

    // Arguments as list_evidence shows them: enough to tell the calls apart, without a plugin's whole state or 500 notes.
    static juce::var shortened (const juce::var& v)
    {
        if (v.isString() && v.toString().length() > 200)
            return v.toString().substring (0, 80) + "... (" + juce::String (v.toString().length()) + " characters)";
        if (const auto* list = v.getArray())
        {
            juce::Array<juce::var> out;
            for (int i = 0; i < juce::jmin (8, list->size()); ++i) out.add (shortened (list->getReference (i)));
            if (list->size() > 8) out.add ("... (" + juce::String (list->size()) + " in all)");
            return out;
        }
        if (auto* o = v.getDynamicObject())
        {
            auto out = object ({});
            for (const auto& p : o->getProperties()) put (out, p.name.toString().toRawUTF8(), shortened (p.value));
            return out;
        }
        return v;
    }

    struct Said { double number; bool plus; }; // plus: written "+3"
    static std::vector<Said> numbersIn (const juce::String& text)
    {
        std::vector<Said> out;
        const auto t = text.replace (juce::String::fromUTF8 ("\xe2\x88\x92"), "-"); // the typographic minus
        const auto digit = [&t] (int i) { return i >= 0 && i < t.length() && t[i] >= '0' && t[i] <= '9'; };
        for (int i = 0; i < t.length(); ++i)
        {
            if (! digit (i))
                continue;
            int end = i;
            while (digit (end) || (t[end] == '.' && digit (end + 1)) || (t[end] == ',' && digit (end + 1) && digit (end + 2) && digit (end + 3) && ! digit (end + 4))) ++end;
            const bool minus = i > 0 && t[i - 1] == '-' && (i == 1 || ! juce::CharacterFunctions::isLetterOrDigit (t[i - 2])); // "3-4" is a range
            out.push_back ({ (minus ? -1.0 : 1.0) * t.substring (i, end).removeCharacters (",").getDoubleValue(), i > 0 && t[i - 1] == '+' });
            i = end;
        }
        return out;
    }

    juce::var checkClaims (const juce::Array<juce::var>& claims, const juce::String& stateNow, juce::String& error) const
    {
        if (claims.isEmpty() || claims.size() > kClaimsPerCall)
        {
            error = "Give 1 to 50 claims.";
            return {};
        }
        juce::Array<juce::var> out;
        int confirmed = 0;
        for (const auto& c : claims)
        {
            auto verdict = judge (c, stateNow);
            confirmed += verdict["verdict"].toString() == "confirmed" ? 1 : 0;
            out.add (verdict);
        }
        const bool all = confirmed == claims.size();
        return object ({ { "all_confirmed", all }, { "confirmed", confirmed }, { "of", claims.size() }, { "claims", out },
                         { "then", all ? "What stands in each 'compared' is true; a sentence may say that and no more ('< -14' is not 'at -14'). Its other words, and anything you add, have not been checked."
                                       : "Say only the confirmed ones. Correct a contradicted one to its 'actual', measure again for a stale one, and leave an unsupported one out or say that it was not measured." } });
    }

    juce::var judge (const juce::var& c, const juce::String& stateNow) const
    {
        const auto claim = c["claim"].toString(), id = c["evidence"].toString().trim().toUpperCase(), path = c["path"].toString();
        const auto op = c.hasProperty ("op") ? c["op"].toString().trim() : juce::String ("=");
        auto out = object ({ { "claim", claim }, { "verdict", "unsupported" } });
        const auto because = [&out] (const char* verdict, const juce::String& why) { put (out, "verdict", verdict); put (out, "why", why); return out; };
        if (claim.trim().isEmpty() || ! c.hasProperty ("value"))
            return because ("unsupported", "A claim needs 'claim', 'evidence', 'path' and 'value'.");
        const auto e = std::find_if (entries.begin(), entries.end(), [&id] (const Entry& x) { return x.id == id; });
        if (e == entries.end())
            return because ("unsupported", "There is no evidence '" + c["evidence"].toString() + "'. list_evidence names what there is; measure it if nothing fits.");
        put (out, "evidence", e->id + " " + e->tool);
        const auto actual = at (e->answer, path);
        if (! actual)
            return because ("unsupported", e->id + " says nothing at '" + path + "'. At its top it has: " + propertyNames (e->answer).joinIntoString (", ") + ".");
        put (out, "actual", *actual);
        if (const auto why = staleBecause (*e, stateNow); why.isNotEmpty())
            return because ("stale", "It cannot be relied on: " + why + ". Measure again.");

        const auto value = c["value"];
        bool holds = false;
        juce::String within;
        if (op == "contains")
        {
            if (const auto* list = actual->getArray())
                holds = std::any_of (list->begin(), list->end(), [&value] (const juce::var& v) { return v.toString().equalsIgnoreCase (value.toString()); });
            else if (actual->isString())
                holds = value.toString().isNotEmpty() && actual->toString().containsIgnoreCase (value.toString());
            else
                return because ("unsupported", "'contains' needs a text or a list there.");
        }
        else if (isNumber (*actual) && isNumber (value))
        {
            const double a = *actual, v = value;
            const bool whole = ! actual->isDouble();
            const double tolerance = isNumber (c["tolerance"]) ? std::fabs ((double) c["tolerance"]) : whole ? 0.0 : kTolerance;
            // a sentence that says one number and hands over another is the mistake this tool is for
            const auto said = numbersIn (claim);
            if (! said.empty() && std::none_of (said.begin(), said.end(), [v] (const Said& s) { return std::fabs (std::fabs (s.number) - std::fabs (v)) <= 1e-6 + 0.005 * std::fabs (v) && (s.number >= 0.0 || v < 0.0) && ! (s.plus && v < 0.0); }))
                return because ("unsupported", "The sentence does not name the value it was checked with (" + value.toString() + "). Put that number in it, or check the one it names.");
            if (const double most = std::max ({ kTolerance, std::min (0.5, 0.05 * std::fabs (a)), 0.01 * std::fabs (a) }); (op == "=" || op == "==" || op == "!=") && tolerance > most)
                return because ("unsupported", "A 'tolerance' of " + c["tolerance"].toString() + " would confirm almost anything: at most " + juce::String (most, 2) + " here.");
            if ((op == "=" || op == "==" || op == "!=") && tolerance > 0.0) within = " (within " + juce::String (tolerance) + ")";
            const double slack = 1e-9 + tolerance;
            if (op == "=" || op == "==") holds = std::fabs (a - v) <= slack;
            else if (op == "!=") holds = std::fabs (a - v) > slack;
            else if (op == "<") holds = a < v;
            else if (op == "<=") holds = a <= v + 1e-9;
            else if (op == ">") holds = a > v;
            else if (op == ">=") holds = a >= v - 1e-9;
            else return because ("unsupported", "'op' has to be =, !=, <, <=, >, >= or contains.");
        }
        else if (op == "=" || op == "==" || op == "!=")
        {
            const bool comparable = (actual->isString() && value.isString()) || (actual->isBool() && value.isBool());
            if (! comparable)
                return because ("unsupported", "The value there is of another kind than the one you gave.");
            const bool same = actual->isBool() ? (bool) *actual == (bool) value : actual->toString().trim().equalsIgnoreCase (value.toString().trim());
            holds = same == (op != "!=");
        }
        else
            return because ("unsupported", "'" + op + "' needs a number on both sides.");
        put (out, "verdict", holds ? "confirmed" : "contradicted");
        put (out, "compared", path + " " + op + " " + value.toString().substring (0, 100) + within); // the sentence may say this and no more: no program reads its words
        return out;
    }

    juce::var listEvidence (const juce::var& args, const juce::String& stateNow, juce::String& error) const
    {
        const int limit = args.hasProperty ("limit") ? (int) args["limit"] : 30;
        if (limit < 1 || limit > (int) kKept)
        {
            error = "'limit' has to be from 1 to 500.";
            return {};
        }
        juce::Array<juce::var> list;
        for (size_t i = entries.size() > (size_t) limit ? entries.size() - (size_t) limit : 0; i < entries.size(); ++i)
        {
            const auto& e = entries[i];
            const auto why = staleBecause (e, stateNow);
            auto item = object ({ { "evidence", e.id }, { "tool", e.tool }, { "arguments", shortened (e.args) }, { "holds", why.isEmpty() } });
            if (why.isNotEmpty()) put (item, "why", why);
            list.add (item);
        }
        return object ({ { "kept", (int) entries.size() }, { "evidence", list } });
    }
};
} // namespace pmcp
