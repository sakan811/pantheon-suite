// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

// [137] What the user has of each plugin's sounds (SoundLibrary.h, Mcp/Library.cpp): kept in the settings file, answered as have, missing or unknown, shown
// wherever a plugin is listed, and a preset or a switch that chooses a missing sound is refused with nothing changed.
namespace soundlibrarytests
{
inline void names()
{
    namespace lib = olympus::library;
    lib::Entry e;
    e.plugin = "Bass Rack";
    for (const auto* n : { "Jazz '62", "Studio Bass" }) e.put (n, true);
    e.put ("Upright", false);
    juce::StringArray close;
    test::check (e.owns ("jazz 62") == lib::Owned::have && e.owns ("UPRIGHT") == lib::Owned::missing && e.owns ("Fretless") == lib::Owned::unknown, "a sound is had, missing, or unknown when nobody said");
    test::check (e.owns ("Jazz", &close) == lib::Owned::unknown && close.size() == 1 && close[0] == "Jazz '62", "a name that is only close is not taken for the one it is close to");
    e.complete = true;
    test::check (e.owns ("Fretless") == lib::Owned::missing && e.owns ("Jazz") == lib::Owned::unknown, "when the list is all the user has, any other sound is missing, and a close name still a question");
    e.put ("Rock", false);
    e.put ("Rock Ballad", true);
    test::check (e.missingIn ("Rock Hard") == "Rock" && e.missingIn ("Rock Ballad 2").isEmpty() && e.missingIn ("Rocket").isEmpty() && e.missingIn ("Studio Bass Rock") == "Rock", "a preset is held to whole words, and a missing name only passes inside the longer name of one the user has");
    test::check (e.doubtful ("Fretless Pop") && ! e.doubtful ("Studio Bass Pop"), "with a complete list, a preset that names none of it is in doubt");
    e.put ("Upright", true);
    test::check (e.missing.size() == 1 && e.owns ("Upright") == lib::Owned::have, "a name is on one list only");
    for (const auto& n : juce::StringArray (e.have)) e.forget (n);
    test::check (! e.complete && e.owns ("Fretless") == lib::Owned::unknown, "an empty list is never all the user has");
}

inline void server()
{
    const auto dir = tempFolder().getChildFile ("sound-library");
    dir.deleteRecursively();
    const auto file = dir.getChildFile ("settings.xml");
    olympus::Settings first;
    first.lastProject = "/tmp/song.olympus";
    first.save (file);

    const auto rack = [] (olympus::Session& s)
    {
        test::addTestPlugins (s.catalog);
        auto d = test::GainPlugin::description ("Bass Rack");
        d.isInstrument = true;
        s.catalog.addInternal (d, [] (double, int) -> std::unique_ptr<juce::AudioPluginInstance> { return std::make_unique<test::GainPlugin> ("Bass Rack", 0); });
    };
    olympus::Session s;
    rack (s);
    olympus::Editor ed (s);
    olympus::McpServer server (s, ed);
    server.setSettingsFile (file);
    ed.addEmptyTrack ("Bass");
    const auto call = [&] (const char* tool, const juce::String& args) { return toolCall (server, tool, args); };
    const auto json = [&] (const char* tool, const juce::String& args) { return toolJson (call (tool, args)); };
    const auto refuses = [&] (const char* tool, const juce::String& args, const char* why)
    {
        const auto before = file.loadFileAsString(), project = s.toXml (juce::File())->toString();
        const auto r = call (tool, args);
        test::check ((bool) r["isError"] && toolText (r).contains (why) && file.loadFileAsString() == before && s.toXml (juce::File())->toString() == project, juce::String (tool).toStdString() + " refuses " + args.toStdString() + ": " + toolText (r).toStdString());
    };

    // nobody has said anything: that is what is answered
    auto r = json ("list_library", "{}");
    test::check (r["plugins"].size() == 0 && r["not_told"].size() == 1 && r["not_told"][0].toString() == "Bass Rack", "an instrument nobody has described is in not_told, an effect is not");
    r = json ("list_library", "{\"plugin\":\"bass\",\"sounds\":[\"Boost\"]}");
    test::check (! (bool) r["told"] && r["sounds"][0]["owned"].toString() == "unknown" && r["sounds"][0]["then"].toString().contains ("Ask"), "and its sounds are unknown: ask");
    test::check (json ("list_plugins", "{}")["not_told"].size() == 1 && json ("list_plugins", "{\"query\":\"bass\"}")["matches"][0]["sounds_owned"].toString().contains ("ask"), "list_plugins says so too");
    call ("add_plugin", "{\"track\":0,\"plugin\":\"Bass Rack\"}");
    test::check (json ("project_info", "{}")["tracks"][0]["chain"][0]["sounds_owned"].toString().contains ("ask"), "and the session, for a plugin on a track");
    test::check (! (bool) call ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Boost\"}")["isError"], "an unknown sound is not refused");
    call ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Flat\"}");

    // told
    const auto told = call ("set_library", "{\"plugin\":\"bass rack\",\"have\":[\"Flat\",\"Jazz\"],\"missing\":[\"Boost\"],\"note\":\"small edition\"}");
    r = toolJson (told);
    test::check (! (bool) told["isError"] && (bool) r["told"] && r["have"].size() == 2 && r["missing"].size() == 1 && ! (bool) r["complete"] && r["in_words"].toString().contains ("not Boost"), "set_library answers with what is kept: " + toolText (told).toStdString());
    const auto disk = olympus::Settings::load (file);
    test::check (disk.libraries.size() == 1 && disk.libraries[0].note == "small edition" && disk.lastProject == "/tmp/song.olympus", "it is in the settings file, and the rest of the file is as it was");
    const auto evidence = toolCall (server, "list_library", "{\"plugin\":\"Bass Rack\",\"sounds\":[\"Boost\",\"Jazz\",\"Fretless\"]}");
    r = toolJson (evidence);
    test::check (r["sounds"][0]["owned"].toString() == "missing" && r["sounds"][1]["owned"].toString() == "have" && r["sounds"][2]["owned"].toString() == "unknown", "each sound asked about is answered by itself");
    const auto holds = [&] { const auto l = json ("list_evidence", "{\"limit\":500}")["evidence"]; for (const auto& x : *l.getArray()) if (toolText (evidence).isNotEmpty() && evidence["content"][1]["text"].toString().contains (x["evidence"].toString() + " ")) return (bool) x["holds"]; return false; };
    test::check (holds(), "an answer about the user's sounds is evidence");

    // the gates
    r = json ("list_presets", "{\"track\":0,\"slot\":0}");
    test::check (r["presets"].size() == 2 && r["not_owned"].size() == 1 && r["not_owned"][0].toString() == "Boost", "list_presets marks the preset the user cannot play");
    refuses ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Boost\"}", "does not have");
    refuses ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":1}", "does not have");
    refuses ("measure_plugin", "{\"plugin\":\"Bass Rack\",\"preset\":\"Boost\"}", "does not have");
    test::check (! (bool) call ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Flat\"}")["isError"], "one the user has is loaded");
    {
        auto* p = s.tracks[0]->chain[0]->instance->getParameters()[0];
        p->setValueNotifyingHost (0.75f);
        const auto shown = p->getCurrentValueAsText();
        p->setValueNotifyingHost (0.25f);
        call ("set_library", juce::JSON::toString (pmcp::object ({ { "plugin", "Bass Rack" }, { "missing", juce::Array<juce::var> { shown } } }), true));
        refuses ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"value\":0.75}", "does not have");
        test::check (std::abs (p->getValue() - 0.25f) < 1.0e-6f, "a switch that shows a missing sound goes back");
        call ("set_library", juce::JSON::toString (pmcp::object ({ { "plugin", "Bass Rack" }, { "forget", juce::Array<juce::var> { shown } } }), true));
        test::check (! (bool) call ("set_parameter", "{\"track\":0,\"slot\":0,\"parameter\":\"gain\",\"value\":0.75}")["isError"], "and is set once the name is forgotten");
    }

    // what is forgotten is unknown, also after 'complete'
    call ("set_library", "{\"plugin\":\"Bass Rack\",\"complete\":true,\"have\":[\"Funk\"]}");
    call ("set_library", "{\"plugin\":\"Bass Rack\",\"forget\":[\"Funk\"]}");
    test::check (json ("list_library", "{\"plugin\":\"Bass Rack\",\"sounds\":[\"Funk\"]}")["sounds"][0]["owned"].toString() == "unknown", "a sound that is forgotten is unknown, not missing");
    call ("set_library", "{\"plugin\":\"Bass Rack\",\"clear\":true,\"have\":[\"Jazz\"],\"complete\":true}");
    test::check (json ("list_presets", "{\"track\":0,\"slot\":0}")["not_sure"].size() == 2 && json ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Flat\"}")["warning"].toString().contains ("may stay silent"), "when the list is all they have, a preset that names none of it is loaded with a warning");
    call ("set_library", "{\"plugin\":\"Bass Rack\",\"have\":[\"Flat\"],\"missing\":[\"Boost\"],\"complete\":false}");

    // refusals change nothing
    refuses ("set_library", "{\"plugin\":\"Bas Rack\",\"have\":[\"A\"]}", "Bass Rack");
    refuses ("set_library", "{\"plugin\":\"Bass Rack\"}", "what the user said");
    refuses ("set_library", "{\"plugin\":\"Bass Rack\",\"have\":[\"A\"],\"missing\":[\"a\"]}", "stands in");
    refuses ("set_library", "{\"plugin\":\"Bass Rack\",\"have\":[\"A, B\"]}", "comma");
    refuses ("set_library", "{\"plugin\":\"Bass Rack\",\"have\":[1]}", "list of names");
    refuses ("set_library", "{\"plugin\":\"Bass Rack\",\"forget\":[\"Nothing\"]}", "neither list");
    refuses ("set_library", "{\"plugin\":\"Bass Rack\",\"clear\":true,\"complete\":true}", "'complete' needs");
    refuses ("set_library", "{\"plugin\":\"Bass Rack\",\"owned\":[\"A\"]}", "no argument 'owned'");
    refuses ("set_library", "{\"plugin\":\"Bass Rack\",\"have\":[\"A\"],\"dry_run\":true}", "dry_run");
    refuses ("list_library", "{\"sounds\":[\"A\"]}", "goes with 'plugin'");
    refuses ("batch", "{\"calls\":[{\"tool\":\"set_library\",\"arguments\":{\"plugin\":\"Bass Rack\",\"have\":[\"A\"]}}]}", "set_library");

    const auto edited = call ("set_plugin_wet", "{\"track\":0,\"slot\":0,\"wet\":0.5}");
    const auto editHolds = [&] { const auto l = json ("list_evidence", "{\"limit\":500}")["evidence"]; for (const auto& x : *l.getArray()) if (edited["content"][1]["text"].toString().contains (x["evidence"].toString() + " ")) return (bool) x["holds"]; return false; };
    test::check (editHolds(), "an edit answers with the session, and that holds");
    // the window writes the same file: the server's next answer has it, and the one before is stale
    olympus::Settings window = olympus::Settings::load (file);
    window.saveShared (file, [] (olympus::Settings& st) { auto e = st.libraries[0]; e.complete = true; olympus::library::replace (st.libraries, e); st.unlicensedPlugins.add ("Test Gain"); });
    test::check (! editHolds(), "until the window changes what the user has");
    window.saveShared (file, [] (olympus::Settings& st) { auto e = st.libraries[0]; e.put ("Flat", false); olympus::library::replace (st.libraries, e); });
    test::check ((bool) call ("load_preset", "{\"track\":0,\"slot\":0,\"preset\":\"Flat\",\"dry_run\":true}")["isError"], "a dry run refuses what the window has just marked missing");
    window.saveShared (file, [] (olympus::Settings& st) { auto e = st.libraries[0]; e.put ("Flat", true); e.complete = true; olympus::library::replace (st.libraries, e); });
    r = json ("list_library", "{\"plugin\":\"Bass Rack\",\"sounds\":[\"Fretless\"]}");
    test::check ((bool) r["complete"] && r["sounds"][0]["owned"].toString() == "missing" && ! holds(), "a change made in the window is read, and the answer given before it is stale");
    test::check (json ("list_plugins", "{}")["unlicensed"].size() == 1, "and list_plugins names a plugin without a licence");
    call ("set_library", "{\"plugin\":\"Test Gain\",\"licensed\":true}");
    test::check (json ("list_library", "{}")["unlicensed"].size() == 0 && olympus::Settings::load (file).unlicensedPlugins.isEmpty() && olympus::Settings::load (file).libraries.size() == 1, "set_library takes the mark off and keeps no empty entry");

    // another run of the server, another session
    olympus::Session later;
    rack (later);
    olympus::McpServer again (later);
    again.setSettingsFile (file);
    test::check (toolJson (toolCall (again, "list_library", "{\"plugin\":\"Bass Rack\"}"))["have"].size() == 2, "the next session knows it");
    {
        window.saveShared (file, [] (olympus::Settings& st) { olympus::library::Entry e; e.plugin = "Test"; e.put ("Old", true); olympus::library::replace (st.libraries, e); });
        test::check (json ("list_library", "{\"plugin\":\"Test\"}")["have"][0].toString() == "Old", "what is kept on a plugin that is gone is not taken for another whose name begins like it");
        call ("set_library", "{\"plugin\":\"Test\",\"clear\":true}");
    }
    test::check (toolJson (call ("add_track", "{\"kind\":\"midi\",\"name\":\"Keys\"}")).isObject() && json ("set_instrument", "{\"track\":1,\"plugin\":\"Bass Rack\"}")["sounds_owned"].toString().contains ("Flat"), "set_instrument says what the user has of it");
    call ("set_library", "{\"plugin\":\"Bass Rack\",\"clear\":true}");
    test::check (olympus::Settings::load (file).libraries.empty() && json ("list_library", "{}")["not_told"].size() == 1, "clear forgets it all, in the file too");
}
}

inline void soundLibraryChecks()
{
    std::printf ("[137] The user's sounds: kept in the settings file, answered as have, missing or unknown, shown with every plugin, and a missing one is not chosen\n");
    soundlibrarytests::names();
    soundlibrarytests::server();
}
