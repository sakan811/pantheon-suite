// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The scan, the settings file and the real plugins.

#include "../Support.h"
#include "../ServerSettingsTests.h"

void catalogChecks()
{
    std::printf ("[1] Catalog\n");
    Session s;
    test::addTestPlugins (s.catalog);
    juce::String err;
    test::check (s.catalog.resolve ("test gain", err) == "Test Gain", "a name in any case");
    test::check (s.catalog.resolve ("test g", err) == "Test Gain", "the start of a name");
    const auto ambiguous = s.catalog.resolve ("test", err);
    test::check (ambiguous.isEmpty() && err.contains ("could be"), "ambiguous: refused, both named (" + err + ")");
    test::check (s.catalog.resolve ("hermes", err).isEmpty() && err.contains ("No plugin"), "unknown: refused, the known ones listed");
    test::check (s.catalog.names().size() == 2, "names lists what is known");
}

void catalogCacheChecks()
{
    std::printf ("[1b] Catalog: the cache, the suite only, two plugins of one name\n");
    const auto dir = tempFolder().getChildFile ("catalog-cache");
    dir.deleteRecursively();
    dir.createDirectory();
    // what a scan leaves in the list: two plugins of one name from two makers, a VST3 and an AU of one name, the suite's own, and a blacklisted bundle
    juce::KnownPluginList scanned;
    scanned.addType (described ("Dup Plugin", "Acme", "VST3", "/x/Acme Dup.vst3"));
    scanned.addType (described ("Dup Plugin", "Beta", "VST3", "/x/Beta Dup.vst3"));
    scanned.addType (described ("Shared Name", "Acme", "VST3", "/x/Shared.vst3"));
    scanned.addType (described ("Shared Name", "Acme", "AudioUnit", "AudioUnit:Shared"));
    scanned.addType (described ("Hermes Level", "Pantheon", "VST3", "/x/Hermes Level.vst3"));
    scanned.addToBlacklist ("/x/Crashed.vst3");
    const auto first = dir.getChildFile ("plugins.xml");
    test::check (scanned.createXml()->writeTo (first), "a scan's list is written as the cache");

    Catalog a;
    test::check (a.loadCache (first), "the cache is read");
    test::check (a.names().size() == 4 && a.names().contains ("Dup Plugin (Acme)") && a.names().contains ("Dup Plugin (Beta)"), "two plugins of one name are both listed, each with its maker");
    int sharedCount = 0;
    bool sharedIsVst3 = true;
    for (const auto& d : a.descriptions())
        if (d.name == "Shared Name") { ++sharedCount; sharedIsVst3 = d.pluginFormatName == "VST3"; }
    test::check (sharedCount == 1 && sharedIsVst3, "a VST3 and an AU of one name: the VST3 is kept");
    juce::String err;
    test::check (a.resolve ("Dup Plugin", err).isEmpty() && err.contains ("Acme") && err.contains ("Beta"), "a name two plugins share is refused, both named (" + err + ")");
    test::check (a.resolve ("Dup Plugin (Beta)", err) == "Dup Plugin (Beta)", "and the one written with its maker is found");
    test::check (a.resolve ("hermes", err) == "Hermes Level", "the start of a name still finds a plugin");
    test::check (a.create ("Dup Plugin", 48000.0, 512, err) == nullptr && err.contains ("Acme"), "create refuses the shared name the same way");
    test::check (a.isSuite ("Hermes Level") && ! a.isSuite ("Dup Plugin (Acme)") && ! a.isSuite ("Shared Name"), "isSuite: the suite's own name, and not the others");
    test::check (a.suiteFound().size() == 1 && a.suiteFound()[0] == "Hermes Level", "suiteFound lists the suite's plugins that are here");
    test::check (a.blacklisted().contains ("/x/Crashed.vst3"), "a blacklisted bundle is reported");

    Catalog made;
    made.addInternal (test::GainPlugin::description ("Test Gain"), [] (double, int) -> std::unique_ptr<juce::AudioPluginInstance> { return nullptr; });
    made.addInternal (described ("Aegis Ceiling", "Pantheon", "Internal", "Aegis Ceiling"), [] (double, int) -> std::unique_ptr<juce::AudioPluginInstance> { return nullptr; });
    test::check (made.isSuite ("Aegis Ceiling") && ! made.isSuite ("Test Gain"), "isSuite holds for a made-in-code plugin with a suite name too");

    const auto second = dir.getChildFile ("saved.xml");
    test::check (a.saveCache (second), "the catalog is saved");
    Catalog b;
    test::check (b.loadCache (second) && b.names() == a.names() && b.blacklisted() == a.blacklisted() && b.descriptions().size() == a.descriptions().size(),
                 "and read back: the same plugins, makers and blacklist");

    b.setSuiteOnly (true);
    test::check (b.names().size() == 1 && b.names()[0] == "Hermes Level", "suite only: just the suite's own are listed");
    b.setSuiteOnly (false);
    test::check (b.names() == a.names(), "and all of them again when it is off");

    const auto junk = dir.getChildFile ("junk.xml");
    junk.replaceWithText ("not a catalog");
    Catalog c;
    test::check (! c.loadCache (junk) && ! c.loadCache (dir.getChildFile ("missing.xml")) && c.names().isEmpty(), "a file that is not a catalog, or is missing, is refused");

    Settings settings;
    settings.scanSuiteOnly = true;
    settings.pluginFolders.add ("/x");
    const auto settingsFile = dir.getChildFile ("settings.xml");
    settings.save (settingsFile);
    test::check (Settings::load (settingsFile).scanSuiteOnly && Settings::load (settingsFile).pluginFolders.size() == 1, "the suite-only flag is kept in the settings");
    test::check (! Settings::load (dir.getChildFile ("none.xml")).scanSuiteOnly, "and it is off by default");
    test::check (Settings::pluginCacheFile (settingsFile).getParentDirectory() == dir && Settings::scanPedalFile (settingsFile).getParentDirectory() == dir,
                 "the cache and the scan's pedal sit beside the settings");
}

void suiteNamesMatchPlugins()
{
    std::printf ("[2] The suite's names are the plugins' names\n");
    const juce::File root (PANTHEON_REPO_ROOT);
    int plugins = 0;
    bool allListed = true;
    juce::StringArray missing;
    for (auto& dir : root.getChildFile ("plugins").findChildFiles (juce::File::findDirectories, false))
    {
        const auto cmake = dir.getChildFile ("CMakeLists.txt").loadFileAsString();
        for (auto& line : juce::StringArray::fromLines (cmake))
        {
            const auto t = line.trim();
            if (t.startsWith ("set(") && t.contains ("_PLUGIN_NAME \""))
            {
                ++plugins;
                const auto name = t.fromFirstOccurrenceOf ("\"", false, false).upToFirstOccurrenceOf ("\"", false, false);
                if (! suiteNames().contains (name)) { allListed = false; missing.add (name); }
            }
        }
    }
    test::check (plugins == suiteNames().size(), test::fmt ("%d plugin folders, %d names in suiteNames()", plugins, suiteNames().size()));
    test::check (allListed, "every plugin's product name is in suiteNames() " + missing.joinIntoString (", "));
}

void recordSettingsChecks()
{
    std::printf ("[34] Arm and inputs in the project (version 2; an old project loads with the defaults); the audio device and extra latency in settings, and an old settings file\n");
    const auto dir = tempFolder().getChildFile ("set");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto wav = makeWav ("set/s.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    juce::String err;
    Session s;
    s.addTrack (wav, "Vox", err);
    s.addEmptyTrack ("Gtr");
    test::check (s.setTrackArm (1, true, err) && s.setTrackInput (1, 3, -1, err), "a track is armed, on input 3 in mono");
    test::check (! s.setTrackInput (0, -2, 0, err) && err.isNotEmpty() && s.tracks[0]->inputLeft == 0, "a bad input is refused and changes nothing");
    const auto project = dir.getChildFile ("p.olympus");
    test::check (s.save (project, err), "the project is saved");

    Session t;
    test::check (t.load (project, err) && ! t.tracks[0]->armed && t.tracks[1]->armed && t.tracks[1]->inputLeft == 3 && t.tracks[1]->inputRight == -1
                     && t.tracks[0]->inputRight == 1,
                 "they come back, and a track that had none keeps the defaults");
    const auto d = t.describe();
    test::check ((bool) d["tracks"][1]["armed"] && (int) d["tracks"][1]["input_left"] == 3 && (int) d["tracks"][1]["input_right"] == -1, "describe() reports them");

    dir.getChildFile ("old.olympus").replaceWithText ("<OlympusProject version=\"2\" sampleRate=\"48000\"><Track name=\"Old\"/></OlympusProject>");
    Session o;
    test::check (o.load (dir.getChildFile ("old.olympus"), err) && o.tracks.size() == 1 && ! o.tracks[0]->armed && o.tracks[0]->inputLeft == 0 && o.tracks[0]->inputRight == 1,
                 "a project without the attributes loads with the defaults");

    const auto settings = dir.getChildFile ("settings.xml");
    Settings st;
    st.lastProject = "x.olympus";
    st.extraLatencySamples = 128;
    juce::XmlElement device ("DEVICESETUP");
    device.setAttribute ("deviceType", "CoreAudio");
    device.setAttribute ("audioOutputDeviceName", "Built-in");
    st.audioDeviceState = device.toString();
    st.save (settings);
    const auto back = Settings::load (settings);
    const auto parsed = juce::parseXML (back.audioDeviceState);
    test::check (back.extraLatencySamples == 128 && back.lastProject == "x.olympus" && parsed != nullptr && parsed->isEquivalentTo (&device, true),
                 "the audio device state and the extra latency come back");

    dir.getChildFile ("old-settings.xml").replaceWithText ("<OlympusSettings lastProject=\"y.olympus\" scanSuiteOnly=\"1\"/>");
    const auto old = Settings::load (dir.getChildFile ("old-settings.xml"));
    test::check (old.lastProject == "y.olympus" && old.scanSuiteOnly && old.extraLatencySamples == 0 && old.audioDeviceState.isEmpty(),
                 "a settings file without the new fields loads with the defaults");

    Settings ranged;
    ranged.exportRange = "markers";
    ranged.save (settings);
    test::check (Settings::load (settings).exportRange == "markers" && Settings::load (dir.getChildFile ("old-settings.xml")).exportRange == "whole",
                 "the export range comes back as saved, and a file without it is the whole mix");
    dir.getChildFile ("range-bad.xml").replaceWithText ("<OlympusSettings exportRange=\"nonsense\"/>");
    test::check (Settings::load (dir.getChildFile ("range-bad.xml")).exportRange == "whole", "an unknown export range loads as the whole mix");
}

void realPlugins()
{
    const auto dir = juce::SystemStats::getEnvironmentVariable ("OLYMPUS_PLUGIN_DIR", {});
    if (dir.isEmpty())
    {
        std::printf ("[9] Built plugins: skipped (set OLYMPUS_PLUGIN_DIR)\n");
        return;
    }
    std::printf ("[9] Built plugins in %s\n", dir.toRawUTF8());
    Session s;
    ScanOptions options;
    options.includeSystem = false;
    options.deadMansPedal = tempFolder().getChildFile ("real-scan.pedal");
    s.catalog.scan (juce::FileSearchPath (dir), options);
    const auto names = s.catalog.names();
    std::printf ("    found: %s\n", names.joinIntoString (", ").toRawUTF8());
    test::check (names.size() > 0, "the suite's plugins are found in the folder");
    if (names.isEmpty()) return;
    juce::String err;
    s.addTrack (makeWav ("real.wav", 48000.0, 2, 48000, 0.3f, 300.0), "Real", err);
    test::check (s.setChain (0, { names[0] }, err), "a built plugin goes on a track: " + err);
    RenderOptions o;
    o.folder = tempFolder().getChildFile ("real-stems");
    RenderResult r;
    test::check (s.renderStems (o, r, err) && r.stems.size() == 1 && r.stems[0].peakDb > -90.0, "and renders a stem that is not silent: " + err);
    const auto xml = s.toXml (tempFolder().getChildFile ("real.olympus"));
    test::check (xml->getChildByName ("Track")->getChildByName ("Slot")->getStringAttribute ("state").isNotEmpty(), "its state is written to the project");
}

// [39] Settings: written through a temporary file (no half-written settings.xml left); a file that is not settings is kept once as .bad.
void settingsFileChecks()
{
    std::printf ("[39] Settings: the file is written whole, and a damaged settings file is kept once as settings.xml.bad\n");
    const auto dir = tempFolder().getChildFile ("settings-safe");
    dir.deleteRecursively();
    const auto file = dir.getChildFile ("settings.xml");
    Settings good;
    good.lastProject = "/tmp/song.olympus";
    good.extraLatencySamples = 128;
    good.unlicensedPlugins.add ("Pro-R 2");
    good.save (file);
    const auto back = Settings::load (file);
    test::check (back.lastProject == "/tmp/song.olympus" && back.extraLatencySamples == 128, "the settings are written and read back");
    {
        Catalog cat;
        cat.setUnlicensed (back.unlicensedPlugins);
        test::check (cat.isUnlicensed ("pro-r 2") && ! cat.isUnlicensed ("Pro-R"), "an unlicensed plugin is told apart from its older sibling");
    }
    test::check (dir.getNumberOfChildFiles (juce::File::findFiles, "*") == 1, "and no temporary file is left beside them");

    file.replaceWithText ("this is not XML <<");
    const auto broken = Settings::load (file);
    const auto bad = dir.getChildFile ("settings.xml.bad");
    test::check (broken.lastProject.isEmpty() && bad.existsAsFile() && bad.loadFileAsString() == "this is not XML <<", "a damaged file is read as no settings, and kept as settings.xml.bad");
    file.replaceWithText ("second damage");
    (void) Settings::load (file);
    test::check (bad.loadFileAsString() == "this is not XML <<", "a second damaged file does not replace the first copy");
}

// [50] R1.1, R1.3, R1.4: suite-only candidate filtering, folder walk depth/TCC/hidden/bundle guards, pre-load VST3/AU deduplication, and incremental cache persistence.
void catalogSafetyAndScanChecks()
{
    std::printf ("[50] Catalog safety and scan checks (R1.1, R1.3, R1.4)\n");
    const auto dir = tempFolder().getChildFile ("catalog-r1");
    dir.deleteRecursively();
    dir.createDirectory();

    // 1. Settings::scanSuiteOnly defaults to false
    Settings defaultSettings;
    test::check (! defaultSettings.scanSuiteOnly, "Settings::scanSuiteOnly defaults to false");

    // 2. VST3 candidate filtering with onlySuite = true and setSuiteOnly(true)
    const auto vstDir = dir.getChildFile ("vst-root");
    const auto hermesBundle = vstDir.getChildFile ("Hermes Level.vst3");
    const auto thirdPartyBundle = vstDir.getChildFile ("ThirdParty Synth.vst3");
    hermesBundle.createDirectory();
    thirdPartyBundle.createDirectory();

    Catalog cat;
    const juce::FileSearchPath extra (vstDir.getFullPathName());
    const auto allCandidates = cat.candidatesForFormat ("VST3", extra, false, false);
    test::check (allCandidates.size() == 2
                     && allCandidates.contains (hermesBundle.getFullPathName())
                     && allCandidates.contains (thirdPartyBundle.getFullPathName()),
                 "candidatesForFormat with onlySuite=false returns both suite and third-party VST3 bundles");

    const auto suiteCandidates = cat.candidatesForFormat ("VST3", extra, false, true);
    test::check (suiteCandidates.size() == 1 && suiteCandidates[0] == hermesBundle.getFullPathName(),
                 "candidatesForFormat with onlySuite=true keeps Hermes Level.vst3 and skips ThirdParty Synth.vst3 before loading");

    cat.setSuiteOnly (true);
    const auto modeSuiteCandidates = cat.candidatesForFormat ("VST3", extra, false, false);
    test::check (modeSuiteCandidates.size() == 1 && modeSuiteCandidates[0] == hermesBundle.getFullPathName(),
                 "Catalog::setSuiteOnly(true) also filters VST3 candidates by plugin name before loading");
    cat.setSuiteOnly (false);

    // 3. findBundlesIn depth limit (kMaxBundleDepth == 5), forbidden roots, and skipped subdirectories
    test::check (Catalog::kMaxBundleDepth == 5, "Catalog::kMaxBundleDepth is 5");
    const auto walkRoot = dir.getChildFile ("walk");
    walkRoot.createDirectory();

    // Depth 5 from walkRoot: d1/d2/d3/d4/d5/Depth5.vst3 (depth 0=walkRoot, 1=d1, 2=d2, 3=d3, 4=d4, 5=d5 -> found inside d5!)
    const auto d5Dir = walkRoot.getChildFile ("d1/d2/d3/d4/d5");
    d5Dir.createDirectory();
    const auto depth5Bundle = d5Dir.getChildFile ("Depth5.vst3");
    depth5Bundle.createDirectory();

    // Depth 6 from walkRoot: d1/d2/d3/d4/d5/d6/Depth6.vst3 (should NOT be reached)
    const auto d6Dir = d5Dir.getChildFile ("d6");
    d6Dir.createDirectory();
    const auto depth6Bundle = d6Dir.getChildFile ("Depth6.vst3");
    depth6Bundle.createDirectory();

    // Skipped subdirectories inside walkRoot, each holding a .vst3 bundle that must NOT be found
    const char* const skippedDirs[] = {
        ".git", ".Trash", "_deps", "CMakeFiles", "node_modules",
        "SomeApp.app", "Other.component", "Foo.framework"
    };
    for (const char* sub : skippedDirs)
        walkRoot.getChildFile (sub).getChildFile ("HiddenInside.vst3").createDirectory();

    // A TCC-named folder away from home is an ordinary folder: its bundle IS found (the name rule guards home and home/Library only)
    const auto musicBundle = walkRoot.getChildFile ("Music").getChildFile ("LegitMusic.vst3");
    musicBundle.createDirectory();

    const auto foundBundles = Catalog::findBundlesIn (walkRoot);
    test::check (foundBundles.size() == 2 && foundBundles.contains (depth5Bundle) && foundBundles.contains (musicBundle),
                 "findBundlesIn finds the depth-5 bundle and one in an ordinary 'Music' folder, skipping depth 6, hidden dirs, build dirs and non-VST3 bundles");

    // Forbidden roots at depth 0 return empty immediately
    const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    for (const auto& forbidden : { juce::File(),
                                   juce::File ("/"),
                                   juce::File ("/Volumes"),
                                   juce::File ("/Users"),
                                   juce::File ("/System"),
                                   juce::File ("/Library"),
                                   juce::File ("/Applications"),
                                   home,
                                   home.getChildFile ("Library"),
                                   home.getChildFile ("Applications"),
                                   juce::File::getSpecialLocation (juce::File::userDesktopDirectory),
                                   juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                   home.getChildFile ("Downloads"),
                                   juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                   juce::File::getSpecialLocation (juce::File::userPicturesDirectory),
                                   juce::File::getSpecialLocation (juce::File::userMoviesDirectory),
                                   home.getChildFile ("Library").getChildFile ("Containers"),
                                   home.getChildFile ("Library").getChildFile ("Application Support"),
                                   home.getChildFile ("Library").getChildFile ("Caches"),
                                   home.getChildFile ("Library").getChildFile ("Group Containers") })
    {
        test::check (Catalog::isForbiddenPluginRoot (forbidden) && Catalog::findBundlesIn (forbidden).isEmpty(),
                     "findBundlesIn refuses forbidden root: " + (forbidden == juce::File() ? juce::String ("<empty>") : forbidden.getFullPathName()));
    }
    test::check (! Catalog::isForbiddenPluginRoot (walkRoot.getChildFile ("Music"))
                     && ! Catalog::isForbiddenPluginRoot (juce::File ("/Volumes/Music/Plug-Ins")),
                 "a folder named Music away from home is not a forbidden plugin root");

    // 3b. The shared plugins.xml: a save keeps the blacklist another process wrote, and "forget" clears it for real
    {
        const auto cacheFile = dir.getChildFile ("shared-plugins.xml");
        cacheFile.replaceWithText ("<KNOWNPLUGINS><BLACKLISTED id=\"/fake/crasher.vst3\"/></KNOWNPLUGINS>");
        Catalog stale; // a process whose list was loaded before the crash: it holds no blacklist of its own
        test::check (stale.blacklisted().isEmpty(), "the stale catalog starts with no blacklist");
        test::check (stale.saveCache (cacheFile), "the stale catalog saves");
        Catalog reader;
        test::check (reader.loadCache (cacheFile) && reader.blacklisted().contains ("/fake/crasher.vst3"),
                     "a save merges the blacklist the file already holds: the crash guard survives a stale writer");
        stale.clearBlacklist();
        test::check (stale.saveCache (cacheFile), "forget-blacklisted saves");
        Catalog reader2;
        test::check (reader2.loadCache (cacheFile) && reader2.blacklisted().isEmpty(),
                     "forget blacklisted plugins is not undone by the merge on the next save");
    }

    // 4. Pre-load VST3/AU deduplication
    {
        struct FakeAuFormat : juce::AudioPluginFormat
        {
            juce::String getName() const override { return "AudioUnit"; }
            void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
            bool fileMightContainThisPluginType (const juce::String&) override { return true; }
            juce::String getNameOfPluginFromIdentifier (const juce::String& id) override { return id.fromFirstOccurrenceOf (":", false, false); }
            bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
            bool doesPluginStillExist (const juce::PluginDescription&) override { return true; }
            bool canScanForPlugins() const override { return true; }
            bool isTrivialToScan() const override { return true; }
            juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override
            {
                return { "AudioUnit:Hermes Level", "AudioUnit:Unique AU" };
            }
            juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
            void createPluginInstance (const juce::PluginDescription&, double, int, PluginCreationCallback) override {}
            bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
        } fakeAu;

        test::check (Catalog::candidatePluginName (fakeAu, "AudioUnit:Hermes Level") == "Hermes Level",
                     "candidatePluginName extracts AU plugin name via format.getNameOfPluginFromIdentifier");
        test::check (Catalog::candidatePluginName (fakeAu, "AudioUnit:Acme: Hermes Level") == "Hermes Level",
                     "candidatePluginName strips Manufacturer: prefix from AU plugin name");

        juce::KnownPluginList preloaded;
        preloaded.addType (described ("Hermes Level", "Pantheon", "VST3", hermesBundle.getFullPathName()));
        const auto cacheWithVst3 = dir.getChildFile ("with-vst3.xml");
        test::check (preloaded.createXml()->writeTo (cacheWithVst3), "wrote cache with VST3 plugin");

        Catalog dedupCat;
        test::check (dedupCat.loadCache (cacheWithVst3) && dedupCat.names().contains ("Hermes Level"),
                     "loaded VST3 Hermes Level into Catalog");
#if JUCE_PLUGINHOST_AU && JUCE_MAC
        // Also seed any system AU into VST3 list or test with a real system AU if present, or verify via candidatesForFormat:
        const auto allAus = Catalog().candidatesForFormat ("AudioUnit", {}, true, false);
        if (! allAus.isEmpty())
        {
            juce::AudioUnitPluginFormat realAuFmt;
            const auto firstAuId = allAus[0];
            const auto firstAuName = Catalog::candidatePluginName (realAuFmt, firstAuId);
            if (firstAuName.isNotEmpty())
            {
                juce::KnownPluginList withMatchingVst3;
                withMatchingVst3.addType (described (firstAuName, "Pantheon", "VST3", "/x/" + firstAuName + ".vst3"));
                const auto matchXml = dir.getChildFile ("match-au.xml");
                withMatchingVst3.createXml()->writeTo (matchXml);
                Catalog auDedupCat;
                auDedupCat.loadCache (matchXml);
                const auto filteredAus = auDedupCat.candidatesForFormat ("AudioUnit", {}, true, false);
                test::check (! filteredAus.contains (firstAuId),
                             "pre-load VST3/AU deduplication skips AudioUnit candidate when a VST3 of the same name is already in list");
            }
        }
#endif
    }

    // 5. Incremental plugins.xml persistence even when 0 plugins are found
    {
        const auto emptyDir = dir.getChildFile ("empty-plugins");
        emptyDir.createDirectory();
        const auto cacheFile = dir.getChildFile ("incremental/plugins.xml");
        test::check (! cacheFile.existsAsFile(), "cacheFile does not exist before scan");

        Catalog emptyScanCat;
        ScanOptions opts;
        opts.includeSystem = false;
        opts.suiteOnly = true;
        opts.cacheFile = cacheFile;
        opts.deadMansPedal = dir.getChildFile ("incremental/scan.pedal");
        emptyScanCat.scan (juce::FileSearchPath (emptyDir.getFullPathName()), opts);

        test::check (cacheFile.existsAsFile(), "Catalog::scan writes options.cacheFile even when 0 plugins are found");
        Catalog reloaded;
        test::check (reloaded.loadCache (cacheFile) && reloaded.names().isEmpty(),
                     "loadCache returns true on a valid 0-plugin <KNOWNPLUGINS> plugins.xml");

        // 6. Scanning with options.suiteOnly = true preserves cached third-party plugins in Catalog (when suiteOnlyMode is false)
        juce::KnownPluginList withThirdParty;
        withThirdParty.addType (described ("ThirdParty Synth", "Acme", "VST3", thirdPartyBundle.getFullPathName()));
        const auto tpCacheFile = dir.getChildFile ("preserve-tp/plugins.xml");
        tpCacheFile.getParentDirectory().createDirectory();
        test::check (withThirdParty.createXml()->writeTo (tpCacheFile), "wrote cache containing third-party plugin");

        Catalog preserveCat;
        test::check (preserveCat.loadCache (tpCacheFile) && preserveCat.names().contains ("ThirdParty Synth"),
                     "loaded cached third-party plugin into Catalog");
        ScanOptions suiteScanOpts;
        suiteScanOpts.includeSystem = false;
        suiteScanOpts.suiteOnly = true;
        suiteScanOpts.cacheFile = tpCacheFile;
        suiteScanOpts.deadMansPedal = dir.getChildFile ("preserve-tp/scan.pedal");
        preserveCat.scan (juce::FileSearchPath (emptyDir.getFullPathName()), suiteScanOpts);
        test::check (! preserveCat.suiteOnly() && preserveCat.names().contains ("ThirdParty Synth"),
                     "Catalog::scan with options.suiteOnly=true preserves cached third-party plugin when suiteOnlyMode is false");
    }

    dir.deleteRecursively();
}

// [77] Pumped creation (PumpedTask.h, Catalog::createAsync): a slow job on a worker keeps the message loop running, a job's exception comes
// back as itself, and the async creation gives the same instance and the same reason as the synchronous one.
void pumpedCreateChecks()
{
    std::printf ("[77] Pumped creation: a job of 300 ms or more on a worker keeps a 10 ms timer running and finishes before the return; its exception is rethrown; Catalog::createAsync and create give the same instance and the same reason\n");
    struct Ticker : juce::Timer
    {
        std::atomic<int> ticks { 0 };
        void timerCallback() override { ++ticks; }
    } ticker;
    ticker.startTimer (10);
    std::atomic<bool> finished { false };
    const auto began = std::chrono::steady_clock::now();
    // The job goes on until the timer has fired ten times: a system that saves power fires it less often, and a loop that stands still never
    // does, which the deadline ends.
    olympus::runPumped ([&finished, &ticker, began]
    {
        std::this_thread::sleep_for (std::chrono::milliseconds (300));
        while (ticker.ticks.load() < 10 && std::chrono::steady_clock::now() - began < std::chrono::seconds (10))
            std::this_thread::sleep_for (std::chrono::milliseconds (5));
        finished = true;
    });
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::steady_clock::now() - began).count();
    ticker.stopTimer();
    test::check (finished.load() && elapsed >= 300, test::fmt ("runPumped returns after its job (%lld ms, at least 300)", (long long) elapsed));
    test::check (ticker.ticks.load() >= 10, test::fmt ("the message loop ran its 10 ms timer %d times during the job (at least 10)", ticker.ticks.load()));

    bool rethrown = false;
    try
    {
        olympus::runPumped ([] { throw std::runtime_error ("boom"); });
    }
    catch (const std::runtime_error& e)
    {
        rethrown = std::string (e.what()) == "boom";
    }
    test::check (rethrown, "runPumped rethrows the job's exception on the message thread");

    bool answered = false;
    olympus::awaitPumped ([&answered] (std::function<void()> done)
    {
        juce::MessageManager::callAsync ([&answered, done] { answered = true; done(); });
    });
    test::check (answered, "awaitPumped returns once the callback posted to the message loop has called done");

    Session s;
    s.catalog.addInternal (test::GainPlugin::description ("Async Gain"), [] (double, int) -> std::unique_ptr<juce::AudioPluginInstance>
    {
        return std::make_unique<test::GainPlugin> ("Async Gain", 0);
    });
    juce::String syncError, asyncError;
    auto syncInstance = s.catalog.create ("Async Gain", 48000.0, 512, syncError);
    std::unique_ptr<juce::AudioPluginInstance> asyncInstance;
    olympus::awaitPumped ([&s, &asyncInstance, &asyncError] (std::function<void()> done)
    {
        s.catalog.createAsync ("Async Gain", 48000.0, 512, [&asyncInstance, &asyncError, done] (std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& e)
        {
            asyncInstance = std::move (p);
            asyncError = e;
            done();
        });
    });
    test::check (syncInstance != nullptr && asyncInstance != nullptr && syncInstance->getName() == asyncInstance->getName()
                     && syncInstance->getTotalNumInputChannels() == asyncInstance->getTotalNumInputChannels()
                     && syncError.isEmpty() && asyncError.isEmpty(),
                 "createAsync makes the same instance as create for an internal plugin, with no reason");
    test::check (! s.catalog.needsMessageLoop ("Async Gain"), "an internal plugin does not need the message loop running while it is made");

    juce::String missingSync, missingAsync;
    (void) s.catalog.create ("No Such Plugin", 48000.0, 512, missingSync);
    std::unique_ptr<juce::AudioPluginInstance> none;
    olympus::awaitPumped ([&s, &none, &missingAsync] (std::function<void()> done)
    {
        s.catalog.createAsync ("No Such Plugin", 48000.0, 512, [&none, &missingAsync, done] (std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& e)
        {
            none = std::move (p);
            missingAsync = e;
            done();
        });
    });
    test::check (none == nullptr && ! missingAsync.isEmpty() && missingAsync == missingSync,
                 "createAsync refuses a plugin that is not installed with the same reason as create");
}

// Part of [9]: OLYMPUS_PRESET_IDS names parameters of the built plugin as its own code calls them ("mix,feedback").
void builtPresets()
{
    const auto dir = juce::SystemStats::getEnvironmentVariable ("OLYMPUS_PLUGIN_DIR", {});
    const auto ids = juce::StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable ("OLYMPUS_PRESET_IDS", {}), ",", {});
    if (dir.isEmpty() || ids.isEmpty()) return;
    Session s;
    ScanOptions options;
    options.includeSystem = false;
    options.deadMansPedal = tempFolder().getChildFile ("preset-scan.pedal");
    s.catalog.scan (juce::FileSearchPath (dir), options);
    s.addEmptyTrack ("Real");
    juce::String err;
    const auto names = s.catalog.names();
    if (! names.isEmpty() && s.setChain (0, { names[0] }, err)) builtPluginPresetChecks (s, ids);
    else test::check (false, "a built plugin for the preset check: " + err);
}
