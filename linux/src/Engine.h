#pragma once

#include "AudioChain.h"
#include "BluetoothLink.h"
#include "Discovery.h"
#include "Microphone.h"
#include "UsbLink.h"
#include "WifiServer.h"

namespace phomic
{
    // Everything but the window: the three connections, the audio between them and the
    // microphone, and the settings they follow. Runs just the same with the window hidden.
    // Main thread only.
    class Engine
    {
    public:
        Engine();
        ~Engine();
        Engine(Engine const&) = delete;
        Engine& operator=(Engine const&) = delete;

        // How things stand, taken together once per tick.
        struct State
        {
            WifiServer::Status wifi;
            BluetoothLink::Status bluetooth;
            UsbLink::Status usb;
            bool live = false;            // an iPhone is connected
            bool muted = false;
            std::string phone;            // its name
            std::string lastPhone = "iPhone"; // the name of the one connected last
            uint32_t losses = 0;          // sessions that ended as Ending::Lost
            uint64_t msSinceAudio = UINT64_MAX;
            std::string lastDisconnect;   // why the last session ended
            bool firewallMayBlock = false;
            bool firewallOpening = false; // the administrator prompt is up
            bool bluetoothDrops = false;  // Linux will hang up on iPhones (bluetooth::DropsIPhones)
            bool bluetoothFixing = false; // the administrator prompt is up
            std::string microphoneError;  // empty: it's there
        };
        // Keeps everything going. Several times a second.
        State const& Tick();
        State const& Current() const { return m_state; }

        bool WiFiEnabled() const { return m_wifiEnabled; }
        void SetWiFiEnabled(bool enabled);
        void SetBluetoothEnabled(bool enabled);
        void SetUsbEnabled(bool enabled);
        void RequestSwitch(Source to);
        void Disconnect();
        void PairingChanged(); // whether a code is needed
        void OpenFirewall();
        void FixBluetooth();

        static constexpr int kMinGainDb = -12, kMaxGainDb = 30;
        bool AutoGainOn() const { return m_autoGainOn; }
        void SetAutoGain(bool on);
        int ManualGainDb() const { return m_manualGainDb; }
        void SetManualGainDb(int db);
        int NoiseSuppression() const { return m_noiseSuppression; }
        void SetNoiseSuppression(int choice);
        int Buffering() const { return m_buffering; } // 0 = Auto, 1-3 = 30/60/120 ms
        void SetBuffering(int choice);

        std::string const& PcName() const { return m_pcName; }
        Discovery const& Announcement() const { return m_discovery; }
        AudioChain& Chain() { return m_chain; }
        Microphone const& Mic() const { return m_microphone; }
        JitterBuffer::Stats BufferStats() { return m_jitter.GetStats(); }
        uint16_t Port() const { return m_wifi.Port(); }
        // The iPhone's own peak since the last call.
        float TakeReceivedPeak();

    private:
        void StartWiFi();
        void ApplyBuffering();

        const std::string m_pcName;
        // In this order: what comes later uses what comes before it.
        SourceArbiter m_arbiter;
        JitterBuffer m_jitter;
        AudioChain m_chain;
        Microphone m_microphone;
        WifiServer m_wifi;
        Discovery m_discovery;
        BluetoothLink m_bluetooth;
        UsbLink m_usb;

        State m_state;
        std::array<std::string, 3> m_seenDisconnects;
        bool m_wifiEnabled = true;
        bool m_autoGainOn = true;
        int m_manualGainDb = 0;
        int m_noiseSuppression = 0;
        int m_buffering = 0;
        uint32_t m_appliedFrames = 0;
        bool m_appliedAuto = false;
        uint64_t m_nextWifiTry = 0;
        uint64_t m_nextMicTry = 0;
    };
}
