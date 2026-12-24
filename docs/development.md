# Development

How the apps are built and how they work inside. The protocols between them are in
[protocols.md](protocols.md).

| Part | Tech | Location |
|---|---|---|
| Windows app (receiver) | WinUI 3, C++/WinRT, WASAPI, Winsock, DNS-SD, Bluetooth LE (GATT server), usbmux | [`windows/`](../windows/) |
| Linux app (receiver) | GTK 4 and libadwaita, C++, PipeWire, Avahi, BlueZ (GATT server), usbmuxd | [`linux/`](../linux/) |
| iOS app (sender) | SwiftUI, Core Audio I/O units, Network.framework, CoreBluetooth, built with [xtool](https://github.com/xtool-org/xtool) | [`ios/`](../ios/) |

## Connections

Wi-Fi, Bluetooth and USB are equals, and only one is used at a time:

- **On the iPhone:** **Wi-Fi**, **Bluetooth** and **USB** are the tabs at the bottom (Liquid Glass on iOS 26).
  Changing tab while live moves the session to the other transport, and the microphone stays on. Picking USB ends the wireless session at once; with the
  cable in, the PC reaches the iPhone through it a fraction of a second later and a new session starts.
- **On the PC:** the *Connection* card lists all three, each with its status and an on/off switch. While one is in
  use, the others show **Switch**, which asks the iPhone to move over.
- **Newest wins:** if a new connection arrives on any transport, it takes over, and the old one hangs up.
- **You pick the PC:** over Wi-Fi and Bluetooth the iPhone lists PCs in that tab, found with Bonjour on Wi-Fi
  and by each PC's Bluetooth advertisement, and only the PC you pick connects. Over USB it's the PC at the other
  end of the cable.
- **Optional pairing code:** *Require pairing code* on the PC applies to Wi-Fi and Bluetooth alike. The PC shows a
  4-digit code next to a refresh button (*New code*), and the iPhone asks for it once per PC and remembers it. A new
  code makes every iPhone ask again;
  *Settings* (gear icon) on the iPhone forgets saved codes. The code keeps strangers' phones out; it isn't
  encryption. USB doesn't ask for it: plugging the iPhone in, and its *Trust This Computer?* prompt, already show
  whose iPhone it is.
- **Buffering:** *Automatic* (default) measures how unevenly packets arrive and keeps just enough buffer to cover
  99.5% of it plus 10 ms. It grows at once when the connection gets worse, or after a dropout, and shrinks one
  step at a time after 10 s of calm. It stays between 20 ms (30 ms on Bluetooth) and 200 ms. The fixed choices
  are 30, 60 and 120 ms; on Bluetooth they never go below 60 ms.

## Making it show up as a microphone in Windows

Windows only lets **kernel audio drivers** create recording devices; there is no user-mode API for a
virtual microphone, and Windows 11 only loads kernel drivers that Microsoft has signed. Phomic therefore
relies on **[VB-CABLE](https://vb-cable.com)**, a Microsoft-signed virtual audio cable by VB-Audio. It's
donationware, and all participations are welcome. Phomic plays the iPhone's audio into one end of the cable,
and other apps record from the other end.

Phomic doesn't ship VB-CABLE: people install it from VB-Audio themselves, so Phomic doesn't redistribute VB-Audio's
software (see [`windows/third_party/README.md`](../windows/third_party/README.md)). The PC app guides through it from
its banner:

1. **Get VB-CABLE:** opens VB-Audio's download page. Unzip the download, run `VBCABLE_Setup_x64.exe` as
   administrator and click *Install Driver*. Sometimes Windows wants a restart before the device appears; Phomic
   notices it by itself.
2. **Set up:** applies Windows' own per-device settings (the same as *Settings › Sound › Rename / Don't allow*).
   No admin rights are needed:

   | VB-CABLE endpoint | Becomes | Why |
   |---|---|---|
   | CABLE Output (recording) | **Phomic** | the only one left: pick it as the microphone in Discord, Teams, OBS and so on |
   | CABLE Input (playback) | renamed "Phomic (internal)", **disabled** | Phomic writes into the driver directly (below) |
   | CABLE In 16 Ch (playback) | **disabled** | unused |

**How Phomic plays into a disabled device:** the PC app doesn't go through a Windows playback endpoint at all.
`CableOutput` opens VB-CABLE's render pin with kernel streaming. VB-CABLE is a WaveRT driver, so the
driver maps its cyclic audio buffer into Phomic's process, and Phomic writes 20 ms ahead of the driver's play
position. A playback endpoint can be disabled while its driver pin keeps working. This was measured
with the endpoint disabled: the audio arrives on "Phomic" bit-exact in level and frequency. It also skips one
buffering stage in the Windows audio engine. Under *Play the iPhone's audio into*, the first option, **Phomic
microphone**, is this direct path. Your speakers are still listed if you want to listen in.

Apps that show the driver name will list it as "Phomic (VB-Audio Virtual Cable)"; the driver label can't be
changed without modifying the signed package. To undo step 2 (original names, both playback endpoints enabled),
run `Phomic.exe --restore-microphone`, from an administrator prompt if Windows asks for one.

Open-source virtual audio drivers such as Scream and VirtualDrivers' Virtual Audio Driver aren't an
alternative: on Windows 11 they only load in Test Mode. A dedicated Phomic driver would need Microsoft's
signature, which requires a paid EV code-signing certificate.

## Windows app

Requirements: Visual Studio 2026 with the *WinUI application development* (C++) workload, and
[Rust](https://rustup.rs) for the noise suppression (`rustup-init.exe --profile minimal`; the MSVC toolchain, the
default). You don't need to create a project in Visual Studio; it's already in `windows/`.

- Open `windows/Phomic.slnx` and press F5, **or** build from a terminal:

  ```bash
  msbuild windows/Phomic.slnx -t:restore -p:RestorePackagesConfig=true
  msbuild windows/Phomic.slnx -p:Configuration=Release -p:Platform=x64
  ```

- The output is unpackaged and self-contained: `windows/x64/Release/Phomic/` holds `Phomic.exe` plus the
  Windows App SDK runtime, and you can copy that folder anywhere. Nothing needs installing or signing.
- **A release:** `powershell -ExecutionPolicy Bypass -File windows/build-release.ps1` builds Release and writes
  `windows/release/Phomic-Setup-<version>.exe` and `Phomic-<version>-portable.zip` (no debug symbols). It needs
  [Inno Setup 7](https://jrsoftware.org/isdl.php). The version lives in `windows/Phomic/Version.h` (exe version info,
  *Show details*, the line at the bottom of the window and the installer all take it from there). The installer
  script is `windows/installer/Phomic.iss`:
  per-user install, Start-menu shortcut. The uninstaller closes a running Phomic from that folder (`Phomic.exe
  --quit`: like *Quit* in the tray menu, ended after 5 s if need be), gives VB-CABLE its names back, deletes the
  settings, and finally asks whether to remove VB-CABLE too (default no; it opens VB-Audio's setup, which needs
  admin rights). It takes `/KEEPSETTINGS=1` and `/KEEPMICROPHONE=1` (which also skips that question).
- On first launch, Windows Firewall asks whether Phomic may accept connections. Allow it on **private
  networks**. Phomic listens on **TCP and UDP port 50505**. A no makes block rules for that path and Windows
  doesn't ask again: the Wi-Fi row then says the firewall blocks iPhones, and **Allow** fixes it after a UAC
  prompt (Phomic again, elevated, with `--allow-firewall`: its block rules become allow rules, plus a rule named
  "Phomic" for the current kind of network if none covers it). The window rereads the rules every 10 s while it's
  open, so a fix in Windows' own settings shows too. `PHOMIC_FIREWALL_EXE=<path>` makes it check another copy's
  rules (for testing).
- Windows can set port 50505 aside for WSL, Docker or Hyper-V (`netsh int ipv4 show excludedportrange protocol=tcp`)
  and then refuses it with error 10013. Phomic takes 40505, 30505 or 20505 instead, since Windows picks those blocks
  from 49152 up. iPhones find the port through Bonjour, and *Show details* has it for connecting by address.
- Bluetooth needs no pairing. With the **Bluetooth** switch on, the PC publishes Phomic's Bluetooth service and
  waits: the iPhone connects to it, the way a phone connects to headphones. The PC never scans or retries.
- **USB** goes through Apple's USB service (*usbmux*, from the [Apple Devices](https://apps.microsoft.com/detail/9NP83LWLPZ9K)
  app, or Apple Mobile Device Support from iTunes) on `127.0.0.1:27015`. With the **USB** switch on, the PC
  watches for iPhones being plugged in and tries to connect to each one a few times a second until Phomic on it
  answers, so picking USB on the iPhone takes effect at once.
  When USB can't work, the row says why, with one button that fixes it where Phomic can (`AppleUsb.*` finds out,
  without admin rights):

  | The row says | Phomic checks | Button |
  |---|---|---|
  | Needs Apple Devices | Apple Devices isn't installed, nor Apple Mobile Device Support | **Get Apple Devices** (Microsoft Store) |
  | Waiting for Apple's USB service… | Apple Devices is installed, but nothing answers on port 27015 yet. After 20 s Phomic starts the service itself, without a window | — |
  | Apple's USB service didn't start | that didn't help either | **Open Apple Devices** (opening it starts the service) |
  | … Apple Devices is off under *Startup* | its startup task is turned off, so Phomic doesn't start it uninvited | **Start it** (then **Open Apple Devices** if that didn't help) |
  | A Windows port forward blocks Apple's USB service | a `netsh interface portproxy` rule listens on 27015 | **Copy command** (the `netsh … delete` to run as administrator) |
  | *Program* uses port 27015 | another program listens there | — |
  | Apple Mobile Device Service is stopped | only the older Apple Mobile Device Support is installed, and its service isn't running | **Get Apple Devices** |
  | Apple's USB service has lost track of the iPhone | Windows' USB device list has more iPhones than Apple's service, for 6 s. It happens when the service restarts while an iPhone is plugged in, and only plugging it in again fixes it: Windows won't let a program reset a USB device without admin rights | — (unplug, wait, plug back in) |
  | Apple's USB service can't reach the iPhone | Apple's service lists the iPhone but closes every connection to it without an answer, for 5 s (seen once, even for the iPhone's own system port) | — (plug in again; if that doesn't help, restart the iPhone) |

  If Apple's service stops during a session (Apple Devices updating, say), the session ends with that reason and
  Phomic connects again once the service is back. To start the service without a window, Phomic activates the
  background agent in the Apple Devices package (`AMPDevicesAgent`, a COM server), which starts it the way the
  Apple Devices window does. That's undocumented, hence the button as a fallback. A service started while an
  iPhone was already plugged in sometimes misses it; then the row asks to plug it in again.
- **Tray:** Phomic has a tray icon (click: open the window; right-click: *Open* / *Quit*; the tooltip shows the
  status). Its picture says whether the microphone works (since 1.4): blue while an iPhone is connected, red with a
  slash while it's muted, grey while none is connected. At the bottom of the window, both on by default (since 1.3),
  so the microphone is there when it's wanted:
  - *Keep app running in tray when closing* makes the close button hide the window. *Quit* in the tray menu
    exits.
  - *Launch app in tray when Windows starts* adds Phomic to your sign-in apps (`HKCU\…\Run`, no admin rights). It
    starts with the window hidden (`Phomic.exe --tray`). Task Manager's *Startup apps* can turn it off too.
    Phomic turns it on by itself only on its first start for a Windows user (no PC id yet): anyone who used an
    earlier version keeps what they had, since no entry may mean they turned it off.

  Starting Phomic again while it runs opens the existing window.
- **When the iPhone drops out** (since 1.4), a notification says so, because Phomic is mostly in the tray and nobody
  notices they talk on without a microphone. Only for a real loss (`Ending::Lost`): no contact for 6 s, unplugged, or a
  connection that closed without the iPhone's "bye". Not when someone hung up, on either side, or another connection
  took over. It waits 5 s first (`LossAlert.h`), since the iPhone reconnects by itself, on Wi-Fi after 2 s; and it's
  taken back when the iPhone is there again. None while Phomic's window is in front, which says it already. The
  iPhone app sends no "bye" when it's swiped away in the app switcher, so that counts as a loss too. There's no
  setting: Windows and GNOME have one for each app's notifications. On Windows it comes from the tray icon
  (`Shell_NotifyIcon`), which needs no registration; Windows shows it as a banner for some seconds and doesn't keep it
  in its notification list.
- The window is 600 logical pixels wide and never taller than its content. By itself it's at most three quarters
  of the screen's height, and the rest scrolls (as tall as the content, it filled a 1080p screen); you can pull it
  taller, up to the content. It follows the content (for example when *Show details* opens) unless you changed its
  height yourself.
- **Noise suppression** (*Off* by default, `Denoiser.h`) takes background noise out and keeps the voice, what the
  iPhone's Voice Isolation does, but on the PC: the iPhone sends its microphone unprocessed (its live screen warns
  when Mic Mode isn't *Standard*). It runs on the audio thread before automatic gain, so gain measures what's left
  of the background. Two neural networks for 48 kHz speech to choose from, and the caption under the choice says
  what it costs:

  | | *Light*: [RNNoise](https://github.com/xiph/rnnoise) 0.2 | *Strong*: [DeepFilterNet](https://github.com/Rikorose/DeepFilterNet) 3 |
  |---|---|---|
  | Delay with VB-CABLE | 30 ms | 40 ms |
  | CPU (i5-8600K, one core) | about 1.5 % | about 5 % |
  | Hiss (-34 dBFS) | to -125 dBFS | to silence |
  | Clicks like typing (-38 dBFS) | 17 dB down | 28-30 dB down |

  Both models take 10 ms blocks and have 20 ms (RNNoise) or 30 ms (DeepFilterNet) of delay of their own;
  VB-CABLE takes smaller blocks, so 10 ms more for collecting a block. The rows below the delay were measured with
  synthetic speech, hiss and clicks, which says little about how it sounds: on a real microphone, typing is the
  hard case, and DeepFilterNet does it clearly better. Each model is made the first time it's chosen; DeepFilterNet
  takes about 0.3 s to load, so on a thread of its own, and the sound goes through as it is until then.

  **+20 dB into the model and back out** (`Denoiser.h`), for both: the iPhone's raw microphone can be very quiet,
  and both do worse then. DeepFilterNet doesn't hear frames under -70 dBFS and lost the quieter half of speech at
  about -55 dBFS; RNNoise keeps the voice but takes less noise out. With the gain, speech from -2 to -72 dBFS comes
  out whole with both, and RNNoise takes about 20 dB more noise out.

  One setting of DeepFilterNet's differs from libDF's, because the voice came out wrong without it:
  - **Both stages on every frame** (`DeepFilter/src/lib.rs`): libDF skips its second stage, which does the
    frequencies under 5 kHz, when it estimates the SNR at over 20 dB, and the first stage alone garbles the voice.
    In a quiet room it switches back and forth.

  RNNoise is plain C: `third_party/rnnoise/rnnoise.vcxproj` builds it into a static library. DeepFilterNet is in
  Rust: `windows/DeepFilter` is a small library around DeepFilterNet (`third_party/deepfilternet`) with the
  model built in and a C interface (`DeepFilter.h`) that returns errors instead of ending the program.
  `Phomic.vcxproj` runs `cargo build --release --locked` on it before it links, also for Debug builds, since the
  model has to keep up with the audio; the first build takes a few minutes. After `Cargo.lock` changes, run
  `python windows/DeepFilter/licenses.py`: it writes the licenses of the Rust crates compiled in
  (`THIRD-PARTY.txt`, shipped in `licenses/deepfilternet/`).
- **Gain:** the iPhone sends its microphone raw, which is quiet, and how quiet depends on the voice, the distance
  and the Mic Mode. *Automatic gain* (on by default, `AutoGain.h`) keeps speech at an even level, about -23 dBFS:
  it tracks the room's background noise, counts what's clearly above it as speech, turns down quickly when that's
  too loud and up slowly, and holds still in pauses, so the background doesn't swell up when nobody talks (0 to
  +30 dB; it starts where it was last time). Turn it off to set *Gain* yourself (-12 to +30 dB, 0 = as the iPhone
  sends it). Either way a limiter keeps the result under -1 dBFS: loud parts are turned down for a moment instead
  of clipping, and the level shows *limiting* while it does.
- **Updates:** shortly after starting and then twice a day, Phomic asks GitHub for its releases, and looks at the
  newest one that has an installer for Windows (since 1.4; before, at GitHub's latest one, whatever was in it: so a
  release for Linux alone mustn't be marked as the latest while people still use 1.3). If that's newer, a banner at
  the top offers it; closing it hides it until the next version. *Update* downloads the release's installer (only from
  Phomic's own releases), checks it against the SHA-256 GitHub lists for it, runs it with `/SILENT /RESTARTPHOMIC=1`
  (a small progress window; Setup closes Phomic and starts the new one) and quits. The next check (15 s after the new
  one starts) deletes the downloaded installer from the temp folder. A copy not set up by the installer (no
  `unins000.exe` next to it, like the portable zip) gets *Download*, which opens the release page. For testing,
  `PHOMIC_UPDATE_URL` points the check at another URL (a list of releases), and `PHOMIC_UPDATE_DRY_RUN=1` stops before
  running the installer.
- *Show details* under *Connection* lists the stream (link, audio format, packets and loss, buffer,
  interruptions) while an iPhone is connected, and this PC's name, addresses, port and Bluetooth state.
- *Give feedback* in the footer opens a new issue on GitHub with the feedback form
  (`.github/ISSUE_TEMPLATE/feedback.yml`), Phomic's version and Windows' filled in. The form's `app` and `device`
  ids are what the link fills, in both apps.
- Icon: an iPhone as the capsule of a microphone, drawn on a 24-pixel grid so it stays readable at taskbar size.
  Windows shows it in two forms: white on a blue squircle like the iPhone app (`PhomicTile.ico`: Explorer, Start,
  taskbar, Alt+Tab, the installer) and the glyph alone (`Phomic.ico`: title bar and tray; `PhomicMuted.ico` and
  `PhomicOff.ico` are the tray's other two). Source: `windows/Phomic/Assets/Phomic.svg`, in two groups (`phone` and
  `stand`); `python make-icons.py` makes the `.ico` files, `PhomicTile.svg`, the Linux app's symbolic icons and the
  iPhone icon's layers from it (see *The icon* under the iOS app).

- **Tests** (`windows/tests/`, Python 3, nothing to install) play the iPhone against the running PC app on the
  same computer, and read its window through UI Automation:
  - `python -I windows/tests/fake_iphone_wifi.py` runs the Wi-Fi protocol: refusals (version, audio format,
    pairing code), the hello timeout, ping, audio and mute, bye, lost contact, newest wins, *Disconnect*,
    *Switch*, and automatic gain settling on speech-like audio.
  - `python -I windows/tests/fake_usbmux.py` stands in for Apple's USB service with fake iPhones: start Phomic with
    the environment variable `PHOMIC_USBMUX_PORT=27115` (and USB on) and it talks to the fake instead. It covers
    retries and how fast a listening iPhone is picked up, bad data, unplugging, Wi-Fi and USB taking over from each
    other, and Apple's service going away and coming back.

  - `python -I windows/tests/fake_releases.py <Phomic.exe>` stands in for GitHub: which releases Phomic offers as an
    update. It starts Phomic itself.

  The first two take test names to run only some. They take over the PC app's connection while they run. On a PC without
  Bluetooth or Apple Devices, or with the firewall in the way, *switch_button*, *switch_here* and *service_gone* fail:
  what they look for isn't in the window then.

Code map:

| File | What it does |
|---|---|
| `StreamServer.*` | Wi-Fi: TCP control + UDP audio on one background thread (`WSAPoll`), Bonjour registration via `DnsServiceRegister` |
| `BluetoothReceiver.*` | Bluetooth LE: GATT server and its advertisement (iPhones connect to it), Opus decode and loss concealment |
| `UsbReceiver.*` | USB: watches Apple's usbmux service for plugged-in iPhones and connects to Phomic on them through the cable |
| `AppleUsb.*` | Finds out why USB can't work: Apple Devices installed and on at startup, who holds port 27015, iPhones Windows sees |
| `Firewall.*` | Whether Windows Firewall lets iPhones reach Phomic on the current network, and the fix (run elevated) |
| `Adpcm.h`, `Resampler.*` | Fallback IMA-ADPCM decoder; polyphase windowed-sinc upsampler (24/16 kHz → 48 kHz) |
| `SourceArbiter.h` | Decides whether Wi-Fi, Bluetooth or USB feeds the audio pipeline |
| `JitterBuffer.*` | Reorders packets, hides loss, absorbs jitter (fixed or Auto), and corrects phone/PC clock drift by resampling ±0.5% |
| `CableOutput.*` | Direct kernel-streaming (WaveRT) output into VB-CABLE's driver pin, so its playback endpoints can stay disabled |
| `VirtualMic.*` | Finds VB-CABLE's endpoints (grouped per cable device), renames/disables them, launches VB-CABLE's installer |
| `AudioOutput.*` | Event-driven WASAPI shared-mode playback (for listening on real speakers), device list, hot-plug watcher |
| `AutoGain.h`, `Limiter.h` | Automatic gain; applying the gain and keeping the result under -1 dBFS |
| `Denoiser.h`, `DeepFilter.h` | Noise suppression: RNNoise or DeepFilterNet in 10 ms blocks, and the C interface to `windows/DeepFilter` |
| `MainWindow.*` | UI, including the update check |
| `App.xaml` | Shared styles, and a CheckBox template with a plain check mark (WinUI's animated one sometimes showed a stray "-") |
| `LossAlert.h` | When to say that the iPhone is gone |
| `TrayIcon.*`, `Startup.h` | Tray icon, its menu and notifications; *Start with Windows* (Run key) |
| `Settings.*` | Preferences in `HKCU\Software\Phomic` |

## Linux app

The Windows app's features in a GNOME window, from its own code. The two share what doesn't touch the system: the
jitter buffer, resampler, automatic gain, limiter, noise suppression and the lost-iPhone alert's timing
(`windows/Phomic/`), and Opus, RNNoise and DeepFilterNet (`windows/third_party/`). Meson compiles those from where
they are; `pch.h` leaves Windows' headers out on Linux. The version is the Windows app's too (`Version.h`).

Requirements (Ubuntu 26.04):

```bash
sudo apt install --no-install-recommends g++ meson pkgconf cargo libadwaita-1-dev libpipewire-0.3-dev libjson-glib-dev
```

- **Build and run:** `meson setup linux/build linux`, `ninja -C linux/build`, `linux/build/phomic`. The first build takes
  a few minutes (DeepFilterNet); Cargo downloads its crates.
- **Package:** `sh linux/build-deb.sh` writes `linux/release/phomic_<version>_<architecture>.deb`. It needs `dpkg-dev`
  as well, and runs on the Ubuntu version it was built on and later ones.
- **The microphone** (`Microphone.*`) is a PipeWire source named *Phomic*. Any program may make one, so there's no
  driver and nothing to set up. It's there while Phomic runs. PipeWire only asks for sound while an app records;
  otherwise, while an iPhone streams, a thread in `AudioChain` takes the sound instead, so the level, automatic gain
  and the buffer carry on.
- **Wi-Fi** is announced through Avahi. If ufw (Ubuntu's firewall) is on, the Wi-Fi row says it may block iPhones, with
  **Allow**: `ufw allow 50505`, after the administrator prompt. ufw's rules are only readable as root, so Phomic can't
  look them up; it goes by having opened the port itself, or by an iPhone having got through
  (`FirewallOpen` in the settings).
- **USB** goes through usbmuxd's socket, `/var/run/usbmuxd`. udev starts usbmuxd with the first iPhone and stops it
  with the last, so no usbmuxd isn't an error. Phomic tries each iPhone every 0.3 s for the first 15 s, then every 2 s:
  usbmuxd logs a line for each try. It lists an iPhone once *Trust This Computer?* is answered; until then
  the USB row asks for that.
- **Bluetooth** goes through BlueZ. BlueZ sends a notification to every iPhone that's connected, not to one of them, so
  the PC stops advertising while an iPhone uses it: another iPhone doesn't see it in its Bluetooth list meanwhile.
- **Bluetooth needs one of BlueZ's settings changed**, or the iPhone is cut off 3-4 s after it connects, over and
  over. When a device connects to the PC, BlueZ also starts reading from it. An iPhone only gives its battery level to
  paired devices, so BlueZ tries to pair, fails, and hangs up 2 s later ("Connection terminated by local host"). No
  program can prevent that from outside. `Client = false` under `[GATT]` in `/etc/bluetooth/main.conf` turns the
  reading off, only for devices that connect to the PC; headphones and mice, which the PC connects to, aren't affected.
  While it's missing, the Bluetooth row says so, with **Fix**: `data/phomic-bluetooth` makes the change as root and
  restarts Bluetooth, after an administrator prompt with a text of its own (the `.policy` file). Removing the package
  undoes a change Phomic made. Found with BlueZ 5.85 on Ubuntu 26.04 and an iPhone, 22 Dec 2026. Run from the build
  folder, Phomic has no **Fix** button: the helper has to be installed.
- **Closing the window** ends the window, not Phomic (a setting, as on Windows). The tray icon is a
  StatusNotifierItem, which Ubuntu shows; GNOME by itself has no tray, and Phomic then runs without an icon. Panels
  paint it in their own colour, so its three pictures differ in shape: as it is, with a slash (muted) and faint (no
  iPhone). Opening Phomic again brings the window back. *Launch at login* is an entry in `~/.config/autostart`, on by
  default.
- **Settings** are in `~/.config/phomic/settings.ini`, under the Windows app's names.
- **Command line:** `phomic --tray` starts it without a window, `--quit` closes it, and `--status` prints what it's
  doing as JSON.
- **Updates:** Phomic asks GitHub as the Windows app does, and offers *Download* (the release page) for the newest
  release with a `.deb`, if it's newer. A release for Windows alone is no update here.
- **Tests:** `python3 -I linux/tests/run_tests.py linux/build/phomic`. The fake iPhones are the Windows app's
  (`windows/tests/`), plus a fake BlueZ, a fake desktop that collects notifications, and recordings from the
  microphone. Phomic runs with a session bus, settings, ports and a (Broadway) display of its own, so nothing opens on
  the screen. `PHOMIC_PORT`, `PHOMIC_USBMUX_PORT`, `PHOMIC_BLUEZ_CONFIG` and `PHOMIC_UPDATE_FILE` are what make that
  possible.

| File | What it does |
|---|---|
| `Engine.*` | Everything but the window: the connections, the audio and the settings they follow |
| `Microphone.*`, `AudioChain.*` | The PipeWire source; noise suppression, gain and limiter on the way to it |
| `WifiServer.*`, `Discovery.*` | Wi-Fi: TCP control and UDP audio on one thread; the announcement through Avahi |
| `UsbLink.*` | USB: watches usbmuxd for iPhones and connects to Phomic on them |
| `BluetoothLink.*` | Bluetooth LE: the GATT service and its advertisement in BlueZ, Opus decoding |
| `PhoneMessages.*`, `Pairing.h` | The iPhone's messages; this PC's id and the pairing code |
| `Window.*`, `Tray.*` | The window; the tray icon, its pictures and its menu |
| `System.*`, `Config.*` | Launching at login, the firewall, BlueZ's setting, the update check; the settings file |
| `main.cpp` | The application: command line, one running copy, actions, opening and closing the window |

## iOS app

To build it yourself:

Built with [xtool](https://github.com/xtool-org/xtool): `ios/` is a SwiftPM package (`Package.swift`) plus
`xtool.yml`, not an Xcode project. Install xtool (see its README), then in `ios/`:

```bash
xtool dev            # build, sign, install and launch on the connected iPhone
xtool dev build      # just compile (unsigned)
```

- **On a Mac,** xtool uses Xcode's iOS SDK. It can also generate an Xcode project
  (`xtool dev generate-xcode-project`) if you'd rather work in Xcode. xtool runs on Linux and Windows too, but
  there it needs the iOS SDK extracted from Xcode, and Apple's Xcode license only allows that SDK on Apple
  computers.
- **SDK version:** on Linux, xtool's link records the deployment target (18.0) as the SDK version, and iOS then
  shows the app as if it were built for iOS 18 (no Liquid Glass). The block at the end of `Package.swift` hands
  clang xtool's iPhoneOS SDK as `-isysroot`, so it reads the real version from the SDK at every link.
- **App ID:** `io.github.nordohm.Phomic` (`xtool.yml`). An App ID belongs to one developer team, so change it to
  your own before you build. With a free Apple account, xtool's signature lasts 7 days, so run `xtool dev` again
  after that; a paid developer account makes it last a year.

iOS asks for **Microphone**, **Local Network** (Wi-Fi) and **Bluetooth** (only when you use it) access.

- **Wi-Fi:** tap your PC in the *Wi-Fi* tab, or use *Connect by Address* with an address from *Show details*
  under *Connection* in the PC app.
- **Bluetooth:** pick the *Bluetooth* tab and tap your PC. The iPhone connects
  to that PC only. If the link drops, iOS keeps a pending connection and reconnects as soon as the PC is back in
  range, also with Phomic in the background.
- **USB:** pick the *USB* tab and plug the iPhone into the PC. While Phomic is on screen the iPhone waits, and the
  PC connects to it through the cable; once connected it carries on with the screen locked. Unplugging pauses the session
  and plugging back in resumes it.
- **Pairing code:** a lock icon marks PCs that require one. Phomic asks for it the first time, or again after a *New code*.
  *Settings* (gear icon) lists them under *Paired PCs*: swipe one to forget it, or *Forget All PCs*.
- **No PC yet:** after 5 s without a PC (on the USB tab at once, while waiting), a card where the PCs would be,
  *Get Phomic for PC*, opens nordohm.com/Phomic (`GetPCAppCard`).
- **Errors** ("Another connection took over on the PC.") come down like a notification, just under the top bar so
  the gear stays free, on every tab and the live screen (`ErrorBanner`, fed by `MicController.lastError`). Swipe
  one up or close it; the next attempt to connect clears it too. Two things that went wrong in the background
  don't show: when iOS won't start the audio there, the session carries on and the audio starts again once
  Phomic is on screen; and when Bonjour drops the search for PCs (DefunctConnection), it starts over, with an
  error only after three tries in a row.
- **Feedback:** *Give Feedback* in *Settings* opens a new issue on GitHub with the feedback form
  (`.github/ISSUE_TEMPLATE/feedback.yml`), the app's version and the iPhone's iOS version and model filled in.
- **Version:** at the bottom of *Settings*, read from the app's Info.plist, so it's always the installed one
  (`MARKETING_VERSION` on App Store builds).
- **Updates:** when the App Store has a newer version, the list of PCs shows a card that opens it (Phomic asks
  Apple's lookup service when it comes on screen, at most every 6 hours). Closing the card hides it until the next
  version.
- **Mute:** the big button is green when live and red when muted; while live, the screen glows green from the button outwards with your voice, warming through yellow and orange to red as the sound nears full scale, and fades to a still red when muted. Switching the microphone on or off runs off the main thread, so the button animates without stutter. Muting fully releases the microphone (the
  orange dot disappears). Phomic keeps silent, mixable playback
  running so iOS doesn't suspend it, and your music isn't interrupted.
- **Processing:** Phomic records the microphone raw (RemoteIO, measurement mode, no automatic gain) and adds no
  processing of its own: what processing there is belongs on the PC. The iPhone's **Mic Mode** is set per app in
  Control Center, and in a recording app like Phomic *Standard* keeps everything (iOS offers *Wide Spectrum* only
  in call apps such as FaceTime, where *Standard* is processed for calls). Apps can only read it, not set it, and
  there's no way to opt out of it (no API or Info.plist key in the iOS 27.2 SDK). So while live, if it's anything
  but *Standard* (`AVCaptureDevice.activeMicrophoneMode` and `preferredMicrophoneMode`, read once a second), the
  live screen shows a warning that can't be closed, *Voice Isolation is on*, with *Turn Off*: it opens the system's
  Mic Mode menu, which only opens while the microphone records. *Automatic* has no value of its own in the SDK:
  with it chosen, both read *Standard*, so it gets no warning. Instead, the first time live with Mic Mode reading
  *Standard*, a reminder says once *Check Mic Mode: Choose Standard for unprocessed sound.*, with *Open*; closing
  it or opening Mic Mode from it puts it away for good (`micModeReminderSeen` in the app's settings).
- **Live Activity:** while connected, the lock screen and Dynamic Island show *Live* (green), *Muted* (red) or
  *Reconnecting…*, with the PC's name and Wi-Fi, Bluetooth or USB. Swiping Phomic away in the app switcher ends it.
  (It has no stale date: iOS rations Live Activity updates from apps in the background and drops the rest, so a
  renewed stale date didn't always arrive, and a running Phomic showed as stopped.) Tap the microphone to mute or unmute without
  opening Phomic; tap elsewhere to open it. It's a widget extension (`Sources/PhomicWidget`, `PhomicWidget-Info.plist`);
  `Sources/PhomicActivity` holds what it shows and `ToggleMuteIntent`, the button's App Intent (also in Shortcuts as
  *Toggle Mute*). It's both a `LiveActivityIntent` (runs in the app) and an `AudioRecordingIntent` (may turn the
  microphone on from the background), hence iOS 18 or later.
- **App Intents metadata:** iOS only runs an intent that the bundle's `Metadata.appintents` describes. Xcode
  generates that during every build; xtool doesn't. So `Tools/appintents-metadata.sh` generates it with
  [re-appintentsmetadataprocessor](https://codeberg.org/viraptor/re-appintentsmetadataprocessor), an open Rust
  reimplementation of Apple's tool, into `Resources/Metadata.appintents`, which `xtool.yml` copies into the app and
  the widget. The result is committed, so you only need the script after changing `ToggleMuteIntent` (it expects
  xtool's Darwin SDK and the tool; see the top of the script). Xcode builds (below) generate their own; there,
  `PhomicActivityIntents` (an `AppIntentsPackage`) is how the app and the widget include the intent.
- **Background:** streaming continues with the screen locked. After a Wi-Fi drop it retries every 2 s; after a
  Bluetooth drop iOS reconnects by itself (background mode `bluetooth-central`); over USB the PC reconnects.

### The icon

The icon is drawn in layers: `ios/Resources/AppIcon.icon`, in Icon Composer's format (the phone and the stand as
an SVG each, the background as a fill, and `icon.json` that says how they're stacked and that they're glass).
Layers are what give an icon Liquid Glass of its own in every look the Home Screen has; a single flat picture
becomes a pale pane in the clear and tinted looks. The SVGs are made by `python make-icons.py` from the drawing
the Windows app uses; `icon.json` was written by hand, not in Icon Composer (a Mac app). Apple doesn't publish
its format; others have worked it out ([a schema](https://github.com/giginet/apple-icon-composer-skill),
[a reference](https://github.com/peterpoliwoda/icon-composer-template)).

Only Xcode's `actool` can build an `.icon` into what an app carries, `Assets.car`:

- **The App Store build** gets it from Xcode: the project has the `.icon` among its resources. For iOS 18 Xcode
  also makes flat pictures from it.
- **xtool's builds** can't build it, and xtool itself only takes a flat picture (`iconPath`). So the built files
  are kept in the repo: `ios/Resources/Assets.car` and `ios/Resources/AppIcon60x60@2x.png` (the plain picture
  for where the layers aren't read). `xtool.yml` copies them into the app and `Phomic-Info.plist` names them
  (`CFBundleIcons`).

After changing the icon: push, wait for [`.github/workflows/icon.yml`](../.github/workflows/icon.yml) (it runs
when `ios/Resources/AppIcon.icon` changes, on any branch), download its artifact `app-icon`, and put its
`Assets.car` and `AppIcon60x60@2x.png` in `ios/Resources/`.

### App Store builds (no Mac needed)

App Store Connect only takes apps built with Xcode, and Xcode only runs on a Mac, so GitHub's Macs do it:
[`.github/workflows/ios.yml`](../.github/workflows/ios.yml) (*Actions › iOS app › Run workflow*) turns the package
into an Xcode project ([`ios/Xcode/project.yml`](../ios/Xcode/project.yml), with
[XcodeGen](https://github.com/yonaskolb/XcodeGen)) and builds it. With **Upload** off it only checks that it builds;
with it on, it signs the app and uploads it to App Store Connect, where it appears under TestFlight. The build
number is the workflow's run number + 10. The App Store build is iPhone-only; iPads run it as an iPhone app.

One-time setup for uploads (needs the paid Apple Developer Program):

1. developer.apple.com › *Identifiers*: register `io.github.nordohm.Phomic` and
   `io.github.nordohm.Phomic.PhomicWidget` as App IDs (no capabilities needed).
2. Run `bash ios/Tools/app-store-signing.sh csr` (Git Bash works). Upload the `request.csr` it makes under
   *Certificates › + › Apple Distribution*, download the `.cer`, then run
   `bash ios/Tools/app-store-signing.sh p12 <the .cer>`.
3. *Profiles › + › App Store Connect*: one profile per App ID, with that certificate. Download both, then run
   `bash ios/Tools/app-store-signing.sh profiles <app profile> <widget profile>`.
4. App Store Connect: create the app with bundle ID `io.github.nordohm.Phomic`. Under *Users and Access ›
   Integrations*, create an API key (role *App Manager*) and download its `AuthKey_<key ID>.p8`.
5. Run `bash ios/Tools/app-store-signing.sh secret <the AuthKey .p8> <issuer ID>`. It packs the certificate, both
   profiles and the API key into `~/phomic-signing/secret.txt`. On GitHub › *Settings › Secrets and variables ›
   Actions*, add it as the one secret `APPLE_SIGNING`. Keep `~/phomic-signing` private.

The workflow keeps the certificate's name, the team ID and the key IDs out of its log. The App Store version is
`MARKETING_VERSION` in `ios/Xcode/project.yml`. The product page's text and images are in
[`appstore/`](../appstore/metadata.md).

Code map: `MicController.swift` (state, lifecycle, pairing codes), `AudioCapture.swift` (Core Audio I/O,
real-time ring buffer, framing), `StreamClient.swift` (Wi-Fi, and USB once connected), `UsbListener.swift` (waits for
the PC over USB), `BluetoothLink.swift` (connects to the PC over Bluetooth),
`BluetoothScanner.swift` (finds PCs over Bluetooth), `BluetoothAudio.swift` (Opus encoder; ADPCM fallback),
`ServerBrowser.swift` (Bonjour), `WireProtocol.swift`, `ContentView.swift` (all screens, including Settings),
`LiveActivityController.swift` (the Live Activity), `UpdateCheck.swift` (newer version on the App Store?),
`Acknowledgements.swift` (the Opus license notice). `Sources/COpus` builds libopus.
