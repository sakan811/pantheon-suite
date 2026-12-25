// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// ArrangeView: the menus of the clips, the MIDI clips and the empty lane.

#include "ArrangeShared.h"

namespace olympus::gui
{
juce::PopupMenu ArrangeView::clipMenuItems (const Clip& c) const
{
    juce::PopupMenu menu;
    if (c.audio == nullptr)
    {
        menu.addItem (12, "Locate audio file...");
        menu.addItem (13, "Rescan folder for missing audio...");
        menu.addSeparator();
    }
    menu.addItem (1, "Split at playhead");
    menu.addItem (2, "Duplicate");
    menu.addItem (3, "Copy");
    menu.addItem (4, "Cut");
    menu.addItem (5, c.mute ? "Unmute" : "Mute");
    menu.addItem (6, "Gain...");
    menu.addItem (7, "Rename...");
    menu.addItem (14, "Raise to top");
    menu.addItem (15, "Lower to bottom");
    menu.addItem (16, "Lock to beats", true, c.beatLocked);
    menu.addSeparator();
    const bool hasAudio = c.audio != nullptr;
    juce::PopupMenu stretch;
    stretch.addItem (clipStretch, "Length " + juce::String (c.stretch * 100.0, 1) + "%...", hasAudio);
    stretch.addItem (clipPitch, "Pitch " + juce::String (c.pitch, 2) + " st...", hasAudio);
    stretch.addItem (clipFastStretch, "Fast (lower quality)", hasAudio && c.isStretched(), c.stretchFast);
    stretch.addItem (clipUnstretch, "Back to the original", hasAudio && c.isStretched());
    menu.addSubMenu ("Stretch and pitch", stretch);
    juce::PopupMenu effects;
    for (size_t i = 0; i < c.fx.size(); ++i)
        effects.addItem ((int) clipEffectRemoveFirst + (int) i, "Remove " + juce::String ((int) i + 1) + ": " + c.fx[i].plugin);
    if (! c.fx.empty()) effects.addSeparator();
    effects.addItem (clipEffectAdd, "Add a plugin...", hasAudio);
    effects.addItem (clipEffectsFromTrack, "Use the track's plugins and settings", hasAudio);
    effects.addItem (clipEffectsRestore, "Back to the original", ! c.fx.empty());
    menu.addSubMenu (c.fx.empty() ? juce::String ("Effects") : "Effects (" + juce::String ((int) c.fx.size()) + ")", effects);
    menu.addItem (clipStripSilence, "Strip silence...", hasAudio);
    juce::PopupMenu ripple;
    ripple.addItem (clipRippleDelete, "Delete, and close the gap on this track");
    ripple.addItem (clipRippleDeleteAll, "Delete, and close the gap on all tracks");
    ripple.addItem (clipRippleMove, "Move to the playhead with what follows on this track");
    ripple.addItem (clipRippleMoveAll, "Move to the playhead with what follows on all tracks");
    menu.addSubMenu ("Ripple", ripple);
    menu.addSeparator();
    menu.addItem (9, "Fade in (0.5 s)");
    menu.addItem (10, "Fade out (0.5 s)");
    menu.addItem (11, "Clear fades");
    menu.addSeparator();
    menu.addItem (8, "Delete");
    return menu;
}

juce::PopupMenu ArrangeView::clipMenuForTest (ClipRef ref) const
{
    const auto s = snapshot();
    return ref.isMidi ? midiClipMenuItems (s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip])
                      : clipMenuItems (s.tracks[(size_t) ref.track].clips[(size_t) ref.clip]);
}

void ArrangeView::clipMenu (ClipRef ref)
{
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size() || ref.clip >= (int) s.tracks[(size_t) ref.track].clips.size()) return;
    auto menu = clipMenuItems (s.tracks[(size_t) ref.track].clips[(size_t) ref.clip]);
    if (dialogFlag()) return;
    dialogFlag() = true; // an open menu is a dialog: the timer's external reload must not replace the session under the captured index
    juce::Component::SafePointer<ArrangeView> safe (this);
    menu.showMenuAsync ({}, [safe, ref] (int result)
    {
        if (safe == nullptr) return;
        safe->dialogFlag() = false;
        if (result > 0) safe->clipAction (ref, result);
    });
}

// The empty lane's menu: Paste here (when clipboard holds a clip) and Create MIDI clip.
void ArrangeView::laneMenu (int track, juce::int64 at)
{
    juce::PopupMenu menu;
    if (editor.hasClipboard())
        menu.addItem (1, "Paste here");
    menu.addItem (2, "Create MIDI clip");
    // the arrangement's options: layered clips and the crossfade length (the Editor's settings, one undo step each), and the gain line
    const auto now = snapshot();
    menu.addSeparator();
    menu.addItem (3, "Layered clips", true, now.layered);
    menu.addItem (4, "Crossfade length...");
    menu.addItem (5, "Clip gain (G)", true, showClipGain);
    if (dialogFlag()) return;
    dialogFlag() = true;
    juce::Component::SafePointer<ArrangeView> safe (this);
    menu.showMenuAsync ({}, [safe, track, at] (int result)
    {
        if (safe == nullptr) return;
        safe->dialogFlag() = false;
        if (result > 0) safe->laneAction (track, at, result);
    });
}

void ArrangeView::laneAction (int track, juce::int64 at, int action)
{
    if (action == 1)
        pasteAt (track, at);
    else if (action == 2)
        createMidiClipAt (track, at);
    else if (action == 3)
    {
        if (refusedByRender()) return;
        juce::String error;
        if (! editor.setLayered (! snapshot().layered)) report (error);
        edited();
    }
    else if (action == 4)
    {
        if (! refusedByRender()) promptCrossfade();
    }
    else if (action == 5)
        setClipGainShown (! showClipGain);
}

void ArrangeView::createMidiClipAt (int track, juce::int64 at)
{
    if (refusedByRender()) return;
    const auto s = snapshot();
    if (! juce::isPositiveAndBelow (track, (int) s.tracks.size())) return;
    const juce::int64 start = snapped (s, juce::jmax ((juce::int64) 0, at));
    const double startBeats = s.tempo.sampleRate > 0.0 ? s.tempo.samplesToBeats ((double) start) : 0.0;
    const double barBeats = juce::jmax (1.0, s.tempo.beatsPerBarAt (startBeats));
    const juce::int64 len = s.tempo.sampleRate > 0.0
        ? juce::jmax ((juce::int64) 1, (juce::int64) std::llround (s.tempo.beatsToSamples (startBeats + barBeats) - (double) start))
        : (juce::int64) (s.rate * 2.0);
    juce::String error;
    const auto made = editor.addMidiClip (track, start, len, {}, error);
    if (! made.valid()) { report (error); return; }
    selectSingleClip ({ made.track, made.clip, true });
    edited();
}

juce::PopupMenu ArrangeView::midiClipMenuItems (const MidiClip& mc) const
{
    juce::PopupMenu menu;
    menu.addItem (1, "Edit in Piano Roll");
    menu.addItem (2, "Quantize");
    menu.addSeparator();
    menu.addItem (8, "Split at playhead");
    menu.addItem (9, "Duplicate");
    menu.addItem (10, "Copy");
    menu.addItem (11, "Cut");
    menu.addItem (5, mc.mute ? "Unmute" : "Mute");
    menu.addItem (6, "Rename...");
    menu.addItem (7, "Lock to beats", true, mc.beatLocked);
    menu.addItem (4, "Export MIDI clip...");
    menu.addSeparator();
    menu.addItem (3, "Delete");
    return menu;
}

void ArrangeView::midiClipMenu (MidiClipRef ref)
{
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size()
        || ref.clip >= (int) s.tracks[(size_t) ref.track].midiClips.size()) return;
    auto menu = midiClipMenuItems (s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip]);
    if (dialogFlag()) return;
    dialogFlag() = true;
    juce::Component::SafePointer<ArrangeView> safe (this);
    menu.showMenuAsync ({}, [safe, ref] (int result)
    {
        if (safe == nullptr) return;
        safe->dialogFlag() = false;
        if (result > 0) safe->midiClipAction (ref, result);
    });
}

void ArrangeView::midiClipAction (MidiClipRef ref, int action)
{
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size()
        || ref.clip >= (int) s.tracks[(size_t) ref.track].midiClips.size()) return;
    if (action != 1 && refusedByRender()) return;   // opening the piano roll changes nothing
    juce::String error;
    switch (action)
    {
        case 1:
            if (onOpenMidiClip) onOpenMidiClip (ref);
            return;
        case 2:
            if (! editor.quantizeMidiClip (ref.track, ref.clip, s.grid, error)) report (error);
            edited();
            return;
        case 4:
            if (onExportMidiClip) onExportMidiClip (ref);
            return;
        case 3:
            if (editor.deleteMidiClip (ref.track, ref.clip, error))
            {
                if (isSelected (ref.track, ref.clip, true))
                    clearSelection();
            }
            else report (error);
            edited();
            return;
        case 5:
            if (! editor.setMidiClipMute (ref.track, ref.clip, ! s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip].mute, error)) report (error);
            edited();
            return;
        case 6:
        {
            const auto& mc = s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip];
            juce::Component::SafePointer<ArrangeView> safe (this);
            askText ("Rename MIDI clip", "The new name", mc.name, [safe, ref, start = mc.start, length = mc.length, name = mc.name] (const juce::String& text)
            {
                if (safe == nullptr || safe->refusedByRender()) return;
                const auto now = safe->snapshot();
                if (! juce::isPositiveAndBelow (ref.track, (int) now.tracks.size())
                    || ! juce::isPositiveAndBelow (ref.clip, (int) now.tracks[(size_t) ref.track].midiClips.size()))
                    return;
                const auto& cur = now.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip];
                if (cur.start != start || cur.length != length || cur.name != name) return; // another clip has that number by now
                juce::String e;
                if (! safe->editor.renameMidiClip (ref.track, ref.clip, text, e)) safe->report (e);
                safe->edited();
            });
            return;
        }
        case 7:
            if (! editor.setMidiClipLock (ref.track, ref.clip, ! s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip].beatLocked, error)) report (error);
            edited();
            return;
        case 8:
        {
            const auto& mc = s.tracks[(size_t) ref.track].midiClips[(size_t) ref.clip];
            if (playhead > (double) mc.start && playhead < (double) mc.end())
            {
                selectSingleClip ({ ref.track, ref.clip, true });
                splitAtPlayhead();
            }
            else report ("The playhead is not inside that clip.");
            return;
        }
        case 9:
            if (const auto copy = editor.duplicateMidiClip (ref.track, ref.clip, error); copy.valid()) selectSingleClip ({ copy.track, copy.clip, true });
            else report (error);
            edited();
            return;
        case 10:
            if (! editor.copyClip ({ ref.track, ref.clip, true }, error)) report (error);
            return;
        case 11:
            if (editor.cutClip ({ ref.track, ref.clip, true }, error)) clearSelection();
            else report (error);
            edited();
            return;
        default:
            return;
    }
}

void ArrangeView::clipAction (ClipRef ref, int action)
{
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size() || ref.clip >= (int) s.tracks[(size_t) ref.track].clips.size()) return;
    const auto c = s.tracks[(size_t) ref.track].clips[(size_t) ref.clip];
    if (refusedByRender()) return;
    juce::String error;

    switch (action)
    {
        case 1:
            if (playhead > (double) c.start && playhead < (double) c.end())
            {
                selectSingleClip (ref);
                splitAtPlayhead();
            }
            else report ("The playhead is not inside that clip.");
            return;
        case 2:
            if (auto copy = editor.duplicateClip (ref.track, ref.clip, error); copy.valid()) selectSingleClip (copy);
            else report (error);
            break;
        case 3:
            if (! editor.copyClip (ref, error)) report (error);
            return;
        case 4:
            if (editor.cutClip (ref, error)) clearSelection();
            else report (error);
            break;
        case 5:
            if (! editor.setClipMute (ref.track, ref.clip, ! c.mute, error)) report (error);
            break;
        case 6:
        {
            const auto clipStart = c.start, clipLength = c.length, clipOffset = c.offset;
            const auto clipName = c.name;
            juce::Component::SafePointer<ArrangeView> safe (this);
            askText ("Clip gain", "Gain in dB, from -100 to +24", juce::String (c.gainDb, 1),
                     [safe, ref, clipStart, clipLength, clipOffset, clipName] (const juce::String& text)
                     {
                         if (safe == nullptr || safe->refusedByRender()) return;
                         if (! text.containsAnyOf ("0123456789")) { safe->report ("Type a number of dB."); return; }
                         const auto now = safe->snapshot();
                         if (! ref.valid() || ! juce::isPositiveAndBelow (ref.track, (int) now.tracks.size())
                             || ! juce::isPositiveAndBelow (ref.clip, (int) now.tracks[(size_t) ref.track].clips.size()))
                             return;
                         const auto& cur = now.tracks[(size_t) ref.track].clips[(size_t) ref.clip];
                         if (cur.start != clipStart || cur.length != clipLength || cur.offset != clipOffset || cur.name != clipName)
                             return;
                         juce::String e;
                         if (! safe->editor.setClipGain (ref.track, ref.clip, text.getFloatValue(), e)) safe->report (e);
                         safe->edited();
                     });
            return;
        }
        case 7:
        {
            const auto clipStart = c.start, clipLength = c.length, clipOffset = c.offset;
            const auto clipName = c.name;
            juce::Component::SafePointer<ArrangeView> safe (this);
            askText ("Rename clip", "The new name", c.name,
                     [safe, ref, clipStart, clipLength, clipOffset, clipName] (const juce::String& text)
                     {
                         if (safe == nullptr || safe->refusedByRender()) return;
                         const auto now = safe->snapshot();
                         if (! ref.valid() || ! juce::isPositiveAndBelow (ref.track, (int) now.tracks.size())
                             || ! juce::isPositiveAndBelow (ref.clip, (int) now.tracks[(size_t) ref.track].clips.size()))
                             return;
                         const auto& cur = now.tracks[(size_t) ref.track].clips[(size_t) ref.clip];
                         if (cur.start != clipStart || cur.length != clipLength || cur.offset != clipOffset || cur.name != clipName)
                             return;
                         juce::String e;
                         if (! safe->editor.renameClip (ref.track, ref.clip, text, e)) safe->report (e);
                         safe->edited();
                     });
            return;
        }
        case 8:
            if (editor.deleteClip (ref.track, ref.clip, error)) clearSelection();
            else report (error);
            break;
        case 9:
            if (! editor.setClipFades (ref.track, ref.clip, (juce::int64) std::llround (0.5 * s.rate), c.fadeOut, error)) report (error);
            break;
        case 10:
            if (! editor.setClipFades (ref.track, ref.clip, c.fadeIn, (juce::int64) std::llround (0.5 * s.rate), error)) report (error);
            break;
        case 11:
            if (! editor.setClipFades (ref.track, ref.clip, 0, 0, error)) report (error);
            break;
        case 14:
            if (! editor.raiseClipToTop (ref.track, ref.clip, error)) report (error);
            break;
        case 15:
            if (! editor.lowerClipToBottom (ref.track, ref.clip, error)) report (error);
            break;
        case 16:
            if (! editor.setClipLock (ref.track, ref.clip, ! c.beatLocked, error)) report (error);
            break;
        case 12:
            if (onLocateMissingAudio) onLocateMissingAudio (ref);
            return;
        case 13:
            if (onRescanMissingAudio) onRescanMissingAudio();
            return;
        default:
            clipToolAction (ref, c, action);
            return;
    }
    edited();
}

// Asks for a number about one clip and applies it to that clip, unless another clip has its place by then.
void ArrangeView::askClipNumber (ClipRef ref, const Clip& c, const juce::String& title, const juce::String& prompt, const juce::String& initial, double lowest, double highest,
                                 std::function<bool (double, juce::String&)> apply)
{
    juce::Component::SafePointer<ArrangeView> safe (this);
    askText (title, prompt, initial, [=, start = c.start, length = c.length, offset = c.offset, name = c.name, call = std::move (apply)] (const juce::String& text)
    {
        const auto run = [=]
        {
            if (safe == nullptr || safe->refusedByRender()) return;
            const auto now = safe->snapshot();
            if (! juce::isPositiveAndBelow (ref.track, (int) now.tracks.size()) || ! juce::isPositiveAndBelow (ref.clip, (int) now.tracks[(size_t) ref.track].clips.size())) return;
            const auto& cur = now.tracks[(size_t) ref.track].clips[(size_t) ref.clip];
            if (cur.start != start || cur.length != length || cur.offset != offset || cur.name != name) return;
            const auto typed = text.trim();
            const double value = typed.getDoubleValue();
            juce::String e;
            if (! typed.containsAnyOf ("0123456789") || ! typed.containsOnly ("0123456789.-+") || value < lowest || value > highest)
                e = "Type a number from " + juce::String (lowest) + " to " + juce::String (highest) + ".";
            else
                call (value, e);
            if (safe == nullptr) return;
            safe->report (e);
            safe->edited();
        };
        // a render may pump messages while it waits: on the next message, when the box this came from is gone
        if (safe != nullptr && safe->headlessDialogs) run();
        else juce::MessageManager::callAsync (run);
    });
}

bool ArrangeView::setClipEffects (ClipRef ref, const std::vector<Editor::ClipEffectSpec>& specs)
{
    Editor::ClipEffectsResult result;
    juce::String error;
    const bool ok = editor.setClipEffects (ref.track, ref.clip, specs, editor.clipEffectsFolder(), false, result, error);
    if (! ok) report (error);
    edited();
    return ok;
}

void ArrangeView::addClipEffect (ClipRef ref, const juce::String& plugin)
{
    if (refusedByRender()) return;
    const auto s = snapshot();
    if (! ref.valid() || ref.track >= (int) s.tracks.size() || ref.clip >= (int) s.tracks[(size_t) ref.track].clips.size()) return;
    std::vector<Editor::ClipEffectSpec> specs;
    for (const auto& fx : s.tracks[(size_t) ref.track].clips[(size_t) ref.clip].fx) specs.push_back ({ fx.plugin, fx.state });
    specs.push_back ({ plugin, {} });
    setClipEffects (ref, specs);
}

void ArrangeView::clipToolAction (ClipRef ref, const Clip& c, int action)
{
    juce::String error;
    const auto stretch = [this, ref] (const Editor::StretchRequest& req, juce::String& e)
    {
        Editor::StretchOutcome out;
        return editor.stretchClipBy (ref.track, ref.clip, req, false, out, e);
    };
    const auto everyTrack = [this]
    {
        std::vector<int> list;
        const auto s = snapshot();
        for (int i = 0; i < (int) s.tracks.size(); ++i)
            if (s.tracks[(size_t) i].kind != TrackKind::Bus) list.push_back (i);
        return list;
    };
    if (action >= clipEffectRemoveFirst)
    {
        const auto at = (size_t) (action - clipEffectRemoveFirst);
        if (at >= c.fx.size()) return;
        std::vector<Editor::ClipEffectSpec> specs;
        for (size_t i = 0; i < c.fx.size(); ++i)
            if (i != at) specs.push_back ({ c.fx[i].plugin, c.fx[i].state });
        setClipEffects (ref, specs);
        return;
    }
    switch (action)
    {
        case clipStretch:
            askClipNumber (ref, c, "Stretch", "The length in per cent of the file's, from 25 to 400", juce::String (c.stretch * 100.0, 1), 25.0, 400.0, [stretch] (double v, juce::String& e)
            {
                Editor::StretchRequest req;
                req.ratio = v / 100.0;
                return stretch (req, e);
            });
            return;
        case clipPitch:
            askClipNumber (ref, c, "Pitch", "Semitones, from -24 to 24; the length stays", juce::String (c.pitch, 2), -24.0, 24.0, [stretch] (double v, juce::String& e)
            {
                Editor::StretchRequest req;
                req.pitch = v;
                return stretch (req, e);
            });
            return;
        case clipFastStretch:
        case clipUnstretch:
        {
            Editor::StretchRequest req;
            if (action == clipFastStretch) req.fast = ! c.stretchFast;
            else { req.ratio = 1.0; req.pitch = 0.0; req.fast = false; }
            if (! stretch (req, error)) report (error);
            break;
        }
        case clipStripSilence:
            askClipNumber (ref, c, "Strip silence", "Quieter than this many dB is silence, from -120 to 0", "-50", -120.0, 0.0, [this, ref] (double v, juce::String& e)
            {
                Editor::SilenceParams p;
                p.thresholdDb = v;
                Editor::SilenceResult result;
                if (! editor.stripSilence (ref.track, ref.clip, p, false, result, e)) return false;
                if (result.nothingToCut) e = "Nothing in the clip is quieter than that for long enough: it is as it was.";
                else clearSelection();   // the clip is several now
                return true;
            });
            return;
        case clipRippleDelete:
        case clipRippleDeleteAll:
        {
            std::vector<Editor::RippleMove> moves;
            if (editor.rippleDeleteClip (ref.track, ref.clip, action == clipRippleDeleteAll ? everyTrack() : std::vector<int>(), false, moves, error)) clearSelection();
            else report (error);
            break;
        }
        case clipRippleMove:
        case clipRippleMoveAll:
        {
            std::vector<Editor::RippleMove> moves;
            if (! editor.rippleMoveClip (ref.track, ref.clip, (juce::int64) std::llround (playhead), action == clipRippleMoveAll ? everyTrack() : std::vector<int>(), false, moves, error)) report (error);
            break;
        }
        case clipEffectAdd:
            if (onAddClipEffect) onAddClipEffect (ref);
            return;
        case clipEffectsFromTrack:
        {
            std::vector<Editor::ClipEffectSpec> specs;
            if (! editor.chainAsClipEffects (ref.track, specs, error)) { report (error); return; }
            setClipEffects (ref, specs);
            return;
        }
        case clipEffectsRestore:
            setClipEffects (ref, {});
            return;
        default:
            return;
    }
    edited();
}
} // namespace olympus::gui
