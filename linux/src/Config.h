#pragma once

#include "Common.h"

// Small persisted preferences: ~/.config/phomic/settings.ini, readable by this user only (it
// holds the pairing code). The names are the Windows app's.
namespace phomic::config
{
    std::string GetString(char const* name, std::string const& fallback = {});
    void SetString(char const* name, std::string const& value);
    int GetInt(char const* name, int fallback);
    void SetInt(char const* name, int value);

    inline constexpr char kManualGainDb[] = "ManualGainDb";
    inline constexpr char kAutoGain[] = "AutoGain";     // 1 = automatic gain (the default)
    inline constexpr char kAutoGainDb[] = "AutoGainDb"; // where automatic gain was when Phomic quit
    inline constexpr char kNoiseSuppression[] = "NoiseSuppression"; // 0 = off (default), 1 = Light, 2 = Strong
    inline constexpr char kBufferMode[] = "BufferMode"; // 0 = Auto, 1-3 = 30/60/120 ms
    inline constexpr char kBluetooth[] = "Bluetooth";
    inline constexpr char kWiFi[] = "WiFi";
    inline constexpr char kUsb[] = "Usb";
    inline constexpr char kCloseToTray[] = "CloseToTray"; // 1 = closing keeps Phomic running (the default)
    inline constexpr char kSkippedUpdate[] = "SkippedUpdate"; // version whose notice was closed
    inline constexpr char kFirewallOpen[] = "FirewallOpen";   // 1 = the firewall is known to let iPhones in
}
