#pragma once

#include <algorithm>
#include <array>
#include <optional>

namespace dark
{

/**
    Turns taps into a tempo: the average of the last few intervals (up to four). A pause longer than `resetSeconds`
    starts a new count. Real-time safe. Dark Prowler's Tap and Dark Pride's tap tempo.
*/
class TapTempo
{
public:
    struct Limits
    {
        double minimumBpm = 40.0, maximumBpm = 240.0;
        double resetSeconds = 2.0;
    };

    TapTempo() noexcept = default;
    explicit TapTempo(Limits l) noexcept : limits(l) {}

    /** A tap at `seconds` (any monotonic clock). Returns the tempo from the second tap on. */
    std::optional<double> tap(double seconds) noexcept
    {
        if (hasLast && (seconds - last > limits.resetSeconds || seconds <= last))
            reset();

        if (hasLast)
        {
            intervals[(size_t) next % intervals.size()] = seconds - last;
            ++next;
            count = std::min(count + 1, (int) intervals.size());
        }

        last = seconds;
        hasLast = true;

        if (count == 0)
            return std::nullopt;

        double sum = 0.0;

        for (int i = 0; i < count; ++i)
            sum += intervals[(size_t) i];

        return std::clamp(60.0 * count / sum, limits.minimumBpm, limits.maximumBpm);
    }

    /** Forget the taps so far. */
    void reset() noexcept
    {
        count = 0;
        next = 0;
        hasLast = false;
    }

    const Limits& getLimits() const noexcept { return limits; }

private:
    Limits limits;
    std::array<double, 4> intervals {};
    int count = 0, next = 0;
    double last = 0.0;
    bool hasLast = false;
};

} // namespace dark
