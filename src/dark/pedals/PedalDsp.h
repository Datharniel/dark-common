#pragma once

#include "dark/dsp/SmallBlocks.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

/**
    Small building blocks shared by the pedals. All real-time safe after
    prepare(): no allocation, no locks.
*/
namespace dark::pedal
{

inline float dbToGain(float db) noexcept
{
    return std::pow(10.0f, db * 0.05f);
}

inline float gainToDb(float gain) noexcept
{
    return 20.0f * std::log10(std::max(gain, 1.0e-9f));
}

/** Exponential map of 0..1 onto [low, high] (frequencies, times). */
inline float expMap(float t, float low, float high) noexcept
{
    return low * std::pow(high / low, std::clamp(t, 0.0f, 1.0f));
}

/**
    Length in beats of the delays' Sync choices ("Free", "1/2", "1/4", "1/4 dotted",
    "1/4 triplet", "1/8", "1/8 dotted", "1/8 triplet", "1/16"); 0 for Free.
*/
inline double syncBeats(int syncIndex) noexcept
{
    constexpr double beats[] { 0.0, 2.0, 1.0, 1.5, 2.0 / 3.0, 0.5, 0.75, 1.0 / 3.0, 0.25 };
    return syncIndex > 0 && syncIndex < (int) std::size(beats) ? beats[syncIndex] : 0.0;
}

/**
    A value that glides linearly to its target in a fixed time.
    The first target after prepare() is taken at once (no glide from zero).
*/
class LinearSmoother
{
public:
    void prepare(double sampleRate, double seconds) noexcept
    {
        steps = std::max(1, (int) std::lround(sampleRate * seconds));
        remaining = 0;
        current = target;
        primed = false;
    }

    void setCurrentAndTarget(float value) noexcept
    {
        current = target = value;
        remaining = 0;
        primed = true;
    }

    /** Jumps to the target (after a reset, so a re-enabled pedal starts at its settings). */
    void snap() noexcept
    {
        current = target;
        remaining = 0;
    }

    void setTarget(float value) noexcept
    {
        if (! primed)
        {
            setCurrentAndTarget(value);
            return;
        }

        if (sameFloat(value, target))
            return;

        target = value;
        remaining = steps;
        step = (target - current) / (float) steps;
    }

    float next() noexcept
    {
        if (remaining > 0)
        {
            --remaining;
            current = target - step * (float) remaining;
        }

        return current;
    }

    /** Advances `n` samples at once (for values used once per sub-block). */
    float skip(int n) noexcept
    {
        if (remaining > 0)
        {
            remaining = std::max(0, remaining - n);
            current = target - step * (float) remaining;
        }

        return current;
    }

    bool isMoving() const noexcept { return remaining > 0; }
    float get() const noexcept { return current; }
    float getTarget() const noexcept { return target; }

private:
    float current = 0.0f, target = 0.0f, step = 0.0f;
    int remaining = 0, steps = 1;
    bool primed = false;
};

/** First-order filter (topology-preserving transform), low-pass and high-pass outputs. */
class OnePole
{
public:
    void setCutoff(double sampleRate, double hz) noexcept
    {
        const double g = std::tan(std::numbers::pi * std::min(hz, sampleRate * 0.49) / sampleRate);
        coefficient = (float) (g / (1.0 + g));
    }

    void reset() noexcept { state = 0.0f; }

    float lowPass(float x) noexcept
    {
        const float v = (x - state) * coefficient;
        const float y = v + state;
        state = y + v;
        return y;
    }

    float highPass(float x) noexcept { return x - lowPass(x); }

private:
    float coefficient = 0.5f, state = 0.0f;
};

/** State-variable filter (Zavalishin/Simper TPT): stable when modulated every sample. */
class Svf
{
public:
    struct Outputs
    {
        float low, band, high;
    };

    void setup(double sampleRate, double hz, double q) noexcept
    {
        g = std::tan(std::numbers::pi * std::min(hz, sampleRate * 0.49) / sampleRate);
        k = 1.0 / std::max(0.05, q);
        a1 = 1.0 / (1.0 + g * (g + k));
    }

    void reset() noexcept { ic1 = ic2 = 0.0; }

    Outputs process(float input) noexcept
    {
        const double x = input;
        const double v1 = a1 * (ic1 + g * (x - ic2));
        const double v2 = ic2 + g * v1;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        const double high = x - k * v1 - v2;
        return { (float) v2, (float) v1, (float) high };
    }

    /** Band-pass scaled to 0 dB at its peak. */
    float bandUnity(const Outputs& o) const noexcept { return (float) k * o.band; }

private:
    double g = 0.1, k = 1.0, a1 = 1.0;
    double ic1 = 0.0, ic2 = 0.0;
};

/** Circular delay line with cubic (Hermite) interpolation. */
class DelayLine
{
public:
    void prepare(int maxDelaySamples)
    {
        int size = 16;

        while (size < maxDelaySamples + 8)
            size <<= 1;

        buffer.assign((size_t) size, 0.0f);
        mask = size - 1;
        write = 0;
    }

    void clear() noexcept { std::fill(buffer.begin(), buffer.end(), 0.0f); }

    void push(float x) noexcept
    {
        buffer[(size_t) write] = x;
        write = (write + 1) & mask;
    }

    /** The sample written `delay` samples ago (fractional; at least 3). Call before push() for this sample. */
    float read(float delay) const noexcept
    {
        delay = std::clamp(delay, 3.0f, (float) (mask - 4));
        const float position = (float) write - delay;
        const float floored = std::floor(position);
        const float t = position - floored;
        const int i = (int) floored;

        const float xm1 = at(i - 1), x0 = at(i), x1 = at(i + 1), x2 = at(i + 2);
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    }

    /** Integer delay (at least 1), no interpolation. */
    float readInteger(int delay) const noexcept { return at(write - std::clamp(delay, 1, mask)); }

    int capacity() const noexcept { return mask; }

private:
    float at(int index) const noexcept { return buffer[(size_t) (index & mask)]; }

    std::vector<float> buffer;
    int mask = 0;
    int write = 0;
};

/** Low-frequency oscillator, phase 0..1. */
class Lfo
{
public:
    void prepare(double newSampleRate) noexcept { sampleRate = newSampleRate; }
    void setRate(float hz) noexcept { increment = hz / (float) sampleRate; }
    void setPhase(float newPhase) noexcept { phase = newPhase - std::floor(newPhase); }
    float getPhase() const noexcept { return phase; }

    /** Advances one sample and returns the phase before advancing. */
    float advance() noexcept
    {
        const float p = phase;
        phase += increment;

        if (phase >= 1.0f)
            phase -= 1.0f;

        return p;
    }

    void skip(int n) noexcept
    {
        phase += increment * (float) n;
        phase -= std::floor(phase);
    }

    static float sine(float p) noexcept { return std::sin(2.0f * std::numbers::pi_v<float> * p); }
    static float triangle(float p) noexcept { return 1.0f - 4.0f * std::abs(p - 0.5f); } // -1 at 0, +1 at 0.5

private:
    double sampleRate = 48000.0;
    float phase = 0.0f, increment = 0.0f;
};

/**
    4x oversampling for the clipping stages, one instance per channel.
    JUCE's polyphase IIR half-band filters: about 3.4 samples of delay at
    the session rate (the player approved this on 10 Nov 2026).
*/
class Oversampler4x
{
public:
    static constexpr int factor = 4;

    void prepare(int maxBlockSize)
    {
        for (auto& stage : stages)
        {
            stage = std::make_unique<juce::dsp::Oversampling<float>>(
                1, 2, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, false, false);
            stage->initProcessing((size_t) maxBlockSize);
        }

        latency = (int) std::lround(stages[0]->getLatencyInSamples());
    }

    void reset() noexcept
    {
        for (auto& stage : stages)
            if (stage != nullptr)
                stage->reset();
    }

    int getLatencySamples() const noexcept { return latency; }

    /**
        Upsamples one channel, calls `fn(float* samples, int numSamples)` on the
        oversampled signal, and downsamples back into `samples`.
    */
    template <typename Fn>
    void process(int channel, float* samples, int numSamples, Fn&& fn) noexcept
    {
        float* channels[] = { samples };
        juce::dsp::AudioBlock<float> block(channels, 1, (size_t) numSamples);
        auto up = stages[(size_t) channel]->processSamplesUp(block);
        fn(up.getChannelPointer(0), (int) up.getNumSamples());
        stages[(size_t) channel]->processSamplesDown(block);
    }

private:
    std::array<std::unique_ptr<juce::dsp::Oversampling<float>>, 2> stages;
    int latency = 0;
};

/** Smooth symmetric clipper: x / (1 + |x|^n)^(1/n). Higher n = harder knee. */
inline float softClip(float x, float n) noexcept
{
    return x / std::pow(1.0f + std::pow(std::abs(x), n), 1.0f / n);
}

/** Feedback-path saturation: transparent below about 0.5, never above 1.5. */
inline float feedbackSaturate(float x) noexcept
{
    return 1.5f * std::tanh(x / 1.5f);
}

/** Equal-sum dry/wet law for delays and reverbs: dry stays at unity up to 50% mix. */
struct MixGains
{
    float dry, wet;

    static MixGains fromPercent(float percent) noexcept
    {
        const float m = std::clamp(percent * 0.01f, 0.0f, 1.0f);
        return { std::min(1.0f, 2.0f * (1.0f - m)), std::min(1.0f, 2.0f * m) };
    }
};

/**
    Bypass with trails, for delays and reverbs.

    On: the input feeds the effect and the dry level follows Mix.
    Off: the input to the effect fades out in 10 ms, the dry signal returns to
    unity, and the wet tail keeps ringing. Once the tail has been silent
    (below -100 dB) for `holdSamples`, the pedal is finished and the board
    stops processing it. Switching on again from finished asks the pedal to
    clear its buffers first, so nothing old comes back.
*/
class Trails
{
public:
    void prepare(double sampleRate) noexcept
    {
        input.prepare(sampleRate, 0.01);
        dry.prepare(sampleRate, 0.01);
        wet.prepare(sampleRate, 0.03);
    }

    void setActive(bool on) noexcept
    {
        if (on && finished)
        {
            finished = false;
            needsClear = true;
        }

        active = on;
    }

    void setMix(float percent) noexcept { mix = MixGains::fromPercent(percent); }

    /** True once after switching on from finished: clear the delay buffers now. */
    bool takeClearRequest() noexcept
    {
        const bool result = needsClear;
        needsClear = false;
        return result;
    }

    void beginBlock() noexcept
    {
        input.setTarget(active ? 1.0f : 0.0f);
        dry.setTarget(active ? mix.dry : 1.0f);
        wet.setTarget(mix.wet);
    }

    float nextInput() noexcept { return input.next(); }
    float nextDry() noexcept { return dry.next(); }
    float nextWet() noexcept { return wet.next(); }

    /** After each block: `wetPeak` is the largest wet sample of the block. */
    void endBlock(float wetPeak, int numSamples, int holdSamples) noexcept
    {
        if (active || input.isMoving())
        {
            quietSamples = 0;
            return;
        }

        quietSamples = wetPeak < 1.0e-5f ? quietSamples + numSamples : 0;

        if (quietSamples > holdSamples)
            finished = true;
    }

    bool isActive() const noexcept { return active; }
    bool isFinished() const noexcept { return finished; }

    /** Back to rest: off and finished. Switching on afterwards fades in from silence. */
    void reset() noexcept
    {
        active = false;
        finished = true;
        needsClear = false;
        input.setCurrentAndTarget(0.0f);
        dry.setCurrentAndTarget(1.0f);
        wet.setCurrentAndTarget(mix.wet);
        quietSamples = 0;
    }

private:
    LinearSmoother input, dry, wet;
    MixGains mix { 1.0f, 0.0f };
    bool active = false, finished = true, needsClear = false;
    int quietSamples = 0;
};

} // namespace dark::pedal
