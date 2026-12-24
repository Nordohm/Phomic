#pragma once

#include "Common.h"

#include <gio/gio.h>

namespace phomic
{
    // The tray icon: a StatusNotifierItem, which Ubuntu, KDE and others show. GNOME by itself has
    // no tray; IsShown() is false there, and Phomic then runs in the background without an icon.
    // A click opens the window; the menu has Open and Quit. Main thread only.
    class Tray
    {
    public:
        Tray(GDBusConnection* bus, std::function<void()> open, std::function<void()> quit);
        ~Tray();
        Tray(Tray const&) = delete;
        Tray& operator=(Tray const&) = delete;

        enum class Icon
        {
            Off,   // no iPhone connected
            Live,
            Muted,
        };

        bool IsShown() const { return m_shown; }
        void SetIcon(Icon icon);
        void SetTooltip(std::string const& text);

    private:
        static void OnCall(GDBusConnection*, const char*, const char* path, const char*, const char* method,
            GVariant* args, GDBusMethodInvocation* call, void* data);
        static GVariant* OnGetProperty(GDBusConnection*, const char*, const char*, const char* interface, const char* name,
            GError** error, void* data);
        void Register();
        void Changed(char const* signal);

        GDBusConnection* m_bus;
        std::function<void()> m_open;
        std::function<void()> m_quit;
        GDBusNodeInfo* m_info = nullptr;
        guint m_item = 0;
        guint m_menu = 0;
        guint m_watch = 0;
        bool m_shown = false;
        Icon m_icon = Icon::Off;
        std::string m_tooltip = "Phomic";
    };
}
