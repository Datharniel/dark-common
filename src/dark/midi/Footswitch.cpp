#include "dark/midi/Footswitch.h"

#include <algorithm>

namespace dark
{

bool MidiSource::matches(const MidiEvent& event) const noexcept
{
    if (event.number != number || (channel != 0 && event.channel != channel))
        return false;

    switch (type)
    {
        case Type::programChange: return event.type == MidiEvent::Type::programChange;
        case Type::controlChange: return event.type == MidiEvent::Type::controlChange;
        case Type::note: return event.type == MidiEvent::Type::noteOn || event.type == MidiEvent::Type::noteOff;
    }

    return false;
}

std::optional<MidiSource> MidiSource::fromEvent(const MidiEvent& event, bool anyChannel) noexcept
{
    MidiSource source;
    source.channel = anyChannel ? 0 : event.channel;
    source.number = event.number;

    switch (event.type)
    {
        case MidiEvent::Type::programChange: source.type = Type::programChange; return source;
        case MidiEvent::Type::controlChange: source.type = Type::controlChange; return source;
        case MidiEvent::Type::noteOn:
        case MidiEvent::Type::noteOff: source.type = Type::note; return source;
        case MidiEvent::Type::pitchBend:
        case MidiEvent::Type::channelPressure:
        case MidiEvent::Type::polyPressure:
        case MidiEvent::Type::other: break;
    }

    return std::nullopt;
}

std::optional<MidiSource> MidiSource::fromPress(const MidiEvent& event) noexcept
{
    if (event.type == MidiEvent::Type::noteOff || (event.type == MidiEvent::Type::controlChange && event.value == 0))
        return std::nullopt; // a release: wait for the press

    return fromEvent(event, true);
}

std::optional<MidiSource> MidiSource::fromKnob(const MidiEvent& event) noexcept
{
    if (event.type != MidiEvent::Type::controlChange)
        return std::nullopt;

    return fromEvent(event, true);
}

const char* MidiSource::typeId(Type type) noexcept
{
    switch (type)
    {
        case Type::programChange: return "pc";
        case Type::controlChange: return "cc";
        case Type::note: return "note";
    }

    return "pc";
}

MidiSource::Type MidiSource::typeFromId(const juce::String& id, Type fallback) noexcept
{
    for (auto t : { Type::programChange, Type::controlChange, Type::note })
        if (id == typeId(t))
            return t;

    return fallback;
}

void MidiSource::writeTo(juce::DynamicObject& object) const
{
    object.setProperty("type", typeId(type));
    object.setProperty("channel", (int) channel);
    object.setProperty("number", (int) number);
}

MidiSource MidiSource::readFrom(const juce::var& object, Type fallback)
{
    MidiSource s;
    s.type = typeFromId(object.getProperty("type", {}).toString(), fallback);
    s.channel = (std::uint8_t) juce::jlimit(0, 16, (int) object.getProperty("channel", 0));
    s.number = (std::uint8_t) juce::jlimit(0, 127, (int) object.getProperty("number", 0));
    return s;
}

juce::String MidiSource::describe(bool programNumbersStartAtOne) const
{
    juce::String text;

    switch (type)
    {
        case Type::programChange: text = "PC " + juce::String(number + (programNumbersStartAtOne ? 1 : 0)); break;
        case Type::controlChange: text = "CC " + juce::String(number); break;
        case Type::note: text = "Note " + juce::MidiMessage::getMidiNoteName(number, true, true, 4); break;
    }

    return text + (channel == 0 ? ", any channel" : ", channel " + juce::String(channel));
}

//==============================================================================
const char* switchModeId(SwitchMode mode) noexcept
{
    switch (mode)
    {
        case SwitchMode::anyMessage: return "any";
        case SwitchMode::onOff: return "onOff";
        case SwitchMode::toggleEvery: return "toggleEvery";
        case SwitchMode::togglePress: return "togglePress";
    }

    return "any";
}

SwitchMode switchModeFromId(const juce::String& id, SwitchMode fallback) noexcept
{
    for (auto m : { SwitchMode::anyMessage, SwitchMode::onOff, SwitchMode::toggleEvery, SwitchMode::togglePress })
        if (id == switchModeId(m))
            return m;

    return fallback;
}

float pedalPosition(int value, int heel, int toe, bool invert) noexcept
{
    const float position = heel == toe ? (float) value / 127.0f
                                       : std::clamp(((float) value - (float) heel) / ((float) toe - (float) heel), 0.0f, 1.0f);
    return invert ? 1.0f - position : position;
}

} // namespace dark
