#pragma once

#include "LossAlert.h"
#include "PhoneMessages.h"
#include "Resampler.h"

#include <gio/gio.h>

struct OpusDecoder;

namespace phomic
{
    class JitterBuffer;

    // Receives audio from an iPhone over Bluetooth LE, through BlueZ.
    //
    // The PC is the GATT server (peripheral) and the iPhone connects to it, the way a phone
    // connects to headphones: Phomic publishes its service, advertises it under a UUID that
    // carries this PC's id and whether it wants a pairing code, and then only waits. After an
    // unexpected drop the iPhone reconnects by itself.
    //
    // One difference from Windows: BlueZ sends a notification to every iPhone that's connected,
    // not to one of them. So the PC stops advertising while an iPhone uses it, and only one is
    // ever connected.
    //
    // All of it happens on one thread with its own main loop.
    class BluetoothLink
    {
    public:
        struct Status
        {
            bool supported = true;     // false: no Bluetooth LE adapter that accepts connections
            bool poweredOff = false;   // Bluetooth is off in the PC's settings
            bool enabled = true;       // the user's setting
            bool listening = false;    // published and advertised
            bool connecting = false;   // an iPhone is connected but hasn't said hello yet
            bool connected = false;
            std::string deviceName;
            bool muted = false;
            uint32_t sampleRate = 0;
            std::string codec;         // "Opus", or "ADPCM" (fallback)
            uint64_t packets = 0;
            uint64_t msSinceAudio = UINT64_MAX;
            std::string problem;       // BlueZ refused something
            std::string lastDisconnect;
            uint32_t losses = 0;       // sessions that ended as Ending::Lost
        };

        BluetoothLink(JitterBuffer& jitter, SourceArbiter& arbiter, std::string pcName);
        ~BluetoothLink();
        BluetoothLink(BluetoothLink const&) = delete;
        BluetoothLink& operator=(BluetoothLink const&) = delete;

        // Thread-safe, all of these.
        void SetEnabled(bool enabled);
        void Disconnect();
        void RequestSwitch(Source to);
        // The pairing setting changed: it's part of what's advertised.
        void Refresh();
        Status GetStatus();
        float TakePeak() { return m_peak.exchange(0.f); }

    private:
        struct Objects;
        friend struct Objects;

        void Run();
        void Post(std::function<void()> work);

        // The Bluetooth thread, all of these.
        void FindAdapter();
        void Update();
        void RegisterApplication();
        void UnregisterApplication();
        void Advertise();
        void StopAdvertising();
        void OnDeviceGone(std::string const& device);
        void OnControl(std::string const& device, std::string const& text);
        void OnHello(std::string const& device, protocol::Message const& hello);
        void OnAudio(std::string const& device, const uint8_t* p, size_t length);
        void OnNotifying(bool on);
        void Notify(std::string const& text);
        void SendNow(std::string const& text);
        void Drop(std::string const& reason, bool sendBye, Ending ending = Ending::Chosen);
        void HangUp(std::string const& device);
        void Tick();
        void SetProblem(std::string const& problem);

        JitterBuffer& m_jitter;
        SourceArbiter& m_arbiter;
        const std::string m_pcName;

        GMainContext* m_context = nullptr;
        GMainLoop* m_loop = nullptr;
        std::thread m_thread;

        std::mutex m_statusLock;
        Status m_status;
        std::atomic<float> m_peak{ 0.f };

        // The Bluetooth thread only.
        GDBusConnection* m_bus = nullptr;
        std::unique_ptr<Objects> m_objects;
        bool m_enabled = true;
        bool m_closing = false;
        std::string m_adapter;             // BlueZ's object for it, "" if there's none
        bool m_powered = false;
        enum class Registration { None, Pending, Done };
        Registration m_application = Registration::None;
        Registration m_advertisement = Registration::None;
        uint64_t m_retryAt = 0;            // after a refusal
        std::string m_serviceUuid;         // as published
        bool m_republish = false;
        bool m_notifying = false;          // an iPhone subscribed to control
        std::vector<std::string> m_waiting; // for the subscription
        uint64_t m_waitingSince = 0;
        std::string m_device;              // the iPhone in use (BlueZ's object for it)
        uint64_t m_lastAudio = 0;
        uint64_t m_connectedAt = 0;

        // Decoding.
        Upsampler m_upsampler;
        OpusDecoder* m_opus = nullptr;
        bool m_haveSequence = false;
        uint16_t m_lastSequence16 = 0;
        uint32_t m_sequence32 = 0;
    };
}
