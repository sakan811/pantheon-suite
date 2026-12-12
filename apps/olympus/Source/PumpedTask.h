// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <juce_events/juce_events.h>

#include <atomic>
#include <exception>
#include <functional>
#include <memory>
#include <thread>

// Waits on the message thread for work that finishes elsewhere, and keeps the message loop answering while it waits: the window
// paints and the timer's dead-man checks run. Only the message thread may call these.
namespace olympus
{
// `start` gets a `done` callback and must arrange for it to be called (from any thread, once); this returns after that.
inline void awaitPumped (const std::function<void (std::function<void()>)>& start)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    auto finished = std::make_shared<std::atomic<bool>> (false);
    start ([finished] { finished->store (true); });
    while (! finished->load())
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
}

// Runs `job` on a worker thread and waits up to `graceMs` for it without dispatching any message, so a job that is quick dispatches none. Only
// if it is still running then, `onSlow` is called (once, on this thread: the caller shows what it waits for) and the message loop is pumped
// until the job is done. Joins it and rethrows what it threw, like runPumped.
inline void runPumpedIfSlow (const std::function<void()>& job, int graceMs, const std::function<void()>& onSlow)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    auto failure = std::make_shared<std::exception_ptr>();
    auto finished = std::make_shared<std::atomic<bool>> (false);
    std::thread worker ([&job, failure, finished]
    {
        try { job(); }
        catch (...) { *failure = std::current_exception(); }
        finished->store (true);
    });
    // joins on every way out, so the worker never outlives the job it runs
    struct Joiner
    {
        std::thread& t;
        ~Joiner() { if (t.joinable()) t.join(); }
    } joiner { worker };
    const double until = juce::Time::getMillisecondCounterHiRes() + graceMs;
    while (! finished->load() && juce::Time::getMillisecondCounterHiRes() < until)
        juce::Thread::sleep (1);
    if (! finished->load())
    {
        if (onSlow) onSlow();
        while (! finished->load())
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
    }
    worker.join();
    if (*failure)
        std::rethrow_exception (*failure);
}

// Runs `job` on a worker thread while the message loop is pumped, joins it, and rethrows what it threw.
inline void runPumped (const std::function<void()>& job)
{
    auto failure = std::make_shared<std::exception_ptr>();
    auto worker = std::make_shared<std::thread>();
    awaitPumped ([&job, failure, worker] (std::function<void()> done)
    {
        *worker = std::thread ([&job, failure, done]
        {
            try { job(); }
            catch (...) { *failure = std::current_exception(); }
            done();
        });
    });
    worker->join();
    if (*failure)
        std::rethrow_exception (*failure);
}
}
