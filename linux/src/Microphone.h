#pragma once

#include "Common.h"

struct pw_thread_loop;
struct pw_context;
struct pw_core;
struct pw_stream;

namespace phomic
{
    // The microphone other apps see: a PipeWire source named "Phomic" that lives as long as
    // this object runs. PipeWire lets any app make one, so there's no driver to install.
    class Microphone
    {
    public:
        // Fills mono 48 kHz samples; called on PipeWire's real-time thread.
        using Source = std::function<void(float* mono, uint32_t frames)>;

        explicit Microphone(Source source);
        ~Microphone();
        Microphone(Microphone const&) = delete;
        Microphone& operator=(Microphone const&) = delete;

        bool Start();
        void Stop();

        // True once PipeWire went away or refused; Start again to retry.
        bool HasFailed() const { return m_failed; }
        std::string LastError();
        // An app is recording from it.
        bool InUse() const { return m_inUse; }

    private:
        struct Events;
        friend struct Events;
        void Fail(std::string message);

        Source m_source;
        pw_thread_loop* m_loop = nullptr;
        pw_context* m_context = nullptr;
        pw_core* m_core = nullptr;
        pw_stream* m_stream = nullptr;
        std::unique_ptr<Events> m_events;
        std::atomic<bool> m_failed{ false };
        std::atomic<bool> m_inUse{ false };
        std::mutex m_errorLock;
        std::string m_error;
    };
}
