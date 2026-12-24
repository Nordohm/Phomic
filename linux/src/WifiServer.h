#pragma once

#include "LossAlert.h"
#include "PhoneMessages.h"

namespace phomic
{
    class JitterBuffer;

    // Accepts one iPhone at a time over the network.
    //  * TCP (control): hello/welcome handshake, pings, mute state, bye.
    //  * UDP (audio):   10 ms PCM packets, fed into the JitterBuffer.
    // All socket work happens on one background thread. Discovery announces it.
    class WifiServer
    {
    public:
        struct Status
        {
            bool listening = false;
            std::string error;

            bool connected = false;
            std::string clientName;
            std::string clientAddress;
            bool clientIsLocal = false; // from this PC itself (a test)
            bool muted = false;
            double rttMs = -1;
            uint64_t packets = 0;       // valid audio packets this session
            uint64_t msSinceAudio = UINT64_MAX;
            std::string lastDisconnect;
            uint32_t losses = 0;       // sessions that ended as Ending::Lost
        };

        WifiServer(JitterBuffer& jitter, SourceArbiter& arbiter, std::string pcName);
        ~WifiServer();
        WifiServer(WifiServer const&) = delete;
        WifiServer& operator=(WifiServer const&) = delete;

        bool Start(uint16_t port);
        void Stop();

        // Thread-safe: ask the connected phone to disconnect, or to move to another transport.
        void Disconnect() { m_disconnectRequested = true; }
        void RequestSwitch(Source to) { m_switchTo = static_cast<int>(to); }

        Status GetStatus();
        uint16_t Port() const { return m_port; }
        // Highest absolute sample value (0..1) since the last call.
        float TakePeak() { return m_peak.exchange(0.f); }

    private:
        struct Connection
        {
            int socket = -1;
            std::string rx;
            uint64_t openedAt = 0;
            uint64_t lastRx = 0;
            std::string address;
            bool local = false;
        };

        void Run();
        void AcceptClient();
        void DrainUdp();
        void ReadFrom(bool active);
        void ProcessLines(bool active);
        bool HandleHello(std::string const& line);
        void HandleMessage(std::string const& line);
        void CheckTimeouts();
        void DropActive(std::string const& reason, bool sendBye, Ending ending = Ending::Chosen);
        void ClosePending();

        JitterBuffer& m_jitter;
        SourceArbiter& m_arbiter;
        const std::string m_pcName;
        uint16_t m_port = kDefaultPort;

        std::thread m_thread;
        std::atomic<bool> m_stop{ false };
        std::atomic<bool> m_disconnectRequested{ false };
        std::atomic<int> m_switchTo{ 0 };   // a Source, 0 = none
        std::atomic<float> m_peak{ 0.f };

        int m_listen = -1;
        int m_udp = -1;
        Connection m_active;
        Connection m_pending;
        uint32_t m_session = 0;
        std::mt19937 m_rng{ std::random_device{}() };
        uint64_t m_lastAudio = 0;

        std::mutex m_statusLock;
        Status m_status;
    };

    // IPv4 addresses of this PC's network adapters, like "192.168.0.10 (Wi-Fi)", for connecting
    // by address.
    std::vector<std::string> LocalIPv4Addresses();
}
