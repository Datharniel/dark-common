#include "dark/pedals/PedalDsp.h"
#include "dark/pedals/Pedals.h"

#include <array>
#include <cmath>

namespace dark::pedals
{

using namespace dark::pedal;

namespace
{
constexpr double knobSmoothingSeconds = 0.03;

/**
    Envelope filters (milestone 14): a resonant two-pole state-variable filter whose frequency follows how
    hard you play. Shared by Snarl (after the EHX Q-Tron and the Mu-Tron III) and Meow (after the Keeley
    Neutrino); the controls are from their manuals (notes/research/new-pedals-2026-11-13.md).
    - Gain: how far a normal pick attack sweeps the filter.
    - Peak: the resonance (the "quack").
    - Mode: low-pass, band-pass or high-pass (Snarl also Mix: band-pass with the dry guitar).
    - Range: Lo sweeps 200 Hz to 1.5 kHz ("vowel-like"), Hi 400 Hz to 3.5 kHz ("overtones").
    - Down: the filter starts high and falls as you play harder, instead of rising.
    The two differ in their envelope: Snarl's follows the pick at once and lets go quickly; Meow's is an
    optocoupler's, a light shining on a photocell, which opens a little more gently, follows loud notes
    more than soft ones, and keeps a slow memory of the last note as it lets go.
*/
class EnvelopeFilter final : public Pedal
{
public:
    enum class Character
    {
        quick, // Snarl
        opto   // Meow
    };

    explicit EnvelopeFilter(Character c) : character(c) {}

    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;
        q.prepare(sampleRate, knobSmoothingSeconds);
        outputGain.prepare(sampleRate, knobSmoothingSeconds);
        mixDry.prepare(sampleRate, 0.02);

        const bool opto = character == Character::opto;
        attack = coefficient(opto ? 0.009 : 0.002);
        release = coefficient(opto ? 0.09 : 0.07);
        memoryRelease = coefficient(0.7);
        reset();
    }

    void reset() noexcept override
    {
        q.snap();
        outputGain.snap();
        mixDry.snap();
        envelope = memory = 0.0f;

        for (auto& f : filters)
            f.reset();
    }

    void setParameters(const float* v) noexcept override
    {
        const float gain01 = std::clamp(v[0], 0.0f, 10.0f) / 10.0f;
        // Set on real DI recordings (peaks around -6 dBFS): at Gain 5 a firm pick opens the filter most of the
        // way and soft playing leaves it low; more than this and it sticks at the top, thin and quiet.
        sensitivity = expMap(gain01, 0.5f, 16.0f);
        q.setTarget(expMap(std::clamp(v[1], 0.0f, 10.0f) / 10.0f, 0.8f, character == Character::opto ? 9.0f : 12.0f));

        if (character == Character::quick)
        {
            // Snarl: Gain, Peak, Mode (LP, BP, HP, Mix), Range Hi, Down, Boost.
            mode = std::clamp((int) std::lround(v[2]), 0, 3);
            high = v[3] > 0.5f;
            down = v[4] > 0.5f;
            boost = v[5] > 0.5f;

            // Boost: the pre-amp drives the filter (Gain is then a volume too, as on the Q-Tron).
            preamp = boost ? expMap(gain01, 1.5f, 6.0f) : 1.0f;
            outputGain.setTarget(boost ? std::pow(preamp, -0.75f) : 1.0f); // louder with Gain, as on the Q-Tron, but not by much
        }
        else
        {
            // Meow: Gain, Peak, Level (dB), Filter (Low, Band, High), Range Hi, Down.
            outputGain.setTarget(dbToGain(std::clamp(v[2], -24.0f, 24.0f)));
            mode = std::clamp((int) std::lround(v[3]), 0, 2);
            high = v[4] > 0.5f;
            down = v[5] > 0.5f;
            boost = false;
            preamp = 1.0f;
        }

        mixDry.setTarget(mode == 3 ? 1.0f : 0.0f);
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        constexpr int step = 8; // the filter follows the envelope every 8 samples
        const float low = high ? 400.0f : 200.0f, top = high ? 3500.0f : 1500.0f;

        for (int start = 0; start < numSamples; start += step)
        {
            const int n = std::min(step, numSamples - start);

            for (int i = start; i < start + n; ++i)
            {
                float peak = 0.0f;

                for (int c = 0; c < numChannels; ++c)
                    peak = std::max(peak, std::abs(ch[c][i]));

                follow(peak);
            }

            // The opto cell answers loud notes more than soft ones (a light on a photocell), and remembers.
            const float drive = character == Character::opto ? std::max(envelope, 0.6f * memory) : envelope;
            float sweep = std::min(1.0f, drive * sensitivity);

            if (character == Character::opto)
                sweep = sweep * sweep * (3.0f - 2.0f * sweep);

            const float position = down ? 1.0f - sweep : sweep;
            const double frequency = expMap(position, low, top);
            const float resonance = q.skip(n);

            for (int c = 0; c < numChannels; ++c)
            {
                auto& f = filters[(size_t) c];
                f.setup(sampleRate, frequency, resonance);

                for (int i = start; i < start + n; ++i)
                {
                    const float x = ch[c][i];
                    const float in = boost ? std::tanh(preamp * x) : x; // driven, the filter saturates: "chewy"
                    const auto o = f.process(in);
                    const float wet = mode == 0 ? o.low : mode == 2 ? o.high : bandMakeup * (f.bandUnity(o) + lowMix * o.low);
                    const float dry = mixDry.get();
                    ch[c][i] = outputGain.get() * (wet * (mode == 3 ? 0.7f : 1.0f) + dry * 0.7f * x);
                }
            }

            outputGain.skip(n);
            mixDry.skip(n);
        }
    }

private:
    static constexpr float lowMix = 0.25f;     // as on a wah, the lows under the band-pass peak stay a little
    static constexpr float bandMakeup = 1.6f;  // band-pass at the default settings as loud as the guitar bypassed

    float coefficient(double seconds) const noexcept { return (float) std::exp(-1.0 / (seconds * sampleRate)); }

    void follow(float peak) noexcept
    {
        envelope = peak + (peak > envelope ? attack : release) * (envelope - peak);

        // The photocell's slow memory: it rises with the envelope and falls back over most of a second.
        memory = envelope > memory ? envelope : envelope + memoryRelease * (memory - envelope);
    }

    Character character;
    double sampleRate = 48000.0;
    LinearSmoother q, outputGain, mixDry;
    std::array<Svf, maxChannels> filters;
    float envelope = 0.0f, memory = 0.0f;
    float attack = 0.99f, release = 0.999f, memoryRelease = 0.9999f;
    float sensitivity = 8.0f, preamp = 1.0f;
    int mode = 1;
    bool high = false, down = false, boost = false;
};
} // namespace

std::unique_ptr<Pedal> makeEnvelopeFilter() { return std::make_unique<EnvelopeFilter>(EnvelopeFilter::Character::quick); }
std::unique_ptr<Pedal> makeOptoFilter() { return std::make_unique<EnvelopeFilter>(EnvelopeFilter::Character::opto); }

} // namespace dark::pedals
