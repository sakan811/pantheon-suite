// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// ArrangeView: the arrangement (track headers, ruler, clips, lanes) and its mouse and menus.

#include "../Edit.h"
#include "../Session.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <pantheon/ui/HardwareLookAndFeel.h>
#include <pantheon/ui/Aspect.h>

#include <functional>
#include <memory>

namespace olympus
{
class AutomationWriter; // AutoWrite.h: the window owns it and points the views at it
}

namespace olympus::gui
{
struct ArrangeSnapshot; // the model copied out of the session for one paint or one mouse event (Arrange.cpp)
struct ArrangeWaves;    // the min/max peaks of the audio files, per block (Arrange.cpp)
class ArrangeTrackHeader;

// The arrangement: the timeline of the session. A column of track headers on the left (name, M, S, FX, remove, pan, fader, meter);
// above the lanes a ruler with bars, beats, grid lines and tempo flags, a LOOP strip and a marker lane; then one lane per track with
// its clips (waveforms, fades, a missing-audio look), the playhead, and the loop shaded across the lanes.
//
// Every edit goes through the Editor (one undo step per drag, a gesture), and the model is read through a copy taken under
// Session::lock: nothing holds the lock while it is drawn. The view changes nothing the window does not ask for: it reports what the
// user did through its callbacks (the window owns the transport, the files, the track menus and the plugin windows).
class ArrangeView : public juce::Component, public juce::FileDragAndDropTarget
{
public:
    static constexpr int kHeaderWidth = 260;   // the track column on the left
    static constexpr int kRulerHeight = 40;    // bars and beats
    static constexpr int kLoopHeight = 22;     // the LOOP strip
    static constexpr int kPunchHeight = 8;     // the punch lane, under the loop: a red bar from the punch-in to the punch-out (F5)
    static constexpr int kMarkerHeight = 26;   // the marker lane
    static constexpr int kLaneHeight = 92;     // one track
    static constexpr int kAutoLaneHeight = 48; // expanded automation lane below a track
    static constexpr int kTakeLaneHeight = 22; // one take sub-lane under a track (TAKES on): one per take clip, not a comp (F8)
    static constexpr int kTakeLabelWidth = 64; // the "Take N" label at the left of a sub-lane; a click there promotes the take
    static constexpr int kScrollStripHeight = 8; // slim horizontal overview/scrollbar strip
    static constexpr int kDesignWidth = 1280, kDesignHeight = ui::editorHeightFor (kDesignWidth);
    static constexpr double kDefaultZoom = 80.0; // pixels per second

    ArrangeView (Session& session, Editor& editor);
    ~ArrangeView() override;

    // ---- what the window sets and reads ---------------------------------------------------------------------------------------
    double playhead = 0.0;          // samples; the window sets it from the transport (a seek here also moves it)
    ClipRef selected;               // the primary audio clip the keys and the menu act on; invalid when none
    MidiClipRef selectedMidi;       // the primary MIDI clip selected; invalid when none
    std::vector<ClipRef> selectedClips; // all currently selected clips (audio and MIDI)
    double zoom = kDefaultZoom;     // pixels per second, kept within 0.05 .. 4000
    bool followPlayhead = true;     // refresh() scrolls when the playhead moves out of view

    bool isSelected (int track, int index, bool isMidi = false) const;
    int selectedCount() const;
    const std::vector<ClipRef>& selectedList() const { return selectedClips; }
    void clearSelection();
    void selectAll();
    // Region effects: the chain of a clip with `plugin` (its default settings) at the end, rendered from the clip's original audio.
    void addClipEffect (ClipRef ref, const juce::String& plugin);
    // Removes the automation lane the track shows (its points go with it); a track that has no such lane is told so.
    void deleteShownAutomationLane (int track);
    // A small text box in a modal window; the answer goes to `onOk` when it is OK.
    void askText (const juce::String& title, const juce::String& prompt, const juce::String& initial, std::function<void (const juce::String&)> onOk);
    void trackMoved (int from, int to);   // the window moved a track: the selection stays on the clips it was on

    // The automation writer (AutoWrite.h), set by the window: a fader or pan drag tells it the control is held, and the lanes' lamps read it.
    AutomationWriter* automation = nullptr;

    // ---- callbacks ------------------------------------------------------------------------------------------------------------
    std::function<void (juce::int64)> onSeek;                                  // the ruler, the marker lane or a drag there moved the playhead
    std::function<void()> onStructure;                                         // after every change made here (an edit, the mix, markers, loop, tempo)
    // The track menu, opened by a right-click on the track's name: Move up and down, Duplicate track, Colour, Polarity (Ø) and Group. trackMenuAction applies one choice (the
    // window calls it from the menu; the checks call it directly).
    enum TrackMenuItem
    {
        menuColourAuto = 1000,
        menuColourFirst = 1001,     // + the palette entry (0..11)
        menuPolarity = 1100,
        menuMoveUp = 1110,          // the window moves the track (onMoveTrack)
        menuMoveDown = 1111,
        menuDuplicate = 1112,       // the window copies the track (onDuplicateTrack)
        menuGroupNone = 1200,
        menuGroupNew = 1201,
        menuGroupRemove = 1202,
        menuGroupRename = 1203,
        menuGroupActive = 1204,
        menuGroupGain = 1205,
        menuGroupMute = 1206,
        menuGroupSolo = 1207,
        menuGroupArm = 1208,
        menuSoloIsolate = 1300,
        menuSoloSafe = 1301,
        menuMutePreSends = 1302,
        menuWidthFirst = 1310,      // + the entry of kWidths
        menuWidthOther = 1319,
        menuPlaylistNew = 1320,     // empty; Copy starts from the playing clips
        menuPlaylistCopy = 1321,
        menuPlaylistRename = 1322,  // the one that plays
        menuConformFirst = 1330,    // + the entry of kGrids
        menuGroupFirst = 2000,      // + the group index
        menuPlaylistFirst = 3000,   // + the playlist's index
        menuPlaylistDeleteFirst = 4000,
        menuCopyChainFirst = 5000   // + the track the chain goes to
    };
    static constexpr float kWidths[] = { 1.0f, 0.75f, 0.5f, 0.25f, 0.0f, -1.0f };
    // The clip menu's entries over 16, which clipAction applies (12 and 13 are the missing audio's).
    enum ClipMenuItem
    {
        clipStretch = 17,
        clipPitch,
        clipFastStretch,
        clipUnstretch,
        clipStripSilence,
        clipRippleDelete,           // this track only
        clipRippleDeleteAll,        // every track that has clips
        clipRippleMove,             // to the playhead
        clipRippleMoveAll,
        clipEffectsFromTrack,       // the track's plugins with their settings
        clipEffectAdd,
        clipEffectsRestore,
        clipEffectRemoveFirst = 100 // + the effect's place
    };
    enum MarkerMenuItem { markerRename = 1, markerDelete, markerLock };
    void trackNameMenu (int track);
    void trackMenuAction (int track, int id);
    juce::PopupMenu trackNameMenuItems (int track) const;   // what the menu shows (the checks read it; trackNameMenu opens it)
    // The clip menu and the lane menu: each choice applies the same way the menu applies it (the checks call these too).
    void clipMenuAction (ClipRef ref, int action) { clipAction (ref, action); }
    void laneMenuAction (int track, juce::int64 at, int action) { laneAction (track, at, action); }

    std::function<void (int)> onTrackMenu;                                     // the FX button of a track, or right-click on its header
    std::function<void (int)> onRemoveTrack;                                   // the X of a track: the window removes it (closes its plugin windows first)
    std::function<void (int from, int to)> onMoveTrack;                        // a header dropped elsewhere, or Move up and Move down: the window moves the track
    std::function<void (int from, int to)> onCopyChain;                        // Copy plugins to: the window gives `to` the chain of `from`
    std::function<void (ClipRef)> onAddClipEffect;                             // Effects > Add: the window shows its plugin picker and calls addClipEffect
    std::function<void (int)> onDuplicateTrack;                                // Duplicate track: the window copies it
    std::function<void (MidiClipRef)> onOpenMidiClip;                          // double-click or menu "Edit in Piano Roll" on a MIDI clip
    std::function<void (const juce::String&)> reportError;                     // an edit the Editor refused, with its reason
    // Audio files dropped on the lanes: the track under the drop, or -1 when it is below the last track, and the sample it lands on.
    std::function<void (const juce::StringArray& files, int track, juce::int64 at)> onFilesDropped;
    // A project file (.olympus) dropped on the arrangement: handed to the window for busy/discard checks.
    std::function<void (const juce::File& file)> onProjectDropped;
    // The IN button of a track: the window shows the device's inputs and sets the track's input (Session::setTrackInput).
    std::function<void (int track)> onInputMenu;
    // The INST button of a MIDI track: the window shows the track's instrument menu and picker.
    std::function<void (int track)> onInstrumentMenu;
    // Right-click menu on a MISSING AUDIO clip: locate its file or rescan a folder for missing audio.
    std::function<void (ClipRef)> onLocateMissingAudio;
    std::function<void (MidiClipRef)> onExportMidiClip;                        // "Export MIDI clip..." on a MIDI clip
    std::function<void()> onRescanMissingAudio;
    // The input a track records, the peak it reads from that input (linear; reading resets it), and whether the meters show it: the
    // window sets these (the view knows no device). An armed track's meter shows its input when showInputLevels is on.
    std::function<float (int track)> inputLevel;
    bool showInputLevels = false;
    // While a recording runs: where it began and where it is now (samples; -1 when none), and the armed tracks it records on.
    double recordingFrom = -1.0, recordingTo = -1.0;
    std::vector<int> recordingTracks;
    // Shared with the window when present: true while an askText box (or a window chooser) is open, so NEW/OPEN/Quit wait.
    bool* dialogOpen = nullptr;
    std::function<bool()> editsHeld;   // true while the window shows that it is loading, writing or rendering: no key or menu edits then

    // ---- the view -------------------------------------------------------------------------------------------------------------
    // Takes the model as it is now: the meters are read here (the peak since the last read), the headers follow, and the playhead
    // scrolls into view when it moved out of it (with followPlayhead). The window calls it on its timer.
    void refresh();
    void zoomToFit();                                   // the whole session across the lanes, from the start
    void zoomBy (double factor);                        // anchored on visible playhead, else viewport center
    void scrollTo (juce::int64 sample);                 // the left edge of the timeline

    // ---- editing from the keyboard and the window (each one is a single undo step) ---------------------------------------------
    // The window's keys call these (S, Delete, Cmd+D, M); keyPressed takes only the selection and the nudges.
    void splitAtPlayhead();      // the selected clip (audio or MIDI) if the playhead is inside it, else every clip the playhead is inside
    void deleteSelected();
    void duplicateSelected();
    void addMarkerAtPlayhead();
    // The clipboard keys (Cmd+C, Cmd+X, Cmd+V) and the empty lane's menu. A paste is refused while a take runs (recordingFrom >= 0).
    void copySelected();                              // Cmd+C: nothing when no clip is selected
    void cutSelected();                               // Cmd+X: one undo step; the selection goes
    void pasteAtPlayhead();                           // Cmd+V: on the selected clip's track, else the clipboard's; the new clip is selected
    void pasteAt (int track, juce::int64 at);         // the empty lane's "Paste here": the clicked track and sample

    // The label of a track's input: "IN 1" for a mono input, "IN 1+2" for a pair (inputs are numbered from 1 here).
    static juce::String inputText (int left, int right);

    // The header's ARM, IN, INST, AUTO, and target buttons and fader (the checks press and read them; nullptr when there is no such track).
    juce::Button* armButton (int track);
    juce::Button* soloButton (int track);
    juce::Button* inputButton (int track);
    juce::Button* monitorButton (int track);   // MON: input monitoring (F6)
    juce::Button* instrumentButton (int track);
    juce::Button* automationButton (int track);
    juce::Button* autoTargetButton (int track);
    juce::Button* autoModeButton (int track);
    juce::Button* takesButton (int track);
    juce::Slider* faderSlider (int track);
    juce::Rectangle<int> autoLaneBounds (int track) const;
    // Checks only: a take sub-lane's rectangle, a track's row height (its take lanes and automation lane included) and the x of a timeline sample.
    juce::Rectangle<int> takeLaneBoundsForTest (int track, int lane) const;
    int trackRowHeightForTest (int track) const;
    int sampleXForTest (juce::int64 sample) const;
    // Checks only: a track's header (the component the mouse presses), its name, and the y of the line a header drag shows (-1 when none).
    juce::Component* trackHeaderForTest (int track);
    juce::Component* trackNameForTest (int track);
    int headerDropLineForTest() const;
    bool isInteracting() const;

    // Checks only: drive an open askText box (clip gain, rename clip, rename marker) without clicking its native modal buttons.
    // With headlessDialogs on, askText opens no native box (a bare X server aborts on one) and only holds the dialog's state, which
    // finishOpenDialogForTest ends; the checks set it.
    bool headlessDialogs = false;
    bool hasOpenDialog() const { return activeDialog != nullptr || (bool) pendingDialogEnd; }
    void openClipActionForTest (ClipRef ref, int action) { clipAction (ref, action); }
    void openMidiClipActionForTest (MidiClipRef ref, int action) { midiClipAction (ref, action); }
    juce::PopupMenu clipMenuForTest (ClipRef ref) const;   // what a right-click on the clip shows (audio or MIDI), not opened
    void openLaneActionForTest (int track, juce::int64 at, int action) { laneAction (track, at, action); }
    juce::PopupMenu markerMenuItems (const Marker& m) const;
    void openMarkerActionForTest (int index, int action) { markerAction (index, action); }
    double scrollSamplesForTest() const { return scrollSamples; }
    int markerAtForTest (juce::Point<int> p) const;
    // What a right-click on the ruler is about: the nearest beat and bar line, and the tempo and meter of the map that are there (-1: none).
    struct RulerSpot
    {
        double beat = 0.0;
        int bar = 1;
        int tempo = -1, meter = -1;
    };
    enum RulerAction { setTempoHere = 1, removeTempoHere, rampFromHere, setMeterHere, removeMeterHere };
    std::unique_ptr<RulerSpot> rulerMenuAsked; // checks only (headlessDialogs): what a right-click asked the menu for, which is then not opened
    RulerSpot rulerSpotForTest (juce::Point<int> p) const;
    juce::PopupMenu rulerMenuForTest (const RulerSpot& spot) const;
    void openRulerActionForTest (const RulerSpot& spot, int action) { rulerAction (spot, action); }
    const ArrangeSnapshot* snapshotPtrForTest (bool takePeaks = false) const;
    void finishOpenDialogForTest (bool accept, const juce::String& text = {});

    // ---- geometry (view coordinates, for the checks and the window) -------------------------------------------------------------
    ClipRef clipAt (juce::Point<int> point) const;       // the clip under the point, invalid when none
    juce::Rectangle<int> clipBounds (ClipRef ref) const; // where the clip is drawn; empty when the reference is not a clip
    MidiClipRef midiClipAt (juce::Point<int> point) const;
    juce::Rectangle<int> midiClipBounds (MidiClipRef ref) const;
    bool hitFadeIn (ClipRef ref, juce::Point<int> point) const;
    bool hitFadeOut (ClipRef ref, juce::Point<int> point) const;

    // ---- juce::Component ------------------------------------------------------------------------------------------------------
    void paint (juce::Graphics& g) override;
    void paintOverChildren (juce::Graphics& g) override;   // the line of a header drag, over the headers too
    void resized() override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent& e) override;
    juce::MouseCursor getMouseCursor() override;
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
    // The clip gain line (G, or the lane menu): drawn in each clip; a click on it adds a point, a drag moves one, Alt-click deletes one. A view
    // setting, not saved and not an undo step.
    bool clipGainShown() const { return showClipGain; }
    void setClipGainShown (bool on) { showClipGain = on; repaint(); }
    bool keyPressed (const juce::KeyPress& key) override;
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray& files, int x, int y) override;
    void fileDragMove (const juce::StringArray& files, int x, int y) override;
    void fileDragExit (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    enum class Mode { none, refused, ruler, loop, punch, marker, scrollX, marquee, move, moveMidi, resizeMidiStart, resizeMidiEnd, trimStart, trimEnd, fadeIn, fadeOut, autoPoint, gainPoint, takeComp };
    friend class ArrangeTrackHeader; // the header column reads and edits through the view's Editor and callbacks

    Session& session;
    Editor& editor;
    HardwareLookAndFeel look;                       // the sliders' look (declared first: the headers use it)
    std::unique_ptr<ArrangeWaves> waves;
    juce::Component headerPort;                         // clips the track headers to the lanes
    std::vector<std::unique_ptr<ArrangeTrackHeader>> headers;
    std::unique_ptr<Gesture> gesture;                   // the undo step of the drag in progress

    Mode mode = Mode::none;
    int pressX = 0, pressY = 0;
    juce::int64 anchor = 0;                             // a loop drag: where it began (snapped)
    ClipRef dragClip;
    MidiClipRef dragMidiClip;
    juce::int64 origStart = 0, origEnd = 0, origFadeIn = 0, origFadeOut = 0;
    MidiClip origMidiClip;
    juce::int64 origMarker = 0;
    int dragMarker = -1;
    int dragAutoTrack = -1;
    juce::String dragAutoTarget;
    int dragAutoPoint = -1;
    bool showClipGain = false;   // the gain line is drawn in the clips (G)
    int dragGainPoint = -1;      // the point of the gain line a drag moves (its index on the line)
    double scrollSamples = 0.0;                         // the timeline's left edge, in samples
    int scrollY = 0;                                    // the lanes' top, in pixels
    double lastPlayhead = 0.0;
    bool hasRefreshed = false;
    std::shared_ptr<const ArrangeSnapshot> lastRefreshSnapshot;
    double lastRefreshScrollSamples = 0.0;
    int lastRefreshScrollY = 0;
    double lastRefreshZoom = kDefaultZoom;
    ClipRef lastRefreshSelected;
    MidiClipRef lastRefreshSelectedMidi;
    struct DragClipOrigin
    {
        ClipRef ref;
        juce::int64 origStart = 0;
    };
    std::vector<DragClipOrigin> dragClips;
    juce::int64 dragMinOrigStart = 0;
    ClipRef pendingSingleSelect;
    bool didDragMove = false;
    juce::Rectangle<int> marqueeRect;
    bool marqueeAdditive = false;
    std::vector<ClipRef> marqueeBaseSelection;
    std::vector<ClipRef> lastRefreshSelectedClips;
    juce::Rectangle<int> lastRefreshMarqueeRect;
    double lastRefreshRecFrom = -1.0, lastRefreshRecTo = -1.0;
    std::vector<int> lastRefreshRecTracks;

    std::vector<ClipRef> effectiveSelection() const;
    void syncPrimaryFromSelection();
    void selectSingleClip (ClipRef ref);
    void toggleClipSelection (ClipRef ref);

    // The model of the last snapshot taken with the lock (always with zeroed peaks). When revision is unchanged or a render holds the lock,
    // snapshotPtr returns this without waiting or rebuilding.
    mutable std::shared_ptr<const ArrangeSnapshot> lastSnapshot;
    mutable juce::uint64 lastSnapshotRevision = 0;
    mutable std::vector<std::pair<float, float>> livePeaks;
    std::shared_ptr<const ArrangeSnapshot> snapshotPtr (bool takePeaks = false) const;
    ArrangeSnapshot snapshot (bool takePeaks = false) const;
    double pxPerSample (double rate) const;
    int sampleToX (double sample, double pps) const;
    double xToSample (double x, double pps) const;
    int laneTop() const;
    int trackHeight (const ArrangeSnapshot& s, int index) const;
    int trackTop (const ArrangeSnapshot& s, int index) const;
    int trackAt (const ArrangeSnapshot& s, int y) const;
    juce::Rectangle<int> clipRect (const ArrangeSnapshot& s, int track, juce::int64 start, juce::int64 length, double pps) const;
    juce::Rectangle<int> autoLaneRect (const ArrangeSnapshot& s, int track) const;
    // Take lanes (F8): the take clips of a track that its sub-lanes show, in take order (empty unless the track shows them); their height; the
    // rectangle of one; the sub-lane under a point (-1 for none, and the track it lies in); the parts of a take that play (no higher clip covers them).
    std::vector<int> takeClipsOf (const ArrangeSnapshot& s, int track) const;
    int takeLanesHeight (const ArrangeSnapshot& s, int track) const;
    juce::Rectangle<int> takeLaneRect (const ArrangeSnapshot& s, int track, int lane) const;
    int takeLaneAt (const ArrangeSnapshot& s, juce::Point<int> p, int& track) const;
    std::vector<std::pair<juce::int64, juce::int64>> audibleSegments (const ArrangeSnapshot& s, int track, int clipIndex) const;
    void paintTakeLanes (juce::Graphics& g, const ArrangeSnapshot& s, double pps, int track) const;
    int dragTakeTrack = -1, dragTakeClip = -1;          // the take a comp drag began on
    juce::int64 takeAnchor = 0, takeCurrent = 0;         // the comp range's ends while the drag runs (snapped)
    float valueToAutoY (float val, const juce::Rectangle<int>& r) const;
    float autoYToValue (int y, const juce::Rectangle<int>& r) const;
    int hitAutoPoint (const ArrangeSnapshot& s, int track, juce::Point<int> p, double pps) const;
    int markerAt (const ArrangeSnapshot& s, juce::Point<int> p, double pps) const;
    int maxScrollY (const ArrangeSnapshot& s) const;
    bool hitFadeIn (const ArrangeSnapshot& s, ClipRef ref, juce::Point<int> p, double pps) const;
    bool hitFadeOut (const ArrangeSnapshot& s, ClipRef ref, juce::Point<int> p, double pps) const;
    int hitGainPoint (const ArrangeSnapshot& s, ClipRef ref, juce::Point<int> p, double pps) const;
    bool onGainLine (const ArrangeSnapshot& s, ClipRef ref, juce::Point<int> p, double pps) const;
    juce::int64 sourceSampleAt (const Clip& c, int x, double pps) const;
    void paintGainLine (juce::Graphics& g, double pps, const Clip& clip, juce::Rectangle<int> rect) const;
    void paintCrossfades (juce::Graphics& g, const ArrangeSnapshot& s, double pps, int track, size_t clipIndex, juce::Rectangle<int> rect) const;
    void promptCrossfade();
    juce::Rectangle<int> scrollStripBounds() const;
    void scrollThumbMetrics (const ArrangeSnapshot& s, double pps, float& thumbX, float& thumbW, double& totalSamples) const;
    void updateDropHover (const juce::StringArray& files, int x, int y);

    void seekTo (juce::int64 sample);
    void layoutHeaders();
    void layoutHeaders (const ArrangeSnapshot& s);
    void syncHeaders (bool readMeters);
    void syncHeaders (const ArrangeSnapshot& s, bool readMeters);
    void changed();   // repaint and tell the window (during a drag)
    void edited();    // as changed, after the headers took the model
    void report (const juce::String& error) { if (reportError && error.isNotEmpty()) reportError (error); }
    void drawWave (juce::Graphics& g, const Clip& clip, juce::Rectangle<int> area, double pps, juce::Colour colour);
    void paintClip (juce::Graphics& g, const ArrangeSnapshot& s, double pps, int track, size_t clipIndex, bool selectedNow);
    void paintMidiClip (juce::Graphics& g, const ArrangeSnapshot& s, double pps, int track, const MidiClip& clip, bool selectedNow);
    void paintAutomationLane (juce::Graphics& g, const ArrangeSnapshot& s, double pps, int track);
    void autoTargetMenu (int track);
    void autoPointMenu (int track, const juce::String& targetId, int pointIndex);
    void autoPointAction (int track, const juce::String& targetId, int pointIndex, int action);
    juce::PopupMenu clipMenuItems (const Clip& c) const;
    juce::PopupMenu midiClipMenuItems (const MidiClip& mc) const;
    void clipMenu (ClipRef ref);
    void clipAction (ClipRef ref, int action);
    void midiClipMenu (MidiClipRef ref);
    void midiClipAction (MidiClipRef ref, int action);
    void laneMenu (int track, juce::int64 at);
    void laneAction (int track, juce::int64 at, int action);
    void createMidiClipAt (int track, juce::int64 at);
    RulerSpot rulerSpotAt (const ArrangeSnapshot& s, juce::Point<int> p, double pps) const;
    juce::PopupMenu rulerMenuItems (const ArrangeSnapshot& s, const RulerSpot& spot) const;
    bool refusedByRender();
    void rulerMenu (const RulerSpot& spot);
    void rulerAction (const RulerSpot& spot, int action);
    void markerMenu (int index);
    void markerAction (int index, int action);
    void nudgeSelected (int dx, int dy, bool bar);
    juce::PopupMenu playlistMenuItems (const ArrangeSnapshot& s, int track) const;
    bool trackToolAction (const ArrangeSnapshot& s, int track, int id);
    void clipToolAction (ClipRef ref, const Clip& c, int action);
    void askClipNumber (ClipRef ref, const Clip& c, const juce::String& title, const juce::String& prompt, const juce::String& initial, double lowest, double highest,
                        std::function<bool (double, juce::String&)> apply);
    bool setClipEffects (ClipRef ref, const std::vector<Editor::ClipEffectSpec>& specs);
    void beginGesture (const juce::String& label) { gesture = std::make_unique<Gesture> (editor, label); }
    void endGesture() { gesture.reset(); }
    bool& dialogFlag() { return dialogOpen != nullptr ? *dialogOpen : localDialogOpen; }

    bool localDialogOpen = false;
    juce::Component::SafePointer<juce::AlertWindow> activeDialog;
    std::function<void (bool, const juce::String&)> pendingDialogEnd;
    juce::Point<int> hoverPos { -1, -1 };
    bool draggingFiles = false;
    int dragHoverTrack = -1;

    // A drag of a track's header: the track pressed (-1 for none), where, and the gap the pointer is at (0 above the first track, n under the
    // last; -1 until the pointer has moved kHeaderDragStart pixels, so a click never moves a track). Points are the view's.
    static constexpr int kHeaderDragStart = 5;
    int headerDragTrack = -1, headerDragPressY = 0, headerDropGap = -1;
    void headerPressed (int track, juce::Point<int> p);
    void headerDragged (juce::Point<int> p);
    void headerReleased();
    int headerDropTarget() const;   // the index the dragged track would take, -1 when it would not move
    int headerDropLineY (const ArrangeSnapshot& s) const;
    double dragScrollStart = 0.0, dragTotalSamples = 1.0;
    int dragSourceIndex = -1; // the mouse source that began the current drag: other pointers' events do not move or end it
};
} // namespace olympus::gui
