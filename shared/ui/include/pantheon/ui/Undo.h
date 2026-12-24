// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <cmath>
#include <memory>

namespace ui
{
// UNDO / REDO for a plugin's parameters. The processor owns a `juce::UndoManager` and hands it to its AudioProcessorValueTreeState (the constructor's second
// argument); the kit's knobs, choices and switches are bound through that state, so every drag, click and typed value is recorded as one step, and the
// state records a change made any other way (a preset, a mouse gesture on the plugin's own display) when it next syncs, in the step that is open then.
// A plugin that makes several changes at once from a gesture of its own (loading a preset, adding a band) calls `ui::beginUndoStep` first, so they undo together.
// Opt-in: a plugin that does not hand the state an UndoManager has no undo and no buttons, and is drawn as before.
//
//   processor:  juce::UndoManager undo;   juce::AudioProcessorValueTreeState apvts { *this, &undo, "STATE", layout };   // undo before apvts
//   editor:     ui::UndoButtons undoButtons { processor.apvts, *this };   addAndMakeVisible (undoButtons);   undoButtons.setBounds (x, y, ui::UndoButtons::kWidth, h);
//
// Cmd+Z undoes and Shift+Cmd+Z (Ctrl on other systems; also Ctrl+Y) redoes while the editor, or a control in it, has the keyboard focus; a text field being
// typed in keeps its own undo. A host that takes the keys for itself never delivers them: the buttons are always there.
// What it does not cover: state that is not a parameter (a window size, a stored analyser setting), and it is cleared when a session is loaded.
// The state writes a changed parameter down (and so records it) on a timer that can be half a second late: `flushUndo` does it now, so that a change made just before
// belongs to the step it was made in, not to the one that begins next. Nothing happens off the message thread (a host may set a program from another one): the history
// belongs to the message thread, and the timer writes the values down as before.
inline void flushUndo (juce::AudioProcessorValueTreeState& state)
{
    if (state.undoManager != nullptr && juce::MessageManager::existsAndIsCurrentThread())
        juce::ignoreUnused (state.copyState()); // the one public call that writes the pending values
}

inline void beginUndoStep (juce::AudioProcessorValueTreeState& state, const juce::String& name = {})
{
    flushUndo (state);
    if (state.undoManager != nullptr)
        state.undoManager->beginNewTransaction (name);
}

// Sets a member of the processor that says which settings are loaded (the preset's number, the A/B slot) as part of the undo step that is open, so UNDO takes it back
// together with the settings. Without it the name shown after UNDO is of settings that are gone. `target` must live as long as the UndoManager's steps are used.
// The settings are written down at once, or a knob touched right after would begin its step before they were, and they would be split over two.
template <class Value>
void setWithUndo (juce::AudioProcessorValueTreeState& state, Value& target, const Value& value)
{
    struct Action : juce::UndoableAction
    {
        Action (Value& t, const Value& v) : target (t), from (t), to (v) {}
        bool perform() override { target = to; return true; }
        bool undo() override { target = from; return true; }
        Value& target;
        const Value from, to;
    };
    flushUndo (state);
    if (target == value)
        return;
    if (state.undoManager == nullptr || ! juce::MessageManager::existsAndIsCurrentThread() || ! state.undoManager->perform (new Action (target, value)))
        target = value;
}

// One change of a parameter that the plugin makes itself, as a gesture, so the host records it. A parameter that has the value already is left alone.
inline void writeParameter (juce::RangedAudioParameter& param, float normalised)
{
    if (std::abs (param.getValue() - normalised) <= 1.0e-6f)
        return;
    param.beginChangeGesture();
    param.setValueNotifyingHost (normalised);
    param.endChangeGesture();
}

class UndoButtons : public juce::Component, private juce::ChangeListener
{
public:
    static constexpr int kWidth = 84;

    // `apvts` must have an UndoManager.
    UndoButtons (juce::AudioProcessorValueTreeState& apvts, juce::Component& keyTarget) : state (apvts), um (*apvts.undoManager), target (keyTarget), keys (*this)
    {
        undoButton.setButtonText ("UNDO");
        undoButton.setTooltip ("Undo the last change to a control (Cmd+Z, Ctrl+Z on Windows).");
        undoButton.onClick = [this] { undo(); };
        redoButton.setButtonText ("REDO");
        redoButton.setTooltip ("Redo what was undone (Shift+Cmd+Z, Ctrl+Y on Windows).");
        redoButton.onClick = [this] { redo(); };
        addAndMakeVisible (undoButton);
        addAndMakeVisible (redoButton);

        target.setWantsKeyboardFocus (true);
        target.addKeyListener (&keys);
        um.addChangeListener (this);
        refresh();
    }

    ~UndoButtons() override
    {
        um.removeChangeListener (this);
        target.removeKeyListener (&keys);
    }

    // Called before an UNDO or a REDO (not when there is nothing to take back or bring again), for something in progress that would write over what it brings back (a LEARN that is still listening).
    std::function<void()> onUse;

    bool undo()
    {
        flushUndo (state);
        if (onUse && um.canUndo())
            onUse();
        return um.undo();
    }
    bool redo()
    {
        flushUndo (state); // a change not yet written down ends the redo list, as any change does
        if (onUse && um.canRedo())
            onUse();
        return um.redo();
    }

    // Cmd/Ctrl+Z, Shift+Cmd/Ctrl+Z and Ctrl+Y. True when the key was used.
    bool handleKey (const juce::KeyPress& key)
    {
        const auto mods = key.getModifiers();
        if (! mods.isCommandDown() || mods.isAltDown())
            return false;
        const int code = key.getKeyCode();
        if (code == 'Z' || code == 'z')
            return mods.isShiftDown() ? redo() || true : undo() || true;
        if (code == 'Y' || code == 'y')
            return redo() || true;
        return false;
    }

    juce::TextButton& undoSwitch() noexcept { return undoButton; } // for the plugins' checks
    juce::TextButton& redoSwitch() noexcept { return redoButton; }

    void resized() override
    {
        auto r = getLocalBounds();
        const int w = (r.getWidth() - 4) / 2;
        undoButton.setBounds (r.removeFromLeft (w));
        r.removeFromLeft (4);
        redoButton.setBounds (r);
    }

private:
    struct Keys : juce::KeyListener
    {
        explicit Keys (UndoButtons& o) : owner (o) {}
        bool keyPressed (const juce::KeyPress& k, juce::Component*) override { return owner.handleKey (k); }
        UndoButtons& owner;
    };

    void changeListenerCallback (juce::ChangeBroadcaster*) override { refresh(); }

    void refresh()
    {
        undoButton.setEnabled (um.canUndo());
        redoButton.setEnabled (um.canRedo());
    }

    juce::AudioProcessorValueTreeState& state;
    juce::UndoManager& um;
    juce::Component& target;
    Keys keys;
    juce::TextButton undoButton, redoButton;
};
} // namespace ui
