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
    longWindow = 4 * maxLag; // four periods of the lowest note
    difference.assign((size_t) maxLag + 2, 0.0f);
    rawDifference.assign((size_t) maxLag + 2, 0.0f);
}

PitchDetector::Result PitchDetector::detect(const float* newest, int count)
{
    Result result;

    // The search below uses the newest stretch of `newest`; the long look for low notes (at the end) reaches
    // further back, when there's enough.
    const int total = count < 0 ? getRequiredSamples() : juce::jlimit(getMinimumSamples(), getRequiredSamples(), count);
    const float* samples = newest + (total - (windowSize + maxLag + 1));

    // Ignore silence: below about -60 dBFS RMS there is nothing to tune.
    double energy = 0.0;

    for (int j = 0; j < windowSize; ++j)
        energy += (double) samples[j] * samples[j];

    result.level = (float) std::sqrt(energy / windowSize);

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
    double refinedLag = (double) bestLag + juce::jlimit(-0.5, 0.5, offset);

    // A low note (fewer than four periods in the window): measure its period again over four of them. Hum,
    // noise and the string's own wobble average out over the longer look, and the needle steadies. Only the
    // lags round the one found are tried, so it costs little.
    const int lowWindow = juce::jmin(longWindow, (int) std::lround(4.0 * refinedLag));
    const float* y = newest + (total - (lowWindow + bestLag + 2));

    // ...when there's enough audio, and all of it is the note: not the silence before a pluck (its oldest
    // quarter at least half as strong as its newest).
    const auto quarterEnergy = [y, lowWindow](int quarter) {
        double sum = 0.0;
        for (int j = quarter * lowWindow / 4; j < (quarter + 1) * lowWindow / 4; ++j)
            sum += (double) y[j] * y[j];
        return sum;
    };

    if (lowWindow > windowSize && bestLag + 2 <= maxLag + 1 && lowWindow + bestLag + 2 <= total
        && quarterEnergy(0) >= 0.25 * quarterEnergy(3))
    {
        double d[3] = {};

        for (int k = 0; k < 3; ++k)
        {
            const int lag = bestLag - 1 + k;
            double sum = 0.0;

            for (int j = 0; j < lowWindow; ++j)
            {
                const double delta = (double) y[j] - y[j + lag];
                sum += delta * delta;
            }

            d[k] = sum;
        }

        const double curve = d[0] - 2.0 * d[1] + d[2];

        if (d[1] <= d[0] && d[1] <= d[2] && std::abs(curve) > 1.0e-12)
            refinedLag = (double) bestLag + juce::jlimit(-0.5, 0.5, 0.5 * (d[0] - d[2]) / curve);
    }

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

    // All it can use, or (just after the audio started) the least it needs.
    int count = (int) window.size();

    if (! input.readLatest(window.data(), count))
    {
        count = detector.getMinimumSamples();

        if (! input.readLatest(window.data(), count))
            count = 0;
    }

    if (count > 0)
    {
        const auto result = detector.detect(window.data(), count);

        // Mains hum on its own (a guitar plugged in, nothing played) is periodic too: 50 or 60 Hz, or a harmonic.
        // Right on one of them (within 1.5%) is taken for hum, not a note. (A string tuned 25 to 50 cents off near
        // them shows nothing until it's closer; no in-tune note is near.)
        const auto isHum = [](float f) {
            for (const float mains : { 50.0f, 60.0f, 100.0f, 120.0f, 150.0f, 180.0f })
                if (std::abs(f - mains) < mains * 0.015f)
                    return true;
            return false;
        };

        // What it hears with no note showing is the background (the hum, the noise), if it isn't a note itself (a
        // string already ringing when the tuner opens): measured between notes. A sudden rise is a pluck, not
        // background; it falls back quickly when it's quieter.
        const bool clearNote = result.valid && result.clarity > 0.8f && ! isHum(result.frequency);

        if (! reading.has_value() && pendingNote < 0 && result.level > 0.0f && ! clearNote)
        {
            if (background <= 0.0f || result.level < background)
                background = result.level;
            else if (result.level < background * 2.0f)
                background = 0.9f * background + 0.1f * result.level;

            if (result.level < background * 2.0f)
                backgroundHum = 0.9f * backgroundHum + 0.1f * (result.valid && isHum(result.frequency) ? 1.0f : 0.0f);
        }

        // A note faded close to the background is no longer read, as if the string had stopped: hum bends a low
        // string's period (a note needs 20 dB over it), noise only blurs it (12 dB over it is enough).
        const float margin = backgroundHum > 0.5f ? 10.0f : 4.0f;
        const bool pitched = result.valid && result.clarity > 0.8f && ! isHum(result.frequency) && result.level > background * margin;
        const int note = pitched ? TunerReading::fromFrequency(result.frequency, referenceA4).midiNote : -1;

        // Does it follow on from the note shown? The same note, or close to the last reading (a peg being turned
        // while the string rings, gliding into the next note).
        const bool follows = reading.has_value()
                          && (note == reading->midiNote || std::abs(1200.0f * std::log2(result.frequency / frequency)) < 20.0f);
        const bool newPluck = ! reading.has_value() || result.level > lastLevel * 1.5f;
        const bool established = framesOnNote >= 4;
        bool accept = false;

        if (pitched && follows)
        {
            accept = ! faded || newPluck;
        }
        else if (pitched)
        {
            // Somewhere else. Once a note is established, only with a new pluck (the sound gets louder): as a string
            // fades, the hum and the noise take over and the period found jumps to other notes; then the string has
            // stopped. Just after a pluck it can still change (the first readings, half silence, can be an octave
            // off), and it's shown when two readings in a row agree, so a one-off never reaches the needle.
            if (pendingNote == note)
                accept = true; // the second reading in a row of a new note (that came with a pluck)
            else if (reading.has_value() && established && ! newPluck)
                faded = true; // the string has died out: none of its readings now (the hold below lets the needle go)
            else
                pendingNote = note;
        }

        if (accept)
        {
            if (! follows || faded)
            {
                recent.clear(); // a new note or a new pluck: straight to it, not the median with what came before
                framesOnNote = 0;
            }

            faded = false;
            pendingNote = -1;
            ++framesOnNote;
            lastLevel = result.level;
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
    lastLevel = 0.0f;
    faded = false;
    framesOnNote = 0;
    pendingNote = -1;
}

} // namespace dark
