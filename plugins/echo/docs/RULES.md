# Echo: rules that keep it correct (full text)

`CLAUDE.md` keeps one line per rule. Read the full rule before editing the code it names.

**Nothing in the loop may gain.** The two filters are Butterworth (Q 0.707, no peak at any frequency) and `driven()` is never louder than its input, so the loop's gain is at most FEEDBACK, and FEEDBACK is at most 1. A resonance, a boost or a make-up gain inside the loop would let 100 % feedback grow without end. The test holds a burst at 100 % feedback for 30 s and reads the peak. This is about what is already in the loop: a sound that goes on still adds to it.

**What is heard is what goes back.** The output of the filters and the drive is both the echo and the feedback, so the first echo has passed them once and the n-th n times. Do not move a filter to the output only.

**A new time is a crossfade, never a glide.** When the wanted time changes, the old and the new read points are mixed over `kFadeMs`, one change at a time (a further one waits until the fade ends and then goes to the newest). A glide would bend the pitch, which is a different effect; MOD is the only thing that moves the read point.

**The display draws what the engine plays.** `repeatAt()` is the formula of the display and the tests compare it with the engine's impulse response. Change both together.

**Dry is whole up to MIX 50 %.** The law is `pdsp::mixGains`, shared with Aether: up to 50 % the dry gain is exactly 1, and at 100 % exactly 0, so a send carries no dry sound.

**No latency.** `process` reports none and has none. A look-ahead or linear-phase filter here would move the sound on the track.

**Parameters.** `echo::id`: all are `ParameterID` version 1. The order of `modeNames` is the order of `Mode`, and of `divisionNames` that of `kDivisionBeats`; both are saved as numbers, so entries are only added at the end.
