#include <catch2/catch_test_macros.hpp>

#include "dark/dsp/SafeAudio.h"
#include "dark/pedals/PedalCatalog.h"
#include "dark/pedals/Pedalboard.h"

#include <cmath>
#include <string>
#include <vector>

using namespace dark;

namespace
{
constexpr double rate = 48000.0;
constexpr int block = 128;

/** A small app's catalog: four shared pedals, unit = their index here. */
const char* const toyKeys[] { "overdrive", "chorus", "digitalDelay", "tremolo" };
constexpr int overdrive = 0, chorus = 1, delay = 2, tremolo = 3;

Pedalboard makeBoard(const BoardLayout& layout = {})
{
    return Pedalboard(4, [](int unit) { return pedals::find(toyKeys[unit])->make(); }, layout);
}

Pedalboard::Settings toySettings()
{
    Pedalboard::Settings settings;

    for (int u = 0; u < 4; ++u)
    {
        const auto& info = *pedals::find(toyKeys[u]);

        for (size_t k = 0; k < info.parameters.size(); ++k)
            settings.values[(size_t) u][k] = info.parameters[k].defaultValue;
    }

    return settings;
}

std::vector<float> sine(size_t length, double frequency, float amplitude)
{
    std::vector<float> out(length);

    for (size_t i = 0; i < length; ++i)
        out[i] = amplitude * (float) std::sin(2.0 * 3.14159265358979 * frequency * (double) i / rate);

    return out;
}

/** Runs the post zone in blocks; `change` is called before each block with its first sample's index. */
template <typename Change>
void run(Pedalboard& board, std::vector<float>& left, std::vector<float>& right, Pedalboard::Settings& settings,
         Change change)
{
    for (size_t offset = 0; offset < left.size(); offset += block)
    {
        const int n = (int) std::min<size_t>(block, left.size() - offset);
        change(offset);
        board.beginBlock();
        float* channels[] { left.data() + offset, right.data() + offset };
        board.processZone(BoardZone::post, channels, 2, n, settings, {});
    }
}

float largestStep(const std::vector<float>& x, size_t from, size_t to)
{
    float step = 0.0f;

    for (size_t i = from + 1; i < to; ++i)
        step = std::max(step, std::abs(x[i] - x[i - 1]));

    return step;
}
} // namespace

TEST_CASE("Board layout: place, move, remove, zones and order", "[pedals][board]")
{
    BoardLayout layout;
    layout.place(chorus, BoardZone::post, 0);
    layout.place(delay, BoardZone::post, 99); // clamped: at the end
    layout.place(overdrive, BoardZone::pre, 0);
    layout.place(tremolo, BoardZone::post, 1); // between chorus and delay

    REQUIRE(layout.numPre == 1);
    REQUIRE(layout.numPost == 3);
    CHECK(layout.zone(BoardZone::post)[1] == tremolo);
    CHECK(layout.zoneOf(overdrive) == BoardZone::pre);

    layout.place(overdrive, BoardZone::post, 0); // moved, not duplicated
    CHECK(layout.numPre == 0);
    CHECK(layout.zone(BoardZone::post)[0] == overdrive);

    layout.remove(tremolo);
    CHECK_FALSE(layout.contains(tremolo));
    CHECK(layout.numPost == 3);

    layout.place(-1, BoardZone::post, 0);             // not a unit
    layout.place(maxBoardUnits, BoardZone::post, 0); // nor this
    CHECK(layout.numPost == 3);

    auto copy = layout;
    CHECK(copy == layout);
    copy.place(chorus, BoardZone::post, 0);
    CHECK_FALSE(copy == layout);
}

TEST_CASE("Board: pedals off or off the board leave the signal untouched", "[pedals][board]")
{
    BoardLayout layout;
    layout.place(overdrive, BoardZone::post, 0);
    layout.place(chorus, BoardZone::post, 1);

    auto board = makeBoard(layout);
    board.prepare(rate, block);
    auto settings = toySettings(); // every switch off

    const auto input = sine(24000, 220.0, 0.5f);
    auto left = input, right = input;
    run(board, left, right, settings, [](size_t) {});

    CHECK(left == input);
    CHECK(right == input);
}

TEST_CASE("Board: a switch crossfades (no click), and the pedal really runs when on", "[pedals][board]")
{
    BoardLayout layout;
    layout.place(tremolo, BoardZone::post, 0);

    auto board = makeBoard(layout);
    board.prepare(rate, block);
    auto settings = toySettings();
    settings.values[(size_t) tremolo][1] = 100.0f; // full depth: clearly audible

    const auto input = sine(48000, 220.0, 0.5f);
    auto left = input, right = input;
    run(board, left, right, settings, [&](size_t offset) { settings.on[(size_t) tremolo] = offset >= 12000 && offset < 36000; });

    // A 220 Hz sine at 0.5 moves at most 0.0144 per sample; the switches and the tremolo add little to that.
    CHECK(largestStep(left, 0, left.size()) < 0.03f);

    float difference = 0.0f;
    for (size_t i = 14000; i < 34000; ++i)
        difference = std::max(difference, std::abs(left[i] - input[i]));

    CHECK(difference > 0.1f);                                         // on: the tremolo works
    CHECK(std::equal(left.begin() + 38000, left.end(), input.begin() + 38000)); // off again: untouched
}

TEST_CASE("Board: a layout change fades out, switches and fades back in", "[pedals][board]")
{
    auto board = makeBoard();
    board.prepare(rate, block);
    auto settings = toySettings();
    settings.on[(size_t) overdrive] = true;

    const auto input = sine(48000, 220.0, 0.3f);
    auto left = input, right = input;
    BoardLayout withDrive;
    withDrive.place(overdrive, BoardZone::post, 0);

    run(board, left, right, settings, [&](size_t offset) {
        if (offset == 12032)
            board.setLayout(withDrive);
    });

    CHECK(board.getRequestedLayout() == withDrive);
    CHECK(std::equal(left.begin(), left.begin() + 12032, input.begin())); // before: untouched
    CHECK(largestStep(left, 11000, 14000) < 0.05f);                        // the switch: faded, no click

    float difference = 0.0f;
    for (size_t i = 20000; i < 48000; ++i)
        difference = std::max(difference, std::abs(left[i] - input[i]));

    CHECK(difference > 0.05f); // after: the drive plays
}

TEST_CASE("Board: latency is reported only for compensated pedals, and the dry path is delayed to match", "[pedals][board]")
{
    BoardLayout layout;
    layout.place(overdrive, BoardZone::post, 0); // oversampled: has latency

    auto board = makeBoard(layout);
    board.prepare(rate, block);
    const int latency = board.getUnitLatency(overdrive);
    REQUIRE(latency > 0);
    CHECK(board.getLatencySamples() == 0); // not compensated: costs nothing

    UnitMask mask;
    mask.set((size_t) overdrive);
    board.setLatencyCompensated(mask);
    CHECK(board.getLatencySamples() == latency);

    // Bypassed but compensated: the signal comes out exactly `latency` samples late.
    auto settings = toySettings();
    std::vector<float> left(4800, 0.0f), right(4800, 0.0f);
    left[1000] = right[1000] = 1.0f;
    run(board, left, right, settings, [](size_t) {});

    CHECK(left[(size_t) (1000 + latency)] == 1.0f);
    CHECK(right[(size_t) (1000 + latency)] == 1.0f);
}

TEST_CASE("Board: trails ring on after a delay is switched off", "[pedals][board]")
{
    BoardLayout layout;
    layout.place(delay, BoardZone::post, 0);

    auto board = makeBoard(layout);
    board.prepare(rate, block);
    auto settings = toySettings();

    auto left = sine(96000, 330.0, 0.4f);
    std::fill(left.begin() + 24000, left.end(), 0.0f); // half a second of tone, then silence
    auto right = left;

    run(board, left, right, settings, [&](size_t offset) { settings.on[(size_t) delay] = offset < 24000; });

    float tail = 0.0f;
    for (size_t i = 30000; i < 60000; ++i)
        tail = std::max(tail, std::abs(left[i]));

    CHECK(tail > 0.01f); // the echoes go on after the switch went off

    for (const auto sample : left)
        REQUIRE(isFinite(sample));
}

TEST_CASE("Board: a unit with no pedal is skipped", "[pedals][board]")
{
    Pedalboard board(3, [](int unit) { return unit == 1 ? nullptr : pedals::find("chorus")->make(); });
    BoardLayout layout;
    layout.place(1, BoardZone::post, 0);
    board.setLayout(layout);
    board.prepare(rate, block);

    CHECK(board.unitPedal(1) == nullptr);
    CHECK(board.getLatencySamples() == 0);
    CHECK(board.getTailSeconds() == 0.0);

    Pedalboard::Settings settings;
    settings.on[1] = true;
    const auto input = sine(4800, 220.0, 0.5f);
    auto left = input, right = input;
    run(board, left, right, settings, [](size_t) {});
    CHECK(left == input);
}
