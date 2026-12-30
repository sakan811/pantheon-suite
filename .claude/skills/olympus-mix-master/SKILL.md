---
name: olympus-mix-master
description: Mix or master stems and tracks using the olympus MCP server, the Pantheon mixing chain (every track and its sends) and the mastering chain. Use when asked to mix, master, or remaster audio in Olympus.
---

Mix and master stems or stereo mixes in Olympus through the `olympus` MCP server and the Pantheon suite, verifying every change with objective audio analysis.

## Delegation & Concurrency

`olympus` is a single-session MCP server holding one active project in memory. Subagents calling `new_project`, `open_project`, or any `set_*` / `add_*` / `remove_*` / `move_*` / `render_stems` / `save_project` tool must run **sequentially** (never concurrently), or they will overwrite each other's session state. Read-only design, `.olympus` inspection, and `audio-qa` agents using stateless `olympus:analyze_audio(file=...)` may run in parallel.

## Pantheon Mixing Chain

On each track, in the order of [README.md](../../../README.md#mix-and-master-with-the-suite). Insert a stage only for a problem a tool measured:

1. `Harmonia Pitch` — pitch, on one solo voice only and first, before anything that colours it. Set key and scale, block notes the song never uses. Never on chords, stacks or a full mix. For single wrong notes tune the file in Orpheus before the mix instead, not both
2. `Hermes Level` — trim, so that the stages after it get a sane level; leave `LISTEN` on `Stereo` and `REF` off
3. `Apollo Curve` — corrective EQ (HPF, one or two cuts where `describe_mix` says `mostly_at`)
4. `Iris Prism` — a resonance that comes and goes
5. `Nemesis Hush` — sibilance, on voices and bright percussion
6. `Hera Bond` — level that moves too much, `<= 3 dB` of gain reduction, same overrides as below
7. `Dionysus Warmth` — harmonics on a part that is thin or dull, same overrides as below
8. `Hestia Space` — room between stems, last. On every stem that shares a band with another (one instance alone does nothing, unless the other track feeds its sidechain): same `MIX` on all, a `ROLE` for each, `IMPORTANCE` up on the lead. Keep `CARVE` under `9 dB` and `RELEASE` at `200 ms` or more

Around the inserts:

- The source can be anything, and the chain after it is the same:
  - A recording or audio file (`add_track`, `add_clip`): `check_stems` first. A solo voice starts at step 1, everything else at step 2.
  - Any installed instrument, the suite's or another maker's (`list_plugins`, `list_library` for which of its sounds the user has, then `set_instrument` on a MIDI track): `check_midi` on its part and `describe_sound` on its sound, turn off its built-in reverb, delay and limiter where the sends and the master do that job, and start at step 2, since many come out hot.
  - Keep the instruments and effects the user already chose. Another maker's effect may take a step's place: leave it there, `measure_plugin` it, and do not add ours for the same job. Its parameter names and defaults are its own, so read them before setting any.
- Source: `Selene Poly` is the suite's own instrument for a MIDI track that has none; its sound is settled first (`olympus-arrange-sound` skill).
- Send: `Echo Repeat` (delay), on a bus at `MIX 100 %`, `SYNC` on, `DUCK` on a voice.
- Send: `Aether Hall` (reverb), on a bus at `MIX 100 %`, `LOW CUT 150-300 Hz`, `PRE-DELAY 20-40 ms` on a voice.

Set faders and pans before the chain, `Hestia Space` after all other inserts, sends last. Echo and reverb never go on the master.

## Pantheon Mastering Chain

Follow the canonical signal-flow order defined in [README.md](../../../README.md#mix-and-master-with-the-suite):

1. `Apollo Curve` — corrective EQ (HPF, surgical notches, gentle tonal tilt)
2. `Iris Prism` — dynamic EQ (tame transient resonances without dulling)
3. `Nemesis Hush` — de-esser (control sibilance and upper-mid harshness)
4. `Atlas Span` — multiband dynamics (even out band energy independently)
5. `Hera Bond` — glue compressor (cohesive bus dynamics)
6. `Dionysus Warmth` — saturation (subtle harmonic density)
7. `Hephaestus Forge` — harmonic balance (fill upper harmonics / missing fundamentals)
8. `Castor Pair` — stereo width & mono bass (tighten low end, shape side width)
9. `Aegis Ceiling` — true-peak limiter, the last stage that changes the sound: set the loudness with its `GAIN`, never with a trim after it

Then two that only measure, after the limiter:

- Check: `Hermes Level` — loudness, true peak, mono and side checks (`TRIM` at `0 dB`)
- Check: `Themis Verdict` — tonal balance, translation, Master Plan

Insert stages 1 to 8 only where the source material needs them; bypass or omit a stage whose problem is absent. `Aegis Ceiling` and the two checks are always there.

The plugins of the mixing chain that are not listed here (`Harmonia Pitch`, `Hestia Space`, `Selene Poly`, `Echo Repeat`, `Aether Hall`) never go on the master.

## Workflow Steps

1. **Analyze source & set targets:**
   Run `olympus:check_stems` on the stems (all in one call) and `olympus:check_midi` on MIDI parts first: a clipped take, a dead or inverted channel or a stem exported twice is repaired or replaced, not mixed around. `suspected` findings are leads: ask or look before you act on one.
   Select a reference curve (`modern_pop`, `electronic`, `rock`, `acoustic`, or `flat`) and run `olympus:analyze_audio(file=..., target=<curve>, target_lufs=-14)` on the source stems or mix. Record baseline numbers and set concrete targets:
   - Tonal balance `ok` across all 6 bands (Sub, Bass, Low-Mid, Midrange, Upper-Mid, High)
   - `resonance_rings: []` and `harshness.detected: false` (`null`: not measured, which is no pass)
   - Target integrated LUFS (typically `-14 LUFS` for streaming unless otherwise requested)
   - True peak `<= -1.0 dBTP` and `0` clipped samples
   - LRA and crest factor / PLR preserved (avoid halving source LRA)
   - Stereo correlation `>= 0.75`, `mono_loss_db <= 0.5 dB`, `low_end_mono_loss_db <= 0.1 dB`, L/R balance near `0 dB`

2. **Gain staging & safe plugin defaults:**
   - If the source `RMS > -12 dBFS`, trim the track fader or input gain (`Hermes Level` / track volume) down before dynamics and saturation so plugins operate in their linear sweet spot.
   - Override aggressive plugin defaults immediately after inserting:
     - `Hera Bond`: default `-18 dB` threshold is too hot for most mixes — raise threshold and use gentler ratio / parallel mix (`<= 2–3 dB` gain reduction).
     - `Dionysus Warmth`: override the aggressive `+12 dB` drive / `100%` mix default — set `drive <= +4.0 dB` and `mix <= 35%`, and keep oversampling `>= 2x` (or enable `ADAA: On` when running at `1x`, since `ADAA` acts at `1x` only).
     - `Aegis Ceiling`: set ceiling `<= -1.1 dBTP` with `True Peak: On`.
   - Verify `Hephaestus Forge` keeps oversampling `>= 2x` (defaults to `4x`) to avoid aliasing.

   - **Balance before processing.** `describe_mix`: set faders from `against_the_rest_db` and `clear_percent`, the lead first. If a part is covered, move the pan or cut the part named in `covered.by` around `mostly_at`, and only then boost. Call it again after each move. When mastering, `measure_over_time` shows which bars drive the limiter.

3. **Tune stage-by-stage & iterate:**
   `save_snapshot` before each stage. `measure_plugin` says what the stage does to test signals (tone, ratio, times, distortion), `describe_chain` what every stage does to this song (dB turned down, in which bars and band), and `compare_audio` with the snapshot says what changed with loudness matched, so louder is not mistaken for better; `restore_snapshot` when it is worse. `analyze_audio` advising more than 4 dB means the balance or the arrangement is off, not the EQ: `describe_arrangement` shows which part.
   Adjust one FX parameter group at a time toward a single measurable goal (e.g., taming a low-mid buildup in `Apollo Curve` or `Iris Prism`, tightening `< 120 Hz` in `Castor Pair`). Render or export a check pass and run `olympus:analyze_audio` after changes. Iterate until all target metrics pass with `0` clipped samples and no resonance or harshness warnings.

4. **Save, render & verify:**
   Save the `.olympus` project with `save_project`, render 24-bit WAV output with `render_stems`, and run the `audio-qa` skill on the rendered file and saved `.olympus` project before calling the mix/master complete.
