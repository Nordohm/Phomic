# Phomic privacy policy

*Last updated: 24 December 2026*

Phomic makes your iPhone a microphone for your own Windows or Linux PC. It doesn't collect any personal data.

- **Your audio** goes straight from your iPhone to the PC you pick, over your local network (Wi-Fi),
  Bluetooth or a USB cable. It isn't sent to us or to anyone else, and Phomic doesn't record or store it.
- **No accounts, analytics, ads or tracking.** The only thing the apps ask the internet is whether there's a newer
  version of Phomic: the iPhone app asks the App Store (Apple), the PC apps ask GitHub, now and then. That request
  contains nothing about you or your audio, and Phomic stores nothing about it; like any web request, it shows the
  server your IP address. When you click *Update*, the Windows app downloads the new installer from GitHub the same
  way. (The PC apps also open web pages in your browser when you click a link in them.)
- **Feedback:** *Give feedback* (in the PC apps' window, and in the iPhone app's Settings) opens a new issue on
  GitHub in your browser, with the app's version and your system's version filled in. Nothing is sent unless you
  submit it there, and issues on GitHub are public.
- **Settings stay on your devices.** On the iPhone, Phomic keeps its own settings (for example saved pairing codes
  and whether the Live Activity is on); deleting the app removes them. On Windows, they're in the registry
  under `HKCU\Software\Phomic`; uninstalling removes them. On Linux, they're in the folder `~/.config/phomic`, which
  stays when you remove Phomic; delete it to remove them.
- **Permissions:** *Microphone* to stream it, *Local Network* to find and connect to your PC over Wi-Fi, and
  *Bluetooth* only if you use Bluetooth. USB needs no permission.

Questions: open an issue at <https://github.com/Nordohm/Phomic/issues>.
