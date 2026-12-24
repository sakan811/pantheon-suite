# Aether: rules that keep it correct (full text)

`CLAUDE.md` keeps one line per rule. Read the full rule before editing the code it names.

**The matrix neither adds nor takes energy.** The sixteen lines are mixed by a Hadamard transform scaled by 1/4, which is orthogonal. All loss comes from the per-line gains, which are under 1 in every band, so the loop is stable at any setting. The low, middle and high gains are each smoothed as they are: smoothing them as multiples of the middle one lets the product pass 1 while DECAY moves. A gain, a boost or a resonant filter between the lines breaks both that and the calibration of DECAY.

**Each line loses what its length asks for.** A line of `n` samples is turned down by `10^(-3 n / (T fs))` on every trip, so each one is 60 dB down after `T`, whatever its length; the same is done for the bass and the treble with their own `T`. Changing SIZE changes the lengths and with them the gains, which is why the decay time stays. The tests measure the decay of all types at three times.

**The tail's level is divided by what the loop builds up.** `tailLevel` is `sqrt (1 - mean of the squared gains)`: a steady sound comes out about as loud as it went in at any DECAY. Without it 10 s would be far louder than 1 s.

**Even lines are left, odd lines are right**, with alternating signs, and each side's input feeds its own eight lines. That gives the two sides a correlation near zero. Taking both sides from the same lines makes the tail mono.

**Lengths glide, everything else is smoothed.** SIZE and PRE-DELAY move the read points with a one-pole of 60 ms (a short slide in pitch, no click); gains and levels use 20 ms. The first block after `reset` starts on its settings.

**Dry is whole up to MIX 50 %.** The law is `pdsp::mixGains`, shared with Echo: up to 50 % the dry gain is exactly 1, and at 100 % exactly 0, so a send carries no dry sound.

**Parameters.** `aether::id`: all are `ParameterID` version 1. The order of `typeNames` is the order of `Type` and `kTypes`, saved as a number, so types are only added at the end. The knobs LOW X and HIGH X are the parameters `lowdecay` and `highdecay`.
