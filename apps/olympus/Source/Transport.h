// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

// The transport's state machine: what the audio thread does with a block, given where the transport was and what happened. Play, stop
// and locate are click-free because every change is a short linear ramp (kDeclickSamples) decided here, not by the caller. Plain C++, no
// JUCE and no allocation: MainComponent::Source runs it on the audio thread, and the table is checked exhaustively by Tests [84].

namespace olympus::transport
{
// The ramp at each change: a start fades in over this many frames, a stop fades out over this many, a locate does both.
inline constexpr int kDeclickSamples = 128;

// Stopped: the playhead is not rolling. Rolling: the last block rendered up to rolledTo and the playhead stands there.
enum class State { Stopped, Rolling };

// Play: the transport wants to roll and the playhead is where the last block left it. Jump: it wants to roll and the playhead was moved.
// Stop: the transport no longer wants to roll (or a count-in holds it). Halt: stop at once, with no tail (the session is being replaced).
enum class Event { Play, Jump, Stop, Halt };

// Idle: nothing renders. Continue: the block renders on. Start: the block renders with a fade in and the delay lines are cleared first.
// FadeOut: the last kDeclickSamples rendered frames continue from rolledTo with a fade out, or the whole block when it is shorter (a stop's
// tail is min(kDeclickSamples, the device block) frames); the rest of the block is silence or monitoring.
// Locate: the fade out tail, then the delay lines and the synths are cleared, then the block renders from the new position with a fade in.
// Cut: nothing renders and there is no tail: the output is cut at once, with no ramp. A halt does this (NEW, OPEN, recover and a render, via
// Source::halt).
enum class Action { Idle, Continue, Start, FadeOut, Locate, Cut };

struct Step
{
    State next;
    Action action;
};

// The whole table. A stop that is still ramping is a Rolling state with a Stop event; once the tail is out the state is Stopped.
constexpr Step step (State state, Event event) noexcept
{
    if (state == State::Stopped)
    {
        if (event == Event::Play || event == Event::Jump)
            return { State::Rolling, Action::Start };
        return { State::Stopped, Action::Idle };
    }
    switch (event)
    {
        case Event::Play:  return { State::Rolling, Action::Continue };
        case Event::Jump:  return { State::Rolling, Action::Locate };
        case Event::Stop:  return { State::Stopped, Action::FadeOut };
        case Event::Halt:  return { State::Stopped, Action::Cut };
    }
    return { State::Stopped, Action::Cut };
}
}
