// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <streambuf>
#include <unistd.h>

namespace olympus
{
// Keeps stdout for the protocol. Hosted plugins print to stdout when they are scanned or loaded, and one such line among the JSON-RPC
// messages makes the client drop the server. This returns a private copy of stdout for the protocol and points fd 1 at stderr, so
// whatever else prints (printf, std::cout, a child process) lands there. Call it before any plugin code runs. -1 on failure.
inline int claimStdout() noexcept
{
    std::fflush (stdout);
    const int own = ::fcntl (STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
    if (own < 0)
        return -1;
    if (::dup2 (STDERR_FILENO, STDOUT_FILENO) < 0)
    {
        ::close (own);
        return -1;
    }
    return own;
}

// An unbuffered std::streambuf over a file descriptor, which it does not close.
class FdBuffer : public std::streambuf
{
public:
    explicit FdBuffer (int descriptor) : fd (descriptor) {}

protected:
    std::streamsize xsputn (const char* data, std::streamsize size) override
    {
        std::streamsize done = 0;
        while (done < size)
        {
            const auto n = ::write (fd, data + done, (size_t) (size - done));
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                break;
            done += n;
        }
        return done;
    }

    int_type overflow (int_type c) override
    {
        if (traits_type::eq_int_type (c, traits_type::eof()))
            return traits_type::not_eof (c);
        const char byte = traits_type::to_char_type (c);
        return xsputn (&byte, 1) == 1 ? c : traits_type::eof();
    }

private:
    int fd;
};
}
