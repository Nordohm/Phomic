#pragma once

#include "LossAlert.h"
#include "PhoneMessages.h"

namespace phomic
{
    class JitterBuffer;

    // Receives audio from an iPhone through the cable.
    //
    // usbmuxd, the Linux counterpart of Apple's USB service, tells which iPhones are plugged in
    // and opens connections to ports on them. udev starts it with the first iPhone and it stops
    // with the last one, so no usbmuxd just means no iPhone. Phomic keeps trying to connect to each
    // iPhone until Phomic on it answers, so picking USB there is enough.
    class UsbLink
    {
    public:
        enum class Issue
        {
            None,
            NotInstalled, // no usbmuxd on this PC
            NotTrusted,   // plugged in, but usbmuxd doesn't list it: the Trust question is open, usually
            Unreachable,  // listed, but every connection to it is closed without an answer
        };

        struct Status
        {
            bool enabled = true;
            uint32_t devices = 0;      // iPhones usbmuxd lists
            Issue issue = Issue::None;

            bool connected = false;
            std::string deviceName;
            bool muted = false;
            double rttMs = -1;
            uint64_t packets = 0;
            uint64_t msSinceAudio = UINT64_MAX;
            std::string lastDisconnect;
            uint32_t losses = 0;       // sessions that ended as Ending::Lost
        };

        UsbLink(JitterBuffer& jitter, SourceArbiter& arbiter, std::string pcName);
        ~UsbLink();
        UsbLink(UsbLink const&) = delete;
        UsbLink& operator=(UsbLink const&) = delete;

        // Thread-safe, all of these.
        void SetEnabled(bool enabled);
        void Disconnect() { m_disconnectRequested = true; }
        void RequestSwitch(Source to) { m_switchTo = static_cast<int>(to); }
        Status GetStatus();
        float TakePeak() { return m_peak.exchange(0.f); }

    private:
        struct Device
        {
            uint32_t id = 0;
            uint64_t nextAttempt = 0;
            uint64_t failingSince = 0; // connections closed without an answer since then
        };

        void Run();
        void Wait(int ms);
        bool OpenListen();
        void ReadListen();
        void CloseListen();
        void Diagnose();
        void TryDevices();
        int ConnectToDevice(uint32_t id, int& result);
        void ReadSession();
        void ProcessSession();
        bool HandleHello(std::string const& line);
        void HandleMessage(std::string const& line);
        void HandleAudio(protocol::Audio const& audio);
        void CheckSession();
        void EndSession(std::string const& reason, bool sendBye, uint64_t retryAfterMs, Ending ending = Ending::Chosen);

        JitterBuffer& m_jitter;
        SourceArbiter& m_arbiter;
        const std::string m_pcName;

        std::thread m_thread;
        std::mutex m_wakeLock;
        std::condition_variable m_wake;
        std::atomic<bool> m_stop{ false };
        std::atomic<bool> m_enabled{ true };
        std::atomic<bool> m_disconnectRequested{ false };
        std::atomic<int> m_switchTo{ 0 };
        std::atomic<float> m_peak{ 0.f };

        // Worker thread only.
        int m_listen = -1;
        std::string m_listenRx;
        std::vector<Device> m_devices;
        uint64_t m_nextListenTry = 0;
        uint64_t m_nextDiagnosis = 0;
        uint64_t m_fastUntil = 0;
        uint64_t m_unseenSince = 0;
        int m_session = -1;
        uint32_t m_sessionDevice = 0;
        bool m_welcomed = false;
        std::string m_rx;
        uint64_t m_openedAt = 0;
        uint64_t m_lastRx = 0;
        uint64_t m_lastAudio = 0;
        uint32_t m_sessionId = 0;
        std::mt19937 m_rng{ std::random_device{}() };

        std::mutex m_statusLock;
        Status m_status;
    };
}
