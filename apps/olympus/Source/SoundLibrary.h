// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_core/juce_core.h>

#include <algorithm>
#include <vector>

// Which sounds (models, kits, libraries, amps) of a plugin the user has, and which not: an edition often holds only some of what its maker sells, and
// no plugin tells a host which. So this is what the user said, kept in the settings file. What nobody said is unknown, and is never filled in.
namespace olympus::library
{
inline constexpr int kMaxPlugins = 200, kMaxSounds = 500, kMaxNameChars = 100, kMaxNoteChars = 500;

enum class Owned { unknown, have, missing };
inline const char* ownedName (Owned o) { return o == Owned::have ? "have" : o == Owned::missing ? "missing" : "unknown"; }

// A name as it is compared: lower case, one space for whatever is no letter or digit, a space at both ends (so a search finds whole words only).
inline juce::String words (const juce::String& name)
{
    juce::String out (" ");
    for (auto c : name.toLowerCase())
        if (juce::CharacterFunctions::isLetterOrDigit (c)) out << juce::String::charToString (c);
        else if (c != '\'' && ! out.endsWithChar (' ')) out << " ";
    return out.endsWithChar (' ') ? out : out + " ";
}
inline int indexOf (const juce::StringArray& names, const juce::String& name)
{
    const auto wanted = words (name);
    for (int i = 0; i < names.size(); ++i)
        if (words (names[i]) == wanted) return i;
    return -1;
}

struct Entry
{
    juce::String plugin;             // the name the catalog gives it
    juce::StringArray have, missing; // sounds, as the plugin or the user names them
    bool complete = false;           // `have` is all the user has: any other sound of this plugin is missing
    juce::String note;               // the edition, say

    bool empty() const { return have.isEmpty() && missing.isEmpty() && note.isEmpty(); }

    // Adds `name` to one list and takes it off the other. One that is there already keeps its place, in the new spelling.
    void put (const juce::String& name, bool has)
    {
        auto& list = has ? have : missing;
        if (const int at = indexOf (list, name); at >= 0)
        {
            list.set (at, name.trim());
            return;
        }
        forget (name);
        list.add (name.trim());
    }
    bool forget (const juce::String& name)
    {
        const int h = indexOf (have, name), m = indexOf (missing, name);
        if (h >= 0) have.remove (h);
        if (m >= 0) missing.remove (m);
        if (have.isEmpty()) complete = false; // "all I have is nothing" would call every sound missing
        return h >= 0 || m >= 0;
    }

    // Whether the user has the sound called `name`. A name that is only close to a known one ("Jazz" and "Jazz 60s") is unknown, with those in `close`.
    Owned owns (const juce::String& name, juce::StringArray* close = nullptr) const
    {
        if (indexOf (have, name) >= 0) return Owned::have;
        if (indexOf (missing, name) >= 0) return Owned::missing;
        const auto wanted = words (name);
        bool near = false;
        for (const auto* list : { &have, &missing })
            for (const auto& n : *list)
                if (const auto w = words (n); w.trim().isNotEmpty() && (w.contains (wanted) || wanted.contains (w)))
                {
                    near = true;
                    if (close != nullptr) close->add (n);
                }
        return complete && ! near ? Owned::missing : Owned::unknown;
    }

    // The missing sound a preset's name points to: it holds that sound's name, and not as part of the longer name of one the user has. Empty: none.
    juce::String missingIn (const juce::String& presetName) const
    {
        const auto text = words (presetName);
        for (const auto& n : missing)
        {
            const auto w = words (n);
            const auto covers = [&] (const juce::String& h) { return text.contains (words (h)) && words (h).contains (w); };
            if (text.contains (w) && std::none_of (have.begin(), have.end(), covers)) return n;
        }
        return {};
    }
    // `have` is all there is, and the preset's name holds none of it: it may need a sound the user lacks, or just be called something else.
    bool doubtful (const juce::String& presetName) const
    {
        const auto text = words (presetName);
        return complete && std::none_of (have.begin(), have.end(), [&text] (const juce::String& h) { return text.contains (words (h)); });
    }

    // One line for a list of plugins or tracks.
    juce::String summary() const
    {
        juce::String s;
        if (complete) s << "the user has only " << have.size() << " of its sounds: " << shortList (have);
        else if (! have.isEmpty()) s << "the user has " << shortList (have);
        if (! missing.isEmpty()) s << (s.isEmpty() ? "the user does not have " : "; not ") << shortList (missing);
        if (! complete) s << (s.isEmpty() ? "" : "; ") << "any other sound is unknown";
        return s + " (list_library)";
    }

    void write (juce::XmlElement& parent) const
    {
        auto* xml = parent.createNewChildElement ("Library");
        xml->setAttribute ("plugin", plugin);
        xml->setAttribute ("complete", complete ? 1 : 0);
        if (note.isNotEmpty()) xml->setAttribute ("note", note);
        for (const auto& n : have) xml->createNewChildElement ("Have")->setAttribute ("name", n);
        for (const auto& n : missing) xml->createNewChildElement ("Missing")->setAttribute ("name", n);
    }
    bool read (const juce::XmlElement& xml)
    {
        plugin = xml.getStringAttribute ("plugin").trim();
        note = xml.getStringAttribute ("note").substring (0, kMaxNoteChars);
        for (auto* e : xml.getChildIterator())
            if (const auto n = e->getStringAttribute ("name").trim(); n.isNotEmpty() && have.size() + missing.size() < kMaxSounds)
            {
                if (e->hasTagName ("Have")) put (n, true);
                else if (e->hasTagName ("Missing")) put (n, false);
            }
        complete = xml.getBoolAttribute ("complete", false) && ! have.isEmpty();
        return plugin.isNotEmpty();
    }

private:
    static juce::String shortList (const juce::StringArray& names)
    {
        juce::StringArray first (names);
        first.removeRange (6, first.size());
        return first.joinIntoString (", ") + (names.size() > 6 ? " and " + juce::String (names.size() - 6) + " more" : juce::String());
    }
};

inline const Entry* find (const std::vector<Entry>& all, const juce::String& plugin)
{
    const auto it = std::find_if (all.begin(), all.end(), [&plugin] (const Entry& e) { return e.plugin.equalsIgnoreCase (plugin.trim()); });
    return it != all.end() ? &*it : nullptr;
}
// Puts `entry` in the place of its plugin's old one; an empty one is removed.
inline void replace (std::vector<Entry>& all, const Entry& entry)
{
    all.erase (std::remove_if (all.begin(), all.end(), [&entry] (const Entry& e) { return e.plugin.equalsIgnoreCase (entry.plugin); }), all.end());
    if (! entry.empty()) all.push_back (entry);
}

// Names as a person types them: with commas, semicolons or line breaks between them (so a name holds none of these).
inline juce::StringArray typed (const juce::String& text)
{
    auto names = juce::StringArray::fromTokens (text, ",;\r\n", "");
    names.trim();
    names.removeEmptyStrings();
    return names;
}
// Why `name` cannot be a sound's name; empty: it can.
inline juce::String nameProblem (const juce::String& name)
{
    if (words (name).trim().isEmpty()) return "A sound's name needs a letter or a digit.";
    if (name.trim().length() > kMaxNameChars) return "A sound's name has at most " + juce::String (kMaxNameChars) + " characters.";
    if (name.containsAnyOf (",;\r\n")) return "'" + name + "': a sound's name holds no comma, semicolon or line break. Give each sound by itself.";
    return {};
}
}
