#pragma once

#include "dark/pedals/Pedal.h"
#include "dark/pedals/PedalDsp.h"
#include "dark/util/SpscQueue.h"

#include <array>
#include <bitset>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace dark
{

/**
    A pedalboard for any app: the pedals in the order the player chose, each switched with a crossfade. Dark
    Prowler's, shared; the app brings its own catalog.

    Units: every pedal the app can put on a board is a unit, numbered 0 to numUnits - 1 (the app decides what a
    number means: Dark Prowler uses copy * numPedalTypes + type). The app gives the board a factory that makes the
    pedal of each unit (or null for a number with no pedal).

    Zones: two chains, `pre` and `post`. Dark Prowler and Dark Rumble put one before the amp (mono) and one after
    the cab (stereo); an app without an amp uses one zone only (a layout change then waits for that zone's fade
    alone).
*/

/** At most this many units: the layout stores them as int8, the masks as a bitset. */
inline constexpr int maxBoardUnits = 120;

enum class BoardZone
{
    pre,
    post
};

/** One bit per unit. */
using UnitMask = std::bitset<maxBoardUnits>;

/**
    Which units are on the board, in which zone and in which order. Part of a preset, not automatable. Plain data,
    so it can cross to the audio thread through a lock-free queue.
*/
struct BoardLayout
{
    std::array<std::int8_t, maxBoardUnits> pre {}, post {}; // unit indices
    int numPre = 0, numPost = 0;

    bool contains(int unit) const noexcept;
    std::optional<BoardZone> zoneOf(int unit) const noexcept;

    /** Removes the unit if present, then inserts it into `zone` at `position` (clamped). */
    void place(int unit, BoardZone zone, int position) noexcept;
    void remove(int unit) noexcept;

    std::span<const std::int8_t> zone(BoardZone z) const noexcept
    {
        return z == BoardZone::pre ? std::span<const std::int8_t>(pre.data(), (size_t) numPre)
                                   : std::span<const std::int8_t>(post.data(), (size_t) numPost);
    }

    bool operator==(const BoardLayout& other) const noexcept;
};

/**
    The pedals, run in the order of the current layout.

    - Every pedal is created and prepared up front; pedals off the board are never processed. A bypassed pedal is
      not processed either, except delays and reverb while their trails ring.
    - Bypass: a 10 ms crossfade between the dry and the processed signal. The dry path is delayed by the pedal's
      own latency, so the crossfade never combs and the latency stays the same whether the pedal is on or off.
    - Layout changes (moving, adding, removing pedals) fade the output out in 5 ms, switch, and fade back in.

    Threads: the constructor, prepare() and setLayout() on the message thread; processZone() and fade handling on
    the audio thread.
*/
class Pedalboard
{
public:
    /** Every unit's switch and plain control values (in its pedal's setParameters() order), by unit index. */
    struct Settings
    {
        std::array<std::array<float, Pedal::maxParameters>, maxBoardUnits> values {};
        std::array<bool, maxBoardUnits> on {};
    };

    using Factory = std::function<std::unique_ptr<Pedal>(int unit)>;

    /** `numUnits` at most maxBoardUnits; `factory` makes each unit's pedal (null: no pedal for that number). */
    Pedalboard(int numUnits, const Factory& factory, const BoardLayout& initialLayout = {});
    virtual ~Pedalboard();

    void prepare(double sampleRate, int maxBlockSize);

    /** Message thread. The audio thread switches to it with a short fade. */
    void setLayout(const BoardLayout& layout);
    const BoardLayout& getRequestedLayout() const noexcept { return requestedLayout; }

    /**
        Message thread. Bit u set = unit u is in use (on in some scene, or on now), so its latency is compensated
        and reported. A pedal with latency that is never used costs no latency at all; changing the set fades like
        a layout change.
    */
    void setLatencyCompensated(const UnitMask& mask);
    const UnitMask& getLatencyCompensated() const noexcept { return requestedMask; }

    /** Latency the requested layout adds: the latencies of its compensated pedals. Message thread. */
    int getLatencySamples() const noexcept;

    /** Latency of one unit's pedal (after prepare()). */
    int getUnitLatency(int unit) const noexcept { return pedals[(size_t) unit]->getLatencySamples(); }

    /** Longest tail of the pedals on the requested layout, in seconds. */
    double getTailSeconds() const noexcept;

    /** Audio thread: picks up layout changes. Call once per block, before processing. */
    void beginBlock() noexcept;

    /** Audio thread. One zone's pedals, in place, then that zone's layout-change fade. */
    void processZone(BoardZone zone, float* const* channels, int numChannels, int numSamples, const Settings& settings,
                     const PedalContext& context) noexcept;

    void reset() noexcept;

    int getNumUnits() const noexcept { return numUnits; }

    /** One unit's pedal (null for a number with no pedal). */
    Pedal* unitPedal(int unit) noexcept { return pedals[(size_t) unit].get(); }
    const Pedal* unitPedal(int unit) const noexcept { return pedals[(size_t) unit].get(); }

private:
    struct State
    {
        BoardLayout layout;
        UnitMask compensated;
    };

    struct Slot
    {
        pedal::LinearSmoother mix; // 0 = bypassed, 1 = on
        pedal::DelayLine dryDelay[Pedal::maxChannels];
        bool running = false;      // processed last block (needs a reset when it starts again)
    };

    void runPedal(int unit, float* const* channels, int numChannels, int numSamples, const Settings& settings,
                  const PedalContext& context) noexcept;
    void applyState(const State& state) noexcept;
    bool isCompensated(int unit) const noexcept { return active.compensated[(size_t) unit]; }

    int numUnits = 0;
    std::array<std::unique_ptr<Pedal>, maxBoardUnits> pedals; // by unit index
    std::array<Slot, maxBoardUnits> slots;
    std::array<std::vector<float>, Pedal::maxChannels> dry;

    BoardLayout requestedLayout; // message thread
    UnitMask requestedMask;
    State active;                // audio thread
    SpscQueue<State, 8> states;
    std::optional<State> pending; // audio thread: waiting for the fade-out

    pedal::LinearSmoother preGain, postGain; // layout-change fades at the end of each zone
    bool preUsed = false, postUsed = false;  // the app processes this zone (an app may use one only)
    int maxBlock = 0;
    double sampleRate = 48000.0;
};

} // namespace dark
