// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "SoundLibraryTests.h"

// [138] What can be seen of a plugin's sounds on this machine (SoundDetect.h, detect_library): a plugin that goes back to another sound when it is asked for one the user
// has no licence for, sample libraries registered in files, and that nothing found is kept or put over the user's word.
namespace sounddetecttests
{
// An instrument whose state names its sound, and which only takes the sounds in `owned`.
class LockedPlugin : public test::GainPlugin
{
public:
    explicit LockedPlugin (bool takesAnything = false) : test::GainPlugin ("Locked Rack", 0), anything (takesAnything) {}
    void getStateInformation (juce::MemoryBlock& m) override
    {
        juce::ValueTree t ("State");
        t.setProperty ("OtherSound", "Decoy", nullptr);
        t.setProperty ("Sound", sound, nullptr);
        t.setProperty ("After", 7, nullptr);
        m.reset();
        juce::MemoryOutputStream o (m, false);
        t.writeToStream (o);
    }
    void setStateInformation (const void* data, int size) override
    {
        const auto t = juce::ValueTree::readFromData (data, (size_t) size);
        const auto wanted = t["Sound"].toString();
        if (++states == anythingFrom) anything = true;
        if (late.contains (wanted)) return; // still loading: it plays the one before
        intact = intact && (int) t["After"] == 7 && t["OtherSound"].toString() == "Decoy";
        sound = anything || owned.contains (wanted) ? wanted : owned[0];
    }
    bool anything, intact = true;
    int states = 0, anythingFrom = 0; // anythingFrom: the state from which it takes any name (0: never)
    juce::StringArray late;
    juce::StringArray owned { "Jazz", "Rock Five" };
    juce::String sound { "Jazz" };
};

inline olympus::detect::Way way()
{
    olympus::detect::Way w;
    w.plugin = "Locked Rack";
    w.property = "Sound";
    w.sounds = { "Jazz", "Rock Five", "Upright", "Fretless" };
    return w;
}

inline void states()
{
    namespace d = olympus::detect;
    LockedPlugin p;
    auto f = d::askPlugin (p, way(), [] {});
    test::check (f.problem.isEmpty() && f.have == juce::StringArray ("Jazz", "Rock Five") && f.missing == juce::StringArray ("Upright", "Fretless") && f.caution.isEmpty(), "each sound is had or refused as the plugin says");
    test::check (p.intact, "and the rest of its state reaches it unchanged");
    LockedPlugin any (true);
    f = d::askPlugin (any, way(), [] {});
    test::check (f.problem.contains ("does not exist") && f.have.isEmpty() && f.missing.isEmpty(), "a plugin that keeps a made-up name proves nothing, and nothing is said");
    test::GainPlugin plain;
    f = d::askPlugin (plain, way(), [] {});
    test::check (f.problem.isNotEmpty() && f.have.isEmpty() && f.missing.isEmpty(), "nor does one whose state names no sound");
    LockedPlugin one;
    one.owned = { "Jazz" };
    test::check (d::askPlugin (one, way(), [] {}).caution.isNotEmpty(), "when only the sound it goes back to is taken, that is said to be weak");

    LockedPlugin turned;
    turned.anythingFrom = 6; // the made-up name, the four sounds, then anything
    f = d::askPlugin (turned, way(), [] {});
    test::check (f.problem.contains ("does not exist") && f.have.isEmpty() && f.missing.isEmpty(), "nor does one that begins to keep any name while it is asked");
    LockedPlugin slow;
    slow.owned = { "Jazz", "Rock Five", "Upright" };
    slow.late = { "Upright" };
    f = d::askPlugin (slow, way(), [] {});
    test::check (f.missing == juce::StringArray ("Fretless") && f.unsure == juce::StringArray ("Upright") && f.have == juce::StringArray ("Jazz", "Rock Five"), "a sound the plugin gives no answer for is unsure, not missing");

    // the layout of a hosted plugin: XML around a chunk whose header counts its bytes
    juce::MemoryBlock tree;
    p.getStateInformation (tree);
    juce::MemoryBlock chunk (176, true);
    auto* c = static_cast<char*> (chunk.getData());
    std::memcpy (c, "VstW", 4); std::memcpy (c + 16, "CcnK", 4); std::memcpy (c + 24, "FBCh", 4);
    const auto put = [] (char* at, size_t v) { const auto big = juce::ByteOrder::swapIfLittleEndian ((juce::uint32) v); std::memcpy (at, &big, 4); };
    put (c + 20, tree.getSize() + 152); put (c + 172, tree.getSize());
    chunk.append (tree.getData(), tree.getSize());
    juce::XmlElement xml ("VST3PluginState");
    xml.createNewChildElement ("IComponent")->addTextElement (chunk.toBase64Encoding());
    juce::MemoryBlock state, inner;
    juce::AudioProcessor::copyXmlToBinary (xml, state);
    const auto changed = d::withTextInState (state, "Sound", "A Longer Name");
    const auto back = juce::AudioProcessor::getXmlFromBinary (changed.getData(), (int) changed.getSize());
    const bool read = back != nullptr && inner.fromBase64Encoding (back->getChildByName ("IComponent")->getAllSubText());
    const auto count = [&inner] (size_t at) { return (size_t) juce::ByteOrder::bigEndianInt (static_cast<const char*> (inner.getData()) + at); };
    test::check (read && d::textInState (changed, "Sound") == "A Longer Name" && count (172) == inner.getSize() - 176 && count (20) == inner.getSize() - 24, "a wrapped state is changed inside, and the sizes in its header follow");
    test::check (d::withTextInState (state, "Nothing", "A").isEmpty() && d::textInState ({}, "Sound").isEmpty() && d::textInState (juce::MemoryBlock ("Sound\0\1\xff\5x", 10), "Sound").isEmpty(), "a state without the value, an empty one and one cut short give nothing");
    test::check (d::folderPath ("Disk:Music:A/B:") == "/Volumes/Disk/Music/A:B/" && d::folderPath ("/Users/x") == "/Users/x", "a folder in the installer's way of writing is a path");
}

// A folder of registrations: one library in place, one whose folder is away, a program, and a damaged file.
inline olympus::detect::Way registrations()
{
    const auto dir = tempFolder().getChildFile ("sound-detect-files");
    dir.deleteRecursively();
    dir.getChildFile ("Grand").createDirectory();
    const auto registration = [&dir] (const char* name, const juce::String& folder, bool library)
    {
        dir.getChildFile (juce::String ("com.test.") + name + ".plist").replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict><key>ContentDir</key><string>" + folder + "</string>"
                                                                                         + (library ? "<key>Mark</key><string>secret-value</string>" : "") + "</dict></plist>");
    };
    registration ("Grand", dir.getChildFile ("Grand").getFullPathName(), true);
    registration ("Away", "/no/such/folder", true);
    registration ("Program", dir.getFullPathName(), false);
    dir.getChildFile ("com.test.Damaged.plist").replaceWithText ("not a list");
    olympus::detect::Way w;
    w.plugin = "Locked Rack";
    w.folder = dir;
    w.prefix = "com.test.";
    w.marks = { "Mark" };
    return w;
}

inline void files()
{
    auto w = registrations();
    const auto f = olympus::detect::readRegistrations (w);
   #if JUCE_MAC
    test::check (f.problem.isEmpty() && f.have == juce::StringArray ("Grand") && f.notOnDisk == juce::StringArray ("Away") && f.missing.isEmpty() && f.caution.isNotEmpty(), "registered libraries are found, one without its folder is told apart, and none is called missing");
    w.prefix = "com.nothing.";
    test::check (olympus::detect::readRegistrations (w).problem.isNotEmpty(), "no registration says nothing");
   #else
    test::check (f.problem.contains ("macOS") && f.have.isEmpty(), "registrations are read on macOS only, and that is said");
   #endif
}

inline void server()
{
    const auto dir = tempFolder().getChildFile ("sound-detect");
    dir.deleteRecursively();
    const auto file = dir.getChildFile ("settings.xml");
    olympus::Settings().save (file);
    olympus::Session s;
    test::addTestPlugins (s.catalog);
    auto d = test::GainPlugin::description ("Locked Rack");
    d.isInstrument = true;
    s.catalog.addInternal (d, [] (double, int) -> std::unique_ptr<juce::AudioPluginInstance> { return std::make_unique<LockedPlugin>(); });
    olympus::Editor ed (s);
    olympus::McpServer server (s, ed);
    server.setSettingsFile (file);
    server.setDetectWays ({ way() });
    ed.addEmptyTrack ("Bass");
    const auto call = [&] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto json = [&] (const char* tool, const juce::String& args) { return toolJson (call (tool, args)); };
    const auto everything = [&] { return file.loadFileAsString() + s.toXml (juce::File())->toString() + json ("get_journal", "{}")["total"].toString(); };

    auto r = json ("list_library", "{}");
    test::check (r["detectable"].size() == 1 && r["detectable"][0].toString() == "Locked Rack", "list_library names the plugins that can be looked into");
    test::check (json ("list_library", "{\"plugin\":\"Locked\",\"sounds\":[\"Jazz\"]}")["sounds"][0]["then"].toString().contains ("detect_library"), "and points there for an unknown sound");
    const auto before = everything();
    r = json ("detect_library", "{\"plugin\":\"locked\"}");
    test::check (r["source"].toString() == "detected" && r["have"].size() == 2 && r["missing"].size() == 2 && r["user_has_not_said"].size() == 4 && r["differs_from_user"].size() == 0 && ! (bool) r["kept"], "detect_library answers with what it found, marked as found");
    test::check (everything() == before && json ("list_library", "{\"plugin\":\"Locked\"}")["have"].size() == 0, "and keeps nothing: settings, project and journal are as they were");
    call ("set_library", "{\"plugin\":\"Locked Rack\",\"have\":[\"Jazz\",\"Upright\"],\"missing\":[\"Fretless\"]}");
    r = json ("detect_library", "{\"plugin\":\"Locked Rack\"}");
    test::check (r["differs_from_user"].size() == 1 && r["differs_from_user"][0]["sound"].toString() == "Upright" && r["differs_from_user"][0]["user_said"].toString() == "have" && r["user_has_not_said"].size() == 1
                     && json ("list_library", "{\"plugin\":\"Locked Rack\",\"sounds\":[\"Upright\"]}")["sounds"][0]["owned"].toString() == "have", "where it differs from the user's word it says so, and the word stands");
    call ("set_library", "{\"plugin\":\"Locked Rack\",\"clear\":true,\"have\":[\"Jazz\",\"Rock Five\"],\"complete\":true}");
    test::check (json ("detect_library", "{\"plugin\":\"Locked Rack\"}")["then"].toString().contains ("agrees"), "and says when they agree");

    const auto refuses = [&] (const char* args, const char* why) { const auto was = everything(); const auto a = call ("detect_library", args); test::check ((bool) a["isError"] && toolText (a).contains (why) && everything() == was, juce::String (args).toStdString() + " is refused: " + toolText (a).toStdString()); };
    refuses ("{\"plugin\":\"Test Gain\"}", "Locked Rack");
    refuses ("{\"plugin\":\"Loked Rack\"}", "Locked Rack");
    refuses ("{}", "plugin");
    refuses ("{\"plugin\":\"Locked Rack\",\"keep\":true}", "keep");
    // what registered libraries answer: one whose folder is away is told, never called missing, and no agreement is claimed for it
    server.setDetectWays ({ registrations() });
   #if JUCE_MAC
    call ("set_library", "{\"plugin\":\"Locked Rack\",\"clear\":true,\"have\":[\"Grand\"]}");
    const auto answer = toolText (call ("detect_library", "{\"plugin\":\"Locked Rack\"}"));
    r = json ("detect_library", "{\"plugin\":\"Locked Rack\"}");
    test::check (r["folder_not_found"].size() == 1 && r["folder_not_found"][0].toString() == "Away" && r["missing"].size() == 0 && r["user_has_not_said"].size() == 1 && r["user_has_not_said"][0].toString() == "Away" && ! r["then"].toString().contains ("agrees"),
                 "a library whose folder is away is one the user has not spoken of, not an agreement");
    test::check (answer.contains ("Grand") && ! answer.contains ("secret-value") && r["caution"].toString().contains ("licence"), "the answer holds no value of a registration's marks, and says what it does not prove");
    call ("set_library", "{\"plugin\":\"Locked Rack\",\"have\":[\"Away\"]}");
    test::check (json ("detect_library", "{\"plugin\":\"Locked Rack\"}")["then"].toString().contains ("folder_not_found"), "and once they have, the agreement still names the folder that is not there");
   #else
    refuses ("{\"plugin\":\"Locked Rack\"}", "macOS");
   #endif
    auto wrong = way();
    wrong.property = "Gone";
    server.setDetectWays ({ wrong });
    refuses ("{\"plugin\":\"Locked Rack\"}", "Nothing can be said");
}
}

inline void soundDetectChecks()
{
    std::printf ("[138] Detected sounds: a plugin is asked for each and sees through one that takes any, registered libraries are read, and nothing found is kept\n");
    sounddetecttests::states();
    sounddetecttests::files();
    sounddetecttests::server();
}
