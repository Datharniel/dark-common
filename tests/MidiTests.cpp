#include "dark/midi/Footswitch.h"
#include "dark/midi/MidiEvent.h"
#include "dark/midi/ProwlerFootswitches.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using dark::MidiEvent;
using dark::MidiSource;
using dark::SwitchMode;

namespace
{
MidiEvent bytes(std::uint8_t a, std::uint8_t b, std::uint8_t c)
{
    const std::uint8_t data[] { a, b, c };
    return MidiEvent::fromBytes(data, (a & 0xf0) == 0xc0 || (a & 0xf0) == 0xd0 ? 2 : 3);
}
} // namespace

TEST_CASE("MidiEvent decodes channel messages", "[midi]")
{
    SECTION("Program Change keeps the 0-based number")
    {
        const auto e = MidiEvent::fromMessage(juce::MidiMessage::programChange(1, 0), 10);
        REQUIRE(e.type == MidiEvent::Type::programChange);
        REQUIRE(e.channel == 1);
        REQUIRE(e.number == 0);
        REQUIRE(e.sampleTime == 10);
        REQUIRE(e.switchValue() == 127);
        REQUIRE(e.describe(false).contains("Program   0"));
        REQUIRE(e.describe(true).contains("Program   1"));
    }

    SECTION("Control Change with value 0 is kept as a CC (a release)")
    {
        const auto e = MidiEvent::fromMessage(juce::MidiMessage::controllerEvent(16, 24, 0), 0);
        REQUIRE(e.type == MidiEvent::Type::controlChange);
        REQUIRE(e.channel == 16);
        REQUIRE(e.number == 24);
        REQUIRE(e.value == 0);
        REQUIRE_FALSE(e.isPress());
    }

    SECTION("Note On and Note Off")
    {
        const auto on = MidiEvent::fromMessage(juce::MidiMessage::noteOn(3, 28, (juce::uint8) 100), 0);
        REQUIRE(on.type == MidiEvent::Type::noteOn);
        REQUIRE(on.channel == 3);
        REQUIRE(on.number == 28);
        REQUIRE(on.value == 100);
        REQUIRE(on.isPress());

        const auto off = MidiEvent::fromMessage(juce::MidiMessage::noteOff(3, 28), 0);
        REQUIRE(off.type == MidiEvent::Type::noteOff);
        REQUIRE_FALSE(off.isPress());

        // Note On with velocity 0 means Note Off.
        const auto zero = MidiEvent::fromMessage(juce::MidiMessage::noteOn(3, 28, (juce::uint8) 0), 0);
        REQUIRE(zero.type == MidiEvent::Type::noteOff);
    }

    SECTION("Pitch bend keeps the 14-bit value; pressure and aftertouch")
    {
        REQUIRE(MidiEvent::fromMessage(juce::MidiMessage::pitchWheel(1, 16383), 0).value == 16383);
        REQUIRE(MidiEvent::fromMessage(juce::MidiMessage::pitchWheel(1, 8192), 0).value == 8192);
        const auto pressure = MidiEvent::fromMessage(juce::MidiMessage::channelPressureChange(2, 77), 0);
        REQUIRE(pressure.type == MidiEvent::Type::channelPressure);
        REQUIRE(pressure.value == 77);
        const auto poly = MidiEvent::fromMessage(juce::MidiMessage::aftertouchChange(2, 60, 33), 0);
        REQUIRE(poly.type == MidiEvent::Type::polyPressure);
        REQUIRE(poly.number == 60);
        REQUIRE(poly.value == 33);
    }

    SECTION("System messages have no channel")
    {
        const auto clock = MidiEvent::fromMessage(juce::MidiMessage::midiClock(), 0);
        REQUIRE(clock.type == MidiEvent::Type::other);
        REQUIRE(clock.channel == 0);
        REQUIRE(clock.number == 0xf8);
    }

    SECTION("Raw bytes decode the same as JUCE's messages")
    {
        REQUIRE(bytes(0xb4, 11, 90) == MidiEvent::fromMessage(juce::MidiMessage::controllerEvent(5, 11, 90)));
        REQUIRE(bytes(0x92, 40, 0) == MidiEvent::fromMessage(juce::MidiMessage::noteOn(3, 40, (juce::uint8) 0)));
        REQUIRE(bytes(0xcf, 7, 0) == MidiEvent::fromMessage(juce::MidiMessage::programChange(16, 7)));
        REQUIRE(MidiEvent::fromBytes(nullptr, 0).type == MidiEvent::Type::other);
    }
}

TEST_CASE("MidiSource: matching, learning and saving", "[midi]")
{
    MidiSource cc { MidiSource::Type::controlChange, 0, 20 };
    CHECK(cc.matches(bytes(0xb0, 20, 127)));
    CHECK(cc.matches(bytes(0xb9, 20, 0)));    // any channel, any value
    CHECK_FALSE(cc.matches(bytes(0xb0, 21, 127)));
    CHECK_FALSE(cc.matches(bytes(0x90, 20, 127)));

    MidiSource note { MidiSource::Type::note, 2, 36 };
    CHECK(note.matches(bytes(0x91, 36, 100)));
    CHECK(note.matches(bytes(0x81, 36, 0)));
    CHECK_FALSE(note.matches(bytes(0x90, 36, 100))); // channel 1, not 2

    MidiSource pc { MidiSource::Type::programChange, 0, 3 };
    CHECK(pc.matches(bytes(0xc0, 3, 0)));
    CHECK_FALSE(pc.matches(bytes(0xb0, 3, 127)));

    // Learning.
    CHECK(MidiSource::fromEvent(bytes(0x81, 36, 0)) == MidiSource { MidiSource::Type::note, 0, 36 });
    CHECK(MidiSource::fromEvent(bytes(0x91, 36, 9), false) == MidiSource { MidiSource::Type::note, 2, 36 });
    CHECK_FALSE(MidiSource::fromEvent(bytes(0xe0, 0, 64)).has_value());
    CHECK_FALSE(MidiSource::fromPress(bytes(0xb0, 20, 0)).has_value()); // a release
    CHECK_FALSE(MidiSource::fromPress(bytes(0x80, 20, 0)).has_value());
    CHECK(MidiSource::fromPress(bytes(0xb0, 20, 127)) == cc);
    CHECK(MidiSource::fromKnob(bytes(0xb3, 7, 0)) == MidiSource { MidiSource::Type::controlChange, 0, 7 });
    CHECK_FALSE(MidiSource::fromKnob(bytes(0x90, 7, 10)).has_value());

    // Names, as saved.
    for (auto t : { MidiSource::Type::programChange, MidiSource::Type::controlChange, MidiSource::Type::note })
        CHECK(MidiSource::typeFromId(MidiSource::typeId(t), MidiSource::Type::note) == t);

    CHECK(MidiSource::typeFromId("junk", MidiSource::Type::controlChange) == MidiSource::Type::controlChange);

    for (const auto& source : { cc, note, pc })
    {
        auto* object = new juce::DynamicObject();
        source.writeTo(*object);
        const juce::var saved(object);
        CHECK(MidiSource::readFrom(juce::JSON::parse(juce::JSON::toString(saved)), MidiSource::Type::note) == source);
    }

    const auto junk = MidiSource::readFrom(juce::JSON::parse(R"({"type": "x", "channel": 40, "number": 300})"), MidiSource::Type::controlChange);
    CHECK(junk == MidiSource { MidiSource::Type::controlChange, 16, 127 });
    CHECK(pc.describe() == "PC 3, any channel");
    CHECK(pc.describe(true) == "PC 4, any channel");
    CHECK(note.describe() == "Note C2, channel 2");
}

TEST_CASE("Switch modes: what a press or a release does", "[midi]")
{
    for (auto m : { SwitchMode::anyMessage, SwitchMode::onOff, SwitchMode::toggleEvery, SwitchMode::togglePress })
        CHECK(dark::switchModeFromId(dark::switchModeId(m), SwitchMode::onOff) == m);

    CHECK(dark::switchModeFromId("nope", SwitchMode::togglePress) == SwitchMode::togglePress);

    // One-shots.
    CHECK(dark::firesOneShot(SwitchMode::anyMessage, false));
    CHECK(dark::firesOneShot(SwitchMode::onOff, true));
    CHECK_FALSE(dark::firesOneShot(SwitchMode::onOff, false));
    CHECK_FALSE(dark::firesOneShot(SwitchMode::togglePress, false));

    // On/off targets.
    CHECK(dark::switchChange(SwitchMode::onOff, true).state == 1);
    CHECK(dark::switchChange(SwitchMode::onOff, false).state == 0);
    CHECK(dark::switchChange(SwitchMode::onOff, false).fire);
    CHECK(dark::switchChange(SwitchMode::toggleEvery, false).fire);
    CHECK(dark::switchChange(SwitchMode::toggleEvery, false).state == -1);
    CHECK(dark::switchChange(SwitchMode::anyMessage, false).fire);
    CHECK(dark::switchChange(SwitchMode::togglePress, true).fire);
    CHECK_FALSE(dark::switchChange(SwitchMode::togglePress, false).fire);

    // What a learned button starts as.
    CHECK(dark::learnedSwitchMode(false, bytes(0xb0, 20, 127)) == SwitchMode::onOff);
    CHECK(dark::learnedSwitchMode(false, bytes(0xb0, 20, 0)) == SwitchMode::anyMessage);
    CHECK(dark::learnedSwitchMode(false, bytes(0xc0, 1, 0)) == SwitchMode::anyMessage);
    CHECK(dark::learnedSwitchMode(true, bytes(0x90, 60, 99)) == SwitchMode::togglePress);
    CHECK(dark::learnedSwitchMode(true, bytes(0xc0, 1, 0)) == SwitchMode::toggleEvery);
}

TEST_CASE("pedalPosition: the calibrated travel, either way round, inverted", "[midi]")
{
    CHECK(dark::pedalPosition(0) == 0.0f);
    CHECK(dark::pedalPosition(127) == 1.0f);
    CHECK(dark::pedalPosition(127, 0, 127, true) == 0.0f);
    CHECK(dark::pedalPosition(10, 10, 110) == 0.0f);
    CHECK(dark::pedalPosition(60, 10, 110) == Catch::Approx(0.5f));
    CHECK(dark::pedalPosition(5, 10, 110) == 0.0f);    // below the heel
    CHECK(dark::pedalPosition(120, 10, 110) == 1.0f);  // past the toe
    CHECK(dark::pedalPosition(110, 110, 10) == 0.0f);  // a pedal that runs backwards
    CHECK(dark::pedalPosition(10, 110, 10) == 1.0f);
    CHECK(dark::pedalPosition(64, 50, 50) == Catch::Approx(64.0f / 127.0f));
}

TEST_CASE("DuplicateFilter: the same message again within the window is a repeat", "[midi]")
{
    dark::DuplicateFilter<4> filter;
    const auto press = bytes(0xb0, 20, 127);

    CHECK_FALSE(filter.isDuplicate(press, 0.0, 100.0));
    CHECK(filter.isDuplicate(press, 50.0, 100.0));
    CHECK_FALSE(filter.isDuplicate(bytes(0xb0, 20, 0), 60.0, 100.0)); // another value
    CHECK_FALSE(filter.isDuplicate(bytes(0xb1, 20, 127), 60.0, 100.0)); // another channel
    CHECK_FALSE(filter.isDuplicate(press, 250.0, 100.0));            // long after
}

//==============================================================================

TEST_CASE("Dark Prowler's shared footswitches: target names and reading Settings.json", "[midi]")
{
    using namespace dark::prowler;

    SECTION("Every target's name reads back as itself; other targets are not shared")
    {
        for (auto t : { Target::tapTempo, Target::looperRecord, Target::looperStop, Target::looperUndo, Target::looperClear,
                        Target::drumsStartStop, Target::drumsFill })
            CHECK(targetFromId(targetId(t)) == t);

        CHECK_FALSE(targetFromId("scene").has_value());
        CHECK_FALSE(targetFromId("parameter").has_value());
        CHECK_FALSE(targetFromId("").has_value());
    }

    SECTION("The names Dark Prowler's released Settings.json files hold")
    {
        // Saved files depend on these: never change them.
        CHECK(juce::String(targetId(Target::tapTempo)) == "tapTempo");
        CHECK(juce::String(targetId(Target::looperRecord)) == "looperRecord");
        CHECK(juce::String(targetId(Target::looperStop)) == "looperStop");
        CHECK(juce::String(targetId(Target::looperUndo)) == "looperUndo");
        CHECK(juce::String(targetId(Target::looperClear)) == "looperClear");
        CHECK(juce::String(targetId(Target::drumsStartStop)) == "drumsStartStop");
        CHECK(juce::String(targetId(Target::drumsFill)) == "drumsFill");
    }

    SECTION("readFootswitches keeps the shared ones, with source, mode and invert")
    {
        const auto json = juce::JSON::parse(R"({
            "midi": { "programChangeSelectsPresets": false, "mappings": [
                { "type": "cc", "channel": 0, "number": 85, "target": "looperRecord", "index": 0, "mode": "togglePress" },
                { "type": "pc", "channel": 0, "number": 2, "target": "scene", "index": 2, "mode": "any" },
                { "type": "note", "channel": 3, "number": 60, "target": "tapTempo", "mode": "onOff", "invert": true },
                { "type": "cc", "channel": 0, "number": 11, "target": "parameter", "parameter": "amp_gain" },
                { "channel": 0, "number": 7, "target": "looperClear" }
            ] } })");

        const auto found = readFootswitches(json);
        REQUIRE(found.size() == 3);

        CHECK(found[0].target == Target::looperRecord);
        CHECK(found[0].source.type == MidiSource::Type::controlChange);
        CHECK(found[0].source.number == 85);
        CHECK(found[0].mode == SwitchMode::togglePress);

        CHECK(found[1].target == Target::tapTempo);
        CHECK(found[1].source.type == MidiSource::Type::note);
        CHECK(found[1].source.channel == 3);
        CHECK(found[1].mode == SwitchMode::onOff);
        CHECK(found[1].invert);

        CHECK(found[2].target == Target::looperClear); // no type or mode: Dark Prowler's defaults
        CHECK(found[2].source.type == MidiSource::Type::programChange);
        CHECK(found[2].mode == SwitchMode::anyMessage);
    }

    SECTION("Nothing to read")
    {
        CHECK(readFootswitches({}).empty());
        CHECK(readFootswitches(juce::JSON::parse(R"({ "midi": {} })")).empty());
    }

    SECTION("The file is Settings.json in Dark Prowler's support folder")
    {
        CHECK(settingsFile().getFileName() == "Settings.json");
        CHECK(settingsFile().getParentDirectory().getFileName() == "DarkProwler");
    }
}
