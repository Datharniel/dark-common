#pragma once

#include "dark/pedals/PedalDsp.h"

#include <array>
#include <cmath>

namespace dark::pedal
{

/** Schroeder all-pass on a delay line, optionally modulated. The line holds the internal state (for output taps). */
class Allpass
{
public:
    void prepare(float lengthSamples, float coefficient, float maxModulation = 0.0f)
    {
        length = lengthSamples;
        g = coefficient;
        line.prepare((int) std::ceil(lengthSamples + maxModulation) + 4);
    }

    void clear() noexcept { line.clear(); }
    void setCoefficient(float coefficient) noexcept { g = coefficient; }

    float process(float x) noexcept { return step(x, line.readInteger((int) std::lround(length))); }

    /** With the length moved by `modulation` samples (fractional). */
    float processModulated(float x, float modulation) noexcept { return step(x, line.read(length + modulation)); }

    float tap(int samplesAgo) const noexcept { return line.readInteger(samplesAgo); }

private:
    float step(float x, float delayed) noexcept
    {
        const float w = x + g * delayed;
        line.push(w);
        return delayed - g * w;
    }

    DelayLine line;
    float length = 100.0f, g = 0.5f;
};

/** A plain delay with integer taps. */
class Delay
{
public:
    void prepare(int lengthSamples)
    {
        length = std::max(1, lengthSamples);
        line.prepare(length + 4);
    }

    void clear() noexcept { line.clear(); }

    /** Pushes `x` and returns the sample from `length` samples ago. */
    float process(float x) noexcept
    {
        const float out = line.readInteger(length);
        line.push(x);
        return out;
    }

    float tap(int samplesAgo) const noexcept { return line.readInteger(samplesAgo); }
    float output() const noexcept { return line.readInteger(length); }

private:
    DelayLine line;
    int length = 1;
};

//==============================================================================
/**
    Room and Hall: an 8-line feedback delay network with a Householder matrix,
    slowly modulated line lengths (no metallic ringing), per-line absorption
    filters that set the decay time and how much faster the highs die away
    (Damping), input diffusion and a few early reflections.
*/
class FeedbackDelayNetwork
{
public:
    static constexpr int numLines = 8;

    struct Shape
    {
        std::array<int, numLines> lengths;  // at 48 kHz
        std::array<int, 4> diffusers;       // at 48 kHz
        float diffusion;
        std::array<float, 6> reflectionsMs;
    };

    void prepare(double newSampleRate, const Shape& shape)
    {
        sampleRate = newSampleRate;
        decaySet = false; // the first setDecay() after this applies at once
        glideLeft = 0;
        const double scale = sampleRate / 48000.0;
        const float modulationDepth = (float) (0.0004 * sampleRate);

        for (int i = 0; i < numLines; ++i)
        {
            lengths[(size_t) i] = (float) (shape.lengths[(size_t) i] * scale);
            lines[(size_t) i].prepare((int) std::ceil(lengths[(size_t) i] + modulationDepth) + 8);
            modulators[(size_t) i].prepare(sampleRate);
            modulators[(size_t) i].setRate(0.13f + 0.09f * (float) i);
            modulators[(size_t) i].setPhase(0.37f * (float) i);
        }

        depth = modulationDepth;

        for (int i = 0; i < 4; ++i)
            diffusers[(size_t) i].prepare((float) (shape.diffusers[(size_t) i] * scale), shape.diffusion);

        for (int i = 0; i < 6; ++i)
            reflectionTaps[(size_t) i] = std::max(1, (int) std::lround(shape.reflectionsMs[(size_t) i] * 0.001 * sampleRate));

        reflections.prepare(reflectionTaps.back() + 4);
        clear();
    }

    void clear() noexcept
    {
        for (auto& line : lines)
            line.clear();

        for (auto& d : diffusers)
            d.clear();

        reflections.clear();
        damped = {};
    }

    /** Decay time in seconds; `highRatio` (0..1] = how much shorter the high-frequency decay is. */
    /** Decay time and damping; the absorption filters glide to the new values over 50 ms (a jump clicks). */
    void setDecay(double seconds, double highRatio) noexcept
    {
        const int steps = std::max(1, (int) (0.05 * sampleRate));

        for (int i = 0; i < numLines; ++i)
        {
            const double lineSeconds = lengths[(size_t) i] / sampleRate;
            const double g = std::pow(10.0, -3.0 * lineSeconds / seconds);
            const double gHigh = std::pow(10.0, -3.0 * lineSeconds / (seconds * highRatio));

            if (! decaySet)
            {
                gain[(size_t) i] = (float) g;
                pole[(size_t) i] = (float) ((g - gHigh) / (g + gHigh));
            }

            gainStep[(size_t) i] = ((float) g - gain[(size_t) i]) / (float) steps;
            poleStep[(size_t) i] = ((float) ((g - gHigh) / (g + gHigh)) - pole[(size_t) i]) / (float) steps;
        }

        decaySet = true;
        glideLeft = steps;
    }

    void process(float input, float& left, float& right) noexcept
    {
        // Diffusion first, so the early reflections are already dense (fed with the dry signal they were six
        // clear copies of each pick in the first 40 ms of a hall: a flutter before the tail).
        float x = input;

        for (auto& d : diffusers)
            x = d.process(x);

        // Early reflections, alternating sides, the same strength on both (the left used to be 1.4 dB louder).
        reflections.process(x);
        float earlyLeft = 0.0f, earlyRight = 0.0f;

        for (int i = 0; i < 6; ++i)
        {
            const float tap = reflections.tap(reflectionTaps[(size_t) i]) * (0.8f - 0.2f * (float) (i / 2));
            (i % 2 == 0 ? earlyLeft : earlyRight) += tap;
        }

        std::array<float, numLines> out {};
        float sum = 0.0f;

        if (glideLeft > 0)
        {
            --glideLeft;

            for (int i = 0; i < numLines; ++i)
            {
                gain[(size_t) i] += gainStep[(size_t) i];
                pole[(size_t) i] += poleStep[(size_t) i];
            }
        }

        for (int i = 0; i < numLines; ++i)
        {
            const float modulation = depth * Lfo::sine(modulators[(size_t) i].advance());
            out[(size_t) i] = lines[(size_t) i].read(lengths[(size_t) i] + modulation);

            // Absorption: DC gain `gain`, lower gain for the highs.
            const float b = pole[(size_t) i];
            damped[(size_t) i] = gain[(size_t) i] * (1.0f - b) * out[(size_t) i] + b * damped[(size_t) i];
            sum += damped[(size_t) i];
        }

        const float householder = sum * (2.0f / numLines);

        for (int i = 0; i < numLines; ++i)
        {
            const float sign = (i & 1) != 0 ? -1.0f : 1.0f;
            lines[(size_t) i].push(damped[(size_t) i] - householder + sign * x);
        }

        constexpr float outputScale = 0.35f;
        left = outputScale * (out[0] - out[1] + out[2] - out[3] + out[4] - out[5] + out[6] - out[7]) + 0.3f * earlyLeft;
        right = outputScale * (out[0] + out[1] - out[2] - out[3] + out[4] + out[5] - out[6] - out[7]) + 0.3f * earlyRight;
    }

private:
    double sampleRate = 48000.0;
    std::array<DelayLine, numLines> lines;
    std::array<float, numLines> lengths {}, gain {}, pole {}, damped {}, gainStep {}, poleStep {};
    int glideLeft = 0;
    bool decaySet = false;
    std::array<Lfo, numLines> modulators;
    float depth = 16.0f;
    std::array<Allpass, 4> diffusers;
    Delay reflections;
    std::array<int, 6> reflectionTaps {};
};

} // namespace dark::pedal
