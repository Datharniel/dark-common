#include "dark/dsp/Biquad.h"
#include "dark/pedals/PedalDsp.h"
#include "dark/pedals/Pedals.h"

namespace dark::pedals
{

using namespace dark::pedal;

namespace
{
constexpr double maxDelaySeconds = 2.0;

/** Time, sync, trails and the delay-time glide shared by both delays. */
class DelayPedal : public Pedal
{
public:
    bool hasTrails() const noexcept override { return true; }
    void setActive(bool on) noexcept override { trails.setActive(on); }
    bool isFinished() const noexcept override { return trails.isFinished(); }
    double getTailSeconds() const noexcept override { return 10.0; }

    void reset() noexcept override
    {
        clearBuffers();
        trails.reset();
        delaySamples = targetDelaySamples();
        feedback.snap();
    }

protected:
    void prepareDelay(double newSampleRate, double glideSeconds)
    {
        sampleRate = newSampleRate;
        glide = 1.0 - std::exp(-1.0 / (glideSeconds * sampleRate));
        trails.prepare(sampleRate);
        feedback.prepare(sampleRate, 0.03);
    }

    /** Feedback 0..1 from the knob (smoothed: moving it never steps). */
    void setFeedback(float amount) noexcept { feedback.setTarget(amount); }

    void setTiming(float milliseconds, float sync) noexcept
    {
        timeMs = milliseconds;
        syncIndex = (int) std::lround(sync);
    }

    float targetDelaySamples() const noexcept
    {
        const double beats = syncBeats(syncIndex);
        const double seconds = beats > 0.0 ? beats * 60.0 / std::max(20.0, tempoBpm) : timeMs * 0.001;
        return (float) (std::clamp(seconds, 0.02, maxDelaySeconds) * sampleRate);
    }

    /** Call at the start of each block. */
    float beginBlock(const PedalContext& context) noexcept
    {
        tempoBpm = context.tempoBpm;

        if (trails.takeClearRequest())
        {
            clearBuffers();
            delaySamples = targetDelaySamples(); // a fresh start does not glide
        }

        trails.beginBlock();
        return targetDelaySamples();
    }

    float nextDelay(float target) noexcept
    {
        // In double, and snapped when within a hundredth of a sample: a float glide stalls a few samples short.
        delaySamples += ((double) target - delaySamples) * glide;

        if (std::abs((double) target - delaySamples) < 0.01)
            delaySamples = target;

        return (float) delaySamples;
    }

    int holdSamples() const noexcept { return (int) (delaySamples + 0.1 * sampleRate); }

    LinearSmoother feedback;

    virtual void clearBuffers() noexcept = 0;

    double sampleRate = 48000.0;
    Trails trails;

private:
    float timeMs = 400.0f;
    int syncIndex = 0;
    double tempoBpm = 120.0;
    double delaySamples = 19200.0;
    double glide = 0.001;
};

//==============================================================================
/**
    Digital delay: clean repeats up to 2 s, Free time or synced to the tempo
    (host or tap), feedback through a tone filter (Filter: darker to brighter
    repeats) and a low cut, ping-pong between left and right. Trails.
*/
class DigitalDelay final : public DelayPedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        prepareDelay(newSampleRate, 0.08);
        pingPong.prepare(sampleRate, 0.02);

        for (auto& line : lines)
            line.prepare((int) std::ceil(maxDelaySeconds * sampleRate) + 16);

        reset();
    }

    void setParameters(const float* v) noexcept override
    {
        setTiming(v[0], v[1]);
        setFeedback(std::clamp(v[2] * 0.01f, 0.0f, 1.0f));
        trails.setMix(v[3]);
        filter = std::clamp(v[4], 0.0f, 10.0f) / 10.0f;
        pingPong.setTarget(v[5] > 0.5f ? 1.0f : 0.0f);
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext& context) noexcept override
    {
        const float target = beginBlock(context);

        for (int c = 0; c < maxChannels; ++c)
        {
            toneFilters[(size_t) c].setCutoff(sampleRate, expMap(filter, 1200.0f, 16000.0f));
            lowCut[(size_t) c].setCutoff(sampleRate, 80.0);
        }

        float wetPeak = 0.0f;

        for (int i = 0; i < numSamples; ++i)
        {
            const float send = trails.nextInput();
            const float dryGain = trails.nextDry();
            const float wetGain = trails.nextWet();
            const float d = nextDelay(target);
            const float amount = feedback.next();
            const float cross = numChannels > 1 ? pingPong.next() : 0.0f;

            float echo[maxChannels] {};
            float repeat[maxChannels] {};

            for (int c = 0; c < numChannels; ++c)
            {
                echo[c] = lines[(size_t) c].read(d);
                repeat[c] = amount * feedbackSaturate(lowCut[(size_t) c].highPass(toneFilters[(size_t) c].lowPass(echo[c])));
                wetPeak = std::max(wetPeak, std::abs(echo[c]));
            }

            if (numChannels > 1)
            {
                // Ping-pong (blended in 20 ms when switched): mono in on the left, each side's repeats feed the other.
                const float straightLeft = ch[0][i] * send + repeat[0], straightRight = ch[1][i] * send + repeat[1];
                const float pingLeft = 0.5f * (ch[0][i] + ch[1][i]) * send + repeat[1], pingRight = repeat[0];
                lines[0].push(straightLeft + cross * (pingLeft - straightLeft));
                lines[1].push(straightRight + cross * (pingRight - straightRight));
            }
            else
            {
                lines[0].push(ch[0][i] * send + repeat[0]);
            }

            for (int c = 0; c < numChannels; ++c)
                ch[c][i] = ch[c][i] * dryGain + echo[c] * wetGain;
        }

        trails.endBlock(wetPeak, numSamples, holdSamples());
    }

private:
    void clearBuffers() noexcept override
    {
        for (auto& line : lines)
            line.clear();

        for (auto& f : toneFilters)
            f.reset();

        for (auto& f : lowCut)
            f.reset();
    }

    std::array<DelayLine, maxChannels> lines;
    std::array<OnePole, maxChannels> toneFilters, lowCut;
    float filter = 0.6f;
    LinearSmoother pingPong;
};

//==============================================================================
/**
    Tape delay: one tape loop (mono repeats on both sides), wow and flutter
    from two slow modulations, tape saturation on the record head, and
    repeats that lose highs and lows each time round. Time changes glide like
    a tape motor changing speed. Trails.
*/
class TapeDelay final : public DelayPedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        prepareDelay(newSampleRate, 0.25);
        line.prepare((int) std::ceil((maxDelaySeconds + 0.01) * sampleRate) + 16);
        wowLfo.prepare(sampleRate);
        flutterLfo.prepare(sampleRate);
        wowLfo.setRate(0.55f);
        flutterLfo.setRate(6.3f);
        playbackHead.setCutoff(sampleRate, 6000.0);
        lowCut.setCutoff(sampleRate, 120.0);
        wowAmount.prepare(sampleRate, 0.05);

        // Half of each wobble is slow random drift (low-passed noise), as on a real transport.
        wowNoiseFilter.setCutoff(sampleRate, 0.8);
        flutterNoiseFilter.setCutoff(sampleRate, 8.0);
        wowNoiseGain = noiseGainFor(0.8);
        flutterNoiseGain = noiseGainFor(8.0);
        reset();
    }

    void setParameters(const float* v) noexcept override
    {
        setTiming(v[0], v[1]);

        // The last tenth of Feedback goes past unity (to 1.1): the tape runs away into self-oscillation,
        // held in check by the record head's saturation.
        const float knob = std::clamp(v[2] * 0.01f, 0.0f, 1.0f);
        setFeedback(knob <= 0.9f ? knob : 0.9f + 2.0f * (knob - 0.9f));
        trails.setMix(v[3]);
        wowAmount.setTarget(std::clamp(v[4], 0.0f, 10.0f) / 10.0f);
        saturation = std::clamp(v[5], 0.0f, 10.0f) / 10.0f;
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext& context) noexcept override
    {
        const float target = beginBlock(context);
        const float drive = 1.0f + 3.0f * saturation;
        // Depths: Wow 4 (the default) is about +/-6 cents, in the range quoted for real tape echoes.
        const float wowDepth = 0.001f * (float) sampleRate;
        const float flutterDepth = 0.00012f * (float) sampleRate;
        const auto repeatsCoefficients = Biquad::lowPass(sampleRate, 4500.0 - 1000.0 * saturation, 0.6);
        repeatsFilter.setCoefficients(repeatsCoefficients);
        float wetPeak = 0.0f;

        for (int i = 0; i < numSamples; ++i)
        {
            const float send = trails.nextInput();
            const float dryGain = trails.nextDry();
            const float wetGain = trails.nextWet();
            const float wow = wowAmount.next();
            const float slowDrift = std::clamp(wowNoiseGain * wowNoiseFilter.lowPass(white()), -1.0f, 1.0f);
            const float fastDrift = std::clamp(flutterNoiseGain * flutterNoiseFilter.lowPass(white()), -1.0f, 1.0f);
            const float modulation = wow * (wowDepth * (1.0f + 0.5f * Lfo::sine(wowLfo.advance()) + 0.5f * slowDrift)
                                            + flutterDepth * (1.0f + 0.5f * Lfo::sine(flutterLfo.advance()) + 0.5f * fastDrift));
            const float echo = playbackHead.lowPass(line.read(nextDelay(target) + modulation));
            wetPeak = std::max(wetPeak, std::abs(echo));

            float input = 0.0f;

            for (int c = 0; c < numChannels; ++c)
                input += ch[c][i];

            input *= send / (float) numChannels;
            const float repeat = feedback.next() * lowCut.highPass(repeatsFilter.processSample(echo));
            // Record head: soft saturation with unity gain for small signals (so feedback never runs away).
            line.push(std::tanh(drive * (input + repeat)) / drive);

            for (int c = 0; c < numChannels; ++c)
                ch[c][i] = ch[c][i] * dryGain + echo * wetGain;
        }

        trails.endBlock(wetPeak, numSamples, holdSamples());
    }

private:
    void clearBuffers() noexcept override
    {
        line.clear();
        playbackHead.reset();
        lowCut.reset();
        repeatsFilter.reset();
        wowNoiseFilter.reset();
        flutterNoiseFilter.reset();
        wowAmount.snap();
    }

    /** Scales low-passed uniform noise (one pole at `hz`) to about +/-1. */
    float noiseGainFor(double hz) const noexcept
    {
        const double a = 2.0 * std::numbers::pi * hz / sampleRate;
        return (float) (1.0 / (2.0 * 0.577 * std::sqrt(a / 2.0)));
    }

    float white() noexcept
    {
        random = random * 1664525u + 1013904223u;
        return (float) (std::int32_t) random * (1.0f / 2147483648.0f);
    }

    DelayLine line;
    Lfo wowLfo, flutterLfo;
    OnePole playbackHead, lowCut, wowNoiseFilter, flutterNoiseFilter;
    Biquad repeatsFilter;
    LinearSmoother wowAmount;
    float saturation = 0.4f, wowNoiseGain = 1.0f, flutterNoiseGain = 1.0f;
    std::uint32_t random = 0x1234567u;
};

//==============================================================================
/**
    Old Tom: an analog (bucket-brigade) delay after the Deluxe Memory Man and Memory Boy (their manuals,
    notes/research/new-pedals-2026-11-13.md): 30 to 550 ms; the repeats get darker the longer the delay, as
    the chips' clock slows down; a soft overload at the chips' input; Feedback runs away into
    self-oscillation at the top of its travel; Depth sets how much the repeats are modulated, Rate picks
    the speed (Chorus slow, Medium, Vibrato fast) and Square makes the modulation jump between two delay
    times instead of sweeping. Blend from all dry to all wet. Mono repeats on both sides. Trails.
    Sync (ours, not the original's): the delay snaps to the note value nearest the Delay knob at the tempo
    (a sixteenth to a dotted quarter, whichever fit in 550 ms).
*/
class AnalogDelay final : public DelayPedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        prepareDelay(newSampleRate, 0.12);
        line.prepare((int) std::ceil((maxSeconds + 0.02) * sampleRate) + 16);
        lfo.prepare(sampleRate);
        depth.prepare(sampleRate, 0.05);
        squareSmoothing.setCutoff(sampleRate, 60.0);
        lowCut.setCutoff(sampleRate, 70.0);
        appliedBandwidth = -1.0f;
        reset();
    }

    void setParameters(const float* v) noexcept override
    {
        knobMs = std::clamp(v[0], 30.0f, maxSeconds * 1000.0f);
        sync = v[6] > 0.5f;

        // The last fifth of the knob climbs from 0.8 to 1.25: the repeats grow and run away, held by the overload.
        const float knob = std::clamp(v[1] * 0.01f, 0.0f, 1.0f);
        setFeedback(knob <= 0.8f ? knob : 0.8f + 2.25f * (knob - 0.8f));
        trails.setMix(v[2]);
        depth.setTarget(std::clamp(v[3], 0.0f, 10.0f) / 10.0f);
        rate = std::clamp((int) std::lround(v[4]), 0, 2);
        square = v[5] > 0.5f;
        lfo.setRate(rates[(size_t) rate]);
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext& context) noexcept override
    {
        setTiming(sync ? snapped(knobMs, context.tempoBpm) : knobMs, 0.0f);
        const float target = beginBlock(context);

        // The chips' bandwidth falls as their clock slows for longer delays (two 4096-stage chips in a row).
        const float bandwidth = std::clamp(0.38f * 8192.0f / (2.0f * target / (float) sampleRate), 2500.0f, 9000.0f);

        if (std::abs(bandwidth - appliedBandwidth) > 25.0f)
        {
            appliedBandwidth = bandwidth;
            const auto k = Biquad::lowPass(sampleRate, bandwidth, 0.65);
            antiAlias.setCoefficients(k);
            reconstruction.setCoefficients(k);
        }

        const float samplesPerMs = (float) (sampleRate * 0.001);
        const float swing = modulationMs[(size_t) rate] * samplesPerMs;
        float wetPeak = 0.0f;

        for (int i = 0; i < numSamples; ++i)
        {
            const float send = trails.nextInput();
            const float dryGain = trails.nextDry();
            const float wetGain = trails.nextWet();
            const float phase = lfo.advance();
            const float shape = square ? squareSmoothing.lowPass(phase < 0.5f ? 1.0f : -1.0f) : 4.0f * std::abs(phase - 0.5f) - 1.0f;
            const float delay = nextDelay(target) + depth.next() * swing * shape;
            const float echo = reconstruction.processSample(line.read(std::max(3.0f, delay)));
            wetPeak = std::max(wetPeak, std::abs(echo));

            float input = 0.0f;

            for (int c = 0; c < numChannels; ++c)
                input += ch[c][i];

            input *= send / (float) numChannels;
            const float repeat = feedback.next() * lowCut.highPass(echo);

            // The chips' input overloads softly (unity for small signals, so the feedback stays in check).
            line.push(antiAlias.processSample(std::tanh(1.4f * (input + repeat)) / 1.4f));

            for (int c = 0; c < numChannels; ++c)
                ch[c][i] = ch[c][i] * dryGain + echo * wetGain;
        }

        trails.endBlock(wetPeak, numSamples, holdSamples());
    }

private:
    static constexpr float maxSeconds = 0.55f;
    static constexpr std::array<float, 3> rates { 0.7f, 2.4f, 6.0f };         // Chorus, Medium, Vibrato
    static constexpr std::array<float, 3> modulationMs { 3.0f, 1.2f, 0.9f }; // the swing at Depth 10: about 14, 20 and 37 cents

    /** The note value nearest `ms` (in ratio) at the tempo, among those the delay can reach. */
    static float snapped(float ms, double tempoBpm) noexcept
    {
        constexpr double beats[] { 0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 0.75, 1.0, 1.5 };
        const double beatMs = 60000.0 / std::max(20.0, tempoBpm);
        double best = std::min(beats[0] * beatMs, (double) maxSeconds * 1000.0), bestDistance = 1.0e9;

        for (const double b : beats)
        {
            const double candidate = b * beatMs;

            if (candidate < 30.0 || candidate > maxSeconds * 1000.0)
                continue;

            if (const double distance = std::abs(std::log(candidate / ms)); distance < bestDistance)
            {
                bestDistance = distance;
                best = candidate;
            }
        }

        return (float) best;
    }

    void clearBuffers() noexcept override
    {
        line.clear();
        antiAlias.reset();
        reconstruction.reset();
        lowCut.reset();
        squareSmoothing.reset();
        depth.snap();
    }

    DelayLine line;
    Lfo lfo;
    LinearSmoother depth;
    Biquad antiAlias, reconstruction;
    OnePole lowCut, squareSmoothing;
    float appliedBandwidth = -1.0f, knobMs = 300.0f;
    int rate = 0;
    bool square = false, sync = false;
};
} // namespace

std::unique_ptr<Pedal> makeDigitalDelay() { return std::make_unique<DigitalDelay>(); }
std::unique_ptr<Pedal> makeTapeDelay() { return std::make_unique<TapeDelay>(); }
std::unique_ptr<Pedal> makeAnalogDelay() { return std::make_unique<AnalogDelay>(); }

} // namespace dark::pedals
