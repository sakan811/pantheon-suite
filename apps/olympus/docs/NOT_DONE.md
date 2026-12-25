# Olympus: what it does not do (do not describe it as done)

## To fix

- **Latency compensation is per route**, not per path through sends, buses and sidechains.
- **The loop's wrap and the end of the audio are not ramped**, so a click there is possible.
- **The master's live loudness** counts 100 ms blocks, not the overlapped 400 ms of the offline measure, and gets nothing from a block played by the snapshot fallback (`processBlockFromSnapshot`).
- **Objects the audio thread has seen are freed under the lock**, with no deferred deletion; no fault from it is known.

## Not planned

Say so if asked; build one only when the user asks for it.

- Clips are held whole in memory; nothing streams from disk. Stretching is offline.
- Plugins are edited in their own windows, with no inline panel, and are listed by the FX button, not drawn on the arrangement. A clip's effects have no window: they take a plugin's defaults or the settings of the track's plugins.
- Only the playlist that plays is drawn. A take's sub-lane shows a block, not its waveform, and a comp is not drawn there. Recording again on a track adds another take group.
- The Export dialog has no dither switch, true-peak target or free ranges; the server's `export_mix` has them.
- The journal records what the server is asked, not the window's edits. Some refusals carry the generic `fix`.
- Sessions are imported from DAWproject and `.rpp` only, without their plugins and with little of their automation; the DAWproject reader has been checked only against files the tests build.

## Checked only by the tests, never by a person

By hand on a Mac, with a real device: the list is in [STATUS.md](../../../docs/STATUS.md#by-hand-on-a-mac). Until then none of this is described as verified:

- **Sound:** nothing has been listened to: clips, the loop's wrap, the metronome, stretching, export dither, monitoring.
- **Devices:** no check opens an audio or MIDI device. Recording, its placement and latency, the microphone prompt, a device that stops or changes, and a stalled disk (about six seconds of buffer, then the lost samples are counted and shown) have run only against a fake device.
- **Parallel tracks** give the same bytes as serial ([91]) and are off by default; no speed-up has been measured on a device.
- **Third-party plugins:** the tests use `test::GainPlugin`. Hermes alone has been hosted by hand, on Linux, and the real-plugin check (`OLYMPUS_PLUGIN_DIR`) has not been run on the clip engine; no correction plugin has run in the monitor chain.
- **The window:** drags, menus, other sizes, native dialogs, the autosave timer and automation passes with a playing transport.
