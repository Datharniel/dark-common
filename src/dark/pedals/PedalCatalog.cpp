#include "dark/pedals/PedalCatalog.h"

#include "dark/pedals/Pedals.h"

namespace dark
{

namespace
{
using Spec = PedalParameterSpec;
using Kind = Spec::Kind;
using Unit = Spec::Unit;

constexpr Spec knob(const char* id, const char* name, float defaultValue)
{
    return { id, name, Kind::number, Unit::knob, 0.0f, 10.0f, defaultValue, 0.01f, -1.0f, {} };
}

constexpr Spec decibels(const char* id, const char* name, float minimum, float maximum, float defaultValue)
{
    return { id, name, Kind::number, Unit::decibels, minimum, maximum, defaultValue, 0.1f, -1.0f, {} };
}

constexpr Spec percent(const char* id, const char* name, float defaultValue, float maximum = 100.0f)
{
    return { id, name, Kind::number, Unit::percent, 0.0f, maximum, defaultValue, 1.0f, -1.0f, {} };
}

constexpr Spec skewed(const char* id, const char* name, Unit unit, float minimum, float maximum, float defaultValue,
                      float centre, float interval)
{
    return { id, name, Kind::number, unit, minimum, maximum, defaultValue, interval, centre, {} };
}

constexpr Spec choice(const char* id, const char* name, std::span<const char* const> options, int defaultIndex)
{
    return { id, name, Kind::choice, Unit::none, 0.0f, (float) options.size() - 1.0f, (float) defaultIndex, 1.0f, -1.0f, options };
}

constexpr Spec toggle(const char* id, const char* name, bool defaultValue)
{
    return { id, name, Kind::toggle, Unit::none, 0.0f, 1.0f, defaultValue ? 1.0f : 0.0f, 1.0f, -1.0f, {} };
}

/** A control added to a released pedal (its host parameter goes after every older one); `live`: kept out of scenes. */
constexpr Spec addedLater(Spec spec, int versionHint, bool live = false)
{
    spec.versionHint = versionHint;
    spec.live = live;
    return spec;
}

// Must match pedal::syncBeats() in dsp/pedals/PedalDsp.h.
constexpr const char* syncChoices[] { "Free", "1/2", "1/4", "1/4 dotted", "1/4 triplet", "1/8", "1/8 dotted", "1/8 triplet", "1/16" };
constexpr const char* wahModes[] { "Expression", "Auto" };
constexpr const char* phaserStages[] { "4", "6", "8", "10", "12" };
constexpr const char* tremoloWaves[] { "Sine", "Triangle", "Square" };
constexpr const char* whammyIntervals[] { "+2 Oct", "+1 Oct", "+5th", "+4th", "-2nd", "-4th", "-5th", "-1 Oct", "-2 Oct" };
constexpr const char* reverbModes[] { "Room", "Hall", "Plate", "Shimmer", "Spring", "Reverse", "Flerb", "Echo" }; // new modes only at the end

// Each list is in the order the pedal's setParameters() expects.
constexpr Spec compressor[] {
    knob("comp_sustain", "Sustain", 5.0f),
    skewed("comp_attack", "Attack", Unit::milliseconds, 1.0f, 50.0f, 10.0f, 10.0f, 0.1f),
    decibels("comp_level", "Level", -12.0f, 12.0f, 0.0f),
    percent("comp_blend", "Blend", 80.0f),
};

constexpr Spec boost[] {
    decibels("boost_gain", "Gain", 0.0f, 20.0f, 6.0f),
    knob("boost_tone", "Tone", 5.0f),
};

constexpr Spec overdrive[] {
    knob("od_drive", "Drive", 4.0f),
    knob("od_tone", "Tone", 5.0f),
    decibels("od_level", "Level", -24.0f, 12.0f, 0.0f),
};

constexpr Spec distortion[] {
    knob("dist_gain", "Gain", 5.0f),
    knob("dist_tone", "Tone", 5.0f),
    decibels("dist_level", "Level", -24.0f, 12.0f, 0.0f),
};

constexpr Spec fuzz[] {
    knob("fuzz_fuzz", "Fuzz", 7.0f),
    knob("fuzz_tone", "Tone", 5.0f),
    decibels("fuzz_level", "Level", -24.0f, 12.0f, 0.0f),
};

constexpr Spec wah[] {
    percent("wah_position", "Position", 50.0f),
    knob("wah_q", "Q", 5.0f),
    choice("wah_mode", "Mode", wahModes, 0),
    knob("wah_sensitivity", "Sensitivity", 5.0f),
};

constexpr Spec gate[] {
    decibels("xgate_threshold", "Threshold", -90.0f, -20.0f, -55.0f),
    skewed("xgate_release", "Release", Unit::milliseconds, 5.0f, 500.0f, 80.0f, 60.0f, 1.0f),
};

constexpr Spec chorus[] {
    skewed("chorus_rate", "Rate", Unit::hertz, 0.05f, 5.0f, 0.6f, 0.8f, 0.01f),
    knob("chorus_depth", "Depth", 5.0f),
    percent("chorus_mix", "Mix", 50.0f),
};

constexpr Spec phaser[] {
    skewed("phaser_rate", "Rate", Unit::hertz, 0.05f, 8.0f, 0.5f, 0.8f, 0.01f),
    knob("phaser_depth", "Depth", 6.0f),
    percent("phaser_feedback", "Feedback", 30.0f, 95.0f),
    choice("phaser_stages", "Stages", phaserStages, 0),
};

constexpr Spec flanger[] {
    skewed("flanger_rate", "Rate", Unit::hertz, 0.05f, 5.0f, 0.25f, 0.6f, 0.01f),
    knob("flanger_depth", "Depth", 6.0f),
    percent("flanger_feedback", "Feedback", 50.0f, 95.0f),
    knob("flanger_manual", "Manual", 4.0f),
};

constexpr Spec tremolo[] {
    skewed("trem_rate", "Rate", Unit::hertz, 0.5f, 15.0f, 5.0f, 4.0f, 0.01f),
    percent("trem_depth", "Depth", 50.0f),
    choice("trem_wave", "Wave", tremoloWaves, 0),
    toggle("trem_stereo", "Pan", false),
};

constexpr Spec vibrato[] {
    skewed("vib_rate", "Rate", Unit::hertz, 0.5f, 10.0f, 5.0f, 4.0f, 0.01f),
    knob("vib_depth", "Depth", 4.0f),
};

constexpr Spec digitalDelay[] {
    skewed("delay_time", "Time", Unit::milliseconds, 20.0f, 2000.0f, 400.0f, 400.0f, 1.0f),
    choice("delay_sync", "Sync", syncChoices, 0),
    percent("delay_feedback", "Feedback", 35.0f),
    percent("delay_mix", "Mix", 30.0f),
    knob("delay_filter", "Filter", 6.0f),
    toggle("delay_pingpong", "Ping-Pong", false),
};

constexpr Spec tapeDelay[] {
    skewed("tape_time", "Time", Unit::milliseconds, 20.0f, 2000.0f, 350.0f, 400.0f, 1.0f),
    choice("tape_sync", "Sync", syncChoices, 0),
    percent("tape_feedback", "Feedback", 40.0f),
    percent("tape_mix", "Mix", 30.0f),
    knob("tape_wow", "Wow", 4.0f),
    knob("tape_saturation", "Saturation", 4.0f),
};

constexpr Spec reverb[] {
    choice("reverb_mode", "Mode", reverbModes, 1),
    skewed("reverb_decay", "Decay", Unit::seconds, 0.2f, 10.0f, 2.0f, 2.0f, 0.01f),
    skewed("reverb_predelay", "Pre-Delay", Unit::milliseconds, 0.0f, 200.0f, 10.0f, 40.0f, 1.0f),
    knob("reverb_damping", "Damping", 5.0f),
    percent("reverb_mix", "Mix", 25.0f),
    addedLater(toggle("reverb_infinite", "Infinite", false), pedals::prowlerMilestone14Hint, true), // milestone 14
};

constexpr Spec transparentDrive[] { // milestone 14
    knob("sphinx_gain", "Gain", 4.0f),
    knob("sphinx_treble", "Treble", 5.0f),
    decibels("sphinx_output", "Output", -24.0f, 12.0f, 0.0f),
};

constexpr const char* analogDelayRates[] { "Chorus", "Medium", "Vibrato" };

constexpr Spec analogDelay[] { // milestone 14
    skewed("oldtom_delay", "Delay", Unit::milliseconds, 30.0f, 550.0f, 300.0f, 200.0f, 1.0f),
    percent("oldtom_feedback", "Feedback", 35.0f),
    percent("oldtom_blend", "Blend", 40.0f),
    knob("oldtom_depth", "Depth", 3.0f),
    choice("oldtom_rate", "Rate", analogDelayRates, 0),
    toggle("oldtom_square", "Square", false),
    addedLater(toggle("oldtom_sync", "Sync", false), pedals::prowlerNewestHint), // 0.3.2
};

constexpr const char* envelopeModes[] { "LP", "BP", "HP", "Mix" };
constexpr const char* optoFilterModes[] { "Low", "Band", "High" };

constexpr Spec envelopeFilter[] { // milestone 14
    knob("snarl_gain", "Gain", 5.0f),
    knob("snarl_peak", "Peak", 7.0f),
    choice("snarl_mode", "Mode", envelopeModes, 1),
    toggle("snarl_range", "Hi", false),
    toggle("snarl_down", "Down", false),
    toggle("snarl_boost", "Boost", false),
};

constexpr Spec optoFilter[] { // milestone 14
    knob("meow_gain", "Gain", 5.0f),
    knob("meow_peak", "Peak", 6.0f),
    decibels("meow_level", "Level", -12.0f, 12.0f, 0.0f),
    choice("meow_filter", "Filter", optoFilterModes, 1),
    toggle("meow_range", "Hi", true),
    toggle("meow_down", "Down", false),
};

constexpr Spec attackDecay[] { // milestone 14
    skewed("stalk_attack", "Attack", Unit::milliseconds, 5.0f, 3000.0f, 300.0f, 300.0f, 1.0f),
    skewed("stalk_decay", "Decay", Unit::milliseconds, 30.0f, 8000.0f, 1500.0f, 1000.0f, 1.0f),
    knob("stalk_sensitivity", "Sensitivity", 5.0f),
    percent("stalk_blend", "Blend", 100.0f),
    decibels("stalk_volume", "Volume", -24.0f, 12.0f, 0.0f),
    knob("stalk_fuzz", "Gain", 5.0f), // the fuzz's
    knob("stalk_tone", "Tone", 5.0f),
    toggle("stalk_poly", "Poly", false),
    toggle("stalk_fuzz_on", "Fuzz", false),
    addedLater(toggle("stalk_loop", "Loop", false), pedals::prowlerNewestHint), // 0.3.2
};

constexpr Spec graphicEq[] {
    decibels("geq_100", "100 Hz", -12.0f, 12.0f, 0.0f),
    decibels("geq_200", "200 Hz", -12.0f, 12.0f, 0.0f),
    decibels("geq_400", "400 Hz", -12.0f, 12.0f, 0.0f),
    decibels("geq_800", "800 Hz", -12.0f, 12.0f, 0.0f),
    decibels("geq_1600", "1.6 kHz", -12.0f, 12.0f, 0.0f),
    decibels("geq_3200", "3.2 kHz", -12.0f, 12.0f, 0.0f),
    decibels("geq_6400", "6.4 kHz", -12.0f, 12.0f, 0.0f),
    decibels("geq_level", "Level", -12.0f, 12.0f, 0.0f),
};

constexpr Spec volume[] {
    percent("vol_volume", "Volume", 100.0f),
};

constexpr Spec octaver[] {
    percent("oct_down", "Oct Down", 50.0f),
    percent("oct_up", "Oct Up", 0.0f),
    percent("oct_dry", "Dry", 100.0f),
};

constexpr Spec pitchShifter[] {
    percent("yowl_position", "Position", 0.0f), // the treadle: heel = the guitar, toe = the interval
    choice("yowl_interval", "Interval", whammyIntervals, 1),
    percent("yowl_mix", "Mix", 100.0f),
};

constexpr Spec looper[] {
    decibels("looper_level", "Level", -24.0f, 6.0f, 0.0f), // the loop's playback level
};

const PedalInfo sharedPedals[] {
    { "compressor", "Compressor", "Velvet Paw", "comp_on", compressor, pedals::makeCompressor },
    { "boost", "Boost", "Pounce Boost", "boost_on", boost, pedals::makeBoost },
    { "overdrive", "Overdrive", "Purr Drive", "od_on", overdrive, pedals::makeOverdrive },
    { "distortion", "Distortion", "Claw", "dist_on", distortion, pedals::makeDistortion },
    { "fuzz", "Fuzz", "Hairball", "fuzz_on", fuzz, pedals::makeFuzz },
    { "wah", "Wah", "Prowl Wah", "wah_on", wah, pedals::makeWah },
    { "gate", "Gate", "Hush", "xgate_on", gate, pedals::makeGate },
    { "chorus", "Chorus", "Pride Chorus", "chorus_on", chorus, pedals::makeChorus },
    { "phaser", "Phaser", "Rosette", "phaser_on", phaser, pedals::makePhaser },
    { "flanger", "Flanger", "Whisker", "flanger_on", flanger, pedals::makeFlanger },
    { "tremolo", "Tremolo", "Tail Swish", "trem_on", tremolo, pedals::makeTremolo },
    { "vibrato", "Vibrato", "Nine Lives", "vib_on", vibrato, pedals::makeVibrato },
    { "digitalDelay", "Digital Delay", "Echo Den", "delay_on", digitalDelay, pedals::makeDigitalDelay },
    { "tapeDelay", "Tape Delay", "Scratch Tape", "tape_on", tapeDelay, pedals::makeTapeDelay },
    { "reverb", "Reverb", "Savanna", "reverb_on", reverb, pedals::makeReverb },
    { "graphicEq", "Graphic EQ", "Stripes", "geq_on", graphicEq, pedals::makeGraphicEq },
    { "volume", "Volume", "Tiptoe", "vol_on", volume, pedals::makeVolume },
    { "octaver", "Octaver", "Litter", "oct_on", octaver, pedals::makeOctaver },
    { "pitchShifter", "Pitch Shifter", "Yowl", "yowl_on", pitchShifter, pedals::makePitchShifter },
    { "looper", "Looper", "Tail Chaser", "looper_on", looper, pedals::makeLooper },
    { "transparentDrive", "Transparent Drive", "Sphinx", "sphinx_on", transparentDrive, pedals::makeTransparentDrive },
    { "analogDelay", "Analog Delay", "Old Tom", "oldtom_on", analogDelay, pedals::makeAnalogDelay },
    { "envelopeFilter", "Envelope Filter", "Snarl", "snarl_on", envelopeFilter, pedals::makeEnvelopeFilter },
    { "optoFilter", "Opto Filter", "Meow", "meow_on", optoFilter, pedals::makeOptoFilter },
    { "attackDecay", "Attack Decay", "Stalk", "stalk_on", attackDecay, pedals::makeAttackDecay },
};

// Keyboard pedals (Keys.cpp), made for Dark Purr.
constexpr Spec rotary[] {
    toggle("rot_fast", "Fast", false),
    knob("rot_drive", "Drive", 2.0f),
    percent("rot_balance", "Balance", 50.0f),
    knob("rot_spread", "Spread", 7.0f),
    knob("rot_ramp", "Ramp", 5.0f),
    decibels("rot_level", "Level", -24.0f, 12.0f, 0.0f),
};

constexpr Spec keysEq[] {
    skewed("keq_lowcut", "Low Cut", Unit::hertz, 20.0f, 400.0f, 20.0f, 80.0f, 1.0f),
    decibels("keq_bass", "Bass", -12.0f, 12.0f, 0.0f),
    decibels("keq_mid", "Mid", -12.0f, 12.0f, 0.0f),
    skewed("keq_midfreq", "Mid Freq", Unit::hertz, 200.0f, 5000.0f, 800.0f, 1000.0f, 1.0f),
    decibels("keq_treble", "Treble", -12.0f, 12.0f, 0.0f),
    decibels("keq_level", "Level", -12.0f, 12.0f, 0.0f),
};

constexpr const char* panWaves[] { "Sine", "Triangle", "Square" };

constexpr Spec autoPan[] {
    skewed("pan_rate", "Rate", Unit::hertz, 0.05f, 10.0f, 0.5f, 1.0f, 0.01f),
    choice("pan_sync", "Sync", syncChoices, 0),
    percent("pan_depth", "Depth", 70.0f),
    choice("pan_wave", "Wave", panWaves, 0),
};

const PedalInfo keyboardPedals[] {
    { "rotary", "Rotary", "Zoomies", "rot_on", rotary, pedals::makeRotary },
    { "keysEq", "Keys EQ", "Lynx", "keq_on", keysEq, pedals::makeKeysEq },
    { "autoPan", "Auto-Pan", "Prance", "pan_on", autoPan, pedals::makeAutoPan },
};
} // namespace

namespace pedals
{

std::span<const PedalInfo> catalog()
{
    return sharedPedals;
}

const PedalInfo* find(std::string_view key)
{
    for (const auto& info : sharedPedals)
        if (key == info.key)
            return &info;

    for (const auto& info : keyboardPedals)
        if (key == info.key)
            return &info;

    return nullptr;
}

std::span<const PedalInfo> keyboardCatalog()
{
    return keyboardPedals;
}

} // namespace pedals

} // namespace dark
