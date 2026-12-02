#pragma once

#include "dark/dsp/Biquad.h"

#include <juce_core/juce_core.h>

#include <array>
#include <deque>
#include <optional>
#include <atomic>
#include <vector>

namespace dark
{

/**
    Audio-thread side of the tuner: low-pass filters the input, keeps every
    Nth sample (about 24 kHz), and writes it into a lock-free ring buffer
    that the message thread reads for pitch detection.
*/
class TunerInput
{
public:
    static constexpr int capacity = 8192; // about 0.34 s at 24 kHz

    void prepare(double sampleRate) noexcept;

    /** Audio thread. */
    void push(const float* samples, int numSamples) noexcept;

    /** Rate of the samples in the ring buffer. */
    double getDecimatedRate() const noexcept { return decimatedRate.load(std::memory_order_relaxed); }

    /**
        Message thread. Copies the most recent `numSamples` samples, oldest first.
        Returns false if fewer have been written since prepare().
    */
    bool readLatest(float* destination, int numSamples) const noexcept;

private:
    std::array<std::atomic<float>, capacity> ring {};
    std::atomic<std::uint64_t> written { 0 };
    std::atomic<double> decimatedRate { 24000.0 };
    int factor = 2;
    int phase = 0;
    Biquad antiAlias1, antiAlias2;
};

/**
    YIN pitch detector (de Cheveigne and Kawahara, 2002) with parabolic
    refinement. Works from 30 Hz (below an 8-string's E1) to about 1.5 kHz.
    A low note (under about 94 Hz, where the window holds fewer than four
    periods) is measured again over four periods: steadier, mostly against hum.
    Allocates in prepare() only. Message thread.
*/
class PitchDetector
{
public:
    struct Result
    {
        bool valid = false;
        float frequency = 0.0f;
        float clarity = 0.0f; // 0..1, higher is a cleaner periodic signal
        float level = 0.0f;   // RMS of what was analysed
    };

    static constexpr float minFrequency = 30.0f;
    static constexpr float maxFrequency = 1500.0f;

    void prepare(double sampleRate);

    /** How many of the most recent samples detect() needs (lags run up to maxLag + 1, for the sub-sample refinement). */
    /** How many of the newest samples detect() can use: with fewer (but at least getMinimumSamples()), low notes get no long look. */
    int getRequiredSamples() const noexcept { return std::max(windowSize + maxLag + 1, longWindow + maxLag + 4); }
    int getMinimumSamples() const noexcept { return windowSize + maxLag + 1; }

    /**
        `samples`: the newest `count` values, oldest first (TunerInput::readLatest gives them); `count` from
        getMinimumSamples() to getRequiredSamples() (-1: getRequiredSamples()).
    */
    Result detect(const float* samples, int count = -1);

private:
    double rate = 24000.0;
    int windowSize = 1024;
    int longWindow = 3200; // low notes are measured again over this many samples (four periods): steadier
    int minLag = 16;
    int maxLag = 800;
    std::vector<float> difference;    // normalised d'(tau)
    std::vector<float> rawDifference; // d(tau), used for sub-sample refinement
};

/** Note name and cents for a frequency, relative to a reference A4. */
struct TunerReading
{
    juce::String noteName; // "E", "F#"...
    int octave = 0;        // scientific pitch notation: E1 = 41.2 Hz at A4 = 440
    float cents = 0.0f;    // -50..+50
    int midiNote = 0;

    static TunerReading fromFrequency(float frequency, float referenceA4);
};

//==============================================================================
/**
    What a tuner screen shows, from a TunerInput: the note and its cents, steady and never a wrong note.
    Message thread, called about `updatesPerSecond` times a second. Each update() detects the pitch of the
    newest audio, then:

    - The needle shows the median of the last five readings of the note (a pick's attack or a burst of hum
      doesn't move it), held half a second after the string stops.
    - A new note is shown once two readings in a row agree (the first reading of a pluck, half silence, can
      be an octave off). Once a note is established, a different one needs a new pluck (the sound getting
      louder), or to be within 20 cents of the last reading (a peg turned while the string rings, gliding
      into the next note). Otherwise the string has faded and the reading wandered off it: the needle lets go.
    - The background (hum, noise) is measured whenever no note shows. A note fading to within 12 dB of noise,
      or 20 dB of hum, is no longer read: past there hum bends a low string's period.
    - Mains hum on its own (50 or 60 Hz, or a harmonic) is not a note.
*/
class TunerReader
{
public:
    explicit TunerReader(int updatesPerSecond = 30) : updateRate(updatesPerSecond) {}

    void update(const TunerInput& input, float referenceA4);
    void reset();

    bool hasReading() const noexcept { return reading.has_value(); }
    const TunerReading& getReading() const noexcept { return *reading; }
    float getFrequency() const noexcept { return frequency; }

private:
    int updateRate = 30;
    PitchDetector detector;
    double detectorRate = 0.0;
    std::vector<float> window;
    std::deque<float> recent;
    std::optional<TunerReading> reading;
    float frequency = 0.0f;
    int framesWithoutPitch = 0;
    float lastLevel = 0.0f; // how loud the last reading was: a new note has to come with a new pluck
    bool faded = false;     // the string has died out (the readings wandered off it): nothing until a new pluck
    int framesOnNote = 0;   // how many readings in a row were the note shown: past a few, it's established
    int pendingNote = -1;   // a different note read once: shown if the next reading agrees (not a one-off)
    float background = 0.0f; // how loud it is when nothing is played (hum, noise): measured between notes
    float backgroundHum = 0.0f; // how much of the time that background is hum (0..1), not just noise
};

} // namespace dark
