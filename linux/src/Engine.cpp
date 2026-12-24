#include "Engine.h"
#include "Pairing.h"
#include "System.h"

namespace phomic
{
    namespace
    {
        // Buffering choices: 0 = Auto (follows the measured jitter), then fixed targets in 10 ms frames.
        constexpr uint32_t kBufferFrames[] = { 0, 3, 6, 12 };
        // Bluetooth delivers packets in bursts (one per connection interval), so it needs more.
        constexpr uint32_t kMinBluetoothFrames = 6;
        constexpr uint32_t kMinAutoFrames = 2, kMinAutoBluetoothFrames = 3;
        // Where automatic gain starts the first time: the iPhone's raw microphone is quiet. After
        // that it starts where it was last.
        constexpr int kAutoGainStartDb = 18;

        std::string HostName()
        {
            // Without the domain some set-ups put behind it.
            const std::string name = g_get_host_name();
            return name.substr(0, name.find('.'));
        }

        // PHOMIC_PORT: another port, so tests can run next to a Phomic in use.
        uint16_t WiFiPort()
        {
            const char* value = g_getenv("PHOMIC_PORT");
            const int port = value ? std::atoi(value) : 0;
            return port > 0 && port <= 65535 ? static_cast<uint16_t>(port) : kDefaultPort;
        }

        float AutoGainStart()
        {
            return std::clamp(static_cast<float>(config::GetInt(config::kAutoGainDb, kAutoGainStartDb)),
                              AutoGain::kMinDb, AutoGain::kMaxDb);
        }
    }

    Engine::Engine()
        : m_pcName(HostName()), m_chain(m_jitter, AutoGainStart()),
          m_microphone([this](float* out, uint32_t frames) { m_chain.Render(out, frames); }),
          m_wifi(m_jitter, m_arbiter, m_pcName), m_discovery(m_pcName),
          m_bluetooth(m_jitter, m_arbiter, m_pcName), m_usb(m_jitter, m_arbiter, m_pcName)
    {
        m_bluetooth.SetEnabled(config::GetInt(config::kBluetooth, 1) != 0);
        m_usb.SetEnabled(config::GetInt(config::kUsb, 1) != 0);
        m_autoGainOn = config::GetInt(config::kAutoGain, 1) != 0;
        m_chain.SetAutoGain(m_autoGainOn);
        m_manualGainDb = std::clamp(config::GetInt(config::kManualGainDb, 0), kMinGainDb, kMaxGainDb);
        m_chain.SetManualGainDb(m_manualGainDb);
        m_noiseSuppression = std::clamp<int>(config::GetInt(config::kNoiseSuppression, 0), AudioChain::Off, AudioChain::Strong);
        m_chain.SetNoiseSuppression(m_noiseSuppression);
        m_buffering = std::clamp<int>(config::GetInt(config::kBufferMode, 0), 0, std::size(kBufferFrames) - 1);
        ApplyBuffering();
        m_microphone.Start();
        m_wifiEnabled = config::GetInt(config::kWiFi, 1) != 0;
        if (m_wifiEnabled)
        {
            StartWiFi();
        }
    }

    Engine::~Engine()
    {
        // Automatic gain starts from here next time.
        config::SetInt(config::kAutoGainDb, static_cast<int>(std::lround(m_chain.AutoGainDb())));
        m_discovery.Stop();
        m_wifi.Stop();
        m_microphone.Stop();
    }

    void Engine::StartWiFi()
    {
        if (m_wifi.Start(WiFiPort()))
        {
            m_nextWifiTry = 0;
            m_discovery.Start(m_wifi.Port());
        }
        else
        {
            m_nextWifiTry = Now() + 3000;
        }
    }

    Engine::State const& Engine::Tick()
    {
        if (m_wifiEnabled && m_nextWifiTry != 0 && Now() >= m_nextWifiTry)
        {
            StartWiFi();
        }
        if (m_microphone.HasFailed() && Now() >= m_nextMicTry)
        {
            m_nextMicTry = Now() + 3000;
            m_microphone.Start();
        }
        ApplyBuffering();

        State& s = m_state;
        s.wifi = m_wifi.GetStatus();
        s.bluetooth = m_bluetooth.GetStatus();
        s.usb = m_usb.GetStatus();
        s.live = s.wifi.connected || s.bluetooth.connected || s.usb.connected;
        s.muted = s.wifi.connected ? s.wifi.muted : s.usb.connected ? s.usb.muted : s.bluetooth.muted;
        s.phone = s.wifi.connected ? s.wifi.clientName : s.usb.connected ? s.usb.deviceName : s.bluetooth.deviceName;
        if (s.live)
        {
            s.lastPhone = s.phone;
        }
        s.losses = s.wifi.losses + s.bluetooth.losses + s.usb.losses;
        s.msSinceAudio = s.wifi.connected ? s.wifi.msSinceAudio : s.usb.connected ? s.usb.msSinceAudio : s.bluetooth.msSinceAudio;
        s.microphoneError = m_microphone.HasFailed() ? m_microphone.LastError() : std::string();
        m_chain.SetLive(s.live);

        std::string const* reasons[] = { &s.wifi.lastDisconnect, &s.bluetooth.lastDisconnect, &s.usb.lastDisconnect };
        for (size_t i = 0; i < std::size(reasons); ++i)
        {
            if (*reasons[i] != m_seenDisconnects[i])
            {
                m_seenDisconnects[i] = *reasons[i];
                if (!reasons[i]->empty())
                {
                    s.lastDisconnect = *reasons[i];
                }
            }
        }

        s.bluetoothDrops = s.bluetooth.supported && s.bluetooth.enabled && bluetooth::DropsIPhones();
        s.firewallMayBlock = m_wifiEnabled && s.wifi.listening && firewall::MayBlock();
        if (s.firewallMayBlock && s.wifi.connected && s.wifi.packets > 0 && !s.wifi.clientIsLocal)
        {
            firewall::SetOpen(); // both the connection and the audio got through
        }
        return s;
    }

    void Engine::SetWiFiEnabled(bool enabled)
    {
        config::SetInt(config::kWiFi, enabled ? 1 : 0);
        if (enabled == m_wifiEnabled)
        {
            return;
        }
        m_wifiEnabled = enabled;
        if (enabled)
        {
            StartWiFi();
        }
        else
        {
            m_nextWifiTry = 0;
            m_discovery.Stop();
            m_wifi.Stop();
        }
    }

    void Engine::SetBluetoothEnabled(bool enabled)
    {
        config::SetInt(config::kBluetooth, enabled ? 1 : 0);
        m_bluetooth.SetEnabled(enabled);
    }

    void Engine::SetUsbEnabled(bool enabled)
    {
        config::SetInt(config::kUsb, enabled ? 1 : 0);
        m_usb.SetEnabled(enabled);
    }

    void Engine::RequestSwitch(Source to)
    {
        // Only the connection in use has an iPhone to ask.
        m_wifi.RequestSwitch(to);
        m_bluetooth.RequestSwitch(to);
        m_usb.RequestSwitch(to);
    }

    void Engine::Disconnect()
    {
        Tick(); // who's connected now, not at the last tick
        if (m_state.wifi.connected)
        {
            m_wifi.Disconnect();
        }
        if (m_state.bluetooth.connected)
        {
            m_bluetooth.Disconnect();
        }
        if (m_state.usb.connected)
        {
            m_usb.Disconnect();
        }
    }

    void Engine::PairingChanged()
    {
        m_discovery.Refresh();
        m_bluetooth.Refresh();
    }

    void Engine::OpenFirewall()
    {
        m_state.firewallOpening = true;
        firewall::Open(m_wifi.Port(), [this](bool) { m_state.firewallOpening = false; });
    }

    void Engine::FixBluetooth()
    {
        m_state.bluetoothFixing = true;
        bluetooth::Fix([this](bool) { m_state.bluetoothFixing = false; });
    }

    void Engine::SetAutoGain(bool on)
    {
        m_autoGainOn = on;
        config::SetInt(config::kAutoGain, on ? 1 : 0);
        m_chain.SetAutoGain(on);
    }

    void Engine::SetManualGainDb(int db)
    {
        m_manualGainDb = db;
        config::SetInt(config::kManualGainDb, db);
        m_chain.SetManualGainDb(db);
    }

    void Engine::SetNoiseSuppression(int choice)
    {
        m_noiseSuppression = choice;
        config::SetInt(config::kNoiseSuppression, choice);
        m_chain.SetNoiseSuppression(choice);
    }

    void Engine::SetBuffering(int choice)
    {
        m_buffering = choice;
        config::SetInt(config::kBufferMode, choice);
        ApplyBuffering();
    }

    void Engine::ApplyBuffering()
    {
        const bool bluetooth = m_arbiter.Owns(Source::Bluetooth);
        const bool automatic = kBufferFrames[m_buffering] == 0;
        const uint32_t frames = automatic ? (bluetooth ? kMinAutoBluetoothFrames : kMinAutoFrames)
                              : bluetooth ? std::max(kBufferFrames[m_buffering], kMinBluetoothFrames)
                                          : kBufferFrames[m_buffering];
        if (automatic == m_appliedAuto && frames == m_appliedFrames)
        {
            return;
        }
        m_appliedAuto = automatic;
        m_appliedFrames = frames;
        if (automatic)
        {
            m_jitter.SetAutomatic(frames);
        }
        else
        {
            m_jitter.SetTargetFrames(frames);
        }
    }

    float Engine::TakeReceivedPeak()
    {
        return std::max({ m_wifi.TakePeak(), m_bluetooth.TakePeak(), m_usb.TakePeak() });
    }
}
