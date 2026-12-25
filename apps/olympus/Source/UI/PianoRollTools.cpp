// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// PianoRollView: the TOOLS menu and its dialogs (Steps, Select).

#include "PianoRollShared.h"
#include "StepGrid.h"
#include "../MidiTools.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace olympus::gui
{
using namespace roll;

namespace
{
constexpr Grid kStepGrids[] = { Grid::Quarter, Grid::Eighth, Grid::Sixteenth, Grid::ThirtySecond };

// A pitch typed as a number 0-127 or a note name, or -1.
int typedPitch (const juce::String& text)
{
    const auto t = text.trim();
    if (t.isNotEmpty() && t.length() <= 3 && t.containsOnly ("0123456789"))
        return t.getIntValue() <= 127 ? t.getIntValue() : -1;
    return miditools::parsePitch (juce::var (t));
}
} // namespace

void PianoRollView::runToolsAction (int actionId)
{
    if (! targetRef.valid()) return;
    if (actionId != 7 && actionId != 8 && actionId != 13 && actionId != 16 && refusedByRender()) return; // 7 asks for itself, 8 and 16 only select and 13 only shows
    const auto sp = snapshotPtr();
    if (! sp->valid) return;
    followNotes (*sp);
    juce::String error;
    switch (actionId)
    {
        case 1:
            if (! editor.quantizeMidiNotes (editRef().track, editRef().clip, selectedNotes, sp->grid, 1.0, error))
                report (error);
            edited();
            break;
        case 2:
            if (! editor.quantizeMidiNotes (editRef().track, editRef().clip, selectedNotes, sp->grid, 0.5, error))
                report (error);
            edited();
            break;
        case 3:
            if (! editor.legatoMidiNotes (editRef().track, editRef().clip, selectedNotes, error))
                report (error);
            edited();
            break;
        case 4:
            if (! editor.humanizeMidiNotes (editRef().track, editRef().clip, selectedNotes, 0.05, 10, error))
                report (error);
            edited();
            break;
        case 5:
            if (! editor.transposeMidiNotes (editRef().track, editRef().clip, selectedNotes, 12, error))
                report (error);
            edited();
            break;
        case 6:
            if (! editor.transposeMidiNotes (editRef().track, editRef().clip, selectedNotes, -12, error))
                report (error);
            edited();
            break;
        case 7:
            duplicateSelectedNotes();
            break;
        case 8:
            selectAllNotes();
            break;
        case 9:
            if (! editor.quantizeMidiNotes (editRef().track, editRef().clip, selectedNotes, sp->grid, 1.0, 0.5, error))
                report (error);
            edited();
            break;
        case 10:
            if (! editor.removeOverlapsMidiNotes (editRef().track, editRef().clip, selectedNotes, error))
                report (error);
            edited();
            break;
        case 11:
            if (! editor.invertMidiNotes (editRef().track, editRef().clip, selectedNotes, error))
                report (error);
            edited();
            break;
        case 12:
            if (! editor.reverseMidiNotes (editRef().track, editRef().clip, selectedNotes, error))
                report (error);
            edited();
            break;
        case 14:
        case 15:   // a stroke is a 1/16 of a beat from note to note
            if (! editor.strumMidiNotes (editRef().track, editRef().clip, selectedNotes, 1.0 / 16.0, actionId == 14, error))
                report (error);
            edited();
            break;
        case 16:
            openSelectDialog();
            break;
        case 13:
            showGhostNotes = ! showGhostNotes;
            repaint();
            break;
        default:
            break;
    }
}

void PianoRollView::runToolsActionForTest (int actionId)
{
    runToolsAction (actionId);
}

void PianoRollView::showToolsMenu (juce::Component* target, juce::Point<int> localPoint)
{
    if (! targetRef.valid()) return;
    juce::PopupMenu menu;
    menu.addItem (1, "Quantize 100%");
    menu.addItem (2, "Quantize 50%");
    menu.addItem (9, "Quantize Swing 50%");
    menu.addSeparator();
    menu.addItem (3, "Legato (Trim & Extend)");
    menu.addItem (10, "Remove Overlaps");
    menu.addItem (4, "Humanize");
    menu.addItem (14, "Strum Down (Low Note First)");
    menu.addItem (15, "Strum Up (High Note First)");
    menu.addSeparator();
    menu.addItem (5, "Transpose +1 Oct");
    menu.addItem (6, "Transpose -1 Oct");
    menu.addItem (11, "Invert Pitch");
    menu.addItem (12, "Reverse Timing");
    menu.addSeparator();
    menu.addItem (7, "Duplicate", ! selectedNotes.empty());
    menu.addItem (8, "Select All");
    menu.addItem (16, "Select Notes By...");
    menu.addSeparator();
    menu.addItem (13, "Ghost Notes", true, showGhostNotes);

    auto opts = juce::PopupMenu::Options();
    if (target != nullptr)
        opts = opts.withTargetComponent (target);
    else
    {
        const auto sp = localPointToGlobal (localPoint);
        opts = opts.withTargetScreenArea ({ sp.x, sp.y, 1, 1 });
    }
    juce::Component::SafePointer<PianoRollView> safe (this);
    menu.showMenuAsync (opts, [safe] (int result)
    {
        if (safe == nullptr || result <= 0) return;
        safe->runToolsAction (result);
    });
}

void PianoRollView::fillGrid (StepGrid& grid, const StepDialog& d)
{
    grid.setLane (0, d.pitch, d.pattern);
    for (int r = 0; r < juce::jmin ((int) d.rows.size(), StepGrid::kRows - 1); ++r)
        grid.setLane (r + 1, d.rows[(size_t) r].pitch, d.rows[(size_t) r].pattern);
}

void PianoRollView::readGrid (const StepGrid& grid, StepDialog& d)
{
    d.pitch = grid.pitchText (0);
    d.pattern = grid.patternText (0);
    d.rows.clear();
    for (int r = 1; r < StepGrid::kRows; ++r)
        if (grid.hasHits (r)) d.rows.push_back ({ grid.pitchText (r), grid.patternText (r) });
}

// The Steps dialog: the test seam answers it when set; otherwise a modal box asks, and OK writes the notes.
void PianoRollView::openStepDialog()
{
    if (! targetRef.valid() || stepDialogOpen) return;
    const auto sp = snapshotPtr();
    if (! sp->valid) return;
    StepDialog d;
    if (chooseSteps)
    {
        if (chooseSteps (d))
            applySteps (d);
        return;
    }
    stepDialogOpen = true;
    auto* box = new juce::AlertWindow ("Steps", "Click a step for a hit, again for an accent, again for a rest; drag to fill. The notes are one undo step.",
                                       juce::MessageBoxIconType::NoIcon);
    auto grid = std::make_shared<StepGrid>();   // the box does not own it: the callback below does
    fillGrid (*grid, d);
    box->addCustomComponent (grid.get());
    static constexpr int kStepCounts[] = { 8, 12, 16, 24, 32, 48, 64 };
    juce::StringArray counts;
    for (const int n : kStepCounts) counts.add (juce::String (n));
    box->addComboBox ("steps", counts, "Steps");
    auto* count = box->getComboBoxComponent ("steps");
    count->setSelectedItemIndex (2, juce::dontSendNotification);
    count->onChange = [grid = grid.get(), count] { grid->setSteps (kStepCounts[juce::jlimit (0, juce::numElementsInArray (kStepCounts) - 1, count->getSelectedItemIndex())]); };
    box->addComboBox ("grid", { "1/4", "1/8", "1/16", "1/32" }, "Step");
    box->getComboBoxComponent ("grid")->setSelectedItemIndex (d.gridIndex, juce::dontSendNotification);
    box->addTextEditor ("repeat", d.repeat, "Repeat");
    box->addTextEditor ("velocity", d.velocity, "Velocity");
    box->addTextEditor ("accent", d.accentVelocity, "Accent velocity");
    box->addTextEditor ("gate", d.gate, "Gate (share of a step)");
    box->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    box->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    juce::Component::SafePointer<PianoRollView> safe (this);
    box->enterModalState (true, juce::ModalCallbackFunction::create ([safe, box, grid] (int result)
    {
        if (safe == nullptr) return;
        safe->stepDialogOpen = false;
        if (result != 1) return;
        StepDialog answer;
        readGrid (*grid, answer);
        answer.gridIndex = box->getComboBoxComponent ("grid")->getSelectedItemIndex();
        answer.repeat = box->getTextEditorContents ("repeat");
        answer.velocity = box->getTextEditorContents ("velocity");
        answer.accentVelocity = box->getTextEditorContents ("accent");
        answer.gate = box->getTextEditorContents ("gate");
        safe->applySteps (answer);
    }), true);
}

void PianoRollView::openSelectDialog()
{
    SelectDialog d;
    if (chooseSelection)
    {
        if (chooseSelection (d)) applySelection (d);
        return;
    }
    auto* box = new juce::AlertWindow ("Select notes by", "Every field that is filled in must hold; an empty one is no condition. The tools then act on the selected notes.",
                                       juce::MessageBoxIconType::NoIcon);
    struct Field { const char* id; const char* label; juce::String SelectDialog::* value; };
    static const Field fields[] = { { "pitch_min", "Lowest pitch (C3 or 48)", &SelectDialog::pitchMin }, { "pitch_max", "Highest pitch", &SelectDialog::pitchMax },
                                    { "velocity_min", "Lowest velocity (1-127)", &SelectDialog::velocityMin }, { "velocity_max", "Highest velocity", &SelectDialog::velocityMax },
                                    { "channel", "Channel (1-16)", &SelectDialog::channel }, { "start_min", "Starts at beat, or later (0 is the clip's start)", &SelectDialog::startMin },
                                    { "start_max", "Starts before beat", &SelectDialog::startMax } };
    for (const auto& f : fields) box->addTextEditor (f.id, {}, f.label);
    box->addButton ("Select", 1, juce::KeyPress (juce::KeyPress::returnKey));
    box->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    box->enterModalState (true, juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<PianoRollView> (this), box] (int result)
    {
        if (safe == nullptr || result != 1) return;
        SelectDialog answer;
        for (const auto& f : fields) answer.*f.value = box->getTextEditorContents (f.id);
        safe->applySelection (answer);
    }), true);
}

// The notes that meet every condition become the selection (miditools::select, which transform_notes uses). A field that cannot be read, or no
// note that matches, says so and leaves the selection as it was.
void PianoRollView::applySelection (const SelectDialog& d)
{
    const auto sp = snapshotPtr();
    if (! sp->valid) return;
    miditools::Selection sel;
    juce::String bad;
    const auto whole = [&bad] (const juce::String& text, const char* what, int lo, int hi, int& out)
    {
        if (text.trim().isEmpty()) return;
        const int n = typedWhole (text);
        if (n < lo || n > hi) bad = juce::String (what) + " must be a whole number from " + juce::String (lo) + " to " + juce::String (hi) + ".";
        else out = n;
    };
    const auto pitch = [&bad] (const juce::String& text, int& out)
    {
        if (text.trim().isEmpty()) return;
        const int n = typedPitch (text);
        if (n < 0) bad = "A pitch must be a number 0-127 or a note name like \"C2\". 60 is C4.";
        else out = n;
    };
    const auto beat = [&bad] (const juce::String& text, double& out)
    {
        const auto t = text.trim();
        if (t.isEmpty()) return;
        if (t.length() > 12 || ! t.containsOnly ("0123456789.") || ! t.containsAnyOf ("0123456789") || t.indexOfChar ('.') != t.lastIndexOfChar ('.')) bad = "A beat must be a number, 0 or more.";
        else out = t.getDoubleValue();
    };
    pitch (d.pitchMin, sel.pitchMin);
    pitch (d.pitchMax, sel.pitchMax);
    whole (d.velocityMin, "A velocity", 1, 127, sel.velocityMin);
    whole (d.velocityMax, "A velocity", 1, 127, sel.velocityMax);
    whole (d.channel, "The channel", 1, 16, sel.channel);
    beat (d.startMin, sel.startMin);
    beat (d.startMax, sel.startMax);
    if (bad.isEmpty() && (sel.pitchMin > sel.pitchMax || sel.velocityMin > sel.velocityMax || sel.startMin >= sel.startMax)) bad = "The lowest must be below the highest.";
    const auto found = bad.isEmpty() ? miditools::select (sp->clip, sel) : std::vector<int> {};
    if (bad.isEmpty() && found.empty()) bad = "No note matches, so the selection is as it was.";
    if (bad.isNotEmpty()) { report (bad); return; }
    selectNotes (found);
    repaint();
}

// The pattern becomes notes at the grid's step from the start: the first selected note's start, else the playhead when it is inside the
// clip, else 0. Refusals are shown and change nothing.
void PianoRollView::applySteps (const StepDialog& d)
{
    if (! targetRef.valid() || refusedByRender()) return;
    const auto sp = snapshotPtr();
    if (! sp->valid) return;

    std::vector<miditools::StepLane> stepLanes;
    const auto addLaneOf = [&stepLanes] (const juce::String& pitchText, const juce::String& pattern)
    {
        miditools::StepLane lane;
        lane.pitch = typedPitch (pitchText);
        lane.pattern = pattern;
        stepLanes.push_back (lane);
        return lane.pitch >= 0;
    };
    bool pitchesOk = addLaneOf (d.pitch, d.pattern);
    for (const auto& row : d.rows) pitchesOk = addLaneOf (row.pitch, row.pattern) && pitchesOk;
    if (! pitchesOk)
    {
        report ("'pitch' must be a number 0-127 or a note name like \"C2\". 60 is C4.");
        return;
    }

    const auto gridIndex = juce::jlimit (0, 3, d.gridIndex);
    const double step = sp->tempo.gridBeats (kStepGrids[gridIndex], 0.0);
    const double clipStart = sp->tempo.samplesToBeats ((double) sp->clip.start);
    double start = 0.0;
    bool fromSelection = false;
    for (int idx : selectedNotes)
    {
        if (! juce::isPositiveAndBelow (idx, (int) sp->clip.notes.size())) continue;
        const double b = sp->clip.notes[(size_t) idx].startBeat;
        start = fromSelection ? juce::jmin (start, b) : b;
        fromSelection = true;
    }
    if (! fromSelection && sp->clip.length > 0 && playhead >= (double) sp->clip.start && playhead < (double) sp->clip.end())
    {
        start = sp->tempo.samplesToBeats (playhead) - clipStart;
        if (sp->snapOn)
            start = std::floor (start / step + 0.5 + TempoMap::kGridEps) * step;
    }
    start = juce::jmax (0.0, start);

    miditools::StepSpec spec;
    spec.stepBeats = step;
    spec.startBeats = start;
    spec.repeat = typedWhole (d.repeat);
    spec.velocity = typedWhole (d.velocity);
    spec.accentVelocity = typedWhole (d.accentVelocity);
    const auto gateText = d.gate.trim();
    spec.gate = (gateText.isNotEmpty() && gateText.containsOnly ("0123456789.")) ? gateText.getDoubleValue() : -1.0;

    std::vector<MidiNote> notes;
    miditools::StepRefusal refusal;
    if (! miditools::stepNotes (spec, stepLanes, notes, refusal))
    {
        report (refusal.why + " " + refusal.fix);
        return;
    }

    int first = 0;
    juce::String error;
    if (! editor.addMidiNotes (editRef().track, editRef().clip, notes, first, error))
    {
        report (error);
        return;
    }
    selectNotes ({});
    for (int i = 0; i < (int) notes.size(); ++i)
        selectedNotes.push_back (first + i);
    edited();
}
} // namespace olympus::gui
