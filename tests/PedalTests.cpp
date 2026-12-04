#include <catch2/catch_test_macros.hpp>

#include "dark/dsp/SafeAudio.h"
#include "dark/pedals/PedalCatalog.h"

#include <cmath>
#include <set>
#include <string>
#include <vector>

using namespace dark;

namespace
{
/** Plucked notes, a different one on each side, so stereo is really stereo. */
std::vector<float> pluck(double rate, double seconds, double note)
{
    std::vector<float> out((size_t) (rate * seconds));

    for (size_t i = 0; i < out.size(); ++i)
    {
        const double t = std::fmod((double) i / rate, 0.5);
        double s = 0.0;

        for (int h = 1; h <= 8; ++h)
            s += std::exp(-t * (2.0 + h)) * std::sin(2.0 * 3.14159265358979 * note * h * t) / h;

        out[i] = (float) (0.4 * std::min(1.0, t / 0.003) * s);
    }

    return out;
}

/** Every pedal of both lists: Dark Prowler's and the keyboard ones. */
std::vector<const PedalInfo*> everyPedal()
{
    std::vector<const PedalInfo*> all;

    for (const auto& info : pedals::catalog())
        all.push_back(&info);

    for (const auto& info : pedals::keyboardCatalog())
        all.push_back(&info);

    return all;
}

std::vector<float> defaultsOf(const PedalInfo& info)
{
    std::vector<float> values(Pedal::maxParameters, 0.0f);

    for (size_t k = 0; k < info.parameters.size(); ++k)
        values[k] = info.parameters[k].defaultValue;

    return values;
}
} // namespace

TEST_CASE("Shared pedals: every one is listed once, with short unique IDs and sane defaults", "[pedals]")
{
    REQUIRE(pedals::catalog().size() == 25);
    REQUIRE(pedals::keyboardCatalog().size() == 3);

    std::set<std::string> keys, ids;
    size_t idCount = 0;

    for (const auto* pedal : everyPedal())
    {
        const auto& info = *pedal;
        INFO(info.key);
        CHECK(keys.insert(info.key).second);
        CHECK(pedals::find(info.key) == &info);
        CHECK(info.make != nullptr);
        CHECK(info.parameters.size() <= (size_t) Pedal::maxParameters);

        ids.insert(info.onId);
        ++idCount;
        CHECK(std::string(info.onId).size() <= 31);

        for (const auto& spec : info.parameters)
        {
            INFO(spec.id);
            ids.insert(spec.id);
            ++idCount;
            CHECK(std::string(spec.id).size() <= 31);
            CHECK(spec.defaultValue >= spec.minimum);
            CHECK(spec.defaultValue <= spec.maximum);

            if (spec.kind == PedalParameterSpec::Kind::choice)
                CHECK((int) spec.choices.size() == (int) spec.maximum + 1);
        }
    }

    CHECK(ids.size() == idCount);
    CHECK(pedals::find("capture") == nullptr); // Dark Prowler's own
    CHECK(pedals::find("nothing") == nullptr);
}

TEST_CASE("Shared pedals: mono and stereo, any rate, any block size: finite and bounded", "[pedals][safety]")
{
    for (const auto* pedalInfo : everyPedal())
    {
        const auto& info = *pedalInfo;
        for (const double rate : { 44100.0, 96000.0 })
        {
            for (const int channels : { 1, 2 })
            {
                INFO(info.key << " at " << rate << " Hz, " << channels << " channel(s)");
                auto pedal = info.make();
                pedal->prepare(rate, 4096);
                pedal->reset();
                pedal->setActive(true);

                auto left = pluck(rate, 1.5, 82.4);
                auto right = pluck(rate, 1.5, 110.0);
                const auto values = defaultsOf(info);
                const int blocks[] { 16, 4096, 100, 1, 777 };
                size_t offset = 0, index = 0;

                while (offset < left.size())
                {
                    const int n = (int) std::min<size_t>((size_t) blocks[index++ % 5], left.size() - offset);
                    PedalContext context;
                    context.cleanInput = left.data() + offset;
                    pedal->setParameters(values.data());
                    float* pointers[] { left.data() + offset, right.data() + offset };
                    pedal->process(pointers, channels, n, context);
                    offset += (size_t) n;
                }

                float peak = 0.0f;

                for (size_t i = 0; i < left.size(); ++i)
                {
                    REQUIRE(isFinite(left[i]));
                    REQUIRE(isFinite(right[i]));
                    peak = std::max({ peak, std::abs(left[i]), channels == 2 ? std::abs(right[i]) : 0.0f });
                }

                CHECK(peak < 4.0f); // the output guard in each app clamps; nothing here should run away
            }
        }
    }
}

TEST_CASE("Shared pedals with trails ring on when switched off, then finish", "[pedals]")
{
    for (const auto* pedalInfo : everyPedal())
    {
        const auto& info = *pedalInfo;
        auto pedal = info.make();

        if (! pedal->hasTrails())
            continue;

        INFO(info.key);
        constexpr double rate = 48000.0;
        pedal->prepare(rate, 512);
        pedal->reset();
        pedal->setActive(true);

        const auto values = defaultsOf(info);
        auto left = pluck(rate, 0.5, 196.0);
        auto right = left;

        auto run = [&](std::vector<float>& l, std::vector<float>& r)
        {
            for (size_t offset = 0; offset < l.size(); offset += 512)
            {
                const int n = (int) std::min<size_t>(512, l.size() - offset);
                PedalContext context;
                context.cleanInput = l.data() + offset;
                pedal->setParameters(values.data());
                float* pointers[] { l.data() + offset, r.data() + offset };
                pedal->process(pointers, 2, n, context);
            }
        };

        run(left, right);
        pedal->setActive(false);

        std::vector<float> tail((size_t) (rate * 0.25), 0.0f), tailRight = tail;
        run(tail, tailRight);
        float ringing = 0.0f;

        for (const auto sample : tail)
            ringing = std::max(ringing, std::abs(sample));

        CHECK(ringing > 1.0e-4f); // the tail goes on after the switch

        // Then, within its own tail length (plus a second), it says it has finished.
        std::vector<float> silence((size_t) rate, 0.0f), silenceRight = silence;
        const int seconds = (int) std::ceil(pedal->getTailSeconds()) + 1;

        for (int s = 0; s < seconds && ! pedal->isFinished(); ++s)
            run(silence, silenceRight);

        CHECK(pedal->isFinished());
    }
}
