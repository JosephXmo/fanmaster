#pragma once

#include "Config.h"

// PB0 produces two falling edges per turn. Measure whole turns so asymmetric
// spacing of the two pulses does not make a steady fan appear to oscillate.
class Tachometer {
public:
    static constexpr unsigned pulses = Config::Fan::PULSES_PER_REVOLUTION;
    static constexpr unsigned intervals = 2 * pulses;
    static constexpr uint32_t stoppedUs = 1000000;

    void edge(uint32_t now)
    {
        times[next] = now;
        next = (next + 1) % capacity;
        if (used < capacity) ++used;
    }

    void reset() { used = next = 0; }

    void expire(uint32_t now)
    {
        if (used && now - newest(0) >= stoppedUs) reset();
    }

    // False indicates an incomplete or implausible window. Hold the previous
    // RPM and skip PI integration until the window becomes usable again.
    bool read(float &rpm) const
    {
        if (!used) {
            rpm = 0;
            return true;
        }
        const unsigned count = ((used - 1) / pulses) * pulses;
        if (!count) return false;
        constexpr uint32_t minInterval = 60000000u / (Config::Fan::MAX_VALID_RPM * pulses);
        for (unsigned i = 0; i < count; ++i) {
            const uint32_t delta = newest(i) - newest(i + 1);
            if (delta < minInterval || delta >= stoppedUs) return false;
        }
        const uint32_t span = newest(0) - newest(count);
        rpm = (60000000.f * count / pulses) / span;
        return true;
    }

private:
    static_assert(pulses > 0);
    static constexpr unsigned capacity = intervals + 1;
    uint32_t times[capacity]{};
    unsigned next = 0, used = 0;
    uint32_t newest(unsigned ago) const { return times[(next + capacity - 1 - ago) % capacity]; }
};
