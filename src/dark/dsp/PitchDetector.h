#pragma once

#include <juce_dsp/juce_dsp.h>

#include <memory>
#include <vector>

namespace dark
{

/**
    The pitch of one voice or string: YIN (de Cheveigne and Kawahara, 2002), with the difference function
    computed by FFT and a sub-sample refinement in double precision. Shared by the tuner (Dark Prowler, Dark
    Pride) and the auto-tune (Dark Growl), each with its own Settings.

    Real-time safe: allocates only in prepare(), so detect() can run on the audio thread (the auto-tune calls it
    every 5 ms) as well as on the message thread (the tuner, 30 times a second).
*/
class PitchDetector
{
public:
    struct Settings
    {
        float minFrequency = 30.0f;   // below an 8-string's E1
        float maxFrequency = 1500.0f;
        double windowSeconds = 0.0;   // the stretch compared with itself; 0: 1024 samples or the longest period
        float threshold = 0.15f;      // YIN's dip threshold: the first dip under it is the period
        float giveUp = 0.15f;         // none under it: the lowest dip, if under this (a voice's is shallower)
        bool longLook = true;         // a low note (fewer than four periods in the window) measured again over four

        /** The tuner's (the default). */
        static Settings tuner() { return {}; }

        /** A singing voice (the auto-tune): 20 ms windows, a little lenient, no long look (it would add latency). */
        static Settings voice(float lowest, float highest)
        {
            Settings s;
            s.minFrequency = lowest;
            s.maxFrequency = highest;
            s.windowSeconds = 0.02;
            s.giveUp = 0.3f;
            s.longLook = false;
            return s;
        }
    };

    struct Result
    {
        bool valid = false;
        float frequency = 0.0f; // 0 when there's no clear pitch (silence, breath, consonants, noise)
        float clarity = 0.0f;   // 0..1, higher is a cleaner periodic signal
        float level = 0.0f;     // RMS of what was analysed
    };

    void prepare(double sampleRate, const Settings& settings = Settings::tuner());

    /** How many of the newest samples detect() can use; with fewer (at least getMinimumSamples()), no long look. */
    int getRequiredSamples() const noexcept { return settings.longLook ? std::max(minimum(), longWindow + maxLag + 4) : minimum(); }
    int getMinimumSamples() const noexcept { return minimum(); }

    /**
        `samples`: the newest `count` values, oldest first; `count` from getMinimumSamples() to
        getRequiredSamples() (-1: getRequiredSamples()).
    */
    Result detect(const float* samples, int count = -1) noexcept;

    double getSampleRate() const noexcept { return rate; }
    const Settings& getSettings() const noexcept { return settings; }

private:
    int minimum() const noexcept { return windowSize + maxLag + 2; }

    /** d(lag) over `length` samples from `x`, in double precision (for the refinements). */
    static double difference(const float* x, int length, int lag) noexcept;

    Settings settings;
    double rate = 24000.0;
    int windowSize = 1024, longWindow = 3200, minLag = 16, maxLag = 800;

    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> spectrumA, spectrumB; // 2 x FFT size each (JUCE's real FFT layout)
    std::vector<double> energy;              // running sums of squares
    std::vector<float> normalised;           // YIN's cumulative mean normalised difference d'(lag)
};

} // namespace dark
