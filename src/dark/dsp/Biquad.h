#pragma once

#include <cmath>
#include <numbers>

namespace dark
{

/**
    Second-order IIR filter (transposed direct form II, double precision).

    Coefficients are computed inline with the RBJ "Audio EQ Cookbook"
    formulas, so they can be updated on the audio thread without allocating
    (juce::dsp::IIR::Coefficients allocates). Double precision keeps filters
    near 20-40 Hz stable and quiet at 96 kHz.
*/
class Biquad
{
public:
    struct Coefficients
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };

    static Coefficients lowShelf(double sampleRate, double frequency, double q, double gainDb) noexcept
    {
        const double a = std::pow(10.0, gainDb / 40.0);
        const double w0 = omega(sampleRate, frequency);
        const double cosW = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * q);
        const double twoSqrtAAlpha = 2.0 * std::sqrt(a) * alpha;

        return normalise(a * ((a + 1.0) - (a - 1.0) * cosW + twoSqrtAAlpha),
                         2.0 * a * ((a - 1.0) - (a + 1.0) * cosW),
                         a * ((a + 1.0) - (a - 1.0) * cosW - twoSqrtAAlpha),
                         (a + 1.0) + (a - 1.0) * cosW + twoSqrtAAlpha,
                         -2.0 * ((a - 1.0) + (a + 1.0) * cosW),
                         (a + 1.0) + (a - 1.0) * cosW - twoSqrtAAlpha);
    }

    static Coefficients highShelf(double sampleRate, double frequency, double q, double gainDb) noexcept
    {
        const double a = std::pow(10.0, gainDb / 40.0);
        const double w0 = omega(sampleRate, frequency);
        const double cosW = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * q);
        const double twoSqrtAAlpha = 2.0 * std::sqrt(a) * alpha;

        return normalise(a * ((a + 1.0) + (a - 1.0) * cosW + twoSqrtAAlpha),
                         -2.0 * a * ((a - 1.0) + (a + 1.0) * cosW),
                         a * ((a + 1.0) + (a - 1.0) * cosW - twoSqrtAAlpha),
                         (a + 1.0) - (a - 1.0) * cosW + twoSqrtAAlpha,
                         2.0 * ((a - 1.0) - (a + 1.0) * cosW),
                         (a + 1.0) - (a - 1.0) * cosW - twoSqrtAAlpha);
    }

    static Coefficients peak(double sampleRate, double frequency, double q, double gainDb) noexcept
    {
        const double a = std::pow(10.0, gainDb / 40.0);
        const double w0 = omega(sampleRate, frequency);
        const double cosW = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * q);

        return normalise(1.0 + alpha * a, -2.0 * cosW, 1.0 - alpha * a,
                         1.0 + alpha / a, -2.0 * cosW, 1.0 - alpha / a);
    }

    static Coefficients highPass(double sampleRate, double frequency, double q = 0.70710678) noexcept
    {
        const double w0 = omega(sampleRate, frequency);
        const double cosW = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * q);

        return normalise((1.0 + cosW) / 2.0, -(1.0 + cosW), (1.0 + cosW) / 2.0,
                         1.0 + alpha, -2.0 * cosW, 1.0 - alpha);
    }

    static Coefficients lowPass(double sampleRate, double frequency, double q = 0.70710678) noexcept
    {
        const double w0 = omega(sampleRate, frequency);
        const double cosW = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * q);

        return normalise((1.0 - cosW) / 2.0, 1.0 - cosW, (1.0 - cosW) / 2.0,
                         1.0 + alpha, -2.0 * cosW, 1.0 - alpha);
    }

    void setCoefficients(const Coefficients& newCoefficients) noexcept { c = newCoefficients; }
    void reset() noexcept { s1 = s2 = 0.0; }

    float processSample(float input) noexcept
    {
        const double x = input;
        const double y = c.b0 * x + s1;
        s1 = c.b1 * x - c.a1 * y + s2;
        s2 = c.b2 * x - c.a2 * y;
        return (float) y;
    }

    void process(float* samples, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
            samples[i] = processSample(samples[i]);
    }

    /** Magnitude response in dB at a frequency, for tests and UI curves. */
    static double magnitudeDb(const Coefficients& k, double sampleRate, double frequency) noexcept
    {
        const double w = omega(sampleRate, frequency);
        const double cos1 = std::cos(w), sin1 = std::sin(w);
        const double cos2 = std::cos(2.0 * w), sin2 = std::sin(2.0 * w);

        const double numRe = k.b0 + k.b1 * cos1 + k.b2 * cos2;
        const double numIm = -(k.b1 * sin1 + k.b2 * sin2);
        const double denRe = 1.0 + k.a1 * cos1 + k.a2 * cos2;
        const double denIm = -(k.a1 * sin1 + k.a2 * sin2);

        const double magnitude = std::sqrt((numRe * numRe + numIm * numIm) / (denRe * denRe + denIm * denIm));
        return 20.0 * std::log10(magnitude);
    }

private:
    static double omega(double sampleRate, double frequency) noexcept
    {
        // Keep the design frequency below Nyquist at every session rate.
        const double limited = std::fmin(frequency, sampleRate * 0.49);
        return 2.0 * std::numbers::pi * limited / sampleRate;
    }

    static Coefficients normalise(double b0, double b1, double b2, double a0, double a1, double a2) noexcept
    {
        return { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
    }

    Coefficients c;
    double s1 = 0.0, s2 = 0.0;
};

} // namespace dark
