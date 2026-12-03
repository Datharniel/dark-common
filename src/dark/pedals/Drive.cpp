#include "dark/dsp/Biquad.h"
#include "dark/pedals/PedalDsp.h"
#include "dark/pedals/Pedals.h"

namespace dark::pedals
{

using namespace dark::pedal;

namespace
{
constexpr int subBlock = 32;
constexpr double knobSmoothingSeconds = 0.03;

//==============================================================================
/**
    First-order antiderivative anti-aliasing (Parker, Zavalishin and Le Bivic, "Reducing the aliasing of
    nonlinear waveshaping using continuous-time convolution", DAFx 2016): instead of the curve f at
    each sample, the average of f between the last two samples, (F(x[n]) - F(x[n-1])) / (x[n] - x[n-1]),
    where F is f's antiderivative. Hard clipping on high notes folds far less back into the audio band
    (measured 25 to 35 dB less on a 1.3 kHz lead note, notes/research/pedal-review-2026-11-12.md), at
    the cost of half a sample of delay at the oversampled rate (an eighth of a sample at the session rate).
*/
struct AdaaState
{
    double x1 = 0.0, antiderivative1 = 0.0;
    void reset() noexcept { x1 = antiderivative1 = 0.0; }
};

template <typename Curve, typename Antiderivative>
inline float adaa(AdaaState& s, double x, Curve&& f, Antiderivative&& antiderivative) noexcept
{
    const double value = antiderivative(x);
    const double dx = x - s.x1;
    const double y = std::abs(dx) > 1.0e-6 ? (value - s.antiderivative1) / dx : f(0.5 * (x + s.x1));
    s.x1 = x;
    s.antiderivative1 = value;
    return (float) y;
}

/** x / (1 + |x|^n)^(1/n): smooth for small n, close to a hard clip for large n. */
inline double softClipCurve(double x, double n) noexcept
{
    return x / std::pow(1.0 + std::pow(std::abs(x), n), 1.0 / n);
}

/**
    The antiderivative of softClipCurve for a fixed n, from a table (2049 points over -32..32, cubic
    Hermite with the curve itself as the slope; straight lines beyond, where the curve is flat).
    Built once on first use (prepare(), never the audio thread); 32 KB.
*/
class SoftClipAntiderivative
{
public:
    explicit SoftClipAntiderivative(double exponent) : n(exponent)
    {
        double sum = 0.0;

        for (int i = 0; i < points; ++i)
        {
            const double x = low + step * i;
            slope[(size_t) i] = softClipCurve(x, n);
            value[(size_t) i] = sum;

            // Simpson's rule over the next cell, in 16 parts.
            const double h = step / 16.0;

            for (int k = 0; k < 16; ++k)
            {
                const double a = x + h * k;
                sum += h / 6.0 * (softClipCurve(a, n) + 4.0 * softClipCurve(a + 0.5 * h, n) + softClipCurve(a + h, n));
            }
        }

        // F(0) = 0: shift so the middle point is zero.
        const double middle = value[(size_t) (points / 2)];

        for (auto& v : value)
            v -= middle;
    }

    double operator()(double x) const noexcept
    {
        if (x <= low)
            return value.front() + (x - low) * slope.front();

        if (x >= -low)
            return value.back() + (x + low) * slope.back();

        const double u = (x - low) / step;
        const auto i = std::min((size_t) u, (size_t) (points - 2));
        const double t = u - (double) i;
        const double t2 = t * t, t3 = t2 * t;
        return (2.0 * t3 - 3.0 * t2 + 1.0) * value[i] + (t3 - 2.0 * t2 + t) * slope[i] * step
             + (-2.0 * t3 + 3.0 * t2) * value[i + 1] + (t3 - t2) * slope[i + 1] * step;
    }

    double curve(double x) const noexcept { return softClipCurve(x, n); }

private:
    static constexpr int points = 2049;
    static constexpr double low = -32.0, step = 64.0 / (points - 1);
    double n;
    std::array<double, points> value {}, slope {};
};

const SoftClipAntiderivative& softClipTable(double exponent)
{
    static const SoftClipAntiderivative overdrive(2.5), distortion(6.0);
    return exponent < 4.0 ? overdrive : distortion;
}

/** ln(cosh(u)) without overflow. */
inline double logCosh(double u) noexcept
{
    const double a = std::abs(u);
    return a + std::log1p(std::exp(-2.0 * a)) - std::numbers::ln2;
}

/**
    Shared frame of the three clipping pedals: smoothed drive, tone and level,
    a 4x-oversampled clipping stage per channel, and filters at the session
    rate before and after it. Each pedal supplies its circuit.
*/
class DrivePedal : public Pedal
{
public:
    void prepare(double newSampleRate, int maxBlockSize) override
    {
        sampleRate = newSampleRate;
        oversampledRate = sampleRate * Oversampler4x::factor;
        oversampler.prepare(maxBlockSize);
        drive.prepare(sampleRate, knobSmoothingSeconds);
        tone.prepare(sampleRate, knobSmoothingSeconds);
        level.prepare(sampleRate, knobSmoothingSeconds);
        appliedDrive = appliedTone = -1.0f;
        reset();
    }

    void reset() noexcept override
    {
        oversampler.reset();
        drive.snap();
        tone.snap();
        level.snap();
        resetCircuit();
    }

    void setParameters(const float* v) noexcept override
    {
        drive.setTarget(std::clamp(v[0], 0.0f, 10.0f) / 10.0f);
        tone.setTarget(std::clamp(v[1], 0.0f, 10.0f) / 10.0f);
        level.setTarget(dbToGain(v[2]) * outputTrim());
    }

    int getLatencySamples() const noexcept override { return oversampler.getLatencySamples(); }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        for (int start = 0; start < numSamples; start += subBlock)
        {
            const int n = std::min(subBlock, numSamples - start);
            drive.skip(n);
            tone.skip(n);

            if (! sameFloat(drive.get(), appliedDrive) || ! sameFloat(tone.get(), appliedTone))
            {
                appliedDrive = drive.get();
                appliedTone = tone.get();
                updateCircuit(appliedDrive, appliedTone);
            }

            for (int c = 0; c < numChannels; ++c)
            {
                float* x = ch[c] + start;
                preFilter(c, x, n);
                oversampler.process(c, x, n, [this, c](float* up, int upCount) { clip(c, up, upCount); });
                postFilter(c, x, n);
            }

            for (int i = start; i < start + n; ++i)
            {
                const float g = level.next();

                for (int c = 0; c < numChannels; ++c)
                    ch[c][i] *= g;
            }
        }
    }

protected:
    /** Constant gain so Level 0 dB is close to the bypassed loudness at the default settings. */
    virtual float outputTrim() const noexcept = 0;
    virtual void resetCircuit() noexcept = 0;
    virtual void updateCircuit(float drive01, float tone01) noexcept = 0;
    virtual void preFilter(int channel, float* x, int n) noexcept = 0;
    virtual void clip(int channel, float* x, int n) noexcept = 0;
    virtual void postFilter(int channel, float* x, int n) noexcept = 0;

    double sampleRate = 48000.0, oversampledRate = 192000.0;

private:
    Oversampler4x oversampler;
    LinearSmoother drive, tone, level;
    float appliedDrive = -1.0f, appliedTone = -1.0f;
};

//==============================================================================
/**
    Overdrive in the spirit of the classic green mid-hump pedals (own circuit model):
    - the clipping branch only sees the signal above about 720 Hz, so the lows
      stay clean and tight in front of a high-gain amp;
    - soft symmetrical diode clipping in the op-amp feedback, added back to
      the clean signal;
    - a treble roll-off whose corner falls as the drive rises, then the Tone
      control (a low-pass from 800 Hz to 8 kHz) and a fixed de-fizz filter.
*/
class Overdrive final : public DrivePedal
{
protected:
    float outputTrim() const noexcept override { return 0.233f; } // Level 0 dB = bypassed loudness on the player's DI recordings

    void resetCircuit() noexcept override
    {
        softClipTable(2.5); // built here, not on the audio thread
        for (auto& s : clipState) s.reset();
        previousClean.fill(0.0f);
        for (auto& f : branchHighPass) f.reset();
        for (auto& f : feedbackLowPass) f.reset();
        for (auto& f : toneLowPass) f.reset();
        for (auto& f : fizz) f.reset();
    }

    void updateCircuit(float drive01, float tone01) noexcept override
    {
        const double driveResistance = 500.0e3 * drive01 * drive01; // audio-taper pot
        gain = (float) (1.0 + (51.0e3 + driveResistance) / 4.7e3);
        const double feedbackCorner = 1.0 / (2.0 * std::numbers::pi * (51.0e3 + driveResistance) * 51.0e-12);

        for (auto& f : branchHighPass) f.setCutoff(oversampledRate, 720.0);
        for (auto& f : feedbackLowPass) f.setCutoff(oversampledRate, feedbackCorner);
        for (auto& f : toneLowPass) f.setCutoff(sampleRate, expMap(tone01, 800.0f, 8000.0f));

        const auto k = Biquad::lowPass(sampleRate, 9000.0, 0.6);

        for (auto& f : fizz) f.setCoefficients(k);
    }

    void preFilter(int, float*, int) noexcept override {}

    void clip(int c, float* x, int n) noexcept override
    {
        auto& hp = branchHighPass[(size_t) c];
        auto& lp = feedbackLowPass[(size_t) c];
        auto& state = clipState[(size_t) c];
        auto& clean = previousClean[(size_t) c];
        const auto& table = softClipTable(2.5);

        for (int i = 0; i < n; ++i)
        {
            const float branch = lp.lowPass(gain * hp.highPass(x[i]));
            const float clipped = adaa(state, branch / diodeLevel, [&table](double v) { return table.curve(v); }, table);

            // The clean path gets the same half-sample delay as the anti-aliased clipper.
            const float dry = 0.5f * (x[i] + clean);
            clean = x[i];
            x[i] = dry + diodeLevel * clipped;
        }
    }

    void postFilter(int c, float* x, int n) noexcept override
    {
        auto& lp = toneLowPass[(size_t) c];

        for (int i = 0; i < n; ++i)
            x[i] = lp.lowPass(x[i]);

        fizz[(size_t) c].process(x, n);
    }

private:
    static constexpr float diodeLevel = 0.4f;

    float gain = 20.0f;
    std::array<AdaaState, maxChannels> clipState;
    std::array<float, maxChannels> previousClean {};
    std::array<OnePole, maxChannels> branchHighPass, feedbackLowPass, toneLowPass;
    std::array<Biquad, maxChannels> fizz;
};

//==============================================================================
/**
    Sphinx: a "transparent" overdrive in the spirit of the Klon Centaur (own model, from published analyses
    of the circuit; notes/research/new-pedals-2026-11-13.md):
    - the guitar splits into a clean path and a drive path; one Gain knob turns the drive up and the clean
      down together, and some clean always stays in (so the attack and the lows stay the guitar's own);
    - the drive stage's gain runs from about 4.6 to 26, with the op-amp's bandwidth falling as it rises,
      then germanium-like clipping: low and very soft, so it compresses more than it fuzzes;
    - the two paths meet with a gentle hump around 1 kHz;
    - Treble: an active treble control, -8 to +8 dB above about 1.2 kHz (5 = flat);
    - Output: plenty of clean level, so at low Gain it is a clean boost.
*/
class TransparentDrive final : public DrivePedal
{
protected:
    float outputTrim() const noexcept override { return 0.322f; } // Output 0 dB = bypassed loudness at the defaults

    void resetCircuit() noexcept override
    {
        softClipTable(2.5); // built here, not on the audio thread
        for (auto& s : clipState) s.reset();
        previousClean.fill(0.0f);
        for (auto& f : driveHighPass) f.reset();
        for (auto& f : bandwidth) f.reset();
        for (auto& f : cleanLowPass) f.reset();
        for (auto& f : hump) f.reset();
        for (auto& f : treble) f.reset();
    }

    void updateCircuit(float drive01, float tone01) noexcept override
    {
        gain = 4.6f + 21.2f * drive01 * drive01;           // 1 + 422k / (17k + 100k * (1 - taper))
        cleanLevel = 0.15f + 0.85f * (1.0f - drive01);     // the dual-gang pot fades the clean out, never all of it
        driveLevel = 0.06f + 0.74f * std::sqrt(drive01);

        for (auto& f : driveHighPass) f.setCutoff(oversampledRate, 160.0);
        for (auto& f : bandwidth) f.setCutoff(oversampledRate, 1.0e6 / gain * 0.35); // an op-amp of about 1 MHz
        for (auto& f : cleanLowPass) f.setCutoff(oversampledRate, 4500.0);

        const auto humpK = Biquad::peak(sampleRate, 1000.0, 0.7, 2.5);
        const auto trebleK = Biquad::highShelf(sampleRate, 1200.0, 0.6, (tone01 - 0.5f) * 16.0f);

        for (auto& f : hump) f.setCoefficients(humpK);
        for (auto& f : treble) f.setCoefficients(trebleK);
    }

    void preFilter(int, float*, int) noexcept override {}

    void clip(int c, float* x, int n) noexcept override
    {
        auto& hp = driveHighPass[(size_t) c];
        auto& bw = bandwidth[(size_t) c];
        auto& lp = cleanLowPass[(size_t) c];
        auto& state = clipState[(size_t) c];
        auto& clean = previousClean[(size_t) c];
        const auto& table = softClipTable(2.5);

        for (int i = 0; i < n; ++i)
        {
            const float driven = bw.lowPass(gain * hp.highPass(x[i]));
            const float clipped = adaa(state, driven / germanium, [&table](double v) { return table.curve(v); }, table);

            // The clean path gets the same half-sample delay as the anti-aliased clipper.
            const float dry = lp.lowPass(0.5f * (x[i] + clean));
            clean = x[i];
            x[i] = cleanLevel * dry + driveLevel * germanium * clipped;
        }
    }

    void postFilter(int c, float* x, int n) noexcept override
    {
        hump[(size_t) c].process(x, n);
        treble[(size_t) c].process(x, n);
    }

private:
    static constexpr float germanium = 0.3f; // a low, soft knee

    float gain = 8.0f, cleanLevel = 0.6f, driveLevel = 0.6f;
    std::array<AdaaState, maxChannels> clipState;
    std::array<float, maxChannels> previousClean {};
    std::array<OnePole, maxChannels> driveHighPass, bandwidth, cleanLowPass;
    std::array<Biquad, maxChannels> hump, treble;
};

//==============================================================================
/**
    Distortion in the spirit of the classic op-amp pedals with hard diode
    clipping to ground (own circuit model):
    - a gain stage whose gain rises above 60 Hz and again above 1.5 kHz,
      with the op-amp's bandwidth falling as the gain rises;
    - hard clipping;
    - Tone: a low-pass from 500 Hz to 12 kHz (10 = brightest), then fixed
      filters against rumble and fizz.
*/
class Distortion final : public DrivePedal
{
protected:
    float outputTrim() const noexcept override { return 0.110f; }

    void resetCircuit() noexcept override
    {
        softClipTable(6.0); // built here, not on the audio thread
        for (auto& s : clipState) s.reset();
        for (auto& f : lowBranch) f.reset();
        for (auto& f : highBranch) f.reset();
        for (auto& f : bandwidth) f.reset();
        for (auto& f : toneLowPass) f.reset();
        for (auto& f : rumble) f.reset();
        for (auto& f : fizz) f.reset();
    }

    void updateCircuit(float drive01, float tone01) noexcept override
    {
        const double gainResistance = 100.0e3 * drive01 * drive01 + 1.0e3;
        lowGain = (float) (gainResistance / 560.0);
        highGain = (float) (gainResistance / 2200.0);
        const double closedLoopGain = 1.0 + lowGain + highGain;

        for (auto& f : lowBranch) f.setCutoff(oversampledRate, 60.0);
        for (auto& f : highBranch) f.setCutoff(oversampledRate, 1500.0);
        for (auto& f : bandwidth) f.setCutoff(oversampledRate, std::min(20000.0, 1.2e6 / closedLoopGain));
        for (auto& f : toneLowPass) f.setCutoff(sampleRate, expMap(tone01, 500.0f, 12000.0f));
        for (auto& f : rumble) f.setCutoff(sampleRate, 40.0);

        const auto k = Biquad::lowPass(sampleRate, 10000.0, 0.6);

        for (auto& f : fizz) f.setCoefficients(k);
    }

    void preFilter(int, float*, int) noexcept override {}

    void clip(int c, float* x, int n) noexcept override
    {
        auto& low = lowBranch[(size_t) c];
        auto& high = highBranch[(size_t) c];
        auto& bw = bandwidth[(size_t) c];

        auto& state = clipState[(size_t) c];
        const auto& table = softClipTable(6.0);

        for (int i = 0; i < n; ++i)
        {
            const float amplified = x[i] + lowGain * low.highPass(x[i]) + highGain * high.highPass(x[i]);
            x[i] = diodeLevel * adaa(state, bw.lowPass(amplified) / diodeLevel, [&table](double v) { return table.curve(v); }, table);
        }
    }

    void postFilter(int c, float* x, int n) noexcept override
    {
        auto& toneFilter = toneLowPass[(size_t) c];
        auto& hp = rumble[(size_t) c];

        for (int i = 0; i < n; ++i)
            x[i] = hp.highPass(toneFilter.lowPass(x[i]));

        fizz[(size_t) c].process(x, n);
    }

private:
    static constexpr float diodeLevel = 0.5f;

    float lowGain = 10.0f, highGain = 2.0f;
    std::array<AdaaState, maxChannels> clipState;
    std::array<OnePole, maxChannels> lowBranch, highBranch, bandwidth, toneLowPass, rumble;
    std::array<Biquad, maxChannels> fizz;
};

//==============================================================================
/**
    Fuzz (own circuit model): two transistor-like stages with asymmetric
    clipping (the positive side gives way softly, the negative side early and
    hard), then a scooped tone control that blends a low-pass and a high-pass
    (0 = dark, 5 = scooped mids, 10 = bright).
*/
class Fuzz final : public DrivePedal
{
protected:
    float outputTrim() const noexcept override { return 0.149f; }

    void resetCircuit() noexcept override
    {
        for (auto& s : firstStage) s.reset();
        for (auto& s : secondStage) s.reset();
        for (auto& f : interstageLowPass) f.reset();
        for (auto& f : inputHighPass) f.reset();
        for (auto& f : interstage) f.reset();
        for (auto& f : dcBlock) f.reset();
        for (auto& f : toneLow) f.reset();
        for (auto& f : toneHigh) f.reset();
        for (auto& f : fizz) f.reset();
    }

    void updateCircuit(float drive01, float tone01) noexcept override
    {
        gain = expMap(drive01, 4.0f, 300.0f);
        toneMix = tone01;

        for (auto& f : inputHighPass) f.setCutoff(sampleRate, 90.0);
        for (auto& f : interstage) f.setCutoff(oversampledRate, 120.0);
        for (auto& f : interstageLowPass) f.setCutoff(oversampledRate, 12000.0);
        for (auto& f : dcBlock) f.setCutoff(sampleRate, 20.0);
        for (auto& f : toneLow) f.setCutoff(sampleRate, 600.0);
        for (auto& f : toneHigh) f.setCutoff(sampleRate, 1000.0);

        const auto k = Biquad::lowPass(sampleRate, 7500.0, 0.6);

        for (auto& f : fizz) f.setCoefficients(k);
    }

    void preFilter(int c, float* x, int n) noexcept override
    {
        auto& hp = inputHighPass[(size_t) c];

        for (int i = 0; i < n; ++i)
            x[i] = hp.highPass(x[i]);
    }

    void clip(int c, float* x, int n) noexcept override
    {
        auto& coupling = interstage[(size_t) c];

        auto& firstState = firstStage[(size_t) c];
        auto& secondState = secondStage[(size_t) c];
        auto& smooth = interstageLowPass[(size_t) c];

        for (int i = 0; i < n; ++i)
        {
            // Both stages anti-aliased; between them, the coupling and a gentle 12 kHz roll-off (the second
            // stage would otherwise clip the first stage's highest harmonics again).
            const float first = adaa(firstState, gain * x[i], [](double v) { return (double) asymmetric((float) v); }, asymmetricAntiderivative);
            const double second = 3.0 * smooth.lowPass(coupling.highPass(first));
            x[i] = 0.7f * adaa(secondState, second, [](double v) { return v / std::sqrt(1.0 + v * v); },
                               [](double v) { return std::sqrt(1.0 + v * v) - 1.0; });
        }
    }

    void postFilter(int c, float* x, int n) noexcept override
    {
        auto& dc = dcBlock[(size_t) c];
        auto& low = toneLow[(size_t) c];
        auto& high = toneHigh[(size_t) c];

        for (int i = 0; i < n; ++i)
        {
            const float y = dc.highPass(x[i]);
            // The low-pass side loses level above its corner: give it a little more, as the classic circuits do.
            x[i] = (1.0f - toneMix) * 1.4f * low.lowPass(y) + toneMix * high.highPass(y);
        }

        fizz[(size_t) c].process(x, n);
    }

private:
    static float asymmetric(float v) noexcept
    {
        return v > 0.0f ? 0.9f * std::tanh(v / 0.9f) : 0.35f * std::tanh(v / 0.35f);
    }

    /** Its antiderivative: a^2 ln cosh(v / a), with the side's own a (both meet at 0 with slope 1). */
    static double asymmetricAntiderivative(double v) noexcept
    {
        const double a = v > 0.0 ? 0.9 : 0.35;
        return a * a * logCosh(v / a);
    }

    float gain = 50.0f, toneMix = 0.5f;
    std::array<AdaaState, maxChannels> firstStage, secondStage;
    std::array<OnePole, maxChannels> interstageLowPass;
    std::array<OnePole, maxChannels> inputHighPass, interstage, dcBlock, toneLow, toneHigh;
    std::array<Biquad, maxChannels> fizz;
};

//==============================================================================
/**
    Wah: a resonant filter swept from 350 Hz to 2.2 kHz.
    - Expression mode: Position follows the expression pedal (or the knob).
    - Auto mode: the guitar's envelope opens the filter from Position upwards;
      Sensitivity sets how far a normal pick attack sweeps it.
    Like a real wah, the lows under the peak stay partly audible.
*/
class Wah final : public Pedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;
        position.prepare(sampleRate, 0.02);
        q.prepare(sampleRate, knobSmoothingSeconds);
        envelopeAttack = (float) std::exp(-1.0 / (0.004 * sampleRate));
        envelopeRelease = (float) std::exp(-1.0 / (0.12 * sampleRate));
        reset();
    }

    void reset() noexcept override
    {
        position.snap();
        q.snap();
        envelope = 0.0f;

        for (auto& f : filters)
            f.reset();
    }

    void setParameters(const float* v) noexcept override
    {
        position.setTarget(std::clamp(v[0] * 0.01f, 0.0f, 1.0f));
        q.setTarget(expMap(std::clamp(v[1], 0.0f, 10.0f) / 10.0f, 2.0f, 12.0f));
        autoMode = v[2] > 0.5f;
        sensitivity = expMap(std::clamp(v[3], 0.0f, 10.0f) / 10.0f, 1.0f, 40.0f);
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        constexpr int step = 8; // filter coefficients follow the sweep every 8 samples

        for (int start = 0; start < numSamples; start += step)
        {
            const int n = std::min(step, numSamples - start);

            if (autoMode)
            {
                for (int i = start; i < start + n; ++i)
                {
                    float peak = 0.0f;

                    for (int c = 0; c < numChannels; ++c)
                        peak = std::max(peak, std::abs(ch[c][i]));

                    const float coefficient = peak > envelope ? envelopeAttack : envelopeRelease;
                    envelope = peak + coefficient * (envelope - peak);
                }
            }

            const float base = position.skip(n);
            const float sweep = autoMode ? std::min(1.0f, envelope * sensitivity) : 0.0f;
            const float p = std::min(1.0f, base + (1.0f - base) * sweep);
            const double frequency = expMap(p, 350.0f, 2200.0f);
            const float resonance = q.skip(n);

            for (int c = 0; c < numChannels; ++c)
            {
                auto& f = filters[(size_t) c];
                f.setup(sampleRate, frequency, resonance);

                for (int i = start; i < start + n; ++i)
                {
                    const auto o = f.process(ch[c][i]);
                    ch[c][i] = makeup * (f.bandUnity(o) + lowMix * o.low);
                }
            }
        }
    }

private:
    static constexpr float lowMix = 0.3f;
    static constexpr float makeup = 2.6f;

    double sampleRate = 48000.0;
    LinearSmoother position, q;
    bool autoMode = false;
    float sensitivity = 8.0f;
    float envelope = 0.0f, envelopeAttack = 0.99f, envelopeRelease = 0.999f;
    std::array<Svf, maxChannels> filters;
};
} // namespace

std::unique_ptr<Pedal> makeTransparentDrive() { return std::make_unique<TransparentDrive>(); }
std::unique_ptr<Pedal> makeOverdrive() { return std::make_unique<Overdrive>(); }
std::unique_ptr<Pedal> makeDistortion() { return std::make_unique<Distortion>(); }
std::unique_ptr<Pedal> makeFuzz() { return std::make_unique<Fuzz>(); }
std::unique_ptr<Pedal> makeWah() { return std::make_unique<Wah>(); }

} // namespace dark::pedals
