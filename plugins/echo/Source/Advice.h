// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "DSP/Engine.h"
#include <cstdio>
#include <pantheon/ui/Note.h>
#include <string>
#include <vector>

namespace echo
{
// What the editor tells the user about the settings, so that a delay is not used for what it cannot do. Plain C++, no JUCE (the notes are shared/ui Note.h);
// each rule restates a limit under "Limits" in the README, and UiCheck pins it.
struct AdviceInput
{
    EngineParams params;
    double bpm = kDefaultBpm;
    bool hostTempo = false; // whether the host said a tempo
};

inline std::vector<ui::Note> adviceFor (const AdviceInput& in)
{
    std::vector<ui::Note> notes;
    const auto warn = [&] (std::string t) { notes.push_back ({ ui::Severity::warning, std::move (t) }); };
    const auto info = [&] (std::string t) { notes.push_back ({ ui::Severity::info, std::move (t) }); };
    const auto& p = in.params;
    const double ms = repeatMs (p, in.bpm);

    if (p.mix <= 0.001f)
        warn ("MIX is 0 %: no echo is heard. Raise it, or set 100 % on a send.");
    if (p.feedback >= 0.95f)
        warn ("FEEDBACK this high hardly fades, and piles up while sound keeps coming in. Use it for a moment.");
    if (p.lowCutHz >= p.highCutHz)
        warn ("LOW CUT is above HIGH CUT: hardly anything is left of the echo.");
    if (p.sync && ! in.hostTempo)
        info ("SYNC: the host says no tempo, so 120 BPM is used.");
    if (ms < 40.0 && p.mix > 0.001f && p.mix < 0.999f)
        info ("Under 40 ms you hear a colour or a doubling, not an echo: check it in mono.");
    if (p.mix >= 0.999f)
        info ("MIX 100 %: only the echoes. Right on a send; on the track itself the sound is gone.");
    if (p.mix > 0.3f && p.mix < 0.999f && p.duckDb < 0.1f && ms >= 40.0)
        info ("The echoes are loud next to the sound. DUCK holds them down while it plays, so it stays clear.");
    if (p.lowCutHz < 60.0f && p.feedback > 0.5f)
        info ("Low notes pile up in the repeats. LOW CUT at 150 Hz or more keeps the bass clean.");
    return ui::ordered (std::move (notes));
}

inline const char* guideTitle() { return "Echo Repeat"; }

inline const char* guideText()
{
    return "FOR\n"
           "Repeats of a sound: a slap behind a voice, notes that answer a line in the gaps, a wide double, or a long run of dub echoes. TIME is the gap between repeats; with SYNC on it is a note "
           "at the host's tempo. FEEDBACK is how much of each echo comes back as the next.\n\n"
           "PLACING IT\n"
           "On a send, set MIX to 100 % and use the send for the level. On the track itself, MIX leaves your sound whole up to 50 % and only then takes it away. An echo sits behind the sound when it is "
           "darker and thinner: LOW CUT and HIGH CUT work inside the loop, so each repeat loses a little more. DUCK turns the echoes down while the sound plays and lets them up in the gaps.\n\n"
           "THE SIDES\n"
           "STEREO keeps left and right apart, PING-PONG throws the echoes from side to side, MONO keeps them in the middle. OFFSET makes the right side late or early.\n\n"
           "NOT FOR\n"
           "It is not a reverb (Aether is) and does not make a room. Echoes shorter than about 40 ms are heard as colour, and can cancel in mono. Changing TIME fades to the new time over 40 ms: it does not bend the pitch as a tape would.";
}
} // namespace echo
