#include "Window.h"
#include "Pairing.h"
#include "System.h"

namespace phomic
{
    namespace
    {
        constexpr int kTicksPerSecond = 20;

        // Connects a signal to a C++ callable that lives as long as the widget.
        template <typename... Args, typename F>
        void On(gpointer object, char const* signal, F&& handler)
        {
            using Function = std::function<void(Args...)>;
            g_signal_connect_data(object, signal,
                G_CALLBACK(+[](Args... args, gpointer data) { (*static_cast<Function*>(data))(args...); }),
                new Function(std::forward<F>(handler)),
                [](gpointer data, GClosure*) { delete static_cast<Function*>(data); }, G_CONNECT_DEFAULT);
        }

        void SetText(GtkWidget* label, std::string const& text)
        {
            if (text != gtk_label_get_text(GTK_LABEL(label)))
            {
                gtk_label_set_text(GTK_LABEL(label), text.c_str());
            }
        }

        void SetSubtitle(GtkWidget* row, std::string const& text)
        {
            const char* old = adw_action_row_get_subtitle(ADW_ACTION_ROW(row));
            if (!old || text != old)
            {
                adw_action_row_set_subtitle(ADW_ACTION_ROW(row), text.c_str());
            }
        }

        void SetTitle(GtkWidget* row, std::string const& text)
        {
            if (text != adw_preferences_row_get_title(ADW_PREFERENCES_ROW(row)))
            {
                adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), text.c_str());
            }
        }

        void SetClass(GtkWidget* widget, char const* name, bool on)
        {
            if (on)
            {
                gtk_widget_add_css_class(widget, name);
            }
            else
            {
                gtk_widget_remove_css_class(widget, name);
            }
        }

        // What a screen reader says for a control whose own text is short, or only a picture.
        void SetName(GtkWidget* widget, char const* name)
        {
            gtk_accessible_update_property(GTK_ACCESSIBLE(widget), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
        }

        GtkWidget* Button(char const* text)
        {
            GtkWidget* button = gtk_button_new_with_label(text);
            gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
            return button;
        }

        // A row whose text comes from outside (an iPhone's name) or may hold "&": no markup.
        GtkWidget* Row(char const* title)
        {
            GtkWidget* row = adw_action_row_new();
            adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
            return row;
        }

        GtkWidget* Group(char const* title)
        {
            GtkWidget* group = adw_preferences_group_new();
            if (title)
            {
                adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), title);
            }
            return group;
        }

        void Add(GtkWidget* group, GtkWidget* row)
        {
            adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
        }

        void OpenUri(GtkWidget* window, std::string const& uri)
        {
            g_autoptr(GtkUriLauncher) launcher = gtk_uri_launcher_new(uri.c_str());
            gtk_uri_launcher_launch(launcher, GTK_WINDOW(window), nullptr, nullptr, nullptr);
        }

        // A message over the cards, with a button and a way to close it.
        GtkWidget* Notice(GtkWidget*& text, GtkWidget* action, std::function<void()> closed)
        {
            GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
            gtk_widget_add_css_class(box, "card");
            gtk_widget_add_css_class(box, "notice");
            text = gtk_label_new("");
            gtk_label_set_wrap(GTK_LABEL(text), TRUE);
            gtk_label_set_xalign(GTK_LABEL(text), 0);
            gtk_widget_set_hexpand(text, TRUE);
            gtk_box_append(GTK_BOX(box), text);
            if (action)
            {
                gtk_box_append(GTK_BOX(box), action);
            }
            if (closed)
            {
                GtkWidget* close = gtk_button_new_from_icon_name("window-close-symbolic");
                gtk_widget_add_css_class(close, "flat");
                gtk_widget_add_css_class(close, "circular");
                gtk_widget_set_valign(close, GTK_ALIGN_CENTER);
                SetName(close, "Close");
                On<GtkButton*>(close, "clicked", [box, closed](GtkButton*)
                {
                    gtk_widget_set_visible(box, FALSE);
                    closed();
                });
                gtk_box_append(GTK_BOX(box), close);
            }
            gtk_widget_set_visible(box, FALSE);
            return box;
        }

        GtkWidget* DetailGrid(std::initializer_list<char const*> labels, std::vector<GtkWidget*>& values)
        {
            GtkWidget* grid = gtk_grid_new();
            gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
            gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
            int y = 0;
            for (char const* text : labels)
            {
                GtkWidget* label = gtk_label_new(text);
                gtk_label_set_xalign(GTK_LABEL(label), 0);
                gtk_widget_set_valign(label, GTK_ALIGN_START);
                gtk_widget_set_size_request(label, 104, -1);
                gtk_widget_add_css_class(label, "dim-label");
                GtkWidget* value = gtk_label_new("");
                gtk_label_set_xalign(GTK_LABEL(value), 0);
                gtk_label_set_wrap(GTK_LABEL(value), TRUE);
                gtk_label_set_selectable(GTK_LABEL(value), TRUE);
                gtk_widget_set_hexpand(value, TRUE);
                gtk_widget_set_focusable(value, FALSE);
                gtk_grid_attach(GTK_GRID(grid), label, 0, y, 1, 1);
                gtk_grid_attach(GTK_GRID(grid), value, 1, y++, 1, 1);
                values.push_back(value);
            }
            return grid;
        }

        std::string RoundTrip(double ms)
        {
            return ms >= 0 ? std::format(" · {:.0f} ms round trip", ms) : std::string();
        }
    }

    // ---------------------------------------------------------------- what it says

    std::pair<std::string, std::string> Window::Status(Engine const& engine)
    {
        auto const& s = engine.Current();
        if (s.live)
        {
            if (s.muted)
            {
                return { std::format("{} is muted", s.phone), "Unmute on the iPhone to send audio again." };
            }
            if (s.msSinceAudio > 1500)
            {
                return { std::format("Connected to {}", s.phone),
                    s.wifi.connected ? std::format("No audio is arriving. Make sure the firewall lets port {} (UDP) through.", engine.Port())
                    : s.usb.connected ? std::string("Connected over USB, waiting for audio…")
                                      : std::string("Connected over Bluetooth, waiting for audio…") };
            }
            return { std::format("Streaming from {}", s.phone),
                s.wifi.connected ? "Wi-Fi · " + s.wifi.clientAddress + RoundTrip(s.wifi.rttMs)
                : s.usb.connected ? "USB cable" + RoundTrip(s.usb.rttMs)
                : s.bluetooth.sampleRate ? std::format("Bluetooth · {} kHz", s.bluetooth.sampleRate / 1000) : std::string("Bluetooth") };
        }
        if (s.bluetooth.connecting)
        {
            return { "Connecting over Bluetooth…", "An iPhone is connecting to this PC." };
        }
        if (!s.wifi.listening && !s.bluetooth.listening && !s.usb.enabled)
        {
            return { "Not accepting connections", "Turn on Wi-Fi, Bluetooth or USB." };
        }
        return { "Waiting for your iPhone",
            s.lastDisconnect.empty() ? std::string("Open Phomic on your iPhone to connect.") : s.lastDisconnect };
    }

    std::string Window::WiFiText(Engine const& engine)
    {
        auto const& wifi = engine.Current().wifi;
        if (!engine.WiFiEnabled())
        {
            return "Off";
        }
        if (!wifi.listening)
        {
            return wifi.error.empty() ? std::string("Starting…") : wifi.error;
        }
        if (wifi.connected)
        {
            return std::format("In use · {}{}", wifi.clientName, RoundTrip(wifi.rttMs));
        }
        if (engine.Current().firewallMayBlock)
        {
            return "The firewall is on and may block iPhones from connecting";
        }
        return engine.Announcement().IsAnnounced()
            ? std::format("Ready · the iPhone sees this PC as “{}”", engine.Announcement().Name())
            : std::string("Ready · connect manually with an address under Show details");
    }

    std::string Window::BluetoothText(Engine const& engine)
    {
        auto const& bluetooth = engine.Current().bluetooth;
        return !bluetooth.supported ? std::string("Bluetooth LE isn't available on this PC")
             : !bluetooth.enabled ? std::string("Off")
             : bluetooth.poweredOff ? std::string("Bluetooth is off in this PC's settings")
             : bluetooth.connected ? std::format("In use · {}{}", bluetooth.deviceName,
                   bluetooth.sampleRate ? std::format(" · {} kHz", bluetooth.sampleRate / 1000) : std::string())
             : bluetooth.connecting ? std::string("An iPhone is connecting…")
             : engine.Current().bluetoothDrops ? std::string("Linux disconnects iPhones after a few seconds")
             : !bluetooth.problem.empty() ? bluetooth.problem
             : !bluetooth.listening ? std::string("Starting…")
             : std::format("Ready · iPhones nearby list this PC as “{}”", engine.PcName());
    }

    std::string Window::UsbText(Engine const& engine)
    {
        auto const& usb = engine.Current().usb;
        if (!usb.enabled)
        {
            return "Off";
        }
        if (usb.connected)
        {
            return std::format("In use · {}", usb.deviceName);
        }
        switch (usb.issue)
        {
        case UsbLink::Issue::NotInstalled:
            return "Needs usbmuxd, which lets Linux talk to an iPhone over a cable. Install the package usbmuxd.";
        case UsbLink::Issue::NotTrusted:
            return "Unlock the iPhone and tap Trust. If it doesn't ask, unplug it and plug it back in.";
        case UsbLink::Issue::Unreachable:
            return "The iPhone doesn't answer. Unplug it and plug it back in, unlocked. If that doesn't help, restart the iPhone.";
        default:
            return usb.devices > 0 ? "iPhone plugged in · pick USB in Phomic on it"
                                   : "Ready · plug your iPhone into this PC with a cable";
        }
    }

    // ---------------------------------------------------------------- building it

    Window::Window(AdwApplication* app, Engine& engine, std::function<void()> closed)
        : m_engine(engine), m_closed(std::move(closed))
    {
        m_window = adw_application_window_new(GTK_APPLICATION(app));
        gtk_window_set_title(GTK_WINDOW(m_window), "Phomic");
        gtk_window_set_icon_name(GTK_WINDOW(m_window), kAppId);
        gtk_window_set_default_size(GTK_WINDOW(m_window), 600, 780);
        gtk_widget_set_size_request(m_window, 360, 300);

        GtkWidget* page = adw_preferences_page_new();
        for (GtkWidget* group : { BuildNotices(), BuildStatus(), BuildConnections(), BuildSound(), BuildApp(), BuildFooter() })
        {
            adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(group));
        }
        GtkWidget* view = adw_toolbar_view_new();
        adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
        adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), page);
        adw_application_window_set_content(ADW_APPLICATION_WINDOW(m_window), view);

        g_signal_connect_data(m_window, "close-request", G_CALLBACK(+[](GtkWindow*, gpointer self) -> gboolean
        {
            static_cast<Window*>(self)->m_closed();
            return TRUE;
        }), this, nullptr, G_CONNECT_DEFAULT);

        UpdatePairing();
        UpdateGain();
        UpdateNoiseSuppression();
    }

    Window::~Window()
    {
        gtk_window_destroy(GTK_WINDOW(m_window));
    }

    void Window::Present()
    {
        gtk_window_present(GTK_WINDOW(m_window));
    }

    bool Window::IsActive() const
    {
        return gtk_window_is_active(GTK_WINDOW(m_window));
    }

    GtkWidget* Window::BuildNotices()
    {
        GtkWidget* group = Group(nullptr);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);

        m_errorNotice = Notice(m_errorText, nullptr, nullptr);
        gtk_box_append(GTK_BOX(box), m_errorNotice);

        GtkWidget* download = Button("Download");
        gtk_widget_add_css_class(download, "suggested-action");
        On<GtkButton*>(download, "clicked", [this](GtkButton*) { OpenUri(m_window, m_updatePage); });
        // Closed: not again for this version, only for the next one.
        m_updateNotice = Notice(m_updateText, download, [this] { config::SetString(config::kSkippedUpdate, m_updateVersion); });
        gtk_box_append(GTK_BOX(box), m_updateNotice);

        Add(group, box);
        // An empty group would still take its spacing.
        for (GtkWidget* notice : { m_errorNotice, m_updateNotice })
        {
            On<GObject*, GParamSpec*>(notice, "notify::visible", [this, group](GObject*, GParamSpec*)
            {
                gtk_widget_set_visible(group, gtk_widget_get_visible(m_errorNotice) || gtk_widget_get_visible(m_updateNotice));
            });
        }
        gtk_widget_set_visible(group, FALSE);
        return group;
    }

    GtkWidget* Window::BuildStatus()
    {
        GtkWidget* group = Group(nullptr);
        m_statusRow = Row("Waiting for your iPhone");
        m_statusIcon = gtk_image_new_from_icon_name("phone-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(m_statusIcon), 20);
        gtk_widget_set_valign(m_statusIcon, GTK_ALIGN_CENTER);
        gtk_widget_add_css_class(m_statusIcon, "status-icon");
        adw_action_row_add_prefix(ADW_ACTION_ROW(m_statusRow), m_statusIcon);

        // While connected: Disconnect. Otherwise: where to get the iPhone app.
        m_disconnect = Button("Disconnect");
        gtk_widget_set_visible(m_disconnect, FALSE);
        On<GtkButton*>(m_disconnect, "clicked", [this](GtkButton*) { m_engine.Disconnect(); });
        adw_action_row_add_suffix(ADW_ACTION_ROW(m_statusRow), m_disconnect);
        m_getApp = Button("Get the iPhone app");
        On<GtkButton*>(m_getApp, "clicked", [this](GtkButton*) { ShowPhoneApp(); });
        adw_action_row_add_suffix(ADW_ACTION_ROW(m_statusRow), m_getApp);
        Add(group, m_statusRow);
        return group;
    }

    void Window::AddConnection(GtkWidget* group, Connection& connection, char const* title, char const* icon, bool on)
    {
        connection.row = Row(title);
        adw_action_row_add_prefix(ADW_ACTION_ROW(connection.row), gtk_image_new_from_icon_name(icon));
        connection.button = Button("Switch");
        SetName(connection.button, std::format("Switch to {}", title).c_str());
        gtk_widget_set_visible(connection.button, FALSE);
        On<GtkButton*>(connection.button, "clicked", [this, source = connection.source](GtkButton*)
        {
            m_switchAskedAt = Now();
            m_engine.RequestSwitch(source);
            UpdateConnections();
        });
        adw_action_row_add_suffix(ADW_ACTION_ROW(connection.row), connection.button);

        connection.toggle = gtk_switch_new();
        gtk_widget_set_valign(connection.toggle, GTK_ALIGN_CENTER);
        gtk_switch_set_active(GTK_SWITCH(connection.toggle), on);
        SetName(connection.toggle, title);
        On<GObject*, GParamSpec*>(connection.toggle, "notify::active", [this, source = connection.source](GObject* toggle, GParamSpec*)
        {
            const bool active = gtk_switch_get_active(GTK_SWITCH(toggle));
            switch (source)
            {
            case Source::WiFi: m_engine.SetWiFiEnabled(active); break;
            case Source::Bluetooth: m_engine.SetBluetoothEnabled(active); break;
            default: m_engine.SetUsbEnabled(active); break;
            }
        });
        adw_action_row_add_suffix(ADW_ACTION_ROW(connection.row), connection.toggle);
        Add(group, connection.row);
    }

    GtkWidget* Window::BuildConnections()
    {
        GtkWidget* group = Group("Connection");
        AddConnection(group, m_wifi, "Wi-Fi", "network-wireless-symbolic", m_engine.WiFiEnabled());
        AddConnection(group, m_bluetooth, "Bluetooth", "bluetooth-symbolic", config::GetInt(config::kBluetooth, 1) != 0);
        AddConnection(group, m_usb, "USB", "media-removable-symbolic", config::GetInt(config::kUsb, 1) != 0);

        m_allow = Button("Allow");
        SetName(m_allow, "Allow through the firewall");
        gtk_widget_set_tooltip_text(m_allow, "Asks for an administrator's password");
        gtk_widget_set_visible(m_allow, FALSE);
        On<GtkButton*>(m_allow, "clicked", [this](GtkButton*) { m_engine.OpenFirewall(); });
        adw_action_row_add_suffix(ADW_ACTION_ROW(m_wifi.row), m_allow);
        gtk_widget_insert_before(m_allow, gtk_widget_get_parent(m_allow), m_wifi.toggle);

        m_fix = Button("Fix");
        SetName(m_fix, "Keep iPhones connected over Bluetooth");
        gtk_widget_set_tooltip_text(m_fix, "Changes a Bluetooth setting and restarts Bluetooth. Asks for an administrator's password.");
        gtk_widget_set_visible(m_fix, FALSE);
        On<GtkButton*>(m_fix, "clicked", [this](GtkButton*) { m_engine.FixBluetooth(); });
        adw_action_row_add_suffix(ADW_ACTION_ROW(m_bluetooth.row), m_fix);
        gtk_widget_insert_before(m_fix, gtk_widget_get_parent(m_fix), m_bluetooth.toggle);

        m_pairingRow = Row("Require a pairing code");
        m_pairingCode = gtk_label_new("");
        gtk_label_set_selectable(GTK_LABEL(m_pairingCode), TRUE);
        gtk_widget_add_css_class(m_pairingCode, "pairing-code");
        SetName(m_pairingCode, "Pairing code");
        adw_action_row_add_suffix(ADW_ACTION_ROW(m_pairingRow), m_pairingCode);
        m_newCode = gtk_button_new_from_icon_name("view-refresh-symbolic");
        gtk_widget_set_valign(m_newCode, GTK_ALIGN_CENTER);
        gtk_widget_add_css_class(m_newCode, "flat");
        gtk_widget_set_tooltip_text(m_newCode, "New code (every iPhone asks for it again)");
        SetName(m_newCode, "New code");
        On<GtkButton*>(m_newCode, "clicked", [this](GtkButton*) { pairing::NewCode(); UpdatePairing(); });
        adw_action_row_add_suffix(ADW_ACTION_ROW(m_pairingRow), m_newCode);
        GtkWidget* require = gtk_switch_new();
        gtk_widget_set_valign(require, GTK_ALIGN_CENTER);
        gtk_switch_set_active(GTK_SWITCH(require), pairing::Required());
        SetName(require, "Require a pairing code");
        On<GObject*, GParamSpec*>(require, "notify::active", [this](GObject* toggle, GParamSpec*)
        {
            pairing::SetRequired(gtk_switch_get_active(GTK_SWITCH(toggle)));
            UpdatePairing();
            m_engine.PairingChanged();
        });
        adw_action_row_add_suffix(ADW_ACTION_ROW(m_pairingRow), require);
        adw_action_row_set_activatable_widget(ADW_ACTION_ROW(m_pairingRow), require);
        Add(group, m_pairingRow);

        m_details = adw_expander_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(m_details), "Show details");
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
        gtk_widget_add_css_class(box, "details");
        m_streamGrid = DetailGrid({ "Connection", "Audio", "Packets", "Buffer", "Interruptions" }, m_streamValues);
        m_pcGrid = DetailGrid({ "Name", "Addresses", "Port", "Microphone", "Version" }, m_pcValues);
        gtk_box_append(GTK_BOX(box), m_streamGrid);
        gtk_box_append(GTK_BOX(box), m_pcGrid);
        adw_expander_row_add_row(ADW_EXPANDER_ROW(m_details), box);
        On<GObject*, GParamSpec*>(m_details, "notify::expanded", [this](GObject*, GParamSpec*) { UpdateDetails(); });
        Add(group, m_details);
        return group;
    }

    GtkWidget* Window::BuildSound()
    {
        GtkWidget* group = Group("Microphone");

        GtkWidget* levelRow = adw_preferences_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(levelRow), "Level");
        gtk_widget_set_focusable(levelRow, FALSE);
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(levelRow), FALSE);
        GtkWidget* levelBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        gtk_widget_add_css_class(levelBox, "wide-row");
        GtkWidget* levelTop = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        GtkWidget* levelTitle = gtk_label_new("Level");
        gtk_label_set_xalign(GTK_LABEL(levelTitle), 0);
        gtk_widget_set_hexpand(levelTitle, TRUE);
        m_levelText = gtk_label_new("");
        gtk_widget_add_css_class(m_levelText, "dim-label");
        gtk_widget_add_css_class(m_levelText, "numeric");
        gtk_box_append(GTK_BOX(levelTop), levelTitle);
        gtk_box_append(GTK_BOX(levelTop), m_levelText);
        m_level = gtk_level_bar_new();
        for (char const* offset : { GTK_LEVEL_BAR_OFFSET_LOW, GTK_LEVEL_BAR_OFFSET_HIGH, GTK_LEVEL_BAR_OFFSET_FULL })
        {
            gtk_level_bar_remove_offset_value(GTK_LEVEL_BAR(m_level), offset); // one colour throughout
        }
        SetName(m_level, "Microphone level");
        gtk_box_append(GTK_BOX(levelBox), levelTop);
        gtk_box_append(GTK_BOX(levelBox), m_level);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(levelRow), levelBox);
        Add(group, levelRow);

        m_autoGain = adw_switch_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(m_autoGain), "Automatic gain");
        adw_switch_row_set_active(ADW_SWITCH_ROW(m_autoGain), m_engine.AutoGainOn());
        On<GObject*, GParamSpec*>(m_autoGain, "notify::active", [this](GObject* row, GParamSpec*)
        {
            m_engine.SetAutoGain(adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
            UpdateGain();
        });
        Add(group, m_autoGain);

        // Only with automatic gain off.
        m_gainRow = adw_preferences_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(m_gainRow), "Gain");
        gtk_widget_set_focusable(m_gainRow, FALSE);
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(m_gainRow), FALSE);
        GtkWidget* gainBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_add_css_class(gainBox, "wide-row");
        m_gainLabel = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(m_gainLabel), 0);
        GtkWidget* scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, Engine::kMinGainDb, Engine::kMaxGainDb, 1);
        gtk_range_set_value(GTK_RANGE(scale), m_engine.ManualGainDb());
        gtk_scale_add_mark(GTK_SCALE(scale), Engine::kMinGainDb, GTK_POS_BOTTOM, std::format("{:+d} dB", Engine::kMinGainDb).c_str());
        gtk_scale_add_mark(GTK_SCALE(scale), 0, GTK_POS_BOTTOM, "0");
        gtk_scale_add_mark(GTK_SCALE(scale), Engine::kMaxGainDb, GTK_POS_BOTTOM, std::format("{:+d} dB", Engine::kMaxGainDb).c_str());
        SetName(scale, "Gain");
        On<GtkRange*>(scale, "value-changed", [this](GtkRange* range)
        {
            m_engine.SetManualGainDb(static_cast<int>(std::lround(gtk_range_get_value(range))));
            UpdateGain();
        });
        gtk_box_append(GTK_BOX(gainBox), m_gainLabel);
        gtk_box_append(GTK_BOX(gainBox), scale);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(m_gainRow), gainBox);
        Add(group, m_gainRow);

        const auto combo = [](char const* title, std::initializer_list<char const*> names, int selected)
        {
            GtkWidget* row = adw_combo_row_new();
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
            GtkStringList* list = gtk_string_list_new(nullptr);
            for (char const* name : names)
            {
                gtk_string_list_append(list, name);
            }
            adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(list));
            g_object_unref(list);
            adw_combo_row_set_selected(ADW_COMBO_ROW(row), static_cast<guint>(selected));
            return row;
        };
        m_noise = combo("Noise suppression", { "Off", "Light", "Strong" }, m_engine.NoiseSuppression());
        On<GObject*, GParamSpec*>(m_noise, "notify::selected", [this](GObject* row, GParamSpec*)
        {
            m_engine.SetNoiseSuppression(static_cast<int>(adw_combo_row_get_selected(ADW_COMBO_ROW(row))));
            UpdateNoiseSuppression();
        });
        Add(group, m_noise);
        GtkWidget* buffering = combo("Buffering", { "Automatic", "Low latency (30 ms)", "Balanced (60 ms)", "Stable (120 ms)" },
                                     m_engine.Buffering());
        On<GObject*, GParamSpec*>(buffering, "notify::selected", [this](GObject* row, GParamSpec*)
        {
            m_engine.SetBuffering(static_cast<int>(adw_combo_row_get_selected(ADW_COMBO_ROW(row))));
        });
        Add(group, buffering);
        return group;
    }

    GtkWidget* Window::BuildApp()
    {
        GtkWidget* group = Group(nullptr);
        m_closeToTray = adw_switch_row_new();
        adw_switch_row_set_active(ADW_SWITCH_ROW(m_closeToTray), config::GetInt(config::kCloseToTray, 1) != 0);
        On<GObject*, GParamSpec*>(m_closeToTray, "notify::active", [](GObject* row, GParamSpec*)
        {
            config::SetInt(config::kCloseToTray, adw_switch_row_get_active(ADW_SWITCH_ROW(row)) ? 1 : 0);
        });
        Add(group, m_closeToTray);
        m_atLogin = adw_switch_row_new();
        adw_switch_row_set_active(ADW_SWITCH_ROW(m_atLogin), startup::IsEnabled());
        On<GObject*, GParamSpec*>(m_atLogin, "notify::active", [](GObject* row, GParamSpec*)
        {
            startup::SetEnabled(adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
        });
        Add(group, m_atLogin);
        return group;
    }

    GtkWidget* Window::BuildFooter()
    {
        GtkWidget* group = Group(nullptr);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        g_autofree char* app = g_uri_escape_string("Linux " PHOMIC_VERSION, nullptr, FALSE);
        g_autofree char* device = g_uri_escape_string(SystemName().c_str(), nullptr, FALSE);
        GtkWidget* about = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(about), std::format(
            "<a href=\"https://nordohm.com/Phomic\">Phomic</a> " PHOMIC_VERSION " is free and open source. "
            "<a href=\"https://github.com/Nordohm/Phomic/issues/new?template=feedback.yml&amp;app={}&amp;device={}\">Give feedback</a>",
            app, device).c_str());
        gtk_label_set_wrap(GTK_LABEL(about), TRUE);
        gtk_label_set_xalign(GTK_LABEL(about), 0);
        gtk_widget_set_hexpand(about, TRUE);
        GtkWidget* coffee = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(coffee), "☕ <a href=\"https://buymeacoffee.com/nordohm\">Buy me a coffee</a>");
        for (GtkWidget* label : { about, coffee })
        {
            gtk_widget_add_css_class(label, "caption");
            gtk_box_append(GTK_BOX(box), label);
        }
        Add(group, box);
        return group;
    }

    // The app goes on the iPhone, not on this PC: a code to scan with it.
    void Window::ShowPhoneApp()
    {
        // Black on white in dark mode too.
        GtkWidget* picture = gtk_picture_new_for_resource("/io/github/nordohm/Phomic/AppStoreQrCode.jpg");
        gtk_widget_add_css_class(picture, "app-code");
        gtk_widget_set_overflow(picture, GTK_OVERFLOW_HIDDEN); // for its round corners
        gtk_picture_set_alternative_text(GTK_PICTURE(picture), "QR code for Phomic on the App Store");
        gtk_widget_set_size_request(picture, 260, 260);
        gtk_widget_set_halign(picture, GTK_ALIGN_CENTER);
        GtkWidget* text = gtk_label_new("Scan the code with your iPhone's camera to open Phomic on the App Store.");
        gtk_label_set_wrap(GTK_LABEL(text), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(text), 36);
        gtk_label_set_justify(GTK_LABEL(text), GTK_JUSTIFY_CENTER);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
        gtk_widget_add_css_class(box, "phone-app");
        gtk_box_append(GTK_BOX(box), picture);
        gtk_box_append(GTK_BOX(box), text);
        GtkWidget* view = adw_toolbar_view_new();
        adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
        adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), box);
        AdwDialog* dialog = adw_dialog_new();
        adw_dialog_set_title(dialog, "Phomic for iPhone");
        adw_dialog_set_child(dialog, view);
        adw_dialog_present(dialog, m_window);
    }

    // ---------------------------------------------------------------- keeping it current

    void Window::Tick(bool trayShown)
    {
        ++m_tick;
        auto const& s = m_engine.Current();

        // The level: the peak of what goes out, fast up and slowly down. "Clipping": the iPhone's
        // own input is at full scale.
        const float received = m_engine.TakeReceivedPeak();
        const float gained = s.live ? m_engine.Chain().TakePeak() : 0.f;
        const float peak = std::min(gained, Limiter::kCeiling);
        const float db = peak > 1e-5f ? 20.f * std::log10(peak) : -100.f;
        const float target = std::clamp((db + 60.f) / 60.f, 0.f, 1.f);
        m_meter = std::max(target, m_meter - 0.03f);
        gtk_level_bar_set_value(GTK_LEVEL_BAR(m_level), std::max(m_meter, 0.f));
        if (m_tick % 4 == 0)
        {
            SetText(m_levelText, !s.live ? std::string() : db <= -60.f ? std::string("silent")
                : std::format("{:.0f} dB{}", db, received >= 0.99f ? " · clipping" : gained > Limiter::kCeiling ? " · limiting" : ""));
            UpdateGain();
        }

        const auto [title, detail] = Status(m_engine);
        SetTitle(m_statusRow, title);
        SetSubtitle(m_statusRow, detail);
        SetClass(m_statusIcon, "live", s.live);
        SetClass(m_statusIcon, "muted", s.live && s.muted);
        const char* icon = s.live ? "audio-input-microphone-symbolic" : "phone-symbolic";
        if (g_strcmp0(gtk_image_get_icon_name(GTK_IMAGE(m_statusIcon)), icon) != 0)
        {
            gtk_image_set_from_icon_name(GTK_IMAGE(m_statusIcon), icon);
        }
        // Over USB the cable decides: there's nothing to disconnect.
        gtk_widget_set_visible(m_disconnect, s.live && !s.usb.connected);
        gtk_widget_set_visible(m_getApp, !s.live);
        SetText(m_errorText, s.microphoneError);
        gtk_widget_set_visible(m_errorNotice, !s.microphoneError.empty());

        UpdateConnections();
        if (m_tick % kTicksPerSecond == 1)
        {
            MeasureStream();
            UpdateDetails();
            UpdateNoiseSuppression();
            SetTitle(m_closeToTray, trayShown ? "Keep app running in tray when closing" : "Keep app running when closing");
            SetTitle(m_atLogin, trayShown ? "Launch app in tray at login" : "Launch app in the background at login");
        }
    }

    void Window::UpdateConnections()
    {
        auto const& s = m_engine.Current();
        SetSubtitle(m_wifi.row, WiFiText(m_engine));
        SetSubtitle(m_bluetooth.row, BluetoothText(m_engine));
        SetSubtitle(m_usb.row, UsbText(m_engine));
        gtk_widget_set_sensitive(m_bluetooth.toggle, s.bluetooth.supported);

        // "Switch" on the connections that aren't in use, if they can take over.
        const bool switching = m_switchAskedAt != 0 && Now() - m_switchAskedAt < 4000;
        const auto update = [&](Connection& connection, bool inUse, bool ready)
        {
            SetClass(connection.row, "in-use", inUse);
            gtk_widget_set_visible(connection.button, s.live && !inUse && ready);
            gtk_widget_set_sensitive(connection.button, !switching);
        };
        update(m_wifi, s.wifi.connected, s.wifi.listening);
        // Listening only while no iPhone uses it, which is when it can be switched to.
        update(m_bluetooth, s.bluetooth.connected, s.bluetooth.listening && !s.bluetoothDrops);
        update(m_usb, s.usb.connected, s.usb.enabled && s.usb.devices > 0);
        gtk_widget_set_visible(m_allow, s.firewallMayBlock && !s.live);
        gtk_widget_set_sensitive(m_allow, !s.firewallOpening);
        gtk_widget_set_visible(m_fix, s.bluetoothDrops && !s.bluetooth.poweredOff && !s.bluetooth.connected && bluetooth::CanFix());
        gtk_widget_set_sensitive(m_fix, !s.bluetoothFixing);
    }

    void Window::UpdatePairing()
    {
        const bool required = pairing::Required();
        SetSubtitle(m_pairingRow, required ? "Each iPhone asks for it once. Not needed over USB."
                                           : "Any iPhone running Phomic nearby can connect");
        SetText(m_pairingCode, required ? pairing::Code() : std::string());
        gtk_widget_set_visible(m_pairingCode, required);
        gtk_widget_set_visible(m_newCode, required);
    }

    void Window::UpdateGain()
    {
        const bool automatic = m_engine.AutoGainOn();
        gtk_widget_set_visible(m_gainRow, !automatic);
        const int now = static_cast<int>(std::lround(m_engine.Chain().AutoGainDb()));
        SetSubtitle(m_autoGain, !automatic || !m_engine.Current().live ? std::string()
                                : now == 0 ? std::string("Now 0 dB") : std::format("Now {:+d} dB", now));
        const int gain = m_engine.ManualGainDb();
        SetText(m_gainLabel, gain == 0 ? std::string("Gain (0 dB)") : std::format("Gain ({:+d} dB)", gain));
    }

    void Window::UpdateNoiseSuppression()
    {
        const int choice = m_engine.NoiseSuppression();
        SetSubtitle(m_noise, choice == AudioChain::Light ? "Adds 30 ms of delay and uses some CPU."
                           : choice != AudioChain::Strong ? ""
                           : m_engine.Chain().StrongFailed() ? "Couldn't load Strong noise suppression."
                                                             : "Adds 40 ms of delay and uses more CPU.");
    }

    void Window::MeasureStream()
    {
        auto const& s = m_engine.Current();
        const uint64_t packets = s.wifi.connected ? s.wifi.packets : s.usb.connected ? s.usb.packets : s.bluetooth.packets;
        const auto stats = m_engine.BufferStats();
        const auto difference = [](uint64_t now, uint64_t& last)
        {
            const uint64_t before = std::exchange(last, now);
            return now >= before ? now - before : now; // smaller: a new session, counted from 0
        };
        m_packetsPerSecond = difference(packets, m_lastPackets);
        const uint64_t received = difference(stats.received, m_lastReceived);
        const uint64_t concealed = difference(stats.concealed, m_lastConcealed);
        m_lossPercent = received + concealed > 0 ? 100.0 * static_cast<double>(concealed) / static_cast<double>(received + concealed) : 0.0;
    }

    void Window::UpdateDetails()
    {
        if (!adw_expander_row_get_expanded(ADW_EXPANDER_ROW(m_details)))
        {
            return;
        }
        auto const& s = m_engine.Current();
        gtk_widget_set_visible(m_streamGrid, s.live);
        const auto fill = [](std::vector<GtkWidget*> const& labels, std::initializer_list<std::string> values)
        {
            size_t i = 0;
            for (std::string const& value : values)
            {
                SetText(labels[i++], value);
            }
        };
        if (s.live)
        {
            const auto stats = m_engine.BufferStats();
            fill(m_streamValues, {
                s.wifi.connected ? "Wi-Fi · " + s.wifi.clientAddress + RoundTrip(s.wifi.rttMs)
                    : s.usb.connected ? "USB cable" + RoundTrip(s.usb.rttMs) : std::string("Bluetooth LE"),
                !s.bluetooth.connected ? std::string("48 kHz, uncompressed")
                    : s.bluetooth.sampleRate ? std::format("{}, {} kHz", s.bluetooth.codec, s.bluetooth.sampleRate / 1000)
                                             : std::string("Waiting for audio"),
                std::format("{} per second · {:.1f} % lost", m_packetsPerSecond, m_lossPercent),
                std::format("{:.0f} ms{}", stats.depthMs, stats.automatic ? " (Auto)" : ""),
                stats.underruns || stats.skips ? std::format("{} rebuffer{} · {} skip{}", stats.underruns,
                    stats.underruns == 1 ? "" : "s", stats.skips, stats.skips == 1 ? "" : "s") : std::string("None") });
        }
        std::string addresses;
        for (std::string const& address : LocalIPv4Addresses())
        {
            addresses += (addresses.empty() ? "" : "\n") + address;
        }
        fill(m_pcValues, {
            m_engine.PcName(),
            addresses.empty() ? std::string("No network") : addresses,
            std::format("{} (TCP and UDP)", m_engine.Port()),
            !s.microphoneError.empty() ? std::string("Not available")
                : m_engine.Mic().InUse() ? std::string("“Phomic”, an app is recording from it") : std::string("“Phomic”, not in use"),
            "Phomic " PHOMIC_VERSION });
    }

    void Window::OfferUpdate(std::string const& version, std::string const& page)
    {
        if (version == config::GetString(config::kSkippedUpdate))
        {
            return;
        }
        m_updateVersion = version;
        m_updatePage = page;
        SetText(m_updateText, std::format("Phomic {} is available", version));
        gtk_widget_set_visible(m_updateNotice, TRUE);
    }
}
