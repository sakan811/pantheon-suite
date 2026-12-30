// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// What every plugin's UiCheck asks of the kit's user presets, UNDO / REDO and A / B as that plugin has wired them (Presets.h, UserPresets.h, Undo.h, AbCompare.h).
// The plugin's own `check` counts and prints; only what is the same in all of them is here.

#include <pantheon/ui/AbCompare.h>
#include <pantheon/ui/Presets.h>
#include <pantheon/ui/Undo.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace ui::checks
{
using Check = std::function<void (bool, const juce::String&)>;

// Presets go to a folder of the check's own while it lives: a check never reads or writes the user's.
struct PresetSandbox
{
    PresetSandbox() : folder (juce::File::createTempFile ("presets")) { UserPresets::rootForChecks() = folder; }
    ~PresetSandbox()
    {
        folder.deleteRecursively();
        UserPresets::rootForChecks() = juce::File();
    }
    const juce::File folder;
};

inline std::vector<float> settingsOf (juce::AudioProcessor& p)
{
    std::vector<float> out;
    for (auto* param : p.getParameters())
        out.push_back (param->getValue());
    return out;
}

inline bool same (const std::vector<float>& a, const std::vector<float>& b)
{
    bool ok = a.size() == b.size();
    for (size_t i = 0; ok && i < a.size(); ++i)
        ok = std::abs (a[i] - b[i]) < 1.0e-4f;
    return ok;
}

inline void move (juce::AudioProcessorValueTreeState& s, const juce::String& pid, float normalised)
{
    auto* p = s.getParameter (pid);
    p->beginChangeGesture();
    p->setValueNotifyingHost (normalised);
    p->endChangeGesture();
}

inline juce::String itemText (const juce::ComboBox& box, int itemId)
{
    const int index = box.indexOfItemId (itemId);
    return index >= 0 ? box.getItemText (index) : juce::String();
}

// How often each parameter was written.
struct WriteCount : juce::AudioProcessorParameter::Listener
{
    explicit WriteCount (juce::AudioProcessor& p) : processor (p), writes ((size_t) p.getParameters().size())
    {
        for (auto* param : processor.getParameters())
            param->addListener (this);
    }
    ~WriteCount() override
    {
        for (auto* param : processor.getParameters())
            param->removeListener (this);
    }
    void parameterValueChanged (int index, float) override { ++writes[(size_t) index]; }
    void parameterGestureChanged (int, bool) override {}
    int most() const { return *std::max_element (writes.begin(), writes.end()); }

    juce::AudioProcessor& processor;
    std::vector<int> writes;
};

// `set` is a continuous parameter that presets set; `kept` is one they leave alone (empty when there is none).
template <class Processor, class Editor>
void userPresets (const Check& check, const std::function<UserPresets& (Processor&)>& presetsOf, const std::function<PresetBox& (Editor&)>& boxOf, const juce::String& set, const juce::String& kept)
{
    const auto owned = std::make_unique<Processor>(); // not on the stack: an engine can be larger than what is left of it
    auto& q = *owned;
    q.setPlayConfigDetails (2, 2, 48000.0, 512);
    q.prepareToPlay (48000.0, 512);
    auto& mine = presetsOf (q);
    mine.folder().deleteRecursively();
    const auto window = std::make_unique<Editor> (q);
    auto& editor = *window;
    auto& box = boxOf (editor);

    juce::String typed, said;
    bool agrees = true;
    int asked = 0;
    box.askName = [&] (const juce::String&, const juce::String&, std::function<void (juce::String)> done) { done (typed); };
    box.askYes = [&] (const juce::String&, const juce::String&, std::function<void()> done)
    {
        ++asked;
        if (agrees)
            done();
    };
    box.report = [&] (const juce::String& text) { said = text; };
    const auto at = [&] (const juce::String& pid) { return q.apvts.getParameter (pid)->getValue(); };
    const auto near = [] (float a, float b) { return std::abs (a - b) < 1.0e-3f; };
    const auto idOf = [&] (const juce::String& name) { return PresetBox::kUserBase + 1 + mine.names().indexOf (name); };
    const auto saveAs = [&] (const char* name) { typed = name; said = {}; box.choose (PresetBox::kSaveId); };

    check (box.getNumItems() == q.getNumPrograms() + 1 && itemText (box, PresetBox::kSaveId).startsWith ("Save current") && box.getSelectedId() == q.getCurrentProgram() + 1,
           "the preset box lists the factory presets, then SAVE, and shows the current one");

    int most = 0, before0 = q.apvts.state.getNumProperties();
    juce::MemoryBlock firstSave;
    q.getStateInformation (firstSave);
    check (q.apvts.state.getNumProperties() == before0, "saving the session writes nothing into the live state (a host may save on any thread)");
    move (q.apvts, set, 0.31f); // a plugin whose one factory preset is its defaults would otherwise have nothing to write
    for (int i = q.getNumPrograms(); --i >= 0;)
    {
        const WriteCount count (q);
        q.setCurrentProgram (i);
        most = juce::jmax (most, count.most());
    }
    check (most == 1, "a factory preset writes each parameter once at most, never its default first (" + juce::String (most) + ")");

    // Save, change, load.
    q.setCurrentProgram (q.getNumPrograms() - 1);
    for (auto* param : q.getParameters()) // a factory preset may switch a listening aid on; the user's leave them out (checked below)
        if (auto* aid = dynamic_cast<juce::RangedAudioParameter*> (param); aid != nullptr && mine.listening && mine.listening (aid->paramID))
            move (q.apvts, aid->paramID, aid->getDefaultValue());
    move (q.apvts, set, 0.31f);
    const float first = at (set); // a stepped parameter snaps
    const auto saved = settingsOf (q);
    saveAs ("  My first / one ");
    check (mine.names() == juce::StringArray { "My first / one" } && mine.current() == "My first / one" && box.getText() == "My first / one" && said.isEmpty(),
           "a preset is saved under the name typed (trimmed, any characters) and shown in the box");
    move (q.apvts, set, 0.83f);
    if (kept.isNotEmpty())
        move (q.apvts, kept, at (kept) < 0.5f ? 1.0f : 0.0f);
    const float keptNow = kept.isNotEmpty() ? at (kept) : 0.0f;
    saveAs ("Second");
    box.choose (idOf ("My first / one"));
    check (near (at (set), first) && mine.current() == "My first / one" && (kept.isEmpty() || near (at (kept), keptNow)),
           kept.isEmpty() ? "choosing it brings its settings back" : "choosing it brings its settings back and leaves " + kept + " alone");
    if (kept.isEmpty())
        check (same (settingsOf (q), saved), "... every one of them");

    // One undo step, name and settings.
    if (q.apvts.undoManager != nullptr)
    {
        flushUndo (q.apvts);
        q.apvts.undoManager->undo();
        box.sync();
        check (! near (at (set), first) && box.getText() == "Second", "UNDO takes back the settings and the name in one step");
        q.apvts.undoManager->redo();
        box.sync();
        check (near (at (set), first) && box.getText() == "My first / one", "... and REDO brings both again");
        beginUndoStep (q.apvts);
        move (q.apvts, set, 0.83f);
        agrees = true;
        saveAs ("Second");
        flushUndo (q.apvts);
        q.apvts.undoManager->undo();
        box.sync();
        check (near (at (set), first) && box.getText() == "My first / one", "UNDO of a change that was then saved takes the name back with it");
    }

    // Nothing is replaced unasked.
    move (q.apvts, set, 0.52f);
    const float replaced = at (set);
    agrees = false;
    asked = 0;
    saveAs ("Second");
    box.choose (idOf ("Second"));
    check (asked == 1 && ! near (at (set), replaced), "saving under a name in use asks first, and Cancel keeps the old preset");
    move (q.apvts, set, 0.52f);
    agrees = true;
    saveAs ("Second");
    move (q.apvts, set, 0.05f);
    box.choose (idOf ("Second"));
    check (asked == 2 && near (at (set), replaced) && mine.names().size() == 2, "... and Replace writes the new settings into it");
    saveAs ("   ");
    check (said.isNotEmpty() && mine.names().size() == 2, "an empty name is refused with a message");

    // Rename.
    typed = "My first / one";
    said = {};
    box.choose (PresetBox::kRenameId);
    check (said.contains ("already") && mine.names().size() == 2 && mine.current() == "Second", "a rename to a name in use is refused with a message");
    typed = "Third";
    said = {};
    box.choose (PresetBox::kRenameId);
    check (said.isEmpty() && mine.names() == juce::StringArray { "My first / one", "Third" } && box.getText() == "Third", "a preset is renamed, and the box follows");

    // The session.
    juce::MemoryBlock state;
    q.getStateInformation (state);
    {
        const auto opened = std::make_unique<Processor>();
        auto& other = *opened;
        other.setStateInformation (state.getData(), (int) state.getSize());
        const auto second = std::make_unique<Editor> (other);
        auto& there = *second;
        check (presetsOf (other).current() == "Third" && boxOf (there).getText() == "Third" && near (other.apvts.getParameter (set)->getValue(), replaced),
               "the chosen user preset is saved with the session");
        boxOf (there).choose (1);
        check (presetsOf (other).current().isEmpty() && boxOf (there).getSelectedId() == 1, "choosing a factory preset clears it");
    }

    // A host may write any number to a switch, and shows it. A session brings back the 0 or 1 it was saved with, not a number that only means the same.
    {
        const auto fresh = std::make_unique<Processor>();
        juce::Array<juce::AudioProcessorParameter*> switches;
        for (auto* param : fresh->getParameters())
            if (param->isBoolean())
                switches.add (param);
        juce::StringArray left;
        for (const float saved : { 1.0f, 0.0f })
        {
            for (auto* param : switches)
                param->setValueNotifyingHost (saved);
            juce::MemoryBlock session;
            fresh->getStateInformation (session);
            for (auto* param : switches)
                param->setValueNotifyingHost (saved > 0.5f ? 0.8f : 0.2f);
            fresh->setStateInformation (session.getData(), (int) session.getSize());
            for (auto* param : switches)
                if (param->getValue() < saved || param->getValue() > saved)
                    left.add (param->getName (40) + " " + juce::String (param->getValue(), 2));
        }
        check (left.isEmpty(), "a session brings back all " + juce::String (switches.size()) + " switches as the 0 or 1 it was saved with" + (left.isEmpty() ? juce::String() : ": " + left.joinIntoString (", ")));
    }

    // A file that is damaged or gone.
    juce::File file;
    for (auto& f : mine.folder().findChildFiles (juce::File::findFiles, false, "*.xml"))
        if (f.loadFileAsString().contains ("My first"))
            file = f;
    const auto good = file.loadFileAsString();
    const int firstId = idOf ("My first / one");
    file.replaceWithText (good.substring (0, good.length() / 2));
    const auto before = settingsOf (q);
    said = {};
    box.choose (firstId);
    check (said.isNotEmpty() && same (settingsOf (q), before) && mine.current() == "Third", "a preset whose file was damaged is refused with a message and changes nothing");
    check (box.getNumItems() == q.getNumPrograms() + 5 && itemText (box, PresetBox::kUnreadableId).contains ("cannot be read") && ! box.isItemEnabled (PresetBox::kUnreadableId),
           "... it is no longer listed, and the menu says that a file cannot be read");
    typed = "My first / one";
    box.choose (PresetBox::kSaveId);
    check (file.loadFileAsString() == good.substring (0, good.length() / 2) && mine.names().size() == 2, "... and saving under its name leaves that file alone");

    // Delete.
    asked = 0;
    agrees = false;
    box.choose (PresetBox::kDeleteId);
    check (asked == 1 && mine.names().size() == 2, "DELETE asks first");
    agrees = true;
    const auto kept2 = settingsOf (q);
    box.choose (PresetBox::kDeleteId);
    check (mine.names() == juce::StringArray { "Third" } && mine.current().isEmpty() && box.getSelectedId() == q.getCurrentProgram() + 1 && same (settingsOf (q), kept2),
           "... then removes the file, leaves the settings, and the box goes back to the factory preset");

    // Another instance: a name that was given away here and used again there is that preset, not the renamed one.
    mine.folder().deleteRecursively();
    saveAs ("One");
    typed = "Two";
    box.choose (PresetBox::kRenameId);
    {
        const auto elsewhere = std::make_unique<Processor>();
        check (presetsOf (*elsewhere).save ("One"), "(another instance saves a preset under the old name)");
    }
    box.sync();
    box.choose (PresetBox::kSaveId); // reads the list again, as opening the menu does
    box.choose (idOf ("One"));
    check (mine.current() == "One" && box.getText() == "One", "a preset saved elsewhere under a name that was renamed here is shown as itself");

    // The same in one instance: after a rename, a new preset takes the old name, and UNDO goes back to the renamed one.
    mine.folder().deleteRecursively();
    move (q.apvts, set, 0.31f);
    saveAs ("One");
    typed = "Two";
    box.choose (PresetBox::kRenameId);
    beginUndoStep (q.apvts); // the next change is a step of its own, as it is with a pause before it
    move (q.apvts, set, 0.83f);
    saveAs ("One");
    check (mine.current() == "One", "(a new preset under the name that was given away)");
    q.apvts.undoManager->undo();
    check (mine.current() == "Two", "UNDO goes back to the renamed preset, not to the one that has its old name now");
    saveAs ("One");

    // An older step still: the one that loaded the preset before it was renamed or deleted, with another preset under its old name by now.
    for (const bool renames : { true, false })
    {
        mine.folder().deleteRecursively();
        move (q.apvts, set, 0.31f);
        saveAs ("Old");
        beginUndoStep (q.apvts);
        q.setCurrentProgram (0);
        box.choose (idOf ("Old"));
        typed = "New";
        box.choose (renames ? PresetBox::kRenameId : PresetBox::kDeleteId);
        beginUndoStep (q.apvts);
        move (q.apvts, set, 0.83f);
        saveAs ("Old");
        for (int i = 0; i < 3; ++i) // the new one, the second load, the factory preset
        {
            flushUndo (q.apvts);
            q.apvts.undoManager->undo();
        }
        check (near (at (set), first) && mine.current() == (renames ? "New" : ""), juce::String ("UNDO of an older step names the preset that was ") + (renames ? "renamed" : "deleted") + ", not the new one under its old name (" + mine.current() + ")");
    }
    mine.folder().deleteRecursively();
    saveAs ("One");

    // A / B: the user's own preset is shown in the slot it was chosen in, and Rename and Delete then act on that one.
    q.ab.select (1);
    q.setCurrentProgram (0);
    q.ab.select (0);
    box.sync();
    check (mine.current() == "One" && box.getText() == "One", "A shows the user's own preset again after a factory one in B");
    q.ab.select (1);
    box.sync();
    check (mine.current().isEmpty() && box.getSelectedId() == 1, "... and B the factory one");

    // What happens in B to the preset that A holds: A follows it, also when its old name is used again.
    box.choose (PresetBox::kSaveId); // reads the list again, as opening the menu does
    box.choose (idOf ("One"));
    typed = "Moved";
    box.choose (PresetBox::kRenameId);
    beginUndoStep (q.apvts);
    move (q.apvts, set, 0.83f);
    saveAs ("One");
    q.ab.select (0);
    check (mine.current() == "Moved", "a preset renamed in B, and its old name used again: A shows the renamed one (" + mine.current() + ")");
    q.apvts.undoManager->undo();
    check (mine.current() == "One" && q.ab.active() == 1, "... UNDO of the switch shows B's");
    q.apvts.undoManager->redo();
    check (mine.current() == "Moved" && q.ab.active() == 0, "... and REDO A's");
    q.ab.select (1);
    check (mine.remove ("Moved") && mine.save ("Moved"), "(deleted in B, and another saved under its name)");
    q.ab.select (0);
    check (mine.current().isEmpty(), "a preset deleted in B is not what A is called, though another has its name");

    // The settings for listening only are not part of it.
    if (mine.listening)
        for (auto* param : q.getParameters())
            if (auto* aid = dynamic_cast<juce::RangedAudioParameter*> (param); aid != nullptr && mine.listening (aid->paramID))
            {
                move (q.apvts, aid->paramID, 1.0f);
                saveAs ("One");
                box.choose (idOf ("One"));
                check (near (aid->getValue(), aid->getDefaultValue()), "a preset saved with " + aid->paramID + " on does not switch it on");
                move (q.apvts, aid->paramID, 1.0f);
                q.ab.select (1 - q.ab.active());
                check (near (aid->getValue(), 1.0f), "A / B leaves " + aid->paramID + " as it is");
                move (q.apvts, aid->paramID, aid->getDefaultValue());
                q.ab.select (1 - q.ab.active());
                check (near (aid->getValue(), aid->getDefaultValue()), "... on the way back too");
            }

    // The folder cannot be made: a file is in its place.
    mine.folder().deleteRecursively();
    mine.folder().replaceWithText ("in the way");
    saveAs ("Nowhere");
    check (said.contains ("could not be written") && mine.folder().loadFileAsString() == "in the way", "a preset that cannot be written is refused with a message, and what is in the way is left alone");
    mine.folder().deleteFile();
}

// UNDO / REDO and A / B in an editor that has both: where they sit, and that they work through the plugin's processor and its saved state.
template <class Processor, class Editor>
void undoAndAb (const Check& check, const juce::String& set)
{
    const auto owned = std::make_unique<Processor>(); // not on the stack: an engine can be larger than what is left of it
    auto& q = *owned;
    q.setPlayConfigDetails (2, 2, 48000.0, 512);
    q.prepareToPlay (48000.0, 512);
    const auto window = std::make_unique<Editor> (q);
    auto& editor = *window;
    auto& undo = editor.undoControls();
    auto& ab = editor.abControls();

    bool clear = undo.isVisible() && ab.isVisible();
    for (auto* mine : std::initializer_list<juce::Component*> { &undo, &ab })
        for (auto* c : editor.getChildren())
            if (c != mine && c->isVisible() && ! c->getBounds().isEmpty() && dynamic_cast<juce::TooltipWindow*> (c) == nullptr)
                if (c->getBounds().intersects (mine->getBounds()))
                {
                    clear = false;
                    check (false, "UNDO / REDO or A / B overlaps \"" + c->getName() + "\" at " + c->getBounds().toString());
                }
    check (clear && editor.getLocalBounds().contains (undo.getBounds()) && editor.getLocalBounds().contains (ab.getBounds()), "UNDO / REDO and A / B are in the editor and overlap nothing");

    const auto at = [&] { return q.apvts.getParameter (set)->getValue(); };
    const auto near = [] (float a, float b) { return std::abs (a - b) < 1.0e-3f; };
    const auto fresh = settingsOf (q);
    const auto fromKeys = [&] (int code, int mods) { return undo.handleKey (juce::KeyPress (code, juce::ModifierKeys (mods), 0)); };

    beginUndoStep (q.apvts);
    move (q.apvts, set, 0.31f);
    const float a = at();
    flushUndo (q.apvts);
    check (fromKeys ('Z', juce::ModifierKeys::commandModifier) && same (settingsOf (q), fresh), "Cmd+Z takes a change back");
    check (fromKeys ('Z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier) && near (at(), a), "... and Shift+Cmd+Z brings it again");
    const auto before = settingsOf (q);
    q.setCurrentProgram (q.getNumPrograms() - 1);
    const bool moved = ! same (settingsOf (q), before);
    undo.undo();
    check (moved && same (settingsOf (q), before) && q.getCurrentProgram() == 0, "a preset is one UNDO step, its name included");

    ab.button (1).onClick();
    beginUndoStep (q.apvts);
    move (q.apvts, set, 0.83f);
    const float b = at();
    ab.button (0).onClick();
    check (near (at(), a) && q.ab.active() == 0, "A brings back what was set in A");
    ab.button (1).onClick();
    check (near (at(), b) && q.ab.active() == 1, "... and B what was set in B");
    juce::MemoryBlock state;
    q.getStateInformation (state);
    const auto opened = std::make_unique<Processor>();
    auto& other = *opened;
    other.setStateInformation (state.getData(), (int) state.getSize());
    check (other.ab.active() == 1 && near (other.apvts.getParameter (set)->getValue(), b), "a session keeps the active slot and its settings");
    undo.undo();
    check (near (at(), a) && q.ab.active() == 0, "UNDO takes back the switch, the slot with it");

    // The preset's name goes with its slot: a preset chosen in B is not what A is called.
    const int last = q.getNumPrograms() - 1;
    q.setCurrentProgram (0);
    ab.button (1).onClick();
    q.setCurrentProgram (last);
    ab.button (0).onClick();
    const int inA = q.getCurrentProgram();
    ab.button (1).onClick();
    check (last > 0 && inA == 0 && q.getCurrentProgram() == last, "A and B each show the preset chosen in them (" + juce::String (inA) + ", " + juce::String (q.getCurrentProgram()) + ")");
    undo.undo();
    check (q.getCurrentProgram() == 0 && q.ab.active() == 0, "... and UNDO of the switch brings the name back with the settings");
}
} // namespace ui::checks
