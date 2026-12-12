// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"
#include "../Source/ProtocolOut.h"

#include <iostream>
#include <string>

// [95] OlympusMcp's stdout: what a hosted plugin prints goes to stderr, only the protocol's own stream reaches the client.
inline void protocolOutChecks()
{
    std::printf ("\n%s\n", "[95] MCP protocol output: prints to stdout land on stderr");

    int client[2], log[2];
    const bool piped = ::pipe (client) == 0 && ::pipe (log) == 0;
    test::check (piped, "two pipes stand in for the client and the log");
    if (! piped)
        return;

    // fd 1 and 2 are borrowed: nothing may be checked (printed) until they are back
    std::fflush (stdout);
    std::fflush (stderr);
    const int out = ::dup (STDOUT_FILENO), err = ::dup (STDERR_FILENO);
    ::dup2 (client[1], STDOUT_FILENO);
    ::dup2 (log[1], STDERR_FILENO);

    const int own = olympus::claimStdout();
    std::printf ("printf from a plugin\n");
    std::fflush (stdout);
    std::cout << "cout from a plugin\n" << std::flush;
    olympus::FdBuffer buffer (own);
    std::ostream protocol (&buffer);
    protocol << "{\"id\":1}" << "\n" << std::flush;
    const bool wrote = protocol.good();

    std::fflush (stdout);
    ::dup2 (out, STDOUT_FILENO);
    ::dup2 (err, STDERR_FILENO);
    for (const int fd : { out, err, own, client[1], log[1] })
        ::close (fd);

    const auto drain = [] (int fd)
    {
        std::string all;
        char chunk[256];
        for (;;)
        {
            const auto n = ::read (fd, chunk, sizeof (chunk));
            if (n <= 0)
                break;
            all.append (chunk, (size_t) n);
        }
        ::close (fd);
        return all;
    };
    const auto sent = drain (client[0]);
    const auto logged = drain (log[0]);

    test::check (own >= 0 && wrote && sent == "{\"id\":1}\n", "the client gets the protocol line and nothing else");
    test::check (logged.find ("printf from a plugin") != std::string::npos && logged.find ("cout from a plugin") != std::string::npos,
                 "both prints are in the log");
}
