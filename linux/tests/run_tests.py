"""Runs Phomic for Linux against fake iPhones (windows/tests, the same tests as for Windows) and checks the microphone.

    python3 -I linux/tests/run_tests.py linux/build/phomic             all tests: the groups at once
    python3 -I linux/tests/run_tests.py linux/build/phomic wifi        one group
    python3 -I linux/tests/run_tests.py linux/build/phomic wifi ping   only some of its tests

Each group starts a Phomic of its own, with its own session bus, settings, ports and (Broadway) display, so no
window opens and a Phomic in use isn't disturbed. Meanwhile the PC has more microphones named "Phomic". Bluetooth is
tested against a fake BlueZ (fake_bluez.py).

Needs: gtk4-broadwayd (libgtk-4-bin), dbus-daemon, pw-record (pipewire-bin), libopus.so.0, python3-gi.
"""
import array
import configparser
import json
import math
import os
import pathlib
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import types

HERE = pathlib.Path(__file__).resolve().parent
APP = "io.github.nordohm.Phomic"
sys.modules["winreg"] = types.ModuleType("winreg")  # the shared tests import it for their Windows helpers
sys.path[:0] = [str(HERE.parents[1] / "windows" / "tests"), str(HERE)]
import fake_iphone_wifi as wifi  # noqa: E402
import fake_usbmux as usb  # noqa: E402
import fake_bluez  # noqa: E402
import fake_desktop  # noqa: E402


GROUP_NAMES = ("wifi", "usb", "mic", "bluetooth")


class Phomic:
    """The app under test and what it needs around it."""

    def __init__(self, program, group):
        number = GROUP_NAMES.index(group)
        port = 20515 + number  # below the ports Linux gives to outgoing connections
        wifi.phomic_port = lambda: port
        usb.MUX_PORT = 27115 + number
        self.program = str(pathlib.Path(program).resolve())
        self.folder = pathlib.Path(tempfile.mkdtemp(prefix="phomic-test-"))
        # Bluetooth only with the fake BlueZ: iPhones nearby would see this Phomic.
        (self.folder / "phomic").mkdir()
        (self.folder / "phomic" / "settings.ini").write_text(f"[Phomic]\nBluetooth={int(group == 'bluetooth')}\n")
        self.bluez_config = self.folder / "bluez.conf"  # instead of this PC's own
        self.bluez_config.write_text("[GATT]\nClient = false\n")
        self.releases = self.folder / "releases.json"  # what GitHub would answer about releases
        self.releases.write_text("[]")
        self.display = f":{17 + number}"
        self.broadway = subprocess.Popen(["gtk4-broadwayd", "--address", "127.0.0.1", "--port", str(8117 + number), self.display],
                                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        # A bus that starts nothing by itself: the session's own would start more desktop portals.
        (self.folder / "bus.conf").write_text(
            '<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen><policy context="default">'
            '<allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>')
        self.bus = subprocess.Popen(["dbus-daemon", f"--config-file={self.folder / 'bus.conf'}", "--nofork", "--print-address=1"],
                                    stdout=subprocess.PIPE, text=True)
        self.env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS=self.bus.stdout.readline().strip(), GDK_BACKEND="broadway",
                        BROADWAY_DISPLAY=self.display, XDG_CONFIG_HOME=str(self.folder), GTK_A11Y="none",
                        ADW_DISABLE_PORTAL="1", GDK_DEBUG="no-portals",
                        PHOMIC_USBMUX_PORT=str(usb.MUX_PORT), PHOMIC_PORT=str(port),
                        PHOMIC_BLUEZ_CONFIG=str(self.bluez_config), PHOMIC_UPDATE_FILE=str(self.releases))
        if group == "bluetooth":
            # The same bus is its system bus too, with the fake BlueZ on it.
            self.env["DBUS_SYSTEM_BUS_ADDRESS"] = self.env["DBUS_SESSION_BUS_ADDRESS"]
            self.bluez = fake_bluez.FakeBluez(self.env["DBUS_SESSION_BUS_ADDRESS"])
        self.desktop = fake_desktop.FakeDesktop(self.env["DBUS_SESSION_BUS_ADDRESS"], APP)
        self.app = None
        time.sleep(0.5)
        self.start()

    def start(self, *arguments):
        self.app = subprocess.Popen([self.program, *arguments], env=self.env)
        for _ in range(50):
            if self.status():
                return
            time.sleep(0.1)
        raise SystemExit("Phomic didn't start.")

    def stop(self):
        self.app.terminate()
        return self.app.wait(10)

    def close(self):
        code = self.stop()
        self.bus.terminate()
        self.broadway.terminate()
        shutil.rmtree(self.folder)
        return code

    def status(self):
        out = subprocess.run([self.program, "--status"], env=self.env, capture_output=True, text=True)
        return json.loads(out.stdout) if out.returncode == 0 else {}

    def action(self, name, *arguments):
        path = "/" + APP.replace(".", "/")
        out = subprocess.run(["gdbus", "call", "--session", "--dest", APP, "--object-path", path, "--method",
                              "org.gtk.Actions.Activate", name, f"[{', '.join(arguments)}]", "{}"],
                             env=self.env, capture_output=True, text=True)
        return out.returncode == 0

    def settings(self):
        file = configparser.ConfigParser()
        file.optionxform = str
        file.read(self.folder / "phomic" / "settings.ini")
        return file

    def set(self, name, value):
        """Changes a setting; Phomic reads them when it starts, so it's restarted. Returns what it was."""
        self.stop()
        file = self.settings()
        old = file["Phomic"].get(name, "0")
        file["Phomic"][name] = str(value)
        with open(self.folder / "phomic" / "settings.ini", "w") as out:
            file.write(out, space_around_delimiters=False)
        self.start()
        return old


phomic = None

# ------------------------------------------------------------------ the shared tests' helpers, for Linux


def window_text():
    s = phomic.status()
    lines = [s.get("title", ""), s.get("detail", ""), "USB", s.get("usb", ""), "Wi-Fi", s.get("wifi", ""), "Bluetooth", s.get("bluetooth", "")]
    return "\n".join("Text: " + line for line in lines) + f"\nText: Now {round(s.get('gainDb', 0)):+d} dB"


def to_tray():
    """Without a window. The Broadway display's always counts as the one in front."""
    if phomic.status()["window"] == "open":
        phomic.stop()
        phomic.start("--tray")


def click(name):
    done = (phomic.action("disconnect") if name == "Disconnect" else
            phomic.action("switch", f"<'{name.removeprefix('Switch to ').replace('-', '').lower()}'>"))
    return "clicked" if done else "missing"


wifi.window_text = window_text
wifi.click = click
wifi.alert = lambda: phomic.desktop.text()
wifi.leave_window = lambda: to_tray()
wifi.phomic_running = lambda: phomic.app.poll() is None
wifi.set_pairing = lambda required: int(phomic.set("RequirePairingCode", int(required)))
wifi.pairing_code = lambda: phomic.settings()["Phomic"]["PairingCode"]
wifi.auto_gain_on = lambda: True


# ------------------------------------------------------------------ USB tests whose Windows version is about Windows

def t_refused_retries():
    usb.mux.attach(1, False)
    time.sleep(0.5)
    before = usb.mux.attempts
    time.sleep(3)
    tries = usb.mux.attempts - before
    shown, row = usb.wait_row("iPhone plugged in")
    return 7 <= tries <= 13 and shown, f"{tries} tries in 3 s (expect ~10), row: {row!r}"


def t_slows_down():
    """An iPhone that only charges isn't asked several times a second all day; Switch speeds it up again."""
    usb.mux.attach(1, False)
    time.sleep(16)
    before = usb.mux.attempts
    time.sleep(4)
    slow = usb.mux.attempts - before
    click("Switch to USB")
    time.sleep(2)
    before = usb.mux.attempts
    time.sleep(2)
    fast = usb.mux.attempts - before
    return 1 <= slow <= 3 and 5 <= fast <= 8, f"{slow} tries in 4 s after a while (expect 2), {fast} in 2 s after Switch (expect ~7)"


def t_service_gone():
    """usbmuxd stops with the last iPhone, and is back with the next one."""
    phone, _ = usb.session()
    phone.audio(10)
    usb.mux.server.shutdown(socket.SHUT_RDWR)  # on Linux, closing it alone doesn't end the accept() it's waiting in
    usb.mux.stop()
    shown = wifi.wait_for_text("The iPhone", 3)
    waiting, row = usb.wait_row("Ready", 4)
    usb.mux.__init__(); usb.mux.start(); usb.mux.attach(1, True)
    tunnel = usb.mux.tunnel(6)
    back = None
    if tunnel:
        p = usb.Phone(tunnel); back = p.welcome(); p.send({"type": "bye"}); p.close()
    return shown and waiting and bool(back) and back.get("type") == "welcome", f"row: {row!r}, back: {back and back.get('type')}"


def t_unreachable():
    usb.mux.attach(1, "broken")
    shown, row = usb.wait_row("doesn't answer", 10)
    usb.mux.set_listening(1, True)
    tunnel = usb.mux.tunnel(3)
    if tunnel:
        p = usb.Phone(tunnel); p.welcome(); p.send({"type": "bye"}); p.close()
    return shown and tunnel is not None, f"row: {row!r}, connects once it answers: {tunnel is not None}"


# ------------------------------------------------------------------ the microphone

def record(seconds):
    """What an app records from the Phomic microphone: 48 kHz mono samples, -1...1."""
    path = phomic.folder / "recording.raw"
    nodes = json.loads(subprocess.run(["pw-dump"], capture_output=True, text=True).stdout)
    clients = {n["id"] for n in nodes if n["type"].endswith("Client")
               and n["info"]["props"].get("application.process.id") == phomic.app.pid}
    target = next(n["info"]["props"]["object.serial"] for n in nodes if n["type"].endswith("Node")
                  and n["info"]["props"].get("node.name") == "phomic" and n["info"]["props"].get("client.id") in clients)
    recorder = subprocess.Popen(["pw-record", "--target", str(target), "--rate", "48000", "--channels", "1", "--format", "f32",
                                 "--raw", str(path)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(seconds)
    in_use = phomic.status()["microphone"]
    recorder.terminate()
    recorder.wait(5)
    samples = array.array("f")
    data = path.read_bytes()
    samples.frombytes(data[:len(data) // 4 * 4])
    path.unlink()
    return samples, in_use


def tone(samples, hz):
    """Level of one frequency, and of everything, in dBFS (RMS)."""
    n = len(samples)
    re = sum(x * math.cos(2 * math.pi * hz * i / 48000) for i, x in enumerate(samples)) * 2 / n
    im = sum(x * math.sin(2 * math.pi * hz * i / 48000) for i, x in enumerate(samples)) * 2 / n
    total = math.sqrt(sum(x * x for x in samples) / n)
    return 20 * math.log10(max(math.hypot(re, im) / math.sqrt(2), 1e-9)), 20 * math.log10(max(total, 1e-9))


def stream_while(seconds, work):
    """Runs `work` while a fake iPhone streams a 440 Hz tone, with even timing."""
    phone = wifi.Conn(); phone.welcome()
    stop = threading.Event()

    def send():
        start = time.time()
        i = 0
        while not stop.is_set():
            phone.frame([0.1 * math.sin(2 * math.pi * 440 * (phone.seq * 480 + n) / 48000) for n in range(480)])
            if i % 100 == 0:
                phone.send({"type": "ping", "id": i, "rtt": 3})
            i += 1
            time.sleep(max(0, start + i * 0.01 - time.time()))
    sender = threading.Thread(target=send)
    sender.start()
    try:
        time.sleep(seconds)
        return work()
    finally:
        stop.set(); sender.join()
        phone.send({"type": "bye"}); phone.close()


def t_mic_sound():
    """A tone from the iPhone comes out of the microphone: right pitch, right level, nothing else."""
    phomic.set("AutoGain", 0)
    (samples, in_use), stats = stream_while(1, lambda: (record(3), phomic.status()))
    phomic.set("AutoGain", 1)
    middle = samples[len(samples) // 2:len(samples) // 2 + 24000]
    # A window with a whole number of periods would need the exact pitch; the buffer may stretch time by up to 0.5 %.
    best = max((tone(middle, hz / 10)[0], hz / 10) for hz in range(4370, 4431, 5))
    total = tone(middle, 440)[1]
    ok = len(samples) > 48000 and abs(total - -23) < 1 and abs(best[0] - total) < 0.6 and in_use == "in use"
    return ok, f"{len(samples) / 48000:.1f} s recorded, {best[1]} Hz at {best[0]:.1f} dBFS of {total:.1f} (sent 440 at -23.0), " \
               f"lost {stats['concealed']:.0f}, rebuffers {stats['underruns']:.0f}, skips {stats['skips']:.0f}"


def t_mic_silent():
    """With no iPhone the microphone is there, and silent."""
    samples, in_use = record(1.5)
    loudest = max((abs(x) for x in samples), default=1)
    return len(samples) > 24000 and loudest == 0 and in_use == "in use", f"{len(samples)} samples, loudest {loudest}, {in_use}"


def t_mic_noise():
    """Both noise suppressors run, and nobody loses sound to them."""
    results = []
    for choice in (1, 2):
        phomic.set("NoiseSuppression", choice)
        stats = stream_while(2, lambda: (record(2), phomic.status())[1])
        results.append(f"{('Light', 'Strong')[choice - 1]}: lost {stats['concealed']:.0f}, rebuffers {stats['underruns']:.0f}")
        if stats["underruns"] > 1 or not wifi.phomic_running():
            return False, results[-1]
    phomic.set("NoiseSuppression", 0)
    return True, ", ".join(results)


# ------------------------------------------------------------------ Bluetooth

def connected(**hello):
    """A fake iPhone that subscribed and was welcomed."""
    b = phomic.bluez
    b.advertised()
    b.notified.clear()
    b.subscribe()
    b.hello(**hello)
    return b, b.got("welcome")


def leave(b):
    b.say({"type": "bye"})
    b.subscribe(False)


def t_ble_published():
    b = phomic.bluez
    ad = b.advertised()
    uuid = "8e5a1c60-3b7d-4f62-9a1e-6c2d" + phomic.settings()["Phomic"]["PcId"].lower()
    _, paths, service = b.app
    ok = (ad["ServiceUUIDs"] == [uuid] and service == uuid and ad["Type"] == "peripheral" and ad["LocalName"]
          and paths[fake_bluez.AUDIO][1] == ["write-without-response"] and paths[fake_bluez.CONTROL][1] == ["write", "notify"])
    return ok, f"{ad}"


def t_ble_welcome():
    b, reply = connected()
    hidden = fake_bluez.wait(lambda: b.advertisement is None, 2)
    leave(b)
    shown = wifi.wait_for_text("The iPhone disconnected.", 2)
    back = b.advertised()
    ok = reply and reply["v"] == 2 and reply["pcId"] == phomic.settings()["Phomic"]["PcId"] and hidden and shown and back
    return ok, f"{reply}, not advertised meanwhile: {hidden}, again after: {bool(back)}"


def t_ble_late_subscription():
    """BlueZ can pass on the hello before the subscription: the welcome waits for it."""
    b = phomic.bluez
    b.advertised(); b.notified.clear()
    b.hello(); time.sleep(0.4)
    early = list(b.notified)
    b.subscribe()
    reply = b.got("welcome")
    leave(b)
    return not early and bool(reply), f"before: {early}, after: {reply and reply['type']}"


def t_ble_audio():
    b, _ = connected()
    opus = fake_bluez.Opus()
    phomic_before = phomic.status()
    start = time.time()
    for i in range(300):
        frame = opus.frame(65400 + i)  # the 16-bit number wraps on the way
        if i % 50 != 49:  # 2 % lost
            b.write(fake_bluez.AUDIO, frame)
        time.sleep(max(0, start + (i + 1) * 0.01 - time.time()))
    s = phomic.status()
    b.say({"type": "state", "name": "BluePhone", "muted": True})
    muted = wifi.wait_for_text("BluePhone is muted", 2)
    leave(b)
    ok = s["title"] == "Streaming from BluePhone" and "48 kHz" in s["bluetooth"] and s["underruns"] == 0 and s["received"] > 280 and muted
    return ok, f"{s['bluetooth']}, received {s['received']:.0f}, concealed {s['concealed']:.0f}, rebuffers {s['underruns']:.0f}, " \
               f"muted: {muted} (before: {phomic_before['title']})"


def t_ble_buttons():
    b, _ = connected()
    click("Switch to USB")
    switch = b.got("switch")
    click("Disconnect")
    bye = b.got("bye")
    b.subscribe(False)
    return switch == {"type": "switch", "transport": "usb"} and bye == {"type": "bye"}, f"{switch}, {bye}"


def t_ble_out_of_range():
    to_tray()
    b, _ = connected()
    time.sleep(0.5)
    b.gone()
    shown = wifi.wait_for_text("The Bluetooth connection was lost.", 2)
    b.subscribe(False)
    back = b.advertised()
    said = wifi.wait_for_alert("Lost connection to BluePhone")
    return shown and bool(back) and said, f"PC says so: {shown}, and in a notification: {said}, advertised again: {bool(back)}"


def t_ble_second_iphone():
    """One that got in before advertising stopped: the newest wins, and the first is hung up on."""
    b, _ = connected()
    b.hung_up.clear()
    b.hello("B", "SecondPhone")
    welcomed = b.got("welcome")
    shown = wifi.wait_for_text("SecondPhone", 2)
    ok = fake_bluez.wait(lambda: b.hung_up == ["A"], 2)
    b.say({"type": "bye"}, "B"); b.subscribe(False)
    return bool(welcomed) and shown and ok, f"hung up on {b.hung_up}, welcomed: {bool(welcomed)}, shown: {shown}"


def t_ble_wifi_takes_over():
    b, _ = connected()
    phone = wifi.Conn(); reply = phone.welcome()
    bye = b.got("bye")
    phone.send({"type": "bye"}); phone.close(); b.subscribe(False)
    return bye == {"type": "bye"} and reply["type"] == "welcome", f"Bluetooth got {bye}"


def t_ble_power():
    b = phomic.bluez
    b.advertised()
    b.power(False)
    off = wifi.wait_for_text("Bluetooth is off in this PC's settings", 2)
    b.power(True)
    back = b.advertised()
    return off and bool(back), f"says it's off: {off}, back when it's on: {bool(back)}"


def t_ble_service_restarts():
    b, _ = connected()
    b.restart()
    back = b.advertised(8)
    b2, reply = connected()
    leave(b2)
    return bool(back) and bool(reply), f"advertised again: {bool(back)}, welcomed: {bool(reply)}"


def t_ble_pairing():
    phomic.set("RequirePairingCode", 1)
    b = phomic.bluez
    ad = b.advertised()
    b.notified.clear(); b.subscribe(); b.hello()
    missing = b.got("error")
    code = wifi.pairing_code()
    b.hello(code="0000" if code != "0000" else "1111")
    wrong = b.got("error")
    b.hello(code=code)
    right = b.got("welcome")
    leave(b)
    phomic.set("RequirePairingCode", 0)
    ok = (ad["ServiceUUIDs"][0].startswith("8e5a1c61") and missing["message"] == "This PC needs a pairing code."
          and wrong["message"] == "Wrong pairing code." and bool(right))
    return ok, f"no code: {missing['message']} wrong: {wrong['message']} right: {right and right['type']}"


def t_ble_needs_the_setting():
    """Without BlueZ's setting the row says what will happen, and is fine as soon as it's changed."""
    row = lambda: phomic.status()["bluetooth"]
    seen = []
    for text, expected in (("[GATT]\n#Client = true\n", "disconnects iPhones"), ("[GATT]\nClient = false\n", "Ready"),
                           ("[GATT]\nClient = true\n", "disconnects iPhones"),
                           ("[General]\nReverseServiceDiscovery = false\n", "Ready"), ("", "disconnects iPhones"),
                           ("[GATT]\nClient = false\n", "Ready")):
        phomic.bluez_config.write_text(text)
        seen.append(bool(fake_bluez.wait(lambda: expected in row(), 2)))
    return all(seen), f"{seen}, now: {row()}"


def t_ble_helper():
    """What the Fix button runs as root, on copies: its change is there once, nothing else moves, and it can be undone."""
    folder = phomic.folder / "helper"
    folder.mkdir()
    config, script = folder / "main.conf", folder / "helper"
    calls = folder / "calls"
    (folder / "systemctl").write_text(f'#!/bin/sh\necho "$@" >> {calls}\n')
    (folder / "systemctl").chmod(0o755)
    source = (HERE.parent / "data" / "phomic-bluetooth").read_text()
    script.write_text(source.replace("/etc/bluetooth/main.conf", str(config)))
    env = dict(os.environ, PATH=f"{folder}:{os.environ['PATH']}")
    run = lambda what: subprocess.run(["sh", str(script), what], env=env, check=True)
    real = pathlib.Path("/etc/bluetooth/main.conf")
    cases = {
        "Ubuntu's": "[General]\n#Name = x\n\n[GATT]\n#Cache = always\n\n# About it.\n#Client = true\n\n[CSIS]\n#Rank = 0\n",
        "set to true": "[GATT]\n#Client = true\nClient = true\n[CSIS]\n",
        "no such line": "[GATT]\n#Cache = always\n[CSIS]\nRank = 1\n",
        "GATT last": "[General]\nName = x\n[GATT]\n",
        "no GATT": "[General]\nName = x\n",
        "other Client": "[Other]\nClient = true\n[GATT]\n#Client = true\n",
        "empty": "",
    }
    if real.exists():
        cases["this PC's"] = real.read_text()
    failed = []
    for name, before in cases.items():
        config.write_text(before); config.chmod(0o644)
        run("fix")
        after = config.read_text()
        parsed = configparser.ConfigParser(); parsed.optionxform = str; parsed.read_string(after)
        kept = [line for line in before.splitlines() if "Client" not in line and line.strip()]
        ok = (parsed["GATT"]["Client"] == "false" and [x for x in after.splitlines() if x.strip() in kept and x.strip()] == kept
              and parsed.get("Other", "Client", fallback="true") == "true" and config.stat().st_mode & 0o777 == 0o644)
        restarts = len(calls.read_text().splitlines())
        run("fix")  # again: nothing to do, no restart
        ok = ok and config.read_text() == after and len(calls.read_text().splitlines()) == restarts
        run("undo")
        parsed = configparser.ConfigParser(); parsed.optionxform = str; parsed.read_string(config.read_text())
        ok = ok and "Client" not in (parsed["GATT"] if "GATT" in parsed else {}) and "Phomic" not in config.read_text()
        if name == "Ubuntu's":
            ok = ok and config.read_text() == before
        if not ok:
            failed.append(name)
    leftovers = sorted(x.name for x in folder.iterdir())
    return not failed and leftovers == ["calls", "helper", "main.conf", "systemctl"], \
        f"{len(cases)} files, failed: {failed or 'none'}, left behind: {leftovers}, calls: {set(calls.read_text().splitlines())}"


def t_tray_icon():
    """The icon follows the iPhone, and each of its pictures is there."""
    desktop = phomic.desktop
    names = {"off": f"{APP}-off-symbolic", "live": f"{APP}-symbolic", "muted": f"{APP}-muted-symbolic"}
    missing = [name for name in names.values() if not (HERE.parent / "data" / f"{name}.svg").exists()]
    seen = []

    def expect(state):
        before = desktop.icon_changes
        change = steps[state]
        change()
        ok = fake_bluez.wait(lambda: desktop.tray("IconName") == names[state], 2)
        seen.append(f"{state}: {bool(ok) and (desktop.icon_changes == before + 1 or state == 'off' and before == start)}")
    start = desktop.icon_changes
    phone = None

    def connect():
        nonlocal phone
        phone = wifi.Conn(); phone.welcome()
    steps = {"off": lambda: None, "live": connect, "muted": lambda: phone.send({"type": "mute", "muted": True})}
    expect("off"); expect("live"); expect("muted")
    steps["live"] = lambda: phone.send({"type": "mute", "muted": False})
    expect("live")
    steps["off"] = lambda: (phone.send({"type": "bye"}), phone.close())
    expect("off")
    return not missing and all(s.endswith("True") for s in seen), f"{seen}, missing pictures: {missing or 'none'}"


def t_alert_opens():
    """A click on the notification opens the window, and with the window in front there is none."""
    to_tray()
    phone = wifi.Conn(); phone.welcome(); time.sleep(0.5); phone.close()
    said = wifi.wait_for_alert("Lost connection to TestPhone\nThe microphone is silent until it reconnects.")
    action = next(iter(phomic.desktop.notifications.values()), {}).get("default-action", "")
    phomic.action(action.removeprefix("app."))
    opened = fake_bluez.wait(lambda: phomic.status()["window"] == "open", 3)
    phone = wifi.Conn(); phone.welcome(); time.sleep(0.5); phone.close()
    again = wifi.wait_for_alert("", 2) and wifi.wait_for_alert("Lost", 7)
    return said and action == "app.open" and bool(opened) and not again, \
        f"said: {said}, action: {action}, window opened: {bool(opened)}, said with the window in front: {again}"


def t_updates():
    """Only a newer release with a package for Linux counts, whatever else is out for Windows."""
    version = subprocess.run([phomic.program, "--version"], capture_output=True, text=True).stdout.split()[1]
    major = int(version.split(".")[0])
    page = "https://github.com/Nordohm/Phomic/releases/tag/"

    def release(tag, *files, url=page, **more):
        return dict({"tag_name": tag, "html_url": url + tag, "assets": [{"name": name} for name in files]}, **more)
    windows, linux = release(f"v{major + 3}.0.0", "Phomic-Setup.exe"), release(f"v{major + 1}.2.0", "x.exe", "phomic_amd64.deb")
    cases = [
        ([], ""), ([windows], ""), ([windows, linux], f"{major + 1}.2.0"), ([linux, windows], f"{major + 1}.2.0"),
        ([linux, release(f"v{major + 1}.10.0", "a.deb"), release(f"v{major + 1}.9.0", "a.deb")], f"{major + 1}.10.0"),
        ([release("v" + version, "a.deb"), release("v0.9.0", "a.deb")], ""),
        ([release(f"v{major + 5}.0.0", "a.deb", draft=True), release(f"v{major + 5}.0.0", "a.deb", prerelease=True)], ""),
        ([release(f"v{major + 5}.0.0", "a.deb", url="https://example.com/")], ""),
        ([release("nightly", "a.deb"), 7, {"assets": 5}, {"tag_name": None}, linux], f"{major + 1}.2.0"),
        ({"message": "API rate limit exceeded"}, ""),
    ]
    wrong = []
    for answer, expected in cases:
        phomic.stop()
        phomic.releases.write_text(json.dumps(answer))
        phomic.start()
        time.sleep(0.4)
        offered = phomic.status().get("update")
        if offered != expected:
            wrong.append((expected, offered))
    phomic.releases.write_text("[]")
    return not wrong, f"{len(cases)} answers from GitHub, wrong: {wrong or 'none'}"


GROUPS = {
    "wifi": [test for test in wifi.TESTS if test is not wifi.t_port],  # only Windows refuses ports
    "usb": [globals().get(test.__name__, test) for test in usb.TESTS] + [t_slows_down],
    "mic": [t_mic_sound, t_mic_silent, t_mic_noise, t_tray_icon, t_alert_opens, t_updates],
    "bluetooth": [t_ble_published, t_ble_welcome, t_ble_late_subscription, t_ble_audio, t_ble_buttons, t_ble_out_of_range,
                  t_ble_second_iphone, t_ble_wifi_takes_over, t_ble_power, t_ble_service_restarts, t_ble_needs_the_setting, t_ble_helper, t_ble_pairing],
}


def run(program, group, wanted):
    global phomic
    phomic = Phomic(program, group)
    usb.mux.start()
    failed = []
    for test in GROUPS[group]:
        name = test.__name__[2:]
        if wanted and not any(w in name for w in wanted):
            continue
        usb.mux.reset()
        time.sleep(1.2 if group == "usb" else 0.2)
        try:
            ok, detail = test()
        except Exception as error:  # noqa: BLE001 - report and go on
            ok, detail = False, f"{type(error).__name__}: {error}"
        if not ok:
            failed.append(name)
        print(f"{'PASS' if ok else 'FAIL'}  {group:10}{name:22} {detail}", flush=True)
    code = phomic.close()
    print(f"{'PASS' if code == 0 else 'FAIL'}  {group:10}{'closes':22} {code}", flush=True)
    return 1 if failed or code else 0


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    program, wanted = sys.argv[1], sys.argv[2:]
    if wanted:
        return run(program, wanted[0], wanted[1:])
    runs = [subprocess.Popen([sys.executable, "-I", __file__, program, group]) for group in GROUPS]
    failed = sum(process.wait() != 0 for process in runs)
    print("\nsome failed" if failed else "\nall passed")
    return failed


if __name__ == "__main__":
    sys.exit(main())
