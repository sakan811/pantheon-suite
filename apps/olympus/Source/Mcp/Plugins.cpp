// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// McpServer: the tools for chains, one plugin's settings and presets.

#include "../Mcp.h"

namespace olympus
{
juce::var McpServer::callChain (const juce::String& name, const juce::var& a, juce::String& error, bool& handled, int track, bool isMaster)
{
    if (name == "add_plugin")
    {
        if (! a["plugin"].isString() || a["plugin"].toString().trim().isEmpty())
        { error = "Give 'plugin' (plugin name)."; return {}; }
        int pos = -1;
        if (a.hasProperty ("position"))
        {
            pos = indexArg (a, "position", error);
            if (pos < 0) return {};
        }
        bool post = false;
        if (a.hasProperty ("point") && ! parsePoint (a["point"], post, error)) return {};
        if (post && isMaster) { error = masterPointError(); return {}; }
        std::optional<int> scTrack;
        if (a.hasProperty ("sidechainTrack") && ! a["sidechainTrack"].isVoid())
        {
            int sc = -1;
            if (wholeNumber (a["sidechainTrack"], sc))
            {
                if (sc < -1) { error = "'sidechainTrack' must be -1 or a valid track index."; return {}; }
                scTrack = sc;
            }
            else if (a["sidechainTrack"].isString() && (a["sidechainTrack"].toString().trim() == "-1" || a["sidechainTrack"].toString().trim().equalsIgnoreCase ("none")))
            {
                scTrack = -1;
            }
            else
            {
                sc = session.findTrack (a["sidechainTrack"], error);
                if (sc < 0) return {};
                scTrack = sc;
            }
            if (isMaster && *scTrack >= 0)
            { error = "Master bus plugins cannot have a sidechain track."; return {}; }
            if (! isMaster && ! session.canSidechainTrack (track, *scTrack, error))
                return {};
        }
        // the sidechain is set by the same insert, so a plugin without a sidechain input is refused with nothing added
        const bool ok = isMaster ? editor.addMasterPlugin (a["plugin"].toString(), pos, error)
                                 : editor.addPlugin (track, a["plugin"].toString(), pos, error, post, scTrack ? *scTrack : -1);
        if (! ok) return {};
        return session.describe();
    }
    if (name == "set_chain")
    {
        const auto* arr = a["plugins"].getArray();
        if (arr == nullptr) { error = "Give 'plugins' (an array of plugin names, or [] to clear the chain)."; return {}; }
        if (arr->size() > kMaxPluginsPerChain)
        { error = "A chain takes at most " + juce::String (kMaxPluginsPerChain) + " plugins in one call ('plugins' has " + juce::String (arr->size()) + ")."; return {}; }
        juce::StringArray plugins;
        for (const auto& p : *arr)
        {
            if (! p.isString()) { error = "Each entry in 'plugins' must be a plugin name (string)."; return {}; }
            plugins.add (p.toString());
        }
        const bool ok = isMaster ? editor.setMasterChain (plugins, error)
                                 : editor.setChain (track, plugins, error);
        if (! ok) return {};
        return session.describe();
    }
    if (name == "move_plugin")
    {
        const int from = indexArg (a, "from", error);
        if (from < 0) return {};
        const int to = indexArg (a, "to", error);
        if (to < 0) return {};
        const bool ok = isMaster ? editor.moveMasterPlugin (from, to, error)
                                 : editor.movePlugin (track, from, to, error);
        return ok ? session.describe() : juce::var();
    }
    handled = false;
    return {};
}

juce::var McpServer::callSlot (const juce::String& name, const juce::var& a, juce::String& error, bool& handled, int track, bool isMaster)
{
    auto isInstrumentSlotArg = [] (const juce::var& v) -> bool
    {
        int n = 0;
        if (wholeNumber (v, n))
            return n == -1;
        if (v.isString())
        {
            const auto s = v.toString().trim();
            return s == "-1" || s.equalsIgnoreCase ("instrument") || s.equalsIgnoreCase ("inst");
        }
        return false;
    };
    const bool isInstrumentSlot = isInstrumentSlotArg (a["slot"]);
    if (name == "set_plugin_point" && isMaster)
    {
        error = masterPointError();
        return {};
    }
    if (isInstrumentSlot && isMaster)
    {
        error = "Master bus has no track instrument.";
        return {};
    }
    const int slot = isInstrumentSlot ? -1
                   : isMaster         ? findSlotInChain (session.masterChain, a["slot"], "on the master bus", error)
                                      : findSlot (track, a["slot"], error);
    if (! isInstrumentSlot && slot < 0) return {};
    if (name == "remove_plugin")
    {
        int lanesRemoved = 0;
        const bool ok = isInstrumentSlot ? editor.removeTrackInstrument (track, error, &lanesRemoved)
                      : isMaster         ? editor.removeMasterPlugin (slot, error)
                                         : editor.removePlugin (track, slot, error);
        if (! ok) return {};
        auto d = session.describe();
        if (isInstrumentSlot) d.getDynamicObject()->setProperty ("automation_lanes_removed", lanesRemoved);
        return d;
    }
    if (name == "bypass_plugin")
    {
        if (! a.hasProperty ("bypass") || ! a["bypass"].isBool()) { error = "Give 'bypass' (true or false)."; return {}; }
        const bool ok = isInstrumentSlot ? editor.bypassTrackInstrument (track, (bool) a["bypass"], error)
                      : isMaster         ? editor.bypassMasterPlugin (slot, (bool) a["bypass"], error)
                                         : editor.bypassPlugin (track, slot, (bool) a["bypass"], error);
        return ok ? session.describe() : juce::var();
    }
    if (name == "set_plugin_point")
    {
        if (isInstrumentSlot) { error = "A track instrument always runs before the fader."; return {}; }
        bool post = false;
        if (! parsePoint (a["point"], post, error)) return {};
        return editor.setPluginPoint (track, slot, post, error) ? session.describe() : juce::var();
    }
    if (name == "set_plugin_wet")
    {
        if (isInstrumentSlot)
        {
            error = "Track instrument does not support wet/dry or sidechain.";
            return {};
        }
        const bool hasWet = a.hasProperty ("wet");
        const bool hasSc = a.hasProperty ("sidechainTrack") && ! a["sidechainTrack"].isVoid();
        if (! hasWet && ! hasSc)
        {
            error = "Give 'wet' (a finite number 0.0 .. 1.0) or 'sidechainTrack'.";
            return {};
        }
        double wet = 1.0;
        if (hasWet && (! finiteNumber (a["wet"], wet) || ! std::isfinite ((float) wet) || wet < 0.0 || wet > 1.0))
        {
            error = "Give 'wet' (a finite number 0.0 .. 1.0).";
            return {};
        }
        std::optional<int> scTrack;
        if (hasSc)
        {
            int sc = -1;
            if (wholeNumber (a["sidechainTrack"], sc))
            {
                if (sc < -1) { error = "'sidechainTrack' must be -1 or a valid track index."; return {}; }
                scTrack = sc;
            }
            else if (a["sidechainTrack"].isString() && (a["sidechainTrack"].toString().trim() == "-1" || a["sidechainTrack"].toString().trim().equalsIgnoreCase ("none")))
            {
                scTrack = -1;
            }
            else
            {
                sc = session.findTrack (a["sidechainTrack"], error);
                if (sc < 0) return {};
                scTrack = sc;
            }
            if (isMaster && *scTrack >= 0)
            { error = "Master bus plugins cannot have a sidechain track."; return {}; }
            if (! isMaster && ! session.canSidechainTrack (track, *scTrack, error))
                return {};
        }
        // a refused sidechain is checked before the wet is set, so the call changes nothing
        if (scTrack && ! isMaster && ! session.checkSidechainRoute (track, slot, *scTrack, error))
            return {};
        if (hasWet && ! editor.setPluginWet (isMaster ? -2 : track, slot, (float) wet, error))
            return {};
        if (scTrack && ! isMaster && ! editor.setSlotSidechain (track, slot, *scTrack, error))
            return {};
        return session.describe();
    }
    if (name == "route_sidechain")
    {
        if (isMaster) { error = "Master bus plugins cannot have a sidechain track."; return {}; }
        if (isInstrumentSlot) { error = "Track instrument does not support wet/dry or sidechain."; return {}; }
        if (! a.hasProperty ("source")) { error = "Give 'source' (a track number or name, or \"none\")."; return {}; }
        int sc = -1;
        if (wholeNumber (a["source"], sc))
        {
            if (sc < -1) { error = "'source' must be -1 (none) or a valid track index."; return {}; }
        }
        else if (a["source"].isString() && (a["source"].toString().trim() == "-1" || a["source"].toString().trim().equalsIgnoreCase ("none")))
        {
            sc = -1;
        }
        else
        {
            sc = session.findTrack (a["source"], error);
            if (sc < 0) return {};
        }
        if (! session.canSidechainTrack (track, sc, error)) return {};
        if (! editor.setSlotSidechain (track, slot, sc, error)) return {};
        return session.describe();
    }

    // What these tools do to the arguments is decoded first, outside the lock below (base64 text and a preset name are the
    // caller's, not the session's), with the reasons unchanged.
    juce::MemoryBlock stateFromArg;
    if (name == "set_plugin_state")
    {
        const auto text = a["state"].toString().trim();
        if (text.isEmpty() || ! stateFromArg.fromBase64Encoding (text) || stateFromArg.getSize() == 0)
        {
            error = "Give 'state' as the base64 text from get_plugin_state.";
            return {};
        }
    }
    juce::String wantedPreset;
    if (name == "load_preset" && ! nameOrIndexArg (a["preset"], wantedPreset, error, "Give 'preset' (name or number from list_presets)."))
        return {};
    if (name == "load_preset" && a.hasProperty ("user") && ! a["user"].isBool()) { error = "'user' must be true or false."; return {}; }

    // The instance belongs to the session: anything that reads or changes one, and the dirty flag, holds its lock, as every
    // other chain change does (one Session, three users). This is the message-thread path JUCE expects a plugin to be touched
    // from; the audio callback only tries the lock and goes silent for a block, so the hold here is a momentary one.
    // set_plugin_state and load_preset are undo steps: the project is read before the lock and the step is recorded after the lock is let go
    // (this object is made before `sl`, so it ends after it)
    struct PluginEditStep
    {
        Editor& ed;
        std::shared_ptr<juce::XmlElement> before;
        juce::String label;
        bool changed = false;
        ~PluginEditStep() { if (changed && before != nullptr) ed.recordPluginEdit (std::move (before), label); }
    } pluginStep { editor, (name == "set_plugin_state" || name == "load_preset") ? editor.capturePluginEdit() : nullptr, name == "load_preset" ? "Load preset" : "Set plugin state" };
    const juce::ScopedLock sl (session.lock);
    juce::AudioPluginInstance* instance = nullptr;
    juce::String pluginName; // as the catalog names it
    if (isInstrumentSlot)
    {
        if (! juce::isPositiveAndBelow (track, (int) session.tracks.size()) || session.tracks[(size_t) track]->instrument == nullptr)
        {
            error = "No instrument on track " + juce::String (track) + ".";
            return {};
        }
        instance = session.tracks[(size_t) track]->instrument->instance.get();
        pluginName = session.tracks[(size_t) track]->instrument->plugin;
    }
    else
    {
        const auto& chain = isMaster ? session.masterChain : session.tracks[(size_t) track]->chain;
        if (! juce::isPositiveAndBelow (slot, (int) chain.size())) { error = "No plugin " + juce::String (slot) + (isMaster ? " on the master bus." : " on that track."); return {}; }
        instance = chain[(size_t) slot]->instance.get();
        pluginName = chain[(size_t) slot]->plugin;
    }
    if (instance == nullptr) { error = "That plugin is not installed on this machine, so it has no settings to read or change."; return {}; }
    if (name == "list_parameters")
    {
        const auto query = a["query"].toString();
        const bool changedOnly = a.hasProperty ("changed_only") && a["changed_only"].isBool() && (bool) a["changed_only"];
        return parameters (*instance, query, changedOnly);
    }
    if (name == "set_parameter")
        return setParameter (*instance, pluginName, a, error);
    if (name == "get_plugin_state")
    {
        juce::MemoryBlock state;
        instance->getStateInformation (state);
        return object ({ { "plugin", instance->getName() }, { "bytes", (int) state.getSize() }, { "state", state.toBase64Encoding() } });
    }
    if (name == "set_plugin_state")
    {
        session.dirty = true;
        instance->setStateInformation (stateFromArg.getData(), (int) stateFromArg.getSize());
        pluginStep.changed = true;
        return parameters (*instance);
    }
    if (name == "list_presets")
    {
        juce::Array<juce::var> list, notOwned, unsure;
        const auto* owned = session.catalog.libraryOf (pluginName);
        for (int i = 0; i < instance->getNumPrograms(); ++i)
        {
            list.add (object ({ { "index", i }, { "name", instance->getProgramName (i) } }));
            if (owned != nullptr && owned->missingIn (instance->getProgramName (i)).isNotEmpty()) notOwned.add (instance->getProgramName (i));
            else if (owned != nullptr && owned->doubtful (instance->getProgramName (i))) unsure.add (instance->getProgramName (i));
        }
        const auto profile = session.catalog.profileOf (pluginName);
        juce::Array<juce::var> buses;
        for (int i = 0; i < instance->getBusCount (false); ++i)
            buses.add (object ({ { "output", i }, { "channels", instance->getChannelCountOfBus (false, i) } }));
        juce::Array<juce::var> own;
        if (const auto files = userPresetsOf (*instance))
            for (const auto& presetName : files->names()) own.add (presetName);
        return object ({ { "current", instance->getCurrentProgram() }, { "presets", list }, { "user_presets", own }, { "not_owned", notOwned }, { "not_sure", unsure }, { "sounds_owned", session.catalog.librarySummary (pluginName) }, { "kind", profiles::kindName (profile.kind) },
                         { "output_buses", buses }, { "state_bytes_hint", "get_plugin_state gives the full state" },
                         { "how_to_choose_a_sound", list.isEmpty() ? juce::String (profile.note).isEmpty() ? juce::String ("This plugin lists no presets to the host: choose in its own window, then get_plugin_state keeps the result.") : juce::String (profile.note) : juce::String() } });
    }
    if (name == "load_preset")
    {
        const bool anyKind = ! a.hasProperty ("user"), factory = anyKind || ! (bool) a["user"], own = anyKind || (bool) a["user"];
        int found = -1;
        for (int i = 0; factory && i < instance->getNumPrograms() && found < 0; ++i)
            if (instance->getProgramName (i).equalsIgnoreCase (wantedPreset)) found = i;
        if (found < 0 && own)
            if (const auto files = userPresetsOf (*instance))
                for (const auto& presetName : files->names())
                    if (presetName.equalsIgnoreCase (wantedPreset))
                    {
                        const auto values = files->valuesOf (presetName);
                        if (! values) { error = "The preset '" + presetName + "' cannot be read: its file is gone or damaged."; return {}; }
                        auto answer = loadUserPreset (*instance, *values, presetName, error);
                        if (error.isNotEmpty()) return {};
                        session.dirty = true;
                        pluginStep.changed = true;
                        return answer;
                    }
        if (found < 0 && factory)
            if (const auto idx = parseNonNegativeInt (wantedPreset))
                found = *idx;
        if (! juce::isPositiveAndBelow (found, instance->getNumPrograms())) { error = "No preset '" + wantedPreset + "' (see list_presets)."; return {}; }
        if (const auto why = session.catalog.presetProblem (pluginName, instance->getProgramName (found)); why.isNotEmpty()) { error = why; return {}; }
        session.dirty = true;
        instance->setCurrentProgram (found);
        pluginStep.changed = true;
        auto answer = parameters (*instance);
        if (const auto warning = session.catalog.presetWarning (pluginName, instance->getProgramName (found)); warning.isNotEmpty()) pmcp::put (answer, "warning", warning);
        return answer;
    }
    handled = false;
    return {};
}

std::optional<ui::PresetFiles> McpServer::userPresetsOf (const juce::AudioPluginInstance& instance)
{
    const auto product = instance.getName();
    if (product.isEmpty() || juce::File::createLegalFileName (product) != product) return {};
    ui::PresetFiles files (product);
    if (! files.folder().isDirectory()) return {};
    return files;
}

juce::var McpServer::loadUserPreset (juce::AudioPluginInstance& instance, const std::map<juce::String, float>& values, const juce::String& presetName, juce::String& error)
{
    std::vector<std::pair<juce::AudioProcessorParameter*, float>> writes;
    juce::Array<juce::var> left;
    for (auto* p : instance.getParameters())
    {
        const auto id = idOf (*p);
        const auto found = std::find_if (values.begin(), values.end(), [&id] (const auto& v)
                                         { return v.first == id || juce::String (juce::VST3ClientExtensions::convertJuceParameterId (v.first)) == id; });
        if (found != values.end()) writes.emplace_back (p, found->second);
        else left.add (p->getName (64));
    }
    if (writes.empty()) { error = "The preset '" + presetName + "' holds no setting this plugin has. Nothing was changed."; return {}; }
    for (auto& [p, value] : writes)
    {
        if (std::abs (p->getValue() - value) <= 1.0e-7f) continue;
        p->beginChangeGesture();
        p->setValueNotifyingHost (value);
        p->endChangeGesture();
    }
    auto answer = parameters (instance);
    answer.getDynamicObject()->setProperty ("user_preset", presetName);
    answer.getDynamicObject()->setProperty ("not_in_preset", left);
    return answer;
}

int McpServer::findSlotInChain (const std::vector<std::unique_ptr<Slot>>& chain, const juce::var& which, const juce::String& whereLabel, juce::String& error) const
{
    int i = -1;
    if (which.isString())
    {
        const auto s = which.toString().trim();
        if (s.isEmpty())
        {
            error = "Give 'slot' (a plugin number from 0, or a plugin name).";
            return -1;
        }
        if (! s.containsOnly ("0123456789"))
        {
            for (int slot = 0; slot < (int) chain.size(); ++slot)
                if (chain[(size_t) slot]->plugin.equalsIgnoreCase (s)) return slot;
            int prefixMatch = -1;
            int prefixCount = 0;
            for (int slot = 0; slot < (int) chain.size(); ++slot)
            {
                if (chain[(size_t) slot]->plugin.startsWithIgnoreCase (s))
                {
                    if (prefixMatch < 0) prefixMatch = slot;
                    ++prefixCount;
                }
            }
            if (prefixCount == 1) return prefixMatch;
            if (prefixCount > 1)
            {
                error = "Plugin name '" + which.toString() + "' is ambiguous " + whereLabel + " (matches " + juce::String (prefixCount) + " slots); use a slot number.";
                return -1;
            }
            error = "No plugin '" + which.toString() + "' " + whereLabel;
            return -1;
        }
        if (const auto parsed = parseNonNegativeInt (s))
            i = *parsed;
        else
        {
            error = "No plugin " + s + " " + whereLabel + " (it has " + juce::String ((int) chain.size()) + ", numbered from 0)";
            return -1;
        }
    }
    else if (which.isInt())
    {
        i = (int) which;
    }
    else if (which.isInt64())
    {
        const juce::int64 n = (juce::int64) which;
        if (n < 0 || n > (juce::int64) std::numeric_limits<int>::max())
        {
            error = "No plugin " + which.toString() + " " + whereLabel + " (it has " + juce::String ((int) chain.size()) + ", numbered from 0)";
            return -1;
        }
        i = (int) n;
    }
    else if (which.isDouble())
    {
        const double d = (double) which;
        if (! std::isfinite (d) || std::trunc (d) != d)
        {
            error = "'slot' must be a whole number (from 0) or a plugin name.";
            return -1;
        }
        if (d < 0.0 || d > (double) std::numeric_limits<int>::max())
        {
            error = "No plugin " + which.toString() + " " + whereLabel + " (it has " + juce::String ((int) chain.size()) + ", numbered from 0)";
            return -1;
        }
        i = (int) d;
    }
    else
    {
        error = "Give 'slot' (a plugin number from 0, or a plugin name).";
        return -1;
    }
    if (juce::isPositiveAndBelow (i, (int) chain.size())) return i;
    error = "No plugin " + juce::String (i) + " " + whereLabel + " (it has " + juce::String ((int) chain.size()) + ", numbered from 0)";
    return -1;
}

juce::var McpServer::parameters (juce::AudioPluginInstance& instance, const juce::String& query, bool changedOnly)
{
    const auto needle = query.trim().toLowerCase();
    juce::Array<juce::var> list;
    int i = 0;
    for (auto* p : instance.getParameters())
    {
        const int idx = i++;
        const auto id = idOf (*p);
        const auto pName = p->getName (64);
        const float value = p->getValue();
        const float def = p->getDefaultValue();
        if (needle.isNotEmpty() && ! id.toLowerCase().contains (needle) && ! pName.toLowerCase().contains (needle))
            continue;
        if (changedOnly && std::abs (value - def) <= 1.0e-4f)
            continue;
        list.add (object ({ { "index", idx }, { "id", id }, { "name", pName }, { "value", (double) value },
                            { "default", (double) def }, { "text", p->getCurrentValueAsText() },
                            { "label", p->getLabel() }, { "steps", p->getNumSteps() } }));
    }
    return object ({ { "plugin", instance.getName() }, { "total", i }, { "returned", list.size() }, { "parameters", list } });
}

bool McpServer::textAsShown (const juce::String& shownIn, const juce::String& wantedIn)
{
    const auto shown = shownIn.trim(), wanted = wantedIn.trim();
    if (shown.equalsIgnoreCase (wanted)) return true;
    const auto shownTight = shown.removeCharacters (" \t"), wantedTight = wanted.removeCharacters (" \t");
    if (shownTight.equalsIgnoreCase (wantedTight)) return true;
    if (! wantedTight.containsAnyOf ("0123456789") || ! shownTight.containsAnyOf ("0123456789")) return false;
    // the number is only the leading part: getFloatValue reads a prefix and ignores the rest, so "12abc" would pass as 12.
    // Split both at the end of their number and require the leftovers to agree too ("dB" for "dB", nothing for nothing).
    const auto splitNumber = [] (const juce::String& t)
    {
        int i = 0;
        if (i < t.length() && (t[i] == '+' || t[i] == '-')) ++i;
        while (i < t.length() && juce::CharacterFunctions::isDigit (t[i])) ++i;
        if (i < t.length() && t[i] == '.') { ++i; while (i < t.length() && juce::CharacterFunctions::isDigit (t[i])) ++i; }
        if (i < t.length() && (t[i] == 'e' || t[i] == 'E'))
        {
            int j = i + 1;
            if (j < t.length() && (t[j] == '+' || t[j] == '-')) ++j;
            if (j < t.length() && juce::CharacterFunctions::isDigit (t[j])) { while (j < t.length() && juce::CharacterFunctions::isDigit (t[j])) ++j; i = j; }
        }
        return std::make_pair (t.substring (0, i), t.substring (i));
    };
    const auto askedParts = splitNumber (wantedTight), saysParts = splitNumber (shownTight);
    if (askedParts.first.isEmpty() || saysParts.first.isEmpty()) return false;
    const double asked = askedParts.first.getDoubleValue(), says = saysParts.first.getDoubleValue();
    return std::isfinite (asked) && std::isfinite (says)
        && std::abs (asked - says) <= 0.001 * std::max (1.0, std::abs (says))
        && askedParts.second.equalsIgnoreCase (saysParts.second);
}

juce::var McpServer::setParameter (juce::AudioPluginInstance& instance, const juce::String& pluginName, const juce::var& a, juce::String& error)
{
    juce::String which;
    if (! nameOrIndexArg (a["parameter"], which, error, "Give 'parameter' (id, name or number from list_parameters)."))
        return {};
    juce::AudioProcessorParameter* found = nullptr;
    for (auto* p : instance.getParameters())
        if (idOf (*p).equalsIgnoreCase (which) || p->getName (64).equalsIgnoreCase (which)) { found = p; break; }
    if (found == nullptr)
        if (const auto idx = parseNonNegativeInt (which))
            found = juce::isPositiveAndBelow (*idx, instance.getParameters().size()) ? instance.getParameters()[*idx] : nullptr;
    if (found == nullptr) { error = "No setting '" + which + "' (see list_parameters)."; return {}; }
    const float previous = found->getValue();
    juce::String wantedText; // stays empty when the value came as a number: the check below is only for the text path
    float value = 0.0f;
    if (a.hasProperty ("value"))
    {
        double d = 0.0;
        if (! finiteNumber (a["value"], d) || d < 0.0 || d > 1.0)
        { error = "'value' must be a number in 0..1."; return {}; }
        value = (float) d;
    }
    else if (a["text"].isString() && a["text"].toString().isNotEmpty())
    {
        wantedText = a["text"].toString().trim();
        value = found->getValueForText (a["text"].toString());
        if (! std::isfinite (value))
        { error = "Could not parse parameter text '" + a["text"].toString() + "'."; return {}; }
        value = juce::jlimit (0.0f, 1.0f, value);
    }
    else { error = "Give 'value' (0..1) or 'text'."; return {}; }
    found->beginChangeGesture();
    found->setValueNotifyingHost (value);
    found->endChangeGesture();
    // Text is the plugin's to interpret, so the plugin's own read-out decides whether it took: JUCE's default converter reads
    // what it cannot parse (and what is out of range) as an end of the range, which would set a value nobody asked for and
    // report it as a success. Nothing is left changed when it does not match.
    if (wantedText.isNotEmpty() && ! textAsShown (found->getCurrentValueAsText(), wantedText))
    {
        const auto shownNow = found->getCurrentValueAsText(); // what the plugin read the text as, before the restore puts the old value back
        found->beginChangeGesture();
        found->setValueNotifyingHost (previous);
        found->endChangeGesture();
        error = "The plugin does not read '" + wantedText + "' as a value of '" + idOf (*found) + "' (it shows '"
                    + shownNow + "'), so nothing changed. Give 'value' as a number 0..1 (see list_parameters).";
        return {};
    }
    // A switch that chooses a model shows its name: one the user does not have would load as silence or a demo.
    if (const auto* owned = session.catalog.libraryOf (pluginName); owned != nullptr && ! juce::exactlyEqual (previous, found->getValue()) && library::indexOf (owned->missing, found->getCurrentValueAsText()) >= 0)
    {
        const auto shownNow = found->getCurrentValueAsText();
        found->beginChangeGesture();
        found->setValueNotifyingHost (previous);
        found->endChangeGesture();
        error = "The user does not have '" + shownNow + "' in " + pluginName + ", so nothing changed. list_library says what they have; if they have it after all, set_library with it in 'have'.";
        return {};
    }
    session.dirty = true;
    return object ({ { "id", idOf (*found) }, { "name", found->getName (64) }, { "value", (double) found->getValue() }, { "text", found->getCurrentValueAsText() } });
}
} // namespace olympus
