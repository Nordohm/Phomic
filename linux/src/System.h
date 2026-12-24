#pragma once

#include "Common.h"

#include <gio/gio.h>

// What Phomic does with the rest of the desktop: starting at login, the firewall,
// Bluetooth's settings, updates.
namespace phomic
{
    namespace startup
    {
        // An entry in ~/.config/autostart that starts Phomic with its window hidden.
        bool IsEnabled();
        void SetEnabled(bool enabled);
    }

    namespace firewall
    {
        // Ubuntu's firewall (ufw) is on, and nothing yet says that it lets iPhones in. Its rules
        // are only readable as administrator, so this goes by what Phomic knows: that it opened
        // the port itself, or that an iPhone got through.
        bool MayBlock();
        void SetOpen();
        // Opens Phomic's port, after the desktop's administrator prompt. Main thread; so is `done`.
        void Open(uint16_t port, std::function<void(bool opened)> done);
    }

    namespace bluetooth
    {
        // BlueZ hangs up on iPhones a few seconds after they connect, unless its settings say
        // otherwise (data/phomic-bluetooth explains). True while they don't.
        bool DropsIPhones();
        // The helper that changes that is installed. It isn't when Phomic runs from the build folder.
        bool CanFix();
        // Changes it and restarts Bluetooth, after the administrator prompt. Main thread; so is `done`.
        void Fix(std::function<void(bool fixed)> done);
    }

    namespace updates
    {
        // Asks GitHub for Phomic's releases; `found` gets the version and page of the newest one
        // that has a package for Linux, if it's newer than this one. Releases for Windows alone
        // don't count. Main thread; so is `found`.
        void Check(std::function<void(std::string version, std::string page)> found);
        // True if `candidate` ("v1.4.0" or "1.4.0") is a later version than `current`.
        bool IsNewer(std::string_view candidate, std::string_view current);
    }

    // "Ubuntu 26.04.1 LTS", for the feedback form.
    std::string SystemName();
}
