#include "UsbLink.h"
#include "JitterBuffer.h"
#include "Net.h"

#include <filesystem>
#include <fstream>
#include <sys/un.h>

namespace phomic
{
    namespace
    {
        // A plugged-in iPhone that isn't listening (Phomic closed, or not on USB) is asked again
        // this often: at first, when it's likely to be picked any moment, and later on. usbmuxd
        // writes a line in the system log for every try, so not often all day while it charges.
        constexpr uint64_t kRetryMs = 300, kSlowRetryMs = 2000;
        constexpr uint64_t kFastMs = 15000;
        // How often to look for usbmuxd while it isn't running (that is, no iPhone is plugged in).
        constexpr uint64_t kListenRetryMs = 1000;
        // After the PC or the iPhone ended a session on purpose, wait a bit longer.
        constexpr uint64_t kAfterByeMs = 3000;
        constexpr uint64_t kDiagnoseMs = 2000;
        // usbmuxd takes a moment to list a freshly plugged-in iPhone.
        constexpr uint64_t kUnseenMs = 4000;
        constexpr uint64_t kUnreachableMs = 5000;
        constexpr int kRequestTimeoutMs = 1500;
        constexpr char kSocketPath[] = "/var/run/usbmuxd";

        using net::CloseSocket;
        using net::SendLine;

        // ------------------------------------------------------------ usbmux messages

        // Each message has a 16-byte little-endian header: total length, version (1 = plist),
        // message type (8 = plist) and a tag echoed in the reply.
        constexpr size_t kHeaderBytes = 16;
        constexpr uint32_t kMaxMessageBytes = 1 << 20;

        std::string Request(std::string_view messageType, std::string_view extra, uint32_t tag)
        {
            const std::string body = std::format(
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                "<plist version=\"1.0\">\n<dict>\n"
                "<key>MessageType</key><string>{}</string>\n"
                "<key>ClientVersionString</key><string>Phomic</string>\n"
                "<key>ProgName</key><string>Phomic</string>\n"
                "<key>kLibUSBMuxVersion</key><integer>3</integer>\n"
                "{}</dict>\n</plist>\n",
                messageType, extra);
            const uint32_t header[4] = { static_cast<uint32_t>(kHeaderBytes + body.size()), 1, 8, tag };
            return std::string(reinterpret_cast<const char*>(header), sizeof(header)) + body;
        }

        // The text of `key` in usbmuxd's answer, "" if it isn't there. The plists are small, and
        // no key Phomic reads appears twice in one.
        std::string PlistValue(std::string_view xml, std::string_view key)
        {
            const std::string wanted = std::format("<key>{}</key>", key);
            size_t pos = xml.find(wanted);
            if (pos == std::string_view::npos)
            {
                return {};
            }
            pos = xml.find('<', pos + wanted.size());
            const size_t start = pos == std::string_view::npos ? pos : xml.find('>', pos);
            const size_t end = start == std::string_view::npos ? start : xml.find('<', start);
            if (end == std::string_view::npos || xml[start - 1] == '/')
            {
                return {};
            }
            return std::string(xml.substr(start + 1, end - start - 1));
        }

        uint32_t PlistNumber(std::string_view xml, std::string_view key, uint32_t fallback)
        {
            const std::string text = PlistValue(xml, key);
            return text.empty() ? fallback : static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 10));
        }

        // PHOMIC_USBMUX_PORT points Phomic at a stand-in on this PC for testing (a fake usbmuxd
        // with fake iPhones, so USB can be tested without one plugged in).
        uint16_t TestPort()
        {
            static const uint16_t port = []
            {
                const char* value = std::getenv("PHOMIC_USBMUX_PORT");
                const long parsed = value ? std::strtol(value, nullptr, 10) : 0;
                return parsed > 0 && parsed <= 65535 ? static_cast<uint16_t>(parsed) : uint16_t{ 0 };
            }();
            return port;
        }

        // A blocking connection to usbmuxd, or -1. usbmuxd answers within milliseconds.
        int ConnectToService()
        {
            int s = -1;
            int result = -1;
            if (TestPort())
            {
                s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
                sockaddr_in addr{};
                addr.sin_family = AF_INET;
                addr.sin_port = htons(TestPort());
                addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                result = s < 0 ? -1 : connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
            }
            else
            {
                s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
                sockaddr_un addr{};
                addr.sun_family = AF_UNIX;
                std::memcpy(addr.sun_path, kSocketPath, sizeof(kSocketPath));
                result = s < 0 ? -1 : connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
            }
            if (result != 0)
            {
                if (s >= 0)
                {
                    close(s);
                }
                return -1;
            }
            const timeval timeout{ kRequestTimeoutMs / 1000, (kRequestTimeoutMs % 1000) * 1000 };
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
            return s;
        }

        bool ReceiveAll(int s, char* buffer, size_t length)
        {
            for (size_t received = 0; received < length;)
            {
                const ssize_t n = recv(s, buffer + received, length - received, 0);
                if (n <= 0)
                {
                    return false;
                }
                received += static_cast<size_t>(n);
            }
            return true;
        }

        // One request and its reply (the plist) on a blocking socket.
        std::optional<std::string> Exchange(int s, std::string const& request)
        {
            uint32_t header[4] = {};
            if (send(s, request.data(), request.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(request.size()) ||
                !ReceiveAll(s, reinterpret_cast<char*>(header), sizeof(header)) ||
                header[0] < kHeaderBytes || header[0] > kMaxMessageBytes)
            {
                return std::nullopt;
            }
            std::string body(header[0] - kHeaderBytes, '\0');
            if (!ReceiveAll(s, body.data(), body.size()))
            {
                return std::nullopt;
            }
            return body;
        }

        // iPhones and iPads the kernel sees, whether or not usbmuxd lists them.
        uint32_t ApplePhonesPluggedIn()
        {
            uint32_t count = 0;
            std::error_code error;
            for (auto const& entry : std::filesystem::directory_iterator("/sys/bus/usb/devices", error))
            {
                const auto read = [&entry](char const* name)
                {
                    std::string text;
                    std::ifstream(entry.path() / name) >> text;
                    return text;
                };
                // Apple's product ids for them: 1290-12af, the same range as usbmuxd's own rule.
                if (read("idVendor") == "05ac")
                {
                    const std::string product = read("idProduct");
                    count += product.starts_with("129") || product.starts_with("12a");
                }
            }
            return count;
        }

        bool ServiceInstalled()
        {
            std::error_code error;
            return TestPort() != 0 || std::filesystem::exists("/usr/sbin/usbmuxd", error) ||
                   std::filesystem::exists("/usr/bin/usbmuxd", error);
        }
    }

    UsbLink::UsbLink(JitterBuffer& jitter, SourceArbiter& arbiter, std::string pcName)
        : m_jitter(jitter), m_arbiter(arbiter), m_pcName(std::move(pcName))
    {
        m_thread = std::thread([this] { Run(); });
    }

    UsbLink::~UsbLink()
    {
        m_stop = true;
        m_wake.notify_all();
        m_thread.join();
    }

    void UsbLink::SetEnabled(bool enabled)
    {
        m_enabled = enabled;
        {
            std::lock_guard guard(m_statusLock);
            m_status.enabled = enabled;
        }
        m_wake.notify_all();
    }

    UsbLink::Status UsbLink::GetStatus()
    {
        std::lock_guard guard(m_statusLock);
        return m_status;
    }

    // ---------------------------------------------------------------- worker thread

    void UsbLink::Wait(int ms)
    {
        const bool enabled = m_enabled;
        std::unique_lock lock(m_wakeLock);
        m_wake.wait_for(lock, std::chrono::milliseconds(ms), [&] { return m_stop || m_enabled != enabled; });
    }

    void UsbLink::Run()
    {
        while (!m_stop)
        {
            if (!m_enabled)
            {
                EndSession("USB was turned off in Phomic.", true, 0);
                CloseListen();
                m_nextListenTry = m_nextDiagnosis = m_unseenSince = 0;
                {
                    std::lock_guard guard(m_statusLock);
                    m_status.devices = 0;
                    m_status.issue = Issue::None;
                }
                Wait(1000);
                continue;
            }
            if (m_listen < 0 && Now() >= m_nextListenTry && !OpenListen())
            {
                m_nextListenTry = Now() + kListenRetryMs;
            }

            if (m_listen < 0 && m_session < 0)
            {
                Wait(250);
            }
            else
            {
                pollfd fds[] = { { m_listen, POLLIN, 0 }, { m_session, POLLIN, 0 } };
                if (poll(fds, std::size(fds), 100) > 0)
                {
                    // The listen connection first: if the iPhone was unplugged, that's the reason
                    // the session ends too.
                    if (fds[0].revents)
                    {
                        ReadListen();
                    }
                    if (m_session >= 0 && fds[1].revents)
                    {
                        ReadSession();
                    }
                }
            }

            if (m_disconnectRequested.exchange(false))
            {
                EndSession("Disconnected from this PC.", true, kAfterByeMs);
            }
            if (const Source to = static_cast<Source>(m_switchTo.exchange(0)); to == Source::Usb)
            {
                m_fastUntil = Now() + kFastMs; // the iPhone is on its way here
            }
            else if (to != Source::None && m_welcomed)
            {
                SendLine(m_session, protocol::Switch(to));
            }
            CheckSession();
            if (m_session < 0)
            {
                TryDevices();
            }
            if (Now() >= m_nextDiagnosis)
            {
                Diagnose();
                m_nextDiagnosis = Now() + kDiagnoseMs;
            }
            std::lock_guard guard(m_statusLock);
            m_status.devices = static_cast<uint32_t>(m_devices.size());
            m_status.msSinceAudio = m_lastAudio ? Now() - m_lastAudio : UINT64_MAX;
        }
        // No "bye": like a cable pulled out, so the iPhone waits a moment for Phomic to be back.
        EndSession("Phomic on the PC was closed.", false, 0);
        CloseListen();
    }

    bool UsbLink::OpenListen()
    {
        int s = ConnectToService();
        if (s < 0)
        {
            return false;
        }
        const auto reply = Exchange(s, Request("Listen", "", 1));
        if (!reply || PlistNumber(*reply, "Number", 1) != 0)
        {
            close(s);
            return false;
        }
        // From here on usbmuxd sends "Attached" for every iPhone that's plugged in (including the
        // ones already there), and "Detached" when one goes.
        net::SetNonBlocking(s);
        m_listen = s;
        m_listenRx.clear();
        m_devices.clear();
        return true;
    }

    void UsbLink::ReadListen()
    {
        char buf[8192];
        const ssize_t n = recv(m_listen, buf, sizeof(buf), 0);
        if (n < 0 && net::WouldBlock())
        {
            return;
        }
        if (n <= 0)
        {
            // usbmuxd stops when the last iPhone is unplugged.
            EndSession("The iPhone was unplugged.", false, 0, Ending::Lost);
            CloseListen();
            return;
        }
        m_listenRx.append(buf, static_cast<size_t>(n));

        while (m_listenRx.size() >= kHeaderBytes)
        {
            uint32_t length = 0;
            std::memcpy(&length, m_listenRx.data(), sizeof(length));
            if (length < kHeaderBytes || length > kMaxMessageBytes)
            {
                CloseListen();
                return;
            }
            if (m_listenRx.size() < length)
            {
                return;
            }
            const std::string message = m_listenRx.substr(kHeaderBytes, length - kHeaderBytes);
            m_listenRx.erase(0, length);

            const std::string type = PlistValue(message, "MessageType");
            const uint32_t id = PlistNumber(message, "DeviceID", 0);
            const auto known = std::find_if(m_devices.begin(), m_devices.end(), [id](Device const& d) { return d.id == id; });
            if (type == "Attached" && id != 0 && known == m_devices.end())
            {
                const std::string connection = PlistValue(message, "ConnectionType");
                if (connection.empty() || connection == "USB")
                {
                    m_devices.push_back({ id, Now() + 300, 0 }); // a moment before the first try
                    m_fastUntil = Now() + kFastMs;
                }
            }
            else if (type == "Detached" && known != m_devices.end())
            {
                m_devices.erase(known);
                if (m_session >= 0 && m_sessionDevice == id)
                {
                    EndSession("The iPhone was unplugged.", false, 0, Ending::Lost);
                }
            }
        }
    }

    void UsbLink::CloseListen()
    {
        CloseSocket(m_listen);
        m_listenRx.clear();
        m_devices.clear();
        m_nextListenTry = Now() + kListenRetryMs;
    }

    // Works out why USB can't work, for the window to explain.
    void UsbLink::Diagnose()
    {
        Issue issue = Issue::None;
        if (!ServiceInstalled())
        {
            issue = Issue::NotInstalled;
        }
        else if (std::any_of(m_devices.begin(), m_devices.end(), [](Device const& d)
                 { return d.failingSince != 0 && Now() - d.failingSince > kUnreachableMs; }))
        {
            issue = Issue::Unreachable;
        }
        const bool unseen = TestPort() == 0 && ApplePhonesPluggedIn() > m_devices.size();
        m_unseenSince = !unseen ? 0 : m_unseenSince ? m_unseenSince : Now();
        if (issue == Issue::None && unseen && Now() - m_unseenSince > kUnseenMs)
        {
            issue = Issue::NotTrusted;
        }
        std::lock_guard guard(m_statusLock);
        m_status.issue = issue;
    }

    void UsbLink::TryDevices()
    {
        for (Device& device : m_devices)
        {
            if (m_stop || !m_enabled)
            {
                return;
            }
            if (Now() < device.nextAttempt)
            {
                continue;
            }
            int result = 0;
            const int s = ConnectToDevice(device.id, result);
            if (s < 0)
            {
                // Usually 3 (refused): Phomic on that iPhone isn't on USB right now.
                device.nextAttempt = Now() + (Now() < m_fastUntil ? kRetryMs : kSlowRetryMs);
                device.failingSince = result == 3 ? 0 : device.failingSince ? device.failingSince : Now();
                continue;
            }
            device.failingSince = 0;
            m_session = s;
            m_sessionDevice = device.id;
            m_welcomed = false;
            m_rx.clear();
            m_openedAt = m_lastRx = Now();
            return;
        }
    }

    int UsbLink::ConnectToDevice(uint32_t id, int& result)
    {
        result = -1;
        const int s = ConnectToService();
        if (s < 0)
        {
            return -1;
        }
        // usbmux wants the port in network byte order, inside a plist integer.
        const auto reply = Exchange(s, Request("Connect",
            std::format("<key>DeviceID</key><integer>{}</integer>\n<key>PortNumber</key><integer>{}</integer>\n",
                id, htons(kUsbPort)), 2));
        result = reply ? static_cast<int>(PlistNumber(*reply, "Number", 1)) : -1;
        if (result != 0)
        {
            close(s);
            return -1;
        }
        // From now on the socket is a plain stream to the iPhone.
        net::SetNonBlocking(s);
        return s;
    }

    // ---------------------------------------------------------------- the session

    void UsbLink::ReadSession()
    {
        char buf[16384];
        const ssize_t n = recv(m_session, buf, sizeof(buf), 0);
        if (n < 0 && net::WouldBlock())
        {
            return;
        }
        if (n <= 0)
        {
            EndSession("The iPhone disconnected.", false, kRetryMs, Ending::Lost);
            return;
        }
        m_lastRx = Now();
        m_rx.append(buf, static_cast<size_t>(n));
        ProcessSession();
    }

    void UsbLink::ProcessSession()
    {
        size_t pos = 0;
        while (m_session >= 0 && pos < m_rx.size())
        {
            if (m_rx[pos] == static_cast<char>(kPacketMagic[0]))
            {
                // An audio packet: the same bytes as a Wi-Fi datagram.
                if (m_rx.size() - pos < kPacketBytes)
                {
                    break;
                }
                protocol::Audio audio;
                if (!protocol::ParseAudio(reinterpret_cast<const uint8_t*>(m_rx.data() + pos), kPacketBytes, audio))
                {
                    EndSession("The iPhone sent invalid data.", true, kAfterByeMs, Ending::Lost);
                    return;
                }
                HandleAudio(audio);
                pos += kPacketBytes;
                continue;
            }

            const size_t newline = m_rx.find('\n', pos);
            if (newline == std::string::npos)
            {
                if (m_rx.size() - pos > 64 * 1024)
                {
                    EndSession("The iPhone sent invalid data.", true, kAfterByeMs, Ending::Lost);
                    return;
                }
                break;
            }
            std::string line = m_rx.substr(pos, newline - pos);
            pos = newline + 1;
            if (line.ends_with('\r'))
            {
                line.pop_back();
            }
            if (line.empty())
            {
                continue;
            }
            if (m_welcomed)
            {
                HandleMessage(line);
            }
            else if (!HandleHello(line))
            {
                return; // the session is closed
            }
        }
        if (m_session >= 0)
        {
            m_rx.erase(0, pos);
        }
    }

    // USB doesn't check the pairing code: the cable and the iPhone's "Trust" already did.
    bool UsbLink::HandleHello(std::string const& line)
    {
        const protocol::Hello hello = protocol::ParseHello(line);
        if (!hello.valid || !hello.refusal.empty())
        {
            if (hello.valid)
            {
                SendLine(m_session, protocol::Error(hello.refusal));
            }
            EndSession("", false, kAfterByeMs);
            if (hello.valid)
            {
                std::lock_guard guard(m_statusLock);
                m_status.lastDisconnect = std::format("{} was turned away: {}", hello.name, hello.refusal);
            }
            return false;
        }

        m_sessionId = protocol::NewSession(m_rng);
        m_welcomed = true;
        m_lastAudio = 0;
        m_arbiter.Force(Source::Usb); // newest connection wins; Wi-Fi or Bluetooth hangs up on its own
        m_jitter.Reset();
        SendLine(m_session, protocol::Welcome(m_pcName, m_sessionId, 0)); // no UDP port: audio comes on this connection

        std::lock_guard guard(m_statusLock);
        m_status.connected = true;
        m_status.deviceName = hello.name;
        m_status.muted = false;
        m_status.rttMs = -1;
        m_status.packets = 0;
        m_status.lastDisconnect.clear();
        return true;
    }

    void UsbLink::HandleMessage(std::string const& line)
    {
        const protocol::Message message = protocol::ParseMessage(line);
        switch (message.type)
        {
        case protocol::Message::Type::Ping:
        {
            SendLine(m_session, protocol::Pong(message.pingId));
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
            // It moved to Wi-Fi or Bluetooth and stopped listening; keep trying at the usual
            // pace so moving back to USB is instant too.
            EndSession("The iPhone disconnected.", false, kRetryMs);
            break;
        default:
            break;
        }
    }

    void UsbLink::HandleAudio(protocol::Audio const& audio)
    {
        if (!m_welcomed || audio.session != m_sessionId || !m_arbiter.Owns(Source::Usb))
        {
            return;
        }
        protocol::RaisePeak(m_peak, audio.peak);
        m_jitter.Push(audio.sequence, audio.samples);
        m_lastAudio = Now();
        std::lock_guard guard(m_statusLock);
        ++m_status.packets;
    }

    void UsbLink::CheckSession()
    {
        if (m_session < 0)
        {
            return;
        }
        if (!m_welcomed)
        {
            if (Now() - m_openedAt > kHelloTimeoutMs)
            {
                EndSession("", false, kAfterByeMs);
            }
        }
        else if (Now() - m_lastRx > kClientTimeoutMs)
        {
            EndSession("Lost contact with the iPhone.", true, kRetryMs, Ending::Lost);
        }
        else if (!m_arbiter.Owns(Source::Usb))
        {
            // Newest connection wins: Wi-Fi or Bluetooth took over. "switched" tells the iPhone
            // not to wait for this PC again, or the two connections would keep swapping.
            SendLine(m_session, protocol::kByeSwitched);
            EndSession(protocol::SwitchedTo(m_arbiter.Owner()), false, kAfterByeMs);
        }
    }

    // `reason` is empty for a connection that never became a session (no hello).
    void UsbLink::EndSession(std::string const& reason, bool sendBye, uint64_t retryAfterMs, Ending ending)
    {
        if (m_session < 0)
        {
            return;
        }
        const bool wasSession = std::exchange(m_welcomed, false);
        if (sendBye && wasSession)
        {
            SendLine(m_session, protocol::kBye);
        }
        CloseSocket(m_session);
        for (Device& device : m_devices)
        {
            if (device.id == m_sessionDevice)
            {
                device.nextAttempt = Now() + retryAfterMs;
            }
        }
        m_sessionDevice = 0;
        m_rx.clear();
        m_sessionId = 0;
        m_lastAudio = 0;
        if (!wasSession)
        {
            return;
        }
        m_fastUntil = Now() + kFastMs;
        if (m_arbiter.Owns(Source::Usb))
        {
            m_arbiter.Release(Source::Usb);
            m_jitter.Reset();
        }
        std::lock_guard guard(m_statusLock);
        m_status.connected = false;
        m_status.deviceName.clear();
        m_status.muted = false;
        m_status.rttMs = -1;
        if (!reason.empty())
        {
            m_status.lastDisconnect = reason;
        }
        m_status.losses += ending == Ending::Lost;
    }
}
