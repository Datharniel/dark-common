#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>

namespace dark
{

/** Not NaN or infinity. Tests the bits, so a fast-math build can't optimise it away. */
inline bool isFinite(float value) noexcept
{
    return (std::bit_cast<std::uint32_t>(value) & 0x7f800000u) != 0x7f800000u;
}

/**
    NaN and infinity become silence (one from an earlier plugin would otherwise get stuck in filters, delays and
    reverbs). Returns how many samples it replaced. Real-time safe.
*/
inline int sanitise(float* samples, int numSamples) noexcept
{
    int replaced = 0;

    for (int i = 0; i < numSamples; ++i)
    {
        if (! isFinite(samples[i]))
        {
            samples[i] = 0.0f;
            ++replaced;
        }
    }

    return replaced;
}

/**
    Last line of defence before the signal leaves an app.

    - If any sample is NaN or infinite, the whole block is silenced and the caller is told, so it can reset the
      stage that produced it and flag the error.
    - Every sample is clamped to +/- ceiling, so a DSP bug can never send a full-scale burst into headphones.

    Zero latency, no allocation, no state: safe on the audio thread.
*/
class OutputGuard
{
public:
    /** About -0.1 dBFS. */
    static constexpr float defaultCeiling = 0.989f;

    explicit OutputGuard(float ceilingToUse = defaultCeiling) noexcept
        : ceiling(ceilingToUse)
    {
    }

    /** Returns true if the block contained NaN or infinity (and was silenced). */
    bool process(float* samples, int numSamples) const noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            if (! isFinite(samples[i]))
            {
                std::fill(samples, samples + numSamples, 0.0f);
                return true;
            }
        }

        for (int i = 0; i < numSamples; ++i)
            samples[i] = std::clamp(samples[i], -ceiling, ceiling);

        return false;
    }

    float getCeiling() const noexcept { return ceiling; }

private:
    float ceiling;
};

} // namespace dark
