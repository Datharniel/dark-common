#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace dark
{

/** Exact float comparison without -Wfloat-equal noise (for "did the target change?" checks). */
constexpr bool sameFloat(float a, float b) noexcept
{
    return ! (a < b) && ! (a > b);
}

/** One-pole high-pass at a few hertz: removes the DC offset some captures add. */
class DcBlocker
{
public:
    static constexpr double cutoffHz = 5.0;

    void prepare(double sampleRate) noexcept
    {
        r = std::exp(-2.0 * std::numbers::pi * cutoffHz / sampleRate);
        reset();
    }

    void reset() noexcept { x1 = y1 = 0.0; }

    void process(float* samples, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const double x = samples[i];
            const double y = x - x1 + r * y1;
            x1 = x;
            y1 = y;
            samples[i] = (float) y;
        }
    }

private:
    double r = 0.9993;
    double x1 = 0.0, y1 = 0.0;
};

/**
    Gain that glides linearly to its target in a fixed time.
    Real-time safe; like juce::SmoothedValue, but it also reports whether
    it is still moving and applies itself to a block.
*/
class SmoothedGain
{
public:
    void prepare(double sampleRate, double rampSeconds, float initialGain) noexcept
    {
        rampSamples = std::max(1, (int) std::lround(sampleRate * rampSeconds));
        current = target = initialGain;
        step = 0.0f;
        remaining = 0;
    }

    void setTarget(float newTarget) noexcept
    {
        if (sameFloat(newTarget, target))
            return;

        target = newTarget;
        remaining = rampSamples;
        step = (target - current) / (float) rampSamples;
    }

    float next() noexcept
    {
        if (remaining > 0)
        {
            // Computed from the target, not accumulated, so float rounding never drifts.
            --remaining;
            current = target - step * (float) remaining;
        }

        return current;
    }

    void apply(float* samples, int numSamples) noexcept
    {
        if (remaining == 0)
        {
            if (! sameFloat(current, 1.0f))
                for (int i = 0; i < numSamples; ++i)
                    samples[i] *= current;

            return;
        }

        for (int i = 0; i < numSamples; ++i)
            samples[i] *= next();
    }

    bool isMoving() const noexcept { return remaining > 0; }
    float getCurrent() const noexcept { return current; }
    float getTarget() const noexcept { return target; }

private:
    float current = 1.0f, target = 1.0f, step = 0.0f;
    int remaining = 0;
    int rampSamples = 1;
};

/**
    Equal-power crossfade position, from 0 (all old) to 1 (all new).
    gains() returns the old and new gains for the current sample.
*/
class EqualPowerCrossfade
{
public:
    void prepare(double sampleRate, double fadeSeconds) noexcept
    {
        length = std::max(1, (int) std::lround(sampleRate * fadeSeconds));
        position = length;
    }

    void start() noexcept { position = 0; }
    void finish() noexcept { position = length; }
    bool isActive() const noexcept { return position < length; }
    int getLengthSamples() const noexcept { return length; }

    /** Advances one sample. Returns {oldGain, newGain}. */
    std::pair<float, float> nextGains() noexcept
    {
        const float t = (float) std::min(position, length) / (float) length;

        if (position < length)
            ++position;

        const float angle = t * std::numbers::pi_v<float> * 0.5f;
        return { std::cos(angle), std::sin(angle) };
    }

private:
    int length = 1;
    int position = 1;
};

} // namespace dark
