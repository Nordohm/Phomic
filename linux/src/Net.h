#pragma once

#include "Common.h"

#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

// Small socket helpers shared by the Wi-Fi server and the USB receiver.
namespace phomic::net
{
    inline void SetNonBlocking(int s)
    {
        fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
    }

    inline void SetNoDelay(int s)
    {
        const int on = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    }

    inline void CloseSocket(int& s)
    {
        if (s >= 0)
        {
            shutdown(s, SHUT_RDWR);
            close(s);
            s = -1;
        }
    }

    inline bool WouldBlock()
    {
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
    }

    // Sends one control line on a non-blocking socket, waiting briefly while its buffer is full.
    inline void SendLine(int s, std::string const& json)
    {
        if (s < 0)
        {
            return;
        }
        const std::string data = json + "\n";
        size_t sent = 0;
        for (int attempt = 0; sent < data.size() && attempt < 50; ++attempt)
        {
            const ssize_t n = send(s, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
            if (n < 0)
            {
                if (!WouldBlock())
                {
                    return;
                }
                pollfd writable{ s, POLLOUT, 0 };
                poll(&writable, 1, 1);
                continue;
            }
            sent += static_cast<size_t>(n);
        }
    }
}
