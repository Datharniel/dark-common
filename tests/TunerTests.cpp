// The tuner's tests: they run in every app that uses dark-common (each adds ${DARK_COMMON_TESTS} to its tests).

#include "dark/dsp/Tuner.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <numbers>
#include <random>
#include <vector>

namespace
{
std::vector<float> sine(double frequency, double sampleRate, int numSamples, float amplitude = 0.5f)
{
    std::vector<float> s((size_t) numSamples);

    for (int i = 0; i < numSamples; ++i)
        s[(size_t) i] = amplitude * (float) std::sin(2.0 * std::numbers::pi * frequency * i / sampleRate);

    return s;
}

/** Guitar-like tone: weak fundamental, strong harmonics (a low string through a pickup). */
std::vector<float> harmonicTone(double fundamental, double sampleRate, int numSamples)
{
    std::vector<float> s((size_t) numSamples, 0.0f);
    const float amplitudes[] = { 0.15f, 0.5f, 0.35f, 0.25f, 0.15f, 0.1f };

    for (int h = 0; h < 6; ++h)
        for (int i = 0; i < numSamples; ++i)
            s[(size_t) i] += amplitudes[h] * (float) std::sin(2.0 * std::numbers::pi * fundamental * (h + 1) * i / sampleRate + h);

    return s;
}

/** A plucked string: decaying harmonics, slightly stretched (as real strings), a little noise; `level` scales it. */
std::vector<float> pluck(double f, double sampleRate, double seconds, double level, unsigned seed)
{
    std::mt19937 rng(seed);
    std::normal_distribution<double> noise(0.0, 1.0);
    std::vector<float> x((size_t) (seconds * sampleRate));
    const double amps[] = { 0.6, 1.0, 0.7, 0.5, 0.35, 0.25 };

    for (size_t i = 0; i < x.size(); ++i)
    {
        const double t = (double) i / sampleRate;
        double s = 0.0;

        for (int h = 1; h <= 6; ++h)
        {
            const double fh = f * h * std::sqrt(1.0 + 5.0e-5 * h * h);

            if (fh < 0.45 * sampleRate)
                s += amps[h - 1] * std::exp(-t * (1.0 + 0.6 * h)) * std::sin(2.0 * std::numbers::pi * fh * t + h);
        }

        x[i] = (float) (level * s + 0.0005 * noise(rng));
    }

    return x;
}

float centsBetween(float measured, float expected)
{
    return 1200.0f * std::log2(measured / expected);
}

int noteOf(double frequency)
{
    return (int) std::lround(69.0 + 12.0 * std::log2(frequency / 440.0));
}
} // namespace

//==============================================================================
TEST_CASE("Tuner detects pure tones from 30 Hz to 1 kHz within 1 cent", "[dark][tuner]")
{
    const double fs = GENERATE(44100.0, 48000.0, 96000.0);
    const double frequency = GENERATE(30.0, 41.2034, 55.0, 82.4069, 110.0, 196.0, 329.628, 440.0, 987.767);
    INFO("rate " << fs << ", frequency " << frequency);

    dark::TunerInput input;
    input.prepare(fs);
    const auto tone = sine(frequency, fs, (int) (0.3 * fs));
    input.push(tone.data(), (int) tone.size());

    dark::PitchDetector detector;
    detector.prepare(input.getDecimatedRate());
    std::vector<float> window((size_t) detector.getRequiredSamples());
    REQUIRE(input.readLatest(window.data(), (int) window.size()));

    const auto result = detector.detect(window.data());
    REQUIRE(result.valid);
    REQUIRE(std::abs(centsBetween(result.frequency, (float) frequency)) < 1.0f);
}

TEST_CASE("Tuner finds the fundamental of a harmonic-rich low string", "[dark][tuner]")
{
    const double fs = GENERATE(44100.0, 48000.0);
    const double frequency = GENERATE(41.2034, 61.7354, 82.4069); // E1 (8-string), B1 (7-string), E2

    dark::TunerInput input;
    input.prepare(fs);
    const auto tone = harmonicTone(frequency, fs, (int) (0.3 * fs));
    input.push(tone.data(), (int) tone.size());

    dark::PitchDetector detector;
    detector.prepare(input.getDecimatedRate());
    std::vector<float> window((size_t) detector.getRequiredSamples());
    REQUIRE(input.readLatest(window.data(), (int) window.size()));

    const auto result = detector.detect(window.data());
    REQUIRE(result.valid);
    REQUIRE(std::abs(centsBetween(result.frequency, (float) frequency)) < 2.0f); // no octave error
}

TEST_CASE("Tuner ignores silence and noise, and needs enough audio", "[dark][tuner]")
{
    dark::TunerInput input;
    input.prepare(48000.0);

    dark::PitchDetector detector;
    detector.prepare(input.getDecimatedRate());
    std::vector<float> window((size_t) detector.getRequiredSamples());
    REQUIRE_FALSE(input.readLatest(window.data(), (int) window.size())); // nothing written yet

    std::vector<float> silence(48000, 0.0f);
    input.push(silence.data(), (int) silence.size());
    REQUIRE(input.readLatest(window.data(), (int) window.size()));
    REQUIRE_FALSE(detector.detect(window.data()).valid);

    std::mt19937 rng(7);
    std::uniform_real_distribution<float> uniform(-0.15f, 0.15f);
    std::vector<float> noise(48000);
    for (auto& v : noise)
        v = uniform(rng);
    input.push(noise.data(), (int) noise.size());
    REQUIRE(input.readLatest(window.data(), (int) window.size()));
    const auto r = detector.detect(window.data());
    REQUIRE_FALSE((r.valid && r.clarity > 0.8f));
}

TEST_CASE("Tuner names notes and cents against the reference", "[dark][tuner]")
{
    auto a4 = dark::TunerReading::fromFrequency(440.0f, 440.0f);
    REQUIRE(a4.noteName == "A");
    REQUIRE(a4.octave == 4);
    REQUIRE(a4.cents == Catch::Approx(0.0f).margin(0.01));

    auto lowE = dark::TunerReading::fromFrequency(41.2034f, 440.0f);
    REQUIRE(lowE.noteName == "E");
    REQUIRE(lowE.octave == 1);
    REQUIRE(lowE.cents == Catch::Approx(0.0f).margin(0.05));

    // A 440 Hz tone is about +31.8 cents sharp of A4 when the reference is 432 Hz.
    auto sharp = dark::TunerReading::fromFrequency(440.0f, 432.0f);
    REQUIRE(sharp.noteName == "A");
    REQUIRE(sharp.cents == Catch::Approx(31.77f).margin(0.05));

    auto flatF = dark::TunerReading::fromFrequency(87.0f, 440.0f); // F2 is 87.31 Hz
    REQUIRE(flatF.noteName == "F");
    REQUIRE(flatF.cents < 0.0f);
}

TEST_CASE("Tuner reads plucked strings from B0 to E6, a little flat or sharp", "[dark][tuner]")
{
    const double frequency = GENERATE(30.87, 41.2, 82.41, 110.0, 196.0, 329.63, 659.26, 1318.5);
    const double off = GENERATE(-7.0, 0.0, 12.0);
    const double f = frequency * std::pow(2.0, off / 1200.0);
    INFO("frequency " << f);

    dark::TunerInput input;
    input.prepare(48000.0);
    const auto x = pluck(f, 48000.0, 0.4, 0.3, 1);
    input.push(x.data(), (int) x.size());

    dark::PitchDetector detector;
    detector.prepare(input.getDecimatedRate());
    std::vector<float> window((size_t) detector.getRequiredSamples());
    REQUIRE(input.readLatest(window.data(), (int) window.size()));

    const auto result = detector.detect(window.data());
    REQUIRE(result.valid);
    const auto reading = dark::TunerReading::fromFrequency(result.frequency, 440.0f);
    REQUIRE(reading.midiNote == noteOf(frequency));
    REQUIRE(reading.cents == Catch::Approx(off).margin(1.5));
}

TEST_CASE("Tuner: a quiet, fading string reads right or not at all (never a wild guess)", "[dark][tuner]")
{
    const double frequency = GENERATE(41.2, 82.41, 196.0, 659.26);
    dark::TunerInput input;
    input.prepare(48000.0);
    dark::TunerReader reader;
    const auto x = pluck(frequency, 48000.0, 1.0, 0.003, 3); // about -50 dBFS
    const int hop = 1600; // 30 updates a second

    for (int at = 0; at + hop <= (int) x.size(); at += hop)
    {
        input.push(x.data() + at, hop);
        reader.update(input, 440.0f);

        if (reader.hasReading())
        {
            INFO("frequency " << frequency << " at " << at);
            REQUIRE(reader.getReading().midiNote == noteOf(frequency));
            REQUIRE(std::abs(reader.getReading().cents) < 8.0f);
        }
    }
}

TEST_CASE("TunerReader: steady on a note, holds it half a second after the string stops, then lets go", "[dark][tuner]")
{
    dark::TunerInput input;
    input.prepare(48000.0);
    dark::TunerReader reader(30);
    const int hop = 1600;

    auto tone = harmonicTone(110.0, 48000.0, 48000);
    for (int at = 0; at + hop <= (int) tone.size(); at += hop)
    {
        input.push(tone.data() + at, hop);
        reader.update(input, 440.0f);
    }

    REQUIRE(reader.hasReading());
    REQUIRE(reader.getReading().noteName == "A");
    REQUIRE(reader.getReading().octave == 2);
    REQUIRE(std::abs(reader.getReading().cents) < 1.0f);

    std::vector<float> silence((size_t) hop, 0.0f);
    for (int i = 0; i < 10; ++i) // a third of a second: still held
    {
        input.push(silence.data(), hop);
        reader.update(input, 440.0f);
    }
    REQUIRE(reader.hasReading());

    for (int i = 0; i < 10; ++i) // past half a second: gone
    {
        input.push(silence.data(), hop);
        reader.update(input, 440.0f);
    }
    REQUIRE_FALSE(reader.hasReading());
}

//==============================================================================
// The needle in real life: mains hum, a string fading into it, a peg turned while the string rings.

namespace
{
/** A pluck at `start` seconds (decaying harmonics, slightly stretched), mains hum and a little noise throughout. */
std::vector<float> scene(double seconds, double fs, double f, double start, double level, double hum, double humHz,
                         double glideCents = 0.0, double decay = 1.0, unsigned seed = 5)
{
    std::mt19937 rng(seed);
    std::normal_distribution<double> noise(0.0, 1.0);
    std::vector<float> x((size_t) (seconds * fs));
    const double amps[] = { 0.6, 1.0, 0.7, 0.5, 0.35, 0.25 };
    std::vector<double> phase(7, 0.0);

    for (size_t i = 0; i < x.size(); ++i)
    {
        const double t = (double) i / fs, u = t - start;
        double s = 0.0;

        if (u >= 0.0 && level > 0.0)
        {
            // A peg turned while the string rings: the pitch glides by `glideCents` over the note's length.
            const double now = f * std::pow(2.0, (glideCents * std::min(1.0, u / (seconds - start)) - glideCents) / 1200.0);

            for (int h = 1; h <= 6; ++h)
            {
                phase[(size_t) h] += 2.0 * std::numbers::pi * now * h * std::sqrt(1.0 + 1.0e-4 * h * h) / fs;
                s += amps[h - 1] * std::exp(-u * decay * (1.0 + 0.6 * h)) * std::sin(phase[(size_t) h] + h);
            }
        }

        x[i] = (float) (level * s + hum * (std::sin(2.0 * std::numbers::pi * humHz * t) + 0.3 * std::sin(2.0 * std::numbers::pi * 3.0 * humHz * t))
                        + 0.0005 * noise(rng));
    }

    return x;
}

/** Runs a reader over `x` at 30 updates a second; calls `each(time, reader)` after every update. */
template <typename Each>
void play(const std::vector<float>& x, double fs, dark::TunerReader& reader, dark::TunerInput& input, Each&& each)
{
    const int hop = (int) (fs / 30.0);

    for (int at = 0; at + hop <= (int) x.size(); at += hop)
    {
        input.push(x.data() + at, hop);
        reader.update(input, 440.0f);
        each((at + hop) / fs, reader);
    }
}
} // namespace

TEST_CASE("TunerReader: mains hum with nothing played isn't a note", "[dark][tuner]")
{
    const double humHz = GENERATE(50.0, 60.0);
    dark::TunerInput input;
    input.prepare(48000.0);
    dark::TunerReader reader;
    int shown = 0;
    play(scene(2.0, 48000.0, 110.0, 0.0, 0.0, 0.01, humHz), 48000.0, reader, input,
         [&](double, const dark::TunerReader& r) { shown += r.hasReading() ? 1 : 0; });
    REQUIRE(shown == 0);
}

TEST_CASE("TunerReader: in mains hum, a string reads right as it fades, then lets go (never a wrong note)", "[dark][tuner]")
{
    const double humHz = GENERATE(50.0, 60.0);
    const double frequency = GENERATE(30.87, 41.2, 61.74, 82.41, 110.0, 196.0, 329.63);
    INFO("hum " << humHz << " Hz, frequency " << frequency);

    dark::TunerInput input;
    input.prepare(48000.0);
    dark::TunerReader reader;
    int shown = 0;
    play(scene(3.0, 48000.0, frequency, 0.5, 0.3, 0.01, humHz), 48000.0, reader, input, [&](double, const dark::TunerReader& r) {
        if (! r.hasReading())
            return;

        ++shown;
        REQUIRE(r.getReading().midiNote == noteOf(frequency));
        REQUIRE(std::abs(r.getReading().cents) < 4.0f);
    });
    REQUIRE(shown > 15); // half a second and more
}

TEST_CASE("TunerReader: a peg turned while the string rings, into the next note: the needle follows it all the way", "[dark][tuner]")
{
    // E2 from 60 cents flat (D#2 +40) up to in tune, over 2.5 s of a long-ringing string.
    dark::TunerInput input;
    input.prepare(48000.0);
    dark::TunerReader reader;
    double lastShown = 0.0, longestGap = 0.0;
    float lastCents = 0.0f;
    int lastNote = 0;

    play(scene(3.0, 48000.0, 82.41, 0.5, 0.3, 0.003, 50.0, 60.0, 0.25), 48000.0, reader, input, [&](double t, const dark::TunerReader& r) {
        if (t < 0.7)
            return;

        if (r.hasReading())
        {
            if (lastShown > 0.0)
                longestGap = std::max(longestGap, t - lastShown);

            lastShown = t;
            lastCents = r.getReading().cents;
            lastNote = r.getReading().midiNote;
        }
    });

    REQUIRE(longestGap < 0.1); // never lost on the way
    REQUIRE(lastShown > 2.9);
    REQUIRE(lastNote == noteOf(82.41)); // E2, crossed over from D#2
    REQUIRE(std::abs(lastCents) < 3.0f);
}

TEST_CASE("TunerReader: another string plucked while the last still shows: straight to it; the attack is never shown an octave off", "[dark][tuner]")
{
    // E2, then A2 plucked a second later (louder than the fading E2).
    auto x = scene(3.0, 48000.0, 82.41, 0.5, 0.3, 0.003, 50.0);
    const auto a = scene(3.0, 48000.0, 110.0, 1.5, 0.3, 0.0, 50.0, 0.0, 1.0, 9);
    for (size_t i = 0; i < x.size(); ++i)
        x[i] += a[i];

    dark::TunerInput input;
    input.prepare(48000.0);
    dark::TunerReader reader;
    double firstA = -1.0;

    play(x, 48000.0, reader, input, [&](double t, const dark::TunerReader& r) {
        if (! r.hasReading())
            return;

        const auto note = r.getReading().midiNote;
        INFO("at " << t << " s: note " << note);
        REQUIRE((note == noteOf(82.41) || note == noteOf(110.0))); // never an octave or anything else

        if (t < 1.5)
            REQUIRE(note == noteOf(82.41));

        if (note == noteOf(110.0) && firstA < 0.0)
            firstA = t;
    });

    REQUIRE(firstA > 1.5);
    REQUIRE(firstA < 1.75); // within about a quarter of a second of the pluck
}
