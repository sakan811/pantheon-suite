// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Parameters.h"
#include <pantheon/ui/Presets.h>

// Starting points for the jobs a reverb is most often used on. A preset sets every control: what it does not list is back at its default. The ones made for a
// send are at MIX 100 %; the others sit on the track itself.
namespace aether
{
inline const std::vector<ui::Preset>& presets()
{
    static const std::vector<ui::Preset> list
    {
        { "Init", {}, "The starting point: a 2 s hall with 20 ms of pre-delay and a soft top, at a quarter of the mix." },
        { "Vocal Plate", { { id::type, 3.0f }, { id::preDelay, 35.0f }, { id::decay, 1.7f }, { id::lowRatio, 0.7f }, { id::highRatio, 0.6f }, { id::lowCut, 250.0f }, { id::highCut, 9000.0f }, { id::duck, 4.0f }, { id::mix, 1.0f } },
          "For a send (MIX 100 %): dense and bright, 35 ms behind the voice so the words stay in front, and lower while it sings." },
        { "Drum Room", { { id::type, 0.0f }, { id::preDelay, 0.0f }, { id::size, 0.45f }, { id::decay, 0.5f }, { id::lowRatio, 0.8f }, { id::early, 0.9f }, { id::mod, 0.0f }, { id::lowCut, 120.0f }, { id::mix, 0.18f } },
          "Half a second of room, mostly first reflections: puts close drums in one place. Leave the kick out of it." },
        { "Snare Plate", { { id::type, 3.0f }, { id::preDelay, 10.0f }, { id::size, 0.4f }, { id::decay, 1.1f }, { id::lowRatio, 0.5f }, { id::highRatio, 0.7f }, { id::lowCut, 300.0f }, { id::mix, 1.0f } },
          "For a send (MIX 100 %): a short bright tail for a snare. At a fast tempo shorten DECAY until it ends before the next hit." },
        { "String Hall", { { id::type, 2.0f }, { id::preDelay, 25.0f }, { id::size, 0.7f }, { id::decay, 2.8f }, { id::lowRatio, 1.15f }, { id::highRatio, 0.4f }, { id::highCut, 8000.0f }, { id::mix, 0.3f } },
          "A large, warm hall for strings, pads and slow piano. Too long for a busy arrangement: it covers the gaps." },
        { "Mix Glue Room", { { id::type, 1.0f }, { id::preDelay, 5.0f }, { id::size, 0.35f }, { id::decay, 0.7f }, { id::lowRatio, 0.5f }, { id::early, 0.7f }, { id::lowCut, 300.0f }, { id::highCut, 7000.0f }, { id::mix, 1.0f } },
          "For a send (MIX 100 %) that every track shares a little of, so they seem to stand in one room. Barely heard until it is muted." },
        { "Endless Pad", { { id::type, 2.0f }, { id::preDelay, 60.0f }, { id::size, 1.0f }, { id::decay, 12.0f }, { id::lowRatio, 0.8f }, { id::highRatio, 0.35f }, { id::early, 0.0f }, { id::mod, 1.0f }, { id::lowCut, 250.0f }, { id::mix, 0.45f } },
          "Twelve seconds of moving wash: sound design and drones. Chords that change run into each other." },
        { "Spoken Space", { { id::type, 0.0f }, { id::size, 0.25f }, { id::decay, 0.3f }, { id::early, 0.6f }, { id::lowCut, 200.0f }, { id::highCut, 8000.0f }, { id::mix, 0.08f } },
          "A small dry room for a voice recorded too close to a dead wall. It does not hide a bad room that is already in it." },
    };
    return list;
}
} // namespace aether
