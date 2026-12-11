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
