#include "dark/pedals/PedalDsp.h"
#include "dark/pedals/Pedals.h"

namespace dark::pedals
{

using namespace dark::pedal;

namespace
{
constexpr double knobSmoothingSeconds = 0.03;

/**
    Finds the fundamental of a single note, cheaply, on the audio thread, every ~5 ms:
    - YIN (de Cheveigne and Kawahara, 2002) on the signal low-passed and decimated to about 3 kHz,
      for 30 to 600 Hz, comparing each candidate period over about one and a half periods of the newest
      samples: a note is found after two or three of its periods (31 ms on E2; it took 80 ms before
      12 Nov 2026), and the strong second harmonic of low strings does not fool it into the wrong octave;
    - the same on a 12 kHz copy for 250 to 1500 Hz (high notes), and every period made exact there with
      the plain squared difference over about three periods (the whammy is within a cent: it was 4 to
      6 cents off above E3);
    - a note still sounding is kept through a missed analysis or two (30 ms).
    Allocates in prepare() only.
*/
class FundamentalTracker
{
public:
    void prepare(double sampleRate)
    {
        // Coarse: YIN at about 3 kHz for 30 to 600 Hz (low B of an 8-string to the 12th fret of the high strings).
        coarseFactor = std::max(1, (int) std::lround(sampleRate / 3000.0));
        coarseRate = sampleRate / coarseFactor;
        coarseMaxLag = (int) std::ceil(coarseRate / 30.0);
        coarseMinLag = std::max(2, (int) std::floor(coarseRate / 600.0));
        coarse.assign((size_t) (windowFor(coarseMaxLag, coarseMaxLag) + coarseMaxLag + 2) * 2, 0.0f);

        // Fine: about 12 kHz, for 250 to 1500 Hz (high notes) and to refine the coarse period.
        fineFactor = std::max(1, (int) std::lround(sampleRate / 12000.0));
        fineRate = sampleRate / fineFactor;
        fineMaxLag = (int) std::ceil(fineRate / 250.0);
        fineMinLag = std::max(2, (int) std::floor(fineRate / 1500.0));
        fineLongestPeriod = (int) std::ceil(fineRate / 30.0) + 8;
        fine.assign((size_t) (2 * fineLongestPeriod + 8) * 2, 0.0f);

        difference.assign((size_t) std::max(coarseMaxLag, fineMaxLag) + 2, 0.0f);

        for (auto& f : coarseAntiAlias)
            f.setup(sampleRate, std::min(1000.0, coarseRate * 0.33), 0.707);

        for (auto& f : fineAntiAlias)
            f.setup(sampleRate, std::min(4000.0, fineRate * 0.33), 0.707);

        reset();
    }

    void reset() noexcept
    {
        for (auto& f : coarseAntiAlias)
            f.reset();

        for (auto& f : fineAntiAlias)
            f.reset();

        std::fill(coarse.begin(), coarse.end(), 0.0f);
        std::fill(fine.begin(), fine.end(), 0.0f);
        coarseWrite = fineWrite = 0;
        coarsePhase = finePhase = 0;
        sinceAnalysis = 0;
        missed = 0;
        periodSamples = 0.0;
        voiced = false;
    }

    /** One input sample at the session rate. */
    void push(float x) noexcept
    {
        float c = x, f = x;

        for (auto& filter : coarseAntiAlias)
            c = filter.process(c).low;

        for (auto& filter : fineAntiAlias)
            f = filter.process(f).low;

        if (++finePhase >= fineFactor)
        {
            finePhase = 0;
            store(fine, fineWrite, f);
        }

        if (++coarsePhase < coarseFactor)
            return;

        coarsePhase = 0;
        store(coarse, coarseWrite, c);

        if (++sinceAnalysis >= hop)
        {
            sinceAnalysis = 0;
            analyse();
        }
    }

    /** The period of the note at the session rate, in samples; 0 until one is found. */
    double getPeriod() const noexcept { return periodSamples; }

    /** Whether the last analysis found a clear single note. */
    bool isVoiced() const noexcept { return voiced; }

private:
    /**
        The window compared for a lag: about one and a half periods of the newest samples, so a note is
        found after two or three of its periods (not after the longest window, as with plain YIN).
    */
    static int windowFor(int lag, int maxLag) noexcept { return std::clamp((3 * lag) / 2 + 4, 16, (3 * maxLag) / 2 + 4); }

    /** A double-length ring: every window is contiguous in memory. */
    static void store(std::vector<float>& ring, int& write, float value) noexcept
    {
        const int size = (int) ring.size() / 2;
        ring[(size_t) write] = value;
        ring[(size_t) (write + size)] = value;
        write = (write + 1) % size;
    }

    /** Pointer to the newest sample + 1 (samples before it are the past, contiguous). */
    static const float* newestEnd(const std::vector<float>& ring, int write) noexcept
    {
        const int size = (int) ring.size() / 2;
        return ring.data() + write + size;
    }

    /** Mean squared difference between the newest `window` samples and the same `lag` samples earlier. */
    static double meanDifference(const float* end, int lag, int window) noexcept
    {
        double sum = 0.0;

        for (int j = 1; j <= window; ++j)
        {
            const double d = (double) end[-j] - end[-j - lag];
            sum += d * d;
        }

        return sum / window;
    }

    /**
        YIN (cumulative mean normalised difference, absolute threshold, the first dip under it) between
        `minLag` and `maxLag`, with windows that grow with the lag. Returns the refined lag, or -1.
    */
    double yin(const float* end, int minLag, int maxLag) noexcept
    {
        double running = 0.0;
        difference[0] = 1.0f;

        for (int lag = 1; lag <= maxLag; ++lag)
        {
            const double d = meanDifference(end, lag, windowFor(lag, maxLag));
            running += d;
            difference[(size_t) lag] = running > 0.0 ? (float) (d * lag / running) : 1.0f;
        }

        for (int lag = minLag; lag <= maxLag; ++lag)
        {
            if (difference[(size_t) lag] < threshold)
            {
                while (lag + 1 <= maxLag && difference[(size_t) lag + 1] < difference[(size_t) lag])
                    ++lag;

                double refined = lag;

                if (lag > 1 && lag < maxLag)
                {
                    const double a = difference[(size_t) lag - 1], b = difference[(size_t) lag], c = difference[(size_t) lag + 1];
                    const double denominator = a - 2.0 * b + c;

                    if (std::abs(denominator) > 1.0e-12)
                        refined += 0.5 * (a - c) / denominator;
                }

                return refined;
            }
        }

        return -1.0;
    }

    /**
        A period made exact on the fine signal: the lag (at the fine rate) with the smallest plain difference
        within `span` of `guess`, compared over about three periods, then a parabola through the minimum.
        (YIN's normalised difference finds the right octave but its minimum sits slightly off.)
    */
    double refine(double guess, int span) const noexcept
    {
        const float* end = newestEnd(fine, fineWrite);
        const int low = std::max(2, (int) std::floor(guess) - span);
        const int high = std::min(fineLongestPeriod - 2, (int) std::ceil(guess) + span);

        if (high - low < 2)
            return guess;

        double best = 1.0e300;
        int bestLag = low;
        std::array<double, 64> d {};

        for (int lag = low; lag <= high && lag - low < (int) d.size(); ++lag)
        {
            d[(size_t) (lag - low)] = meanDifference(end, lag, std::min(3 * lag, 2 * fineLongestPeriod - lag - 4));

            if (d[(size_t) (lag - low)] < best)
            {
                best = d[(size_t) (lag - low)];
                bestLag = lag;
            }
        }

        double refined = bestLag;

        if (bestLag > low && bestLag < high)
        {
            const double a = d[(size_t) (bestLag - 1 - low)], b = d[(size_t) (bestLag - low)], c = d[(size_t) (bestLag + 1 - low)];
            const double denominator = a - 2.0 * b + c;

            if (std::abs(denominator) > 1.0e-30)
                refined += 0.5 * (a - c) / denominator;
        }

        return refined;
    }

    void analyse() noexcept
    {
        const float* end = newestEnd(coarse, coarseWrite);
        double energy = 0.0;

        for (int j = 1; j <= 64; ++j)
            energy += (double) end[-j] * end[-j];

        if (energy / 64.0 < 1.0e-9)
        {
            voiced = false;
            missed = holdAnalyses;
            return;
        }

        const double coarseLag = yin(end, coarseMinLag, coarseMaxLag);
        double found = 0.0;

        if (coarseLag > 0.0 && coarseRate / coarseLag <= 250.0)
        {
            // Low and middle notes: the coarse period, made exact on the fine signal.
            found = refine(coarseLag * coarseFactor / fineFactor, coarseFactor / fineFactor + 1) * fineFactor;
        }
        else if (const double fineLag = yin(newestEnd(fine, fineWrite), fineMinLag, fineMaxLag); fineLag > 0.0)
        {
            // High notes: YIN on the fine signal.
            found = refine(fineLag, 2) * fineFactor;
        }
        else if (coarseLag > 0.0)
        {
            found = coarseLag * coarseFactor;
        }

        if (found > 0.0)
        {
            periodSamples = found;
            voiced = true;
            missed = 0;
        }
        else if (++missed > holdAnalyses)
        {
            // A note still sounding is kept through a missed analysis or two (up to 30 ms):
            // dropping it for 5 ms would reset whatever follows the note.
            voiced = false;
        }
    }

    static constexpr int hop = 16;           // about every 5 ms
    static constexpr int holdAnalyses = 6;   // about 30 ms
    static constexpr float threshold = 0.2f; // YIN's absolute threshold

    std::array<Svf, 2> coarseAntiAlias, fineAntiAlias;
    std::vector<float> coarse, fine, difference;
    int coarseFactor = 16, coarseMaxLag = 100, coarseMinLag = 5;
    int fineFactor = 4, fineMaxLag = 48, fineMinLag = 8, fineLongestPeriod = 408;
    int coarseWrite = 0, fineWrite = 0, coarsePhase = 0, finePhase = 0, sinceAnalysis = 0, missed = 0;
    double coarseRate = 3000.0, fineRate = 12000.0, periodSamples = 0.0;
    bool voiced = false;
};

/**
    Litter (octaver). One octave down the way the classic analogue octavers do
    it, with better tracking: the note is low-passed just above its
    fundamental, and every other period is turned upside down, always at a
    rising zero crossing, so the result is the guitar's own wave at half the
    frequency, with no latency and no clicks. The tracker sets that low-pass
    and ignores crossings that come too soon after the last one (harmonics),
    which keeps the octave right down to E1. One octave up: the same signal
    rectified. Both fade out on chords, noise and silence.
*/
class Octaver final : public Pedal
{
public:
    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;

        for (auto* s : { &down, &up, &dry })
            s->prepare(sampleRate, knobSmoothingSeconds);

        envelopeRelease = (float) std::exp(-1.0 / (0.05 * sampleRate));
        notePeakRelease = (float) std::exp(-1.0 / (1.5 * sampleRate));
        wetStep = (float) (1.0 / (0.02 * sampleRate));

        for (auto& v : voices)
        {
            v.tracker.prepare(sampleRate);
            v.subSmooth.setup(sampleRate, 1200.0, 0.707);
        }

        reset();
    }

    void reset() noexcept override
    {
        for (auto* s : { &down, &up, &dry })
            s->snap();

        for (auto& v : voices)
        {
            v.tracker.reset();

            for (auto& f : v.lowPass)
                f.reset();

            v.upHighPass.reset();
            v.subSmooth.reset();
            v.envelope = 0.0f;
            v.notePeak = 0.0f;
            v.wet = 0.0f;
            v.sign = 1.0f;
            v.armed = false;
            v.sinceFlip = 1 << 20;
            v.cutoff = 0.0;
        }
    }

    void setParameters(const float* v) noexcept override
    {
        down.setTarget(std::clamp(v[0], 0.0f, 100.0f) * 0.01f);
        up.setTarget(std::clamp(v[1], 0.0f, 100.0f) * 0.01f);
        dry.setTarget(std::clamp(v[2], 0.0f, 100.0f) * 0.01f);
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        constexpr int step = 16; // the filters follow the note every 16 samples

        for (int start = 0; start < numSamples; start += step)
        {
            const int n = std::min(step, numSamples - start);
            const float downGain = down.skip(n) * subMakeup;
            const float upGain = up.skip(n) * upMakeup;
            const float dryGain = dry.skip(n);

            for (int c = 0; c < std::min(numChannels, maxChannels); ++c)
            {
                auto& v = voices[(size_t) c];
                const double period = v.tracker.getPeriod();
                const bool tracking = v.tracker.isVoiced() && period > 0.0;

                // Just above the fundamental: the harmonics drop away, so each period crosses zero once going up.
                const double cutoff = tracking ? std::clamp(1.5 * sampleRate / period, 45.0, 1800.0) : 400.0;

                if (std::abs(cutoff - v.cutoff) > 0.5)
                {
                    v.cutoff = cutoff;

                    for (auto& f : v.lowPass)
                        f.setup(sampleRate, cutoff, 0.6);

                    v.upHighPass.setup(sampleRate, std::max(30.0, cutoff * 0.5), 0.707);
                }

                const int lockout = tracking ? (int) (0.6 * period) : (int) (sampleRate / 1500.0);
                const float target = tracking ? 1.0f : 0.0f;

                for (int i = start; i < start + n; ++i)
                {
                    const float x = ch[c][i];
                    v.tracker.push(x);

                    float d = x;

                    for (auto& f : v.lowPass)
                        d = f.process(d).low;

                    const float magnitude = std::abs(d);
                    v.envelope = magnitude > v.envelope ? magnitude : magnitude + envelopeRelease * (v.envelope - magnitude);

                    // Arm below -15% of the envelope, flip at the next rising zero crossing (not too soon after the last).
                    ++v.sinceFlip;

                    if (d < -0.15f * v.envelope)
                        v.armed = true;
                    else if (v.armed && d >= 0.0f)
                    {
                        v.armed = false;

                        if (v.sinceFlip >= lockout)
                        {
                            v.sign = -v.sign;
                            v.sinceFlip = 0;
                        }
                    }

                    // The wet fades in over 20 ms on a clear note, and out on noise, chords and silence. Its gate is
                    // relative to the note's own peak (45 dB under it, never above -84 dBFS), so a long low note
                    // keeps its sub as long as it rings, and a quiet passage is not cut early.
                    v.notePeak = std::max(v.envelope, v.notePeak * notePeakRelease);
                    const float floorDb = std::max(juce::Decibels::gainToDecibels(v.notePeak, -120.0f) - 45.0f, -84.0f);
                    const float level = std::clamp((juce::Decibels::gainToDecibels(v.envelope, -120.0f) - floorDb) / 12.0f, 0.0f, 1.0f);
                    const float wetTarget = target * level;
                    v.wet += std::clamp(wetTarget - v.wet, -wetStep, wetStep);

                    const float sub = v.subSmooth.process(d * v.sign).low;
                    const float octaveUp = v.upHighPass.process(magnitude).high;

                    ch[c][i] = dryGain * x + v.wet * (downGain * sub + upGain * octaveUp);
                }
            }
        }
    }

private:
    struct Voice
    {
        FundamentalTracker tracker;
        std::array<Svf, 2> lowPass;
        Svf upHighPass, subSmooth;
        float envelope = 0.0f, notePeak = 0.0f, wet = 0.0f, sign = 1.0f;
        bool armed = false;
        int sinceFlip = 1 << 20;
        double cutoff = 0.0;
    };

    static constexpr float subMakeup = 1.6f; // the low-passed note is quieter than the full guitar
    static constexpr float upMakeup = 2.2f;

    double sampleRate = 48000.0;
    LinearSmoother down, up, dry;
    std::array<Voice, maxChannels> voices;
    float envelopeRelease = 0.999f, notePeakRelease = 0.9999f, wetStep = 0.001f;
};


/**
    Yowl (whammy). A monophonic pitch shifter with low latency, built the way
    hardware whammies are: the guitar goes into a short delay line and two
    read heads sweep through it faster (up) or slower (down) than it is
    written, each fading out as it wraps around. The tracker sizes that
    window to an even number of periods of the note being played, so every
    splice joins two copies of the wave in phase: clean on single notes,
    the usual warble on chords. The shifted sound trails the guitar by half
    a window: about 6 ms on high notes, up to 25 ms on a low E1 (2 periods). Heel down
    (position 0) is the dry guitar with no delay at all.
*/
class PitchShifter final : public Pedal
{
public:
    static constexpr float intervals[] { 24.0f, 12.0f, 7.0f, 5.0f, -2.0f, -5.0f, -7.0f, -12.0f, -24.0f };

    void prepare(double newSampleRate, int) override
    {
        sampleRate = newSampleRate;
        position.prepare(sampleRate, 0.03); // the treadle glides a little, as a real one
        mix.prepare(sampleRate, knobSmoothingSeconds);
        semitones.prepare(sampleRate, 0.03);
        minimumWindow = 0.012 * sampleRate;
        maximumWindow = 0.07 * sampleRate;
        windowFollow = 1.0 / (0.02 * sampleRate);

        for (auto& v : voices)
        {
            v.tracker.prepare(sampleRate);
            v.delay.prepare((int) (maximumWindow + 16.0));
        }

        reset();
    }

    void reset() noexcept override
    {
        position.snap();
        mix.snap();
        semitones.snap();

        for (auto& v : voices)
        {
            v.tracker.reset();
            v.delay.clear();
            v.phase = 0.0;
            v.window = 0.03 * sampleRate;
        }
    }

    void setParameters(const float* v) noexcept override
    {
        position.setTarget(std::clamp(v[0], 0.0f, 100.0f) * 0.01f);
        const int index = std::clamp((int) std::lround(v[1]), 0, (int) std::size(intervals) - 1);
        interval = intervals[(size_t) index];
        mix.setTarget(std::clamp(v[2], 0.0f, 100.0f) * 0.01f);
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        constexpr int step = 16;

        for (int start = 0; start < numSamples; start += step)
        {
            const int n = std::min(step, numSamples - start);
            semitones.setTarget(interval * position.skip(n));
            const float semis = semitones.skip(n);
            const double ratio = std::pow(2.0, semis / 12.0);
            const float wetMix = mix.skip(n);

            // Within a quarter of a semitone of the played note: fade to the plain guitar (no delay, no colour).
            const float shifted = std::clamp(std::abs(semis) / 0.25f, 0.0f, 1.0f) * wetMix;

            for (int c = 0; c < std::min(numChannels, maxChannels); ++c)
            {
                auto& v = voices[(size_t) c];
                const double period = v.tracker.getPeriod();

                // An even number of periods (the two heads sit half a window apart, so they stay in phase),
                // at least 12 ms, at most 70 ms.
                double target = 0.03 * sampleRate;

                if (v.tracker.isVoiced() && period > 0.0)
                {
                    double periods = std::max(2.0, std::ceil(minimumWindow / period));
                    periods += std::fmod(periods, 2.0);

                    while (periods > 2.0 && period * periods > maximumWindow)
                        periods -= 2.0;

                    target = period * periods;
                }

                for (int i = start; i < start + n; ++i)
                {
                    const float x = ch[c][i];
                    v.tracker.push(x);
                    v.window += (target - v.window) * windowFollow;

                    v.phase -= (ratio - 1.0) / v.window;
                    v.phase -= std::floor(v.phase);
                    const double other = v.phase + 0.5 - std::floor(v.phase + 0.5);

                    // Raised-cosine gains, sin^2 + cos^2 = 1: each head is silent where it wraps.
                    const float g1 = (float) std::pow(std::sin(std::numbers::pi * v.phase), 2.0);
                    const float wet = g1 * v.delay.read((float) (v.phase * v.window)) + (1.0f - g1) * v.delay.read((float) (other * v.window));
                    v.delay.push(x);

                    ch[c][i] = x + shifted * (wet - x);
                }
            }
        }
    }

private:
    struct Voice
    {
        FundamentalTracker tracker;
        DelayLine delay;
        double phase = 0.0, window = 1440.0;
    };

    double sampleRate = 48000.0, minimumWindow = 576.0, maximumWindow = 3360.0, windowFollow = 0.001;
    LinearSmoother position, mix, semitones;
    float interval = 12.0f;
    std::array<Voice, maxChannels> voices;
};

} // namespace

std::unique_ptr<Pedal> makeOctaver()
{
    return std::make_unique<Octaver>();
}

std::unique_ptr<Pedal> makePitchShifter()
{
    return std::make_unique<PitchShifter>();
}

} // namespace dark::pedals
