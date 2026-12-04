#pragma once

#include "dark/pedals/Pedal.h"

#include <memory>
#include <span>
#include <string_view>

namespace dark
{

/** One control of a pedal. Becomes a plugin parameter. */
struct PedalParameterSpec
{
    enum class Kind
    {
        number,
        choice,
        toggle
    };

    enum class Unit
    {
        knob,      // 0..10
        decibels,
        percent,
        hertz,
        milliseconds,
        seconds,
        bpm,
        none
    };

    const char* id;   // full parameter ID, saved in projects and presets: never rename
    const char* name; // short name shown on the pedal ("Drive")
    Kind kind = Kind::number;
    Unit unit = Unit::knob;
    float minimum = 0.0f, maximum = 10.0f, defaultValue = 5.0f;
    float interval = 0.01f;
    float centre = -1.0f; // value at the middle of the knob travel (skewed range), or -1 for linear
    std::span<const char* const> choices {};

    // A control added to a pedal after its release: this version hint, and its host parameter goes after every
    // older one (so hosts' parameter order never shifts). 0 = the pedal's own.
    int versionHint = 0;

    // Played live, not stored (Savanna's Infinite): kept out of scenes, like a footswitch held down.
    bool live = false;
};

/**
    One shared pedal: its names, its switch, its controls (each one a host parameter in the app) and how to make
    it. An app builds its own catalog from these (its pedal types, zones, version hints, copies) and adds pedals of
    its own; the IDs here are Dark Prowler's, saved in its projects and presets: never rename one.
*/
struct PedalInfo
{
    const char* key;         // name in preset files ("overdrive")
    const char* typeName;    // generic name, used in host parameter names ("Overdrive")
    const char* displayName; // the pedal's own invented name ("Purr Drive")
    const char* onId;        // the on/off switch parameter ID
    std::span<const PedalParameterSpec> parameters; // in the order the pedal's setParameters() expects
    std::unique_ptr<Pedal> (*make)();               // a new, unprepared pedal
};

namespace pedals
{

/**
    Dark Prowler's version hints for controls added to a pedal after its release (PedalParameterSpec::versionHint):
    Dark Prowler checks these match its own. Another app gives its parameters its own hints.
*/
inline constexpr int prowlerMilestone14Hint = 7;
inline constexpr int prowlerNewestHint = 8;

/** Every shared pedal, in Dark Prowler's catalog order (its Copycat and Alley stay in Dark Prowler: NAM and IRs). */
std::span<const PedalInfo> catalog();

/**
    The keyboard pedals (Dark Purr's, usable by any app): Zoomies (rotary speaker), Lynx (keyboard EQ), Prance
    (stereo auto-pan). Kept apart from catalog() so Dark Prowler's list stays as it is.
*/
std::span<const PedalInfo> keyboardCatalog();

/** The shared pedal with this key ("overdrive", "rotary"), in either list, or nullptr. */
const PedalInfo* find(std::string_view key);

} // namespace pedals

} // namespace dark
