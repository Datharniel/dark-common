#pragma once

#include <cstdint>

namespace dark
{

/** What a footswitch or a button asks the looper to do. */
enum class LooperCommand : std::uint8_t
{
    recordPlayDub, // empty: record; recording: close the loop and play; playing: overdub; overdubbing: play; stopped: play
    stop,          // stop playing (recording: close the loop and stop)
    undo,          // the last overdub off (and on again: redo)
    clear,         // erase the loop
    press,         // the footswitch went down, and its release will follow (gestures: double tap, hold)
    release        // the footswitch came up
};

/** What the looper is doing, for the screen. Any thread (read from atomics). */
struct LooperStatus
{
    enum class State : std::uint8_t
    {
        empty,
        recording,
        playing,
        overdubbing,
        stopped
    };

    State state = State::empty;
    double lengthSeconds = 0.0;   // the loop (while recording: so far)
    double positionSeconds = 0.0; // where playback is
    double maxSeconds = 0.0;
    bool canUndo = false, undone = false;
};

/** What every pedal may need from the rest of the chain, per block. Audio thread. */
struct PedalContext
{
    const float* cleanInput = nullptr; // the guitar after the input gain (the extra gate detects on it)
    double tempoBpm = 120.0;           // host tempo when following it, otherwise the preset tempo
};

/**
    One effect on the pedalboard. Every pedal has the same interface so the
    board can order, bypass and move them freely. Dark Prowler's pedals, shared
    with the other apps (an app's own pedals derive from it too: Dark Prowler's
    Copycat and Alley add their NAM and IR calls in a class of their own).

    - prepare(): message thread, audio stopped. Allocates everything.
    - setParameters(): audio thread, every block, before process(). The values
      are plain (denormalised), in the order of the pedal's controls in
      dark/pedals/PedalCatalog (PedalInfo::parameters), without the on/off
      switch. Pedals smooth them internally.
    - process(): audio thread, in place, one or two channels (Dark Prowler:
      one before the amp, two after it; a keyboard: two everywhere). Never
      allocates, locks or throws.

    Bypass: the board crossfades between the dry and the processed signal and
    stops calling process() when the pedal is fully off. Pedals with trails
    (delays, reverb) manage their own bypass instead (setActive()), so their
    tails keep ringing after they are switched off.
*/
class Pedal
{
public:
    static constexpr int maxParameters = 10;
    static constexpr int maxChannels = 2;

    virtual ~Pedal() = default;

    virtual void prepare(double sampleRate, int maxBlockSize) = 0;
    virtual void reset() noexcept = 0;
    virtual void setParameters(const float* values) noexcept = 0;
    virtual void process(float* const* channels, int numChannels, int numSamples, const PedalContext& context) noexcept = 0;

    /** Constant delay the pedal adds (oversampling filters). Never changes after prepare(). */
    virtual int getLatencySamples() const noexcept { return 0; }

    /** How long the pedal can keep sounding after its input stops, in seconds. */
    virtual double getTailSeconds() const noexcept { return 0.0; }

    //==========================================================================
    // Trails (delays and reverb)

    virtual bool hasTrails() const noexcept { return false; }

    /** Switched on or off. Off: the input fades out and the tail keeps ringing. */
    virtual void setActive(bool) noexcept {}

    /** Off and the tail has died away: the board stops calling process(). */
    virtual bool isFinished() const noexcept { return false; }

    //==========================================================================
    // Looper (the Tail Chaser pedal only)

    /** Audio thread. */
    virtual void looperCommand(LooperCommand) noexcept {}

    /** Any thread. */
    virtual LooperStatus getLooperStatus() const noexcept { return {}; }
};

} // namespace dark
