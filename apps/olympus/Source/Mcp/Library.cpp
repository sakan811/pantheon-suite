// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// McpServer: what the user has of each plugin's sounds (list_library, set_library) and what can be seen of it on this machine (detect_library), so an agent does not count on a model, kit or library the user never bought.

#include "../Mcp.h"

namespace olympus
{
void McpServer::addLibraryTools (juce::Array<juce::var>& list)
{
    list.add (pmcp::tool ("list_library", "What the user has INSIDE each plugin: which models, kits, libraries or amps, and which not. That a plugin is installed does not say so: an edition often holds only some of its maker's sounds, and hardly any plugin tells a host which. "
                          "This is what the user has said (set_library, or PLUGINS > Sounds I have in the window). With 'sounds' each one is answered 'have', 'missing' or 'unknown'. Call it before you choose, suggest or name a sound of an instrument or amp plugin. "
                          "Unknown means ask the user: never fill it in from what you know of the product. 'not_told' names the plugins nobody has said anything about, 'detectable' those of them where detect_library can look.",
                          { { "plugin", pmcp::prop ("string", "Only this plugin: its name, or the start of it") },
                            { "sounds", pmcp::listOf ("string", "With 'plugin': the names of sounds you want to know about, 1 to 100") } }));
    list.add (pmcp::tool ("set_library", "Keeps what the user has told you about the sounds they have in a plugin, for this and every later session. Only what the user said or showed you (a list, a screenshot of the plugin's window), or what detect_library found and the user confirmed: never what the product is known to come with, and never a guess. "
                          "'have' and 'missing' add to what is kept, and a name moves from one to the other. It is a setting of this machine, not of the project: no undo step; 'forget' takes a name back.",
                          { { "plugin", pmcp::prop ("string", "The installed plugin: its name, or the start of it (list_plugins)") },
                            { "have", pmcp::listOf ("string", "Sounds the user has, by the names the plugin shows") },
                            { "missing", pmcp::listOf ("string", "Sounds the user does not have") },
                            { "forget", pmcp::listOf ("string", "Names to take off both lists: unknown again, so 'complete' is false after it unless you give it") },
                            { "complete", pmcp::prop ("boolean", "true: 'have' is everything the user has, so any other sound of this plugin is missing. Only when the user said so") },
                            { "licensed", pmcp::prop ("boolean", "false: the user has no licence for the plugin itself (it may load and stay silent)") },
                            { "note", pmcp::prop ("string", "A word on it, such as the edition; \"\" removes it") },
                            { "clear", pmcp::prop ("boolean", "true: forget all that is kept on this plugin's sounds first") } },
                          { "plugin" }, { false, false }));
    list.add (pmcp::tool ("detect_library", "Looks on this machine for the sounds a plugin has, for the few plugins where that can be seen (list_library names them in 'detectable'): it asks a fresh copy of the plugin for each sound and sees which it refuses, or reads which sample libraries are registered. "
                          "It changes nothing and keeps nothing: the answer is a finding ('source' is \"detected\"), beside what the user has said and where the two differ. Show it to the user, and keep what they confirm with set_library. Loading the plugin can take some seconds.",
                          { { "plugin", pmcp::prop ("string", "The installed plugin: its name, or the start of it (list_plugins)") } }, { "plugin" }));
}

juce::var McpServer::callLibrary (const juce::String& name, const juce::var& a, juce::String& error, bool& handled)
{
    if (name != "list_library" && name != "set_library" && name != "detect_library")
    {
        handled = false;
        return {};
    }
    juce::Array<juce::var> list;
    addLibraryTools (list);
    for (const auto& t : list)
        if (t["name"].toString() == name) error = pmcp::argumentProblem (t["inputSchema"], a);
    if (error.isNotEmpty()) return {};
    refreshShared();
    return name == "list_library" ? listLibrary (a, error) : name == "set_library" ? setLibrary (a, error) : detectLibrary (a, error);
}

juce::var McpServer::libraryJson (const juce::String& plugin) const
{
    const auto* e = session.catalog.libraryOf (plugin);
    const auto listed = [] (const juce::StringArray& names) { juce::Array<juce::var> out; for (const auto& n : names) out.add (n); return juce::var (out); };
    return object ({ { "plugin", plugin }, { "installed", session.catalog.has (plugin) }, { "licensed", ! session.catalog.isUnlicensed (plugin) }, { "told", e != nullptr },
                     { "have", listed (e != nullptr ? e->have : juce::StringArray()) }, { "missing", listed (e != nullptr ? e->missing : juce::StringArray()) },
                     { "complete", e != nullptr && e->complete }, { "note", e != nullptr ? e->note : juce::String() }, { "in_words", session.catalog.librarySummary (plugin) } });
}

// The plugin a call names: an installed one, or one that something is kept on though it is not installed now.
static juce::String libraryPlugin (const Catalog& catalog, const juce::String& wanted, juce::String& error)
{
    juce::String why;
    // the whole name of a kept one first: "Rack", not installed now, is not "Rack 2"
    if (const auto* e = catalog.libraryOf (wanted)) return e->plugin;
    if (const auto found = catalog.resolve (wanted, why); found.isNotEmpty()) return found;
    const auto near = pmcp::nearest (wanted.trim(), catalog.names());
    // resolve's own reason names every plugin when there is no match: hundreds, on a real machine
    error = why.startsWith ("No plugin") ? "No plugin called '" + wanted.trim() + "' is installed." + (near.isEmpty() ? juce::String (" list_plugins names those that are.") : " Did you mean " + near.joinIntoString (", ") + "?") : why;
    error << " Nothing was changed.";
    return {};
}

juce::var McpServer::listLibrary (const juce::var& a, juce::String& error) const
{
    const auto& catalog = session.catalog;
    if (! a.hasProperty ("plugin"))
    {
        if (a.hasProperty ("sounds")) { error = "'sounds' goes with 'plugin': name the plugin they belong to."; return {}; }
        juce::Array<juce::var> told, notTold, detectable, unlicensed;
        for (const auto& e : catalog.libraries()) told.add (libraryJson (e.plugin));
        for (const auto& n : catalog.names())
            if (catalog.soldInParts (n) && catalog.libraryOf (n) == nullptr)
            {
                notTold.add (n);
                if (detect::wayFor (detectWays, n) != nullptr) detectable.add (n);
            }
        for (const auto& n : catalog.unlicensed()) unlicensed.add (n);
        return object ({ { "plugins", told }, { "not_told", notTold }, { "detectable", detectable }, { "unlicensed", unlicensed },
                         { "note", notTold.isEmpty() ? "What stands here is what the user said. A sound on neither list is unknown, unless 'complete' is true."
                                                     : "What stands here is what the user said. For a plugin in 'not_told', ask the user which sounds they have before you name one, and keep the answer with set_library." } });
    }
    const auto plugin = libraryPlugin (catalog, a["plugin"].toString(), error);
    if (error.isNotEmpty()) return {};
    auto out = libraryJson (plugin);
    if (const auto* sounds = a["sounds"].getArray())
    {
        if (sounds->isEmpty() || sounds->size() > 100) { error = "Give 1 to 100 'sounds'."; return {}; }
        const auto* e = catalog.libraryOf (plugin);
        juce::Array<juce::var> answers;
        for (const auto& s : *sounds)
        {
            if (! s.isString() || library::words (s.toString()).trim().isEmpty()) { error = "Each of 'sounds' has to be a name."; return {}; }
            juce::StringArray close;
            const auto owned = e != nullptr ? e->owns (s.toString(), &close) : library::Owned::unknown;
            auto item = object ({ { "sound", s.toString().trim() }, { "owned", library::ownedName (owned) } });
            if (! close.isEmpty()) pmcp::put (item, "close_to", close.joinIntoString (", "));
            if (owned == library::Owned::unknown) pmcp::put (item, "then", close.isEmpty() ? (detect::wayFor (detectWays, plugin) != nullptr ? "Call detect_library, then ask the user: nobody has said." : "Ask the user: nobody has said.") : "Ask the user whether one of these is meant.");
            answers.add (item);
        }
        pmcp::put (out, "sounds", answers);
    }
    return out;
}

juce::var McpServer::setLibrary (const juce::var& a, juce::String& error)
{
    const auto plugin = libraryPlugin (session.catalog, a["plugin"].toString(), error);
    if (error.isNotEmpty()) return {};
    if (pmcp::propertyNames (a).size() < 2) { error = "Give what the user said: 'have', 'missing', 'complete', 'licensed', 'note', 'forget' or 'clear'. Nothing was changed."; return {}; }

    juce::StringArray have, missing, forgotten;
    for (const auto& [key, names] : { std::pair<const char*, juce::StringArray*> { "have", &have }, { "missing", &missing }, { "forget", &forgotten } })
        if (const auto* given = a[key].getArray())
            for (const auto& n : *given)
            {
                error = n.isString() ? library::nameProblem (n.toString()) : "'" + juce::String (key) + "' has to be a list of names.";
                if (error.isNotEmpty()) { error << " Nothing was changed."; return {}; }
                names->add (n.toString().trim());
            }
    for (const auto& n : have)
        if (library::indexOf (missing, n) >= 0) { error = "'" + n + "' stands in 'have' and in 'missing'. Nothing was changed."; return {}; }
    if (a["note"].toString().length() > library::kMaxNoteChars) { error = "'note' has at most " + juce::String (library::kMaxNoteChars) + " characters. Nothing was changed."; return {}; }

    // All of it is worked out on the file's own entry, under its lock: the window may have changed it a moment ago.
    changeShared ([&] (Settings& st)
    {
        library::Entry e;
        if (const auto* old = library::find (st.libraries, plugin); old != nullptr && ! (bool) a["clear"]) e = *old;
        e.plugin = plugin;
        if (! forgotten.isEmpty()) e.complete = false; // else a forgotten sound would be missing, not unknown
        for (const auto& n : forgotten)
            if (! e.forget (n)) { error = "'" + n + "' is on neither list of " + plugin + ". Nothing was changed."; return; }
        for (const auto& n : have) e.put (n, true);
        for (const auto& n : missing) e.put (n, false);
        if (a.hasProperty ("note")) e.note = a["note"].toString().trim();
        if (a.hasProperty ("complete")) e.complete = (bool) a["complete"];
        if (e.complete && e.have.isEmpty()) { error = "'complete' needs the sounds the user has in 'have'. If they have none, say 'licensed' false. Nothing was changed."; return; }
        if (e.have.size() + e.missing.size() > library::kMaxSounds) { error = "At most " + juce::String (library::kMaxSounds) + " sounds are kept for one plugin. Nothing was changed."; return; }
        if (library::find (st.libraries, plugin) == nullptr && ! e.empty() && (int) st.libraries.size() >= library::kMaxPlugins) { error = "Sounds are kept for at most " + juce::String (library::kMaxPlugins) + " plugins. Nothing was changed."; return; }
        library::replace (st.libraries, e);
        if (a.hasProperty ("licensed"))
        {
            st.unlicensedPlugins.removeString (plugin, true);
            if (! (bool) a["licensed"]) st.unlicensedPlugins.add (plugin);
        }
    });
    return error.isEmpty() ? libraryJson (plugin) : juce::var();
}

juce::var McpServer::detectLibrary (const juce::var& a, juce::String& error)
{
    const auto plugin = libraryPlugin (session.catalog, a["plugin"].toString(), error);
    if (error.isNotEmpty()) return {};
    const auto* way = detect::wayFor (detectWays, plugin);
    if (way == nullptr)
    {
        juce::StringArray can;
        for (const auto& n : session.catalog.names())
            if (detect::wayFor (detectWays, n) != nullptr) can.add (n);
        error = "What " + plugin + " has cannot be seen from here: it does not tell a host. Ask the user, and keep the answer with set_library. " + (can.isEmpty() ? juce::String ("No installed plugin can be looked into.") : "It works for " + can.joinIntoString (", ") + ".");
        return {};
    }
    detect::Found found;
    if (way->byFiles())
        found = detect::readRegistrations (*way);
    else
    {
        // a copy of its own: the session's plugins, and their settings, are not touched
        const auto slot = session.makeSlot (plugin, nullptr, error, 0.0, false);
        if (slot == nullptr) return {};
        found = detect::askPlugin (*slot->instance, *way, []
        {
            if (auto* mm = juce::MessageManager::getInstanceWithoutCreating(); mm != nullptr && mm->isThisTheMessageThread()) mm->runDispatchLoopUntil (20);
        });
        slot->instance->releaseResources();
    }
    if (found.problem.isNotEmpty())
    {
        error = "Nothing can be said about the sounds of " + plugin + ": " + found.problem + ". Ask the user, and keep the answer with set_library.";
        return {};
    }
    // Beside what the user said, which stands: a finding never replaces it.
    const auto* said = session.catalog.libraryOf (plugin);
    juce::Array<juce::var> have, missing, unsure, away, unsaid, differs;
    const auto compare = [&] (const juce::String& sound, library::Owned seen)
    {
        const auto word = said != nullptr ? said->owns (sound) : library::Owned::unknown;
        if (word == library::Owned::unknown) unsaid.add (sound);
        else if (word != seen) differs.add (object ({ { "sound", sound }, { "user_said", library::ownedName (word) }, { "detected", library::ownedName (seen) } }));
    };
    for (const auto& s : found.have) { have.add (s); compare (s, library::Owned::have); }
    for (const auto& s : found.missing) { missing.add (s); compare (s, library::Owned::missing); }
    for (const auto& s : found.unsure) unsure.add (s);
    for (const auto& s : found.notOnDisk)
    {
        away.add (s);
        if (said == nullptr || said->owns (s) == library::Owned::unknown) unsaid.add (s); // registered, so worth asking about
    }
    juce::String then = "Nothing was kept. Show the user, and keep what they confirm with set_library. Until then what the user said stands.";
    if (unsaid.isEmpty() && differs.isEmpty())
        then = juce::String ("This agrees with what the user has said.") + (away.isEmpty() ? "" : " But the folders of those in 'folder_not_found' are not there: ask whether a drive is not connected.") + (unsure.isEmpty() ? "" : " It says nothing about those in 'unsure'.");
    auto out = object ({ { "plugin", plugin }, { "source", "detected" },
                         { "how", way->byFiles() ? "read which libraries are registered on this machine, and whether their folders are there" : "asked a fresh copy of the plugin for each sound it is known to come with: 'missing' are those it refused" },
                         { "have", have }, { "missing", missing }, { "user_has_not_said", unsaid }, { "differs_from_user", differs }, { "kept", false }, { "then", then } });
    if (! unsure.isEmpty()) pmcp::put (out, "unsure", unsure);
    if (way->byFiles()) pmcp::put (out, "folder_not_found", away);
    if (found.caution.isNotEmpty()) pmcp::put (out, "caution", found.caution);
    return out;
}
} // namespace olympus
