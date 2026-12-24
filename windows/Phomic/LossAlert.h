#pragma once

#include <cstdint>
#include <utility>

namespace phomic
{
    // How a session with an iPhone ended.
    enum class Ending
    {
        Chosen, // on the iPhone, in Phomic on the PC, or another connection took over
        Lost,   // out of reach, unplugged, or gone without a goodbye
    };

    // When to say that the iPhone is gone. Phomic mostly sits in the tray, where nobody sees the
    // window say it, and talking on without a microphone goes unnoticed. Not at once: the iPhone
    // reconnects by itself, usually within 3 s.
    class LossAlert
    {
    public:
        enum class Step
        {
            Nothing,
            Say,      // it's gone, and still is
            TakeBack, // it's back after a Say
        };
        static constexpr uint64_t kWaitMs = 5000;

        // Once per tick. `losses`: how many sessions have ended as Lost so far; `live`: an iPhone
        // is connected; `now`: in milliseconds.
        Step Tick(uint32_t losses, bool live, uint64_t now)
        {
            if (losses > m_losses)
            {
                m_sayAt = now + kWaitMs;
            }
            m_losses = losses; // less when a connection was turned off and on: it starts from 0 again
            if (live)
            {
                m_sayAt = 0;
                return std::exchange(m_said, false) ? Step::TakeBack : Step::Nothing;
            }
            if (m_sayAt == 0 || now < m_sayAt)
            {
                return Step::Nothing;
            }
            m_sayAt = 0;
            m_said = true;
            return Step::Say;
        }

    private:
        uint32_t m_losses = 0;
        uint64_t m_sayAt = 0; // 0: nothing to say
        bool m_said = false;
    };
}
