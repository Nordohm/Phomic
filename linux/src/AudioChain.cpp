#include "AudioChain.h"

namespace phomic
{
    namespace
    {
        // The microphone counts as idle when nothing has asked for sound this long.
        constexpr uint64_t kIdleMs = 100;
    }

    AudioChain::AudioChain(JitterBuffer& jitter, float autoGainStartDb)
        : m_jitter(jitter), m_autoGain(autoGainStartDb), m_appliedGainDb(autoGainStartDb)
    {
        m_pump = std::thread([this] { Pump(); });
    }

    AudioChain::~AudioChain()
    {
        {
            std::lock_guard guard(m_pumpLock);
            m_stop = true;
        }
        m_pumpWake.notify_all();
        m_pump.join();
        if (m_strongLoader.joinable())
        {
            m_strongLoader.join();
        }
        delete m_light.load();
        delete m_strong.load();
    }

    void AudioChain::Render(float* out, uint32_t frames)
    {
        m_lastRender.store(Now(), std::memory_order_relaxed);
        std::lock_guard guard(m_renderLock);
        Process(out, frames);
    }

    void AudioChain::Process(float* out, uint32_t frames)
    {
        m_jitter.Read(out, frames);

        Denoiser* denoiser = nullptr;
        switch (m_noiseSuppression.load(std::memory_order_relaxed))
        {
        case Light: denoiser = m_light.load(std::memory_order_acquire); break;
        case Strong: denoiser = m_strong.load(std::memory_order_acquire); break;
        default: break;
        }
        if (denoiser && denoiser != m_lastDenoiser)
        {
            denoiser->Reset();
        }
        m_lastDenoiser = denoiser;
        if (denoiser)
        {
            denoiser->Process(out, frames);
        }

        float gain = 1.f;
        if (m_autoGainOn.load(std::memory_order_relaxed))
        {
            m_autoGain.Process(out, frames);
            m_appliedGainDb.store(m_autoGain.GainDb(), std::memory_order_relaxed);
        }
        else
        {
            gain = m_gain.load(std::memory_order_relaxed);
        }

        // The level meter shows what goes out, before the limiter, so it can say when that works.
        float peak = 0.f;
        for (uint32_t i = 0; i < frames; ++i)
        {
            peak = std::max(peak, std::fabs(out[i]));
        }
        peak *= gain;
        if (peak > m_peak.load(std::memory_order_relaxed))
        {
            m_peak.store(peak, std::memory_order_relaxed);
        }
        m_limiter.Process(out, frames, gain);
    }

    void AudioChain::SetLive(bool live)
    {
        {
            std::lock_guard guard(m_pumpLock);
            if (m_live == live)
            {
                return;
            }
            m_live = live;
        }
        m_pumpWake.notify_all();
    }

    void AudioChain::Pump()
    {
        using Clock = std::chrono::steady_clock;
        constexpr auto kBlock = std::chrono::microseconds(1000000ull * kFrameSamples / kSampleRate);
        std::array<float, kFrameSamples> discarded;
        auto next = Clock::now();
        std::unique_lock lock(m_pumpLock);
        while (!m_stop)
        {
            if (!m_live)
            {
                m_pumpWake.wait(lock);
                next = Clock::now();
                continue;
            }
            next += kBlock;
            if (next < Clock::now() - std::chrono::milliseconds(200))
            {
                next = Clock::now(); // the PC slept, say: don't catch up
            }
            m_pumpWake.wait_until(lock, next);
            if (m_stop || !m_live)
            {
                continue;
            }
            lock.unlock();
            if (Now() - m_lastRender.load(std::memory_order_relaxed) > kIdleMs)
            {
                if (std::unique_lock render(m_renderLock, std::try_to_lock); render)
                {
                    Process(discarded.data(), kFrameSamples);
                }
            }
            lock.lock();
        }
    }

    void AudioChain::SetNoiseSuppression(int choice)
    {
        if (choice == Light && !m_light.load())
        {
            m_light.store(new Denoiser(Denoiser::Strength::Light), std::memory_order_release);
        }
        if (choice == Strong && !m_strongLoader.joinable())
        {
            m_strongLoader = std::thread([this]
            {
                auto denoiser = std::make_unique<Denoiser>(Denoiser::Strength::Strong);
                if (denoiser->IsReady())
                {
                    m_strong.store(denoiser.release(), std::memory_order_release);
                }
                else
                {
                    m_strongFailed = true;
                }
            });
        }
        m_noiseSuppression = choice;
    }
}
