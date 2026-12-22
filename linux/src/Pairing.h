#pragma once

#include "Config.h"

// Who this PC is, and whether iPhones need a pairing code to connect (Wi-Fi and Bluetooth
// alike). The iPhone asks for the code once per PC and remembers it; "New code" makes every
// iPhone ask again.
namespace phomic::pairing
{
    inline constexpr char kPcIdSetting[] = "PcId";
    inline constexpr char kRequiredSetting[] = "RequirePairingCode";
    inline constexpr char kCodeSetting[] = "PairingCode";

    namespace detail
    {
        inline uint32_t Random()
        {
            static std::mutex lock;
            static std::mt19937 rng{ std::random_device{}() };
            std::lock_guard guard(lock);
            return static_cast<uint32_t>(rng());
        }
    }

    // 8 hex digits, created on first use. Identifies this PC over Bluetooth, where there's no
    // network address, and lets the iPhone find the same PC on either transport.
    inline std::string PcId()
    {
        std::string id = config::GetString(kPcIdSetting);
        if (id.size() != 8)
        {
            id = std::format("{:08X}", detail::Random());
            config::SetString(kPcIdSetting, id);
        }
        return id;
    }

    inline bool Required() { return config::GetInt(kRequiredSetting, 0) != 0; }
    inline void SetRequired(bool required) { config::SetInt(kRequiredSetting, required ? 1 : 0); }

    inline std::string NewCode()
    {
        const std::string code = std::format("{:04}", detail::Random() % 10000);
        config::SetString(kCodeSetting, code);
        return code;
    }

    inline std::string Code()
    {
        const std::string code = config::GetString(kCodeSetting);
        return code.size() == 4 ? code : NewCode();
    }

    // True if a phone presenting `code` may connect.
    inline bool Accepts(std::string_view code)
    {
        return !Required() || code == Code();
    }
}
