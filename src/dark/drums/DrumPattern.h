#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace dark
{

/** The pieces of the drum kit (one lane of the grid each). Saved by name, so the order may change. */
enum class DrumVoice : std::uint8_t
{
    kick,
    snare,
    closedHat,
    openHat,
    ride,
    crash,
    china,
    highTom,
    midTom,
    floorTom
};

inline constexpr int numDrumVoices = 10;

/** How hard a step is hit. */
enum class DrumHit : std::uint8_t
{
    off,
    ghost,
    normal,
    accent
};

/**
    One drum pattern: a bar of groove and a bar of fill on the same grid.

    Plain data with a fixed size, so the audio thread can take a copy without allocating.
    The grid has `beatsPerBar * stepsPerBeat` steps: 2 steps per beat are 8th notes,
    3 are 8th-note triplets (shuffles, 12/8), 4 are 16ths, 6 are 16th-note triplets.
*/
struct DrumPattern
{
    static constexpr int maxBeatsPerBar = 8;
    static constexpr int maxStepsPerBeat = 6;
    static constexpr int maxSteps = maxBeatsPerBar * maxStepsPerBeat;

    enum Part
    {
        groove = 0,
        fill = 1
    };

    using Lane = std::array<DrumHit, maxSteps>;
    using Grid = std::array<Lane, numDrumVoices>;

    int beatsPerBar = 4;
    int stepsPerBeat = 4;
    float swing = 0.0f; // 0 = straight, 1 = the off step a 16th (or 8th) later: 75 % (only for 2 and 4 steps per beat)
    std::array<Grid, 2> parts {};

    int numSteps() const noexcept { return beatsPerBar * stepsPerBeat; }

    DrumHit at(int part, DrumVoice voice, int step) const noexcept { return parts[(size_t) part][(size_t) voice][(size_t) step]; }
    void set(int part, DrumVoice voice, int step, DrumHit hit) noexcept { parts[(size_t) part][(size_t) voice][(size_t) step] = hit; }

    bool partIsEmpty(int part) const noexcept
    {
        for (const auto& lane : parts[(size_t) part])
            for (int s = 0; s < numSteps(); ++s)
                if (lane[(size_t) s] != DrumHit::off)
                    return false;

        return true;
    }

    /**
        A new grid size. Each hit moves to the step nearest its time (two hits landing on one step keep the
        harder); hits past the end of a shorter bar are dropped.
    */
    void resize(int newBeatsPerBar, int newStepsPerBeat) noexcept
    {
        newBeatsPerBar = newBeatsPerBar < 1 ? 1 : newBeatsPerBar > maxBeatsPerBar ? maxBeatsPerBar : newBeatsPerBar;
        newStepsPerBeat = newStepsPerBeat < 1 ? 1 : newStepsPerBeat > maxStepsPerBeat ? maxStepsPerBeat : newStepsPerBeat;
        const auto old = parts;
        const int oldSteps = numSteps();
        const int oldPerBeat = stepsPerBeat;
        beatsPerBar = newBeatsPerBar;
        stepsPerBeat = newStepsPerBeat;
        parts = {};

        for (size_t p = 0; p < parts.size(); ++p)
            for (size_t v = 0; v < (size_t) numDrumVoices; ++v)
                for (int s = 0; s < oldSteps; ++s)
                {
                    const auto hit = old[p][v][(size_t) s];

                    if (hit == DrumHit::off)
                        continue;

                    // Nearest step in the new grid, from the time of the old one (in beats), rounding half up.
                    const int target = (2 * s * newStepsPerBeat + oldPerBeat) / (2 * oldPerBeat);

                    if (target < numSteps() && hit > parts[p][v][(size_t) target])
                        parts[p][v][(size_t) target] = hit;
                }
    }

    bool operator==(const DrumPattern& other) const noexcept
    {
        return beatsPerBar == other.beatsPerBar && stepsPerBeat == other.stepsPerBeat && ! (swing < other.swing)
            && ! (swing > other.swing) && parts == other.parts;
    }
};

} // namespace dark
