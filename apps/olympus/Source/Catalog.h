// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProfiles.h"
#include "Settings.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>

// The plugins Olympus can put on a stem: every VST3 bundle the folders hold (and every Audio Unit on macOS), read when the catalog is scanned and
// loaded at run time. Nothing here is linked against a plugin, so the dependency still points one way: Olympus never links a plugin's code.
namespace olympus
{
// The product name of every plugin of plugins/ (the `*_PLUGIN_NAME` of its CMakeLists.txt). A test compares this list with the folders, so a new
// plugin that is not added here fails it. It is also what "suite only" (Settings::scanSuiteOnly) keeps.
inline const juce::StringArray& suiteNames()
{
    static const juce::StringArray names { "Aegis Ceiling", "Aether Hall", "Apollo Curve", "Atlas Span", "Castor Pair", "Dionysus Warmth", "Echo Repeat", "Harmonia Pitch",
                                           "Hephaestus Forge", "Hera Bond", "Hermes Level", "Hestia Space", "Iris Prism", "Nemesis Hush", "Selene Poly", "Themis Verdict" };
    return names;
}

// What a scan does. `rescan` tests every bundle again; otherwise a bundle already in the catalog and unchanged is taken as it is, so a scan after
// a new plugin was installed reads only that one. `deadMansPedal` is the file a plugin is written to while it is read: one that crashes in that read
// is blacklisted and skipped by the next scan (the list's blacklist is saved with the catalog). `includeSystem` false looks only in `extra`
// (the tests use it); Audio Units are the system's, so they are scanned only with it.
struct ScanOptions
{
    bool includeSystem = true;
    bool rescan = false;
    bool suiteOnly = false;
    juce::File cacheFile;
    juce::File deadMansPedal = Settings::scanPedalFile();
    std::function<void (const juce::String&)> progress; // told the name of each plugin as it is read
};

class Catalog
{
public:
    static constexpr int kMaxBundleDepth = 5;
    using Factory = std::function<std::unique_ptr<juce::AudioPluginInstance> (double sampleRate, int blockSize)>;

    Catalog()
    {
        formats.addFormat (std::make_unique<juce::VST3PluginFormat>());
#if JUCE_PLUGINHOST_AU && JUCE_MAC
        formats.addFormat (std::make_unique<juce::AudioUnitPluginFormat>());
#endif
    }

    static juce::String candidatePluginName (juce::AudioPluginFormat& format, const juce::String& fileOrIdentifier)
    {
        if (format.getName() == "VST3" || fileOrIdentifier.endsWithIgnoreCase (".vst3"))
            return juce::File (fileOrIdentifier).getFileNameWithoutExtension().trim();
        auto n = format.getNameOfPluginFromIdentifier (fileOrIdentifier).trim();
        if (n.contains (": "))
            n = n.fromFirstOccurrenceOf (": ", false, false).trim();
        return n;
    }

    static bool isTccProtectedDir (const juce::File& dir)
    {
        if (dir == juce::File())
            return false;
        const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
        if (dir == juce::File::getSpecialLocation (juce::File::userDesktopDirectory)
            || dir == juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
            || dir == juce::File::getSpecialLocation (juce::File::userMusicDirectory)
            || dir == juce::File::getSpecialLocation (juce::File::userMoviesDirectory)
            || dir == juce::File::getSpecialLocation (juce::File::userPicturesDirectory)
            || dir == home.getChildFile ("Downloads"))
            return true;

        const auto name = dir.getFileName();
        // the bare names below are TCC-sensitive only where macOS keeps them: under the home folder or its Library. A folder called
        // "Music" on another volume (or deep in a plugin tree) is an ordinary folder and must not be refused or silently skipped.
        const auto parent = dir.getParentDirectory();
        if (parent != home && parent != home.getChildFile ("Library"))
            return false;
        static const char* const kProtectedNames[] = {
            "Desktop", "Documents", "Downloads", "Music", "Pictures", "Movies", "Photos", "Photo Booth Library",
            "Mail", "Messages", "Safari", "Calendars", "Contacts", "Reminders", "Notes", "Mobile Documents",
            "CloudStorage", "Containers", "Group Containers", "Application Support", "Caches", "Saved Application State",
            "Trash", ".Trash"
        };
        for (const char* p : kProtectedNames)
            if (name.equalsIgnoreCase (p))
                return true;
        return false;
    }

    static bool isForbiddenPluginRoot (const juce::File& dir)
    {
        const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
        return dir == juce::File()
            || dir == juce::File ("/")
            || dir == juce::File ("/Volumes")
            || dir == juce::File ("/Users")
            || dir == juce::File ("/System")
            || dir == juce::File ("/Library")
            || dir == juce::File ("/Applications")
            || dir == home
            || dir == home.getChildFile ("Library")
            || dir == home.getChildFile ("Applications")
            || isTccProtectedDir (dir);
    }

    static bool isUnsafePluginRoot (const juce::File& dir)
    {
        return isForbiddenPluginRoot (dir) || ! dir.isDirectory();
    }

    static bool shouldSkipBundleDir (const juce::File& dir)
    {
        const auto name = dir.getFileName();
        return name.startsWithChar ('.')
            || isForbiddenPluginRoot (dir)
            || isTccProtectedDir (dir)
            || name.equalsIgnoreCase ("_deps")
            || name.equalsIgnoreCase ("CMakeFiles")
            || name.equalsIgnoreCase ("node_modules")
            || dir.hasFileExtension ("app;component;framework;dSYM;xcodeproj;xcworkspace;vst;lv2;clap");
    }

    static juce::Array<juce::File> findBundlesIn (const juce::File& dir)
    {
        juce::Array<juce::File> out;
        findBundles (dir, 0, out);
        return out;
    }

    juce::StringArray candidatesForFormat (const juce::String& formatName, const juce::FileSearchPath& extra, bool includeSystem, bool onlySuite = false) const
    {
        for (int f = 0; f < formats.getNumFormats(); ++f)
            if (auto* fmt = formats.getFormat (f); fmt != nullptr && fmt->getName().equalsIgnoreCase (formatName))
                return candidatesFor (*fmt, extra, includeSystem, onlySuite);
        return {};
    }

    // On: only the bundles and plugins named as one of the suite's are read and listed (Settings::scanSuiteOnly).
    bool suiteOnly() const { return suiteOnlyMode; }
    void setSuiteOnly (bool suiteOnly)
    {
        suiteOnlyMode = suiteOnly;
        refresh();
    }

    // Reads the plugins the folders hold: the system's VST3 folders (with `includeSystem`), `extra` and the folders under them (the build folders
    // of plugins/ hold bundles too), and on macOS the Audio Units. A plugin that crashes or hangs in its read is the dead-man's-pedal's to
    // blacklist; a hang is only noticed by the next run, since the read is in this process. Nothing is left loaded.
    void scan (const juce::FileSearchPath& extra, const ScanOptions& options = {})
    {
        options.deadMansPedal.getParentDirectory().createDirectory();
        if (options.cacheFile != juce::File())
            saveCache (options.cacheFile);
        int scannedSinceSave = 0;
        for (int f = 0; f < formats.getNumFormats(); ++f)
        {
            auto& format = *formats.getFormat (f);
            const bool isVst3 = format.getName() == "VST3";
            if (! isVst3 && ! options.includeSystem)
                continue;

            const auto candidates = candidatesFor (format, extra, options.includeSystem, options.suiteOnly);
            // a plugin no longer where it was (or, with a rescan, every one of this format) is taken out before it is read again
            std::unordered_set<std::string> candidateSet;
            if (! options.rescan)
            {
                candidateSet.reserve ((size_t) candidates.size());
                for (const auto& c : candidates)
                    candidateSet.insert (c.toStdString());
            }
            const bool filterSuite = suiteOnlyMode || options.suiteOnly;
            const auto types = list.getTypes();
            for (const auto& t : types)
                if (t.pluginFormatName == format.getName()
                    && (! filterSuite || suiteNames().contains (t.name))
                    && (options.rescan || candidateSet.count (t.fileOrIdentifier.toStdString()) == 0))
                    list.removeType (t);

            juce::PluginDirectoryScanner scanner (list, format, juce::FileSearchPath(), false, options.deadMansPedal, false);
            scanner.setFilesOrIdentifiersToScan (candidates);
            juce::String name;
            bool more = true;
            while (more)
            {
                name.clear();
                more = scanner.scanNextFile (! options.rescan, name);
                if (name.isNotEmpty() && options.cacheFile != juce::File() && ++scannedSinceSave >= 10)
                {
                    saveCache (options.cacheFile);
                    scannedSinceSave = 0;
                }
                if (options.progress && name.isNotEmpty())
                    options.progress (name);
            }
        }
        refresh();
        if (options.cacheFile != juce::File())
            saveCache (options.cacheFile);
    }

    // The catalog as the last save left it (Settings::pluginCacheFile): what the window starts from, so it does not look again at every start.
    // False when the file is missing or is not a catalog.
    bool loadCache (const juce::File& file)
    {
        auto xml = juce::parseXML (file);
        if (xml == nullptr || ! xml->hasTagName ("KNOWNPLUGINS"))
            return false;
        list.recreateFromXml (*xml);
        refresh();
        return true;
    }

    // Writes the catalog, its blacklist included, in the format loadCache reads. The window and the server each hold their own list and
    // write this one file: a save keeps the blacklist the file already holds, so a stale process cannot erase the entries that guard
    // against reading a plugin that crashed the last start again. "Forget blacklisted plugins" sets the flag that skips the merge once.
    bool saveCache (const juce::File& file)
    {
        if (! forgetBlacklistOnNextSave)
            if (auto disk = juce::parseXML (file))
                if (disk->hasTagName ("KNOWNPLUGINS"))
                {
                    juce::KnownPluginList other;
                    other.recreateFromXml (*disk);
                    for (const auto& b : other.getBlacklistedFiles())
                        list.addToBlacklist (b);
                }
        auto xml = list.createXml();
        if (xml == nullptr)
            return false;
        file.getParentDirectory().createDirectory();
        juce::TemporaryFile temp (file);
        const bool wrote = xml->writeTo (temp.getFile()) && temp.overwriteTargetFileWithTemporary();
        if (wrote)
            forgetBlacklistOnNextSave = false;
        return wrote;
    }

    // A plugin that is made in code, for the tests (it takes the place of a built bundle).
    void addInternal (const juce::PluginDescription& description, Factory factory)
    {
        internals.push_back ({ description, std::move (factory) });
        refresh();
    }

    // The names the plugins are called by, sorted. A name that two different plugins share is given with its maker: "Name (Maker)".
    juce::StringArray names() const
    {
        auto out = labels;
        out.sort (true);
        return out;
    }

    // Every plugin the catalog holds (the made-in-code ones first), with its manufacturer and category, for a UI. names() gives the labels.
    const juce::Array<juce::PluginDescription>& descriptions() const { return all; }

    // The names (as names() gives them) of the suite's own plugins that are here.
    juce::StringArray suiteFound() const
    {
        juce::StringArray out;
        for (int i = 0; i < all.size(); ++i)
            if (suiteNames().contains (all.getReference (i).name))
                out.add (labels[i]);
        out.sort (true);
        return out;
    }

    // True when the plugin `name` means is one of the suite's (its product name is in suiteNames()).
    bool isSuite (const juce::String& name) const
    {
        juce::String error;
        const int at = indexOf (name, error);
        return at >= 0 && suiteNames().contains (all.getReference (at).name);
    }

    // The bundles (and Audio Units) the scan refused to load a second time because they crashed or hung: skipped until the cache is deleted.
    juce::StringArray blacklisted() const { return list.getBlacklistedFiles(); }
    // Forgets the blacklist: the next scan reads those bundles again (PLUGINS > Forget blacklisted plugins). The next save must not
    // merge the file's old entries back in, or the forget would be undone by the very write that follows it.
    void clearBlacklist() { list.clearBlacklistedFiles(); forgetBlacklistOnNextSave = true; }

    // The name of the plugin `query` means: its whole name as names() gives it, or the start of one, in any case. A name two different plugins
    // share is refused with both of them named. Empty, with the reason in `error`, if there is none or more than one.
    juce::String resolve (const juce::String& query, juce::String& error) const
    {
        const auto q = query.trim();
        for (const auto& label : labels)
            if (label.equalsIgnoreCase (q))
                return label;
        juce::StringArray sameName;
        const int at = byName (q, sameName);
        if (sameName.size() == 1)
            return labels[at];
        if (sameName.size() > 1)
        {
            error = namesakes (q, sameName);
            return {};
        }
        juce::StringArray matches;
        for (const auto& label : labels)
            if (label.startsWithIgnoreCase (q) && q.isNotEmpty())
                matches.add (label);
        if (matches.size() == 1)
            return matches[0];
        error = matches.isEmpty() ? "No plugin called '" + q + "'. Known: " + names().joinIntoString (", ")
                                  : "'" + q + "' could be " + matches.joinIntoString (" or ");
        return {};
    }

    // Plugins the user has no licence for (Settings::unlicensedPlugins). Such a plugin still loads (a demo mode, or a plugin that passes
    // audio through silently), so nothing in the load tells it apart from a working one: the session's description says so from this list.
    void setUnlicensed (const juce::StringArray& names) { unlicensedNames = names; }
    bool isUnlicensed (const juce::String& name) const
    {
        for (auto& n : unlicensedNames)
            if (n.trim().equalsIgnoreCase (name.trim()))
                return true;
        return false;
    }

    const juce::StringArray& unlicensed() const { return unlicensedNames; }

    // Which sounds of its plugins the user has (Settings::libraries): what the session's description, the server and the PLUGINS menu say of them.
    void setLibraries (std::vector<library::Entry> entries) { libraryEntries = std::move (entries); }
    const std::vector<library::Entry>& libraries() const { return libraryEntries; }
    const library::Entry* libraryOf (const juce::String& name) const { return library::find (libraryEntries, name); }

    // True for a plugin whose sounds are sold apart from it, so having it does not say which ones the user has: an instrument or an amp modeller that is not
    // the suite's. Until the user has said, its sounds are unknown.
    bool soldInParts (const juce::String& name) const
    {
        juce::PluginDescription d;
        if (! describe (name, d) || suiteNames().contains (d.name)) return false;
        return d.isInstrument || profiles::profileFor (d.name, d.manufacturerName).kind != profiles::Kind::generic;
    }
    // One line on what the user has of a plugin's sounds; empty for a plugin where the question does not arise.
    juce::String librarySummary (const juce::String& name) const
    {
        if (const auto* e = libraryOf (name)) return e->summary();
        return soldInParts (name) ? juce::String ("nobody has said which of its sounds the user has: ask before you name or count on one (list_library)") : juce::String();
    }

    // Why this preset is not to be loaded: it plays a sound the user does not have. Empty: nothing is known against it.
    juce::String presetProblem (const juce::String& plugin, const juce::String& preset) const
    {
        const auto* e = libraryOf (plugin);
        const auto lacks = e != nullptr ? e->missingIn (preset) : juce::String();
        return lacks.isEmpty() ? juce::String()
                               : "The name of the preset '" + preset + "' says it plays '" + lacks + "', which the user does not have in " + e->plugin + ". Nothing was changed. list_library says what they have; if they have it after all, set_library with it in 'have' (or with the preset's whole name, when it plays something else).";
    }
    // What to say of a preset that is let through all the same. Empty: nothing.
    juce::String presetWarning (const juce::String& plugin, const juce::String& preset) const
    {
        const auto* e = libraryOf (plugin);
        return e != nullptr && e->doubtful (preset) ? "The name '" + preset + "' holds none of the sounds the user has in " + e->plugin + ", and those are all they have: it may stay silent. Check it with describe_sound or ask."
                                                    : juce::String();
    }

    // The scan's description of the plugin `name` means (its maker, format and category); false if there is none.
    bool describe (const juce::String& name, juce::PluginDescription& out) const
    {
        juce::String error;
        const int at = indexOf (name, error);
        if (at < 0)
            return false;
        out = all.getReference (at);
        return true;
    }

    // How the plugin `name` means must be hosted (PluginProfiles.h): the default profile when it is unknown.
    profiles::Profile profileOf (const juce::String& name) const
    {
        juce::PluginDescription d;
        return describe (name, d) ? profiles::profileFor (d.name, d.manufacturerName) : profiles::Profile {};
    }

    bool has (const juce::String& name) const
    {
        juce::String error;
        return indexOf (name, error) >= 0;
    }

    // A new instance of the plugin `name` means; null, with the reason, when it cannot be had.
    std::unique_ptr<juce::AudioPluginInstance> create (const juce::String& name, double sampleRate, int blockSize, juce::String& error)
    {
        const int at = indexOf (name, error);
        if (at < 0)
            return nullptr;
        if (at < (int) internals.size())
            return internals[(size_t) at].factory (sampleRate, blockSize);
        return formats.createPluginInstance (all.getReference (at), sampleRate, blockSize, error);
    }

    // True when the format of `name` must have the message loop running while it makes the instance (JUCE then refuses the
    // synchronous call on this thread): such a plugin is made with createAsync and the loop pumped until it answers.
    bool needsMessageLoop (const juce::String& name) const
    {
        juce::String error;
        const int at = indexOf (name, error);
        if (at < 0 || at < (int) internals.size())
            return false;
        const auto& description = all.getReference (at);
        for (int f = 0; f < formats.getNumFormats(); ++f)
            if (auto* format = formats.getFormat (f); format != nullptr && format->getName().equalsIgnoreCase (description.pluginFormatName))
                return format->requiresUnblockedMessageThreadDuringCreation (description);
        return false;
    }

    // The same instance as create, delivered to `done` (null and the reason on failure). Internal plugins answer at once; the others
    // answer on the message thread, from the loop, so the caller must pump it until `done` has run.
    using Created = std::function<void (std::unique_ptr<juce::AudioPluginInstance>, const juce::String&)>;
    void createAsync (const juce::String& name, double sampleRate, int blockSize, Created done)
    {
        juce::String error;
        const int at = indexOf (name, error);
        if (at < 0)
        {
            done (nullptr, error);
            return;
        }
        if (at < (int) internals.size())
        {
            done (internals[(size_t) at].factory (sampleRate, blockSize), {});
            return;
        }
        formats.createPluginInstanceAsync (all.getReference (at), sampleRate, blockSize,
                                           [finish = std::move (done)] (std::unique_ptr<juce::AudioPluginInstance> instance, const juce::String& problem)
                                           { finish (std::move (instance), problem); });
    }

private:
    // The index in `all` of the plugin `name` means: its label, or its name when no other plugin has it. Otherwise -1, with the reason.
    int indexOf (const juce::String& name, juce::String& error) const
    {
        const auto q = name.trim();
        for (int i = 0; i < labels.size(); ++i)
            if (labels[i].equalsIgnoreCase (q))
                return i;
        juce::StringArray sameName;
        const int at = byName (q, sameName);
        if (sameName.size() == 1)
            return at;
        error = sameName.isEmpty() ? "The plugin '" + q + "' is not installed (see the plugin folders searched)." : namesakes (q, sameName);
        return -1;
    }

    // The plugins whose name is `q` (in any case): their labels go to `out`; the index of the plugin is returned when there is exactly one.
    int byName (const juce::String& q, juce::StringArray& out) const
    {
        int at = -1;
        for (int i = 0; i < all.size(); ++i)
            if (all.getReference (i).name.equalsIgnoreCase (q))
            {
                out.add (labels[i]);
                at = i;
            }
        return at;
    }

    static juce::String namesakes (const juce::String& q, const juce::StringArray& labelsOfSameName)
    {
        return "'" + q + "' is the name of " + juce::String (labelsOfSameName.size()) + " different plugins: " + labelsOfSameName.joinIntoString (" and ")
               + ". Name the one you mean as it is written in brackets.";
    }

    // The files of `format` to read: the VST3 bundles under the system's folders and `extra`, or the Audio Units the system registers. Only the
    // suite's when suiteOnlyMode or onlySuite is on.
    juce::StringArray candidatesFor (juce::AudioPluginFormat& format, const juce::FileSearchPath& extra, bool includeSystem, bool onlySuite = false) const
    {
        juce::StringArray out;
        if (format.getName() == "VST3")
        {
            juce::FileSearchPath path = includeSystem ? format.getDefaultLocationsToSearch() : juce::FileSearchPath();
            path.addPath (extra);
            juce::Array<juce::File> bundles;
            for (int i = 0; i < path.getNumPaths(); ++i)
                findBundles (path[i], 0, bundles);
            std::unordered_set<std::string> seen;
            seen.reserve ((size_t) bundles.size());
            for (const auto& bundle : bundles)
            {
                const auto p = bundle.getFullPathName();
                if (seen.insert (p.toStdString()).second)
                    out.add (p);
            }
        }
        else
        {
            out = format.searchPathsForPlugins (juce::FileSearchPath(), false, false);
        }
        const bool filterSuite = suiteOnlyMode || onlySuite;
        const bool isAu = format.getName() == "AudioUnit";
        const auto vst3Names = isAu ? vst3NameSet (list.getTypes()) : std::unordered_set<std::string> {};
        juce::StringArray kept;
        for (const auto& c : out)
        {
            const auto candidateName = candidatePluginName (format, c);
            if (filterSuite && ! suiteNames().contains (candidateName) && ! suiteNames().contains (format.getNameOfPluginFromIdentifier (c)))
                continue;
            if (isAu && candidateName.isNotEmpty() && vst3Names.count (candidateName.toLowerCase().toStdString()) > 0)
                continue;
            kept.add (c);
        }
        return kept;
    }

    // Rebuilds `all` (the made-in-code ones first, then the scanned ones) and the labels from the list. Two plugins of one name are both kept, a
    // VST3 over an Audio Unit of the same name, and a second copy of the same plugin (same name, maker and format) is shown once.
    void refresh()
    {
        all.clear();
        labels.clear();
        for (const auto& i : internals)
            all.add (i.description);
        const auto scanned = list.getTypes();
        const auto vst3Names = vst3NameSet (scanned);
        struct ScannedKey
        {
            std::string name, maker, format;
            bool operator== (const ScannedKey& o) const { return name == o.name && maker == o.maker && format == o.format; }
        };
        struct ScannedHash
        {
            size_t operator() (const ScannedKey& k) const
            {
                size_t h = std::hash<std::string>{} (k.name);
                h ^= std::hash<std::string>{} (k.maker) + 0x9e3779b9u + (h << 6) + (h >> 2);
                h ^= std::hash<std::string>{} (k.format) + 0x9e3779b9u + (h << 6) + (h >> 2);
                return h;
            }
        };
        std::unordered_set<ScannedKey, ScannedHash> seenScanned;
        seenScanned.reserve ((size_t) scanned.size());
        for (const auto& t : scanned)
        {
            if (suiteOnlyMode && ! suiteNames().contains (t.name))
                continue;
            if (t.pluginFormatName == "AudioUnit" && vst3Names.count (t.name.toLowerCase().toStdString()) > 0)
                continue;
            if (seenScanned.insert ({ t.name.toStdString(), t.manufacturerName.toStdString(), t.pluginFormatName.toStdString() }).second)
                all.add (t);
        }
        std::unordered_map<std::string, int> nameCounts;
        nameCounts.reserve ((size_t) all.size());
        for (const auto& d : all)
            ++nameCounts[d.name.toStdString()];
        for (const auto& d : all)
        {
            const int same = nameCounts[d.name.toStdString()];
            labels.add (same > 1 ? d.name + " (" + (d.manufacturerName.isNotEmpty() ? d.manufacturerName : d.pluginFormatName) + ")" : d.name);
        }
    }

    static std::unordered_set<std::string> vst3NameSet (const juce::Array<juce::PluginDescription>& types)
    {
        std::unordered_set<std::string> names;
        for (const auto& t : types)
            if (t.pluginFormatName == "VST3")
                names.insert (t.name.toLowerCase().toStdString());
        return names;
    }

    // The .vst3 bundles under `dir`, not looking inside a bundle or a build's own dependency folders.
    static void findBundles (const juce::File& dir, int depth, juce::Array<juce::File>& out)
    {
        if (depth == 0 && (isForbiddenPluginRoot (dir) || ! dir.isDirectory()))
            return;
        for (const auto& f : dir.findChildFiles (juce::File::findFilesAndDirectories, false))
        {
            if (f.hasFileExtension ("vst3"))
                out.add (f);
            else if (f.isDirectory() && ! f.isSymbolicLink() && depth < kMaxBundleDepth && ! shouldSkipBundleDir (f))
                findBundles (f, depth + 1, out);
        }
    }

    struct Internal { juce::PluginDescription description; Factory factory; };
    juce::AudioPluginFormatManager formats;
    juce::KnownPluginList list;
    bool suiteOnlyMode = false;
    juce::StringArray unlicensedNames;
    std::vector<library::Entry> libraryEntries;
    bool forgetBlacklistOnNextSave = false; // set by clearBlacklist: the next save writes the emptied blacklist instead of merging the file's
    std::vector<Internal> internals;
    juce::Array<juce::PluginDescription> all; // the made-in-code ones, then the scanned ones (see refresh)
    juce::StringArray labels;                 // parallel to all
};
}
