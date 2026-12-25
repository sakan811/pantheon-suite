// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// PianoRollView: the controller lanes and their points.

#include "PianoRollShared.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace olympus::gui
{
using namespace roll;

namespace
{
constexpr int kOtherControllerId = 99, kNumberId = 100;   // ids of the box: 1 and up kControllerChoices, kNumberId + n control change n

PianoRollView::LaneControl controlOf (const MidiController& c)
{
    return { c.kind, c.kind == Kind::Cc ? c.number : 0 };   // a lane of key pressure shows every key's
}

juce::String controllerLabel (const PianoRollView::LaneControl& control)
{
    const auto* usual = usualChoice (control);
    return usual != nullptr ? juce::String (usual->label) : "Controller " + juce::String (control.number);
}
} // namespace

// The controller lanes sit under the velocity lane and take their height out of the note grid; hidden, they are no height at all. Several share
// what a low window has left beside six rows of notes, but each keeps 30 pixels while two rows are left (the splitter above gives the roll more).
int PianoRollView::controllerLaneHeight() const
{
    if (! controllerLaneShown()) return 0;
    const int n = (int) lanes.size(), below = getHeight() - kToolbarHeight - kRulerHeight - kVelocityHeight;
    const int wanted = juce::jmax (below - 6 * kRowHeight, juce::jmin (n * 30, below - 2 * kRowHeight));
    return juce::jmin (n * kControllerHeight, juce::jmax (juce::jmin (kControllerHeight, getHeight()), wanted));
}

juce::Rectangle<int> PianoRollView::controllerLaneBounds (int lane) const
{
    if (lane < 0) lane = activeLane;
    const int h = controllerLaneHeight(), n = (int) lanes.size(), top = getHeight() - h;
    const int y0 = top + lane * h / n, y1 = top + (lane + 1) * h / n;
    return { kKeyWidth, y0, juce::jmax (0, getWidth() - kKeyWidth), y1 - y0 };
}

PianoRollView::LaneControl PianoRollView::laneControl (int lane) const
{
    return lanes[(size_t) (lane < 0 ? activeLane : lane)];
}

void PianoRollView::setActiveLane (int lane)
{
    if (lane == activeLane || ! juce::isPositiveAndBelow (lane, (int) lanes.size())) return;
    activeLane = lane;
    lanesChanged();
}

void PianoRollView::showController (LaneControl control)
{
    const auto found = std::find (lanes.begin(), lanes.end(), control);
    if (found != lanes.end()) activeLane = (int) (found - lanes.begin());
    else lanes[(size_t) activeLane] = control;
    lanesChanged();
}

// A new lane under the others: the first of the usual controllers that none shows, those the clip holds before the rest.
void PianoRollView::addLane()
{
    if ((int) lanes.size() >= kMaxLanes) return;
    const auto sp = snapshotPtr();
    const auto isNew = [this] (const LaneControl& c) { return std::find (lanes.begin(), lanes.end(), c) == lanes.end(); };
    std::optional<LaneControl> next;
    if (sp->valid)
        for (const auto& c : sp->clip.controllers)
            if (! next && isNew (controlOf (c))) next = controlOf (c);
    for (const auto& c : kControllerChoices)
        if (! next && isNew (c.control)) next = c.control;
    if (! next) return;
    lanes.push_back (*next);
    activeLane = (int) lanes.size() - 1;
    lanesChanged();
}

void PianoRollView::removeLane()
{
    if (lanes.size() < 2) return;
    lanes.erase (lanes.begin() + activeLane);   // the lane only: its points stay in the clip
    activeLane = juce::jmin (activeLane, (int) lanes.size() - 1);
    lanesChanged();
}

void PianoRollView::lanesChanged()
{
    selectedControllers.clear();   // the keys act on the active lane's points alone
    const auto sp = snapshotPtr();
    updateControllerBox (sp->valid ? &sp->clip : nullptr);
    resized();
    repaint();
}

void PianoRollView::updateControllerBox (const MidiClip* clip)
{
    std::vector<int> numbers;
    const auto add = [&numbers] (const LaneControl& c)
    {
        if (c.kind == Kind::Cc && usualChoice (c) == nullptr && std::find (numbers.begin(), numbers.end(), c.number) == numbers.end()) numbers.push_back (c.number);
    };
    for (const auto& l : lanes) add (l);
    if (clip != nullptr)
        for (const auto& c : clip->controllers) add (controlOf (c));
    std::sort (numbers.begin(), numbers.end());
    if (controllerBox.getNumItems() == 0 || numbers != boxNumbers)
    {
        boxNumbers = numbers;
        controllerBox.clear (juce::dontSendNotification);
        for (int i = 0; i < juce::numElementsInArray (kControllerChoices); ++i) controllerBox.addItem (kControllerChoices[i].label, i + 1);
        for (const int n : numbers) controllerBox.addItem (controllerLabel ({ Kind::Cc, n }), kNumberId + n);
        controllerBox.addItem ("Other controller...", kOtherControllerId);
    }
    const auto control = laneControl();
    const auto* usual = usualChoice (control);
    controllerBox.setSelectedId (usual != nullptr ? (int) (usual - kControllerChoices) + 1 : kNumberId + control.number, juce::dontSendNotification);
    moreLanesButton.setEnabled ((int) lanes.size() < kMaxLanes);
    fewerLanesButton.setEnabled (lanes.size() > 1);
}

void PianoRollView::controllerBoxChanged()
{
    const int id = controllerBox.getSelectedId();
    if (id == kOtherControllerId)
    {
        const auto show = [this] (int number)
        {
            if (number >= 0 && number < 120) showController ({ Kind::Cc, number });
            else
            {
                if (number != -1) report ("A control change's number is 0 to 119.");
                lanesChanged();   // the box goes back to what the lane shows
            }
        };
        if (chooseControllerNumber) { show (chooseControllerNumber()); return; }
        auto* box = new juce::AlertWindow ("Other controller", "The number of the control change to show, 0 to 119.", juce::MessageBoxIconType::NoIcon);
        box->addTextEditor ("number", "74");
        box->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        box->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        box->enterModalState (true, juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<PianoRollView> (this), show, box] (int result)
        {
            if (safe == nullptr) return;
            const int typed = typedWhole (box->getTextEditorContents ("number"));
            show (result != 1 ? -1 : typed < 0 ? 128 : typed);
        }), true);
        return;
    }
    if (id >= kNumberId) showController ({ Kind::Cc, id - kNumberId });
    else if (id >= 1) showController (kControllerChoices[id - 1].control);
}

bool PianoRollView::isShownController (const MidiController& c, int lane) const
{
    return controlOf (c) == laneControl (lane);
}

// A controller value as a height in its lane: 0 at the bottom and 127 at the top, a pitch bend 0 at the middle.
int PianoRollView::ctrlValueToY (int value, int lane) const
{
    const auto r = controllerLaneBounds (lane);
    const double usable = juce::jmax (1, r.getHeight() - 12);
    if (laneControl (lane).kind == Kind::Bend)
        return juce::roundToInt ((double) r.getCentreY() - (double) juce::jlimit (-8192, 8191, value) / 8192.0 * usable / 2.0);
    return r.getBottom() - 4 - juce::roundToInt ((double) juce::jlimit (0, 127, value) / 127.0 * usable);
}

int PianoRollView::yToCtrlValue (int y) const
{
    const auto r = controllerLaneBounds();
    const double usable = juce::jmax (1, r.getHeight() - 12);
    if (laneControl().kind == Kind::Bend)
        return juce::jlimit (-8192, 8191, juce::roundToInt ((double) (r.getCentreY() - y) / (usable / 2.0) * 8192.0));
    return juce::jlimit (0, 127, juce::roundToInt ((double) (r.getBottom() - 4 - y) / usable * 127.0));
}

// The nearest point of the shown controller within a few pixels of `p`, or -1.
int PianoRollView::controllerIndexAt (const PianoRollSnapshot& s, juce::Point<int> p) const
{
    int best = -1;
    int bestD2 = 7 * 7 + 1;
    for (int i = 0; i < (int) s.clip.controllers.size(); ++i)
    {
        const auto& c = s.clip.controllers[(size_t) i];
        if (! isShownController (c)) continue;
        const int dx = juce::roundToInt (beatToX (c.beat)) - p.x;
        const int dy = ctrlValueToY (c.value) - p.y;
        const int d2 = dx * dx + dy * dy;
        if (d2 < bestD2) { bestD2 = d2; best = i; }
    }
    return best;
}

juce::Point<int> PianoRollView::controllerPointCentreForTest (int controllerIndex) const
{
    const auto sp = snapshotPtr();
    if (! sp->valid || ! juce::isPositiveAndBelow (controllerIndex, (int) sp->clip.controllers.size()))
        return {};
    const auto& c = sp->clip.controllers[(size_t) controllerIndex];
    return { juce::roundToInt (beatToX (c.beat)), ctrlValueToY (c.value) };
}

// A press in the controller lane: on a point it selects it and starts a move (Alt or right-click deletes it instead); on empty space it adds a
// point at the snapped beat, its value from the height. Each action is one undo step. With Shift it only selects: on a point it adds it or takes
// it away, on empty space it starts a range.
void PianoRollView::controllerPress (const PianoRollSnapshot& s, const juce::MouseEvent& e)
{
    const auto p = e.getPosition();
    const int hit = controllerIndexAt (s, p);
    if (e.mods.isPopupMenu() || e.mods.isAltDown())
    {
        if (hit < 0) return;
        auto list = s.clip.controllers;
        list.erase (list.begin() + hit);
        setControllerList (list, "Delete MIDI controller");
        return;
    }
    if (e.mods.isShiftDown())
    {
        auto points = selectedControllers;
        if (hit < 0)
        {
            mode = Mode::controllerRange;
            marqueeOrigin = p;
            rangeInitialSelection = std::move (points);
            return;
        }
        const auto& point = s.clip.controllers[(size_t) hit];
        if (isControllerSelected (point))
            points.erase (std::remove_if (points.begin(), points.end(), [&] (const MidiController& c) { return samePoint (c, point); }), points.end());
        else
            points.push_back (point);
        selectControllers (std::move (points));
        return;
    }
    if (hit >= 0)
    {
        selectControllers ({ s.clip.controllers[(size_t) hit] });
        dragController = hit;
        controllerOrig = s.clip.controllers;
        beginDrag (Mode::controllerPoint, "Move MIDI controller");
        return;
    }
    const double step = juce::jmax (0.125, s.tempo.gridBeats (s.grid, s.tempo.samplesToBeats ((double) s.clip.start)));
    double beat = juce::jmin (1.0e7, juce::jmax (0.0, xToBeat (p.x)));
    if (s.snapOn)
        beat = juce::jmax (0.0, std::floor (beat / step + 0.5 + TempoMap::kGridEps) * step);
    const auto control = laneControl();
    MidiController c;
    c.beat = beat;
    c.kind = control.kind;
    c.number = control.number;
    if (c.kind == Kind::KeyPressure)
    {
        if (! selectedNotes.empty() && juce::isPositiveAndBelow (selectedNotes.front(), (int) s.clip.notes.size()))
            lastKey = s.clip.notes[(size_t) selectedNotes.front()].pitch;
        if (lastKey < 0) { report ("Key pressure is for one key: select a note of that key first."); return; }
        c.number = lastKey;
    }
    c.value = yToCtrlValue (p.y);
    c.channel = 1;
    auto list = s.clip.controllers;
    list.push_back (c);
    if (setControllerList (list, "Add MIDI controller"))
        selectControllers ({ c });
}

// Every edit of the lane goes through here.
bool PianoRollView::setControllerList (const std::vector<MidiController>& list, const juce::String& label)
{
    if (refusedByRender()) return false;
    juce::String error;
    const bool ok = editor.setMidiControllers (editRef().track, editRef().clip, list, label, error);
    if (! ok) report (error);
    edited();
    return ok;
}

bool PianoRollView::isControllerSelected (const MidiController& c) const
{
    return std::any_of (selectedControllers.begin(), selectedControllers.end(), [&] (const MidiController& s) { return samePoint (s, c); });
}

void PianoRollView::selectControllers (std::vector<MidiController> points)
{
    selectedControllers = std::move (points);
    if (! selectedControllers.empty()) selectedNotes.clear();
    repaint();
}

void PianoRollView::removeSelectedControllers (const juce::String& verb)
{
    const auto sp = snapshotPtr();
    if (! sp->valid) return;
    auto list = sp->clip.controllers;
    list.erase (std::remove_if (list.begin(), list.end(), [this] (const MidiController& c) { return isControllerSelected (c); }), list.end());
    setControllerList (list, verb + (selectedControllers.size() == 1 ? " MIDI controller" : " MIDI controllers"));
}

void PianoRollView::copySelectedControllers()
{
    if (selectedControllers.empty()) return;
    copiedControllers = selectedControllers;
    double first = std::numeric_limits<double>::max();
    for (const auto& c : copiedControllers) first = juce::jmin (first, c.beat);
    for (auto& c : copiedControllers) c.beat -= first;
    copiedNotes.clear();
}

// The copied points where notes are pasted. A point past the clip's end would never play, so it is left out; one that is there already at a
// pasted point's beat gives way to it, because only the later of the two would be heard.
void PianoRollView::pasteControllers()
{
    const auto sp = snapshotPtr();
    if (! sp->valid || copiedControllers.empty() || refusedByRender()) return;
    if (! controllerLaneShown() || ! isShownController (copiedControllers.front()))
    {
        report ("The copied points are for " + controllerLabel (controlOf (copiedControllers.front())) + ": show that controller in the CTRL lane to paste them.");
        return;
    }
    const double from = pasteBeat (*sp), end = clipBeats (*sp);
    auto list = sp->clip.controllers;
    std::vector<MidiController> pasted;
    for (auto c : copiedControllers)
    {
        c.beat += from;
        if (c.beat >= end - 1.0e-9) continue;
        list.erase (std::remove_if (list.begin(), list.end(), [&] (const MidiController& o)
                                    { return std::abs (o.beat - c.beat) < 1.0e-9 && o.kind == c.kind && o.number == c.number && o.channel == c.channel; }), list.end());
        pasted.push_back (c);
    }
    list.insert (list.end(), pasted.begin(), pasted.end());
    if (setControllerList (list, pasted.size() == 1 ? "Paste MIDI controller" : "Paste MIDI controllers"))
        selectControllers (std::move (pasted));
}
} // namespace olympus::gui
