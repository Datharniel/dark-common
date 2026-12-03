#include "dark/dsp/PitchDetector.h"

#include <algorithm>
#include <cmath>

namespace dark
{

void PitchDetector::prepare(double sampleRate, const Settings& newSettings)
{
    settings = newSettings;
    rate = sampleRate;
    maxLag = (int) std::ceil(rate / settings.minFrequency);
    minLag = std::max(2, (int) std::floor(rate / settings.maxFrequency));

    // The tuner: 1024 samples (about 43 ms at 24 kHz) or the lowest note's period. The voice: 20 ms, more than a
    // period of the lowest voice.
    windowSize = settings.windowSeconds > 0.0 ? std::max(2 * minLag, (int) std::lround(rate * settings.windowSeconds))
                                              : std::max(1024, maxLag);
    longWindow = 4 * maxLag; // four periods of the lowest note

    // r(lag) for lags 0..maxLag+1 by FFT cross-correlation: the FFT just has to cover the frame.
    const int order = std::max(8, (int) std::ceil(std::log2((double) minimum())));
    fft = std::make_unique<juce::dsp::FFT>(order);
    spectrumA.assign((size_t) fft->getSize() * 2, 0.0f);
    spectrumB.assign((size_t) fft->getSize() * 2, 0.0f);
    energy.assign((size_t) minimum() + 1, 0.0);
    normalised.assign((size_t) maxLag + 2, 1.0f);
}

double PitchDetector::difference(const float* x, int length, int lag) noexcept
{
    double sum = 0.0;

    for (int j = 0; j < length; ++j)
    {
        const double delta = (double) x[j] - (double) x[j + lag];
        sum += delta * delta;
    }

    return sum;
}

PitchDetector::Result PitchDetector::detect(const float* newest, int count) noexcept
{
    Result result;

    if (fft == nullptr)
        return result;

    // The search uses the newest stretch of `newest`; the long look for low notes (at the end) reaches further
    // back, when there's enough.
    const int total = count < 0 ? getRequiredSamples() : juce::jlimit(getMinimumSamples(), getRequiredSamples(), count);
    const int frame = minimum();
    const float* x = newest + (total - frame);

    for (int i = 0; i < frame; ++i)
        energy[(size_t) i + 1] = energy[(size_t) i] + (double) x[i] * x[i];

    // Silence: below about -60 dBFS RMS there's nothing to find.
    const double e0 = energy[(size_t) windowSize];
    result.level = (float) std::sqrt(e0 / windowSize);

    if (e0 / windowSize < 1.0e-6)
        return result;

    // r(lag) = sum over the window of x[j] * x[j + lag], by FFT cross-correlation.
    std::fill(spectrumA.begin(), spectrumA.end(), 0.0f);
    std::fill(spectrumB.begin(), spectrumB.end(), 0.0f);
    std::copy(x, x + windowSize, spectrumA.begin());
    std::copy(x, x + frame, spectrumB.begin());
    fft->performRealOnlyForwardTransform(spectrumA.data());
    fft->performRealOnlyForwardTransform(spectrumB.data());

    for (int k = 0; k < fft->getSize(); ++k)
    {
        const float ar = spectrumA[(size_t) (2 * k)], ai = spectrumA[(size_t) (2 * k + 1)];
        const float br = spectrumB[(size_t) (2 * k)], bi = spectrumB[(size_t) (2 * k + 1)];
        spectrumA[(size_t) (2 * k)] = ar * br + ai * bi; // conj(A) * B
        spectrumA[(size_t) (2 * k + 1)] = ar * bi - ai * br;
    }

    fft->performRealOnlyInverseTransform(spectrumA.data());
    const auto& r = spectrumA;

    // Whatever scaling the FFT uses, r(0) is the window's energy.
    if (std::abs(r[0]) < 1.0e-12f)
        return result;

    const double scale = e0 / r[0];

    // The difference function d(lag) = e(0) + e(lag) - 2 r(lag), then YIN's normalisation, which removes the bias
    // towards short lags (octave-up errors).
    double runningSum = 0.0;
    normalised[0] = 1.0f;

    for (int lag = 1; lag <= maxLag + 1; ++lag)
    {
        const double eLag = energy[(size_t) (lag + windowSize)] - energy[(size_t) lag];
        const double d = std::max(0.0, e0 + eLag - 2.0 * scale * r[(size_t) lag]);
        runningSum += d;
        normalised[(size_t) lag] = runningSum > 0.0 ? (float) (d * lag / runningSum) : 1.0f;
    }

    // The first dip under the threshold, followed down to its bottom.
    int best = -1;

    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        if (normalised[(size_t) lag] < settings.threshold)
        {
            while (lag + 1 <= maxLag && normalised[(size_t) lag + 1] < normalised[(size_t) lag])
                ++lag;

            best = lag;
            break;
        }
    }

    // None: the lowest dip, if it's deep enough to be a pitch at all.
    if (best < 0)
    {
        best = minLag;

        for (int lag = minLag; lag <= maxLag; ++lag)
            if (normalised[(size_t) lag] < normalised[(size_t) best])
                best = lag;

        if (normalised[(size_t) best] >= settings.giveUp)
            return result;
    }

    // A dip that isn't very deep, where twice the period repeats much better: the fundamental is there, only weaker
    // than its 2nd harmonic (a voice's "ah" with its first formant on the 2nd harmonic, a pickup far from a low
    // string's middle). Then the period is the longer one, not an octave up. (A clean note's first dip is near
    // perfect: it never moves.)
    if (normalised[(size_t) best] > 0.05f && 2 * best <= maxLag)
    {
        int twice = 2 * best;

        for (int lag = std::max(minLag, 2 * best - 2); lag <= std::min(maxLag, 2 * best + 2); ++lag)
            if (normalised[(size_t) lag] < normalised[(size_t) twice])
                twice = lag;

        if (normalised[(size_t) twice] < 0.5f * normalised[(size_t) best])
            best = twice;
    }

    // Between whole samples: a parabola through the raw difference round the dip (as the YIN paper does; the
    // normalised one is skewed at short lags), in double precision (the FFT's floats would blur it).
    // (The precise values can put the bottom one lag over, when the period falls halfway between two: it moves
    // there first.)
    const int lowest = minLag, highest = maxLag;
    const auto refine = [best, lowest, highest](const float* y, int length) {
        int lag = best;
        double a = difference(y, length, lag - 1), b = difference(y, length, lag), c = difference(y, length, lag + 1);

        for (int step = 0; step < 2; ++step)
        {
            if (c < b && lag + 1 < highest)
            {
                ++lag;
                a = b;
                b = c;
                c = difference(y, length, lag + 1);
            }
            else if (a < b && lag - 1 > std::max(1, lowest - 1))
            {
                --lag;
                c = b;
                b = a;
                a = difference(y, length, lag - 1);
            }
        }

        const double curve = a - 2.0 * b + c;

        if (curve <= 1.0e-12)
            return (double) lag;

        return (double) lag + juce::jlimit(-0.5, 0.5, 0.5 * (a - c) / curve);
    };

    double refinedLag = best > 1 ? refine(x, windowSize) : (double) best;

    // A low note (fewer than four periods in the window): measured again over four of them, when there's enough
    // audio and all of it is the note (not the silence before a pluck). Hum, noise and the string's own wobble
    // average out over the longer look, and the needle steadies.
    if (settings.longLook)
    {
        // refine() may move the dip up to two lags past `best` and then reads one lag further: best + 3 past the
        // window's last sample, so the stretch is lowWindow + best + 4 long.
        const int lowWindow = std::min(longWindow, (int) std::lround(4.0 * refinedLag));
        const int reach = lowWindow + best + 4;
        const float* y = newest + (total - reach);

        const auto quarterEnergy = [y, lowWindow](int quarter) {
            double sum = 0.0;
            for (int j = quarter * lowWindow / 4; j < (quarter + 1) * lowWindow / 4; ++j)
                sum += (double) y[j] * y[j];
            return sum;
        };

        if (lowWindow > windowSize && best > 1 && reach <= total && quarterEnergy(0) >= 0.25 * quarterEnergy(3))
            refinedLag = refine(y, lowWindow);
    }

    result.frequency = (float) (rate / refinedLag);
    result.clarity = juce::jlimit(0.0f, 1.0f, 1.0f - normalised[(size_t) best]);
    result.valid = result.frequency >= settings.minFrequency * 0.97f && result.frequency <= settings.maxFrequency * 1.03f;

    if (! result.valid)
        result.frequency = 0.0f;

    return result;
}

} // namespace dark
