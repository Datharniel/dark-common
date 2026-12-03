#include "dark/dsp/Biquad.h"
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
    One swell: when a note starts it fades in over Attack (an S-curve, like tape played backwards), then
    fades out over Decay (to -60 dB). A new note while it sounds first dips to silence in 3 ms (no click),
    then swells again.
*/
class Swell
{
public:
    void prepare(double newSampleRate) noexcept
    {
        sampleRate = newSampleRate;
        dipStep = (float) (1.0 / (0.003 * sampleRate));
        reset();
    }

    void reset() noexcept
    {
        stage = Stage::idle;
        level = 0.0f;
        progress = 0.0f;
    }

    void setTimes(float attackMs, float decayMs) noexcept
    {
        attackStep = (float) (1.0 / std::max(1.0, attackMs * 0.001 * sampleRate));
        decayCoefficient = (float) std::exp(std::log(0.001) / std::max(1.0, decayMs * 0.001 * sampleRate));
    }

    void trigger() noexcept { stage = level > 0.0005f ? Stage::dip : Stage::attack, progress = 0.0f; }

    /** Looping: the swell starts again by itself once it has faded 30 dB (a tremolo, or a slow pulse). */
    void setLooping(bool shouldLoop) noexcept { looping = shouldLoop; }

    float next() noexcept
    {
        if (looping && (stage == Stage::idle || (stage == Stage::decay && level < 0.03f)))
            trigger();

        switch (stage)
        {
            case Stage::idle:
                break;

            case Stage::dip:
                level = std::max(0.0f, level - dipStep);

                if (level <= 0.0f)
                {
                    stage = Stage::attack;
                    progress = 0.0f;
                }
                break;

            case Stage::attack:
                progress = std::min(1.0f, progress + attackStep);
                level = progress * progress * (3.0f - 2.0f * progress);

                if (progress >= 1.0f)
                    stage = Stage::decay;
                break;

            case Stage::decay:
                level *= decayCoefficient;

                if (level < 1.0e-5f)
                {
                    level = 0.0f;
                    stage = Stage::idle;
                }
                break;
        }

        return level;
    }

private:
    enum class Stage
    {
        idle,
        dip,
        attack,
        decay
    };

    double sampleRate = 48000.0;
    Stage stage = Stage::idle;
    float level = 0.0f, progress = 0.0f;
    float attackStep = 0.001f, decayCoefficient = 0.9999f, dipStep = 0.007f;
    bool looping = false;
};

/**
    Finds the start of each note: a fast envelope jumping well above a slow one, above a floor. Sensitivity
    lowers both the jump needed and the floor. A note cannot start again within 40 ms.
*/
class OnsetDetector
{
public:
    void prepare(double newSampleRate) noexcept
    {
        sampleRate = newSampleRate;
        fastAttack = coefficient(0.0008);
        fastRelease = coefficient(0.02);
        slowAttack = coefficient(0.03);
        slowRelease = coefficient(0.08);
        holdSamples = (int) (0.04 * sampleRate);
        reset();
    }

    void reset() noexcept
    {
        fast = slow = 0.0f;
        hold = 0;
    }

    void setSensitivity(float sensitivity01, float floorTrimDb) noexcept
    {
        jump = expMap(1.0f - sensitivity01, 1.3f, 3.0f);
        floor = dbToGain(-34.0f - 30.0f * sensitivity01 + floorTrimDb);
    }

    /** True on the sample a note starts. */
    bool next(float x) noexcept
    {
        const float a = std::abs(x);
        fast = a + (a > fast ? fastAttack : fastRelease) * (fast - a);
        slow = a + (a > slow ? slowAttack : slowRelease) * (slow - a);

        if (hold > 0)
        {
            --hold;
            return false;
        }

        if (fast > floor && fast > jump * slow + floor * 0.25f)
        {
            hold = holdSamples;
            return true;
        }

        return false;
    }

private:
    float coefficient(double seconds) const noexcept { return (float) std::exp(-1.0 / (seconds * sampleRate)); }

    double sampleRate = 48000.0;
    float fast = 0.0f, slow = 0.0f;
    float fastAttack = 0.9f, fastRelease = 0.999f, slowAttack = 0.999f, slowRelease = 0.9999f;
    float jump = 2.0f, floor = 0.001f;
    int hold = 0, holdSamples = 1920;
};

//==============================================================================
/**
    Stalk: attack and decay swells after the EHX Attack Decay (2019) "tape reverse simulator" (from a review
    of it; its manual could not be read: notes/research/new-pedals-2026-11-13.md).
    - Each note fades in over Attack and away over Decay: the guitar's own pick attack disappears, as if the
      tape ran backwards.
    - Sensitivity: how gently a note may start and still be heard as a new one.
    - Mono: one swell for everything (each new pick starts it again). Poly: the guitar is split into four
      bands (below 300 Hz, to 700 Hz, to 1.6 kHz, above), each with its own detector and swell, so a new
      note in another register swells on its own while the others ring on. Notes in the same band share one.
    - Loop: the swells start again by themselves when they have faded (the original's continuous mode):
      short times make a tremolo, long ones a slow pulse; a picked note still starts the cycle afresh.
    - Fuzz (on its switch): a fuzz before the swells, Gain and Tone its own, levelled.
    - Blend: the dry guitar against the swells; Volume: the output.
*/
class AttackDecay final : public Pedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;
        blend.prepare(sampleRate, knobSmoothingSeconds);
        volume.prepare(sampleRate, knobSmoothingSeconds);
        fuzzMix.prepare(sampleRate, 0.02);
        polyMix.prepare(sampleRate, 0.02);

        for (auto& s : swells)
            s.prepare(sampleRate);

        for (auto& d : detectors)
            d.prepare(sampleRate);

        mono.prepare(sampleRate);
        monoDetector.prepare(sampleRate);

        for (size_t k = 0; k < splits.size(); ++k)
            for (auto& f : splits[k])
                f.setCoefficients(Biquad::lowPass(sampleRate, crossovers[k], 0.7071));

        for (auto& f : fuzzHighPass)
            f.setCutoff(sampleRate, 90.0);

        appliedTone = -1.0f;
        reset();
    }

    void reset() noexcept override
    {
        blend.snap();
        volume.snap();
        fuzzMix.snap();
        polyMix.snap();
        mono.reset();
        monoDetector.reset();

        for (auto& s : swells)
            s.reset();

        for (auto& d : detectors)
            d.reset();

        for (auto& band : splits)
            for (auto& f : band)
                f.reset();

        for (auto& f : fuzzTone)
            f.reset();

        for (auto& f : fuzzHighPass)
            f.reset();
    }

    void setParameters(const float* v) noexcept override
    {
        const float attackMs = std::clamp(v[0], 5.0f, 3000.0f), decayMs = std::clamp(v[1], 30.0f, 8000.0f);
        mono.setTimes(attackMs, decayMs);

        for (auto& s : swells)
            s.setTimes(attackMs, decayMs);

        const float sensitivity01 = std::clamp(v[2], 0.0f, 10.0f) / 10.0f;
        monoDetector.setSensitivity(sensitivity01, 0.0f);

        for (auto& d : detectors)
            d.setSensitivity(sensitivity01, -6.0f); // each band carries only part of the guitar

        blend.setTarget(std::clamp(v[3], 0.0f, 100.0f) * 0.01f);
        volume.setTarget(dbToGain(std::clamp(v[4], -24.0f, 24.0f)) * makeup);

        // The fuzz: up to about 34 dB of gain into a soft, slightly asymmetric clip, levelled back down.
        fuzzGain = dbToGain(6.0f + 28.0f * std::clamp(v[5], 0.0f, 10.0f) / 10.0f);
        tone = std::clamp(v[6], 0.0f, 10.0f) / 10.0f;
        polyMix.setTarget(v[7] > 0.5f ? 1.0f : 0.0f);
        fuzzMix.setTarget(v[8] > 0.5f ? 1.0f : 0.0f);

        const bool loop = v[9] > 0.5f;
        mono.setLooping(loop);

        for (auto& s : swells)
            s.setLooping(loop);
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        if (! sameFloat(tone, appliedTone))
        {
            appliedTone = tone;

            for (auto& f : fuzzTone)
                f.setCutoff(sampleRate, expMap(tone, 900.0f, 9000.0f));
        }

        for (int i = 0; i < numSamples; ++i)
        {
            float guitar = 0.0f;

            for (int c = 0; c < numChannels; ++c)
                guitar += ch[c][i];

            guitar /= (float) numChannels;

            // The notes are found on the clean guitar, before the fuzz (which would hide the pick attacks).
            if (monoDetector.next(guitar))
                mono.trigger();

            const float monoLevel = mono.next();
            std::array<float, numBands> bandLevel {};
            std::array<float, numBands> band {};
            float rest = guitar;

            for (size_t k = 0; k < numBands; ++k)
            {
                band[k] = k + 1 < numBands ? splits[k][0].processSample(rest) : rest;
                rest -= k + 1 < numBands ? band[k] : 0.0f;

                if (detectors[k].next(band[k]))
                    swells[k].trigger();

                bandLevel[k] = swells[k].next();
            }

            const float b = blend.next(), gain = volume.next(), fuzzAmount = fuzzMix.next(), poly = polyMix.next();

            for (int c = 0; c < numChannels; ++c)
            {
                const float dry = ch[c][i];

                // The fuzz first: a sustained, levelled note for the swells to shape (Fripp-like with long times).
                const float source = fuzzAmount > 0.0f ? dry * (1.0f - fuzzAmount) + fuzzAmount * fuzz(c, dry) : dry;

                // Poly splits each channel the same way and lets each band swell on its own.
                float polyOut = 0.0f;
                float channelRest = source;

                for (size_t k = 0; k < numBands; ++k)
                {
                    const float part = k + 1 < numBands ? splits[k][(size_t) c + 1].processSample(channelRest) : channelRest;
                    channelRest -= k + 1 < numBands ? part : 0.0f;
                    polyOut += part * bandLevel[k];
                }

                const float wet = poly * polyOut + (1.0f - poly) * source * monoLevel;
                ch[c][i] = gain * (dry * (1.0f - b) + wet * b);
            }
        }
    }

private:
    static constexpr size_t numBands = 4;
    static constexpr std::array<double, numBands - 1> crossovers { 300.0, 700.0, 1600.0 };
    static constexpr float makeup = 2.8f; // Blend 100 % at the default times: as loud as the guitar bypassed (the swells take the attacks away)

    float fuzz(int channel, float x) noexcept
    {
        const float driven = fuzzGain * fuzzHighPass[(size_t) channel].highPass(x);
        const float clipped = driven > 0.0f ? std::tanh(driven) : 0.8f * std::tanh(driven / 0.8f); // the negative side gives way earlier
        return fuzzTone[(size_t) channel].lowPass(clipped) * 0.35f;
    }

    double sampleRate = 48000.0;
    LinearSmoother blend, volume, fuzzMix, polyMix;
    Swell mono;
    OnsetDetector monoDetector;
    std::array<Swell, numBands> swells;
    std::array<OnsetDetector, numBands> detectors;

    // splits[k][0] splits the detector's signal, splits[k][1 + channel] each channel's.
    std::array<std::array<Biquad, 1 + maxChannels>, numBands - 1> splits;
    std::array<OnePole, maxChannels> fuzzTone, fuzzHighPass;
    float fuzzGain = 10.0f, tone = 0.5f, appliedTone = -1.0f;
};
} // namespace

std::unique_ptr<Pedal> makeAttackDecay() { return std::make_unique<AttackDecay>(); }

} // namespace dark::pedals
