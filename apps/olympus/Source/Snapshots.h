// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_core/juce_core.h>

#include <memory>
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

class Store
{
public:
    int size() const { return (int) list.size(); }
    const std::vector<Snapshot>& all() const { return list; }
    void clear() { list.clear(); }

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
    static juce::File fileFor (const juce::File& project, const juce::String& snapName)
    {
        const auto dir = folderFor (project);
        return dir == juce::File() ? juce::File() : dir.getChildFile (juce::File::createLegalFileName (snapName.trim().toLowerCase()) + ".snapshot.xml");
    }

    // Takes the snapshots the project's folder holds into the store (those it already has are left alone), so they outlive the program.
    void syncFromDisk (const juce::File& project)
    {
        const auto dir = folderFor (project);
        if (dir == juce::File() || ! dir.isDirectory()) return;
        for (const auto& f : dir.findChildFiles (juce::File::findFiles, false, "*.snapshot.xml"))
        {
            auto xml = juce::parseXML (f);
            if (xml == nullptr || ! xml->hasTagName ("OlympusProject") || xml->getStringAttribute ("snapshotName").isEmpty()) continue;
            if (find (xml->getStringAttribute ("snapshotName")) >= 0 || size() >= kMaxSnapshots) continue;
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
        juce::TemporaryFile temp (file);
        if (! copy.writeTo (temp.getFile()) || ! temp.overwriteTargetFileWithTemporary())
        {
            error = "Cannot write " + file.getFullPathName() + ".";
            return false;
        }
        return true;
    }

    juce::String names() const
    {
        juce::StringArray n;
        for (const auto& s : list) n.add (s.name);
        return n.isEmpty() ? juce::String ("none saved") : n.joinIntoString (", ");
    }

private:
    std::vector<Snapshot> list;
};
} // namespace olympus::snapshots
