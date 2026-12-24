#include "System.h"
#include "Config.h"

#include <filesystem>
#include <fstream>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>

namespace phomic
{
    namespace
    {
        // This program's own file, or its plain name when it's installed where the shell finds it.
        std::string Program()
        {
            g_autofree char* path = g_file_read_link("/proc/self/exe", nullptr);
            const std::string program = path ? path : "phomic";
            return program == "/usr/bin/phomic" ? std::string("phomic") : program;
        }

        std::string AutostartPath()
        {
            return std::format("{}/autostart/{}.desktop", g_get_user_config_dir(), kAppId);
        }

        // Runs a program as root, after the desktop's administrator prompt. `done` gets false if
        // it failed or the prompt was cancelled.
        void RunAsAdministrator(std::vector<std::string> const& command, std::function<void(bool)> done)
        {
            std::vector<char const*> arguments{ "pkexec" };
            for (std::string const& argument : command)
            {
                arguments.push_back(argument.c_str());
            }
            arguments.push_back(nullptr);
            g_autoptr(GError) error = nullptr;
            GSubprocess* process = g_subprocess_newv(arguments.data(), G_SUBPROCESS_FLAGS_STDOUT_SILENCE, &error);
            if (!process)
            {
                g_warning("Couldn't ask for an administrator: %s", error->message);
                done(false);
                return;
            }
            g_subprocess_wait_check_async(process, nullptr, [](GObject* source, GAsyncResult* result, void* data)
            {
                std::unique_ptr<std::function<void(bool)>> done(static_cast<std::function<void(bool)>*>(data));
                (*done)(g_subprocess_wait_check_finish(G_SUBPROCESS(source), result, nullptr));
                g_object_unref(source);
            }, new std::function<void(bool)>(std::move(done)));
        }
    }

    // ---------------------------------------------------------------- starting at login

    bool startup::IsEnabled()
    {
        g_autoptr(GKeyFile) file = g_key_file_new();
        return g_key_file_load_from_file(file, AutostartPath().c_str(), G_KEY_FILE_NONE, nullptr) &&
               !g_key_file_get_boolean(file, G_KEY_FILE_DESKTOP_GROUP, G_KEY_FILE_DESKTOP_KEY_HIDDEN, nullptr);
    }

    void startup::SetEnabled(bool enabled)
    {
        const std::string path = AutostartPath();
        if (!enabled)
        {
            g_unlink(path.c_str());
            return;
        }
        g_autofree char* folder = g_path_get_dirname(path.c_str());
        g_mkdir_with_parents(folder, 0700);
        g_autofree char* program = g_shell_quote(Program().c_str());
        const std::string entry = std::format(
            "[Desktop Entry]\nType=Application\nName=Phomic\nExec={} --tray\nIcon={}\nTerminal=false\n", program, kAppId);
        g_autoptr(GError) error = nullptr;
        if (!g_file_set_contents(path.c_str(), entry.c_str(), static_cast<gssize>(entry.size()), &error))
        {
            g_warning("Couldn't set Phomic to start at login: %s", error->message);
        }
    }

    // ---------------------------------------------------------------- the firewall

    bool firewall::MayBlock()
    {
        if (config::GetInt(config::kFirewallOpen, 0) != 0)
        {
            return false;
        }
        std::ifstream file("/etc/ufw/ufw.conf");
        for (std::string line; std::getline(file, line);)
        {
            if (line.starts_with("ENABLED="))
            {
                return line.find("yes") != std::string::npos;
            }
        }
        return false;
    }

    void firewall::SetOpen()
    {
        config::SetInt(config::kFirewallOpen, 1);
    }

    void firewall::Open(uint16_t port, std::function<void(bool)> done)
    {
        // TCP and UDP.
        RunAsAdministrator({ "/usr/sbin/ufw", "allow", std::to_string(port), "comment", "Phomic" },
            [done = std::move(done)](bool opened)
            {
                if (opened)
                {
                    SetOpen();
                }
                done(opened);
            });
    }

    // ---------------------------------------------------------------- Bluetooth's settings

    bool bluetooth::DropsIPhones()
    {
        // PHOMIC_BLUEZ_CONFIG: another file, for the tests.
        static const std::string path = []
        {
            const char* test = g_getenv("PHOMIC_BLUEZ_CONFIG");
            return std::string(test ? test : "/etc/bluetooth/main.conf");
        }();
        // Asked several times a second, but only read when the file has changed.
        static GStatBuf seen{};
        static bool drops = true;
        GStatBuf now{};
        g_stat(path.c_str(), &now);
        if (now.st_ino != seen.st_ino || now.st_size != seen.st_size || now.st_mtim.tv_sec != seen.st_mtim.tv_sec ||
            now.st_mtim.tv_nsec != seen.st_mtim.tv_nsec)
        {
            seen = now;
            g_autoptr(GKeyFile) file = g_key_file_new();
            g_key_file_load_from_file(file, path.c_str(), G_KEY_FILE_NONE, nullptr);
            const auto off = [&file](char const* group, char const* key)
            {
                g_autoptr(GError) error = nullptr;
                return !g_key_file_get_boolean(file, group, key, &error) && !error;
            };
            // Both are on unless the file says otherwise, and either one off is enough.
            drops = !off("GATT", "Client") && !off("General", "ReverseServiceDiscovery");
        }
        return drops;
    }

    bool bluetooth::CanFix()
    {
        static const bool installed = g_file_test(PHOMIC_BLUETOOTH_HELPER, G_FILE_TEST_IS_EXECUTABLE);
        return installed;
    }

    void bluetooth::Fix(std::function<void(bool)> done)
    {
        RunAsAdministrator({ PHOMIC_BLUETOOTH_HELPER, "fix" }, std::move(done));
    }

    // ---------------------------------------------------------------- updates

    namespace
    {
        using Version = std::array<int, 3>;

        std::optional<Version> ParseVersion(std::string_view text)
        {
            if (text.starts_with('v'))
            {
                text.remove_prefix(1);
            }
            Version version{};
            size_t part = 0;
            bool digits = false;
            for (const char c : text)
            {
                if (c >= '0' && c <= '9' && version[part] < 100000)
                {
                    version[part] = version[part] * 10 + (c - '0');
                    digits = true;
                }
                else if (c == '.' && digits && part + 1 < version.size())
                {
                    ++part;
                    digits = false;
                }
                else
                {
                    return std::nullopt;
                }
            }
            return digits ? std::optional(version) : std::nullopt;
        }

        // GET over HTTPS; the body, or nothing if anything but 200 came back. Blocks.
        std::optional<std::string> Download(char const* host, std::string const& path)
        {
            g_autoptr(GSocketClient) client = g_socket_client_new();
            g_socket_client_set_tls(client, TRUE);
            g_socket_client_set_timeout(client, 15);
            g_autoptr(GSocketConnection) connection = g_socket_client_connect_to_host(client, host, 443, nullptr, nullptr);
            if (!connection)
            {
                return std::nullopt;
            }
            // HTTP/1.0: the answer comes in one piece, and the server closes the connection after it.
            const std::string request = std::format("GET {} HTTP/1.0\r\nHost: {}\r\nUser-Agent: Phomic\r\n"
                "Accept: application/vnd.github+json\r\n\r\n", path, host);
            GIOStream* stream = G_IO_STREAM(connection);
            if (!g_output_stream_write_all(g_io_stream_get_output_stream(stream), request.data(), request.size(),
                                           nullptr, nullptr, nullptr))
            {
                return std::nullopt;
            }
            std::string answer;
            char buffer[8192];
            gssize count = 0;
            while (answer.size() < (1 << 20) &&
                   (count = g_input_stream_read(g_io_stream_get_input_stream(stream), buffer, sizeof(buffer), nullptr, nullptr)) > 0)
            {
                answer.append(buffer, static_cast<size_t>(count));
            }
            const size_t body = answer.find("\r\n\r\n");
            const size_t status = answer.find(' ');
            if (body == std::string::npos || status == std::string::npos || answer.compare(status + 1, 3, "200") != 0)
            {
                return std::nullopt;
            }
            return answer.substr(body + 4);
        }

        struct Release
        {
            std::string version;
            std::string page;
            std::function<void(std::string, std::string)> found;
        };

        // The newest of GitHub's list of releases that has a package for Linux.
        void ReadReleases(std::string const& json, Release& newest)
        {
            g_autoptr(JsonParser) parser = json_parser_new_immutable();
            if (!json_parser_load_from_data(parser, json.c_str(), static_cast<gssize>(json.size()), nullptr))
            {
                return;
            }
            JsonNode* root = json_parser_get_root(parser);
            if (!root || !JSON_NODE_HOLDS_ARRAY(root))
            {
                return;
            }
            JsonArray* releases = json_node_get_array(root);
            for (guint i = 0; i < json_array_get_length(releases); ++i)
            {
                JsonNode* node = json_array_get_element(releases, i);
                if (!JSON_NODE_HOLDS_OBJECT(node))
                {
                    continue;
                }
                JsonObject* object = json_node_get_object(node);
                std::string version = json_object_get_string_member_with_default(object, "tag_name", "");
                const std::string page = json_object_get_string_member_with_default(object, "html_url", "");
                if (version.starts_with('v'))
                {
                    version.erase(0, 1);
                }
                bool hasPackage = false;
                if (JsonNode* assets = json_object_get_member(object, "assets"); assets && JSON_NODE_HOLDS_ARRAY(assets))
                {
                    JsonArray* array = json_node_get_array(assets);
                    for (guint j = 0; j < json_array_get_length(array); ++j)
                    {
                        JsonNode* asset = json_array_get_element(array, j);
                        hasPackage = hasPackage || (JSON_NODE_HOLDS_OBJECT(asset) &&
                            g_str_has_suffix(json_object_get_string_member_with_default(json_node_get_object(asset), "name", ""), ".deb"));
                    }
                }
                if (hasPackage && !json_object_get_boolean_member_with_default(object, "draft", FALSE) &&
                    !json_object_get_boolean_member_with_default(object, "prerelease", FALSE) &&
                    updates::IsNewer(version, newest.version.empty() ? std::string(PHOMIC_VERSION) : newest.version) &&
                    page.starts_with("https://github.com/Nordohm/Phomic/releases/"))
                {
                    newest.version = version;
                    newest.page = page;
                }
            }
        }

        // PHOMIC_UPDATE_FILE: a file with what GitHub would answer, for the tests.
        std::optional<std::string> ReleaseList()
        {
            if (const char* file = g_getenv("PHOMIC_UPDATE_FILE"))
            {
                g_autofree char* text = nullptr;
                gsize length = 0;
                return g_file_get_contents(file, &text, &length, nullptr) ? std::optional(std::string(text, length)) : std::nullopt;
            }
            return Download("api.github.com", "/repos/Nordohm/Phomic/releases?per_page=30");
        }
    }

    bool updates::IsNewer(std::string_view candidate, std::string_view current)
    {
        const auto a = ParseVersion(candidate);
        const auto b = ParseVersion(current);
        return a && b && *a > *b;
    }

    void updates::Check(std::function<void(std::string, std::string)> found)
    {
        auto* release = new Release{ {}, {}, std::move(found) };
        g_autoptr(GTask) task = g_task_new(nullptr, nullptr, [](GObject*, GAsyncResult*, void* data)
        {
            std::unique_ptr<Release> release(static_cast<Release*>(data));
            if (!release->version.empty())
            {
                release->found(release->version, release->page);
            }
        }, release);
        g_task_set_task_data(task, release, nullptr);
        g_task_run_in_thread(task, [](GTask* task, void*, void* data, GCancellable*)
        {
            if (const auto json = ReleaseList())
            {
                ReadReleases(*json, *static_cast<Release*>(data));
            }
            g_task_return_boolean(task, TRUE);
        });
    }

    std::string SystemName()
    {
        g_autofree char* name = g_get_os_info(G_OS_INFO_KEY_PRETTY_NAME);
        return name ? name : "Linux";
    }
}
