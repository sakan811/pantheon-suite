// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "ExportProfiles.h"
#include "SoundLibrary.h"

#include <juce_core/juce_core.h>

// What Olympus remembers between runs: the folders it looks for plugins in, whether it hosts only the suite's own, and the project it had open. The
// window and the MCP server read the same file, so the folder chosen in the window is the one an agent's session searches too. The plugin scan
// (Catalog.h) keeps its cache and its dead-man's pedal next to this file.
namespace olympus
{
struct Settings
{
    juce::StringArray pluginFolders;
    juce::String lastProject;
    // The projects opened or saved last, newest first (at most kMaxRecent), and the folder whose .olympus files are the templates.
    static constexpr int kMaxRecent = 10;
    juce::StringArray recentProjects;
    juce::String templateFolder;
    // false: every VST3 (and AU on macOS) the folders hold is scanned and can be hosted. true: only bundles named as one of the suite's are
    // read, as before the scan looked at everything (a scan then never opens a third-party plugin).
    bool scanSuiteOnly = false;
    // The audio device's settings as XML text (juce::AudioDeviceManager::createStateXml), so the device comes back as it was chosen.
    juce::String audioDeviceState;
    // A round-trip latency the user types in, added to the device's own when a take is placed (Record.h). Saved as an attribute.
    int extraLatencySamples = 0;
    // The last render's choice (the dialog before the folder chooser remembers it): bit depth 16, 24 or 32, and whether the stems are written.
    int renderBits = 32;
    bool renderStems = true;
    // The Export dialog's choice: a profile of Export.h ("plain" is the mix as it is), the file format and mono.
    juce::String exportProfile = "plain", exportFormat = "wav";
    bool exportMono = false;
    double exportLufs = 0.0; // 0: no loudness target; otherwise -14, -16 or -23 LUFS (a gain, stopped by the -1 dBTP ceiling)
    int exportRate = 0;        // 0: the session's sample rate; otherwise one of kExportRates
    bool exportStems = false;  // the stems too, in a folder "stems" beside the mix
    std::vector<SavedExportProfile> exportProfiles;   // the user's own, by name; `exportProfile` may name one
    // What the export writes: "whole" (the mix), "loop" (the loop range) or "markers" (one file per marker section, see Export.h rangesFor).
    juce::String exportRange = "whole";
    // The count-in before a take (F5): 0, 1 or 2 bars of clicks before the take starts. A preference of the machine, saved beside the render's.
    int countInBars = 0;
    // Tracks rendered on helper threads (Session::setParallelTracks): off by default; tried on real devices by scripts/proofs/olympus-device.py. The output is the same bytes.
    bool parallelTracks = false;
    // Plugins that are installed but not licensed (exact catalog names, e.g. "Pro-R 2"). They load, yet may not process audio, so the
    // session description marks them `licensed: false` and `usable: false`, and the model must not rely on them.
    juce::StringArray unlicensedPlugins;
    // Which sounds of a plugin the user has and has not (SoundLibrary.h).
    std::vector<library::Entry> libraries;

    // OLYMPUS_SETTINGS names another file (the tests use it, so they never touch the real one).
    static juce::File defaultFile()
    {
        const auto custom = juce::SystemStats::getEnvironmentVariable ("OLYMPUS_SETTINGS", {});
        if (custom.isNotEmpty())
            return juce::File (custom);
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Olympus").getChildFile ("settings.xml");
    }

    // The scan's result as XML (what the window and the server start from), and the file a plugin is written to while it is being read, so a
    // plugin that crashes in that read is blacklisted the next time. Both sit in the settings folder.
    static juce::File pluginCacheFile (const juce::File& settingsFile = defaultFile()) { return settingsFile.getSiblingFile ("plugins.xml"); }
    static juce::File scanPedalFile (const juce::File& settingsFile = defaultFile()) { return settingsFile.getSiblingFile ("plugin-scan.pedal"); }
    // The monitor chain (the headphone correction plugins, Session::saveMonitor) is kept beside this file too: it belongs to the headphones.
    static juce::File monitorFile (const juce::File& settingsFile = defaultFile()) { return settingsFile.getSiblingFile ("monitor.xml"); }
    // Safe start: a pedal is written before a thing that can crash the app while it is loaded (the monitor chain, the last project) and
    // removed when that returns. A pedal found at the next start means the last start died inside it: that thing is skipped this time.
    static juce::File monitorPedalFile (const juce::File& settingsFile = defaultFile()) { return settingsFile.getSiblingFile ("monitor-load.pedal"); }
    static juce::File projectPedalFile (const juce::File& settingsFile = defaultFile()) { return settingsFile.getSiblingFile ("project-load.pedal"); }
    // True when the pedal was there at start (and it is removed): the last start died inside the thing it stood for.
    static bool takePedal (const juce::File& pedal)
    {
        if (! pedal.existsAsFile())
            return false;
        return pedal.deleteFile();
    }

    static Settings load (const juce::File& file = defaultFile())
    {
        Settings s;
        if (! file.existsAsFile())
            return s;
        if (auto xml = juce::parseXML (file); xml != nullptr && xml->hasTagName ("OlympusSettings"))
        {
            for (auto* f : xml->getChildWithTagNameIterator ("PluginFolder"))
                if (const auto path = f->getStringAttribute ("path"); path.trim().isNotEmpty())
                    s.pluginFolders.addIfNotAlreadyThere (path);
            s.lastProject = xml->getStringAttribute ("lastProject");
            s.takeShared (*xml);
            s.scanSuiteOnly = xml->getBoolAttribute ("scanSuiteOnly", false);
            s.extraLatencySamples = juce::jlimit (0, 1000000, xml->getIntAttribute ("extraLatency", 0));
            // an older file has none of these: the defaults (32-bit float, stems on); an unknown depth is 32 too
            const int bits = xml->getIntAttribute ("renderBits", 32);
            s.renderBits = (bits == 16 || bits == 24 || bits == 32) ? bits : 32;
            s.renderStems = xml->getBoolAttribute ("renderStems", true);
            const auto profile = xml->getStringAttribute ("exportProfile", "plain");
            s.exportProfile = (profile == "streaming" || profile == "cd_16" || profile == "master_24" || findSaved (s.exportProfiles, profile) != nullptr) ? profile : juce::String ("plain");
            s.exportRate = xml->getIntAttribute ("exportRate", 0);
            if (! isExportRate (s.exportRate)) s.exportRate = 0;
            s.exportStems = xml->getBoolAttribute ("exportStems", false);
            const auto format = xml->getStringAttribute ("exportFormat", "wav");
            s.exportFormat = (format == "flac" || format == "aiff") ? format : juce::String ("wav");
            s.exportMono = xml->getBoolAttribute ("exportMono", false);
            const double lufs = xml->getDoubleAttribute ("exportLufs", 0.0);
            s.exportLufs = (lufs == -14.0 || lufs == -16.0 || lufs == -23.0) ? lufs : 0.0;
            const auto range = xml->getStringAttribute ("exportRange", "whole");
            s.exportRange = (range == "loop" || range == "markers") ? range : juce::String ("whole");
            s.countInBars = juce::jlimit (0, 2, xml->getIntAttribute ("countInBars", 0));
            s.parallelTracks = xml->getBoolAttribute ("parallelTracks", false);
            if (auto* device = xml->getChildByName ("AudioDevice"); device != nullptr && device->getFirstChildElement() != nullptr)
                s.audioDeviceState = device->getFirstChildElement()->toString();
        }
        else
        {
            // a file that is not settings (or is damaged) is kept, once, as settings.xml.bad: the next save replaces settings.xml, not that copy
            const auto bad = file.getSiblingFile (file.getFileName() + ".bad");
            if (! bad.exists())
                file.copyFileTo (bad);
        }
        return s;
    }

    // The window and the MCP server run side by side and both keep the recent projects, the template folder, the saved export profiles and what the user has of each
    // plugin (unlicensedPlugins, libraries) in this one file. So the file owns those: a program reads them again before it shows them, and changes them only through saveShared, which reads, changes and
    // writes under a lock that the other program takes too. False (nothing taken) when the file is missing or is not settings.
    bool refreshShared (const juce::File& file = defaultFile())
    {
        if (! file.existsAsFile())
            return false;
        const auto xml = juce::parseXML (file);
        if (xml == nullptr || ! xml->hasTagName ("OlympusSettings"))
            return false;
        takeShared (*xml);
        return true;
    }

    // Saves these settings with the file's own shared ones (above), after `change` (which may change those).
    void saveShared (const juce::File& file = defaultFile(), const std::function<void (Settings&)>& change = {})
    {
        const FileLock guard (file);
        refreshShared (file);
        if (change) change (*this);
        save (file);
    }

    // For a program that keeps only the shared ones (the server): everything else in the file stays as it is there.
    void updateShared (const juce::File& file, const std::function<void (Settings&)>& change)
    {
        const FileLock guard (file);
        auto disk = load (file);
        if (disk.refreshShared (file))
            *this = std::move (disk);
        if (change) change (*this);
        save (file);
    }

    // Written beside the file and moved over it, so a crash in the write leaves the previous settings (as the monitor chain's save does).
    void save (const juce::File& file = defaultFile()) const
    {
        juce::XmlElement xml ("OlympusSettings");
        xml.setAttribute ("lastProject", lastProject);
        xml.setAttribute ("templateFolder", templateFolder);
        for (int i = 0; i < juce::jmin (recentProjects.size(), kMaxRecent); ++i)
            xml.createNewChildElement ("Recent")->setAttribute ("path", recentProjects[i]);
        xml.setAttribute ("scanSuiteOnly", scanSuiteOnly ? 1 : 0);
        xml.setAttribute ("extraLatency", extraLatencySamples);
        xml.setAttribute ("renderBits", renderBits);
        xml.setAttribute ("renderStems", renderStems ? 1 : 0);
        xml.setAttribute ("exportProfile", exportProfile);
        xml.setAttribute ("exportFormat", exportFormat);
        xml.setAttribute ("exportMono", exportMono ? 1 : 0);
        xml.setAttribute ("exportLufs", exportLufs);
        xml.setAttribute ("exportRange", exportRange);
        xml.setAttribute ("exportRate", exportRate);
        xml.setAttribute ("exportStems", exportStems ? 1 : 0);
        for (const auto& p : exportProfiles) p.write (xml);
        xml.setAttribute ("countInBars", juce::jlimit (0, 2, countInBars));
        xml.setAttribute ("parallelTracks", parallelTracks ? 1 : 0);
        for (auto& u : unlicensedPlugins)
            xml.createNewChildElement ("Unlicensed")->setAttribute ("plugin", u);
        for (const auto& l : libraries) l.write (xml);
        for (auto& f : pluginFolders)
            xml.createNewChildElement ("PluginFolder")->setAttribute ("path", f);
        if (auto device = juce::parseXML (audioDeviceState); device != nullptr)
            xml.createNewChildElement ("AudioDevice")->addChildElement (device.release());
        file.getParentDirectory().createDirectory();
        juce::TemporaryFile temp (file);
        if (xml.writeTo (temp.getFile()))
            temp.overwriteTargetFileWithTemporary();
    }

    // Puts `path` first in the recent list (once, at most kMaxRecent).
    void addRecent (const juce::String& path)
    {
        recentProjects.removeString (path);
        recentProjects.insert (0, path);
        while (recentProjects.size() > kMaxRecent) recentProjects.remove (recentProjects.size() - 1);
    }

    // The folders to search besides the system's: the chosen ones and those named in OLYMPUS_PLUGIN_PATH.
    juce::FileSearchPath searchPath() const
    {
        juce::FileSearchPath path (juce::SystemStats::getEnvironmentVariable ("OLYMPUS_PLUGIN_PATH", {}));
        for (auto& f : pluginFolders)
            path.add (juce::File (f));
        return path;
    }

private:
    // One lock per settings file, across processes. A program that hangs with it must not hang the other: after two seconds the write goes on
    // without it (the read just before still merges, so only a change in that same instant can be lost).
    struct FileLock
    {
        explicit FileLock (const juce::File& file) : lock ("olympus-settings-" + juce::String::toHexString (file.getFullPathName().hashCode64())), held (lock.enter (2000)) {}
        ~FileLock() { if (held) lock.exit(); }
        FileLock (const FileLock&) = delete;
        FileLock& operator= (const FileLock&) = delete;
        juce::InterProcessLock lock;
        const bool held;
    };

    void takeShared (const juce::XmlElement& xml)
    {
        templateFolder = xml.getStringAttribute ("templateFolder");
        recentProjects.clear();
        for (auto* r : xml.getChildWithTagNameIterator ("Recent"))
            if (const auto path = r->getStringAttribute ("path"); path.trim().isNotEmpty() && recentProjects.size() < kMaxRecent)
                recentProjects.addIfNotAlreadyThere (path);
        unlicensedPlugins.clear();
        for (auto* u : xml.getChildWithTagNameIterator ("Unlicensed"))
            if (const auto n = u->getStringAttribute ("plugin"); n.trim().isNotEmpty())
                unlicensedPlugins.addIfNotAlreadyThere (n, true);
        libraries.clear();
        for (auto* l : xml.getChildWithTagNameIterator ("Library"))
            if (library::Entry e; e.read (*l) && library::find (libraries, e.plugin) == nullptr && (int) libraries.size() < library::kMaxPlugins)
                libraries.push_back (std::move (e));
        exportProfiles.clear();
        for (auto* e : xml.getChildWithTagNameIterator ("ExportProfile"))
            if (SavedExportProfile p; p.read (*e) && findSaved (exportProfiles, p.name) == nullptr && (int) exportProfiles.size() < kMaxExportProfiles)
                exportProfiles.push_back (std::move (p));
    }
};
}
