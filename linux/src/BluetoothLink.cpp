#include "BluetoothLink.h"
#include "Adpcm.h"
#include "JitterBuffer.h"
#include "Pairing.h"

#include <opus.h>

namespace phomic
{
    namespace
    {
        constexpr char kBluez[] = "org.bluez";
        constexpr char kAdapter[] = "org.bluez.Adapter1";
        constexpr char kDevice[] = "org.bluez.Device1";
        constexpr char kGattManager[] = "org.bluez.GattManager1";
        constexpr char kAdvertisingManager[] = "org.bluez.LEAdvertisingManager1";
        constexpr char kServiceInterface[] = "org.bluez.GattService1";
        constexpr char kCharacteristicInterface[] = "org.bluez.GattCharacteristic1";
        constexpr char kAdvertisementInterface[] = "org.bluez.LEAdvertisement1";
        constexpr char kObjectManager[] = "org.freedesktop.DBus.ObjectManager";
        constexpr char kProperties[] = "org.freedesktop.DBus.Properties";

        constexpr char kApplicationPath[] = "/io/github/nordohm/Phomic/bluetooth";
        constexpr char kServicePath[] = "/io/github/nordohm/Phomic/bluetooth/service";
        constexpr char kAudioPath[] = "/io/github/nordohm/Phomic/bluetooth/service/audio";
        constexpr char kControlPath[] = "/io/github/nordohm/Phomic/bluetooth/service/control";
        constexpr char kAdvertisementPath[] = "/io/github/nordohm/Phomic/advertisement";

        constexpr char kAudioUuid[] = "8e5a1c51-3b7d-4f62-9a1e-6c2d4b8f0a11";
        constexpr char kControlUuid[] = "8e5a1c52-3b7d-4f62-9a1e-6c2d4b8f0a11";

        constexpr uint8_t kFormatOpus = 0xB1, kFormat24k = 0xA1, kFormat16k = 0xA2;
        constexpr size_t kAdpcmHeaderBytes = 6;
        constexpr int kMaxConcealFrames = 5;
        constexpr uint64_t kRetryMs = 5000;
        constexpr uint64_t kSubscribeMs = 2000;    // how long a message waits for the subscription
        constexpr uint64_t kAudioTimeoutMs = 10000;

        constexpr char kXml[] = R"(<node>
<interface name="org.freedesktop.DBus.ObjectManager">
 <method name="GetManagedObjects"><arg type="a{oa{sa{sv}}}" direction="out"/></method>
</interface>
<interface name="org.bluez.GattService1">
 <property name="UUID" type="s" access="read"/><property name="Primary" type="b" access="read"/>
</interface>
<interface name="org.bluez.GattCharacteristic1">
 <method name="ReadValue"><arg type="a{sv}" direction="in"/><arg type="ay" direction="out"/></method>
 <method name="WriteValue"><arg type="ay" direction="in"/><arg type="a{sv}" direction="in"/></method>
 <method name="StartNotify"/><method name="StopNotify"/>
 <property name="UUID" type="s" access="read"/><property name="Service" type="o" access="read"/>
 <property name="Flags" type="as" access="read"/>
</interface>
<interface name="org.bluez.LEAdvertisement1">
 <method name="Release"/>
 <property name="Type" type="s" access="read"/><property name="ServiceUUIDs" type="as" access="read"/>
 <property name="LocalName" type="s" access="read"/><property name="Discoverable" type="b" access="read"/>
</interface>
</node>)";

        // The service UUID says which PC this is, and whether it wants a pairing code.
        std::string ServiceUuid()
        {
            std::string id = pairing::PcId();
            std::transform(id.begin(), id.end(), id.begin(), [](char c) { return g_ascii_tolower(c); });
            return std::format("8e5a1c6{}-3b7d-4f62-9a1e-6c2d{}", pairing::Required() ? 1 : 0, id);
        }

        GVariant* Strings(std::initializer_list<char const*> values)
        {
            GVariantBuilder builder;
            g_variant_builder_init(&builder, G_VARIANT_TYPE("as"));
            for (char const* value : values)
            {
                g_variant_builder_add(&builder, "s", value);
            }
            return g_variant_builder_end(&builder);
        }

        // BlueZ's error without its name ("GDBus.Error:org.bluez.Error.Failed: …").
        std::string Text(GError* error)
        {
            g_dbus_error_strip_remote_error(error);
            return error->message;
        }
    }

    // The D-Bus objects BlueZ calls.
    struct BluetoothLink::Objects
    {
        BluetoothLink& link;
        GDBusNodeInfo* info = g_dbus_node_info_new_for_xml(kXml, nullptr);
        std::vector<guint> registered;
        std::vector<guint> signals;

        explicit Objects(BluetoothLink& owner) : link(owner)
        {
            static const GDBusInterfaceVTable table{ &OnCall, &OnGetProperty, nullptr, {} };
            const std::pair<char const*, char const*> objects[] = {
                { kApplicationPath, kObjectManager }, { kServicePath, kServiceInterface },
                { kAudioPath, kCharacteristicInterface }, { kControlPath, kCharacteristicInterface },
                { kAdvertisementPath, kAdvertisementInterface } };
            for (auto const& [path, interface] : objects)
            {
                registered.push_back(g_dbus_connection_register_object(link.m_bus, path,
                    g_dbus_node_info_lookup_interface(info, interface), &table, &link, nullptr, nullptr));
            }
            // Adapters coming and going (a dongle, or bluetoothd restarting).
            for (char const* name : { "InterfacesAdded", "InterfacesRemoved" })
            {
                signals.push_back(g_dbus_connection_signal_subscribe(link.m_bus, kBluez, kObjectManager, name, "/", nullptr,
                    G_DBUS_SIGNAL_FLAGS_NONE, &OnObjects, &link, nullptr));
            }
            signals.push_back(g_dbus_connection_signal_subscribe(link.m_bus, kBluez, kProperties, "PropertiesChanged", nullptr,
                kAdapter, G_DBUS_SIGNAL_FLAGS_NONE, &OnAdapterChanged, &link, nullptr));
            signals.push_back(g_dbus_connection_signal_subscribe(link.m_bus, kBluez, kProperties, "PropertiesChanged", nullptr,
                kDevice, G_DBUS_SIGNAL_FLAGS_NONE, &OnDeviceChanged, &link, nullptr));
            signals.push_back(g_dbus_connection_signal_subscribe(link.m_bus, "org.freedesktop.DBus", "org.freedesktop.DBus",
                "NameOwnerChanged", "/org/freedesktop/DBus", kBluez, G_DBUS_SIGNAL_FLAGS_NONE, &OnOwnerChanged, &link, nullptr));
        }

        ~Objects()
        {
            for (const guint id : registered)
            {
                g_dbus_connection_unregister_object(link.m_bus, id);
            }
            for (const guint id : signals)
            {
                g_dbus_connection_signal_unsubscribe(link.m_bus, id);
            }
            g_dbus_node_info_unref(info);
        }

        static GVariant* Property(BluetoothLink& link, std::string_view path, std::string_view name)
        {
            if (name == "Service")
            {
                return g_variant_new_object_path(kServicePath);
            }
            if (name == "Primary" || name == "Discoverable")
            {
                return g_variant_new_boolean(TRUE);
            }
            if (name == "Flags")
            {
                return path == kAudioPath ? Strings({ "write-without-response" }) : Strings({ "write", "notify" });
            }
            if (name == "UUID")
            {
                return g_variant_new_string(path == kServicePath ? link.m_serviceUuid.c_str()
                                          : path == kAudioPath   ? kAudioUuid : kControlUuid);
            }
            if (name == "Type")
            {
                return g_variant_new_string("peripheral");
            }
            if (name == "ServiceUUIDs")
            {
                return Strings({ link.m_serviceUuid.c_str() });
            }
            if (name == "LocalName")
            {
                return g_variant_new_string(link.m_pcName.c_str());
            }
            return nullptr;
        }

        static GVariant* OnGetProperty(GDBusConnection*, const char*, const char* path, const char*, const char* name,
            GError** error, void* data)
        {
            GVariant* value = Property(*static_cast<BluetoothLink*>(data), path, name);
            if (!value)
            {
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "No such property");
            }
            return value;
        }

        static GVariant* ManagedObjects(BluetoothLink& link)
        {
            GVariantBuilder objects;
            g_variant_builder_init(&objects, G_VARIANT_TYPE("a{oa{sa{sv}}}"));
            const auto add = [&](char const* path, char const* interface, std::initializer_list<char const*> names)
            {
                GVariantBuilder properties;
                g_variant_builder_init(&properties, G_VARIANT_TYPE("a{sv}"));
                for (char const* name : names)
                {
                    g_variant_builder_add(&properties, "{sv}", name, Property(link, path, name));
                }
                GVariantBuilder interfaces;
                g_variant_builder_init(&interfaces, G_VARIANT_TYPE("a{sa{sv}}"));
                g_variant_builder_add(&interfaces, "{sa{sv}}", interface, &properties);
                g_variant_builder_add(&objects, "{oa{sa{sv}}}", path, &interfaces);
            };
            add(kServicePath, kServiceInterface, { "UUID", "Primary" });
            add(kAudioPath, kCharacteristicInterface, { "UUID", "Service", "Flags" });
            add(kControlPath, kCharacteristicInterface, { "UUID", "Service", "Flags" });
            return g_variant_new("(a{oa{sa{sv}}})", &objects);
        }

        static void OnCall(GDBusConnection*, const char*, const char* path, const char*, const char* method,
            GVariant* args, GDBusMethodInvocation* call, void* data)
        {
            auto& link = *static_cast<BluetoothLink*>(data);
            const std::string_view name = method;
            if (name == "GetManagedObjects")
            {
                g_dbus_method_invocation_return_value(call, ManagedObjects(link));
                return;
            }
            if (name == "WriteValue")
            {
                g_autoptr(GVariant) value = g_variant_get_child_value(args, 0);
                g_autoptr(GVariant) options = g_variant_get_child_value(args, 1);
                gsize length = 0;
                auto const* bytes = static_cast<const uint8_t*>(g_variant_get_fixed_array(value, &length, 1));
                const char* device = "";
                g_variant_lookup(options, "device", "&o", &device);
                // Answer first: the iPhone is waiting for it, and what follows may notify it.
                g_dbus_method_invocation_return_value(call, nullptr);
                if (std::string_view(path) == kAudioPath)
                {
                    link.OnAudio(device, bytes, length);
                }
                else
                {
                    link.OnControl(device, std::string(reinterpret_cast<const char*>(bytes), length));
                }
                return;
            }
            if (name == "ReadValue")
            {
                g_dbus_method_invocation_return_dbus_error(call, "org.bluez.Error.NotSupported", "Not readable");
                return;
            }
            g_dbus_method_invocation_return_value(call, nullptr);
            if (name == "StartNotify" || name == "StopNotify")
            {
                link.OnNotifying(name == "StartNotify");
            }
            else if (name == "Release")
            {
                link.m_advertisement = Registration::None; // BlueZ dropped the advertisement
                link.Update();
            }
        }

        static void OnObjects(GDBusConnection*, const char*, const char*, const char*, const char* signal, GVariant* args, void* data)
        {
            auto& link = *static_cast<BluetoothLink*>(data);
            g_autoptr(GVariant) path = g_variant_get_child_value(args, 0);
            const std::string object = g_variant_get_string(path, nullptr);
            if (std::string_view(signal) == "InterfacesRemoved" && object == link.m_device)
            {
                link.OnDeviceGone(object);
            }
            // "/org/bluez/hci0" is an adapter; devices are below it.
            else if (std::count(object.begin(), object.end(), '/') == 3)
            {
                link.FindAdapter();
            }
        }

        static void OnAdapterChanged(GDBusConnection*, const char*, const char*, const char*, const char*, GVariant*, void* data)
        {
            static_cast<BluetoothLink*>(data)->FindAdapter();
        }

        static void OnDeviceChanged(GDBusConnection*, const char*, const char* path, const char*, const char*, GVariant* args, void* data)
        {
            g_autoptr(GVariant) changed = g_variant_get_child_value(args, 1);
            gboolean connected = TRUE;
            if (g_variant_lookup(changed, "Connected", "b", &connected) && !connected)
            {
                static_cast<BluetoothLink*>(data)->OnDeviceGone(path);
            }
        }

        static void OnOwnerChanged(GDBusConnection*, const char*, const char*, const char*, const char*, GVariant* args, void* data)
        {
            auto& link = *static_cast<BluetoothLink*>(data);
            const char* owner = nullptr;
            g_variant_get(args, "(&s&s&s)", nullptr, nullptr, &owner);
            if (!*owner)
            {
                // bluetoothd stopped, and forgot everything Phomic registered.
                link.m_application = link.m_advertisement = Registration::None;
                link.OnDeviceGone(link.m_device);
            }
            link.FindAdapter();
        }
    };

    BluetoothLink::BluetoothLink(JitterBuffer& jitter, SourceArbiter& arbiter, std::string pcName)
        : m_jitter(jitter), m_arbiter(arbiter), m_pcName(std::move(pcName)), m_context(g_main_context_new()),
          m_loop(g_main_loop_new(m_context, FALSE))
    {
        m_thread = std::thread([this] { Run(); });
    }

    BluetoothLink::~BluetoothLink()
    {
        Post([this]
        {
            m_closing = true;
            // No "bye": the iPhone keeps waiting for this PC, and comes back when Phomic does.
            const std::string device = m_device;
            Drop("Phomic on the PC was closed.", false);
            StopAdvertising();
            UnregisterApplication();
            HangUp(device);
            if (m_bus)
            {
                g_dbus_connection_flush_sync(m_bus, nullptr, nullptr);
            }
            g_main_loop_quit(m_loop);
        });
        m_thread.join();
        if (m_opus)
        {
            opus_decoder_destroy(m_opus);
        }
        g_main_loop_unref(m_loop);
        g_main_context_unref(m_context);
    }

    void BluetoothLink::Post(std::function<void()> work)
    {
        auto* copy = new std::function<void()>(std::move(work));
        g_main_context_invoke_full(m_context, G_PRIORITY_DEFAULT,
            [](void* data) -> gboolean { (*static_cast<std::function<void()>*>(data))(); return G_SOURCE_REMOVE; },
            copy, [](void* data) { delete static_cast<std::function<void()>*>(data); });
    }

    void BluetoothLink::SetEnabled(bool enabled)
    {
        {
            std::lock_guard guard(m_statusLock);
            m_status.enabled = enabled;
        }
        Post([this, enabled]
        {
            m_enabled = enabled;
            if (!enabled)
            {
                Drop("Bluetooth was turned off in Phomic.", true);
            }
            Update();
        });
    }

    void BluetoothLink::Disconnect()
    {
        Post([this] { Drop("Disconnected from this PC.", true); });
    }

    void BluetoothLink::RequestSwitch(Source to)
    {
        Post([this, to]
        {
            if (!m_device.empty())
            {
                Notify(protocol::Switch(to));
            }
        });
    }

    void BluetoothLink::Refresh()
    {
        Post([this] { m_republish = true; Update(); });
    }

    BluetoothLink::Status BluetoothLink::GetStatus()
    {
        std::lock_guard guard(m_statusLock);
        return m_status;
    }

    void BluetoothLink::SetProblem(std::string const& problem)
    {
        std::lock_guard guard(m_statusLock);
        m_status.problem = problem;
    }

    // ---------------------------------------------------------------- the Bluetooth thread

    void BluetoothLink::Run()
    {
        g_main_context_push_thread_default(m_context);
        m_bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr);
        if (m_bus)
        {
            m_objects = std::make_unique<Objects>(*this);
            FindAdapter();
            GSource* timer = g_timeout_source_new(250);
            g_source_set_callback(timer, [](void* self) -> gboolean
                { static_cast<BluetoothLink*>(self)->Tick(); return G_SOURCE_CONTINUE; }, this, nullptr);
            g_source_attach(timer, m_context);
            g_main_loop_run(m_loop);
            g_source_destroy(timer);
            g_source_unref(timer);
            m_objects.reset();
            g_clear_object(&m_bus);
        }
        else
        {
            std::unique_lock lock(m_statusLock);
            m_status.supported = false;
            lock.unlock();
            g_main_loop_run(m_loop); // still answers Post
        }
        g_main_context_pop_thread_default(m_context);
    }

    void BluetoothLink::FindAdapter()
    {
        if (m_closing)
        {
            return;
        }
        std::string found;
        bool powered = false;
        g_autoptr(GVariant) reply = g_dbus_connection_call_sync(m_bus, kBluez, "/", kObjectManager, "GetManagedObjects", nullptr,
            G_VARIANT_TYPE("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
        if (reply)
        {
            g_autoptr(GVariant) objects = g_variant_get_child_value(reply, 0);
            GVariantIter iter;
            g_variant_iter_init(&iter, objects);
            const char* path = nullptr;
            GVariant* interfaces = nullptr;
            while (found.empty() && g_variant_iter_loop(&iter, "{&o@a{sa{sv}}}", &path, &interfaces))
            {
                g_autoptr(GVariant) adapter = g_variant_lookup_value(interfaces, kAdapter, nullptr);
                g_autoptr(GVariant) gatt = g_variant_lookup_value(interfaces, kGattManager, nullptr);
                g_autoptr(GVariant) advertising = g_variant_lookup_value(interfaces, kAdvertisingManager, nullptr);
                if (adapter && gatt && advertising)
                {
                    found = path;
                    gboolean on = FALSE;
                    g_variant_lookup(adapter, "Powered", "b", &on);
                    powered = on;
                }
            }
            if (interfaces && !found.empty())
            {
                g_variant_unref(interfaces); // the loop was left early
            }
        }
        if (found != m_adapter || !powered)
        {
            // What was registered went with the adapter; BlueZ also drops advertisements when it's
            // turned off.
            if (found != m_adapter)
            {
                m_application = Registration::None;
            }
            m_advertisement = Registration::None;
        }
        m_adapter = found;
        m_powered = powered;
        {
            std::lock_guard guard(m_statusLock);
            m_status.supported = !found.empty();
            m_status.poweredOff = !found.empty() && !powered;
        }
        Update();
    }

    // Publishes and advertises, or stops, as things stand.
    void BluetoothLink::Update()
    {
        if (m_closing)
        {
            return;
        }
        const bool wanted = m_enabled && m_powered && !m_adapter.empty();
        if (m_republish && m_device.empty())
        {
            m_republish = false;
            if (m_serviceUuid != ServiceUuid())
            {
                StopAdvertising();
                UnregisterApplication();
            }
        }
        if (!wanted)
        {
            StopAdvertising();
            UnregisterApplication();
        }
        else if (m_application == Registration::None && Now() >= m_retryAt)
        {
            RegisterApplication();
        }
        else if (m_application == Registration::Done)
        {
            if (!m_device.empty())
            {
                StopAdvertising();
            }
            else if (m_advertisement == Registration::None && Now() >= m_retryAt)
            {
                Advertise();
            }
        }
        std::lock_guard guard(m_statusLock);
        m_status.listening = m_advertisement == Registration::Done;
    }

    void BluetoothLink::RegisterApplication()
    {
        m_serviceUuid = ServiceUuid();
        m_application = Registration::Pending;
        g_dbus_connection_call(m_bus, kBluez, m_adapter.c_str(), kGattManager, "RegisterApplication",
            g_variant_new("(oa{sv})", kApplicationPath, nullptr), nullptr, G_DBUS_CALL_FLAGS_NONE, 10000, nullptr,
            [](GObject* source, GAsyncResult* result, void* data)
            {
                auto& self = *static_cast<BluetoothLink*>(data);
                g_autoptr(GError) error = nullptr;
                g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
                if (self.m_application != Registration::Pending)
                {
                    return; // the adapter went meanwhile
                }
                self.m_application = reply ? Registration::Done : Registration::None;
                self.SetProblem(reply ? std::string() : "Bluetooth: " + Text(error));
                self.m_retryAt = reply ? 0 : Now() + kRetryMs;
                self.Update();
            }, this);
    }

    void BluetoothLink::UnregisterApplication()
    {
        if (m_application != Registration::None && !m_adapter.empty())
        {
            g_dbus_connection_call(m_bus, kBluez, m_adapter.c_str(), kGattManager, "UnregisterApplication",
                g_variant_new("(o)", kApplicationPath), nullptr, G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr, nullptr);
        }
        m_application = Registration::None;
        m_notifying = false;
        m_waiting.clear();
    }

    void BluetoothLink::Advertise()
    {
        m_advertisement = Registration::Pending;
        g_dbus_connection_call(m_bus, kBluez, m_adapter.c_str(), kAdvertisingManager, "RegisterAdvertisement",
            g_variant_new("(oa{sv})", kAdvertisementPath, nullptr), nullptr, G_DBUS_CALL_FLAGS_NONE, 10000, nullptr,
            [](GObject* source, GAsyncResult* result, void* data)
            {
                auto& self = *static_cast<BluetoothLink*>(data);
                g_autoptr(GError) error = nullptr;
                g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
                if (self.m_advertisement != Registration::Pending)
                {
                    return;
                }
                self.m_advertisement = reply ? Registration::Done : Registration::None;
                self.SetProblem(reply ? std::string() : "iPhones can't find this PC over Bluetooth: " + Text(error));
                self.m_retryAt = reply ? 0 : Now() + kRetryMs;
                self.Update();
            }, this);
    }

    void BluetoothLink::StopAdvertising()
    {
        if (m_advertisement != Registration::None && !m_adapter.empty())
        {
            g_dbus_connection_call(m_bus, kBluez, m_adapter.c_str(), kAdvertisingManager, "UnregisterAdvertisement",
                g_variant_new("(o)", kAdvertisementPath), nullptr, G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr, nullptr);
        }
        m_advertisement = Registration::None;
    }

    void BluetoothLink::Tick()
    {
        if (!m_waiting.empty() && Now() - m_waitingSince > kSubscribeMs)
        {
            m_waiting.clear();
        }
        if (!m_device.empty())
        {
            bool muted = false;
            {
                std::lock_guard guard(m_statusLock);
                muted = m_status.muted;
                m_status.msSinceAudio = m_lastAudio ? Now() - m_lastAudio : UINT64_MAX;
            }
            if (muted)
            {
                m_connectedAt = Now(); // silence is expected
            }
            if (!m_arbiter.Owns(Source::Bluetooth))
            {
                // Newest connection wins: Wi-Fi or USB took over.
                Drop(protocol::SwitchedTo(m_arbiter.Owner()), true);
            }
            else if (Now() - std::max(m_lastAudio, m_connectedAt) > kAudioTimeoutMs)
            {
                const std::string device = m_device;
                Drop("The Bluetooth connection was lost.", false, Ending::Lost);
                HangUp(device);
            }
        }
        if (m_retryAt != 0 && Now() >= m_retryAt)
        {
            m_retryAt = 0;
            Update();
        }
    }

    // ---------------------------------------------------------------- the connected iPhone

    void BluetoothLink::OnDeviceGone(std::string const& device)
    {
        if (!device.empty() && device == m_device)
        {
            Drop("The Bluetooth connection was lost.", false, Ending::Lost);
        }
        std::lock_guard guard(m_statusLock);
        m_status.connecting = false;
    }

    void BluetoothLink::OnNotifying(bool on)
    {
        m_notifying = on;
        {
            // An iPhone that subscribed but hasn't said hello yet is on its way in.
            std::lock_guard guard(m_statusLock);
            m_status.connecting = on && !m_status.connected;
        }
        if (on)
        {
            for (std::string const& text : std::exchange(m_waiting, {}))
            {
                SendNow(text);
            }
        }
        else if (!m_device.empty())
        {
            Drop("The Bluetooth connection was lost.", false, Ending::Lost);
        }
    }

    void BluetoothLink::OnControl(std::string const& device, std::string const& text)
    {
        const protocol::Message message = protocol::ParseMessage(text);
        if (message.type == protocol::Message::Type::Hello)
        {
            OnHello(device, message);
            return;
        }
        if (device != m_device)
        {
            return; // not the iPhone we're listening to
        }
        if (message.type == protocol::Message::Type::State)
        {
            std::lock_guard guard(m_statusLock);
            m_status.deviceName = message.name;
            m_status.muted = message.muted;
        }
        else if (message.type == protocol::Message::Type::Bye)
        {
            Drop("The iPhone disconnected.", false);
        }
    }

    void BluetoothLink::OnHello(std::string const& device, protocol::Message const& hello)
    {
        if (!m_enabled || m_closing)
        {
            return;
        }
        const bool another = !m_device.empty() && m_device != device;
        if (!pairing::Accepts(hello.code))
        {
            if (another)
            {
                HangUp(device); // the answer would reach the iPhone in use too
            }
            else
            {
                Notify(protocol::PairingError(m_pcName, !hello.code.empty()));
            }
            std::lock_guard guard(m_statusLock);
            m_status.connecting = false;
            m_status.lastDisconnect = protocol::TurnedAway(hello.name, !hello.code.empty());
            return;
        }
        if (another)
        {
            HangUp(m_device); // the newest iPhone wins
        }

        m_device = device;
        m_connectedAt = Now();
        m_lastAudio = 0;
        {
            std::lock_guard guard(m_statusLock);
            m_status.connected = true;
            m_status.connecting = false;
            m_status.deviceName = hello.name;
            m_status.muted = hello.muted;
            m_status.packets = 0;
            m_status.sampleRate = 0;
            m_status.codec.clear();
            m_status.problem.clear();
            m_status.lastDisconnect.clear();
        }
        // Newest connection wins: a Wi-Fi or USB session (if any) hangs up when it sees this.
        m_arbiter.Force(Source::Bluetooth);
        m_haveSequence = false;
        m_upsampler.SetFactor(0);
        if (m_opus)
        {
            opus_decoder_destroy(m_opus);
        }
        int error = 0;
        m_opus = opus_decoder_create(kSampleRate, 1, &error);
        m_jitter.Reset();
        Notify(protocol::WelcomeBluetooth(m_pcName));
        Update(); // no more advertising
    }

    // Reaches the iPhone once it has subscribed, which can be a moment after its hello.
    void BluetoothLink::Notify(std::string const& text)
    {
        if (m_notifying)
        {
            SendNow(text);
            return;
        }
        if (m_waiting.empty())
        {
            m_waitingSince = Now();
        }
        m_waiting.push_back(text);
    }

    void BluetoothLink::SendNow(std::string const& text)
    {
        GVariantBuilder changed;
        g_variant_builder_init(&changed, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&changed, "{sv}", "Value",
            g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, text.data(), text.size(), 1));
        g_dbus_connection_emit_signal(m_bus, nullptr, kControlPath, kProperties, "PropertiesChanged",
            g_variant_new("(sa{sv}as)", kCharacteristicInterface, &changed, nullptr), nullptr);
    }

    // `sendBye`: the iPhone hangs up when it gets it, and doesn't try to come back.
    void BluetoothLink::Drop(std::string const& reason, bool sendBye, Ending ending)
    {
        if (m_device.empty())
        {
            return;
        }
        if (sendBye)
        {
            Notify(protocol::kBye);
        }
        m_device.clear();
        m_lastAudio = 0;
        if (m_arbiter.Owns(Source::Bluetooth))
        {
            m_arbiter.Release(Source::Bluetooth);
            m_jitter.Reset();
        }
        {
            std::lock_guard guard(m_statusLock);
            m_status.connected = false;
            m_status.muted = false;
            m_status.sampleRate = 0;
            m_status.msSinceAudio = UINT64_MAX;
            m_status.lastDisconnect = reason;
            m_status.losses += ending == Ending::Lost;
        }
        Update(); // advertise again
    }

    void BluetoothLink::HangUp(std::string const& device)
    {
        if (!device.empty())
        {
            g_dbus_connection_call(m_bus, kBluez, device.c_str(), kDevice, "Disconnect", nullptr, nullptr,
                G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr, nullptr);
        }
    }

    // ---------------------------------------------------------------- audio

    void BluetoothLink::OnAudio(std::string const& device, const uint8_t* p, size_t length)
    {
        if (device != m_device || m_device.empty() || length < 3 || !m_arbiter.Owns(Source::Bluetooth))
        {
            return;
        }
        const uint8_t format = p[0];
        const uint16_t sequence16 = static_cast<uint16_t>(p[1] | (p[2] << 8));

        // Unwrap the 16-bit sequence number into the jitter buffer's 32-bit space.
        uint32_t sequence32 = sequence16;
        int gap = 0;
        if (!m_haveSequence)
        {
            m_haveSequence = true;
            m_sequence32 = sequence16;
            m_lastSequence16 = sequence16;
        }
        else
        {
            const int16_t delta = static_cast<int16_t>(sequence16 - m_lastSequence16);
            if (delta <= 0 && format == kFormatOpus)
            {
                return; // late or repeated: already concealed, and Opus must decode in order
            }
            sequence32 = m_sequence32 + static_cast<uint32_t>(static_cast<int32_t>(delta));
            if (delta > 0)
            {
                gap = delta - 1;
                m_sequence32 = sequence32;
                m_lastSequence16 = sequence16;
            }
        }

        const auto push = [this](uint32_t sequence, float const* samples, bool measureTiming)
        {
            int16_t pcm[kFrameSamples];
            float peak = 0.f;
            for (uint32_t i = 0; i < kFrameSamples; ++i)
            {
                const float v = std::clamp(samples[i], -1.f, 1.f);
                peak = std::max(peak, std::fabs(v));
                pcm[i] = static_cast<int16_t>(std::lrint(v * 32767.f));
            }
            m_jitter.Push(sequence, pcm, measureTiming);
            return peak;
        };

        float frame[kFrameSamples];
        uint32_t sampleRate = kSampleRate;
        if (format == kFormatOpus)
        {
            if (!m_opus)
            {
                return;
            }
            // A few packets went missing: let Opus conceal them (keeps its state in step).
            for (int i = gap <= kMaxConcealFrames ? gap : 0; i > 0; --i)
            {
                if (opus_decode_float(m_opus, nullptr, 0, frame, kFrameSamples, 0) == static_cast<int>(kFrameSamples))
                {
                    push(sequence32 - static_cast<uint32_t>(i), frame, false);
                }
            }
            if (opus_decode_float(m_opus, p + 3, static_cast<opus_int32>(length - 3), frame, kFrameSamples, 0) !=
                static_cast<int>(kFrameSamples))
            {
                return; // corrupt packet or unexpected frame size: the jitter buffer conceals it
            }
        }
        else if (format == kFormat24k || format == kFormat16k)
        {
            // Fallback: IMA-ADPCM at 24/16 kHz, upsampled to 48 kHz.
            const int factor = format == kFormat24k ? 2 : 3;
            const uint32_t samples = kFrameSamples / static_cast<uint32_t>(factor);
            if (length != kAdpcmHeaderBytes + samples / 2)
            {
                return;
            }
            adpcm::Decoder decoder;
            decoder.predictor = static_cast<int16_t>(p[3] | (p[4] << 8));
            decoder.index = std::min<int32_t>(p[5], 88);
            float decoded[kFrameSamples / 2];
            for (uint32_t i = 0; i < samples / 2; ++i)
            {
                const uint8_t byte = p[kAdpcmHeaderBytes + i];
                decoded[2 * i] = static_cast<float>(decoder.Decode(byte & 0x0F)) / 32768.f;
                decoded[2 * i + 1] = static_cast<float>(decoder.Decode(static_cast<uint8_t>(byte >> 4))) / 32768.f;
            }
            m_upsampler.SetFactor(factor);
            m_upsampler.Process(decoded, samples, frame);
            sampleRate = kSampleRate / static_cast<uint32_t>(factor);
        }
        else
        {
            return;
        }

        protocol::RaisePeak(m_peak, push(sequence32, frame, true));
        m_lastAudio = Now();
        std::lock_guard guard(m_statusLock);
        ++m_status.packets;
        m_status.sampleRate = sampleRate;
        m_status.codec = format == kFormatOpus ? "Opus" : "ADPCM";
    }
}
