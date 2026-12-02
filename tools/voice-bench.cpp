// The pitch detector with the voice's settings (Dark Growl's auto-tune), on synthetic singing (a glottal source
// through formants: "a", "i", "u"), with and without vibrato, and on unvoiced sounds that must read as no pitch.
// Called every 5 ms on a sliding frame, as the auto-tune does. For each note: how often a pitch was found, octave
// and other wrong readings, the RMS and largest error in cents, the time per call. Run it before and after
// changing the detector.
//
// Build (from an app that has JUCE, e.g. dark-growl with its libs fetched):
//   g++ -std=c++20 -O2 -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 -DJUCE_MODULE_AVAILABLE_juce_core=1 \
//       -DJUCE_MODULE_AVAILABLE_juce_audio_basics=1 -DJUCE_MODULE_AVAILABLE_juce_dsp=1 -DJUCE_STANDALONE_APPLICATION=1 \
//       -I libs/dark-common/src -isystem libs/JUCE/modules libs/dark-common/tools/voice-bench.cpp \
//       libs/dark-common/src/dark/dsp/PitchDetector.cpp libs/JUCE/modules/juce_core/juce_core.cpp \
//       libs/JUCE/modules/juce_audio_basics/juce_audio_basics.cpp libs/JUCE/modules/juce_audio_formats/juce_audio_formats.cpp \
//       libs/JUCE/modules/juce_dsp/juce_dsp.cpp -lpthread -ldl -o voice-bench
#include "dark/dsp/PitchDetector.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

struct Formants { const char* name; double f[3]; double bw[3]; };
static const Formants vowels[] = { { "a", { 800, 1150, 2900 }, { 80, 90, 120 } },
                                   { "i", { 300, 2300, 3000 }, { 60, 100, 120 } },
                                   { "u", { 350, 600, 2400 }, { 60, 80, 120 } } };

// A sung note: harmonics of a glottal pulse (-12 dB/octave) weighted by three formant resonances.
static std::vector<float> sing(double fs, double f0, const Formants& v, double vibratoCents, double seconds, unsigned seed,
                               std::vector<double>& trueHz)
{
    std::mt19937 rng(seed);
    std::normal_distribution<double> noise(0.0, 1.0);
    const int n = (int) (seconds * fs);
    std::vector<float> x((size_t) n);
    trueHz.assign((size_t) n, f0);
    std::vector<double> phase(64, 0.0);
    double maxAmp = 0.0;
    std::vector<double> amp(64, 0.0);

    for (int h = 1; h < 64; ++h)
    {
        const double fh = f0 * h;
        if (fh > 0.45 * fs || fh > 8000.0) break;
        double gain = 1.0 / (h * h);
        for (int k = 0; k < 3; ++k)
            gain *= 1.0 + 30.0 / (1.0 + std::pow((fh - v.f[k]) / v.bw[k], 2.0));
        amp[(size_t) h] = gain;
        maxAmp = std::max(maxAmp, gain);
    }

    for (int i = 0; i < n; ++i)
    {
        const double t = i / fs;
        const double f = f0 * std::pow(2.0, vibratoCents * std::sin(2 * M_PI * 5.5 * t) / 1200.0);
        trueHz[(size_t) i] = f;
        double s = 0.0;
        for (int h = 1; h < 64 && amp[(size_t) h] > 0.0; ++h)
        {
            phase[(size_t) h] += 2 * M_PI * f * h / fs;
            s += amp[(size_t) h] / maxAmp * std::sin(phase[(size_t) h]);
        }
        x[(size_t) i] = (float) (0.25 * s + 0.001 * noise(rng));
    }
    return x;
}

struct Stats { int calls = 0, pitched = 0, octave = 0, wrong = 0; double sum2 = 0, maxErr = 0; double micros = 0; };

template <typename Detect>
static Stats run(const std::vector<float>& x, const std::vector<double>& trueHz, double fs, int frame, Detect&& detect, bool voiced)
{
    Stats st;
    const int hop = std::max(32, (int) (fs * 0.005));
    for (int end = frame; end <= (int) x.size(); end += hop)
    {
        const auto t0 = std::chrono::steady_clock::now();
        const float hz = detect(x.data() + end - frame);
        st.micros += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        ++st.calls;
        if (hz <= 0.0f) continue;
        ++st.pitched;
        if (! voiced) continue;
        const double truth = trueHz[(size_t) (end - frame / 2)]; // the frame's middle
        const double cents = 1200.0 * std::log2(hz / truth);
        if (std::abs(std::abs(cents) - 1200.0) < 100.0 || std::abs(std::abs(cents) - 1902.0) < 100.0) { ++st.octave; continue; }
        if (std::abs(cents) > 100.0) { ++st.wrong; continue; }
        st.sum2 += cents * cents;
        st.maxErr = std::max(st.maxErr, std::abs(cents));
    }
    return st;
}

static void show(const char* label, const Stats& s, bool voiced)
{
    const int ok = s.pitched - s.octave - s.wrong;
    if (voiced)
        std::printf("%s found %3.0f%% oct %d wrong %d rms %5.2fc max %6.2fc %6.1fus", label, 100.0 * s.pitched / s.calls, s.octave, s.wrong,
                    ok ? std::sqrt(s.sum2 / ok) : 0.0, s.maxErr, s.micros / s.calls);
    else
        std::printf("%s pitched %3.0f%% %6.1fus", label, 100.0 * s.pitched / s.calls, s.micros / s.calls);
}

int main()
{
    const float lowest = 75.0f, highest = 1000.0f; // AutoTune.cpp
    for (const double fs : { 44100.0, 48000.0, 96000.0 })
    {
        dark::PitchDetector shared;
        shared.prepare(fs, dark::PitchDetector::Settings::voice(lowest, highest));
        const auto sharedDetect = [&](const float* f) { return shared.detect(f).frequency; };

        std::printf("\n===== %.0f Hz (frame %d samples)\n", fs, shared.getMinimumSamples());
        for (const double vib : { 0.0, 40.0 })
            for (const auto& v : vowels)
            {
                std::printf("-- vowel %s, vibrato %.0f cents\n", v.name, vib);
                for (const double f0 : { 82.0, 110.0, 165.0, 220.0, 330.0, 440.0, 660.0, 880.0, 990.0 })
                {
                    std::vector<double> truth;
                    const auto x = sing(fs, f0, v, vib, 1.0, (unsigned) f0, truth);
                    std::printf("%6.0f |", f0);
                    show("", run(x, truth, fs, shared.getMinimumSamples(), sharedDetect, true), true);
                    std::printf("\n");
                }
            }

        // Unvoiced: white noise, "sss" (noise above 4 kHz), breath (noise below 2 kHz), clicks.
        std::mt19937 rng(3);
        std::normal_distribution<double> g(0.0, 1.0);
        const int n = (int) fs;
        std::vector<double> none((size_t) n, 0.0);
        std::vector<float> white((size_t) n), sss((size_t) n), breath((size_t) n), clicks((size_t) n, 0.0f);
        double hp = 0, lp = 0, prev = 0;
        for (int i = 0; i < n; ++i)
        {
            const double w = g(rng);
            white[(size_t) i] = (float) (0.2 * w);
            hp = 0.6 * (hp + w - prev); prev = w; sss[(size_t) i] = (float) (0.2 * hp);
            lp += 0.2 * (w - lp); breath[(size_t) i] = (float) (0.3 * lp);
            if (i % 2000 == 0) clicks[(size_t) i] = 0.8f;
        }
        const struct { const char* name; std::vector<float>* x; } un[] = { { "white noise", &white }, { "sss", &sss }, { "breath", &breath }, { "clicks", &clicks } };
        for (const auto& u : un)
        {
            std::printf("%12s |", u.name);
            show("", run(*u.x, none, fs, shared.getMinimumSamples(), sharedDetect, false), false);
            std::printf("\n");
        }
    }
}
