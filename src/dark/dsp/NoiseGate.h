#pragma once

#include <algorithm>
#include <cmath>

namespace dark
{

/**
    Fast noise gate for high-gain playing in low tunings.

    - Detector: peak envelope with a hold longer than one period of 30 Hz,
      so a sustained low note (an 8-string's E1 is 41 Hz) never makes the
      gate chatter between waveform peaks.
    - Opens when the envelope rises above the threshold; closes only after it
      falls below threshold minus hysteresis.
    - Opens in about half a millisecond; closes over the release time.
    - Zero latency (no look-ahead). Real-time safe.

    The detector can run on a different signal from the one being gated
    (the "Gate extra" pedal detects on the clean input), so detection and
    gain application are separate calls.
*/
class NoiseGate
{
public:
    struct Settings
    {
        bool enabled = true;      // when off, the gate opens (in 0.5 ms, no click) and stays open
        float thresholdDb = -60.0f;
        float releaseMs = 60.0f;
        float hysteresisDb = 6.0f;
    };

    void prepare(double newSampleRate) noexcept
    {
        sampleRate = newSampleRate;
        holdSamples = (int) std::lround(sampleRate * holdSeconds);
        envelopeDecay = (float) std::exp(-1.0 / (envelopeDecaySeconds * sampleRate));
        attackStep = (float) (1.0 / std::max(1.0, attackSeconds * sampleRate));
        setSettings(settings);
        reset();
    }

    /** Starts open, so the first note is never cut; with no signal it closes over the release time. */
    void reset() noexcept
    {
        envelope = 0.0f;
        holdCounter = 0;
        open = false;
        gain = 1.0f;
    }

    void setSettings(const Settings& newSettings) noexcept
    {
        settings = newSettings;
        openLevel = dbToGain(settings.thresholdDb);
        closeLevel = dbToGain(settings.thresholdDb - std::max(0.0f, settings.hysteresisDb));
        releaseStep = (float) (1.0 / std::max(1.0, (double) settings.releaseMs * 0.001 * sampleRate));
    }

    /** Detects on `detector` and applies the gate gain to `samples` (they may be the same buffer). */
    void process(const float* detector, float* samples, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            updateDetector(detector[i]);
            samples[i] *= nextGain();
        }
    }

    bool isOpen() const noexcept { return open; }
    float getCurrentGain() const noexcept { return gain; }

private:
    static constexpr double holdSeconds = 0.040;         // > one period of 30 Hz
    static constexpr double envelopeDecaySeconds = 0.010;
    static constexpr double attackSeconds = 0.0005;

    static float dbToGain(float db) noexcept { return std::pow(10.0f, db / 20.0f); }

    void updateDetector(float sample) noexcept
    {
        const float level = std::abs(sample);

        if (level >= envelope)
        {
            envelope = level;
            holdCounter = holdSamples;
        }
        else if (holdCounter > 0)
        {
            --holdCounter;
        }
        else
        {
            envelope *= envelopeDecay;
        }

        if (! open && envelope > openLevel)
            open = true;
        else if (open && envelope < closeLevel)
            open = false;
    }

    float nextGain() noexcept
    {
        if (open || ! settings.enabled)
            gain = std::min(1.0f, gain + attackStep);
        else
            gain = std::max(0.0f, gain - releaseStep);

        // Shape the linear ramp so the release sounds natural (quiet tail fades faster).
        return gain * gain;
    }

    Settings settings;
    double sampleRate = 48000.0;
    int holdSamples = 1920;
    int holdCounter = 0;
    float envelopeDecay = 0.998f;
    float envelope = 0.0f;
    float openLevel = 0.001f, closeLevel = 0.0005f;
    float attackStep = 0.04f, releaseStep = 0.0003f;
    bool open = false;
    float gain = 1.0f;
};

/**
    Zero-latency safety limiter on the final output.

    Instant attack (the gain drops on the sample that would exceed the
    ceiling), smooth release. It only acts when something is wrong or far too
    loud; normal playing never reaches it. All channels share one gain.
*/
class SafetyLimiter
{
public:
    static constexpr float ceilingDb = -1.0f;

    void prepare(double sampleRate) noexcept
    {
        releaseCoefficient = (float) std::exp(-1.0 / (releaseSeconds * sampleRate));
        reset();
    }

    void reset() noexcept { gain = 1.0f; }

    void process(float* const* channels, int numChannels, int numSamples) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            float peak = 0.0f;

            for (int ch = 0; ch < numChannels; ++ch)
                peak = std::max(peak, std::abs(channels[ch][i]));

            // Recover towards unity, then clamp to what this sample allows.
            gain = 1.0f - (1.0f - gain) * releaseCoefficient;

            if (peak * gain > ceiling)
                gain = ceiling / peak;

            for (int ch = 0; ch < numChannels; ++ch)
                channels[ch][i] *= gain;
        }
    }

    /** Current gain reduction in dB (0 when idle). For the UI. */
    float getGainReductionDb() const noexcept { return 20.0f * std::log10(std::max(gain, 1.0e-6f)); }

private:
    static constexpr double releaseSeconds = 0.080;
    static constexpr float ceiling = 0.8912509f; // -1 dBFS

    float releaseCoefficient = 0.9997f;
    float gain = 1.0f;
};

} // namespace dark
