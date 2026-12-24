#include "WifiServer.h"
#include "JitterBuffer.h"
#include "Net.h"
#include "Pairing.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/stat.h>

namespace phomic
{
    namespace
    {
        std::string AddressToString(sockaddr_storage const& addr, bool& local)
        {
            char text[INET6_ADDRSTRLEN] = {};
            if (addr.ss_family == AF_INET6)
            {
                auto const& a6 = reinterpret_cast<sockaddr_in6 const&>(addr).sin6_addr;
                if (IN6_IS_ADDR_V4MAPPED(&a6))
                {
                    in_addr v4{};
                    std::memcpy(&v4, &a6.s6_addr[12], sizeof(v4));
                    inet_ntop(AF_INET, &v4, text, sizeof(text));
                }
                else
                {
                    inet_ntop(AF_INET6, &a6, text, sizeof(text));
                }
            }
            else if (addr.ss_family == AF_INET)
            {
                inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in const&>(addr).sin_addr, text, sizeof(text));
            }
            const std::string result = text;
            local = result.starts_with("127.") || result == "::1";
            return result;
        }

        // One dual-stack IPv6 socket accepts IPv4 too; IPv4 only where the PC has no IPv6.
        int OpenSocket(int type, uint16_t port, int& error)
        {
            const auto prepare = [type](int s)
            {
                if (type == SOCK_STREAM)
                {
                    // Lets Phomic have the port back right after a restart. Not for UDP, where it
                    // would let two programs share the port.
                    const int on = 1;
                    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
                }
            };
            int s = socket(AF_INET6, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            if (s >= 0)
            {
                const int off = 0;
                setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off));
                prepare(s);
                sockaddr_in6 addr{};
                addr.sin6_family = AF_INET6;
                addr.sin6_port = htons(port);
                if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0)
                {
                    return s;
                }
                error = errno;
                close(s);
                if (error == EADDRINUSE)
                {
                    return -1;
                }
            }
            s = socket(AF_INET, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            if (s < 0)
            {
                error = errno;
                return -1;
            }
            prepare(s);
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(port);
            if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0)
            {
                return s;
            }
            error = errno;
            close(s);
            return -1;
        }

        using net::CloseSocket;
        using net::SendLine;
    }

    WifiServer::WifiServer(JitterBuffer& jitter, SourceArbiter& arbiter, std::string pcName)
        : m_jitter(jitter), m_arbiter(arbiter), m_pcName(std::move(pcName))
    {
    }

    WifiServer::~WifiServer()
    {
        Stop();
    }

    bool WifiServer::Start(uint16_t port)
    {
        Stop();
        m_port = port;
        int error = 0;
        m_listen = OpenSocket(SOCK_STREAM, port, error);
        if (m_listen >= 0 && listen(m_listen, 4) != 0)
        {
            error = errno;
            CloseSocket(m_listen);
        }
        if (m_listen >= 0)
        {
            m_udp = OpenSocket(SOCK_DGRAM, port, error);
        }
        if (m_listen < 0 || m_udp < 0)
        {
            CloseSocket(m_listen);
            CloseSocket(m_udp);
            std::lock_guard guard(m_statusLock);
            m_status = {};
            m_status.error = error == EADDRINUSE
                ? std::format("Another program uses network port {}", port)
                : std::format("Couldn't open network port {}: {}", port, std::strerror(error));
            return false;
        }
        const int receiveBuffer = 512 * 1024;
        setsockopt(m_udp, SOL_SOCKET, SO_RCVBUF, &receiveBuffer, sizeof(receiveBuffer));
        {
            std::lock_guard guard(m_statusLock);
            m_status = {};
            m_status.listening = true;
        }
        m_stop = false;
        m_disconnectRequested = false;
        m_switchTo = 0;
        m_thread = std::thread(&WifiServer::Run, this);
        return true;
    }

    void WifiServer::Stop()
    {
        if (m_thread.joinable())
        {
            m_stop = true;
            m_thread.join();
        }
        CloseSocket(m_listen);
        CloseSocket(m_udp);
        std::lock_guard guard(m_statusLock);
        m_status.listening = false;
    }

    WifiServer::Status WifiServer::GetStatus()
    {
        std::lock_guard guard(m_statusLock);
        return m_status;
    }

    // ---------------------------------------------------------------- network thread

    void WifiServer::Run()
    {
        while (!m_stop)
        {
            // poll() skips the entries whose socket is -1.
            pollfd fds[] = {
                { m_listen, POLLIN, 0 }, { m_udp, POLLIN, 0 }, { m_active.socket, POLLIN, 0 }, { m_pending.socket, POLLIN, 0 } };
            const int ready = poll(fds, std::size(fds), 100);
            if (ready > 0)
            {
                if (fds[1].revents)
                {
                    DrainUdp();
                }
                if (fds[2].revents)
                {
                    ReadFrom(true);
                }
                if (fds[3].revents)
                {
                    ReadFrom(false);
                }
                if (fds[0].revents)
                {
                    AcceptClient();
                }
            }

            CheckTimeouts();
            if (m_disconnectRequested.exchange(false))
            {
                DropActive("Disconnected from this PC.", true);
            }
            if (const int to = m_switchTo.exchange(0); to != 0 && m_active.socket >= 0)
            {
                SendLine(m_active.socket, protocol::Switch(static_cast<Source>(to)));
            }
            if (m_active.socket >= 0 && !m_arbiter.Owns(Source::WiFi))
            {
                // A Bluetooth or USB connection took over.
                DropActive(protocol::SwitchedTo(m_arbiter.Owner()), true);
            }
        }
        DropActive("Phomic on the PC was closed.", true);
        ClosePending();
    }

    void WifiServer::AcceptClient()
    {
        for (;;)
        {
            sockaddr_storage addr{};
            socklen_t length = sizeof(addr);
            const int s = accept4(m_listen, reinterpret_cast<sockaddr*>(&addr), &length, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (s < 0)
            {
                return;
            }
            net::SetNoDelay(s);
            // Only one handshake at a time; the newest connection wins.
            ClosePending();
            m_pending.socket = s;
            m_pending.openedAt = m_pending.lastRx = Now();
            m_pending.address = AddressToString(addr, m_pending.local);
        }
    }

    void WifiServer::DrainUdp()
    {
        uint8_t buf[2048];
        for (int i = 0; i < 512; ++i)
        {
            const ssize_t n = recv(m_udp, buf, sizeof(buf), 0);
            if (n < 0)
            {
                return;
            }
            protocol::Audio audio;
            if (!protocol::ParseAudio(buf, static_cast<size_t>(n), audio) || m_active.socket < 0 ||
                audio.session != m_session || !m_arbiter.Owns(Source::WiFi))
            {
                continue;
            }
            protocol::RaisePeak(m_peak, audio.peak);
            m_jitter.Push(audio.sequence, audio.samples);
            m_lastAudio = Now();
            std::lock_guard guard(m_statusLock);
            ++m_status.packets;
        }
    }

    void WifiServer::ReadFrom(bool active)
    {
        Connection& c = active ? m_active : m_pending;
        if (c.socket < 0)
        {
            return;
        }
        char buf[4096];
        const ssize_t n = recv(c.socket, buf, sizeof(buf), 0);
        if (n < 0 && net::WouldBlock())
        {
            return;
        }
        if (n > 0)
        {
            c.lastRx = Now();
            c.rx.append(buf, static_cast<size_t>(n));
            if (c.rx.size() <= 64 * 1024)
            {
                ProcessLines(active);
                return;
            }
        }
        if (active)
        {
            DropActive(n > 0 ? "The iPhone sent invalid data." : "The iPhone disconnected.", n > 0, Ending::Lost);
        }
        else
        {
            ClosePending();
        }
    }

    void WifiServer::ProcessLines(bool active)
    {
        for (;;)
        {
            Connection& c = active ? m_active : m_pending;
            const size_t newline = c.socket < 0 ? std::string::npos : c.rx.find('\n');
            if (newline == std::string::npos)
            {
                return;
            }
            std::string line = c.rx.substr(0, newline);
            c.rx.erase(0, newline + 1);
            if (line.ends_with('\r'))
            {
                line.pop_back();
            }
            if (line.empty())
            {
                continue;
            }
            if (active)
            {
                HandleMessage(line);
            }
            else if (HandleHello(line))
            {
                active = true; // the pending connection was promoted; keep reading it
            }
            else
            {
                return;
            }
        }
    }

    bool WifiServer::HandleHello(std::string const& line)
    {
        const protocol::Hello hello = protocol::ParseHello(line);
        if (!hello.valid)
        {
            ClosePending();
            return false;
        }
        const bool wrongCode = hello.refusal.empty() && !pairing::Accepts(hello.code);
        if (!hello.refusal.empty() || wrongCode)
        {
            SendLine(m_pending.socket, wrongCode ? protocol::PairingError(m_pcName, !hello.code.empty())
                                                 : protocol::Error(hello.refusal));
            ClosePending();
            std::lock_guard guard(m_statusLock);
            m_status.lastDisconnect = wrongCode ? protocol::TurnedAway(hello.name, !hello.code.empty())
                                                : std::format("{} was turned away: {}", hello.name, hello.refusal);
            return false;
        }

        // Newest phone wins: a reconnecting phone must not be locked out by its own stale connection.
        DropActive("Replaced by a new connection.", true);

        m_active = std::exchange(m_pending, Connection{});
        m_session = protocol::NewSession(m_rng);
        m_arbiter.Force(Source::WiFi); // newest connection wins; a Bluetooth or USB link hangs up on its own
        m_jitter.Reset();
        m_lastAudio = 0;
        SendLine(m_active.socket, protocol::Welcome(m_pcName, m_session, m_port));

        std::lock_guard guard(m_statusLock);
        m_status.connected = true;
        m_status.clientName = hello.name;
        m_status.clientAddress = m_active.address;
        m_status.clientIsLocal = m_active.local;
        m_status.muted = false;
        m_status.rttMs = -1;
        m_status.packets = 0;
        m_status.lastDisconnect.clear();
        return true;
    }

    void WifiServer::HandleMessage(std::string const& line)
    {
        const protocol::Message message = protocol::ParseMessage(line);
        switch (message.type)
        {
        case protocol::Message::Type::Ping:
        {
            SendLine(m_active.socket, protocol::Pong(message.pingId));
            std::lock_guard guard(m_statusLock);
            m_status.rttMs = message.rttMs;
            break;
        }
        case protocol::Message::Type::Mute:
        {
            std::lock_guard guard(m_statusLock);
            m_status.muted = message.muted;
            break;
        }
        case protocol::Message::Type::Bye:
            DropActive("The iPhone disconnected.", false);
            break;
        default:
            break;
        }
    }

    void WifiServer::CheckTimeouts()
    {
        const uint64_t now = Now();
        if (m_pending.socket >= 0 && now - m_pending.openedAt > kHelloTimeoutMs)
        {
            ClosePending();
        }
        if (m_active.socket >= 0 && now - m_active.lastRx > kClientTimeoutMs)
        {
            DropActive("Lost contact with the iPhone.", true, Ending::Lost);
        }
        std::lock_guard guard(m_statusLock);
        m_status.msSinceAudio = m_lastAudio ? now - m_lastAudio : UINT64_MAX;
    }

    void WifiServer::DropActive(std::string const& reason, bool sendBye, Ending ending)
    {
        if (m_active.socket < 0)
        {
            return;
        }
        if (sendBye)
        {
            SendLine(m_active.socket, protocol::kBye);
        }
        CloseSocket(m_active.socket);
        m_active = Connection{};
        m_session = 0;
        m_lastAudio = 0;
        if (m_arbiter.Owns(Source::WiFi))
        {
            m_arbiter.Release(Source::WiFi);
            m_jitter.Reset();
        }
        std::lock_guard guard(m_statusLock);
        m_status.connected = false;
        m_status.clientName.clear();
        m_status.clientAddress.clear();
        m_status.muted = false;
        m_status.rttMs = -1;
        m_status.lastDisconnect = reason;
        m_status.losses += ending == Ending::Lost;
    }

    void WifiServer::ClosePending()
    {
        CloseSocket(m_pending.socket);
        m_pending = Connection{};
    }

    // ---------------------------------------------------------------- helpers

    std::vector<std::string> LocalIPv4Addresses()
    {
        std::vector<std::string> result;
        ifaddrs* all = nullptr;
        if (getifaddrs(&all) != 0)
        {
            return result;
        }
        for (ifaddrs* entry = all; entry; entry = entry->ifa_next)
        {
            constexpr unsigned kUp = IFF_UP | IFF_RUNNING;
            if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET || (entry->ifa_flags & kUp) != kUp ||
                (entry->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT)))
            {
                continue;
            }
            const std::string name = entry->ifa_name;
            struct stat info{};
            // Real adapters have a device behind them; bridges for virtual machines don't.
            if (stat(("/sys/class/net/" + name + "/device").c_str(), &info) != 0)
            {
                continue;
            }
            const uint32_t address = ntohl(reinterpret_cast<sockaddr_in*>(entry->ifa_addr)->sin_addr.s_addr);
            if ((address >> 16) == 0xA9FE)
            {
                continue; // 169.254: no address from the router
            }
            const bool wireless = stat(("/sys/class/net/" + name + "/wireless").c_str(), &info) == 0;
            result.push_back(std::format("{}.{}.{}.{} ({})", address >> 24, (address >> 16) & 255, (address >> 8) & 255,
                address & 255, wireless ? "Wi-Fi" : "Ethernet"));
        }
        freeifaddrs(all);
        return result;
    }
}
