"""A stand-in for the desktop's notifications (GNOME's, as GApplication talks to them), and a look at Phomic's tray
icon. See run_tests.py."""
import threading

import gi

gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib  # noqa: E402

XML = """<node><interface name="org.gtk.Notifications">
 <method name="AddNotification"><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/></method>
 <method name="RemoveNotification"><arg type="s" direction="in"/><arg type="s" direction="in"/></method>
</interface></node>"""


class FakeDesktop:
    def __init__(self, address, app):
        self.app = app
        self.notifications = {}  # the ones shown now: id -> properties
        self.icon_changes = 0
        self.info = Gio.DBusNodeInfo.new_for_xml(XML)
        ready = threading.Event()

        def run():
            context = GLib.MainContext.new()
            context.push_thread_default()
            flags = Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION
            self.bus = Gio.DBusConnection.new_for_address_sync(address, flags, None, None)
            self.bus.register_object("/org/gtk/Notifications", self.info.interfaces[0], self._call, None, None)
            self.bus.signal_subscribe(None, "org.kde.StatusNotifierItem", "NewIcon", None, None, Gio.DBusSignalFlags.NONE,
                                      self._new_icon)
            self.bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
                               GLib.Variant("(su)", ("org.gtk.Notifications", 0)), None, 0, 2000, None)
            ready.set()
            GLib.MainLoop.new(context, False).run()
        threading.Thread(target=run, daemon=True).start()
        ready.wait(5)

    def _call(self, _bus, _sender, _path, _interface, method, arguments, call):
        app, name, *rest = arguments.unpack()
        if app == self.app and method == "AddNotification":
            self.notifications[name] = rest[0]
        elif app == self.app:
            self.notifications.pop(name, None)
        call.return_value(None)

    def _new_icon(self, *_):
        self.icon_changes += 1

    def text(self):
        return "\n".join(f"{n['title']}\n{n['body']}" for n in self.notifications.values())

    def tray(self, name):
        """One of the tray icon's properties."""
        reply = self.bus.call_sync(self.app, "/StatusNotifierItem", "org.freedesktop.DBus.Properties", "Get",
                                   GLib.Variant("(ss)", ("org.kde.StatusNotifierItem", name)), None, 0, 2000, None)
        return reply.unpack()[0]
