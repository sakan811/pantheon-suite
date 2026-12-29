---
name: olympus-arrange-sound
description: Arrange a song or design a sound in Olympus without hearing it, by measuring. Use when asked to arrange, build up, restructure or write parts for a song, to make or change a synth sound, to choose a delay or reverb, or to match a reference's structure or sound.
---

Arrange and design sounds through the `olympus` MCP server. You cannot hear; the listening tools turn sound into numbers, words and a picture. Only one agent may use the server at a time (see `olympus-mix-master`, Delegation).

## The loop, for everything here

1. Say what the user wants as something a tool can measure ("the chorus lifts" → the chorus is louder, wider and has more parts than the verse).
2. `save_snapshot`, measure, change **one** thing, measure again. Keep it only if the number you named moved the right way; else `restore_snapshot`.
3. End with what you changed, the numbers, and a short list of what the user should listen for. Never say that something sounds good.

| Question | Tool |
|---|---|
| How does the song move, who plays when, where is it empty or crowded? | `describe_arrangement` |
| Key, chords, wrong notes, clashing parts, muddy bass voicings | `describe_harmony` |
| Is a part early or late, does it swing, do kick and bass lock? | `describe_rhythm` |
| Is each part heard, and what covers it? | `describe_mix` |
| Which bar is loudest, thinnest, widest? | `measure_over_time` |
| What does this note or sample sound like? | `describe_sound` |
| What does this plugin or chain really do? | `measure_plugin`; to this song, `describe_chain` |
| Did the change help, apart from being louder? | `compare_audio` |
| What is going on in these bars? (if you can see pictures) | `view_audio`, a few bars at a time |

## Arranging

1. `describe_arrangement` and `describe_harmony` first; tell the user in plain words what the song does now. With a reference, run `describe_arrangement(file=...)` on it and compare the sections' levels, attacks per bar and parts, never its notes.
2. **Subtract before you add.** Most flat songs have everything playing all the time. Take parts out of the verse before adding any to the chorus.
3. Give each section one reason to exist: something enters, leaves, opens up or changes rhythm. Check that its `change` line says what you meant.
4. Keep parts out of each other's range (`describe_harmony` gives them), at most one busy part at a time, and no close intervals below about C3.
5. New parts: `add_midi_clip`, then `add_notes` or `step_sequence`, on chords from `describe_harmony` and with the grid, swing and lateness `describe_rhythm` gives for the parts they play with. Put markers on the sections, so the later calls use them.
6. Transitions: a filter or level ramp with `set_automation`, a bar with the drums out, or an *Echo Repeat* `Vocal Throw` on the last word.

## Sound design

1. Turn the word into numbers before touching a knob:

| The user says | What it usually measures as |
|---|---|
| plucky, punchy | attack under 10 ms, dies away by itself |
| pad, soft | attack over 100 ms, holds, long release |
| bright / dark | brightness high / low against the note; compare start, middle and end |
| warm | strong low harmonics, few above the tenth, little noise |
| hollow | odd harmonics strong, even ones weak |
| thick, wide | several detuned voices, width up (check the mono figure) |
| alive | vibrato, tremolo or brightness that moves |

2. Choose from what the user has: `list_library` says which models, kits and libraries of each instrument they own. Never name one from what you know of the product; ask about an `unknown` one or a plugin in `not_told`, and keep the answer with `set_library`.
3. Put the instrument on a MIDI track (`Selene Poly` in the suite), `list_presets`, start from the nearest (guitars, basses, bowed and plucked strings are the `STRING` ones: `MIX` and `SUB` at 0% leave the string alone; `Mono` with overlapping notes slurs or hammers on), and call `describe_sound` at the notes and velocities the part plays, not only at C4.
4. Matching a sample: `describe_sound(file=...)` gives the target; work in the order attack and hold, harmonics, brightness over time, movement, then effects.
5. Before trusting a setting of any plugin, `measure_plugin` it: it reports the ratio, times and tone the plugin really has.

## Delay and reverb

- One of each on a bus for the whole song (`MIX 100 %` on the bus, the amount set by the sends) keeps the tracks in one place. Put them on the track only when the effect belongs to that sound alone.
- `Aether Hall`: DECAY so that the tail is gone before the next phrase (at 120 BPM a bar is 2 s), LOW CUT 150-300 Hz, PRE-DELAY 20-40 ms on a voice. `measure_plugin` reports the decay.
- `Echo Repeat`: SYNC on, HIGH CUT lower than the sound's own top, DUCK 6-9 dB on a voice. `measure_plugin` reports the echo times.
- Check the send with `compare_audio` against the snapshot: more width and a lower punch figure than you meant is too much.

## What the tools do not know

Whether a melody is good, a groove feels right, words can be understood or a sound suits the song. Chords read from sound (not notes) can be wrong when the mix is dense. Say so, and ask.
