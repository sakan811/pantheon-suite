// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <pantheon/ui/Undo.h>

#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace ui
{
using Keeps = std::function<bool (const juce::String&)>; // true for a parameter a preset leaves alone (the session's own controls)

class UserPresets;

// Where a plugin keeps the name of the preset it shows, for what loads settings with their name (AbCompare): the factory one's number, and the user's own.
struct PresetNames
{
    int* program = nullptr;
    UserPresets* user = nullptr;
};

// The user's own presets of one plugin: a small XML file each in a folder of the user's, so they are there in every session and project. The factory presets stay as they
// are and are what the host's program list shows. A file holds the 0..1 value of every parameter a preset sets (all but those `keeps` names), by parameter id; one missing
// from a file (added after it was saved) goes back to its default, as in a factory preset. The name of the one last chosen is kept with the session, until a factory
// preset is chosen. Message thread only, except saveTo and loadFrom, which go where the session's state goes.
//
//   processor:  ui::UserPresets userPresets { apvts, keeps };   // after apvts; `ui::Programs` (Presets.h) has one of its own
//   editor:     ui::PresetBox lists, saves, renames and deletes them.
class UserPresets
{
public:
    static constexpr int kMaxNameChars = 40;

    explicit UserPresets (juce::AudioProcessorValueTreeState& s, Keeps keepsFn = {}) : state (s), keeps (std::move (keepsFn)) {}

    // Names the controls that are for listening, not part of a sound (a DELTA switch): a preset is saved without them, so loading it switches them off, as a factory preset does.
    Keeps listening;

    // Which preset, not only what it is called: a step of the undo history and an A/B slot hold one, and every copy follows the preset when it is renamed, and is empty
    // when it is deleted. A new preset that takes the old name is another one. Locked: a host may choose a program or load a session off the message thread while the
    // editor reads the name.
    class Name
    {
    public:
        Name() = default;
        Name (const Name& o) : preset (o.held()) {}
        Name& operator= (const Name& o)
        {
            auto p = o.held();
            const juce::ScopedLock sl (lock);
            preset = std::move (p);
            return *this;
        }
        bool operator== (const Name& o) const { return get() == o.get(); }
        juce::String get() const
        {
            const auto p = held();
            if (p == nullptr)
                return {};
            const juce::ScopedLock sl (p->lock);
            return p->text;
        }

    private:
        friend class UserPresets;
        struct Preset
        {
            juce::CriticalSection lock;
            juce::String text; // empty once it is deleted
        };
        std::shared_ptr<Preset> held() const
        {
            const juce::ScopedLock sl (lock);
            return preset;
        }

        juce::CriticalSection lock;
        std::shared_ptr<Preset> preset;
    };

    // Where a check keeps its presets instead of the user's folder: set it before the processor's presets are used.
    static juce::File& rootForChecks()
    {
        static juce::File root;
        return root;
    }

    juce::File folder() const
    {
        const auto root = rootForChecks() != juce::File() ? rootForChecks() : juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Pantheon");
        return root.getChildFile (state.processor.getName()).getChildFile ("Presets");
    }

    // Names, sorted, as the user typed them. A file that is not a preset of this plugin is not listed.
    juce::StringArray names() const
    {
        juce::StringArray list;
        for (auto& f : files())
            if (const auto name = nameIn (f); name.isNotEmpty())
                list.addIfNotAlreadyThere (name);
        list.sortNatural();
        return list;
    }

    // What a typed name becomes: trimmed, and cut where it is too long.
    static juce::String tidy (const juce::String& typed) { return typed.trim().substring (0, kMaxNameChars).trimEnd(); }

    bool exists (const juce::String& name) const { return fileOf (name) != juce::File(); }

    // Writes (or replaces) the preset called `typed` from the settings as they are, and makes it the current one. False for an empty name or a folder that cannot be written.
    bool save (const juce::String& typed)
    {
        const auto name = tidy (typed);
        if (name.isEmpty() || ! folder().createDirectory().wasOk())
            return false;
        juce::XmlElement xml (tag());
        xml.setAttribute ("name", name);
        for (auto* param : targets())
        {
            if (listening && listening (param->paramID))
                continue;
            auto* entry = xml.createNewChildElement ("P");
            entry->setAttribute ("id", param->paramID);
            entry->setAttribute ("v", (double) param->getValue());
        }
        if (! xml.writeTo (fileToWrite (name)))
            return false;
        // Joins the last undo step, so UNDO of the settings takes their name back too. Not after an UNDO (it would end the redo list) nor with no step to join
        // (UNDO would then change a name only).
        if (auto* um = state.undoManager; um == nullptr || um->canRedo() || ! um->canUndo())
            currentName = named (name);
        else
            setWithUndo (state, currentName, named (name));
        return true;
    }

    // Sets every parameter once, to its final value (the audio thread never reads a half-applied preset), as one undo step. False when the file is gone or damaged: nothing changes.
    bool apply (const juce::String& name)
    {
        const auto xml = juce::XmlDocument::parse (fileOf (name));
        if (xml == nullptr || ! xml->hasTagName (tag()))
            return false;
        std::map<juce::String, float> values;
        for (auto* p : xml->getChildWithTagNameIterator ("P"))
            if (const auto v = p->getDoubleAttribute ("v", -1.0); std::isfinite (v) && v >= 0.0)
                values[p->getStringAttribute ("id")] = (float) juce::jmin (1.0, v);
        beginUndoStep (state, "Preset");
        for (auto* param : targets())
        {
            const auto found = values.find (param->paramID);
            const float wanted = found != values.end() ? found->second : param->getDefaultValue();
            writeParameter (*param, wanted);
        }
        setWithUndo (state, currentName, named (name));
        settingsLoaded();
        return true;
    }

    // False when there is no such preset, the new name is empty or taken by another, or the file cannot be written: nothing changes.
    bool rename (const juce::String& name, const juce::String& typed)
    {
        const auto to = tidy (typed);
        const auto file = fileOf (name);
        if (to == name)
            return file != juce::File();
        const auto xml = juce::XmlDocument::parse (file);
        if (to.isEmpty() || xml == nullptr || exists (to))
            return false;
        xml->setAttribute ("name", to); // the file keeps its own name: only this attribute is read
        if (! xml->writeTo (file))
            return false;
        moveTo (name, to); // not a step of its own: the file has the new name whatever UNDO does
        return true;
    }

    // The settings stay as they are; the box goes back to the factory preset it was on.
    bool remove (const juce::String& name)
    {
        const auto file = fileOf (name);
        if (file == juce::File() || ! file.deleteFile())
            return false;
        moveTo (name, {});
        return true;
    }

    // The preset last chosen or saved; empty when a factory preset is.
    juce::String current() const { return currentName.get(); }
    Name shown() const { return currentName; } // the same, for what keeps it with settings of its own (an A/B slot)

    // The preset that goes with settings loaded some other way (an A/B slot): part of the undo step that is open. Empty when a factory preset was chosen.
    void setCurrent (const Name& name)
    {
        setWithUndo (state, currentName, name);
        settingsLoaded();
    }
    void clearCurrent() { setCurrent ({}); }

    // Goes up whenever complete settings are loaded (a preset, the other A/B slot, a session): something that listens before it sets a control (an AUTO button) keeps the
    // number it began with, and gives up when it is another by then, since its answer belongs to settings that are gone. UNDO and REDO are told by `UndoButtons::onUse`.
    int loads() const noexcept { return numLoads.load (std::memory_order_acquire); }
    void settingsLoaded() noexcept { numLoads.fetch_add (1, std::memory_order_release); }

    void saveTo (juce::ValueTree& tree) const { tree.setProperty ("userPreset", current(), nullptr); }
    void loadFrom (const juce::ValueTree& tree)
    {
        currentName = named (tree.getProperty ("userPreset", "").toString());
        settingsLoaded();
    }

    // How many files in the folder say they are presets and cannot be read, or are something else: left alone, and the box says so.
    int numUnreadable() const
    {
        int n = 0;
        for (auto& f : files())
            n += nameIn (f).isEmpty() ? 1 : 0;
        return n;
    }

private:
    // The preset called `name` now.
    Name named (const juce::String& name)
    {
        Name out;
        if (name.isEmpty())
            return out;
        const juce::ScopedLock sl (knownLock);
        auto& p = known[name];
        if (p == nullptr)
        {
            p = std::make_shared<Name::Preset>();
            p->text = name;
        }
        out.preset = p;
        return out;
    }

    // Everything that holds the preset called `from` shows `to` from now on (nothing, when it is empty), and `from` is free for another.
    void moveTo (const juce::String& from, const juce::String& to)
    {
        const auto p = named (from).held();
        const juce::ScopedLock sl (knownLock);
        known.erase (from);
        if (to.isNotEmpty())
            known[to] = p;
        const juce::ScopedLock sl2 (p->lock);
        p->text = to;
    }

    juce::String tag() const { return state.processor.getName().upToFirstOccurrenceOf (" ", false, false) + "Preset"; }

    juce::Array<juce::File> files() const { return folder().findChildFiles (juce::File::findFiles, false, "*.xml"); }

    std::vector<juce::RangedAudioParameter*> targets() const
    {
        std::vector<juce::RangedAudioParameter*> out;
        for (auto* param : state.processor.getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (param))
                if (! (keeps && keeps (ranged->paramID)))
                    out.push_back (ranged);
        return out;
    }

    // The name a preset file holds; empty when it is not one.
    juce::String nameIn (const juce::File& file) const
    {
        const auto xml = juce::XmlDocument::parse (file);
        return xml != nullptr && xml->hasTagName (tag()) ? xml->getStringAttribute ("name").trim() : juce::String(); // an old one may end in a space, where a long name was cut
    }

    // The file that holds the preset called `name`, whatever the file is called; none when there is no such preset.
    juce::File fileOf (const juce::String& name) const
    {
        if (name.isNotEmpty())
            for (auto& f : files())
                if (nameIn (f) == name)
                    return f;
        return {};
    }

    // Where to write it: its own file, or a new one. A file name holds less than a preset's name ("My bass" and "My_bass" give the same one, and so do "Bass" and "bass" on
    // a disk that ignores case), so a file that is there already belongs to something else and is left alone.
    juce::File fileToWrite (const juce::String& name) const
    {
        if (const auto own = fileOf (name); own != juce::File())
            return own;
        const auto dir = folder();
        auto stem = juce::File::createLegalFileName (name).replaceCharacter (' ', '_');
        if (stem.isEmpty())
            stem = "preset"; // a name of signs no file name may hold
        auto file = dir.getChildFile (stem + ".xml");
        for (int n = 2; file.exists(); ++n)
            file = dir.getChildFile (stem + "-" + juce::String (n) + ".xml");
        return file;
    }

    juce::AudioProcessorValueTreeState& state;
    Keeps keeps;
    Name currentName;
    juce::CriticalSection knownLock;
    std::map<juce::String, std::shared_ptr<Name::Preset>> known; // by the name each has now, in this instance's life
    std::atomic<int> numLoads { 0 };
};
} // namespace ui
