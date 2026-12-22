#pragma once

#include "Common.h"

#include <gio/gio.h>

namespace phomic
{
    // Announces this PC to iPhones on the network ("<PC name>._phomic._tcp.local") through
    // Avahi, the PC's Bonjour service. Main thread only.
    class Discovery
    {
    public:
        explicit Discovery(std::string pcName);
        ~Discovery();
        Discovery(Discovery const&) = delete;
        Discovery& operator=(Discovery const&) = delete;

        void Start(uint16_t port);
        void Stop();
        // The pairing setting changed.
        void Refresh();

        // iPhones can find this PC, under Name().
        bool IsAnnounced() const { return m_announced; }
        std::string const& Name() const { return m_name; }

    private:
        void OnServerState(int state);
        void OnGroupState(int state);
        void Announce();
        bool NextName();
        void Withdraw();
        GVariant* Call(char const* path, char const* interface, char const* method, GVariant* arguments,
                       bool* taken = nullptr);

        const std::string m_pcName;
        std::string m_name;       // the PC's name, or "name #2" if another PC has it
        uint16_t m_port = 0;      // 0: not started
        GDBusConnection* m_bus = nullptr;
        guint m_watch = 0;
        guint m_serverSignal = 0;
        guint m_groupSignal = 0;
        std::string m_group;      // Avahi's object for the announcement
        bool m_announced = false;
    };
}
