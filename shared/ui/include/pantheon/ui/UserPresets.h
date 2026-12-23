// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <pantheon/ui/Undo.h>

#include <cmath>
#include <functional>
#include <map>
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

    // Told when a preset has got another name, or none (it was deleted), so that who keeps a name with settings of its own (an A/B slot) does not come back with one
    // that is another preset's by then.
    std::function<void (const juce::String& from, const juce::String& to)> onRenamed;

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
        forgetRename (name);
        // Joins the last undo step, so UNDO of the settings takes their name back too. Not after an UNDO (it would end the redo list) nor with no step to join
        // (UNDO would then change a name only).
        if (auto* um = state.undoManager; um == nullptr || um->canRedo() || ! um->canUndo())
            currentName = name;
        else
            setWithUndo (state, currentName, Name (name));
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
        forgetRename (name); // it exists: another instance may have used the old name again
        beginUndoStep (state, "Preset");
        for (auto* param : targets())
        {
            const auto found = values.find (param->paramID);
            const float wanted = found != values.end() ? found->second : param->getDefaultValue();
            if (std::abs (param->getValue() - wanted) > 1.0e-6f)
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost (wanted);
                param->endChangeGesture();
            }
        }
        setWithUndo (state, currentName, Name (name));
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
        if (current() == name)
            currentName = Name (to); // not a step of its own: the file has the new name whatever UNDO does
        {
            const juce::ScopedLock sl (renameLock);
            renamed.erase (to);
            renamed[name] = to;
        }
        if (onRenamed)
            onRenamed (name, to);
        return true;
    }

    // The settings stay as they are; the box goes back to the factory preset it was on.
    bool remove (const juce::String& name)
    {
        const auto file = fileOf (name);
        if (file == juce::File() || ! file.deleteFile())
            return false;
        if (name == current())
            currentName = Name();
        if (onRenamed)
            onRenamed (name, {});
        return true;
    }

    // The preset last chosen or saved; empty when a factory preset is. A step of the undo history may still hold a name from before a rename: it is followed to the new one.
    juce::String current() const
    {
        auto name = currentName.get();
        const juce::ScopedLock sl (renameLock);
        for (size_t i = 0; i < renamed.size(); ++i)
            if (const auto it = renamed.find (name); it != renamed.end())
                name = it->second;
        return name;
    }

    // The name that goes with settings loaded some other way (an A/B slot): part of the undo step that is open. Empty when a factory preset was chosen.
    void setCurrent (const juce::String& name) { setWithUndo (state, currentName, Name (name)); }
    void clearCurrent() { setCurrent ({}); }

    void saveTo (juce::ValueTree& tree) const { tree.setProperty ("userPreset", current(), nullptr); }
    void loadFrom (const juce::ValueTree& tree) { currentName = tree.getProperty ("userPreset", "").toString(); }

    // How many files in the folder say they are presets and cannot be read, or are something else: left alone, and the box says so.
    int numUnreadable() const
    {
        int n = 0;
        for (auto& f : files())
            n += nameIn (f).isEmpty() ? 1 : 0;
        return n;
    }

private:
    // A host may choose a program or load a session off the message thread while the editor reads the name.
    class Name
    {
    public:
        Name() = default;
        Name (const juce::String& t) : text (t) {}
        Name (const Name& o) : text (o.get()) {}
        Name& operator= (const Name& o)
        {
            const auto t = o.get();
            const juce::ScopedLock sl (lock);
            text = t;
            return *this;
        }
        bool operator== (const Name& o) const { return get() == o.get(); }
        juce::String get() const
        {
            const juce::ScopedLock sl (lock);
            return text;
        }

    private:
        juce::CriticalSection lock;
        juce::String text;
    };

    void forgetRename (const juce::String& name)
    {
        const juce::ScopedLock sl (renameLock);
        renamed.erase (name);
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
    juce::CriticalSection renameLock;
    std::map<juce::String, juce::String> renamed; // old name -> new one, in this instance's life
};
} // namespace ui
