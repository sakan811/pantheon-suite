// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "DSP/Engine.h"
#include <pantheon/ui/Note.h>
#include <string>
#include <vector>

namespace aether
{
// What the editor tells the user about the settings, so that a reverb is not used for what it cannot do. Plain C++, no JUCE (the notes are shared/ui Note.h);
// each rule restates a limit under "Limits" in the README, and UiCheck pins it.
struct AdviceInput
{
    EngineParams params;
};

inline std::vector<ui::Note> adviceFor (const AdviceInput& in)
{
    std::vector<ui::Note> notes;
    const auto warn = [&] (std::string t) { notes.push_back ({ ui::Severity::warning, std::move (t) }); };
    const auto info = [&] (std::string t) { notes.push_back ({ ui::Severity::info, std::move (t) }); };
    const auto& p = in.params;

    if (p.mix <= 0.001f)
        warn ("MIX is 0 %: no reverb is heard. Raise it, or set 100 % on a send.");
    if (p.lowCutHz < 60.0f && p.lowRatio >= 1.0f && p.mix > 0.001f)
        warn ("Bass goes into the reverb and stays there: it turns the low end to mud. Raise LOW CUT to 150 Hz or more.");
    if (p.mix >= 0.999f)
        info ("MIX 100 %: only the reverb. Right on a send; on the track itself the sound is gone.");
    if (p.decayS >= 5.0f)
        info ("A decay this long covers the gaps between phrases and chords. DUCK or a shorter DECAY clears them.");
    if (p.type == Type::plate && p.early > 0.001f)
        info ("A plate has no early reflections: EARLY does nothing here.");
    if (p.mix > 0.4f && p.mix < 0.999f && p.duckDb < 0.1f)
        info ("The reverb is loud next to the sound: it moves back in the mix. Lower MIX, or use DUCK.");
    if (p.preDelayMs >= 100.0f)
        info ("A pre-delay this long is heard as an echo before the reverb.");
    return ui::ordered (std::move (notes));
}

inline const char* guideTitle() { return "Aether Hall"; }

inline const char* guideText()
{
    return "FOR\n"
           "Putting a dry sound in a place: a small ROOM, a dense CHAMBER, a wide HALL or a bright PLATE. DECAY is measured: at 2 s the middle of the sound is 60 dB down after two seconds, and LOW X and "
           "HIGH X say how much longer or shorter the bass and the treble ring.\n\n"
           "PLACING IT\n"
           "On a send, set MIX to 100 % and use the send for the level, so several tracks share one space. On the track itself, MIX leaves your sound whole up to 50 % and only then takes it away. PRE-DELAY of 20 to 40 ms "
           "keeps a voice in front of its own reverb. EARLY is the first reflections: more of them brings the walls closer. DUCK turns the reverb down while the sound plays.\n\n"
           "KEEPING IT CLEAN\n"
           "LOW CUT at 150 to 300 Hz keeps the bass out of the tail, and HIGH X under 0.6 stops it from hissing. Shorten DECAY until the tail is gone before the next phrase.\n\n"
           "NOT FOR\n"
           "It is not a copy of a real place (it uses no recording of one), and it cannot take away a room that is already in a recording. For repeats use Echo.";
}
} // namespace aether
