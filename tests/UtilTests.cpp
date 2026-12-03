#include "dark/util/SpscQueue.h"
#include "dark/util/SupportFolder.h"
#include "dark/util/TapTempo.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <thread>
#include <vector>

TEST_CASE("TapTempo averages the last intervals and starts again after a pause", "[util]")
{
    dark::TapTempo tap;
    REQUIRE_FALSE(tap.tap(10.0).has_value());
    REQUIRE(*tap.tap(10.5) == Catch::Approx(120.0));
    REQUIRE(*tap.tap(11.0) == Catch::Approx(120.0));
    REQUIRE(*tap.tap(11.6) == Catch::Approx(60.0 * 3 / 1.6));
    REQUIRE_FALSE(tap.tap(20.0).has_value()); // more than 2 s later: a new count
    REQUIRE(*tap.tap(20.25) == Catch::Approx(240.0));
    REQUIRE_FALSE(tap.tap(20.0).has_value()); // time went backwards: a new count

    // Only the last four intervals count.
    dark::TapTempo four;
    double t = 0.0;
    four.tap(t);
    for (int i = 0; i < 4; ++i) four.tap(t += 1.0);  // 60 BPM
    for (int i = 0; i < 3; ++i) four.tap(t += 0.5);
    REQUIRE(*four.tap(t += 0.5) == Catch::Approx(120.0));
}

TEST_CASE("TapTempo limits are the app's", "[util]")
{
    dark::TapTempo tap({ 30.0, 300.0, 2.5 });
    tap.tap(0.0);
    REQUIRE(*tap.tap(2.4) == Catch::Approx(30.0)); // 25 BPM: held at the bottom; 2.4 s is not a pause here
    tap.reset();
    tap.tap(0.0);
    REQUIRE(*tap.tap(0.1) == Catch::Approx(300.0));
}

TEST_CASE("SpscQueue keeps order, says when it is full, and works across threads", "[util]")
{
    dark::SpscQueue<int, 8> queue;
    REQUIRE(queue.isEmpty());

    int pushed = 0;
    while (queue.push(pushed))
        ++pushed;

    REQUIRE(pushed == 7); // one slot is always free
    REQUIRE(queue.size() == 7);

    std::vector<int> out;
    REQUIRE(queue.popAll([&](int v) { out.push_back(v); }) == 7);
    REQUIRE(out == std::vector<int> { 0, 1, 2, 3, 4, 5, 6 });
    REQUIRE_FALSE(queue.pop().has_value());

    dark::SpscQueue<int, 64> shared;
    constexpr int count = 100000;
    std::thread producer([&] {
        for (int i = 0; i < count; ++i)
            while (! shared.push(i))
                std::this_thread::yield();
    });

    int expected = 0;
    bool inOrder = true;

    while (expected < count)
    {
        if (auto v = shared.pop())
            inOrder = inOrder && *v == expected++;
        else
            std::this_thread::yield();
    }

    producer.join();
    REQUIRE(inOrder);
}

//==============================================================================

TEST_CASE("supportFolder: the app's folder in the user's application data", "[util]")
{
    const auto folder = dark::supportFolder("DarkPride");
    CHECK(folder.getFileName() == "DarkPride");

#if JUCE_MAC
    CHECK(folder.getParentDirectory().getFileName() == "Application Support");
#else
    CHECK(folder.getParentDirectory() == juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory));
#endif
}
