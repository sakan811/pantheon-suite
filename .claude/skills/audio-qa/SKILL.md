---
name: audio-qa
description: Quality-assurance check for mixed or mastered audio files and .olympus projects, verifying loudness, headroom, tonal balance, stereo phase, and absence of clipping or over-compression. Use when asked to QA, audit, or check rendered audio.
---

Audit rendered audio files and `.olympus` projects against objective mastering quality thresholds.

## Parallelism Note

Never call `olympus:new_project` or `olympus:open_project` from parallel subagents, as `olympus` holds a single active session. To audit projects safely (including from parallel QA agents), inspect `.olympus` XML files directly on disk and call stateless `olympus:analyze_audio(file=...)` on audio paths.

## Checklist

1. **Inspect `.olympus` chain settings for aggressive defaults:**
   Read the `.olympus` project file on disk (and/or inspect live parameters if already open in a sequential session) and flag:
   - `Hera Bond`: `-18 dB` threshold on hot sources or excessive ratio / gain reduction
   - `Dionysus Warmth`: `drive > +4.0 dB`, `mix > 35%`, or `1x` oversampling with `ADAA: Off` (`ADAA` acts at `1x` only)
   - `Hephaestus Forge`: oversampling `< 2x`
   - `Aegis Ceiling`: ceiling `> -1.0 dBTP` or `True Peak: Off`
   - Hot track faders feeding stages without trim when source `RMS > -12 dBFS`

2. **Compare source vs. rendered output via `olympus:analyze_audio`:**
   Run `olympus:analyze_audio(file=..., target=<curve>, target_lufs=-14)` on both the source and the rendered file and verify:
   - Integrated LUFS meets the target without squashing dynamics
   - LRA preservation (flag if rendered LRA is halved or collapsed relative to source)
   - True peak `<= -1.0 dBTP` and `0` clipped samples
   - Crest factor / PLR healthy relative to source
   - 6-band tonal balance reports `ok` across all bands
   - `resonance_rings: []` and `harshness.detected: false` (`null`: not measured, which is no pass)
   - `stereo.correlation_mean >= 0.75`
   - `mono_loss_db <= 0.5 dB` and `low_end_mono_loss_db <= 0.1 dB`
   - L/R balance near `0 dB`

3. **Waveform, format & windowed dynamics checks (`ffmpeg` `astats` + Python):**
   Run `ffmpeg` (`-af astats=metadata=1:reset=0`) and a short Python PCM inspection (e.g., `wave` / `soundfile` / `struct`) on the rendered WAV to verify:
   - Format: 24-bit PCM and sample rate matching the source/project
   - `Flat factor` near `0` and DC offset near `0`
   - `0` consecutive flat-top runs (`>= 3` identical consecutive sample values above `0.5 FS`)
   - No start/end DC clicks, abrupt pops, or premature tail truncation
   - `100 ms` and `1 s` windowed crest factor and `p10-p90` RMS spread compared against the source (confirm transient punch and macro-dynamics are preserved)

   `olympus:check_stems(files=[...])` answers most of this in one call (clipping, clicks, dropouts, DC, cut-off ends, hum, dead or inverted channels) and is stateless; use the Python inspection for what its `not_looked_for` names.

4. **Hold the report to the evidence:** pass every number you are about to report to `olympus:check_claims` with the evidence number of its answer. Report only what is confirmed; a `suspected` finding is a lead, not a fault.

5. **Report `PASS` or `FAIL`:**
   Output a concise `PASS` or `FAIL` verdict containing:
   - Exact observed numbers for every check (source vs. rendered)
   - Any failing thresholds or `.olympus` configuration flags
   - Concrete parameter recommendations (plugin name, parameter, and target direction/value) for every failed item
