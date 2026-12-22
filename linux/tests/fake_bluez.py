"""A stand-in for BlueZ (Linux's Bluetooth service) with fake iPhones, on a system bus of its own. See run_tests.py.

It checks what Phomic registers, and then does what BlueZ does when an iPhone writes, subscribes or goes away. Whether
a real iPhone and a real adapter get along with it is for a real iPhone to show.
"""
import ctypes
import json
import math
import struct
import threading
import time

import gi

gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib  # noqa: E402

XML = """<node>
<interface name="org.freedesktop.DBus.ObjectManager">
 <method name="GetManagedObjects"><arg type="a{oa{sa{sv}}}" direction="out"/></method></interface>
<interface name="org.bluez.GattManager1">
 <method name="RegisterApplication"><arg type="o" direction="in"/><arg type="a{sv}" direction="in"/></method>
 <method name="UnregisterApplication"><arg type="o" direction="in"/></method></interface>
<interface name="org.bluez.LEAdvertisingManager1">
 <method name="RegisterAdvertisement"><arg type="o" direction="in"/><arg type="a{sv}" direction="in"/></method>
 <method name="UnregisterAdvertisement"><arg type="o" direction="in"/></method></interface>
<interface name="org.bluez.Device1"><method name="Disconnect"/></interface>
</node>"""
ADAPTER = "/org/bluez/hci0"
AUDIO, CONTROL = "8e5a1c51-3b7d-4f62-9a1e-6c2d4b8f0a11", "8e5a1c52-3b7d-4f62-9a1e-6c2d4b8f0a11"


class FakeBluez:
    def __init__(self, address):
        self.app = None              # (bus name, {uuid: path}, service uuid)
        self.advertisement = None    # its properties while it's registered
        self.hung_up = []            # devices Phomic disconnected
        self.notified = []           # what the iPhones got, as (time, message)
        self.powered = True
        self.info = Gio.DBusNodeInfo.new_for_xml(XML)
        self.loop = GLib.MainLoop()
        ready = threading.Event()

        def run():
            context = GLib.MainContext.default()
            context.push_thread_default()
            flags = Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION
            self.bus = Gio.DBusConnection.new_for_address_sync(address, flags, None, None)
            for path, interfaces in {"/": ["org.freedesktop.DBus.ObjectManager"],
                                     ADAPTER: ["org.bluez.GattManager1", "org.bluez.LEAdvertisingManager1"],
                                     ADAPTER + "/dev_A": ["org.bluez.Device1"], ADAPTER + "/dev_B": ["org.bluez.Device1"]}.items():
                for name in interfaces:
                    self.bus.register_object(path, self.info.lookup_interface(name), self._call, None, None)
            self.bus.signal_subscribe(None, "org.freedesktop.DBus.Properties", "PropertiesChanged", None,
                                      "org.bluez.GattCharacteristic1", Gio.DBusSignalFlags.NONE, self._changed)
            self.own()
            ready.set()
            self.loop.run()
        threading.Thread(target=run, daemon=True).start()
        ready.wait(5)

    def _bus_call(self, method, arguments):
        self.bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", method, arguments, None, 0, 2000, None)

    def own(self):
        self._bus_call("RequestName", GLib.Variant("(su)", ("org.bluez", 0)))

    def restart(self):
        """bluetoothd stops, and is back after a moment, knowing nothing."""
        self._bus_call("ReleaseName", GLib.Variant("(s)", ("org.bluez",)))
        self.app = self.advertisement = None
        time.sleep(0.5)
        self.own()

    def _call(self, _bus, sender, path, _interface, method, arguments, call):
        if method == "GetManagedObjects":
            adapter = {"org.bluez.Adapter1": {"Powered": GLib.Variant("b", self.powered)}, "org.bluez.GattManager1": {},
                       "org.bluez.LEAdvertisingManager1": {}}
            call.return_value(GLib.Variant("(a{oa{sa{sv}}})", ({ADAPTER: adapter},)))
        elif method == "RegisterApplication":
            # As BlueZ: read what the application has before answering.
            root = arguments.unpack()[0]

            def read(bus, result):
                objects = bus.call_finish(result).unpack()[0]
                paths = {p["org.bluez.GattCharacteristic1"]["UUID"]: (path, p["org.bluez.GattCharacteristic1"]["Flags"])
                         for path, p in objects.items() if "org.bluez.GattCharacteristic1" in p}
                service = next(p["org.bluez.GattService1"]["UUID"] for p in objects.values() if "org.bluez.GattService1" in p)
                self.app = (sender, paths, service)
                call.return_value(None)
            self.bus.call(sender, root, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", None, None, 0, 3000, None, read)
        elif method == "RegisterAdvertisement":
            def read(bus, result):
                self.advertisement = bus.call_finish(result).unpack()[0]
                call.return_value(None)
            self.bus.call(sender, arguments.unpack()[0], "org.freedesktop.DBus.Properties", "GetAll",
                          GLib.Variant("(s)", ("org.bluez.LEAdvertisement1",)), None, 0, 3000, None, read)
        else:
            if method == "UnregisterApplication":
                self.app = None
            elif method == "UnregisterAdvertisement":
                self.advertisement = None
            elif method == "Disconnect":
                self.hung_up.append(path[-1])
            call.return_value(None)

    def _changed(self, _bus, _sender, _path, _interface, _signal, arguments):
        value = arguments.unpack()[1].get("Value")
        if value is not None:
            self.notified.append(json.loads(bytes(value)))

    # -------------------------------------------------------------- what iPhones and adapters do

    def power(self, on):
        self.powered = on
        if not on:
            self.advertisement = None
        self.bus.emit_signal(None, ADAPTER, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                             GLib.Variant("(sa{sv}as)", ("org.bluez.Adapter1", {"Powered": GLib.Variant("b", on)}, [])))

    def subscribe(self, on=True):
        self._characteristic(CONTROL, "StartNotify" if on else "StopNotify", None)

    def write(self, uuid, data, device="A"):
        options = {"device": GLib.Variant("o", f"{ADAPTER}/dev_{device}"), "link": GLib.Variant("s", "LE")}
        self._characteristic(uuid, "WriteValue", GLib.Variant("(aya{sv})", (data, options)))

    def _characteristic(self, uuid, method, arguments):
        name, paths, _ = self.app
        self.bus.call_sync(name, paths[uuid][0], "org.bluez.GattCharacteristic1", method, arguments, None, 0, 3000, None)

    def say(self, message, device="A"):
        self.write(CONTROL, json.dumps(message).encode(), device)

    def hello(self, device="A", name="BluePhone", **more):
        self.say(dict({"type": "hello", "v": 2, "name": name, "muted": False}, **more), device)

    def gone(self, device="A"):
        self.bus.emit_signal(None, f"{ADAPTER}/dev_{device}", "org.freedesktop.DBus.Properties", "PropertiesChanged",
                             GLib.Variant("(sa{sv}as)", ("org.bluez.Device1", {"Connected": GLib.Variant("b", False)}, [])))

    def got(self, kind, seconds=2.0):
        """The first message of this type the iPhones get, taken off the list."""
        return wait(lambda: next((self.notified.pop(i) for i, m in enumerate(self.notified) if m["type"] == kind), None), seconds)

    def advertised(self, seconds=3.0):
        return wait(lambda: self.advertisement, seconds)


def wait(check, seconds):
    deadline = time.time() + seconds
    while time.time() < deadline:
        found = check()
        if found:
            return found
        time.sleep(0.02)
    return check()


class Opus:
    """The iPhone's encoder: 48 kHz mono, 10 ms, low delay, 64 kbit/s."""

    def __init__(self):
        self.lib = ctypes.CDLL("libopus.so.0")
        self.lib.opus_encoder_create.restype = ctypes.c_void_p
        self.encoder = ctypes.c_void_p(self.lib.opus_encoder_create(48000, 1, 2051, ctypes.byref(ctypes.c_int())))
        self.lib.opus_encoder_ctl(self.encoder, 4002, ctypes.c_int(64000))
        self.position = 0

    def frame(self, sequence, level=0.1):
        pcm = (ctypes.c_float * 480)(*(level * math.sin(2 * math.pi * 440 * (self.position + i) / 48000) for i in range(480)))
        self.position += 480
        out = (ctypes.c_ubyte * 1500)()
        size = self.lib.opus_encode_float(self.encoder, pcm, 480, out, 1500)
        return b"\xb1" + struct.pack("<H", sequence & 0xFFFF) + bytes(out[:size])
