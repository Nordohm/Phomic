#include "Discovery.h"
#include "Pairing.h"

namespace phomic
{
    namespace
    {
        constexpr char kAvahi[] = "org.freedesktop.Avahi";
        constexpr char kServer[] = "org.freedesktop.Avahi.Server";
        constexpr char kGroup[] = "org.freedesktop.Avahi.EntryGroup";
        constexpr char kType[] = "_phomic._tcp";
        constexpr int kServerRunning = 2, kServerCollision = 3;
        constexpr int kGroupEstablished = 2, kGroupCollision = 3, kGroupFailure = 4;
        constexpr int kAllInterfaces = -1, kAllProtocols = -1;

        // Protocol version, this PC's id (same as over Bluetooth), and whether a code is needed.
        GVariant* TxtRecords()
        {
            GVariantBuilder builder;
            g_variant_builder_init(&builder, G_VARIANT_TYPE("aay"));
            for (std::string const& text : { std::string("v=1"), "id=" + pairing::PcId(),
                                             std::string(pairing::Required() ? "pair=1" : "pair=0") })
            {
                g_variant_builder_add_value(&builder,
                    g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, text.data(), text.size(), 1));
            }
            return g_variant_builder_end(&builder);
        }
    }

    Discovery::Discovery(std::string pcName) : m_pcName(std::move(pcName)), m_name(m_pcName)
    {
        m_bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr);
    }

    Discovery::~Discovery()
    {
        Stop();
        g_clear_object(&m_bus);
    }

    void Discovery::Start(uint16_t port)
    {
        Stop();
        if (!m_bus)
        {
            return;
        }
        m_port = port;
        m_name = m_pcName;
        m_serverSignal = g_dbus_connection_signal_subscribe(m_bus, kAvahi, kServer, "StateChanged", "/", nullptr,
            G_DBUS_SIGNAL_FLAGS_NONE, [](GDBusConnection*, const char*, const char*, const char*, const char*, GVariant* args, void* self)
            {
                int state = 0;
                g_variant_get_child(args, 0, "i", &state);
                static_cast<Discovery*>(self)->OnServerState(state);
            }, this, nullptr);
        // Also catches Avahi starting later, or restarting.
        m_watch = g_bus_watch_name_on_connection(m_bus, kAvahi, G_BUS_NAME_WATCHER_FLAGS_AUTO_START,
            [](GDBusConnection*, const char*, const char*, void* data)
            {
                auto* self = static_cast<Discovery*>(data);
                if (g_autoptr(GVariant) reply = self->Call("/", kServer, "GetState", nullptr))
                {
                    int state = 0;
                    g_variant_get(reply, "(i)", &state);
                    self->OnServerState(state);
                }
            },
            [](GDBusConnection*, const char*, void* data)
            {
                auto* self = static_cast<Discovery*>(data);
                self->m_group.clear();
                self->m_announced = false;
            }, this, nullptr);
    }

    void Discovery::Stop()
    {
        m_port = 0;
        Withdraw();
        if (m_watch)
        {
            g_bus_unwatch_name(m_watch);
            m_watch = 0;
        }
        if (m_serverSignal)
        {
            g_dbus_connection_signal_unsubscribe(m_bus, m_serverSignal);
            m_serverSignal = 0;
        }
    }

    void Discovery::Refresh()
    {
        if (!m_group.empty())
        {
            Withdraw();
            Announce();
        }
    }

    void Discovery::OnServerState(int state)
    {
        if (state == kServerRunning && m_group.empty())
        {
            Announce();
        }
        else if (state == kServerCollision || state == 1)
        {
            Withdraw(); // Avahi is settling this PC's own name; it says when it's done
        }
    }

    void Discovery::OnGroupState(int state)
    {
        m_announced = state == kGroupEstablished;
        if (state == kGroupCollision)
        {
            Withdraw();
            if (NextName())
            {
                Announce();
            }
        }
        else if (state == kGroupFailure)
        {
            Withdraw();
        }
    }

    // Something else has the name: "name #2".
    bool Discovery::NextName()
    {
        g_autoptr(GVariant) reply = Call("/", kServer, "GetAlternativeServiceName", g_variant_new("(s)", m_name.c_str()));
        if (reply)
        {
            const char* name = nullptr;
            g_variant_get(reply, "(&s)", &name);
            m_name = name;
        }
        return reply != nullptr;
    }

    void Discovery::Announce()
    {
        if (m_port == 0)
        {
            return;
        }
        g_autoptr(GVariant) created = Call("/", kServer, "EntryGroupNew", nullptr);
        if (!created)
        {
            return;
        }
        const char* path = nullptr;
        g_variant_get(created, "(&o)", &path);
        m_group = path;
        m_groupSignal = g_dbus_connection_signal_subscribe(m_bus, kAvahi, kGroup, "StateChanged", path, nullptr,
            G_DBUS_SIGNAL_FLAGS_NONE, [](GDBusConnection*, const char*, const char*, const char*, const char*, GVariant* args, void* self)
            {
                int state = 0;
                g_variant_get_child(args, 0, "i", &state);
                static_cast<Discovery*>(self)->OnGroupState(state);
            }, this, nullptr);
        g_autoptr(GVariant) added = nullptr;
        // Avahi refuses a name that's taken on this PC itself at once; one taken elsewhere on the
        // network it reports later (OnGroupState).
        for (int attempt = 0; !added && attempt < 10; ++attempt)
        {
            bool taken = false;
            added = Call(path, kGroup, "AddService", g_variant_new("(iiussssq@aay)",
                kAllInterfaces, kAllProtocols, 0u, m_name.c_str(), kType, "", "", m_port, TxtRecords()), &taken);
            if (!added && (!taken || !NextName()))
            {
                break;
            }
        }
        g_autoptr(GVariant) committed = added ? Call(path, kGroup, "Commit", nullptr) : nullptr;
        if (!committed)
        {
            Withdraw();
        }
    }

    void Discovery::Withdraw()
    {
        m_announced = false;
        if (m_groupSignal)
        {
            g_dbus_connection_signal_unsubscribe(m_bus, m_groupSignal);
            m_groupSignal = 0;
        }
        if (!m_group.empty())
        {
            g_autoptr(GVariant) freed = Call(m_group.c_str(), kGroup, "Free", nullptr);
            m_group.clear();
        }
    }

    GVariant* Discovery::Call(char const* path, char const* interface, char const* method, GVariant* arguments, bool* taken)
    {
        g_autoptr(GError) error = nullptr;
        GVariant* reply = g_dbus_connection_call_sync(m_bus, kAvahi, path, interface, method, arguments, nullptr,
            G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &error);
        g_autofree char* name = error ? g_dbus_error_get_remote_error(error) : nullptr;
        if (taken && g_strcmp0(name, "org.freedesktop.Avahi.CollisionError") == 0)
        {
            *taken = true;
        }
        else if (!reply)
        {
            g_warning("Avahi, %s: %s", method, error->message);
        }
        return reply;
    }
}
