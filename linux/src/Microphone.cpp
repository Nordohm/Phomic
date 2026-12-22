#include "Microphone.h"
#include "Protocol.h"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

namespace phomic
{
    struct Microphone::Events
    {
        pw_core_events core{};
        pw_stream_events stream{};
        spa_hook coreHook{};
        spa_hook streamHook{};

        static void OnCoreError(void* data, uint32_t id, int, int result, const char* message)
        {
            if (id == PW_ID_CORE && result == -EPIPE)
            {
                static_cast<Microphone*>(data)->Fail("PipeWire, the PC's sound service, stopped.");
            }
            else
            {
                pw_log_warn("Phomic: %s", message ? message : "");
            }
        }

        static void OnState(void* data, pw_stream_state, pw_stream_state state, const char* error)
        {
            auto* self = static_cast<Microphone*>(data);
            self->m_inUse = state == PW_STREAM_STATE_STREAMING;
            if (state == PW_STREAM_STATE_ERROR)
            {
                self->Fail(std::format("PipeWire: {}", error ? error : "unknown error"));
            }
        }

        static void OnProcess(void* data)
        {
            auto* self = static_cast<Microphone*>(data);
            pw_buffer* buffer = pw_stream_dequeue_buffer(self->m_stream);
            if (!buffer)
            {
                return;
            }
            spa_data& plane = buffer->buffer->datas[0];
            if (plane.data)
            {
                uint32_t frames = plane.maxsize / sizeof(float);
                if (buffer->requested)
                {
                    frames = std::min<uint32_t>(frames, static_cast<uint32_t>(buffer->requested));
                }
                self->m_source(static_cast<float*>(plane.data), frames);
                plane.chunk->offset = 0;
                plane.chunk->stride = sizeof(float);
                plane.chunk->size = frames * sizeof(float);
            }
            pw_stream_queue_buffer(self->m_stream, buffer);
        }

    };

    Microphone::Microphone(Source source) : m_source(std::move(source))
    {
        pw_init(nullptr, nullptr);
    }

    Microphone::~Microphone()
    {
        Stop();
        pw_deinit();
    }

    bool Microphone::Start()
    {
        Stop();
        m_failed = false;
        m_events = std::make_unique<Events>();
        m_events->core.version = PW_VERSION_CORE_EVENTS;
        m_events->core.error = &Events::OnCoreError;
        m_events->stream.version = PW_VERSION_STREAM_EVENTS;
        m_events->stream.state_changed = &Events::OnState;
        m_events->stream.process = &Events::OnProcess;

        m_loop = pw_thread_loop_new("phomic-audio", nullptr);
        m_context = m_loop ? pw_context_new(pw_thread_loop_get_loop(m_loop), nullptr, 0) : nullptr;
        if (!m_context || pw_thread_loop_start(m_loop) != 0)
        {
            Fail("Couldn't start the audio thread.");
            return false;
        }

        pw_thread_loop_lock(m_loop);
        m_core = pw_context_connect(m_context, nullptr, 0);
        if (m_core)
        {
            pw_core_add_listener(m_core, &m_events->coreHook, &m_events->core, this);
            m_stream = pw_stream_new(m_core, "Phomic", pw_properties_new(
                PW_KEY_MEDIA_CLASS, "Audio/Source",
                PW_KEY_NODE_NAME, "phomic",
                PW_KEY_NODE_DESCRIPTION, "Phomic",
                PW_KEY_NODE_NICK, "Phomic",
                PW_KEY_NODE_VIRTUAL, "true",
                PW_KEY_APP_ID, kAppId,
                PW_KEY_APP_ICON_NAME, kAppId,
                PW_KEY_DEVICE_ICON_NAME, "audio-input-microphone",
                // One packet from the iPhone at a time, where the other devices in use allow it.
                PW_KEY_NODE_LATENCY, "480/48000",
                nullptr));
        }
        int result = -1;
        if (m_stream)
        {
            pw_stream_add_listener(m_stream, &m_events->streamHook, &m_events->stream, this);
            uint8_t buffer[512];
            spa_pod_builder builder = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
            spa_audio_info_raw info{};
            info.format = SPA_AUDIO_FORMAT_F32;
            info.rate = kSampleRate;
            info.channels = 1;
            info.position[0] = SPA_AUDIO_CHANNEL_MONO;
            const spa_pod* parameters[] = { spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info) };
            result = pw_stream_connect(m_stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                static_cast<pw_stream_flags>(PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS), parameters, 1);
        }
        pw_thread_loop_unlock(m_loop);
        if (result != 0)
        {
            Fail(m_core ? "PipeWire didn't accept the microphone." : "PipeWire, the PC's sound service, isn't running.");
            return false;
        }
        return true;
    }

    void Microphone::Stop()
    {
        if (m_loop)
        {
            pw_thread_loop_stop(m_loop);
        }
        if (m_stream)
        {
            pw_stream_destroy(m_stream);
            m_stream = nullptr;
        }
        if (m_core)
        {
            pw_core_disconnect(m_core);
            m_core = nullptr;
        }
        if (m_context)
        {
            pw_context_destroy(m_context);
            m_context = nullptr;
        }
        if (m_loop)
        {
            pw_thread_loop_destroy(m_loop);
            m_loop = nullptr;
        }
        m_inUse = false;
    }

    void Microphone::Fail(std::string message)
    {
        {
            std::lock_guard guard(m_errorLock);
            m_error = std::move(message);
        }
        m_inUse = false;
        m_failed = true;
    }

    std::string Microphone::LastError()
    {
        std::lock_guard guard(m_errorLock);
        return m_error;
    }
}
