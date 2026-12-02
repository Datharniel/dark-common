#include "dark/dsp/Tuner.h"

#include <algorithm>
#include <cmath>

namespace dark
{

//==============================================================================
void TunerInput::prepare(double sampleRate) noexcept
{
    factor = std::max(1, (int) std::lround(sampleRate / 24000.0));
    const double newRate = sampleRate / factor;
    decimatedRate.store(newRate, std::memory_order_relaxed);

    // 4th-order Butterworth low-pass at 4 kHz: removes aliasing and most of the
    // upper harmonics, which also makes the pitch detector more robust.
    antiAlias1.setCoefficients(Biquad::lowPass(sampleRate, 4000.0, 0.5412));
    antiAlias2.setCoefficients(Biquad::lowPass(sampleRate, 4000.0, 1.3066));
    antiAlias1.reset();
    antiAlias2.reset();

    phase = 0;
    written.store(0, std::memory_order_relaxed);
}

void TunerInput::push(const float* samples, int numSamples) noexcept
{
    auto position = written.load(std::memory_order_relaxed);

    for (int i = 0; i < numSamples; ++i)
    {
        const float filtered = antiAlias2.processSample(antiAlias1.processSample(samples[i]));

        if (++phase >= factor)
        {
            phase = 0;
            ring[(size_t) (position % capacity)].store(filtered, std::memory_order_relaxed);
            ++position;
        }
    }

    written.store(position, std::memory_order_release);
}

bool TunerInput::readLatest(float* destination, int numSamples) const noexcept
{
    jassert(numSamples <= capacity);
    const auto end = written.load(std::memory_order_acquire);

    if (end < (std::uint64_t) numSamples)
        return false;

    const auto start = end - (std::uint64_t) numSamples;

    for (int i = 0; i < numSamples; ++i)
        destination[i] = ring[(size_t) ((start + (std::uint64_t) i) % capacity)].load(std::memory_order_relaxed);

    return true;
}

//==============================================================================
void PitchDetector::prepare(double sampleRate)
{
    rate = sampleRate;
    maxLag = (int) std::ceil(rate / minFrequency);
    minLag = std::max(2, (int) std::floor(rate / maxFrequency));
    windowSize = std::max(1024, maxLag); // at least one full period of the lowest note
    difference.assign((size_t) maxLag + 2, 0.0f);
    rawDifference.assign((size_t) maxLag + 2, 0.0f);
}

PitchDetector::Result PitchDetector::detect(const float* samples)
{
    Result result;

    // Ignore silence: below about -60 dBFS RMS there is nothing to tune.
    double energy = 0.0;

    for (int j = 0; j < windowSize; ++j)
        energy += (double) samples[j] * samples[j];

    if (energy / windowSize < 1.0e-6)
        return result;

    // Step 2: difference function d(tau).
    for (int lag = 1; lag <= maxLag + 1; ++lag)
    {
        double sum = 0.0;

        for (int j = 0; j < windowSize; ++j)
        {
            const double delta = (double) samples[j] - samples[j + lag];
            sum += delta * delta;
        }

        difference[(size_t) lag] = (float) sum;
        rawDifference[(size_t) lag] = (float) sum;
    }

    // Step 3: cumulative mean normalised difference d'(tau).
    difference[0] = 1.0f;
    double runningSum = 0.0;

    for (int lag = 1; lag <= maxLag + 1; ++lag)
    {
        runningSum += difference[(size_t) lag];
        difference[(size_t) lag] = runningSum > 0.0 ? (float) (difference[(size_t) lag] * (double) lag / runningSum) : 1.0f;
    }

    // Step 4: first dip below the threshold, then walk down to its minimum.
    constexpr float threshold = 0.15f;
    int bestLag = -1;

    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        if (difference[(size_t) lag] < threshold)
        {
            while (lag + 1 <= maxLag && difference[(size_t) lag + 1] < difference[(size_t) lag])
                ++lag;

            bestLag = lag;
            break;
        }
    }

    if (bestLag < 0)
        return result;

    // Step 5: parabolic interpolation around the minimum, on the raw difference
    // function as in the YIN paper (the normalised one distorts short periods).
    const double centre = difference[(size_t) bestLag];
    const double left = rawDifference[(size_t) bestLag - 1];
    const double middle = rawDifference[(size_t) bestLag];
    const double right = rawDifference[(size_t) bestLag + 1];
    const double denominator = left - 2.0 * middle + right;
    const double offset = std::abs(denominator) > 1.0e-12 ? 0.5 * (left - right) / denominator : 0.0;
    const double refinedLag = (double) bestLag + juce::jlimit(-0.5, 0.5, offset);

    result.frequency = (float) (rate / refinedLag);
    result.clarity = juce::jlimit(0.0f, 1.0f, 1.0f - (float) centre);
    result.valid = result.frequency >= minFrequency * 0.97f && result.frequency <= maxFrequency * 1.03f;
    return result;
}

//==============================================================================
TunerReading TunerReading::fromFrequency(float frequency, float referenceA4)
{
    static const char* const names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

    TunerReading reading;
    const double exactNote = 69.0 + 12.0 * std::log2((double) frequency / (double) referenceA4);
    reading.midiNote = (int) std::lround(exactNote);
    reading.cents = (float) ((exactNote - reading.midiNote) * 100.0);
    reading.noteName = names[((reading.midiNote % 12) + 12) % 12];
    reading.octave = reading.midiNote / 12 - 1;
    return reading;
}

//==============================================================================
void TunerReader::update(const TunerInput& input, float referenceA4)
{
    const double rate = input.getDecimatedRate();

    if (std::abs(rate - detectorRate) > 0.5)
    {
        detector.prepare(rate);
        detectorRate = rate;
        window.assign((size_t) detector.getRequiredSamples(), 0.0f);
    }

    if (input.readLatest(window.data(), (int) window.size()))
    {
        const auto result = detector.detect(window.data());

        if (result.valid && result.clarity > 0.8f)
        {
            recent.push_back(result.frequency);

            while (recent.size() > 5)
                recent.pop_front();

            auto sorted = std::vector<float>(recent.begin(), recent.end());
            std::sort(sorted.begin(), sorted.end());
            frequency = sorted[sorted.size() / 2];
            reading = TunerReading::fromFrequency(frequency, referenceA4);
            framesWithoutPitch = 0;
            return;
        }
    }

    // Hold the last note for half a second after the string fades.
    if (++framesWithoutPitch > updateRate / 2)
        reset();
}

void TunerReader::reset()
{
    reading.reset();
    recent.clear();
    frequency = 0.0f;
    framesWithoutPitch = 0;
}

} // namespace dark
