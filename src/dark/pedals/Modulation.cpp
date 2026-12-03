#include "dark/pedals/PedalDsp.h"
#include "dark/pedals/Pedals.h"

namespace dark::pedals
{

using namespace dark::pedal;

namespace
{
constexpr double knobSmoothingSeconds = 0.05;

int samplesFor(double sampleRate, double ms)
{
    return (int) std::ceil(sampleRate * ms * 0.001);
}

//==============================================================================
/**
    Stereo chorus: two modulated voices per side around 7 ms, the right side's
    LFO a quarter cycle ahead, with a gentle treble roll-off on the wet signal.
    Mix 50% is the classic equal blend (both at full level, 3 dB down overall).
    Before the amp it runs in mono.
*/
class Chorus final : public Pedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;
        lfo.prepare(sampleRate);

        for (auto& line : lines)
            line.prepare(samplesFor(sampleRate, centreMs + maxDepthMs + 2.0));

        for (auto& f : damping)
            f.setCutoff(sampleRate, 7000.0);

        depthMs.prepare(sampleRate, knobSmoothingSeconds);
        mix.prepare(sampleRate, knobSmoothingSeconds);
        reset();
    }

    void reset() noexcept override
    {
        for (auto& line : lines)
            line.clear();

        for (auto& f : damping)
            f.reset();

        depthMs.snap();
        mix.snap();
    }

    void setParameters(const float* v) noexcept override
    {
        lfo.setRate(std::clamp(v[0], 0.01f, 10.0f));
        depthMs.setTarget(maxDepthMs * std::clamp(v[1], 0.0f, 10.0f) / 10.0f);
        mix.setTarget(std::clamp(v[2] * 0.01f, 0.0f, 1.0f));
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        const float samplesPerMs = (float) (sampleRate * 0.001);

        for (int i = 0; i < numSamples; ++i)
        {
            const float phase = lfo.advance();
            const float depth = depthMs.next() * samplesPerMs;
            const float centre = centreMs * samplesPerMs;
            const float m = mix.next();

            for (int c = 0; c < numChannels; ++c)
            {
                auto& line = lines[(size_t) c];
                const float offset = c == 0 ? 0.0f : 0.25f;
                const float a = line.read(centre + depth * Lfo::sine(phase + offset));
                const float b = line.read(centre + depth * Lfo::sine(phase + offset + 0.5f));
                const float dry = ch[c][i];
                line.push(dry);

                const float wet = damping[(size_t) c].lowPass(0.5f * (a + b));
                // Dry at full level up to 50% mix, wet at full level from 50%; -3 dB overall keeps the loudness.
                const auto gains = MixGains::fromPercent(100.0f * m);
                ch[c][i] = 0.7071f * (gains.dry * dry + gains.wet * wet);
            }
        }
    }

private:
    static constexpr float centreMs = 7.0f;
    static constexpr float maxDepthMs = 3.5f;

    double sampleRate = 48000.0;
    Lfo lfo;
    std::array<DelayLine, maxChannels> lines;
    std::array<OnePole, maxChannels> damping;
    LinearSmoother depthMs, mix;
};

//==============================================================================
/**
    Phaser: 4 to 12 first-order all-pass stages swept by a sine LFO from
    180 Hz upwards (Depth sets how far, up to about 8 kHz), with feedback, mixed
    equally with the dry signal. The right side's LFO is a quarter cycle ahead.
*/
class Phaser final : public Pedal
{
public:
    static constexpr int maxStages = 12;

    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;
        lfo.prepare(sampleRate);
        depth.prepare(sampleRate, knobSmoothingSeconds);
        feedback.prepare(sampleRate, knobSmoothingSeconds);
        reset();
    }

    void reset() noexcept override
    {
        for (auto& channel : state)
            channel = {};

        lastOutput = {};
        depth.snap();
        feedback.snap();
        shownStages = stages;
        stageFade = 1.0f;
    }

    void setParameters(const float* v) noexcept override
    {
        lfo.setRate(std::clamp(v[0], 0.01f, 10.0f));
        depth.setTarget(std::clamp(v[1], 0.0f, 10.0f));
        feedback.setTarget(std::clamp(v[2] * 0.01f, 0.0f, 0.95f));
        const int newStages = 4 + 2 * std::clamp((int) std::lround(v[3]), 0, 4);

        if (newStages != stages)
        {
            // From the sound heard now (mid-fade too) to the new count, over 10 ms: no click.
            shownStages = stageFade < 1.0f ? shownStages : stages;
            stages = newStages;
            stageFade = 0.0f;
        }
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        constexpr int step = 4;

        for (int start = 0; start < numSamples; start += step)
        {
            const int n = std::min(step, numSamples - start);
            const float phase = lfo.getPhase();
            lfo.skip(n);
            const float octaves = 0.55f * depth.skip(n);
            const float fadeStep = (float) (1.0 / (0.01 * sampleRate));

            for (int c = 0; c < numChannels; ++c)
            {
                const float u = 0.5f + 0.5f * Lfo::sine(phase + (c == 0 ? 0.0f : 0.25f));
                const double frequency = std::min(minFrequency * std::pow(2.0, (double) (octaves * u)), sampleRate * 0.45);
                const double t = std::tan(std::numbers::pi * frequency / sampleRate);
                const float a = (float) ((t - 1.0) / (t + 1.0));
                auto& s = state[(size_t) c];

                float fade = stageFade;

                for (int i = start; i < start + n; ++i)
                {
                    const float dry = ch[c][i];
                    float x = dry + feedback.get() * lastOutput[(size_t) c];
                    float oldTap = 0.0f, newTap = 0.0f;

                    // Every stage runs all the time (they stay settled), the output is taken after `stages`;
                    // while the count changes, the old tap fades out and the new one in.
                    for (int k = 0; k < maxStages; ++k)
                    {
                        // First-order all-pass: y = a*x + x[n-1] - a*y[n-1], in one state variable.
                        const float y = a * x + s[(size_t) k];
                        s[(size_t) k] = x - a * y;
                        x = y;

                        if (k + 1 == shownStages)
                            oldTap = x;

                        if (k + 1 == stages)
                            newTap = x;
                    }

                    const float wet = fade < 1.0f ? oldTap + fade * (newTap - oldTap) : newTap;
                    fade = std::min(1.0f, fade + fadeStep);
                    lastOutput[(size_t) c] = feedbackSaturate(wet);
                    ch[c][i] = outputGain * (dry + wet);
                }

                if (c == numChannels - 1)
                    stageFade = fade;
            }

            feedback.skip(n);
        }
    }

private:
    static constexpr double minFrequency = 180.0;
    // The equal blend loses level where the notches sweep; this keeps the phaser as loud as bypassed
    // (measured on the player's DI recordings, 12 Nov 2026: 0.5 was 2.6 dB quieter).
    static constexpr float outputGain = 0.67f;

    double sampleRate = 48000.0;
    Lfo lfo;
    LinearSmoother depth, feedback;
    int stages = 4, shownStages = 4;
    float stageFade = 1.0f;
    std::array<std::array<float, maxStages>, maxChannels> state {};
    std::array<float, maxChannels> lastOutput {};
};

//==============================================================================
/**
    Flanger: a short delay (Manual sets where it sits, 0.25 to 4 ms) swept up
    to three octaves longer by the LFO, with feedback for the jet sound, mixed
    equally with the dry signal. The right side's LFO is a quarter cycle ahead.
*/
class Flanger final : public Pedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;
        lfo.prepare(sampleRate);

        for (auto& line : lines)
            line.prepare(samplesFor(sampleRate, maxDelayMs + 1.0));

        baseMs.prepare(sampleRate, knobSmoothingSeconds);
        depthOctaves.prepare(sampleRate, knobSmoothingSeconds);
        feedback.prepare(sampleRate, knobSmoothingSeconds);
        reset();
    }

    void reset() noexcept override
    {
        for (auto& line : lines)
            line.clear();

        lastWet = {};
        baseMs.snap();
        depthOctaves.snap();
        feedback.snap();
    }

    void setParameters(const float* v) noexcept override
    {
        lfo.setRate(std::clamp(v[0], 0.01f, 10.0f));
        depthOctaves.setTarget(3.0f * std::clamp(v[1], 0.0f, 10.0f) / 10.0f);
        feedback.setTarget(std::clamp(v[2] * 0.01f, 0.0f, 0.95f));
        baseMs.setTarget(expMap(std::clamp(v[3], 0.0f, 10.0f) / 10.0f, 0.25f, 4.0f));
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        const float samplesPerMs = (float) (sampleRate * 0.001);

        for (int i = 0; i < numSamples; ++i)
        {
            const float phase = lfo.advance();
            const float base = baseMs.next();
            const float octaves = depthOctaves.next();
            const float fb = feedback.next();

            for (int c = 0; c < numChannels; ++c)
            {
                const float u = 0.5f + 0.5f * Lfo::sine(phase + (c == 0 ? 0.0f : 0.25f));
                const float delayMs = std::min(maxDelayMs, base * std::exp2(octaves * u));
                auto& line = lines[(size_t) c];
                const float wet = line.read(delayMs * samplesPerMs);
                const float dry = ch[c][i];
                line.push(dry + fb * feedbackSaturate(lastWet[(size_t) c]));
                lastWet[(size_t) c] = wet;
                ch[c][i] = outputGain * (dry + wet);
            }
        }
    }

private:
    static constexpr float maxDelayMs = 20.0f;
    static constexpr float outputGain = 0.63f; // the equal blend plus 2 dB: the sweeping notches eat level on low notes

    double sampleRate = 48000.0;
    Lfo lfo;
    std::array<DelayLine, maxChannels> lines;
    std::array<float, maxChannels> lastWet {};
    LinearSmoother baseMs, depthOctaves, feedback;
};

//==============================================================================
/**
    Tremolo: sine, triangle or (rounded) square volume modulation.
    Pan mode (after the amp) moves the sound between left and right instead.
*/
class Tremolo final : public Pedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;
        lfo.prepare(sampleRate);
        depth.prepare(sampleRate, knobSmoothingSeconds);
        reset();
    }

    void reset() noexcept override
    {
        lfo.setPhase(0.0f);
        depth.snap();
        previousWave = wave;
        waveFade = 1.0f;
    }

    void setParameters(const float* v) noexcept override
    {
        lfo.setRate(std::clamp(v[0], 0.1f, 20.0f));
        depth.setTarget(std::clamp(v[1] * 0.01f, 0.0f, 1.0f));
        const int newWave = std::clamp((int) std::lround(v[2]), 0, 2);

        if (newWave != wave)
        {
            previousWave = wave; // the old shape fades into the new one over 10 ms: no click
            wave = newWave;
            waveFade = 0.0f;
        }

        pan = v[3] > 0.5f;
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        const float fadeStep = (float) (1.0 / (0.01 * sampleRate));

        for (int i = 0; i < numSamples; ++i)
        {
            const float phase = lfo.advance();
            float shaped = shape(wave, phase);
            float meanSquare = meanSquareOf(wave);

            if (waveFade < 1.0f)
            {
                shaped = shape(previousWave, phase) + waveFade * (shaped - shape(previousWave, phase));
                meanSquare = meanSquareOf(previousWave) + waveFade * (meanSquare - meanSquareOf(previousWave));
                waveFade = std::min(1.0f, waveFade + fadeStep);
            }

            const float u = 0.5f + 0.5f * shaped;
            const float d = depth.next();

            // The dips take level away: make it up, so the tremolo is as loud as bypassed at any depth.
            const float makeUp = 1.0f / std::sqrt(std::max(0.2f, 1.0f - d + d * d * meanSquare));

            if (pan && numChannels > 1)
            {
                ch[0][i] *= makeUp * (1.0f - d * u);
                ch[1][i] *= makeUp * (1.0f - d * (1.0f - u));
            }
            else
            {
                const float g = makeUp * (1.0f - d * u);

                for (int c = 0; c < numChannels; ++c)
                    ch[c][i] *= g;
            }
        }
    }

private:
    /** Power of (1 - d u) over a cycle is 1 - d + d^2 E[u^2]; E[u^2] for each wave (sine, triangle, rounded square). */
    static float meanSquareOf(int which) noexcept { return which == 1 ? 1.0f / 3.0f : which == 2 ? 0.47f : 0.375f; }

    static float shape(int which, float phase) noexcept
    {
        switch (which)
        {
            case 1: return Lfo::triangle(phase);
            case 2: return std::tanh(4.0f * Lfo::sine(phase)) / std::tanh(4.0f); // square with soft edges, no clicks
            default: return Lfo::sine(phase);
        }
    }

    double sampleRate = 48000.0;
    Lfo lfo;
    LinearSmoother depth;
    int wave = 0, previousWave = 0;
    float waveFade = 1.0f;
    bool pan = false;
};

//==============================================================================
/** Vibrato: pitch modulation from a swept short delay, fully wet. */
class Vibrato final : public Pedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;
        lfo.prepare(sampleRate);

        for (auto& line : lines)
            line.prepare(samplesFor(sampleRate, minDelayMs + maxSweepMs + 1.0));

        sweepMs.prepare(sampleRate, knobSmoothingSeconds);
        reset();
    }

    void reset() noexcept override
    {
        for (auto& line : lines)
            line.clear();

        sweepMs.snap();
    }

    void setParameters(const float* v) noexcept override
    {
        lfo.setRate(std::clamp(v[0], 0.1f, 15.0f));
        sweepMs.setTarget(maxSweepMs * std::clamp(v[1], 0.0f, 10.0f) / 10.0f);
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        const float samplesPerMs = (float) (sampleRate * 0.001);

        for (int i = 0; i < numSamples; ++i)
        {
            const float u = 0.5f + 0.5f * Lfo::sine(lfo.advance());
            const float delay = (minDelayMs + sweepMs.next() * u) * samplesPerMs;

            for (int c = 0; c < numChannels; ++c)
            {
                auto& line = lines[(size_t) c];
                const float wet = line.read(delay);
                line.push(ch[c][i]);
                ch[c][i] = wet;
            }
        }
    }

private:
    static constexpr float minDelayMs = 0.3f;
    static constexpr float maxSweepMs = 2.5f;

    double sampleRate = 48000.0;
    Lfo lfo;
    std::array<DelayLine, maxChannels> lines;
    LinearSmoother sweepMs;
};
} // namespace

std::unique_ptr<Pedal> makeChorus() { return std::make_unique<Chorus>(); }
std::unique_ptr<Pedal> makePhaser() { return std::make_unique<Phaser>(); }
std::unique_ptr<Pedal> makeFlanger() { return std::make_unique<Flanger>(); }
std::unique_ptr<Pedal> makeTremolo() { return std::make_unique<Tremolo>(); }
std::unique_ptr<Pedal> makeVibrato() { return std::make_unique<Vibrato>(); }

} // namespace dark::pedals
