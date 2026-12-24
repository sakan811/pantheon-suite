// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_core/juce_core.h>

#include <memory>
#include <set>
#include <vector>

// Named checkpoints of the project (P9): the project as it is saved, kept in memory by the server, so an agent can try something risky and
// come back to exactly this state without counting undo steps. A snapshot is the project XML that save_project would write, with the paths
// relative to the folder of the project it was taken in; restoring it is one undo step (see Editor::restoreSnapshot). Snapshots live as
// long as the server does and belong to the project file they were taken for.
namespace olympus::snapshots
{
inline constexpr int kMaxSnapshots = 20;     // kept at once
inline constexpr int kMaxNameChars = 60;
inline constexpr int kMaxNoteChars = 200;

struct Snapshot
{
    juce::String name, note, created;
    juce::File project;                       // the project file it was taken in (empty: not saved yet)
    std::shared_ptr<const juce::XmlElement> xml;
    int bytes = 0;
    bool onDisk = false;                      // also a file beside the project (<project>.snapshots/), so it outlives the server
};

// What a snapshot (or the session now) holds, counted from the project XML.
inline juce::var summaryOf (const juce::XmlElement& xml)
{
    auto* o = new juce::DynamicObject();
    const auto count = [&xml] (const char* tag) { int n = 0; for (const auto* e : xml.getChildWithTagNameIterator (tag)) { juce::ignoreUnused (e); ++n; } return n; };
    o->setProperty ("tracks", count ("Track"));
    o->setProperty ("markers", count ("Marker"));
    o->setProperty ("tempo_points", count ("Tempo"));
    const auto* scenes = xml.getChildByName ("Scenes");
    o->setProperty ("scenes", scenes != nullptr ? scenes->getNumChildElements() : 0);
    o->setProperty ("master_db", xml.getDoubleAttribute ("masterDb", 0.0));
    return juce::var (o);
}

// Adds the audio files that a project's XML names: those of its clips, of the originals of clips with effects, and of its frozen tracks. `folder`
// is the project's, for the relative paths, which are read first when a project is opened from another place; empty: the full paths only.
inline void collectAudioPaths (const juce::XmlElement& xml, const juce::File& folder, std::set<juce::String>& paths)
{
    if (xml.hasTagName ("Clip") || xml.hasTagName ("Track"))
    {
        for (const char* full : { "path", "originalPath", "frozenPath" })
            if (const auto p = xml.getStringAttribute (full).trim(); p.isNotEmpty()) paths.insert (p);
        if (folder != juce::File())
            for (const char* relative : { "file", "originalFile", "frozenFile" })
                if (const auto p = xml.getStringAttribute (relative).trim(); p.isNotEmpty()) paths.insert (folder.getChildFile (p).getFullPathName());
    }
    for (const auto* child : xml.getChildIterator())
        collectAudioPaths (*child, folder, paths);
}

class Store
{
public:
    // Adds the audio files of every snapshot: those kept here, and every file in the folder of `project`, read here or not.
    void collectFiles (const juce::File& project, std::set<juce::String>& paths) const
    {
        for (const auto& s : list)
            if (s.xml != nullptr) collectAudioPaths (*s.xml, s.project == juce::File() ? juce::File() : s.project.getParentDirectory(), paths);
        const auto dir = folderFor (project);
        if (dir == juce::File() || ! dir.isDirectory()) return;
        for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, "*.snapshot.xml"))
            if (const auto xml = juce::parseXML (f); xml != nullptr && xml->hasTagName ("OlympusProject"))
                collectAudioPaths (*xml, project.getParentDirectory(), paths);
    }

    int size() const { return (int) list.size(); }
    const std::vector<Snapshot>& all() const { return list; }
    void clear() { list.clear(); notShown = 0; }
    // How many more snapshots the project's folder held at the last syncFromDisk: there was no place for them. Deleting one brings the next in.
    int numNotShown() const { return notShown; }

    // The index of the snapshot called `name` (case does not matter), or -1.
    int find (const juce::String& name) const
    {
        for (std::size_t i = 0; i < list.size(); ++i)
            if (list[i].name.equalsIgnoreCase (name.trim()))
                return (int) i;
        return -1;
    }

    // Puts `s` in, replacing the one of the same name when there is one. The caller has checked the limit.
    void put (Snapshot s)
    {
        const int at = find (s.name);
        if (at >= 0) list[(std::size_t) at] = std::move (s);
        else list.push_back (std::move (s));
    }

    void remove (int index) { list.erase (list.begin() + index); }

    // The folder snapshots written to disk go in: beside the project file, named after it. Empty while the project has no file.
    static juce::File folderFor (const juce::File& project)
    {
        return project == juce::File() ? juce::File() : project.getSiblingFile (project.getFileNameWithoutExtension() + ".snapshots");
    }
    // The file of a snapshot. A name that a file name cannot hold as it is gets a hash of the whole name, so "mix 1/2" and "mix 12" are two files.
    static juce::File fileFor (const juce::File& project, const juce::String& snapName)
    {
        const auto dir = folderFor (project);
        if (dir == juce::File()) return {};
        const auto key = snapName.trim().toLowerCase();
        const auto legal = juce::File::createLegalFileName (key);
        return dir.getChildFile ((legal == key ? legal : legal + "-" + hashOf (key)) + ".snapshot.xml");
    }

    // Deletes the file of the snapshot `snapName` of `project`, also one an older version wrote (without the hash). A file that holds a snapshot
    // of another name stays. False, with the reason, when one is still there: the snapshot would come back with the next syncFromDisk.
    static bool deleteFileOf (const juce::File& project, const juce::String& snapName, juce::String& error)
    {
        for (const auto& f : { fileFor (project, snapName), oldFileFor (project, snapName) })
            if (nameIn (f).equalsIgnoreCase (snapName.trim()) && ! f.deleteFile())
            {
                error = "Cannot delete " + f.getFullPathName() + ", so the snapshot '" + snapName.trim() + "' stays.";
                return false;
            }
        return true;
    }

    // Takes the snapshots the project's folder holds into the store (those it already has are left alone), so they outlive the program.
    void syncFromDisk (const juce::File& project)
    {
        notShown = 0;
        std::set<juce::String> others;
        const auto dir = folderFor (project);
        if (dir == juce::File() || ! dir.isDirectory()) return;
        for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, "*.snapshot.xml"))
        {
            auto xml = juce::parseXML (f);
            if (xml == nullptr || ! xml->hasTagName ("OlympusProject") || xml->getStringAttribute ("snapshotName").isEmpty()) continue;
            if (find (xml->getStringAttribute ("snapshotName")) >= 0) continue;
            if (size() >= kMaxSnapshots)
            {
                others.insert (xml->getStringAttribute ("snapshotName").trim().toLowerCase());
                notShown = (int) others.size();
                continue;
            }
            Snapshot sn;
            sn.name = xml->getStringAttribute ("snapshotName");
            sn.note = xml->getStringAttribute ("snapshotNote");
            sn.created = xml->getStringAttribute ("snapshotCreated");
            sn.project = project;
            sn.onDisk = true;
            xml->removeAttribute ("snapshotName");
            xml->removeAttribute ("snapshotNote");
            xml->removeAttribute ("snapshotCreated");
            sn.bytes = (int) xml->toString().getNumBytesAsUTF8();
            sn.xml = std::shared_ptr<const juce::XmlElement> (xml.release());
            put (std::move (sn));
        }
    }

    // Writes `sn` as a file in the project's snapshot folder (beside the project, never over it).
    static bool writeFile (const Snapshot& sn, const juce::File& project, juce::String& error)
    {
        const auto file = fileFor (project, sn.name);
        juce::XmlElement copy (*sn.xml);
        copy.setAttribute ("snapshotName", sn.name);
        copy.setAttribute ("snapshotNote", sn.note);
        copy.setAttribute ("snapshotCreated", sn.created);
        file.getParentDirectory().createDirectory();
        // an older version may have put a snapshot of another name in this very file: it moves to the file its own name has now
        const auto held = nameIn (file);
        if (held.isNotEmpty() && ! held.equalsIgnoreCase (sn.name.trim()))
        {
            const auto own = fileFor (project, held);
            if (! own.existsAsFile() && ! file.moveFileTo (own))
            {
                error = "Cannot write " + file.getFullPathName() + ": it holds the snapshot '" + held + "', which cannot be moved.";
                return false;
            }
        }
        juce::TemporaryFile temp (file);
        if (! copy.writeTo (temp.getFile()) || ! temp.overwriteTargetFileWithTemporary())
        {
            error = "Cannot write " + file.getFullPathName() + ".";
            return false;
        }
        const auto old = oldFileFor (project, sn.name);
        if (old != file && nameIn (old).equalsIgnoreCase (sn.name.trim()))
            old.deleteFile();   // the older file of this snapshot would be read beside the new one
        return true;
    }

    juce::String names() const
    {
        juce::StringArray n;
        for (const auto& s : list) n.add (s.name);
        return n.isEmpty() ? juce::String ("none saved") : n.joinIntoString (", ");
    }

private:
    // Where versions before the hash wrote it.
    static juce::File oldFileFor (const juce::File& project, const juce::String& snapName)
    {
        const auto dir = folderFor (project);
        return dir == juce::File() ? juce::File() : dir.getChildFile (juce::File::createLegalFileName (snapName.trim().toLowerCase()) + ".snapshot.xml");
    }

    // The snapshot name stored in `file` (empty: no file, or not a snapshot). Reads the outer element only.
    static juce::String nameIn (const juce::File& file)
    {
        if (! file.existsAsFile()) return {};
        const auto xml = juce::XmlDocument (file).getDocumentElement (true);
        return xml != nullptr && xml->hasTagName ("OlympusProject") ? xml->getStringAttribute ("snapshotName").trim() : juce::String();
    }

    // FNV-1a over the UTF-8 bytes: written into file names, so it must never change.
    static juce::String hashOf (const juce::String& text)
    {
        juce::uint64 h = 14695981039346656037ull;
        for (const char* p = text.toRawUTF8(); *p != 0; ++p)
            h = (h ^ (juce::uint8) *p) * 1099511628211ull;
        return juce::String::toHexString ((juce::int64) h).paddedLeft ('0', 16);
    }

    std::vector<Snapshot> list;
    int notShown = 0;
};
} // namespace olympus::snapshots
