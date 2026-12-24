// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Parameters.h"
#include <pantheon/ui/Presets.h>

// Starting points for the jobs a delay is most often used on. A preset sets every control: what it does not list is back at its default. The ones made for a
// send are at MIX 100 %; the others sit on the track itself.
namespace echo
{
inline const std::vector<ui::Preset>& presets()
{
    static const std::vector<ui::Preset> list
    {
        { "Init", {}, "The starting point: 350 ms, 35 % feedback, stereo, the echoes a little darker and thinner than the sound." },
        { "Vocal Slap", { { id::time, 110.0f }, { id::mode, 2.0f }, { id::feedback, 0.08f }, { id::lowCut, 200.0f }, { id::highCut, 5000.0f }, { id::drive, 0.2f }, { id::mix, 0.16f } },
          "One short echo behind a voice: body and closeness without a tail you notice. Not for a fast, wordy part at a high MIX." },
        { "Vocal Throw", { { id::sync, 1.0f }, { id::division, 8.0f }, { id::mode, 1.0f }, { id::feedback, 0.45f }, { id::lowCut, 300.0f }, { id::highCut, 4000.0f }, { id::duck, 9.0f }, { id::mix, 1.0f } },
          "For a send (MIX 100 %): quarter notes from side to side that step back while the voice sings. Automate the send on the last word." },
        { "Dotted Lead", { { id::sync, 1.0f }, { id::division, 7.0f }, { id::feedback, 0.38f }, { id::lowCut, 180.0f }, { id::highCut, 5500.0f }, { id::duck, 6.0f }, { id::mix, 0.22f } },
          "Dotted eighths that fill the gaps of an eighth-note line (guitar, synth lead). It blurs a part that is already busy." },
        { "Wide Doubler", { { id::time, 18.0f }, { id::offset, 9.0f }, { id::feedback, 0.0f }, { id::lowCut, 250.0f }, { id::highCut, 9000.0f }, { id::modDepth, 0.25f }, { id::modRate, 0.4f }, { id::mix, 0.35f } },
          "Two short, moving copies, one per side: width for a mono part. Check it in mono: copies this short colour the sound." },
        { "Worn Tape", { { id::time, 380.0f }, { id::feedback, 0.55f }, { id::lowCut, 160.0f }, { id::highCut, 2800.0f }, { id::drive, 0.6f }, { id::modDepth, 0.35f }, { id::modRate, 0.7f }, { id::mix, 0.24f } },
          "Dark, saturated echoes that drift in pitch and sink into the mix. Too soft for a rhythm that has to be heard." },
        { "Dub Feedback", { { id::sync, 1.0f }, { id::division, 7.0f }, { id::mode, 1.0f }, { id::feedback, 0.82f }, { id::lowCut, 350.0f }, { id::highCut, 2500.0f }, { id::drive, 0.7f }, { id::modDepth, 0.15f }, { id::mix, 1.0f } },
          "For a send (MIX 100 %): a long run of narrowing repeats to throw single hits into. It fills the mix if it is left open." },
        { "Metal Ring", { { id::time, 6.0f }, { id::feedback, 0.88f }, { id::lowCut, 20.0f }, { id::highCut, 12000.0f }, { id::mix, 0.4f } },
          "So short that it becomes a pitch (about 167 Hz): a resonator for drums and noise in sound design. No echo is heard." },
    };
    return list;
}
} // namespace echo
