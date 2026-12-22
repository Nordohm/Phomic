#pragma once

#include "Common.h"
#include "Protocol.h"
#include "JitterBuffer.h"
#include "AutoGain.h"
#include "Denoiser.h"
#include "Limiter.h"

namespace phomic
{
    // From the jitter buffer to what apps record: noise suppression first (so automatic gain
    // measures what's left of the background), then gain, then the limiter.
    //
    // The PipeWire microphone pulls from it whenever an app records. When none does, PipeWire
    // asks for nothing, so while an iPhone streams a thread here pulls instead: the level meter,
    // automatic gain and the buffer carry on, and an app that starts recording gets sound at once.
    class AudioChain
    {
    public:
        enum NoiseSuppression { Off = 0, Light = 1, Strong = 2 };

        AudioChain(JitterBuffer& jitter, float autoGainStartDb);
        ~AudioChain();
        AudioChain(AudioChain const&) = delete;
        AudioChain& operator=(AudioChain const&) = delete;

        // The microphone's audio thread.
        void Render(float* out, uint32_t frames);

        // UI thread, all of these.
        void SetLive(bool live);
        void SetAutoGain(bool on) { m_autoGainOn = on; }
        void SetManualGainDb(int db) { m_gain = std::pow(10.f, static_cast<float>(db) / 20.f); }
        void SetNoiseSuppression(int choice);
        float AutoGainDb() const { return m_appliedGainDb; }
        // Strong couldn't be loaded.
        bool StrongFailed() const { return m_strongFailed; }
        // The highest peak since the last call: with the gain, before the limiter.
        float TakePeak() { return m_peak.exchange(0.f); }

    private:
        void Process(float* out, uint32_t frames);
        void Pump();

        JitterBuffer& m_jitter;

        // Held for one block at a time by whoever renders. The two only meet for a moment, when
        // an app starts or stops recording.
        std::mutex m_renderLock;
        AutoGain m_autoGain;
        Limiter m_limiter;
        Denoiser* m_lastDenoiser = nullptr; // the one that ran on the last block, if any

        std::atomic<bool> m_autoGainOn{ true };
        std::atomic<float> m_gain{ 1.f };
        std::atomic<float> m_appliedGainDb{ 0.f };
        std::atomic<float> m_peak{ 0.f };

        // Each model is made the first time it's chosen. Strong takes a moment to load, so on a
        // thread of its own; the sound goes through as it is until then.
        std::atomic<int> m_noiseSuppression{ Off };
        std::atomic<Denoiser*> m_light{ nullptr };
        std::atomic<Denoiser*> m_strong{ nullptr };
        std::atomic<bool> m_strongFailed{ false };
        std::thread m_strongLoader;

        std::atomic<uint64_t> m_lastRender{ 0 };
        std::mutex m_pumpLock;
        std::condition_variable m_pumpWake;
        bool m_live = false;
        bool m_stop = false;
        std::thread m_pump;
    };
}
