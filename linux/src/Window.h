#pragma once

#include "Engine.h"

#include <adwaita.h>

namespace phomic
{
    // The window: the Windows app's, in GNOME's own controls.
    class Window
    {
    public:
        // `closed`: the close button; the owner decides whether that only closes the window or quits.
        Window(AdwApplication* app, Engine& engine, std::function<void()> closed);
        ~Window();
        Window(Window const&) = delete;
        Window& operator=(Window const&) = delete;

        void Present();
        bool IsActive() const; // in front, with the keyboard
        // 20 times a second.
        void Tick(bool trayShown);
        void OfferUpdate(std::string const& version, std::string const& page);

        // What the status card says: a title and a line under it.
        static std::pair<std::string, std::string> Status(Engine const& engine);
        static std::string WiFiText(Engine const& engine);
        static std::string BluetoothText(Engine const& engine);
        static std::string UsbText(Engine const& engine);

    private:
        struct Connection
        {
            Source source;
            GtkWidget* row = nullptr;
            GtkWidget* button = nullptr; // Switch
            GtkWidget* toggle = nullptr;
        };

        GtkWidget* BuildNotices();
        GtkWidget* BuildStatus();
        GtkWidget* BuildConnections();
        void AddConnection(GtkWidget* group, Connection& connection, char const* title, char const* icon, bool on);
        GtkWidget* BuildSound();
        GtkWidget* BuildApp();
        GtkWidget* BuildFooter();
        void ShowPhoneApp();
        void UpdatePairing();
        void UpdateConnections();
        void UpdateDetails();
        void UpdateGain();
        void UpdateNoiseSuppression();
        void MeasureStream();

        Engine& m_engine;
        std::function<void()> m_closed;
        GtkWidget* m_window = nullptr;

        GtkWidget* m_updateNotice = nullptr;
        GtkWidget* m_updateText = nullptr;
        std::string m_updateVersion;
        std::string m_updatePage;
        GtkWidget* m_errorNotice = nullptr;
        GtkWidget* m_errorText = nullptr;

        GtkWidget* m_statusRow = nullptr;
        GtkWidget* m_statusIcon = nullptr;
        GtkWidget* m_disconnect = nullptr;
        GtkWidget* m_getApp = nullptr;

        Connection m_wifi{ Source::WiFi };
        Connection m_bluetooth{ Source::Bluetooth };
        Connection m_usb{ Source::Usb };
        GtkWidget* m_allow = nullptr;
        GtkWidget* m_fix = nullptr;
        uint64_t m_switchAskedAt = 0;

        GtkWidget* m_pairingRow = nullptr;
        GtkWidget* m_pairingCode = nullptr;
        GtkWidget* m_newCode = nullptr;

        GtkWidget* m_details = nullptr;
        GtkWidget* m_streamGrid = nullptr;
        GtkWidget* m_pcGrid = nullptr;
        std::vector<GtkWidget*> m_streamValues;
        std::vector<GtkWidget*> m_pcValues;

        GtkWidget* m_level = nullptr;
        GtkWidget* m_levelText = nullptr;
        float m_meter = 0.f;
        GtkWidget* m_autoGain = nullptr;
        GtkWidget* m_gainRow = nullptr;
        GtkWidget* m_gainLabel = nullptr;
        GtkWidget* m_noise = nullptr;

        GtkWidget* m_closeToTray = nullptr;
        GtkWidget* m_atLogin = nullptr;

        uint64_t m_tick = 0;
        uint64_t m_lastPackets = 0, m_lastReceived = 0, m_lastConcealed = 0;
        uint64_t m_packetsPerSecond = 0;
        double m_lossPercent = 0;
    };
}
