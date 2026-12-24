#include "Tray.h"

namespace phomic
{
    namespace
    {
        constexpr char kWatcher[] = "org.kde.StatusNotifierWatcher";
        constexpr char kItemPath[] = "/StatusNotifierItem";
        constexpr char kMenuPath[] = "/StatusNotifierItem/Menu";
        constexpr int kOpen = 1, kQuit = 2;

        constexpr char kXml[] = R"xml(<node>
<interface name="org.kde.StatusNotifierItem">
 <property name="Category" type="s" access="read"/><property name="Id" type="s" access="read"/>
 <property name="Title" type="s" access="read"/><property name="Status" type="s" access="read"/>
 <property name="IconName" type="s" access="read"/><property name="IconThemePath" type="s" access="read"/>
 <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
 <property name="ItemIsMenu" type="b" access="read"/><property name="Menu" type="o" access="read"/>
 <method name="Activate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
 <method name="SecondaryActivate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
 <method name="ContextMenu"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
 <method name="Scroll"><arg type="i" direction="in"/><arg type="s" direction="in"/></method>
 <signal name="NewIcon"/><signal name="NewToolTip"/><signal name="NewTitle"/>
</interface>
<interface name="com.canonical.dbusmenu">
 <property name="Version" type="u" access="read"/><property name="Status" type="s" access="read"/>
 <property name="TextDirection" type="s" access="read"/><property name="IconThemePath" type="as" access="read"/>
 <method name="GetLayout"><arg type="i" direction="in"/><arg type="i" direction="in"/><arg type="as" direction="in"/>
  <arg type="u" direction="out"/><arg type="(ia{sv}av)" direction="out"/></method>
 <method name="GetGroupProperties"><arg type="ai" direction="in"/><arg type="as" direction="in"/>
  <arg type="a(ia{sv})" direction="out"/></method>
 <method name="GetProperty"><arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method>
 <method name="Event"><arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="in"/>
  <arg type="u" direction="in"/></method>
 <method name="EventGroup"><arg type="a(isvu)" direction="in"/><arg type="ai" direction="out"/></method>
 <method name="AboutToShow"><arg type="i" direction="in"/><arg type="b" direction="out"/></method>
 <method name="AboutToShowGroup"><arg type="ai" direction="in"/><arg type="ai" direction="out"/><arg type="ai" direction="out"/></method>
</interface>
</node>)xml";

        // The properties of a menu row (0 is the menu itself).
        GVariant* RowProperties(int id)
        {
            GVariantBuilder builder;
            g_variant_builder_init(&builder, G_VARIANT_TYPE("a{sv}"));
            if (id == 0)
            {
                g_variant_builder_add(&builder, "{sv}", "children-display", g_variant_new_string("submenu"));
            }
            else
            {
                g_variant_builder_add(&builder, "{sv}", "label", g_variant_new_string(id == kOpen ? "Open" : "Quit"));
            }
            return g_variant_builder_end(&builder);
        }

        GVariant* Layout()
        {
            GVariantBuilder children;
            g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
            for (const int id : { kOpen, kQuit })
            {
                g_variant_builder_add(&children, "v", g_variant_new("(i@a{sv}av)", id, RowProperties(id), nullptr));
            }
            return g_variant_new("(i@a{sv}av)", 0, RowProperties(0), &children);
        }
    }

    Tray::Tray(GDBusConnection* bus, std::function<void()> open, std::function<void()> quit)
        : m_bus(G_DBUS_CONNECTION(g_object_ref(bus))), m_open(std::move(open)), m_quit(std::move(quit)),
          m_info(g_dbus_node_info_new_for_xml(kXml, nullptr))
    {
        static const GDBusInterfaceVTable table{ &OnCall, &OnGetProperty, nullptr, {} };
        m_item = g_dbus_connection_register_object(m_bus, kItemPath, m_info->interfaces[0], &table, this, nullptr, nullptr);
        m_menu = g_dbus_connection_register_object(m_bus, kMenuPath, m_info->interfaces[1], &table, this, nullptr, nullptr);
        // The tray can come later than Phomic (at login), or restart.
        m_watch = g_bus_watch_name_on_connection(m_bus, kWatcher, G_BUS_NAME_WATCHER_FLAGS_NONE,
            [](GDBusConnection*, const char*, const char*, void* self) { static_cast<Tray*>(self)->Register(); },
            [](GDBusConnection*, const char*, void* self) { static_cast<Tray*>(self)->m_shown = false; }, this, nullptr);
    }

    Tray::~Tray()
    {
        g_bus_unwatch_name(m_watch);
        g_dbus_connection_unregister_object(m_bus, m_item);
        g_dbus_connection_unregister_object(m_bus, m_menu);
        g_dbus_node_info_unref(m_info);
        g_object_unref(m_bus);
    }

    void Tray::Register()
    {
        g_dbus_connection_call(m_bus, kWatcher, "/StatusNotifierWatcher", kWatcher, "RegisterStatusNotifierItem",
            g_variant_new("(s)", g_dbus_connection_get_unique_name(m_bus)), nullptr, G_DBUS_CALL_FLAGS_NONE, 5000, nullptr,
            [](GObject* source, GAsyncResult* result, void* self)
            {
                g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, nullptr);
                static_cast<Tray*>(self)->m_shown = reply != nullptr;
            }, this);
    }

    void Tray::SetTooltip(std::string const& text)
    {
        if (text != m_tooltip)
        {
            m_tooltip = text;
            Changed("NewToolTip");
            Changed("NewTitle");
        }
    }

    void Tray::SetIcon(Icon icon)
    {
        if (icon != m_icon)
        {
            m_icon = icon;
            Changed("NewIcon");
        }
    }

    // The tray asks for the property again.
    void Tray::Changed(char const* signal)
    {
        g_dbus_connection_emit_signal(m_bus, nullptr, kItemPath, "org.kde.StatusNotifierItem", signal, nullptr, nullptr);
    }

    GVariant* Tray::OnGetProperty(GDBusConnection*, const char*, const char*, const char* interface, const char* name,
        GError** error, void* data)
    {
        const auto& self = *static_cast<Tray*>(data);
        const std::string_view property = name;
        if (std::string_view(interface) == "com.canonical.dbusmenu")
        {
            return property == "Version" ? g_variant_new_uint32(3)
                 : property == "Status" ? g_variant_new_string("normal")
                 : property == "TextDirection" ? g_variant_new_string("ltr")
                                               : g_variant_new("as", nullptr);
        }
        if (property == "Category") return g_variant_new_string("Hardware");
        if (property == "Id") return g_variant_new_string("phomic");
        if (property == "Title") return g_variant_new_string(self.m_tooltip.c_str());
        if (property == "Status") return g_variant_new_string("Active");
        if (property == "IconName")
        {
            return g_variant_new_string(self.m_icon == Icon::Live ? "io.github.nordohm.Phomic-symbolic"
                                      : self.m_icon == Icon::Muted ? "io.github.nordohm.Phomic-muted-symbolic"
                                                                   : "io.github.nordohm.Phomic-off-symbolic");
        }
        if (property == "IconThemePath")
        {
            // Run from the build folder, the icons aren't installed yet.
            const char* path = g_getenv("PHOMIC_ICON_PATH");
            return g_variant_new_string(path ? path : "");
        }
        if (property == "ToolTip") return g_variant_new("(sa(iiay)ss)", "", nullptr, self.m_tooltip.c_str(), "");
        if (property == "ItemIsMenu") return g_variant_new_boolean(FALSE);
        if (property == "Menu") return g_variant_new_object_path(kMenuPath);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "No such property");
        return nullptr;
    }

    void Tray::OnCall(GDBusConnection*, const char*, const char*, const char*, const char* method, GVariant* args,
        GDBusMethodInvocation* call, void* data)
    {
        // Copies: Quit can take the tray away while it runs.
        const auto& self = *static_cast<Tray*>(data);
        const auto open = self.m_open;
        const auto quit = self.m_quit;
        const std::string_view name = method;
        const auto clicked = [&](int id)
        {
            if (id == kOpen)
            {
                open();
            }
            else if (id == kQuit)
            {
                quit();
            }
        };

        if (name == "GetLayout")
        {
            g_dbus_method_invocation_return_value(call, g_variant_new("(u@(ia{sv}av))", 1u, Layout()));
        }
        else if (name == "GetGroupProperties")
        {
            GVariantBuilder rows;
            g_variant_builder_init(&rows, G_VARIANT_TYPE("a(ia{sv})"));
            for (const int id : { 0, kOpen, kQuit })
            {
                g_variant_builder_add(&rows, "(i@a{sv})", id, RowProperties(id));
            }
            g_dbus_method_invocation_return_value(call, g_variant_new("(a(ia{sv}))", &rows));
        }
        else if (name == "GetProperty")
        {
            int id = 0;
            const char* property = nullptr;
            g_variant_get(args, "(i&s)", &id, &property);
            g_autoptr(GVariant) properties = g_variant_ref_sink(RowProperties(id));
            g_autoptr(GVariant) value = g_variant_lookup_value(properties, property, nullptr);
            g_dbus_method_invocation_return_value(call, g_variant_new("(v)", value ? value : g_variant_new_string("")));
        }
        else if (name == "AboutToShow")
        {
            g_dbus_method_invocation_return_value(call, g_variant_new("(b)", FALSE));
        }
        else if (name == "AboutToShowGroup")
        {
            g_dbus_method_invocation_return_value(call, g_variant_new("(aiai)", nullptr, nullptr));
        }
        else if (name == "Event")
        {
            int id = 0;
            const char* event = nullptr;
            g_variant_get(args, "(i&svu)", &id, &event, nullptr, nullptr);
            const bool click = std::string_view(event) == "clicked";
            g_dbus_method_invocation_return_value(call, nullptr);
            if (click)
            {
                clicked(id);
            }
        }
        else if (name == "EventGroup")
        {
            int chosen = 0;
            g_autoptr(GVariant) events = g_variant_get_child_value(args, 0);
            GVariantIter iter;
            g_variant_iter_init(&iter, events);
            int id = 0;
            const char* event = nullptr;
            while (g_variant_iter_next(&iter, "(i&svu)", &id, &event, nullptr, nullptr))
            {
                chosen = std::string_view(event) == "clicked" ? id : chosen;
            }
            g_dbus_method_invocation_return_value(call, g_variant_new("(ai)", nullptr));
            clicked(chosen);
        }
        else
        {
            g_dbus_method_invocation_return_value(call, nullptr);
            if (name == "Activate" || name == "SecondaryActivate")
            {
                open();
            }
        }
    }
}
