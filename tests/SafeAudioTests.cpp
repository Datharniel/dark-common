#include "dark/dsp/SafeAudio.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <limits>

TEST_CASE("OutputGuard leaves normal audio untouched", "[dsp][guard]")
{
    dark::OutputGuard guard;
    std::array<float, 5> samples { 0.0f, 0.25f, -0.5f, 0.9f, -0.9f };
    const auto original = samples;

    REQUIRE_FALSE(guard.process(samples.data(), (int) samples.size()));
    REQUIRE(samples == original);
}

TEST_CASE("OutputGuard clamps samples above the ceiling", "[dsp][guard]")
{
    dark::OutputGuard guard;
    std::array<float, 4> samples { 2.0f, -3.0f, 1.0f, -1.0f };

    REQUIRE_FALSE(guard.process(samples.data(), (int) samples.size()));

    for (auto s : samples)
        REQUIRE(std::abs(s) <= dark::OutputGuard::defaultCeiling);

    REQUIRE(samples[0] == dark::OutputGuard::defaultCeiling);
    REQUIRE(samples[1] == -dark::OutputGuard::defaultCeiling);
}

TEST_CASE("OutputGuard silences a block that contains NaN or infinity", "[dsp][guard]")
{
    dark::OutputGuard guard;

    for (const float bad : { std::numeric_limits<float>::quiet_NaN(),
                             std::numeric_limits<float>::infinity(),
                             -std::numeric_limits<float>::infinity() })
    {
        std::array<float, 6> samples { 0.1f, 0.2f, 0.3f, bad, 0.5f, 0.6f };

        REQUIRE(guard.process(samples.data(), (int) samples.size()));

        for (auto s : samples)
            REQUIRE(s == 0.0f);
    }
}

TEST_CASE("OutputGuard handles empty blocks", "[dsp][guard]")
{
    dark::OutputGuard guard;
    REQUIRE_FALSE(guard.process(nullptr, 0));
}

TEST_CASE("isFinite and sanitise: NaN and infinity become silence, the rest is untouched", "[dsp][guard]")
{
    const auto inf = std::numeric_limits<float>::infinity();
    const auto nan = std::numeric_limits<float>::quiet_NaN();

    CHECK(dark::isFinite(0.0f));
    CHECK(dark::isFinite(-3.0e38f));
    CHECK(dark::isFinite(std::numeric_limits<float>::denorm_min()));
    CHECK_FALSE(dark::isFinite(inf));
    CHECK_FALSE(dark::isFinite(-inf));
    CHECK_FALSE(dark::isFinite(nan));

    std::array<float, 6> samples { 0.5f, nan, -0.25f, inf, -inf, 2.0f };
    CHECK(dark::sanitise(samples.data(), (int) samples.size()) == 3);
    CHECK(samples == std::array<float, 6> { 0.5f, 0.0f, -0.25f, 0.0f, 0.0f, 2.0f });
    CHECK(dark::sanitise(samples.data(), (int) samples.size()) == 0);
}
