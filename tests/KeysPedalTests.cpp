#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "dark/pedals/PedalCatalog.h"

#include <cmath>
#include <vector>

using namespace dark;

namespace
{
constexpr double rate = 48000.0;

struct Run
{
    std::vector<float> left, right;
};

std::vector<float> values(const PedalInfo& info)
{
    std::vector<float> v(Pedal::maxParameters, 0.0f);

    for (size_t k = 0; k < info.parameters.size(); ++k)
        v[k] = info.parameters[k].defaultValue;

    return v;
}

/** A sine on both sides through a pedal, in 256-sample blocks. */
Run runSine(Pedal& pedal, const std::vector<float>& v, double hz, double seconds, double tempo = 120.0)
{
    Run out;
    const auto n = (size_t) (rate * seconds);
    out.left.resize(n);

    for (size_t i = 0; i < n; ++i)
        out.left[i] = 0.25f * (float) std::sin(2.0 * 3.14159265358979 * hz * (double) i / rate);

    out.right = out.left;

    for (size_t offset = 0; offset < n; offset += 256)
    {
        const int count = (int) std::min<size_t>(256, n - offset);
        PedalContext context;
        context.tempoBpm = tempo;
        pedal.setParameters(v.data());
        float* channels[] { out.left.data() + offset, out.right.data() + offset };
        pedal.process(channels, 2, count, context);
    }

    return out;
}

double rms(const std::vector<float>& x, size_t from, size_t to)
{
    double sum = 0.0;

    for (size_t i = from; i < to; ++i)
        sum += (double) x[i] * x[i];

    return std::sqrt(sum / (double) std::max<size_t>(1, to - from));
}

double db(double ratio)
{
    return 20.0 * std::log10(std::max(ratio, 1.0e-12));
}

std::unique_ptr<Pedal> make(const char* key)
{
    const auto* info = pedals::find(key);
    REQUIRE(info != nullptr);
    auto pedal = info->make();
    pedal->prepare(rate, 256);
    pedal->reset();
    return pedal;
}
} // namespace

TEST_CASE("Keyboard pedals are found by key and are not in Dark Prowler's list", "[pedals][keys]")
{
    for (const char* key : { "rotary", "keysEq", "autoPan" })
    {
        INFO(key);
        REQUIRE(pedals::find(key) != nullptr);

        for (const auto& info : pedals::catalog())
            CHECK(std::string(info.key) != key);
    }
}

TEST_CASE("Zoomies: stereo from a mono source, about as loud as bypassed, and Fast spins faster", "[pedals][keys]")
{
    const auto& info = *pedals::find("rotary");
    auto v = values(info);
    v[1] = 0.0f; // no drive: the level test is about the rotors

    // Slow: the two mics hear different things, and the level stays near the input's, in the horn's range and
    // in the drum's. (Near the 800 Hz crossover both rotors carry the note, moved differently, so about half
    // their sum cancels there, as on the real cabinet.)
    const double inputRms = 0.25 / std::sqrt(2.0);

    for (const double hz : { 150.0, 3000.0 })
    {
        auto check = make("rotary");
        const auto out = runSine(*check, v, hz, 3.0);
        const double outRms = 0.5 * (rms(out.left, 48000, out.left.size()) + rms(out.right, 48000, out.right.size()));
        INFO("level " << db(outRms / inputRms) << " dB at " << hz << " Hz");
        CHECK(std::abs(db(outRms / inputRms)) < 1.5);
    }

    auto pedal = make("rotary");
    const auto slow = runSine(*pedal, v, 1000.0, 3.0);

    double difference = 0.0;

    for (size_t i = 48000; i < slow.left.size(); ++i)
        difference += std::abs(slow.left[i] - slow.right[i]);

    CHECK(difference / (double) (slow.left.size() - 48000) > 0.01);

    // The horn's level swing: count its cycles in the envelope over 2 s, slow against fast (after the ramp).
    auto cycles = [](const std::vector<float>& x)
    {
        std::vector<double> envelope;

        for (size_t i = 48000; i + 480 <= x.size(); i += 480) // 10 ms windows
            envelope.push_back(rms(x, i, i + 480));

        double mean = 0.0;

        for (const auto e : envelope)
            mean += e;

        mean /= (double) envelope.size();
        int crossings = 0;

        for (size_t i = 1; i < envelope.size(); ++i)
            if ((envelope[i - 1] < mean) != (envelope[i] < mean))
                ++crossings;

        return crossings / 2;
    };

    auto fastPedal = make("rotary");
    v[0] = 1.0f;
    v[4] = 10.0f; // quickest ramp
    const auto fast = runSine(*fastPedal, v, 1000.0, 4.0);
    const int slowCycles = cycles(slow.left), fastCycles = cycles(fast.left);
    CHECK(fastCycles > slowCycles * 3);
}

TEST_CASE("Lynx: flat at its defaults; each band moves its own frequencies", "[pedals][keys]")
{
    const auto& info = *pedals::find("keysEq");
    const auto measure = [&](std::vector<float> v, double hz)
    {
        auto pedal = make("keysEq");
        const auto out = runSine(*pedal, v, hz, 1.0);
        return db(rms(out.left, 24000, 48000) / (0.25 / std::sqrt(2.0)));
    };

    const auto flat = values(info);

    for (const double hz : { 60.0, 400.0, 2000.0, 8000.0 })
        CHECK(std::abs(measure(flat, hz)) < 0.3);

    auto v = flat;
    v[1] = 12.0f; // bass
    CHECK(measure(v, 50.0) > 9.0);
    CHECK(std::abs(measure(v, 3000.0)) < 1.0);

    v = flat;
    v[4] = -12.0f; // treble
    CHECK(measure(v, 12000.0) < -9.0);
    CHECK(std::abs(measure(v, 200.0)) < 1.0);

    v = flat;
    v[2] = 9.0f; // mid at 800 Hz
    CHECK(measure(v, 800.0) == Catch::Approx(9.0).margin(0.5));

    v = flat;
    v[0] = 200.0f; // low cut
    CHECK(measure(v, 40.0) < -15.0);
    CHECK(std::abs(measure(v, 2000.0)) < 0.5);
}

TEST_CASE("Prance: equal power, sways to both sides, follows the tempo when synced", "[pedals][keys]")
{
    const auto& info = *pedals::find("autoPan");
    auto v = values(info);
    v[0] = 2.0f;   // 2 Hz
    v[2] = 100.0f; // full depth

    auto pedal = make("autoPan");
    const auto out = runSine(*pedal, v, 500.0, 2.0);

    // Power of left + right stays that of the input at every moment.
    const double inputPower = 2.0 * 0.25 * 0.25 / 2.0;

    for (size_t i = 0; i + 480 <= out.left.size(); i += 4800)
    {
        const double power = std::pow(rms(out.left, i, i + 480), 2.0) + std::pow(rms(out.right, i, i + 480), 2.0);
        CHECK(power == Catch::Approx(inputPower).epsilon(0.08));
    }

    // At the swing's peaks one side is nearly silent: a 2 Hz sine peaks at 1/8 s (right) and 3/8 s (left).
    CHECK(rms(out.left, 5520, 6480) < 0.02);
    CHECK(rms(out.right, 17520, 18480) < 0.02);

    // Synced to 1/4 at 120 BPM: one sway per beat = 2 Hz as well, whatever the Rate knob says.
    auto synced = make("autoPan");
    v[0] = 0.1f;
    v[1] = 2.0f; // 1/4
    const auto onBeat = runSine(*synced, v, 500.0, 0.5, 120.0);
    CHECK(rms(onBeat.left, 5520, 6480) < 0.02);
}
