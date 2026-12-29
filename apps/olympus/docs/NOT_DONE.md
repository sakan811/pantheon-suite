# Olympus: what it does not do (do not describe it as done)

## To fix

- **Freezing a track with a keyed plugin renders it without its key**: the source track is not played while the track is frozen, so a ducking is not in the frozen audio.
- **What a batch takes out is destroyed under the lock** (`Editor::runBatch`). In the window that is a session import that is taken back: playback may miss blocks for it.
- **A slot's dry and wet are not aligned**: a plugin with latency and a wet below 1 mixes its late output with the dry signal of the moment.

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
- **Third-party plugins:** the tests use `test::GainPlugin`. Hermes alone has been hosted for real, on Linux, by hand and by the real-plugin check (`OLYMPUS_PLUGIN_DIR`); no correction plugin has run in the monitor chain.
- **The window:** drags, menus, other sizes, native dialogs, the autosave timer and automation passes with a playing transport.
