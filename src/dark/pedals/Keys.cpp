#include "dark/dsp/Biquad.h"
#include "dark/pedals/PedalDsp.h"
#include "dark/pedals/Pedals.h"

#include <algorithm>
#include <cmath>

/**
    Pedals made for keyboards (Dark Purr), usable by any app: a rotary speaker, a keyboard EQ and a stereo
    auto-pan. Each works in mono or stereo, like the others.
*/
namespace dark::pedals
{

namespace
{
using namespace dark::pedal;

constexpr double knobSmoothingSeconds = 0.03;
constexpr float twoPi = 2.0f * std::numbers::pi_v<float>;

int samplesFor(double sampleRate, double milliseconds)
{
    return (int) std::ceil(sampleRate * milliseconds * 0.001);
}

//==============================================================================
/**
    Rotary speaker (Zoomies). The input (summed to mono, as a real cabinet takes it) goes through a valve-like
    preamp, then splits at 800 Hz: a horn above and a drum below, each spinning at its own speed, which they
    reach at their own pace (the light horn quickly, the heavy drum slowly) when Fast is switched. Each rotor
    moves its sound in time (Doppler: a swept short delay) and in level (the horn's mouth facing the mic or
    away), and its own mic pair hears it from two sides, so the sound turns round the room in stereo.

    Controls: Fast (switch), Drive, Balance (horn against drum), Spread (how far apart the mics are), Ramp (how
    quickly the rotors change speed), Level.
*/
class Rotary final : public Pedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;

        for (auto& rotor : rotors)
            for (auto& line : rotor.lines)
                line.prepare(samplesFor(sampleRate, maxDelayMs + 2.0));

        drive.prepare(sampleRate, knobSmoothingSeconds);
        balance.prepare(sampleRate, knobSmoothingSeconds);
        spread.prepare(sampleRate, knobSmoothingSeconds);
        level.prepare(sampleRate, knobSmoothingSeconds);

        crossLow.setCoefficients(Biquad::lowPass(sampleRate, crossoverHz));
        crossHigh.setCoefficients(Biquad::highPass(sampleRate, crossoverHz));
        crossLow2.setCoefficients(Biquad::lowPass(sampleRate, crossoverHz));
        crossHigh2.setCoefficients(Biquad::highPass(sampleRate, crossoverHz));
        hornTone.setCoefficients(Biquad::lowPass(sampleRate, 7000.0, 0.6));
        reset();
    }

    void reset() noexcept override
    {
        for (auto& rotor : rotors)
        {
            for (auto& line : rotor.lines)
                line.clear();

            rotor.speed = fast ? rotor.fastHz : rotor.slowHz;
        }

        rotors[0].phase = 0.0f;
        rotors[1].phase = 0.37f; // the rotors never start lined up

        crossLow.reset();
        crossHigh.reset();
        crossLow2.reset();
        crossHigh2.reset();
        hornTone.reset();
        drive.snap();
        balance.snap();
        spread.snap();
        level.snap();
    }

    void setParameters(const float* v) noexcept override
    {
        fast = v[0] > 0.5f;
        drive.setTarget(std::clamp(v[1], 0.0f, 10.0f) * 0.1f);
        balance.setTarget(std::clamp(v[2] * 0.01f, 0.0f, 1.0f));
        spread.setTarget(std::clamp(v[3], 0.0f, 10.0f) * 0.1f);
        ramp = std::clamp(v[4], 0.0f, 10.0f) * 0.1f;
        level.setTarget(dbToGain(std::clamp(v[5], -24.0f, 12.0f)));
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        // Ramp 0 = slow motors (the horn takes 1.6 s, the drum 6 s), 1 = quick (0.3 s and 1.2 s).
        const float hornTime = 1.6f - 1.3f * ramp, drumTime = 6.0f - 4.8f * ramp;
        const float hornCoefficient = 1.0f - std::exp(-1.0f / (hornTime * 0.25f * (float) sampleRate));
        const float drumCoefficient = 1.0f - std::exp(-1.0f / (drumTime * 0.25f * (float) sampleRate));
        const float samplesPerMs = (float) (sampleRate * 0.001);

        for (int i = 0; i < numSamples; ++i)
        {
            const float input = numChannels > 1 ? 0.5f * (ch[0][i] + ch[1][i]) : ch[0][i];

            // The preamp: clean at 0, a warm growl towards 10 (level kept about the same).
            const float d = drive.next();
            const float pre = 1.0f + 9.0f * d * d;
            const float driven = std::tanh(input * pre) / std::tanh(pre) * (1.0f - 0.15f * d) + input * 0.15f * d;
            const float x = d < 0.001f ? input : driven;

            const float low = crossLow2.processSample(crossLow.processSample(x));
            const float high = hornTone.processSample(crossHigh2.processSample(crossHigh.processSample(x)));

            auto& horn = rotors[0];
            auto& drum = rotors[1];
            horn.speed += hornCoefficient * ((fast ? horn.fastHz : horn.slowHz) - horn.speed);
            drum.speed += drumCoefficient * ((fast ? drum.fastHz : drum.slowHz) - drum.speed);

            const float s = spread.next();
            const float b = balance.next();
            const float hornGain = std::min(1.0f, 2.0f * b), drumGain = std::min(1.0f, 2.0f * (1.0f - b));
            float out[2] {};

            for (int r = 0; r < 2; ++r)
            {
                auto& rotor = rotors[(size_t) r];
                const float signal = r == 0 ? high : low;
                rotor.phase += rotor.speed / (float) sampleRate;
                rotor.phase -= std::floor(rotor.phase);

                // Two mics: the same mic when Spread is 0, facing each other (half a turn apart) at 10.
                for (int m = 0; m < 2; ++m)
                {
                    const float angle = twoPi * (rotor.phase + (m == 0 ? -0.25f : 0.25f) * s);
                    const float facing = std::cos(angle);   // 1: the mouth points at the mic
                    const float across = std::sin(angle);   // moving towards (+) or away from (-) the mic
                    const float delayMs = rotor.centreMs - rotor.sweepMs * across;
                    auto& line = rotor.lines[(size_t) m];
                    const float moved = line.read(delayMs * samplesPerMs);
                    line.push(signal);
                    const float gain = (1.0f - rotor.amDepth * 0.5f * (1.0f - facing)) * rotor.makeUp;
                    out[m] += moved * gain * (r == 0 ? hornGain : drumGain);
                }
            }

            const float g = level.next() * outputTrim;

            if (numChannels > 1)
            {
                ch[0][i] = out[0] * g;
                ch[1][i] = out[1] * g;
            }
            else
            {
                ch[0][i] = 0.5f * (out[0] + out[1]) * g;
            }
        }
    }

private:
    static constexpr double crossoverHz = 800.0;
    static constexpr double maxDelayMs = 4.0;
    static constexpr float outputTrim = 1.0f;

    struct Rotor
    {
        float slowHz, fastHz;      // turns per second
        float centreMs, sweepMs;   // Doppler: the delay swings this far round its centre
        float amDepth;             // level lost with the mouth turned away
        float makeUp;              // 1 / the RMS of the level swing: as loud as bypassed
        float phase = 0.0f, speed = 0.0f;
        std::array<DelayLine, 2> lines;
    };

    // The horn spins a little faster than the drum at both speeds (as on the real cabinets).
    // makeUp: the swing 1 - a/2 (1 - cos) has an RMS of sqrt((1 - a/2)^2 + a^2/8).
    std::array<Rotor, 2> rotors { Rotor { 0.83f, 6.7f, 1.6f, 0.55f, 0.55f, 1.332f, 0.0f, 0.0f, {} },
                                  Rotor { 0.67f, 5.8f, 1.6f, 0.25f, 0.3f, 1.168f, 0.0f, 0.0f, {} } };
    double sampleRate = 48000.0;
    bool fast = false;
    float ramp = 0.5f;
    LinearSmoother drive, balance, spread, level;
    Biquad crossLow, crossHigh, crossLow2, crossHigh2, hornTone;
};

//==============================================================================
/**
    Keyboard EQ (Lynx): a low cut for the rumble a piano's left hand or a synth's sub can bring, a bass and a
    treble shelf, a sweepable mid (body, honk or presence) and an output level. Gentle, musical curves: the
    shelves at 120 Hz and 5 kHz, the mid a wide bell.
*/
class KeysEq final : public Pedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;

        for (auto* smoother : { &lowCut, &bass, &mid, &midFrequency, &treble, &level })
            smoother->prepare(sampleRate, knobSmoothingSeconds);

        reset();
    }

    void reset() noexcept override
    {
        for (auto* smoother : { &lowCut, &bass, &mid, &midFrequency, &treble, &level })
            smoother->snap();

        for (auto& channel : filters)
            for (auto& filter : channel)
                filter.reset();

        updateFilters();
    }

    void setParameters(const float* v) noexcept override
    {
        lowCut.setTarget(std::clamp(v[0], 20.0f, 400.0f));
        bass.setTarget(std::clamp(v[1], -12.0f, 12.0f));
        mid.setTarget(std::clamp(v[2], -12.0f, 12.0f));
        midFrequency.setTarget(std::clamp(v[3], 200.0f, 5000.0f));
        treble.setTarget(std::clamp(v[4], -12.0f, 12.0f));
        level.setTarget(dbToGain(std::clamp(v[5], -12.0f, 12.0f)));
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        // The coefficients follow the smoothed controls every 32 samples.
        for (int start = 0; start < numSamples; start += subBlock)
        {
            const int n = std::min(subBlock, numSamples - start);

            for (auto* smoother : { &lowCut, &bass, &mid, &midFrequency, &treble })
                smoother->skip(n);

            updateFilters();

            for (int c = 0; c < numChannels; ++c)
            {
                float* x = ch[c] + start;

                for (auto& filter : filters[(size_t) c])
                    filter.process(x, n);
            }

            for (int i = 0; i < n; ++i)
            {
                const float g = level.next();

                for (int c = 0; c < numChannels; ++c)
                    ch[c][start + i] *= g;
            }
        }
    }

private:
    static constexpr int subBlock = 32;

    void updateFilters() noexcept
    {
        const auto cut = Biquad::highPass(sampleRate, lowCut.get(), 0.70710678);
        const auto low = Biquad::lowShelf(sampleRate, 120.0, 0.7, bass.get());
        const auto bell = Biquad::peak(sampleRate, midFrequency.get(), 0.8, mid.get());
        const auto high = Biquad::highShelf(sampleRate, 5000.0, 0.7, treble.get());

        for (auto& channel : filters)
        {
            channel[0].setCoefficients(cut);
            channel[1].setCoefficients(low);
            channel[2].setCoefficients(bell);
            channel[3].setCoefficients(high);
        }
    }

    double sampleRate = 48000.0;
    LinearSmoother lowCut, bass, mid, midFrequency, treble, level;
    std::array<std::array<Biquad, 4>, Pedal::maxChannels> filters;
};

//==============================================================================
/**
    Stereo auto-pan (Prance): the sound sways from side to side at a free rate or in time with the tempo (Sync).
    Equal-power: a sound in the middle keeps its level, and a stereo piano keeps its own image, moved as a whole.
    On a mono path there is no side to move to, so it does nothing.

    Controls: Rate, Sync (as the delays' choices: the beats one sway from left to right and back takes), Depth,
    Wave (Sine, Triangle, Square: soft edges, no clicks).
*/
class AutoPan final : public Pedal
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
    }

    void setParameters(const float* v) noexcept override
    {
        rateHz = std::clamp(v[0], 0.05f, 10.0f);
        sync = std::clamp((int) std::lround(v[1]), 0, 8);
        depth.setTarget(std::clamp(v[2] * 0.01f, 0.0f, 1.0f));
        wave = std::clamp((int) std::lround(v[3]), 0, 2);
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext& context) noexcept override
    {
        const double beats = syncBeats(sync);
        const double tempo = std::clamp(context.tempoBpm, 20.0, 400.0);
        lfo.setRate(beats > 0.0 ? (float) (tempo / 60.0 / beats) : rateHz);

        if (numChannels < 2)
        {
            lfo.skip(numSamples);
            depth.skip(numSamples);
            return;
        }

        for (int i = 0; i < numSamples; ++i)
        {
            const float phase = lfo.advance();
            const float shaped = wave == 1 ? Lfo::triangle(phase)
                               : wave == 2 ? std::tanh(4.0f * Lfo::sine(phase)) / std::tanh(4.0f)
                                           : Lfo::sine(phase);
            const float position = depth.next() * shaped; // -1 left, +1 right
            const float angle = (position + 1.0f) * 0.25f * std::numbers::pi_v<float>;
            ch[0][i] *= std::numbers::sqrt2_v<float> * std::cos(angle);
            ch[1][i] *= std::numbers::sqrt2_v<float> * std::sin(angle);
        }
    }

private:
    double sampleRate = 48000.0;
    Lfo lfo;
    LinearSmoother depth;
    float rateHz = 1.0f;
    int sync = 0, wave = 0;
};
} // namespace

std::unique_ptr<Pedal> makeRotary()
{
    return std::make_unique<Rotary>();
}

std::unique_ptr<Pedal> makeKeysEq()
{
    return std::make_unique<KeysEq>();
}

std::unique_ptr<Pedal> makeAutoPan()
{
    return std::make_unique<AutoPan>();
}

} // namespace dark::pedals
