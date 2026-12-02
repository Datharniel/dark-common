#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <cstdint>

namespace dark
{

/**
    One MIDI message as the apps see it: plain data, copied between threads by value without allocating.
    (Dark Prowler's monitor and MIDI control, Dark Pride's pedal.)
*/
struct MidiEvent
{
    enum class Type : std::uint8_t
    {
        noteOn,
        noteOff,
        controlChange,
        programChange,
        pitchBend,
        channelPressure,
        polyPressure,
        other
    };

    Type type = Type::other;
    std::uint8_t channel = 0;    // 1..16, or 0 when the message has no channel
    std::uint8_t number = 0;     // note number, CC number or program number (other: the status byte)
    std::uint16_t value = 0;     // velocity, CC value, pressure or 14-bit pitch bend
    std::int64_t sampleTime = 0; // where the app says it happened

    /** Real-time safe. A note-on with velocity 0 is a note-off. */
    static MidiEvent fromMessage(const juce::MidiMessage& message, std::int64_t sampleTime = 0) noexcept;

    /** From raw bytes (1 to 3 of them). Real-time safe. */
    static MidiEvent fromBytes(const std::uint8_t* data, int size, std::int64_t sampleTime = 0) noexcept;

    /** As a footswitch reads it: a note's velocity (0 when released), a CC's value, 127 for a Program Change. */
    int switchValue() const noexcept;

    /** A press: CC above 0, a note-on, any Program Change. */
    bool isPress() const noexcept { return switchValue() > 0; }

    /** Human-readable text for a MIDI monitor. Allocates: message thread only. */
    juce::String describe(bool programNumbersStartAtOne) const;

    bool operator==(const MidiEvent&) const = default;
};

} // namespace dark
