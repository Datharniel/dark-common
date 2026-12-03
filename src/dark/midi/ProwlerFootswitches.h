#pragma once

#include "dark/midi/Footswitch.h"

#include <vector>

namespace dark::prowler
{

/**
    Dark Prowler's global footswitches, as other apps read them from its Settings.json (the "midi" object's
    "mappings"). Dark Pride imports the looper's and Tap's, so the same buttons work in both.

    Dark Prowler writes these target names (targetId) and the other apps read them back (readFootswitches): both go
    through here, so renaming one breaks a test, not someone's pedalboard.
*/
enum class Target : std::uint8_t
{
    tapTempo,
    looperRecord, // the looper's one footswitch: record, play, overdub
    looperStop,
    looperUndo,
    looperClear,
    drumsStartStop,
    drumsFill
};

/** The name saved in a mapping's "target" ("tapTempo", "looperRecord", ...). */
const char* targetId(Target target) noexcept;

/** And back; nothing for a target that isn't shared (scenes, presets, knobs, the tuner...). */
std::optional<Target> targetFromId(const juce::String& id) noexcept;

struct Footswitch
{
    MidiSource source;
    Target target = Target::tapTempo;
    SwitchMode mode = SwitchMode::anyMessage;
    bool invert = false;

    bool operator==(const Footswitch&) const = default;
};

/** Dark Prowler's Settings.json: in its support folder ("DarkProwler"). */
juce::File settingsFile();

/** The shared footswitches in a parsed Settings.json, in its order; the other mappings are left out. */
std::vector<Footswitch> readFootswitches(const juce::var& settings);

} // namespace dark::prowler
