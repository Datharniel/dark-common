#pragma once

#include "dark/midi/MidiEvent.h"

#include <array>
#include <cstdint>
#include <optional>

namespace dark
{

/**
    Which incoming messages a footswitch or knob mapping listens to: Program Change, CC or note, a number and a
    channel (or any). Saved as {"type": "pc" | "cc" | "note", "channel", "number"} by both Dark Prowler and Dark Pride.
*/
struct MidiSource
{
    enum class Type : std::uint8_t
    {
        programChange,
        controlChange,
        note
    };

    Type type = Type::programChange;
    std::uint8_t channel = 0; // 1..16, or 0 = any channel
    std::uint8_t number = 0;  // program, CC number or note number

    bool matches(const MidiEvent& event) const noexcept;

    /** Learning a button: any PC, CC (any value) or note (on or off); any channel unless asked. */
    static std::optional<MidiSource> fromEvent(const MidiEvent& event, bool anyChannel = true) noexcept;

    /** Learning from a press only: PC, CC above 0, note-on (any channel). A release is not a press. */
    static std::optional<MidiSource> fromPress(const MidiEvent& event) noexcept;

    /** Learning a knob: any CC (any channel). */
    static std::optional<MidiSource> fromKnob(const MidiEvent& event) noexcept;

    /** "pc", "cc", "note" (as saved) and back. */
    static const char* typeId(Type type) noexcept;
    static Type typeFromId(const juce::String& id, Type fallback) noexcept;

    /** Saves "type", "channel" and "number" into a mapping's JSON object (both apps' files use these keys). */
    void writeTo(juce::DynamicObject& object) const;

    /** Reads them back (a missing or unknown type is `fallback`; numbers are kept in range). */
    static MidiSource readFrom(const juce::var& object, Type fallback);

    /** "PC 3, any channel", "CC 64, channel 2", "Note C3, any channel". */
    juce::String describe(bool programNumbersStartAtOne = false) const;

    bool operator==(const MidiSource&) const = default;
};

/** How a message drives a button (Dark Prowler's four, used by both apps). A press: CC above 0, note-on, any PC. */
enum class SwitchMode : std::uint8_t
{
    anyMessage,  // every message triggers (a footswitch that only ever sends one value; scenes, presets)
    onOff,       // one-shots fire on a press; on/off targets: above 0 = on, 0 = off
    toggleEvery, // every message toggles (latching footswitches)
    togglePress  // toggles only on a press (pedals that send 127 down and 0 up)
};

/** "any", "onOff", "toggleEvery", "togglePress" (as saved) and back. */
const char* switchModeId(SwitchMode mode) noexcept;
SwitchMode switchModeFromId(const juce::String& id, SwitchMode fallback) noexcept;

/** What a mode tells a one-shot target (a scene, Record...) to do with a message: fire or not. */
constexpr bool firesOneShot(SwitchMode mode, bool pressed) noexcept
{
    return mode == SwitchMode::anyMessage || pressed;
}

/** What a mode tells an on/off target (the tuner, mute...) to do with a message. */
struct SwitchChange
{
    bool fire = false; // do something
    int state = -1;    // 1 on, 0 off; -1 toggle
};

constexpr SwitchChange switchChange(SwitchMode mode, bool pressed) noexcept
{
    switch (mode)
    {
        case SwitchMode::onOff: return { true, pressed ? 1 : 0 };
        case SwitchMode::anyMessage:
        case SwitchMode::toggleEvery: return { true, -1 };
        case SwitchMode::togglePress: return { pressed, -1 };
    }

    return {};
}

/**
    The mode a newly learned button gets, from the message that taught it. A controller that only ever sends one
    thing (a PC, or a CC at 0) has everything it sends count; otherwise one-shots fire on the press, and on/off
    targets toggle on the press.
*/
constexpr SwitchMode learnedSwitchMode(bool onOffTarget, const MidiEvent& taughtBy) noexcept
{
    const bool onlyOneValue = taughtBy.type == MidiEvent::Type::programChange
                           || (taughtBy.type == MidiEvent::Type::controlChange && taughtBy.value == 0);

    if (onOffTarget)
        return onlyOneValue ? SwitchMode::toggleEvery : SwitchMode::togglePress;

    return onlyOneValue ? SwitchMode::anyMessage : SwitchMode::onOff;
}

/**
    A knob or expression pedal's position, 0..1, from a CC value: the travel between `heel` and `toe` (either way
    round; a pedal that doesn't reach 0 or 127) stretched to the whole range, then turned over if `invert`.
*/
float pedalPosition(int value, int heel = 0, int toe = 127, bool invert = false) noexcept;

/**
    Some controllers send each press twice: the same message again within `windowMs` is a duplicate. Remembers the
    last `Size` messages it was asked about. Real-time safe.
*/
template <int Size>
class DuplicateFilter
{
public:
    /** True if `event` is a repeat; otherwise remembers it. */
    bool isDuplicate(const MidiEvent& event, double timeMs, double windowMs) noexcept
    {
        for (const auto& r : recent)
            if (timeMs - r.timeMs < windowMs && r.event.type == event.type && r.event.channel == event.channel
                && r.event.number == event.number && r.event.value == event.value)
                return true;

        recent[(size_t) next] = { event, timeMs };
        next = (next + 1) % Size;
        return false;
    }

private:
    struct Recent
    {
        MidiEvent event;
        double timeMs = -1.0e12;
    };

    std::array<Recent, (size_t) Size> recent {};
    int next = 0;
};

} // namespace dark
