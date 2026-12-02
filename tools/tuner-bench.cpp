// What the tuner's needle shows through a pluck (after half a second of background), 30 updates a second, in
// guitar-like cases: clean strings, weak fundamentals and stretched partials, mains hum at 50 and 60 Hz, quiet
// notes, hum with nothing played. For each string: updates showing a note, how many showed a wrong note, the
// largest and the average error in cents. Run it before and after changing the tuner.
//
// Build (from an app that has JUCE, e.g. dark-pride with its libs fetched):
//   g++ -std=c++20 -O2 -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 -DJUCE_MODULE_AVAILABLE_juce_core=1 \
//       -DJUCE_STANDALONE_APPLICATION=1 -I libs/dark-common/src -isystem libs/JUCE/modules \
//       libs/dark-common/tools/tuner-bench.cpp libs/dark-common/src/dark/dsp/Tuner.cpp \
//       libs/JUCE/modules/juce_core/juce_core.cpp -lpthread -ldl -o tuner-bench
#include "dark/dsp/Tuner.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>
#include <cstdlib>

struct Case { const char* name; double h1; double stretch; double hum; double humHz; double level; };

static std::vector<float> make(double f, const Case& c, double fs, double seconds, unsigned seed)
{
    std::mt19937 rng(seed);
    std::normal_distribution<double> noise(0.0, 1.0);
    std::vector<float> x((size_t) (seconds * fs));
    const double amps[] = { c.h1, 1.0, 0.7, 0.5, 0.35, 0.25, 0.18, 0.12 };
    double ph[8];
    for (auto& p : ph) p = std::uniform_real_distribution<double>(0, 6.283)(rng);
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double t = (double) i / fs - 0.5; // the pluck comes after half a second of background
        double s = 0.0;
        for (int h = 1; h <= 8; ++h)
        {
            const double fh = f * h * std::sqrt(1.0 + c.stretch * h * h);
            if (fh > 0.45 * fs || t < 0.0 || c.level <= 0.0) break;
            s += amps[h - 1] * std::exp(-t * (1.0 + 0.6 * h)) * std::sin(2 * M_PI * fh * t + ph[h - 1]);
        }
        s = s * c.level + c.hum * (std::sin(2 * M_PI * c.humHz * (double) i / fs) + 0.3 * std::sin(2 * M_PI * 3 * c.humHz * (double) i / fs)) + 0.0005 * noise(rng);
        x[i] = (float) s;
    }
    return x;
}

struct Stats { int shown = 0, wrong = 0; double maxErr = 0, sum = 0; int ok = 0; };

template <typename In, typename Reader>
static Stats run(const std::vector<float>& x, double fs, double f)
{
    In in; in.prepare(fs);
    Reader reader(30);
    Stats st;
    const int hop = (int) (fs / 30.0);
    const int expected = (int) std::lround(69 + 12 * std::log2(f / 440.0));
    for (int at = 0; at + hop <= (int) x.size(); at += hop)
    {
        in.push(x.data() + at, hop);
        reader.update(in, 440.0f);
        if (std::getenv("TRACE") && std::abs(f - std::atof(std::getenv("TRACE"))) < 0.01)
            std::printf("      t=%.2f %s\n", (at + hop) / fs, reader.hasReading() ? (reader.getReading().noteName + juce::String(reader.getReading().octave) + " " + juce::String(reader.getReading().cents, 1) + "c " + juce::String(reader.getFrequency(), 2) + " Hz").toRawUTF8() : "-");
        if (! reader.hasReading()) continue;
        ++st.shown;
        const auto& r = reader.getReading();
        if (r.midiNote != expected) { ++st.wrong; if (std::getenv("SHOWWRONG")) std::printf("      t=%.2fs wrong %.1f Hz\n", (at + hop) / fs, reader.getFrequency()); continue; }
        ++st.ok; st.sum += r.cents; st.maxErr = std::max(st.maxErr, (double) std::abs(r.cents));
    }
    return st;
}

static std::string show(const Stats& s)
{
    char b[96];
    std::snprintf(b, sizeof b, "shown %3d wrong %2d  max %5.2fc mean %+5.2fc", s.shown, s.wrong, s.maxErr, s.ok ? s.sum / s.ok : 0.0);
    return b;
}

int main()
{
    const double fs = 48000.0;
    const double freqs[] = { 30.87, 41.2, 61.74, 82.41, 110.0, 146.83, 196.0, 246.94, 329.63, 659.26, 1318.5 };
    const Case cases[] = {
        { "clean, strong fundamental", 1.0, 0.0, 0.0, 50, 0.3 },
        { "weak fundamental, stretched partials (B=2e-4)", 0.15, 2e-4, 0.0, 50, 0.3 },
        { "stretched partials (B=5e-5), normal fundamental", 0.6, 5e-5, 0.0, 50, 0.3 },
        { "50 Hz hum at -40 dBFS", 0.6, 1e-4, 0.01, 50, 0.3 },
        { "60 Hz hum at -40 dBFS", 0.6, 1e-4, 0.01, 60, 0.3 },
        { "50 Hz hum at -50 dBFS", 0.6, 1e-4, 0.00316, 50, 0.3 },
        { "quiet (-50 dBFS)", 0.6, 1e-4, 0.0, 50, 0.003 },
        { "hum only, nothing played: 50 Hz at -40 dBFS", 0.6, 1e-4, 0.01, 50, 0.0 },
        { "hum only, nothing played: 60 Hz at -40 dBFS", 0.6, 1e-4, 0.01, 60, 0.0 },
    };
    for (const auto& c : cases)
    {
        std::printf("\n== %s\n", c.name);
        for (double f : freqs)
        {
            const auto x = make(f, c, fs, 2.5, (unsigned) (f * 10));
            const auto b = run<dark::TunerInput, dark::TunerReader>(x, fs, f);
            std::printf("%8.2f | %s\n", f, show(b).c_str());
        }
    }
}
