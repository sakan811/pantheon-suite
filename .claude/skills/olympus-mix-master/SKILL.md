---
name: olympus-mix-master
description: Mix or master stems and tracks using the olympus MCP server and the 11-stage Pantheon mastering chain. Use when asked to mix, master, or remaster audio in Olympus.
---

Mix and master stems or stereo mixes in Olympus through the `olympus` MCP server and the Pantheon suite, verifying every change with objective audio analysis.

## Delegation & Concurrency

`olympus` is a single-session MCP server holding one active project in memory. Subagents calling `new_project`, `open_project`, or any `set_*` / `add_*` / `remove_*` / `move_*` / `render_stems` / `save_project` tool must run **sequentially** (never concurrently), or they will overwrite each other's session state. Read-only design, `.olympus` inspection, and `audio-qa` agents using stateless `olympus:analyze_audio(file=...)` may run in parallel.

## 11-Stage Pantheon Mastering Chain

Follow the canonical signal-flow order defined in [README.md](../../../README.md#theme):

1. `Apollo Curve` — corrective EQ (HPF, surgical notches, gentle tonal tilt)
2. `Iris Prism` — dynamic EQ (tame transient resonances without dulling)
3. `Nemesis Hush` — de-esser (control sibilance and upper-mid harshness)
4. `Atlas Span` — multiband dynamics (even out band energy independently)
5. `Hera Bond` — glue compressor (cohesive bus dynamics)
6. `Dionysus Warmth` — saturation (subtle harmonic density)
7. `Hephaestus Forge` — harmonic balance (fill upper harmonics / missing fundamentals)
8. `Castor Pair` — stereo width & mono bass (tighten low end, shape side width)
9. `Aegis Ceiling` — true-peak limiter (catch inter-sample peaks and set ceiling)
10. `Hermes Level` — loudness & metering (trim, mono/side checks, BS.1770 metering)
11. `Themis Verdict` — final mastering check (tonal balance, translation, Master Plan)

Only insert the stages the source material actually needs; bypass or omit stages whose problem is absent.

Space is not a stage of this chain: `Echo Repeat` (delay) and `Aether Hall` (reverb) go on buses fed by sends, at `MIX 100 %`, while mixing and never on the master; settings are in the `olympus-arrange-sound` skill.

## Workflow Steps

1. **Analyze source & set targets:**
   Run `olympus:check_stems` on the stems (all in one call) and `olympus:check_midi` on MIDI parts first: a clipped take, a dead or inverted channel or a stem exported twice is repaired or replaced, not mixed around. `suspected` findings are leads: ask or look before you act on one.
   Select a reference curve (`modern_pop`, `electronic`, `rock`, `acoustic`, or `flat`) and run `olympus:analyze_audio(file=..., target=<curve>, target_lufs=-14)` on the source stems or mix. Record baseline numbers and set concrete targets:
   - Tonal balance `ok` across all 6 bands (Sub, Bass, Low-Mid, Midrange, Upper-Mid, High)
   - `resonance_rings: []` and `harshness.detected: false`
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
