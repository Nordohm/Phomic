#include "LossAlert.h"
#include "Pairing.h"
#include "System.h"
#include "Tray.h"
#include "Window.h"

#include <glib-unix.h>
#include <json-glib/json-glib.h>

namespace phomic
{
    namespace
    {
        constexpr char kStatusPath[] = "/io/github/nordohm/Phomic/status";
        constexpr char kStatusInterface[] = "io.github.nordohm.Phomic.Status";
        constexpr char kStatusXml[] = R"(<node><interface name="io.github.nordohm.Phomic.Status">
<method name="Get"><arg type="s" direction="out"/></method></interface></node>)";

        constexpr guint kOpenTickMs = 50, kClosedTickMs = 250;
        constexpr char kLostNotification[] = "lost";
        constexpr uint64_t kFirstUpdateCheckMs = 15000, kUpdateCheckMs = 12 * 3600 * 1000;

        class App
        {
        public:
            int Run(int argc, char** argv)
            {
                m_app = adw_application_new(kAppId, G_APPLICATION_HANDLES_COMMAND_LINE);
                const GOptionEntry options[] = {
                    { "tray", 0, 0, G_OPTION_ARG_NONE, nullptr, "Start without opening the window", nullptr },
                    { "quit", 0, 0, G_OPTION_ARG_NONE, nullptr, "Close the running Phomic", nullptr },
                    { "status", 0, 0, G_OPTION_ARG_NONE, nullptr, "Print what the running Phomic is doing, as JSON", nullptr },
                    { "version", 0, 0, G_OPTION_ARG_NONE, nullptr, "Print the version", nullptr },
                    {} };
                g_application_add_main_option_entries(G_APPLICATION(m_app), options);
                g_signal_connect(m_app, "handle-local-options", G_CALLBACK(&OnLocalOptions), nullptr);
                g_signal_connect(m_app, "command-line", G_CALLBACK(&OnCommandLine), this);
                const int result = g_application_run(G_APPLICATION(m_app), argc, argv);
                Stop();
                g_object_unref(m_app);
                return result;
            }

        private:
            // In the process just started, before it finds out whether Phomic already runs.
            static int OnLocalOptions(GApplication*, GVariantDict* options, gpointer)
            {
                if (g_variant_dict_contains(options, "version"))
                {
                    g_print("Phomic %s\n", PHOMIC_VERSION);
                    return 0;
                }
                if (g_variant_dict_contains(options, "status"))
                {
                    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
                    g_autoptr(GVariant) reply = bus ? g_dbus_connection_call_sync(bus, kAppId, kStatusPath, kStatusInterface, "Get",
                        nullptr, G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr, nullptr) : nullptr;
                    if (!reply)
                    {
                        g_printerr("Phomic isn't running.\n");
                        return 1;
                    }
                    const char* json = nullptr;
                    g_variant_get(reply, "(&s)", &json);
                    g_print("%s\n", json);
                    return 0;
                }
                return -1;
            }

            // In the Phomic that runs, for its own command line and every later one's.
            static int OnCommandLine(GApplication*, GApplicationCommandLine* line, gpointer data)
            {
                auto& self = *static_cast<App*>(data);
                GVariantDict* options = g_application_command_line_get_options_dict(line);
                if (g_variant_dict_contains(options, "quit"))
                {
                    self.Quit();
                    return 0;
                }
                self.Start();
                if (!g_variant_dict_contains(options, "tray"))
                {
                    self.Open();
                }
                return 0;
            }

            void Start()
            {
                if (m_engine)
                {
                    return;
                }
                // Runs with no window open, until Quit.
                g_application_hold(G_APPLICATION(m_app));

                // A microphone is there when it's wanted: Phomic starts at login by default. Only set
                // on its first start for this user (no PC id yet; the engine makes one): later, no
                // entry means they turned it off.
                if (config::GetString(pairing::kPcIdSetting).empty())
                {
                    startup::SetEnabled(true);
                }

                g_autoptr(GtkCssProvider) css = gtk_css_provider_new();
                gtk_css_provider_load_from_resource(css, "/io/github/nordohm/Phomic/style.css");
                gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                                           GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

                pairing::PcId();
                m_engine = std::make_unique<Engine>();
                GDBusConnection* bus = g_application_get_dbus_connection(G_APPLICATION(m_app));
                if (bus)
                {
                    m_tray = std::make_unique<Tray>(bus, [this] { Open(); }, [this] { Quit(); });
                    g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml(kStatusXml, nullptr);
                    static const GDBusInterfaceVTable table{ &OnStatusCall, nullptr, nullptr, {} };
                    g_dbus_connection_register_object(bus, kStatusPath, info->interfaces[0], &table, this, nullptr, nullptr);
                }
                AddActions();
                for (const int signal : { SIGINT, SIGTERM, SIGHUP })
                {
                    g_unix_signal_add(signal, [](gpointer self) -> gboolean
                        { static_cast<App*>(self)->Quit(); return G_SOURCE_CONTINUE; }, this);
                }
                m_nextUpdateCheck = Now() + (g_getenv("PHOMIC_UPDATE_FILE") ? 0 : kFirstUpdateCheckMs);
                Tick();
                Schedule();
            }

            // Also from a script or a keyboard shortcut: gapplication action io.github.nordohm.Phomic disconnect
            void AddActions()
            {
                const GActionEntry actions[] = {
                    { "open", [](GSimpleAction*, GVariant*, gpointer self) { static_cast<App*>(self)->Open(); },
                      nullptr, nullptr, nullptr, {} },
                    { "disconnect", [](GSimpleAction*, GVariant*, gpointer self) { static_cast<App*>(self)->m_engine->Disconnect(); },
                      nullptr, nullptr, nullptr, {} },
                    { "switch", [](GSimpleAction*, GVariant* to, gpointer self)
                      {
                          for (const Source source : { Source::WiFi, Source::Bluetooth, Source::Usb })
                          {
                              if (g_str_equal(g_variant_get_string(to, nullptr), TransportName(source)))
                              {
                                  static_cast<App*>(self)->m_engine->RequestSwitch(source);
                              }
                          }
                      }, "s", nullptr, nullptr, {} },
                };
                g_action_map_add_action_entries(G_ACTION_MAP(m_app), actions, G_N_ELEMENTS(actions), this);
            }

            void Stop()
            {
                g_clear_handle_id(&m_timer, g_source_remove);
                m_tray.reset();
                m_window.reset();
                m_engine.reset();
            }

            void Open()
            {
                if (!m_window)
                {
                    m_window = std::make_unique<Window>(m_app, *m_engine, [this] { OnClosed(); });
                    if (!m_updateVersion.empty())
                    {
                        m_window->OfferUpdate(m_updateVersion, m_updatePage);
                    }
                    Tick();
                    Schedule();
                }
                m_window->Present();
            }

            void OnClosed()
            {
                if (config::GetInt(config::kCloseToTray, 1) == 0)
                {
                    Quit();
                    return;
                }
                // Gone, not hidden: a hidden window went on using CPU. Not from inside its own
                // close button, though.
                g_idle_add_once([](gpointer self)
                {
                    static_cast<App*>(self)->m_window.reset();
                    static_cast<App*>(self)->Schedule();
                }, this);
            }

            void Quit()
            {
                g_application_withdraw_notification(G_APPLICATION(m_app), kLostNotification);
                g_application_quit(G_APPLICATION(m_app));
            }

            // Often enough for a smooth level while the window is open, seldom while it isn't.
            void Schedule()
            {
                g_clear_handle_id(&m_timer, g_source_remove);
                m_timer = g_timeout_add(m_window ? kOpenTickMs : kClosedTickMs, [](gpointer self) -> gboolean
                    { static_cast<App*>(self)->Tick(); return G_SOURCE_CONTINUE; }, this);
            }

            void Tick()
            {
                auto const& s = m_engine->Tick();
                if (m_window)
                {
                    m_window->Tick(m_tray && m_tray->IsShown());
                }
                if (m_tray)
                {
                    m_tray->SetIcon(!s.live ? Tray::Icon::Off : s.muted ? Tray::Icon::Muted : Tray::Icon::Live);
                    m_tray->SetTooltip("Phomic · " + Window::Status(*m_engine).first);
                }
                switch (m_lossAlert.Tick(s.losses, s.live, Now()))
                {
                case LossAlert::Step::Say: SayLost(s.lastPhone); break;
                case LossAlert::Step::TakeBack:
                    g_application_withdraw_notification(G_APPLICATION(m_app), kLostNotification);
                    break;
                default: break;
                }
                if (Now() >= m_nextUpdateCheck)
                {
                    m_nextUpdateCheck = Now() + kUpdateCheckMs; // Phomic can sit in the tray for weeks
                    updates::Check([this](std::string version, std::string page)
                    {
                        m_updateVersion = version;
                        m_updatePage = page;
                        if (m_window)
                        {
                            m_window->OfferUpdate(version, page);
                        }
                    });
                }
            }

            void SayLost(std::string const& phone)
            {
                if (m_window && m_window->IsActive())
                {
                    return; // it says so itself
                }
                g_autoptr(GNotification) notification = g_notification_new(std::format("Lost connection to {}", phone).c_str());
                g_notification_set_body(notification, "The microphone is silent until it reconnects.");
                g_notification_set_priority(notification, G_NOTIFICATION_PRIORITY_HIGH);
                g_notification_set_default_action(notification, "app.open");
                g_application_send_notification(G_APPLICATION(m_app), kLostNotification, notification);
            }

            // For the tests and for finding faults: what the window says, without the pairing code.
            std::string StatusJson()
            {
                auto const& s = m_engine->Tick();
                const auto stats = m_engine->BufferStats();
                const auto [title, detail] = Window::Status(*m_engine);
                g_autoptr(JsonBuilder) json = json_builder_new();
                const auto text = [&](char const* name, std::string const& value)
                {
                    json_builder_set_member_name(json, name);
                    json_builder_add_string_value(json, value.c_str());
                };
                const auto number = [&](char const* name, double value)
                {
                    json_builder_set_member_name(json, name);
                    json_builder_add_double_value(json, value);
                };
                json_builder_begin_object(json);
                text("title", title);
                text("detail", detail);
                text("wifi", Window::WiFiText(*m_engine));
                text("bluetooth", Window::BluetoothText(*m_engine));
                text("usb", Window::UsbText(*m_engine));
                text("microphone", !s.microphoneError.empty() ? s.microphoneError : m_engine->Mic().InUse() ? "in use" : "ready");
                text("window", m_window ? "open" : "closed");
                text("update", m_updateVersion);
                number("gainDb", m_engine->AutoGainOn() ? static_cast<double>(m_engine->Chain().AutoGainDb()) : m_engine->ManualGainDb());
                number("bufferMs", stats.depthMs);
                number("received", static_cast<double>(stats.received));
                number("concealed", static_cast<double>(stats.concealed));
                number("late", static_cast<double>(stats.late));
                number("underruns", static_cast<double>(stats.underruns));
                number("skips", static_cast<double>(stats.skips));
                json_builder_end_object(json);
                g_autoptr(JsonNode) root = json_builder_get_root(json);
                g_autofree char* out = json_to_string(root, TRUE);
                return out;
            }

            static void OnStatusCall(GDBusConnection*, const char*, const char*, const char*, const char*, GVariant*,
                GDBusMethodInvocation* call, gpointer self)
            {
                auto* app = static_cast<App*>(self);
                g_dbus_method_invocation_return_value(call,
                    g_variant_new("(s)", app->m_engine ? app->StatusJson().c_str() : "{}"));
            }

            AdwApplication* m_app = nullptr;
            std::unique_ptr<Engine> m_engine;
            std::unique_ptr<Window> m_window;
            std::unique_ptr<Tray> m_tray;
            LossAlert m_lossAlert;
            guint m_timer = 0;
            uint64_t m_nextUpdateCheck = 0;
            std::string m_updateVersion; // a newer release, for windows opened later
            std::string m_updatePage;
        };
    }
}

int main(int argc, char** argv)
{
    return phomic::App().Run(argc, argv);
}
