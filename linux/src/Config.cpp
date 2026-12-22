#include "Config.h"

#include <glib.h>
#include <glib/gstdio.h>

namespace phomic::config
{
    namespace
    {
        constexpr char kGroup[] = "Phomic";

        // Read once, written through on every change. Any thread.
        class File
        {
        public:
            static File& Get()
            {
                static File file;
                return file;
            }

            std::mutex lock;
            GKeyFile* keys = g_key_file_new();

            void Save()
            {
                gsize length = 0;
                g_autofree char* data = g_key_file_to_data(keys, &length, nullptr);
                g_mkdir_with_parents(m_folder.c_str(), 0700);
                g_autoptr(GError) error = nullptr;
                if (!g_file_set_contents_full(m_path.c_str(), data, static_cast<gssize>(length),
                                              G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error))
                {
                    g_warning("Couldn't save the settings: %s", error->message);
                }
            }

        private:
            File()
            {
                m_folder = std::string(g_get_user_config_dir()) + "/phomic";
                m_path = m_folder + "/settings.ini";
                g_key_file_load_from_file(keys, m_path.c_str(), G_KEY_FILE_NONE, nullptr);
            }

            std::string m_folder;
            std::string m_path;
        };
    }

    std::string GetString(char const* name, std::string const& fallback)
    {
        File& file = File::Get();
        std::lock_guard guard(file.lock);
        g_autofree char* value = g_key_file_get_string(file.keys, kGroup, name, nullptr);
        return value ? std::string(value) : fallback;
    }

    void SetString(char const* name, std::string const& value)
    {
        File& file = File::Get();
        std::lock_guard guard(file.lock);
        g_autofree char* old = g_key_file_get_string(file.keys, kGroup, name, nullptr);
        if (old && value == old)
        {
            return;
        }
        g_key_file_set_string(file.keys, kGroup, name, value.c_str());
        file.Save();
    }

    int GetInt(char const* name, int fallback)
    {
        const std::string text = GetString(name);
        gint64 value = 0;
        return g_ascii_string_to_signed(text.c_str(), 10, G_MININT, G_MAXINT, &value, nullptr) ? static_cast<int>(value) : fallback;
    }

    void SetInt(char const* name, int value)
    {
        SetString(name, std::to_string(value));
    }
}
