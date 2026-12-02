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
