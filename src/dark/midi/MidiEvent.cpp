#include "dark/midi/MidiEvent.h"

namespace dark
{

MidiEvent MidiEvent::fromMessage(const juce::MidiMessage& message, std::int64_t sampleTime) noexcept
{
    return fromBytes(message.getRawData(), message.getRawDataSize(), sampleTime);
}

MidiEvent MidiEvent::fromBytes(const std::uint8_t* data, int size, std::int64_t sampleTime) noexcept
{
    MidiEvent event;
    event.sampleTime = sampleTime;

    if (data == nullptr || size < 1)
        return event;

    const auto status = data[0];
    const auto a = size > 1 ? (std::uint8_t) (data[1] & 0x7f) : (std::uint8_t) 0;
    const auto b = size > 2 ? (std::uint8_t) (data[2] & 0x7f) : (std::uint8_t) 0;

    if (status < 0x80 || status >= 0xf0)
    {
        event.number = status;
        return event; // system messages (and junk): no channel
    }

    event.channel = (std::uint8_t) ((status & 0x0f) + 1);

    switch (status & 0xf0)
    {
        case 0x90:
            event.type = b > 0 ? Type::noteOn : Type::noteOff;
            event.number = a;
            event.value = b;
            break;
        case 0x80:
            event.type = Type::noteOff;
            event.number = a;
            event.value = b;
            break;
        case 0xb0:
            event.type = Type::controlChange;
            event.number = a;
            event.value = b;
            break;
        case 0xc0:
            event.type = Type::programChange;
            event.number = a;
            break;
        case 0xe0:
            event.type = Type::pitchBend;
            event.value = (std::uint16_t) (a | (b << 7));
            break;
        case 0xd0:
            event.type = Type::channelPressure;
            event.value = a;
            break;
        case 0xa0:
            event.type = Type::polyPressure;
            event.number = a;
            event.value = b;
            break;
        default:
            break;
    }

    return event;
}

int MidiEvent::switchValue() const noexcept
{
    switch (type)
    {
        case Type::noteOff: return 0;
        case Type::programChange: return 127;
        case Type::noteOn:
        case Type::controlChange: return value;
        case Type::pitchBend:
        case Type::channelPressure:
        case Type::polyPressure:
        case Type::other: break;
    }

    return 0;
}

juce::String MidiEvent::describe(bool programNumbersStartAtOne) const
{
    const juce::String channelText = channel > 0 ? "  ch " + juce::String(channel) : juce::String();

    switch (type)
    {
        case Type::noteOn:
            return "Note On   " + juce::MidiMessage::getMidiNoteName(number, true, true, 4)
                   + " (" + juce::String(number) + ")  vel " + juce::String(value) + channelText;

        case Type::noteOff:
            return "Note Off  " + juce::MidiMessage::getMidiNoteName(number, true, true, 4)
                   + " (" + juce::String(number) + ")  vel " + juce::String(value) + channelText;

        case Type::controlChange:
            return "CC        " + juce::String(number) + " = " + juce::String(value) + channelText;

        case Type::programChange:
            return "Program   " + juce::String(number + (programNumbersStartAtOne ? 1 : 0)) + channelText;

        case Type::pitchBend:
            return "Pitch     " + juce::String(value) + channelText;

        case Type::channelPressure:
            return "Pressure  " + juce::String(value) + channelText;

        case Type::polyPressure:
            return "Poly Pres " + juce::String(number) + " = " + juce::String(value) + channelText;

        case Type::other:
            break;
    }

    return "Other     status 0x" + juce::String::toHexString((int) number).toUpperCase();
}

} // namespace dark
