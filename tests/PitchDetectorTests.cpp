// The pitch detector with the voice's settings (Dark Growl's auto-tune). The tuner's are in TunerTests.cpp.

#include "dark/dsp/PitchDetector.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <numbers>
#include <random>
#include <vector>

namespace
{
/** A sung vowel: harmonics of a glottal pulse (-12 dB/octave) through three formants. */
std::vector<float> vowel(double fs, double f0, const double (&formants)[3], int numSamples)
{
    const double bandwidths[3] = { 80.0, 90.0, 120.0 };
    std::vector<double> amp(64, 0.0);
    double loudest = 0.0;

    for (int h = 1; h < 64 && f0 * h < std::min(8000.0, 0.45 * fs); ++h)
    {
        double gain = 1.0 / (h * h);

        for (int k = 0; k < 3; ++k)
            gain *= 1.0 + 30.0 / (1.0 + std::pow((f0 * h - formants[k]) / bandwidths[k], 2.0));

        amp[(size_t) h] = gain;
        loudest = std::max(loudest, gain);
    }

    std::vector<float> x((size_t) numSamples);

    for (int i = 0; i < numSamples; ++i)
    {
        double s = 0.0;

        for (int h = 1; h < 64 && amp[(size_t) h] > 0.0; ++h)
            s += amp[(size_t) h] / loudest * std::sin(2.0 * std::numbers::pi * f0 * h * i / fs + h);

        x[(size_t) i] = (float) (0.25 * s);
    }

    return x;
}
} // namespace

TEST_CASE("PitchDetector, voice: sung vowels from 82 Hz to 990 Hz within half a cent, no octave errors", "[dark][pitch]")
{
    const double fs = GENERATE(44100.0, 48000.0, 96000.0);
    const double f0 = GENERATE(82.0, 110.0, 220.0, 330.0, 440.0, 660.0, 990.0);
    const int which = GENERATE(0, 1, 2);
    const double formants[3][3] = { { 800, 1150, 2900 }, { 300, 2300, 3000 }, { 350, 600, 2400 } }; // a, i, u
    INFO("rate " << fs << ", " << f0 << " Hz, vowel " << "aiu"[which]);

    dark::PitchDetector detector;
    detector.prepare(fs, dark::PitchDetector::Settings::voice(75.0f, 1000.0f));
    const auto x = vowel(fs, f0, formants[which], detector.getMinimumSamples() + 100);

    const auto result = detector.detect(x.data() + 100);
    REQUIRE(result.valid);
    REQUIRE(1200.0 * std::log2(result.frequency / f0) == Catch::Approx(0.0).margin(0.5)); // "ah" at 440: not 880
}

TEST_CASE("PitchDetector, voice: noise, sss, breath and clicks have no pitch", "[dark][pitch]")
{
    const double fs = GENERATE(44100.0, 48000.0);
    dark::PitchDetector detector;
    detector.prepare(fs, dark::PitchDetector::Settings::voice(75.0f, 1000.0f));

    std::mt19937 rng(3);
    std::normal_distribution<double> g(0.0, 1.0);
    const int n = detector.getMinimumSamples() * 20;
    std::vector<float> white((size_t) n), sss((size_t) n), breath((size_t) n), clicks((size_t) n, 0.0f);
    double hp = 0.0, lp = 0.0, previous = 0.0;

    for (int i = 0; i < n; ++i)
    {
        const double w = g(rng);
        white[(size_t) i] = (float) (0.2 * w);
        hp = 0.6 * (hp + w - previous);
        previous = w;
        sss[(size_t) i] = (float) (0.2 * hp);
        lp += 0.2 * (w - lp);
        breath[(size_t) i] = (float) (0.3 * lp);
        if (i % 2000 == 0)
            clicks[(size_t) i] = 0.8f;
    }

    for (const auto* x : { &white, &sss, &breath, &clicks })
        for (int start = 0; start + detector.getMinimumSamples() <= n; start += detector.getMinimumSamples() / 2)
            REQUIRE(detector.detect(x->data() + start).frequency == 0.0f);
}
