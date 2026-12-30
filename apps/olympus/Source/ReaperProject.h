// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Dawproject.h"

#include <juce_core/juce_core.h>

#include <cmath>
#include <vector>

// Reads an .rpp text session (.rpp, plain text) into the structure the DAWproject reader makes (dawproject::Parsed), so the importer has one path for
// both formats. Written from the format's public description of its text: a block opens with a line "<TAG ..." and closes with a line holding
// ">"; any other line is a key and its values, a double-quoted run being one value. The tracks (name, VOLPAN, MUTESOLO), their audio items (POSITION,
// LENGTH, SOFFS and the source's FILE), and the project's TEMPO come in. Audio is referenced by path (absolute, or relative to the .rpp's folder)
// and never copied; a file that is not there is named in `skipped` and its item is left out. FX chains, envelopes, sends, folders, MIDI items
// and markers are named in `skipped`. Tested only on files built in the checks (tests [120]), not on files saved by another program.
namespace olympus::reaper
{
struct Node
{
    juce::String tag;                       // the block's tag, without the '<' ("" for the text itself)
    juce::StringArray head;                 // the tokens on the block's opening line after the tag
    std::vector<juce::StringArray> lines;   // the key lines of the block, tokenised
    std::vector<Node> children;             // the blocks inside it
    bool closed = false;                    // a closing '>' was read
};

// The values of one line: spaces separate them, and a double-quoted run is one value (its quotes are dropped).
inline juce::StringArray tokens (const juce::String& line)
{
    juce::StringArray out;
    std::string cur;
    bool quoted = false, inToken = false;
    const auto text = line.toStdString();
    for (const char c : text)
    {
        if (c == '"')
        {
            quoted = ! quoted;
            inToken = true;
            continue;
        }
        if (! quoted && (c == ' ' || c == '\t' || c == '\r'))
        {
            if (inToken) out.add (juce::String (cur));
            cur.clear();
            inToken = false;
            continue;
        }
        cur += c;
        inToken = true;
    }
    if (inToken) out.add (juce::String (cur));
    return out;
}

// Reads the lines of `node` up to its closing '>' (or the end of the text), moving `i` past them. A block cut short sets `bad`.
inline void readBlock (const juce::StringArray& text, int& i, Node& node, bool& bad, int depth = 0)
{
    while (i < text.size())
    {
        const auto t = tokens (text[i]);
        ++i;
        if (t.isEmpty()) continue;
        if (t[0] == ">")
        {
            node.closed = true;
            return;
        }
        if (t[0].startsWithChar ('<'))
        {
            if (depth >= 64) { bad = true; i = text.size(); return; } // a file nested deeper than any real session is refused, not recursed into
            Node child;
            child.tag = t[0].substring (1);
            for (int k = 1; k < t.size(); ++k) child.head.add (t[k]);
            readBlock (text, i, child, bad, depth + 1);
            if (! child.closed) bad = true;
            node.children.push_back (std::move (child));
            continue;
        }
        node.lines.push_back (t);
    }
}

// The first line of a block with this key, or nullptr.
inline const juce::StringArray* lineOf (const Node& n, const char* key)
{
    for (const auto& l : n.lines)
        if (l.size() > 0 && l[0] == key) return &l;
    return nullptr;
}

// Value `k` of a line as a number; `fallback` when it is missing or not a finite number.
inline double numberAt (const juce::StringArray* l, int k, double fallback)
{
    if (l == nullptr || k >= l->size()) return fallback;
    const double v = (*l)[k].getDoubleValue();
    return std::isfinite (v) ? v : fallback;
}

inline bool parse (const juce::File& file, dawproject::Parsed& out, juce::String& error)
{
    if (! file.existsAsFile()) { error = "There is no file " + file.getFullPathName() + "."; return false; }
    const auto text = file.loadFileAsString();
    if (text.trim().isEmpty()) { error = file.getFileName() + " is empty."; return false; }
    const auto lines = juce::StringArray::fromLines (text);
    Node root;
    int i = 0;
    bool bad = false;
    readBlock (lines, i, root, bad);

    const Node* project = nullptr;
    for (const auto& c : root.children)
        if (c.tag == "REAPER_PROJECT") project = &c;
    if (project == nullptr) { error = file.getFileName() + " is not an .rpp text session (it has no <REAPER_PROJECT block)."; return false; }
    if (bad) { error = file.getFileName() + " is cut short: a block in it is not closed."; return false; }

    if (const auto* tempo = lineOf (*project, "TEMPO"))
    {
        const double bpm = numberAt (tempo, 1, 0.0);
        if (bpm >= 20.0 && bpm <= 300.0) out.tempo = { { 0.0, bpm, false } };
        else if (bpm > 0.0) out.skipped.add ("tempo " + juce::String (bpm) + " (Olympus holds 20 to 300 bpm)");
        const int num = (int) numberAt (tempo, 2, 0.0), den = (int) numberAt (tempo, 3, 0.0);
        if (num > 0 && den > 0) out.meters = { { 1, num, den } };
    }
    if (lineOf (*project, "MARKER") != nullptr) out.skipped.add ("markers and regions (not carried over)");

    int number = 0;
    for (const auto& tr : project->children)
    {
        if (tr.tag != "TRACK") continue;
        ++number;
        dawproject::Track t;
        t.kind = "audio";
        const auto* nameLine = lineOf (tr, "NAME");
        t.name = nameLine != nullptr && nameLine->size() > 1 ? (*nameLine)[1] : "Track " + juce::String (number);
        if (const auto* isbus = lineOf (tr, "ISBUS"))
            if (isbus->size() > 1 && (*isbus)[1] != "0")
            {
                out.skipped.add ("folder '" + t.name + "' (not carried over)");
                continue;
            }
        if (const auto* volpan = lineOf (tr, "VOLPAN"))
        {
            const double gain = numberAt (volpan, 1, 1.0);
            t.gainDb = gain > 0.0 ? juce::jlimit (-100.0, 12.0, 20.0 * std::log10 (gain)) : -100.0;
            t.pan = juce::jlimit (-1.0, 1.0, numberAt (volpan, 2, 0.0));
        }
        if (const auto* ms = lineOf (tr, "MUTESOLO"))
            t.mute = ms->size() > 1 && (*ms)[1] == "1";
        int sends = 0;
        for (const auto& l : tr.lines)
            if (l.size() > 0 && l[0] == "AUXRECV") ++sends;
        if (sends > 0) out.skipped.add ("sends on '" + t.name + "' (" + juce::String (sends) + ")");
        for (const auto& c : tr.children)
        {
            if (c.tag.startsWith ("FXCHAIN")) out.skipped.add ("FX chain on '" + t.name + "'");
            else if (c.tag.contains ("ENV")) out.skipped.add ("envelope " + c.tag + " on '" + t.name + "'");
        }
        for (const auto& item : tr.children)
        {
            if (item.tag != "ITEM") continue;
            const Node* source = nullptr;
            for (const auto& s : item.children)
                if (s.tag == "SOURCE") { source = &s; break; }
            if (source == nullptr) { out.skipped.add ("an item on '" + t.name + "' with no source"); continue; }
            if (source->head.size() > 0 && source->head[0] == "MIDI") { out.skipped.add ("MIDI item on '" + t.name + "' (not carried over)"); continue; }
            const auto* fileLine = lineOf (*source, "FILE");
            if (fileLine == nullptr || fileLine->size() < 2) { out.skipped.add ("an item on '" + t.name + "' with no audio file"); continue; }
            const auto path = (*fileLine)[1];
            const auto audio = juce::File::isAbsolutePath (path) ? juce::File (path) : file.getParentDirectory().getChildFile (path);
            if (! audio.existsAsFile())
            {
                out.skipped.add ("missing audio file '" + path + "' (its item on '" + t.name + "' is left out)");
                continue;
            }
            dawproject::Clip clip;
            dawproject::ClipLevel level;
            level.timeInBeats = level.contentInBeats = false; // .rpp text sessions place their items in seconds
            level.time = numberAt (lineOf (item, "POSITION"), 1, 0.0);
            level.duration = numberAt (lineOf (item, "LENGTH"), 1, 0.0);
            level.playStart = numberAt (lineOf (item, "SOFFS"), 1, 0.0);
            clip.name = audio.getFileNameWithoutExtension();
            clip.entry = audio.getFullPathName();
            clip.levels = { level };
            if (*level.duration <= 0.0) { out.skipped.add ("an item on '" + t.name + "' with no length (left out)"); continue; }
            t.clips.push_back (clip);
        }
        out.tracks.push_back (std::move (t));
    }
    if (out.tracks.empty())
    {
        error = file.getFileName() + " holds no tracks.";
        return false;
    }
    return true;
}
} // namespace olympus::reaper
