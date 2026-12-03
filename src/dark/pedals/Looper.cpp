#include "dark/pedals/PedalDsp.h"
#include "dark/pedals/Pedals.h"

#include <atomic>
#include <memory>

namespace dark::pedals
{

using namespace dark::pedal;

namespace
{
/**
    Tail Chaser: a looper, up to 60 s, mono before the amp or stereo after the cab.

    - The guitar always passes through; the loop plays on top, at Level.
    - recordPlayDub: record -> play -> overdub -> play -> ...; stop; undo (and redo) the last overdub; clear.
    - One footswitch does it all (the player's choice): tap = the next step; two taps within 0.4 s =
      stop (from empty: nothing kept); hold 1 s (when the controller sends releases) = undo/redo
      while playing or overdubbing, clear when stopped. A tap while playing does not write at
      once: the guitar is kept aside until the gesture is known (0.4 s, or the hold), then
      written into the loop where it was played, so a double tap or a hold leaves the loop as it
      was and the previous layer can still be undone.
    - Every start and stop is a 4 ms ramp; the loop's ends are faded so the seam never clicks.
    - Undo without a copy in the audio thread: the loop lives in one of two buffers. When an
      overdub starts, the other buffer receives a copy of the loop, a chunk at the start of every
      block, always ahead of the overdub (copy on write). Undo swaps the buffers (crossfaded).
    - The buffers are allocated in prepare() for 60 s at the session rate and kept when the rate
      does not change, so a host that prepares again does not lose the loop.
*/
class Looper final : public Pedal
{
public:
    static constexpr double maxSeconds = 60.0;
    static constexpr double fadeSeconds = 0.004;
    static constexpr double shortestLoopSeconds = 0.05;
    static constexpr double doubleTapSeconds = 0.4, holdSeconds = 1.0, pendingSeconds = 1.2;

    void prepare(double newSampleRate, int maxBlockSize) override
    {
        if (capacity == 0 || ! sameFloat((float) newSampleRate, (float) sampleRate))
        {
            sampleRate = newSampleRate;
            capacity = (int) (maxSeconds * sampleRate);

            // Not zeroed: memory is only touched as the loop is recorded.
            for (auto& buffer : buffers)
                for (auto& channel : buffer)
                    channel.reset(new float[(size_t) capacity]);

            pendingCapacity = (int) (pendingSeconds * sampleRate);

            for (auto& channel : pending)
                channel.reset(new float[(size_t) pendingCapacity]);

            erase();
        }

        fade = std::max(1, (int) std::lround(fadeSeconds * sampleRate));
        copyChunk = std::max(maxBlockSize, (int) sampleRate); // a second of loop per block: far ahead of any overdub
        level.prepare(sampleRate, 0.02);
        playGain.prepare(sampleRate, fadeSeconds);
        writeGain.prepare(sampleRate, fadeSeconds);
        swapMix.prepare(sampleRate, fadeSeconds);
        playGain.setCurrentAndTarget(state == State::playing || state == State::overdubbing ? 1.0f : 0.0f);
        writeGain.setCurrentAndTarget(0.0f);
        swapMix.setCurrentAndTarget(1.0f);
        publish();
    }

    void reset() noexcept override
    {
        // Switched off and on again, or moved on the board: the loop stays.
        level.snap();
        playGain.snap();
        writeGain.snap();
        swapMix.snap();
    }

    void setParameters(const float* v) noexcept override { level.setTarget(juce::Decibels::decibelsToGain(v[0], -60.0f)); }

    void looperCommand(LooperCommand command) noexcept override
    {
        switch (command)
        {
            case LooperCommand::recordPlayDub: footswitch(false); break;
            case LooperCommand::press: footswitch(true); break;
            case LooperCommand::release: held = false; break;
            case LooperCommand::stop: stop(); break;
            case LooperCommand::undo: undoRequested = canUndo(); break;
            case LooperCommand::clear: clear(); break;
        }

        publish();
    }

    LooperStatus getLooperStatus() const noexcept override
    {
        LooperStatus status;
        status.state = (LooperStatus::State) shownState.load(std::memory_order_relaxed);
        status.lengthSeconds = shownLength.load(std::memory_order_relaxed) / sampleRate;
        status.positionSeconds = shownPosition.load(std::memory_order_relaxed) / sampleRate;
        status.maxSeconds = maxSeconds;
        status.canUndo = shownCanUndo.load(std::memory_order_relaxed);
        status.undone = shownUndone.load(std::memory_order_relaxed);
        return status;
    }

    void process(float* const* ch, int numChannels, int numSamples, const PedalContext&) noexcept override
    {
        if (capacity == 0)
            return;

        numChannels = std::min(numChannels, maxChannels);

        // A new recording takes as many channels as the board gives here (1 before the amp, 2 after).
        if (state == State::recording && position == 0)
            recordedChannels = numChannels;

        resolveGesture();
        advanceSnapshot();

        for (int i = 0; i < numSamples; ++i)
        {
            const float gain = level.next();
            const float play = playGain.next();
            const float write = writeGain.next();
            const float mix = swapMix.next();

            // The dry guitar for each loop channel (a mono loop takes the first channel).
            std::array<float, maxChannels> dry {};

            for (int c = 0; c < recordedChannels; ++c)
                dry[(size_t) c] = ch[std::min(c, numChannels - 1)][i];

            if (state == State::recording)
            {
                for (int c = 0; c < recordedChannels; ++c)
                    loop(c)[position] = dry[(size_t) c] * write;

                if (++position >= capacity)
                    closeLoop(true); // 60 s: the loop closes itself

                continue;
            }

            if (length == 0 || (play <= 0.0f && write <= 0.0f))
                continue; // empty, or stopped

            // A tap while playing: the guitar waits here until the gesture is known.
            if (pendingDub && pendingCount < pendingCapacity)
            {
                for (int c = 0; c < recordedChannels; ++c)
                    pending[(size_t) c][(size_t) pendingCount] = dry[(size_t) c];

                ++pendingCount;
            }

            if (write > 0.0f)
                copyUpTo(position); // the undo copy must hold this sample before it changes

            for (int c = 0; c < numChannels; ++c)
            {
                const int source = std::min(c, recordedChannels - 1);
                float sample = loop(source)[position];

                if (mix < 1.0f) // crossfading after an undo or a redo
                    sample = sample * mix + other(source)[position] * (1.0f - mix);

                ch[c][i] += sample * gain * play;
            }

            if (write > 0.0f)
                for (int c = 0; c < recordedChannels; ++c)
                    loop(c)[position] += dry[(size_t) c] * write;

            if (++position >= length)
                position = 0;
        }

        clock += numSamples;
        finishPendingWork();
        publish();
    }

private:
    enum class State
    {
        empty = (int) LooperStatus::State::empty,
        recording = (int) LooperStatus::State::recording,
        playing = (int) LooperStatus::State::playing,
        overdubbing = (int) LooperStatus::State::overdubbing,
        stopped = (int) LooperStatus::State::stopped
    };

    float* loop(int channel) noexcept { return buffers[(size_t) current][(size_t) channel].get(); }
    float* other(int channel) noexcept { return buffers[(size_t) (1 - current)][(size_t) channel].get(); }

    void recordPlayDub() noexcept
    {
        switch (state)
        {
            case State::empty:
                state = State::recording;
                position = length = 0;
                snapshotLength = 0;
                undone = false;
                writeGain.setCurrentAndTarget(0.0f);
                writeGain.setTarget(1.0f);
                break;
            case State::recording: closeLoop(false); break;
            case State::playing: startOverdub(); break;
            case State::overdubbing:
                state = State::playing;
                writeGain.setTarget(0.0f);
                break;
            case State::stopped:
                state = State::playing;
                position = 0;
                playGain.setTarget(1.0f);
                break;
        }
    }

    /** The footswitch: a tap, a double tap or a hold (see the class comment). */
    void footswitch(bool releaseFollows) noexcept
    {
        if (tapEffect != TapEffect::none && clock - lastPressAt < (std::int64_t) (doubleTapSeconds * sampleRate))
        {
            // Double tap: stop. A recording just started is dropped.
            if (tapEffect == TapEffect::startedRecording)
                erase();
            else
                stop();

            tapEffect = TapEffect::none;
            held = false;
            return;
        }

        lastPressAt = clock;
        held = releaseFollows;
        holdHandled = false;

        switch (state)
        {
            case State::empty: tapEffect = TapEffect::startedRecording; recordPlayDub(); break;
            case State::recording: tapEffect = TapEffect::closedLoop; recordPlayDub(); break;
            case State::overdubbing: tapEffect = TapEffect::stoppedDub; commitPending(); recordPlayDub(); break;
            case State::stopped: tapEffect = TapEffect::startedPlay; recordPlayDub(); break;
            case State::playing:
                // Overdub, once we know this is not a double tap or a hold.
                tapEffect = TapEffect::startedPending;
                state = State::overdubbing;
                pendingDub = true;
                pendingStart = position;
                pendingCount = 0;
                break;
        }
    }

    /** At the start of a block: has the gesture become clear? */
    void resolveGesture() noexcept
    {
        const auto elapsed = clock - lastPressAt;
        const auto hold = (std::int64_t) (holdSeconds * sampleRate);

        if (pendingDub)
        {
            if (held && elapsed >= hold)
            {
                // Held: no overdub after all; undo or redo the last layer.
                pendingDub = false;
                state = State::playing;
                holdHandled = true;
                undoRequested = canUndo();
            }
            else if ((! held && elapsed >= (std::int64_t) (doubleTapSeconds * sampleRate)) || pendingCount >= pendingCapacity)
            {
                commitPending();
            }

            return;
        }

        if (held && ! holdHandled && elapsed >= hold)
        {
            holdHandled = true;

            if (tapEffect == TapEffect::stoppedDub)
                undoRequested = canUndo(); // hold while overdubbing: that layer off
            else if (tapEffect == TapEffect::startedPlay)
                clear(); // hold while stopped: erase
        }
    }

    /** The overdub that waited for the gesture: starts for real, with what was played meanwhile. */
    void commitPending() noexcept
    {
        if (! pendingDub)
            return;

        pendingDub = false;
        startOverdub();
        snapshotStart = pendingStart;

        for (int k = 0; k < pendingCount; ++k)
        {
            const int at = (pendingStart + k) % length;
            copyUpTo(at);
            const float ramp = std::min(1.0f, (float) (k + 1) / (float) fade);

            for (int c = 0; c < recordedChannels; ++c)
                loop(c)[at] += pending[(size_t) c][(size_t) k] * ramp;
        }

        writeGain.setCurrentAndTarget(1.0f);
    }

    void clear() noexcept
    {
        pendingDub = false;
        clearRequested = state != State::empty;
        playGain.setTarget(0.0f);
        writeGain.setTarget(0.0f);
    }

    void stop() noexcept
    {
        pendingDub = false;

        if (state == State::recording)
            closeLoop(false);

        if (state == State::playing || state == State::overdubbing)
        {
            state = State::stopped;
            playGain.setTarget(0.0f);
            writeGain.setTarget(0.0f);
        }
    }

    void closeLoop(bool full) noexcept
    {
        length = position;

        if (length < (int) (shortestLoopSeconds * sampleRate))
        {
            erase();
            return;
        }

        // Fade the end into the (already faded-in) start, so the seam is silent.
        const int n = std::min(fade, length / 4);

        for (int c = 0; c < recordedChannels; ++c)
            for (int k = 0; k < n; ++k)
                loop(c)[length - n + k] *= 1.0f - (float) (k + 1) / (float) n;

        position = 0;
        state = State::playing;
        writeGain.setCurrentAndTarget(0.0f);
        playGain.setCurrentAndTarget(full ? 0.0f : 1.0f);
        playGain.setTarget(1.0f);
    }

    void startOverdub() noexcept
    {
        // A new layer: the copy of the loop as it is now starts (the previous layer can no longer be undone).
        state = State::overdubbing;
        undone = false;
        snapshotStart = position;
        snapshotLength = length;
        copied = 0;
        undoRequested = false;
        writeGain.setTarget(1.0f);
    }

    bool canUndo() const noexcept { return snapshotLength == length && length > 0 && state != State::recording && state != State::empty; }

    /** At the start of a block: the copy for undo moves a chunk ahead. */
    void advanceSnapshot() noexcept
    {
        if (snapshotLength > 0 && copied < snapshotLength)
            copyRelative(std::min(snapshotLength, copied + copyChunk));
    }

    /** Before an overdub writes `absolute`: make sure the undo copy has it. */
    void copyUpTo(int absolute) noexcept
    {
        if (snapshotLength == 0 || copied >= snapshotLength)
            return;

        const int relative = (absolute - snapshotStart + snapshotLength) % snapshotLength;

        if (relative >= copied)
            copyRelative(relative + 1);
    }

    void copyRelative(int until) noexcept
    {
        for (int c = 0; c < recordedChannels; ++c)
        {
            const float* from = loop(c);
            float* to = other(c);

            for (int r = copied; r < until; ++r)
            {
                const int absolute = (snapshotStart + r) % snapshotLength;
                to[absolute] = from[absolute];
            }
        }

        copied = until;
    }

    void finishPendingWork() noexcept
    {
        // Clear: once the playback has faded out.
        if (clearRequested && ! playGain.isMoving() && ! writeGain.isMoving())
        {
            erase();
            return;
        }

        // Undo or redo: once the overdub has faded out and the copy is complete.
        if (undoRequested && state == State::overdubbing)
        {
            state = State::playing;
            pendingDub = false;
            writeGain.setTarget(0.0f);
        }

        if (undoRequested && ! writeGain.isMoving() && writeGain.get() <= 0.0f && copied >= snapshotLength && snapshotLength == length)
        {
            current = 1 - current;
            undone = ! undone;
            undoRequested = false;
            swapMix.setCurrentAndTarget(0.0f); // fade from the other buffer into this one
            swapMix.setTarget(1.0f);
        }
    }

    void erase() noexcept
    {
        state = State::empty;
        position = length = 0;
        snapshotLength = copied = 0;
        undone = undoRequested = clearRequested = pendingDub = false;
        playGain.setCurrentAndTarget(0.0f);
        writeGain.setCurrentAndTarget(0.0f);
    }

    void publish() noexcept
    {
        shownState.store((int) state, std::memory_order_relaxed);
        shownLength.store((double) (state == State::recording ? position : length), std::memory_order_relaxed);
        shownPosition.store((double) position, std::memory_order_relaxed);
        shownCanUndo.store(canUndo(), std::memory_order_relaxed);
        shownUndone.store(undone, std::memory_order_relaxed);
    }

    double sampleRate = 0.0;
    int capacity = 0, fade = 1, copyChunk = 48000;
    std::array<std::array<std::unique_ptr<float[]>, maxChannels>, 2> buffers;
    int current = 0;

    State state = State::empty;
    int position = 0, length = 0;
    int recordedChannels = 1;

    int snapshotStart = 0, snapshotLength = 0, copied = 0;
    bool undone = false, undoRequested = false, clearRequested = false;

    // The footswitch's gestures.
    enum class TapEffect
    {
        none,
        startedRecording,
        closedLoop,
        startedPending, // a tap while playing: the overdub waits for the gesture
        stoppedDub,
        startedPlay
    };

    std::int64_t clock = 0, lastPressAt = 0;
    TapEffect tapEffect = TapEffect::none;
    bool held = false, holdHandled = false;
    bool pendingDub = false;
    int pendingStart = 0, pendingCount = 0, pendingCapacity = 0;
    std::array<std::unique_ptr<float[]>, maxChannels> pending;

    LinearSmoother level, playGain, writeGain, swapMix;

    std::atomic<int> shownState { 0 };
    std::atomic<double> shownLength { 0.0 }, shownPosition { 0.0 };
    std::atomic<bool> shownCanUndo { false }, shownUndone { false };
};
} // namespace

std::unique_ptr<Pedal> makeLooper()
{
    return std::make_unique<Looper>();
}

} // namespace dark::pedals
