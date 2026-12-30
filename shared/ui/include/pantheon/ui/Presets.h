// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <pantheon/ui/Undo.h>
#include <pantheon/ui/UserPresets.h>

#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace ui
{
// Presets for a plugin whose parameters are all in one AudioProcessorValueTreeState: what a preset is, how it is applied, the part of the processor that
// holds "the current program", and the box that chooses one. The settings, the names and the one-line purposes are the plugin's; this is only the mechanism.
//
//   processor:  ui::Programs programs { apvts, myPresets(), keeps };   // after apvts
//               int getNumPrograms() override { return programs.count(); }   int getCurrentProgram() override { return programs.current(); }
//               void setCurrentProgram (int i) override { programs.set (i); }   const juce::String getProgramName (int i) override { return programs.name (i); }
//               void setCurrentProgram begins an undo step first when the plugin has UNDO.   programs.user holds the user's own presets (UserPresets.h).
//               getStateInformation: programs.saveTo (state) on the copy apvts.copyState() gives (the host may save on any thread: never write into the live tree);   setStateInformation: ui::loadSession (apvts, tree), then programs.loadFrom (apvts.state).
//   editor:     ui::PresetBox presetBox { processor, processor.programs.user, myPresets(), "what is kept" };   call presetBox.sync() from the timer.
struct Preset
{
    const char* name;
    std::vector<std::pair<juce::String, float>> values; // parameter id, real value (not 0..1); everything not listed goes back to its default
    const char* purpose;                                 // one line: what it is for, and what it is not
};

// Writes the listed values, and the default of every other parameter that `keeps` does not name. Each parameter is written once, to its final value: the audio thread and
// recorded automation never see the defaults in between.
inline void writeSettings (juce::AudioProcessorValueTreeState& state, const std::vector<std::pair<juce::String, float>>& values, const Keeps& keeps = {})
{
    std::map<juce::String, float> wanted;
    for (auto& [pid, value] : values) // a later value of the same parameter wins
        if (auto* param = state.getParameter (pid))
            wanted[pid] = param->convertTo0to1 (value);
    for (auto* param : state.processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (param))
        {
            if (const auto found = wanted.find (ranged->paramID); found != wanted.end()) // one that `keeps` names too: the preset sets it on purpose
                writeParameter (*ranged, found->second);
            else if (! (keeps && keeps (ranged->paramID)))
                writeParameter (*ranged, ranged->getDefaultValue());
        }
}

// Loads a saved session into the parameters: what setStateInformation calls in place of replaceState(). A switch holds the very number a host wrote to it, 0.8 say, and
// replaceState() leaves it there when the session's 1 means the same; the host would then show a number that was not saved.
inline void loadSession (juce::AudioProcessorValueTreeState& state, const juce::ValueTree& saved)
{
    state.replaceState (saved);
    for (auto* param : state.processor.getParameters())
        if (param->isBoolean())
            if (const float value = param->getValue(), whole = value >= 0.5f ? 1.0f : 0.0f; value < whole || value > whole)
                param->setValueNotifyingHost (whole);
}

inline void applyPreset (juce::AudioProcessorValueTreeState& state, const std::vector<Preset>& list, int index, const Keeps& keeps = {})
{
    if (juce::isPositiveAndBelow (index, (int) list.size()))
        writeSettings (state, list[(size_t) index].values, keeps);
}

class Programs
{
public:
    Programs (juce::AudioProcessorValueTreeState& s, const std::vector<Preset>& presetList, Keeps keepsFn = {})
        : user (s, keepsFn), state (s), list (presetList), keeps (std::move (keepsFn)) {}

    int count() const { return (int) list.size(); }
    int current() const { return currentIndex; }
    PresetNames shown() { return { &currentIndex, &user }; } // for AbCompare
    juce::String name (int index) const { return juce::isPositiveAndBelow (index, count()) ? juce::String (list[(size_t) index].name) : juce::String(); }
    void set (int index)
    {
        if (! juce::isPositiveAndBelow (index, count()))
            return;
        applyPreset (state, list, index, keeps);
        setWithUndo (state, currentIndex, index); // UNDO brings back the name with the settings
        user.clearCurrent();
    }
    // The chosen preset is kept with the session, so the box shows it again when the session is opened (the settings themselves are parameters).
    void saveTo (juce::ValueTree& tree) const
    {
        tree.setProperty ("program", currentIndex, nullptr);
        user.saveTo (tree);
    }
    void loadFrom (const juce::ValueTree& tree)
    {
        currentIndex = juce::jlimit (0, std::max (count() - 1, 0), (int) tree.getProperty ("program", 0));
        user.loadFrom (tree);
    }

    UserPresets user;

private:
    juce::AudioProcessorValueTreeState& state;
    const std::vector<Preset>& list;
    Keeps keeps;
    int currentIndex = 0;
};

// A box whose menu acts on the item already shown too: a plain ComboBox says nothing when it is chosen again, so a preset could not be loaded afresh after a change.
class RechooseBox : public juce::ComboBox
{
public:
    // What choosing `itemId` in the menu does: `onChange` is called, whether or not it was the item shown.
    void choose (int itemId)
    {
        if (itemId != getSelectedId())
            setSelectedId (itemId, juce::sendNotificationSync);
        else if (onChange)
            onChange();
    }

    void showPopup() override
    {
        armShownItem();
        juce::ComboBox::showPopup();
    }

    // Gives the menu item that is shown now something to do when it is chosen (public for the checks, which cannot open a menu without a display).
    void armShownItem()
    {
        // An item's own action runs after the box has dealt with the choice, which for the item shown is to do nothing.
        for (juce::PopupMenu::MenuItemIterator it (*getRootMenu(), true); it.next();)
        {
            auto& item = it.getItem();
            item.action = nullptr;
            if (item.itemID != 0 && item.itemID == getSelectedId())
                item.action = [box = juce::Component::SafePointer<RechooseBox> (this), id = item.itemID] { if (box != nullptr) box->choose (id); };
        }
    }
};

// The box that chooses a preset: the factory ones, the user's own, and what can be done with those (save, rename, delete). Its tooltip says what is kept and what the
// chosen one is for. The list is read again when the menu opens, so a preset saved in another instance is there.
class PresetBox : public RechooseBox
{
public:
    // Item ids: 1 .. N are the factory presets.
    static constexpr int kUserBase = 1000, kSaveId = 9001, kRenameId = 9002, kDeleteId = 9003, kUnreadableId = 9004;

    // `list` is the plugin's factory presets: anything with a `name`, and a `purpose` if it has one.
    template <class List>
    PresetBox (juce::AudioProcessor& p, UserPresets& userPresets, const List& list, juce::String whatIsKept) : processor (p), users (userPresets), kept (std::move (whatIsKept))
    {
        for (const auto& preset : list)
        {
            factoryNames.add (preset.name);
            purposes.add (purposeOf (preset, 0));
        }
        onChange = [this] { chosen (getSelectedId()); };

        askName = [this] (const juce::String& title, const juce::String& initial, std::function<void (juce::String)> done) { openNameWindow (title, initial, std::move (done)); };
        askYes = [this] (const juce::String& question, const juce::String& yes, std::function<void()> done)
        {
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Presets", question, yes, "Cancel", this,
                                                juce::ModalCallbackFunction::create ([done = std::move (done)] (int result) { if (result != 0) done(); }));
        };
        report = [this] (const juce::String& text) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Presets", text, "OK", this); };
        fill();
    }

    // The editor's timer calls this: a host can change the program too, and UNDO the user preset.
    void sync()
    {
        if (key() != shownKey)
            fill();
    }

    void showPopup() override
    {
        fill();
        RechooseBox::showPopup();
    }

    // The next (+1) or the previous (-1) preset of the list, round its ends: the factory ones, then the user's own.
    void step (int by)
    {
        fill();
        const int factory = factoryNames.size(), total = factory + userNames.size();
        if (total == 0)
            return;
        const int id = getSelectedId();
        const int from = id > kUserBase ? factory + id - kUserBase - 1 : id > 0 ? id - 1 : processor.getCurrentProgram(); // no id: the user's preset has lost its file
        const int to = juce::negativeAwareModulo (from + by, total);
        choose (to < factory ? to + 1 : kUserBase + 1 + to - factory);
    }

    // How it asks and tells (a check answers for the user: it has no window to click in).
    std::function<void (const juce::String& title, const juce::String& initial, std::function<void (juce::String)> done)> askName;
    std::function<void (const juce::String& question, const juce::String& yes, std::function<void()> done)> askYes;
    std::function<void (const juce::String& text)> report;

private:
    // The kit is C++17: the first one is taken when there is a `purpose`.
    template <class Item>
    static auto purposeOf (const Item& preset, int) -> decltype (juce::String (preset.purpose)) { return preset.purpose; }
    template <class Item>
    static juce::String purposeOf (const Item&, long) { return {}; }

    void chosen (int itemId)
    {
        const auto now = users.current();
        if (itemId >= 1 && itemId <= factoryNames.size())
            processor.setCurrentProgram (itemId - 1);
        else if (juce::isPositiveAndBelow (itemId - kUserBase - 1, userNames.size()))
        {
            if (const auto name = userNames[itemId - kUserBase - 1]; ! users.apply (name))
                report ("The preset \"" + name + "\" cannot be read: its file is gone or damaged. Nothing was changed.");
        }
        else if (itemId == kSaveId)
            askName ("Save preset", now, later ([] (PresetBox& box, const juce::String& typed) { box.saveAs (UserPresets::tidy (typed)); }));
        else if (itemId == kRenameId)
            askName ("Rename preset", now, later ([now] (PresetBox& box, const juce::String& typed) { box.renameTo (now, UserPresets::tidy (typed)); }));
        else if (itemId == kDeleteId)
            askYes ("Delete the preset \"" + now + "\"? Its file is removed for every session. The settings stay as they are.", "Delete",
                    [box = juce::Component::SafePointer<PresetBox> (this), now]
                    {
                        if (box == nullptr)
                            return;
                        if (! box->users.remove (now))
                            box->report ("The preset \"" + now + "\" could not be deleted: its file is gone or protected.");
                        box->fill();
                    });
        fill(); // an action is not a preset: what is loaded is shown again
    }

    // An answer that comes when the editor may be gone.
    template <class Action>
    std::function<void (juce::String)> later (Action action)
    {
        return [box = juce::Component::SafePointer<PresetBox> (this), action] (juce::String typed)
        {
            if (box != nullptr)
                action (*box, typed);
        };
    }

    void saveAs (const juce::String& name)
    {
        if (name.isEmpty())
            return report ("A preset needs a name. Nothing was saved.");
        const auto write = [box = juce::Component::SafePointer<PresetBox> (this), name]
        {
            if (box == nullptr)
                return;
            if (! box->users.save (name))
                box->report ("The preset could not be written to " + box->users.folder().getFullPathName() + ".");
            box->fill();
        };
        if (users.exists (name))
            askYes ("There is already a preset called \"" + name + "\". Replace it with the settings as they are now?", "Replace", write);
        else
            write();
    }

    void renameTo (const juce::String& from, const juce::String& name)
    {
        if (name.isEmpty())
            return report ("A preset needs a name. Nothing was changed.");
        if (name != from && users.exists (name))
            return report ("There is already a preset called \"" + name + "\". Nothing was changed.");
        if (! users.rename (from, name))
            report ("The preset \"" + from + "\" could not be renamed: its file is gone or cannot be written.");
        fill();
    }

    void openNameWindow (const juce::String& title, const juce::String& initial, std::function<void (juce::String)> done)
    {
        auto* window = new juce::AlertWindow (title, "Name for the preset.", juce::MessageBoxIconType::NoIcon, this);
        window->addTextEditor ("name", initial, "");
        window->getTextEditor ("name")->setInputRestrictions (UserPresets::kMaxNameChars); // cut where it is seen, not when it is saved
        window->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        window->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        window->enterModalState (true, juce::ModalCallbackFunction::create ([window, done = std::move (done)] (int result)
                                                                             {
                                                                                 if (result == 1)
                                                                                     done (window->getTextEditorContents ("name"));
                                                                             }),
                                 true);
    }

    juce::String key() const { return juce::String (processor.getCurrentProgram()) + "|" + users.current(); }

    void fill()
    {
        userNames = users.names();
        clear (juce::dontSendNotification);
        for (int i = 0; i < factoryNames.size(); ++i)
            addItem (factoryNames[i], i + 1);
        if (! userNames.isEmpty())
        {
            addSeparator();
            addSectionHeading ("User");
            for (int i = 0; i < userNames.size(); ++i)
                addItem (userNames[i], kUserBase + i + 1);
        }
        if (const int bad = users.numUnreadable(); bad > 0)
        {
            addItem (bad == 1 ? juce::String ("(1 preset file cannot be read)") : "(" + juce::String (bad) + " preset files cannot be read)", kUnreadableId);
            setItemEnabled (kUnreadableId, false);
        }
        addSeparator();
        addItem ("Save current settings as...", kSaveId);
        const auto now = users.current();
        const int index = userNames.indexOf (now);
        if (index >= 0)
        {
            addItem ("Rename \"" + now + "\"...", kRenameId);
            addItem ("Delete \"" + now + "\"...", kDeleteId);
        }
        if (now.isNotEmpty() && index < 0)
            setText ("(file gone) " + now, juce::dontSendNotification); // the settings are still its own: no factory preset is what is loaded
        else
            setSelectedId (index >= 0 ? kUserBase + index + 1 : processor.getCurrentProgram() + 1, juce::dontSendNotification);
        shownKey = key();
        describe (now, index);
    }

    void describe (const juce::String& user, int index)
    {
        juce::String text = "Presets: starting points, not finished settings. " + kept + " \"Save current settings as...\" keeps yours under a name of your own, for every session.";
        if (index >= 0)
            text << "\n\n" << user << ": your own preset.";
        else if (user.isNotEmpty())
            text << "\n\nThe file of your preset \"" << user << "\" is gone. Its settings are still loaded: save them again to keep them.";
        else if (const int i = getSelectedId() - 1; juce::isPositiveAndBelow (i, factoryNames.size()) && purposes[i].isNotEmpty())
            text << "\n\n" << factoryNames[i] << ": " << purposes[i];
        setTooltip (text);
    }

    juce::AudioProcessor& processor;
    UserPresets& users;
    juce::StringArray factoryNames, purposes, userNames;
    juce::String kept, shownKey;
};
} // namespace ui
