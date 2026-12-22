#include "PhoneMessages.h"
#include "Pairing.h"

#include <json-glib/json-glib.h>

namespace phomic::protocol
{
    namespace
    {
        // A phone's message, with fields of the wrong type read as missing.
        class Fields
        {
        public:
            explicit Fields(std::string const& line) : m_parser(json_parser_new_immutable())
            {
                // json-glib wants valid UTF-8.
                if (g_utf8_validate(line.data(), static_cast<gssize>(line.size()), nullptr) &&
                    json_parser_load_from_data(m_parser, line.data(), static_cast<gssize>(line.size()), nullptr))
                {
                    JsonNode* root = json_parser_get_root(m_parser);
                    m_object = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : nullptr;
                }
            }
            ~Fields() { g_object_unref(m_parser); }
            Fields(Fields const&) = delete;
            Fields& operator=(Fields const&) = delete;

            explicit operator bool() const { return m_object != nullptr; }

            std::string Text(char const* name) const
            {
                JsonNode* node = Value(name, G_TYPE_STRING);
                return node ? json_node_get_string(node) : std::string();
            }
            double Number(char const* name, double fallback) const
            {
                if (JsonNode* node = Value(name, G_TYPE_INT64))
                {
                    return static_cast<double>(json_node_get_int(node));
                }
                JsonNode* node = Value(name, G_TYPE_DOUBLE);
                return node ? json_node_get_double(node) : fallback;
            }
            int64_t Integer(char const* name, int64_t fallback) const
            {
                JsonNode* node = Value(name, G_TYPE_INT64);
                return node ? json_node_get_int(node) : fallback;
            }
            bool Flag(char const* name) const
            {
                JsonNode* node = Value(name, G_TYPE_BOOLEAN);
                return node && json_node_get_boolean(node);
            }

        private:
            JsonNode* Value(char const* name, GType type) const
            {
                JsonNode* node = m_object ? json_object_get_member(m_object, name) : nullptr;
                return node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == type ? node : nullptr;
            }

            JsonParser* m_parser;
            JsonObject* m_object = nullptr;
        };

        // Escapes a UTF-8 string for use inside a JSON string literal.
        std::string Escape(std::string_view s)
        {
            std::string out;
            out.reserve(s.size() + 8);
            for (const char c : s)
            {
                if (c == '"' || c == '\\')
                {
                    out += '\\';
                    out += c;
                }
                else if (static_cast<unsigned char>(c) < 0x20)
                {
                    out += std::format("\\u{:04x}", static_cast<unsigned>(static_cast<unsigned char>(c)));
                }
                else
                {
                    out += c;
                }
            }
            return out;
        }

        std::string NameOr(std::string name)
        {
            return name.empty() ? std::string("iPhone") : name;
        }
    }

    Hello ParseHello(std::string const& line)
    {
        Hello hello;
        const Fields fields(line);
        if (!fields || fields.Text("type") != "hello")
        {
            return hello;
        }
        hello.valid = true;
        hello.name = NameOr(fields.Text("name"));
        hello.code = fields.Text("code");
        if (fields.Integer("version", 0) != kProtocolVersion)
        {
            hello.refusal = "The iPhone app and the PC app are different versions. Please update both.";
        }
        else if (fields.Integer("sampleRate", 0) != kSampleRate || fields.Integer("channels", 0) != 1 ||
                 fields.Integer("frameSamples", 0) != kFrameSamples)
        {
            hello.refusal = "Unsupported audio format.";
        }
        return hello;
    }

    Message ParseMessage(std::string const& line)
    {
        Message message;
        const Fields fields(line);
        const std::string type = fields ? fields.Text("type") : std::string();
        if (type == "hello" || type == "state")
        {
            message.type = type == "hello" ? Message::Type::Hello : Message::Type::State;
            message.name = NameOr(fields.Text("name"));
            message.code = fields.Text("code");
            message.muted = fields.Flag("muted");
        }
        else if (type == "ping")
        {
            message.type = Message::Type::Ping;
            message.pingId = fields.Integer("id", 0);
            message.rttMs = fields.Number("rtt", -1);
        }
        else if (type == "mute")
        {
            message.type = Message::Type::Mute;
            message.muted = fields.Flag("muted");
        }
        else if (type == "bye")
        {
            message.type = Message::Type::Bye;
        }
        return message;
    }

    std::string Welcome(std::string const& pcName, uint32_t session, uint16_t udpPort)
    {
        const std::string audio = udpPort != 0 ? std::format(R"("udpPort":{})", udpPort) : std::string(R"("transport":"usb")");
        return std::format(R"({{"type":"welcome","version":{},"name":"{}","pcId":"{}",{},"session":{}}})",
            kProtocolVersion, Escape(pcName), pairing::PcId(), audio, session);
    }

    std::string WelcomeBluetooth(std::string const& pcName)
    {
        return std::format(R"({{"type":"welcome","v":2,"name":"{}","pcId":"{}"}})", Escape(pcName), pairing::PcId());
    }

    std::string PairingError(std::string const& pcName, bool sentCode)
    {
        return std::format(R"({{"type":"error","reason":"pairing","pcId":"{}","name":"{}","message":"{}"}})",
            pairing::PcId(), Escape(pcName), sentCode ? "Wrong pairing code." : "This PC needs a pairing code.");
    }

    std::string Pong(int64_t id)
    {
        return std::format(R"({{"type":"pong","id":{}}})", id);
    }

    std::string Error(std::string_view message)
    {
        return std::format(R"({{"type":"error","message":"{}"}})", Escape(message));
    }

    std::string Switch(Source to)
    {
        return std::format(R"({{"type":"switch","transport":"{}"}})", TransportName(to));
    }

    std::string SwitchedTo(Source owner)
    {
        switch (owner)
        {
        case Source::WiFi: return "Switched to Wi-Fi.";
        case Source::Bluetooth: return "Switched to Bluetooth.";
        case Source::Usb: return "Switched to USB.";
        default: return "Another connection took over.";
        }
    }

    std::string TurnedAway(std::string const& name, bool sentCode)
    {
        return std::format("{} was turned away: {}.", name, sentCode ? "wrong pairing code" : "no pairing code");
    }

    uint32_t NewSession(std::mt19937& rng)
    {
        uint32_t session = 0;
        while (session == 0)
        {
            session = static_cast<uint32_t>(rng());
        }
        return session;
    }

    bool ParseAudio(const uint8_t* data, size_t size, Audio& audio)
    {
        if (size != kPacketBytes || std::memcmp(data, kPacketMagic, sizeof(kPacketMagic)) != 0)
        {
            return false;
        }
        std::memcpy(&audio.session, data + 4, sizeof(audio.session));
        std::memcpy(&audio.sequence, data + 8, sizeof(audio.sequence));
        std::memcpy(audio.samples, data + kPacketHeaderBytes, sizeof(audio.samples));
        int peak = 0;
        for (const int16_t sample : audio.samples)
        {
            peak = std::max(peak, std::abs(static_cast<int>(sample)));
        }
        audio.peak = static_cast<float>(peak) / 32768.f;
        return true;
    }
}
